// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <bit>
#include <cstring>
#include <ctime>
#include <iterator>
#include <string>
#include <tuple>
#include <fmt/format.h>

#include "common/logging/log.h"
#include "common/time_of_day.h"
#include "core/net/p2p_transport.h"

#ifndef _WIN32
#include <arpa/inet.h>
#include <netinet/in.h>
#endif

namespace Core::Net::P2P {

struct DatagramBinding {
    struct Packet {
        std::vector<u8> payload;
        Endpoint from;
        u16 src_vport;
        Clock::time_point arrived;
    };
    u16 vport = 0;
    // Of what follows. Taken after the transport's, which reading does not need.
    std::mutex mutex;
    std::shared_ptr<Readiness> readiness;
    std::optional<std::pair<Endpoint, u16>> peer; // set by SetPeer
    std::deque<Packet> queue;
    size_t bytes = 0;
    size_t capacity = 0;
    ReceiveStats total;
    ReceiveStats recent; // since the last report

    void NoteWait(Clock::duration wait) {
        total.longest_wait = std::max(total.longest_wait, wait);
        recent.longest_wait = std::max(recent.longest_wait, wait);
    }
};

struct Connection {
    ConnectionKey key;
    Protection protection;
    std::unique_ptr<TcpConnection> tcp;
    std::shared_ptr<Readiness> readiness;
    std::weak_ptr<ListenerState> listener; // during handshake
    bool pending_accept = false;           // not in accept queue yet
    bool released = true;                  // no socket owns it
    u32 reported_retransmissions = 0;
};

struct ListenerState {
    u16 vport = 0;
    int backlog = 1;
    Protection protection;
    std::shared_ptr<Readiness> readiness;
    std::deque<std::shared_ptr<Connection>> accept_queue;
    int half_open = 0;
    bool closed = false;
};

namespace {

constexpr size_t MaxPlainQueue = 8;
constexpr size_t MaxPlainPeers = 2;
constexpr size_t MaxQueuedDatagrams = 16384; // tiny ones would cost far more than their bytes
// IPv4's 4, or 6; the address; the port.
constexpr std::array<u8, 4> TestNetMagic{'S', 'I', 'M', '1'};
constexpr size_t TestNetHeader = TestNetMagic.size() + 1 + 16 + 2;

constexpr auto TrafficReportInterval = std::chrono::seconds(10);

long long Milliseconds(Clock::duration d) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(d).count();
}

using Common::TimeOfDay;

std::vector<u8> WrapTestNet(std::span<const u8> packet, const Endpoint& to) {
    std::vector<u8> out(TestNetHeader);
    std::ranges::copy(TestNetMagic, out.begin());
    if (to.Family() == AF_INET6) {
        const auto* in6 = reinterpret_cast<const sockaddr_in6*>(&to.addr);
        out[4] = 6;
        std::memcpy(out.data() + 5, &in6->sin6_addr, 16);
        std::memcpy(out.data() + 21, &in6->sin6_port, 2);
    } else {
        const auto* in = reinterpret_cast<const sockaddr_in*>(&to.addr);
        out[4] = 4;
        std::memcpy(out.data() + 5, &in->sin_addr, 4);
        std::memcpy(out.data() + 21, &in->sin_port, 2);
    }
    out.insert(out.end(), packet.begin(), packet.end());
    return out;
}

std::optional<Endpoint> UnwrapTestNet(std::span<const u8> packet) {
    if (packet.size() < TestNetHeader ||
        !std::equal(TestNetMagic.begin(), TestNetMagic.end(), packet.begin())) {
        return std::nullopt;
    }
    Endpoint from;
    if (packet[4] == 6) {
        auto* in6 = reinterpret_cast<sockaddr_in6*>(&from.addr);
        in6->sin6_family = AF_INET6;
        std::memcpy(&in6->sin6_addr, packet.data() + 5, 16);
        std::memcpy(&in6->sin6_port, packet.data() + 21, 2);
    } else {
        auto* in = reinterpret_cast<sockaddr_in*>(&from.addr);
        in->sin_family = AF_INET;
        std::memcpy(&in->sin_addr, packet.data() + 5, 4);
        std::memcpy(&in->sin_port, packet.data() + 21, 2);
    }
    return from;
}

} // namespace

bool ConnectionKey::operator<(const ConnectionKey& other) const {
    if (!(peer == other.peer)) {
        return peer < other.peer;
    }
    return std::tie(peer_vport, local_vport) < std::tie(other.peer_vport, other.local_vport);
}

void ReadinessFlag::Set(bool ready) {
    if (ready == ready_) {
        return;
    }
    ready_ = ready;
    if (ready) {
        wake_.Signal();
    } else {
        wake_.Drain();
    }
}

Transport::Transport(int family, std::unique_ptr<Codec> codec, const TransportConfig& config)
    : family_(family), codec_(std::move(codec)), config_(config),
      links_({.send = [this](std::span<const u8> packet,
                             const Endpoint& to) { SendDirect(packet, to); },
              .deliver =
                  [this](std::span<const u8> packet, PlayerId from) {
                      HandlePacket(packet, VirtualAddress(from), Clock::now());
                  },
              .on_route = config.on_route,
              .on_trouble = config.on_trouble,
              .unix_time = [] { return static_cast<u32>(std::time(nullptr)); },
              .open_room = [this](PlayerId id, const Endpoint& relay) { OpenRoom(id, relay); },
              .send_room = [this](PlayerId id,
                                  std::span<const u8> packet) { SendRoom(id, packet); },
              .close_room = [this](PlayerId id) { CloseRoom(id); }}),
      signaling_(std::max<size_t>(config.signaling_channels, 1)),
      iss_state_(static_cast<u64>(Clock::now().time_since_epoch().count()) ^
                 reinterpret_cast<uintptr_t>(this)),
      receive_buffer_(65536) {}

