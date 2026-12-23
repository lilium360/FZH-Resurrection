// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <cstring>

#include <openssl/evp.h>
#include <openssl/hmac.h>

#include "core/net/p2p_seal.h"

namespace Core::Net::P2P {

namespace {

std::array<u8, 12> Nonce(u64 session, u32 counter) {
    std::array<u8, 12> nonce;
    for (size_t i = 0; i < 8; ++i) {
        nonce[i] = static_cast<u8>(session >> (8 * i));
    }
    for (size_t i = 0; i < 4; ++i) {
        nonce[8 + i] = static_cast<u8>(counter >> (8 * i));
    }
    return nonce;
}

} // namespace

std::array<u8, 32> HmacSha256(std::span<const u8> key, std::span<const u8> message) {
    std::array<u8, 32> out{};
    unsigned int len = static_cast<unsigned int>(out.size());
    HMAC(EVP_sha256(), key.data(), static_cast<int>(key.size()), message.data(), message.size(),
         out.data(), &len);
    return out;
}

void Sealer::Free::operator()(evp_aead_ctx_st* ctx) const {
    EVP_AEAD_CTX_free(ctx);
}

Sealer::Sealer() = default;
Sealer::~Sealer() = default;
Sealer::Sealer(Sealer&&) noexcept = default;
Sealer& Sealer::operator=(Sealer&&) noexcept = default;

Sealer::Sealer(const SecretKey& key) : ctx_(EVP_AEAD_CTX_new()) {
    if (ctx_ && EVP_AEAD_CTX_init(ctx_.get(), EVP_aead_chacha20_poly1305(), key.data(), key.size(),
                                  TagSize, nullptr) != 1) {
        ctx_.reset();
    }
}

bool Sealer::Seal(u64 session, u32 counter, std::span<const u8> plain,
                  std::vector<u8>& packet) const {
    if (!ctx_) {
        return false;
    }
    const auto nonce = Nonce(session, counter);
    const size_t header = packet.size();
    packet.resize(header + plain.size() + TagSize);
    size_t written = 0;
    if (EVP_AEAD_CTX_seal(ctx_.get(), packet.data() + header, &written, packet.size() - header,
                          nonce.data(), nonce.size(), plain.data(), plain.size(), packet.data(),
                          header) != 1) {
        packet.resize(header);
        return false;
    }
    packet.resize(header + written);
    return true;
}

bool Sealer::Open(u64 session, u32 counter, std::span<const u8> header, std::span<const u8> sealed,
                  std::vector<u8>& plain) const {
    if (!ctx_ || sealed.size() < TagSize) {
        return false;
    }
    const auto nonce = Nonce(session, counter);
    plain.resize(sealed.size());
    size_t written = 0;
    if (EVP_AEAD_CTX_open(ctx_.get(), plain.data(), &written, plain.size(), nonce.data(),
                          nonce.size(), sealed.data(), sealed.size(), header.data(),
                          header.size()) != 1) {
        plain.clear();
        return false;
    }
    plain.resize(written);
    return true;
}

bool ReplayWindow::Accept(u32 counter) {
    if (!any_) {
        any_ = true;
        newest_ = counter;
        seen_.set(counter % Size);
        return true;
    }
    if (counter > newest_) {
        if (counter - newest_ >= Size) {
            seen_.reset();
        } else {
            for (u32 i = newest_ + 1; i != counter; ++i) {
                seen_.reset(i % Size);
            }
        }
        newest_ = counter;
        seen_.set(counter % Size);
        return true;
    }
    if (newest_ - counter >= Size || seen_.test(counter % Size)) {
        return false;
    }
    seen_.set(counter % Size);
    return true;
}

} // namespace Core::Net::P2P
