// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

// What two players' packets are sealed with: ChaCha20-Poly1305 under a key that the server gives to
// the pair. A relay forwards the packets without being able to read or change them.

#pragma once

#include <array>
#include <bitset>
#include <memory>
#include <span>
#include <string_view>
#include <vector>

#include "common/types.h"

struct evp_aead_ctx_st;

namespace Core::Net::P2P {

using SecretKey = std::array<u8, 32>;

std::array<u8, 32> HmacSha256(std::span<const u8> key, std::span<const u8> message);

class Sealer {
public:
    static constexpr size_t TagSize = 16;

    Sealer();
    explicit Sealer(const SecretKey& key);
    ~Sealer();
    Sealer(Sealer&&) noexcept;
    Sealer& operator=(Sealer&&) noexcept;

    // A (session, counter) pair must never be used twice with the same key.
    // Appends the sealed `plain` to `packet`, whose first bytes are the clear header it vouches for.
    bool Seal(u64 session, u32 counter, std::span<const u8> plain, std::vector<u8>& packet) const;
    // `sealed` follows `header` in the packet.
    bool Open(u64 session, u32 counter, std::span<const u8> header, std::span<const u8> sealed,
              std::vector<u8>& plain) const;

private:
    struct Free {
        void operator()(evp_aead_ctx_st* ctx) const;
    };
    std::unique_ptr<evp_aead_ctx_st, Free> ctx_;
};

// Takes each counter once. A packet sent along two paths arrives twice, and one that somebody kept
// and sends again later is refused.
class ReplayWindow {
public:
    static constexpr u32 Size = 1024;

    bool Accept(u32 counter);
    void Reset() {
        *this = {};
    }

private:
    std::bitset<Size> seen_;
    u32 newest_ = 0;
    bool any_ = false;
};

} // namespace Core::Net::P2P
