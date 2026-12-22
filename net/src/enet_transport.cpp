// ENet backend. The only file that knows about ENet.
#include "net/transport.hpp"

#include <enet/enet.h>

#include <cstdint>
#include <cstdlib>
#include <mutex>
#include <string>
#include <vector>

namespace td::net {

namespace {

constexpr enet_uint8 kReliableChannel = 0;
constexpr enet_uint8 kUnreliableChannel = 1;
constexpr std::size_t kChannelCount = 2;
// Detect dead peers within a few seconds (ENet defaults to ~30 s).
constexpr enet_uint32 kTimeoutMinMs = 3000;
constexpr enet_uint32 kTimeoutMaxMs = 8000;

bool initEnet(std::string* error) {
    static std::once_flag once;
    static bool ok = false;
    std::call_once(once, [] {
        ok = enet_initialize() == 0;
        if (ok) std::atexit(enet_deinitialize);
    });
    if (!ok && error) *error = "enet_initialize failed";
    return ok;
}

class EnetTransport final : public Transport {
public:
    explicit EnetTransport(ENetHost* host) : host_(host) {}

    ~EnetTransport() override {
        // Best-effort goodbye so the other side doesn't have to time out.
        for (ENetPeer* p : peers_) {
            if (p) enet_peer_disconnect_now(p, 0);
        }
        releasePacket();
        enet_host_destroy(host_);
    }

    bool poll(NetEvent& out) override {
        releasePacket();
        ENetEvent ev;
        while (enet_host_service(host_, &ev, 0) > 0) {
            switch (ev.type) {
            case ENET_EVENT_TYPE_CONNECT: {
                enet_peer_timeout(ev.peer, 0, kTimeoutMinMs, kTimeoutMaxMs);
                const PeerId id = registerPeer(ev.peer);
                out = {NetEvent::Kind::Connected, id, Channel::Reliable, {}};
                return true;
            }
            case ENET_EVENT_TYPE_DISCONNECT: {
                const PeerId id = idOf(ev.peer);
                if (id == kInvalidPeer) {
                    // A client's outgoing peer that never connected: the attempt failed.
                    if (ev.peer != outgoing_) continue;
                    outgoing_ = nullptr;
                    out = {NetEvent::Kind::Disconnected, 0, Channel::Reliable, {}};
                    return true;
                }
                if (ev.peer == outgoing_) outgoing_ = nullptr;
                peers_[id] = nullptr;
                ev.peer->data = nullptr;
                out = {NetEvent::Kind::Disconnected, id, Channel::Reliable, {}};
                return true;
            }
            case ENET_EVENT_TYPE_RECEIVE: {
                const PeerId id = idOf(ev.peer);
                if (id == kInvalidPeer) {
                    enet_packet_destroy(ev.packet);
                    continue;
                }
                packet_ = ev.packet;
                out.kind = NetEvent::Kind::Packet;
                out.peer = id;
                out.channel = ev.channelID == kReliableChannel ? Channel::Reliable : Channel::Unreliable;
                out.data = {reinterpret_cast<const std::byte*>(packet_->data), packet_->dataLength};
                return true;
            }
            case ENET_EVENT_TYPE_NONE:
                break;
            }
        }
        return false;
    }

    void send(PeerId peer, Channel ch, std::span<const std::byte> data) override {
        ENetPeer* p = peerOf(peer);
        if (!p) return;
        const bool reliable = ch == Channel::Reliable;
        // Unreliable packets larger than the MTU are fragmented unreliably too
        // (ENet would otherwise send them reliably).
        const enet_uint32 flags = reliable ? ENET_PACKET_FLAG_RELIABLE : ENET_PACKET_FLAG_UNRELIABLE_FRAGMENT;
        ENetPacket* packet = enet_packet_create(data.data(), data.size(), flags);
        if (!packet) return;
        if (enet_peer_send(p, reliable ? kReliableChannel : kUnreliableChannel, packet) != 0)
            enet_packet_destroy(packet);
    }

    void flush() override { enet_host_flush(host_); }

    void disconnect(PeerId peer) override {
        if (ENetPeer* p = peerOf(peer)) enet_peer_disconnect_later(p, 0);
    }

    PeerStats stats(PeerId peer) const override {
        const ENetPeer* p = peerOf(peer);
        if (!p) return {};
        return {static_cast<float>(p->roundTripTime), static_cast<float>(p->roundTripTimeVariance),
                100.0f * static_cast<float>(p->packetLoss) / static_cast<float>(ENET_PEER_PACKET_LOSS_SCALE)};
    }

    // Client side: the peer being connected to (the server). A client host has
    // a single peer, so once connected it gets PeerId 0.
    void setOutgoing(ENetPeer* p) {
        outgoing_ = p;
        p->data = nullptr;
    }

private:
    PeerId registerPeer(ENetPeer* p) {
        PeerId id = kInvalidPeer;
        for (std::size_t i = 0; i < peers_.size(); ++i) {
            if (!peers_[i]) {
                id = static_cast<PeerId>(i);
                break;
            }
        }
        if (id == kInvalidPeer) {
            id = static_cast<PeerId>(peers_.size());
            peers_.push_back(nullptr);
        }
        peers_[id] = p;
        p->data = reinterpret_cast<void*>(static_cast<std::uintptr_t>(id) + 1);
        return id;
    }

    static PeerId idOf(const ENetPeer* p) {
        if (!p->data) return kInvalidPeer;
        return static_cast<PeerId>(reinterpret_cast<std::uintptr_t>(p->data) - 1);
    }

    ENetPeer* peerOf(PeerId id) const { return id < peers_.size() ? peers_[id] : nullptr; }

    void releasePacket() {
        if (packet_) {
            enet_packet_destroy(packet_);
            packet_ = nullptr;
        }
    }

    ENetHost* host_;
    ENetPeer* outgoing_ = nullptr;
    std::vector<ENetPeer*> peers_; // PeerId -> peer (null = free)
    ENetPacket* packet_ = nullptr; // last received, kept alive until the next poll()
};

} // namespace

std::unique_ptr<Transport> listenEnet(std::uint16_t port, std::size_t maxPeers, std::string* error) {
    if (!initEnet(error)) return nullptr;
    ENetAddress address{};
    address.host = ENET_HOST_ANY;
    address.port = port;
    ENetHost* host = enet_host_create(&address, maxPeers, kChannelCount, 0, 0);
    if (!host) {
        if (error) *error = "could not bind UDP port " + std::to_string(port);
        return nullptr;
    }
    return std::make_unique<EnetTransport>(host);
}

std::unique_ptr<Transport> connectEnet(std::string_view hostName, std::uint16_t port, std::string* error) {
    if (!initEnet(error)) return nullptr;
    ENetAddress address{};
    const std::string name(hostName);
    if (enet_address_set_host(&address, name.c_str()) != 0) {
        if (error) *error = "could not resolve " + name;
        return nullptr;
    }
    address.port = port;
    ENetHost* host = enet_host_create(nullptr, 1, kChannelCount, 0, 0);
    if (!host) {
        if (error) *error = "could not create a UDP socket";
        return nullptr;
    }
    auto transport = std::make_unique<EnetTransport>(host);
    ENetPeer* peer = enet_host_connect(host, &address, kChannelCount, 0);
    if (!peer) {
        if (error) *error = "no free peer for the connection";
        return nullptr;
    }
    transport->setOutgoing(peer);
    return transport;
}

} // namespace td::net
