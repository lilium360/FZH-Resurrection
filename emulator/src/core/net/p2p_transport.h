// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

// One UDP socket shared by P2P datagrams, P2P TCP streams and signaling.

#pragma once

#include <array>
#include <atomic>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "core/net/p2p_endpoint.h"
#include "core/net/p2p_links.h"
#include "core/net/p2p_tcp.h"

namespace Core::Net::P2P {

struct Protection {
    bool crypto = false;
    bool signature = false;
};

class Codec {
public:
    enum class Kind { Invalid, Stream, Datagram, Signaling };
    struct Decoded {
        Kind kind = Kind::Invalid;
        u16 src_vport = 0; // datagrams only
        u16 dst_vport = 0;
        std::vector<u8> payload;
    };

    virtual ~Codec() = default;
    virtual Decoded Decode(std::span<const u8> packet, const Endpoint& from) = 0;
    virtual std::vector<u8> EncodeStream(std::span<const u8> tcp_segment, const Endpoint& to,
                                         Protection protection) = 0;
    virtual std::vector<u8> EncodeDatagram(u16 src_vport, u16 dst_vport,
                                           std::span<const u8> payload, const Endpoint& to,
                                           Protection protection) = 0;
    virtual std::vector<u8> EncodeSignaling(std::span<const u8> data, const Endpoint& to) = 0;
    virtual PseudoHeader StreamPseudoHeader(const Endpoint& peer) = 0;
};

struct TransportConfig {
    TcpConfig tcp;
    // Per vport: the least a socket's receive queue holds. PS4's SO_RCVBUF is 40 KB.
    size_t datagram_queue_bytes = 40 * 1024;
    size_t signaling_queue_packets = 256;    // per channel
    size_t signaling_channels = 1;
    std::function<size_t(std::span<const u8>)> classify_signaling;
    // Told of a new way to a player, and that the way in use stopped answering, with the
    // transport's lock held: they must not call back.
    std::function<void(const std::string&)> on_route;
    std::function<void()> on_trouble;
    // Nothing goes to or comes from an address that is neither a player's nor the server's.
    bool only_players = false;
    // A second socket on the same port, for the players that can be reached over IPv6.
    bool ipv6 = false;
    // Tests: a simulated internet on this PC, which every packet goes through (test_net.h).
    std::optional<Endpoint> test_net;
    int max_backlog = 64;
    // TODO: NAT changes the addresses in the pseudo-header, so peer checksums may not
    // match. Off until tested.
    bool verify_stream_checksum = false;
};

class ReadinessFlag {
public:
    bool Valid() const {
        return wake_.Valid();
    }
    void Set(bool ready);
    Host::NativeSocket PollHandle() const {
        return wake_.PollHandle();
    }

private:
    Host::WakeHandle wake_;
    bool ready_ = false;
};

struct Readiness {
    ReadinessFlag readable; // data, EOF, error or accept
    ReadinessFlag writable; // space or error
};

struct IoResult {
    size_t bytes;
    Error error;
};

// What became of the datagrams a socket received.
struct ReceiveStats {
    size_t queue_bytes = 0; // the most the queue can hold
    size_t peak_bytes = 0;  // the most it held
    u64 dropped = 0;        // did not fit
    u64 dropped_bytes = 0;
    Clock::duration longest_wait{}; // from the arrival of a datagram to the title reading it
};

struct ConnectionKey {
    Endpoint peer;
    u16 peer_vport;
    u16 local_vport;
    bool operator<(const ConnectionKey& other) const;
};

class Transport;
struct DatagramBinding;
struct Connection;
struct ListenerState;

class DatagramSocket {
public:
    ~DatagramSocket();

    Error Bind(u16 vport); // 0 = any free vport
    Error SetPeer(const Endpoint& peer, u16 vport);
    void SetProtection(Protection protection);
    // SO_RCVBUF. Never makes the queue smaller than the transport's own size.
    void SetReceiveBuffer(size_t bytes);
    // to == nullptr sends to the SetPeer peer. extra is per-message protection.
    IoResult SendTo(std::span<const u8> data, const Endpoint* to, u16 to_vport,
                    Protection extra = {});
    IoResult RecvFrom(std::span<u8> out, bool peek, Endpoint* from, u16* from_vport);
    u32 Events() const; // Host::EventBits
    const Readiness& Handles() const {
        return *readiness_;
    }
    u16 BoundVport() const;
    u16 TransportPort() const;
    bool GetPeer(Endpoint* peer, u16* peer_vport) const;
    Protection GetProtection() const;
    // Since the socket was bound.
    ReceiveStats Stats() const;
    void Close();

private:
    friend class Transport;
    explicit DatagramSocket(std::shared_ptr<Transport> transport);
    Error BindLocked(u16 vport);

    // For reading: what the title does all the time must not wait for what the transport is doing.
    std::shared_ptr<DatagramBinding> Binding() const;

