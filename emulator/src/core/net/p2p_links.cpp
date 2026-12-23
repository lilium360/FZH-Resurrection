// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <fmt/format.h>

#include "common/logging/log.h"
#include "core/net/p2p_links.h"
#include "core/net/p2p_wire.h"

namespace Core::Net::P2P {

namespace {

using std::chrono::milliseconds;
using std::chrono::seconds;

// How often a way is asked.
constexpr auto SearchInterval = milliseconds(150); // nothing answers yet
constexpr auto SearchFast = seconds(10);
constexpr auto SearchSlowInterval = milliseconds(500);
constexpr auto SearchSlow = seconds(60);
constexpr auto SearchIdleInterval = seconds(2);
constexpr auto ActiveInterval = milliseconds(250); // the one in use, under the title's traffic
constexpr auto ActiveIdleInterval = seconds(2);
constexpr auto SpareInterval = seconds(1); // one that answers and could take over
constexpr auto SpareIdleInterval = seconds(5);
constexpr auto DoubtInterval = milliseconds(150); // one that answered and now does not
constexpr auto DoubtFast = seconds(3);
constexpr auto DeadInterval = seconds(1);
constexpr auto MissingInterval = seconds(1); // never answered, while another is in use
constexpr auto MissingIdleInterval = seconds(5);

// Without an answer for this long, on top of its round trip and a half:
constexpr auto DoubtAfter = milliseconds(350);     // the next best is used as well
constexpr auto DeadAfter = milliseconds(800);      // the next best takes over
constexpr auto SpareDeadAfter = milliseconds(800); // a spare does not count any more

constexpr auto RelayPenalty = milliseconds(40); // a direct way is worth this much more
constexpr auto Margin = milliseconds(10);
constexpr auto SettleTime = seconds(2);    // a better way has to stay better this long
constexpr auto FirstMoments = seconds(3);  // unless the players only just met
constexpr auto BusyFor = seconds(3);
constexpr auto UsedFor = seconds(10);
constexpr auto WaitingFor = seconds(1);
constexpr size_t MaxWaiting = 32;
constexpr size_t MaxPaths = 16;
constexpr size_t MaxProbes = 256; // of 16 ways, two seconds of the fastest asking
constexpr size_t MaxOldSessions = 32;
constexpr u32 DeafAfter = 40; // packets of the title's sent in vain, between two answers
constexpr auto DeafFor = seconds(30);
constexpr size_t MaxContacts = 256;
constexpr size_t RelaysTried = 3; // the fastest; and any the other player comes through

// The hosted relay is a service for everybody, lent to us: only for want of anything else, and no
// longer than that.
constexpr auto HostedPenalty = seconds(2);
constexpr auto RoomAfter = milliseconds(2500);      // of a first search in vain
constexpr auto RoomAfterLoss = milliseconds(1500);  // once a way that worked is dead: most come back
constexpr auto RoomSpareFor = seconds(20);          // something better has to last this long
constexpr auto RoomUsedFor = seconds(5);
constexpr auto RoomAlone = seconds(10);             // without a word of the other player in it
constexpr seconds RoomRetries[] = {seconds(6),  seconds(6),   seconds(15),
                                  seconds(30), seconds(120), seconds(300)};

constexpr auto RelayInterval = seconds(10); // the relay forgets after 30 s
constexpr auto RelayInUseInterval = seconds(2);
constexpr auto RelayRetry = seconds(2);
constexpr auto RelayAnswerLifetime = seconds(25);
constexpr auto RelayDeadAfter = seconds(5);

constexpr size_t SealedHeader = 1 + 4 + 8 + 4;
constexpr size_t DataHeader = 1 + 4 + 4;
constexpr size_t DataNumber = 2; // sealed, before the title's bytes

long long Ms(Clock::duration d) {
    return std::chrono::duration_cast<milliseconds>(d).count();
}

bool Within(const std::optional<Clock::time_point>& since, Clock::time_point now,
            Clock::duration window) {
    return since && now - *since < window;
}

// One key for each direction, so that both sides can count from the start.
SecretKey DirectionKey(const SecretKey& key, PlayerId from, PlayerId to) {
    std::vector<u8> message{'f', 'z', 'h', ' ', 'p', '2', 'p'};
    Put32(message, from);
    Put32(message, to);
    return HmacSha256(key, message);
}

bool Usable(const Endpoint& e) {
    if (e.Port() == 0) {
        return false;
    }
    if (e.Family() == AF_INET6) {
        const auto& ip = reinterpret_cast<const sockaddr_in6*>(&e.addr)->sin6_addr;
        return !IN6_IS_ADDR_UNSPECIFIED(&ip) && !IN6_IS_ADDR_MULTICAST(&ip);
    }
    if (e.Family() != AF_INET) {
        return false;
    }
    const u32 ip = ntohl(reinterpret_cast<const sockaddr_in*>(&e.addr)->sin_addr.s_addr);
    return ip != 0 && ip != 0xffffffffu && (ip >> 28) != 0xe;
}

} // namespace

Links::Links(LinksConfig config) : config_(std::move(config)) {}
Links::~Links() = default;

void Links::SetSelf(PlayerId id) {
    if (self_ == id) {
        return;
    }
    self_ = id;
    LeaveRooms();
    links_.clear(); // sealed for somebody else
    sessions_.clear();
    relays_.clear();
}

// From the system's own source: a session used twice with a key would be a gift to a listener.
u64 Links::Random() {
    return (static_cast<u64>(random_()) << 32) | random_();
}

Links::Link* Links::Find(PlayerId id) {
    const auto it = links_.find(id);
    return it == links_.end() ? nullptr : &it->second;
}

void Links::SetContact(const Contact& contact, Clock::time_point now) {
    if (contact.id == 0 || contact.id == self_) {
        return;
    }
    Link* link = Find(contact.id);
    const bool fresh = !link;
    if (fresh) {
        if (links_.size() >= MaxContacts) {
            const auto idle = std::ranges::find_if(
                links_, [&](const auto& entry) { return !Wanted(entry.second, now); });
            if (idle == links_.end()) {
                return;
            }
            std::erase_if(sessions_, [&](const auto& s) { return s.second == idle->first; });
            LeaveRoom(idle->first, idle->second, "room for another player");
            links_.erase(idle);
        }
        link = &links_[contact.id];
        link->searching_since = now;
    }
    if (fresh || link->contact.key != contact.key) {
        link->contact.key = contact.key;
        link->seal = Sealer{DirectionKey(contact.key, self_, contact.id)};
        link->unseal = Sealer{DirectionKey(contact.key, contact.id, self_)};
        link->session = Random();
        link->counter = 0;
        link->peer_session.reset();
    }
    link->contact.id = contact.id;
    bool news = false;
    for (const Endpoint& candidate : contact.candidates) {
        if (Usable(candidate) &&
            std::ranges::find(link->contact.candidates, candidate) ==
                link->contact.candidates.end()) {
            news = true;
        }
    }
    link->contact.candidates = contact.candidates;
    for (const Endpoint& candidate : contact.candidates) {
        if (Usable(candidate)) {
            Learn(*link, 0, candidate).offered = true;
        }
    }
    if (news && !link->active) {
        link->searching_since = now;
    }
}

void Links::Open(PlayerId id, Clock::time_point now) {
    Link* const link = Find(id);
    if (!link || link->open) {
        return;
    }
    link->open = true;
    if (!link->active) {
        link->searching_since = now;
    }
}

void Links::Close(PlayerId id, Clock::time_point now) {
    if (Link* const link = Find(id)) {
        link->open = false;
        link->last_used = now; // what the title still has to say gets there
    }
}

bool Links::Wanted(const Link& link, Clock::time_point now) const {
    return link.open || Within(link.last_used, now, UsedFor);
}

bool Links::Busy(const Link& link, Clock::time_point now) const {
    return Within(link.last_busy, now, BusyFor);
}

Links::Path& Links::Learn(Link& link, PlayerId relay, const Endpoint& address) {
    for (const auto& path : link.paths) {
        if (path->relay == relay && (relay != 0 || path->address == address)) {
            return *path;
        }
    }
    if (link.paths.size() >= MaxPaths) {
        // The one that has been silent the longest makes room.
        const auto silent = [&](const std::unique_ptr<Path>& p) {
            return p.get() == link.active || p.get() == link.second || p->offered
                       ? Clock::time_point::max()
                       : p->answered.value_or(Clock::time_point::min());
        };
        const auto oldest = std::ranges::min_element(link.paths, {}, silent);
        const Path* const gone = oldest->get();
        Forget(link, [gone](const Path& p) { return &p == gone; });
    }
    auto path = std::make_unique<Path>();
    path->relay = relay;
    path->address = address;
    link.paths.push_back(std::move(path));
    return *link.paths.back();
}

void Links::Forget(Link& link, const std::function<bool(const Path&)>& which) {
    std::erase_if(link.paths, [&](const std::unique_ptr<Path>& p) {
        if (!which(*p)) {
            return false;
        }
        if (link.active == p.get()) {
            link.active = nullptr;
        }
        if (link.second == p.get()) {
            link.second = nullptr;
        }
        if (link.logged == p.get()) {
            link.logged = nullptr;
        }
        return true;
    });
}

// ---- packets -----------------------------------------------------------------------------------

void Links::SendOn(const Path& path, PlayerId to, std::span<const u8> packet) {
    if (!path.IsRelay()) {
        if (!relay_only_) {
            config_.send(packet, path.address);
        }
        return;
    }
    if (path.IsHosted()) {
        if (Link* const link = Find(to); link && link->room) {
            link->room->Send(packet);
        }
        return;
    }
    const auto relay = relays_.find(path.relay);
    if (relay == relays_.end()) {
        return;
    }
    std::vector<u8> wrapped{static_cast<u8>(PacketKind::Forward)};
    wrapped.reserve(1 + 4 + packet.size());
    Put32(wrapped, to);
    wrapped.insert(wrapped.end(), packet.begin(), packet.end());
    config_.send(wrapped, relay->second.offer.address);
}

void Links::SendProbe(Link& link, Path& path, Clock::time_point now) {
    path.probed = now;
    if (!path.unanswered_since) {
        path.unanswered_since = now;
    }
    const u32 number = link.next_probe++;
    link.probes.push_back({number, now, path.relay, path.address, link.data_sent});
    if (link.probes.size() > MaxProbes) {
        link.probes.pop_front();
    }
    const u32 counter = link.counter++;
    std::vector<u8> packet{static_cast<u8>(PacketKind::Probe)};
    Put32(packet, self_);
    Put64(packet, link.session);
    Put32(packet, counter);
    std::vector<u8> body;
    Put32(body, link.contact.id);
    Put32(body, number);
    Put64(body, link.heard_session);
    if (link.seal.Seal(link.session, counter, body, packet)) {
        SendOn(path, link.contact.id, packet);
    }
}

void Links::SendData(Link& link, std::span<const u8> data) {
    const u32 counter = link.counter++;
    ++link.data_sent;
    std::vector<u8> packet{static_cast<u8>(PacketKind::Data)};
    packet.reserve(DataHeader + DataNumber + data.size() + Sealer::TagSize);
    Put32(packet, static_cast<u32>(link.session));
    Put32(packet, counter);
    std::vector<u8> body;
    body.reserve(DataNumber + data.size());
    Put16(body, link.next_number++);
    body.insert(body.end(), data.begin(), data.end());
    if (!link.seal.Seal(link.session, counter, body, packet)) {
        return;
    }
    SendOn(*link.active, link.contact.id, packet);
    if (link.second) {
        SendOn(*link.second, link.contact.id, packet);
    }
}

bool Links::Send(PlayerId to, std::span<const u8> packet, bool busy, Clock::time_point now) {
    Link* const link = Find(to);
    if (!link) {
        return false;
    }
    // The ways are asked more often from now on.
    needs_tick_ |= !Wanted(*link, now) || (busy && !Busy(*link, now));
    link->last_used = now;
    if (busy) {
        link->last_busy = now;
    }
    if (link->active) {
        SendData(*link, packet);
        return true;
    }
    if (link->waiting.size() >= MaxWaiting) {
        link->waiting.pop_front();
    }
    link->waiting.push_back({now, {packet.begin(), packet.end()}});
    return true;
}

void Links::Flush(Link& link, Clock::time_point now) {
    for (const Waiting& w : std::exchange(link.waiting, {})) {
        if (now - w.at < WaitingFor) {
            SendData(link, w.packet);
        }
    }
}

bool Links::Receive(std::span<const u8> packet, const Endpoint& from, Clock::time_point now) {
    if (packet.empty() || packet[0] < FirstPacketKind || packet[0] > LastPacketKind) {
        return false;
    }
    switch (static_cast<PacketKind>(packet[0])) {
    case PacketKind::Register:
    case PacketKind::Forward:
        service_.Receive(packet, from, now, config_.unix_time ? config_.unix_time() : 0,
                         config_.send);
        break;
    case PacketKind::Registered:
        OnRegistered(packet, from, now);
        break;
    case PacketKind::Forwarded:
        if (const Relay* const relay = RelayFrom(from); relay && packet.size() > 5) {
            Inner(packet.subspan(5), relay->offer.id, from, now);
        }
        break;
    case PacketKind::Punch:
        break;
    default:
        if (!relay_only_) {
            Inner(packet, 0, from, now);
        }
        break;
    }
    return true;
}

bool Links::Inner(std::span<const u8> packet, PlayerId relay, const Endpoint& from,
                  Clock::time_point now) {
    switch (static_cast<PacketKind>(packet[0])) {
    case PacketKind::Probe:
        return OnProbe(packet, relay, from, now);
    case PacketKind::Answer:
        return OnAnswer(packet, relay, from, now);
    case PacketKind::Data:
        return OnData(packet, relay, from, now);
    default:
        return false;
    }
}

bool Links::OnProbe(std::span<const u8> packet, PlayerId relay, const Endpoint& from,
                    Clock::time_point now) {
    if (packet.size() < SealedHeader) {
        return false;
    }
    Link* const link = Find(Get32(packet.data() + 1));
    if (!link) {
        return false;
    }
    const u64 session = Get64(packet.data() + 5);
    const u32 counter = Get32(packet.data() + 13);
    std::vector<u8> body;
    if (!link->unseal.Open(session, counter, packet.first(SealedHeader),
                           packet.subspan(SealedHeader), body) ||
        body.size() < 16 || Get32(body.data()) != self_ || IsOld(*link, session)) {
        return false;
    }
    if (Get64(body.data() + 8) == link->session) {
        Prove(*link, session);
    }
    // One of a session not proven yet is answered all the same: with the answer they can prove
    // theirs.
    if (link->peer_session == session && !link->window.Accept(counter)) {
        return false;
    }
    link->heard_session = session;
    // While a proven session lasts, another one has to prove itself before its word on where to find
    // them counts.
    Path elsewhere;
    elsewhere.relay = relay;
    elsewhere.address = from;
    const bool trusted = !link->peer_session || link->peer_session == session;
    Path& path = trusted ? Learn(*link, relay, from) : elsewhere;
    const u32 answer = link->counter++;
    std::vector<u8> reply{static_cast<u8>(PacketKind::Answer)};
    Put32(reply, self_);
    Put64(reply, link->session);
    Put32(reply, answer);
    std::vector<u8> content(body.begin() + 4, body.begin() + 8);
    Put64(content, session);
    Put32(content, link->data_received);
    if (link->seal.Seal(link->session, answer, content, reply)) {
        SendOn(path, link->contact.id, reply);
    }
    // Their side of the way is open: ours is tried without waiting for its turn.
    if (trusted && Wanted(*link, now) && !path.answered &&
        !(path.probed && now - *path.probed < milliseconds(20))) {
        SendProbe(*link, path, now);
    }
    return true;
}

bool Links::OnAnswer(std::span<const u8> packet, PlayerId relay, const Endpoint& from,
                     Clock::time_point now) {
    if (packet.size() < SealedHeader) {
        return false;
    }
    Link* const link = Find(Get32(packet.data() + 1));
    if (!link) {
        return false;
    }
    const u64 session = Get64(packet.data() + 5);
    const u32 counter = Get32(packet.data() + 13);
    std::vector<u8> body;
    if (!link->unseal.Open(session, counter, packet.first(SealedHeader),
                           packet.subspan(SealedHeader), body) ||
        body.size() < 16 || Get64(body.data() + 4) != link->session || IsOld(*link, session)) {
        return false;
    }
    const auto probe =
        std::ranges::find(link->probes, Get32(body.data()), &SentProbe::number);
    if (probe == link->probes.end()) {
        return false;
    }
    link->heard_session = session;
    Prove(*link, session);
    if (!link->window.Accept(counter)) {
        return false;
    }
    const SentProbe asked = *probe;
    link->probes.erase(probe);
    Path& path = Learn(*link, relay, from);
    if (asked.relay != relay || (relay == 0 && !(asked.address == from))) {
        return true; // it came another way than the question went: that one is asked itself now
    }
    const auto sample = now - asked.at;
    // A way may let the small packets of the asking through and lose the title's: a router with a
    // smaller limit on their size, or a relay that means ill.
    const u32 theirs = Get32(body.data() + 12);
    if (&path == link->active && !link->second) {
        if (link->heard && theirs == link->heard->theirs) {
            if (asked.data_sent - link->heard->sent >= DeafAfter) {
                LOG_WARNING(Lib_Net, "P2P player {}: {} answers but does not carry the game",
                            link->contact.id, Describe(path));
                path.deaf_until = now + DeafFor;
                link->heard.reset();
            }
        } else {
            link->heard = {theirs, asked.data_sent};
        }
    } else {
        link->heard.reset();
    }
    path.rtt = path.rtt ? (*path.rtt * 4 + sample) / 5 : sample;
    path.answered = now;
    path.unanswered_since.reset();
    if (!link->active || path.deaf_until) {
        Choose(*link, now);
    }
    return true;
}

bool Links::IsOld(const Link& link, u64 session) {
    return std::ranges::find(link.old_sessions, session) != link.old_sessions.end();
}

void Links::Prove(Link& link, u64 session) {
    if (link.peer_session == session) {
        return;
    }
    if (link.peer_session) {
        sessions_.erase(static_cast<u32>(*link.peer_session));
        link.old_sessions.push_back(*link.peer_session);
        if (link.old_sessions.size() > MaxOldSessions) {
            link.old_sessions.pop_front();
        }
    }
    link.heard.reset();
    link.peer_session = session;
    link.window.Reset();
    link.in_order = {};
    sessions_[static_cast<u32>(session)] = link.contact.id;
}

bool Links::OnData(std::span<const u8> packet, PlayerId relay, const Endpoint& from,
                   Clock::time_point now) {
    if (packet.size() < DataHeader) {
        return false;
    }
    const auto session = sessions_.find(Get32(packet.data() + 1));
    if (session == sessions_.end()) {
        return false;
    }
    Link* const link = Find(session->second);
    if (!link || !link->peer_session) {
        return false;
    }
    const u32 counter = Get32(packet.data() + 5);
    std::vector<u8> plain;
    if (!link->unseal.Open(*link->peer_session, counter, packet.first(DataHeader),
                           packet.subspan(DataHeader), plain) ||
        plain.size() < DataNumber || !link->window.Accept(counter)) {
        return false;
    }
    link->last_used = now;
    ++link->data_received;
    if (relay == Hosted) {
        link->room_used = now;
    }
    Learn(*link, relay, from); // their router may have changed the port
    const u16 number = Get16(plain.data());
    plain.erase(plain.begin(), plain.begin() + DataNumber);
    std::vector<InOrder::Packet> ready;
    link->in_order.Take(number, std::move(plain), now, ready);
    Deliver(link->contact.id, std::move(ready));
    return true;
}

void Links::Deliver(PlayerId from, std::vector<InOrder::Packet> packets) {
    for (const auto& packet : packets) {
        config_.deliver(packet, from);
    }
}

InOrder::Counts Links::TakeLine(PlayerId id) {
    Link* const link = Find(id);
    return link ? link->in_order.TakeCounts() : InOrder::Counts{};
}

// ---- which way ---------------------------------------------------------------------------------

Clock::duration Links::Patience(const Path& path, Clock::duration base) {
    return base + path.rtt.value_or(Clock::duration{}) * 3 / 2;
}

bool Links::Answers(const Path& path, Clock::duration base, Clock::time_point now) {
    return path.answered && !(path.deaf_until && *path.deaf_until > now) &&
           !(path.unanswered_since && now - *path.unanswered_since > Patience(path, base));
}

Clock::duration Links::Cost(const Path& path) {
    return path.rtt.value_or(seconds(1)) +
           (path.IsHosted()  ? Clock::duration(HostedPenalty)
            : path.IsRelay() ? Clock::duration(RelayPenalty)
                             : Clock::duration{});
}

Clock::duration Links::ProbeInterval(const Link& link, const Path& path,
                                     Clock::time_point now) const {
    const bool busy = Busy(link, now);
    if (path.answered && path.unanswered_since &&
        now - *path.unanswered_since > Patience(path, milliseconds(100))) {
        // Quickly at first; a way that stays silent is left alone, unless it is all there is.
        if (now - *path.unanswered_since < DoubtFast && (busy || &path == link.active)) {
            return DoubtInterval;
        }
        if (link.active && Answers(*link.active, DeadAfter, now)) {
            return busy ? Clock::duration(DeadInterval) : Clock::duration(MissingIdleInterval);
        }
    } else if (path.answered) {
        if (&path == link.active) {
            return busy ? Clock::duration(ActiveInterval) : Clock::duration(ActiveIdleInterval);
        }
        return busy ? Clock::duration(SpareInterval) : Clock::duration(SpareIdleInterval);
    }
    if (link.active && Answers(*link.active, DoubtAfter, now) &&
        now - link.searching_since > FirstMoments) {
        return busy || link.active->IsRelay() ? Clock::duration(MissingInterval)
                                              : Clock::duration(MissingIdleInterval);
    }
    const auto searching = now - link.searching_since;
    return searching < SearchFast   ? Clock::duration(SearchInterval)
           : searching < SearchSlow ? Clock::duration(SearchSlowInterval)
                                    : Clock::duration(SearchIdleInterval);
}

std::string Links::Describe(const Path& path) const {
    const std::string rtt = path.rtt ? fmt::format("{} ms", Ms(*path.rtt)) : std::string{"?"};
    if (!path.IsRelay()) {
        return fmt::format("direct, {} ({})", path.address.Text(), rtt);
    }
    if (path.IsHosted()) {
        return fmt::format("hosted relay, {} ({})", path.address.Text(), rtt);
    }
    const auto relay = relays_.find(path.relay);
    return fmt::format("relay of player {}{} ({})", path.relay,
                       relay == relays_.end() ? "" : ", " + relay->second.offer.address.Text(),
                       rtt);
}

void Links::Use(Link& link, Path* path, const char* reason, Clock::time_point now) {
    const bool first = !link.active;
    link.active = path;
    link.second = nullptr;
    link.heard.reset();
    path->better_since.reset();
    if (first) {
        if (!link.connected_at) {
            link.connected_at = now;
        }
        LOG_INFO(Lib_Net, "P2P player {}: {}, found after {} ms", link.contact.id,
                 Describe(*path), Ms(now - link.searching_since));
        SendProbe(link, *path, now); // it tells them our session is good: what follows is taken
        Flush(link, now);
    } else {
        LOG_INFO(Lib_Net, "P2P player {}: now {} ({})", link.contact.id, Describe(*path), reason);
    }
    if (link.logged != path && config_.on_route) {
        config_.on_route(fmt::format("route to player {}: {} ({})", link.contact.id,
                                     Describe(*path), reason));
    }
    link.logged = path;
}

void Links::Choose(Link& link, Clock::time_point now) {
    Path* best = nullptr;
    for (const auto& path : link.paths) {
        if (path.get() != link.active && Answers(*path, SpareDeadAfter, now) &&
            (!best || Cost(*path) < Cost(*best))) {
            best = path.get();
        }
    }
    link.second = nullptr;
    if (!link.active) {
        if (best) {
            Use(link, best, "the first to answer", now);
        }
        return;
    }
    Path& active = *link.active;
    if (!Answers(active, DoubtAfter, now)) {
        if (now - link.last_trouble > seconds(2)) {
            link.last_trouble = now;
            if (config_.on_trouble) {
                config_.on_trouble();
            }
        }
        if (!Answers(active, DeadAfter, now)) {
            if (best) {
                Use(link, best, "the other stopped answering", now);
            } else if (!Within(link.searching_since, now, SearchFast) &&
                       active.unanswered_since && link.searching_since < *active.unanswered_since) {
                link.searching_since = now; // all of them are asked again, quickly
                LOG_WARNING(Lib_Net, "P2P player {}: no way answers any more", link.contact.id);
            }
        } else {
            link.second = best;
        }
        return;
    }
    const bool better = best && Cost(*best) + Margin < Cost(active);
    for (const auto& path : link.paths) {
        if (!better || path.get() != best) {
            path->better_since.reset();
        }
    }
    if (!better) {
        return;
    }
    if (!best->better_since) {
        best->better_since = now;
    }
    if (now - *best->better_since > SettleTime ||
        (link.connected_at && now - *link.connected_at < FirstMoments)) {
        Use(link, best, "faster", now);
    }
}

std::optional<Links::State> Links::GetState(PlayerId id, Clock::time_point now) const {
    const auto it = links_.find(id);
    if (it == links_.end()) {
        return std::nullopt;
    }
    const Link& link = it->second;
    State state;
    state.relayed = link.active && link.active->IsRelay(); // the last one, if none answers now
    state.hosted = link.active && link.active->IsHosted();
    if (link.active && Answers(*link.active, DeadAfter, now)) {
        state.connected = true;
        state.rtt = link.active->rtt;
        state.route = Describe(*link.active);
    } else {
        state.route = "no way";
        state.searching_since = link.searching_since;
    }
    return state;
}

Clock::time_point Links::Tick(Clock::time_point now) {
    needs_tick_ = false;
    Clock::time_point next = now + seconds(1);
    TickRelays(now, next);
    for (auto& [id, link] : links_) {
        std::vector<InOrder::Packet> ready;
        link.in_order.Expire(now, ready);
        Deliver(id, std::move(ready));
        if (const auto due = link.in_order.Due()) {
            next = std::min(next, *due);
        }
        if (!Wanted(link, now)) {
            // Asked afresh when it is wanted again: a router forgets us in the meantime.
            if (link.active) {
                link.active = link.second = nullptr;
                link.logged = nullptr;
                link.connected_at.reset();
                for (const auto& path : link.paths) {
                    path->answered.reset();
                    path->unanswered_since.reset();
                    path->probed.reset();
                }
            }
            link.searching_since = now;
            link.lost_since.reset();
            LeaveRoom(id, link, "not needed any more");
            continue;
        }
        UpdateRelayPaths(link, now);
        TickRoom(id, link, now, next);
        Choose(link, now);
        for (size_t i = 0; i < link.paths.size(); ++i) {
            Path& path = *link.paths[i];
            if (relay_only_ && !path.IsRelay()) {
                continue;
            }
            const auto due = path.probed ? *path.probed + ProbeInterval(link, path, now) : now;
            if (due <= now) {
                SendProbe(link, path, now);
                next = std::min(next, now + ProbeInterval(link, path, now));
            } else {
                next = std::min(next, due);
            }
        }
        // The moments at which the way in use turns doubtful, then dead.
        if (link.active && link.active->unanswered_since) {
            for (const auto base : {DoubtAfter, DeadAfter}) {
                const auto when = *link.active->unanswered_since + Patience(*link.active, base) +
                                  milliseconds(1);
                if (when > now) {
                    next = std::min(next, when);
                }
            }
        }
    }
    return next;
}

// ---- the room on the hosted relay ----------------------------------------------------------------

void Links::TickRoom(PlayerId id, Link& link, Clock::time_point now, Clock::time_point& next) {
    bool lost = true;
    for (const auto& path : link.paths) {
        const bool answers = Answers(*path, SpareDeadAfter, now);
        if (path->IsHosted()) {
            link.room_good = answers ? now : link.room_good;
            link.rooms_asked = answers ? 0 : link.rooms_asked;
            link.room_worked |= answers;
        } else {
            lost &= !answers;
        }
    }
    if (!lost) {
        link.lost_since.reset();
    } else if (!link.lost_since) {
        link.lost_since = now;
        link.rooms_asked = 0;
    }
    if (!link.room) {
        return;
    }
    // Theirs may be the side that needs it: then their title's packets still come this way.
    if (lost || Within(link.room_used, now, RoomUsedFor)) {
        link.spare_since.reset();
    } else if (!link.spare_since) {
        link.spare_since = now;
    } else if (now - *link.spare_since > RoomSpareFor && link.active && !link.active->IsHosted()) {
        LeaveRoom(id, link, "there is a better way");
        return;
    }
    next = std::min(next, link.room->Tick(now));
    if (link.room->Closed()) {
        LOG_WARNING(Lib_Net, "P2P player {}: the room on the hosted relay is gone, {}", id,
                    link.room->Reason());
        if (link.room_worked) {
            link.room_asked.reset(); // another at once
        }
        LeaveRoom(id, link, nullptr);
        return;
    }
    if (now - link.room_good > RoomAlone) { // they may have been told of another, or of none
        LeaveRoom(id, link, "the other player is not there");
        return;
    }
    if (const bool open = link.room->Open(); std::exchange(link.room_open, open) != open) {
        LOG_INFO(Lib_Net, "P2P player {}: {} the room on the hosted relay", id,
                 open ? "is in" : "left");
        if (open) {
            Learn(link, Hosted, link.room->Offer().relay).offered = true;
        }
    }
}

void Links::LeaveRoom(PlayerId id, Link& link, const char* why) {
    if (!link.room) {
        return;
    }
    if (why) {
        LOG_INFO(Lib_Net, "P2P player {}: leaving the room on the hosted relay, {}", id, why);
    }
    link.room->Leave();
    link.room.reset();
    link.room_open = false;
    link.spare_since.reset();
    link.room_used.reset();
    link.room_worked = false;
    config_.close_room(id);
    Forget(link, [](const Path& path) { return path.IsHosted(); });
}

void Links::LeaveRooms() {
    for (auto& [id, link] : links_) {
        LeaveRoom(id, link, "the game ends or changes account");
    }
}

std::vector<Links::WantedRoom> Links::TakeWantedRooms(Clock::time_point now) {
    std::vector<WantedRoom> wanted;
    if (!config_.open_room) {
        return wanted;
    }
    for (auto& [id, link] : links_) {
        if (!Wanted(link, now) || !link.lost_since || link.room) {
            continue;
        }
        const auto after = link.connected_at ? Clock::duration(RoomAfterLoss) : RoomAfter;
        const Clock::duration retry = RoomRetries[std::min<size_t>(
            std::max(link.rooms_asked - 1, 0), std::size(RoomRetries) - 1)];
        if (now - *link.lost_since < after || Within(link.room_asked, now, retry)) {
            continue;
        }
        link.room_asked = now;
        ++link.rooms_asked;
        wanted.push_back({id, link.last_room});
    }
    return wanted;
}

void Links::SetRoom(PlayerId id, const RoomOffer& offer, Clock::time_point now) {
    Link* const link = Find(id);
    if (!link || !Wanted(*link, now) || !config_.open_room || !Usable(offer) ||
        (link->room && link->room->Offer().name == offer.name)) {
        return;
    }
    LeaveRoom(id, *link, "there is a newer one");
    LOG_INFO(Lib_Net, "P2P player {}: a room on the hosted relay at {}", id, offer.relay.Text());
    config_.open_room(id, offer.relay);
    link->last_room = offer.name;
    link->room_good = now;
    // .NET's clock: tenths of a microsecond since the year 1.
    const s64 ticks = 621'355'968'000'000'000 +
                      std::chrono::duration_cast<std::chrono::microseconds>(
                          std::chrono::system_clock::now().time_since_epoch())
                              .count() *
                          10;
    link->room = std::make_unique<Room>(
        offer, ticks,
        Room::Callbacks{
            .send = [this, id](std::span<const u8> packet) { config_.send_room(id, packet); },
            .deliver =
                [this, id](std::span<const u8> packet) {
                    const Link* const from = Find(id);
                    return from && from->room && !packet.empty() &&
                           Inner(packet, Hosted, from->room->Offer().relay, room_now_);
                }});
    needs_tick_ = true;
}

void Links::ReceiveRoom(PlayerId id, std::span<const u8> packet, Clock::time_point now) {
    if (Link* const link = Find(id); link && link->room) {
        room_now_ = now;
        link->room->Receive(packet, now);
    }
}

// ---- relays ------------------------------------------------------------------------------------

void Links::ServeRelay(const std::optional<SecretKey>& key) {
    service_.Serve(key);
}

void Links::Punch(const Endpoint& to) {
    if (Usable(to) && service_.Serving()) {
        const u8 packet = static_cast<u8>(PacketKind::Punch);
        config_.send({&packet, 1}, to);
    }
}

Links::Relay* Links::RelayFrom(const Endpoint& address) {
    for (auto& [id, relay] : relays_) {
        if (relay.offer.address == address) {
            return &relay;
        }
    }
    return nullptr;
}

bool Links::RelayUsable(const Relay& relay, Clock::time_point now) const {
    return !relay.busy && Within(relay.answered, now, RelayAnswerLifetime) &&
           !(relay.unanswered_since && now - *relay.unanswered_since > RelayDeadAfter);
}

std::vector<PlayerId> Links::ReachableRelays(Clock::time_point now) const {
    std::vector<PlayerId> reachable;
    for (const auto& [id, relay] : relays_) {
        if (Within(relay.answered, now, RelayAnswerLifetime)) {
            reachable.push_back(id);
        }
    }
    return reachable;
}

void Links::SetRelays(const std::vector<RelayOffer>& offers, Clock::time_point now) {
    for (auto& [id, relay] : relays_) {
        relay.listed = false;
    }
    for (const RelayOffer& offer : offers) {
        if (offer.id == 0 || offer.id == self_ || !Usable(offer.address)) {
            continue;
        }
        Relay& relay = relays_[offer.id];
        if (!(relay.offer.address == offer.address)) {
            relay = Relay{};
            relay.next = now;
        }
        relay.offer = offer;
        relay.listed = true;
    }
}

void Links::TickRelays(Clock::time_point now, Clock::time_point& next) {
    const auto in_use = [&](PlayerId id) {
        return std::ranges::any_of(links_, [&](const auto& entry) {
            const Link& link = entry.second;
            return Wanted(link, now) && link.active && link.active->relay == id;
        });
    };
    for (auto it = relays_.begin(); it != relays_.end();) {
        Relay& relay = it->second;
        const bool used = in_use(it->first);
        // The list comes up short right after the server restarts, until everybody is back.
        if (!relay.listed && !(used && RelayUsable(relay, now))) {
            for (auto& [_, link] : links_) {
                Forget(link, [&](const Path& p) { return p.relay == it->first; });
            }
            it = relays_.erase(it);
            continue;
        }
        if (now >= relay.next) {
            relay.token = random_();
            relay.asked = now;
            if (!relay.unanswered_since) {
                relay.unanswered_since = now;
            }
            relay.next = now + RelayRetry; // put off by the answer
            std::vector<u8> packet{static_cast<u8>(PacketKind::Register)};
            Put32(packet, self_);
            Put32(packet, relay.offer.expires);
            packet.insert(packet.end(), relay.offer.ticket.begin(), relay.offer.ticket.end());
            Put32(packet, relay.token);
            config_.send(packet, relay.offer.address);
        } else if (used && relay.asked) {
            relay.next = std::min(relay.next, *relay.asked + RelayInUseInterval);
        }
        next = std::min(next, relay.next);
        ++it;
    }
}

void Links::OnRegistered(std::span<const u8> packet, const Endpoint& from, Clock::time_point now) {
    Relay* const relay = RelayFrom(from);
    if (!relay || packet.size() < 6 || !relay->asked || Get32(packet.data() + 1) != relay->token) {
        return;
    }
    const auto sample = now - *relay->asked;
    relay->rtt = relay->rtt ? (*relay->rtt * 3 + sample) / 4 : sample;
    relay->answered = now;
    relay->unanswered_since.reset();
    relay->busy = packet[5] != 1;
    relay->next = *relay->asked + RelayInterval;
    if (!relay->announced) {
        relay->announced = true;
        LOG_INFO(Lib_Net, "P2P relay of player {} at {}: {}, {} ms", relay->offer.id, from.Text(),
                 relay->busy ? "busy" : "answers", Ms(*relay->rtt));
    }
}

void Links::UpdateRelayPaths(Link& link, Clock::time_point now) {
    std::vector<const Relay*> usable;
    for (const auto& [id, relay] : relays_) {
        if (id != link.contact.id && RelayUsable(relay, now)) { // a relay does not lead to itself
            usable.push_back(&relay);
        }
    }
    std::ranges::sort(usable, {}, [](const Relay* r) { return *r->rtt; });
    size_t known = 0;
    for (const auto& path : link.paths) {
        known += path->IsRelay() ? 1 : 0;
    }
    for (size_t i = 0; i < usable.size() && i < RelaysTried && known < 2 * RelaysTried; ++i) {
        const size_t before = link.paths.size();
        Learn(link, usable[i]->offer.id, {});
        known += link.paths.size() > before ? 1 : 0;
    }
}

} // namespace Core::Net::P2P
