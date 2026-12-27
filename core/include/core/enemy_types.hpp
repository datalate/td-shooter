#pragma once

#include "core/weapons.hpp"

#include <array>
#include <cstddef>
#include <cstdint>

namespace td {

// Order matters: the wire format and the atlas (sprites::kEnemyByType) index by it.
enum class EnemyType : std::uint8_t { Grunt, Rusher, Heavy, Shotgunner, Gunman, Thug, Count };
inline constexpr std::size_t kEnemyTypeCount = static_cast<std::size_t>(EnemyType::Count);

struct EnemyTuning {
    const char* key;             // mission files: "grunt", "rusher", ...
    const char* label;           // UI: "GRUNT", ...
    float speed;
    float wanderSpeed;
    float acceleration;
    std::int32_t hp;
    float halfExtent;
    float sightRange;            // how far they can spot you, inside the vision cone
    float fovHalf;               // radians, half-angle of the vision cone
    float preferredRange;        // 0 = rush into contact
    float shootRange;            // 0 = never shoots
    std::uint16_t shootCooldown; // ticks between bursts (plus random 0..39)
    std::uint8_t burstCount;
    std::uint8_t burstInterval;  // ticks between shots in a burst
    float bulletSpeed;
    float bulletSpread;          // radians, cone half-angle
    std::int32_t bulletDamage;   // per pellet
    std::uint8_t pellets;        // projectiles per shot
    float pelletSpread;          // extra cone half-angle of each pellet
    WeaponType weapon;           // what the client plays/shows for its shots
    std::int32_t contactDamage;
    std::uint16_t meleeCooldown; // ticks between contact hits
    std::int32_t bounty;         // mission mode: money for the kill
};

inline constexpr std::array<EnemyTuning, kEnemyTypeCount> kEnemyTuning{{
    // Grunt: keeps distance and fires short bursts.
    {.key = "grunt", .label = "GRUNT", .speed = 48.0f, .wanderSpeed = 22.0f, .acceleration = 600.0f, .hp = 100,
     .halfExtent = 5.0f, .sightRange = 165.0f, .fovHalf = 0.95f, .preferredRange = 95.0f, .shootRange = 160.0f,
     .shootCooldown = 90, .burstCount = 3, .burstInterval = 6, .bulletSpeed = 1000.0f, .bulletSpread = 0.06f,
     .bulletDamage = 9, .pellets = 1, .pelletSpread = 0.0f, .weapon = WeaponType::AssaultRifle, .contactDamage = 10,
     .meleeCooldown = 45, .bounty = 80},
    // Rusher: fast melee.
    {.key = "rusher", .label = "RUSHER", .speed = 82.0f, .wanderSpeed = 30.0f, .acceleration = 900.0f, .hp = 70,
     .halfExtent = 5.0f, .sightRange = 150.0f, .fovHalf = 0.95f, .preferredRange = 0.0f, .shootRange = 0.0f,
     .shootCooldown = 0, .burstCount = 0, .burstInterval = 0, .bulletSpeed = 0.0f, .bulletSpread = 0.0f,
     .bulletDamage = 0, .pellets = 1, .pelletSpread = 0.0f, .weapon = WeaponType::AssaultRifle, .contactDamage = 22,
     .meleeCooldown = 40, .bounty = 40},
    // Heavy: armoured, slow, long bursts.
    {.key = "heavy", .label = "HEAVY", .speed = 34.0f, .wanderSpeed = 16.0f, .acceleration = 420.0f, .hp = 260,
     .halfExtent = 6.0f, .sightRange = 165.0f, .fovHalf = 0.85f, .preferredRange = 110.0f, .shootRange = 170.0f,
     .shootCooldown = 110, .burstCount = 6, .burstInterval = 5, .bulletSpeed = 1050.0f, .bulletSpread = 0.08f,
     .bulletDamage = 10, .pellets = 1, .pelletSpread = 0.0f, .weapon = WeaponType::AssaultRifle, .contactDamage = 14,
     .meleeCooldown = 50, .bounty = 200},
    // Shotgunner: closes in and fires buckshot.
    {.key = "shotgunner", .label = "SHOTGUNNER", .speed = 58.0f, .wanderSpeed = 24.0f, .acceleration = 700.0f,
     .hp = 120, .halfExtent = 5.0f, .sightRange = 150.0f, .fovHalf = 0.95f, .preferredRange = 50.0f,
     .shootRange = 85.0f, .shootCooldown = 80, .burstCount = 1, .burstInterval = 0, .bulletSpeed = 950.0f,
     .bulletSpread = 0.04f, .bulletDamage = 8, .pellets = 6, .pelletSpread = 0.12f, .weapon = WeaponType::Shotgun,
     .contactDamage = 12, .meleeCooldown = 45, .bounty = 100},
    // Gunman: pistol, double taps, the easiest shooter (early mission stages).
    {.key = "gunman", .label = "GUNMAN", .speed = 50.0f, .wanderSpeed = 22.0f, .acceleration = 600.0f, .hp = 80,
     .halfExtent = 5.0f, .sightRange = 150.0f, .fovHalf = 0.95f, .preferredRange = 85.0f, .shootRange = 140.0f,
     .shootCooldown = 80, .burstCount = 2, .burstInterval = 14, .bulletSpeed = 850.0f, .bulletSpread = 0.08f,
     .bulletDamage = 7, .pellets = 1, .pelletSpread = 0.0f, .weapon = WeaponType::Pistol, .contactDamage = 10,
     .meleeCooldown = 45, .bounty = 50},
    // Thug: Uzi, sprays short bursts. A step up from the gunman (more hp, more
    // rounds in the air) but still weaker and less accurate than the M4 grunt.
    {.key = "thug", .label = "THUG", .speed = 54.0f, .wanderSpeed = 24.0f, .acceleration = 650.0f, .hp = 90,
     .halfExtent = 5.0f, .sightRange = 150.0f, .fovHalf = 0.95f, .preferredRange = 75.0f, .shootRange = 130.0f,
     .shootCooldown = 85, .burstCount = 4, .burstInterval = 6, .bulletSpeed = 900.0f, .bulletSpread = 0.10f,
     .bulletDamage = 6, .pellets = 1, .pelletSpread = 0.0f, .weapon = WeaponType::Smg, .contactDamage = 10,
     .meleeCooldown = 45, .bounty = 65},
}};

static_assert([] {
    for (const EnemyTuning& t : kEnemyTuning)
        if (t.pellets == 0 || t.pellets > kMaxPellets) return false;
    return true;
}());

constexpr const EnemyTuning& tuningFor(EnemyType t) noexcept { return kEnemyTuning[static_cast<std::size_t>(t)]; }

} // namespace td
