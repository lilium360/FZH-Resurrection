// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

// The ways between this player and the others. Everything above names a player by their number
// (PlayerId); here that becomes real addresses: the one inside the same home, the public one, an
// IPv6 one, or a relay that a third player serves. All are tried at once and the best one that
// answers is used. It is asked all along, and when it stops answering another takes its place within
// a second, without the title noticing. When none answers, a room on a hosted relay is asked for
// (p2p_room.h) and left again once something better is there.
//
// No sockets and no clock of its own: the transport hands packets in and out and says what time it
// is, under its lock.

#pragma once

#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <span>
#include <string>
#include <vector>

#include "core/net/p2p_endpoint.h"
#include "core/net/p2p_order.h"
#include "core/net/p2p_relay.h"
#include "core/net/p2p_room.h"
#include "core/net/p2p_seal.h"

namespace Core::Net::P2P {

// What the server tells of a player in one of our rooms.
struct Contact {
    PlayerId id = 0;
    SecretKey key{}; // of the two of us
    std::vector<Endpoint> candidates;
};

// A relay that another player serves, as the server lists it.
struct RelayOffer {
    PlayerId id = 0; // of the player
    Endpoint address;
    u32 expires = 0; // of the ticket, Unix time
    RelayTicket ticket{};
};

struct LinksConfig {
    std::function<void(std::span<const u8>, const Endpoint& to)> send;
    std::function<void(std::span<const u8>, PlayerId from)> deliver;
    std::function<void(const std::string&)> on_route;
    // The way in use stopped answering: our own public address may have changed.
    std::function<void()> on_trouble;
    std::function<u32()> unix_time;
    // A room has a socket of its own, for as long as it lasts: the relay tells rooms apart by where
    // the packets come from. Without them there are no rooms.
    std::function<void(PlayerId, const Endpoint& relay)> open_room = {};
    std::function<void(PlayerId, std::span<const u8>)> send_room = {};
    std::function<void(PlayerId)> close_room = {};
};

class Links {
public:
    explicit Links(LinksConfig config);
    ~Links();

    void SetSelf(PlayerId id);
    PlayerId Self() const {
        return self_;
    }
    // Adds a player or takes news of one: addresses are added to those known.
    void SetContact(const Contact& contact, Clock::time_point now);
    bool HasContact(PlayerId id) const {
        return links_.contains(id);
    }
    // Looks for a way to the player and keeps it, until Close. A player who looks for us is
    // answered either way.
    void Open(PlayerId id, Clock::time_point now);
    void Close(PlayerId id, Clock::time_point now);

    // False for a player nobody told us of. Without a way yet, the packet waits for a moment.
    // `busy`: the title's own traffic, for which a dead way is noticed sooner.
    bool Send(PlayerId to, std::span<const u8> packet, bool busy, Clock::time_point now);
    // False for a packet that is none of ours.
    bool Receive(std::span<const u8> packet, const Endpoint& from, Clock::time_point now);
    // Call it at the time it returned, or sooner: when NeedsTick() turns true.
    Clock::time_point Tick(Clock::time_point now);
    bool NeedsTick() const {
        return needs_tick_;
    }

    // Replaces the list of relays.
    void SetRelays(const std::vector<RelayOffer>& relays, Clock::time_point now);
    std::vector<PlayerId> ReachableRelays(Clock::time_point now) const;
    void ServeRelay(const std::optional<SecretKey>& key);
    // The players that nothing leads to: the server is to open a room on the hosted relay for each.
    // One is named again after a while, should no room come of it, with the last one that did.
    struct WantedRoom {
        PlayerId id = 0;
        std::string last;
    };
    std::vector<WantedRoom> TakeWantedRooms(Clock::time_point now);
    void SetRoom(PlayerId id, const RoomOffer& offer, Clock::time_point now);
    void LeaveRooms();
    // What came in on the room's socket.
    void ReceiveRoom(PlayerId id, std::span<const u8> packet, Clock::time_point now);
    // Opens our router for a player about to use the relay we serve.
    void Punch(const Endpoint& to);

    struct State {
        bool connected = false; // a way answers
        bool relayed = false;   // or was, if none answers now
        bool hosted = false;    // by the hosted relay
        std::optional<Clock::duration> rtt;
        std::string route; // for the log
        // Since when it has been looked for in vain.
        std::optional<Clock::time_point> searching_since;
    };
    std::optional<State> GetState(PlayerId id, Clock::time_point now) const;
    // How the player's packets arrived, since the last call.
    InOrder::Counts TakeLine(PlayerId id);

    // Tests: nothing leaves or arrives directly, only through relays.
    void SetRelayOnly(bool on) {
        relay_only_ = on;
    }

private:
    // Of the way through the room: no player has this number.
    static constexpr PlayerId Hosted = 0xffffffff;

