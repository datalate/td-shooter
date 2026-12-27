#pragma once

// Mission mode data: a mission is a list of stages (a map plus its enemies),
// played in order with a shop in between. Plain data, no I/O: mapio loads it
// from assets/missions.json and the stage maps.

#include "core/enemy_types.hpp"
#include "core/math.hpp"
#include "core/player.hpp"
#include "core/tilemap.hpp"
#include "core/weapons.hpp"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace td {

struct EnemyPlacement {
    EnemyType type = EnemyType::Grunt;
    Vec2 pos;
    float facing = 0.0f; // radians
};

// `count` enemies of `type` on random reachable floor away from the player spawn.
struct RandomSpawn {
    EnemyType type = EnemyType::Grunt;
    std::uint16_t count = 0;
};

struct StageDef {
    std::string name;
    Tilemap map;
    std::vector<EnemyPlacement> placed;
    std::vector<RandomSpawn> random;

    // How many enemies of each type the stage has (placed + random).
    std::array<std::uint32_t, kEnemyTypeCount> roster() const noexcept;
    std::uint32_t enemyCount() const noexcept;
};

inline constexpr std::uint8_t weaponBit(WeaponType w) noexcept {
    return static_cast<std::uint8_t>(1u << static_cast<unsigned>(w));
}
inline constexpr std::uint8_t kAllWeapons = static_cast<std::uint8_t>((1u << kWeaponCount) - 1u);

struct MissionDef {
    std::string id;
    std::string name;
    std::string description;
    std::int32_t startMoney = 0;
    std::int32_t startHp = 100;
    std::uint8_t startOwned = weaponBit(WeaponType::Pistol);
    std::array<std::int32_t, kWeaponCount> startReserve{0, 34, 0};
    std::vector<StageDef> stages;
};

// FNV-1a over everything that affects the simulation: client and server check
// they play the same mission.
std::uint64_t missionHash(const MissionDef& m) noexcept;

// ---- Shop -------------------------------------------------------------------

enum class ShopItem : std::uint8_t { M4, M870, AmmoM4, AmmoGlock, AmmoM870, MaxHp, Count };
inline constexpr std::size_t kShopItemCount = static_cast<std::size_t>(ShopItem::Count);

enum class ShopKind : std::uint8_t { Weapon, Ammo, MaxHp };

struct ShopItemDef {
    const char* label;
    ShopKind kind;
    WeaponType weapon; // Weapon / Ammo
    std::int32_t price; // MaxHp: see kMaxHpPrices
};

inline constexpr std::array<ShopItemDef, kShopItemCount> kShopItems{{
    {"M4 CARBINE", ShopKind::Weapon, WeaponType::AssaultRifle, 1500},
    {"M870 SHOTGUN", ShopKind::Weapon, WeaponType::Shotgun, 1000},
    {"M4 MAGAZINE", ShopKind::Ammo, WeaponType::AssaultRifle, 35},
    {"GLOCK MAGAZINE", ShopKind::Ammo, WeaponType::Pistol, 10},
    {"12GA SHELLS X7", ShopKind::Ammo, WeaponType::Shotgun, 25},
    {"MAX HEALTH +20", ShopKind::MaxHp, WeaponType::AssaultRifle, 0},
}};

inline constexpr std::int32_t kMaxHpStep = 20;
// Paid to every player in the mission when a stage is cleared.
inline constexpr std::int32_t kStageClearBonus = 200;
inline constexpr std::array<std::int32_t, 5> kMaxHpPrices{150, 200, 250, 300, 350};
inline constexpr std::uint8_t kMaxHpUpgrades = static_cast<std::uint8_t>(kMaxHpPrices.size());

constexpr const ShopItemDef& shopItem(ShopItem i) noexcept { return kShopItems[static_cast<std::size_t>(i)]; }
// Spare rounds a player can carry for a weapon.
constexpr std::int32_t maxReserve(WeaponType w) noexcept { return weaponDef(w).magazine * 10; }
// Rounds in one ammo pack: a magazine's worth (shotgun: 7 shells).
constexpr std::int32_t ammoPackRounds(WeaponType w) noexcept { return weaponDef(w).magazine; }

enum class ShopStatus : std::uint8_t { Ok, TooExpensive, AlreadyOwned, NotOwned, Full, Maxed };

// Price of `item` for this player right now (MaxHp gets dearer per level).
std::int32_t shopPrice(const Player& p, ShopItem item) noexcept;
ShopStatus shopCheck(const Player& p, ShopItem item) noexcept;
// Applies a purchase that passed shopCheck(). Returns false (and changes nothing) otherwise.
bool applyPurchase(Player& p, ShopItem item) noexcept;

} // namespace td
