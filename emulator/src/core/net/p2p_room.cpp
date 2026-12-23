// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <fmt/format.h>

#include "core/net/p2p_room.h"
#include "core/net/p2p_wire.h"

namespace Core::Net::P2P {

namespace {

constexpr std::string_view Key = "PurrNet";

// SERVER_PACKET_TYPE, the first byte of what the relay itself says.
constexpr u8 OtherJoined = 0; // to the host: connections, 4 bytes each
constexpr u8 OtherLeft = 1;   // to the host: a connection
constexpr u8 FromOther = 2;   // to the host: a connection, then what it sent
constexpr u8 Joined = 3;
constexpr u8 Refused = 4;
// HOST_PACKET_TYPE.
constexpr u8 ToOne = 1;
// LiteNetLib's DeliveryMethod, for the relay's side of the way.
constexpr u8 Unreliable = 4;

// Ours, inside.
constexpr u8 Whole = 0xC0;
constexpr u8 FirstHalf = 0xC1;
constexpr u8 SecondHalf = 0xC2;
// To the host the relay puts five bytes of its own before each.
constexpr size_t MaxFrame = LiteNetClient::MaxUnreliable - 5;

bool Plain(const std::string& text) {
    return !text.empty() && text.size() <= 200 && std::ranges::all_of(text, [](char c) {
        return c > 0x20 && c < 0x7f && c != '"' && c != '\\';
    });
}

} // namespace

bool Usable(const RoomOffer& offer) {
    if (offer.relay.Family() != AF_INET || offer.relay.Port() == 0) {
        return false;
    }
    // Not this PC, nor everybody at once.
    const u8 first = reinterpret_cast<const u8*>(
        &reinterpret_cast<const sockaddr_in*>(&offer.relay.addr)->sin_addr)[0];
    return first != 0 && first != 127 && first < 224 && Plain(offer.name) && Plain(offer.secret);
}

Room::Room(const RoomOffer& offer, s64 ticks, Callbacks callbacks)
    : offer_(offer), callbacks_(std::move(callbacks)),
      connection_(offer.relay, Key, ticks,
                  {.send = callbacks_.send,
                   .connected =
                       [this] {
                           const std::string who =
                               fmt::format(R"({{"roomName":"{}","clientSecret":"{}"}})",
                                           offer_.name, offer_.secret);
                           connection_.SendReliable(
                               {reinterpret_cast<const u8*>(who.data()), who.size()}, now_);
                       },
                   .received = [this](std::span<const u8> message,
                                      bool reliable) { OnMessage(message, reliable); }}) {}

void Room::OnMessage(std::span<const u8> message, bool reliable) {
    if (!joined_ && reliable && message.size() == 1) {
        joined_ = message[0] == Joined;
        refused_ = message[0] == Refused;
        return;
    }
    if (!offer_.host) {
        if (joined_) {
            OnFrame(message, halves_);
        }
        return;
    }
    if (message.size() < 5) {
        return;
    }
    const u32 connection = Get32(message.data() + 1);
    switch (message[0]) {
    case OtherJoined:
        for (size_t at = 1; reliable && at + 4 <= message.size(); at += 4) {
            if (guests_.size() < MaxGuests) {
                guests_[Get32(message.data() + at)];
            }
        }
        break;
    case OtherLeft:
        if (reliable) {
            guests_.erase(connection);
        }
        break;
    case FromOther: {
        // It may overtake the news that they joined.
        const auto known = guests_.find(connection);
        if (known == guests_.end() && guests_.size() >= MaxGuests) {
            return;
        }
        Guest& guest = known == guests_.end() ? guests_[connection] : known->second;
        if (OnFrame(message.subspan(5), guest.halves) && !guest.known) {
            for (auto& [_, other] : guests_) {
                other.known = false;
            }
            guest.known = true;
        }
        break;
    }
    default:
        break;
    }
}

bool Room::OnFrame(std::span<const u8> frame, Halves& halves) {
    if (frame.size() < 2) {
        return false;
    }
    if (frame[0] == Whole) {
        return callbacks_.deliver(frame.subspan(1));
    }
    if ((frame[0] != FirstHalf && frame[0] != SecondHalf) || frame.size() < 4) {
        return false;
    }
    const u16 number = static_cast<u16>(frame[1] | (frame[2] << 8));
    const bool first = frame[0] == FirstHalf;
    const auto bytes = frame.subspan(3);
    const auto half = std::ranges::find(halves, number, &Half::number);
    if (half == halves.end() || half->first == first) {
        if (half != halves.end()) {
            halves.erase(half);
        } else if (halves.size() >= MaxHalves) {
            halves.pop_front(); // its other one is lost
        }
        halves.push_back({number, first, {bytes.begin(), bytes.end()}});
        return false;
    }
    std::vector<u8> whole = first ? std::vector<u8>(bytes.begin(), bytes.end()) : half->bytes;
    if (first) {
        whole.insert(whole.end(), half->bytes.begin(), half->bytes.end());
    } else {
        whole.insert(whole.end(), bytes.begin(), bytes.end());
    }
    halves.erase(half);
    return callbacks_.deliver(whole);
}

bool Room::SendFrame(std::span<const u8> frame, u32 guest) {
    std::vector<u8> message;
    message.reserve(frame.size() + 6);
    if (offer_.host) {
        message.push_back(ToOne);
        Put32(message, guest);
    }
    message.push_back(Unreliable);
    message.insert(message.end(), frame.begin(), frame.end());
    return connection_.SendUnreliable(message);
}

bool Room::Send(std::span<const u8> packet) {
    if (!Open() || packet.empty() || packet.size() > 2 * (MaxFrame - 9)) {
        return false;
    }
    // Until one of the guests has shown who they are, all of them are written to.
    std::vector<u32> to;
    for (const auto& [connection, guest] : guests_) {
        if (guest.known) {
            to = {connection};
            break;
        }
        to.push_back(connection);
    }
    if (!offer_.host) {
        to = {0};
    }
    std::vector<std::vector<u8>> frames;
    // Room for what goes before it on the way to the relay, too.
    if (packet.size() + 1 + 6 <= MaxFrame) {
        frames.push_back({Whole});
        frames[0].insert(frames[0].end(), packet.begin(), packet.end());
    } else {
        const size_t half = (packet.size() + 1) / 2;
        const u16 number = next_half_++;
        for (const u8 kind : {FirstHalf, SecondHalf}) {
            const auto part = kind == FirstHalf ? packet.first(half) : packet.subspan(half);
            frames.push_back({kind, static_cast<u8>(number), static_cast<u8>(number >> 8)});
            frames.back().insert(frames.back().end(), part.begin(), part.end());
        }
    }
    bool sent = true;
    for (const u32 guest : to) {
        for (const auto& frame : frames) {
            sent &= SendFrame(frame, guest);
        }
    }
    return sent;
}

} // namespace Core::Net::P2P
