#include "gpu/gpu_device.hpp"

namespace td::gpu {

GpuDevice::~GpuDevice() {
    if (device_) {
        SDL_WaitForGPUIdle(device_);
        if (claimed_) SDL_ReleaseWindowFromGPUDevice(device_, window_);
        SDL_DestroyGPUDevice(device_);
    }
    if (window_) SDL_DestroyWindow(window_);
}

bool GpuDevice::init(const char* title, int width, int height) {
    window_ = SDL_CreateWindow(title, width, height,
                               SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
    if (!window_) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "SDL_CreateWindow: %s", SDL_GetError());
        return false;
    }

#ifndef NDEBUG
    constexpr bool kDebugMode = true;
#else
    constexpr bool kDebugMode = false;
#endif

    // Only the formats we ship shaders for: SPIR-V (Vulkan) and MSL (Metal). No DXIL,
    // so SDL never picks D3D12, which would fail later when loading the shaders.
    device_ = SDL_CreateGPUDevice(SDL_GPU_SHADERFORMAT_SPIRV | SDL_GPU_SHADERFORMAT_MSL,
                                  kDebugMode, nullptr);
    if (!device_) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "SDL_CreateGPUDevice: %s", SDL_GetError());
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Vulkan or Metal is required.");
        return false;
    }
    SDL_Log("GPU driver: %s", SDL_GetGPUDeviceDriver(device_));

    if (!SDL_ClaimWindowForGPUDevice(device_, window_)) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "SDL_ClaimWindowForGPUDevice: %s", SDL_GetError());
        return false;
    }
    claimed_ = true;

    // Two frames in flight: keeps the GPU fed without adding input latency.
    SDL_SetGPUAllowedFramesInFlight(device_, 2);
    setVsync(true);
    return true;
}

void GpuDevice::setVsync(bool enabled) {
    // Vsync on = FIFO, which blocks the acquire at the display's rate (the fps cap
    // stands down for it). Not MAILBOX: that's tear-free but never waits, so the
    // game would render thousands of unseen frames on Vulkan (Metal has no mailbox).
    // Vsync off = IMMEDIATE for the lowest latency; where it's missing (common on
    // Wayland) MAILBOX is still uncapped, so "off" doesn't silently become FIFO.
    SDL_GPUPresentMode mode = SDL_GPU_PRESENTMODE_VSYNC;
    if (!enabled) {
        if (SDL_WindowSupportsGPUPresentMode(device_, window_, SDL_GPU_PRESENTMODE_IMMEDIATE))
            mode = SDL_GPU_PRESENTMODE_IMMEDIATE;
        else if (SDL_WindowSupportsGPUPresentMode(device_, window_, SDL_GPU_PRESENTMODE_MAILBOX))
            mode = SDL_GPU_PRESENTMODE_MAILBOX;
    }
    if (SDL_SetGPUSwapchainParameters(device_, window_, SDL_GPU_SWAPCHAINCOMPOSITION_SDR, mode)) {
        vsync_ = enabled;
    } else {
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "SDL_SetGPUSwapchainParameters: %s", SDL_GetError());
    }
}

SDL_GPUTextureFormat GpuDevice::swapchainFormat() const noexcept {
    return SDL_GetGPUSwapchainTextureFormat(device_, window_);
}

SDL_GPUShaderFormat GpuDevice::shaderFormats() const noexcept {
    return SDL_GetGPUShaderFormats(device_);
}

} // namespace td::gpu
