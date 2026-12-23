// SPDX-FileCopyrightText: Copyright 2019-2026 rpcs3 Project
// SPDX-FileCopyrightText: Copyright 2024-2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <thread>
#include <fmt/format.h>

#include "client.h"
#include "common/elf_info.h"
#include "common/logging/log.h"
#include "common/scm_rev.h"
#include "common/thread.h"
#include "common/time_of_day.h"
#include "shadnet.pb.h"
#include "shadnet/ws_stream.h"

#ifdef _WIN32
#pragma comment(lib, "Ws2_32.lib")
static void PlatformInit() {
    static bool done = false;
    if (!done) {
        WSADATA wd;
        WSAStartup(MAKEWORD(2, 2), &wd);
        done = true;
    }
}
#else
static void PlatformInit() {}
#endif

namespace ShadNet {

// Build a u32-LE-prefixed proto blob payload for a request packet.
template <typename T>
static std::vector<u8> MakeProtoPayload(const T& msg) {
    const std::string serialised = msg.SerializeAsString();
    const u32 len = static_cast<u32>(serialised.size());
    std::vector<u8> out(4);
    out[0] = static_cast<u8>(len);
    out[1] = static_cast<u8>(len >> 8);
    out[2] = static_cast<u8>(len >> 16);
    out[3] = static_cast<u8>(len >> 24);
    out.insert(out.end(), serialised.begin(), serialised.end());
    return out;
}

// Read a u32-LE-prefixed proto blob starting at pos in p.
// Returns the raw bytes ready for ParseFromString.
std::string ShadNetClient::ExtractBlob(const std::vector<u8>& p, int pos) {
    if (pos + 4 > static_cast<int>(p.size()))
        return {};
    const u32 len = GetLE32(p.data() + pos);
    pos += 4;
    if (pos + static_cast<int>(len) > static_cast<int>(p.size()))
        return {};
    return std::string(reinterpret_cast<const char*>(p.data() + pos), len);
}

ShadNetClient::ShadNetClient() {
    PlatformInit();
}

ShadNetClient::~ShadNetClient() {
    Stop();
}

void ShadNetClient::Start(const std::string& host, u16 port, const std::string& npid,
                          const std::string& password, const std::string& token) {
    m_host = host;
    m_websocket = StripWebSocketScheme(m_host);
    m_port = port;
    m_npid = npid;
    m_password = password;
    m_token = token;
    m_terminate = false;
    m_thread_connect = std::thread(&ShadNetClient::ConnectThread, this);
}

void ShadNetClient::SignOff() {
    if (!m_can_resume || !m_authenticated || m_signing_off.exchange(true)) {
        return;
    }
    {
        std::lock_guard lock(m_mutex_send_queue);
        if (m_send_paused) {
            return; // no connection to say it over
        }
    }
    if (!SendAll(BuildPacket(CommandType::Terminate, m_pkt_counter.fetch_add(1), {}))) {
        return;
    }
    for (u32 waited = 0; waited < 500 && m_connected; waited += 10) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
}

void ShadNetClient::Stop() {
    SignOff();
    m_terminate = true;
    try {
        m_sem_connected.release();
    } catch (...) {
    }
    try {
        m_sem_authenticated.release();
    } catch (...) {
    }
    {
        std::lock_guard lock(m_mutex_send_queue);
        m_cv_send_queue.notify_all();
    }
    DoDisconnect();
    if (m_thread_connect.joinable())
        m_thread_connect.join();
    if (m_thread_reader.joinable())
        m_thread_reader.join();
    if (m_thread_writer.joinable())
        m_thread_writer.join();
}

ShadNetState ShadNetClient::WaitForConnection() {
    {
        std::lock_guard lock(m_mutex_connected);
        if (m_connected)
            return ShadNetState::Ok;
    }
    m_sem_connected.acquire();
    return m_connected ? ShadNetState::Ok : m_state.load();
}

ShadNetState ShadNetClient::WaitForAuthenticated() {
    {
        std::lock_guard lock(m_mutex_authenticated);
        if (m_authenticated)
            return ShadNetState::Ok;
    }
    m_sem_authenticated.acquire();
    return m_authenticated ? ShadNetState::Ok : m_state.load();
}

bool ShadNetClient::IsConnected() const {
    return m_connected.load();
}
bool ShadNetClient::IsAuthenticated() const {
    return m_authenticated.load();
}
ShadNetState ShadNetClient::GetState() const {
    return m_state.load();
}
const std::string& ShadNetClient::GetAvatarUrl() const {
    return m_avatar_url;
}
u64 ShadNetClient::GetUserId() const {
    return m_user_id;
}
const std::string& ShadNetClient::GetNpid() const {
    return m_npid;
}
u32 ShadNetClient::GetAddrLocal() const {
    return m_addr_local.load();
}
u32 ShadNetClient::GetAddrServer() const {
    return m_addr_server.load();
}
bool ShadNetClient::IsMatching2Enabled() const {
    return m_matching2_enabled.load();
}

u32 ShadNetClient::GetNumFriends() const {
    std::lock_guard lock(m_mutex_friends);
    return static_cast<u32>(m_friends.size());
}

std::optional<std::string> ShadNetClient::GetFriendNpid(u32 index) const {
    std::lock_guard lock(m_mutex_friends);
    if (index >= m_friends.size())
        return std::nullopt;
    return m_friends[index].npid;
}

std::string ShadNetClient::GetBearerToken() const {
    std::lock_guard lock(m_mutex_bearer);
    return m_bearer_token;
}

// Threading

void ShadNetClient::ConnectThread() {
    Common::SetCurrentThreadName("ShadNet:Connect");
    bool connected = false;
    u32 backoff_ms = SHAD_CONNECT_RETRY_BACKOFF_MS;
    for (u32 attempt = 1; attempt <= SHAD_CONNECT_MAX_ATTEMPTS && !m_terminate; ++attempt) {
        if (DoConnect()) {
            connected = true;
            break;
        }
        if (m_state == ShadNetState::FailureProtocol)
            break;
        if (m_terminate || attempt == SHAD_CONNECT_MAX_ATTEMPTS)
            break;
        LOG_WARNING(ShadNet, "ShadNet: connect attempt {}/{} to {}:{} failed, retrying in {} ms",
                    attempt, SHAD_CONNECT_MAX_ATTEMPTS, m_host, m_port, backoff_ms);
        // Interruptible backoff: poll m_terminate so Stop() wakes us promptly.
        for (u32 waited = 0; waited < backoff_ms && !m_terminate; waited += 100)
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        backoff_ms = std::min<u32>(backoff_ms * 2, 8000);
    }

    if (!connected) {
        // m_state holds the last failure reason from DoConnect.
        m_sem_connected.release();
        m_sem_authenticated.release();
        return;
    }

    m_thread_reader = std::thread(&ShadNetClient::ReaderThread, this);
    m_thread_writer = std::thread(&ShadNetClient::WriterThread, this);
    m_sem_connected.release();

    if (!SendLogin({})) {
        LOG_ERROR(ShadNet, "ShadNet: Failed to send Login packet");
        m_state = ShadNetState::FailureOther;
        return;
    }
    LOG_INFO(ShadNet, "Login packet sent for '{}'", m_npid);
}

bool ShadNetClient::SendLogin(const std::string& resume_token) {
    shadnet::LoginRequest req;
    req.set_npid(m_npid);
    req.set_password(m_password);
    if (!m_token.empty())
        req.set_token(m_token);
    req.set_title_id(std::string(Common::ElfInfo::Instance().GameSerial()));
    req.set_title_name(std::string(Common::ElfInfo::Instance().Title()));
    // Appear-Offline preference. shadNet handles us as offline for everyone else while set.
    req.set_appear_offline(m_appear_offline);
    req.set_features(LoginFeatureRoomLifecycleEvents | LoginFeatureResume | LoginFeatureLinks);
    // The launcher that started us: the two are released together, and the server may ask for a
    // minimum version of it.
    if (const char* version = std::getenv("SHADPS4_CLIENT_VERSION")) {
        req.set_client_version(version);
    }
    req.set_resume_token(resume_token);
    req.set_last_notification(m_last_notification);
    return SendAll(BuildPacket(CommandType::Login, m_pkt_counter.fetch_add(1),
                               MakeProtoPayload(req)));
}

namespace {
thread_local bool t_reader_thread = false;
}

bool ShadNetClient::OnReaderThread() {
    return t_reader_thread;
}

void ShadNetClient::ReaderThread() {
    Common::SetCurrentThreadName("ShadNet:Reader");
    t_reader_thread = true;
    do {
        while (!m_terminate && ReadPacket()) {
        }
    } while (!m_terminate && Resume());

    if (!m_authenticated) {
        if (m_state == ShadNetState::Ok)
            m_state = ShadNetState::FailureOther;
        m_sem_authenticated.release();
    }
    m_connected = false;
    m_authenticated = false;
    LOG_INFO(ShadNet, "ReaderThread exiting");
}

bool ShadNetClient::ReadPacket() {
    u8 hdr[SHAD_HEADER_SIZE];
    if (!RecvN(hdr, SHAD_HEADER_SIZE)) {
        if (!m_terminate && !m_signing_off)
            LOG_WARNING(ShadNet, "Reader header recv failed, disconnecting ({}): {}", DropContext(),
                        RecvError());
        return false;
    }
    const auto ptype = static_cast<PacketType>(hdr[0]);
    const u16 cmd_raw = GetLE16(hdr + 1);
    const u32 total_sz = GetLE32(hdr + 3);
    const u64 pkt_id = GetLE64(hdr + 7);

    if (total_sz < SHAD_HEADER_SIZE || total_sz > SHAD_MAX_PACKET_SIZE) {
        LOG_ERROR(ShadNet, "Corrupt packet (total_sz={})", total_sz);
        m_state = ShadNetState::FailureProtocol;
        return false;
    }
    std::vector<u8> payload(total_sz - SHAD_HEADER_SIZE);
    if (!payload.empty() && !RecvN(payload.data(), static_cast<u32>(payload.size()))) {
        if (!m_terminate)
            LOG_WARNING(ShadNet, "Reader payload recv failed ({}): {}", DropContext(), RecvError());
        return false;
    }
    DispatchPacket(ptype, cmd_raw, pkt_id, payload);
    return true;
}

bool ShadNetClient::Resume() {
    if (!m_can_resume || m_signing_off || !m_authenticated ||
        m_state == ShadNetState::FailureProtocol) {
        return false;
    }
    const auto dropped = std::chrono::steady_clock::now();
    const auto deadline = dropped + m_resume_time;
    {
        // The writer lets go of the connection before another one takes its place.
        std::unique_lock lock(m_mutex_send_queue);
        m_send_paused = true;
        ShutdownSocket();
        m_cv_send_queue.wait(lock, [&] { return !m_sending; });
    }
    LOG_WARNING(ShadNet, "Connection dropped at {}, the server keeps our place for {} s",
                Common::TimeOfDay(), m_resume_time.count());
    if (onConnectionLost) {
        onConnectionLost();
    }

    m_resume_result = ResumeResult::Waiting;
    u32 attempt = 0;
    for (; m_resume_result == ResumeResult::Waiting; ++attempt) {
        const auto next = std::chrono::steady_clock::now() + ResumeDelay(attempt);
        while (!m_terminate && !m_signing_off && std::chrono::steady_clock::now() < next) {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        if (m_terminate || m_signing_off || std::chrono::steady_clock::now() >= deadline) {
            break;
        }
        DoDisconnect();
        if (!DoConnect(SHAD_RESUME_CONNECT_TIMEOUT_MS)) {
            if (m_state == ShadNetState::FailureProtocol) {
                break;
            }
            continue;
        }
        SetRecvTimeout(SHAD_RESUME_CONNECT_TIMEOUT_MS);
        if (!SendLogin(m_resume_token)) {
            continue;
        }
        while (!m_terminate && m_resume_result == ResumeResult::Waiting && ReadPacket()) {
        }
    }

    const auto took = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - dropped);
    if (m_resume_result != ResumeResult::Resumed) {
        LOG_WARNING(ShadNet, "Connection not resumed after {} ms and {} attempts: {}", took.count(),
                    attempt,
                    m_resume_result == ResumeResult::Refused ? "the server let go of our session"
                                                             : "no answer from the server");
        return false;
    }
    LOG_INFO(ShadNet, "Session resumed at {}, {} ms after the drop, attempt {}",
             Common::TimeOfDay(), took.count(), attempt);
    {
        std::lock_guard lock(m_mutex_send_queue);
        m_outbox.SendAgain();
        m_send_paused = false;
    }
    m_cv_send_queue.notify_all();
    return true;
}

void ShadNetClient::WriterThread() {
    Common::SetCurrentThreadName("ShadNet:Writer");
    using Clock = std::chrono::steady_clock;
    auto last_ping = Clock::now();
    std::unique_lock lock(m_mutex_send_queue);
    while (!m_terminate) {
        const auto ready = [&] {
            return m_terminate.load() || (!m_send_paused && m_outbox.HasUnsent());
        };
        if (!m_websocket) {
            m_cv_send_queue.wait(lock, ready);
        } else {
            m_cv_send_queue.wait_until(
                lock, last_ping + std::chrono::milliseconds(PingIntervalMs()), ready);
        }
        if (m_terminate) {
            break;
        }
        const bool ping = m_websocket && Clock::now() - last_ping >=
                                             std::chrono::milliseconds(PingIntervalMs());
        if (ping) {
            last_ping = Clock::now();
        }
        if (m_send_paused) {
            continue;
        }
        const auto batch = m_outbox.TakeUnsent();
        m_sending = true;
        lock.unlock();

        const bool sent =
            std::ranges::all_of(batch, [this](const auto& packet) { return SendAll(packet); }) &&
            (!ping || (m_can_resume ? m_ws->SendKeepAlive() : m_ws->SendPing()));
        if (!sent) {
            LOG_ERROR(ShadNet, "WriterThread send failed ({}): {}", DropContext(), SendError());
        }

        lock.lock();
        m_sending = false;
        if (!sent) {
            // The reader decides what happens next.
            m_send_paused = true;
            ShutdownSocket();
        }
        m_cv_send_queue.notify_all();
    }
}

// Connect / Disconnect

bool ShadNetClient::DoConnect(u32 timeout_ms) {
    m_state = ShadNetState::Ok; // reset; this attempt sets a failure code only on error
    struct addrinfo hints{}, *res_list = nullptr;
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;

    if (::getaddrinfo(m_host.c_str(), std::to_string(m_port).c_str(), &hints, &res_list) != 0 ||
        !res_list) {
        LOG_ERROR(ShadNet, "DNS resolution failed for '{}'", m_host);
        m_state = ShadNetState::FailureResolve;
        return false;
    }

    {
        std::lock_guard lock(m_mutex_sock);
        if (!m_terminate) {
            m_sock = ::socket(res_list->ai_family, SOCK_STREAM, IPPROTO_TCP);
        }
        if (m_sock == SHAD_INVALID_SOCK) {
            ::freeaddrinfo(res_list);
            m_state = ShadNetState::FailureConnect;
            return false;
        }
    }

    // Use non-blocking connect + select() so we time out instead of hanging
    // for the OS default TCP timeout (75 s on Linux, >20 s on Windows).
#ifdef _WIN32
    {
        u_long nb = 1;
        ::ioctlsocket(m_sock, FIONBIO, &nb);
    }
#else
    {
        int fl = ::fcntl(m_sock, F_GETFL, 0);
        ::fcntl(m_sock, F_SETFL, fl | O_NONBLOCK);
    }
#endif

    const int cr = ::connect(m_sock, res_list->ai_addr, static_cast<int>(res_list->ai_addrlen));
    ::freeaddrinfo(res_list);

    bool connected = false;
#ifdef _WIN32
    const bool in_progress = (cr < 0 && WSAGetLastError() == WSAEWOULDBLOCK);
#else
    const bool in_progress = (cr < 0 && errno == EINPROGRESS);
#endif
    if (cr == 0 || in_progress) {
        fd_set wfds;
        FD_ZERO(&wfds);
        FD_SET(m_sock, &wfds);
        struct timeval tv{static_cast<long>(timeout_ms / 1000),
                          static_cast<long>((timeout_ms % 1000) * 1000)};
        if (::select(static_cast<int>(m_sock) + 1, nullptr, &wfds, nullptr, &tv) > 0) {
            int err = 0;
            socklen_t len = sizeof(err);
            ::getsockopt(m_sock, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&err), &len);
            connected = (err == 0);
        }
    }
    if (!connected) {
        LOG_ERROR(ShadNet, "connect() timed out or failed for {}:{}", m_host, m_port);
        DoDisconnect();
        m_state = ShadNetState::FailureConnect;
        return false;
    }

