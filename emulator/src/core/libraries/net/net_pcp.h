// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

// Asks the router to forward a UDP port with PCP (RFC 6887), or with NAT-PMP (RFC 6886) if it only
// knows that one. Many routers without UPnP, or with it switched off, answer one of the two.

#pragma once

#include <array>
#include <optional>

#include "common/types.h"
#include "core/net/p2p_endpoint.h"

namespace Libraries::Net {

struct ForwardedPort {
    const char* protocol = "";
    u32 external_addr = 0; // network order; 0 if the router does not say
    u16 external_port = 0; // host order
    u32 lifetime = 0;      // seconds until it has to be asked for again
};

constexpr u16 PcpPort = 5351;

// `gateway`: the router, at PcpPort. `nonce` has to be the same each time for the same port: with it
// the router knows whose forwarding it is. A lifetime of 0 ends the forwarding. Waits up to two
// seconds for an answer.
std::optional<ForwardedPort> AskToForward(const Core::Net::P2P::Endpoint& gateway, u16 port,
                                          u16 wanted_external, u32 lifetime,
                                          const std::array<u8, 12>& nonce);

} // namespace Libraries::Net
