#pragma once

// Authoritative game server: owns the World, talks to clients through a
// Transport (ENet for dedicated servers, loopback for single player). SDL-free.

#include "core/mission.hpp"
#include "core/world.hpp"
#include "net/protocol.hpp"
#include "net/transport.hpp"

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace td::server {

struct ServerConfig {
    MatchRules rules;
    std::uint64_t seed = 1;
    std::size_t maxPlayers = World::kMaxPlayers;
    std::uint8_t snapshotInterval = 2; // ticks between snapshots (2 = 30 Hz)
    std::string mapName = "arena";
    // Single player: honour Pause/Resume/God (and Waves Restart) requests, one client.
    bool allowRequests = false;
    // Mission mode: overrides rules.mode and the map (stage maps come from the
    // def); Welcome carries missionHash() and mapName should be the mission id.
    std::optional<MissionDef> mission;
    std::function<void(std::string_view)> log; // optional
};

class GameServer {
public:
    GameServer(net::Transport& transport, Tilemap map, ServerConfig config);

    // One fixed 60 Hz step: receive, simulate, send. Call at kTickRate
    // (run() does), or manually in tests.
    void tick();
    // Real-time loop until `stop` becomes true. (Not std::stop_token: Apple's
    // libc++ still hides it, and std::jthread, behind -fexperimental-library.)
    void run(const std::atomic<bool>& stop);

    const World& world() const noexcept { return world_; }
    std::size_t playerCount() const noexcept;
    bool paused() const noexcept { return paused_; }

    static constexpr std::size_t kInputRing = 64;
    static constexpr std::size_t kEventHistory = 1024;
    static constexpr Tick kMaxEventAge = kTickRate; // never resend events older than this

private:
    struct Session {
        bool used = false;
        bool joined = false; // Hello accepted, has a player slot
        net::PeerId peer = net::kInvalidPeer;
        std::uint8_t slot = 0;
        net::Name name;
        std::uint32_t connectedFrame = 0;
        std::array<PlayerInput, kInputRing> inputs{};
        std::array<Tick, kInputRing> inputTicks{}; // which tick each ring entry holds
        Tick newestInput = 0;
        bool hasInput = false;
        PlayerInput last; // repeated (without Fire/Reload) when an input is missing
        Tick ackSnapshot = 0;
        // Lag compensation: how many ticks behind its newest input the client renders
        // others; 0 = unknown.
        Tick viewLag = 0;
    };

    void receive();
    void onConnected(net::PeerId peer);
    void onDisconnected(net::PeerId peer);
    void onPacket(Session& s, std::span<const std::byte> data);
    void onHello(Session& s, const net::Hello& hello);
    void onInput(Session& s, const net::InputMsg& msg);
    void onRequest(const Session& s, const net::Request& req);
    void gatherInputs();
    void recordEvents();
    void sendSnapshots();
    void sendReliable(const Session& s);
    void broadcastReliable(const Session* except);
    Session* sessionFor(net::PeerId peer) noexcept;
    void log(std::string_view msg) const;

    net::Transport& transport_;
    ServerConfig config_;
    World world_;
    std::uint64_t mapHash_ = 0;
    bool paused_ = false;
    bool missionFailed_ = false; // for the log
    std::uint32_t frame_ = 0; // server loop iterations (advances while paused)

    std::vector<Session> sessions_;
    std::array<PlayerInput, World::kMaxPlayers> stepInputs_{};

    // Ring of recent events, stamped with the snapshot tick they first appear in.
    std::vector<net::SnapEvent> eventHistory_;
    std::size_t eventHead_ = 0;  // next write position
    std::size_t eventCount_ = 0;

    net::Snapshot snapshot_; // reused
    std::vector<std::byte> buffer_;
};

} // namespace td::server