    // Restore blocking mode for RecvN / SendAll
#ifdef _WIN32
    {
        u_long nb = 0;
        ::ioctlsocket(m_sock, FIONBIO, &nb);
    }
#else
    {
        int fl = ::fcntl(m_sock, F_GETFL, 0);
        ::fcntl(m_sock, F_SETFL, fl & ~O_NONBLOCK);
    }
#endif

    struct sockaddr_in local{};
    socklen_t alen = sizeof(local);
    if (::getsockname(m_sock, reinterpret_cast<struct sockaddr*>(&local), &alen) == 0)
        m_addr_local.store(local.sin_addr.s_addr);

    struct sockaddr_in peer{};
    socklen_t plen = sizeof(peer);
    if (::getpeername(m_sock, reinterpret_cast<struct sockaddr*>(&peer), &plen) == 0)
        m_addr_server.store(peer.sin_addr.s_addr);

    LOG_INFO(ShadNet, "TCP connected to {}:{}{}", m_host, m_port,
             m_websocket ? " (WebSocket)" : "");

    // Apply receive timeout for the ServerInfo handshake.
    // Cleared after success so ReaderThread's RecvN blocks indefinitely as intended.
    SetRecvTimeout(timeout_ms);

    m_ws.reset();
    if (m_websocket) {
        m_ws = std::make_unique<WebSocketStream>(m_sock);
        if (!m_ws->Handshake(m_host, m_port, SHAD_WS_PATH)) {
            DoDisconnect();
            m_state = ShadNetState::FailureServerInfo;
            return false;
        }
    }

