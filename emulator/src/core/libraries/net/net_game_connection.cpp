// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <span>
#include <tuple>
#include <utility>
#include <vector>

#include <fmt/format.h>

#include "common/logging/log.h"
#include "core/libraries/net/net.h"
#include "core/libraries/net/net_game_connection.h"
#include "core/libraries/net/net_log.h"
#include "core/net/guest_net.h"
#include "core/net/unreal_connection.h"

namespace Libraries::Net::GameConnection {

namespace {

using Core::Net::Unreal::Clock;

constexpr u16 GameVport = 7777;
constexpr size_t MaxConnections = 32;
constexpr size_t MaxEvents = 48;
constexpr auto EventsShown = std::chrono::seconds{30};
constexpr size_t FullReportsPerMinute = 12;
constexpr auto GuestGoneAfter = std::chrono::seconds{10}; // silent: it does not hold a host back

// Socket, then the peer's address, port and vport: a player who connects again to a host does it
// from another vport.
using Key = std::tuple<OrbisNetId, u32, u16, u16>;

constexpr u32 HeldUntil = 64; // bunches unconfirmed: the slowdown is over, for the log

struct Entry {
    Core::Net::Unreal::Connection connection;
    bool reported = false;
    bool held = false;
    std::optional<Clock::time_point> socket_closed;
};

struct Event {
    Clock::time_point at;
    std::string text;
};

std::mutex g_mutex; // taken last: nothing is called with it held but the logger
std::map<Key, Entry> g_connections;
std::map<OrbisNetId, bool> g_game_sockets; // whether it is bound to GameVport
std::deque<Event> g_events;
std::deque<Clock::time_point> g_full_reports; // of the last minute

std::string PeerName(const Key& key) {
    const auto& [s, addr, port, vport] = key;
    const u32 ip = sceNetNtohl(addr);
    return fmt::format("{}.{}.{}.{}:{} vport {}", ip >> 24, (ip >> 16) & 0xff, (ip >> 8) & 0xff,
                       ip & 0xff, sceNetNtohs(port), sceNetNtohs(vport));
}

void Report(const Key& key, Entry& entry, std::string_view why, Clock::time_point now) {
    if (std::exchange(entry.reported, true)) {
        return;
    }
    const auto lines = entry.connection.Describe(now);
    LOG_INFO(Lib_Net, "P2P game connection with {} (socket {}) ended, {}: {}", PeerName(key),
             std::get<0>(key), why, lines.front());
    while (!g_full_reports.empty() && now - g_full_reports.front() > std::chrono::minutes{1}) {
        g_full_reports.pop_front();
    }
    if (g_full_reports.size() >= FullReportsPerMinute) {
        return;
    }
    g_full_reports.push_back(now);
    for (const Event& event : g_events) {
        if (now - event.at < EventsShown) {
            LOG_INFO(Lib_Net, "  before it, -{} ms: {}",
                     std::chrono::duration_cast<std::chrono::milliseconds>(now - event.at).count(),
                     event.text);
        }
    }
    for (size_t i = 1; i < lines.size(); ++i) {
        LOG_INFO(Lib_Net, "  datagram {}", lines[i]);
    }
}

// SHADPS4_P2P_RECORD=<file>: every P2P datagram of the title as it leaves and as it arrives, names
// and voices included, for tools/bench/traffic.mjs. Before each: ms since the first one (32 bits),
// sent (16), length (16), the peer's address (32), port (16) and vport (16), all little-endian.
void Record(bool sent, std::span<const u8> datagram, const OrbisNetSockaddrIn& peer,
            Clock::time_point now) {
    static std::FILE* const file = [] {
        const char* path = std::getenv("SHADPS4_P2P_RECORD");
        return path != nullptr && *path != '\0' ? std::fopen(path, "wb") : nullptr;
    }();
    if (file == nullptr) {
        return;
    }
    static std::mutex mutex;
    static const Clock::time_point first = now;
    std::array<u8, 16> head{};
    const auto put = [&](size_t at, u32 value, size_t bytes) {
        std::memcpy(&head[at], &value, bytes);
    };
    const auto since = std::chrono::duration_cast<std::chrono::milliseconds>(now - first);
    std::scoped_lock lock{mutex};
    put(0, static_cast<u32>(since.count()), 4);
    put(4, sent ? 1 : 0, 2);
    put(6, static_cast<u32>(datagram.size()), 2);
    put(8, sceNetNtohl(peer.sin_addr), 4);
    put(12, sceNetNtohs(peer.sin_port), 2);
    put(14, sceNetNtohs(peer.sin_vport), 2);
    std::fwrite(head.data(), 1, head.size(), file);
    std::fwrite(datagram.data(), 1, datagram.size(), file);
    std::fflush(file);
}

void MakeRoom() {
    if (g_connections.size() < MaxConnections) {
        return;
    }
    g_connections.erase(std::ranges::min_element(g_connections, {}, [](const auto& entry) {
        return entry.second.connection.LastUsed();
    }));
}

bool IsGameSocket(OrbisNetId s) {
    {
        std::scoped_lock lock{g_mutex};
        if (const auto it = g_game_sockets.find(s); it != g_game_sockets.end()) {
            return it->second;
        }
    }
    u16 udp_port = 0;
    u16 vport = 0;
    const bool game = Core::Net::P2PSocketGetName(s, &udp_port, &vport).error ==
                          Core::Net::Host::Error::Ok &&
                      vport == GameVport;
    std::scoped_lock lock{g_mutex};
    return g_game_sockets[s] = game;
}

} // namespace

std::chrono::milliseconds NoteDatagram(OrbisNetId s, bool sent, const void* data, s64 bytes,
                                       const OrbisNetSockaddr* addr, u32 len) {
    using std::chrono::milliseconds;
    if (data == nullptr || bytes <= 0 || addr == nullptr ||
        addr->sa_family != ORBIS_NET_AF_INET || len < sizeof(OrbisNetSockaddrIn)) {
        return milliseconds::zero();
    }
    OrbisNetSockaddrIn in;
    std::memcpy(&in, addr, sizeof(in));
    const auto now = Clock::now();
    const std::span datagram{static_cast<const u8*>(data), static_cast<size_t>(bytes)};
    if (in.sin_vport != 0) {
        Record(sent, datagram, in, now);
    }
    if (in.sin_vport == 0 || (sceNetNtohs(in.sin_vport) != GameVport && !IsGameSocket(s))) {
        return milliseconds::zero();
    }
    const Key key{s, in.sin_addr, in.sin_port, in.sin_vport};
    std::scoped_lock lock{g_mutex};
    const auto known = g_connections.find(key);
    if (known == g_connections.end()) {
        MakeRoom();
    } else if (known->second.socket_closed) {
        // A closed socket's number is given to the next one, which may well talk to the same host.
        known->second = {};
    } else if (known->second.connection.Reopens(sent, datagram, now)) {
        Report(key, known->second, "another one opened from the same address", now);
        known->second = {};
    }
    Entry& entry = g_connections[key];
    entry.connection.Note(sent, datagram, now);
    if (entry.connection.ClosedAt() != now) {
        if (!sent) {
            return milliseconds::zero();
        }
        const auto hold = entry.connection.Hold(now);
        // Not held is not over: it may be another datagram of the same frame.
        const bool holds = hold > Clock::duration::zero() ||
                           (entry.held && entry.connection.Unconfirmed() >= HeldUntil);
        if (std::exchange(entry.held, holds) != holds) {
            LOG_INFO(Lib_Net, "P2P game connection with {} (socket {}): {}", PeerName(key), s,
                     holds ? "the host is silent, the game is slowed down so as not to give up"
                           : "the host is back, the game runs at full speed again");
        }
        return std::chrono::duration_cast<milliseconds>(hold);
    }
    if (entry.reported) {
        LOG_INFO(Lib_Net, "P2P game connection with {} (socket {}): closed by {} afterwards",
                 PeerName(key), s, Core::Net::Unreal::Name(entry.connection.Closed()));
    }
    Report(key, entry, "close packet seen", now);
    return milliseconds::zero();
}

void SocketClosed(OrbisNetId s) {
    const auto now = Clock::now();
    std::scoped_lock lock{g_mutex};
    g_game_sockets.erase(s);
    for (auto& [key, entry] : g_connections) {
        if (std::get<0>(key) == s && !entry.socket_closed) {
            entry.socket_closed = now;
            Report(key, entry, "socket closed by this player's game", now);
        }
    }
    // Only the newest entry is of use from here on, to LatestToHost.
    const auto newest = std::ranges::max_element(g_connections, {}, [](const auto& entry) {
        return entry.second.connection.Opened();
    });
    for (auto it = g_connections.begin(); it != g_connections.end();) {
        it = it != newest && std::get<0>(it->first) == s ? g_connections.erase(it) : std::next(it);
    }
}

void PeerGone(u32 addr, u16 port, std::string_view why) {
    if (addr == 0 || port == 0) {
        return;
    }
    const auto now = Clock::now();
    std::scoped_lock lock{g_mutex};
    for (auto& [key, entry] : g_connections) {
        if (std::get<1>(key) == addr && std::get<2>(key) == port) {
            Report(key, entry, why, now);
        }
    }
}

void NoteEvent(std::string text) {
    std::scoped_lock lock{g_mutex};
    if (g_events.size() == MaxEvents) {
        g_events.pop_front();
    }
    g_events.push_back({Clock::now(), std::move(text)});
}

std::optional<State> LatestToHost() {
    std::scoped_lock lock{g_mutex};
    const std::pair<const Key, Entry>* latest = nullptr;
    for (const auto& entry : g_connections) {
        if (entry.second.connection.Outgoing() &&
            (!latest || entry.second.connection.Opened() > latest->second.connection.Opened())) {
            latest = &entry;
        }
    }
    if (!latest) {
        return std::nullopt;
    }
    const auto& connection = latest->second.connection;
    State state{.addr = std::get<1>(latest->first),
                .port = std::get<2>(latest->first),
                .opened = connection.Opened(),
                .first_received = connection.FirstReceived(),
                .last_received = connection.LastReceived(),
                .closed = connection.ClosedAt(),
                .closed_by = std::string{Name(connection.Closed())}};
    if (!state.closed) {
        state.closed = latest->second.socket_closed;
    }
    return state;
}

size_t Guests() {
    const auto now = Clock::now();
    std::scoped_lock lock{g_mutex};
    return std::ranges::count_if(g_connections, [&](const auto& entry) {
        const auto& connection = entry.second.connection;
        const auto heard = connection.LastReceived();
        return !connection.Outgoing() && !entry.second.socket_closed &&
               connection.Closed() == Core::Net::Unreal::ClosedBy::Nobody && heard &&
               now - *heard < GuestGoneAfter;
    });
}

} // namespace Libraries::Net::GameConnection
