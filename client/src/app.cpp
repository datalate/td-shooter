#include "app.hpp"

#include "assets.hpp"
#include "sprites.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <string_view>

namespace td {

namespace {

// Clamp huge frame gaps (breakpoints, window drags) to avoid a spiral of death.
constexpr double kMaxFrameSeconds = 0.25;
constexpr int kVirtualW = 480;
constexpr int kVirtualH = 270;
constexpr float kCameraLookAhead = 0.3f;  // fraction of the cursor offset
constexpr float kCameraMaxLead = 40.0f;   // px
constexpr float kCameraSharpness = 10.0f; // higher = snappier
constexpr const char* kMapFile = "maps/arena.tmj";

constexpr gpu::Color kPlayerBulletColor{255, 230, 140, 255};
constexpr gpu::Color kEnemyBulletColor{255, 120, 210, 255};
constexpr gpu::Color kBloodColor{200, 40, 50, 255};
constexpr gpu::Color kPlayerColor{90, 160, 240, 255};
constexpr gpu::Color kShadow{0, 0, 0, 70};

Vec2 roundVec(Vec2 v) noexcept { return {std::round(v.x), std::round(v.y)}; }

float angleOf(Vec2 v) noexcept { return std::atan2(v.y, v.x); }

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

    audio_.init(); // optional: the game runs silent without an audio device
    vfx_.init(4096);
    sorted_.reserve(World::kMaxPlayers + World::kMaxEnemies);

    loadMap();
    gameSeed_ = SDL_GetPerformanceCounter();
    startGame();

    perfFreq_ = static_cast<double>(SDL_GetPerformanceFrequency());
    lastCounter_ = SDL_GetPerformanceCounter();
    return true;
}

void App::loadMap() {
    if (const FileData file = loadAssetFile(kMapFile)) {
        const std::string_view text(reinterpret_cast<const char*>(file.data.get()), file.size);
        if (auto parsed = mapio::parseTiledMap(text)) {
            map_ = std::move(*parsed);
            return;
        } else {
            SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "%s: %s", kMapFile, parsed.error().c_str());
        }
    }
    SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "Falling back to the built-in test arena");
    map_ = mapio::fromTilemap(makeTestArena());
}

void App::startGame() {
    world_ = World{gameSeed_++};
    world_.setMap(map_.tilemap);
    localPlayer_ = world_.addPlayer();
    hud_.reset();
    vfx_.clear();
    paused_ = false;
    accumulator_ = 0.0;
    cameraBase_ = world_.map().spawnPoint();
    renderer_.camera().position = cameraBase_;
}

