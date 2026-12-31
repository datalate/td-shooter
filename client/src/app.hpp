#pragma once

#include "address.hpp"
#include "audio.hpp"
#include "core/world.hpp"
#include "game_server.hpp"
#include "gpu/display_link.hpp"
#include "gpu/gpu_device.hpp"
#include "gpu/renderer.hpp"
#include "gpu/vblank_clock.hpp"
#include "hud.hpp"
#include "input_mapper.hpp"
#include "mapio/mission.hpp"
#include "mapio/tiled.hpp"
#include "menu.hpp"
#include "net/transport.hpp"
#include "netclient/net_client.hpp"
#include "netclient/view_state.hpp"
#include "shop.hpp"
#include "vfx.hpp"
#include "visibility.hpp"
#include "weapon_wheel.hpp"

#include <SDL3/SDL.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace td {

// Runs GameServer::run() on its own thread; stops and joins on destruction
// (what std::jthread would do, but that is still experimental in Apple's libc++).
class ServerThread {
public:
    ServerThread() = default;
    ServerThread(const ServerThread&) = delete;
    ServerThread& operator=(const ServerThread&) = delete;
    ~ServerThread() { stop(); }

    void start(server::GameServer& server) {
        stop();
        stop_.store(false, std::memory_order_relaxed);
        thread_ = std::thread([&server, this] { server.run(stop_); });
    }
    void stop() {
        if (!thread_.joinable()) return;
        stop_.store(true, std::memory_order_relaxed);
        thread_.join();
    }

private:
    std::atomic<bool> stop_{false};
    std::thread thread_;
};

// Resolves a host name and opens an ENet connection on a worker thread, so a
// slow or failing DNS lookup never freezes the window.
class ConnectJob {
public:
    explicit ConnectJob(Endpoint endpoint);
    ConnectJob(const ConnectJob&) = delete;
    ConnectJob& operator=(const ConnectJob&) = delete;
    ~ConnectJob() { thread_.join(); }

    const Endpoint& endpoint() const noexcept { return endpoint_; }
    bool done() const noexcept { return done_.load(std::memory_order_acquire); }
    // Valid once done(): the transport (null on failure) and the error.
    std::unique_ptr<net::Transport> takeTransport() noexcept { return std::move(transport_); }
    const std::string& error() const noexcept { return error_; }

private:
    Endpoint endpoint_;
    std::unique_ptr<net::Transport> transport_;
    std::string error_;
    std::atomic<bool> done_{false};
    std::thread thread_; // last: starts after the members it writes exist
};

// The game client. Opens on the main menu (single player or multiplayer).
// Always plays through the netcode: single player runs an in-process GameServer
// (Waves) on its own thread over an in-memory loopback; multiplayer (or
// `--connect host[:port]`, which skips the menu) joins a server over ENet.
class App {
public:
    ~App();
    bool init(int argc, char* argv[]);
    SDL_AppResult handleEvent(const SDL_Event& event);
    SDL_AppResult iterate();

private:
    // Menu: main menu over the panning map. Connecting: resolving the server's
    // address (the ENet handshake itself is part of Game: "CONNECTING..." HUD).
    enum class Mode : std::uint8_t { Menu, Connecting, Game };

    bool parseArgs(int argc, char* argv[]);
    void loadMap();
    void loadMissions();
    void startSinglePlayer();
    void startMission(std::size_t index);
    bool loadMission(std::size_t index);
    std::expected<std::uint64_t, std::string> loadServerContent(const net::Welcome& w);
    bool inMission() const noexcept { return mission_.has_value(); }
    bool inCoop() const noexcept { return online_ && inMission(); }
    bool inShop() const noexcept;
    void syncMissionState();
    void updateCursor();
    void startOnline(const Endpoint& endpoint);
    void pollConnect();
    void enterGame(std::unique_ptr<net::Transport> transport, std::optional<std::uint64_t> mapHash = std::nullopt);
    void panCamera();
    void endSession();
    void returnToMenu(Menu::Screen screen, std::string_view error = {});
    SDL_AppResult handleGameEvent(const SDL_Event& event);
    void iterateMenu(double frameSeconds);
    void drawConnecting(Vec2 viewSize);
    void startLocalServer(std::optional<MissionDef> mission = std::nullopt);
    void onRestarted();
    void handleSimEvent(const Event& e);
    void cycleWeapon(int step) noexcept;
    bool ownsWeapon(std::size_t w) const noexcept;
    Vec2 mouseVirtual() const noexcept;
    Vec2 listenerPos() const noexcept;
    void updateViewedPlayer(float dt);
    const Player* viewedPlayer() const noexcept; // the living player on screen, or nullptr
    bool spectating() const noexcept { return viewedPlayer() != nullptr && viewSlot_ != view_.localSlot; }
    void cycleSpectated(int step) noexcept;