    struct Path {
        PlayerId relay = 0; // 0: direct
        Endpoint address;   // direct only
        std::optional<Clock::time_point> probed;
        std::optional<Clock::time_point> answered;
        // The first probe since the last answer.
        std::optional<Clock::time_point> unanswered_since;
        std::optional<Clock::time_point> better_since;
        std::optional<Clock::duration> rtt;
        bool offered = false; // by the server: makes no room for one that only a packet told of
        // It carries probes and not the title's packets: not used until then.
        std::optional<Clock::time_point> deaf_until;
        bool IsRelay() const {
            return relay != 0;
        }
        bool IsHosted() const {
            return relay == Hosted;
        }
    };
    struct SentProbe {
        u32 number;
        Clock::time_point at;
        PlayerId relay; // the way it went: the answer is only proof of that one
        Endpoint address;
        u32 data_sent; // of the title's packets, until then
    };
    struct Waiting {
        Clock::time_point at;
        std::vector<u8> packet;
    };
    struct Link {
        Contact contact;
        bool open = false;
        Sealer seal; // ours to them
        Sealer unseal;
        u64 session = 0; // ours, new at each start
        u32 counter = 0;
        // Theirs: as last heard, and once proven fresh, because it knows of ours.
        u64 heard_session = 0;
        std::optional<u64> peer_session;
        // Those before it: nothing of theirs is taken any more, whoever kept it.
        std::deque<u64> old_sessions;
        ReplayWindow window;
        u16 next_number = 0; // of the title's next packet, for the other side's InOrder
        InOrder in_order;
        std::vector<std::unique_ptr<Path>> paths;
        Path* active = nullptr;
        Path* second = nullptr; // sent to as well while `active` is in doubt
        u32 next_probe = 1;
        // The title's packets: sent, received, and how many they had at the last answer.
        u32 data_sent = 0;
        u32 data_received = 0;
        struct Heard {
            u32 theirs;
            u32 sent;
        };
        std::optional<Heard> heard;
        std::deque<SentProbe> probes;
        std::deque<Waiting> waiting;
        std::optional<Clock::time_point> last_busy;
        std::optional<Clock::time_point> last_used; // by either title
        std::optional<Clock::time_point> connected_at;
        Clock::time_point searching_since{};
        Clock::time_point last_trouble{};
        const Path* logged = nullptr;
        // The room, and since when it was needed or could be spared.
        std::unique_ptr<Room> room;
        std::optional<Clock::time_point> lost_since;
        std::optional<Clock::time_point> spare_since;
        std::optional<Clock::time_point> room_used; // by the other's title
        bool room_worked = false; // it brought the two together
        Clock::time_point room_good{}; // when the other last answered through it, or it was new
        std::optional<Clock::time_point> room_asked;
        int rooms_asked = 0;
        std::string last_room;
        bool room_open = false; // as last logged
    };
    struct Relay {
        RelayOffer offer;
        bool listed = true;
        bool busy = false;
        bool announced = false;
        u32 token = 0;
        std::optional<Clock::time_point> asked;
        std::optional<Clock::time_point> answered;
        std::optional<Clock::time_point> unanswered_since;
        std::optional<Clock::duration> rtt;
        Clock::time_point next{};
    };

    Link* Find(PlayerId id);
    bool Wanted(const Link& link, Clock::time_point now) const;
    bool Busy(const Link& link, Clock::time_point now) const;
    Path& Learn(Link& link, PlayerId relay, const Endpoint& address);
    void Forget(Link& link, const std::function<bool(const Path&)>& which);

    // False for a packet that the player whose it says it is did not seal.
    bool Inner(std::span<const u8> packet, PlayerId relay, const Endpoint& from,
               Clock::time_point now);
    bool OnProbe(std::span<const u8> packet, PlayerId relay, const Endpoint& from,
                 Clock::time_point now);
    bool OnAnswer(std::span<const u8> packet, PlayerId relay, const Endpoint& from,
                  Clock::time_point now);
    bool OnData(std::span<const u8> packet, PlayerId relay, const Endpoint& from,
                Clock::time_point now);
    // The other player's session knows of ours: it is no recording of an older one.
    void Prove(Link& link, u64 session);
    static bool IsOld(const Link& link, u64 session);
    void OnRegistered(std::span<const u8> packet, const Endpoint& from, Clock::time_point now);

    void SendOn(const Path& path, PlayerId to, std::span<const u8> packet);
    void SendProbe(Link& link, Path& path, Clock::time_point now);
    void SendData(Link& link, std::span<const u8> packet);
    void Flush(Link& link, Clock::time_point now);
    void Deliver(PlayerId from, std::vector<InOrder::Packet> packets);

    static Clock::duration Patience(const Path& path, Clock::duration base);
    static bool Answers(const Path& path, Clock::duration base, Clock::time_point now);
    static Clock::duration Cost(const Path& path);
    Clock::duration ProbeInterval(const Link& link, const Path& path, Clock::time_point now) const;
    void Choose(Link& link, Clock::time_point now);
    void Use(Link& link, Path* path, const char* reason, Clock::time_point now);
    std::string Describe(const Path& path) const;

    bool RelayUsable(const Relay& relay, Clock::time_point now) const;
    void TickRelays(Clock::time_point now, Clock::time_point& next);
    void UpdateRelayPaths(Link& link, Clock::time_point now);
    Relay* RelayFrom(const Endpoint& address);
    void TickRoom(PlayerId id, Link& link, Clock::time_point now, Clock::time_point& next);
    void LeaveRoom(PlayerId id, Link& link, const char* why);

    const LinksConfig config_;
    PlayerId self_ = 0;
    std::map<PlayerId, Link> links_;
    std::map<u32, PlayerId> sessions_; // low half of a peer's session -> the peer
    std::map<PlayerId, Relay> relays_;
    RelayService service_;
    bool relay_only_ = false;
    bool needs_tick_ = false;
    Clock::time_point room_now_{};
    std::random_device random_;
    u64 Random();
};

} // namespace Core::Net::P2P
