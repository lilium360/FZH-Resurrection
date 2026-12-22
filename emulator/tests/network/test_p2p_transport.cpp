// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

// What this tree adds to upstream's transport: the receive queue's accounting, the relays the
// players serve each other, and packets for services that do not speak our framing.

#include <algorithm>
#include <chrono>
#include <functional>
#include <memory>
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

TEST_F(P2PTransport, ReachesAPeerThroughAnotherPlayersRelay) {
    const auto relay = MakeTransport();
    relay->ServeRelay(true);
    const auto a = MakeTransport();
    const auto b = MakeTransport();
    for (const auto& t : {a, b}) {
        t->SetRelay(RelayConfig{.relays = {AddressOf(relay)}, .block_direct = true});
        t->SetRelayIdentity({AddressOf(t)});
    }
    ASSERT_TRUE(WaitUntil([&] {
        return a->ReachableRelays().size() == 1 && b->ReachableRelays().size() == 1;
    }));

    const auto in = b->CreateDatagram();
    ASSERT_EQ(in->Bind(7777), Error::Ok);
    const auto out = a->CreateDatagram();
    const auto to = AddressOf(b);
    const std::vector<u8> datagram(100, 1);
    std::vector<u8> buffer(4096);
    Endpoint from;
    u16 from_vport = 0;
    // The relay is only tried once the peer has not answered directly for three seconds.
    const bool reached = WaitUntil(
        [&] {
            out->SendTo(datagram, &to, 7777);
            std::this_thread::sleep_for(20ms);
            return in->RecvFrom(buffer, false, &from, &from_vport).error == Error::Ok;
        },
        6s);
    ASSERT_TRUE(reached);
    EXPECT_EQ(from, AddressOf(a)); // under the sender's own address, not the relay's
    EXPECT_TRUE(a->IsRelayed(AddressOf(b)));
    EXPECT_FALSE(relay->IsRelayed(AddressOf(b)));

    // The server restarts and its first list is empty: the relay that carries the peer stays.
    a->UpdateRelays({});
    b->UpdateRelays({});
    EXPECT_EQ(a->ReachableRelays().size(), 1u);
    while (in->RecvFrom(buffer, false, nullptr, nullptr).error == Error::Ok) {
    }
    EXPECT_TRUE(WaitUntil([&] {
        out->SendTo(datagram, &to, 7777);
        std::this_thread::sleep_for(20ms);
        return in->RecvFrom(buffer, false, nullptr, nullptr).error == Error::Ok;
    }));
}

TEST_F(P2PTransport, ForgetsAnIdleRelayThatLeavesTheList) {
    const auto relay = MakeTransport();
    relay->ServeRelay(true);
    const auto a = MakeTransport();
    a->SetRelay(RelayConfig{.relays = {AddressOf(relay)}});
    a->SetRelayIdentity({AddressOf(a)});
    ASSERT_TRUE(WaitUntil([&] { return a->ReachableRelays().size() == 1; }));
    a->UpdateRelays({});
    EXPECT_TRUE(a->ReachableRelays().empty());
}
