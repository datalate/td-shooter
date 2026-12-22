// Enemy AI, navigation flow field and wave spawning.
#include "core/collision.hpp"
#include "core/world.hpp"
#include "world_internal.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace td {

using detail::angleOf;
using detail::approach;
using detail::decrement;

namespace {
constexpr std::uint16_t kUnreachable = 0xffff;
constexpr std::uint16_t kAggroTicks = 300;
constexpr std::uint32_t kThinkInterval = 6; // LOS checks are staggered across ticks
constexpr float kSeparationRadius = 12.0f;
constexpr float kSeparationStrength = 60.0f;
constexpr float kMinSpawnDistance = 150.0f;
} // namespace

const Player* World::nearestAlivePlayer(Vec2 pos, float* outDist) const noexcept {
    const Player* best = nullptr;
    float bestSq = std::numeric_limits<float>::max();
    for (const Player& p : players_) {
        if (!p.active || !p.alive) continue;
        const float dsq = lengthSq(p.pos - pos);
        if (dsq < bestSq) {
            bestSq = dsq;
            best = &p;
        }
    }
    if (outDist) *outDist = best ? std::sqrt(bestSq) : 0.0f;
    return best;
}

void World::rebuildEnemyGrid() {
    gridPositions_.clear();
    gridIds_.clear();
    for (const Enemy& e : enemies_) {
        if (!e.alive) continue;
        gridPositions_.push_back(e.pos);
        gridIds_.push_back(e.id.index);
    }
    enemyGrid_.build(gridPositions_, gridIds_);
}

void World::rebuildFlowField() {
    // Multi-source BFS over walkable tiles from every living player's tile.
    std::fill(flowField_.begin(), flowField_.end(), kUnreachable);
    if (flowField_.empty()) return;
    const int w = map_.width();
    std::size_t head = 0, tail = 0;

    for (const Player& p : players_) {
        if (!p.active || !p.alive) continue;
        const int tx = Tilemap::toTile(p.pos.x);
        const int ty = Tilemap::toTile(p.pos.y);
        if (map_.solid(tx, ty)) continue;
        const auto idx = static_cast<std::uint32_t>(ty * w + tx);
        if (flowField_[idx] == 0) continue;
        flowField_[idx] = 0;
        flowQueue_[tail++] = idx;
    }

    constexpr int kDx[4] = {1, -1, 0, 0};
    constexpr int kDy[4] = {0, 0, 1, -1};
    while (head < tail) {
        const std::uint32_t idx = flowQueue_[head++];
        const int x = static_cast<int>(idx) % w;
        const int y = static_cast<int>(idx) / w;
        const auto next = static_cast<std::uint16_t>(flowField_[idx] + 1);
        for (int k = 0; k < 4; ++k) {
            const int nx = x + kDx[k];
            const int ny = y + kDy[k];
            if (map_.solid(nx, ny)) continue;
            const auto nidx = static_cast<std::uint32_t>(ny * w + nx);
            if (flowField_[nidx] != kUnreachable) continue;
            flowField_[nidx] = next;
            flowQueue_[tail++] = nidx;
        }
    }
}

Vec2 World::flowDirection(Vec2 pos) const noexcept {
    const int w = map_.width();
    const int tx = Tilemap::toTile(pos.x);
    const int ty = Tilemap::toTile(pos.y);
    if (!map_.inBounds(tx, ty)) return {};
    const auto field = [&](int x, int y) -> std::uint16_t {
        return map_.inBounds(x, y) ? flowField_[static_cast<std::size_t>(y * w + x)] : kUnreachable;
    };

    std::uint16_t best = field(tx, ty);
    if (best == kUnreachable || best == 0) return {};
    int bx = tx, by = ty;
    for (int dy = -1; dy <= 1; ++dy) {
        for (int dx = -1; dx <= 1; ++dx) {
            if (dx == 0 && dy == 0) continue;
            // No diagonal corner cutting.
            if (dx != 0 && dy != 0 && (map_.solid(tx + dx, ty) || map_.solid(tx, ty + dy))) continue;
            const std::uint16_t d = field(tx + dx, ty + dy);
            if (d < best) {
                best = d;
                bx = tx + dx;
                by = ty + dy;
            }
        }
    }
    if (bx == tx && by == ty) return {};
    const Vec2 target{(static_cast<float>(bx) + 0.5f) * kTileSize, (static_cast<float>(by) + 0.5f) * kTileSize};
    return normalizeOrZero(target - pos);
}

