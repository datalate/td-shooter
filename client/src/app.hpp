#pragma once

#include "audio.hpp"
#include "core/world.hpp"
#include "gpu/gpu_device.hpp"
#include "gpu/renderer.hpp"
#include "hud.hpp"
#include "input_mapper.hpp"
#include "mapio/tiled.hpp"
#include "vfx.hpp"
#include "visibility.hpp"

#include <SDL3/SDL.h>

#include <array>
#include <cstdint>
#include <vector>

namespace td {

class App {
public:
    bool init();
    SDL_AppResult handleEvent(const SDL_Event& event);
    SDL_AppResult iterate();

private:
    void loadMap();
    void startGame();
    void handleSimEvent(const Event& e);

    void buildFrame(const SampledInput& in, float alpha, float frameDt);
    void updateFog(const SampledInput& in, Vec2 playerPos, bool alive);
    void drawTiles();
    void drawEntities(const SampledInput& in, float alpha);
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

    mapio::MapData map_;
    World world_{1};
    EntityId localPlayer_;
    std::uint64_t gameSeed_ = 1;
    bool paused_ = false;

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

    std::uint64_t lastCounter_ = 0;
    double perfFreq_ = 1.0;
    double accumulator_ = 0.0;

    // Fog of war (F4 cycles): vision cone, all-round, or off.
    enum class FogMode : std::uint8_t { Cone, AllRound, Off };
    FogMode fogMode_ = FogMode::Cone;

    // Debug frame-time graph (F3).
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
