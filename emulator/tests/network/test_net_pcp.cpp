// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

// Asking a router to forward a port (net_pcp.h), against routers made here.

#include <atomic>
#include <functional>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

#include "core/libraries/net/net_pcp.h"

using namespace Libraries::Net;
using Core::Net::P2P::Endpoint;
namespace Host = Core::Net::Host;
using Bytes = std::vector<u8>;

namespace {

class Router {
public:
    explicit Router(std::function<Bytes(const Bytes&)> answer) : answer_(std::move(answer)) {
        Host::Initialize();
        Host::Error error;
        socket_ = Host::CreateSocket(AF_INET, SOCK_DGRAM, 0, &error);
        Host::ConfigureSocket(socket_, SOCK_DGRAM);
        const auto any = Endpoint::IPv4("127.0.0.1", 0);
        Host::Bind(socket_, any.Sockaddr(), any.Length());
        thread_ = std::thread([this] {
            while (!stop_) {
                sockaddr_storage from{};
                socklen_t len = sizeof(from);
                Bytes question(1100);
                const auto r = Host::RecvFrom(socket_, question.data(), question.size(), 0,
                                              reinterpret_cast<sockaddr*>(&from), &len);
                if (r.error != Host::Error::Ok) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(2));
                    continue;
                }
                question.resize(static_cast<size_t>(r.value));
                ++asked;
                const Bytes answer = answer_(question);
                if (!answer.empty()) {
                    Host::SendTo(socket_, answer.data(), answer.size(), 0,
                                 reinterpret_cast<const sockaddr*>(&from), len);
                }
            }
        });
    }
    ~Router() {
        stop_ = true;
        thread_.join();
        Host::CloseSocket(socket_);
    }
    Endpoint Address() const {
        sockaddr_storage a{};
        socklen_t len = sizeof(a);
        getsockname(socket_, reinterpret_cast<sockaddr*>(&a), &len);
        return Endpoint::FromSockaddr(reinterpret_cast<const sockaddr*>(&a), len);
    }
    std::atomic<int> asked{0};

private:
    std::function<Bytes(const Bytes&)> answer_;
    Host::NativeSocket socket_;
    std::atomic<bool> stop_{false};
    std::thread thread_;
};

constexpr std::array<u8, 12> Nonce{1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};

Bytes PcpAnswer(const Bytes& question, u8 result, u16 external, u32 lifetime) {
    Bytes a(question.begin(), question.end());
    a[1] |= 0x80;
    a[3] = result;
    for (int i = 0; i < 4; ++i) {
        a[4 + i] = static_cast<u8>(lifetime >> (24 - 8 * i));
    }
    a[42] = static_cast<u8>(external >> 8);
    a[43] = static_cast<u8>(external);
    const u8 ip[] = {203, 0, 113, 7};
    std::copy_n(ip, 4, a.begin() + 56);
    return a;
}

} // namespace

TEST(NetPcp, ARouterForwardsThePort) {
    Bytes seen;
    Router router{[&](const Bytes& q) {
        seen = q;
        return PcpAnswer(q, 0, 4001, 3600);
    }};
    const auto got = AskToForward(router.Address(), 3658, 3658, 7200, Nonce);
    ASSERT_TRUE(got);
    EXPECT_STREQ(got->protocol, "PCP");
    EXPECT_EQ(got->external_port, 4001);
    EXPECT_EQ(got->lifetime, 3600u);
    EXPECT_EQ(ntohl(got->external_addr), 0xcb007107u);
    // RFC 6887, 7.1 and 11.1.
    ASSERT_EQ(seen.size(), 60u);
    EXPECT_EQ((Bytes{seen.begin(), seen.begin() + 8}), (Bytes{2, 1, 0, 0, 0, 0, 0x1c, 0x20}));
    EXPECT_EQ((Bytes{seen.begin() + 18, seen.begin() + 24}), (Bytes{0xff, 0xff, 127, 0, 0, 1}));
    EXPECT_TRUE(std::equal(Nonce.begin(), Nonce.end(), seen.begin() + 24));
    EXPECT_EQ((Bytes{seen.begin() + 36, seen.begin() + 44}), (Bytes{17, 0, 0, 0, 14, 74, 14, 74}));
}

TEST(NetPcp, AnOlderRouterIsAskedInItsOwnWords) {
    Router router{[](const Bytes& q) -> Bytes {
        if (q[0] != 0) {
            return {0, static_cast<u8>(q[1] | 0x80), 0, 1, 0, 0, 0, 9}; // unsupported version
        }
        if (q[1] == 0) {
            return {0, 0x80, 0, 0, 0, 0, 0, 9, 203, 0, 113, 7};
        }
        return {0, 0x81, 0, 0, 0, 0, 0, 9, q[4], q[5], 0x0f, 0xa2, 0, 0, 0x0e, 0x10};
    }};
    const auto got = AskToForward(router.Address(), 3658, 3658, 7200, Nonce);
    ASSERT_TRUE(got);
    EXPECT_STREQ(got->protocol, "NAT-PMP");
    EXPECT_EQ(got->external_port, 4002);
    EXPECT_EQ(got->lifetime, 3600u);
    EXPECT_EQ(ntohl(got->external_addr), 0xcb007107u);
}

TEST(NetPcp, ARefusalOrSomebodyElsesAnswerIsNone) {
    Router refuses{[](const Bytes& q) { return PcpAnswer(q, 2, 0, 0); }};
    EXPECT_FALSE(AskToForward(refuses.Address(), 3658, 3658, 7200, Nonce));
    Router confused{[](const Bytes& q) {
        Bytes a = PcpAnswer(q, 0, 4001, 3600);
        a[24] ^= 1;
        return a;
    }};
    EXPECT_FALSE(AskToForward(confused.Address(), 3658, 3658, 7200, Nonce));
    EXPECT_EQ(confused.asked, 3);
}

TEST(NetPcp, ARouterThatMissesTheFirstQuestionHearsTheSecond) {
    std::atomic<int> n{0};
    Router router{[&](const Bytes& q) { return ++n < 2 ? Bytes{} : PcpAnswer(q, 0, 3658, 60); }};
    const auto got = AskToForward(router.Address(), 3658, 3658, 7200, Nonce);
    ASSERT_TRUE(got);
    EXPECT_EQ(got->external_port, 3658);
}

TEST(NetPcp, NobodyListensThere) {
    Endpoint gone;
    {
        Router router{[](const Bytes&) { return Bytes{}; }};
        gone = router.Address();
    }
    const auto before = Host::Clock::now();
    EXPECT_FALSE(AskToForward(gone, 3658, 3658, 7200, Nonce));
    EXPECT_LT(Host::Clock::now() - before, std::chrono::seconds(3));
}
