// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

// The ways between players (p2p_links.h) over a simulated internet, in a time that only passes when
// the test says so.

#include <algorithm>
#include <array>
#include <cstring>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <vector>

#include <gtest/gtest.h>

#include "core/net/p2p_links.h"
#include "core/net/p2p_order.h"
#include "core/net/p2p_wire.h"
#include "fake_room_relay.h"
#include "simulated_internet.h"

using namespace Core::Net::P2P;
using namespace std::chrono_literals;
using NetTest::At;
using NetTest::FakeRoomRelay;
using NetTest::Ip4;
using NetTest::Router;
using NetTest::SimulatedInternet;
using Core::Net::Host::Clock;

namespace {

long long Ms(Clock::duration d) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(d).count();
}

// The server: a key for each pair, and tickets for the relays.
SecretKey PairKey(PlayerId a, PlayerId b) {
    const std::array<u8, 2> message{static_cast<u8>(std::min(a, b)), static_cast<u8>(std::max(a, b))};
    const std::array<u8, 6> secret{'s', 'e', 'r', 'v', 'e', 'r'};
    return HmacSha256(secret, message);
}
SecretKey RelayKey(PlayerId relay) {
    const std::array<u8, 2> message{0, static_cast<u8>(relay)};
    const std::array<u8, 6> secret{'s', 'e', 'r', 'v', 'e', 'r'};
    return HmacSha256(secret, message);
}

struct Player {
    PlayerId id;
    std::string home; // public address
    Endpoint host;
    std::unique_ptr<Links> links;
    Endpoint mapped;
    std::vector<Endpoint> own; // addresses of its own that it tells the others in the same home
    std::optional<Clock::time_point> ask_stun;
    bool plays = false;

    struct Arrival {
        Clock::time_point at;
        PlayerId from;
        std::vector<u8> packet;
    };
    std::vector<Arrival> got;
    int routes = 0;
    std::map<PlayerId, u16> rooms; // the port of each room's socket
};

class World {
public:
    SimulatedInternet net;
    Clock::time_point now{std::chrono::hours(1)};
    std::vector<std::unique_ptr<Player>> players;
    std::vector<PlayerId> relays;
    std::vector<std::pair<PlayerId, PlayerId>> together; // the server tells them of each other
    Clock::duration server_delay = 60ms;
    std::function<void(std::span<const u8>, const Endpoint&)> wire; // sees every packet sent
    std::function<bool(const Player&, std::span<const u8>)> lost;   // of what a player sends
    // The hosted relay, once Host() is called, and the server that opens rooms there.
    std::optional<FakeRoomRelay> hosted;
    int rooms_opened = 0;
    int rooms_asked = 0;
    bool server_opens_rooms = true;
    std::function<void(std::span<const u8>)> to_stranger;
    Endpoint stranger;
    const Endpoint hosted_at = Endpoint::IPv4("198.51.100.20", 7778);

    void Host() {
        net.AddOutside("198.51.100.20");
        hosted.emplace();
        hosted->send = [this](const Endpoint& to, std::span<const u8> packet) {
            net.FromOutside(hosted_at, to, packet, now);
        };
    }

    Player& Add(PlayerId id, const char* lan_host, const char* home) {
        auto p = std::make_unique<Player>();
        p->id = id;
        p->home = home;
        p->host = Endpoint::IPv4(lan_host, 3658);
        p->ask_stun = now;
        players.push_back(std::move(p));
        Start(*players.back());
        return *players.back();
    }
    void Start(Player& p) {
        p.links = std::make_unique<Links>(LinksConfig{
            .send =
                [this, &p](std::span<const u8> packet, const Endpoint& to) {
                    if (wire) {
                        wire(packet, to);
                    }
                    if (!lost || !lost(p, packet)) {
                        net.Send(p.host, to, packet, now);
                    }
                },
            .deliver =
                [this, &p](std::span<const u8> packet, PlayerId from) {
                    p.got.push_back({now, from, {packet.begin(), packet.end()}});
                },
            .on_route = [&p](const std::string&) { ++p.routes; },
            .on_trouble = [this, &p] { p.ask_stun = now; },
            .unix_time = [] { return 1000u; },
            .open_room = [this, &p](PlayerId id, const Endpoint&) { p.rooms[id] = next_socket_++; },
            .send_room =
                [this, &p](PlayerId id, std::span<const u8> packet) {
                    Endpoint from = p.host;
                    reinterpret_cast<sockaddr_in*>(&from.addr)->sin_port = htons(p.rooms.at(id));
                    net.Send(from, hosted_at, packet, now);
                },
            .close_room = [&p](PlayerId id) { p.rooms.erase(id); }});
        p.links->SetSelf(p.id);
        if (std::ranges::find(relays, p.id) != relays.end()) {
            p.links->ServeRelay(RelayKey(p.id));
        }
    }
    Player& Of(PlayerId id) {
        return **std::ranges::find_if(players, [&](const auto& p) { return p->id == id; });
    }
    void Relay(PlayerId id) {
        relays.push_back(id);
        Of(id).links->ServeRelay(RelayKey(id));
    }
    // Both are in a room: the server tells each of the other, the titles look for each other.
    void Meet(PlayerId a, PlayerId b) {
        together.emplace_back(a, b);
        Introduce(a, b);
        Introduce(b, a);
        Of(a).links->Open(b, now);
        Of(b).links->Open(a, now);
    }
    void Introduce(PlayerId of, PlayerId to) {
        const Player& p = Of(of);
        Contact c{of, PairKey(of, to), {}};
        if (p.mapped.Port() != 0) {
            c.candidates.push_back(p.mapped);
        }
        if (const auto v6 = net.V6Of(p.host)) {
            c.candidates.push_back(*v6);
        }
        if (p.home == Of(to).home) {
            c.candidates.push_back(p.host);
        }
        Of(to).links->SetContact(c, now);
    }

    void Run(Clock::duration time) {
        const auto end = now + time;
        while (now < end) {
            auto next = end;
            for (auto& p : players) {
                if (p->ask_stun && *p->ask_stun <= now) {
                    std::vector<u8> ask(20);
                    ask[1] = 1;
                    net.Send(p->host, Endpoint::IPv4(SimulatedInternet::StunServer, 3478), ask, now);
                    p->ask_stun = now + 20s;
                }
                if (p->plays && now >= next_game_) {
                    for (const auto& [a, b] : together) {
                        if (a == p->id || b == p->id) {
                            Play(*p, a == p->id ? b : a);
                        }
                    }
                }
                due_[p->id] = p->links->Tick(now);
            }
            if (hosted) {
                hosted->Tick(now);
                next = std::min(next, now + 50ms);
                AskForRooms();
            }
            if (now >= next_game_) {
                next_game_ = now + 16ms;
            }
            if (now >= next_list_) {
                next_list_ = now + 15s;
                ListRelays();
            }
            for (auto& p : players) {
                next = std::min(next, due_[p->id]);
                if (p->ask_stun) {
                    next = std::min(next, *p->ask_stun);
                }
            }
            if (std::ranges::any_of(players, [](const auto& p) { return p->plays; })) {
                next = std::min(next, next_game_);
            }
            if (const auto flight = net.Next()) {
                next = std::min(next, *flight);
            }
            if (!news_.empty()) {
                next = std::min(next, news_.begin()->first);
            }
            now = std::max(now, next);
            while (!news_.empty() && news_.begin()->first <= now) {
                const auto what = std::move(news_.begin()->second);
                news_.erase(news_.begin());
                what();
            }
            while (const auto flight = net.TakeDue(now)) {
                if (net.IsOutside(flight->host)) {
                    hosted->Receive(flight->source, flight->packet, now);
                    continue;
                }
                if (to_stranger && flight->host == stranger) {
                    to_stranger(flight->packet);
                    continue;
                }
                for (auto& p : players) {
                    for (const auto& [id, port] : p->rooms) {
                        if (flight->host == At(Ip4(p->host), port)) {
                            p->links->ReceiveRoom(id, flight->packet, now);
                            due_[p->id] = now;
                            break;
                        }
                    }
                    if (p->host == flight->host) {
                        Arrive(*p, *flight);
                    }
                }
            }
        }
    }

