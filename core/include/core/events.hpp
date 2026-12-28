#pragma once

#include "core/entity.hpp"
#include "core/math.hpp"
#include "core/weapons.hpp"

#include <cstdint>

namespace td {

enum class Team : std::uint8_t { Player, Enemy };

inline constexpr std::uint8_t kNoSlot = 0xff; // "no player" (AI, the world)

enum class EventType : std::uint8_t {
    Shot,              // pos = muzzle, dir = shot direction, value = owner slot (0xff = enemy), weapon
    DryFire,           // tried to shoot with an empty magazine
    ReloadStarted,     // value = 1 for an empty reload (bolt release at the end), weapon
    ReloadFinished,    // value = 1 for an empty reload (shell-fed: the pump stroke after the first shell), weapon
    ProjectileHitWall, // pos = impact, dir = surface normal, value = owner slot (kNoSlot = enemy)
    EnemyHurt,         // pos = enemy, dir = hit direction, value = remaining hp, source = shooter slot
    EnemyDied,         // value = EnemyType, source = killer slot
    EnemySpawned,      // value = EnemyType
    PlayerHurt,        // value = remaining hp, dir = hit direction (away from the attacker), source = attacker slot
    PlayerDied,
    WaveStarted,       // value = wave number
    WaveCleared,       // value = wave number
    PlayerKilled,      // entity = victim, value = killer slot (kNoSlot = AI / world)
    PlayerSpawned,     // entity = player, pos = spawn point
    RoundStarted,
    RoundEnded,        // value = winner slot (kNoSlot = nobody)
    WeaponSwitched,    // entity = player, weapon = the one being drawn
    ShellLoaded,       // entity = player, value = rounds now loaded, weapon
    ActionCycled,      // manual action worked after a shot (pump): entity = player, pos, dir = aim, weapon
    StageStarted,      // mission: value = stage index
    StageCleared,      // mission: value = stage index
    MissionComplete,   // mission: value = last stage index
    MoneyEarned,       // mission: entity = player, pos = where (the kill), value = amount
    Purchased,         // mission: entity = player, value = ShopItem
    PickedUp,          // entity = player, pos = pickup, value = PickupType, source = player slot
    Melee,             // melee swing: entity = player, pos, dir = aim, weapon in hand
    MeleeHit,          // melee strike landed: pos = impact, dir = strike direction, source = striker slot
    Sold,              // mission: entity = player, value = ShopItem (a gun sold back)
};
inline constexpr std::uint8_t kEventTypeCount = static_cast<std::uint8_t>(EventType::Sold) + 1;

// Something that happened during a tick. The client consumes these for audio,
// VFX and HUD; the simulation never depends on them being read.
struct Event {
    EventType type;
    Team team = Team::Player;
    EntityId entity;
    Vec2 pos;
    Vec2 dir;
    std::int32_t value = 0;
    WeaponType weapon = WeaponType::AssaultRifle; // Shot, Reload*, WeaponSwitched, ShellLoaded, ActionCycled
    std::uint8_t source = kNoSlot; // player who caused it (EnemyHurt, EnemyDied, PlayerHurt, PickedUp); kNoSlot = AI / world
};

} // namespace td
