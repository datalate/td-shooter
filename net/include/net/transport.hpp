#pragma once

// The swap boundary between the game and the network library. Everything above
// this header (protocol, server, client) talks only to Transport; ENet is an
// implementation detail of enet_transport.cpp. A different backend (Steam
// sockets, WebRTC, ...) only has to implement this interface.

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>

namespace td::net {

using PeerId = std::uint32_t;
inline constexpr PeerId kInvalidPeer = 0xffffffffu;

enum class Channel : std::uint8_t {
    Reliable,   // ordered, guaranteed (join/leave, roster, requests)
    Unreliable, // latest-wins: older packets arriving late are dropped (inputs, snapshots)
};

struct NetEvent {
    enum class Kind : std::uint8_t { Connected, Disconnected, Packet };
    Kind kind = Kind::Packet;
    PeerId peer = kInvalidPeer;
    Channel channel = Channel::Reliable;
    std::span<const std::byte> data; // Packet only; valid until the next poll()
};

struct PeerStats {
    float rttMs = 0.0f;
    float rttVarianceMs = 0.0f;
    float lossPct = 0.0f;
};

// One endpoint: a listening server (many peers) or a client (one peer, the
// server). Not thread-safe: use each Transport from a single thread.
class Transport {
public:
    virtual ~Transport();
    // Returns the next pending event, if any. Non-blocking.
    virtual bool poll(NetEvent& out) = 0;
    virtual void send(PeerId peer, Channel channel, std::span<const std::byte> data) = 0;
    // Pushes queued packets onto the wire now (otherwise done in poll()).
    virtual void flush() = 0;
    // Graceful disconnect; a Disconnected event follows on both sides.
    virtual void disconnect(PeerId peer) = 0;
    virtual PeerStats stats(PeerId peer) const = 0;
};

// ---- ENet backend -----------------------------------------------------------
// Returns null (and fills `error`) on failure. Safe to call from several
// threads; ENet is initialised once per process.
std::unique_ptr<Transport> listenEnet(std::uint16_t port, std::size_t maxPeers, std::string* error = nullptr);
// Starts connecting; a Connected (or Disconnected on failure) event follows.
std::unique_ptr<Transport> connectEnet(std::string_view host, std::uint16_t port, std::string* error = nullptr);

// ---- In-memory backend ------------------------------------------------------
// For the single-player in-process server and for tests. Thread-safe between
// endpoints (server and clients may live on different threads). Optional link
// simulation (latency, jitter, loss on the unreliable channel).
struct LinkSim {
    float latencyMs = 0.0f; // one way
    float jitterMs = 0.0f;  // uniform extra 0..jitter, one way
    float lossPct = 0.0f;   // unreliable channel only
    std::uint64_t seed = 1;
};

class LoopbackNetwork {
public:
    // `manualClockMs`: if set, time is read from it (deterministic tests);
    // otherwise std::chrono::steady_clock is used.
    explicit LoopbackNetwork(LinkSim sim = {}, const double* manualClockMs = nullptr);
    ~LoopbackNetwork();
    LoopbackNetwork(const LoopbackNetwork&) = delete;
    LoopbackNetwork& operator=(const LoopbackNetwork&) = delete;

    std::unique_ptr<Transport> listen();  // call once
    std::unique_ptr<Transport> connect(); // a new client; the server sees Connected

    struct State;

private:
    std::shared_ptr<State> state_;
};

} // namespace td::net
