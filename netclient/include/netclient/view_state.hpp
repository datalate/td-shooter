#pragma once

// What the client renders, rebuilt every frame from prediction (the local
// player, own bullets) and snapshot interpolation (everything else). Uses the
// core entity structs so the renderer code stays the same as for a local World;
// prevPos == pos for interpolated entities (interpolation already happened),
// while the local player keeps prevPos/pos of the last predicted tick and is
// blended with NetClient::predictionAlpha().

#include "core/world.hpp"
#include "net/protocol.hpp"

#include <array>
#include <cstdint>
#include <vector>

namespace td::netclient {

struct ViewState {
    // Indexed by slot; check .active.
    std::array<Player, World::kMaxPlayers> players{};
    std::array<net::Name, World::kMaxPlayers> names{};
    std::vector<Enemy> enemies;          // alive only
    std::vector<Projectile> projectiles; // server's (minus our own) + our predicted ones

    bool hasLocal = false;
    std::uint8_t localSlot = 0;

    MatchRules rules;
    MatchPhase phase = MatchPhase::Playing;
    std::uint32_t phaseTicks = 0;
    std::uint32_t wave = 0;
    std::uint32_t enemiesRemaining = 0;
    std::uint32_t stage = 0; // Mission: current stage index
    std::uint64_t pickupMask = 0; // bit i: map pickup i is there (render time; own pickups at once)
    bool paused = false;
    bool gameOver = false;

    const Player* local() const noexcept { return hasLocal ? &players[localSlot] : nullptr; }
    std::uint32_t roundTicksLeft() const noexcept {
        if (rules.mode != GameMode::Deathmatch || rules.timeLimitTicks == 0 || phase != MatchPhase::Playing) return 0;
        return rules.timeLimitTicks > phaseTicks ? rules.timeLimitTicks - phaseTicks : 0;
    }
};

} // namespace td::netclient
