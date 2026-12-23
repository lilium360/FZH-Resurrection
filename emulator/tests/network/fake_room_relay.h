// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

// PurrRelay as a client of its sees it, in the simulated internet's time: the server's side of
// LiteNetLib 2 and rooms with one host. tools/bench runs the real one.

#pragma once

#include <algorithm>
#include <cstring>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "core/net/p2p_endpoint.h"
#include "core/net/p2p_wire.h"

namespace NetTest {

using Core::Net::P2P::Endpoint;
using Core::Net::P2P::Get32;
using Core::Net::P2P::Get64;
using Core::Net::P2P::Put32;
using Core::Net::P2P::Put64;

class FakeRoomRelay {
public:
    using Clock = Core::Net::Host::Clock;
    std::function<void(const Endpoint& to, std::span<const u8>)> send;
    bool deaf = false;   // it hears and says nothing
    Clock::time_point mute_until{}; // the same until then
    bool merges = false; // puts what it says into one packet with a ping
    size_t largest = 0;  // unreliable message it had to carry
    int refused_size = 0;

    void AddRoom(const std::string& name) {
        rooms_[name] = {};
    }
    static std::string HostSecret(const std::string& name) {
        return "host-of-" + name;
    }
    static std::string ClientSecret(const std::string& name) {
        return "client-of-" + name;
    }
    // The number by which the host of the room knows whoever came from this address.
    u32 ConnectionOf(const Endpoint& e) const {
        const auto it = peers_.find(e);
        return it == peers_.end() ? 0 : it->second.connection;
    }
    size_t Connections() const {
        return peers_.size();
    }
    // As when the relay starts again: it knows nobody and nothing.
    void Restart() {
        peers_.clear();
        rooms_.clear();
    }

    void Receive(const Endpoint& from, std::span<const u8> packet, Clock::time_point now) {
        if (deaf || now < mute_until || packet.empty()) {
            return;
        }
        const u8 property = packet[0] & 0x1f;
        const auto it = peers_.find(from);
        if (property == 6) {
            Connect(from, packet, now);
            return;
        }
        if (property == 8) {
            const u8 ok = 14;
            send(from, {&ok, 1});
            if (it != peers_.end()) {
                Gone(from);
            }
            return;
        }
        if (it == peers_.end()) {
            const u8 unknown = 15;
            send(from, {&unknown, 1});
            return;
        }
        Peer& peer = it->second;
        peer.heard = now;
        if (property == 4) {
            std::vector<u8> pong{5, packet[1], packet[2]};
            Put64(pong, 1);
            send(from, pong);
        } else if (property == 1 && packet.size() > 4 && packet[3] == 2) {
            const u16 sequence = static_cast<u16>(packet[1] | (packet[2] << 8));
            std::vector<u8> ack{3, 0, 0, 2};
            peer.acks[(sequence % 64) / 8] |= static_cast<u8>(1u << (sequence % 8));
            ack.insert(ack.end(), peer.acks.begin(), peer.acks.end());
            send(from, ack);
            if (sequence == peer.expected) {
                ++peer.expected;
                Message(from, packet.subspan(4), now);
            }
        } else if (property == 3 && packet.size() == 13) {
            std::erase_if(peer.pending, [&](const auto& p) {
                return (packet[4 + (p.first % 64) / 8] & (1u << (p.first % 8))) != 0;
            });
        } else if (property == 0) {
            Message(from, packet.subspan(1), now);
        }
    }
    void Tick(Clock::time_point now) {
        if (deaf) {
            return;
        }
        std::vector<Endpoint> gone;
        for (auto& [endpoint, peer] : peers_) {
            if (now - peer.heard > std::chrono::seconds(20)) {
                gone.push_back(endpoint);
                continue;
            }
            if (now - peer.pinged >= std::chrono::milliseconds(900)) {
                peer.pinged = now;
                ++peer.ping;
                send(endpoint, std::vector<u8>{4, static_cast<u8>(peer.ping),
                                               static_cast<u8>(peer.ping >> 8)});
            }
            for (auto& [sequence, pending] : peer.pending) {
                if (now - pending.second >= std::chrono::milliseconds(150)) {
                    pending.second = now;
                    send(endpoint, pending.first);
                }
            }
        }
        for (const Endpoint& endpoint : gone) {
            Gone(endpoint);
        }
    }

private:
    struct Peer {
        s64 time = 0;
        u32 connection = 0;
        std::string room; // once it is in one
        Clock::time_point heard{};
        Clock::time_point pinged{};
        u16 ping = 0;
        u16 expected = 0;
        u16 next = 0;
        std::array<u8, 9> acks{};
        std::map<u16, std::pair<std::vector<u8>, Clock::time_point>> pending;
    };
    struct Room {
        std::optional<Endpoint> host;
        std::vector<Endpoint> clients;
    };

