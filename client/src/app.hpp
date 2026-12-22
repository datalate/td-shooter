#pragma once

#include "core/input.hpp"
#include "core/world.hpp"
#include "gpu/gpu_device.hpp"

#include <SDL3/SDL.h>

#include <cstdint>

namespace td {

class App {
public:
    bool init();
    SDL_AppResult handleEvent(const SDL_Event& event);
    SDL_AppResult iterate();

private:
    void render(float alpha);
    void updateFrameStats(double frameSeconds);

    gpu::GpuDevice gpu_;
    World world_{1};

    std::uint64_t lastCounter_ = 0;
    double perfFreq_ = 1.0;
    double accumulator_ = 0.0;

    // Frame statistics (shown in window title until the HUD exists).
    double statsTimer_ = 0.0;
    std::uint32_t statsFrames_ = 0;
    double statsWorstFrame_ = 0.0;
};

} // namespace td
