// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <span>
#include <string>
#include <utility>
#include <vector>
#include <fmt/format.h>

#include "common/logging/log.h"
#include "core/libraries/net/net.h"
#include "core/libraries/net/net_game_connection.h"
#include "core/libraries/net/net_local_addresses.h"
#include "core/libraries/net/net_log.h"
#include "core/libraries/net/net_p2p.h"
#include "core/libraries/net/net_translate.h"
#include "core/libraries/net/net_upnp.h"
#include "core/net/guest_net.h"
#include "core/net/p2p_codec.h"

#ifndef _WIN32
#include <netdb.h>
#endif

namespace Libraries::Net {

namespace {

using Host::Error;

enum SignalingChannel : size_t { Signaling = 0, Control = 1, Matching2 = 2, ChannelCount };

size_t ClassifySignaling(std::span<const u8> packet) {
    if (packet.size() < 5 || std::memcmp(packet.data(), "SHAD", 4) != 0) {
        return Signaling;
    }
    switch (packet[4]) {
    case 0x10:
        return Control;
    case 0x21:
        return Matching2;
    default:
        return Signaling;
    }
}

struct P2PState {
    std::mutex mutex;
    std::shared_ptr<P2P::Transport> transport;
    std::shared_ptr<P2P::Keyring> keyring = std::make_shared<P2P::Keyring>();
    u16 configured_port = 3658; // host order
    u32 advertised_addr = 0;    // network order
    std::chrono::steady_clock::time_point retry_after{};
    std::pair<u16, Error> last_failure{0, Error::Ok};
    u32 observed_addr = 0; // network order, from the server's STUN echo
    u16 observed_port = 0;
    // What the transport is told again when it starts anew.
    P2P::PlayerId self = 0;
    std::map<P2P::PlayerId, P2P::Contact> contacts;
    std::vector<P2P::PlayerId> kept;
    std::vector<P2P::RelayOffer> relays;
    std::optional<P2P::SecretKey> relay_key;
    std::optional<P2P::Endpoint> server;
};

constexpr size_t MaxContacts = 256;
std::atomic<bool> g_trouble{false};

P2P::Endpoint MakeEndpoint(u32 addr, u16 port) { // network order
    sockaddr_in in{};
    in.sin_family = AF_INET;
    in.sin_addr.s_addr = addr;
    in.sin_port = port;
    return P2P::Endpoint::FromSockaddr(reinterpret_cast<const sockaddr*>(&in), sizeof(in));
}

P2P::PlayerId Player(u64 account_id) {
    return static_cast<P2P::PlayerId>(account_id) & P2P::PlayerIdMask;
}

bool IsSet(const char* name) {
    const char* env = std::getenv(name);
    return env != nullptr && env[0] == '1';
}

void TellTransport(const P2PState& state) {
    if (!state.transport) {
        return;
    }
    state.transport->SetSelf(state.self);
    state.transport->SetServer(state.server);
    state.transport->SetRelayOnlyForTesting(IsSet("SHADPS4_P2P_RELAY_ONLY"));
    for (const auto& [id, contact] : state.contacts) {
        state.transport->SetContact(contact);
    }
    for (const P2P::PlayerId id : state.kept) {
        state.transport->OpenPlayer(id);
    }
    state.transport->SetRelays(state.relays);
    state.transport->ServeRelay(state.relay_key);
}

// SHADPS4_P2P_TEST_NET=<own address>@<simulator>[,<own IPv6 address>]: this PC is one of several
// behind routers of a simulated internet (tests/network/net_lab.cpp).
struct TestNet {
    P2P::Endpoint own;
    P2P::Endpoint simulator;
    std::string own_v6;
};
std::optional<TestNet> GetTestNet() {
    const char* env = std::getenv("SHADPS4_P2P_TEST_NET");
    const std::string text = env != nullptr ? env : "";
    const size_t at = text.find('@');
    if (at == std::string::npos) {
        return std::nullopt;
    }
    const size_t comma = std::min(text.find(',', at), text.size());
    const auto own = P2P::Endpoint::Parse(text.substr(0, at));
    const auto simulator = P2P::Endpoint::Parse(text.substr(at + 1, comma - at - 1));
    if (!own || !simulator) {
        LOG_ERROR(Lib_Net, "SHADPS4_P2P_TEST_NET is not <own>@<simulator>: {}", text);
        return std::nullopt;
    }
    return TestNet{*own, *simulator, comma < text.size() ? text.substr(comma + 1) : ""};
}

P2PState& P2PStateInstance() {
    static P2PState state;
    return state;
}

void LogBroadcast(std::span<const u8> packet, const P2P::Endpoint& from) {
    char address[INET6_ADDRSTRLEN] = "?";
    const auto* sa = from.Sockaddr();
    if (sa->sa_family == AF_INET) {
        inet_ntop(AF_INET, &reinterpret_cast<const sockaddr_in*>(sa)->sin_addr, address,
                  sizeof(address));
    } else if (sa->sa_family == AF_INET6) {
        inet_ntop(AF_INET6, &reinterpret_cast<const sockaddr_in6*>(sa)->sin6_addr, address,
                  sizeof(address));
    }
    std::string hex;
    const size_t shown = std::min<size_t>(packet.size(), 64);
    hex.reserve(shown * 3);
    for (size_t i = 0; i < shown; ++i) {
        fmt::format_to(std::back_inserter(hex), "{}{:02x}", i == 0 ? "" : " ", packet[i]);
    }
    LOG_WARNING(Lib_Net,
                "P2P broadcast packet received (layout assumed; please report this line): "
                "from {}:{}, {} bytes: {}{}",
                address, from.Port(), packet.size(), hex, packet.size() > shown ? " ..." : "");
}

constexpr u16 P2PPortFallbacks = 16;

u16 StartLocked(P2PState& state, u16 udp_port, bool allow_fallback) {
    if (!Host::Initialize()) {
        return 0;
    }
    P2P::TransportConfig config;
    config.signaling_channels = ChannelCount;
    config.classify_signaling = ClassifySignaling;
    // A title that loads a map on its main thread reads nothing meanwhile, over four seconds in
    // Firewall Zero Hour's lobby, while the host sends up to 64 KB/s: what does not fit is lost.
    config.datagram_queue_bytes = 512 * 1024;
    config.on_route = [](const std::string& text) { GameConnection::NoteEvent(text); };
    config.on_trouble = [] { g_trouble = true; };
    config.only_players = true;
    config.ipv6 = true;
    const auto test_net = GetTestNet();
    if (test_net) {
        config.test_net = test_net->simulator;
        LOG_WARNING(Lib_Net, "P2P goes through the simulated internet at {}, as {}",
                    test_net->simulator.Text(), test_net->own.Text());
    }
    const auto try_port = [&](u16 port, Error* error) {
        auto codec = std::make_unique<P2P::FramingCodec>(state.keyring, LogBroadcast);
        return P2P::Transport::Create(
            AF_INET, test_net ? test_net->own : P2P::Endpoint::IPv4("0.0.0.0", port),
            std::move(codec), config, error);
    };
    Error error;
    auto transport = try_port(udp_port, &error);
    for (u16 i = 1; !transport && allow_fallback && error == Error::AddrInUse && udp_port != 0 &&
                    i <= P2PPortFallbacks && udp_port + i <= 0xffff;
         ++i) {
        transport = try_port(static_cast<u16>(udp_port + i), &error);
    }
    if (transport) {
        // A distant link for tests on one PC: SHADPS4_P2P_TEST_DELAY_MS, _JITTER_MS, _LOSS (%).
        const auto number = [](const char* name) {
            const char* env = std::getenv(name);
            return env != nullptr ? std::max(0.0, std::atof(env)) : 0.0;
        };
        const double delay = number("SHADPS4_P2P_TEST_DELAY_MS");
        const double jitter = number("SHADPS4_P2P_TEST_JITTER_MS");
        const double loss = std::min(100.0, number("SHADPS4_P2P_TEST_LOSS"));
        if (delay > 0 || jitter > 0 || loss > 0) {
            using Ms = std::chrono::duration<double, std::milli>;
            transport->SetOutgoingDelayForTesting(
                std::chrono::duration_cast<P2P::Clock::duration>(Ms{delay}),
                std::chrono::duration_cast<P2P::Clock::duration>(Ms{jitter}));
            transport->SetOutgoingLossForTesting(loss / 100.0);
            LOG_WARNING(Lib_Net,
                        "P2P test link: every packet sent {} ms late (+ up to {} ms), {}% lost",
                        delay, jitter, loss);
        }
    }
    if (!transport) {
        if (state.last_failure != std::pair{udp_port, error}) {
            state.last_failure = {udp_port, error};
            LOG_ERROR(Lib_Net, "cannot start P2P on UDP port {}: {}", udp_port,
                      ErrnoName(static_cast<int>(error)));
        } else {
            LOG_DEBUG(Lib_Net, "cannot start P2P on UDP port {}: {}", udp_port,
                      ErrnoName(static_cast<int>(error)));
        }
        return 0;
    }
    state.last_failure = {0, Error::Ok};
    const u16 port = transport->BoundPort();
    state.transport = transport;
    TellTransport(state);
    Core::Net::SetP2PTransport(AF_INET, std::move(transport));
    if (udp_port != 0 && port != udp_port) {
        LOG_WARNING(Lib_Net,
                    "UDP port {} is in use (another instance?), P2P transport on UDP port {} "
                    "instead. Set p2p_port to choose one.",
                    udp_port, port);
    } else {
        LOG_INFO(Lib_Net, "P2P transport on UDP port {}", port);
    }
    return port;
}

u16 PortToBind(const P2PState& state, const SystemHooks& hooks) {
    return hooks.p2p_port ? hooks.p2p_port() : state.configured_port;
}

std::shared_ptr<P2P::Transport> RunningTransport() {
    auto& state = P2PStateInstance();
    const auto hooks = GetSystemHooks();
    std::shared_ptr<P2P::Transport> transport;
    u16 started = 0;
    {
        std::scoped_lock lock{state.mutex};
        const auto now = std::chrono::steady_clock::now();
        if (!state.transport && now >= state.retry_after) {
            started = StartLocked(state, PortToBind(state, hooks), true);
            if (started == 0) {
                state.retry_after = now + std::chrono::seconds{2};
            }
        }
        transport = state.transport;
    }
    if (started != 0 && hooks.p2p_started && !GetTestNet()) {
        hooks.p2p_started(started);
    }
    return transport;
}

int ChannelSendTo(const void* data, u32 len, u32 dest_addr, u16 dest_port) {
    const auto transport = RunningTransport();
    if (!transport || (data == nullptr && len != 0)) {
        return -1;
    }
    sockaddr_in to{};
    to.sin_family = AF_INET;
    to.sin_addr.s_addr = dest_addr;
    to.sin_port = dest_port;
    const auto endpoint =
        P2P::Endpoint::FromSockaddr(reinterpret_cast<const sockaddr*>(&to), sizeof(to));
    const Error e = transport->SendSignaling(
        {static_cast<const u8*>(data), static_cast<size_t>(len)}, endpoint);
    return e == Error::Ok ? static_cast<int>(len) : -1;
}

int ChannelRecvFrom(size_t channel, void* buf, u32 len, u32* from_addr, u16* from_port) {
    const auto transport = RunningTransport();
    std::vector<u8> packet;
    P2P::Endpoint from;
    if (!transport || !transport->RecvSignaling(channel, &packet, &from)) {
        return -1;
    }
    const u32 n = std::min<u32>(len, static_cast<u32>(packet.size()));
    if (buf != nullptr) {
        std::memcpy(buf, packet.data(), n);
    }
    const auto* in = reinterpret_cast<const sockaddr_in*>(&from.addr);
    if (from_addr != nullptr) {
        *from_addr = in->sin_addr.s_addr;
    }
    if (from_port != nullptr) {
        *from_port = in->sin_port;
    }
    return static_cast<int>(n);
}

constexpr std::array<u8, 4> StunCookie{0x21, 0x12, 0xa4, 0x42};
constexpr size_t StunHeaderSize = 20;
constexpr u16 StunBindingSuccess = 0x0101;
constexpr u16 StunMappedAddress = 0x0001;
constexpr u16 StunXorMappedAddress = 0x0020;
constexpr u16 DefaultStunPort = 3478;
constexpr u16 DefaultStunSecondPort = 53;
constexpr auto StunRetryInterval = std::chrono::seconds{2};
constexpr auto StunRefreshInterval = std::chrono::seconds{20};
constexpr auto StunResolveInterval = std::chrono::seconds{30};
constexpr int StunUnansweredLimit = 5;

using StunTransaction = std::array<u8, 12>;

struct StunState {
    std::mutex mutex;
    std::optional<P2P::Endpoint> server;
    std::chrono::steady_clock::time_point next_resolve{};
    std::chrono::steady_clock::time_point next_request{};
    StunTransaction transaction{};
    int unanswered = 0;
    bool answered = false;
    std::pair<u32, u16> mapped{};
    // The same question to the server's second port.
    StunTransaction second_transaction{};
    std::pair<u32, u16> second_mapped{};
    int second_requests = 0;
};

constexpr int StunSecondRequests = 3;

StunState& Stun() {
    static StunState stun;
    return stun;
}

std::atomic<NatMapping> g_nat_mapping{NatMapping::Unknown};

void SendStunRequest(P2P::Transport& transport, const P2P::Endpoint& server,
                     StunTransaction& transaction) {
    static std::mt19937 rng{std::random_device{}()};
    for (u8& b : transaction) {
        b = static_cast<u8>(rng());
    }
    std::array<u8, StunHeaderSize> request{0x00, 0x01, 0x00, 0x00};
    std::memcpy(request.data() + 4, StunCookie.data(), StunCookie.size());
    std::memcpy(request.data() + 8, transaction.data(), transaction.size());
    transport.SendPlain(request, server);
}

P2P::Endpoint SecondStunPort(const P2P::Endpoint& server) {
    const char* env = std::getenv("SHADPS4_STUN_SECOND_PORT");
    const int value = env != nullptr ? std::atoi(env) : 0;
    const u16 port = value > 0 && value <= 0xffff ? static_cast<u16>(value) : DefaultStunSecondPort;
    const auto* in = reinterpret_cast<const sockaddr_in*>(&server.addr);
    return MakeEndpoint(in->sin_addr.s_addr, sceNetHtons(port));
}

void NoteNatMapping(const StunState& stun, u16 bound_port) {
    if (stun.mapped.second == 0 || stun.second_mapped.second == 0) {
        return;
    }
    const NatMapping mapping =
        stun.mapped == stun.second_mapped ? NatMapping::Same : NatMapping::Varies;
    if (g_nat_mapping.exchange(mapping) != mapping) {
        LOG_INFO(Lib_Net, "NAT: {} (public port {}, {} towards the second port, {} on this PC)",
                 mapping == NatMapping::Same ? "one public port for every destination"
                                             : "another public port for each destination",
                 sceNetNtohs(stun.mapped.second), sceNetNtohs(stun.second_mapped.second),
                 bound_port);
    }
}

std::optional<P2P::Endpoint> ResolveStunServer() {
    const char* env = std::getenv("SHADPS4_STUN_SERVER");
    std::string host = env && env[0] != '\0' ? env : "stun.cloudflare.com";
    u16 port = DefaultStunPort;
    if (const auto colon = host.rfind(':'); colon != std::string::npos) {
        const int value = std::atoi(host.c_str() + colon + 1);
        port = value > 0 && value <= 0xffff ? static_cast<u16>(value) : DefaultStunPort;
        host.erase(colon);
    }
    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    addrinfo* found = nullptr;
    if (!Host::Initialize() || getaddrinfo(host.c_str(), nullptr, &hints, &found) != 0 ||
        found == nullptr) {
        LOG_ERROR(Lib_Net, "STUN: cannot resolve '{}'", host);
        return std::nullopt;
    }
    const u32 addr = reinterpret_cast<const sockaddr_in*>(found->ai_addr)->sin_addr.s_addr;
    freeaddrinfo(found);
    LOG_INFO(Lib_Net, "STUN server {}:{}", host, port);
    return MakeEndpoint(addr, sceNetHtons(port));
}

// The mapped address of a binding success response to `transaction`, in network order.
bool ParseStunAnswer(std::span<const u8> packet, const std::array<u8, 12>& transaction, u32* addr,
                     u16* port) {
    if (packet.size() < StunHeaderSize || ((packet[0] << 8) | packet[1]) != StunBindingSuccess ||
        std::memcmp(packet.data() + 4, StunCookie.data(), StunCookie.size()) != 0 ||
        std::memcmp(packet.data() + 8, transaction.data(), transaction.size()) != 0) {
        return false;
    }
    const size_t end =
        std::min(packet.size(), StunHeaderSize + ((size_t{packet[2]} << 8) | packet[3]));
    bool found = false;
    for (size_t pos = StunHeaderSize; pos + 4 <= end;) {
        const u16 type = static_cast<u16>((packet[pos] << 8) | packet[pos + 1]);
        const size_t len = (size_t{packet[pos + 2]} << 8) | packet[pos + 3];
        const u8* value = packet.data() + pos + 4;
        if (pos + 4 + len > end) {
            break;
        }
        // Family 1 is IPv4: one reserved byte, the family, the port, the address.
        const bool is_xor = type == StunXorMappedAddress;
        if ((is_xor || (type == StunMappedAddress && !found)) && len >= 8 && value[1] == 0x01) {
            std::array<u8, 6> raw{};
            std::memcpy(raw.data(), value + 2, raw.size());
            if (is_xor) {
                raw[0] ^= StunCookie[0];
                raw[1] ^= StunCookie[1];
                for (size_t i = 0; i < 4; ++i) {
                    raw[2 + i] ^= StunCookie[i];
                }
            }
            std::memcpy(port, raw.data(), 2);
            std::memcpy(addr, raw.data() + 2, 4);
            found = true;
            if (is_xor) {
                break;
            }
        }
        pos += 4 + ((len + 3) & ~size_t{3});
    }
    return found && *addr != 0 && *port != 0;
}

} // namespace

bool P2PStunStep(u32* mapped_addr, u16* mapped_port) {
    const auto transport = RunningTransport();
    if (!transport) {
        return false;
    }
    StunState& stun = Stun();
    std::scoped_lock lock{stun.mutex};
    const auto now = std::chrono::steady_clock::now();
    if (!stun.server) {
        if (now < stun.next_resolve) {
            return false;
        }
        stun.next_resolve = now + StunResolveInterval;
        stun.server = ResolveStunServer();
        stun.unanswered = 0;
        if (!stun.server) {
            return false;
        }
    }

    bool got = false;
    std::vector<u8> packet;
    while (transport->RecvPlain(&packet)) {
        if (ParseStunAnswer(packet, stun.transaction, mapped_addr, mapped_port)) {
            got = true;
            stun.answered = true;
            stun.unanswered = 0;
            stun.next_request = now + StunRefreshInterval;
            const std::pair mapped{*mapped_addr, *mapped_port};
            if (stun.mapped != mapped) {
                stun.mapped = mapped;
                stun.second_mapped = {};
                stun.second_requests = 0;
            }
            if (stun.second_mapped.second == 0 && stun.second_requests < StunSecondRequests) {
                ++stun.second_requests;
                SendStunRequest(*transport, SecondStunPort(*stun.server), stun.second_transaction);
            }
        } else if (u32 addr = 0; stun.second_requests != 0) {
            u16 port = 0;
            if (ParseStunAnswer(packet, stun.second_transaction, &addr, &port)) {
                stun.second_mapped = {addr, port};
                NoteNatMapping(stun, transport->BoundPort());
            }
        }
    }

    if (now >= stun.next_request) {
        if (++stun.unanswered > StunUnansweredLimit) {
            // Its address may have changed, or it is down: look the name up again.
            stun.server.reset();
            stun.answered = false;
            return got;
        }
        SendStunRequest(*transport, *stun.server, stun.transaction);
        stun.next_request = now + StunRetryInterval;
    }
    return got;
}

bool GetP2PObservedAddress(u32* addr, u16* port) {
    auto& state = P2PStateInstance();
    std::scoped_lock lock{state.mutex};
    *addr = state.observed_addr;
    *port = state.observed_port;
    return state.observed_addr != 0 && state.observed_port != 0;
}

NatMapping GetP2PNatMapping() {
    return g_nat_mapping.load();
}

void AskP2PStunNow() {
    StunState& stun = Stun();
    std::scoped_lock lock{stun.mutex};
    stun.next_request = {};
}

void ConfigureP2P(u16 udp_port, u32 advertised_addr) {
    auto& state = P2PStateInstance();
    std::scoped_lock lock{state.mutex};
    state.configured_port = udp_port;
    state.advertised_addr = advertised_addr;
    const u32 ip = sceNetNtohl(advertised_addr);
    LOG_INFO(Lib_Net, "P2P configured: UDP port {}, advertised address {}.{}.{}.{}", udp_port,
             ip >> 24, (ip >> 16) & 0xff, (ip >> 8) & 0xff, ip & 0xff);
}

P2PAddress P2PAddressOf(u64 account_id) {
    const auto address = P2P::VirtualAddress(Player(account_id));
    const auto* in = reinterpret_cast<const sockaddr_in*>(&address.addr);
    return {in->sin_addr.s_addr, in->sin_port};
}

P2PAddress GetP2POwnAddress() {
    auto& state = P2PStateInstance();
    std::scoped_lock lock{state.mutex};
    return P2PAddressOf(state.self);
}

void SetP2PSelf(u64 account_id) {
    auto& state = P2PStateInstance();
    std::scoped_lock lock{state.mutex};
    if (state.self == Player(account_id)) {
        return;
    }
    state.self = Player(account_id);
    state.contacts.clear();
    state.kept.clear();
    state.relays.clear();
    if (state.transport) {
        state.transport->SetSelf(state.self);
    }
}

namespace {

void SetContact(P2P::Contact contact) {
    auto& state = P2PStateInstance();
    std::scoped_lock lock{state.mutex};
    if (contact.id == 0 || contact.id == state.self) {
        return;
    }
    if (state.contacts.size() >= MaxContacts && !state.contacts.contains(contact.id)) {
        std::erase_if(state.contacts, [&](const auto& entry) {
            return std::ranges::find(state.kept, entry.first) == state.kept.end();
        });
    }
    if (state.transport) {
        state.transport->SetContact(contact);
    }
    state.contacts[contact.id] = std::move(contact);
}

} // namespace

void SetP2PContact(u64 account_id, std::span<const u8> key,
                   const std::vector<std::string>& candidates) {
    P2P::Contact contact{.id = Player(account_id)};
    if (key.size() != contact.key.size()) {
        LOG_ERROR(Lib_Net, "P2P player {}: a key of {} bytes, not used", contact.id, key.size());
        return;
    }
    std::ranges::copy(key, contact.key.begin());
    for (const std::string& text : candidates) {
        if (const auto address = P2P::Endpoint::Parse(text)) {
            contact.candidates.push_back(*address);
        }
    }
    LOG_DEBUG(Lib_Net, "P2P player {}: {} addresses to try", contact.id,
              contact.candidates.size());
    SetContact(std::move(contact));
}

void SetP2PContact(u64 account_id, u32 addr, u16 port) {
    P2P::PlayerId self = 0;
    {
        auto& state = P2PStateInstance();
        std::scoped_lock lock{state.mutex};
        self = state.self;
    }
    // Anybody can make this key: it keeps nothing secret, it only lets the two of them talk.
    P2P::Contact contact{.id = Player(account_id)};
    const auto ids = std::minmax(self, contact.id);
    const std::array<u32, 2> message{ids.first, ids.second};
    contact.key = P2P::HmacSha256({}, {reinterpret_cast<const u8*>(message.data()), 8});
    if (addr != 0 && port != 0) {
        contact.candidates.push_back(MakeEndpoint(addr, port));
    }
    SetContact(std::move(contact));
}

bool HasP2PContact(u64 account_id) {
    auto& state = P2PStateInstance();
    std::scoped_lock lock{state.mutex};
    return state.contacts.contains(Player(account_id));
}

void KeepP2PPlayers(const std::vector<P2PAddress>& players) {
    std::vector<P2P::PlayerId> kept;
    for (const P2PAddress& player : players) {
        if (const auto id = P2P::PlayerAt(MakeEndpoint(player.addr, player.port))) {
            kept.push_back(*id);
        }
    }
    std::ranges::sort(kept);
    kept.erase(std::ranges::unique(kept).begin(), kept.end());
    auto& state = P2PStateInstance();
    std::scoped_lock lock{state.mutex};
    if (kept == state.kept) {
        return;
    }
    if (state.transport) {
        for (const P2P::PlayerId id : state.kept) {
            if (!std::ranges::binary_search(kept, id)) {
                state.transport->ClosePlayer(id);
            }
        }
        for (const P2P::PlayerId id : kept) {
            state.transport->OpenPlayer(id);
        }
    }
    state.kept = std::move(kept);
}

std::optional<P2PPlayerState> GetP2PPlayerState(P2PAddress player) {
    const auto id = P2P::PlayerAt(MakeEndpoint(player.addr, player.port));
    auto& state = P2PStateInstance();
    std::scoped_lock lock{state.mutex};
    if (!id || !state.transport) {
        return std::nullopt;
    }
    const auto link = state.transport->PlayerState(*id);
    return link ? std::optional{P2PPlayerState{link->connected, link->relayed, link->hosted}}
                : std::nullopt;
}

std::vector<P2PWantedRoom> TakeP2PWantedRooms() {
    auto& state = P2PStateInstance();
    std::scoped_lock lock{state.mutex};
    std::vector<P2PWantedRoom> wanted;
    if (state.transport) {
        for (auto& room : state.transport->TakeWantedRooms()) {
            wanted.push_back({room.id, std::move(room.last)});
        }
    }
    return wanted;
}

void SetP2PRoom(u64 account_id, const std::string& relay, u16 port, const std::string& room,
                const std::string& secret, bool is_host) {
    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    addrinfo* found = nullptr;
    if (!Host::Initialize() || getaddrinfo(relay.c_str(), nullptr, &hints, &found) != 0 ||
        found == nullptr) {
        LOG_ERROR(Lib_Net, "The hosted relay's name '{}' leads nowhere", relay);
        return;
    }
    const u32 addr = reinterpret_cast<const sockaddr_in*>(found->ai_addr)->sin_addr.s_addr;
    freeaddrinfo(found);
    auto& state = P2PStateInstance();
    std::scoped_lock lock{state.mutex};
    if (state.transport) {
        state.transport->SetRoom(Player(account_id), {.relay = MakeEndpoint(addr, sceNetHtons(port)),
                                                      .name = room,
                                                      .secret = secret,
                                                      .host = is_host});
    }
}

void LeaveP2PRooms() {
    auto& state = P2PStateInstance();
    std::scoped_lock lock{state.mutex};
    if (state.transport) {
        state.transport->LeaveRooms();
    }
}

void SetP2PServer(u32 addr, u16 port) {
    auto& state = P2PStateInstance();
    std::scoped_lock lock{state.mutex};
    state.server =
        addr != 0 && port != 0 ? std::optional{MakeEndpoint(addr, port)} : std::nullopt;
    if (state.transport) {
        state.transport->SetServer(state.server);
    }
}

void SetP2PObservedAddress(u32 addr, u16 port) {
    auto& state = P2PStateInstance();
    std::scoped_lock lock{state.mutex};
    state.observed_addr = addr;
    state.observed_port = port;
}

std::vector<std::string> GetP2PHomeAddresses() {
    if (const auto test_net = GetTestNet()) {
        return {test_net->own.Text()};
    }
    const u16 port = GetP2PBoundPort();
    return port != 0 ? LocalIPv4Addresses(port) : std::vector<std::string>{};
}

std::vector<std::string> GetP2PMoreAddresses() {
    if (const auto test_net = GetTestNet()) {
        return test_net->own_v6.empty() ? std::vector<std::string>{}
                                        : std::vector{test_net->own_v6};
    }
    std::vector<std::string> more;
    auto& state = P2PStateInstance();
    std::scoped_lock lock{state.mutex};
    if (!state.transport) {
        return more;
    }
    if (state.transport->HasIPv6()) {
        more = LocalIPv6Addresses(state.transport->BoundPort());
    }
    // The port the router opened for us, when it is not the one a STUN server sees.
    const auto& upnp = UPnPClient::Instance();
    if (const u16 port = upnp.GetExternalPort();
        port != 0 && upnp.GetExternalIp() == state.observed_addr &&
        sceNetHtons(port) != state.observed_port) {
        more.push_back(MakeEndpoint(state.observed_addr, sceNetHtons(port)).Text());
    }
    return more;
}

bool TakeP2PTrouble() {
    return g_trouble.exchange(false);
}

void SetP2PRelays(const std::vector<P2PRelay>& relays) {
    const char* env = std::getenv("SHADPS4_P2P_RELAY");
    const bool off = env != nullptr && (std::string_view{env} == "off" || env[0] == '0');
    std::vector<P2P::RelayOffer> list;
    for (const P2PRelay& relay : relays) {
        if (!off) {
            list.push_back({Player(relay.account_id), MakeEndpoint(relay.addr, relay.port),
                            relay.expires, relay.ticket});
        }
    }
    auto& state = P2PStateInstance();
    std::scoped_lock lock{state.mutex};
    if (list.size() != state.relays.size()) {
        LOG_INFO(Lib_Net, "P2P relay: {} served by other players", list.size());
    }
    state.relays = std::move(list);
    if (state.transport) {
        state.transport->SetRelays(state.relays);
    }
}

std::vector<std::pair<u32, u16>> GetP2PReachableRelays() {
    auto& state = P2PStateInstance();
    std::scoped_lock lock{state.mutex};
    std::vector<std::pair<u32, u16>> reachable;
    if (!state.transport) {
        return reachable;
    }
    for (const P2P::PlayerId id : state.transport->ReachableRelays()) {
        const auto relay = std::ranges::find(state.relays, id, &P2P::RelayOffer::id);
        if (relay != state.relays.end()) {
            const auto* in = reinterpret_cast<const sockaddr_in*>(&relay->address.addr);
            reachable.emplace_back(in->sin_addr.s_addr, in->sin_port);
        }
    }
    return reachable;
}

bool P2PRelayWanted() {
    const char* env = std::getenv("SHADPS4_P2P_SERVE_RELAY");
    return !(env != nullptr && env[0] == '0');
}

void ServeP2PRelay(std::span<const u8> key) {
    std::optional<P2P::SecretKey> secret;
    if (P2PRelayWanted() && key.size() == std::tuple_size_v<P2P::SecretKey>) {
        std::ranges::copy(key, secret.emplace().begin());
    }
    auto& state = P2PStateInstance();
    std::scoped_lock lock{state.mutex};
    if (state.relay_key.has_value() != secret.has_value()) {
        LOG_INFO(Lib_Net, "P2P relay for other players: {}",
                 secret ? "served from the P2P port" : "off");
    }
    state.relay_key = secret;
    if (state.transport) {
        state.transport->ServeRelay(secret);
    }
}

void PunchP2P(u32 addr, u16 port) {
    auto& state = P2PStateInstance();
    std::scoped_lock lock{state.mutex};
    if (state.transport) {
        state.transport->Punch(MakeEndpoint(addr, port));
    }
}

u16 StartP2P(u16 udp_port) {
    StopP2P();
    auto& state = P2PStateInstance();
    u16 started = 0;
    {
        std::scoped_lock lock{state.mutex};
        started = StartLocked(state, udp_port, false);
        state.retry_after = {};
    }
    const auto hooks = GetSystemHooks();
    if (started != 0 && hooks.p2p_started && !GetTestNet()) {
        hooks.p2p_started(started);
    }
    return started;
}

void StopP2P() {
    auto& state = P2PStateInstance();
    u16 stopped = 0;
    {
        std::scoped_lock lock{state.mutex};
        if (state.transport) {
            stopped = state.transport->BoundPort();
        }
        state.transport.reset();
        state.retry_after = {};
        Core::Net::SetP2PTransport(AF_INET, nullptr);
    }
    if (stopped != 0) {
        LOG_INFO(Lib_Net, "P2P transport on UDP port {} stopped", stopped);
    }
    const auto hooks = GetSystemHooks();
    if (stopped != 0 && hooks.p2p_stopped) {
        hooks.p2p_stopped(stopped);
    }
}

std::shared_ptr<P2P::Keyring> GetP2PKeyring() {
    auto& state = P2PStateInstance();
    std::scoped_lock lock{state.mutex};
    return state.keyring;
}

bool EnsureP2PTransport() {
    return RunningTransport() != nullptr;
}

bool P2PTransportIsReady() {
    auto& state = P2PStateInstance();
    std::scoped_lock lock{state.mutex};
    return state.transport != nullptr;
}

u16 GetP2PConfiguredPort() {
    const auto hooks = GetSystemHooks();
    auto& state = P2PStateInstance();
    std::scoped_lock lock{state.mutex};
    return PortToBind(state, hooks);
}

void NoteP2PSignalingRtt(u32 addr, u16 port, u32 rtt_us) {
    std::shared_ptr<P2P::Transport> transport;
    {
        auto& state = P2PStateInstance();
        std::scoped_lock lock{state.mutex};
        transport = state.transport;
    }
    if (transport) {
        transport->NoteSignalingRtt(MakeEndpoint(addr, port), std::chrono::microseconds{rtt_us});
    }
}

u16 GetP2PBoundPort() {
    auto& state = P2PStateInstance();
    std::scoped_lock lock{state.mutex};
    return state.transport ? state.transport->BoundPort() : 0;
}

u32 GetP2PAdvertisedAddr() {
    u32 configured = 0;
    {
        auto& state = P2PStateInstance();
        std::scoped_lock lock{state.mutex};
        configured = state.advertised_addr;
    }
    if (configured != 0) {
        return configured;
    }
    const auto hooks = GetSystemHooks();
    return hooks.public_addr ? hooks.public_addr() : 0;
}

u16 GetP2PAdvertisedPort() {
    const u16 bound = GetP2PBoundPort();
    return bound != 0 ? bound : GetP2PConfiguredPort();
}

int P2PSignalingSendTo(const void* data, u32 len, u32 dest_addr, u16 dest_port) {
    return ChannelSendTo(data, len, dest_addr, dest_port);
}

int P2PSignalingRecvFrom(void* buf, u32 len, u32* from_addr, u16* from_port) {
    return ChannelRecvFrom(Signaling, buf, len, from_addr, from_port);
}

int P2PControlSendTo(const void* data, u32 len, u32 dest_addr, u16 dest_port) {
    return ChannelSendTo(data, len, dest_addr, dest_port);
}

int P2PControlRecvFrom(void* buf, u32 len, u32* from_addr, u16* from_port) {
    return ChannelRecvFrom(Control, buf, len, from_addr, from_port);
}

int P2PMatching2SendTo(const void* data, u32 len, u32 dest_addr, u16 dest_port) {
    return ChannelSendTo(data, len, dest_addr, dest_port);
}

int P2PMatching2RecvFrom(void* buf, u32 len, u32* from_addr, u16* from_port) {
    return ChannelRecvFrom(Matching2, buf, len, from_addr, from_port);
}

} // namespace Libraries::Net