    void buildFrame(const SampledInput& in, float alpha, float frameDt);
    void updateFog(Vec2 eyePos, float aim, bool hasEyes);
    void drawTiles();
    void drawEntities(const SampledInput& in, float alpha, float frameDt);
    void drawProjectiles(float alpha);
    void drawCrosshair(const SampledInput& in);
    void drawDebugOverlay();
    void updateFrameStats(double frameSeconds, double cpuSeconds);
    // Records one iterate(): t0 start, t1 after beginFrame, t2 after events,
    // t3 end. Also feeds updateFrameStats.
    void paceFrame() noexcept;
    void recordFrame(double frameSeconds, std::uint64_t t0, std::uint64_t t1, std::uint64_t t2, std::uint64_t t3);
    // Applies a vsync change from the options menu. Swapchain parameters may only
    // change between frames (not while beginFrame() holds a swapchain image).
    void applyPendingVsync();
    // Fullscreen on/off, keeping the options toggle in step (F11 flips it too).
    void setFullscreen(bool on);
    // Pumps the OS events once and hands each to handleEvent().
    SDL_AppResult pumpEvents();
    // renderer_.render(), then applyPendingVsync().
    void submitFrame();

    gpu::GpuDevice gpu_;
    gpu::DisplayLink displayLink_; // after gpu_: stopped before the window goes
    gpu::Renderer renderer_;
    InputMapper inputMapper_;
    Audio audio_;
    Hud hud_;
    Vfx vfx_;
    Visibility visibility_;

    mapio::MapData map_; // must outlive net_ (prediction collides against it)

    Mode mode_ = Mode::Menu;
    Menu menu_;
    std::vector<mapio::MissionInfo> missions_; // assets/missions.json

    // Current mission (single player): the def (for the shop) and the stage maps.
    // map_ is copy-assigned from maps[stage] when the stage changes.
    std::optional<mapio::LoadedMission> mission_;
    std::size_t missionIndex_ = 0;
    static constexpr std::uint32_t kNoStage = 0xffffffffu;
    std::uint32_t shownStage_ = kNoStage; // stage whose map (+ random pickups) is in map_
    bool missionSaved_ = false; // completion recorded in the prefs file
    Shop shop_;
    bool cursorVisible_ = true;
    float menuTime_ = 0.0f; // drives the background pan

    // Launch options.
    std::optional<Endpoint> cliConnect_; // --connect: skip the menu
    std::string cliName_;                // --name

    // Current session.
    bool online_ = false;
    Endpoint endpoint_;
    std::unique_ptr<ConnectJob> connectJob_;
    // Cancelled lookups still running; joined once done (or on exit).
    std::vector<std::unique_ptr<ConnectJob>> abandonedJobs_;

    // Single player: in-process server. The thread is declared last of the
    // three so it is joined before the server and its transport go away.
    std::unique_ptr<net::LoopbackNetwork> loopback_;
    std::unique_ptr<net::Transport> serverTransport_;
    std::unique_ptr<server::GameServer> localServer_;
    ServerThread serverThread_;

    std::unique_ptr<netclient::NetClient> net_;
    netclient::ViewState view_;
    std::uint8_t latchedButtons_ = 0; // presses not yet consumed by a sim tick
    // The trigger is ignored until the mouse button is released after a menu /
    // shop / pause click, so the click that starts a stage doesn't also fire.
    bool fireBlocked_ = true;
    std::uint8_t selectedWeapon_ = 0; // WeaponType sent with every input (wheel / number keys)
    bool hadLocal_ = false;
    bool wasGameOver_ = false;
    std::uint8_t viewSlot_ = kNoSlot; // whose eyes we see through (ourselves, or a co-op teammate)
    float deathBeat_ = 0.0f;          // seconds left on our own body before spectating
    bool paused_ = false; // single player: game paused; online: menu open (game keeps running)

    Vec2 cameraBase_{}; // camera position before screen shake is applied
    struct {
        float aimAngle = 0.0f;
        Vec2 mouseWorld{};
    } pausedAim_; // last unpaused aim, held while paused

    // Y-sorted entity draws, reused every frame.
    struct SortedDraw {
        float y;
        std::uint32_t order; // stable tie-break so overlapping sprites never flicker
        gpu::SpriteDraw draw;
    };
    std::vector<SortedDraw> sorted_;
    // Seconds since each enemy slot (re)spawned, for the fade-in.
    std::array<float, World::kMaxEnemies> enemyAge_{};
    // Seconds left of each player's melee strike animation (sprite shoved along the aim).
    std::array<float, World::kMaxPlayers> meleeAnim_{};
    // Opacity of the overlays floating above entities (name tags, "?"/"!"),
    // faded toward whether the entity itself is in line of sight.
    std::array<float, World::kMaxPlayers> playerTagAlpha_{};
    std::array<float, World::kMaxEnemies> enemyTagAlpha_{};

