#pragma once

#include "core/events.hpp"
#include "core/input.hpp"
#include "core/player.hpp"
#include "core/sim.hpp"
#include "core/tilemap.hpp"

#include <array>
#include <cstdint>

namespace td {

// What one tick of a player's own simulation produced. The World turns a fired
// shot into a projectile + noise; the client's prediction turns it into an
// instant local tracer, muzzle flash and sound.
struct PlayerSimOutput {
    struct Shot {
        Vec2 origin; // shooter centre (the muzzle ray starts here)
        Vec2 muzzle;
        float angle; // shot direction (with spread); pellets scatter around it
        WeaponType weapon;
        std::uint8_t pellets;
        std::array<float, kMaxPellets> pelletAngles;
    };
    bool fired = false;
    Shot shot{};
    bool melee = false;     // struck this tick (the World resolves the hit)
    float meleeAngle = 0.0f;
    std::array<Event, 4> events{};
    std::uint8_t eventCount = 0;

    void push(const Event& e) noexcept {
        if (eventCount < events.size()) events[eventCount++] = e;
    }
};

// Advances one living player by one tick: movement + collision, aim, weapon
// (cooldowns, bloom, reload, firing). Pure function of its arguments, shared by
// the authoritative World and client-side prediction, so both compute the exact
// same result. Shot spread comes from shotRandom(seed, slot, tick).
void simulatePlayer(Player& p, const PlayerInput& in, Tick tick, std::uint64_t seed, const Tilemap& map,
                    const PlayerTuning& tuning, PlayerSimOutput& out) noexcept;

} // namespace td
