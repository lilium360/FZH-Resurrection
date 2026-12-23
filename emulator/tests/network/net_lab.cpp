// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

// The simulated internet for real programs, and players without a game that live in it: what the
// invitation bench (tools/bench) puts between and around the emulators it starts. An emulator goes
// through it with SHADPS4_P2P_TEST_NET=<own address>@127.0.0.1:<port>. Everything stays on this
// PC's loopback addresses.
//
// usage: shadps4_net_lab <port>
// One command a line on the standard input, until it ends:
//   link <delay ms> <jitter ms> <loss %> <twice %>
//   home <lan, e.g. 127.1.1> <public address> <router> [IPv6 prefix]
//   loss <public address> <loss %>              of what leaves that home, on top of the link's
//   cut <public address> <public address> <0|1>
//   restart <public address>                    the router forgets everything and changes ports
//   unplug <public address> <0|1>
//   outside <public address> <port on 127.0.0.1> a real service of this PC, at that address
//   mute <public address> <0|1>                 the STUN server does not answer that home
//   player <number> <own address> <online id>
//   contact <number> <other> <key, hex> <address,...|->
//   open <number> <other> <online id>           connects as two emulators in a room do
//   close <number> <other>
//   room <number> <other> <relay's address> <name> <secret> <0|1>   on the hosted relay, as its host or not
//   relays <number> <relay/address/expires/ticket,...|->
//   serve <number> <key, hex>
//   punch <number> <address>
// and what the players have to say on the standard output:
//   ready
//   mapped <number> <public address> <same|varies|unknown>
//   reached <number> <relay's address,...|->
//   wanted <number> <other> <last room|->       nothing leads there: a room on the hosted relay would
//   state <number> <other> <up|down> <direct|relay|hosted|-> <packets heard> <longest silence, ms>

#include <atomic>
#include <charconv>
#include <cstdio>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <winsock2.h>
#include <timeapi.h>
#endif

#include "common/types.h"
#include "core/net/p2p_codec.h"
#include "core/net/p2p_transport.h"
#include "simulated_internet.h"

using namespace Core::Net;
using namespace Core::Net::P2P;
using namespace std::chrono_literals;

namespace {

constexpr u8 Magic[4] = {'S', 'I', 'M', '1'};
constexpr size_t Header = 23;
constexpr u16 GameVport = 40000; // no title listens there

std::mutex g_out;
void Say(const std::string& line) {
    std::scoped_lock lock{g_out};
    std::printf("%s\n", line.c_str());
    std::fflush(stdout);
}

std::vector<u8> Bytes(const std::string& hex) {
    std::vector<u8> out;
    for (size_t i = 0; i + 1 < hex.size(); i += 2) {
        out.push_back(static_cast<u8>(std::stoi(hex.substr(i, 2), nullptr, 16)));
    }
    return out;
}

std::vector<std::string> Split(const std::string& text, char by) {
    std::vector<std::string> out;
    std::stringstream in{text};
    for (std::string part; std::getline(in, part, by);) {
        if (!part.empty() && part != "-") {
            out.push_back(part);
        }
    }
    return out;
}

// ---- the internet ------------------------------------------------------------------------------

class Internet {
public:
    explicit Internet(u16 port) {
        Error error;
        socket_ = Host::CreateSocket(AF_INET, SOCK_DGRAM, 0, &error);
        Host::ConfigureSocket(socket_, SOCK_DGRAM);
        const auto address = Endpoint::IPv4("127.0.0.1", port);
        if (Host::Bind(socket_, address.Sockaddr(), address.Length()) != Error::Ok) {
            throw std::runtime_error("the port is taken");
        }
        const int size = 4 << 20;
        setsockopt(socket_, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char*>(&size),
                   sizeof(size));
        thread_ = std::thread([this] { Run(); });
    }
    ~Internet() {
        stop_ = true;
        thread_.join();
        Host::CloseSocket(socket_);
    }
    std::mutex mutex;
    NetTest::SimulatedInternet net;
    std::map<u32, double> loss; // by the home's first three numbers
    void AddOutside(const std::string& address, u16 real_port) {
        std::scoped_lock lock{mutex};
        net.AddOutside(address.c_str());
        real_[NetTest::Ip4(address.c_str())] = Endpoint::IPv4("127.0.0.1", real_port);
    }

private:
    using Error = Host::Error;

