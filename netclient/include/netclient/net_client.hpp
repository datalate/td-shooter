#pragma once

// Client side of the netcode, SDL-free (used by the game client, td_bots and
// tests). Handles the connection handshake, sends inputs, predicts the local
// player, reconciles with server snapshots, keeps its tick clock in sync with
// the server and interpolates everything else for rendering.
//
// Clocks (in ticks, fractional):
//   predTime   - the tick the local player is being simulated at. Runs ahead of
//                the server so inputs arrive just before the server needs them;
//                kept there by the server's inputSlack feedback (rate +-3%).
//   renderTime - remote entities are shown at the newest snapshot tick minus an
//                adaptive interpolation delay.

#include "core/player.hpp"
#include "core/tilemap.hpp"
#include "net/protocol.hpp"
#include "net/transport.hpp"
#include "netclient/prediction.hpp"
#include "netclient/view_state.hpp"

#include <array>
#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace td::netclient {

enum class ConnectionState : std::uint8_t { Connecting, Connected, Disconnected };

struct NetStats {
    float rttMs = 0.0f;
    float lossPct = 0.0f;
    float snapshotsPerSec = 0.0f;
    float interpDelayTicks = 0.0f;
    float inputSlack = 0.0f; // filtered; target ~2
    float correctionsPerSec = 0.0f;
    float maxCorrectionPx = 0.0f; // largest visible position jump in the last second
    float clockRate = 1.0f;
};

class NetClient {
public:
    // `map` must outlive the client (prediction collides against it). Its
    // contents may change between stages (Mission mode) while players are frozen.
    // `expectedMapHash` replaces map.contentHash() in the Welcome check (Mission:
    // missionHash()).
    NetClient(std::unique_ptr<net::Transport> transport, const Tilemap& map, std::string_view name,
              std::optional<std::uint64_t> expectedMapHash = std::nullopt);
    ~NetClient();
    // Called when the server's Welcome arrives, before its map hash is checked:
    // loads whatever the server plays (the map passed to the constructor may be
    // filled in here) and returns the expected hash. An error disconnects with
    // that text as the reason.
    using ContentResolver = std::function<std::expected<std::uint64_t, std::string>(const net::Welcome&)>;
    void setContentResolver(ContentResolver resolver) { resolver_ = std::move(resolver); }
    NetClient(const NetClient&) = delete;
    NetClient& operator=(const NetClient&) = delete;

    // Once per frame: network I/O, then as many prediction ticks as the synced
    // clock calls for, each using `input` (moves/aim/buttons sampled this frame).
    void update(double dtSeconds, const PlayerInput& input);
    // Ticks simulated by the last update() (0 = the input wasn't consumed yet:
    // keep latching button presses).
    std::uint32_t ticksSimulated() const noexcept { return ticksThisUpdate_; }
    // Events for audio/VFX/HUD from the last update(): the local player's
    // predicted ones immediately, everything else when renderTime reaches it.
    std::span<const Event> events() const noexcept { return events_; }

    // Fills `out` for rendering. Interpolated entities have prevPos == pos; the
    // local player and own bullets are blended with predictionAlpha().
    void buildView(ViewState& out);
    float predictionAlpha() const noexcept;

    ConnectionState state() const noexcept { return state_; }
    std::string_view disconnectReason() const noexcept { return reason_; }
    bool welcomed() const noexcept { return welcomed_; }
    const net::Welcome& welcome() const noexcept { return welcome_; }
    std::uint8_t localSlot() const noexcept { return welcome_.slot; }
    // The local player as of the newest prediction (valid once welcomed + first snapshot).
    bool hasLocalPlayer() const noexcept { return prediction_.started(); }
    const Player& localPlayer() const noexcept { return prediction_.current(); }
    std::string_view playerName(std::uint8_t slot) const noexcept;
    bool serverPaused() const noexcept;
    const NetStats& stats() const noexcept { return stats_; }
    const PlayerTuning& tuning() const noexcept { return tuning_; }
    std::uint64_t totalCorrections() const noexcept { return totalCorrections_; }
    // Largest position jump a correction ever caused while alive (px; respawns excluded).
    float largestCorrectionPx() const noexcept { return largestCorrection_; }

    void request(net::RequestKind kind, std::uint8_t arg = 0);
    void disconnect();

private:
    static constexpr std::size_t kSnapshotRing = 32;

    void receive();
    void onPacket(std::span<const std::byte> data);
    void onWelcome(const net::Welcome& w);
    void onSnapshot(std::span<const std::byte> data);
    void syncClock(const net::Snapshot& snap);
    void predictTicks(const PlayerInput& input);
    void stepOwnProjectiles();
    void sendInputs();
    void advanceRenderTime(double dt, bool paused);
    void releaseEvents();
    void updateStats(double dt);
    void reconcileLatest();
    void fail(std::string_view reason);
    bool isPredictedEvent(const Event& e) const noexcept;
    const net::Snapshot* latest() const noexcept;
    float baseInterpDelay() const noexcept;
    float targetSlack() const noexcept;

    std::unique_ptr<net::Transport> transport_;
    const Tilemap& map_;
    std::optional<std::uint64_t> expectedMapHash_;
    ContentResolver resolver_;
    PlayerTuning tuning_; // must match the server World's (both default)
    net::Name name_;

    ConnectionState state_ = ConnectionState::Connecting;
    std::string reason_;
    bool welcomed_ = false;
    bool reconcilePending_ = false;
    bool clockGuessed_ = false; // predTime_ was jumped by estimate; trust the next slack report
    net::Welcome welcome_;
    std::array<net::Name, World::kMaxPlayers> names_{};

    // Snapshots, newest at ringHead_ - 1.
    std::array<net::Snapshot, kSnapshotRing> ring_;
    std::size_t ringHead_ = 0;
    std::size_t ringCount_ = 0;
    net::Snapshot scratch_; // decode target
    Tick latestSnapTick_ = 0;
    Tick lastEventTick_ = 0;

    // Clocks.
    double predTime_ = 0.0;
    double renderTime_ = 0.0;
    double timeSinceSnapshot_ = 0.0; // seconds
    float interpDelay_ = 2.0f;
    bool starvedThisGap_ = false;
    float clockRate_ = 1.0f;
    float slackAvg_ = 2.0f;
    Tick resyncGuardTick_ = 0;

    Prediction prediction_;
    Vec2 errorOffset_{}; // visual smoothing of corrections, decays to zero
    std::vector<Projectile> ownProjectiles_;
    std::vector<Aabb> targets_; // other players/enemies as last rendered (own bullets stop on them)

    std::vector<net::SnapEvent> pending_; // server events waiting for renderTime
    std::vector<Event> events_;
    // Pickups the local player took (their PickedUp event is shown at once):
    // hidden until the render-time snapshot catches up with the tick they went.
    std::uint64_t takenMask_ = 0;
    std::array<Tick, kMaxPickups> takenTick_{};
    std::uint32_t ticksThisUpdate_ = 0;

    net::InputMsg inputMsg_;
    std::vector<std::byte> buffer_;
    std::vector<std::uint32_t> projStamp_; // id -> stamp, for matching projectiles across snapshots
    std::vector<std::uint16_t> projIndex_;
    std::uint32_t stamp_ = 0;

    NetStats stats_;
    double statsTimer_ = 0.0;
    std::uint32_t statsSnapshots_ = 0;
    std::uint32_t statsCorrections_ = 0;
    std::uint64_t totalCorrections_ = 0;
    float statsMaxCorrection_ = 0.0f;
    float largestCorrection_ = 0.0f;
};

} // namespace td::netclient
