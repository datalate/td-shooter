#pragma once

#include <array>
#include <cstdint>

namespace td {

// Weapon definitions. Units: pixels, ticks (60 Hz), radians. 1 px ~ 1.5 cm, but
// bullet speeds are scaled down from reality so tracers stay visible.
enum class WeaponType : std::uint8_t { AssaultRifle, Count };

struct WeaponDef {
    const char* name;
    std::uint16_t fireInterval;     // ticks between shots (5 = 720 RPM)
    std::int32_t magazine;          // rounds per magazine
    std::uint16_t reloadTicks;      // tactical reload: round stays chambered (magazine + 1)
    std::uint16_t emptyReloadTicks; // empty reload: also releases the bolt
    // Accuracy: the cone half-angle is spreadMin + bloom + spreadMoving * speed fraction,
    // capped at spreadMax. Each shot adds spreadPerShot bloom; bloom recovers at
    // spreadRecovery per tick once the trigger has been off for a moment.
    float spreadMin;
    float spreadPerShot;
    float spreadMax;
    float spreadRecovery;
    float spreadMoving;
    float bulletSpeed;              // px/s
    std::uint16_t bulletLifetime;   // ticks
    std::int32_t damage;
    float muzzleOffset;             // px from the shooter's centre
    float knockback;                // px/s added to the target
    float recoilKick;               // px of camera kick per shot (client-side feel)
    float noiseRadius;              // px: enemies within this hear the shot (less through walls)
};

inline constexpr std::array<WeaponDef, static_cast<std::size_t>(WeaponType::Count)> kWeapons{{
    // M4-style 5.56 carbine.
    {.name = "M4",
     .fireInterval = 5,
     .magazine = 30,
     .reloadTicks = 126,
     .emptyReloadTicks = 156,
     .spreadMin = 0.010f,
     .spreadPerShot = 0.011f,
     .spreadMax = 0.085f,
     .spreadRecovery = 0.004f,
     .spreadMoving = 0.035f,
     .bulletSpeed = 1500.0f,
     .bulletLifetime = 30,
     .damage = 34,
     .muzzleOffset = 11.0f,
     .knockback = 25.0f,
     .recoilKick = 1.6f,
     .noiseRadius = 360.0f},
}};

constexpr const WeaponDef& weaponDef(WeaponType t) noexcept { return kWeapons[static_cast<std::size_t>(t)]; }

// Current cone half-angle. Shared by the simulation and the client's crosshair so
// the crosshair always shows the true accuracy.
constexpr float currentSpread(const WeaponDef& w, float bloom, float speedFraction) noexcept {
    const float s = w.spreadMin + bloom + w.spreadMoving * (speedFraction > 1.0f ? 1.0f : speedFraction);
    return s < w.spreadMax ? s : w.spreadMax;
}

} // namespace td
