// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

// What this tree adds to upstream's transport: the receive queue's accounting, the relays the
// players serve each other, and packets for services that do not speak our framing.

#include <algorithm>
#include <chrono>
#include <ctime>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

#include "core/net/p2p_codec.h"
#include "core/net/p2p_transport.h"

using namespace Core::Net;
using namespace Core::Net::P2P;
using namespace std::chrono_literals;
using Host::Error;

namespace {

std::shared_ptr<Transport> MakeTransport(TransportConfig config = {}) {
    Error error;
    auto t = Transport::Create(AF_INET, Endpoint::IPv4("127.0.0.1", 0),
                               std::make_unique<FramingCodec>(std::make_shared<Keyring>()), config,
                               &error);
    EXPECT_TRUE(t) << static_cast<int>(error);
    return t;
}

Endpoint AddressOf(const std::shared_ptr<Transport>& t) {
    return Endpoint::IPv4("127.0.0.1", t->BoundPort());
}

bool WaitUntil(const std::function<bool()>& done, std::chrono::milliseconds limit = 3s) {
    const auto end = Clock::now() + limit;
    while (Clock::now() < end) {
        if (done()) {
            return true;
        }
        std::this_thread::sleep_for(2ms);
    }
    return done();
}

size_t ReadAll(DatagramSocket& s) {
    std::vector<u8> buffer(4096);
    size_t count = 0;
    while (s.RecvFrom(buffer, false, nullptr, nullptr).error == Error::Ok) {
        ++count;
    }
    return count;
}

class P2PTransport : public ::testing::Test {
protected:
    static void SetUpTestSuite() {
        ASSERT_TRUE(Host::Initialize());
    }
};

} // namespace