SDL_AppResult App::handleEvent(const SDL_Event& event) {
    switch (event.type) {
    case SDL_EVENT_QUIT:
        return SDL_APP_SUCCESS;
    case SDL_EVENT_WINDOW_FOCUS_LOST:
        if (!world_.gameOver()) paused_ = true;
        break;
    case SDL_EVENT_KEY_DOWN:
        if (event.key.repeat) break;
        switch (event.key.key) {
        case SDLK_ESCAPE:
            if (!world_.gameOver()) paused_ = !paused_;
            break;
        case SDLK_Q:
            if (paused_ || world_.gameOver()) return SDL_APP_SUCCESS;
            break;
        case SDLK_R:
            if (world_.gameOver()) startGame();
            break;
        case SDLK_F2:
            gpu_.setVsync(!gpu_.vsync());
            break;
        case SDLK_F3:
            showDebug_ = !showDebug_;
            break;
        case SDLK_F11: {
            const bool fs = (SDL_GetWindowFlags(gpu_.window()) & SDL_WINDOW_FULLSCREEN) != 0;
            SDL_SetWindowFullscreen(gpu_.window(), !fs);
            break;
        }
        default:
            break;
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

    const Player& player = world_.players()[localPlayer_.index];
    SampledInput in = inputMapper_.sample(renderer_, player.pos);
    audio_.beginFrame();

    // Fixed-step simulation. Events are consumed after every step: they only
    // live until the next one.
    if (!paused_) {
        accumulator_ += frameSeconds;
        while (accumulator_ >= kTickDtSeconds) {
            in.input.tick = world_.tick();
            const std::array inputs{in.input};
            world_.step(inputs);
            for (const Event& e : world_.events()) handleSimEvent(e);
            accumulator_ -= kTickDtSeconds;
        }
    }

    const float dt = paused_ ? 0.0f : static_cast<float>(frameSeconds);
    vfx_.update(dt);
    hud_.update(dt);

    const auto alpha = static_cast<float>(accumulator_ / kTickDtSeconds);
    buildFrame(in, alpha, dt);
    renderer_.render();

    const double cpuSeconds = static_cast<double>(SDL_GetPerformanceCounter() - now) / perfFreq_;
    updateFrameStats(frameSeconds, cpuSeconds);
    return SDL_APP_CONTINUE;
}

void App::handleSimEvent(const Event& e) {
    hud_.onEvent(e, localPlayer_);
    const Vec2 listener = world_.players()[localPlayer_.index].pos;
    const bool local = e.entity == localPlayer_;

    switch (e.type) {
    case EventType::Shot:
        if (e.team == Team::Player) {
            const bool mine = static_cast<std::uint32_t>(e.value) == localPlayer_.index;
            if (mine) {
                audio_.play(Sound::Shoot, 0.7f);
                vfx_.addTrauma(0.06f);
            } else {
                audio_.playAt(Sound::Shoot, e.pos, listener, 0.6f);
            }
            vfx_.muzzleFlash(e.pos, e.dir, kPlayerBulletColor);
        } else {
            audio_.playAt(Sound::EnemyShoot, e.pos, listener, 0.6f);
            vfx_.muzzleFlash(e.pos, e.dir, kEnemyBulletColor);
        }
        break;
    case EventType::DryFire:
        if (local) audio_.play(Sound::DryFire);
        break;
    case EventType::ReloadStarted:
        if (local) audio_.play(Sound::ReloadStart);
        break;
    case EventType::ReloadFinished:
        if (local) audio_.play(Sound::ReloadEnd);
        break;
    case EventType::ProjectileHitWall:
        audio_.playAt(Sound::WallHit, e.pos, listener, 0.35f);
        vfx_.wallImpact(e.pos, e.dir, e.team == Team::Player ? kPlayerBulletColor : kEnemyBulletColor);
        break;
    case EventType::EnemyHurt:
        audio_.playAt(Sound::EnemyHurt, e.pos, listener, 0.8f);
        vfx_.hitSpray(e.pos, e.dir, kBloodColor, 5);
        break;
    case EventType::EnemyDied:
        audio_.playAt(Sound::EnemyDie, e.pos, listener, 0.9f);
        vfx_.deathBurst(e.pos, e.dir,
                        static_cast<EnemyType>(e.value) == EnemyType::Rusher ? gpu::Color{240, 140, 40, 255}
                                                                              : kBloodColor);
        vfx_.addTrauma(0.12f);
        break;
    case EventType::EnemySpawned:
        audio_.playAt(Sound::Spawn, e.pos, listener, 0.5f);
        vfx_.spawnRing(e.pos, {200, 120, 255, 255});
        break;
    case EventType::PlayerHurt:
        audio_.playAt(Sound::PlayerHurt, e.pos, listener);
        vfx_.hitSpray(e.pos, e.dir, kPlayerColor, 6);
        if (local) vfx_.addTrauma(0.45f);
        break;
    case EventType::PlayerDied:
        audio_.playAt(Sound::PlayerDie, e.pos, listener);
        vfx_.deathBurst(e.pos, {}, kPlayerColor);
        if (local) vfx_.addTrauma(0.8f);
        break;
    case EventType::WaveStarted:
        audio_.play(Sound::WaveStart, 0.7f);
        break;
    case EventType::WaveCleared:
        audio_.play(Sound::WaveClear, 0.7f);
        break;
    }
}

void App::buildFrame(const SampledInput& in, float alpha, float frameDt) {
    auto& batch = renderer_.batch();
    SDL_GPUTexture* atlas = renderer_.atlas();
    batch.begin();

    const Player& player = world_.players()[localPlayer_.index];
    const Vec2 playerPos = lerp(player.prevPos, player.pos, alpha);

    // Camera: follow the interpolated player, leaning toward the cursor. Shake is
    // applied on top so it never accumulates into the follow state.
    if (player.alive) {
        Vec2 lead = (in.mouseWorld - playerPos) * kCameraLookAhead;
        if (const float len = length(lead); len > kCameraMaxLead) lead = lead * (kCameraMaxLead / len);
        gpu::Camera follow{cameraBase_, renderer_.camera().viewSize};
        follow.follow(playerPos + lead, kCameraSharpness, frameDt);
        cameraBase_ = follow.position;
    }
    renderer_.camera().position = cameraBase_ + vfx_.shakeOffset();

    drawTiles();
    drawEntities(in, alpha);
    drawProjectiles(alpha);
    vfx_.draw(batch, atlas);

    hud_.draw(batch, atlas, world_, localPlayer_, renderer_.virtualSize(), paused_);

    // Crosshair at the cursor, snapped to virtual pixels. Its centre pixel is (7,7)
    // in the cell; pivot on that pixel's centre so the sprite stays pixel-aligned.
    if (player.alive && !paused_) {
        constexpr Vec2 kCrosshairPivot{7.5f / 16.0f, 7.5f / 16.0f};
        batch.draw(gpu::Layer::Ui, atlas,
                   {sprites::kCrosshair,
                    {std::floor(in.mouseVirtual.x) + 0.5f, std::floor(in.mouseVirtual.y) + 0.5f},
                    0.0f, gpu::kWhite, kCrosshairPivot});
    }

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
    const auto w = static_cast<std::size_t>(map.width());
    for (const mapio::TileLayer& layer : map_.layers) {
        for (int ty = y0; ty <= y1; ++ty) {
            const std::uint32_t* row = layer.gids.data() + static_cast<std::size_t>(ty) * w;
            for (int tx = x0; tx <= x1; ++tx) {
                const std::uint32_t gid = row[tx];
                if (gid < map_.firstGid) continue; // 0 = empty
                const Vec2 pos{static_cast<float>(tx) * kTileSize, static_cast<float>(ty) * kTileSize};
                batch.draw(gpu::Layer::World, atlas,
                           {sprites::tile(gid - map_.firstGid), pos, 0.0f, gpu::kWhite, {0.0f, 0.0f}});
            }
        }
    }
}

void App::drawEntities(const SampledInput& in, float alpha) {
    auto& batch = renderer_.batch();
    SDL_GPUTexture* atlas = renderer_.atlas();
    sorted_.clear();
    std::uint32_t order = 0;

    auto shadow = [&](Vec2 pos) {
        batch.draw(gpu::Layer::World, atlas,
                   {sprites::kPuff, roundVec(pos + Vec2{0.0f, 5.0f}), 0.0f, kShadow, {0.5f, 0.5f}, {2.2f, 1.0f}});
    };

    const std::int32_t invulnTotal = world_.playerTuning().invulnTicks;
    for (const Player& p : world_.players()) {
        if (!p.active || !p.alive) continue;
        const bool local = p.id == localPlayer_;
        const Vec2 pos = lerp(p.prevPos, p.pos, alpha);
        // Local player aims with the live cursor, not the last sim tick: zero aim lag.
        gpu::SpriteDraw d{sprites::kPlayer, roundVec(pos), local ? in.input.aimAngle : p.aim};
        if (p.invulnTicks > 0) {
            if (p.invulnTicks > invulnTotal - 6) {
                d.color = {255, 90, 90, 255}; // brief red hit flash
                d.flash = 1.0f;
            } else if ((p.invulnTicks / 4) % 2 == 0) {
                d.color.a = 110; // blink while invulnerable
            }
        }
        shadow(pos);
        sorted_.push_back({pos.y, order++, d});
    }

    for (const Enemy& e : world_.enemies()) {
        if (!e.alive) continue;
        const Vec2 pos = lerp(e.prevPos, e.pos, alpha);
        gpu::SpriteDraw d{e.type == EnemyType::Rusher ? sprites::kRusher : sprites::kEnemy, roundVec(pos), e.aim};
        if (e.flashTicks > 0) {
            d.color = gpu::kWhite;
            d.flash = 1.0f;
        }
        shadow(pos);
        sorted_.push_back({pos.y, order++, d});
    }

    std::sort(sorted_.begin(), sorted_.end(), [](const SortedDraw& a, const SortedDraw& b) {
        return a.y != b.y ? a.y < b.y : a.order < b.order;
    });
    for (const SortedDraw& s : sorted_) batch.draw(gpu::Layer::World, atlas, s.draw);
}

void App::drawProjectiles(float alpha) {
    auto& batch = renderer_.batch();
    SDL_GPUTexture* atlas = renderer_.atlas();
    for (const Projectile& pr : world_.projectiles()) {
        const Vec2 pos = lerp(pr.prevPos, pr.pos, alpha);
        const bool player = pr.team == Team::Player;
        batch.draw(gpu::Layer::World, atlas,
                   {player ? sprites::kBullet : sprites::kEnemyBullet, pos, angleOf(pr.vel)});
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
