// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

// Puts a player's packets back in the order they were sent in. Unreal drops a packet that arrives
// after a newer one, and takes it for lost: a message that is spread over several is thrown away
// whole and sent again, for as long as the line mixes them up. Firewall's lobby is such a message.

#pragma once

#include <chrono>
#include <map>
#include <optional>
#include <vector>

#include "common/types.h"
#include "core/net/host_net.h"

namespace Core::Net::P2P {

using Host::Clock;

class InOrder {
public:
    using Packet = std::vector<u8>;

    // For how long a missing packet is waited for. One that comes later is handed over as it comes.
    static constexpr auto Patience = std::chrono::milliseconds{10};

    // `number`: one more for each packet sent. What can be handed over now is added to `out`.
    void Take(u16 number, Packet packet, Clock::time_point now, std::vector<Packet>& out);
    // What has waited long enough: call it at Due().
    void Expire(Clock::time_point now, std::vector<Packet>& out);
    std::optional<Clock::time_point> Due() const;

    struct Counts {
        u64 put_right = 0; // came too soon and waited for the ones before, which came
        u64 late = 0;      // came after the wait
        u64 missing = 0;   // did not come, or not yet
    };
    // Since the last call.
    Counts TakeCounts();

private:
    // More than this at once is another count: the line was dead for long.
    static constexpr int MaxAhead = 256;

    struct Held {
        Clock::time_point until;
        Packet packet;
    };
    void Release(std::vector<Packet>& out);

    std::optional<u32> next_;
    std::map<u32, Held> held_;
    Counts counts_;
};

} // namespace Core::Net::P2P
