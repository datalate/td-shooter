#pragma once

#include "core/world.hpp"
#include "gpu/gpu_device.hpp"
#include "gpu/renderer.hpp"
#include "input_mapper.hpp"

#include <SDL3/SDL.h>

#include <array>
#include <cstdint>

namespace td {

class App {
public:
    bool init();
    SDL_AppResult handleEvent(const SDL_Event& event);
    SDL_AppResult iterate();

private:
    void buildFrame(const SampledInput& in, float alpha, float frameDt);
    void drawTiles();
    void drawDebugOverlay();
    void updateFrameStats(double frameSeconds, double cpuSeconds);

    gpu::GpuDevice gpu_;
    gpu::Renderer renderer_;
    InputMapper inputMapper_;
    World world_{1};
    EntityId localPlayer_;

    std::uint64_t lastCounter_ = 0;
    double perfFreq_ = 1.0;
    double accumulator_ = 0.0;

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