std::shared_ptr<Transport> Transport::Create(int family, const Endpoint& bind_address,
                                             std::unique_ptr<Codec> codec,
                                             const TransportConfig& config, Error* error) {
    std::shared_ptr<Transport> t(new Transport(family, std::move(codec), config));
    if (!t->kick_.Valid()) {
        *error = Error::NoBufs;
        return nullptr;
    }
    t->socket_ = Host::CreateSocket(family, SOCK_DGRAM, 0, error);
    if (t->socket_ == Host::InvalidSocket) {
        return nullptr;
    }
    // Exclusive port. Nobody else should get the port we advertise.
    if ((*error = Host::PrepareBind(t->socket_, false, false)) != Error::Ok ||
        (*error = Host::Bind(t->socket_, bind_address.Sockaddr(), bind_address.Length())) !=
            Error::Ok) {
        return nullptr;
    }
    t->bound_address_ = bind_address;
    const int buffer = 1 << 20; // absorb bursts
    setsockopt(t->socket_, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char*>(&buffer),
               sizeof(buffer));
    sockaddr_storage actual{};
    socklen_t actual_len = sizeof(actual);
    getsockname(t->socket_, reinterpret_cast<sockaddr*>(&actual), &actual_len);
    t->bound_port_ =
        Endpoint::FromSockaddr(reinterpret_cast<sockaddr*>(&actual), actual_len).Port();
    if (config.ipv6 && family == AF_INET && !config.test_net) {
        const auto* in = reinterpret_cast<const sockaddr_in*>(&bind_address.addr);
        t->OpenIPv6((ntohl(in->sin_addr.s_addr) >> 24) == 127);
    }
    t->thread_ = std::thread([raw = t.get()] { raw->ThreadMain(); });
    *error = Error::Ok;
    return t;
}

// Players without IPv6 lose nothing if this fails.
void Transport::OpenIPv6(bool loopback) {
    Error error;
    const Host::NativeSocket socket = Host::CreateSocket(AF_INET6, SOCK_DGRAM, 0, &error);
    if (socket == Host::InvalidSocket) {
        return;
    }
    const int only = 1;
    setsockopt(socket, IPPROTO_IPV6, IPV6_V6ONLY, reinterpret_cast<const char*>(&only),
               sizeof(only));
    sockaddr_in6 address{};
    address.sin6_family = AF_INET6;
    address.sin6_port = htons(bound_port_);
    address.sin6_addr = loopback ? in6addr_loopback : in6addr_any;
    if (!kick6_.Valid() || Host::PrepareBind(socket, false, false) != Error::Ok ||
        Host::Bind(socket, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) !=
            Error::Ok) {
        Host::CloseSocket(socket);
        LOG_INFO(Lib_Net, "P2P: no IPv6 on UDP port {}", bound_port_);
        return;
    }
    socket6_ = socket;
    thread6_ = std::thread([this] { ThreadMain6(); });
}

Transport::~Transport() {
    std::vector<std::unique_ptr<RoomSocket>> rooms;
    {
        std::scoped_lock lock{mutex_};
        links_.LeaveRooms();
        rooms = std::move(closed_rooms_);
    }
    rooms.clear();
    stop_.store(true);
    kick_.Signal();
    kick6_.Signal();
    for (std::thread* thread : {&thread_, &thread6_}) {
        if (thread->joinable()) {
            thread->join();
        }
    }
    for (const Host::NativeSocket socket : {socket_, socket6_}) { // the threads are stopped by now
        if (socket != Host::InvalidSocket) {
            Host::CloseSocket(socket);
        }
    }
}

void Transport::SetOutgoingLossForTesting(double probability) {
    std::scoped_lock lock{mutex_};
    loss_for_testing_ = probability;
}

std::shared_ptr<DatagramSocket> Transport::CreateDatagram() {
    return std::shared_ptr<DatagramSocket>(new DatagramSocket(shared_from_this()));
}

std::shared_ptr<StreamSocket> Transport::CreateStream() {
    return std::shared_ptr<StreamSocket>(new StreamSocket(shared_from_this(), nullptr));
}

Error Transport::SendSignaling(std::span<const u8> data, const Endpoint& to) {
    std::scoped_lock lock{mutex_};
    return SendPacket(codec_->EncodeSignaling(data, to), to, false);
}

bool Transport::RecvSignaling(size_t channel, std::vector<u8>* data, Endpoint* from) {
    std::scoped_lock lock{mutex_};
    if (channel >= signaling_.size() || signaling_[channel].empty()) {
        return false;
    }
    auto& queue = signaling_[channel];
    *data = std::move(queue.front().first);
    *from = queue.front().second;
    queue.pop_front();
    return true;
}

Error Transport::SendPlain(std::span<const u8> data, const Endpoint& to) {
    std::scoped_lock lock{mutex_};
    if (std::ranges::find(plain_peers_, to) == plain_peers_.end()) {
        if (plain_peers_.size() == MaxPlainPeers) {
            plain_peers_.erase(plain_peers_.begin());
        }
        plain_peers_.push_back(to);
    }
    return SendDirect(data, to);
}

bool Transport::RecvPlain(std::vector<u8>* data) {
    std::scoped_lock lock{mutex_};
    if (plain_.empty()) {
        return false;
    }
    *data = std::move(plain_.front());
    plain_.pop_front();
    return true;
}

void Transport::ThreadMain() {
    while (!stop_.load()) {
        std::optional<Clock::time_point> deadline;
        {
            std::scoped_lock lock{mutex_};
            deadline = EarliestDeadline();
            sleeping_until_ = deadline.value_or(Clock::time_point::max());
        }
        const auto result = Host::WaitOne(socket_, Host::Readable, kick_, deadline);
        if (stop_.load()) {
            return;
        }
        if (result == Host::WaitResult::Woken) {
            kick_.Drain();
        }

        std::vector<std::unique_ptr<RoomSocket>> closed; // waited for without the lock
        {
            std::scoped_lock lock{mutex_};
            sleeping_until_ = Clock::time_point::min();
            const auto now = Clock::now();
            ReceiveAll(socket_, now, [&](std::span<const u8> packet, const Endpoint& from) {
                OnReceive(packet, from, now);
            });
            RunTimers(now);
            closed = std::exchange(closed_rooms_, {});
        }
    }
}

// The IPv6 socket's packets; the other thread keeps the time.
void Transport::ThreadMain6() {
    while (!stop_.load()) {
        const auto result = Host::WaitOne(socket6_, Host::Readable, kick6_, std::nullopt);
        if (stop_.load()) {
            return;
        }
        if (result == Host::WaitResult::Woken) {
            kick6_.Drain();
        }
        std::scoped_lock lock{mutex_};
        const auto now = Clock::now();
        ReceiveAll(socket6_, now, [&](std::span<const u8> packet, const Endpoint& from) {
            OnReceive(packet, from, now);
        });
        KickLinks();
    }
}

// ---- rooms on the hosted relay -------------------------------------------------------------------

Transport::RoomSocket::~RoomSocket() {
    stop.store(true);
    wake.Signal();
    if (thread.joinable()) {
        thread.join();
    }
    if (socket != Host::InvalidSocket) {
        Host::CloseSocket(socket);
    }
}

