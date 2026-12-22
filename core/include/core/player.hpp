#pragma once

#include "core/entity.hpp"
#include "core/math.hpp"
#include "core/weapons.hpp"

#include <cstdint>

namespace td {

struct PlayerTuning {
    float maxSpeed = 110.0f;
    float acceleration = 1400.0f;
    float friction = 1600.0f;
    Vec2 halfExtents{5.0f, 5.0f};
    std::int32_t maxHp = 100;
    std::uint16_t invulnTicks = 6; // only prevents several hits landing in one instant
    float walkFactor = 0.45f;      // speed multiplier while walking (quiet)
};

struct Player {
    EntityId id;
    Vec2 pos;
    Vec2 prevPos; // position at the start of the last tick, for render interpolation
    Vec2 vel;
    float aim = 0.0f;
    bool active = false; // slot in use
    bool alive = false;
    std::int32_t hp = 0;
    std::int32_t ammo = 0;
    WeaponType weapon = WeaponType::AssaultRifle;
    std::uint16_t fireCooldown = 0;
    std::uint16_t reloadTicks = 0;    // >0 while reloading (counts down)
    std::uint16_t reloadTotal = 0;    // length of the current reload, for progress display
    std::uint16_t ticksSinceShot = 0xffff;
    float bloom = 0.0f;               // extra spread from sustained fire (radians)
    std::uint16_t invulnTicks = 0;
    std::uint16_t spawnProtectTicks = 0; // >0 right after spawning: immune; firing ends it
    std::uint16_t respawnTicks = 0;      // deathmatch: >0 while dead, counts down to respawn
    std::uint32_t kills = 0;
    std::uint32_t deaths = 0;

    Aabb bounds(const PlayerTuning& t) const noexcept { return {pos, t.halfExtents}; }
};

} // namespace td
