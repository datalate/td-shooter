// In-memory transport: single-player in-process server and network tests.
#include "core/rng.hpp"
#include "net/transport.hpp"

#include <chrono>
#include <limits>
#include <mutex>
#include <vector>

namespace td::net {

Transport::~Transport() = default;

namespace {

struct Packet {
    double deliverAt = 0.0;
    std::uint64_t order = 0; // FIFO tie-break
    NetEvent::Kind kind = NetEvent::Kind::Packet;
    Channel channel = Channel::Reliable;
    std::uint32_t seq = 0; // unreliable sequence (latest-wins)
    std::vector<std::byte> data;
};

struct Direction {
    std::vector<Packet> queue;
    std::uint32_t nextSeq = 1;
    std::uint32_t lastDeliveredSeq = 0;
    double lastReliableAt = 0.0;
};

struct Link {
    Direction toServer;
    Direction toClient;
    bool closed = false;
};

} // namespace

struct LoopbackNetwork::State {
    std::mutex mutex;
    LinkSim sim;
    const double* manualClock = nullptr;
    std::chrono::steady_clock::time_point epoch = std::chrono::steady_clock::now();
    Rng rng;
    std::uint64_t order = 0;
    std::vector<Link> links; // PeerId (server side) = index + 1
    std::vector<std::vector<std::byte>> pool;

    double now() const {
        if (manualClock) return *manualClock;
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - epoch).count();
    }

    // Caller holds the mutex.
    void push(Direction& dir, NetEvent::Kind kind, Channel ch, std::span<const std::byte> data) {
        const bool control = kind != NetEvent::Kind::Packet;
        if (!control && ch == Channel::Unreliable && sim.lossPct > 0.0f && rng.nextFloat() * 100.0f < sim.lossPct)
            return;
        double at = now() + static_cast<double>(sim.latencyMs) +
                    static_cast<double>(sim.jitterMs) * static_cast<double>(rng.nextFloat());
        if (control || ch == Channel::Reliable) {
            // Reliable traffic is ordered: never overtakes earlier reliable packets.
            if (at < dir.lastReliableAt) at = dir.lastReliableAt;
            dir.lastReliableAt = at;
        }
        Packet p;
        p.deliverAt = at;
        p.order = order++;
        p.kind = kind;
        p.channel = ch;
        p.seq = ch == Channel::Unreliable ? dir.nextSeq++ : 0;
        if (!pool.empty()) {
            p.data = std::move(pool.back());
            pool.pop_back();
        }
        p.data.assign(data.begin(), data.end());
        dir.queue.push_back(std::move(p));
    }

    // Caller holds the mutex. Pops the earliest due packet into `out`.
    bool pop(Direction& dir, Packet& out) {
        const double t = now();
        for (;;) {
            std::size_t best = dir.queue.size();
            for (std::size_t i = 0; i < dir.queue.size(); ++i) {
                const Packet& p = dir.queue[i];
                if (p.deliverAt > t) continue;
                if (best == dir.queue.size() || p.deliverAt < dir.queue[best].deliverAt ||
                    (p.deliverAt == dir.queue[best].deliverAt && p.order < dir.queue[best].order))
                    best = i;
            }
            if (best == dir.queue.size()) return false;
            Packet p = std::move(dir.queue[best]);
            dir.queue.erase(dir.queue.begin() + static_cast<std::ptrdiff_t>(best));
            if (p.kind == NetEvent::Kind::Packet && p.channel == Channel::Unreliable) {
                if (p.seq < dir.lastDeliveredSeq) { // stale: a newer one already arrived
                    pool.push_back(std::move(p.data));
                    continue;
                }
                dir.lastDeliveredSeq = p.seq;
            }
            if (!out.data.empty() || out.data.capacity() > 0) pool.push_back(std::move(out.data));
            out = std::move(p);
            return true;
        }
    }

    PeerStats stats() const {
        return {2.0f * sim.latencyMs + sim.jitterMs, sim.jitterMs, sim.lossPct};
    }
};

