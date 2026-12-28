#pragma once

#include "core/rng.hpp"

#include <array>
#include <cstddef>
#include <cstdint>

namespace td {

// Weapon definitions. Units: pixels, ticks (60 Hz), radians. 1 px ~ 1.5 cm, but
// bullet speeds are scaled down from reality so tracers stay visible.
// The enum order indexes tables, sprites and the wire; the player-facing order
// (number keys 1, 2, 3..., mouse-wheel cycle, HUD list) is kWeaponSlots.
enum class WeaponType : std::uint8_t { AssaultRifle, Pistol, Shotgun, Smg, Count };
inline constexpr std::size_t kWeaponCount = static_cast<std::size_t>(WeaponType::Count);

// Slot i (key i + 1) holds kWeaponSlots[i].
inline constexpr std::array<WeaponType, kWeaponCount> kWeaponSlots{
    WeaponType::Pistol, WeaponType::Smg, WeaponType::Shotgun, WeaponType::AssaultRifle};

constexpr std::size_t weaponSlot(WeaponType t) noexcept {
    for (std::size_t i = 0; i < kWeaponCount; ++i)
        if (kWeaponSlots[i] == t) return i;
    return 0;
}
inline constexpr std::size_t kMaxPellets = 8;

// Cartridges. Spare rounds are kept per ammo type (Player::reserve), so guns
// chambered for the same round share them (e.g. a 9 mm SMG and the Glock).
enum class AmmoType : std::uint8_t { Rifle556, Pistol9mm, Shell12ga, Count };
inline constexpr std::size_t kAmmoCount = static_cast<std::size_t>(AmmoType::Count);

struct AmmoDef {
    const char* name;       // HUD / shop
    const char* key;        // mission files
    std::int32_t packRounds; // rounds in one shop pack
    std::int32_t maxReserve; // spare rounds a player can carry (missions)
};

inline constexpr std::array<AmmoDef, kAmmoCount> kAmmo{{
    {.name = "5.56", .key = "556", .packRounds = 30, .maxReserve = 300},
    {.name = "9MM", .key = "9mm", .packRounds = 17, .maxReserve = 170},
    {.name = "12GA", .key = "12ga", .packRounds = 7, .maxReserve = 70},
}};

constexpr const AmmoDef& ammoDef(AmmoType a) noexcept { return kAmmo[static_cast<std::size_t>(a)]; }

struct WeaponDef {
    const char* name;
    AmmoType ammo;                  // cartridge: reloads draw from that reserve
    bool automatic;                 // false: one shot per trigger pull
    std::uint16_t fireInterval;     // ticks between shots (5 = 720 RPM; includes the pump stroke)
    std::int32_t magazine;          // rounds per magazine (shell-fed: total capacity)
    // Magazine weapons: reloadTicks is a tactical reload, where a round stays
    // chambered (magazine + 1); emptyReloadTicks also releases the bolt.
    // Shell-fed weapons (shellTicks > 0) load one shell per step, interruptible by
    // firing: the first step takes reloadTicks (it includes getting the gun up and a
    // shell in hand), the rest shellTicks each. From empty, the first step instead
    // drops a shell into the ejection port and slams the action shut
    // (emptyReloadTicks), so the gun is ready after one shell. Every step adds one.
    std::uint16_t reloadTicks;
    std::uint16_t emptyReloadTicks;
    std::uint16_t shellTicks;
    std::uint16_t drawTicks;        // switching to this weapon: ticks before it can fire
    std::uint16_t pumpTicks;        // >0: manual action; ticks after a shot when the action is cycled (casing ejected)
    // Accuracy: the cone half-angle is spreadMin + bloom + spreadMoving * speed fraction,
    // capped at spreadMax. Each shot adds spreadPerShot bloom; bloom recovers at
    // spreadRecovery per tick once the trigger has been off for a moment.
    float spreadMin;
    float spreadPerShot;
    float spreadMax;
    float spreadRecovery;
    float spreadMoving;
    std::uint8_t pellets;           // projectiles per shot
    float pelletSpread;             // extra cone half-angle of each pellet around the shot direction
    float bulletSpeed;              // px/s
    std::uint16_t bulletLifetime;   // ticks
    std::int32_t damage;            // per pellet
    // Damage falloff with the distance the round has travelled (muzzle to hit):
    // full damage up to falloffStart px, then linear down to damage * falloffMin at
    // falloffEnd and beyond. falloffMin = 1 disables it. Applies to enemy shots
    // too (they use their weapon's falloff with their own damage).
    float falloffStart;
    float falloffEnd;
    float falloffMin;
    float muzzleOffset;             // px from the shooter's centre
    float knockback;                // px/s added to the target, per pellet
    float recoilKick;               // px of camera kick per shot (client-side feel)
    float noiseRadius;              // px: enemies within this hear the shot (less through walls)

