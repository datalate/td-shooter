#include "app.hpp"

#include <algorithm>
#include <array>
#include <cstdio>

namespace td {

namespace {
// Clamp huge frame gaps (breakpoints, window drags) to avoid a spiral of death.
constexpr double kMaxFrameSeconds = 0.25;
} // namespace

bool App::init() {
    SDL_SetAppMetadata("TD Shooter", "0.1.0", "td-shooter");
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMEPAD)) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "SDL_Init: %s", SDL_GetError());
        return false;
    }
    if (!gpu_.init("TD Shooter", 1280, 720)) return false;

    perfFreq_ = static_cast<double>(SDL_GetPerformanceFrequency());
    lastCounter_ = SDL_GetPerformanceCounter();
    return true;
}

SDL_AppResult App::handleEvent(const SDL_Event& event) {
    switch (event.type) {
    case SDL_EVENT_QUIT:
        return SDL_APP_SUCCESS;
    case SDL_EVENT_KEY_DOWN:
        if (event.key.repeat) break;
        if (event.key.key == SDLK_ESCAPE) return SDL_APP_SUCCESS;
        if (event.key.key == SDLK_F2) gpu_.setVsync(!gpu_.vsync());
        if (event.key.key == SDLK_F11) {
            const bool fs = (SDL_GetWindowFlags(gpu_.window()) & SDL_WINDOW_FULLSCREEN) != 0;
            SDL_SetWindowFullscreen(gpu_.window(), !fs);
        }
        break;
    default:
        break;
    }
    return SDL_APP_CONTINUE;
}

SDL_AppResult App::iterate() {
    const std::uint64_t now = SDL_GetPerformanceCounter();
    const double frameSeconds =
        std::min(static_cast<double>(now - lastCounter_) / perfFreq_, kMaxFrameSeconds);
    lastCounter_ = now;
    accumulator_ += frameSeconds;

    // Fixed-step simulation; input is sampled right before each step.
    while (accumulator_ >= kTickDtSeconds) {
        PlayerInput input{};
        input.tick = world_.tick();
        const std::array inputs{input};
        world_.step(inputs);
        accumulator_ -= kTickDtSeconds;
    }

    const auto alpha = static_cast<float>(accumulator_ / kTickDtSeconds);
    render(alpha);
    updateFrameStats(frameSeconds);
    return SDL_APP_CONTINUE;
}

void App::render(float alpha) {
    (void)alpha; // used for interpolation once entities exist

    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(gpu_.device());
    if (!cmd) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "SDL_AcquireGPUCommandBuffer: %s", SDL_GetError());
        return;
    }

    SDL_GPUTexture* swapchain = nullptr;
    if (!SDL_WaitAndAcquireGPUSwapchainTexture(cmd, gpu_.window(), &swapchain, nullptr, nullptr)) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Acquire swapchain: %s", SDL_GetError());
        SDL_CancelGPUCommandBuffer(cmd);
        return;
    }

    if (swapchain) { // null when minimized
        SDL_GPUColorTargetInfo target{};
        target.texture = swapchain;
        target.clear_color = SDL_FColor{0.08f, 0.07f, 0.12f, 1.0f};
        target.load_op = SDL_GPU_LOADOP_CLEAR;
        target.store_op = SDL_GPU_STOREOP_STORE;
        SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &target, 1, nullptr);
        SDL_EndGPURenderPass(pass);
    }

    SDL_SubmitGPUCommandBuffer(cmd);
}

void App::updateFrameStats(double frameSeconds) {
    ++statsFrames_;
    statsTimer_ += frameSeconds;
    statsWorstFrame_ = std::max(statsWorstFrame_, frameSeconds);
    if (statsTimer_ < 1.0) return;

    std::array<char, 128> title{};
    std::snprintf(title.data(), title.size(),
                  "TD Shooter | %u fps | avg %.2f ms | worst %.2f ms | tick %u | vsync %s",
                  statsFrames_, 1000.0 * statsTimer_ / statsFrames_, 1000.0 * statsWorstFrame_,
                  world_.tick(), gpu_.vsync() ? "on" : "off");
    SDL_SetWindowTitle(gpu_.window(), title.data());

    statsTimer_ = 0.0;
    statsFrames_ = 0;
    statsWorstFrame_ = 0.0;
}

} // namespace td
