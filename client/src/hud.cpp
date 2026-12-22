#include "hud.hpp"

#include "text.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <string_view>

namespace td {

namespace {

constexpr gpu::Color kTextDim{170, 170, 190, 255};
constexpr gpu::Color kAccent{255, 220, 90, 255};
constexpr gpu::Color kDanger{240, 70, 70, 255};

// Formats into a stack buffer; std::format_to_n never allocates for these types.
template <std::size_t N, class... Args>
std::string_view fmt(std::array<char, N>& buf, std::format_string<Args...> f, Args&&... args) {
    const auto res = std::format_to_n(buf.data(), N, f, std::forward<Args>(args)...);
    return {buf.data(), static_cast<std::size_t>(std::min<std::ptrdiff_t>(res.size, N))};
}

std::uint8_t alpha(float t) noexcept {
    return static_cast<std::uint8_t>(std::lround(std::clamp(t, 0.0f, 1.0f) * 255.0f));
}

} // namespace

void Hud::reset() noexcept { *this = Hud{}; }

void Hud::showBanner(const char* text, std::uint32_t number, float seconds) noexcept {
    const std::size_t n = banner_.size() - 1;
    const auto res = number > 0 ? std::format_to_n(banner_.data(), n, "{} {}", text, number)
                                : std::format_to_n(banner_.data(), n, "{}", text);
    *res.out = '\0';
    bannerTime_ = bannerDuration_ = seconds;
}

void Hud::onEvent(const Event& e, EntityId localPlayer) noexcept {
    switch (e.type) {
    case EventType::WaveStarted:
        showBanner("WAVE", static_cast<std::uint32_t>(e.value), 2.0f);
        break;
    case EventType::WaveCleared:
        showBanner("WAVE CLEARED", 0, 2.0f);
        break;
    case EventType::PlayerHurt:
        if (e.entity == localPlayer) {
            damageFlash_ = 1.0f;
            heartPulse_ = 1.0f;
        }
        break;
    case EventType::PlayerDied:
        if (e.entity == localPlayer) {
            localDead_ = true;
            gameOverTime_ = 0.0f;
        }
        break;
    default:
        break;
    }
}

void Hud::update(float dt) noexcept {
    bannerTime_ = std::max(0.0f, bannerTime_ - dt);
    damageFlash_ = std::max(0.0f, damageFlash_ - dt * 3.0f);
    heartPulse_ = std::max(0.0f, heartPulse_ - dt * 4.0f);
    if (localDead_) gameOverTime_ += dt;
}

void Hud::draw(gpu::SpriteBatch& batch, SDL_GPUTexture* atlas, const World& world, EntityId localPlayer,
               Vec2 view, bool paused) const {
    std::array<char, 48> buf{};
    const Player& p = world.players()[localPlayer.index];
    const WeaponTuning& wt = world.weaponTuning();

    // Damage flash: red tint over the whole view.
    if (damageFlash_ > 0.0f) {
        batch.drawRect(gpu::Layer::Ui, atlas, {0, 0}, view, {200, 20, 30, alpha(damageFlash_ * 0.3f)});
    }

    // Health: hearts, top-left.
    const int maxHp = world.playerTuning().maxHp;
    for (int i = 0; i < maxHp; ++i) {
        const bool full = i < p.hp;
        const float bump = (full && i == p.hp - 1) ? std::round(heartPulse_ * -2.0f) : 0.0f;
        batch.draw(gpu::Layer::Ui, atlas,
                   {full ? sprites::kHeartFull : sprites::kHeartEmpty,
                    {6.0f + static_cast<float>(i) * 9.0f, 6.0f + bump}, 0.0f, gpu::kWhite, {0.0f, 0.0f}});
    }

    // Wave + enemies, top-left under the hearts.
    if (world.wave() > 0) {
        ui::drawText(batch, atlas, fmt(buf, "WAVE {}", world.wave()), {6, 17}, kAccent);
        const std::uint32_t remaining = world.enemiesAlive() + world.enemiesPendingSpawn();
        ui::drawText(batch, atlas, fmt(buf, "ENEMIES {}", remaining), {6, 25}, kTextDim);
    }

    // Kills, top-right.
    {
        const std::string_view s = fmt(buf, "KILLS {}", p.kills);
        ui::drawText(batch, atlas, s, {view.x - 6.0f - ui::textWidth(s), 6.0f}, kTextDim);
    }

    // Ammo, bottom-right: count + pips, or reload bar.
    {
        const float right = view.x - 6.0f;
        const float bottom = view.y - 6.0f;
        if (p.reloadTicks > 0) {
            const float t = 1.0f - static_cast<float>(p.reloadTicks) / static_cast<float>(wt.reloadTicks);
            constexpr float kBarW = 50.0f;
            ui::drawText(batch, atlas, "RELOADING", {right - ui::textWidth("RELOADING"), bottom - 14.0f}, kAccent);
            batch.drawRect(gpu::Layer::Ui, atlas, {right - kBarW, bottom - 4.0f}, {kBarW, 4.0f}, {30, 28, 40, 200});
            batch.drawRect(gpu::Layer::Ui, atlas, {right - kBarW, bottom - 4.0f}, {std::round(kBarW * t), 4.0f},
                           kAccent);
        } else {
            const std::string_view s = fmt(buf, "{}/{}", p.ammo, wt.magazine);
            const gpu::Color c = p.ammo == 0 ? kDanger : (p.ammo <= wt.magazine / 4 ? kAccent : gpu::kWhite);
            ui::drawText(batch, atlas, s, {right - ui::textWidth(s, 2), bottom - 20.0f}, c, 2);
            for (int i = 0; i < wt.magazine; ++i) {
                const float x = right - static_cast<float>(wt.magazine - i) * 3.0f + 1.0f;
                batch.draw(gpu::Layer::Ui, atlas,
                           {i < p.ammo ? sprites::kAmmoFull : sprites::kAmmoEmpty, {x, bottom - 4.0f}, 0.0f,
                            gpu::kWhite, {0.0f, 0.0f}});
            }
        }
    }

    // Centre banner: quick fade in, hold, fade out.
    if (bannerTime_ > 0.0f && !localDead_) {
        const float elapsed = bannerDuration_ - bannerTime_;
        const float a = std::min({elapsed * 6.0f, bannerTime_ * 2.0f, 1.0f});
        ui::drawTextCentered(batch, atlas, banner_.data(), view.x * 0.5f, std::round(view.y * 0.28f),
                             {255, 255, 255, alpha(a)}, 3);
    }

    if (localDead_) {
        const float t = std::min(1.0f, gameOverTime_ * 1.5f);
        batch.drawRect(gpu::Layer::Ui, atlas, {0, 0}, view, {10, 6, 14, alpha(t * 0.6f)});
        const float cy = std::round(view.y * 0.5f);
        ui::drawTextCentered(batch, atlas, "GAME OVER", view.x * 0.5f, cy - 30.0f, {kDanger.r, kDanger.g, kDanger.b, alpha(t)}, 4);
        ui::drawTextCentered(batch, atlas, fmt(buf, "WAVE {}   KILLS {}", world.wave(), p.kills), view.x * 0.5f,
                             cy + 2.0f, {255, 255, 255, alpha(t)}, 2);
        if (gameOverTime_ > 1.0f && std::fmod(gameOverTime_, 1.0f) < 0.7f) {
            ui::drawTextCentered(batch, atlas, "PRESS R TO RESTART", view.x * 0.5f, cy + 24.0f, kAccent);
        }
    } else if (paused) {
        batch.drawRect(gpu::Layer::Ui, atlas, {0, 0}, view, {10, 6, 14, 150});
        const float cy = std::round(view.y * 0.5f);
        ui::drawTextCentered(batch, atlas, "PAUSED", view.x * 0.5f, cy - 16.0f, gpu::kWhite, 3);
        ui::drawTextCentered(batch, atlas, "ESC RESUME    Q QUIT", view.x * 0.5f, cy + 6.0f, kTextDim);
    }
}

} // namespace td
