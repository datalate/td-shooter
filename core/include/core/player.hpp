#pragma once

#include "core/entity.hpp"
#include "core/math.hpp"
#include "core/weapons.hpp"

#include <array>
#include <cstdint>

namespace td {

struct PlayerTuning {
    float maxSpeed = 95.0f;
    float acceleration = 1400.0f;
    float friction = 1600.0f;
    Vec2 halfExtents{5.0f, 5.0f};
    std::int32_t maxHp = 100;
    std::uint16_t invulnTicks = 6; // only prevents several hits landing in one instant
    float walkFactor = 0.52f;      // speed multiplier while walking (quiet): ~49.5 px/s
};

// Armor vest: soaks 3/5 of each hit (rounded) while it has points left, and
// loses what it soaks; the rest goes to HP.
inline constexpr std::int32_t kMaxArmor = 100;
constexpr std::int32_t absorbedByArmor(std::int32_t armor, std::int32_t damage) noexcept {
    if (armor <= 0 || damage <= 0) return 0;
    const std::int32_t share = (damage * 3 + 2) / 5;
    return share < armor ? share : armor;
}

struct Player {
    EntityId id;
    Vec2 pos;
    Vec2 prevPos; // position at the start of the last tick, for render interpolation
    Vec2 vel;
    float aim = 0.0f;
    bool active = false; // slot in use
    bool alive = false;
    std::int32_t hp = 0;
    std::array<std::int32_t, kWeaponCount> ammo{}; // rounds loaded in each weapon
    WeaponType weapon = WeaponType::AssaultRifle;
    std::uint16_t fireCooldown = 0;   // of the weapon in hand
    // Guns put away keep their own cooldown (by WeaponType; 0 for the one in hand),
    // so swapping away and back can't shorten it.
    std::array<std::uint16_t, kWeaponCount> stowedCooldown{};
    std::uint8_t unpumpedMask = 0;    // bit per WeaponType: put away before its pump was worked
    std::uint16_t switchTicks = 0;    // >0 while drawing the current weapon (counts down)
    std::uint16_t reloadTicks = 0;    // >0 while reloading (counts down; shell-fed: the current step)
    std::uint16_t reloadTotal = 0;    // length of the current reload step, for progress display
    bool reloadEmpty = false;         // the reload started from empty (bolt release / pump to come)
    bool triggerReleased = true;      // semi-auto: the trigger has been let go since the last shot
    bool meleeReleased = true;        // the melee button has been let go since the last strike
    std::uint16_t meleeCooldown = 0;  // >0: ticks until the next melee strike
    std::uint16_t ticksSinceShot = 0xffff;
    float bloom = 0.0f;               // extra spread from sustained fire (radians)
    std::uint16_t invulnTicks = 0;
    std::uint16_t spawnProtectTicks = 0; // >0 right after spawning: immune; firing ends it
    std::uint16_t respawnTicks = 0;      // deathmatch: >0 while dead, counts down to respawn
    std::uint32_t kills = 0;
    std::uint32_t deaths = 0;
    bool ready = false; // mission shop: waiting for the others (see World::setReady); not predicted
    bool god = false; // testing cheat (single player): takes no damage
    // Economy and loadout. Mission mode starts with little; other modes own every
    // weapon with infinite spare ammo (reserve < 0).
    std::int32_t money = 0;
    std::int32_t maxHp = 100;
    std::uint8_t hpUpgrades = 0;                     // mission: max-HP upgrades bought
    std::int32_t armor = 0;                          // vest points (0..kMaxArmor), see absorbedByArmor()
    std::uint8_t ownedMask = static_cast<std::uint8_t>((1u << kWeaponCount) - 1u); // bit per WeaponType
    std::array<std::int32_t, kAmmoCount> reserve = makeInfiniteReserve(); // spare rounds per AmmoType

    static constexpr std::array<std::int32_t, kAmmoCount> makeInfiniteReserve() noexcept {
        std::array<std::int32_t, kAmmoCount> r{};
        r.fill(-1);
        return r;
    }

    bool owns(WeaponType w) const noexcept { return ((ownedMask >> static_cast<unsigned>(w)) & 1u) != 0; }
    bool owns(std::uint8_t w) const noexcept { return w < kWeaponCount && ((ownedMask >> w) & 1u) != 0; }
    // Spare rounds for the current weapon: < 0 means infinite.
    std::int32_t spare() const noexcept { return reserve[static_cast<std::size_t>(weaponDef(weapon).ammo)]; }
    std::int32_t& spareFor(WeaponType w) noexcept { return reserve[static_cast<std::size_t>(weaponDef(w).ammo)]; }
    // Takes up to `n` spare rounds for the current weapon; returns how many it got.
    std::int32_t takeSpare(std::int32_t n) noexcept {
        std::int32_t& r = spareFor(weapon);
        if (r < 0) return n;
        const std::int32_t got = n < r ? n : r;
        r -= got;
        return got;
    }

    Aabb bounds(const PlayerTuning& t) const noexcept { return {pos, t.halfExtents}; }
    // Rounds in the current weapon.
    std::int32_t& mag() noexcept { return ammo[static_cast<std::size_t>(weapon)]; }
    std::int32_t mag() const noexcept { return ammo[static_cast<std::size_t>(weapon)]; }
};

} // namespace td