    // ServerInfo handshake
    u8 hdr[SHAD_HEADER_SIZE];
    if (!RecvN(hdr, SHAD_HEADER_SIZE)) {
        LOG_ERROR(ShadNet, "Timeout reading ServerInfo header");
        DoDisconnect();
        m_state = ShadNetState::FailureServerInfo;
        return false;
    }
    if (static_cast<PacketType>(hdr[0]) != PacketType::ServerInfo) {
        LOG_ERROR(ShadNet, "Expected ServerInfo, got packet type {:02x}", hdr[0]);
        DoDisconnect();
        m_state = ShadNetState::FailureServerInfo;
        return false;
    }
    const u32 total_sz = GetLE32(hdr + 3);
    const u32 payload_sz = (total_sz > SHAD_HEADER_SIZE) ? total_sz - SHAD_HEADER_SIZE : 0;
    std::vector<u8> si_payload(payload_sz);
    if (payload_sz > 0 && !RecvN(si_payload.data(), payload_sz)) {
        LOG_ERROR(ShadNet, "Timeout reading ServerInfo payload");
        DoDisconnect();
        m_state = ShadNetState::FailureServerInfo;
        return false;
    }
    if (payload_sz >= 4) {
        const u32 server_ver = GetLE32(si_payload.data());
        m_server_protocol_version.store(server_ver);
        if (server_ver != SHAD_PROTOCOL_VERSION) {
            LOG_ERROR(ShadNet, "Protocol version mismatch server={} client={}", server_ver,
                      SHAD_PROTOCOL_VERSION);
            DoDisconnect();
            m_state = ShadNetState::FailureProtocol;
            return false;
        }
    }
    LOG_INFO(ShadNet, "ServerInfo OK (protocol v{})", SHAD_PROTOCOL_VERSION);

