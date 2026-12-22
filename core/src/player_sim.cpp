// Player movement and weapon handling, shared by the World and client prediction.
#include "core/player_sim.hpp"

#include "core/rng.hpp"
#include "world_internal.hpp"

#include <algorithm>

namespace td {

using detail::approach;
using detail::decrement;

namespace {

void stepWeapon(Player& p, const PlayerInput& in, Tick tick, std::uint64_t seed, const PlayerTuning& t,
                PlayerSimOutput& out) noexcept {
    const WeaponDef& w = weaponDef(p.weapon);
    decrement(p.fireCooldown);
    if (p.ticksSinceShot < 0xffff) ++p.ticksSinceShot;
    if (p.ticksSinceShot > w.fireInterval + 1) p.bloom = std::max(0.0f, p.bloom - w.spreadRecovery);

    if (p.reloadTicks > 0) {
        if (--p.reloadTicks == 0) {
            // Tactical reload keeps the chambered round: magazine + 1.
            const bool empty = p.ammo == 0;
            p.ammo = empty ? w.magazine : w.magazine + 1;
            out.push({EventType::ReloadFinished, Team::Player, p.id, p.pos, {}, empty ? 1 : 0});
        }
        return;
    }

    const bool wantsReload = in.has(InputButton::Reload) && p.ammo <= w.magazine;
    if (wantsReload || (in.has(InputButton::Fire) && p.ammo <= 0 && p.fireCooldown == 0)) {
        const bool empty = p.ammo == 0;
        p.reloadTicks = p.reloadTotal = empty ? w.emptyReloadTicks : w.reloadTicks;
        out.push({EventType::ReloadStarted, Team::Player, p.id, p.pos, {}, empty ? 1 : 0});
        return;
    }

    if (in.has(InputButton::Fire) && p.fireCooldown == 0 && p.ammo > 0) {
        const float speedFraction = length(p.vel) / t.maxSpeed;
        const float spread = currentSpread(w, p.bloom, speedFraction);
        const float angle = in.aimAngle + spread * shotRandom(seed, p.id.index, tick);
        out.fired = true;
        out.shot = {p.pos, p.pos + fromAngle(in.aimAngle) * w.muzzleOffset, angle};
        --p.ammo;
        p.fireCooldown = w.fireInterval;
        p.ticksSinceShot = 0;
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
