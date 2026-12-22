#include "app.hpp"

#include "assets.hpp"
#include "sprites.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>

namespace td {

namespace {

// Clamp huge frame gaps (breakpoints, window drags) to avoid a spiral of death.
constexpr double kMaxFrameSeconds = 0.25;
constexpr int kVirtualW = 480;
constexpr int kVirtualH = 270;
constexpr float kCameraLookAhead = 0.3f;  // fraction of the cursor offset
constexpr float kCameraMaxLead = 40.0f;   // px
constexpr float kCameraSharpness = 10.0f; // higher = snappier

constexpr std::uint32_t hashTile(int x, int y) noexcept {
    auto h = static_cast<std::uint32_t>(x) * 374761393u + static_cast<std::uint32_t>(y) * 668265263u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return h ^ (h >> 16);
}

Vec2 roundVec(Vec2 v) noexcept { return {std::round(v.x), std::round(v.y)}; }

} // namespace

bool App::init() {
    SDL_SetAppMetadata("TD Shooter", "0.1.0", "td-shooter");
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMEPAD)) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "SDL_Init: %s", SDL_GetError());
        return false;
    }
    initAssetRoot();

    if (!gpu_.init("TD Shooter", kVirtualW * 3, kVirtualH * 3)) return false;
    if (!renderer_.init(gpu_, kVirtualW, kVirtualH)) return false;
    SDL_HideCursor(); // replaced by the in-game crosshair

    world_.setMap(makeTestArena());
    localPlayer_ = world_.addPlayer();
    renderer_.camera().position = world_.map().spawnPoint();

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
        if (event.key.key == SDLK_F3) showDebug_ = !showDebug_;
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
    if (SDL_GetWindowFlags(gpu_.window()) & SDL_WINDOW_MINIMIZED) {
        SDL_Delay(10);
        lastCounter_ = SDL_GetPerformanceCounter();
        return SDL_APP_CONTINUE;
    }

    // Wait for the GPU first, then sample input: keeps input-to-photon latency low.
    renderer_.waitForFrame();
    SDL_PumpEvents();

    const std::uint64_t now = SDL_GetPerformanceCounter();
    const double frameSeconds =
        std::min(static_cast<double>(now - lastCounter_) / perfFreq_, kMaxFrameSeconds);
    lastCounter_ = now;
    accumulator_ += frameSeconds;

    const Player& player = world_.players()[localPlayer_.index];
    SampledInput in = inputMapper_.sample(renderer_, player.pos);

    // Fixed-step simulation.
    while (accumulator_ >= kTickDtSeconds) {
        in.input.tick = world_.tick();
        const std::array inputs{in.input};
        world_.step(inputs);
        accumulator_ -= kTickDtSeconds;
    }

    const auto alpha = static_cast<float>(accumulator_ / kTickDtSeconds);
    buildFrame(in, alpha, static_cast<float>(frameSeconds));
    renderer_.render();

    const double cpuSeconds = static_cast<double>(SDL_GetPerformanceCounter() - now) / perfFreq_;
    updateFrameStats(frameSeconds, cpuSeconds);
    return SDL_APP_CONTINUE;
}

void App::buildFrame(const SampledInput& in, float alpha, float frameDt) {
    auto& batch = renderer_.batch();
    SDL_GPUTexture* atlas = renderer_.atlas();
    batch.begin();

    const Player& player = world_.players()[localPlayer_.index];
    const Vec2 playerPos = lerp(player.prevPos, player.pos, alpha);

    // Camera: follow the interpolated player, leaning toward the cursor.
    Vec2 lead = (in.mouseWorld - playerPos) * kCameraLookAhead;
    if (const float len = length(lead); len > kCameraMaxLead) lead = lead * (kCameraMaxLead / len);
    renderer_.camera().follow(playerPos + lead, kCameraSharpness, frameDt);

    drawTiles();

    for (const Player& p : world_.players()) {
        if (!p.active) continue;
        const bool local = p.id == localPlayer_;
        const Vec2 pos = local ? playerPos : lerp(p.prevPos, p.pos, alpha);
        // Local player aims with the live cursor, not the last sim tick: zero aim lag.
        const float aim = local ? in.input.aimAngle : p.aim;
        batch.draw(gpu::Layer::World, atlas, {sprites::kPlayer, roundVec(pos), aim});
    }

    // UI: crosshair at the cursor, snapped to virtual pixels.
    // The crosshair's centre pixel is (7,7) in its cell; pivot on that pixel's centre
    // so the sprite's top-left stays on whole virtual pixels.
    constexpr Vec2 kCrosshairPivot{7.5f / 16.0f, 7.5f / 16.0f};
    batch.draw(gpu::Layer::Ui, atlas,
               {sprites::kCrosshair,
                {std::floor(in.mouseVirtual.x) + 0.5f, std::floor(in.mouseVirtual.y) + 0.5f},
                0.0f, gpu::kWhite, kCrosshairPivot});

    if (showDebug_) drawDebugOverlay();
}

