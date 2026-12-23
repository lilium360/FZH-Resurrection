// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <cstring>
#include <vector>

#include <openssl/crypto.h>

#include "common/logging/log.h"
#include "core/net/p2p_relay.h"
#include "core/net/p2p_wire.h"

namespace Core::Net::P2P {

RelayTicket MakeRelayTicket(const SecretKey& relay_key, PlayerId client, u32 expires) {
    std::vector<u8> message;
    Put32(message, client);
    Put32(message, expires);
    const auto mac = HmacSha256(relay_key, message);
    RelayTicket ticket;
    std::copy_n(mac.begin(), ticket.size(), ticket.begin());
    return ticket;
}

void RelayService::Serve(const std::optional<SecretKey>& key) {
    if (key == key_) {
        return;
    }
    key_ = key;
    if (!key_) {
        clients_.clear();
        by_address_.clear();
        pairs_.clear();
    }
}

size_t RelayService::CarriedPairs(Clock::time_point now) const {
    return static_cast<size_t>(std::ranges::count_if(pairs_, [&](const auto& entry) {
        return entry.second.carried_until && *entry.second.carried_until > now;
    }));
}

void RelayService::Receive(std::span<const u8> packet, const Endpoint& from, Clock::time_point now,
                           u32 unix_now, const Send& send) {
    if (!key_ || packet.empty() || packet.size() > MaxPacket) {
        return;
    }
    if (now - swept_ >= std::chrono::seconds(1)) {
        Sweep(now);
    }
    if (packet[0] == static_cast<u8>(PacketKind::Register)) {
        Register(packet.subspan(1), from, now, unix_now, send);
    } else if (packet[0] == static_cast<u8>(PacketKind::Forward)) {
        Forward(packet.subspan(1), from, now, send);
    }
}

void RelayService::Sweep(Clock::time_point now) {
    swept_ = now;
    std::erase_if(by_address_, [&](const auto& entry) {
        const auto client = clients_.find(entry.second);
        return client == clients_.end() || client->second.until < now ||
               !(client->second.address == entry.first);
    });
    std::erase_if(clients_, [&](const auto& entry) { return entry.second.until < now; });
    std::erase_if(pairs_, [&](const auto& entry) {
        return now - entry.second.window > 2 * CarriedWindow &&
               (!entry.second.carried_until || *entry.second.carried_until < now);
    });
}

void RelayService::Register(std::span<const u8> body, const Endpoint& from, Clock::time_point now,
                            u32 unix_now, const Send& send) {
    constexpr size_t Size = 4 + 4 + std::tuple_size_v<RelayTicket> + 4;
    if (body.size() < Size) {
        return;
    }
    const PlayerId player = Get32(body.data());
    const u32 expires = Get32(body.data() + 4);
    const RelayTicket expected = MakeRelayTicket(*key_, player, expires);
    if (expires < unix_now ||
        CRYPTO_memcmp(expected.data(), body.data() + 8, expected.size()) != 0) {
        return;
    }
    const auto known = clients_.find(player);
    if (known == clients_.end() && clients_.size() >= MaxClients) {
        return;
    }
    if (known == clients_.end() || !(known->second.address == from)) {
        LOG_INFO(Lib_Net, "P2P relay served: player {} registered from {}", player, from.Text());
    }
    clients_[player] = {from, now + ClientLifetime};
    by_address_[from] = player;

    bool carried = false;
    for (const auto& [pair, state] : pairs_) {
        carried |= (pair.first == player || pair.second == player) && state.carried_until &&
                   *state.carried_until > now;
    }
    const bool busy = !carried && CarriedPairs(now) >= MaxPairs;
    std::vector<u8> reply{static_cast<u8>(PacketKind::Registered)};
    reply.insert(reply.end(), body.begin() + Size - 4, body.begin() + Size);
    reply.push_back(busy ? 2 : 1);
    send(reply, from);
}

void RelayService::Forward(std::span<const u8> body, const Endpoint& from, Clock::time_point now,
                           const Send& send) {
    if (body.size() <= 4) {
        return;
    }
    const auto sender = by_address_.find(from);
    if (sender == by_address_.end()) {
        return;
    }
    const auto receiver = clients_.find(Get32(body.data()));
    if (receiver == clients_.end() || receiver->second.until < now ||
        receiver->first == sender->second) {
        return;
    }
    const auto ids = std::minmax(sender->second, receiver->first);
    Pair& pair = pairs_[{ids.first, ids.second}];
    const bool carried = pair.carried_until && *pair.carried_until > now;
    if (!carried && CarriedPairs(now) >= MaxPairs) {
        return;
    }
    budget_ = std::min(BurstBytes,
                       budget_ + BytesPerSecond *
                                     std::chrono::duration<double>(now - budget_at_).count());
    budget_at_ = now;
    if (budget_ < static_cast<double>(body.size())) {
        return;
    }
    budget_ -= static_cast<double>(body.size());
    if (now - pair.window > CarriedWindow) {
        pair.window = now;
        pair.bytes = 0;
    }
    pair.bytes += body.size();
    if (pair.bytes >= CarriedBytes) {
        if (!carried) {
            LOG_INFO(Lib_Net, "P2P relay served: carrying players {} and {}", ids.first,
                     ids.second);
        }
        pair.carried_until = now + CarriedWindow;
    }

    std::vector<u8> forwarded{static_cast<u8>(PacketKind::Forwarded)};
    forwarded.reserve(1 + body.size());
    Put32(forwarded, sender->second);
    forwarded.insert(forwarded.end(), body.begin() + 4, body.end());
    send(forwarded, receiver->second.address);
}

} // namespace Core::Net::P2P