    void Connect(const Endpoint& from, std::span<const u8> packet, Clock::time_point now) {
        const size_t address = packet.size() > 18 ? packet[17] : 0;
        const std::string key = "PurrNet";
        if (Get32(packet.data() + 1) != 13 || (address != 16 && address != 28) ||
            packet.size() != 18 + address + 2 + key.size() ||
            packet[18 + address] != key.size() + 1 ||
            std::memcmp(packet.data() + 20 + address, key.data(), key.size()) != 0) {
            return;
        }
        const s64 time = static_cast<s64>(Get64(packet.data() + 5));
        Peer& peer = peers_[from];
        if (peer.connection == 0 || peer.time != time) {
            peer = Peer{.time = time, .connection = ++connections_, .heard = now, .pinged = now};
        }
        std::vector<u8> accept{7};
        Put64(accept, static_cast<u64>(time));
        accept.insert(accept.end(), {0, 0});
        Put32(accept, 0);
        send(from, accept);
    }
    void Reliable(const Endpoint& to, std::span<const u8> message, Clock::time_point now) {
        Peer& peer = peers_.at(to);
        // The library puts even a single message into a merged one.
        std::vector<u8> packet{2, static_cast<u8>(peer.next), static_cast<u8>(peer.next >> 8), 2,
                               static_cast<u8>(message.size()), 0};
        packet.insert(packet.end(), message.begin(), message.end());
        peer.pending[peer.next++] = {packet, now};
        if (merges) {
            std::vector<u8> merged{13, 3, 0, 4, 99, 0, static_cast<u8>(packet.size()), 0};
            merged.insert(merged.end(), packet.begin(), packet.end());
            send(to, merged);
        } else {
            send(to, packet);
        }
    }
    void Code(const Endpoint& to, u8 code, Clock::time_point now) {
        Reliable(to, {&code, 1}, now);
    }
    void Unreliable(const Endpoint& to, const std::vector<u8>& message) {
        largest = std::max(largest, message.size());
        if (message.size() > 1023) {
            ++refused_size; // the library throws
            return;
        }
        std::vector<u8> packet{0};
        packet.insert(packet.end(), message.begin(), message.end());
        send(to, packet);
    }
    void Announce(const Room& room, const Endpoint& client, Clock::time_point now) {
        std::vector<u8> joined{0};
        Put32(joined, peers_.at(client).connection);
        Reliable(*room.host, joined, now);
        Code(client, 3, now);
    }
    void Message(const Endpoint& from, std::span<const u8> message, Clock::time_point now) {
        Peer& peer = peers_.at(from);
        if (peer.room.empty()) {
            const std::string text(message.begin(), message.end());
            for (auto& [name, room] : rooms_) {
                if (text.find("\"roomName\":\"" + name + "\"") == std::string::npos) {
                    continue;
                }
                if (text.find(HostSecret(name)) != std::string::npos) {
                    room.host = from;
                    peer.room = name;
                    Code(from, 3, now);
                    for (const Endpoint& client : room.clients) {
                        Announce(room, client, now);
                    }
                    return;
                }
                if (text.find(ClientSecret(name)) != std::string::npos) {
                    room.clients.push_back(from);
                    peer.room = name;
                    if (room.host) {
                        Announce(room, from, now);
                    }
                    return;
                }
            }
            Code(from, 4, now);
            return;
        }
        Room& room = rooms_.at(peer.room);
        if (room.host == from) {
            if (message.size() > 6 && message[0] == 1) {
                for (const Endpoint& client : room.clients) {
                    if (peers_.at(client).connection == Get32(message.data() + 1)) {
                        Unreliable(client, {message.begin() + 6, message.end()});
                    }
                }
            }
        } else if (room.host && message.size() > 1) {
            std::vector<u8> out{2};
            Put32(out, peer.connection);
            out.insert(out.end(), message.begin() + 1, message.end());
            Unreliable(*room.host, out);
        }
    }
    void Gone(const Endpoint& who) {
        const Peer peer = peers_.at(who);
        peers_.erase(who);
        const auto it = rooms_.find(peer.room);
        if (it == rooms_.end()) {
            return;
        }
        Room& room = it->second;
        if (room.host == who) {
            for (const Endpoint& client : room.clients) {
                if (const auto other = peers_.find(client); other != peers_.end()) {
                    std::vector<u8> bye{8};
                    Put64(bye, static_cast<u64>(other->second.time));
                    send(client, bye);
                    peers_.erase(other);
                }
            }
            rooms_.erase(it);
        } else {
            std::erase(room.clients, who);
            if (room.host) {
                std::vector<u8> left{1};
                Put32(left, peer.connection);
                Reliable(*room.host, left, peer.heard);
            }
        }
    }

    std::map<Endpoint, Peer> peers_;
    std::map<std::string, Room> rooms_;
    u32 connections_ = 0;
};

} // namespace NetTest