void Transport::OpenRoom(PlayerId id, const Endpoint& relay) {
    CloseRoom(id);
    auto room = std::make_unique<RoomSocket>();
    room->relay = relay;
    const int family = config_.test_net ? family_ : relay.Family();
    Error error;
    room->socket = Host::CreateSocket(family, SOCK_DGRAM, 0, &error);
    Endpoint any; // the first packet sent chooses the port
    if (config_.test_net) {
        any = bound_address_; // the simulated internet goes by it
        reinterpret_cast<sockaddr_in*>(&any.addr)->sin_port = 0;
    } else {
        any.addr.ss_family = static_cast<decltype(any.addr.ss_family)>(family);
    }
    if (room->socket == Host::InvalidSocket || !room->wake.Valid() ||
        Host::PrepareBind(room->socket, false, false) != Error::Ok ||
        Host::Bind(room->socket, any.Sockaddr(), any.Length()) != Error::Ok) {
        LOG_ERROR(Lib_Net, "P2P: no socket for a room on the hosted relay");
        return; // nobody answers, and it is given up
    }
    RoomSocket& ref = *room;
    room->thread = std::thread([this, id, &ref] { RoomMain(id, ref); });
    rooms_[id] = std::move(room);
}

void Transport::CloseRoom(PlayerId id) {
    if (const auto it = rooms_.find(id); it != rooms_.end()) {
        it->second->stop.store(true);
        it->second->wake.Signal();
        closed_rooms_.push_back(std::move(it->second));
        rooms_.erase(it);
        kick_.Signal();
    }
}

void Transport::RoomMain(PlayerId id, RoomSocket& room) {
    while (!room.stop.load()) {
        const auto result = Host::WaitOne(room.socket, Host::Readable, room.wake, std::nullopt);
        if (result == Host::WaitResult::Woken) {
            room.wake.Drain();
        }
        std::scoped_lock lock{mutex_};
        if (room.stop.load()) {
            return;
        }
        const auto now = Clock::now();
        ReceiveAll(room.socket, now, [&](std::span<const u8> packet, const Endpoint& from) {
            if (from == room.relay) {
                links_.ReceiveRoom(id, packet, now);
            }
        });
        KickLinks();
    }
}

void Transport::SendRoom(PlayerId id, std::span<const u8> packet) {
    if (const auto it = rooms_.find(id); it != rooms_.end()) {
        SendFrom(it->second->socket, packet, it->second->relay);
    }
}

std::vector<Links::WantedRoom> Transport::TakeWantedRooms() {
    std::scoped_lock lock{mutex_};
    return links_.TakeWantedRooms(Clock::now());
}

void Transport::SetRoom(PlayerId id, const RoomOffer& offer) {
    std::scoped_lock lock{mutex_};
    links_.SetRoom(id, offer, Clock::now());
    KickLinks();
}

void Transport::LeaveRooms() {
    std::scoped_lock lock{mutex_};
    links_.LeaveRooms();
}

void Transport::ReceiveAll(Host::NativeSocket socket, Clock::time_point now,
                           const std::function<void(std::span<const u8>, const Endpoint&)>& take) {
    for (int i = 0; i < 1024; ++i) { // don't starve timers
        sockaddr_storage address{};
        socklen_t address_len = sizeof(address);
        const auto r = Host::RecvFrom(socket, receive_buffer_.data(), receive_buffer_.size(), 0,
                                      reinterpret_cast<sockaddr*>(&address), &address_len);
        if (r.error != Error::Ok) {
            break;
        }
        std::span<const u8> packet{receive_buffer_.data(), static_cast<size_t>(r.value)};
        auto from = Endpoint::FromSockaddr(reinterpret_cast<sockaddr*>(&address), address_len);
        if (config_.test_net) {
            const auto source = UnwrapTestNet(packet);
            if (!source) {
                continue;
            }
            from = *source;
            packet = packet.subspan(TestNetHeader);
        }
        take(packet, from);
        links_due_ = Clock::time_point::min();
    }
}

std::optional<Clock::time_point> Transport::EarliestDeadline() const {
    std::optional<Clock::time_point> earliest = links_due_;
    for (const auto& [_, connection] : connections_) {
        const auto d = connection->tcp->NextDeadline();
        if (d && (!earliest || *d < *earliest)) {
            earliest = d;
        }
    }
    if (!traffic_.empty() && (!earliest || traffic_report_ < *earliest)) {
        earliest = traffic_report_;
    }
    if (!delayed_.empty() && (!earliest || delayed_.front().due < *earliest)) {
        earliest = delayed_.front().due;
    }
    return earliest;
}

void Transport::RunTimers(Clock::time_point now) {
    SendDelayed(Clock::now());
    if (now >= links_due_) {
        links_due_ = links_.Tick(now);
    }
    if (!traffic_.empty() && now >= traffic_report_) {
        ReportTraffic(now);
    }
    std::vector<std::shared_ptr<Connection>> due;
    for (const auto& [_, connection] : connections_) {
        if (const auto d = connection->tcp->NextDeadline(); d && *d <= now) {
            due.push_back(connection);
        }
    }
    for (const auto& connection : due) {
        connection->tcp->OnTimer(now);
        Update(connection);
    }
}

Transport::PeerTraffic& Transport::Traffic(const Endpoint& peer, Clock::time_point now) {
    if (traffic_.empty()) {
        traffic_since_ = now;
        traffic_report_ = now + TrafficReportInterval;
        if (traffic_report_ < sleeping_until_) {
            sleeping_until_ = traffic_report_;
            kick_.Signal();
        }
    }
    return traffic_[peer];
}

void Transport::CountReceived(const Endpoint& from, size_t bytes, Clock::time_point now) {
    PeerTraffic& t = Traffic(from, now);
    ++t.received_packets;
    t.received_bytes += bytes;
    if (t.last_received) {
        t.longest_gap = std::max(t.longest_gap, now - *t.last_received);
    }
    t.last_received = now;
}

void Transport::CountSent(const Endpoint& to, size_t bytes) {
    PeerTraffic& t = Traffic(to, Clock::now());
    ++t.sent_packets;
    t.sent_bytes += bytes;
}

