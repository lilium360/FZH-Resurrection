// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <charconv>
#include <cstring>
#include <tuple>
#include <fmt/format.h>

#include "core/net/p2p_endpoint.h"

namespace Core::Net::P2P {

namespace {

constexpr u32 VirtualNetwork = 0x64400000; // 100.64.0.0
constexpr u16 VirtualPort = 3658;

auto Canonical(const Endpoint& e) {
    std::array<u8, 16> address{};
    u16 port = 0;
    u32 scope = 0;
    if (e.Family() == AF_INET) {
        const auto* in = reinterpret_cast<const sockaddr_in*>(&e.addr);
        std::memcpy(address.data(), &in->sin_addr, 4);
        port = in->sin_port;
    } else if (e.Family() == AF_INET6) {
        const auto* in6 = reinterpret_cast<const sockaddr_in6*>(&e.addr);
        std::memcpy(address.data(), &in6->sin6_addr, 16);
        port = in6->sin6_port;
        scope = in6->sin6_scope_id;
    }
    return std::tuple{e.Family(), address, port, scope};
}

} // namespace

Endpoint Endpoint::FromSockaddr(const sockaddr* sa, socklen_t len) {
    Endpoint e;
    std::memcpy(&e.addr, sa, std::min<size_t>(static_cast<size_t>(len), sizeof(e.addr)));
    return e;
}

Endpoint Endpoint::IPv4(const char* dotted, u16 port) {
    Endpoint e;
    auto* in = reinterpret_cast<sockaddr_in*>(&e.addr);
    in->sin_family = AF_INET;
    in->sin_port = htons(port);
    inet_pton(AF_INET, dotted, &in->sin_addr);
    return e;
}

std::optional<Endpoint> Endpoint::Parse(std::string_view text) {
    const size_t colon = text.rfind(':');
    if (colon == std::string_view::npos || colon == 0) {
        return std::nullopt;
    }
    const std::string_view digits = text.substr(colon + 1);
    u16 port = 0;
    const auto [end, error] = std::from_chars(digits.data(), digits.data() + digits.size(), port);
    if (error != std::errc{} || end != digits.data() + digits.size() || port == 0) {
        return std::nullopt;
    }
    std::string host{text.substr(0, colon)};
    Endpoint e;
    if (host.front() == '[' && host.back() == ']') {
        host = host.substr(1, host.size() - 2);
        auto* in6 = reinterpret_cast<sockaddr_in6*>(&e.addr);
        if (inet_pton(AF_INET6, host.c_str(), &in6->sin6_addr) != 1) {
            return std::nullopt;
        }
        in6->sin6_family = AF_INET6;
        in6->sin6_port = htons(port);
        return e;
    }
    auto* in = reinterpret_cast<sockaddr_in*>(&e.addr);
    if (inet_pton(AF_INET, host.c_str(), &in->sin_addr) != 1) {
        return std::nullopt;
    }
    in->sin_family = AF_INET;
    in->sin_port = htons(port);
    return e;
}

socklen_t Endpoint::Length() const {
    return Family() == AF_INET6 ? sizeof(sockaddr_in6) : sizeof(sockaddr_in);
}

u16 Endpoint::Port() const {
    return ntohs(std::get<2>(Canonical(*this)));
}

std::string Endpoint::Text() const {
    char address[INET6_ADDRSTRLEN] = "?";
    if (Family() == AF_INET6) {
        inet_ntop(AF_INET6, &reinterpret_cast<const sockaddr_in6*>(&addr)->sin6_addr, address,
                  sizeof(address));
        return fmt::format("[{}]:{}", address, Port());
    }
    if (Family() == AF_INET) {
        inet_ntop(AF_INET, &reinterpret_cast<const sockaddr_in*>(&addr)->sin_addr, address,
                  sizeof(address));
    }
    return fmt::format("{}:{}", address, Port());
}

bool Endpoint::operator<(const Endpoint& other) const {
    return Canonical(*this) < Canonical(other);
}

bool Endpoint::operator==(const Endpoint& other) const {
    return Canonical(*this) == Canonical(other);
}

Endpoint VirtualAddress(PlayerId id) {
    Endpoint e;
    auto* in = reinterpret_cast<sockaddr_in*>(&e.addr);
    in->sin_family = AF_INET;
    in->sin_port = htons(VirtualPort);
    in->sin_addr.s_addr = htonl(VirtualNetwork | (id & PlayerIdMask));
    return e;
}

std::optional<PlayerId> PlayerAt(const Endpoint& address) {
    if (address.Family() != AF_INET || address.Port() != VirtualPort) {
        return std::nullopt;
    }
    const u32 ip = ntohl(reinterpret_cast<const sockaddr_in*>(&address.addr)->sin_addr.s_addr);
    if ((ip & ~PlayerIdMask) != VirtualNetwork) {
        return std::nullopt;
    }
    return ip & PlayerIdMask;
}

} // namespace Core::Net::P2P
