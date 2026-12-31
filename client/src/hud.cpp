#include "hud.hpp"

#include "core/pickups.hpp"
#include "core/weapons.hpp"
#include "text.hpp"
#include "ui_style.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <numbers>
#include <string_view>

namespace td {

namespace {

using ui::kAccent;
using ui::kDanger;
using ui::kHealth;
using ui::kArmor;
using ui::kOverheal;
using ui::kText;
using ui::kTextDim;
constexpr float kKillFeedSeconds = 6.0f;
constexpr float kMoneyPopupSeconds = 1.6f;
constexpr float kPickupToastSeconds = 1.8f;
constexpr gpu::Color kMoney{150, 210, 120, 255};
constexpr float kHitDirSeconds = 0.8f;   // damage direction arc lifetime (full strength the first third)
constexpr float kHitDirMerge = 0.35f;    // radians: a new hit this close to an arc refreshes it
constexpr float kHitDirRadius = 26.0f;   // virtual px from the player
constexpr float kHitDirHalfArc = 0.42f;  // radians
constexpr float kHitMarkerSeconds = 0.16f;
constexpr float kKillMarkerSeconds = 0.3f;

// Mission: phases where the player is legitimately not spawned (no death screen).
bool betweenStages(const netclient::ViewState& v) noexcept {
    return v.rules.mode == GameMode::Mission &&
           (v.phase == MatchPhase::Shop || v.phase == MatchPhase::MissionComplete);
}

// Formats into a stack buffer; std::format_to_n never allocates for these types.
template <std::size_t N, class... Args>
std::string_view fmt(std::array<char, N>& buf, std::format_string<Args...> f, Args&&... args) {
    const auto res = std::format_to_n(buf.data(), N, f, std::forward<Args>(args)...);
    return {buf.data(), static_cast<std::size_t>(std::min<std::ptrdiff_t>(res.size, N))};
}

std::uint8_t alpha(float t) noexcept {
    return static_cast<std::uint8_t>(std::lround(std::clamp(t, 0.0f, 1.0f) * 255.0f));
}

gpu::Color withAlpha(gpu::Color c, float a) noexcept { return {c.r, c.g, c.b, alpha(a)}; }

std::string_view nameOf(const netclient::ViewState& v, std::uint8_t slot) noexcept {
    if (slot >= v.names.size()) return "?";
    const std::string_view n = v.names[slot].view();
    return n.empty() ? std::string_view{"?"} : n;
}

std::uint32_t secondsCeil(std::uint32_t ticks) noexcept { return (ticks + kTickRate - 1) / kTickRate; }

// Active players sorted by score (kills desc, deaths asc, slot). Returns the count.
std::size_t ranking(const netclient::ViewState& v, std::array<std::uint8_t, World::kMaxPlayers>& out) noexcept {
    std::size_t n = 0;
    for (std::size_t i = 0; i < v.players.size(); ++i)
        if (v.players[i].active) out[n++] = static_cast<std::uint8_t>(i);
    std::sort(out.begin(), out.begin() + static_cast<std::ptrdiff_t>(n), [&](std::uint8_t a, std::uint8_t b) {
        const Player& pa = v.players[a];
        const Player& pb = v.players[b];
        if (pa.kills != pb.kills) return pa.kills > pb.kills;
        if (pa.deaths != pb.deaths) return pa.deaths < pb.deaths;
        return a < b;
    });
    return n;
}

} // namespace

void Hud::reset() noexcept { *this = Hud{}; }

void Hud::showBanner(std::string_view text, float seconds) noexcept {
    const std::size_t n = std::min(text.size(), banner_.size() - 1);
    std::copy_n(text.data(), n, banner_.data());
    banner_[n] = '\0';
    bannerTime_ = bannerDuration_ = seconds;
}

void Hud::onEvent(const Event& e, std::uint8_t localSlot) noexcept {
    const bool local = e.team == Team::Player && e.entity.index == localSlot;
    std::array<char, 32> buf{};
    switch (e.type) {
    case EventType::WaveStarted:
        showBanner(fmt(buf, "WAVE {}", e.value), 2.0f);
        break;
    case EventType::WaveCleared:
        showBanner("WAVE CLEARED", 2.0f);
        break;
    case EventType::StageStarted:
        showBanner(fmt(buf, "STAGE {}", e.value + 1), 2.0f);
        break;
    case EventType::StageCleared:
        showBanner("STAGE CLEAR", 2.4f);
        break;
    case EventType::MoneyEarned:
        if (local) {
            std::move_backward(money_.begin(), money_.end() - 1, money_.end());
            money_[0] = {e.value, 0.0f};
            moneyCount_ = std::min(moneyCount_ + 1, kMoneyPopups);
        }
        break;
    case EventType::PickedUp:
        if (local && e.value >= 0 && static_cast<std::size_t>(e.value) < kPickupTypeCount) {
            std::move_backward(pickups_.begin(), pickups_.end() - 1, pickups_.end());
            pickups_[0] = {static_cast<PickupType>(e.value), 0.0f};
            pickupCount_ = std::min(pickupCount_ + 1, kPickupToasts);
        }
        break;
    case EventType::RoundStarted:
        showBanner("FIGHT", 1.5f);
        kills_ = {};
        killCount_ = 0;
        break;
    case EventType::PlayerHurt:
        if (local) {
            damageFlash_ = 1.0f;
            hpPulse_ = 1.0f;
            if (e.dir.x != 0.0f || e.dir.y != 0.0f) {
                // dir is the way the hit travelled; the attacker is the other way.
                const float a = std::atan2(-e.dir.y, -e.dir.x);
                std::size_t i = 0;
                for (; i < hitDirCount_; ++i) {
                    const float d = std::remainder(hitDirs_[i].angle - a, 2.0f * std::numbers::pi_v<float>);
                    if (std::abs(d) < kHitDirMerge) break;
                }
                if (i == hitDirCount_) hitDirCount_ = std::min(hitDirCount_ + 1, kHitDirections);
                i = std::min(i, hitDirCount_ - 1);
                std::move_backward(hitDirs_.begin(), hitDirs_.begin() + static_cast<std::ptrdiff_t>(i),
                                   hitDirs_.begin() + static_cast<std::ptrdiff_t>(i) + 1);
                hitDirs_[0] = {a, 0.0f};
            }
        } else if (e.source == localSlot) {
            hitMarker_ = kHitMarkerSeconds;
        }
        break;
    case EventType::EnemyHurt:
        if (e.source == localSlot) hitMarker_ = kHitMarkerSeconds;
        break;
    case EventType::EnemyDied:
        if (e.source == localSlot) killMarker_ = kKillMarkerSeconds;
        break;
    case EventType::WeaponSwitched:
        if (local) weaponList_ = 2.0f;
        break;
    case EventType::PlayerKilled: {
        if (local) killedBy_ = static_cast<std::uint8_t>(e.value);
        else if (e.value == localSlot) killMarker_ = kKillMarkerSeconds;
        std::move_backward(kills_.begin(), kills_.end() - 1, kills_.end());
        kills_[0] = {static_cast<std::uint8_t>(e.value), static_cast<std::uint8_t>(e.entity.index), 0.0f};
        killCount_ = std::min(killCount_ + 1, kKillFeed);
        break;
    }
    default:
        break;
    }
}

void Hud::drawWeapon(gpu::SpriteBatch& batch, SDL_GPUTexture* atlas, const Player& p, Vec2 view) const {
    // Weapon + ammo, bottom-right: rounds loaded large, capacity small.
    std::array<char, 48> buf{};
    const WeaponDef& wd = weaponDef(p.weapon);
    const float right = view.x - 6.0f;
    const float bottom = view.y - 6.0f;
    const bool drawing = p.switchTicks > 0;
    ui::drawText(batch, atlas, wd.name, {right - ui::textWidth(wd.name), bottom - 26.0f}, drawing ? kAccent : kTextDim);

    // After a switch, the owned guns for a moment, in slot order with their keys.
    if (weaponList_ > 0.0f) {
        const float a = std::min(1.0f, weaponList_ * 2.0f);
        float x = right;
        for (std::size_t i = kWeaponCount; i-- > 0;) {
            const WeaponType w = kWeaponSlots[i];
            if (!p.owns(w)) continue;
            const std::string_view s = fmt(buf, "{} {}", i + 1, weaponDef(w).name);
            x -= ui::textWidth(s);
            const bool current = p.weapon == w;
            ui::drawText(batch, atlas, s, {x, bottom - 36.0f}, withAlpha(current ? kText : kTextDim, current ? a : a * 0.6f));
            x -= 8.0f;
        }
    }

    // Pickup toasts: "M4 [1]" (weapon, with its key), "5.56 AMMO", "MEDKIT".
    for (std::size_t i = 0; i < pickupCount_; ++i) {
        const PickupToast& t = pickups_[i];
        const PickupDef& d = pickupDef(t.type);
        const float a = std::min(1.0f, (kPickupToastSeconds - t.age) * 3.0f);
        const std::string_view s =
            d.kind == PickupKind::Weapon ? fmt(buf, "{} [{}]", d.label, weaponSlot(d.weapon) + 1)
            : d.kind == PickupKind::Ammo   ? fmt(buf, "{} AMMO", d.label)
            : d.kind == PickupKind::Armor  ? std::string_view{d.label}
                                           : std::string_view{"MEDKIT"};
        const float y = std::round(bottom - 46.0f - static_cast<float>(i) * 8.0f - std::min(t.age * 20.0f, 3.0f));
        ui::drawText(batch, atlas, s, {right - ui::textWidth(s), y},
                     withAlpha(d.kind == PickupKind::Health ? kHealth
                               : d.kind == PickupKind::Armor ? kArmor
                                                             : kText,
                               a));
    }

    const auto reloadBar = [&](float t) {
        constexpr float kBarW = 48.0f;
        batch.drawRect(gpu::Layer::Ui, atlas, {right - kBarW, bottom - 3.0f}, {kBarW, 3.0f}, {20, 20, 18, 200});
        batch.drawRect(gpu::Layer::Ui, atlas, {right - kBarW, bottom - 3.0f}, {std::round(kBarW * t), 3.0f}, kAccent);
    };
    const float reloadT =
        1.0f - static_cast<float>(p.reloadTicks) / static_cast<float>(std::max<std::uint16_t>(p.reloadTotal, 1));
    if (p.reloadTicks > 0 && !wd.shellFed()) {
        ui::drawText(batch, atlas, "RELOADING", {right - ui::textWidth("RELOADING"), bottom - 14.0f}, kAccent);
        reloadBar(reloadT);
        return;
    }
    // Shell-fed weapons show the count going up while loading, with a bar per shell.
    const bool loading = p.reloadTicks > 0;
    const float lift = loading ? 4.0f : 0.0f;
    const std::int32_t ammo = p.mag();
    // Limited ammo (missions): the spare rounds; otherwise the capacity.
    const std::int32_t spare = p.spare();
    const std::string_view cap = fmt(buf, "/{}", spare >= 0 ? spare : wd.magazine);
    const float capW = ui::textWidth(cap);
    ui::drawText(batch, atlas, cap, {right - capW, bottom - 5.0f - lift}, kTextDim);
    const gpu::Color c = drawing ? kTextDim : ammo == 0 ? kDanger : (ammo <= wd.magazine / 4 ? kAccent : kText);
    const std::string_view s = fmt(buf, "{}", ammo);
    const float countX = right - capW - 2.0f - ui::textWidth(s, 2);
    ui::drawText(batch, atlas, s, {countX, bottom - 10.0f - lift}, c, 2);
    if (loading) reloadBar(reloadT);
    // Dry with nothing to reload: point at the melee strike.
    if (ammo == 0 && spare == 0 && !loading) {
        constexpr std::string_view kHint = "RMB/V MELEE";
        ui::drawText(batch, atlas, kHint, {countX - 6.0f - ui::textWidth(kHint), bottom - 5.0f}, kAccent);
    }
}

// Red arcs around the player on the side the hits came from.
void Hud::drawDamageDirections(gpu::SpriteBatch& batch, SDL_GPUTexture* atlas, Vec2 center) const {
    constexpr int kSteps = 24;
    for (std::size_t i = 0; i < hitDirCount_; ++i) {
        const HitDirection& h = hitDirs_[i];
        const float fade = std::clamp((kHitDirSeconds - h.age) / (kHitDirSeconds * (2.0f / 3.0f)), 0.0f, 1.0f);
        // Pops out slightly when fresh.
        const float radius = kHitDirRadius + 4.0f * std::max(0.0f, 1.0f - h.age * 6.0f);
        for (int s = 0; s <= kSteps; ++s) {
            const float t = static_cast<float>(s) / static_cast<float>(kSteps) * 2.0f - 1.0f; // -1..1
            const float a = h.angle + t * kHitDirHalfArc;
            const float taper = 1.0f - t * t; // strongest in the middle
            const float r = radius + 2.0f * taper; // bulges outward: reads as a pointer
            const Vec2 pt{std::round(center.x + std::cos(a) * r - 1.0f), std::round(center.y + std::sin(a) * r - 1.0f)};
            const float k = fade * (0.35f + 0.65f * taper);
            batch.drawRect(gpu::Layer::Ui, atlas, pt + Vec2{1.0f, 1.0f}, {2.0f, 2.0f}, {0, 0, 0, alpha(k * 0.6f)});
            batch.drawRect(gpu::Layer::Ui, atlas, pt, {2.0f, 2.0f}, {235, 40, 30, alpha(k)});
        }
    }
}

// Four small diagonal ticks around the crosshair: white for a hit, red (and a
// little longer) for a kill.
void Hud::drawHitMarker(gpu::SpriteBatch& batch, SDL_GPUTexture* atlas, Vec2 c) const {
    const bool kill = killMarker_ > 0.0f;
    if (!kill && hitMarker_ <= 0.0f) return;
    const float t = kill ? 1.0f - killMarker_ / kKillMarkerSeconds : 1.0f - hitMarker_ / kHitMarkerSeconds;
    const float a = 1.0f - t * t;
    constexpr int inner = 3;
    constexpr int len = 3;
    const gpu::Color col = kill ? gpu::Color{240, 50, 40, alpha(a)} : gpu::Color{255, 255, 255, alpha(a)};
    const gpu::Color shadow{0, 0, 0, alpha(a * 0.6f)};
    constexpr std::array<std::pair<float, float>, 4> kDiag{{{-1, -1}, {1, -1}, {-1, 1}, {1, 1}}};
    for (int pass = 0; pass < 2; ++pass) {
        const gpu::Color color = pass == 0 ? shadow : col;
        const Vec2 off = pass == 0 ? Vec2{1.0f, 1.0f} : Vec2{};
        for (const auto& [sx, sy] : kDiag) {
            for (int k = inner; k < inner + len; ++k) {
                const float d = static_cast<float>(k);
                const Vec2 pt{c.x + sx * d, c.y + sy * d};
                batch.drawRect(gpu::Layer::Ui, atlas, pt + off, {1.0f, 1.0f}, color);
            }
        }
    }
}

void Hud::update(float dt, const netclient::ViewState& view) noexcept {
    time_ += dt;
    bannerTime_ = std::max(0.0f, bannerTime_ - dt);
    damageFlash_ = std::max(0.0f, damageFlash_ - dt * 3.0f);
    hpPulse_ = std::max(0.0f, hpPulse_ - dt * 4.0f);
    weaponList_ = std::max(0.0f, weaponList_ - dt);
    hitMarker_ = std::max(0.0f, hitMarker_ - dt);
    killMarker_ = std::max(0.0f, killMarker_ - dt);
    for (std::size_t i = 0; i < hitDirCount_; ++i) hitDirs_[i].age += dt;
    while (hitDirCount_ > 0 && hitDirs_[hitDirCount_ - 1].age > kHitDirSeconds) --hitDirCount_;
    for (std::size_t i = 0; i < killCount_; ++i) kills_[i].age += dt;
    while (killCount_ > 0 && kills_[killCount_ - 1].age > kKillFeedSeconds) --killCount_;
    for (std::size_t i = 0; i < moneyCount_; ++i) money_[i].age += dt;
    while (moneyCount_ > 0 && money_[moneyCount_ - 1].age > kMoneyPopupSeconds) --moneyCount_;
    for (std::size_t i = 0; i < pickupCount_; ++i) pickups_[i].age += dt;
    while (pickupCount_ > 0 && pickups_[pickupCount_ - 1].age > kPickupToastSeconds) --pickupCount_;

    const Player* p = view.local();
    const bool dead = p && p->active && !p->alive && !betweenStages(view);
    if (dead && !localDead_) deadTime_ = 0.0f;
    localDead_ = dead;
    if (localDead_) deadTime_ += dt;
    failTime_ = view.gameOver ? failTime_ + dt : 0.0f;
}

void Hud::draw(gpu::SpriteBatch& batch, SDL_GPUTexture* atlas, const netclient::ViewState& v,
               const Options& opt) const {
    const Vec2 view = opt.viewSize;
    const Player* lp = v.local();
    if (!lp) return;
    const Player& p = *lp;
    const bool dm = v.rules.mode == GameMode::Deathmatch;
    const bool mission = v.rules.mode == GameMode::Mission;
    const bool coop = mission && opt.online;
    std::array<char, 48> buf{};

    // Damage flash: red tint over the whole view.
    if (damageFlash_ > 0.0f) {
        batch.drawRect(gpu::Layer::Ui, atlas, {0, 0}, view, {170, 10, 14, alpha(damageFlash_ * 0.28f)});
    }

    const float bottom = view.y - 6.0f;

    if (p.god) ui::drawTextCentered(batch, atlas, "GOD MODE", view.x * 0.5f, 6.0f, kDanger);

    if (p.alive) drawDamageDirections(batch, atlas, opt.playerScreen);
    if (p.alive) {
        // Health, bottom-left: number + bar. Low health turns the bar red.
        {
            const int maxHp = std::max(1, p.maxHp > 0 ? p.maxHp : opt.tuning.maxHp);
            const int hp = std::max(0, p.hp);
            const float frac = static_cast<float>(hp) / static_cast<float>(maxHp);
            const gpu::Color barColor = frac <= 0.3f ? kDanger : kHealth;
            const float bump = std::round(hpPulse_ * -2.0f);
            constexpr float kBarW = 64.0f;
            ui::drawText(batch, atlas, fmt(buf, "{}", hp), {6.0f, bottom - 16.0f + bump},
                         frac <= 0.3f ? kDanger : hp > maxHp ? kOverheal : kText, 2);
            ui::drawText(batch, atlas, "HP", {6.0f + ui::textWidth(fmt(buf, "{}", hp), 2) + 3.0f, bottom - 11.0f},
                         kTextDim);
            batch.drawRect(gpu::Layer::Ui, atlas, {6.0f, bottom - 3.0f}, {kBarW, 3.0f}, {20, 20, 18, 200});
            batch.drawRect(gpu::Layer::Ui, atlas, {6.0f, bottom - 3.0f}, {std::round(kBarW * std::min(frac, 1.0f)), 3.0f},
                           barColor);
            // Medkit overheal (past maxHp, up to medkitHpCap): a second bar over the full one.
            if (hp > maxHp) {
                const float over = static_cast<float>(hp - maxHp) /
                                   static_cast<float>(std::max(1, medkitHpCap(maxHp) - maxHp));
                batch.drawRect(gpu::Layer::Ui, atlas, {6.0f, bottom - 3.0f},
                               {std::round(kBarW * std::min(over, 1.0f)), 3.0f}, kOverheal);
            }
            // Armor vest: a thin bar just under the health bar, with its points beside it.
            if (p.armor > 0) {
                const float af = static_cast<float>(std::min(p.armor, kMaxArmor)) / static_cast<float>(kMaxArmor);
                batch.drawRect(gpu::Layer::Ui, atlas, {6.0f, bottom + 1.0f}, {kBarW, 2.0f}, {20, 20, 18, 200});
                batch.drawRect(gpu::Layer::Ui, atlas, {6.0f, bottom + 1.0f}, {std::max(1.0f, std::round(kBarW * af)), 2.0f},
                               kArmor);
                ui::drawText(batch, atlas, fmt(buf, "AR {}", p.armor), {6.0f + kBarW + 4.0f, bottom - 3.0f}, kArmor);
            }
        }

        drawWeapon(batch, atlas, p, view);
    }

    if (dm) {
        drawDeathmatch(batch, atlas, v, view);
    } else if (mission) {
        // Stage + enemies left, top-left; money (with "+$N" popups), top-right.
        ui::drawText(batch, atlas, fmt(buf, "STAGE {}/{}", v.stage + 1, opt.stageCount), {6, 6}, kAccent);
        ui::drawText(batch, atlas, fmt(buf, "HOSTILES {}", v.enemiesRemaining), {6, 14}, kTextDim);
        const std::string_view s = fmt(buf, "${}", p.money);
        ui::drawText(batch, atlas, s, {view.x - 6.0f - ui::textWidth(s, 2), 6.0f}, kMoney, 2);
        for (std::size_t i = 0; i < moneyCount_; ++i) {
            const MoneyPopup& m = money_[i];
            const float a = std::min(1.0f, (kMoneyPopupSeconds - m.age) * 3.0f);
            const std::string_view g = fmt(buf, "+${}", m.amount);
            const float y = std::round(20.0f + static_cast<float>(i) * 8.0f - std::min(m.age * 20.0f, 3.0f));
            ui::drawText(batch, atlas, g, {view.x - 6.0f - ui::textWidth(g), y}, withAlpha(kMoney, a));
        }
        if (coop) {
            drawTeam(batch, atlas, v);
            drawKillFeed(batch, atlas, v, view, 54.0f); // below the money popups
        }
    } else {
        // Wave + enemies, top-left; kills, top-right.
        if (v.wave > 0) {
            ui::drawText(batch, atlas, fmt(buf, "WAVE {}", v.wave), {6, 6}, kAccent);
            ui::drawText(batch, atlas, fmt(buf, "HOSTILES {}", v.enemiesRemaining), {6, 14}, kTextDim);
        }
        const std::string_view s = fmt(buf, "KILLS {}", p.kills);
        ui::drawText(batch, atlas, s, {view.x - 6.0f - ui::textWidth(s), 6.0f}, kTextDim);
    }

    // Centre banner: quick fade in, hold, fade out.
    if (bannerTime_ > 0.0f && (!localDead_ || (coop && !v.gameOver)) &&
        (v.phase == MatchPhase::Playing || v.phase == MatchPhase::StageCleared)) {
        const float elapsed = bannerDuration_ - bannerTime_;
        const float a = std::min({elapsed * 6.0f, bannerTime_ * 2.0f, 1.0f});
        ui::drawTextCentered(batch, atlas, banner_.data(), view.x * 0.5f, std::round(view.y * 0.28f),
                             {255, 255, 255, alpha(a)}, 3);
    }

    const float cx = view.x * 0.5f;
    const float cy = std::round(view.y * 0.5f);
    if (dm && v.phase == MatchPhase::Intermission) {
        batch.drawRect(gpu::Layer::Ui, atlas, {0, 0}, view, {10, 6, 14, 170});
        std::array<std::uint8_t, World::kMaxPlayers> order{};
        const std::size_t n = ranking(v, order);
        const bool draw = n == 0 || (n > 1 && v.players[order[0]].kills == v.players[order[1]].kills);
        const std::string_view title = draw ? std::string_view{"DRAW"} : fmt(buf, "{} WINS", nameOf(v, order[0]));
        ui::drawTextCentered(batch, atlas, title, cx, 28.0f, n > 0 && order[0] == v.localSlot && !draw ? kAccent : gpu::kWhite, 3);
        drawScoreboard(batch, atlas, v, view, 56.0f);
        // phaseTicks counts down during intermission.
        ui::drawTextCentered(batch, atlas, fmt(buf, "NEXT ROUND IN {}", secondsCeil(v.phaseTicks)), cx, view.y - 20.0f,
                             kTextDim);
    } else if (localDead_ && dm) {
        const float t = std::min(1.0f, deadTime_ * 2.0f);
        batch.drawRect(gpu::Layer::Ui, atlas, {0, 0}, view, {10, 6, 14, alpha(t * 0.35f)});
        const std::string_view by = killedBy_ == kNoSlot || killedBy_ == v.localSlot
                                        ? std::string_view{"YOU DIED"}
                                        : fmt(buf, "KILLED BY {}", nameOf(v, killedBy_));
        ui::drawTextCentered(batch, atlas, by, cx, cy - 28.0f, withAlpha(kDanger, t), 2);
        std::array<char, 32> b2{};
        ui::drawTextCentered(batch, atlas, fmt(b2, "RESPAWN IN {}", secondsCeil(p.respawnTicks)), cx, cy - 8.0f,
                             withAlpha(kText, t));
    } else if (mission && v.phase == MatchPhase::MissionComplete) {
        batch.drawRect(gpu::Layer::Ui, atlas, {0, 0}, view, {10, 6, 14, 190});
        ui::drawTextCentered(batch, atlas, "MISSION COMPLETE", cx, cy - 34.0f, kAccent, 4);
        ui::drawTextCentered(batch, atlas, fmt(buf, "{} STAGES   KILLS {}   ${}", opt.stageCount, p.kills, p.money),
                             cx, cy + 2.0f, gpu::kWhite, 2);
        if (std::fmod(time_, 1.0f) < 0.7f)
            ui::drawTextCentered(batch, atlas, coop ? "R PLAY AGAIN    Q LEAVE" : "ENTER OR Q: MISSIONS", cx, cy + 26.0f, kAccent);
    } else if (mission && v.gameOver) {
        const float t = std::min(1.0f, failTime_ * 1.5f);
        batch.drawRect(gpu::Layer::Ui, atlas, {0, 0}, view, {10, 6, 14, alpha(t * 0.6f)});
        ui::drawTextCentered(batch, atlas, "MISSION FAILED", cx, cy - 30.0f, withAlpha(kDanger, t), 4);
        ui::drawTextCentered(batch, atlas, fmt(buf, "STAGE {}/{}   KILLS {}", v.stage + 1, opt.stageCount, p.kills), cx,
                             cy + 2.0f, {255, 255, 255, alpha(t)}, 2);
        if (failTime_ > 1.0f && std::fmod(failTime_, 1.0f) < 0.7f)
            ui::drawTextCentered(batch, atlas,
                                 coop ? "R RESTART MISSION    Q LEAVE" : "R RESTART MISSION    Q MISSIONS", cx, cy + 24.0f, kAccent);
    } else if (localDead_ && mission) {
        if (coop) drawSpectating(batch, atlas, v, opt);
    } else if (localDead_) {
        const float t = std::min(1.0f, deadTime_ * 1.5f);
        batch.drawRect(gpu::Layer::Ui, atlas, {0, 0}, view, {10, 6, 14, alpha(t * 0.6f)});
        ui::drawTextCentered(batch, atlas, "GAME OVER", cx, cy - 30.0f, withAlpha(kDanger, t), 4);
        ui::drawTextCentered(batch, atlas, fmt(buf, "WAVE {}   KILLS {}", v.wave, p.kills), cx, cy + 2.0f,
                             {255, 255, 255, alpha(t)}, 2);
        if (deadTime_ > 1.0f && v.gameOver && std::fmod(deadTime_, 1.0f) < 0.7f) {
            ui::drawTextCentered(batch, atlas, "R RESTART    Q MAIN MENU", cx, cy + 24.0f, kAccent);
        }
    }

    if (opt.showScores && ((dm && v.phase == MatchPhase::Playing) ||
                           (coop && !v.gameOver && !betweenStages(v)))) {
        batch.drawRect(gpu::Layer::Ui, atlas, {0, 0}, view, {10, 6, 14, 120});
        drawScoreboard(batch, atlas, v, view, 40.0f);
    }

    if (opt.paused) drawPause(batch, atlas, view, opt.online, mission);
}

void Hud::drawPause(gpu::SpriteBatch& batch, SDL_GPUTexture* atlas, Vec2 view, bool online, bool mission) const {
    const float cx = view.x * 0.5f;
    const float cy = std::round(view.y * 0.5f);
    batch.drawRect(gpu::Layer::Ui, atlas, {0, 0}, view, {10, 6, 14, 150});
    ui::drawTextCentered(batch, atlas, online ? "MENU" : "PAUSED", cx, cy - 16.0f, gpu::kWhite, 3);
    ui::drawTextCentered(batch, atlas, online    ? "ESC RESUME    Q LEAVE"
                         : mission ? "ESC RESUME    Q MISSIONS"
                                   : "ESC RESUME    Q MAIN MENU",
                         cx, cy + 6.0f, kTextDim);
}

void Hud::drawDeathmatch(gpu::SpriteBatch& batch, SDL_GPUTexture* atlas, const netclient::ViewState& v,
                         Vec2 view) const {
    std::array<char, 48> buf{};
    const Player& p = v.players[v.localSlot];

    // Top-left: frags, rank.
    std::array<std::uint8_t, World::kMaxPlayers> order{};
    const std::size_t n = ranking(v, order);
    std::size_t rank = 1;
    for (std::size_t i = 0; i < n; ++i)
        if (order[i] == v.localSlot) rank = i + 1;
    if (v.rules.fragLimit > 0)
        ui::drawText(batch, atlas, fmt(buf, "FRAGS {}/{}", p.kills, v.rules.fragLimit), {6, 6}, kAccent);
    else
        ui::drawText(batch, atlas, fmt(buf, "FRAGS {}", p.kills), {6, 6}, kAccent);
    ui::drawText(batch, atlas, fmt(buf, "RANK {}/{}  DEATHS {}", rank, n, p.deaths), {6, 14}, kTextDim);

    // Top-centre: round clock.
    if (v.rules.timeLimitTicks > 0 && v.phase == MatchPhase::Playing) {
        const std::uint32_t s = secondsCeil(v.roundTicksLeft());
        const gpu::Color c = s <= 30 ? kDanger : kText;
        ui::drawTextCentered(batch, atlas, fmt(buf, "{}:{:02}", s / 60, s % 60), view.x * 0.5f, 6.0f, c);
    }

    drawKillFeed(batch, atlas, v, view, 6.0f);
}

// Kill feed on the right, newest on top.
void Hud::drawKillFeed(gpu::SpriteBatch& batch, SDL_GPUTexture* atlas, const netclient::ViewState& v, Vec2 view,
                       float top) const {
    std::array<char, 48> buf{};
    float y = top;
    for (std::size_t i = 0; i < killCount_; ++i) {
        const Kill& k = kills_[i];
        const float a = std::min(1.0f, (kKillFeedSeconds - k.age) * 2.0f);
        const bool involvesMe = k.killer == v.localSlot || k.victim == v.localSlot;
        const gpu::Color c = withAlpha(involvesMe ? kAccent : kText, a);
        const std::string_view s = k.killer == kNoSlot || k.killer == k.victim
                                       ? fmt(buf, "{} DIED", nameOf(v, k.victim))
                                       : fmt(buf, "{} > {}", nameOf(v, k.killer), nameOf(v, k.victim));
        ui::drawText(batch, atlas, s, {view.x - 6.0f - ui::textWidth(s), y}, c);
        y += 8.0f;
    }
}

// Co-op: the other players under the stage info, with their health.
void Hud::drawTeam(gpu::SpriteBatch& batch, SDL_GPUTexture* atlas, const netclient::ViewState& v) const {
    std::array<char, 16> buf{};
    float y = 26.0f;
    for (std::size_t slot = 0; slot < v.players.size(); ++slot) {
        const Player& p = v.players[slot];
        if (!p.active || slot == v.localSlot) continue;
        const std::string_view hp = p.alive ? fmt(buf, "{}", std::max(0, p.hp)) : std::string_view{"DEAD"};
        const gpu::Color c = !p.alive ? kTextDim : p.hp <= 30 ? kDanger : kHealth;
        ui::drawText(batch, atlas, hp, {6.0f, y}, c);
        ui::drawText(batch, atlas, nameOf(v, static_cast<std::uint8_t>(slot)), {34.0f, y},
                     p.alive ? ui::kSlotTints[slot] : kTextDim);
        y += 8.0f;
    }
}

// Co-op: out until the next stage, watching a teammate (or our own body for a moment).
void Hud::drawSpectating(gpu::SpriteBatch& batch, SDL_GPUTexture* atlas, const netclient::ViewState& v,
                         const Options& opt) const {
    std::array<char, 48> buf{};
    const float cx = opt.viewSize.x * 0.5f;
    const float y = opt.viewSize.y - 44.0f;
    if (opt.spectated == kNoSlot) {
        ui::drawTextCentered(batch, atlas, "YOU DIED", cx, y, kDanger, 2);
        return;
    }
    ui::drawTextCentered(batch, atlas, fmt(buf, "SPECTATING {}", nameOf(v, opt.spectated)), cx, y, kText, 2);
    if (v.stage + 1 < opt.stageCount) ui::drawTextCentered(batch, atlas, "BACK NEXT STAGE", cx, y + 16.0f, kAccent);
    if (std::ranges::count_if(v.players, [](const Player& p) { return p.active && p.alive; }) > 1)
        ui::drawTextCentered(batch, atlas, "LMB/RMB SWITCH PLAYER", cx, y + 26.0f, kTextDim);
}

void Hud::drawScoreboard(gpu::SpriteBatch& batch, SDL_GPUTexture* atlas, const netclient::ViewState& v, Vec2 view,
                         float top) const {
    std::array<char, 24> buf{};
    std::array<std::uint8_t, World::kMaxPlayers> order{};
    const std::size_t n = ranking(v, order);
    constexpr float kWidth = 200.0f;
    constexpr float kRow = 9.0f;
    const float left = std::round((view.x - kWidth) * 0.5f);
    const float colKills = left + 140.0f;
    const float colDeaths = left + 175.0f;

    batch.drawRect(gpu::Layer::Ui, atlas, {left - 6.0f, top - 4.0f},
                   {kWidth + 12.0f, kRow * static_cast<float>(n + 1) + 8.0f}, {0, 0, 0, 140});
    ui::drawText(batch, atlas, "PLAYER", {left, top}, kTextDim);
    ui::drawText(batch, atlas, "K", {colKills, top}, kTextDim);
    ui::drawText(batch, atlas, "D", {colDeaths, top}, kTextDim);
    for (std::size_t i = 0; i < n; ++i) {
        const std::uint8_t slot = order[i];
        const Player& p = v.players[slot];
        const float y = top + kRow * static_cast<float>(i + 1);
        const gpu::Color c = slot == v.localSlot ? kAccent : kText;
        ui::drawText(batch, atlas, fmt(buf, "{}. {}", i + 1, nameOf(v, slot)), {left, y}, c);
        ui::drawText(batch, atlas, fmt(buf, "{}", p.kills), {colKills, y}, c);
        ui::drawText(batch, atlas, fmt(buf, "{}", p.deaths), {colDeaths, y}, c);
    }
}

void Hud::drawConnection(gpu::SpriteBatch& batch, SDL_GPUTexture* atlas, Vec2 view, std::string_view title,
                         std::string_view detail, bool canQuit) const {
    batch.drawRect(gpu::Layer::Ui, atlas, {0, 0}, view, {10, 6, 14, 255});
    const float cx = view.x * 0.5f;
    const float cy = std::round(view.y * 0.5f);
    // Animated dots while waiting.
    std::array<char, 48> buf{};
    const int dots = canQuit ? 0 : static_cast<int>(time_ * 3.0f) % 4;
    const std::string_view t = fmt(buf, "{}{}", title, std::string_view{"..."}.substr(0, static_cast<std::size_t>(dots)));
    ui::drawTextCentered(batch, atlas, t, cx, cy - 20.0f, canQuit ? kDanger : gpu::kWhite, 2);
    ui::drawTextCentered(batch, atlas, detail, cx, cy, kTextDim);
    ui::drawTextCentered(batch, atlas, canQuit ? "Q MAIN MENU" : "ESC CANCEL", cx, cy + 20.0f, kTextDim);
}

} // namespace td