void Transport::NoteSignalingRtt(const Endpoint& peer, Clock::duration rtt) {
    std::scoped_lock lock{mutex_};
    const auto it = traffic_.find(peer);
    if (it == traffic_.end()) {
        return; // no game traffic with this peer
    }
    it->second.rtt_total += rtt;
    it->second.rtt_max = std::max(it->second.rtt_max, rtt);
    ++it->second.rtt_samples;
}

std::string Transport::RouteName(const Endpoint& peer) const {
    const auto id = PlayerAt(peer);
    const auto state = id ? links_.GetState(*id, Clock::now()) : std::nullopt;
    return state ? state->route : "direct";
}

void Transport::ReportTraffic(Clock::time_point now) {
    for (auto& [key, connection] : connections_) {
        const u32 total = connection->tcp->Retransmissions();
        if (total == connection->reported_retransmissions) {
            continue;
        }
        if (const auto it = traffic_.find(key.peer); it != traffic_.end()) {
            it->second.retransmissions += total - connection->reported_retransmissions;
        }
        connection->reported_retransmissions = total;
    }
    const std::string time = TimeOfDay();
    for (auto it = traffic_.begin(); it != traffic_.end();) {
        PeerTraffic& t = it->second;
        if (t.sent_packets == 0 && t.received_packets == 0) {
            it = traffic_.erase(it);
            continue;
        }
        // A peer that went silent has its silence so far counted as the current gap.
        std::string gap = "nothing received yet";
        if (t.last_received) {
            gap = fmt::format("longest gap between received packets {} ms",
                              Milliseconds(std::max(t.longest_gap, now - *t.last_received)));
        }
        std::string rtt = "no signaling rtt";
        if (t.rtt_samples != 0) {
            rtt = fmt::format("signaling rtt {} ms (max {} ms, {} samples)",
                              Milliseconds(t.rtt_total / t.rtt_samples), Milliseconds(t.rtt_max),
                              t.rtt_samples);
        }
        const auto id = PlayerAt(it->first);
        const InOrder::Counts line = id ? links_.TakeLine(*id) : InOrder::Counts{};
        LOG_INFO(Lib_Net,
                 "{} P2P peer {} ({}): sent {} packets / {} bytes, received {} / {}, {}, {}, "
                 "{} datagrams dropped unread, {} stream retransmissions, over {} ms; on the way "
                 "{} lost, {} put back in order, {} too late for it",
                 time, it->first.Text(), RouteName(it->first), t.sent_packets, t.sent_bytes,
                 t.received_packets, t.received_bytes, gap, rtt, t.dropped, t.retransmissions,
                 Milliseconds(now - traffic_since_), line.missing, line.put_right, line.late);
        t = PeerTraffic{.last_received = t.last_received};
        ++it;
    }
    ReportQueues(now, time);
    traffic_since_ = now;
    traffic_report_ = now + TrafficReportInterval;
}

void Transport::ReportQueues(Clock::time_point now, const std::string& time) {
    for (auto& [vport, binding] : datagram_bindings_) {
        std::scoped_lock lock{binding->mutex};
        if (!binding->queue.empty()) {
            binding->NoteWait(now - binding->queue.front().arrived);
        }
        const ReceiveStats& r = binding->recent;
        if (r.peak_bytes != 0 || r.dropped != 0) {
            LOG_INFO(Lib_Net,
                     "{} P2P port {}: receive queue held up to {} of {} bytes, {} datagrams / {} "
                     "bytes dropped, longest wait to be read {} ms",
                     time, vport, r.peak_bytes, binding->capacity, r.dropped,
                     r.dropped_bytes, Milliseconds(r.longest_wait));
        }
        binding->recent = {};
    }
    const auto list = [](const std::map<u16, u64>& counts) {
        std::string text;
        for (const auto& [vport, count] : counts) {
            fmt::format_to(std::back_inserter(text), "{}{} to port {}", text.empty() ? "" : ", ",
                           count, vport);
        }
        return text;
    };
    if (!unbound_.empty()) {
        LOG_INFO(Lib_Net, "{} P2P datagrams with no socket to take them: {}", time, list(unbound_));
        unbound_.clear();
    }
    if (!foreign_.empty()) {
        LOG_INFO(Lib_Net, "{} P2P datagrams from another peer than the socket's: {}", time,
                 list(foreign_));
        foreign_.clear();
    }
    if (signaling_dropped_ != 0) {
        LOG_WARNING(Lib_Net, "{} P2P signaling packets dropped unread: {}", time,
                    signaling_dropped_);
        signaling_dropped_ = 0;
    }
}

void Transport::Reschedule(const Connection& connection) {
    if (const auto d = connection.tcp->NextDeadline(); d && *d < sleeping_until_) {
        sleeping_until_ = *d;
        kick_.Signal();
    }
}

Error Transport::SendPacket(std::span<const u8> packet, const Endpoint& to, bool busy) {
    if (loss_for_testing_ > 0) {
        loss_rng_ ^= loss_rng_ << 13;
        loss_rng_ ^= loss_rng_ >> 7;
        loss_rng_ ^= loss_rng_ << 17;
        if (static_cast<double>(loss_rng_ >> 11) / static_cast<double>(1ull << 53) <
            loss_for_testing_) {
            return Error::Ok;
        }
    }
    if (const auto id = PlayerAt(to); id && links_.HasContact(*id)) {
        links_.Send(*id, packet, busy, Clock::now());
        if (links_.NeedsTick()) {
            KickLinks();
        }
        return Error::Ok;
    }
    if (config_.only_players && !(server_ && *server_ == to)) {
        return Error::Ok; // nobody we know: lost, as it would be on the way
    }
    return SendDirect(packet, to);
}

void Transport::SetOutgoingDelayForTesting(Clock::duration delay, Clock::duration jitter) {
    std::scoped_lock lock{mutex_};
    delay_for_testing_ = delay;
    jitter_for_testing_ = jitter;
}

Error Transport::SendDirect(std::span<const u8> packet, const Endpoint& to) {
    if (delay_for_testing_ <= Clock::duration{} && jitter_for_testing_ <= Clock::duration{}) {
        return SendNow(packet, to);
    }
    auto due = Clock::now() + delay_for_testing_;
    if (jitter_for_testing_ > Clock::duration{}) {
        loss_rng_ ^= loss_rng_ << 13;
        loss_rng_ ^= loss_rng_ >> 7;
        loss_rng_ ^= loss_rng_ << 17;
        due += Clock::duration{static_cast<Clock::rep>(
            loss_rng_ % static_cast<u64>(jitter_for_testing_.count() + 1))};
    }
    const auto after = std::ranges::upper_bound(delayed_, due, {}, &DelayedPacket::due);
    delayed_.insert(after, {due, {packet.begin(), packet.end()}, to});
    if (due < sleeping_until_) {
        sleeping_until_ = due;
        kick_.Signal();
    }
    return Error::Ok;
}