    std::shared_ptr<Transport> transport_;
    std::shared_ptr<Readiness> readiness_;
    mutable std::mutex binding_mutex_; // of the pointer; taken after the transport's
    std::shared_ptr<DatagramBinding> binding_;
    Protection protection_;
    size_t receive_buffer_ = 0;
    std::optional<std::pair<Endpoint, u16>> peer_;
};

class StreamSocket {
public:
    ~StreamSocket();

    void SetProtection(Protection protection);
    Error Bind(u16 vport);
    Error Listen(int backlog);
    Error Connect(const Endpoint& peer, u16 peer_vport);
    Error ConnectResult() const;
    std::shared_ptr<StreamSocket> Accept(Endpoint* peer, u16* peer_vport, Error* error);
    IoResult Send(std::span<const u8> data);
    IoResult Recv(std::span<u8> out, bool peek);
    Error Shutdown(int how); // 0 = read, 1 = write, 2 = both
    void Close();
    void Abort();

    u32 Events() const;
    const Readiness& Handles() const {
        return *readiness_;
    }
    std::optional<TcpState> State() const;
    bool GetPeer(Endpoint* peer, u16* peer_vport) const;
    u16 BoundVport() const;
    u16 TransportPort() const;
    Protection GetProtection() const;

private:
    friend class Transport;
    StreamSocket(std::shared_ptr<Transport> transport, std::shared_ptr<Readiness> readiness);
    Error BindLocked(u16 vport); // transport mutex held

    std::shared_ptr<Transport> transport_;
    std::shared_ptr<Readiness> readiness_;
    Protection protection_;
    u16 bound_vport_ = 0;
    bool owns_vport_ = false;
    bool read_shutdown_ = false;
    bool closed_ = false;
    std::shared_ptr<ListenerState> listener_;
    std::shared_ptr<Connection> connection_;
};

class Transport : public std::enable_shared_from_this<Transport> {
public:
    static std::shared_ptr<Transport> Create(int family, const Endpoint& bind_address,
                                             std::unique_ptr<Codec> codec,
                                             const TransportConfig& config, Error* error);
    ~Transport();

    u16 BoundPort() const {
        return bound_port_;
    }
    int Family() const {
        return family_;
    }
    bool HasIPv6() const {
        return socket6_ != Host::InvalidSocket;
    }

    std::shared_ptr<DatagramSocket> CreateDatagram();
    std::shared_ptr<StreamSocket> CreateStream();

    Error SendSignaling(std::span<const u8> data, const Endpoint& to);
    bool RecvSignaling(size_t channel, std::vector<u8>* data, Endpoint* from);

    // Packets of a service that does not speak our framing (a public STUN server): sent as
    // they are, and what that address sends back is kept apart from peer traffic. The last
    // MaxPlainPeers addresses sent to count as such.
    Error SendPlain(std::span<const u8> data, const Endpoint& to);
    bool RecvPlain(std::vector<u8>* data);

    void SetOutgoingLossForTesting(double probability);
    // Every outgoing packet leaves `delay` plus up to `jitter` later, as over a distant link.
    void SetOutgoingDelayForTesting(Clock::duration delay, Clock::duration jitter);

    // The ways to the other players (p2p_links.h). A player's address is VirtualAddress(id).
    void SetSelf(PlayerId id);
    void SetContact(const Contact& contact);
    bool HasContact(PlayerId id) const;
    void OpenPlayer(PlayerId id);
    void ClosePlayer(PlayerId id);
    std::optional<Links::State> PlayerState(PlayerId id) const;
    void SetRelays(const std::vector<RelayOffer>& relays);
    std::vector<PlayerId> ReachableRelays() const;
    // Makes this socket a relay for other players, who show tickets made with this key.
    void ServeRelay(const std::optional<SecretKey>& key);
    void Punch(const Endpoint& to);
    // The rooms on the hosted relay: see Links.
    std::vector<Links::WantedRoom> TakeWantedRooms();
    void SetRoom(PlayerId id, const RoomOffer& offer);
    void LeaveRooms();
    void SetRelayOnlyForTesting(bool on);
    // A service that speaks our framing from its real address: the signaling server.
    void SetServer(const std::optional<Endpoint>& server);

    // A signaling round trip to a peer, shown in the periodic traffic report.
    void NoteSignalingRtt(const Endpoint& peer, Clock::duration rtt);

private:
    friend class DatagramSocket;
    friend class StreamSocket;

    Transport(int family, std::unique_ptr<Codec> codec, const TransportConfig& config);

