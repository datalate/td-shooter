#include "gpu/gpu_device.hpp"

#include <algorithm>

namespace td::gpu {

GpuDevice::~GpuDevice() {
    if (device_) {
        SDL_WaitForGPUIdle(device_);
        if (claimed_) SDL_ReleaseWindowFromGPUDevice(device_, window_);
        SDL_DestroyGPUDevice(device_);
    }
    if (window_) SDL_DestroyWindow(window_);
}

bool GpuDevice::init(const char* title, int width, int height, int framesInFlight,
                     bool highDpi) {
    SDL_WindowFlags flags = SDL_WINDOW_RESIZABLE;
    if (highDpi) flags |= SDL_WINDOW_HIGH_PIXEL_DENSITY;
    window_ = SDL_CreateWindow(title, width, height, flags);
    if (!window_) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "SDL_CreateWindow: %s", SDL_GetError());
        return false;
    }

#ifndef NDEBUG
    constexpr bool kDebugMode = true;
#else
    constexpr bool kDebugMode = false;
#endif

    device_ = SDL_CreateGPUDevice(
        SDL_GPU_SHADERFORMAT_SPIRV | SDL_GPU_SHADERFORMAT_MSL | SDL_GPU_SHADERFORMAT_DXIL,
        kDebugMode, nullptr);
    if (!device_) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "SDL_CreateGPUDevice: %s", SDL_GetError());
        return false;
    }
    SDL_Log("GPU driver: %s", SDL_GetGPUDeviceDriver(device_));

    if (!SDL_ClaimWindowForGPUDevice(device_, window_)) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "SDL_ClaimWindowForGPUDevice: %s", SDL_GetError());
        return false;
    }
    claimed_ = true;

    // Two frames in flight by default: keeps the GPU fed without adding input latency.
    // A third absorbs GPU/compositor jitter at the cost of up to one frame of latency.
    const auto frames = static_cast<Uint32>(std::clamp(framesInFlight, 1, 3));
    if (!SDL_SetGPUAllowedFramesInFlight(device_, frames)) {
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "SDL_SetGPUAllowedFramesInFlight(%u): %s",
                    frames, SDL_GetError());
    }
    setVsync(true);
    return true;
}

void GpuDevice::setVsync(bool enabled) {
    SDL_GPUPresentMode mode = SDL_GPU_PRESENTMODE_VSYNC;
    if (enabled) {
        // MAILBOX = tear-free with the lowest latency; fall back to FIFO VSYNC.
        if (SDL_WindowSupportsGPUPresentMode(device_, window_, SDL_GPU_PRESENTMODE_MAILBOX))
            mode = SDL_GPU_PRESENTMODE_MAILBOX;
    } else if (SDL_WindowSupportsGPUPresentMode(device_, window_, SDL_GPU_PRESENTMODE_IMMEDIATE)) {
        mode = SDL_GPU_PRESENTMODE_IMMEDIATE;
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
