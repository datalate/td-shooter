// Player movement, weapons, projectiles and damage.
#include "core/collision.hpp"
#include "core/world.hpp"
#include "world_internal.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace td {

using detail::approach;
using detail::decrement;

void World::stepPlayer(Player& p, const PlayerInput& in) {
    const PlayerTuning& t = playerTuning_;
    decrement(p.invulnTicks);

    // Clamp analog input to the unit circle (no faster diagonals).
    Vec2 dir{std::clamp(in.moveX, -1.0f, 1.0f), std::clamp(in.moveY, -1.0f, 1.0f)};
    if (lengthSq(dir) > 1.0f) dir = normalizeOrZero(dir);

    const bool moving = lengthSq(dir) > 0.0f;
    const bool overspeed = lengthSq(p.vel) > t.maxSpeed * t.maxSpeed * 1.01f; // knockback
    const float rate = (moving && !overspeed) ? t.acceleration : t.friction;
    const float maxSpeed = t.maxSpeed * (in.has(InputButton::Walk) ? t.walkFactor : 1.0f);
    p.vel = approach(p.vel, dir * maxSpeed, rate * kTickDt);

    const Vec2 expected = p.pos + p.vel * kTickDt;
    const Vec2 newPos = moveAndCollide(map_, p.bounds(t), p.vel * kTickDt);
    // Kill velocity on blocked axes so we don't "stick" pressing into walls.
    if (newPos.x != expected.x) p.vel.x = 0.0f;
    if (newPos.y != expected.y) p.vel.y = 0.0f;
    p.pos = newPos;
    p.aim = in.aimAngle;

    stepWeapon(p, in);
}

void World::stepWeapon(Player& p, const PlayerInput& in) {
    const WeaponDef& w = weaponDef(p.weapon);
    decrement(p.fireCooldown);
    if (p.ticksSinceShot < 0xffff) ++p.ticksSinceShot;
    if (p.ticksSinceShot > w.fireInterval + 1) p.bloom = std::max(0.0f, p.bloom - w.spreadRecovery);

    if (p.reloadTicks > 0) {
        if (--p.reloadTicks == 0) {
            // Tactical reload keeps the chambered round: magazine + 1.
            const bool empty = p.ammo == 0;
            p.ammo = empty ? w.magazine : w.magazine + 1;
            emit({EventType::ReloadFinished, Team::Player, p.id, p.pos, {}, empty ? 1 : 0});
        }
        return;
    }

    const bool wantsReload = in.has(InputButton::Reload) && p.ammo <= w.magazine;
    if (wantsReload || (in.has(InputButton::Fire) && p.ammo <= 0 && p.fireCooldown == 0)) {
        const bool empty = p.ammo == 0;
        p.reloadTicks = p.reloadTotal = empty ? w.emptyReloadTicks : w.reloadTicks;
        emit({EventType::ReloadStarted, Team::Player, p.id, p.pos, {}, empty ? 1 : 0});
        return;
    }

    if (in.has(InputButton::Fire) && p.fireCooldown == 0 && p.ammo > 0) {
        const float speedFraction = length(p.vel) / playerTuning_.maxSpeed;
        const float spread = currentSpread(w, p.bloom, speedFraction);
        // Triangular distribution: most shots land near the centre of the cone.
        const float offset = spread * (rng_.nextFloat() + rng_.nextFloat() - 1.0f);
        const Vec2 muzzle = p.pos + fromAngle(in.aimAngle) * w.muzzleOffset;
        spawnProjectile(Team::Player, static_cast<std::uint8_t>(p.id.index), p.pos, muzzle, in.aimAngle + offset,
                        w.bulletSpeed, w.bulletLifetime, w.damage, w.knockback);
        --p.ammo;
        // Gunfire is loud: everyone nearby comes to look, walls muffle it somewhat.
        makeNoise(p.pos, w.noiseRadius, w.noiseRadius * 0.6f);
        p.fireCooldown = w.fireInterval;
        p.ticksSinceShot = 0;
        p.bloom = std::min(w.spreadMax - w.spreadMin, p.bloom + w.spreadPerShot);
    }
}

void World::spawnProjectile(Team team, std::uint8_t owner, Vec2 origin, Vec2 muzzle, float angle,
                            float speed, std::uint16_t lifetime, std::int32_t damage, float knockback) {
    const Vec2 dir = fromAngle(angle);
    emit({EventType::Shot, team, {}, muzzle, dir, owner});

    // Muzzle inside a wall (hugging it): impact right there, no projectile.
    if (const auto hit = raycastTiles(map_, origin, muzzle)) {
        emit({EventType::ProjectileHitWall, team, {}, hit->point, hit->normal});
        return;
    }
    if (projectiles_.size() >= kMaxProjectiles) return;
    projectiles_.push_back(Projectile{muzzle, muzzle, muzzle, dir * speed, team, owner, lifetime, damage, knockback});
}

