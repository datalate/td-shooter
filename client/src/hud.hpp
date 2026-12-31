#pragma once

#include "core/events.hpp"
#include "core/player.hpp"
#include "gpu/sprite_batch.hpp"
#include "netclient/view_state.hpp"

#include <array>
#include <cstdint>
#include <string_view>

namespace td {

// Heads-up display: health, ammo/reload, wave or deathmatch info, kill feed,
// scoreboard, banners, damage flash, death/game-over and connection screens.
// Reads the ViewState; reacts to events for transient effects.
class Hud {
public:
    struct Options {
        Vec2 viewSize;
        bool paused = false;     // pause / menu overlay open
        bool online = false;     // overlay says "MENU" (game keeps running) instead of "PAUSED"
        bool showScores = false; // Tab held
        PlayerTuning tuning;
        std::uint32_t stageCount = 0; // Mission: number of stages
        std::uint8_t spectated = kNoSlot; // co-op: the teammate on screen while we're out
        Vec2 playerScreen;            // local player, virtual pixels (damage direction arcs)
    };

    void reset() noexcept;
    void onEvent(const Event& e, std::uint8_t localSlot) noexcept;
    void update(float dt, const netclient::ViewState& view) noexcept;
    // Hit / kill confirmation around the crosshair at c (virtual pixels).
    void drawHitMarker(gpu::SpriteBatch& batch, SDL_GPUTexture* atlas, Vec2 c) const;
    void draw(gpu::SpriteBatch& batch, SDL_GPUTexture* atlas, const netclient::ViewState& view,
              const Options& opt) const;
    // The pause / menu overlay (also drawn by itself over the mission shop).
    void drawPause(gpu::SpriteBatch& batch, SDL_GPUTexture* atlas, Vec2 view, bool online, bool mission) const;
    // Full-screen "connecting" / "disconnected" message.
    void drawConnection(gpu::SpriteBatch& batch, SDL_GPUTexture* atlas, Vec2 view, std::string_view title,
                        std::string_view detail, bool canQuit) const;

private:
    void showBanner(std::string_view text, float seconds) noexcept;
    void drawDeathmatch(gpu::SpriteBatch& batch, SDL_GPUTexture* atlas, const netclient::ViewState& view,
                        Vec2 size) const;
    void drawTeam(gpu::SpriteBatch& batch, SDL_GPUTexture* atlas, const netclient::ViewState& view) const;
    void drawSpectating(gpu::SpriteBatch& batch, SDL_GPUTexture* atlas, const netclient::ViewState& view,
                        const Options& opt) const;
    void drawKillFeed(gpu::SpriteBatch& batch, SDL_GPUTexture* atlas, const netclient::ViewState& view, Vec2 size,
                      float top) const;
    void drawDamageDirections(gpu::SpriteBatch& batch, SDL_GPUTexture* atlas, Vec2 center) const;
    void drawWeapon(gpu::SpriteBatch& batch, SDL_GPUTexture* atlas, const Player& p, Vec2 view) const;
    void drawScoreboard(gpu::SpriteBatch& batch, SDL_GPUTexture* atlas, const netclient::ViewState& view,
                        Vec2 size, float top) const;

    struct Kill {
        std::uint8_t killer = kNoSlot;
        std::uint8_t victim = kNoSlot;
        float age = 0.0f;
    };
    static constexpr std::size_t kKillFeed = 5;

    std::array<char, 32> banner_{};
    float bannerTime_ = 0.0f;     // seconds remaining
    float bannerDuration_ = 1.0f;
    float damageFlash_ = 0.0f;    // 0..1, red screen tint after taking damage
    float hpPulse_ = 0.0f;        // 0..1, HP display bump after taking damage
    float deadTime_ = 0.0f;       // seconds since the local player died (or the game ended)
    float failTime_ = 0.0f;       // Mission: seconds since it failed
    float weaponList_ = 0.0f;     // seconds left showing the weapon list (after a switch)
    bool localDead_ = false;
    std::uint8_t killedBy_ = kNoSlot;
    std::array<Kill, kKillFeed> kills_{}; // newest first
    std::size_t killCount_ = 0;
    // Mission: "+$N" popups under the money display, newest first.
    struct MoneyPopup {
        std::int32_t amount = 0;
        float age = 0.0f;
    };
    static constexpr std::size_t kMoneyPopups = 4;
    std::array<MoneyPopup, kMoneyPopups> money_{};
    std::size_t moneyCount_ = 0;
    // Things the local player picked up, above the weapon list, newest first.
    struct PickupToast {
        PickupType type = PickupType::Medkit;
        float age = 0.0f;
    };
    static constexpr std::size_t kPickupToasts = 3;
    std::array<PickupToast, kPickupToasts> pickups_{};
    std::size_t pickupCount_ = 0;
    float time_ = 0.0f;
    // Where recent hits on the local player came from (world angle toward the
    // attacker), newest first.
    struct HitDirection {
        float angle = 0.0f;
        float age = 0.0f;
    };
    static constexpr std::size_t kHitDirections = 6;
    std::array<HitDirection, kHitDirections> hitDirs_{};
    std::size_t hitDirCount_ = 0;
    float hitMarker_ = 0.0f;  // seconds left: the local player hit something
    float killMarker_ = 0.0f; // seconds left: the local player killed something
};

} // namespace td