    // Clear the receive timeout ReaderThread handles the socket from here. A WebSocket server
    // answers our pings, so there the timeout stays and tells us the server is gone.
    SetRecvTimeout(!m_ws          ? 0
                   : m_can_resume ? SHAD_KEEP_ALIVE_TIMEOUT_MS
                                  : SHAD_WS_RECV_TIMEOUT_MS);

    m_connected_since = std::chrono::steady_clock::now();
    m_connected = true;
    return true;
}

void ShadNetClient::SetRecvTimeout(u32 timeout_ms) {
#ifdef _WIN32
    const DWORD timeout = timeout_ms;
#else
    const struct timeval timeout{static_cast<long>(timeout_ms / 1000),
                                 static_cast<long>((timeout_ms % 1000) * 1000)};
#endif
    ::setsockopt(m_sock, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout),
                 sizeof(timeout));
}

void ShadNetClient::ShutdownSocket() {
    std::lock_guard lock(m_mutex_sock);
    if (m_sock != SHAD_INVALID_SOCK) {
#ifdef _WIN32
        ::shutdown(m_sock, SD_BOTH);
#else
        ::shutdown(m_sock, SHUT_RDWR);
#endif
    }
}

void ShadNetClient::DoDisconnect() {
    std::lock_guard lock(m_mutex_sock);
    if (m_sock != SHAD_INVALID_SOCK) {
#ifdef _WIN32
        ::shutdown(m_sock, SD_BOTH);
#else
        ::shutdown(m_sock, SHUT_RDWR);
#endif
        SHAD_CLOSE(m_sock);
        m_sock = SHAD_INVALID_SOCK;
    }
}

bool ShadNetClient::RecvN(u8* buf, u32 n) {
    if (m_ws)
        return !m_terminate && m_ws->Recv(buf, n);
    u32 received = 0;
    while (received < n) {
        if (m_terminate)
            return false;
        const int r = static_cast<int>(::recv(m_sock, reinterpret_cast<char*>(buf + received),
                                              static_cast<int>(n - received), 0));
        if (r == 0) {
            m_tcp_recv_error = "the server closed the connection";
            return false;
        }
        if (r < 0) {
            m_tcp_recv_error = LastSocketError();
            return false;
        }
        received += static_cast<u32>(r);
    }
    return true;
}

std::string ShadNetClient::RecvError() const {
    return m_ws ? m_ws->RecvError() : m_tcp_recv_error;
}

std::string ShadNetClient::SendError() const {
    return m_ws ? m_ws->SendError() : LastSocketError();
}

std::string ShadNetClient::DropContext() const {
    const auto age = std::chrono::steady_clock::now() - m_connected_since;
    return fmt::format("at {}, connected for {} s", Common::TimeOfDay(),
                       std::chrono::duration_cast<std::chrono::seconds>(age).count());
}

bool ShadNetClient::SendAll(const std::vector<u8>& data) {
    if (m_ws)
        return m_ws->SendBinary(data.data(), data.size());
    std::lock_guard lock(m_mutex_send_direct);
    int sent = 0;
    const int total = static_cast<int>(data.size());
    while (sent < total) {
        const int r = static_cast<int>(
            ::send(m_sock, reinterpret_cast<const char*>(data.data() + sent), total - sent, 0));
        if (r < 0) {
            LOG_ERROR(ShadNet, "send() failed: {}", LastSocketError());
            return false;
        }
        sent += r;
    }
    return true;
}

std::vector<u8> ShadNetClient::BuildPacket(CommandType cmd, u64 id,
                                           const std::vector<u8>& payload) const {
    const u32 total = static_cast<u32>(SHAD_HEADER_SIZE + payload.size());
    std::vector<u8> out(SHAD_HEADER_SIZE);
    out[0] = static_cast<u8>(PacketType::Request);
    PutLE16(out, 1, static_cast<u16>(cmd));
    PutLE32(out, 3, total);
    PutLE64(out, 7, id);
    out.insert(out.end(), payload.begin(), payload.end());
    return out;
}

u64 ShadNetClient::SubmitRequest(CommandType cmd, const std::vector<u8>& payload) {
    const u64 pkt_id = m_pkt_counter.fetch_add(1);
    auto pkt = BuildPacket(cmd, pkt_id, payload);
    {
        std::lock_guard lock(m_mutex_send_queue);
        m_outbox.Add(pkt_id, std::move(pkt));
    }
    m_cv_send_queue.notify_all();
    return pkt_id;
}

u64 ShadNetClient::AddFriend(const std::string& npid) {
    shadnet::FriendCommandRequest req;
    req.set_npid(npid);
    return SubmitRequest(CommandType::AddFriend, MakeProtoPayload(req));
}

u64 ShadNetClient::RemoveFriend(const std::string& npid) {
    shadnet::FriendCommandRequest req;
    req.set_npid(npid);
    return SubmitRequest(CommandType::RemoveFriend, MakeProtoPayload(req));
}

u64 ShadNetClient::AddBlock(const std::string& npid) {
    shadnet::FriendCommandRequest req;
    req.set_npid(npid);
    return SubmitRequest(CommandType::AddBlock, MakeProtoPayload(req));
}

u64 ShadNetClient::RemoveBlock(const std::string& npid) {
    shadnet::FriendCommandRequest req;
    req.set_npid(npid);
    return SubmitRequest(CommandType::RemoveBlock, MakeProtoPayload(req));
}

u64 ShadNetClient::SetAppearOffline(bool enable) {
    m_appear_offline = enable; // cache so the (re)login packet carries the current state
    if (!IsAuthenticated())
        return 0; // not connected yet -> login will carry the cached value
    shadnet::SetAppearOfflineRequest req;
    req.set_appear_offline(enable);
    return SubmitRequest(CommandType::SetAppearOffline, MakeProtoPayload(req));
}

u64 ShadNetClient::LookupOnlineId(const std::string& npid) {
    shadnet::LookupOnlineIdRequest req;
    req.set_npid(npid);
    return SubmitRequest(CommandType::LookupOnlineId, MakeProtoPayload(req));
}

u64 ShadNetClient::GetAuthorizationCode(const std::string& client_id, const std::string& scope) {
    shadnet::GetAuthorizationCodeRequest req;
    req.set_client_id(client_id);
    req.set_scope(scope);
    return SubmitRequest(CommandType::GetAuthorizationCode, MakeProtoPayload(req));
}

u64 ShadNetClient::SetSignalingAddr(const OwnAddresses& own) {
    shadnet::SetSignalingAddrRequest req;
    req.set_addr(own.addr);
    req.set_port(own.port);
    for (const auto& address : own.home) {
        req.add_home_addrs(address);
    }
    for (const auto& address : own.more) {
        req.add_public_addrs(address);
    }
    req.set_nat_type(own.nat_type);
    return SubmitRequest(CommandType::SetSignalingAddr, MakeProtoPayload(req));
}

