// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

// What a connection between two copies of an Unreal Engine 4 title says about itself: who closed
// it, and what passed just before. The engine closes a connection with a packet and tells nobody
// else, so the socket's owner cannot know which side gave up unless it reads that packet.

#pragma once

#include <array>
#include <chrono>
#include <deque>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "common/types.h"

namespace Core::Net::Unreal {

using Clock = std::chrono::steady_clock;

// Packet of UE 4.19 as this title sends it. Fields are packed bit by bit, least significant first:
//   1 bit handshake; 14 bits packet id; then acks and bunches until the end;
//   two 1 bits (the connection's end mark, then the packet handler's) and zeros up to the byte.
//   ack:   1, id 14, server time 1 (+8 when set), rate (7 bits per byte, bit 0 = more follow)
//   bunch: 0, control 1 (+ open 1, close 1 (+ dormant 1)), paused 1, reliable 1, channel < 10240,
//          exports 1, guids 1, partial 1, sequence 10 when reliable, (first, last) when partial,
//          type 3 when reliable or open, length in bits < 8192, data
// Channel 0 carries the control messages; closing it closes the connection.
struct Packet {
    bool valid = false;
    bool handshake = false;
    bool closes = false;
    u32 id = 0;
    std::vector<u32> acks; // the packets it confirms
    // The bunches that the other side has to confirm: channel and number, which runs round at 1024.
    std::vector<std::pair<u32, u32>> reliable;
    std::optional<u8> message; // the first control message in it
    std::string failure;       // what a Failure message says
};

Packet Parse(std::span<const u8> datagram);
std::string_view MessageName(u8 message);

enum class ClosedBy { Nobody, Us, Peer };
std::string_view Name(ClosedBy by);

class Connection {
public:
    void Note(bool sent, std::span<const u8> datagram, Clock::time_point now);

    // This datagram opens another connection between the same two addresses: a player who comes back
    // has the same ones. A handshake packet can also arrive twice, or late, hence SettledAfter.
    // Who opened the first one opens the next too.
    bool Reopens(bool sent, std::span<const u8> datagram, Clock::time_point now) const;

    ClosedBy Closed() const {
        return closed_by_;
    }
    std::optional<Clock::time_point> ClosedAt() const {
        return closed_at_;
    }
    // The first datagram went out from here: we are the one connecting.
    bool Outgoing() const {
        return outgoing_;
    }
    Clock::time_point Opened() const {
        return opened_;
    }
    std::optional<Clock::time_point> FirstReceived() const {
        return first_received_;
    }
    std::optional<Clock::time_point> LastReceived() const {
        return last_received_;
    }
    Clock::time_point LastUsed() const;
    // How long to hold the title's thread after the datagram just sent. The engine gives up on a
    // connection once 256 reliable bunches of a channel wait to be confirmed, and a player's title
    // sends the host one a frame: at 120 frames per second a line that is dead for two seconds ends
    // the match. Slowed down when half of them are gone, and more towards the end, it lasts for as
    // long as the engine waits for a silent host. Not over with the host's first word: what was lost
    // is sent again then, and counts until it is confirmed.
    Clock::duration Hold(Clock::time_point now);
    // Reliable bunches from the first that is not confirmed yet to the last sent, on the channel where
    // they are most: the engine lets go of them in order only, so one that is lost again and again
    // keeps all that follow.
    u32 Unconfirmed() const;
    const std::string& Failure() const {
        return failure_;
    }

    // One line on how it went, then one per datagram remembered, oldest first.
    std::vector<std::string> Describe(Clock::time_point now) const;

private:
    static constexpr auto SettledAfter = std::chrono::seconds{2};
    static constexpr size_t Remembered = 32;
    static constexpr size_t BytesShown = 48;
    static constexpr u32 HoldAfter = 128;
    static constexpr auto HoldTime = std::chrono::milliseconds{100};
    static constexpr u32 HoldMoreAfter = 200;
    static constexpr auto HoldMoreTime = std::chrono::milliseconds{250};
    // Several datagrams of one frame are held only once.
    static constexpr auto SameFrame = std::chrono::milliseconds{3};

    void Confirm(const std::vector<u32>& acks);
    void Expect(const Packet& packet);

    struct Datagram {
        Clock::time_point at;
        bool sent;
        size_t bytes;
        size_t shown;
        std::array<u8, BytesShown> data;
        Packet packet;
    };

    std::deque<Datagram> recent_;
    bool outgoing_ = false;
    Clock::time_point opened_{};
    std::optional<Clock::time_point> first_received_;
    std::optional<Clock::time_point> last_received_;
    std::optional<Clock::time_point> last_sent_;
    // The packets sent with reliable bunches in them, and which. The numbers do not run round here.
    using Bunches = std::vector<std::pair<u32, s64>>;
    std::deque<std::pair<u32, Bunches>> waiting_;
    struct Channel {
        s64 last = 0;
        std::set<s64> unconfirmed;
    };
    std::map<u32, Channel> channels_;
    std::optional<Clock::time_point> held_until_;
    std::optional<Clock::time_point> established_; // the first packet after the handshake
    std::optional<Clock::time_point> closed_at_;
    ClosedBy closed_by_ = ClosedBy::Nobody;
    std::optional<u8> last_message_sent_;
    std::optional<u8> last_message_received_;
    std::string failure_;
    u64 sent_ = 0;
    u64 received_ = 0;
};

} // namespace Core::Net::Unreal