    void ThreadMain();
    void ThreadMain6();
    void OpenIPv6(bool loopback);
    void ReceiveAll(Host::NativeSocket socket, Clock::time_point now,
                    const std::function<void(std::span<const u8>, const Endpoint&)>& take);
    // The socket of a room on the hosted relay, with a thread that waits on it.
    struct RoomSocket {
        Host::NativeSocket socket = Host::InvalidSocket;
        Endpoint relay;
        Host::WakeHandle wake;
        std::atomic<bool> stop{false};
        std::thread thread;
        ~RoomSocket();
    };
    void OpenRoom(PlayerId id, const Endpoint& relay);
    void RoomMain(PlayerId id, RoomSocket& room);
    void SendRoom(PlayerId id, std::span<const u8> packet);
    void CloseRoom(PlayerId id);
    void KickLinks();
    void OnReceive(std::span<const u8> packet, const Endpoint& from, Clock::time_point now);
    Error SendDirect(std::span<const u8> packet, const Endpoint& to);
    Error SendNow(std::span<const u8> packet, const Endpoint& to);
    Error SendFrom(Host::NativeSocket socket, std::span<const u8> packet, const Endpoint& to);
    void SendDelayed(Clock::time_point now);
    void HandlePacket(std::span<const u8> packet, const Endpoint& from, Clock::time_point now);
    void HandleStreamSegment(std::span<const u8> bytes, const Endpoint& from,
                             Clock::time_point now);
    void HandleDatagram(Codec::Decoded& decoded, const Endpoint& from, Clock::time_point now);
    void RunTimers(Clock::time_point now);
    std::optional<Clock::time_point> EarliestDeadline() const;

    // Game traffic (streams and datagrams) per peer since the last report.
    struct PeerTraffic {
        u64 sent_packets = 0;
        u64 sent_bytes = 0;
        u64 received_packets = 0;
        u64 received_bytes = 0;
        u64 dropped = 0; // datagrams dropped because the game did not read them in time
        u64 retransmissions = 0;
        std::optional<Clock::time_point> last_received; // kept across reports
        Clock::duration longest_gap{};
        Clock::duration rtt_total{};
        Clock::duration rtt_max{};
        u32 rtt_samples = 0;
    };
    PeerTraffic& Traffic(const Endpoint& peer, Clock::time_point now);
    void CountReceived(const Endpoint& from, size_t bytes, Clock::time_point now);
    void CountSent(const Endpoint& to, size_t bytes);
    void ReportTraffic(Clock::time_point now);
    void ReportQueues(Clock::time_point now, const std::string& time);
    std::string RouteName(const Endpoint& peer) const;

    std::shared_ptr<Connection> NewConnection(const ConnectionKey& key, Protection protection,
                                              std::shared_ptr<Readiness> readiness);
    void Update(const std::shared_ptr<Connection>& connection);
    void Reschedule(const Connection& connection);
    // `busy`: the title's own traffic rather than signaling.
    Error SendPacket(std::span<const u8> packet, const Endpoint& to, bool busy = true);
    u16 AllocateVport(bool stream);
    u32 NewIss();

    const int family_;
    std::unique_ptr<Codec> codec_;
    const TransportConfig config_;
    Host::NativeSocket socket_ = Host::InvalidSocket;
    Host::NativeSocket socket6_ = Host::InvalidSocket;
    Endpoint bound_address_;
    u16 bound_port_ = 0;

    mutable std::mutex mutex_;
    std::map<u16, std::shared_ptr<DatagramBinding>> datagram_bindings_;
    std::map<u16, std::shared_ptr<ListenerState>> listeners_;
    std::map<ConnectionKey, std::shared_ptr<Connection>> connections_;
    std::map<u16, int> stream_vports_in_use_;
    std::vector<std::deque<std::pair<std::vector<u8>, Endpoint>>> signaling_;
    std::vector<Endpoint> plain_peers_;
    std::deque<std::vector<u8>> plain_;
    u16 next_stream_port_ = 49152;    // 49152-65535
    u16 next_datagram_vport_ = 32768; // 32768-49999
    u64 iss_state_;
    double loss_for_testing_ = 0.0;
    u64 loss_rng_ = 0x9e3779b97f4a7c15ull;
    struct DelayedPacket {
        Clock::time_point due;
        std::vector<u8> packet;
        Endpoint to;
    };
    Clock::duration delay_for_testing_{};
    Clock::duration jitter_for_testing_{};
    std::deque<DelayedPacket> delayed_; // by due time

    Links links_;
    std::map<PlayerId, std::unique_ptr<RoomSocket>> rooms_;
    std::vector<std::unique_ptr<RoomSocket>> closed_rooms_; // their threads are still to end
    std::optional<Endpoint> server_;
    Clock::time_point links_due_ = Clock::time_point::min();

    std::map<Endpoint, PeerTraffic> traffic_; // empty while no game traffic flows
    Clock::time_point traffic_since_{};
    Clock::time_point traffic_report_{};
    // Datagrams no socket could take since the last report, by port: none is bound to it, or the
    // one bound is connected to another peer.
    std::map<u16, u64> unbound_;
    std::map<u16, u64> foreign_;
    u64 signaling_dropped_ = 0;

    std::thread thread_;
    std::thread thread6_;
    std::atomic<bool> stop_{false};
    Host::WakeHandle kick_;
    Host::WakeHandle kick6_;
    Clock::time_point sleeping_until_ = Clock::time_point::min();
    std::vector<u8> receive_buffer_;
};

} // namespace Core::Net::P2P
