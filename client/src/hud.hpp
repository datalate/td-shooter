#pragma once

#include "core/events.hpp"
#include "core/world.hpp"
#include "gpu/sprite_batch.hpp"

#include <array>

namespace td {

// Heads-up display: health, ammo/reload, wave info, banners, damage flash and
// the game-over screen. Reads the World; reacts to events for transient effects.
class Hud {
public:
    void reset() noexcept;
    void onEvent(const Event& e, EntityId localPlayer) noexcept;
    void update(float dt) noexcept;
    void draw(gpu::SpriteBatch& batch, SDL_GPUTexture* atlas, const World& world, EntityId localPlayer,
              Vec2 viewSize, bool paused) const;

private:
    void showBanner(const char* text, std::uint32_t number, float seconds) noexcept;

    std::array<char, 24> banner_{};
    float bannerTime_ = 0.0f;     // seconds remaining
    float bannerDuration_ = 1.0f;
    float damageFlash_ = 0.0f;    // 0..1, red screen tint after taking damage
    float heartPulse_ = 0.0f;     // 0..1, HP display bump after taking damage
    float gameOverTime_ = 0.0f;   // seconds since local player died
    bool localDead_ = false;
};

} // namespace td
