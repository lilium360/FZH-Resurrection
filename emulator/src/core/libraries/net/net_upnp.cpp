// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <future>
#include <memory>
#include <utility>
#include <upnperrors.h>
#include "common/logging/log.h"
#include "core/libraries/net/net_local_addresses.h"
#include "core/libraries/net/net_p2p.h"
#include "core/libraries/net/net_pcp.h"
#include "net_upnp.h"

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <net/if.h>
#endif

namespace Libraries::Net {

UPnPClient& UPnPClient::Instance() {
    static UPnPClient instance;
    return instance;
}

UPnPClient::~UPnPClient() {
    StopMapping();
    if (m_thread.joinable())
        m_thread.join();
    if (m_available.load())
        FreeUPNPUrls(&m_urls);
}

void UPnPClient::Start() {
    if (!m_p2p_features_enabled.load()) {
        LOG_INFO(Lib_Net, "UPNP: skipped because Matching2 is disabled");
        return;
    }

    bool expected = false;
    if (!m_started.compare_exchange_strong(expected, true))
        return;
    LOG_INFO(Lib_Net, "UPNP: starting discovery thread");
    m_thread = std::thread(&UPnPClient::DiscoverThread, this);
}

void UPnPClient::SetP2PFeaturesEnabled(bool enabled) {
    m_p2p_features_enabled.store(enabled);
}

bool UPnPClient::WaitReady(int timeout_ms) {
    std::unique_lock lock(m_mutex);
    m_cv.wait_for(lock, std::chrono::milliseconds(timeout_ms), [this] { return m_done.load(); });
    return m_available.load();
}

bool UPnPClient::IsAvailable() const {
    return m_available.load();
}

u32 UPnPClient::GetExternalIp() const {
    return m_external_ip_nbo.load();
}

std::string UPnPClient::GetExternalIpString() const {
    return m_available.load() ? std::string(m_external_ip_str) : std::string{};
}

u16 UPnPClient::GetExternalPort() const {
    return m_external_port.load();
}

void UPnPClient::DiscoverThread() {
    int error = 0;
    UPNPDev* devlist = upnpDiscover(2000, nullptr, nullptr, UPNP_LOCAL_PORT_ANY, 0, 2, &error);

    if (!devlist) {
        LOG_INFO(Lib_Net, "UPNP: no IGD found (error={})", error);
        m_done = true;
        m_cv.notify_all();
        return;
    }

    char wan_addr[40]{};
    const int ret = UPNP_GetValidIGD(devlist, &m_urls, &m_data, m_lan_addr, sizeof(m_lan_addr),
                                     wan_addr, sizeof(wan_addr));
    freeUPNPDevlist(devlist);

    if (ret != 1) {
        LOG_INFO(Lib_Net, "UPNP: no valid IGD (ret={})", ret);
        m_done = true;
        m_cv.notify_all();
        return;
    }

    char external_ip[40]{};
    if (UPNP_GetExternalIPAddress(m_urls.controlURL, m_data.first.servicetype, external_ip) !=
        UPNPCOMMAND_SUCCESS) {
        LOG_WARNING(Lib_Net, "UPNP: IGD found but failed to get external IP");
        FreeUPNPUrls(&m_urls);
        m_done = true;
        m_cv.notify_all();
        return;
    }

    u32 ip_nbo = 0;
    inet_pton(AF_INET, external_ip, &ip_nbo);
    m_external_ip_nbo.store(ip_nbo);
    std::strncpy(m_external_ip_str, external_ip, sizeof(m_external_ip_str) - 1);
    m_available = true;

    LOG_INFO(Lib_Net, "UPNP: IGD found - external IP={} lan={} (port mapping available)",
             external_ip, m_lan_addr);

    m_done = true;
    m_cv.notify_all();
}

namespace {

constexpr u32 LeaseSeconds = 2 * 3600;
constexpr const char* Description = "shadPS4"; // what the router's page shows
// Taken by somebody else, or by a rule the player made by hand.
constexpr int ConflictInMappingEntry = 718;

// The router tells by it that a later request is about the same forwarding, also after a crash.
std::array<u8, 12> PcpNonce(u16 port) {
    std::array<u8, 12> nonce{'f', 'z', 'h', ' ', 'p', '2', 'p', ' ', 'p', 'c'};
    nonce[10] = static_cast<u8>(port >> 8);
    nonce[11] = static_cast<u8>(port);
    return nonce;
}

// The external ports to ask for, one after the other. A provider that shares an address among homes
// leaves each of them only some of its ports: the one a STUN server sees is one of ours, and those
// next to it are too.
std::vector<u16> ExternalPorts(u16 current, u16 port) {
    std::vector<u16> ports;
    if (current != 0) {
        ports.push_back(current);
    }
    ports.push_back(port);
    u32 addr = 0;
    u16 seen = 0;
    if (GetP2PObservedAddress(&addr, &seen) && seen != 0) {
        seen = ntohs(seen);
        ports.insert(ports.end(), {seen, static_cast<u16>(seen ^ 1), static_cast<u16>(seen ^ 2)});
    }
    for (int i = 1; i <= 2; ++i) {
        ports.push_back(static_cast<u16>(40'000 + (port * 7 + i * 4001) % 20'000));
    }
    return ports;
}

} // namespace

std::optional<std::chrono::seconds> UPnPClient::AskPcp(u16 port) {
    for (const std::string& router : Gateways()) {
        const auto gateway = Core::Net::P2P::Endpoint::IPv4(router.c_str(), PcpPort);
        const auto forwarded = AskToForward(gateway, port, port, LeaseSeconds, PcpNonce(port));
        if (!forwarded || forwarded->external_port == 0) {
            continue;
        }
        m_external_port = forwarded->external_port;
        if (forwarded->external_addr != 0) {
            m_external_ip_nbo = forwarded->external_addr;
        }
        m_pcp_router = router;
        LOG_INFO(Lib_Net, "{}: the router forwards UDP port {} to {} for {} s", forwarded->protocol,
                 forwarded->external_port, port, forwarded->lifetime);
        return std::chrono::seconds(std::max<u32>(60, forwarded->lifetime / 2));
    }
    return std::nullopt;
}

std::optional<std::chrono::seconds> UPnPClient::AskUpnp(u16 port) {
    for (int waited = 0; !WaitReady(200); waited += 200) {
        if (m_done || waited >= 10'000 || m_map_stop) {
            return std::nullopt;
        }
    }
    const auto& control = m_urls.controlURL;
    const auto& service = m_data.first.servicetype;
    const std::string internal = std::to_string(port);
    if (m_upnp_port == 0) {
        RemoveLeftovers(port);
    }
    int error = 0;
    for (const u16 wanted : ExternalPorts(m_upnp_port, port)) {
        const std::string external = std::to_string(wanted);
        char client[40]{};
        char client_port[8]{};
        if (UPNP_GetSpecificPortMappingEntry(control, service, external.c_str(), "UDP", nullptr,
                                             client, client_port, nullptr, nullptr,
                                             nullptr) == UPNPCOMMAND_SUCCESS) {
            if (std::strcmp(client, m_lan_addr) != 0 || internal != client_port) {
                LOG_INFO(Lib_Net, "UPNP: the router's UDP port {} belongs to {}:{}", wanted, client,
                         client_port);
                error = ConflictInMappingEntry;
                continue;
            }
            // This run's own: some routers refuse to renew one that is there.
            UPNP_DeletePortMapping(control, service, external.c_str(), "UDP", nullptr);
        }
        std::string lease = std::to_string(LeaseSeconds);
        error = UPNP_AddPortMapping(control, service, external.c_str(), internal.c_str(),
                                    m_lan_addr, Description, "UDP", nullptr, lease.c_str());
        // 725 says that it only knows forwardings without an end; others just say no.
        if (error != UPNPCOMMAND_SUCCESS && error != ConflictInMappingEntry) {
            lease = "0";
            error = UPNP_AddPortMapping(control, service, external.c_str(), internal.c_str(),
                                        m_lan_addr, Description, "UDP", nullptr, lease.c_str());
        }
        if (error == UPNPCOMMAND_SUCCESS) {
            m_external_port = wanted;
            const u16 before = std::exchange(m_upnp_port, wanted);
            if (before != 0 && before != wanted) {
                RemoveMapping(before);
            }
            LOG_INFO(Lib_Net, "UPNP: the router forwards UDP port {} to {}{}", wanted, port,
                     lease == "0" ? ", without an end" : "");
            return std::chrono::seconds(LeaseSeconds / 2);
        }
        LOG_DEBUG(Lib_Net, "UPNP: not port {}: {}", wanted, strupnperror(error));
    }
    LOG_WARNING(Lib_Net, "UPNP: the router does not forward UDP port {} ({})", port,
                strupnperror(error));
    return std::nullopt;
}

void UPnPClient::KeepForwarded(u16 port) {
    constexpr std::chrono::seconds Retries[] = {std::chrono::seconds(30), std::chrono::minutes(2),
                                                std::chrono::minutes(10)};
    size_t refused = 0;
    for (;;) {
        auto next = AskPcp(port);
        if (!next && !m_map_stop) {
            next = AskUpnp(port);
        }
        if (!next) {
            m_external_port = 0;
            if (refused == 0) {
                LOG_INFO(Lib_Net, "The router does not forward UDP port {}: asked again later",
                         port);
            }
            next = Retries[std::min(refused++, std::size(Retries) - 1)];
        } else {
            refused = 0;
        }
        std::unique_lock lock{m_stop_mutex};
        if (m_stop_cv.wait_for(lock, *next, [this] { return m_map_stop.load(); })) {
            break;
        }
    }
    if (!m_pcp_router.empty()) {
        AskToForward(Core::Net::P2P::Endpoint::IPv4(m_pcp_router.c_str(), PcpPort), port, 0, 0,
                     PcpNonce(port));
        m_pcp_router.clear();
        LOG_INFO(Lib_Net, "The router no longer forwards UDP port {}", port);
    }
    if (const u16 external = std::exchange(m_upnp_port, 0); external != 0) {
        RemoveMapping(external);
    }
    m_external_port = 0;
}

void UPnPClient::StopMapping() {
    {
        std::scoped_lock lock{m_stop_mutex};
        m_map_stop = true;
    }
    m_stop_cv.notify_all();
    if (m_map_thread.joinable()) {
        m_map_thread.join();
    }
    m_map_stop = false;
    m_map_port = 0;
}

void UPnPClient::MapPortAsync(u16 port) {
    std::scoped_lock lock{m_map_mutex};
    StopMapping();
    m_map_port = port;
    m_map_thread = std::thread([this, port] { KeepForwarded(port); });
}

void UPnPClient::UnmapPort(u16 port) {
    std::scoped_lock lock{m_map_mutex};
    if (m_map_port == port) {
        StopMapping();
    }
}

void UPnPClient::Leave() {
    auto left = std::make_shared<std::promise<void>>();
    auto done = left->get_future();
    std::thread([this, left] {
        std::scoped_lock lock{m_map_mutex};
        StopMapping();
        left->set_value();
    }).detach();
    done.wait_for(std::chrono::milliseconds(1500));
}

// What a run that crashed left open towards this PC's `port`.
void UPnPClient::RemoveLeftovers(u16 port) {
    const std::string wanted = std::to_string(port);
    std::vector<u16> left;
    for (int i = 0; i < 256; ++i) {
        char external[8]{};
        char client[40]{};
        char internal[8]{};
        char protocol[8]{};
        char description[80]{};
        char enabled[8]{};
        char remote[64]{};
        char lease[16]{};
        if (UPNP_GetGenericPortMappingEntry(m_urls.controlURL, m_data.first.servicetype,
                                            std::to_string(i).c_str(), external, client, internal,
                                            protocol, description, enabled, remote,
                                            lease) != UPNPCOMMAND_SUCCESS) {
            break;
        }
        if (std::strcmp(protocol, "UDP") == 0 && std::strcmp(client, m_lan_addr) == 0 &&
            wanted == internal && std::strcmp(description, Description) == 0) {
            left.push_back(static_cast<u16>(std::atoi(external)));
        }
    }
    for (const u16 external : left) {
        RemoveMapping(external);
    }
}

void UPnPClient::RemoveMapping(u16 external_port) {
    if (!m_available.load())
        return;

    const std::string port_str = std::to_string(external_port);
    UPNP_DeletePortMapping(m_urls.controlURL, m_data.first.servicetype, port_str.c_str(), "UDP",
                           nullptr);

    LOG_INFO(Lib_Net, "UPNP: removed UDP port mapping {}", external_port);
}

} // namespace Libraries::Net