    void Run() {
        std::vector<u8> buffer(65536);
        while (!stop_) {
            auto wait = Host::Clock::now() + 5ms;
            {
                std::scoped_lock lock{mutex};
                if (!bridges_.empty()) {
                    ReceiveOutside();
                    wait = Host::Clock::now() + 1ms;
                }
                while (const auto flight = net.TakeDue(Host::Clock::now())) {
                    Deliver(*flight);
                }
                wait = std::min(wait, net.Next().value_or(wait));
            }
            Host::WaitOne(socket_, Host::Readable, wake_, wait);
            for (;;) {
                sockaddr_storage address{};
                socklen_t len = sizeof(address);
                const auto r = Host::RecvFrom(socket_, buffer.data(), buffer.size(), 0,
                                              reinterpret_cast<sockaddr*>(&address), &len);
                if (r.error != Error::Ok) {
                    break;
                }
                if (r.value < static_cast<s64>(Header) || std::memcmp(buffer.data(), Magic, 4)) {
                    continue;
                }
                const auto host =
                    Endpoint::FromSockaddr(reinterpret_cast<const sockaddr*>(&address), len);
                Endpoint to;
                if (buffer[4] == 6) {
                    auto* in6 = reinterpret_cast<sockaddr_in6*>(&to.addr);
                    in6->sin6_family = AF_INET6;
                    std::memcpy(&in6->sin6_addr, buffer.data() + 5, 16);
                    std::memcpy(&in6->sin6_port, buffer.data() + 21, 2);
                } else {
                    auto* in = reinterpret_cast<sockaddr_in*>(&to.addr);
                    in->sin_family = AF_INET;
                    std::memcpy(&in->sin_addr, buffer.data() + 5, 4);
                    std::memcpy(&in->sin_port, buffer.data() + 21, 2);
                }
                std::scoped_lock lock{mutex};
                const auto lossy = loss.find(NetTest::Ip4(host) >> 8);
                if (lossy != loss.end() && chance_(random_) < lossy->second) {
                    continue;
                }
                net.Send(host, to, {buffer.data() + Header, static_cast<size_t>(r.value) - Header},
                         Host::Clock::now());
            }
        }
    }
    // Everybody who writes to a service has a socket there, so that it tells them apart.
    void DeliverOutside(const NetTest::SimulatedInternet::Flight& flight) {
        auto& socket = bridges_[{flight.source, flight.host}];
        if (!socket) {
            Error error;
            const auto s = Host::CreateSocket(AF_INET, SOCK_DGRAM, 0, &error);
            Host::ConfigureSocket(s, SOCK_DGRAM);
            const auto any = Endpoint::IPv4("127.0.0.1", 0);
            Host::Bind(s, any.Sockaddr(), any.Length());
            socket = s;
        }
        const Endpoint& real = real_.at(NetTest::Ip4(flight.host));
        Host::SendTo(*socket, flight.packet.data(), flight.packet.size(), 0, real.Sockaddr(),
                     real.Length());
    }
    void ReceiveOutside() {
        std::vector<u8> buffer(65536);
        for (const auto& [ends, socket] : bridges_) {
            for (;;) {
                const auto r =
                    Host::RecvFrom(*socket, buffer.data(), buffer.size(), 0, nullptr, nullptr);
                if (r.error != Error::Ok) {
                    break;
                }
                net.FromOutside(ends.second, ends.first,
                                {buffer.data(), static_cast<size_t>(r.value)}, Host::Clock::now());
            }
        }
    }
    void Deliver(const NetTest::SimulatedInternet::Flight& flight) {
        if (net.IsOutside(flight.host)) {
            DeliverOutside(flight);
            return;
        }
        std::vector<u8> out(Header);
        std::memcpy(out.data(), Magic, 4);
        if (flight.source.Family() == AF_INET6) {
            const auto* in6 = reinterpret_cast<const sockaddr_in6*>(&flight.source.addr);
            out[4] = 6;
            std::memcpy(out.data() + 5, &in6->sin6_addr, 16);
            std::memcpy(out.data() + 21, &in6->sin6_port, 2);
        } else {
            const auto* in = reinterpret_cast<const sockaddr_in*>(&flight.source.addr);
            out[4] = 4;
            std::memcpy(out.data() + 5, &in->sin_addr, 4);
            std::memcpy(out.data() + 21, &in->sin_port, 2);
        }
        out.insert(out.end(), flight.packet.begin(), flight.packet.end());
        Host::SendTo(socket_, out.data(), out.size(), 0, flight.host.Sockaddr(),
                     flight.host.Length());
    }

