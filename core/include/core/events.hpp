#pragma once

#include "core/entity.hpp"
#include "core/math.hpp"

#include <cstdint>

namespace td {

enum class Team : std::uint8_t { Player, Enemy };

enum class EventType : std::uint8_t {
    Shot,              // pos = muzzle, dir = shot direction
    DryFire,           // tried to shoot with an empty magazine
    ReloadStarted,
    ReloadFinished,
    ProjectileHitWall, // pos = impact, dir = surface normal
    EnemyHurt,         // pos = enemy, dir = hit direction, value = remaining hp
    EnemyDied,         // value = EnemyType
    EnemySpawned,      // value = EnemyType
    PlayerHurt,        // value = remaining hp
    PlayerDied,
    WaveStarted,       // value = wave number
    WaveCleared,       // value = wave number
};

// Something that happened during a tick. The client consumes these for audio,
// VFX and HUD; the simulation never depends on them being read.
struct Event {
    EventType type;
    Team team = Team::Player;
    EntityId entity;
    Vec2 pos;
    Vec2 dir;
    std::int32_t value = 0;
};

} // namespace td
