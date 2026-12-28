#pragma once

// Mission mode data: a mission is a list of stages (a map plus its enemies),
// played in order with a shop in between. Plain data, no I/O: mapio loads it
// from assets/missions.json and the stage maps.

#include "core/enemy_types.hpp"
#include "core/math.hpp"
#include "core/pickups.hpp"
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

// `count` pickups of `type` on random reachable floor (placeRandomPickups).
struct RandomPickup {
    PickupType type = PickupType::Medkit;
    std::uint16_t count = 0;
};

struct StageDef {
    std::string name;
    Tilemap map;
    std::vector<EnemyPlacement> placed;
    std::vector<RandomSpawn> random;
    std::vector<RandomPickup> randomPickups;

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
    std::array<std::int32_t, kAmmoCount> startReserve{0, 34, 0}; // per AmmoType
    std::vector<StageDef> stages;
};

// Appends the stage's random pickups to `map` (after the fixed ones), on floor
// reachable from the player spawn, away from it and from other pickups. A pure
// function of (map, stage, seed, stageIndex): the server's World and the client
// both call it with the match seed, so the positions never go over the wire.
// The same match places them the same way on every attempt at a stage. Not for
// the hot path (allocates a BFS buffer).
void placeRandomPickups(Tilemap& map, const StageDef& stage, std::uint64_t seed, std::size_t stageIndex);

// FNV-1a over everything that affects the simulation: client and server check
// they play the same mission.
std::uint64_t missionHash(const MissionDef& m) noexcept;

// ---- Shop -------------------------------------------------------------------

enum class ShopItem : std::uint8_t { Uzi, M4, M870, Ammo556, Ammo9mm, Ammo12ga, MaxHp, Armor, Count };
inline constexpr std::size_t kShopItemCount = static_cast<std::size_t>(ShopItem::Count);

enum class ShopKind : std::uint8_t { Weapon, Ammo, MaxHp, Armor };

struct ShopItemDef {
    const char* label;
    ShopKind kind;
    WeaponType weapon = WeaponType::Count; // Weapon
    AmmoType ammo = AmmoType::Count;       // Ammo
    std::int32_t price = 0;                // MaxHp: see kMaxHpPrices
};

inline constexpr std::array<ShopItemDef, kShopItemCount> kShopItems{{
    {.label = "UZI SMG", .kind = ShopKind::Weapon, .weapon = WeaponType::Smg, .price = 700},
    {.label = "M4 CARBINE", .kind = ShopKind::Weapon, .weapon = WeaponType::AssaultRifle, .price = 1800},
    {.label = "M870 SHOTGUN", .kind = ShopKind::Weapon, .weapon = WeaponType::Shotgun, .price = 1200},
    {.label = "5.56 AMMO X30", .kind = ShopKind::Ammo, .ammo = AmmoType::Rifle556, .price = 40},
    {.label = "9MM AMMO X17", .kind = ShopKind::Ammo, .ammo = AmmoType::Pistol9mm, .price = 10},
    {.label = "12GA SHELLS X7", .kind = ShopKind::Ammo, .ammo = AmmoType::Shell12ga, .price = 25},
    {.label = "MAX HEALTH +20", .kind = ShopKind::MaxHp},
    {.label = "ARMOR VEST", .kind = ShopKind::Armor, .price = 1000}, // a new vest, or a damaged one replaced
}};

inline constexpr std::int32_t kMaxHpStep = 20;
// Paid to every player in the mission when a stage is cleared.
inline constexpr std::int32_t kStageClearBonus = 200;
inline constexpr std::array<std::int32_t, 5> kMaxHpPrices{250, 300, 350, 400, 450};
inline constexpr std::uint8_t kMaxHpUpgrades = static_cast<std::uint8_t>(kMaxHpPrices.size());

constexpr const ShopItemDef& shopItem(ShopItem i) noexcept { return kShopItems[static_cast<std::size_t>(i)]; }
// Spare rounds a player can carry of one ammo type.
constexpr std::int32_t maxReserve(AmmoType a) noexcept { return ammoDef(a).maxReserve; }
// Rounds in one shop ammo pack.
constexpr std::int32_t ammoPackRounds(AmmoType a) noexcept { return ammoDef(a).packRounds; }
// Whether the player owns any gun that fires this ammo (buying it is pointless otherwise).
constexpr bool usesAmmo(const Player& p, AmmoType a) noexcept {
    for (std::size_t w = 0; w < kWeaponCount; ++w)
        if (kWeapons[w].ammo == a && p.owns(static_cast<WeaponType>(w))) return true;
    return false;
}

enum class ShopStatus : std::uint8_t { Ok, TooExpensive, AlreadyOwned, NotOwned, Full, Maxed };

// Price of `item` for this player right now (MaxHp gets dearer per level).
std::int32_t shopPrice(const Player& p, ShopItem item) noexcept;
ShopStatus shopCheck(const Player& p, ShopItem item) noexcept;
// Applies a purchase that passed shopCheck(). Returns false (and changes nothing) otherwise.
bool applyPurchase(Player& p, ShopItem item) noexcept;

// ---- Selling guns -------------------------------------------------------------
// Owned shop guns (however they were obtained) sell back for half the shop price.
// The rounds in the magazine go back to the reserve (clamped to maxReserve).
inline constexpr std::int32_t kSellPercent = 50;

enum class SellStatus : std::uint8_t { Ok, NotWeapon, NotOwned, LastGun };

std::int32_t sellPrice(ShopItem item) noexcept;
SellStatus sellCheck(const Player& p, ShopItem item) noexcept;
// Applies a sale that passed sellCheck(). Returns false (and changes nothing) otherwise.
bool applySale(Player& p, ShopItem item) noexcept;

} // namespace td