    std::map<u32, Endpoint> real_;
    std::map<std::pair<Endpoint, Endpoint>, std::optional<Host::NativeSocket>> bridges_;
    Host::NativeSocket socket_;
    Host::WakeHandle wake_;
    std::atomic<bool> stop_{false};
    std::mt19937_64 random_{7};
    std::uniform_real_distribution<> chance_{0, 1};
    std::thread thread_;
};

// ---- players without a game --------------------------------------------------------------------

#pragma pack(push, 1)
// np_signaling_state.h's.
struct Handshake {
    u8 magic[4] = {'S', 'H', 'A', 'D'};
    u8 type = 0x07;
    u8 kind = 0; // 1 offer, 2 accept, 3 check, 4 check answered
    char from[16]{};
    char to[16]{};
    u32 from_connection = 0;
    u32 to_connection = 0;
    u32 unused_address = 0;
    u32 unused_port = 0;
    u64 nonce = 0;
};
static_assert(sizeof(Handshake) == 0x3e);
struct Echo {
    u8 magic[4] = {'S', 'H', 'A', 'D'};
    u8 type = 0; // 5 ping, 6 pong
    u32 connection = 0;
    u64 time = 0;
};
static_assert(sizeof(Echo) == 17);
#pragma pack(pop)

class Player {
public:
    Player(PlayerId id, const Endpoint& own, const std::string& online_id, const Endpoint& internet)
        : id_(id), online_id_(online_id) {
        Host::Error error;
        TransportConfig config;
        config.only_players = true;
        config.test_net = internet;
        config.on_trouble = [this] { ask_ = true; };
        transport_ = Transport::Create(
            AF_INET, own, std::make_unique<FramingCodec>(std::make_shared<Keyring>()), config,
            &error);
        if (!transport_) {
            throw std::runtime_error("cannot start player at " + own.Text());
        }
        transport_->SetSelf(id);
        socket_ = transport_->CreateDatagram();
        socket_->Bind(GameVport);
        thread_ = std::thread([this] { Run(); });
    }
    ~Player() {
        stop_ = true;
        thread_.join();
    }

    void Open(PlayerId other, const std::string& online_id) {
        std::scoped_lock lock{mutex_};
        others_[other].online_id = online_id;
        transport_->OpenPlayer(other);
    }
    void Close(PlayerId other) {
        std::scoped_lock lock{mutex_};
        others_.erase(other);
        transport_->ClosePlayer(other);
    }
    std::shared_ptr<Transport> transport_;
    std::map<PlayerId, Endpoint> relays; // of the main thread's `relays` command
    std::mutex relays_mutex;

private:
    struct Other {
        std::string online_id;
        bool up = false; // the handshake is done
        u64 heard = 0;
        std::optional<Host::Clock::time_point> last;
        Host::Clock::duration silence{};
    };