u64 ShadNetClient::GetRelays(bool serving,
                             const std::vector<std::pair<std::string, u16>>& reachable) {
    shadnet::GetRelaysRequest req;
    req.set_serving(serving);
    for (const auto& [addr, port] : reachable) {
        auto* relay = req.add_reachable();
        relay->set_addr(addr);
        relay->set_port(port);
    }
    return SubmitRequest(CommandType::GetRelays, MakeProtoPayload(req));
}

u64 ShadNetClient::AskHostedRoom(u64 account_id, const std::string& last_room) {
    shadnet::AskHostedRoomRequest req;
    req.set_account_id(account_id);
    req.set_last_room(last_room);
    return SubmitRequest(CommandType::AskHostedRoom, MakeProtoPayload(req));
}

u64 ShadNetClient::ReportJoin(const shadnet::ReportJoinRequest& report) {
    return SubmitRequest(CommandType::ReportJoin, MakeProtoPayload(report));
}

static std::vector<u8> MakeComIdPayload(const std::string& com_id, const std::string& proto_bytes) {
    std::vector<u8> payload;
    payload.reserve(12 + 4 + proto_bytes.size());
    payload.insert(payload.end(), com_id.begin(), com_id.end());
    const u32 sz = static_cast<u32>(proto_bytes.size());
    payload.push_back(static_cast<u8>(sz));
    payload.push_back(static_cast<u8>(sz >> 8));
    payload.push_back(static_cast<u8>(sz >> 16));
    payload.push_back(static_cast<u8>(sz >> 24));
    payload.insert(payload.end(), proto_bytes.begin(), proto_bytes.end());
    return payload;
}

std::string ShadNetClient::BuildVersionString() {
    return Common::GetVersionLabel();
}

u64 ShadNetClient::ReportClientVersion() {
    shadnet::SetClientVersionRequest req;
    req.set_version(BuildVersionString());
    const std::string blob = req.SerializeAsString();

    std::vector<u8> payload;
    payload.reserve(4 + blob.size());
    const u32 sz = static_cast<u32>(blob.size());
    payload.push_back(static_cast<u8>(sz));
    payload.push_back(static_cast<u8>(sz >> 8));
    payload.push_back(static_cast<u8>(sz >> 16));
    payload.push_back(static_cast<u8>(sz >> 24));
    payload.insert(payload.end(), blob.begin(), blob.end());

    return SubmitRequest(CommandType::SetClientVersion, payload);
}

u64 ShadNetClient::UnlockTrophy(const std::string& com_id, s32 trophy_id, u64 timestamp) {
    shadnet::UnlockTrophyRequest req;
    req.set_trophyid(trophy_id);
    req.set_timestamp(timestamp);
    return SubmitRequest(CommandType::UnlockTrophy,
                         MakeComIdPayload(com_id, req.SerializeAsString()));
}

u64 ShadNetClient::SyncTrophies(const std::string& com_id,
                                const std::vector<std::pair<s32, u64>>& local_trophies) {
    shadnet::SyncTrophiesRequest req;
    for (const auto& [id, ts] : local_trophies) {
        auto* entry = req.add_trophies();
        entry->set_trophyid(id);
        entry->set_timestamp(ts);
    }
    return SubmitRequest(CommandType::SyncTrophies,
                         MakeComIdPayload(com_id, req.SerializeAsString()));
}

bool ShadNetClient::IsTrophiesEnabled() const {
    return m_trophies_enabled.load();
}

bool ShadNetClient::RequestServerFeatures() {
    const u64 pkt_id = SubmitRequest(CommandType::GetServerFeatures, {});
    LOG_DEBUG(ShadNet, "GetServerFeatures request fired pkt_id={}", pkt_id);
    return true;
}

// Packet dispatch

void ShadNetClient::DispatchPacket(PacketType type, u16 cmd_raw, u64 pkt_id,
                                   const std::vector<u8>& payload) {
    switch (type) {
    case PacketType::Reply:
        {
            std::lock_guard lock(m_mutex_send_queue);
            m_outbox.Answered(pkt_id);
        }
        switch (static_cast<CommandType>(cmd_raw)) {
        case CommandType::Login:
            if (m_authenticated) {
                HandleResumeReply(payload);
            } else {
                HandleLoginReply(payload);
            }
            break;
        case CommandType::GetToken:
            HandleGetTokenReply(payload);
            break;
        case CommandType::GetServerFeatures:
            HandleServerFeaturesReply(payload);
            break;
        case CommandType::SetSignalingAddr:
            if (payload.empty() || static_cast<ErrorType>(payload[0]) != ErrorType::NoError)
                LOG_WARNING(ShadNet, "The server refused our public UDP address");
            break;
        case CommandType::ReportJoin: // a server that does not know it answers Invalid
            break;
        case CommandType::AskHostedRoom:
            if (payload.empty() || static_cast<ErrorType>(payload[0]) != ErrorType::NoError)
                LOG_INFO(ShadNet, "The server has no hosted relay to offer");
            break;
        case CommandType::GetRelays: {
            shadnet::GetRelaysReply pb;
            if (payload.empty() || static_cast<ErrorType>(payload[0]) != ErrorType::NoError ||
                !pb.ParseFromString(ExtractBlob(payload, 1))) {
                LOG_DEBUG(ShadNet, "No relay list from the server");
                break;
            }
            std::vector<RelayInfo> relays;
            for (const auto& relay : pb.relays()) {
                relays.push_back({.account_id = relay.account_id(),
                                  .addr = relay.addr(),
                                  .port = static_cast<u16>(relay.port()),
                                  .expires = relay.expires(),
                                  .ticket = {relay.ticket().begin(), relay.ticket().end()}});
            }
            if (onRelays) {
                onRelays(relays, {pb.relay_key().begin(), pb.relay_key().end()});
            }
            break;
        }
        default:
            if (onAsyncReply) {
                // Every reply body starts with an ErrorType byte.
                ErrorType err =
                    payload.empty() ? ErrorType::Malformed : static_cast<ErrorType>(payload[0]);
                std::vector<u8> body;
                if (payload.size() > 1) {
                    body.assign(payload.begin() + 1, payload.end());
                }
                onAsyncReply(static_cast<CommandType>(cmd_raw), pkt_id, err, body);
            } else {
                LOG_DEBUG(ShadNet, "Unhandled reply cmd={} pkt_id={}", cmd_raw, pkt_id);
            }
            break;
        }
        break;
    case PacketType::Notification:
        // One with a number may come twice after a dropped connection.
        if (pkt_id != 0) {
            if (pkt_id <= m_last_notification) {
                break;
            }
            m_last_notification = pkt_id;
        }
        HandleNotification(cmd_raw, payload);
        break;
    case PacketType::ServerInfo:
        LOG_DEBUG(ShadNet, "ServerInfo update received");
        break;
    case PacketType::Request:
        LOG_WARNING(ShadNet, "Unexpected Request from server");
        break;
    }
}

