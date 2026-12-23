// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <bit>
#include <iterator>

#include <fmt/format.h>

#include "core/net/unreal_connection.h"

namespace Core::Net::Unreal {

namespace {

constexpr u32 MaxPacketId = 16384;
constexpr u32 MaxChannels = 10240;
constexpr u32 MaxSequence = 1024;
constexpr u32 MaxChannelType = 8;
constexpr u32 MaxBunchBits = 8192;
constexpr u8 FailureMessage = 6;
constexpr u8 LoginMessage = 5;
constexpr size_t LoginBytesShown = 24; // the player's name comes after

class BitReader {
public:
    BitReader(std::span<const u8> data, size_t bits) : data_(data), bits_(bits) {}

    bool Ok() const {
        return ok_;
    }
    bool AtEnd() const {
        return position_ >= bits_;
    }
    size_t Position() const {
        return position_;
    }
    size_t Left() const {
        return bits_ - std::min(position_, bits_);
    }
    void Seek(size_t position) {
        ok_ &= position <= bits_;
        position_ = std::min(position, bits_);
    }
    bool Bit() {
        if (position_ >= bits_) {
            ok_ = false;
            return false;
        }
        const bool set = (data_[position_ / 8] >> (position_ % 8)) & 1;
        ++position_;
        return set;
    }
    u32 Bits(u32 count) {
        u32 value = 0;
        for (u32 i = 0; i < count; ++i) {
            value |= static_cast<u32>(Bit()) << i;
        }
        return value;
    }
    // The engine's bounded integer: a bit is only written while the value can still reach it.
    u32 Below(u32 max) {
        u32 value = 0;
        for (u32 mask = 1; value + mask < max; mask *= 2) {
            if (Bit()) {
                value |= mask;
            }
        }
        return value;
    }
    void SkipPacked() {
        for (int i = 0; i < 5 && (Bits(8) & 1) != 0; ++i) {
        }
    }

private:
    std::span<const u8> data_;
    size_t bits_;
    size_t position_ = 0;
    bool ok_ = true;
};

// Bits before the last one set, which marks the end; nothing when there is none.
std::optional<size_t> WithoutEndMark(std::span<const u8> data, size_t bits) {
    while (bits > 0) {
        --bits;
        if ((data[bits / 8] >> (bits % 8)) & 1) {
            return bits;
        }
    }
    return std::nullopt;
}

// An engine string: its length with the terminator, negative for UTF-16, then the characters.
std::string ReadText(BitReader& reader) {
    const s32 length = static_cast<s32>(reader.Bits(32));
    const s64 count = length < 0 ? -static_cast<s64>(length) : length;
    if (count > 512 || static_cast<size_t>(count) * (length < 0 ? 16 : 8) > reader.Left()) {
        return {};
    }
    std::string text;
    for (s64 i = 0; i < count; ++i) {
        const u32 c = reader.Bits(length < 0 ? 16 : 8);
        if (c == 0) {
            break;
        }
        text += c >= 0x20 && c < 0x7f ? static_cast<char>(c) : '?';
    }
    return text;
}

long long Milliseconds(Clock::duration d) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(d).count();
}

std::string Ago(const std::optional<Clock::time_point>& at, Clock::time_point now) {
    return at ? fmt::format("{} ms ago", Milliseconds(now - *at)) : std::string{"never"};
}

} // namespace

