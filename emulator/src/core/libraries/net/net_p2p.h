// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "common/types.h"

namespace Core::Net::P2P {
class Keyring;
}

namespace Libraries::Net {
void ConfigureP2P(u16 udp_port, u32 advertised_addr);
u16 StartP2P(u16 udp_port);
void StopP2P();
std::shared_ptr<Core::Net::P2P::Keyring> GetP2PKeyring();

// The other players (core/net/p2p_links.h). The title and everything here know a player by an
// address made of the account's number, which is the same on every PC and never changes; what really
// leads there is found and kept underneath. Tests: SHADPS4_P2P_RELAY_ONLY=1 leaves the relays as the
// only way.
struct P2PAddress {
    u32 addr = 0; // network order
    u16 port = 0;
    bool operator==(const P2PAddress&) const = default;
};
P2PAddress P2PAddressOf(u64 account_id);
P2PAddress GetP2POwnAddress();
void SetP2PSelf(u64 account_id);
// What the server tells of a player: the key of the two of us and addresses to try, "1.2.3.4:5" or
// "[2001:db8::1]:5".
void SetP2PContact(u64 account_id, std::span<const u8> key,
                   const std::vector<std::string>& candidates);
// The same from a server that knows neither keys nor more than one address.
void SetP2PContact(u64 account_id, u32 addr, u16 port);
bool HasP2PContact(u64 account_id);
// The players the title has a connection with or is making one: a way to each is looked for and
// kept, the others are let go.
void KeepP2PPlayers(const std::vector<P2PAddress>& players);

struct P2PPlayerState {
    bool connected = false; // a way answers
    bool relayed = false;
    bool hosted = false; // by the hosted relay
};
std::optional<P2PPlayerState> GetP2PPlayerState(P2PAddress player);

// The signaling server's UDP address, of one that has it. Network order.
void SetP2PServer(u32 addr, u16 port);

// Our address as the internet sees it: from the server's echo or a public STUN server.
void SetP2PObservedAddress(u32 addr, u16 port);
bool GetP2PObservedAddress(u32* addr, u16* port); // false when not known yet
// More addresses of ours, for the server: those at home, and what else leads here from outside.
std::vector<std::string> GetP2PHomeAddresses();
std::vector<std::string> GetP2PMoreAddresses();
// Whether a way in use stopped answering since the last call: our address may have changed.
bool TakeP2PTrouble();

// Relays the players serve from their own P2P ports. The list replaces the previous one.
struct P2PRelay {
    u64 account_id = 0;
    u32 addr = 0; // network order
    u16 port = 0;
    u32 expires = 0; // of our ticket
    std::array<u8, 16> ticket{};
};
void SetP2PRelays(const std::vector<P2PRelay>& relays);
// The relays that answer us, network order.
std::vector<std::pair<u32, u16>> GetP2PReachableRelays();
// Whether we serve one: SHADPS4_P2P_SERVE_RELAY=0 says no.
bool P2PRelayWanted();
// Serves it, to those with a ticket made with `key`; an empty one ends it.
void ServeP2PRelay(std::span<const u8> key);
// Opens our router for somebody about to use it. Network order.
void PunchP2P(u32 addr, u16 port);

// The hosted relay (core/net/p2p_room.h), for two players that nothing else brings together.
struct P2PWantedRoom {
    u64 account_id = 0;
    std::string last_room;
};
// The players a room is wanted for since the last call. Call it often.
std::vector<P2PWantedRoom> TakeP2PWantedRooms();
// The room the server opened. Looks the relay's name up, which may take a moment.
void SetP2PRoom(u64 account_id, const std::string& relay, u16 port, const std::string& room,
                const std::string& secret, bool is_host);
// The game ends: the relay need not wait for us.
void LeaveP2PRooms();

// Public STUN, for a signaling server that cannot see our UDP address itself. Call it often: it
// sends a binding request from the P2P port when one is due and returns true when an answer has
// come in, with the address the internet sees us at (network order). The server is
// stun.cloudflare.com:3478 unless SHADPS4_STUN_SERVER=host[:port] names another.
bool P2PStunStep(u32* mapped_addr, u16* mapped_port);
// The next step asks without waiting for its turn: our address may have changed.
void AskP2PStunNow();

// How the router in front of us hands out public ports, learnt by asking the STUN server on its
// second port too (53, or SHADPS4_STUN_SECOND_PORT): a router that gives each destination another
// port cannot be reached at the address we tell the peers.
enum class NatMapping { Unknown, Same, Varies };
NatMapping GetP2PNatMapping();

// Used by NP signaling/matching.
bool EnsureP2PTransport();
bool P2PTransportIsReady();
u16 GetP2PConfiguredPort(); // host order
u16 GetP2PBoundPort();      // host order, 0 when not running
// A signaling round trip to a peer, for the periodic P2P traffic report. Network order.
void NoteP2PSignalingRtt(u32 addr, u16 port, u32 rtt_us);
u32 GetP2PAdvertisedAddr(); // Network order, 0 if unknown.
u16 GetP2PAdvertisedPort();
int P2PSignalingSendTo(const void* data, u32 len, u32 dest_addr, u16 dest_port);
int P2PSignalingRecvFrom(void* buf, u32 len, u32* from_addr, u16* from_port);
int P2PControlSendTo(const void* data, u32 len, u32 dest_addr, u16 dest_port);
int P2PControlRecvFrom(void* buf, u32 len, u32* from_addr, u16* from_port);
int P2PMatching2SendTo(const void* data, u32 len, u32 dest_addr, u16 dest_port);
int P2PMatching2RecvFrom(void* buf, u32 len, u32* from_addr, u16* from_port);

} // namespace Libraries::Net