PlayerContact MakePlayerContact(const shadnet::PlayerContact& pb) {
    return {.account_id = pb.account_id(),
            .npid = pb.npid(),
            .key = {pb.key().begin(), pb.key().end()},
            .candidates = {pb.candidates().begin(), pb.candidates().end()}};
}

// Login reply

static LoginResult MakeLoginResult(const shadnet::LoginReply& pb) {
    LoginResult res;
    res.error = ErrorType::NoError;
    res.avatarUrl = pb.avatar_url();
    res.userId = pb.user_id();
    for (const auto& f : pb.friends()) {
        res.friends.push_back({.npid = f.npid(), .online = f.online()});
    }
    res.requestsSent.assign(pb.friend_requests_sent().begin(), pb.friend_requests_sent().end());
    res.requestsReceived.assign(pb.friend_requests_received().begin(),
                                pb.friend_requests_received().end());
    res.blocked.assign(pb.blocked().begin(), pb.blocked().end());
    res.resumed = pb.resumed();
    return res;
}

static void AppendBinAttrs(
    std::vector<MatchingBinAttr>& out,
    const google::protobuf::RepeatedPtrField<shadnet::MatchingBinAttr>& attrs) {
    for (const auto& a : attrs) {
        out.push_back({.attr_id = a.attr_id(),
                       .update_date = a.update_date(),
                       .update_member_id = a.update_member_id(),
                       .data = {a.data().begin(), a.data().end()}});
    }
}

static void SetMember(NotifyRoomEvent& n, const shadnet::MatchingRoomMemberData& m) {
    n.member_npid = m.npid();
    n.member_account_id = m.account_id();
    n.member_platform = m.platform();
    n.member_id = m.member_id();
    n.member_team_id = m.team_id();
    n.member_is_owner = m.is_owner();
    n.member_join_date = m.join_date();
    n.member_nat_type = m.nat_type();
    n.member_flag_attr = m.flag_attr();
    n.member_group_id = m.group_id();
    n.member_addr = m.addr();
    n.member_port = m.port();
    AppendBinAttrs(n.member_bin_attrs, m.bin_attrs_internal());
}

void ShadNetClient::HandleResumeReply(const std::vector<u8>& payload) {
    const auto error =
        payload.empty() ? ErrorType::Malformed : static_cast<ErrorType>(payload[0]);
    if (error == ErrorType::DbFail) {
        LOG_WARNING(ShadNet, "The server could not resume the session, trying again");
        ShutdownSocket();
        return;
    }
    shadnet::LoginReply pb;
    // An older server signs us in anew instead: that session is of no use, its rooms are gone.
    if (error != ErrorType::NoError || !pb.ParseFromString(ExtractBlob(payload, 1)) ||
        !pb.resumed()) {
        LOG_WARNING(ShadNet, "Session not resumed, error code {}", static_cast<u8>(error));
        m_resume_result = ResumeResult::Refused;
        return;
    }
    m_resume_result = ResumeResult::Resumed;
    SetRecvTimeout(SHAD_KEEP_ALIVE_TIMEOUT_MS);
    const LoginResult res = MakeLoginResult(pb);
    {
        std::lock_guard lock(m_mutex_friends);
        m_friends = res.friends;
    }
    if (onLoginResult) {
        onLoginResult(res);
    }
    if (onResumed) {
        std::vector<RoomState> rooms;
        for (const auto& r : pb.rooms()) {
            for (const auto& contact : r.contacts()) {
                if (onPlayerContact) {
                    onPlayerContact(MakePlayerContact(contact));
                }
            }
            RoomState& room = rooms.emplace_back();
            room.room_id = r.room_data().room_id();
            room.owner_member_id = r.owner_member_id();
            room.flags = r.room_data().flags();
            room.passwd_slot_mask = r.room_data().passwd_slot_mask();
            AppendBinAttrs(room.bin_attrs, r.room_data().bin_attrs_internal());
            for (const auto& m : r.members()) {
                SetMember(room.members.emplace_back(), m);
            }
        }
        onResumed(rooms);
    }
}

void ShadNetClient::HandleLoginReply(const std::vector<u8>& payload) {
    LoginResult res;

    if (payload.empty()) {
        res.error = ErrorType::Malformed;
        LOG_ERROR(ShadNet, "Empty Login reply");
    } else {
        res.error = static_cast<ErrorType>(payload[0]);

        if (res.error == ErrorType::NoError) {
            // payload[0]   = ErrorType byte
            // payload[1..] = u32 LE blob size + LoginReply proto bytes
            shadnet::LoginReply pb;
            const std::string blob = ExtractBlob(payload, 1);
            if (!blob.empty() && pb.ParseFromString(blob)) {
                res = MakeLoginResult(pb);
                if (m_websocket && !pb.resume_token().empty()) {
                    m_resume_token = pb.resume_token();
                    m_resume_time = std::chrono::seconds{pb.resume_seconds()};
                    m_can_resume = true;
                    SetRecvTimeout(SHAD_KEEP_ALIVE_TIMEOUT_MS);
                }

                m_avatar_url = res.avatarUrl;
                m_user_id = res.userId;
                {
                    std::lock_guard lock(m_mutex_friends);
                    m_friends = res.friends;
                }
                m_authenticated = true;
                LOG_INFO(ShadNet, "Logged in npid='{}' userId={} friends={}", m_npid, m_user_id,
                         m_friends.size());

                const u64 pkt_id = SubmitRequest(CommandType::GetToken, {});
                LOG_DEBUG(ShadNet, "GetToken request fired pkt_id={}", pkt_id);
            } else {
                res.error = ErrorType::Malformed;
                LOG_ERROR(ShadNet, "Failed to parse LoginReply proto");
                m_state = ShadNetState::FailureProtocol;
                m_sem_authenticated.release();
                DoDisconnect();
            }
        } else {
            switch (res.error) {
            case ErrorType::LoginAlreadyLoggedIn:
                m_state = ShadNetState::FailureAlreadyIn;
                break;
            case ErrorType::LoginInvalidUsername:
                m_state = ShadNetState::FailureUsername;
                break;
            case ErrorType::LoginInvalidPassword:
                m_state = ShadNetState::FailurePassword;
                break;
            case ErrorType::LoginInvalidToken:
                m_state = ShadNetState::FailureToken;
                break;
            default:
                m_state = ShadNetState::FailureAuth;
                break;
            }
            LOG_ERROR(ShadNet, "Login rejected error code {}", static_cast<u8>(res.error));
            m_sem_authenticated.release();
            DoDisconnect();
        }
    }

    if (onLoginResult)
        onLoginResult(res);
}

