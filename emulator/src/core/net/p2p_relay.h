// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

// The relay a player serves to others from the P2P port: it forwards sealed packets between two
// players that cannot reach each other. The server lends each of them a ticket for it.

#pragma once

#include <array>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <utility>

#include "core/net/p2p_endpoint.h"
#include "core/net/p2p_seal.h"

namespace Core::Net::P2P {

using Host::Clock;

// First byte of the packets between players. A title's packets to the signaling server start with
// 0xFF and a STUN server's with 0x00 or 0x01.
enum class PacketKind : u8 {
    Probe = 0xA1,      // sender 4, session 8, counter 4, sealed: receiver 4, number 4, the
                       // receiver's session as last heard 8
    Answer = 0xA2,     // sender 4, session 8, counter 4, sealed: number 4, the probe's session 8,
                       // the title's packets received so far 4
    Data = 0xA3,       // session's low half 4, counter 4, sealed: the title's packet
    Register = 0xA4,   // player 4, ticket's end 4, ticket 16, token 4
    Registered = 0xA5, // token 4, 1 = served or 2 = busy
    Forward = 0xA6,    // receiver 4, packet                      (to the relay)
    Forwarded = 0xA7,  // sender 4, packet                        (from the relay)
    Punch = 0xA8,      // nothing: opens the sender's router
};
constexpr u8 FirstPacketKind = 0xA1;
constexpr u8 LastPacketKind = 0xA8;

using RelayTicket = std::array<u8, 16>;
// What the server computes, with the key only it and the relay know.
RelayTicket MakeRelayTicket(const SecretKey& relay_key, PlayerId client, u32 expires);

class RelayService {
public:
    using Send = std::function<void(std::span<const u8>, const Endpoint& to)>;

    static constexpr auto ClientLifetime = std::chrono::seconds(30);
    static constexpr size_t MaxClients = 64;
    static constexpr size_t MaxPacket = 1500;
    // What a volunteer lends: so many pairs at once, and so much upload in all.
    static constexpr size_t MaxPairs = 4;
    static constexpr double BytesPerSecond = 400'000;
    static constexpr double BurstBytes = 200'000;
    // A pair that moved this much lately is carried; one that only tries the way is not.
    static constexpr u64 CarriedBytes = 20'000;
    static constexpr auto CarriedWindow = std::chrono::seconds(10);

    // nullopt: not served.
    void Serve(const std::optional<SecretKey>& key);
    bool Serving() const {
        return key_.has_value();
    }
    void Receive(std::span<const u8> packet, const Endpoint& from, Clock::time_point now,
                 u32 unix_now, const Send& send);
    size_t CarriedPairs(Clock::time_point now) const;

private:
    struct Client {
        Endpoint address;
        Clock::time_point until;
    };
    struct Pair {
        Clock::time_point window{};
        u64 bytes = 0;
        std::optional<Clock::time_point> carried_until;
    };

    void Register(std::span<const u8> body, const Endpoint& from, Clock::time_point now,
                  u32 unix_now, const Send& send);
    void Forward(std::span<const u8> body, const Endpoint& from, Clock::time_point now,
                 const Send& send);
    void Sweep(Clock::time_point now);

    std::optional<SecretKey> key_;
    std::map<PlayerId, Client> clients_;
    std::map<Endpoint, PlayerId> by_address_;
    std::map<std::pair<PlayerId, PlayerId>, Pair> pairs_;
    double budget_ = BurstBytes;
    Clock::time_point budget_at_{};
    Clock::time_point swept_{};
};

} // namespace Core::Net::P2P