void Transport::SendDelayed(Clock::time_point now) {
    while (!delayed_.empty() && delayed_.front().due <= now) {
        SendNow(delayed_.front().packet, delayed_.front().to);
        delayed_.pop_front();
    }
}

Error Transport::SendNow(std::span<const u8> packet, const Endpoint& to) {
    return SendFrom(config_.test_net || to.Family() == family_ ? socket_ : socket6_, packet, to);
}

Error Transport::SendFrom(Host::NativeSocket socket, std::span<const u8> packet,
                          const Endpoint& to) {
    if (socket == Host::InvalidSocket) {
        return Error::Ok;
    }
    if (config_.test_net) {
        const std::vector<u8> wrapped = WrapTestNet(packet, to);
        return Host::SendTo(socket, wrapped.data(), wrapped.size(), 0,
                            config_.test_net->Sockaddr(), config_.test_net->Length())
            .error;
    }
    return Host::SendTo(socket, packet.data(), packet.size(), 0, to.Sockaddr(), to.Length()).error;
}

void Transport::KickLinks() {
    links_due_ = Clock::time_point::min();
    sleeping_until_ = Clock::time_point::min();
    kick_.Signal();
}

void Transport::SetSelf(PlayerId id) {
    std::scoped_lock lock{mutex_};
    links_.SetSelf(id);
}

void Transport::SetContact(const Contact& contact) {
    std::scoped_lock lock{mutex_};
    links_.SetContact(contact, Clock::now());
    KickLinks();
}

bool Transport::HasContact(PlayerId id) const {
    std::scoped_lock lock{mutex_};
    return links_.HasContact(id);
}

void Transport::OpenPlayer(PlayerId id) {
    std::scoped_lock lock{mutex_};
    links_.Open(id, Clock::now());
    KickLinks();
}

void Transport::ClosePlayer(PlayerId id) {
    std::scoped_lock lock{mutex_};
    links_.Close(id, Clock::now());
}

std::optional<Links::State> Transport::PlayerState(PlayerId id) const {
    std::scoped_lock lock{mutex_};
    return links_.GetState(id, Clock::now());
}

void Transport::SetRelays(const std::vector<RelayOffer>& relays) {
    std::scoped_lock lock{mutex_};
    links_.SetRelays(relays, Clock::now());
    KickLinks();
}

std::vector<PlayerId> Transport::ReachableRelays() const {
    std::scoped_lock lock{mutex_};
    return links_.ReachableRelays(Clock::now());
}

void Transport::ServeRelay(const std::optional<SecretKey>& key) {
    std::scoped_lock lock{mutex_};
    links_.ServeRelay(key);
}

void Transport::Punch(const Endpoint& to) {
    std::scoped_lock lock{mutex_};
    links_.Punch(to);
}

void Transport::SetRelayOnlyForTesting(bool on) {
    std::scoped_lock lock{mutex_};
    links_.SetRelayOnly(on);
}

void Transport::SetServer(const std::optional<Endpoint>& server) {
    std::scoped_lock lock{mutex_};
    server_ = server;
}

void Transport::OnReceive(std::span<const u8> packet, const Endpoint& from, Clock::time_point now) {
    if (std::ranges::find(plain_peers_, from) != plain_peers_.end()) {
        if (plain_.size() < MaxPlainQueue) {
            plain_.emplace_back(packet.begin(), packet.end());
        }
        return;
    }
    if (links_.Receive(packet, from, now)) {
        return;
    }
    if (config_.only_players && !(server_ && *server_ == from)) {
        return;
    }
    HandlePacket(packet, from, now);
}

u32 Transport::NewIss() {
    iss_state_ += 0x9e3779b97f4a7c15ull;
    u64 z = iss_state_;
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
    z ^= z >> 31;
    const auto clock =
        std::chrono::duration_cast<std::chrono::microseconds>(Clock::now().time_since_epoch())
            .count() /
        4;
    return static_cast<u32>(z) + static_cast<u32>(clock);
}

u16 Transport::AllocateVport(bool stream) {
    const u16 first = stream ? 49152 : 32768;
    const u16 last = stream ? 65535 : 49999;
    u16& next = stream ? next_stream_port_ : next_datagram_vport_;
    for (int attempt = 0; attempt <= last - first; ++attempt) {
        const u16 vport = next;
        next = next == last ? first : static_cast<u16>(next + 1);
        const bool used =
            stream ? (stream_vports_in_use_.contains(vport) || listeners_.contains(vport))
                   : datagram_bindings_.contains(vport);
        if (!used) {
            return vport;
        }
    }
    return 0;
}

void Transport::HandlePacket(std::span<const u8> packet, const Endpoint& from,
                             Clock::time_point now) {
    Codec::Decoded decoded = codec_->Decode(packet, from);
    switch (decoded.kind) {
    case Codec::Kind::Stream:
        CountReceived(from, packet.size(), now);
        HandleStreamSegment(decoded.payload, from, now);
        break;
    case Codec::Kind::Datagram:
        CountReceived(from, packet.size(), now);
        HandleDatagram(decoded, from, now);
        break;
    case Codec::Kind::Signaling: {
        const size_t channel =
            config_.classify_signaling ? config_.classify_signaling(decoded.payload) : 0;
        if (channel < signaling_.size() &&
            signaling_[channel].size() < config_.signaling_queue_packets) {
            signaling_[channel].emplace_back(std::move(decoded.payload), from);
        } else {
            ++signaling_dropped_;
        }
        break;
    }
    case Codec::Kind::Invalid:
        break;
    }
}

void Transport::HandleDatagram(Codec::Decoded& decoded, const Endpoint& from,
                               Clock::time_point now) {
    const auto it = datagram_bindings_.find(decoded.dst_vport);
    if (it == datagram_bindings_.end()) {
        ++unbound_[decoded.dst_vport];
        return;
    }
    DatagramBinding& binding = *it->second;
    std::scoped_lock lock{binding.mutex};
    if (binding.peer &&
        !(binding.peer->first == from && binding.peer->second == decoded.src_vport)) {
        ++foreign_[decoded.dst_vport];
        return; // not from the connected peer
    }
    if (binding.bytes + decoded.payload.size() > binding.capacity ||
        binding.queue.size() >= MaxQueuedDatagrams) {
        ++traffic_[from].dropped;
        for (ReceiveStats* stats : {&binding.total, &binding.recent}) {
            ++stats->dropped;
            stats->dropped_bytes += decoded.payload.size();
        }
        return; // queue full, drop like UDP
    }
    binding.bytes += decoded.payload.size();
    binding.total.peak_bytes = std::max(binding.total.peak_bytes, binding.bytes);
    binding.recent.peak_bytes = std::max(binding.recent.peak_bytes, binding.bytes);
    binding.queue.push_back({std::move(decoded.payload), from, decoded.src_vport, now});
    binding.readiness->readable.Set(true);
}

