// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

// The client's side of LiteNetLib 2's UDP protocol (https://github.com/RevenantX/LiteNetLib, MIT), as
// far as a hosted relay needs it: connecting, keeping the connection, unreliable packets, and the
// reliable ordered channel for the few messages that open a room. What a stock server offers beyond
// that (repairs, larger windows, discovery of larger packets) is not asked for.
//
// No socket and no clock of its own.

#pragma once

#include <array>
#include <chrono>
#include <deque>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "core/net/p2p_endpoint.h"

namespace Core::Net {

class LiteNetClient {
public:
    using Clock = Host::Clock;

    // A server that never saw a packet of ours larger than this takes and sends no larger one.
    static constexpr size_t MaxPacket = 1024;
    static constexpr size_t MaxUnreliable = MaxPacket - 1;

    struct Callbacks {
        std::function<void(std::span<const u8>)> send; // to the server
        std::function<void()> connected;
        std::function<void(std::span<const u8> message, bool reliable)> received;
    };

    // `ticks`: the time in .NET's units, which tells this connection from an earlier one.
    LiteNetClient(const P2P::Endpoint& server, std::string_view key, s64 ticks,
                  Callbacks callbacks);

    void Receive(std::span<const u8> packet, Clock::time_point now);
    // Call it at the time it returned, or sooner.
    Clock::time_point Tick(Clock::time_point now);

    bool SendUnreliable(std::span<const u8> message);
    void SendReliable(std::span<const u8> message, Clock::time_point now);
    // Tells the server that we are gone.
    void Disconnect();

    bool Connected() const {
        return state_ == State::Connected;
    }
    bool Closed() const {
        return state_ == State::Closed;
    }
    // Why it closed.
    const std::string& Reason() const {
        return reason_;
    }

private:
    enum class State { Connecting, Connected, Closed };
    struct Pending {
        std::vector<u8> packet;
        std::optional<Clock::time_point> sent;
    };

    void Close(std::string reason);
    void Handle(std::span<const u8> packet, Clock::time_point now, int depth);
    void HandleReliable(std::span<const u8> packet);
    void DeliverReliable(std::span<const u8> packet);
    void HandleAck(std::span<const u8> packet);
    void SendAck();
    u8 Head(u8 property) const {
        return static_cast<u8>(property | (connection_ << 5));
    }

    const Callbacks callbacks_;
    const s64 ticks_;
    std::vector<u8> request_;
    State state_ = State::Connecting;
    std::string reason_;
    u8 connection_ = 0;
    int attempts_ = 0;
    std::optional<Clock::time_point> asked_;
    std::optional<Clock::time_point> pinged_;
    std::optional<Clock::time_point> heard_;
    u16 ping_ = 0;

    // Theirs to us.
    u16 expected_ = 0;     // the next message in order
    u16 window_start_ = 0; // of what is acknowledged
    std::array<u8, 9> acks_{};
    std::map<u16, std::vector<u8>> early_;
    // Ours to them.
    u16 next_ = 0;
    std::map<u16, Pending> pending_;
};

} // namespace Core::Net