void ShadNetClient::HandleGetTokenReply(const std::vector<u8>& payload) {
    if (payload.empty()) {
        LOG_ERROR(ShadNet, "Empty GetToken reply");
        RequestServerFeatures();
        return;
    }
    const ErrorType err = static_cast<ErrorType>(payload[0]);
    if (err != ErrorType::NoError) {
        LOG_WARNING(ShadNet, "GetToken returned error={} — WebAPI calls will be unauthenticated",
                    static_cast<int>(err));
        RequestServerFeatures();
        return;
    }
    shadnet::GetTokenReply pb;
    const std::string blob = ExtractBlob(payload, 1);
    if (blob.empty() || !pb.ParseFromString(blob)) {
        LOG_ERROR(ShadNet, "Failed to parse GetTokenReply proto");
        RequestServerFeatures();
        return;
    }
    {
        std::lock_guard lock(m_mutex_bearer);
        m_bearer_token = pb.token();
    }
    LOG_INFO(ShadNet, "Bearer token captured ({} chars) for accountID={} canonical npid='{}'",
             pb.token().size(), pb.user_id(), pb.npid());
    RequestServerFeatures();
}

void ShadNetClient::HandleServerFeaturesReply(const std::vector<u8>& payload) {
    bool matching2_enabled = false;
    bool trophies_enabled = false;
    bool parsed = false;

    if (!payload.empty()) {
        const ErrorType err = static_cast<ErrorType>(payload[0]);
        if (err == ErrorType::NoError) {
            shadnet::ServerFeaturesReply pb;
            const std::string blob = ExtractBlob(payload, 1);
            if (!blob.empty() && pb.ParseFromString(blob)) {
                matching2_enabled = pb.matching2_enabled();
                trophies_enabled = pb.trophies_enabled();
                parsed = true;
            }
        } else {
            LOG_WARNING(ShadNet,
                        "GetServerFeatures returned error={} - assuming Matching2 disabled",
                        static_cast<int>(err));
        }
    }

    m_matching2_enabled.store(matching2_enabled);
    m_trophies_enabled.store(trophies_enabled);
    m_server_features_received.store(parsed);
    ReportClientVersion();
    LOG_INFO(ShadNet, "Server features: matching2_enabled={} trophies_enabled={}{}",
             matching2_enabled ? "true" : "false", trophies_enabled ? "true" : "false",
             parsed ? "" : " (defaulted)");
    m_sem_authenticated.release();
}

// Notifications

