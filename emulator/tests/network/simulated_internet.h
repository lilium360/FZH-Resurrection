// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

// An internet to test against: homes behind routers of every kind, distance, loss, ways that die and
// routers that change their mind. It only decides what becomes of a packet and when: the tests of the
// links run it in a time of their own, net_lab.cpp runs it for real programs.

#pragma once

#include <algorithm>
#include <chrono>
#include <cstring>
#include <map>
#include <optional>
#include <random>
#include <set>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "core/net/p2p_endpoint.h"

namespace NetTest {

using Core::Net::Host::Clock;
using Core::Net::P2P::Endpoint;

// Who may come in: anybody; anybody to a port that was opened; the addresses, or the addresses and
// ports, that were written to. Symmetric: the last, and another public port for each destination.
enum class Router { Open, FullCone, Restricted, PortRestricted, Symmetric };

inline const char* Name(Router r) {
    switch (r) {
    case Router::Open:
        return "open";
    case Router::FullCone:
        return "full-cone";
    case Router::Restricted:
        return "restricted";
    case Router::PortRestricted:
        return "port-restricted";
    default:
        return "symmetric";
    }
}

inline u32 Ip4(const Endpoint& e) {
    return ntohl(reinterpret_cast<const sockaddr_in*>(&e.addr)->sin_addr.s_addr);
}
inline Endpoint At(u32 ip, u16 port) {
    Endpoint e;
    auto* in = reinterpret_cast<sockaddr_in*>(&e.addr);
    in->sin_family = AF_INET;
    in->sin_port = htons(port);
    in->sin_addr.s_addr = htonl(ip);
    return e;
}
inline u32 Ip4(const char* dotted) {
    return Ip4(Endpoint::IPv4(dotted, 1));
}

class SimulatedInternet {
public:
    struct Flight {
        Clock::time_point due;
        u64 order;
        Endpoint host; // the real address it goes to
        Endpoint source;
        std::vector<u8> packet;
    };
    struct Link {
        std::chrono::microseconds delay{28'000}; // one way, between two homes
        std::chrono::microseconds jitter{4'000};
        double loss = 0;
        double twice = 0; // delivered twice
    };

    static constexpr const char* StunServer = "198.51.100.1"; // any port

    Link link;
    std::chrono::seconds mapping_lifetime{30};
    std::set<u32> mute; // public addresses that the STUN server does not answer
    bool hairpin = false; // whether a router lets its own home in through the public address

    // `lan`: the first three numbers of the hosts' own addresses. `v6`: the home's IPv6 prefix, 64
    // bits; a host's address in it ends with its last number.
    void AddHome(const char* lan, const char* public_ip, Router router, const char* v6 = nullptr) {
        Home home;
        home.lan = Ip4((std::string(lan) + ".0").c_str()) >> 8;
        home.public_ip = Ip4(public_ip);
        home.router = router;
        if (v6 != nullptr) {
            in6_addr prefix{};
            inet_pton(AF_INET6, v6, &prefix);
            home.v6.emplace();
            std::memcpy(home.v6->data(), &prefix, 8);
        }
        homes_.push_back(std::move(home));
    }
    // The router starts again: what it had opened is gone, and it gives out other ports.
    void RestartRouter(const char* public_ip) {
        Home* const home = Public(Ip4(public_ip));
        home->out.clear();
        home->in.clear();
        home->allowed.clear();
        home->next_port += 1000;
        home->keeps_ports = false;
    }
    void Cut(const char* a, const char* b, bool on) {
        for (const auto& pair : {std::pair{Ip4(a), Ip4(b)}, std::pair{Ip4(b), Ip4(a)}}) {
            if (on) {
                cut_.insert(pair);
            } else {
                cut_.erase(pair);
            }
        }
    }
    // Somebody who is no home and answers for himself: a service on the internet. Packets to the address
    // come out as flights with it as `host`; the answers go in through FromOutside.
    void AddOutside(const char* public_ip) {
        outside_.insert(Ip4(public_ip));
    }
    bool IsOutside(const Endpoint& e) const {
        return e.Family() == AF_INET && outside_.contains(Ip4(e));
    }
    void FromOutside(const Endpoint& service, const Endpoint& to, std::span<const u8> packet,
                     Clock::time_point now) {
        Home* const home = Public(Ip4(to));
        if (!home || home->unplugged || cut_.contains({Ip4(service), home->public_ip})) {
            return;
        }
        if (const auto inside = In(*home, to.Port(), service, now)) {
            Deliver(*inside, service, packet, now, link.delay);
        }
    }
    // The home is off the net, or on it again.
    void Unplug(const char* public_ip, bool on) {
        Public(Ip4(public_ip))->unplugged = on;
    }
    std::optional<Endpoint> V6Of(const Endpoint& host) const {
        const Home* const home = Lan(Ip4(host));
        if (!home || !home->v6) {
            return std::nullopt;
        }
        Endpoint e;
        auto* in6 = reinterpret_cast<sockaddr_in6*>(&e.addr);
        in6->sin6_family = AF_INET6;
        in6->sin6_port = htons(host.Port());
        auto* bytes = reinterpret_cast<u8*>(&in6->sin6_addr);
        std::memcpy(bytes, home->v6->data(), 8);
        bytes[15] = static_cast<u8>(Ip4(host));
        return e;
    }

    void Send(const Endpoint& host, const Endpoint& to, std::span<const u8> packet,
              Clock::time_point now) {
        ++sent;
        bytes += packet.size();
        Home* const home = Lan(Ip4(host));
        if (!home) {
            return;
        }
        if (to.Family() == AF_INET6) {
            SendV6(*home, host, to, packet, now);
            return;
        }
        if (const Home* const same = Lan(Ip4(to))) { // an address inside a home
            if (same == home) {
                Deliver(to, host, packet, now, std::chrono::microseconds(500));
            }
            return;
        }
        if (home->unplugged) {
            return;
        }
        const Endpoint source = home->router == Router::Open
                                    ? At(home->public_ip, host.Port())
                                    : At(home->public_ip, Out(*home, host, to, now));
        if (Ip4(to) == Ip4(StunServer)) {
            Stun(host, source, to, packet, now);
            return;
        }
        if (IsOutside(to)) {
            if (!cut_.contains({home->public_ip, Ip4(to)})) {
                Deliver(to, source, packet, now, link.delay);
            }
            return;
        }
        Home* const other = Public(Ip4(to));
        if (!other || other->unplugged || (other == home && !hairpin) ||
            cut_.contains({home->public_ip, other->public_ip})) {
            return;
        }
        if (const auto inside = In(*other, to.Port(), source, now)) {
            Deliver(*inside, source, packet, now, link.delay);
        }
    }

    std::optional<Clock::time_point> Next() const {
        return flights_.empty() ? std::nullopt : std::optional{flights_.begin()->first.first};
    }
    std::optional<Flight> TakeDue(Clock::time_point now) {
        if (flights_.empty() || flights_.begin()->first.first > now) {
            return std::nullopt;
        }
        Flight flight = std::move(flights_.begin()->second);
        flights_.erase(flights_.begin());
        return flight;
    }

    u64 sent = 0;
    u64 bytes = 0;

private:
    struct Mapping {
        u16 port;
        Clock::time_point used;
    };
    struct Home {
        u32 lan = 0;
        u32 public_ip = 0;
        Router router = Router::Open;
        std::optional<std::array<u8, 8>> v6;
        bool unplugged = false;
        bool keeps_ports = true;
        u16 next_port = 50'000;
        std::map<std::pair<Endpoint, Endpoint>, Mapping> out; // (host, destination if symmetric)
        std::map<u16, Endpoint> in;
        std::map<std::pair<u16, Endpoint>, Clock::time_point> allowed; // port 0: any of the address
        std::map<std::pair<Endpoint, Endpoint>, Clock::time_point> allowed_v6;
    };

    Home* Lan(u32 ip) {
        const auto it = std::ranges::find(homes_, ip >> 8, &Home::lan);
        return it == homes_.end() ? nullptr : &*it;
    }
    const Home* Lan(u32 ip) const {
        return const_cast<SimulatedInternet*>(this)->Lan(ip);
    }
    Home* Public(u32 ip) {
        const auto it = std::ranges::find(homes_, ip, &Home::public_ip);
        return it == homes_.end() ? nullptr : &*it;
    }

    u16 Out(Home& home, const Endpoint& host, const Endpoint& to, Clock::time_point now) {
        const std::pair key{host, home.router == Router::Symmetric ? to : Endpoint{}};
        auto it = home.out.find(key);
        if (it != home.out.end() && now - it->second.used > mapping_lifetime) {
            home.in.erase(it->second.port);
            home.out.erase(it);
            it = home.out.end();
        }
        if (it == home.out.end()) {
            const bool keep = home.keeps_ports && home.router != Router::Symmetric &&
                              !home.in.contains(host.Port());
            const u16 port = keep ? host.Port() : home.next_port++;
            home.in[port] = host;
            it = home.out.emplace(key, Mapping{port, now}).first;
        }
        it->second.used = now;
        const u16 port = it->second.port;
        home.allowed[{port, to}] = now;
        home.allowed[{port, At(Ip4(to), 0)}] = now;
        return port;
    }
    std::optional<Endpoint> In(Home& home, u16 port, const Endpoint& source,
                               Clock::time_point now) {
        if (home.router == Router::Open) {
            return At((home.lan << 8) | 2, port);
        }
        const auto it = home.in.find(port);
        if (it == home.in.end()) {
            return std::nullopt;
        }
        const auto fresh = [&](const Endpoint& remote) {
            const auto a = home.allowed.find({port, remote});
            return a != home.allowed.end() && now - a->second <= mapping_lifetime;
        };
        const bool ok = home.router == Router::FullCone ||
                        (home.router == Router::Restricted && fresh(At(Ip4(source), 0))) ||
                        fresh(source);
        return ok ? std::optional{it->second} : std::nullopt;
    }
    // No translation, but a router that only lets in who was written to.
    void SendV6(Home& home, const Endpoint& host, const Endpoint& to, std::span<const u8> packet,
                Clock::time_point now) {
        const auto source = V6Of(host);
        if (!source || home.unplugged) {
            return;
        }
        home.allowed_v6[{*source, to}] = now;
        const auto* bytes = reinterpret_cast<const u8*>(
            &reinterpret_cast<const sockaddr_in6*>(&to.addr)->sin6_addr);
        for (Home& other : homes_) {
            if (!other.v6 || std::memcmp(other.v6->data(), bytes, 8) != 0 || other.unplugged ||
                cut_.contains({home.public_ip, other.public_ip})) {
                continue;
            }
            const auto a = other.allowed_v6.find({to, *source});
            if (&other != &home && other.router != Router::Open &&
                (a == other.allowed_v6.end() || now - a->second > mapping_lifetime)) {
                return;
            }
            Deliver(At((other.lan << 8) | bytes[15], to.Port()), *source, packet, now, link.delay);
            return;
        }
    }

    void Deliver(const Endpoint& host, const Endpoint& source, std::span<const u8> packet,
                 Clock::time_point now, std::chrono::microseconds delay) {
        std::uniform_real_distribution<> chance(0, 1);
        if (chance(random_) < link.loss) {
            return;
        }
        for (int copies = chance(random_) < link.twice ? 2 : 1; copies > 0; --copies) {
            const auto jitter = delay < link.delay || link.jitter.count() == 0
                                    ? std::chrono::microseconds(0)
                                    : std::chrono::microseconds(
                                          std::uniform_int_distribution<long long>(
                                              0, link.jitter.count())(random_));
            const auto due = now + delay + jitter;
            const u64 order = ++order_;
            flights_.emplace(std::pair{due, order},
                             Flight{due, order, host, source, {packet.begin(), packet.end()}});
        }
    }
    void Stun(const Endpoint& host, const Endpoint& mapped, const Endpoint& server,
              std::span<const u8> packet, Clock::time_point now) {
        if (packet.size() < 20 || packet[0] != 0 || packet[1] != 1 || mute.contains(Ip4(mapped))) {
            return;
        }
        std::vector<u8> r(32);
        r[0] = r[1] = 1;
        r[3] = 12;
        std::copy_n(packet.begin() + 4, 16, r.begin() + 4);
        r[21] = 0x20;
        r[23] = 8;
        r[25] = 1;
        const u16 port = htons(mapped.Port() ^ 0x2112);
        const u32 ip = htonl(Ip4(mapped) ^ 0x2112A442u);
        std::memcpy(r.data() + 26, &port, 2);
        std::memcpy(r.data() + 28, &ip, 4);
        Deliver(host, server, r, now, std::chrono::microseconds(20'000));
    }

    std::vector<Home> homes_;
    std::set<u32> outside_;
    std::set<std::pair<u32, u32>> cut_;
    std::map<std::pair<Clock::time_point, u64>, Flight> flights_;
    u64 order_ = 0;
    std::mt19937_64 random_{20261223};
};

} // namespace NetTest