namespace {

using State = LoopbackNetwork::State;

class LoopbackServer final : public Transport {
public:
    explicit LoopbackServer(std::shared_ptr<State> s) : s_(std::move(s)) {}
    ~LoopbackServer() override {
        const std::scoped_lock lock(s_->mutex);
        for (Link& l : s_->links) {
            if (l.closed) continue;
            l.closed = true;
            s_->push(l.toClient, NetEvent::Kind::Disconnected, Channel::Reliable, {});
        }
    }

    bool poll(NetEvent& out) override {
        const std::scoped_lock lock(s_->mutex);
        // Earliest due packet across all links.
        for (std::size_t i = 0; i < s_->links.size(); ++i) {
            if (s_->pop(s_->links[i].toServer, current_)) {
                out.kind = current_.kind;
                out.peer = static_cast<PeerId>(i + 1);
                out.channel = current_.channel;
                out.data = current_.data;
                return true;
            }
        }
        return false;
    }

    void send(PeerId peer, Channel ch, std::span<const std::byte> data) override {
        const std::scoped_lock lock(s_->mutex);
        if (peer == 0 || peer > s_->links.size()) return;
        Link& l = s_->links[peer - 1];
        if (!l.closed) s_->push(l.toClient, NetEvent::Kind::Packet, ch, data);
    }

    void flush() override {}

    void disconnect(PeerId peer) override {
        const std::scoped_lock lock(s_->mutex);
        if (peer == 0 || peer > s_->links.size()) return;
        Link& l = s_->links[peer - 1];
        if (l.closed) return;
        l.closed = true;
        s_->push(l.toClient, NetEvent::Kind::Disconnected, Channel::Reliable, {});
        s_->push(l.toServer, NetEvent::Kind::Disconnected, Channel::Reliable, {});
    }

    PeerStats stats(PeerId) const override { return s_->stats(); }

private:
    std::shared_ptr<State> s_;
    Packet current_;
};

class LoopbackClient final : public Transport {
public:
    LoopbackClient(std::shared_ptr<State> s, std::size_t link) : s_(std::move(s)), link_(link) {}
    ~LoopbackClient() override { disconnect(0); }

    bool poll(NetEvent& out) override {
        const std::scoped_lock lock(s_->mutex);
        if (!s_->pop(s_->links[link_].toClient, current_)) return false;
        out.kind = current_.kind;
        out.peer = 0;
        out.channel = current_.channel;
        out.data = current_.data;
        return true;
    }

    void send(PeerId, Channel ch, std::span<const std::byte> data) override {
        const std::scoped_lock lock(s_->mutex);
        Link& l = s_->links[link_];
        if (!l.closed) s_->push(l.toServer, NetEvent::Kind::Packet, ch, data);
    }

    void flush() override {}

    void disconnect(PeerId) override {
        const std::scoped_lock lock(s_->mutex);
        Link& l = s_->links[link_];
        if (l.closed) return;
        l.closed = true;
        s_->push(l.toServer, NetEvent::Kind::Disconnected, Channel::Reliable, {});
        s_->push(l.toClient, NetEvent::Kind::Disconnected, Channel::Reliable, {});
    }

    PeerStats stats(PeerId) const override { return s_->stats(); }

private:
    std::shared_ptr<State> s_;
    std::size_t link_;
    Packet current_;
};

} // namespace

LoopbackNetwork::LoopbackNetwork(LinkSim sim, const double* manualClockMs) : state_(std::make_shared<State>()) {
    state_->sim = sim;
    state_->manualClock = manualClockMs;
    state_->rng = Rng{sim.seed};
}

LoopbackNetwork::~LoopbackNetwork() = default;

std::unique_ptr<Transport> LoopbackNetwork::listen() { return std::make_unique<LoopbackServer>(state_); }

std::unique_ptr<Transport> LoopbackNetwork::connect() {
    std::size_t link = 0;
    {
        const std::scoped_lock lock(state_->mutex);
        state_->links.emplace_back();
        link = state_->links.size() - 1;
        Link& l = state_->links[link];
        state_->push(l.toServer, NetEvent::Kind::Connected, Channel::Reliable, {});
        state_->push(l.toClient, NetEvent::Kind::Connected, Channel::Reliable, {});
    }
    return std::make_unique<LoopbackClient>(state_, link);
}

} // namespace td::net