Packet Parse(std::span<const u8> datagram) {
    Packet packet;
    const auto outer = WithoutEndMark(datagram, datagram.size() * 8);
    if (!outer || *outer == 0) {
        return packet;
    }
    if (datagram[0] & 1) {
        packet.valid = packet.handshake = true;
        return packet;
    }
    const auto inner = WithoutEndMark(datagram, *outer);
    if (!inner) {
        return packet;
    }
    BitReader reader{datagram, *inner};
    reader.Bit();
    packet.id = reader.Below(MaxPacketId);
    while (reader.Ok() && !reader.AtEnd()) {
        if (reader.Bit()) {
            packet.acks.push_back(reader.Below(MaxPacketId));
            if (reader.Bit()) {
                reader.Bits(8);
            }
            reader.SkipPacked();
            continue;
        }
        const bool control = reader.Bit();
        const bool open = control && reader.Bit();
        const bool close = control && reader.Bit();
        if (close) {
            reader.Bit();
        }
        reader.Bit();
        const bool reliable = reader.Bit();
        const u32 channel = reader.Below(MaxChannels);
        reader.Bits(2);
        const bool partial = reader.Bit();
        if (reliable) {
            packet.reliable.emplace_back(channel, reader.Below(MaxSequence));
        }
        const bool first = partial ? reader.Bit() : true;
        if (partial) {
            reader.Bit();
        }
        if (reliable || open) {
            reader.Below(MaxChannelType);
        }
        const u32 length = reader.Below(MaxBunchBits);
        const size_t data = reader.Position();
        if (!reader.Ok() || length > reader.Left()) {
            return {};
        }
        if (channel == 0) {
            packet.closes |= close;
            if (length >= 8 && first && !packet.message) {
                packet.message = static_cast<u8>(reader.Bits(8));
                if (*packet.message == FailureMessage && length >= 40) {
                    packet.failure = ReadText(reader);
                }
            }
        }
        reader.Seek(data + length);
    }
    if (!reader.Ok()) {
        return {};
    }
    packet.valid = true;
    return packet;
}

std::string_view MessageName(u8 message) {
    constexpr std::array<std::string_view, 18> names{
        "Hello",  "Welcome",   "Upgrade", "Challenge", "Netspeed", "Login",
        "Failure", "",         "",        "Join",      "JoinSplit", "",
        "Skip",   "Abort",     "",        "PCSwap",    "ActorChannelFailure", "DebugText"};
    return message < names.size() && !names[message].empty() ? names[message] : "message";
}

std::string_view Name(ClosedBy by) {
    switch (by) {
    case ClosedBy::Us:
        return "us";
    case ClosedBy::Peer:
        return "peer";
    default:
        return "nobody";
    }
}

void Connection::Note(bool sent, std::span<const u8> datagram, Clock::time_point now) {
    if (sent_ == 0 && received_ == 0) {
        opened_ = now;
        outgoing_ = sent;
    }
    if (sent) {
        ++sent_;
        last_sent_ = now;
    } else {
        ++received_;
        last_received_ = now;
        if (!first_received_) {
            first_received_ = now;
        }
    }
    Datagram d{.at = now,
               .sent = sent,
               .bytes = datagram.size(),
               .shown = std::min(datagram.size(), BytesShown),
               .data = {},
               .packet = Parse(datagram)};
    if (d.packet.valid && !d.packet.handshake && !established_) {
        established_ = now;
    }
    if (!sent) {
        Confirm(d.packet.acks);
    } else if (!d.packet.reliable.empty()) {
        Expect(d.packet);
    }
    if (d.packet.message == LoginMessage) {
        d.shown = std::min(d.shown, LoginBytesShown);
    }
    std::copy_n(datagram.begin(), d.shown, d.data.begin());
    if (d.packet.message) {
        (sent ? last_message_sent_ : last_message_received_) = d.packet.message;
    }
    if (!d.packet.failure.empty()) {
        failure_ = d.packet.failure;
    }
    if (d.packet.closes && closed_by_ == ClosedBy::Nobody) {
        closed_by_ = sent ? ClosedBy::Us : ClosedBy::Peer;
        closed_at_ = now;
    }
    if (recent_.size() == Remembered) {
        recent_.pop_front();
    }
    recent_.push_back(std::move(d));
}

bool Connection::Reopens(bool sent, std::span<const u8> datagram, Clock::time_point now) const {
    return sent == outgoing_ && established_ && now - *established_ > SettledAfter &&
           !datagram.empty() && (datagram[0] & 1) != 0 && Parse(datagram).handshake;
}

