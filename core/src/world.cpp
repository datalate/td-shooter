#include "core/world.hpp"

#include <algorithm>
#include <bit>
#include <cmath>

namespace td {

namespace {

constexpr std::uint64_t kFnvOffset = 0xcbf29ce484222325ULL;
constexpr std::uint64_t kFnvPrime = 0x100000001b3ULL;

constexpr void hashU64(std::uint64_t& h, std::uint64_t v) noexcept {
    for (int i = 0; i < 8; ++i) {
        h ^= (v >> (i * 8)) & 0xffu;
        h *= kFnvPrime;
    }
}

void hashF(std::uint64_t& h, float f) noexcept { hashU64(h, std::bit_cast<std::uint32_t>(f)); }

// Moves `v` toward `target` by at most `maxDelta` (vector length).
Vec2 approach(Vec2 v, Vec2 target, float maxDelta) noexcept {
    const Vec2 d = target - v;
    const float dist = length(d);
    if (dist <= maxDelta || dist <= 1e-6f) return target;
    return v + d * (maxDelta / dist);
}

} // namespace

World::World(std::uint64_t seed) : rng_(seed), players_(kMaxPlayers) {
    for (std::uint32_t i = 0; i < kMaxPlayers; ++i) players_[i].id = EntityId{i, 0};
}

void World::setMap(Tilemap map) { map_ = std::move(map); }

EntityId World::addPlayer() {
    for (Player& p : players_) {
        if (p.active) continue;
        p.active = true;
        p.id.generation++;
        p.pos = p.prevPos = map_.spawnPoint();
        p.vel = {};
        p.aim = 0.0f;
        return p.id;
    }
    return {};
}

void World::step(std::span<const PlayerInput> inputs) {
    const std::size_t n = std::min(inputs.size(), players_.size());
    for (std::size_t i = 0; i < players_.size(); ++i) {
        Player& p = players_[i];
        if (!p.active) continue;
        p.prevPos = p.pos;
        stepPlayer(p, i < n ? inputs[i] : PlayerInput{});
    }
    ++tick_;
}

void World::stepPlayer(Player& p, const PlayerInput& in) {
    const PlayerTuning& t = playerTuning_;

    // Clamp analog input to the unit circle (no faster diagonals).
    Vec2 dir{std::clamp(in.moveX, -1.0f, 1.0f), std::clamp(in.moveY, -1.0f, 1.0f)};
    if (lengthSq(dir) > 1.0f) dir = normalizeOrZero(dir);

    const bool moving = lengthSq(dir) > 0.0f;
    const Vec2 targetVel = dir * t.maxSpeed;
    p.vel = approach(p.vel, targetVel, (moving ? t.acceleration : t.friction) * kTickDt);

    const Vec2 newPos = moveAndCollide(map_, p.bounds(t), p.vel * kTickDt);
    // Kill velocity on blocked axes so we don't "stick" pressing into walls.
    const Vec2 expected = p.pos + p.vel * kTickDt;
    if (newPos.x != expected.x) p.vel.x = 0.0f;
    if (newPos.y != expected.y) p.vel.y = 0.0f;
    p.pos = newPos;
    p.aim = in.aimAngle;
}

std::uint64_t World::stateHash() const noexcept {
    std::uint64_t h = kFnvOffset;
    hashU64(h, tick_);
    hashU64(h, rng_.state());
    for (const Player& p : players_) {
        if (!p.active) continue;
        hashU64(h, p.id.index);
        hashU64(h, p.id.generation);
        hashF(h, p.pos.x);
        hashF(h, p.pos.y);
        hashF(h, p.vel.x);
        hashF(h, p.vel.y);
        hashF(h, p.aim);
    }
    return h;
}

} // namespace td