void Transport::HandleStreamSegment(std::span<const u8> bytes, const Endpoint& from,
                                    Clock::time_point now) {
    std::optional<PseudoHeader> pseudo;
    if (config_.verify_stream_checksum) {
        pseudo = codec_->StreamPseudoHeader(from);
    }
    const auto seg = ParseTcpSegment(bytes, pseudo ? &*pseudo : nullptr);
    if (!seg) {
        return;
    }
    const ConnectionKey key{from, seg->src_port, seg->dst_port};
    if (const auto it = connections_.find(key); it != connections_.end()) {
        const auto connection = it->second;
        if (connection->tcp->State() != TcpState::Closed) {
            connection->tcp->OnSegment(*seg, now);
            Update(connection);
            return;
        }
        if (connection->released) {
            connections_.erase(it);
        }
    }

    const bool bare_syn =
        (seg->flags & (TcpFlag::Syn | TcpFlag::Ack | TcpFlag::Rst)) == TcpFlag::Syn;
    if (bare_syn && !connections_.contains(key)) {
        const auto lit = listeners_.find(seg->dst_port);
        if (lit != listeners_.end()) {
            const auto listener = lit->second;
            if (static_cast<int>(listener->accept_queue.size()) + listener->half_open >=
                listener->backlog) {
                return; // backlog full, peer will retry
            }
            const auto connection =
                NewConnection(key, listener->protection, std::make_shared<Readiness>());
            connection->listener = listener;
            connection->pending_accept = true;
            ++listener->half_open;
            connection->tcp->AcceptSyn(*seg, now);
            Update(connection);
            return;
        }
    }
    // Nobody listening, RST so the peer fails fast.
    if (!pseudo) {
        pseudo = codec_->StreamPseudoHeader(from);
    }
    if (const auto rst = BuildResetFor(*pseudo, *seg)) {
        const auto packet = codec_->EncodeStream(*rst, from, {});
        CountSent(from, packet.size());
        SendPacket(packet, from);
    }
}

std::shared_ptr<Connection> Transport::NewConnection(const ConnectionKey& key,
                                                     Protection protection,
                                                     std::shared_ptr<Readiness> readiness) {
    auto connection = std::make_shared<Connection>();
    connection->key = key;
    connection->protection = protection;
    connection->readiness = std::move(readiness);
    const Endpoint peer = key.peer;
    connection->tcp = std::make_unique<TcpConnection>(
        config_.tcp, codec_->StreamPseudoHeader(peer), key.local_vport, key.peer_vport, NewIss(),
        [this, peer, protection](std::span<const u8> segment) {
            const auto packet = codec_->EncodeStream(segment, peer, protection);
            CountSent(peer, packet.size());
            SendPacket(packet, peer);
        });
    connections_[key] = connection;
    return connection;
}

void Transport::Update(const std::shared_ptr<Connection>& connection) {
    TcpConnection& tcp = *connection->tcp;
    if (connection->pending_accept) {
        const auto listener = connection->listener.lock();
        const TcpState state = tcp.State();
        if (!listener || listener->closed) {
            connection->pending_accept = false;
            tcp.Abort(); // listener is gone
        } else if (state != TcpState::SynReceived) {
            connection->pending_accept = false;
            --listener->half_open;
            connection->listener.reset();
            if (state != TcpState::Closed) {
                listener->accept_queue.push_back(connection);
                listener->readiness->readable.Set(true);
            }
        }
    }
    connection->readiness->readable.Set(tcp.Readable());
    connection->readiness->writable.Set(tcp.Writable());
    if (tcp.State() == TcpState::Closed && connection->released) {
        const auto it = connections_.find(connection->key);
        if (it != connections_.end() && it->second == connection) {
            connections_.erase(it);
        }
    }
}

DatagramSocket::DatagramSocket(std::shared_ptr<Transport> transport)
    : transport_(std::move(transport)), readiness_(std::make_shared<Readiness>()) {
    readiness_->writable.Set(true); // UDP is always writable
}

DatagramSocket::~DatagramSocket() {
    Close();
}

Error DatagramSocket::Bind(u16 vport) {
    std::scoped_lock lock{transport_->mutex_};
    return BindLocked(vport);
}

Error DatagramSocket::BindLocked(u16 vport) {
    if (binding_) {
        return Error::Inval;
    }
    if (vport == 0 && (vport = transport_->AllocateVport(false)) == 0) {
        return Error::AddrNotAvail;
    }
    if (transport_->datagram_bindings_.contains(vport)) {
        return Error::AddrInUse;
    }
    auto binding = std::make_shared<DatagramBinding>();
    binding->vport = vport;
    binding->readiness = readiness_;
    binding->peer = peer_;
    binding->capacity = std::max(receive_buffer_, transport_->config_.datagram_queue_bytes);
    transport_->datagram_bindings_[vport] = binding;
    std::scoped_lock lock{binding_mutex_};
    binding_ = std::move(binding);
    return Error::Ok;
}

std::shared_ptr<DatagramBinding> DatagramSocket::Binding() const {
    std::scoped_lock lock{binding_mutex_};
    return binding_;
}

Error DatagramSocket::SetPeer(const Endpoint& peer, u16 vport) {
    std::scoped_lock lock{transport_->mutex_};
    if (vport == 0) {
        return Error::AddrNotAvail;
    }
    peer_ = std::pair{peer, vport};
    if (binding_) {
        std::scoped_lock binding_lock{binding_->mutex};
        binding_->peer = peer_;
    }
    return Error::Ok;
}

void DatagramSocket::SetProtection(Protection protection) {
    std::scoped_lock lock{transport_->mutex_};
    protection_ = protection;
}

