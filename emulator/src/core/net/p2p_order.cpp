// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <utility>

#include "core/net/p2p_order.h"

namespace Core::Net::P2P {

void InOrder::Release(std::vector<Packet>& out) {
    while (!held_.empty() && held_.begin()->first == *next_) {
        out.push_back(std::move(held_.begin()->second.packet));
        held_.erase(held_.begin());
        ++*next_;
    }
}

void InOrder::Take(u16 number, Packet packet, Clock::time_point now, std::vector<Packet>& out) {
    const int ahead = next_ ? static_cast<s16>(static_cast<u16>(number - *next_)) : 0;
    if (!next_ || ahead > MaxAhead || ahead < -MaxAhead) {
        if (ahead > MaxAhead) {
            counts_.missing += ahead - held_.size();
        }
        for (auto& [_, held] : held_) {
            out.push_back(std::move(held.packet));
        }
        held_.clear();
        out.push_back(std::move(packet));
        next_ = number + 1u;
        return;
    }
    if (ahead < 0) {
        ++counts_.late;
        counts_.missing -= std::min<u64>(counts_.missing, 1);
        out.push_back(std::move(packet));
        return;
    }
    if (ahead > 0) {
        held_.try_emplace(*next_ + ahead, Held{now + Patience, std::move(packet)});
        return;
    }
    out.push_back(std::move(packet));
    ++*next_;
    const size_t before = held_.size();
    Release(out);
    counts_.put_right += before - held_.size();
}

void InOrder::Expire(Clock::time_point now, std::vector<Packet>& out) {
    const auto last = std::ranges::find_if(
        held_.rbegin(), held_.rend(), [&](const auto& entry) { return entry.second.until <= now; });
    if (last == held_.rend()) {
        return;
    }
    const u32 until = last->first;
    while (*next_ <= until) {
        if (held_.begin()->first != *next_) {
            counts_.missing += held_.begin()->first - *next_;
            next_ = held_.begin()->first;
        }
        Release(out);
    }
}

std::optional<Clock::time_point> InOrder::Due() const {
    if (held_.empty()) {
        return std::nullopt;
    }
    return std::ranges::min_element(held_, {}, [](const auto& entry) { return entry.second.until; })
        ->second.until;
}

InOrder::Counts InOrder::TakeCounts() {
    return std::exchange(counts_, {});
}

} // namespace Core::Net::P2P
