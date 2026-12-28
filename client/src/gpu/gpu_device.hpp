#pragma once

#include <SDL3/SDL.h>

namespace td::gpu {

// Owns the SDL window + SDL_GPU device pair and their teardown order.
// Non-copyable, non-movable: lives for the whole app.
class GpuDevice {
public:
    GpuDevice() = default;
    ~GpuDevice();
    GpuDevice(const GpuDevice&) = delete;
    GpuDevice& operator=(const GpuDevice&) = delete;
    GpuDevice(GpuDevice&&) = delete;
    GpuDevice& operator=(GpuDevice&&) = delete;

    // Returns false and logs on failure. framesInFlight is clamped to 1..3; highDpi
    // renders at the display's native pixel density (Retina) instead of logical size.
    bool init(const char* title, int width, int height, int framesInFlight = 2,
              bool highDpi = true);

    void setVsync(bool enabled);
    bool vsync() const noexcept { return vsync_; }

    SDL_Window* window() const noexcept { return window_; }
    SDL_GPUDevice* device() const noexcept { return device_; }
    SDL_GPUTextureFormat swapchainFormat() const noexcept;
    SDL_GPUShaderFormat shaderFormats() const noexcept;

private:
    SDL_Window* window_ = nullptr;
    SDL_GPUDevice* device_ = nullptr;
    bool claimed_ = false;
    bool vsync_ = true;
};

} // namespace td::gpu