void DatagramSocket::SetReceiveBuffer(size_t bytes) {
    std::scoped_lock lock{transport_->mutex_};
    receive_buffer_ = bytes;
    if (binding_) {
        std::scoped_lock binding_lock{binding_->mutex};
        binding_->capacity = std::max(bytes, transport_->config_.datagram_queue_bytes);
    }
}

IoResult DatagramSocket::SendTo(std::span<const u8> data, const Endpoint* to, u16 to_vport,
                                Protection extra) {
    std::scoped_lock lock{transport_->mutex_};
    if (!binding_ && BindLocked(0) != Error::Ok) { // implicit bind
        return {0, Error::AddrNotAvail};
    }
    if (to == nullptr) {
        if (!peer_) {
            return {0, Error::DestAddrReq};
        }
        to = &peer_->first;
        to_vport = peer_->second;
    }
    if (to_vport == 0) {
        return {0, Error::AddrNotAvail};
    }
    const Protection protection{protection_.crypto || extra.crypto,
                                protection_.signature || extra.signature};
    const auto packet =
        transport_->codec_->EncodeDatagram(binding_->vport, to_vport, data, *to, protection);
    transport_->CountSent(*to, packet.size());
    const Error e = transport_->SendPacket(packet, *to);
    if (e == Error::WouldBlock || e == Error::NoBufs) {
        // PS4 drops instead of returning ENOBUFS
        return {data.size(), Error::Ok};
    }
    return e == Error::Ok ? IoResult{data.size(), Error::Ok} : IoResult{0, e};
}

IoResult DatagramSocket::RecvFrom(std::span<u8> out, bool peek, Endpoint* from, u16* from_vport) {
    const auto binding = Binding();
    if (!binding) {
        return {0, Error::WouldBlock};
    }
    std::scoped_lock lock{binding->mutex};
    if (binding->queue.empty()) {
        return {0, Error::WouldBlock};
    }
    auto& packet = binding->queue.front();
    const size_t n = std::min(out.size(), packet.payload.size()); // rest is discarded
    std::copy_n(packet.payload.begin(), n, out.begin());
    if (from) {
        *from = packet.from;
    }
    if (from_vport) {
        *from_vport = packet.src_vport;
    }
    if (!peek) {
        binding->NoteWait(Clock::now() - packet.arrived);
        binding->bytes -= packet.payload.size();
        binding->queue.pop_front();
        if (binding->queue.empty()) {
            readiness_->readable.Set(false);
        }
    }
    return {n, Error::Ok};
}

u32 DatagramSocket::Events() const {
    const auto binding = Binding();
    if (!binding) {
        return Host::EvOut;
    }
    std::scoped_lock lock{binding->mutex};
    return Host::EvOut | (binding->queue.empty() ? 0u : static_cast<u32>(Host::EvIn));
}

u16 DatagramSocket::BoundVport() const {
    std::scoped_lock lock{transport_->mutex_};
    return binding_ ? binding_->vport : 0;
}

u16 DatagramSocket::TransportPort() const {
    return transport_->BoundPort();
}

bool DatagramSocket::GetPeer(Endpoint* peer, u16* peer_vport) const {
    std::scoped_lock lock{transport_->mutex_};
    if (!peer_) {
        return false;
    }
    *peer = peer_->first;
    *peer_vport = peer_->second;
    return true;
}

Protection DatagramSocket::GetProtection() const {
    std::scoped_lock lock{transport_->mutex_};
    return protection_;
}

ReceiveStats DatagramSocket::Stats() const {
    const auto binding = Binding();
    if (!binding) {
        return {};
    }
    std::scoped_lock lock{binding->mutex};
    ReceiveStats stats = binding->total;
    stats.queue_bytes = binding->capacity;
    return stats;
}

void DatagramSocket::Close() {
    std::scoped_lock lock{transport_->mutex_};
    if (!binding_) {
        return;
    }
    const auto it = transport_->datagram_bindings_.find(binding_->vport);
    if (it != transport_->datagram_bindings_.end() && it->second == binding_) {
        transport_->datagram_bindings_.erase(it);
    }
    std::scoped_lock binding_lock{binding_mutex_};
    binding_.reset();
}

StreamSocket::StreamSocket(std::shared_ptr<Transport> transport,
                           std::shared_ptr<Readiness> readiness)
    : transport_(std::move(transport)),
      readiness_(readiness ? std::move(readiness) : std::make_shared<Readiness>()) {}

StreamSocket::~StreamSocket() {
    Close();
}

void StreamSocket::SetProtection(Protection protection) {
    std::scoped_lock lock{transport_->mutex_};
    protection_ = protection;
}

Error StreamSocket::Bind(u16 vport) {
    std::scoped_lock lock{transport_->mutex_};
    return BindLocked(vport);
}

Error StreamSocket::BindLocked(u16 vport) {
    if (bound_vport_ != 0 || closed_) {
        return Error::Inval;
    }
    if (vport == 0 && (vport = transport_->AllocateVport(true)) == 0) {
        return Error::AddrNotAvail;
    }
    if (transport_->stream_vports_in_use_.contains(vport)) {
        return Error::AddrInUse;
    }
    ++transport_->stream_vports_in_use_[vport];
    bound_vport_ = vport;
    owns_vport_ = true;
    return Error::Ok;
}

Error StreamSocket::Listen(int backlog) {
    std::scoped_lock lock{transport_->mutex_};
    if (connection_ || closed_) {
        return Error::Inval;
    }
    if (bound_vport_ == 0 && BindLocked(0) != Error::Ok) {
        return Error::AddrNotAvail;
    }
    const int clamped = std::clamp(backlog, 1, transport_->config_.max_backlog);
    if (listener_) {
        listener_->backlog = clamped;
        return Error::Ok;
    }
    listener_ = std::make_shared<ListenerState>();
    listener_->vport = bound_vport_;
    listener_->backlog = clamped;
    listener_->protection = protection_;
    listener_->readiness = readiness_;
    transport_->listeners_[bound_vport_] = listener_;
    return Error::Ok;
}

Error StreamSocket::Connect(const Endpoint& peer, u16 peer_vport) {
    std::scoped_lock lock{transport_->mutex_};
    if (listener_ || closed_) {
        return Error::Inval;
    }
    if (connection_) {
        const TcpState state = connection_->tcp->State();
        return state == TcpState::SynSent || state == TcpState::SynReceived ? Error::Already
                                                                            : Error::IsConn;
    }
    if (peer_vport == 0) {
        return Error::AddrNotAvail;
    }
    if (bound_vport_ == 0 && BindLocked(0) != Error::Ok) {
        return Error::AddrNotAvail;
    }
    const ConnectionKey key{peer, peer_vport, bound_vport_};
    if (transport_->connections_.contains(key)) {
        return Error::AddrInUse; // e.g. old connection in TIME-WAIT
    }
    connection_ = transport_->NewConnection(key, protection_, readiness_);
    connection_->released = false;
    connection_->tcp->Connect(Clock::now());
    transport_->Update(connection_);
    transport_->Reschedule(*connection_);
    return Error::InProgress;
}