    constexpr bool shellFed() const noexcept { return shellTicks > 0; }
    // Damage fraction at `dist` px from the muzzle.
    constexpr float falloffAt(float dist) const noexcept {
        if (dist <= falloffStart || falloffMin >= 1.0f) return 1.0f;
        if (dist >= falloffEnd) return falloffMin;
        return 1.0f - (1.0f - falloffMin) * (dist - falloffStart) / (falloffEnd - falloffStart);
    }
    // Most rounds the weapon can hold (a chambered round on top of a full magazine).
    constexpr std::int32_t capacity() const noexcept { return shellFed() ? magazine : magazine + 1; }
};

inline constexpr std::array<WeaponDef, kWeaponCount> kWeapons{{
    // M4-style 5.56 carbine, full auto.
    {.name = "M4",
     .ammo = AmmoType::Rifle556,
     .automatic = true,
     .fireInterval = 5,
     .magazine = 30,
     .reloadTicks = 126,
     .emptyReloadTicks = 156,
     .shellTicks = 0,
     .drawTicks = 30,
     .pumpTicks = 0,
     .spreadMin = 0.010f,
     .spreadPerShot = 0.011f,
     .spreadMax = 0.085f,
     .spreadRecovery = 0.004f,
     .spreadMoving = 0.035f,
     .pellets = 1,
     .pelletSpread = 0.0f,
     .bulletSpeed = 1500.0f,
     .bulletLifetime = 30,
     .damage = 34,
     .falloffStart = 0.0f, // no falloff: the rifle keeps its punch across the screen
     .falloffEnd = 1.0f,
     .falloffMin = 1.0f,
     .muzzleOffset = 11.0f,
     .knockback = 25.0f,
     .recoilKick = 1.6f,
     .noiseRadius = 360.0f},
    // Glock 17, 9 mm, semi-auto. Quick to draw and steady on the move, but weaker
    // and slower rounds.
    {.name = "GLOCK 17",
     .ammo = AmmoType::Pistol9mm,
     .automatic = false,
     .fireInterval = 7,
     .magazine = 17,
     .reloadTicks = 90,
     .emptyReloadTicks = 108,
     .shellTicks = 0,
     .drawTicks = 18,
     .pumpTicks = 0,
     .spreadMin = 0.014f,
     .spreadPerShot = 0.020f,
     .spreadMax = 0.100f,
     .spreadRecovery = 0.006f,
     .spreadMoving = 0.022f,
     .pellets = 1,
     .pelletSpread = 0.0f,
     .bulletSpeed = 1150.0f,
     .bulletLifetime = 26,
     .damage = 22,
     .falloffStart = 140.0f,
     .falloffEnd = 260.0f,
     .falloffMin = 0.7f,
     .muzzleOffset = 8.0f,
     .knockback = 15.0f,
     .recoilKick = 1.1f,
     .noiseRadius = 280.0f},
    // Remington 870, 12 gauge 00 buckshot, pump action, 6+1 shells.
    {.name = "M870",
     .ammo = AmmoType::Shell12ga,
     .automatic = false,
     .fireInterval = 50,
     .magazine = 7,
     .reloadTicks = 40,
     .emptyReloadTicks = 54,
     .shellTicks = 30,
     .drawTicks = 32,
     .pumpTicks = 20,
     .spreadMin = 0.020f,
     .spreadPerShot = 0.030f,
     .spreadMax = 0.100f,
     .spreadRecovery = 0.004f,
     .spreadMoving = 0.030f,
     .pellets = 8,
     .pelletSpread = 0.075f,
     .bulletSpeed = 1100.0f,
     .bulletLifetime = 15,
     .damage = 14,
     .falloffStart = 80.0f,
     .falloffEnd = 200.0f,
     .falloffMin = 0.5f,
     .muzzleOffset = 12.0f,
     .knockback = 12.0f,
     .recoilKick = 3.2f,
     .noiseRadius = 420.0f},
    // Uzi, 9 mm open-bolt SMG, full auto at 600 RPM. Shares the Glock's ammo and
    // hits like it (a bit faster from the longer barrel), but holds the trigger
    // down: about half the M4's damage per second, with more spray. A close-range
    // gun: steep bloom on sustained fire and heavy damage falloff past 100 px.
    {.name = "UZI",
     .ammo = AmmoType::Pistol9mm,
     .automatic = true,
     .fireInterval = 6,
     .magazine = 32,
     .reloadTicks = 108,
     .emptyReloadTicks = 132,
     .shellTicks = 0,
     .drawTicks = 22,
     .pumpTicks = 0,
     .spreadMin = 0.022f,
     .spreadPerShot = 0.018f,
     .spreadMax = 0.150f,
     .spreadRecovery = 0.005f,
     .spreadMoving = 0.025f,
     .pellets = 1,
     .pelletSpread = 0.0f,
     .bulletSpeed = 1200.0f,
     .bulletLifetime = 24,
     .damage = 22,
     .falloffStart = 100.0f,
     .falloffEnd = 220.0f,
     .falloffMin = 0.4f,
     .muzzleOffset = 9.0f,
     .knockback = 12.0f,
     .recoilKick = 1.0f,
     .noiseRadius = 300.0f},
}};

static_assert([] {
    for (const WeaponDef& w : kWeapons) {
        if (w.pellets == 0 || w.pellets > kMaxPellets) return false;
        if (w.falloffEnd <= w.falloffStart || w.falloffMin <= 0.0f || w.falloffMin > 1.0f) return false;
    }
    return true;
}());

// Melee strike: a punch, pistol-whip or rifle-butt with whatever is in hand.
// Always available (no ammo), on its own button.
struct MeleeDef {
    float reach;             // px from the striker's centre
    float halfArc;           // radians either side of the aim that the strike sweeps
    std::int32_t damage;
    float knockback;         // px/s added to the target
    std::uint16_t cooldown;  // ticks between strikes
    std::uint16_t recovery;  // ticks before the gun can fire after a strike
    float noiseRadius;       // px: about as loud as running footsteps
};
inline constexpr MeleeDef kMelee{.reach = 15.0f,
                                 .halfArc = 0.6f,
                                 .damage = 35,
                                 .knockback = 140.0f,
                                 .cooldown = 30,
                                 .recovery = 14,
                                 .noiseRadius = 70.0f};

constexpr const WeaponDef& weaponDef(WeaponType t) noexcept { return kWeapons[static_cast<std::size_t>(t)]; }

// Damage of a round after falloff (fraction from WeaponDef::falloffAt): rounded,
// never below 1.
constexpr std::int32_t falloffDamage(std::int32_t damage, float fraction) noexcept {
    const auto d = static_cast<std::int32_t>(static_cast<float>(damage) * fraction + 0.5f);
    return d < 1 ? 1 : d;
}

// Current cone half-angle. Shared by the simulation and the client's crosshair so
// the crosshair always shows the true accuracy.
constexpr float currentSpread(const WeaponDef& w, float bloom, float speedFraction) noexcept {
    const float s = w.spreadMin + bloom + w.spreadMoving * (speedFraction > 1.0f ? 1.0f : speedFraction);
    return s < w.spreadMax ? s : w.spreadMax;
}

// Offset of pellet `i` from the shot direction, in units of pelletSpread.
// Pellet 0 uses the same stream as the shot itself, so the numbers differ.
constexpr float pelletRandom(std::uint64_t seed, std::uint32_t slot, std::uint32_t tick, std::uint32_t i) noexcept {
    return shotRandom(seed + 0xd1b54a32d192ed03ULL * (static_cast<std::uint64_t>(i) + 1u), slot, tick);
}

} // namespace td
