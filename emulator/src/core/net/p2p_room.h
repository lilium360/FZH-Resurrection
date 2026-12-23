// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

// A room for two on a hosted relay, PurrNet's PurrRelay (https://github.com/PurrNet/PurrRelay, MIT): the
// last way between two players that nothing else brings together. The server opens the room and gives
// each of the two their secret for it. What goes through is sealed like everything between players:
// the relay sees who talks to whom and how much, and no more.
//
// No socket and no clock of its own.

#pragma once

#include <deque>
#include <map>
#include <string>

#include "core/net/lite_net.h"

namespace Core::Net::P2P {

struct RoomOffer {
    Endpoint relay;
    std::string name;
    std::string secret; // of the host or of the client, which are different
    bool host = false;  // one of the two is; it makes no difference to them
    bool operator==(const RoomOffer&) const = default;
};
// Whether it can be put as it is in the relay's JSON.
bool Usable(const RoomOffer& offer);

class Room {
public:
    using Clock = Host::Clock;
    struct Callbacks {
        std::function<void(std::span<const u8>)> send; // to the relay
        // A packet of the other player; false when it is not theirs, but a stranger's.
        std::function<bool(std::span<const u8>)> deliver;
    };

    Room(const RoomOffer& offer, s64 ticks, Callbacks callbacks);

    void Receive(std::span<const u8> packet, Clock::time_point now) {
        now_ = now;
        connection_.Receive(packet, now);
    }
    Clock::time_point Tick(Clock::time_point now) {
        now_ = now;
        return connection_.Tick(now);
    }
    // False while the other player is not there.
    bool Send(std::span<const u8> packet);
    void Leave() {
        connection_.Disconnect();
    }

    bool Open() const {
        return joined_ && connection_.Connected() && (!offer_.host || !guests_.empty());
    }
    bool Closed() const {
        return refused_ || connection_.Closed();
    }
    std::string Reason() const {
        return refused_ ? "the relay does not know the room" : connection_.Reason();
    }
    const RoomOffer& Offer() const {
        return offer_;
    }

private:
    // A packet too long for the relay goes in two halves. Several are on their way at once, and overtake
    // each other.
    struct Half {
        u16 number = 0;
        bool first = false;
        std::vector<u8> bytes;
    };
    using Halves = std::deque<Half>;
    static constexpr size_t MaxHalves = 32;
    // Those who came to the host's room. Whoever learns its name can: the one we are waiting for is the
    // one whose packets are sealed with the key of the two.
    struct Guest {
        bool known = false;
        Halves halves;
    };
    static constexpr size_t MaxGuests = 4;

    void OnMessage(std::span<const u8> message, bool reliable);
    bool OnFrame(std::span<const u8> frame, Halves& halves);
    bool SendFrame(std::span<const u8> frame, u32 guest);

    const RoomOffer offer_;
    const Callbacks callbacks_;
    LiteNetClient connection_;
    Clock::time_point now_{};
    bool joined_ = false;
    bool refused_ = false;
    std::map<u32, Guest> guests_; // the host's, by the relay's number for their connection
    Halves halves_;               // the client's: only the host's packets come to it
    u16 next_half_ = 0;
};

} // namespace Core::Net::P2P
