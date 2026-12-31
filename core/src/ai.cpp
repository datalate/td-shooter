// Enemy AI, navigation flow field and wave spawning.
#include "core/collision.hpp"
#include "core/world.hpp"
#include "world_internal.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <optional>
#include <span>

namespace td {

using detail::angleOf;
using detail::approach;
using detail::decrement;

namespace {
constexpr std::uint16_t kUnreachable = 0xffff;
constexpr std::uint32_t kThinkInterval = 6; // perception runs staggered, every 6 ticks per enemy
constexpr float kThinkDt = static_cast<float>(kThinkInterval) * kTickDt;
constexpr float kSeparationRadius = 12.0f;
constexpr float kSeparationStrength = 60.0f;
constexpr float kMinSpawnDistance = 150.0f;
constexpr float kPi = 3.14159265f;

// Perception.
constexpr float kChaseSightScale = 1.2f;    // once in combat, they track you further...
constexpr float kChaseFovHalf = 1.75f;     // ...and with a much wider attention cone
constexpr float kPeripheralRange = 56.0f;  // close movement is noticed slightly outside the cone
constexpr float kPeripheralFovHalf = 1.9f;
constexpr float kTouchRange = 18.0f;       // bumping into someone is always noticed
constexpr float kGainNear = 6.0f;          // awareness per second at point blank, in the cone
constexpr float kGainFar = 1.0f;           // ...and at the edge of sight range
constexpr float kAwarenessDecay = 0.2f;    // per second while nothing is seen
constexpr float kInvestigateThreshold = 0.3f; // a glimpse this strong makes them come and look
constexpr float kFootstepRange = 52.0f;    // running is audible this close; walking is silent
constexpr float kRunningFraction = 0.6f;   // of max speed
constexpr float kTargetStickiness = 0.7f;  // switch to another visible player only when this much closer

// Behaviour.
constexpr std::uint16_t kLostSightTicks = 150; // chase toward last seen position before searching
constexpr std::uint16_t kSearchTicks = 300;
constexpr std::uint16_t kInvestigateMaxTicks = 600;
constexpr float kArriveDist = 10.0f;
constexpr float kPatrolRadius = 200.0f; // idle enemies further than this drift toward the fight
constexpr float kHomeRadius = 40.0f;    // mission: idle enemies stay this close to where they were placed
constexpr float kInvestigateSpeed = 0.65f; // of full speed
constexpr float kTurnAlert = 9.0f;  // rad/s
constexpr float kTurnCalm = 3.0f;
constexpr float kWaypointReached = 2.0f; // px; a heavy still fits a 1-tile gap this far off its centre
constexpr float kAimTolerance = 0.15f; // rad: grunts only fire when roughly on target

float wrapAngle(float a) noexcept {
    while (a > kPi) a -= 2.0f * kPi;
    while (a < -kPi) a += 2.0f * kPi;
    return a;
}

float turnToward(float current, float target, float maxStep) noexcept {
    const float d = wrapAngle(target - current);
    if (std::fabs(d) <= maxStep) return target;
    return wrapAngle(current + (d > 0.0f ? maxStep : -maxStep));
}

struct TilePos {
    int x = 0;
    int y = 0;
    bool operator==(const TilePos&) const = default;
};

Vec2 tileCenter(TilePos t) noexcept {
    return {(static_cast<float>(t.x) + 0.5f) * kTileSize, (static_cast<float>(t.y) + 0.5f) * kTileSize};
}

// BFS over walkable tiles from the `tail` tiles already queued (and set to 0 in
// `field`, everything else kUnreachable). Stops once tile `until` is reached.
void spreadField(const Tilemap& map, std::span<std::uint16_t> field, std::span<std::uint32_t> queue, std::size_t tail,
                 std::uint32_t until = 0xffffffffu) noexcept {
    constexpr int kDx[4] = {1, -1, 0, 0};
    constexpr int kDy[4] = {0, 0, 1, -1};
    const int w = map.width();
    std::size_t head = 0;
    while (head < tail) {
        const std::uint32_t idx = queue[head++];
        if (idx == until) return;
        const int x = static_cast<int>(idx) % w;
        const int y = static_cast<int>(idx) / w;
        const auto next = static_cast<std::uint16_t>(field[idx] + 1);
        for (int k = 0; k < 4; ++k) {
            const int nx = x + kDx[k];
            const int ny = y + kDy[k];
            if (map.solid(nx, ny)) continue;
            const auto nidx = static_cast<std::uint32_t>(ny * w + nx);
            if (field[nidx] != kUnreachable) continue;
            field[nidx] = next;
            queue[tail++] = nidx;
        }
    }
}

// The neighbour of `t` closest to the field's source; `t` itself at the source or
// where the field doesn't reach.
TilePos downhill(const Tilemap& map, std::span<const std::uint16_t> field, TilePos t) noexcept {
    const auto at = [&](int x, int y) -> std::uint16_t {
        return map.inBounds(x, y) ? field[static_cast<std::size_t>(y * map.width() + x)] : kUnreachable;
    };
    std::uint16_t best = at(t.x, t.y);
    if (best == kUnreachable || best == 0) return t;
    TilePos next = t;
    for (int dy = -1; dy <= 1; ++dy) {
        for (int dx = -1; dx <= 1; ++dx) {
            if (dx == 0 && dy == 0) continue;
            // No diagonal corner cutting.
            if (dx != 0 && dy != 0 && (map.solid(t.x + dx, t.y) || map.solid(t.x, t.y + dy))) continue;
            const std::uint16_t d = at(t.x + dx, t.y + dy);
            if (d < best) {
                best = d;
                next = {t.x + dx, t.y + dy};
            }
        }
    }
    return next;
}

// Can a box (no bigger than a tile) slide from `from` to `to` without touching a
// wall? Its corners' paths bound everything it sweeps.
bool walkClear(const Tilemap& map, Vec2 from, Vec2 to, float half) noexcept {
    const float h = half - 0.01f; // standing flush against a wall is fine
    for (const Vec2 corner : {Vec2{-h, -h}, Vec2{h, -h}, Vec2{-h, h}, Vec2{h, h}})
        if (!lineOfSight(map, from + corner, to + corner)) return false;
    return true;
}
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
    std::size_t tail = 0;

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