void ShadNetClient::HandleNotification(u16 cmd_raw, const std::vector<u8>& payload) {
    // Notification payload = u32 LE blob size + proto bytes
    const std::string blob = ExtractBlob(payload, 0);
    if (blob.empty() &&
        static_cast<NotificationType>(cmd_raw) != NotificationType::WebApiPushEvent) {
        // WebApiPushEvent is multi-field,its first field (service name) may be empty
        // legitimately, so it parses its own payload below rather than relying on blob.
        LOG_WARNING(ShadNet, "Empty notification payload type={}", cmd_raw);
        return;
    }

    switch (static_cast<NotificationType>(cmd_raw)) {
    case NotificationType::PeerAddress: {
        shadnet::NotifyPeerAddress pb;
        if (!pb.ParseFromString(blob)) {
            LOG_WARNING(ShadNet, "PeerAddress parse error");
            break;
        }
        if (onPlayerContact)
            onPlayerContact(MakePlayerContact(pb.contact()));
        break;
    }
    case NotificationType::RelayClient: {
        shadnet::NotifyRelayClient pb;
        if (!pb.ParseFromString(blob)) {
            LOG_WARNING(ShadNet, "RelayClient parse error");
            break;
        }
        if (onRelayClient)
            onRelayClient(pb.addr(), static_cast<u16>(pb.port()));
        break;
    }
    case NotificationType::HostedRoom: {
        shadnet::NotifyHostedRoom pb;
        if (!pb.ParseFromString(blob)) {
            LOG_WARNING(ShadNet, "HostedRoom parse error");
            break;
        }
        if (onHostedRoom)
            onHostedRoom({.account_id = pb.account_id(),
                          .relay = pb.relay(),
                          .port = static_cast<u16>(pb.port()),
                          .room = pb.room(),
                          .secret = pb.secret(),
                          .is_host = pb.is_host()});
        break;
    }
    case NotificationType::FriendQuery: {
        shadnet::NotifyFriendQuery pb;
        if (!pb.ParseFromString(blob)) {
            LOG_WARNING(ShadNet, "FriendQuery parse error");
            break;
        }
        NotifyFriendQuery n;
        n.fromNpid = pb.from_npid();
        LOG_DEBUG(ShadNet, "FriendQuery from '{}'", n.fromNpid);
        if (onFriendQuery)
            onFriendQuery(n);
        break;
    }
    case NotificationType::FriendNew: {
        shadnet::NotifyFriendNew pb;
        if (!pb.ParseFromString(blob)) {
            LOG_WARNING(ShadNet, "FriendNew parse error");
            break;
        }
        NotifyFriendNew n;
        n.npid = pb.npid();
        n.online = pb.online();
        LOG_DEBUG(ShadNet, "FriendNew '{}' ({})", n.npid, n.online ? "online" : "offline");
        if (onFriendNew)
            onFriendNew(n);
        break;
    }
    case NotificationType::FriendLost: {
        shadnet::NotifyFriendLost pb;
        if (!pb.ParseFromString(blob)) {
            LOG_WARNING(ShadNet, "FriendLost parse error");
            break;
        }
        NotifyFriendLost n;
        n.npid = pb.npid();
        LOG_DEBUG(ShadNet, "FriendLost '{}'", n.npid);
        if (onFriendLost)
            onFriendLost(n);
        break;
    }
    case NotificationType::FriendStatus: {
        shadnet::NotifyFriendStatus pb;
        if (!pb.ParseFromString(blob)) {
            LOG_WARNING(ShadNet, "FriendStatus parse error");
            break;
        }
        NotifyFriendStatus n;
        n.npid = pb.npid();
        n.online = pb.online();
        n.timestamp = pb.timestamp();
        LOG_DEBUG(ShadNet, "FriendStatus '{}' is {}", n.npid, n.online ? "online" : "offline");
        if (onFriendStatus)
            onFriendStatus(n);
        break;
    }
    case NotificationType::RoomEvent: {
        shadnet::NotifyRoomEvent pb;
        if (!pb.ParseFromString(blob)) {
            LOG_WARNING(ShadNet, "RoomEvent parse error");
            break;
        }
        NotifyRoomEvent n;
        n.ctx_id = pb.ctx_id();
        n.room_id = pb.room_id();
        n.event = pb.event();
        n.event_cause = pb.event_cause();
        n.error_code = pb.error_code();
        n.flags = pb.flags();
        n.has_passwd_mask = pb.has_passwd_mask();
        n.passwd_slot_mask = pb.passwd_slot_mask();
        n.prev_owner_member_id = pb.prev_owner_member_id();
        if (pb.has_member()) {
            SetMember(n, pb.member());
        }
        AppendBinAttrs(n.bin_attrs, pb.bin_attrs());
        LOG_DEBUG(ShadNet, "RoomEvent room_id={} event={:#x} cause={}", n.room_id, n.event,
                  n.event_cause);
        if (onRoomEvent)
            onRoomEvent(n);
        break;
    }
    case NotificationType::RoomMessage: {
        shadnet::NotifyRoomMessage pb;
        if (!pb.ParseFromString(blob)) {
            LOG_WARNING(ShadNet, "RoomMessage parse error");
            break;
        }
        NotifyRoomMessage n;
        n.ctx_id = pb.ctx_id();
        n.room_id = pb.room_id();
        n.src_member_id = pb.src_member_id();
        n.event = pb.event();
        n.cast_type = pb.cast_type();
        for (const u32 member_id : pb.dst_member_ids()) {
            n.dst_member_ids.push_back(member_id);
        }
        n.src_npid = pb.src_npid();
        n.src_account_id = pb.src_account_id();
        n.src_platform = pb.src_platform();
        n.msg.assign(pb.msg().begin(), pb.msg().end());
        LOG_DEBUG(ShadNet, "RoomMessage room_id={} src={} event={:#x} bytes={}", n.room_id,
                  n.src_member_id, n.event, n.msg.size());
        if (onRoomMessage)
            onRoomMessage(n);
        break;
    }
    case NotificationType::WebApiPushEvent: {
        // Length-prefixed fields: npServiceName, npServiceLabel(u32 LE), dataType,
        // data, fromNpid, toNpid. ExtractBlob returns {} past the end, so a short
        // payload degrades to empty trailing fields rather than reading OOB.
        NotifyWebApiPushEvent n;
        int off = 0;
        n.npServiceName = ExtractBlob(payload, off);
        off += 4 + static_cast<int>(n.npServiceName.size());
        if (off + 4 <= static_cast<int>(payload.size())) {
            n.npServiceLabel = GetLE32(payload.data() + off);
            off += 4;
        }
        n.dataType = ExtractBlob(payload, off);
        off += 4 + static_cast<int>(n.dataType.size());
        n.data = ExtractBlob(payload, off);
        off += 4 + static_cast<int>(n.data.size());
        n.fromNpid = ExtractBlob(payload, off);
        off += 4 + static_cast<int>(n.fromNpid.size());
        n.toNpid = ExtractBlob(payload, off);
        off += 4 + static_cast<int>(n.toNpid.size());
        // Optional extended-data section appended after toNpid: u32 LE count, then
        // (blob key, blob value) per pair. Absent on older servers -> no bytes left ->
        // zero pairs. Length-guarded throughout; count capped to avoid runaway on a
        // malformed packet.
        if (off + 4 <= static_cast<int>(payload.size())) {
            const u32 count = GetLE32(payload.data() + off);
            off += 4;
            bool extd_complete = count <= 256;
            for (u32 i = 0; i < count && i < 256; ++i) {
                if (off + 4 > static_cast<int>(payload.size())) {
                    extd_complete = false;
                    break;
                }
                std::string key = ExtractBlob(payload, off);
                off += 4 + static_cast<int>(key.size());
                if (off + 4 > static_cast<int>(payload.size())) {
                    extd_complete = false;
                    break;
                }
                std::string val = ExtractBlob(payload, off);
                off += 4 + static_cast<int>(val.size());
                n.extdData.emplace_back(std::move(key), std::move(val));
            }
            if (extd_complete && off + 16 <= static_cast<int>(payload.size())) {
                n.fromAccountId = GetLE64(payload.data() + off);
                n.toAccountId = GetLE64(payload.data() + off + 8);
            }
        }
        LOG_INFO(ShadNet,
                 "WebApiPushEvent svc='{}' type='{}' from='{}'({}) to='{}'({}) bytes={} extd={}",
                 n.npServiceName, n.dataType, n.fromNpid, n.fromAccountId, n.toNpid, n.toAccountId,
                 n.data.size(), n.extdData.size());
        if (onWebApiPushEvent)
            onWebApiPushEvent(n);
        break;
    }
    case NotificationType::ServiceUnavailable: {
        shadnet::NotifyServiceUnavailable pb;
        if (!pb.ParseFromString(blob)) {
            LOG_WARNING(ShadNet, "ServiceUnavailable parse error");
            break;
        }
        NotifyServiceUnavailable n;
        n.service = pb.service();
        n.reason = pb.reason();
        n.inUse = pb.in_use();
        n.limit = pb.limit();
        LOG_INFO(ShadNet, "ServiceUnavailable service={} reason={} in_use={} limit={}", n.service,
                 n.reason, n.inUse, n.limit);
        if (onServiceUnavailable)
            onServiceUnavailable(n);
        break;
    }
    case NotificationType::ClientRejected: {
        shadnet::NotifyClientRejected pb;
        if (!pb.ParseFromString(blob)) {
            LOG_WARNING(ShadNet, "ClientRejected parse error");
            break;
        }
        NotifyClientRejected n;
        n.reason = pb.reason();
        n.message = pb.message();
        n.version = pb.version();
        LOG_ERROR(ShadNet, "Server rejected this client (reason={}, version='{}'): {}", n.reason,
                  n.version, n.message);
        if (onClientRejected)
            onClientRejected(n);
        break;
    }
    default:
        LOG_DEBUG(ShadNet, "Unknown notification type {}", cmd_raw);
        break;
    }
}

void ShadNetClient::PutLE16(std::vector<u8>& b, size_t off, u16 v) {
    b[off] = static_cast<u8>(v);
    b[off + 1] = static_cast<u8>(v >> 8);
}
void ShadNetClient::PutLE32(std::vector<u8>& b, size_t off, u32 v) {
    b[off] = static_cast<u8>(v);
    b[off + 1] = static_cast<u8>(v >> 8);
    b[off + 2] = static_cast<u8>(v >> 16);
    b[off + 3] = static_cast<u8>(v >> 24);
}
void ShadNetClient::PutLE64(std::vector<u8>& b, size_t off, u64 v) {
    for (int i = 0; i < 8; ++i)
        b[off + i] = static_cast<u8>(v >> (8 * i));
}
u16 ShadNetClient::GetLE16(const u8* p) {
    return static_cast<u16>(p[0]) | (static_cast<u16>(p[1]) << 8);
}
u32 ShadNetClient::GetLE32(const u8* p) {
    return static_cast<u32>(p[0]) | (static_cast<u32>(p[1]) << 8) | (static_cast<u32>(p[2]) << 16) |
           (static_cast<u32>(p[3]) << 24);
}
u64 ShadNetClient::GetLE64(const u8* p) {
    u64 v = 0;
    for (int i = 0; i < 8; ++i)
        v |= static_cast<u64>(p[i]) << (8 * i);
    return v;
}

} // namespace ShadNet
