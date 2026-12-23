// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <functional>
#include <utility>
#ifdef __linux__
#include <fstream>
#include <sstream>
#endif

#include "core/libraries/net/net_local_addresses.h"
#include "core/net/p2p_endpoint.h"

#ifdef _WIN32
#include <iphlpapi.h>
#else
#include <ifaddrs.h>
#include <net/if.h>
#endif

namespace Libraries::Net {

namespace {

using Core::Net::P2P::Endpoint;

constexpr size_t MaxAddresses = 3;

bool IsPrivate(const sockaddr_in& in) {
    const u32 ip = ntohl(in.sin_addr.s_addr);
    return (ip >> 24) == 10 || (ip >> 20) == 0xac1 || (ip >> 16) == 0xc0a8;
}

bool IsGlobal(const sockaddr_in6& in6) {
    return (reinterpret_cast<const u8*>(&in6.sin6_addr)[0] & 0xe0) == 0x20; // 2000::/3
}

// (how good it is, lower first; the address)
using Found = std::vector<std::pair<int, std::string>>;

void Add(Found& found, int family, const sockaddr* sa, u16 port, int rank) {
    Endpoint e = Endpoint::FromSockaddr(
        sa, family == AF_INET6 ? sizeof(sockaddr_in6) : sizeof(sockaddr_in));
    if (family == AF_INET6) {
        auto* in6 = reinterpret_cast<sockaddr_in6*>(&e.addr);
        if (!IsGlobal(*in6)) {
            return;
        }
        in6->sin6_port = htons(port);
        in6->sin6_scope_id = 0;
    } else {
        auto* in = reinterpret_cast<sockaddr_in*>(&e.addr);
        if (!IsPrivate(*in)) {
            return;
        }
        in->sin_port = htons(port);
    }
    found.emplace_back(rank, e.Text());
}

#ifdef _WIN32
// Those that are up.
void ForEachAdapter(int family, const std::function<void(const IP_ADAPTER_ADDRESSES&)>& what) {
    std::vector<u8> buffer(32 * 1024);
    ULONG size = static_cast<ULONG>(buffer.size());
    constexpr ULONG flags = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST |
                            GAA_FLAG_SKIP_DNS_SERVER | GAA_FLAG_INCLUDE_GATEWAYS;
    auto* first = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data());
    ULONG result = GetAdaptersAddresses(family, flags, nullptr, first, &size);
    if (result == ERROR_BUFFER_OVERFLOW) {
        buffer.resize(size);
        first = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data());
        result = GetAdaptersAddresses(family, flags, nullptr, first, &size);
    }
    if (result != NO_ERROR) {
        return;
    }
    for (const auto* adapter = first; adapter; adapter = adapter->Next) {
        if (adapter->OperStatus == IfOperStatusUp &&
            adapter->IfType != IF_TYPE_SOFTWARE_LOOPBACK) {
            what(*adapter);
        }
    }
}
#endif

Found Find(int family, u16 port) {
    Found found;
#ifdef _WIN32
    ForEachAdapter(family, [&](const IP_ADAPTER_ADDRESSES& adapter) {
        for (const auto* a = adapter.FirstUnicastAddress; a; a = a->Next) {
            if (a->DadState != IpDadStatePreferred) {
                continue;
            }
            // A temporary IPv6 address is what the PC shows outside anyway.
            const bool lasting = family == AF_INET6 && a->SuffixOrigin != IpSuffixOriginRandom;
            Add(found, family, a->Address.lpSockaddr, port,
                (adapter.FirstGatewayAddress ? 0 : 2) + (lasting ? 1 : 0));
        }
    });
#else
    ifaddrs* first = nullptr;
    if (getifaddrs(&first) != 0) {
        return found;
    }
    for (const auto* a = first; a; a = a->ifa_next) {
        if (a->ifa_addr && a->ifa_addr->sa_family == family && (a->ifa_flags & IFF_UP) &&
            !(a->ifa_flags & IFF_LOOPBACK)) {
            Add(found, family, a->ifa_addr, port, 0);
        }
    }
    freeifaddrs(first);
#endif
    return found;
}

std::vector<std::string> Best(Found found) {
    std::ranges::stable_sort(found, {}, &Found::value_type::first);
    std::vector<std::string> best;
    for (auto& [_, address] : found) {
        if (best.size() < MaxAddresses && std::ranges::find(best, address) == best.end()) {
            best.push_back(std::move(address));
        }
    }
    return best;
}

} // namespace

std::vector<std::string> LocalIPv4Addresses(u16 port) {
    return Best(Find(AF_INET, port));
}

std::vector<std::string> LocalIPv6Addresses(u16 port) {
    return Best(Find(AF_INET6, port));
}

std::vector<std::string> Gateways() {
    std::vector<std::string> found;
    const auto add = [&](const in_addr& ip) {
        char text[INET_ADDRSTRLEN]{};
        inet_ntop(AF_INET, &ip, text, sizeof(text));
        if (ip.s_addr != 0 && std::ranges::find(found, text) == found.end()) {
            found.emplace_back(text);
        }
    };
#ifdef _WIN32
    ForEachAdapter(AF_INET, [&](const IP_ADAPTER_ADDRESSES& adapter) {
        for (const auto* g = adapter.FirstGatewayAddress; g; g = g->Next) {
            add(reinterpret_cast<const sockaddr_in*>(g->Address.lpSockaddr)->sin_addr);
        }
    });
#elif defined(__linux__)
    std::ifstream routes{"/proc/net/route"}; // name, destination, gateway, ...; in hex
    std::string line;
    std::getline(routes, line);
    while (std::getline(routes, line)) {
        std::istringstream in{line};
        std::string name;
        u32 destination = 0;
        u32 gateway = 0;
        if (in >> name >> std::hex >> destination >> gateway && destination == 0) {
            add(in_addr{gateway});
        }
    }
#endif
    return found;
}

} // namespace Libraries::Net