    std::uint64_t lastCounter_ = 0;
    double perfFreq_ = 1.0;
    bool vsyncDirty_ = false;

    // Fog of war (F4 cycles): vision cone, all-round, or off.
    enum class FogMode : std::uint8_t { Cone, AllRound, Off };
    FogMode fogMode_ = FogMode::Cone;
    bool fogOn_ = false; // this frame: visibility_ is valid and gates overlays

    // Debug frame-time graph + net stats (F3).
    bool showDebug_ = false;
    // --debug: general diagnostic logging (SDL_Log, "debug:" prefix). Gate any
    // verbose/diagnostic output on this.
    bool debugLog_ = false;
    // Frame stats in the window title, updated once a second. Off by default on
    // macOS (--title-stats turns it on): SDL_SetWindowTitle there caused hitches
    // (docs/mac-frame-pacing.md). The F3 overlay shows the same numbers.
#if defined(__APPLE__)
    bool titleStats_ = false;
#else
    bool titleStats_ = true;
#endif
    // Where each frame's time went, in ms (the F3 graph stacks these; --debug logs
    // slow frames). Sum = start of this frame to the start of the next.
    struct FrameTiming {
        float work = 0.0f;    // sim/net update, frame building, GPU submit
        float events = 0.0f;  // pumpEvents(): SDL_PumpEvents plus our event handlers
        float pump = 0.0f;    // SDL_PumpEvents's share of events
        float outside = 0.0f; // between iterate() calls (main.cpp's loop: ~0)
        float wait = 0.0f;    // fps cap sleep + beginFrame (frame-in-flight fence + swapchain/vsync)
        float pace = 0.0f;    // the fps cap's share of wait
        float total() const noexcept { return work + events + outside + wait; }
    };
    std::array<FrameTiming, 240> frameTimings_{};
    std::uint64_t pacedAt_ = 0;  // perf counter when paceFrame() returned this frame
    std::uint64_t pumpTicks_ = 0; // SDL_PumpEvents alone, to split FrameTiming::events
    std::uint64_t paceRequestedNs_ = 0; // the cap's requested sleep this frame
    std::size_t frameTimeHead_ = 0;
    std::uint64_t prevFrameEnd_ = 0;
    // Frame-rate cap (OPTIONS, 0 = unlimited): paceFrame() sleeps until nextFrameNs_.
    int fpsCap_ = 0;
    std::uint64_t nextFrameNs_ = 0;
    // Vblank pacing (macOS 14+): the display link feeds vblank_, which paceFrame()
    // uses to start each frame just in time for a vblank. --no-vblank-pace turns
    // it off (A/B against the plain timer); see docs/mac-frame-pacing.md.
    bool vblankPace_ = true;
    bool startFullscreen_ = false; // --fullscreen
    gpu::VblankClock vblank_;
    std::uint64_t frameCostNs_ = 0;        // recent frame cost, behind the pacing lead
    std::uint64_t frameTailNs_ = 0;        // and what runs after the present, before the next pace
    std::uint64_t paceLeadNs_ = 0;         // the lead used this frame (overlay)
    std::uint64_t targetVblankNs_ = 0;     // the vblank this frame is aimed at (0 = none)
    std::uint64_t prevTargetVblankNs_ = 0; // the previous frame's, for the frame time step
    std::uint64_t presentedNs_ = 0;        // when submitFrame() handed this frame over
    double paceSlackMs_ = 0.0;             // smoothed present -> target vblank distance
    double paceMissRate_ = 0.0;            // share of frames presented after their target
    gpu::Rephaser rephaser_; // gives up a refresh when presents get stuck behind the vblank
    bool prevMissed_ = false; // --debug logs the first miss of each run, not every one
    double refreshMs_ = 1000.0 / 60.0; // the window's display, refreshed every second

    // Window-title stats.
    double statsTimer_ = 0.0;
    double statsCpu_ = 0.0;
    std::uint32_t statsFrames_ = 0;
    double statsWorstFrame_ = 0.0;
    struct ShownStats { // the last full second, for the title and the F3 overlay
        std::uint32_t fps = 0;
        double avgMs = 0.0, worstMs = 0.0, cpuMs = 0.0;
    };
    ShownStats shownStats_;
};

} // namespace td
