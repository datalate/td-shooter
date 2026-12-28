#pragma once

// Map pickups: weapons, ammo boxes and medkits placed in the map (Tiled point
// objects of type "pickup", see mapio). Collected by walking over them; they
// respawn on a timer in Deathmatch and are one-time in missions. Waves has none.

#include "core/math.hpp"
#include "core/player.hpp"
#include "core/sim.hpp"
#include "core/weapons.hpp"

#include <array>
#include <cstddef>
#include <cstdint>

namespace td {

enum class PickupType : std::uint8_t { M4, Glock, M870, Ammo556, Ammo9mm, Ammo12ga, Medkit, Uzi, Armor, Count };
inline constexpr std::size_t kPickupTypeCount = static_cast<std::size_t>(PickupType::Count);

// Pickups per map: availability is replicated as a 64-bit mask.
inline constexpr std::size_t kMaxPickups = 64;

enum class PickupKind : std::uint8_t { Weapon, Ammo, Health, Armor };

struct PickupDef {
    const char* key;   // Tiled "item" property
    const char* label; // HUD toast
    const char* tag;   // world label under the pickup ("" = none)
    PickupKind kind;
    WeaponType weapon = WeaponType::AssaultRifle; // Weapon
    AmmoType ammo = AmmoType::Rifle556;           // Ammo
    std::int32_t amount = 0;                      // Ammo: rounds; Health: hp; Armor: points
    std::uint16_t respawnTicks = 0;               // Deathmatch
};

inline constexpr std::array<PickupDef, kPickupTypeCount> kPickups{{
    {.key = "m4", .label = "M4", .tag = "M4", .kind = PickupKind::Weapon, .weapon = WeaponType::AssaultRifle,
     .respawnTicks = 30 * kTickRate},
    {.key = "glock", .label = "GLOCK 17", .tag = "GLOCK", .kind = PickupKind::Weapon, .weapon = WeaponType::Pistol,
     .respawnTicks = 30 * kTickRate},
    {.key = "m870", .label = "M870", .tag = "M870", .kind = PickupKind::Weapon, .weapon = WeaponType::Shotgun,
     .respawnTicks = 30 * kTickRate},
    {.key = "ammo_556", .label = "5.56", .tag = "5.56", .kind = PickupKind::Ammo, .ammo = AmmoType::Rifle556, .amount = 60,
     .respawnTicks = 20 * kTickRate},
    {.key = "ammo_9mm", .label = "9MM", .tag = "9MM", .kind = PickupKind::Ammo, .ammo = AmmoType::Pistol9mm, .amount = 34,
     .respawnTicks = 20 * kTickRate},
    {.key = "ammo_12ga", .label = "12GA", .tag = "12GA", .kind = PickupKind::Ammo, .ammo = AmmoType::Shell12ga, .amount = 14,
     .respawnTicks = 20 * kTickRate},
    {.key = "medkit", .label = "HP", .tag = "", .kind = PickupKind::Health, .amount = 50, .respawnTicks = 25 * kTickRate},
    {.key = "uzi", .label = "UZI", .tag = "UZI", .kind = PickupKind::Weapon, .weapon = WeaponType::Smg,
     .respawnTicks = 30 * kTickRate},
    {.key = "armor", .label = "ARMOR VEST", .tag = "VEST", .kind = PickupKind::Armor, .amount = kMaxArmor,
     .respawnTicks = 40 * kTickRate},
}};

constexpr const PickupDef& pickupDef(PickupType t) noexcept { return kPickups[static_cast<std::size_t>(t)]; }

struct PickupSpawn {
    PickupType type = PickupType::Medkit;
    Vec2 pos;
};

// Medkits heal past maxHp, up to this (or maxHp if that is higher).
inline constexpr std::int32_t kMedkitHpCap = 200;
constexpr std::int32_t medkitHpCap(std::int32_t maxHp) noexcept { return maxHp > kMedkitHpCap ? maxHp : kMedkitHpCap; }

// Half size of a pickup's collection box (the player's box must overlap it).
inline constexpr float kPickupHalfExtent = 4.0f;

// Deathmatch on a map with pickups: everyone (re)spawns with this.
inline constexpr std::uint8_t kDeathmatchStartOwned = 1u << static_cast<unsigned>(WeaponType::Pistol);
inline constexpr std::array<std::int32_t, kAmmoCount> kDeathmatchStartReserve{0, 34, 0};

// Gives `p` what the pickup holds. Returns false (and changes nothing) if it
// would give nothing: an infinite or full reserve, health at medkitHpCap.
// Weapons: an unowned gun comes loaded plus a spare magazine (never switched to:
// the input carries the selected weapon); an owned one gives a magazine of spares.
// Medkits overheal: +amount up to medkitHpCap(maxHp). Vests: +amount armor up to
// kMaxArmor (nothing when the vest is already full).
bool applyPickup(Player& p, PickupType type) noexcept;

} // namespace td
