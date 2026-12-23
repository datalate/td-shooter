#pragma once

#include "audio.hpp"
#include "core/world.hpp"
#include "game_server.hpp"
#include "gpu/gpu_device.hpp"
#include "gpu/renderer.hpp"
#include "hud.hpp"
#include "input_mapper.hpp"
#include "mapio/tiled.hpp"
#include "net/transport.hpp"
#include "netclient/net_client.hpp"
#include "netclient/view_state.hpp"
#include "vfx.hpp"
#include "visibility.hpp"
#include "weapon_wheel.hpp"

#include <SDL3/SDL.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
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

// The game client. Always plays through the netcode: single player runs an
// in-process GameServer (Waves) on its own thread over an in-memory loopback;
// `--connect host[:port]` joins a dedicated server over ENet instead.
class App {
public:
    bool init(int argc, char* argv[]);
    SDL_AppResult handleEvent(const SDL_Event& event);
    SDL_AppResult iterate();

private:
    bool parseArgs(int argc, char* argv[]);
    void loadMap();
    void startLocalServer();
    void connect();
    void onRestarted();
    void handleSimEvent(const Event& e);
    void cycleWeapon(int step) noexcept;
    Vec2 listenerPos() const noexcept;

    void buildFrame(const SampledInput& in, float alpha, float frameDt);
    void updateFog(const SampledInput& in, Vec2 playerPos, bool alive);
    void drawTiles();
    void drawEntities(const SampledInput& in, float alpha, float frameDt);
    void drawProjectiles(float alpha);
    void drawCrosshair(const SampledInput& in);
    void drawDebugOverlay();
    void updateFrameStats(double frameSeconds, double cpuSeconds);

    gpu::GpuDevice gpu_;
    gpu::Renderer renderer_;
    InputMapper inputMapper_;
    Audio audio_;
    Hud hud_;
    Vfx vfx_;
    Visibility visibility_;

    mapio::MapData map_; // must outlive net_ (prediction collides against it)

    // Launch options.
    bool online_ = false;
    std::string host_;
    std::uint16_t port_ = 0;
    std::string playerName_;
    std::string connectError_;

    // Single player: in-process server. The thread is declared last of the
    // three so it is joined before the server and its transport go away.
    std::unique_ptr<net::LoopbackNetwork> loopback_;
    std::unique_ptr<net::Transport> serverTransport_;
    std::unique_ptr<server::GameServer> localServer_;
    ServerThread serverThread_;

    std::unique_ptr<netclient::NetClient> net_;
    netclient::ViewState view_;
    std::uint8_t latchedButtons_ = 0; // presses not yet consumed by a sim tick
    std::uint8_t selectedWeapon_ = 0; // WeaponType sent with every input (wheel / number keys)
    bool hadLocal_ = false;
    bool wasGameOver_ = false;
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
    // Opacity of the overlays floating above entities (name tags, "?"/"!"),
    // faded toward whether the entity itself is in line of sight.
    std::array<float, World::kMaxPlayers> playerTagAlpha_{};
    std::array<float, World::kMaxEnemies> enemyTagAlpha_{};

    std::uint64_t lastCounter_ = 0;
    double perfFreq_ = 1.0;

    // Fog of war (F4 cycles): vision cone, all-round, or off.
    enum class FogMode : std::uint8_t { Cone, AllRound, Off };
    FogMode fogMode_ = FogMode::Cone;
    bool fogOn_ = false; // this frame: visibility_ is valid and gates overlays

    // Debug frame-time graph + net stats (F3).
    bool showDebug_ = false;
    std::array<float, 240> frameTimesMs_{};
    std::size_t frameTimeHead_ = 0;

    // Window-title stats.
    double statsTimer_ = 0.0;
    double statsCpu_ = 0.0;
    std::uint32_t statsFrames_ = 0;
    double statsWorstFrame_ = 0.0;
};

} // namespace td