TEST_F(P2PTransport, CountsWhatDoesNotFitAndHowLongTheRestWaited) {
    TransportConfig config;
    config.datagram_queue_bytes = 10 * 1000;
    const auto a = MakeTransport(config);
    const auto b = MakeTransport();
    const auto in = a->CreateDatagram();
    ASSERT_EQ(in->Bind(7777), Error::Ok);
    const auto out = b->CreateDatagram();
    const auto to = AddressOf(a);
    const std::vector<u8> datagram(1000, 0x5a);
    for (int i = 0; i < 15; ++i) {
        ASSERT_EQ(out->SendTo(datagram, &to, 7777).error, Error::Ok);
    }
    ASSERT_TRUE(WaitUntil([&] { return in->Stats().dropped == 5; })) << in->Stats().dropped;
    std::this_thread::sleep_for(50ms);
    EXPECT_EQ(ReadAll(*in), 10u);
    const auto stats = in->Stats();
    EXPECT_EQ(stats.dropped_bytes, 5000u);
    EXPECT_EQ(stats.peak_bytes, 10'000u);
    EXPECT_EQ(stats.queue_bytes, 10'000u);
    EXPECT_GE(stats.longest_wait, 50ms);
}

TEST_F(P2PTransport, TheTitleCanEnlargeTheReceiveQueueButNotShrinkIt) {
    TransportConfig config;
    config.datagram_queue_bytes = 10 * 1000;
    const auto a = MakeTransport(config);
    const auto b = MakeTransport();
    const auto early = a->CreateDatagram();
    early->SetReceiveBuffer(20 * 1000); // before the bind, as titles do
    ASSERT_EQ(early->Bind(7777), Error::Ok);
    const auto late = a->CreateDatagram();
    ASSERT_EQ(late->Bind(7778), Error::Ok);
    late->SetReceiveBuffer(1000);
    const auto out = b->CreateDatagram();
    const auto to = AddressOf(a);
    const std::vector<u8> datagram(1000, 0x5a);
    for (int i = 0; i < 25; ++i) {
        out->SendTo(datagram, &to, 7777);
        out->SendTo(datagram, &to, 7778);
    }
    EXPECT_TRUE(WaitUntil([&] { return early->Stats().dropped == 5; }));
    EXPECT_TRUE(WaitUntil([&] { return late->Stats().dropped == 15; }));
    EXPECT_EQ(ReadAll(*early), 20u);
    EXPECT_EQ(ReadAll(*late), 10u);
}

TEST_F(P2PTransport, KeepsTheAnswersOfTwoPlainServicesApartFromPeers) {
    const auto t = MakeTransport();
    const auto first = MakeTransport();
    const auto second = MakeTransport();
    const std::vector<u8> question{0, 1, 2, 3};
    ASSERT_EQ(t->SendPlain(question, AddressOf(first)), Error::Ok);
    ASSERT_EQ(t->SendPlain(question, AddressOf(second)), Error::Ok);
    first->SendPlain(std::vector<u8>{'a'}, AddressOf(t));
    second->SendPlain(std::vector<u8>{'b'}, AddressOf(t));
    std::vector<u8> got;
    ASSERT_TRUE(WaitUntil([&] {
        std::vector<u8> data;
        while (t->RecvPlain(&data)) {
            got.insert(got.end(), data.begin(), data.end());
        }
        return got.size() == 2;
    }));
    std::ranges::sort(got);
    EXPECT_EQ(got, (std::vector<u8>{'a', 'b'}));
}

namespace {

constexpr SecretKey PairKey{1, 2, 3};
constexpr SecretKey RelayKey{4, 5, 6};

RelayOffer OfferTo(PlayerId client, PlayerId relay, const Endpoint& address) {
    const u32 expires = static_cast<u32>(std::time(nullptr)) + 60;
    return {relay, address, expires, MakeRelayTicket(RelayKey, client, expires)};
}

} // namespace

TEST_F(P2PTransport, APlayerIsTheSameAddressWhateverTheWay) {
    const auto relay = MakeTransport();
    relay->SetSelf(3);
    relay->ServeRelay(RelayKey);
    const std::shared_ptr<Transport> t[2] = {MakeTransport({.only_players = true}),
                                             MakeTransport({.only_players = true})};
    std::shared_ptr<DatagramSocket> s[2];
    for (PlayerId i = 0; i < 2; ++i) {
        t[i]->SetSelf(i + 1);
        t[i]->SetRelays({OfferTo(i + 1, 3, AddressOf(relay))});
        // Player 2 cannot be reached directly at first.
        t[i]->SetContact({2 - i, PairKey, {}});
        t[i]->OpenPlayer(2 - i);
        s[i] = t[i]->CreateDatagram();
        ASSERT_EQ(s[i]->Bind(7777), Error::Ok);
    }
    const Endpoint one = VirtualAddress(1);
    const Endpoint two = VirtualAddress(2);
    const std::vector<u8> datagram(100, 1);
    std::vector<u8> buffer(4096);
    Endpoint from;
    const auto reached = [&] {
        s[0]->SendTo(datagram, &two, 7777);
        std::this_thread::sleep_for(10ms);
        return s[1]->RecvFrom(buffer, false, &from, nullptr).error == Error::Ok;
    };
    ASSERT_TRUE(WaitUntil(reached));
    EXPECT_EQ(from, one);
    EXPECT_TRUE(t[0]->PlayerState(2)->relayed);

    t[0]->SetContact({2, PairKey, {AddressOf(t[1])}});
    t[1]->SetContact({1, PairKey, {AddressOf(t[0])}});
    EXPECT_TRUE(WaitUntil([&] { return reached() && !t[0]->PlayerState(2)->relayed; }, 8s));
    EXPECT_EQ(from, one);
}

TEST_F(P2PTransport, StrangersAreNotHeard) {
    const auto player = MakeTransport({.only_players = true});
    const auto stranger = MakeTransport();
    const auto server = MakeTransport();
    player->SetServer(AddressOf(server));
    const auto in = player->CreateDatagram();
    ASSERT_EQ(in->Bind(7777), Error::Ok);
    const auto out = stranger->CreateDatagram();
    const Endpoint to = AddressOf(player);
    const std::vector<u8> datagram(10, 1);
    out->SendTo(datagram, &to, 7777);
    server->SendSignaling(datagram, to);
    std::vector<u8> got;
    Endpoint from;
    ASSERT_TRUE(WaitUntil([&] { return player->RecvSignaling(0, &got, &from); }));
    EXPECT_EQ(from, AddressOf(server));
    std::this_thread::sleep_for(50ms);
    EXPECT_EQ(ReadAll(*in), 0u);
}

TEST_F(P2PTransport, PlayersMeetOverIPv6) {
    const std::shared_ptr<Transport> t[2] = {MakeTransport({.ipv6 = true}),
                                             MakeTransport({.ipv6 = true})};
    for (PlayerId i = 0; i < 2; ++i) {
        t[i]->SetSelf(i + 1);
        const auto other =
            Endpoint::Parse("[::1]:" + std::to_string(t[1 - i]->BoundPort()));
        t[i]->SetContact({2 - i, PairKey, {*other}});
        t[i]->OpenPlayer(2 - i);
    }
    EXPECT_TRUE(WaitUntil([&] { return t[0]->PlayerState(2)->connected && t[1]->PlayerState(1)->connected; }));
    EXPECT_NE(t[0]->PlayerState(2)->route.find("[::1]"), std::string::npos);
}
