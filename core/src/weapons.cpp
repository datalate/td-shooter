// Player movement, weapons, projectiles and damage.
#include "core/collision.hpp"
#include "core/world.hpp"
#include "world_internal.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>

namespace td {


void World::stepPlayer(Player& p, const PlayerInput& in) {
    PlayerSimOutput out;
    simulatePlayer(p, in, tick_, seed_, map_, playerTuning_, out);
    for (std::uint8_t i = 0; i < out.eventCount; ++i) emit(out.events[i]);
    // This step produces state tick_+1; the player was looking at state viewTick.
    std::uint8_t rewind = 0;
    if (in.viewTick != 0 && in.viewTick <= tick_ + 1)
        rewind = static_cast<std::uint8_t>(std::min<Tick>(tick_ + 1 - in.viewTick, kMaxRewindTicks));
    if (out.melee) {
        resolveMelee(p, out.meleeAngle, rewind);
        makeNoise(p.pos, kMelee.noiseRadius, kMelee.noiseRadius * 0.6f);
    }
    if (out.fired) {
        const WeaponDef& w = weaponDef(out.shot.weapon);
        fireShot({.team = Team::Player,
                  .owner = static_cast<std::uint8_t>(p.id.index),
                  .weapon = out.shot.weapon,
                  .origin = out.shot.origin,
                  .muzzle = out.shot.muzzle,
                  .angle = out.shot.angle,
                  .speed = w.bulletSpeed,
                  .lifetime = w.bulletLifetime,
                  .damage = w.damage,
                  .knockback = w.knockback,
                  .rewind = rewind},
                 std::span<const float>(out.shot.pelletAngles.data(), out.shot.pellets));
        // Gunfire is loud: everyone nearby comes to look, walls muffle it somewhat.
        makeNoise(p.pos, w.noiseRadius, w.noiseRadius * 0.6f);
    }
}

void World::fireShot(const ShotParams& s, std::span<const float> pelletAngles) {
    const std::uint8_t wallOwner = s.team == Team::Player ? s.owner : kNoSlot;
    emit({EventType::Shot, s.team, {}, s.muzzle, fromAngle(s.angle), s.owner, s.weapon});

    // Muzzle inside a wall (hugging it): impact right there, no projectiles.
    if (const auto hit = raycastTiles(map_, s.origin, s.muzzle)) {
        emit({EventType::ProjectileHitWall, s.team, {}, hit->point, hit->normal, wallOwner});
        return;
    }
    for (const float angle : pelletAngles) {
        if (projectiles_.size() >= kMaxProjectiles) return;
        projectiles_.push_back(Projectile{s.muzzle, s.muzzle, s.muzzle, fromAngle(angle) * s.speed, s.team, s.owner,
                                          s.lifetime, nextProjectileId_++, s.rewind, s.damage, s.knockback, s.weapon});
    }
}

void World::resolveMelee(const Player& p, float angle, std::uint8_t rewind) {
    const Vec2 from = p.pos;
    float bestDist = std::numeric_limits<float>::max();
    enum class Hit : std::uint8_t { None, Enemy, Player } hit = Hit::None;
    std::uint32_t hitIndex = 0;
    Vec2 hitAt{};
    Vec2 hitDir{};

    const Aabb area{from, {kMelee.reach, kMelee.reach}}; // everything the strike can reach
    for (const float offset : {0.0f, -kMelee.halfArc, kMelee.halfArc}) {
        const Vec2 dir = fromAngle(angle + offset);
        Vec2 to = from + dir * kMelee.reach;
        if (const auto wall = raycastTiles(map_, from, to)) to = wall->point; // no striking through walls
        const auto consider = [&](std::optional<float> t, Hit kind, std::uint32_t idx) {
            if (!t) return;
            const Vec2 at = from + (to - from) * *t;
            const float d = length(at - from);
            if (d < bestDist) {
                bestDist = d;
                hit = kind;
                hitIndex = idx;
                hitAt = at;
                hitDir = dir;
            }
        };
        // A plain scan rather than the grid: players step before this tick's grid
        // rebuild, and a strike is rare (one per cooldown) and short-ranged.
        for (std::uint32_t idx = 0; idx < enemies_.size(); ++idx) {
            const Enemy& e = enemies_[idx];
            if (!e.alive || !overlaps(area, e.bounds())) continue;
            consider(segmentVsAabb(from, to, e.bounds()), Hit::Enemy, idx);
        }
        if (rules_.mode == GameMode::Deathmatch) {
            for (std::uint32_t idx = 0; idx < players_.size(); ++idx) {
                const Player& o = players_[idx];
                if (!o.active || !o.alive || idx == p.id.index) continue;
                const Aabb box{rewoundPlayerPos(idx, rewind), playerTuning_.halfExtents};
                consider(segmentVsAabb(from, to, box), Hit::Player, idx);
            }
        }
    }
    if (hit == Hit::None) return;

    const auto slot = static_cast<std::uint8_t>(p.id.index);
    const Vec2 knockback = hitDir * kMelee.knockback;
    bool landed = true;
    if (hit == Hit::Enemy) damageEnemy(enemies_[hitIndex], kMelee.damage, knockback, slot, p.pos);
    else landed = damagePlayer(players_[hitIndex], kMelee.damage, knockback, slot);
    if (!landed) return;
    Event ev{EventType::MeleeHit, Team::Player, p.id, hitAt, hitDir, 0, p.weapon};
    ev.source = slot;
    emit(ev);
}

Vec2 World::rewoundPlayerPos(std::uint32_t slot, std::uint8_t rewind) const noexcept {
    // Called mid-step: players have already moved to state tick_+1.
    if (rewind == 0 || rewind > kMaxRewindTicks) return players_[slot].pos;
    const PlayerHistory& h = history_[(tick_ + 1 - rewind) % history_.size()];
    return (h.aliveMask >> slot) & 1u ? h.pos[slot] : players_[slot].pos;
}

void World::recordPlayerHistory() noexcept {
    PlayerHistory& h = history_[tick_ % history_.size()];
    h.aliveMask = 0;
    for (std::uint32_t i = 0; i < players_.size(); ++i) {
        const Player& p = players_[i];
        h.pos[i] = p.pos;
        if (p.active && p.alive) h.aliveMask |= 1u << i;
    }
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
        enum class Hit : std::uint8_t { None, Enemy, Player } hit = Hit::None;
        std::uint32_t hitIndex = 0;
        // Players are tested where the shooter saw them (lag compensation);
        // walls and enemies stay current.
        const auto testPlayers = [&](std::uint32_t skipSlot, std::uint8_t rewind) {
            for (std::uint32_t idx = 0; idx < players_.size(); ++idx) {
                const Player& p = players_[idx];
                if (!p.active || !p.alive || idx == skipSlot) continue;
                const Aabb box{rewoundPlayerPos(idx, rewind), playerTuning_.halfExtents};
                if (const auto t = segmentVsAabb(from, to, box); t && *t <= bestT) {
                    bestT = *t;
                    hit = Hit::Player;
                    hitIndex = idx;
                }
            }
        };

        if (pr.team == Team::Player) {
            const Aabb area{(from + to) * 0.5f,
                            {std::abs(to.x - from.x) * 0.5f + kMaxEnemyHalf,
                             std::abs(to.y - from.y) * 0.5f + kMaxEnemyHalf}};
            enemyGrid_.query(area, [&](std::uint32_t idx) {
                const Enemy& e = enemies_[idx];
                if (!e.alive) return;
                if (const auto t = segmentVsAabb(from, to, e.bounds()); t && *t <= bestT) {
                    bestT = *t;
                    hit = Hit::Enemy;
                    hitIndex = idx;
                }
            });
            // Deathmatch: everyone but the shooter is fair game.
            if (rules_.mode == GameMode::Deathmatch) testPlayers(pr.ownerSlot, pr.rewind);
        } else {
            testPlayers(kNoSlot, 0);
        }

        bool remove = false;
        if (hit != Hit::None) {
            const Vec2 dir = normalizeOrZero(pr.vel);
            const Vec2 at = from + (to - from) * bestT;
            const std::int32_t damage = falloffDamage(pr.damage, weaponDef(pr.weapon).falloffAt(length(at - pr.origin)));
            if (hit == Hit::Enemy) {
                damageEnemy(enemies_[hitIndex], damage, dir * pr.knockback, pr.ownerSlot, pr.origin);
            } else {
                const std::uint8_t attacker = pr.team == Team::Player ? pr.ownerSlot : kNoSlot;
                damagePlayer(players_[hitIndex], damage, dir * pr.knockback, attacker, true);
            }
            remove = true;
        } else if (wallHit) {
            emit({EventType::ProjectileHitWall, pr.team, {}, wallHit->point, wallHit->normal,
                  pr.team == Team::Player ? pr.ownerSlot : kNoSlot});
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

bool World::damagePlayer(Player& p, std::int32_t amount, Vec2 knockback, std::uint8_t attackerSlot, bool projectile) {
    // The brief invulnerability only spaces out melee hits; every bullet or pellet counts.
    if (!p.alive || p.god || (!projectile && p.invulnTicks > 0) || p.spawnProtectTicks > 0) return false;
    if (phase_ != MatchPhase::Playing) return false;
    const std::int32_t absorbed = absorbedByArmor(p.armor, amount);
    p.armor -= absorbed;
    p.hp -= amount - absorbed;
    p.invulnTicks = playerTuning_.invulnTicks;
    p.vel += knockback;
    Event hurt{EventType::PlayerHurt, Team::Player, p.id, p.pos, normalizeOrZero(knockback), p.hp};
    hurt.source = attackerSlot;
    emit(hurt);
    if (p.hp <= 0) {
        p.hp = 0;
        p.alive = false;
        p.vel = {};
        p.reloadTicks = 0;
        p.reloadTotal = 0;
        p.reloadEmpty = false;
        ++p.deaths;
        emit({EventType::PlayerDied, Team::Player, p.id, p.pos, {}, 0});
        const bool byPlayer = attackerSlot < players_.size() && attackerSlot != p.id.index;
        if (byPlayer) ++players_[attackerSlot].kills;
        emit({EventType::PlayerKilled, Team::Player, p.id, p.pos, {}, byPlayer ? attackerSlot : kNoSlot});
        if (rules_.mode == GameMode::Deathmatch) {
            p.respawnTicks = rules_.respawnTicks;
            if (byPlayer && rules_.fragLimit > 0 && players_[attackerSlot].kills >= rules_.fragLimit) endRound();
        }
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

    Event ev{EventType::EnemyHurt, Team::Enemy, e.id, e.pos, dir, e.hp};
    ev.source = killerSlot;
    if (e.hp > 0) {
        emit(ev);
        return;
    }
    ev.type = EventType::EnemyDied;
    ev.value = static_cast<std::int32_t>(e.type);
    emit(ev);
    e.alive = false;
    freeEnemySlots_.push_back(e.id.index);
    --enemiesAlive_;
    if (killerSlot < players_.size()) {
        Player& killer = players_[killerSlot];
        ++killer.kills;
        if (mission_) {
            const std::int32_t bounty = e.tuning().bounty;
            killer.money += bounty;
            emit({EventType::MoneyEarned, Team::Player, killer.id, e.pos, {}, bounty});
        }
    }
}

} // namespace td