void World::stepProjectiles() {
    constexpr float kMaxEnemyHalf = 8.0f;

    for (std::size_t i = 0; i < projectiles_.size();) {
        Projectile& pr = projectiles_[i];
        pr.prevPos = pr.pos;
        const Vec2 from = pr.pos;
        const Vec2 to = pr.pos + pr.vel * kTickDt;

        const auto wallHit = raycastTiles(map_, from, to);
        float bestT = wallHit ? wallHit->t : std::numeric_limits<float>::max();
        bool hitEntity = false;
        std::uint32_t hitIndex = 0;

        if (pr.team == Team::Player) {
            const Aabb area{(from + to) * 0.5f,
                            {std::abs(to.x - from.x) * 0.5f + kMaxEnemyHalf,
                             std::abs(to.y - from.y) * 0.5f + kMaxEnemyHalf}};
            enemyGrid_.query(area, [&](std::uint32_t idx) {
                const Enemy& e = enemies_[idx];
                if (!e.alive) return;
                if (const auto t = segmentVsAabb(from, to, e.bounds()); t && *t <= bestT) {
                    bestT = *t;
                    hitEntity = true;
                    hitIndex = idx;
                }
            });
        } else {
            for (std::uint32_t idx = 0; idx < players_.size(); ++idx) {
                const Player& p = players_[idx];
                if (!p.active || !p.alive) continue;
                if (const auto t = segmentVsAabb(from, to, p.bounds(playerTuning_)); t && *t <= bestT) {
                    bestT = *t;
                    hitEntity = true;
                    hitIndex = idx;
                }
            }
        }

        bool remove = false;
        if (hitEntity) {
            const Vec2 dir = normalizeOrZero(pr.vel);
            if (pr.team == Team::Player) {
                damageEnemy(enemies_[hitIndex], pr.damage, dir * pr.knockback, pr.ownerSlot, pr.origin);
            } else {
                damagePlayer(players_[hitIndex], pr.damage, dir * pr.knockback);
            }
            remove = true;
        } else if (wallHit) {
            emit({EventType::ProjectileHitWall, pr.team, {}, wallHit->point, wallHit->normal});
            remove = true;
        } else {
            pr.pos = to;
            remove = (--pr.ticksLeft == 0);
        }

        if (remove) {
            projectiles_[i] = projectiles_.back();
            projectiles_.pop_back();
        } else {
            ++i;
        }
    }
}

bool World::damagePlayer(Player& p, std::int32_t amount, Vec2 knockback) {
    if (!p.alive || p.invulnTicks > 0) return false;
    p.hp -= amount;
    p.invulnTicks = playerTuning_.invulnTicks;
    p.vel += knockback;
    emit({EventType::PlayerHurt, Team::Player, p.id, p.pos, normalizeOrZero(knockback), p.hp});
    if (p.hp <= 0) {
        p.hp = 0;
        p.alive = false;
        p.vel = {};
        p.reloadTicks = 0;
        p.reloadTotal = 0;
        emit({EventType::PlayerDied, Team::Player, p.id, p.pos, {}, 0});
    }
    return true;
}

void World::damageEnemy(Enemy& e, std::int32_t amount, Vec2 knockback, std::uint8_t killerSlot, Vec2 sourcePos) {
    const Vec2 dir = normalizeOrZero(knockback);
    e.hp -= amount;
    e.flashTicks = 4;
    e.vel += knockback;
    // Getting shot: alarmed, they spin toward where it came from. They still
    // have to actually see the shooter to start fighting back.
    alertEnemy(e, sourcePos, 0.8f);
    e.lookAngle = detail::angleOf(sourcePos - e.pos);

    if (e.hp > 0) {
        emit({EventType::EnemyHurt, Team::Enemy, e.id, e.pos, dir, e.hp});
        return;
    }
    emit({EventType::EnemyDied, Team::Enemy, e.id, e.pos, dir, static_cast<std::int32_t>(e.type)});
    e.alive = false;
    freeEnemySlots_.push_back(e.id.index);
    --enemiesAlive_;
    if (killerSlot < players_.size()) players_[killerSlot].kills++;
}

} // namespace td
