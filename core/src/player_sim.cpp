// Player movement and weapon handling, shared by the World and client prediction.
#include "core/player_sim.hpp"

#include "core/rng.hpp"
#include "world_internal.hpp"

#include <algorithm>

namespace td {

using detail::approach;
using detail::decrement;

namespace {

void startReload(Player& p, const WeaponDef& w, PlayerSimOutput& out) noexcept {
    p.reloadEmpty = p.mag() == 0;
    p.reloadTicks = p.reloadTotal = p.reloadEmpty ? w.emptyReloadTicks : w.reloadTicks;
    out.push({EventType::ReloadStarted, Team::Player, p.id, p.pos, {}, p.reloadEmpty ? 1 : 0, p.weapon});
}

// One reload step finished. Rounds come out of the spare ammo (infinite outside missions).
void advanceReload(Player& p, const WeaponDef& w, PlayerSimOutput& out) noexcept {
    if (!w.shellFed()) {
        // Tactical reload keeps the chambered round: magazine + 1.
        const std::int32_t target = p.reloadEmpty ? w.magazine : w.magazine + 1;
        if (target > p.mag()) p.mag() += p.takeSpare(target - p.mag());
        out.push({EventType::ReloadFinished, Team::Player, p.id, p.pos, {}, p.reloadEmpty ? 1 : 0, p.weapon});
        p.reloadEmpty = false;
        return;
    }
    // Shell-fed: every step adds one shell.
    const std::int32_t got = p.takeSpare(1);
    if (p.reloadEmpty) {
        // Port load: the shell went straight into the chamber, action closed. Ready to fire.
        p.mag() = got;
        p.reloadEmpty = false;
        out.push({EventType::ReloadFinished, Team::Player, p.id, p.pos, {}, 1, p.weapon});
    } else {
        p.mag() += got;
        out.push({EventType::ShellLoaded, Team::Player, p.id, p.pos, {}, p.mag(), p.weapon});
    }
    if (p.mag() < w.magazine && p.spare() != 0) p.reloadTicks = p.reloadTotal = w.shellTicks;
    else p.reloadTotal = 0;
}

void stepWeapon(Player& p, const PlayerInput& in, Tick tick, std::uint64_t seed, const PlayerTuning& t,
                PlayerSimOutput& out) noexcept {
    const bool trigger = in.has(InputButton::Fire);
    if (!trigger) p.triggerReleased = true;

    // Weapon switch: drops any reload in progress, then the new weapon has to be drawn.
    if (in.weapon != static_cast<std::uint8_t>(p.weapon) && p.owns(in.weapon)) {
        p.weapon = static_cast<WeaponType>(in.weapon);
        p.switchTicks = weaponDef(p.weapon).drawTicks;
        p.reloadTicks = p.reloadTotal = 0;
        p.reloadEmpty = false;
        p.fireCooldown = 0;
        p.bloom = 0.0f;
        p.ticksSinceShot = 0xffff;
        out.push({EventType::WeaponSwitched, Team::Player, p.id, p.pos, {}, 0, p.weapon});
    }

    const WeaponDef& w = weaponDef(p.weapon);
    decrement(p.fireCooldown);
    decrement(p.meleeCooldown);
    if (p.ticksSinceShot < 0xffff) ++p.ticksSinceShot;
    if (p.ticksSinceShot > w.fireInterval + 1) p.bloom = std::max(0.0f, p.bloom - w.spreadRecovery);
    if (w.pumpTicks > 0 && p.ticksSinceShot == w.pumpTicks)
        out.push({EventType::ActionCycled, Team::Player, p.id, p.pos, fromAngle(p.aim), 0, p.weapon});

    // Melee: always available, whatever is in hand. It drops a reload in progress,
    // takes priority over firing and leaves the gun briefly off target.
    if (!in.has(InputButton::Melee)) p.meleeReleased = true;
    else if (p.meleeReleased && p.meleeCooldown == 0) {
        p.meleeReleased = false;
        p.meleeCooldown = kMelee.cooldown;
        p.fireCooldown = std::max(p.fireCooldown, kMelee.recovery);
        p.reloadTicks = p.reloadTotal = 0;
        p.reloadEmpty = false;
        p.spawnProtectTicks = 0;
        out.melee = true;
        out.meleeAngle = in.aimAngle;
        out.push({EventType::Melee, Team::Player, p.id, p.pos, fromAngle(in.aimAngle), 0, p.weapon});
        if (p.switchTicks > 0) --p.switchTicks;
        return;
    }

    if (p.switchTicks > 0) {
        --p.switchTicks;
        return;
    }

    const bool pull = trigger && (w.automatic || p.triggerReleased);
    if (p.reloadTicks > 0) {
        // Shell-fed weapons can stop loading and fire whenever a round is chambered.
        const bool interrupt = w.shellFed() && pull && p.mag() > 0 && !p.reloadEmpty && p.fireCooldown == 0;
        if (!interrupt) {
            if (--p.reloadTicks == 0) advanceReload(p, w, out);
            return;
        }
        p.reloadTicks = p.reloadTotal = 0;
    }

    const bool hasSpare = p.spare() != 0;
    const bool wantsReload = in.has(InputButton::Reload) && p.mag() < w.capacity() && hasSpare;
    const bool empty = trigger && p.mag() <= 0 && p.fireCooldown == 0;
    if (wantsReload || (empty && hasSpare)) {
        startReload(p, w, out);
        return;
    }
    if (empty) {
        // Out of ammo altogether: one click per trigger pull.
        if (p.triggerReleased) out.push({EventType::DryFire, Team::Player, p.id, p.pos, {}, 0, p.weapon});
        p.triggerReleased = false;
        return;
    }

    if (pull && p.fireCooldown == 0 && p.mag() > 0) {
        const float speedFraction = length(p.vel) / t.maxSpeed;
        const float spread = currentSpread(w, p.bloom, speedFraction);
        const float angle = in.aimAngle + spread * shotRandom(seed, p.id.index, tick);
        out.fired = true;
        out.shot.origin = p.pos;
        out.shot.muzzle = p.pos + fromAngle(in.aimAngle) * w.muzzleOffset;
        out.shot.angle = angle;
        out.shot.weapon = p.weapon;
        out.shot.pellets = w.pellets;
        for (std::uint8_t i = 0; i < w.pellets; ++i)
            out.shot.pelletAngles[i] =
                w.pellets == 1 ? angle : angle + w.pelletSpread * pelletRandom(seed, p.id.index, tick, i);
        --p.mag();
        p.fireCooldown = w.fireInterval;
        p.ticksSinceShot = 0;
        p.triggerReleased = false;
        p.bloom = std::min(w.spreadMax - w.spreadMin, p.bloom + w.spreadPerShot);
        p.spawnProtectTicks = 0; // shooting gives up spawn protection
    }
}

} // namespace

void simulatePlayer(Player& p, const PlayerInput& in, Tick tick, std::uint64_t seed, const Tilemap& map,
                    const PlayerTuning& t, PlayerSimOutput& out) noexcept {
    decrement(p.invulnTicks);
    decrement(p.spawnProtectTicks);

    // Clamp analog input to the unit circle (no faster diagonals).
    Vec2 dir{std::clamp(in.moveX, -1.0f, 1.0f), std::clamp(in.moveY, -1.0f, 1.0f)};
    if (lengthSq(dir) > 1.0f) dir = normalizeOrZero(dir);

    const bool moving = lengthSq(dir) > 0.0f;
    const bool overspeed = lengthSq(p.vel) > t.maxSpeed * t.maxSpeed * 1.01f; // knockback
    const float rate = (moving && !overspeed) ? t.acceleration : t.friction;
    const float maxSpeed = t.maxSpeed * (in.has(InputButton::Walk) ? t.walkFactor : 1.0f);
    p.vel = approach(p.vel, dir * maxSpeed, rate * kTickDt);

    const Vec2 expected = p.pos + p.vel * kTickDt;
    const Vec2 newPos = moveAndCollide(map, p.bounds(t), p.vel * kTickDt);
    // Kill velocity on blocked axes so we don't "stick" pressing into walls.
    if (newPos.x != expected.x) p.vel.x = 0.0f;
    if (newPos.y != expected.y) p.vel.y = 0.0f;
    p.pos = newPos;
    p.aim = in.aimAngle;

    stepWeapon(p, in, tick, seed, t, out);
}

} // namespace td