    void SendHandshake(PlayerId to, const Other& other, u8 kind, u64 nonce = 0) {
        Handshake h;
        h.kind = kind;
        std::memcpy(h.from, online_id_.data(), std::min<size_t>(online_id_.size(), 16));
        std::memcpy(h.to, other.online_id.data(), std::min<size_t>(other.online_id.size(), 16));
        h.from_connection = id_;
        h.nonce = nonce;
        transport_->SendSignaling({reinterpret_cast<const u8*>(&h), sizeof(h)}, VirtualAddress(to));
    }
    void Signaling(const std::vector<u8>& packet, PlayerId from) {
        const auto it = others_.find(from);
        if (packet.size() == sizeof(Echo) && packet[4] == 5) {
            Echo pong;
            std::memcpy(&pong, packet.data(), sizeof(pong));
            pong.type = 6;
            transport_->SendSignaling({reinterpret_cast<const u8*>(&pong), sizeof(pong)},
                                      VirtualAddress(from));
        } else if (packet.size() == sizeof(Handshake) && packet[4] == 7 && it != others_.end()) {
            Handshake h;
            std::memcpy(&h, packet.data(), sizeof(h));
            switch (h.kind) {
            case 1:
                SendHandshake(from, it->second, 2);
                break;
            case 2:
                SendHandshake(from, it->second, 3, 1);
                break;
            case 3:
                SendHandshake(from, it->second, 4, h.nonce);
                break;
            case 4:
                it->second.up = true;
                break;
            }
        }
    }
    void AskStun(u16 port) {
        std::vector<u8> ask(20);
        ask[1] = 1;
        transport_->SendPlain(
            ask, Endpoint::IPv4(NetTest::SimulatedInternet::StunServer, port));
        asked_ = port;
    }
    void HearStun(const std::vector<u8>& answer) {
        if (answer.size() < 32) {
            return;
        }
        const u16 port = static_cast<u16>(((answer[26] << 8) | answer[27]) ^ 0x2112);
        const u32 ip = ((answer[28] << 24) | (answer[29] << 16) | (answer[30] << 8) | answer[31]) ^
                       0x2112A442u;
        const Endpoint mapped = NetTest::At(ip, port);
        if (asked_ == 3478) {
            if (!(mapped == mapped_)) {
                mapped_ = mapped;
                Say("mapped " + std::to_string(id_) + " " + mapped_.Text() + " unknown");
                AskStun(53);
            }
        } else {
            asked_ = 3478;
            Say("mapped " + std::to_string(id_) + " " + mapped_.Text() +
                (mapped == mapped_ ? " same" : " varies"));
        }
    }
    void Run() {
        auto next_stun = Host::Clock::now();
        auto next_game = next_stun;
        auto next_offer = next_stun;
        auto next_report = next_stun + 1s;
        std::vector<u8> buffer(4096);
        const std::vector<u8> game(120, 0x5a);
        while (!stop_) {
            const auto now = Host::Clock::now();
            if (ask_.exchange(false) || now >= next_stun) {
                AskStun(3478);
                next_stun = now + 20s;
            }
            for (std::vector<u8> answer; transport_->RecvPlain(&answer);) {
                HearStun(answer);
            }
            std::scoped_lock lock{mutex_};
            Endpoint from;
            for (std::vector<u8> packet; transport_->RecvSignaling(0, &packet, &from);) {
                Signaling(packet, PlayerAt(from).value_or(0));
            }
            while (socket_->RecvFrom(buffer, false, &from, nullptr).error == Host::Error::Ok) {
                const auto it = others_.find(PlayerAt(from).value_or(0));
                if (it != others_.end()) {
                    Other& other = it->second;
                    ++other.heard;
                    if (other.last) {
                        other.silence = std::max(other.silence, now - *other.last);
                    }
                    other.last = now;
                }
            }
            if (now >= next_offer) {
                next_offer = now + 500ms;
                for (const auto& [id, other] : others_) {
                    if (!other.up) {
                        SendHandshake(id, other, 1);
                    }
                }
            }
            if (now >= next_game) {
                next_game = now + 50ms;
                for (const auto& [id, other] : others_) {
                    const Endpoint to = VirtualAddress(id);
                    socket_->SendTo(game, &to, GameVport);
                }
            }
            if (now >= next_report) {
                next_report = now + 1s;
                Report(now);
            }
            std::this_thread::sleep_for(5ms);
        }
    }
    void Report(Host::Clock::time_point now) {
        for (auto& [id, other] : others_) {
            const auto state = transport_->PlayerState(id);
            const auto silence =
                other.last ? std::max(other.silence, now - *other.last) : Host::Clock::duration{};
            Say("state " + std::to_string(id_) + " " + std::to_string(id) +
                (other.up ? " up " : " down ") +
                (!state || !state->connected ? "-"
                 : state->hosted             ? "hosted"
                 : state->relayed            ? "relay"
                                             : "direct") +
                " " +
                std::to_string(other.heard) + " " +
                std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(silence).count()));
            other.silence = {};
        }
        for (const auto& room : transport_->TakeWantedRooms()) {
            Say("wanted " + std::to_string(id_) + " " + std::to_string(room.id) + " " +
                (room.last.empty() ? "-" : room.last));
        }
        std::string reached;
        {
            std::scoped_lock lock{relays_mutex};
            for (const PlayerId relay : transport_->ReachableRelays()) {
                if (const auto it = relays.find(relay); it != relays.end()) {
                    reached += (reached.empty() ? "" : ",") + it->second.Text();
                }
            }
        }
        if (reached != reached_) {
            reached_ = reached;
            Say("reached " + std::to_string(id_) + " " + (reached.empty() ? "-" : reached));
        }
    }