    spreadField(map_, flowField_, flowQueue_, tail);
}

Vec2 World::flowDirection(Vec2 pos) const noexcept {
    const int tx = Tilemap::toTile(pos.x);
    const int ty = Tilemap::toTile(pos.y);
    if (!map_.inBounds(tx, ty)) return {};
    const TilePos next = downhill(map_, flowField_, {tx, ty});
    if (next == TilePos{tx, ty}) return {};
    return normalizeOrZero(tileCenter(next) - pos);
}

void World::setEnemyState(Enemy& e, AiState s) noexcept {
    if (e.state == s) return;
    e.state = s;
    e.stateTicks = 0;
    e.lookTicks = 0;
    e.pathTicks = 0; // new goal
    if (s == AiState::Idle) e.returning = true;
    if (s == AiState::Chase) e.aggroTicks = kLostSightTicks;
}

void World::alertEnemy(Enemy& e, Vec2 pos, float minAwareness) noexcept {
    if (!e.alive) return;
    if (e.state == AiState::Chase) {
        // Already fighting: a new noise only matters if the target is out of sight.
        if (!e.seesTarget) e.lastSeen = pos;
        return;
    }
    e.awareness = std::max(e.awareness, minAwareness);
    e.lastSeen = pos;
    e.lookAngle = angleOf(pos - e.pos);
    setEnemyState(e, AiState::Investigate);
    e.stateTicks = 0; // re-alerting restarts the investigation timer
    e.pathTicks = 0;
}

void World::makeNoise(Vec2 pos, float radius, float blockedRadius, const Enemy* except) {
    const float r2 = radius * radius;
    const float b2 = blockedRadius * blockedRadius;
    for (Enemy& e : enemies_) {
        if (!e.alive || &e == except) continue;
        const float d2 = lengthSq(e.pos - pos);
        if (d2 > r2) continue;
        if (d2 > b2 && !lineOfSight(map_, e.pos, pos)) continue; // walls muffle
        alertEnemy(e, pos, 0.5f);
    }
}

void World::thinkEnemy(Enemy& e, std::size_t index) {
    if ((tick_ + index) % kThinkInterval != 0) return;
    const EnemyTuning& t = e.tuning();
    const bool chasing = e.state == AiState::Chase;
    const float sight = t.sightRange * (chasing ? kChaseSightScale : 1.0f);
    const float fovHalf = chasing ? kChaseFovHalf : t.fovHalf;

    // Look at every player, not just the nearest: that one may be behind a wall.
    // Picks the nearest visible one, preferring whoever it was already looking at.
    const Player* target = nullptr; // visible
    float targetScore = std::numeric_limits<float>::max();
    float gain = 0.0f;
    const Player* heard = nullptr; // nearest one running close by
    float heardDist = kFootstepRange;
    for (const Player& p : players_) {
        if (!p.active || !p.alive) continue;
        const Vec2 to = p.pos - e.pos;
        const float dist = length(to);
        const float off = std::fabs(wrapAngle(angleOf(to) - e.aim));
        const bool inCone = dist <= sight && off <= fovHalf;
        const bool touch = dist <= kTouchRange;
        const bool inView = inCone || touch || (dist <= kPeripheralRange && off <= kPeripheralFovHalf);
        const float speed = length(p.vel);
        // Running footsteps are heard even from behind (walls permitting).
        const bool audible = !chasing && dist <= heardDist && speed > playerTuning_.maxSpeed * kRunningFraction;
        if ((!inView && !audible) || !lineOfSight(map_, e.pos, p.pos)) continue;
        if (!inView) {
            heard = &p;
            heardDist = dist;
            continue;
        }

        const float speedFrac = std::min(1.0f, speed / playerTuning_.maxSpeed);
        const float distFrac = std::min(1.0f, dist / t.sightRange);
        float g = inCone ? kGainNear + (kGainFar - kGainNear) * distFrac : 1.5f;
        g *= 0.6f + 0.6f * speedFrac; // movement catches the eye; standing still helps
        if (touch) g = 20.0f;
        gain = std::max(gain, g);

        const float score = p.id.index == e.target ? dist * kTargetStickiness : dist;
        if (score < targetScore) {
            targetScore = score;
            target = &p;
        }
    }
    const bool visible = target != nullptr;
    e.target = visible ? static_cast<std::uint8_t>(target->id.index) : kNoSlot;
    if (!visible && heard) alertEnemy(e, heard->pos, 0.5f);

    const bool wasNoticing = e.noticing;
    if (visible) {
        e.awareness = std::min(1.0f, e.awareness + gain * kThinkDt);
        e.lastSeen = target->pos;
        if (e.awareness >= 1.0f) setEnemyState(e, AiState::Chase);
    } else if (e.state != AiState::Chase) {
        e.awareness = std::max(0.0f, e.awareness - kAwarenessDecay * kThinkDt);
    }
    e.seesTarget = visible && e.state == AiState::Chase;
    e.noticing = visible && e.state != AiState::Chase;
    if (e.noticing) e.lookAngle = angleOf(target->pos - e.pos);

    // The glimpse vanished before they were sure: go and have a look.
    if (wasNoticing && !e.noticing && e.state != AiState::Chase && e.awareness >= kInvestigateThreshold) {
        setEnemyState(e, AiState::Investigate);
    }
}

const Player* World::enemyTarget(Enemy& e, float* outDist) const noexcept {
    if (e.target != kNoSlot) {
        const Player& p = players_[e.target];
        if (p.active && p.alive) {
            *outDist = length(p.pos - e.pos);
            return &p;
        }
        // Died or left since the last look; thinkEnemy finds the next one.
        e.target = kNoSlot;
        e.seesTarget = e.noticing = false;
    }
    return nearestAlivePlayer(e.pos, outDist);
}

float World::enemyFacingTarget(const Enemy& e, const Player* target) const noexcept {
    if (e.seesTarget && target) return angleOf(target->pos - e.pos);
    if (e.noticing || e.state == AiState::Search) return e.lookAngle;
    if (lengthSq(e.vel) > 25.0f) return angleOf(e.vel);
    return e.lookAngle;
}

std::optional<Vec2> World::findWaypoint(const Enemy& e, Vec2 goal) {
    const int w = map_.width();
    const TilePos start{Tilemap::toTile(e.pos.x), Tilemap::toTile(e.pos.y)};
    const TilePos end{Tilemap::toTile(goal.x), Tilemap::toTile(goal.y)};
    if (start == end || map_.solid(start.x, start.y) || map_.solid(end.x, end.y)) return std::nullopt;

    const auto startIdx = static_cast<std::uint32_t>(start.y * w + start.x);
    const auto endIdx = static_cast<std::uint32_t>(end.y * w + end.x);
    std::fill(pathField_.begin(), pathField_.end(), kUnreachable);
    pathField_[endIdx] = 0;
    flowQueue_[0] = endIdx;
    spreadField(map_, pathField_, flowQueue_, 1, startIdx);
    if (pathField_[startIdx] == kUnreachable) return std::nullopt;

    // Furthest tile along the route it can walk straight to, so it doesn't zigzag
    // from tile to tile. Its own tile's centre is always safe, and from there so is
    // the next tile.
    const float half = e.tuning().halfExtent;
    Vec2 best = tileCenter(start);
    for (TilePos t = start; t != end;) {
        t = downhill(map_, pathField_, t);
        const Vec2 c = tileCenter(t);
        if (!walkClear(map_, e.pos, c, half)) break;
        best = c;
    }
    return best;
}

Vec2 World::steerToward(Enemy& e, Vec2 goal) {
    const bool reached = e.detour && lengthSq(e.waypoint - e.pos) <= kWaypointReached * kWaypointReached;
    if (e.pathTicks > 0) --e.pathTicks;
    if (e.pathTicks == 0 || reached) {
        // Staggered like thinkEnemy, so a group alerted at once doesn't stay in step.
        e.pathTicks = static_cast<std::uint8_t>(kThinkInterval - (tick_ + e.id.index) % kThinkInterval);
        e.detour = false;
        if (!walkClear(map_, e.pos, goal, e.tuning().halfExtent)) {
            if (const std::optional<Vec2> next = findWaypoint(e, goal)) {
                e.waypoint = *next;
                e.detour = true;
            }
        }
    }
    return normalizeOrZero((e.detour ? e.waypoint : goal) - e.pos);
}

Vec2 World::desiredEnemyVelocity(Enemy& e, const Player* target) {
    const EnemyTuning& t = e.tuning();
    if (e.noticing) return {}; // freeze and stare while making sure

    switch (e.state) {
    case AiState::Idle: {
        if (mission_) {
            // Placed guards: stroll around their post, head back when they wander off
            // (or after investigating somewhere else).
            if (lengthSq(e.home - e.pos) > kHomeRadius * kHomeRadius) e.returning = true;
            else if (e.returning && lineOfSight(map_, e.pos, e.home)) e.returning = false; // not just behind a wall
            if (e.returning) return steerToward(e, e.home) * t.wanderSpeed;
        } else if (target && length(target->pos - e.pos) > kPatrolRadius) {
            // Far from the action: drift toward it (waves would stall otherwise),
            // facing the walking direction so they can be flanked.
            if (const Vec2 flow = flowDirection(e.pos); lengthSq(flow) > 0.0f) return flow * t.wanderSpeed;
        }
        if (e.wanderTicks == 0) {
            e.wanderTicks = static_cast<std::uint16_t>(60 + rng_.next() % 90);
            e.wanderDir = (rng_.nextFloat() < 0.5f) ? Vec2{} : fromAngle(rng_.range(0.0f, 2.0f * kPi));
        }
        if (lengthSq(e.wanderDir) == 0.0f && e.lookTicks == 0) {
            // Standing around: glance somewhere new now and then.
            e.lookTicks = static_cast<std::uint16_t>(70 + rng_.next() % 90);
            e.lookAngle = wrapAngle(e.aim + rng_.range(-2.2f, 2.2f));
        }
        return e.wanderDir * t.wanderSpeed;
    }
    case AiState::Investigate: {
        const Vec2 to = e.lastSeen - e.pos;
        if (length(to) <= kArriveDist || e.stateTicks >= kInvestigateMaxTicks) {
            setEnemyState(e, AiState::Search);
            return {};
        }
        return steerToward(e, e.lastSeen) * (t.speed * kInvestigateSpeed);
    }
    case AiState::Search: {
        if (e.stateTicks >= kSearchTicks) {
            setEnemyState(e, AiState::Idle);
            e.awareness = std::min(e.awareness, 0.25f);
            return {};
        }
        if (e.lookTicks == 0) {
            e.lookTicks = static_cast<std::uint16_t>(35 + rng_.next() % 40);
            e.lookAngle = wrapAngle(e.aim + rng_.range(0.9f, 1.9f) * ((rng_.next() & 1u) ? 1.0f : -1.0f));
        }
        return {};
    }
    case AiState::Chase:
        break;
    }

    if (e.seesTarget && target) {
        const Vec2 to = target->pos - e.pos;
        const float dist = length(to);
        const Vec2 dir = normalizeOrZero(to);
        // Rushers close all the way in. A visible target can still have a corner in the way.
        if (t.preferredRange <= 0.0f || dist > t.preferredRange + 20.0f) return steerToward(e, target->pos) * t.speed;
        if (dist < t.preferredRange - 30.0f) return -dir * t.speed;
        const Vec2 perp{-dir.y * static_cast<float>(e.strafeSign), dir.x * static_cast<float>(e.strafeSign)};
        return perp * (t.speed * 0.6f);
    }

    // Lost sight: push to where they were last seen, then search there. No
    // wall-hacks: they don't know where the player went.
    const Vec2 to = e.lastSeen - e.pos;
    if (length(to) <= kArriveDist || e.aggroTicks == 0) {
        setEnemyState(e, AiState::Search);
        e.lookAngle = e.aim;
        return {};
    }
    return steerToward(e, e.lastSeen) * t.speed;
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
        decrement(e.lookTicks);
        if (e.stateTicks < 0xffff) ++e.stateTicks;
        if (e.state == AiState::Chase && !e.seesTarget) decrement(e.aggroTicks);
        if (e.state == AiState::Chase && e.seesTarget) e.aggroTicks = kLostSightTicks;

        thinkEnemy(e, i);
        float dist = 0.0f;
        const Player* target = enemyTarget(e, &dist);
        if (!target && e.state != AiState::Idle) {
            setEnemyState(e, AiState::Idle);
            e.seesTarget = e.noticing = false;
        }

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

        // Facing turns at a limited rate: alert enemies whip around, calm ones look about.
        const bool alert = e.state == AiState::Chase || e.state == AiState::Investigate || e.noticing;
        e.aim = turnToward(e.aim, enemyFacingTarget(e, target), (alert ? kTurnAlert : kTurnCalm) * kTickDt);

        if (!target) continue;

        // Ranged attack: bursts. A started burst finishes even if sight is lost.
        const bool onTarget =
            e.seesTarget && std::fabs(wrapAngle(angleOf(target->pos - e.pos) - e.aim)) <= kAimTolerance;
        const bool startBurst = e.burstLeft == 0 && onTarget && dist <= t.shootRange;
        if (t.shootRange > 0.0f && e.attackCooldown == 0 && (e.burstLeft > 0 || startBurst)) {
            if (e.burstLeft == 0) {
                e.burstLeft = t.burstCount;
                makeNoise(e.pos, 260.0f, 160.0f, &e); // allies come to help
            }
            const Vec2 muzzle = e.pos + fromAngle(e.aim) * 8.0f;
            const float offset = t.bulletSpread * (rng_.nextFloat() + rng_.nextFloat() - 1.0f);
            const auto lifetime = static_cast<std::uint16_t>(t.shootRange * 1.8f / t.bulletSpeed * static_cast<float>(kTickRate));
            const float angle = e.aim + offset;
            std::array<float, kMaxPellets> pellets{};
            pellets[0] = angle;
            for (std::uint8_t k = 1; k < t.pellets; ++k) pellets[k] = angle + t.pelletSpread * rng_.range(-1.0f, 1.0f);
            fireShot({.team = Team::Enemy,
                      .owner = kNoSlot,
                      .weapon = t.weapon,
                      .origin = e.pos,
                      .muzzle = muzzle,
                      .angle = angle,
                      .speed = t.bulletSpeed,
                      .lifetime = lifetime,
                      .damage = t.bulletDamage,
                      .knockback = 40.0f},
                     std::span<const float>(pellets.data(), t.pellets));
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
                    if (damagePlayer(p, t.contactDamage, dir * 180.0f, kNoSlot)) {
                        e.vel = -dir * 80.0f;
                        e.attackCooldown = t.meleeCooldown;
                        setEnemyState(e, AiState::Chase);
                        e.awareness = 1.0f;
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