void Connection::Expect(const Packet& packet) {
    Bunches bunches;
    for (const auto& [number, sequence] : packet.reliable) {
        const auto known = channels_.find(number);
        Channel& channel = known == channels_.end() ? channels_[number] : known->second;
        if (known == channels_.end()) {
            channel.last = MaxSequence + sequence;
        }
        // One sent again has the number it had.
        const s64 ahead = (sequence - channel.last) & (MaxSequence - 1);
        const s64 bunch = channel.last + (ahead < MaxSequence / 2 ? ahead : ahead - MaxSequence);
        channel.last = std::max(channel.last, bunch);
        channel.unconfirmed.insert(bunch);
        bunches.emplace_back(number, bunch);
    }
    waiting_.emplace_back(packet.id, std::move(bunches));
}

u32 Connection::Unconfirmed() const {
    s64 most = 0;
    for (const auto& [_, channel] : channels_) {
        if (!channel.unconfirmed.empty()) {
            most = std::max(most, channel.last - *channel.unconfirmed.begin() + 1);
        }
    }
    return static_cast<u32>(most);
}

// The engine takes a packet that is passed over by a confirmation for lost, and sends what was in it
// again in another one.
void Connection::Confirm(const std::vector<u32>& acks) {
    const auto ahead = [](u32 a, u32 b) { // of two numbers that run round
        return static_cast<int>((a - b + MaxPacketId + MaxPacketId / 2) % MaxPacketId) -
               static_cast<int>(MaxPacketId / 2);
    };
    for (const u32 ack : acks) {
        while (!waiting_.empty() && ahead(ack, waiting_.front().first) >= 0) {
            if (waiting_.front().first == ack) {
                for (const auto& [channel, bunch] : waiting_.front().second) {
                    channels_[channel].unconfirmed.erase(bunch);
                }
            }
            waiting_.pop_front();
        }
    }
}

Clock::duration Connection::Hold(Clock::time_point now) {
    const u32 unconfirmed = Unconfirmed();
    if (!outgoing_ || closed_by_ != ClosedBy::Nobody || unconfirmed < HoldAfter ||
        (held_until_ && now - *held_until_ < SameFrame)) {
        return Clock::duration::zero();
    }
    const auto hold = unconfirmed < HoldMoreAfter ? HoldTime : HoldMoreTime;
    held_until_ = now + hold;
    return hold;
}

Clock::time_point Connection::LastUsed() const {
    return std::max({opened_, last_sent_.value_or(opened_), last_received_.value_or(opened_)});
}

std::vector<std::string> Connection::Describe(Clock::time_point now) const {
    std::vector<std::string> lines;
    std::string end = "not closed by either side";
    if (closed_by_ != ClosedBy::Nobody) {
        end = fmt::format("closed by {} {} ms after it opened, {}",
                          closed_by_ == ClosedBy::Us ? "this player's game" : "the peer's game",
                          Milliseconds(*closed_at_ - opened_), Ago(closed_at_, now));
    }
    const auto last = [](const std::optional<u8>& message) {
        return message ? fmt::format("{} ({})", MessageName(*message), *message)
                       : std::string{"none"};
    };
    lines.push_back(fmt::format(
        "{}{}; opened by {} {} ms ago; sent {} packets (last {}), received {} (last {}); last "
        "control message sent {}, received {}",
        end, failure_.empty() ? "" : fmt::format(", failure message '{}'", failure_),
        outgoing_ ? "us" : "the peer", Milliseconds(now - opened_), sent_, Ago(last_sent_, now),
        received_, Ago(last_received_, now), last(last_message_sent_),
        last(last_message_received_)));
    for (const Datagram& d : recent_) {
        std::string what;
        if (!d.packet.valid) {
            what = " unreadable";
        } else if (d.packet.handshake) {
            what = " handshake";
        }
        if (d.packet.message) {
            fmt::format_to(std::back_inserter(what), " {}", MessageName(*d.packet.message));
        }
        if (d.packet.closes) {
            what += " CLOSE";
        }
        std::string hex;
        for (size_t i = 0; i < d.shown; ++i) {
            fmt::format_to(std::back_inserter(hex), "{:02x}", d.data[i]);
        }
        lines.push_back(fmt::format("-{} ms {} {} bytes{} [{}{}]", Milliseconds(now - d.at),
                                    d.sent ? "sent" : "received", d.bytes, what, hex,
                                    d.bytes > d.shown ? "..." : ""));
    }
    return lines;
}

} // namespace Core::Net::Unreal
