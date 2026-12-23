// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <optional>
#include <string>
#include <string_view>

#include "core/net/host_net.h"

namespace Core::Net::P2P {

struct Endpoint {
    sockaddr_storage addr{};

    static Endpoint FromSockaddr(const sockaddr* sa, socklen_t len);
    static Endpoint IPv4(const char* dotted, u16 port);
    // "1.2.3.4:5" or "[2001:db8::1]:5".
    static std::optional<Endpoint> Parse(std::string_view text);
    int Family() const {
        return addr.ss_family;
    }
    socklen_t Length() const;
    const sockaddr* Sockaddr() const {
        return reinterpret_cast<const sockaddr*>(&addr);
    }
    u16 Port() const; // host byte order
    std::string Text() const;
    bool operator<(const Endpoint& other) const;
    bool operator==(const Endpoint& other) const;
};

// A player as the title and everything above the transport know it: the account's number on the
// server, and an address made of it (100.64.0.0/10, port 3658) that is the same on every PC and
// stays the same whatever happens to the player's real one. It never leaves this PC.
using PlayerId = u32;
constexpr PlayerId PlayerIdMask = 0x3fffff;

Endpoint VirtualAddress(PlayerId id);
std::optional<PlayerId> PlayerAt(const Endpoint& address);

} // namespace Core::Net::P2P
