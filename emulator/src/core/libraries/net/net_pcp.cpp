// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <cstring>
#include <functional>
#include <span>
#include <vector>

#include "core/libraries/net/net_pcp.h"

namespace Libraries::Net {

namespace {

namespace Host = Core::Net::Host;
using Core::Net::P2P::Endpoint;
using std::chrono::milliseconds;

constexpr u8 Udp = 17;
constexpr size_t PcpSize = 60;
constexpr u8 PcpVersion = 2;
constexpr u8 PcpMap = 1;
constexpr u8 PmpMapUdp = 1;
constexpr u8 Answer = 0x80;

void Put16(std::vector<u8>& out, u16 v) {
    out.push_back(static_cast<u8>(v >> 8));
    out.push_back(static_cast<u8>(v));
}
void Put32(std::vector<u8>& out, u32 v) {
    Put16(out, static_cast<u16>(v >> 16));
    Put16(out, static_cast<u16>(v));
}
u16 Get16(const u8* p) {
    return static_cast<u16>((p[0] << 8) | p[1]);
}
u32 Get32(const u8* p) {
    return (static_cast<u32>(Get16(p)) << 16) | Get16(p + 2);
}
void PutMapped(std::vector<u8>& out, u32 addr) { // ::ffff:a.b.c.d
    out.insert(out.end(), 10, 0);
    out.insert(out.end(), 2, 0xff);
    const auto* bytes = reinterpret_cast<const u8*>(&addr);
    out.insert(out.end(), bytes, bytes + 4);
}

// A socket that only hears the router.
class Line {
public:
    explicit Line(const Endpoint& gateway) {
        Host::Error error;
        socket_ = Host::CreateSocket(AF_INET, SOCK_DGRAM, 0, &error);
        if (socket_ != Host::InvalidSocket) {
            Host::ConfigureSocket(socket_, SOCK_DGRAM);
            Host::Connect(socket_, gateway.Sockaddr(), gateway.Length());
        }
    }
    ~Line() {
        if (socket_ != Host::InvalidSocket) {
            Host::CloseSocket(socket_);
        }
    }
    // Our own address on the way to the router, network order.
    u32 Own() const {
        sockaddr_in own{};
        socklen_t len = sizeof(own);
        if (socket_ == Host::InvalidSocket ||
            getsockname(socket_, reinterpret_cast<sockaddr*>(&own), &len) != 0) {
            return 0;
        }
        return own.sin_addr.s_addr;
    }
    // Sends the question up to three times and returns the first answer that `fits`.
    std::vector<u8> Ask(std::span<const u8> question,
                        const std::function<bool(std::span<const u8>)>& fits) {
        for (const auto wait : {milliseconds(250), milliseconds(500), milliseconds(1000)}) {
            if (Host::SendTo(socket_, question.data(), question.size(), 0, nullptr, 0).error !=
                Host::Error::Ok) {
                return {};
            }
            const auto until = Host::Clock::now() + wait;
            while (Host::WaitOne(socket_, Host::Readable, wake_, until) ==
                   Host::WaitResult::Ready) {
                std::vector<u8> answer(1100);
                const auto r =
                    Host::RecvFrom(socket_, answer.data(), answer.size(), 0, nullptr, nullptr);
                if (r.error == Host::Error::ConnRefused || r.error == Host::Error::ConnReset) {
                    return {}; // nothing listens there
                }
                if (r.error != Host::Error::Ok) {
                    break;
                }
                answer.resize(static_cast<size_t>(r.value));
                if (fits(answer)) {
                    return answer;
                }
            }
        }
        return {};
    }

private:
    Host::NativeSocket socket_ = Host::InvalidSocket;
    Host::WakeHandle wake_;
};

std::optional<ForwardedPort> AskPmp(Line& line, u16 port, u16 wanted, u32 lifetime) {
    ForwardedPort result{.protocol = "NAT-PMP"};
    const u8 where[] = {0, 0};
    const auto address = line.Ask(where, [](std::span<const u8> a) {
        return a.size() >= 12 && a[0] == 0 && a[1] == Answer;
    });
    if (address.empty()) {
        return std::nullopt;
    }
    if (Get16(address.data() + 2) == 0) {
        std::memcpy(&result.external_addr, address.data() + 8, 4);
    }
    std::vector<u8> question{0, PmpMapUdp, 0, 0};
    Put16(question, port);
    Put16(question, lifetime == 0 ? 0 : wanted);
    Put32(question, lifetime);
    const auto answer = line.Ask(question, [port](std::span<const u8> a) {
        return a.size() >= 16 && a[0] == 0 && a[1] == (Answer | PmpMapUdp) &&
               Get16(a.data() + 8) == port;
    });
    if (answer.empty() || Get16(answer.data() + 2) != 0) {
        return std::nullopt;
    }
    result.external_port = Get16(answer.data() + 10);
    result.lifetime = Get32(answer.data() + 12);
    return result;
}

} // namespace

std::optional<ForwardedPort> AskToForward(const Endpoint& gateway, u16 port, u16 wanted_external,
                                          u32 lifetime, const std::array<u8, 12>& nonce) {
    Line line{gateway};
    const u32 own = line.Own();
    if (own == 0) {
        return std::nullopt;
    }
    std::vector<u8> question{PcpVersion, PcpMap, 0, 0};
    Put32(question, lifetime);
    PutMapped(question, own);
    question.insert(question.end(), nonce.begin(), nonce.end());
    question.insert(question.end(), {Udp, 0, 0, 0});
    Put16(question, port);
    Put16(question, wanted_external);
    PutMapped(question, 0);
    const auto answer = line.Ask(question, [&](std::span<const u8> a) {
        if (a.size() >= 4 && a[0] == 0) {
            return true; // it only speaks NAT-PMP, and says so in its own words
        }
        return a.size() >= PcpSize && a[0] == PcpVersion && a[1] == (Answer | PcpMap) &&
               std::equal(nonce.begin(), nonce.end(), a.begin() + 24);
    });
    if (answer.empty()) {
        return std::nullopt;
    }
    if (answer[0] == 0) {
        return AskPmp(line, port, wanted_external, lifetime);
    }
    if (answer[3] != 0) {
        return std::nullopt;
    }
    ForwardedPort result{.protocol = "PCP",
                         .external_port = Get16(answer.data() + 42),
                         .lifetime = Get32(answer.data() + 4)};
    std::memcpy(&result.external_addr, answer.data() + 56, 4);
    return result;
}

} // namespace Libraries::Net
