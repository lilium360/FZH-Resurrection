// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

// Keeps the end of every game connection (Unreal's, on P2P port 7777) and writes it to the log when
// the connection ends, with what happened on the network before: which side closed it is in there.

#pragma once

#include <chrono>
#include <optional>
#include <string>
#include <string_view>

#include "common/types.h"
#include "core/libraries/net/net_types.h"

namespace Libraries::Net::GameConnection {

// Returns how long the title's thread has to wait before it goes on: see Connection::Hold.
std::chrono::milliseconds NoteDatagram(OrbisNetId s, bool sent, const void* data, s64 bytes,
                                       const OrbisNetSockaddr* addr, u32 len);
// The title closed socket `s`.
void SocketClosed(OrbisNetId s);
// The player at this address left the room or is unreachable. Network order.
void PeerGone(u32 addr, u16 port, std::string_view why);
// Something that may explain a connection that ends soon after.
void NoteEvent(std::string text);

struct State {
    u32 addr = 0; // of the host, network order
    u16 port = 0;
    std::chrono::steady_clock::time_point opened{};
    std::optional<std::chrono::steady_clock::time_point> first_received;
    std::optional<std::chrono::steady_clock::time_point> last_received;
    std::optional<std::chrono::steady_clock::time_point> closed; // by either game, or its socket
    std::string closed_by = "nobody";                            // "us", "peer" or "nobody"
};
// The newest connection this player's game opened to a host.
std::optional<State> LatestToHost();
// The players whose game goes on in this one: it is their host, and ends with it.
size_t Guests();

} // namespace Libraries::Net::GameConnection