    const PlayerId id_;
    const std::string online_id_;
    std::shared_ptr<DatagramSocket> socket_;
    std::mutex mutex_;
    std::map<PlayerId, Other> others_;
    Endpoint mapped_;
    u16 asked_ = 3478;
    std::string reached_;
    std::atomic<bool> ask_{false};
    std::atomic<bool> stop_{false};
    std::thread thread_;
};

NetTest::Router RouterNamed(const std::string& name) {
    using R = NetTest::Router;
    for (const R r : {R::Open, R::FullCone, R::Restricted, R::PortRestricted, R::Symmetric}) {
        if (name == Name(r)) {
            return r;
        }
    }
    throw std::runtime_error("no router is called " + name);
}

} // namespace

int main(int argc, char** argv) {
#ifdef _WIN32
    timeBeginPeriod(1);
#endif
    if (argc < 2 || !Host::Initialize()) {
        std::fprintf(stderr, "usage: shadps4_net_lab <port>\n");
        return 2;
    }
    try {
        const auto port = static_cast<u16>(std::stoi(argv[1]));
        Internet internet{port};
        std::map<PlayerId, std::unique_ptr<Player>> players;
        Say("ready");
        for (std::string line; std::getline(std::cin, line);) {
            std::stringstream in{line};
            std::string what, a, b, c, d;
            in >> what >> a >> b >> c >> d;
            const auto player = [&]() -> Player& {
                return *players.at(static_cast<PlayerId>(std::stoul(a)));
            };
            const auto lan_of = [&](const std::string& lan) {
                return NetTest::Ip4((lan + ".0").c_str()) >> 8;
            };
            static std::map<std::string, std::string> lans; // public address -> lan
            try {
                if (what == "link") {
                    std::scoped_lock lock{internet.mutex};
                    using Us = std::chrono::microseconds;
                    internet.net.link = {Us(static_cast<s64>(std::stod(a) * 1000)),
                                         Us(static_cast<s64>(std::stod(b) * 1000)),
                                         std::stod(c) / 100, std::stod(d) / 100};
                } else if (what == "home") {
                    std::scoped_lock lock{internet.mutex};
                    lans[b] = a;
                    internet.net.AddHome(a.c_str(), b.c_str(), RouterNamed(c),
                                         d.empty() ? nullptr : d.c_str());
                } else if (what == "loss") {
                    std::scoped_lock lock{internet.mutex};
                    internet.loss[lan_of(lans.at(a))] = std::stod(b) / 100;
                } else if (what == "cut") {
                    std::scoped_lock lock{internet.mutex};
                    internet.net.Cut(a.c_str(), b.c_str(), c == "1");
                } else if (what == "restart") {
                    std::scoped_lock lock{internet.mutex};
                    internet.net.RestartRouter(a.c_str());
                } else if (what == "unplug") {
                    std::scoped_lock lock{internet.mutex};
                    internet.net.Unplug(a.c_str(), b == "1");
                } else if (what == "outside") {
                    internet.AddOutside(a, static_cast<u16>(std::stoi(b)));
                } else if (what == "mute") {
                    std::scoped_lock lock{internet.mutex};
                    if (b == "1") {
                        internet.net.mute.insert(NetTest::Ip4(a.c_str()));
                    } else {
                        internet.net.mute.erase(NetTest::Ip4(a.c_str()));
                    }
                } else if (what == "player") {
                    const auto id = static_cast<PlayerId>(std::stoul(a));
                    players[id] = std::make_unique<Player>(id, Endpoint::Parse(b).value(), c,
                                                           Endpoint::IPv4("127.0.0.1", port));
                } else if (what == "contact") {
                    Contact contact{.id = static_cast<PlayerId>(std::stoul(b))};
                    std::ranges::copy(Bytes(c), contact.key.begin());
                    for (const auto& address : Split(d, ',')) {
                        contact.candidates.push_back(Endpoint::Parse(address).value());
                    }
                    player().transport_->SetContact(contact);
                } else if (what == "open") {
                    player().Open(static_cast<PlayerId>(std::stoul(b)), c);
                } else if (what == "close") {
                    player().Close(static_cast<PlayerId>(std::stoul(b)));
                } else if (what == "room") {
                    std::string host;
                    std::string secret;
                    in >> secret >> host;
                    player().transport_->SetRoom(static_cast<PlayerId>(std::stoul(b)),
                                                 {.relay = Endpoint::Parse(c).value(),
                                                  .name = d,
                                                  .secret = secret,
                                                  .host = host == "1"});
                } else if (what == "relays") {
                    std::vector<RelayOffer> list;
                    std::scoped_lock lock{player().relays_mutex};
                    player().relays.clear();
                    for (const auto& text : Split(b, ',')) {
                        const auto part = Split(text, '/');
                        RelayOffer offer{static_cast<PlayerId>(std::stoul(part.at(0))),
                                         Endpoint::Parse(part.at(1)).value(),
                                         static_cast<u32>(std::stoul(part.at(2))),
                                         {}};
                        std::ranges::copy(Bytes(part.at(3)), offer.ticket.begin());
                        player().relays[offer.id] = offer.address;
                        list.push_back(offer);
                    }
                    player().transport_->SetRelays(list);
                } else if (what == "serve") {
                    SecretKey key{};
                    std::ranges::copy(Bytes(b), key.begin());
                    player().transport_->ServeRelay(key);
                } else if (what == "punch") {
                    player().transport_->Punch(Endpoint::Parse(b).value());
                } else if (!what.empty()) {
                    Say("unknown " + what);
                }
            } catch (const std::exception& e) {
                Say("refused " + line + ": " + e.what());
            }
        }
    } catch (const std::exception& e) {
        std::fprintf(stderr, "%s\n", e.what());
        return 1;
    }
    return 0;
}