void App::drawTiles() {
    const Tilemap& map = world_.map();
    const gpu::Camera& cam = renderer_.camera();
    const Vec2 tl = cam.snappedTopLeft();

    const int x0 = std::max(0, Tilemap::toTile(tl.x));
    const int y0 = std::max(0, Tilemap::toTile(tl.y));
    const int x1 = std::min(map.width() - 1, Tilemap::toTile(tl.x + cam.viewSize.x + 1.0f));
    const int y1 = std::min(map.height() - 1, Tilemap::toTile(tl.y + cam.viewSize.y + 1.0f));

    auto& batch = renderer_.batch();
    SDL_GPUTexture* atlas = renderer_.atlas();
    for (int ty = y0; ty <= y1; ++ty) {
        for (int tx = x0; tx <= x1; ++tx) {
            const std::uint32_t h = hashTile(tx, ty);
            const SpriteRegion* region = nullptr;
            if (map.at(tx, ty) == Tile::Wall)
                region = (h % 7 == 0) ? &sprites::kWallCracked : &sprites::kWall;
            else
                region = (h % 3 == 0) ? &sprites::kFloorB : &sprites::kFloorA;
            const Vec2 pos{static_cast<float>(tx) * kTileSize, static_cast<float>(ty) * kTileSize};
            batch.draw(gpu::Layer::World, atlas, {*region, pos, 0.0f, gpu::kWhite, {0.0f, 0.0f}});
        }
    }
}

void App::drawDebugOverlay() {
    auto& batch = renderer_.batch();
    SDL_GPUTexture* atlas = renderer_.atlas();
    const float baseY = renderer_.virtualSize().y - 4.0f;
    constexpr float kPxPerMs = 2.0f;
    constexpr float kTargetMs = 1000.0f / 60.0f;

    batch.drawRect(gpu::Layer::Ui, atlas, {4.0f, baseY - 70.0f}, {static_cast<float>(frameTimesMs_.size()), 70.0f},
                   {0, 0, 0, 140});
    for (std::size_t i = 0; i < frameTimesMs_.size(); ++i) {
        const float ms = frameTimesMs_[(frameTimeHead_ + i) % frameTimesMs_.size()];
        const float h = std::min(ms * kPxPerMs, 70.0f);
        const gpu::Color c = ms <= kTargetMs + 0.5f ? gpu::Color{80, 220, 100, 255}
                           : ms <= 2.0f * kTargetMs  ? gpu::Color{240, 200, 60, 255}
                                                     : gpu::Color{240, 70, 60, 255};
        batch.drawRect(gpu::Layer::Ui, atlas, {4.0f + static_cast<float>(i), baseY - h}, {1.0f, h}, c);
    }
    // 60 fps reference line.
    batch.drawRect(gpu::Layer::Ui, atlas, {4.0f, std::round(baseY - kTargetMs * kPxPerMs)},
                   {static_cast<float>(frameTimesMs_.size()), 1.0f}, {255, 255, 255, 120});
}

void App::updateFrameStats(double frameSeconds, double cpuSeconds) {
    frameTimesMs_[frameTimeHead_] = static_cast<float>(frameSeconds * 1000.0);
    frameTimeHead_ = (frameTimeHead_ + 1) % frameTimesMs_.size();

    ++statsFrames_;
    statsTimer_ += frameSeconds;
    statsCpu_ += cpuSeconds;
    statsWorstFrame_ = std::max(statsWorstFrame_, frameSeconds);
    if (statsTimer_ < 1.0) return;

    std::array<char, 160> title{};
    std::snprintf(title.data(), title.size(),
                  "TD Shooter | %u fps | avg %.2f ms | worst %.2f ms | cpu %.2f ms | %u sprites | vsync %s",
                  statsFrames_, 1000.0 * statsTimer_ / statsFrames_, 1000.0 * statsWorstFrame_,
                  1000.0 * statsCpu_ / statsFrames_, renderer_.batch().count(), gpu_.vsync() ? "on" : "off");
    SDL_SetWindowTitle(gpu_.window(), title.data());

    statsTimer_ = 0.0;
    statsCpu_ = 0.0;
    statsFrames_ = 0;
    statsWorstFrame_ = 0.0;
}

} // namespace td