    // The longest time `p` heard nothing of the other's title, from `since` on.
    Clock::duration Silence(const Player& p, PlayerId from, Clock::time_point since) const {
        Clock::duration longest{};
        auto last = since;
        for (const auto& g : p.got) {
            if (g.from == from && g.at >= since) {
                longest = std::max(longest, g.at - last);
                last = g.at;
            }
        }
        return std::max(longest, now - last);
    }
    std::optional<Clock::time_point> First(const Player& p, PlayerId from) const {
        for (const auto& g : p.got) {
            if (g.from == from) {
                return g.at;
            }
        }
        return std::nullopt;
    }

    void ListRelays() {
        for (auto& p : players) {
            std::vector<RelayOffer> list;
            for (const PlayerId id : relays) {
                Player& relay = Of(id);
                if (id != p->id && relay.mapped.Port() != 0) {
                    list.push_back({id, relay.mapped, 2000,
                                    MakeRelayTicket(RelayKey(id), p->id, 2000)});
                    if (p->mapped.Port() != 0) {
                        relay.links->Punch(p->mapped);
                    }
                }
            }
            p->links->SetRelays(list, now);
        }
    }

private:
    // As the server does (hostedrooms.js): one room for the two, whoever asks first; the other gets
    // the same for a while; another once it is lost. The two hear of it at different times.
    void AskForRooms() {
        for (auto& p : players) {
            for (const auto& wanted : p->links->TakeWantedRooms(now)) {
                ++rooms_asked;
                const std::pair<PlayerId, PlayerId> pair = std::minmax(p->id, wanted.id);
                ServerRoom& room = asked_[pair];
                if (!server_opens_rooms || room.opening) {
                    continue;
                }
                const bool known = !room.name.empty() && now - room.at < 20s;
                if (!known || room.name == wanted.last) {
                    room.opening = true;
                    news_.emplace(now + 200ms, [this, pair, &room] {
                        room = {.name = "room-" + std::to_string(++rooms_opened), .at = now};
                        hosted->AddRoom(room.name);
                        TellOfRoom(pair, room.name);
                    });
                } else {
                    news_.emplace(now + 30ms, [this, pair, name = room.name] {
                        TellOfRoom(pair, name);
                    });
                }
            }
        }
    }
    void TellOfRoom(std::pair<PlayerId, PlayerId> pair, const std::string& name) {
        const auto tell = [this, name](PlayerId me, PlayerId other, bool host) {
            Of(me).links->SetRoom(other,
                                  {hosted_at, name,
                                   host ? FakeRoomRelay::HostSecret(name)
                                        : FakeRoomRelay::ClientSecret(name),
                                   host},
                                  now);
            due_[me] = now;
        };
        tell(pair.first, pair.second, true);
        news_.emplace(now + 80ms, [=] { tell(pair.second, pair.first, false); });
    }
    void Play(Player& p, PlayerId to) {
        std::vector<u8> packet(200, 0x5a);
        const u32 number = ++numbers_[{p.id, to}];
        std::memcpy(packet.data(), &number, 4);
        p.links->Send(to, packet, true, now);
    }
    void Arrive(Player& p, const SimulatedInternet::Flight& flight) {
        if (p.links->Receive(flight.packet, flight.source, now)) {
            due_[p.id] = now;
            return;
        }
        // The STUN server's answer: the server is told, and tells the others.
        const u16 port = static_cast<u16>(((flight.packet[26] << 8) | flight.packet[27]) ^ 0x2112);
        const u32 ip = ((flight.packet[28] << 24) | (flight.packet[29] << 16) |
                        (flight.packet[30] << 8) | flight.packet[31]) ^
                       0x2112A442u;
        const Endpoint mapped = NetTest::At(ip, port);
        if (p.mapped == mapped) {
            return;
        }
        const bool first = p.mapped.Port() == 0;
        p.mapped = mapped;
        news_.emplace(now + server_delay, [this, id = p.id, first] {
            for (const auto& [a, b] : together) {
                if (a == id || b == id) {
                    Introduce(id, a == id ? b : a);
                }
            }
            if (first) {
                ListRelays();
            }
        });
    }

    struct ServerRoom {
        std::string name;
        Clock::time_point at{};
        bool opening = false;
    };
    std::map<std::pair<PlayerId, PlayerId>, ServerRoom> asked_;
    u16 next_socket_ = 6000;
    std::map<PlayerId, Clock::time_point> due_;
    std::multimap<Clock::time_point, std::function<void()>> news_;
    std::map<std::pair<PlayerId, PlayerId>, u32> numbers_;
    Clock::time_point next_game_{};
    Clock::time_point next_list_{};
};

constexpr const char* HomeA = "203.0.113.10";
constexpr const char* HomeB = "203.0.113.20";
constexpr const char* HomeR = "203.0.113.50";
constexpr const char* HomeS = "203.0.113.60";

// Players 1 and 2 behind their routers; 3 and 4 may serve a relay.
void TwoHomes(World& w, Router a, Router b, int relays = 1, const char* v6_a = nullptr,
              const char* v6_b = nullptr) {
    w.net.AddHome("10.0.1", HomeA, a, v6_a);
    w.net.AddHome("10.0.2", HomeB, b, v6_b);
    w.net.AddHome("10.0.5", HomeR, Router::Open);
    w.net.AddHome("10.0.6", HomeS, Router::Open);
    w.Add(1, "10.0.1.2", HomeA);
    w.Add(2, "10.0.2.2", HomeB);
    if (relays > 0) {
        w.Add(3, "10.0.5.2", HomeR);
        w.Relay(3);
    }
    if (relays > 1) {
        w.Add(4, "10.0.6.2", HomeS);
        w.Relay(4);
    }
    w.Run(2s); // signed in for a moment
}

void Both(World& w, bool play) {
    w.Of(1).plays = w.Of(2).plays = play;
}

bool ReachableDirectly(Router a, Router b) {
    const auto closed = [](Router x, Router y) {
        return x == Router::Symmetric && (y == Router::Symmetric || y == Router::PortRestricted);
    };
    return !closed(a, b) && !closed(b, a);
}

class EveryRouter : public ::testing::TestWithParam<std::tuple<Router, Router>> {};

} // namespace

TEST_P(EveryRouter, FindsTheBestWayAtOnce) {
    const auto [a, b] = GetParam();
    World w;
    TwoHomes(w, a, b);
    Both(w, true);
    const auto met = w.now;
    w.Meet(1, 2);
    w.Run(6s);
    for (const auto& [me, other] : {std::pair{1u, 2u}, std::pair{2u, 1u}}) {
        const auto first = w.First(w.Of(me), other);
        ASSERT_TRUE(first) << "player " << me << " never heard of the other";
        EXPECT_LT(Ms(*first - met), 700);
        const auto state = w.Of(me).links->GetState(other, w.now);
        ASSERT_TRUE(state && state->connected);
        EXPECT_EQ(state->relayed, !ReachableDirectly(a, b)) << state->route;
        // Once found, not a moment of silence.
        EXPECT_LT(Ms(w.Silence(w.Of(me), other, *first)), 60);
    }
}

