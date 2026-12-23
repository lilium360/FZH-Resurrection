// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <cstring>

#include "core/net/lite_net.h"
#include "core/net/p2p_wire.h"

namespace Core::Net {

using P2P::Get32;
using P2P::Get64;
using P2P::Put32;
using P2P::Put64;
using std::chrono::milliseconds;
using std::chrono::seconds;

namespace {

// PacketProperty: the low five bits of a packet's first byte. The next two number the connection, the
// last one marks a fragment.
constexpr u8 Unreliable = 0;
constexpr u8 Channeled = 1;
constexpr u8 ReliableMerged = 2;
constexpr u8 Ack = 3;
constexpr u8 Ping = 4;
constexpr u8 Pong = 5;
constexpr u8 ConnectRequest = 6;
constexpr u8 ConnectAccept = 7;
constexpr u8 Bye = 8;
constexpr u8 MtuCheck = 10;
constexpr u8 MtuOk = 11;
constexpr u8 Merged = 13;
constexpr u8 ByeOk = 14;
constexpr u8 PeerNotFound = 15;
constexpr u8 InvalidProtocol = 16;
constexpr u8 Fragment = 0x80;

constexpr u32 Protocol = 13;
constexpr u8 ReliableOrdered = 2; // the channel
constexpr size_t ChannelHeader = 4;
constexpr u16 Window = 64;
constexpr u16 Sequences = 32768;

constexpr auto RequestInterval = milliseconds(400);
constexpr int MaxRequests = 12;
constexpr auto PingInterval = seconds(1);
constexpr auto ResendInterval = milliseconds(300);
constexpr auto SilentFor = milliseconds(3500); // the server pings every 900 ms

u16 Get16(const u8* bytes) {
    return static_cast<u16>(bytes[0] | (bytes[1] << 8));
}
void Put16(std::vector<u8>& out, u16 value) {
    P2P::PutNumber(out, value);
}
// How far `a` is ahead of `b`, both running round.
int Ahead(u16 a, u16 b) {
    return (a - b + Sequences + Sequences / 2) % Sequences - Sequences / 2;
}

} // namespace

LiteNetClient::LiteNetClient(const P2P::Endpoint& server, std::string_view key, s64 ticks,
                             Callbacks callbacks)
    : callbacks_(std::move(callbacks)), ticks_(ticks) {
    request_.push_back(ConnectRequest);
    Put32(request_, Protocol);
    Put64(request_, static_cast<u64>(ticks_));
    Put32(request_, 0); // our number for the server
    // The server's address, for two peers that call each other at once: it only looks at the size.
    const size_t size = server.Family() == AF_INET6 ? 28 : 16;
    request_.push_back(static_cast<u8>(size));
    const auto* address = reinterpret_cast<const u8*>(&server.addr);
    request_.insert(request_.end(), address, address + size);
    Put16(request_, static_cast<u16>(key.size() + 1));
    request_.insert(request_.end(), key.begin(), key.end());
}

void LiteNetClient::Close(std::string reason) {
    if (state_ != State::Closed) {
        state_ = State::Closed;
        reason_ = std::move(reason);
    }
}

LiteNetClient::Clock::time_point LiteNetClient::Tick(Clock::time_point now) {
    switch (state_) {
    case State::Connecting:
        if (!asked_ || now - *asked_ >= RequestInterval) {
            if (attempts_ == MaxRequests) {
                Close("no answer");
                break;
            }
            ++attempts_;
            asked_ = now;
            callbacks_.send(request_);
        }
        return *asked_ + RequestInterval;
    case State::Connected: {
        if (now - *heard_ >= SilentFor) {
            Close("it fell silent");
            break;
        }
        if (!pinged_ || now - *pinged_ >= PingInterval) {
            pinged_ = now;
            std::vector<u8> packet{Head(Ping)};
            Put16(packet, ++ping_);
            callbacks_.send(packet);
        }
        auto next = std::min(*pinged_ + PingInterval, *heard_ + SilentFor);
        for (auto& [sequence, pending] : pending_) {
            if (!pending.sent || now - *pending.sent >= ResendInterval) {
                pending.sent = now;
                callbacks_.send(pending.packet);
            }
            next = std::min(next, *pending.sent + ResendInterval);
        }
        return next;
    }
    case State::Closed:
        break;
    }
    return now + seconds(1);
}

bool LiteNetClient::SendUnreliable(std::span<const u8> message) {
    if (state_ != State::Connected || message.empty() || message.size() > MaxUnreliable) {
        return false;
    }
    std::vector<u8> packet{Head(Unreliable)};
    packet.insert(packet.end(), message.begin(), message.end());
    callbacks_.send(packet);
    return true;
}

void LiteNetClient::SendReliable(std::span<const u8> message, Clock::time_point now) {
    if (state_ != State::Connected || pending_.size() >= Window ||
        message.size() > MaxPacket - ChannelHeader) {
        return;
    }
    Pending pending;
    pending.packet.push_back(Head(Channeled));
    Put16(pending.packet, next_);
    pending.packet.push_back(ReliableOrdered);
    pending.packet.insert(pending.packet.end(), message.begin(), message.end());
    pending.sent = now;
    callbacks_.send(pending.packet);
    pending_[next_] = std::move(pending);
    next_ = (next_ + 1) % Sequences;
}

void LiteNetClient::Disconnect() {
    if (state_ == State::Connected) {
        std::vector<u8> packet{Head(Bye)};
        Put64(packet, static_cast<u64>(ticks_));
        callbacks_.send(packet);
    }
    Close("we left");
}

void LiteNetClient::Receive(std::span<const u8> packet, Clock::time_point now) {
    if (state_ != State::Closed) {
        Handle(packet, now, 0);
    }
}

void LiteNetClient::Handle(std::span<const u8> packet, Clock::time_point now, int depth) {
    if (packet.empty()) {
        return;
    }
    const u8 property = packet[0] & 0x1f;
    if (property == ConnectAccept) {
        if (state_ == State::Connecting && packet.size() == 15 &&
            Get64(packet.data() + 1) == static_cast<u64>(ticks_) && packet[9] < 4) {
            connection_ = packet[9];
            state_ = State::Connected;
            heard_ = now;
            callbacks_.connected();
        }
        return;
    }
    if (property == InvalidProtocol) {
        Close("it speaks another version of the protocol");
        return;
    }
    if (property == Bye) {
        if (packet.size() >= 9 && Get64(packet.data() + 1) == static_cast<u64>(ticks_)) {
            const u8 answer = ByeOk;
            callbacks_.send({&answer, 1});
            Close(state_ == State::Connecting ? "it refused the connection" : "it ended the connection");
        }
        return;
    }
    if (state_ != State::Connected) {
        return;
    }
    if (property == PeerNotFound) {
        Close("it does not know us any more");
        return;
    }
    if (((packet[0] >> 5) & 3) != connection_) {
        return;
    }
    heard_ = now;
    switch (property) {
    case Unreliable:
        if (packet.size() > 1) {
            callbacks_.received(packet.subspan(1), false);
        }
        break;
    case Channeled:
    case ReliableMerged:
        HandleReliable(packet);
        break;
    case Ack:
        HandleAck(packet);
        break;
    case Ping:
        if (packet.size() == 3) {
            std::vector<u8> pong{Head(Pong), packet[1], packet[2]};
            Put64(pong, 0); // our time: only for its own information
            callbacks_.send(pong);
        }
        break;
    case MtuCheck: {
        std::vector<u8> ok(packet.begin(), packet.end());
        ok[0] = Head(MtuOk);
        callbacks_.send(ok);
        break;
    }
    case Merged:
        for (size_t at = 1; depth == 0 && at + 2 <= packet.size() && state_ == State::Connected;) {
            const size_t size = Get16(packet.data() + at);
            at += 2;
            if (size == 0 || at + size > packet.size()) {
                break;
            }
            Handle(packet.subspan(at, size), now, 1);
            at += size;
        }
        break;
    default:
        break;
    }
}

// The window moves on only when something newer than all of it arrives, as in the library: the bit of
// a sequence is always at the same place of the bitmap.
void LiteNetClient::HandleReliable(std::span<const u8> packet) {
    if (packet.size() <= ChannelHeader || packet[3] != ReliableOrdered) {
        return;
    }
    const u16 sequence = Get16(packet.data() + 1) & (Sequences - 1);
    const int ahead = Ahead(sequence, window_start_);
    if (ahead < 0 || ahead >= Window * 2 || Ahead(sequence, expected_) > Window) {
        return;
    }
    while (Ahead(sequence, window_start_) >= Window) {
        const u16 gone = window_start_ % Window;
        acks_[gone / 8] &= static_cast<u8>(~(1u << (gone % 8)));
        window_start_ = (window_start_ + 1) % Sequences;
    }
    const u16 bit = sequence % Window;
    const u8 mask = static_cast<u8>(1u << (bit % 8));
    const bool seen = (acks_[bit / 8] & mask) != 0;
    acks_[bit / 8] |= mask;
    SendAck();
    if (seen) {
        return;
    }
    early_[sequence].assign(packet.begin(), packet.end());
    for (auto it = early_.find(expected_); it != early_.end(); it = early_.find(expected_)) {
        const std::vector<u8> next = std::move(it->second);
        early_.erase(it);
        expected_ = (expected_ + 1) % Sequences;
        DeliverReliable(next);
        if (state_ != State::Connected) {
            return;
        }
    }
}

void LiteNetClient::DeliverReliable(std::span<const u8> packet) {
    if (packet[0] & Fragment) {
        return; // nothing a relay has to say is that long
    }
    const auto body = packet.subspan(ChannelHeader);
    if ((packet[0] & 0x1f) == Channeled) {
        callbacks_.received(body, true);
        return;
    }
    for (size_t at = 0; at + 2 <= body.size() && state_ == State::Connected;) {
        const size_t size = Get16(body.data() + at);
        at += 2;
        if (size == 0 || at + size > body.size()) {
            break;
        }
        callbacks_.received(body.subspan(at, size), true);
        at += size;
    }
}

void LiteNetClient::SendAck() {
    std::vector<u8> packet{Head(Ack)};
    Put16(packet, window_start_);
    packet.push_back(ReliableOrdered);
    packet.insert(packet.end(), acks_.begin(), acks_.end());
    callbacks_.send(packet);
}

void LiteNetClient::HandleAck(std::span<const u8> packet) {
    if (packet.size() != ChannelHeader + acks_.size() || packet[3] != ReliableOrdered) {
        return;
    }
    const u16 start = Get16(packet.data() + 1);
    std::erase_if(pending_, [&](const auto& entry) {
        const int ahead = Ahead(entry.first, start);
        const u16 bit = entry.first % Window;
        return ahead < 0 ||
               (ahead < Window && (packet[ChannelHeader + bit / 8] & (1u << (bit % 8))) != 0);
    });
}

} // namespace Core::Net
