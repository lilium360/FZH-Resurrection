// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include "common/types.h"

#include <miniupnpc.h>
#include <upnpcommands.h>

namespace Libraries::Net {

class UPnPClient {
public:
    static UPnPClient& Instance();

    // Kick off async IGD discovery. Safe to call multiple times — only the first call has effect.
    void Start();
    void SetP2PFeaturesEnabled(bool enabled);

    // Block until discovery completes or timeout_ms elapses. Returns true if IGD was found.
    bool WaitReady(int timeout_ms);

    bool IsAvailable() const;

    // External IP in network byte order as reported by the IGD. 0 if not yet known.
    u32 GetExternalIp() const;

    // External IP as a dotted-decimal string. Empty if not yet known.
    std::string GetExternalIpString() const;

    // External port the IGD mapped for us. Matches the internal port unless the router remapped it.
    u16 GetExternalPort() const;

    // Has the router forward `port`, by PCP, NAT-PMP or UPnP, whichever it knows, and keeps it so on a
    // background thread: the forwarding is asked for with an end, so that a crash leaves nothing
    // behind, and again before it ends. A router that refuses is asked again later. Replaces an
    // earlier request.
    void MapPortAsync(u16 port);
    // Ends what MapPortAsync asked for, if it is `port`.
    void UnmapPort(u16 port);
    // The process is about to end: takes back what is forwarded, but does not wait long for a router
    // that is slow to answer. The forwarding ends by itself then.
    void Leave();

private:
    UPnPClient() = default;
    ~UPnPClient();
    UPnPClient(const UPnPClient&) = delete;
    UPnPClient& operator=(const UPnPClient&) = delete;

    void DiscoverThread();
    void KeepForwarded(u16 port);
    // When to ask again; nullopt when the router refused.
    std::optional<std::chrono::seconds> AskPcp(u16 port);
    std::optional<std::chrono::seconds> AskUpnp(u16 port);
    void RemoveLeftovers(u16 port);
    void RemoveMapping(u16 external_port);
    void StopMapping();

    std::atomic<bool> m_started{false};
    std::atomic<bool> m_p2p_features_enabled{true};
    std::atomic<bool> m_done{false};
    std::atomic<bool> m_available{false};
    std::atomic<u32> m_external_ip_nbo{0};
    std::atomic<u16> m_external_port{0};
    char m_external_ip_str[16]{};

    char m_lan_addr[64]{};
    UPNPUrls m_urls{};
    IGDdatas m_data{};

    std::mutex m_mutex;
    std::condition_variable m_cv;
    std::thread m_thread;
    std::mutex m_map_mutex; // serializes MapPortAsync / UnmapPort
    std::thread m_map_thread;
    u16 m_map_port = 0;
    // What the thread got: by PCP or NAT-PMP from this router, or this external port by UPnP.
    std::string m_pcp_router;
    u16 m_upnp_port = 0;
    std::mutex m_stop_mutex;
    std::condition_variable m_stop_cv;
    std::atomic<bool> m_map_stop{false};
};

} // namespace Libraries::Net