void World::thinkEnemy(Enemy& e, std::size_t index) {
    if ((tick_ + index) % kThinkInterval != 0) return;
    float dist = 0.0f;
    const Player* target = nearestAlivePlayer(e.pos, &dist);
    e.seesTarget = target && dist <= e.tuning().aggroRange && lineOfSight(map_, e.pos, target->pos);
    if (e.seesTarget) {
        e.state = AiState::Chase;
        e.aggroTicks = kAggroTicks;
        e.lastSeen = target->pos;
    }
}

Vec2 World::desiredEnemyVelocity(Enemy& e, const Player* target) {
    const EnemyTuning& t = e.tuning();

    if (e.state == AiState::Idle || !target) {
        if (e.wanderTicks == 0) {
            e.wanderTicks = static_cast<std::uint16_t>(60 + rng_.next() % 90);
            e.wanderDir = (rng_.nextFloat() < 0.4f) ? Vec2{} : fromAngle(rng_.range(0.0f, 6.2831853f));
        }
        return e.wanderDir * t.wanderSpeed;
    }

    if (e.seesTarget) {
        const Vec2 to = target->pos - e.pos;
        const float dist = length(to);
        const Vec2 dir = normalizeOrZero(to);
        if (t.preferredRange <= 0.0f) return dir * t.speed; // rusher
        if (dist > t.preferredRange + 20.0f) return dir * t.speed;
        if (dist < t.preferredRange - 30.0f) return -dir * t.speed;
        const Vec2 perp{-dir.y * static_cast<float>(e.strafeSign), dir.x * static_cast<float>(e.strafeSign)};
        return perp * (t.speed * 0.6f);
    }

    // Lost sight: path around walls toward the players via the flow field.
    if (const Vec2 flow = flowDirection(e.pos); lengthSq(flow) > 0.0f) return flow * t.speed;
    return normalizeOrZero(e.lastSeen - e.pos) * t.speed;
}