Error StreamSocket::ConnectResult() const {
    std::scoped_lock lock{transport_->mutex_};
    if (!connection_) {
        return Error::NotConn;
    }
    const TcpConnection& tcp = *connection_->tcp;
    if (tcp.PendingError() != Error::Ok) {
        return tcp.PendingError();
    }
    switch (tcp.State()) {
    case TcpState::SynSent:
    case TcpState::SynReceived:
        return Error::InProgress;
    case TcpState::Closed:
        return Error::NotConn;
    default:
        return Error::Ok;
    }
}

std::shared_ptr<StreamSocket> StreamSocket::Accept(Endpoint* peer, u16* peer_vport, Error* error) {
    std::scoped_lock lock{transport_->mutex_};
    if (!listener_) {
        *error = Error::Inval;
        return nullptr;
    }
    if (listener_->accept_queue.empty()) {
        *error = Error::WouldBlock;
        return nullptr;
    }
    auto connection = std::move(listener_->accept_queue.front());
    listener_->accept_queue.pop_front();
    if (listener_->accept_queue.empty()) {
        readiness_->readable.Set(false);
    }
    connection->released = false;
    std::shared_ptr<StreamSocket> accepted(new StreamSocket(transport_, connection->readiness));
    accepted->protection_ = connection->protection;
    accepted->bound_vport_ = connection->key.local_vport; // listener owns the vport
    accepted->connection_ = connection;
    if (peer) {
        *peer = connection->key.peer;
    }
    if (peer_vport) {
        *peer_vport = connection->key.peer_vport;
    }
    transport_->Update(connection);
    *error = Error::Ok;
    return accepted;
}

IoResult StreamSocket::Send(std::span<const u8> data) {
    std::scoped_lock lock{transport_->mutex_};
    if (!connection_) {
        return {0, Error::NotConn};
    }
    const auto r = connection_->tcp->Send(data, Clock::now());
    transport_->Update(connection_);
    transport_->Reschedule(*connection_);
    return {r.bytes, r.error};
}

IoResult StreamSocket::Recv(std::span<u8> out, bool peek) {
    std::scoped_lock lock{transport_->mutex_};
    if (!connection_) {
        return {0, Error::NotConn};
    }
    if (read_shutdown_) {
        return {0, Error::Ok};
    }
    const auto r = connection_->tcp->Recv(out, peek, Clock::now());
    transport_->Update(connection_);
    return {r.bytes, r.error};
}

Error StreamSocket::Shutdown(int how) {
    std::scoped_lock lock{transport_->mutex_};
    if (!connection_) {
        return Error::NotConn;
    }
    if (how < 0 || how > 2) {
        return Error::Inval;
    }
    if (how != 1) {
        read_shutdown_ = true;
        readiness_->readable.Set(true); // reads return EOF now
    }
    if (how != 0) {
        connection_->tcp->Shutdown(Clock::now());
        transport_->Update(connection_);
        transport_->Reschedule(*connection_);
    }
    return Error::Ok;
}

void StreamSocket::Close() {
    std::scoped_lock lock{transport_->mutex_};
    if (closed_) {
        return;
    }
    closed_ = true;
    if (listener_) {
        listener_->closed = true;
        const auto it = transport_->listeners_.find(listener_->vport);
        if (it != transport_->listeners_.end() && it->second == listener_) {
            transport_->listeners_.erase(it);
        }
        for (const auto& pending : listener_->accept_queue) {
            pending->tcp->Abort(); // reset unaccepted, like BSD
            transport_->Update(pending);
        }
        listener_->accept_queue.clear();
        listener_.reset();
    }
    if (connection_) {
        connection_->released = true;
        connection_->tcp->Close(Clock::now()); // FIN, or RST if data is unread
        transport_->Update(connection_);
        transport_->Reschedule(*connection_);
        connection_.reset();
    }
    if (owns_vport_) {
        auto& count = transport_->stream_vports_in_use_[bound_vport_];
        if (--count <= 0) {
            transport_->stream_vports_in_use_.erase(bound_vport_);
        }
        owns_vport_ = false;
    }
}

void StreamSocket::Abort() {
    std::scoped_lock lock{transport_->mutex_};
    if (connection_) {
        connection_->tcp->Abort();
        transport_->Update(connection_);
    }
}

u32 StreamSocket::Events() const {
    std::scoped_lock lock{transport_->mutex_};
    if (listener_) {
        return listener_->accept_queue.empty() ? 0u : static_cast<u32>(Host::EvIn);
    }
    if (!connection_) {
        return 0;
    }
    const TcpConnection& tcp = *connection_->tcp;
    u32 events = 0;
    if (tcp.Readable() || read_shutdown_) {
        events |= Host::EvIn;
    }
    if (tcp.Writable()) {
        events |= Host::EvOut;
    }
    if (tcp.PendingError() != Error::Ok) {
        events |= Host::EvErr;
    }
    if (tcp.State() == TcpState::Closed || tcp.State() == TcpState::TimeWait || tcp.ReceivedFin()) {
        events |= Host::EvHup; // TODO: peer FIN alone is RDHUP on Linux, not HUP
    }
    return events;
}

std::optional<TcpState> StreamSocket::State() const {
    std::scoped_lock lock{transport_->mutex_};
    return connection_ ? std::optional{connection_->tcp->State()} : std::nullopt;
}

bool StreamSocket::GetPeer(Endpoint* peer, u16* peer_vport) const {
    std::scoped_lock lock{transport_->mutex_};
    if (!connection_) {
        return false;
    }
    *peer = connection_->key.peer;
    *peer_vport = connection_->key.peer_vport;
    return true;
}

u16 StreamSocket::BoundVport() const {
    std::scoped_lock lock{transport_->mutex_};
    return bound_vport_;
}

u16 StreamSocket::TransportPort() const {
    return transport_->BoundPort();
}

Protection StreamSocket::GetProtection() const {
    std::scoped_lock lock{transport_->mutex_};
    return protection_;
}

} // namespace Core::Net::P2P