INSTANTIATE_TEST_SUITE_P(
    Links, EveryRouter,
    ::testing::Combine(::testing::Values(Router::Open, Router::FullCone, Router::Restricted,
                                         Router::PortRestricted, Router::Symmetric),
                       ::testing::Values(Router::Open, Router::FullCone, Router::Restricted,
                                         Router::PortRestricted, Router::Symmetric)),
    [](const auto& info) {
        std::string name = std::string(Name(std::get<0>(info.param))) + "_" +
                           Name(std::get<1>(info.param));
        std::ranges::replace(name, '-', '_');
        return name;
    });

TEST(Links, SaysThatThereIsNoWay) {
    World w;
    TwoHomes(w, Router::Symmetric, Router::Symmetric, 0);
    w.Meet(1, 2);
    Both(w, true);
    w.Run(40s);
    EXPECT_TRUE(w.Of(1).got.empty());
    const auto state = w.Of(1).links->GetState(2, w.now);
    ASSERT_TRUE(state);
    EXPECT_FALSE(state->connected);
    ASSERT_TRUE(state->searching_since);
    EXPECT_GE(Ms(w.now - *state->searching_since), 30'000);
}

TEST(Links, TwoPlayersInTheSameHomeUseTheirOwnAddresses) {
    World w;
    w.net.AddHome("10.0.1", HomeA, Router::PortRestricted);
    w.Add(1, "10.0.1.2", HomeA);
    w.Add(2, "10.0.1.3", HomeA);
    w.Run(2s);
    w.Meet(1, 2);
    Both(w, true);
    const auto met = w.now;
    w.Run(3s);
    ASSERT_TRUE(w.First(w.Of(2), 1));
    EXPECT_LT(Ms(*w.First(w.Of(2), 1) - met), 200);
    EXPECT_NE(w.Of(1).links->GetState(2, w.now)->route.find("10.0.1.3"), std::string::npos);
}

TEST(Links, IPv6GetsPastRoutersThatIPv4CannotPass) {
    World w;
    TwoHomes(w, Router::Symmetric, Router::Symmetric, 0, "2001:db8:1:1::", "2001:db8:2:2::");
    w.Meet(1, 2);
    Both(w, true);
    const auto met = w.now;
    w.Run(3s);
    ASSERT_TRUE(w.First(w.Of(2), 1));
    EXPECT_LT(Ms(*w.First(w.Of(2), 1) - met), 500);
    EXPECT_NE(w.Of(1).links->GetState(2, w.now)->route.find("[2001:db8:2:2"), std::string::npos);
}

namespace {

// The longest silence on either side when `what` happens in the middle of a match.
Clock::duration SilenceAfter(World& w, const std::function<void()>& what) {
    w.Meet(1, 2);
    Both(w, true);
    w.Run(8s);
    const auto then = w.now;
    what();
    w.Run(12s);
    for (const auto& [me, other] : {std::pair{1u, 2u}, std::pair{2u, 1u}}) {
        EXPECT_TRUE(w.Of(me).links->GetState(other, w.now)->connected);
    }
    return std::max(w.Silence(w.Of(1), 2, then), w.Silence(w.Of(2), 1, then));
}

} // namespace

TEST(Links, ARelayTakesOverWhenTheDirectWayDies) {
    World w;
    TwoHomes(w, Router::PortRestricted, Router::PortRestricted);
    const auto silence = SilenceAfter(w, [&] { w.net.Cut(HomeA, HomeB, true); });
    EXPECT_LT(Ms(silence), 1000);
    EXPECT_TRUE(w.Of(1).links->GetState(2, w.now)->relayed);
    // And makes room when the direct way is back.
    w.net.Cut(HomeA, HomeB, false);
    w.Run(10s);
    EXPECT_FALSE(w.Of(1).links->GetState(2, w.now)->relayed);
    EXPECT_FALSE(w.Of(2).links->GetState(1, w.now)->relayed);
}

TEST(Links, ARouterThatChangesPortsIsFollowed) {
    World with_relay;
    TwoHomes(with_relay, Router::PortRestricted, Router::PortRestricted);
    EXPECT_LT(Ms(SilenceAfter(with_relay, [&] { with_relay.net.RestartRouter(HomeA); })), 1000);

    // Without a relay the new address has to go around by the server first.
    World without;
    TwoHomes(without, Router::PortRestricted, Router::PortRestricted, 0);
    EXPECT_LT(Ms(SilenceAfter(without, [&] { without.net.RestartRouter(HomeA); })), 1500);
}

TEST(Links, AnotherRelayTakesOverWhenTheOneInUseDies) {
    World w;
    TwoHomes(w, Router::Symmetric, Router::Symmetric, 2);
    const auto silence = SilenceAfter(w, [&] {
        const bool third = w.Of(1).links->GetState(2, w.now)->route.find("player 3") !=
                           std::string::npos;
        w.net.Unplug(third ? HomeR : HomeS, true);
    });
    EXPECT_LT(Ms(silence), 1000);
}

TEST(Links, APlayerWhoseLineComesBackIsFoundAgain) {
    World w;
    TwoHomes(w, Router::PortRestricted, Router::PortRestricted);
    w.Meet(1, 2);
    Both(w, true);
    w.Run(5s);
    w.net.Unplug(HomeB, true);
    w.Run(20s);
    EXPECT_FALSE(w.Of(1).links->GetState(2, w.now)->connected);
    w.net.Unplug(HomeB, false);
    const auto back = w.now;
    w.Run(5s);
    EXPECT_LT(Ms(w.Silence(w.Of(1), 2, back)), 2500);
}

TEST(Links, ABadLineChangesNothingButWhatIsLost) {
    World w;
    TwoHomes(w, Router::PortRestricted, Router::PortRestricted);
    w.net.link = {.delay = 60ms, .jitter = 40ms, .loss = 0.10, .twice = 0.10};
    w.Meet(1, 2);
    Both(w, true);
    w.Run(60s);
    for (const auto& [me, other] : {std::pair{1u, 2u}, std::pair{2u, 1u}}) {
        const Player& p = w.Of(me);
        std::vector<u32> numbers;
        for (const auto& g : p.got) {
            u32 number;
            std::memcpy(&number, g.packet.data(), 4);
            numbers.push_back(number);
        }
        const size_t got = numbers.size();
        std::ranges::sort(numbers);
        EXPECT_EQ(std::ranges::adjacent_find(numbers), numbers.end()) << "one arrived twice";
        EXPECT_GT(got, static_cast<size_t>(60'000 / 16 * 0.85));
        EXPECT_LT(p.routes, 6) << "it goes back and forth between ways";
    }
}

// Bursts of large packets, as the lobby's list is sent: numbered in `packet[0..4]`.
void Burst(World& w, Player& from, PlayerId to, int packets, u32& number) {
    for (int i = 0; i < packets; ++i) {
        std::vector<u8> packet(1000, 0x11);
        std::memcpy(packet.data(), &number, 4);
        ++number;
        from.links->Send(to, packet, true, w.now);
    }
}
std::vector<u32> Numbers(const Player& p) {
    std::vector<u32> numbers;
    for (const auto& g : p.got) {
        numbers.push_back(Get32(g.packet.data()));
    }
    return numbers;
}

TEST(Links, PacketsThatOvertakeEachOtherArriveInTheOrderTheyLeft) {
    World w;
    w.net.link.jitter = 8ms;
    w.net.AddHome("192.168.1", "203.0.113.1", Router::PortRestricted);
    w.net.AddHome("192.168.2", "203.0.113.2", Router::PortRestricted);
    Player& a = w.Add(1, "192.168.1.2", "203.0.113.1");
    Player& b = w.Add(2, "192.168.2.2", "203.0.113.2");
    w.Run(1s);
    w.Meet(1, 2);
    w.Run(3s);
    u32 number = 0;
    Burst(w, a, 2, 1, number); // there is no order before the first one
    w.Run(100ms);
    for (int i = 0; i < 40; ++i) {
        Burst(w, a, 2, 6, number);
        w.Run(20ms);
    }
    w.Run(1s);
    const auto got = Numbers(b);
    ASSERT_EQ(got.size(), number);
    EXPECT_TRUE(std::ranges::is_sorted(got));
    const auto line = b.links->TakeLine(1);
    EXPECT_GT(line.put_right, 20u);
    EXPECT_EQ(line.late, 0u);
    EXPECT_EQ(line.missing, 0u);
}

TEST(Links, TheOrderStartsAnewWithAPlayerWhoStartedAgain) {
    World w;
    w.net.link.jitter = 8ms;
    w.net.AddHome("192.168.1", "203.0.113.1", Router::Open);
    w.net.AddHome("192.168.2", "203.0.113.2", Router::Open);
    w.Add(1, "192.168.1.2", "203.0.113.1");
    Player& b = w.Add(2, "192.168.2.2", "203.0.113.2");
    w.Run(1s);
    w.Meet(1, 2);
    w.Run(3s);
    u32 number = 0;
    Burst(w, w.Of(1), 2, 100, number); // fewer than a count that starts again would be known by
    w.Run(1s);
    w.Start(w.Of(1));
    w.together.clear();
    w.Meet(1, 2);
    w.Run(3s);
    b.got.clear();
    Burst(w, w.Of(1), 2, 1, number);
    w.Run(100ms);
    for (int i = 0; i < 8; ++i) {
        Burst(w, w.Of(1), 2, 6, number);
        w.Run(20ms);
    }
    w.Run(1s);
    const auto got = Numbers(b);
    EXPECT_EQ(got.size(), 49u);
    EXPECT_TRUE(std::ranges::is_sorted(got));
}

TEST(Links, ALostPacketHoldsTheOthersUpForAMomentOnly) {
    World w;
    w.net.link.jitter = 0ms;
    w.net.AddHome("192.168.1", "203.0.113.1", Router::PortRestricted);
    w.net.AddHome("192.168.2", "203.0.113.2", Router::PortRestricted);
    Player& a = w.Add(1, "192.168.1.2", "203.0.113.1");
    Player& b = w.Add(2, "192.168.2.2", "203.0.113.2");
    w.Run(1s);
    w.Meet(1, 2);
    w.Run(3s);
    std::map<u32, Clock::time_point> sent;
    u32 number = 0;
    sent[number] = w.now;
    Burst(w, a, 2, 1, number);
    w.Run(100ms);
    w.net.link.loss = 0.1;
    for (int i = 0; i < 500; ++i) {
        sent[number] = w.now;
        Burst(w, a, 2, 1, number);
        w.Run(4ms);
    }
    w.net.link.loss = 0;
    sent[number] = w.now;
    Burst(w, a, 2, 1, number);
    w.Run(1s);
    const auto got = Numbers(b);
    EXPECT_TRUE(std::ranges::is_sorted(got));
    ASSERT_GT(got.size(), 400u);
    for (const auto& g : b.got) {
        EXPECT_LE(Ms(g.at - sent[Get32(g.packet.data())]), Ms(w.net.link.delay + InOrder::Patience) + 1);
    }
    EXPECT_EQ(b.links->TakeLine(1).missing, number - got.size());
}

TEST(Links, SixMinutesOfNothingAndTheWayIsStillThere) {
    World w;
    TwoHomes(w, Router::PortRestricted, Router::PortRestricted);
    w.Meet(1, 2);
    w.Run(360s);
    w.Of(1).plays = true; // alone: nothing of the other's opens its router
    const auto then = w.now;
    w.Run(2s);
    EXPECT_LT(Ms(w.Silence(w.Of(2), 1, then)), 80);
}

TEST(Links, PlayersWhoPartedStopWritingToEachOther) {
    World w;
    TwoHomes(w, Router::Open, Router::Open, 0);
    w.Meet(1, 2);
    w.Run(5s);
    w.Of(1).links->Close(2, w.now);
    w.Of(2).links->Close(1, w.now);
    w.together.clear();
    w.Run(15s);
    const u64 before = w.net.sent;
    w.Run(60s);
    EXPECT_LE(w.net.sent - before, 8u); // STUN only
    // And find each other again at the next meeting.
    w.Meet(1, 2);
    Both(w, true);
    const auto met = w.now;
    w.Run(2s);
    ASSERT_FALSE(w.Of(1).got.empty());
    EXPECT_LT(Ms(w.Of(1).got.front().at - met), 500);
}

TEST(Links, AnEmulatorStartedAgainIsTheSamePlayer) {
    World w;
    TwoHomes(w, Router::PortRestricted, Router::PortRestricted);
    w.Meet(1, 2);
    Both(w, true);
    w.Run(5s);
    w.Start(w.Of(2));
    w.together.clear();
    w.Meet(1, 2);
    w.ListRelays();
    const auto then = w.now;
    w.Run(4s);
    EXPECT_LT(Ms(w.Silence(w.Of(1), 2, then)), 1000);
    EXPECT_LT(Ms(w.Silence(w.Of(2), 1, then)), 1000);
}

TEST(Links, NobodyElseCanReadChangeOrRepeatATitlesPackets) {
    World w;
    TwoHomes(w, Router::Symmetric, Router::Symmetric);
    std::vector<std::vector<u8>> seen; // what the relay and everybody on the way see
    const std::vector<u8> plain(24, 0x5a);
    w.wire = [&](std::span<const u8> packet, const Endpoint&) {
        seen.emplace_back(packet.begin(), packet.end());
        EXPECT_TRUE(std::ranges::search(packet, plain).empty());
    };
    w.Meet(1, 2);
    Both(w, true);
    w.Run(5s);
    Both(w, false);
    w.Run(1s);
    const size_t got = w.Of(2).got.size();
    ASSERT_GT(got, 200u);
    const Endpoint relay = w.Of(3).mapped;
    const auto again = seen;
    for (const auto& packet : again) { // all of it once more, from where it came
        if (packet[0] == static_cast<u8>(PacketKind::Forward)) {
            std::vector<u8> forwarded = packet;
            forwarded[0] = static_cast<u8>(PacketKind::Forwarded);
            w.Of(2).links->Receive(forwarded, relay, w.now);
            forwarded.back() ^= 1;
            w.Of(2).links->Receive(forwarded, relay, w.now);
        }
        w.Of(2).links->Receive(packet, relay, w.now);
    }
    EXPECT_EQ(w.Of(2).got.size(), got);
    Both(w, true);
    const auto then = w.now;
    w.Run(2s);
    EXPECT_LT(Ms(w.Silence(w.Of(2), 1, then)), 80) << "the attempt broke the link";
}

TEST(Links, ARecordingOfAnOldSessionIsNotTakenForThePlayer) {
    World w;
    TwoHomes(w, Router::Open, Router::Open, 0);
    std::vector<std::vector<u8>> old;
    w.wire = [&](std::span<const u8> packet, const Endpoint& to) {
        if (to == w.Of(2).mapped) {
            old.emplace_back(packet.begin(), packet.end());
        }
    };
    w.Meet(1, 2);
    Both(w, true);
    w.Run(3s);
    Both(w, false);
    w.wire = nullptr;
    w.Start(w.Of(2)); // knows nothing of the sessions before
    w.Introduce(1, 2);
    w.Of(2).links->Open(1, w.now);
    w.Of(2).got.clear();
    for (const auto& packet : old) {
        w.Of(2).links->Receive(packet, Endpoint::IPv4("192.0.2.66", 1), w.now);
    }
    EXPECT_TRUE(w.Of(2).got.empty());
}

TEST(Links, NorIsOneFromBeforeThePlayerStartedAgain) {
    World w;
    TwoHomes(w, Router::Open, Router::Open, 0);
    std::vector<std::vector<u8>> old;
    w.wire = [&](std::span<const u8> packet, const Endpoint& to) {
        if (to == w.Of(2).mapped) {
            old.emplace_back(packet.begin(), packet.end());
        }
    };
    w.Meet(1, 2);
    Both(w, true);
    w.Run(3s);
    w.wire = nullptr;
    // Player 1 starts again; 2 has been there all along and knows both of 1's sessions.
    w.Start(w.Of(1));
    w.together.clear();
    w.Meet(1, 2);
    w.Run(3s);
    Both(w, false);
    w.Run(1s);
    const size_t got = w.Of(2).got.size();
    const Endpoint elsewhere = Endpoint::IPv4("192.0.2.66", 1);
    for (const auto& packet : old) {
        w.Of(2).links->Receive(packet, elsewhere, w.now);
    }
    EXPECT_EQ(w.Of(2).got.size(), got);
    w.Of(1).plays = true;
    const auto then = w.now;
    w.Run(2s);
    EXPECT_LT(Ms(w.Silence(w.Of(2), 1, then)), 80) << "the recording broke the link";
}

TEST(Links, ARelayThatOnlyCarriesTheAskingIsLeft) {
    World w;
    TwoHomes(w, Router::Symmetric, Router::Symmetric, 2);
    PlayerId ill = 0;
    w.lost = [&](const Player& p, std::span<const u8> packet) {
        return p.id == ill && packet[0] == static_cast<u8>(PacketKind::Forwarded) &&
               packet[5] == static_cast<u8>(PacketKind::Data);
    };
    w.Meet(1, 2);
    Both(w, true);
    w.Run(6s);
    ill = w.Of(1).links->GetState(2, w.now)->route.find("player 3") != std::string::npos ? 3 : 4;
    const auto then = w.now;
    w.Run(10s);
    EXPECT_LT(Ms(w.Silence(w.Of(2), 1, then)), 2000);
    EXPECT_LT(Ms(w.Silence(w.Of(1), 2, then)), 2000);
}

TEST(Links, ARelayCannotPassForADirectWay) {
    World w;
    TwoHomes(w, Router::Symmetric, Router::Symmetric);
    w.Meet(1, 2);
    Both(w, true);
    w.Run(5s);
    // The answers it carries it also sends itself, from another port, as if they came straight.
    const Endpoint other_port = Endpoint::IPv4(HomeR, 9999);
    w.wire = [&](std::span<const u8> packet, const Endpoint&) {
        if (packet[0] == static_cast<u8>(PacketKind::Forwarded) &&
            packet[5] == static_cast<u8>(PacketKind::Answer)) {
            for (const PlayerId id : {1u, 2u}) { // the one it is not for cannot open it
                w.Of(id).links->Receive(packet.subspan(5), other_port, w.now);
            }
        }
    };
    // It can only spoil its own service by that: nothing is ever sent to the other port but probes.
    std::vector<std::vector<u8>> astray;
    w.lost = [&](const Player& p, std::span<const u8> packet) {
        if (p.id < 3 && packet[0] == static_cast<u8>(PacketKind::Data)) {
            astray.emplace_back(packet.begin(), packet.end());
        }
        return false;
    };
    w.Run(8s);
    EXPECT_TRUE(astray.empty());
    for (const auto& [me, them] : {std::pair{1u, 2u}, std::pair{2u, 1u}}) {
        EXPECT_TRUE(w.Of(me).links->GetState(them, w.now)->relayed);
    }
}

TEST(Links, ARoundTripOfASecondIsStillAWay) {
    World w;
    TwoHomes(w, Router::Open, Router::PortRestricted);
    w.net.link = {.delay = 500ms, .jitter = 50ms};
    w.Meet(1, 2);
    Both(w, true);
    const auto met = w.now;
    w.Run(12s);
    ASSERT_TRUE(w.First(w.Of(1), 2));
    EXPECT_LT(Ms(*w.First(w.Of(1), 2) - met), 4000);
    EXPECT_LT(Ms(w.Silence(w.Of(1), 2, w.now - 5s)), 200);
    EXPECT_LT(w.Of(1).routes, 4);
}

// The same numbers are in the server's contacts.test.js.
TEST(Links, TheServersTicketsAreTheOnesARelayExpects) {
    std::array<u8, 32> secret;
    for (u8 i = 0; i < 32; ++i) {
        secret[i] = i;
    }
    const std::array<u8, 9> message{'r', 'e', 'l', 'a', 'y', 3, 0, 0, 0};
    const SecretKey key = HmacSha256(secret, message);
    const auto hex = [](std::span<const u8> bytes) {
        std::string text;
        for (const u8 b : bytes) {
            constexpr const char* digits = "0123456789abcdef";
            text += digits[b >> 4];
            text += digits[b & 15];
        }
        return text;
    };
    EXPECT_EQ(hex(key), "2b9cb50b917a6bca7075164528e598c43a277fb5e2e1e497f433bdf84e2bd931");
    EXPECT_EQ(hex(MakeRelayTicket(key, 70000, 1800000000)), "352553901b7e442ffa308e7b629ee0a1");
}

// ---- the room on the hosted relay ----------------------------------------------------------------

TEST(HostedRoom, IsForWhoNothingElseBringsTogether) {
    World w;
    TwoHomes(w, Router::Symmetric, Router::Symmetric, 0);
    w.Host();
    Both(w, true);
    const auto met = w.now;
    w.Meet(1, 2);
    w.Run(8s);
    for (const auto& [me, other] : {std::pair{1u, 2u}, std::pair{2u, 1u}}) {
        const auto first = w.First(w.Of(me), other);
        ASSERT_TRUE(first) << "player " << me;
        EXPECT_GT(Ms(*first - met), 2500) << "asked for before the others had a chance";
        EXPECT_LT(Ms(*first - met), 4000);
        EXPECT_LT(Ms(w.Silence(w.Of(me), other, *first)), 60);
        const auto state = w.Of(me).links->GetState(other, w.now);
        EXPECT_TRUE(state->connected && state->relayed && state->hosted) << state->route;
    }
    EXPECT_EQ(w.rooms_opened, 1);
    // Whoever is done leaves, and the relay need not wait for them.
    w.together.clear();
    Both(w, false);
    w.Of(1).links->Close(2, w.now);
    w.Of(2).links->Close(1, w.now);
    w.Run(12s);
    EXPECT_EQ(w.hosted->Connections(), 0u);
    EXPECT_TRUE(w.Of(1).rooms.empty() && w.Of(2).rooms.empty());
    w.Run(30s);
    EXPECT_EQ(w.rooms_opened, 1);
}

TEST(HostedRoom, IsNotAskedForWhileAnythingElseDoes) {
    for (const int relays : {0, 1}) {
        World w;
        const Router closed = relays == 0 ? Router::PortRestricted : Router::Symmetric;
        TwoHomes(w, closed, closed, relays);
        w.Host();
        Both(w, true);
        w.Meet(1, 2);
        w.Run(20s);
        // Nor for a pause of the line that is soon over.
        for (const auto pause : {500ms, 1200ms, 1800ms}) {
            w.net.Unplug(HomeA, true);
            w.Run(pause);
            w.net.Unplug(HomeA, false);
            w.Run(10s);
        }
        EXPECT_EQ(w.rooms_opened, 0);
        EXPECT_TRUE(w.Of(1).links->GetState(2, w.now)->connected);
    }
}

TEST(HostedRoom, IsLeftOnceThereIsAPlayersRelay) {
    World w;
    TwoHomes(w, Router::Symmetric, Router::Symmetric, 0);
    w.Host();
    Both(w, true);
    w.Meet(1, 2);
    w.Run(10s);
    ASSERT_TRUE(w.Of(1).links->GetState(2, w.now)->hosted);
    w.Add(3, "10.0.5.2", HomeR);
    w.Relay(3);
    const auto then = w.now;
    w.Run(40s);
    for (const auto& [me, other] : {std::pair{1u, 2u}, std::pair{2u, 1u}}) {
        const auto state = w.Of(me).links->GetState(other, w.now);
        EXPECT_TRUE(state->relayed && !state->hosted) << state->route;
        EXPECT_LT(Ms(w.Silence(w.Of(me), other, then)), 100);
    }
    EXPECT_EQ(w.hosted->Connections(), 0u);
    // The relay goes: the room is asked for again, and at once.
    w.net.Unplug(HomeR, true);
    const auto gone = w.now;
    w.Run(15s);
    EXPECT_TRUE(w.Of(1).links->GetState(2, w.now)->hosted);
    EXPECT_LT(Ms(w.Silence(w.Of(1), 2, gone)), 4000);
    EXPECT_LT(Ms(w.Silence(w.Of(2), 1, gone)), 4000);
    EXPECT_EQ(w.rooms_opened, 2);
}

TEST(HostedRoom, CarriesTheLargestPacketsAndLosesNothingOfThem) {
    World w;
    TwoHomes(w, Router::Symmetric, Router::Symmetric, 0);
    w.Host();
    w.hosted->merges = true;
    w.Meet(1, 2);
    w.Run(6s);
    ASSERT_TRUE(w.Of(1).links->GetState(2, w.now)->hosted);
    for (const PlayerId me : {1u, 2u}) {
        for (size_t size = 1; size <= 1500; size += size < 940 ? 91 : 1) {
            std::vector<u8> packet(size);
            for (size_t i = 0; i < size; ++i) {
                packet[i] = static_cast<u8>(i * 7 + size);
            }
            w.Of(me).links->Send(3 - me, packet, true, w.now);
            w.Run(200ms);
            const auto& got = w.Of(3 - me).got;
            ASSERT_FALSE(got.empty()) << size;
            ASSERT_EQ(got.back().packet, packet) << size << " bytes from player " << me;
        }
    }
    EXPECT_EQ(w.hosted->refused_size, 0);
    EXPECT_LE(w.hosted->largest, 1023u);
}

// As when the title sends again all that a pause of the line lost.
TEST(HostedRoom, CarriesManyLargePacketsAtOnceThoughTheyOvertakeEachOther) {
    World w;
    TwoHomes(w, Router::Symmetric, Router::Symmetric, 0);
    w.net.link = {.delay = 28ms, .jitter = 15ms};
    w.Host();
    w.Meet(1, 2);
    w.Run(6s);
    for (const PlayerId me : {1u, 2u}) {
        Player& to = w.Of(3 - me);
        to.got.clear();
        for (u8 n = 0; n < 12; ++n) {
            w.Of(me).links->Send(3 - me, std::vector<u8>(1040, n), true, w.now);
        }
        w.Run(300ms);
        std::set<u8> arrived;
        for (const auto& g : to.got) {
            ASSERT_EQ(g.packet.size(), 1040u);
            EXPECT_TRUE(std::ranges::all_of(g.packet, [&](u8 b) { return b == g.packet[0]; }));
            arrived.insert(g.packet[0]);
        }
        EXPECT_EQ(arrived.size(), 12u) << "from player " << me;
    }
}

TEST(HostedRoom, HoldsOverABadLine) {
    World w;
    TwoHomes(w, Router::Symmetric, Router::Symmetric, 0);
    w.net.link = {.delay = 90ms, .jitter = 30ms, .loss = 0.1, .twice = 0.05};
    w.Host();
    Both(w, true);
    const auto met = w.now;
    w.Meet(1, 2);
    w.Run(120s);
    for (const auto& [me, other] : {std::pair{1u, 2u}, std::pair{2u, 1u}}) {
        const auto first = w.First(w.Of(me), other);
        ASSERT_TRUE(first);
        EXPECT_LT(Ms(*first - met), 7000);
        EXPECT_LT(Ms(w.Silence(w.Of(me), other, *first)), 400);
    }
    EXPECT_EQ(w.rooms_opened, 1);
}

TEST(HostedRoom, IsReplacedWhenTheRelayDies) {
    for (const bool forgets : {true, false}) { // it starts again, or falls silent
        World w;
        TwoHomes(w, Router::Symmetric, Router::Symmetric, 0);
        w.Host();
        Both(w, true);
        w.Meet(1, 2);
        w.Run(8s);
        ASSERT_TRUE(w.Of(1).links->GetState(2, w.now)->hosted);
        const auto then = w.now;
        w.hosted->Restart();
        if (!forgets) {
            w.hosted->deaf = true;
            w.Run(3s);
            w.hosted->deaf = false;
            w.hosted->mute_until = w.now + 1s; // those who ask it in time would hear that it forgot them
            w.Run(1s);
        }
        w.Run(20s);
        EXPECT_TRUE(w.Of(1).links->GetState(2, w.now)->hosted);
        EXPECT_LT(Ms(w.Silence(w.Of(1), 2, then)), forgets ? 2500 : 6000);
        EXPECT_LT(Ms(w.Silence(w.Of(2), 1, w.now - 3s)), 60);
    }
}

TEST(HostedRoom, OfARelayThatDoesNotAnswerIsGivenUpWithoutHarm) {
    World w;
    TwoHomes(w, Router::Symmetric, Router::Symmetric, 0);
    w.Host();
    w.hosted->deaf = true;
    Both(w, true);
    w.Meet(1, 2);
    w.Run(120s);
    EXPECT_FALSE(w.Of(1).links->GetState(2, w.now)->connected);
    EXPECT_LT(w.rooms_opened, 20);
    const int asked = w.rooms_asked;
    w.Run(1800s);
    EXPECT_LT(w.rooms_asked - asked, 20) << "it does not go on asking as if nothing were wrong";
    w.hosted->deaf = false;
    w.Run(310s);
    EXPECT_TRUE(w.Of(1).links->GetState(2, w.now)->hosted);
}

TEST(HostedRoom, WithNobodyElseInItIsNotWaitedInForever) {
    World w;
    TwoHomes(w, Router::Symmetric, Router::Symmetric, 0);
    w.Host();
    Both(w, true);
    // Only one of the two hears of the first room.
    w.server_opens_rooms = false;
    w.hosted->AddRoom("half");
    w.Meet(1, 2);
    w.Run(1s);
    w.Of(1).links->SetRoom(
        2, {w.hosted_at, "half", FakeRoomRelay::HostSecret("half"), true}, w.now);
    w.Run(5s);
    EXPECT_EQ(w.hosted->Connections(), 1u);
    w.Run(10s);
    EXPECT_EQ(w.hosted->Connections(), 0u);
    EXPECT_TRUE(w.Of(1).rooms.empty());
    w.server_opens_rooms = true;
    w.Run(35s);
    EXPECT_TRUE(w.Of(1).links->GetState(2, w.now)->hosted);
    EXPECT_TRUE(w.Of(2).links->GetState(1, w.now)->hosted);
    EXPECT_LT(Ms(w.Silence(w.Of(1), 2, w.now - 5s)), 60);
}

// Whoever learns the room's name can come into it: the relay lets them.
TEST(HostedRoom, AStrangerInItChangesNothing) {
    World w;
    TwoHomes(w, Router::Symmetric, Router::Symmetric, 0);
    w.net.AddHome("10.0.9", "203.0.113.99", Router::Open);
    w.Host();
    Both(w, true);
    w.Meet(1, 2);
    w.Run(2500ms);
    // Before the player who is waited for, and louder.
    const Endpoint stranger = Endpoint::IPv4("10.0.9.2", 4444);
    const Endpoint seen_as = Endpoint::IPv4("203.0.113.99", 4444);
    std::unique_ptr<Core::Net::LiteNetClient> client;
    const auto then = w.now;
    for (int i = 0; i < 1500; ++i) {
        w.Run(10ms);
        if (w.rooms_opened == 1 && !client) {
            client = std::make_unique<Core::Net::LiteNetClient>(
                w.hosted_at, "PurrNet", 77,
                Core::Net::LiteNetClient::Callbacks{
                    .send = [&](std::span<const u8> p) { w.net.Send(stranger, w.hosted_at, p, w.now); },
                    .connected =
                        [&] {
                            const std::string who = "{\"roomName\":\"room-1\",\"clientSecret\":\"" +
                                                    FakeRoomRelay::ClientSecret("room-1") + "\"}";
                            client->SendReliable(
                                {reinterpret_cast<const u8*>(who.data()), who.size()}, w.now);
                        },
                    .received = [](std::span<const u8>, bool) {}});
        }
        if (client) {
            for (const u8 kind : {0xC0, 0xC1, 0xC2}) { // whole, and halves with the numbers in use
                for (u8 number = 0; number < 3; ++number) {
                    client->SendUnreliable(std::vector<u8>{4, kind, number, 0, 0xA1, 1, 2, 3, 4, 5});
                }
            }
            client->Tick(w.now);
        }
        w.to_stranger = [&](std::span<const u8> p) { client->Receive(p, w.now); };
        w.stranger = stranger;
    }
    EXPECT_NE(w.hosted->ConnectionOf(seen_as), 0u) << "they are in the room";
    for (const auto& [me, other] : {std::pair{1u, 2u}, std::pair{2u, 1u}}) {
        const auto first = w.First(w.Of(me), other);
        ASSERT_TRUE(first);
        EXPECT_LT(Ms(*first - then), 2500);
        EXPECT_LT(Ms(w.Silence(w.Of(me), other, *first)), 60);
        EXPECT_TRUE(w.Of(me).links->GetState(other, w.now)->hosted);
        std::vector<u8> large(1400, 7);
        w.Of(me).links->Send(other, large, true, w.now);
        w.Run(300ms);
        EXPECT_TRUE(std::ranges::any_of(w.Of(other).got,
                                        [&](const auto& g) { return g.packet == large; }));
    }
    EXPECT_EQ(w.rooms_opened, 1);
}

// A router that loses the larger packets of one side only: the other sees nothing wrong.
TEST(HostedRoom, IsNotLeftByOneWhileTheOtherNeedsIt) {
    World w;
    TwoHomes(w, Router::Open, Router::Open, 0);
    w.Host();
    Both(w, true);
    w.Meet(1, 2);
    w.Run(5s);
    w.lost = [&](const Player& p, std::span<const u8> packet) {
        return p.id == 1 && packet[0] == static_cast<u8>(PacketKind::Data);
    };
    const auto then = w.now;
    w.Run(28s); // after 30 s it is tried again
    EXPECT_EQ(w.rooms_opened, 1);
    EXPECT_LT(Ms(w.Silence(w.Of(2), 1, then + 5s)), 60);
    EXPECT_LT(Ms(w.Silence(w.Of(1), 2, then)), 100);
}

// Whoever is on the relay can put anything into the room.
TEST(HostedRoom, TellsNobodyAnythingAndBelievesNothing) {
    World w;
    TwoHomes(w, Router::Symmetric, Router::Symmetric, 0);
    w.Host();
    std::vector<std::vector<u8>> seen;
    const auto carry = w.hosted->send;
    w.hosted->send = [&](const Endpoint& to, std::span<const u8> packet) {
        std::vector<u8> copy(packet.begin(), packet.end());
        carry(to, copy);
        if (copy.size() > 40) {
            seen.push_back(copy);
            carry(to, copy); // once more
            copy[copy.size() / 2] ^= 1;
            carry(to, copy); // and changed
        }
    };
    Both(w, true);
    w.Meet(1, 2);
    w.Run(10s);
    ASSERT_TRUE(w.Of(1).links->GetState(2, w.now)->hosted);
    std::set<u32> numbers;
    for (const auto& g : w.Of(1).got) {
        u32 number;
        std::memcpy(&number, g.packet.data(), 4);
        EXPECT_TRUE(numbers.insert(number).second) << "delivered twice";
        EXPECT_TRUE(std::all_of(g.packet.begin() + 4, g.packet.end(), [](u8 b) { return b == 0x5a; }));
    }
    const std::vector<u8> title(16, 0x5a);
    for (const auto& packet : seen) {
        EXPECT_TRUE(std::ranges::search(packet, title).empty()) << "the relay reads the title's packets";
    }
}

TEST(HostedRoom, IsOnlyOneThatCanBeNamedInItsMessage) {
    const Endpoint relay = Endpoint::IPv4("198.51.100.20", 7778);
    EXPECT_TRUE(Usable(RoomOffer{relay, "project.fzh-1", "abc", true}));
    EXPECT_FALSE(Usable(RoomOffer{relay, "a\",\"clientSecret\":\"x", "abc", true}));
    EXPECT_FALSE(Usable(RoomOffer{relay, "a", "b\\", true}));
    EXPECT_FALSE(Usable(RoomOffer{relay, "", "b", true}));
    EXPECT_FALSE(Usable(RoomOffer{Endpoint::IPv4("198.51.100.20", 0), "a", "b", true}));
}

TEST(Links, ARelayServesOnlyWhoShowsATicketAndOnlySoMany) {
    World w;
    w.net.AddHome("10.0.5", HomeR, Router::Open);
    w.Add(3, "10.0.5.2", HomeR);
    w.Relay(3);
    for (int i = 0; i < 12; ++i) {
        const std::string lan = "10.1." + std::to_string(i);
        const std::string home = "198.18.0." + std::to_string(i + 1);
        w.net.AddHome(lan.c_str(), home.c_str(), Router::Symmetric);
        w.Add(100 + i, (lan + ".2").c_str(), home.c_str());
    }
    w.Run(2s);
    // One with a forged ticket.
    Player& thief = w.Of(100);
    thief.links->SetRelays({}, w.now);
    thief.links->Tick(w.now);
    thief.links->SetRelays({{3, w.Of(3).mapped, 2000, RelayTicket{}}}, w.now);
    w.Run(3s);
    EXPECT_TRUE(thief.links->ReachableRelays(w.now).empty());
    EXPECT_FALSE(w.Of(101).links->ReachableRelays(w.now).empty());
    w.ListRelays();
    // Six pairs that nothing else connects: four are carried.
    for (PlayerId i = 100; i < 112; i += 2) {
        w.Meet(i, i + 1);
        w.Of(i).plays = w.Of(i + 1).plays = true;
    }
    w.Run(40s);
    int carried = 0;
    for (PlayerId i = 100; i < 112; i += 2) {
        const auto& got = w.Of(i).got;
        carried += !got.empty() && w.now - got.back().at < 1s ? 1 : 0;
    }
    EXPECT_EQ(carried, static_cast<int>(RelayService::MaxPairs));
}

TEST(Links, EightPlayersOfEveryKindAllMeet) {
    World w;
    w.net.AddHome("10.0.5", HomeR, Router::Open);
    w.Add(3, "10.0.5.2", HomeR);
    w.Relay(3);
    const Router kinds[] = {Router::PortRestricted, Router::Symmetric, Router::Open,
                            Router::Restricted,     Router::PortRestricted, Router::FullCone,
                            Router::PortRestricted};
    std::vector<PlayerId> ids{3};
    for (size_t i = 0; i < std::size(kinds); ++i) {
        const std::string lan = "10.1." + std::to_string(i);
        const std::string home = "198.18.0." + std::to_string(i + 1);
        w.net.AddHome(lan.c_str(), home.c_str(), kinds[i]);
        w.Add(static_cast<PlayerId>(10 + i), (lan + ".2").c_str(), home.c_str());
        ids.push_back(static_cast<PlayerId>(10 + i));
    }
    w.Run(2s);
    for (size_t i = 0; i < ids.size(); ++i) {
        for (size_t j = i + 1; j < ids.size(); ++j) {
            w.Meet(ids[i], ids[j]);
        }
    }
    for (const PlayerId id : ids) {
        w.Of(id).plays = true;
    }
    w.Run(5s);
    for (const PlayerId a : ids) {
        for (const PlayerId b : ids) {
            if (a != b) {
                const auto first = w.First(w.Of(a), b);
                ASSERT_TRUE(first) << a << " never heard of " << b;
                EXPECT_LT(Ms(w.Silence(w.Of(a), b, *first)), 100);
            }
        }
    }
}

// The first byte of what a player's InOrder hands over.
struct Reader {
    InOrder order;
    Clock::time_point now{std::chrono::hours(1)};
    std::vector<int> got;

    void Keep(std::vector<InOrder::Packet> out) {
        for (const auto& packet : out) {
            got.push_back(packet[0]);
        }
    }
    void Take(u16 number, int what) {
        std::vector<InOrder::Packet> out;
        order.Take(number, {static_cast<u8>(what)}, now, out);
        Keep(std::move(out));
    }
    void Wait(Clock::duration time) {
        now += time;
        std::vector<InOrder::Packet> out;
        order.Expire(now, out);
        Keep(std::move(out));
    }
};

TEST(InOrder, HandsOverAtOnceWhatIsInOrder) {
    Reader r;
    for (int i = 0; i < 5; ++i) {
        r.Take(static_cast<u16>(65533 + i), i); // the numbers run round
        EXPECT_EQ(r.got.size(), static_cast<size_t>(i + 1));
        EXPECT_FALSE(r.order.Due());
    }
}

TEST(InOrder, WaitsForOneThatWasOvertaken) {
    Reader r;
    r.Take(65534, 0);
    r.Take(1, 3);
    r.Take(65535, 1);
    EXPECT_EQ(r.got, (std::vector{0, 1}));
    r.Take(0, 2);
    EXPECT_EQ(r.got, (std::vector{0, 1, 2, 3}));
    const auto counts = r.order.TakeCounts();
    EXPECT_EQ(counts.put_right, 1u);
    EXPECT_EQ(counts.missing, 0u);
}

TEST(InOrder, TakesOneThatDoesNotComeForLost) {
    Reader r;
    r.Take(10, 0);
    r.Take(13, 3); // 11 and 12 are missing
    r.Wait(4ms);
    r.Take(12, 2);
    EXPECT_EQ(r.got, (std::vector{0}));
    ASSERT_TRUE(r.order.Due());
    EXPECT_EQ(Ms(*r.order.Due() - r.now), 6);
    r.Wait(5ms);
    EXPECT_EQ(r.got, (std::vector{0}));
    r.Wait(1ms); // 13 has waited long enough, and 12 goes before it
    EXPECT_EQ(r.got, (std::vector{0, 2, 3}));
    EXPECT_FALSE(r.order.Due());
    r.Take(14, 4);
    r.Take(11, 1); // too late, but not thrown away here
    EXPECT_EQ(r.got, (std::vector{0, 2, 3, 4, 1}));
    const auto counts = r.order.TakeCounts();
    EXPECT_EQ(counts.late, 1u);
    EXPECT_EQ(counts.missing, 0u); // it did come
}

TEST(InOrder, CountsWhatALineThatWasDeadForLongLost) {
    Reader r;
    r.Take(10, 0);
    r.Take(311, 1);
    EXPECT_EQ(r.got, (std::vector{0, 1}));
    EXPECT_EQ(r.order.TakeCounts().missing, 300u);
}

TEST(InOrder, StartsAgainAfterALineThatWasDeadForLong) {
    Reader r;
    r.Take(10, 0);
    r.Take(12, 1);
    r.Take(40000, 2);
    r.Take(40001, 3);
    EXPECT_EQ(r.got, (std::vector{0, 1, 2, 3}));
    EXPECT_FALSE(r.order.Due());
}

TEST(Links, AddressesAreReadAndWritten) {
    const auto v4 = Endpoint::Parse("203.0.113.7:3658");
    ASSERT_TRUE(v4);
    EXPECT_EQ(v4->Text(), "203.0.113.7:3658");
    const auto v6 = Endpoint::Parse("[2001:db8::1]:3658");
    ASSERT_TRUE(v6);
    EXPECT_EQ(v6->Text(), "[2001:db8::1]:3658");
    for (const char* bad : {"", ":", "1.2.3.4", "1.2.3.4:", "1.2.3.4:0", "1.2.3.4:70000", "1.2.3:5",
                            "[2001:db8::1]", "2001:db8::1:5", "[::g]:5", "name:5"}) {
        EXPECT_FALSE(Endpoint::Parse(bad)) << bad;
    }
    EXPECT_EQ(VirtualAddress(2).Text(), "100.64.0.2:3658");
    EXPECT_EQ(PlayerAt(VirtualAddress(4'000'000)), 4'000'000u);
    EXPECT_FALSE(PlayerAt(*v4));
}