void World::stepEnemies() {
    for (std::size_t i = 0; i < enemies_.size(); ++i) {
        Enemy& e = enemies_[i];
        e.prevPos = e.pos;
        if (!e.alive) continue;
        const EnemyTuning& t = e.tuning();

        decrement(e.attackCooldown);
        decrement(e.wanderTicks);
        decrement(e.flashTicks);
        if (e.state == AiState::Chase && !e.seesTarget) {
            decrement(e.aggroTicks);
            if (e.aggroTicks == 0) e.state = AiState::Idle;
        }

        thinkEnemy(e, i);
        float dist = 0.0f;
        const Player* target = nearestAlivePlayer(e.pos, &dist);
        if (!target) e.state = AiState::Idle;

        // Soft separation so groups don't stack into one blob.
        Vec2 push{};
        const Aabb area{e.pos, {kSeparationRadius, kSeparationRadius}};
        enemyGrid_.query(area, [&](std::uint32_t idx) {
            if (idx == e.id.index || !enemies_[idx].alive) return;
            const Vec2 d = e.pos - enemies_[idx].pos;
            const float dsq = lengthSq(d);
            if (dsq >= kSeparationRadius * kSeparationRadius) return;
            if (dsq < 1e-6f) {
                push += Vec2{idx < e.id.index ? 1.0f : -1.0f, 0.0f}; // deterministic tie-break
                return;
            }
            const float dd = std::sqrt(dsq);
            push += d * ((kSeparationRadius - dd) / (kSeparationRadius * dd));
        });

        const Vec2 desired = desiredEnemyVelocity(e, target) + push * kSeparationStrength;
        e.vel = approach(e.vel, desired, t.acceleration * kTickDt);

        const Vec2 expected = e.pos + e.vel * kTickDt;
        const Vec2 newPos = moveAndCollide(map_, e.bounds(), e.vel * kTickDt);
        if (newPos.x != expected.x) e.vel.x = 0.0f;
        if (newPos.y != expected.y) e.vel.y = 0.0f;
        e.pos = newPos;

        if (!target) continue;
        const Vec2 toTarget = target->pos - e.pos;
        if (e.seesTarget) e.aim = angleOf(toTarget);
        else if (lengthSq(e.vel) > 1.0f) e.aim = angleOf(e.vel);

        // Ranged attack: bursts. A started burst finishes even if sight is lost.
        const bool startBurst = e.burstLeft == 0 && e.seesTarget && dist <= t.shootRange;
        if (t.shootRange > 0.0f && e.attackCooldown == 0 && (e.burstLeft > 0 || startBurst)) {
            if (e.burstLeft == 0) e.burstLeft = t.burstCount;
            const Vec2 muzzle = e.pos + fromAngle(e.aim) * 8.0f;
            const float offset = t.bulletSpread * (rng_.nextFloat() + rng_.nextFloat() - 1.0f);
            const auto lifetime = static_cast<std::uint16_t>(t.shootRange * 1.8f / t.bulletSpeed * static_cast<float>(kTickRate));
            spawnProjectile(Team::Enemy, 0xff, e.pos, muzzle, e.aim + offset, t.bulletSpeed, lifetime,
                            t.bulletDamage, 40.0f);
            --e.burstLeft;
            e.attackCooldown = e.burstLeft > 0 ? t.burstInterval
                                               : static_cast<std::uint16_t>(t.shootCooldown + rng_.next() % 40);
        }

        // Contact (melee) damage, rate-limited per enemy.
        if (t.contactDamage > 0 && e.attackCooldown == 0) {
            for (Player& p : players_) {
                if (!p.active || !p.alive) continue;
                if (overlaps(e.bounds(), p.bounds(playerTuning_))) {
                    const Vec2 dir = normalizeOrZero(p.pos - e.pos);
                    if (damagePlayer(p, t.contactDamage, dir * 180.0f)) {
                        e.vel = -dir * 80.0f;
                        e.attackCooldown = t.meleeCooldown;
                        break;
                    }
                }
            }
        }
    }
}

void World::stepWaves() {
    if (intermission_ > 0) {
        if (--intermission_ == 0) {
            ++wave_;
            spawnQueue_ = std::min<std::uint32_t>(3 + wave_ * 2, 60);
            spawnTimer_ = 0;
            emit({EventType::WaveStarted, Team::Enemy, {}, {}, {}, static_cast<std::int32_t>(wave_)});
        }
        return;
    }

    if (spawnQueue_ > 0) {
        if (spawnTimer_ > 0) {
            --spawnTimer_;
            return;
        }
        const auto& spawns = map_.enemySpawns();
        if (spawns.empty()) {
            spawnQueue_ = 0;
            return;
        }
        // Prefer a spawn point away from all players.
        Vec2 pos = spawns[rng_.next() % spawns.size()];
        for (int attempt = 0; attempt < 8; ++attempt) {
            float dist = 0.0f;
            if (!nearestAlivePlayer(pos, &dist) || dist >= kMinSpawnDistance) break;
            pos = spawns[rng_.next() % spawns.size()];
        }
        const EnemyType type = (wave_ >= 2 && rng_.nextFloat() < 0.35f) ? EnemyType::Rusher : EnemyType::Grunt;
        if (spawnEnemy(type, pos).valid()) --spawnQueue_;
        spawnTimer_ = 25;
        return;
    }

    if (wave_ > 0 && enemiesAlive_ == 0) {
        emit({EventType::WaveCleared, Team::Enemy, {}, {}, {}, static_cast<std::int32_t>(wave_)});
        intermission_ = 180;
    }
}

} // namespace td
