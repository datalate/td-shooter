#pragma once

#include "core/entity.hpp"
#include "core/input.hpp"
#include "core/math.hpp"
#include "core/rng.hpp"
#include "core/sim.hpp"
#include "core/tilemap.hpp"

#include <cstdint>
#include <span>
#include <vector>

namespace td {

// Movement tuning (pixels, seconds).
struct PlayerTuning {
    float maxSpeed = 110.0f;
    float acceleration = 1400.0f;
    float friction = 1600.0f;
    Vec2 halfExtents{5.0f, 5.0f};
};

struct Player {
    EntityId id;
    Vec2 pos;
    Vec2 prevPos; // position at the start of the last tick, for render interpolation
    Vec2 vel;
    float aim = 0.0f;
    bool active = false;

    Aabb bounds(const PlayerTuning& t) const noexcept { return {pos, t.halfExtents}; }
};

// Authoritative game state. Advanced only through step(); never reads wall-clock
// time, never touches rendering/audio/platform APIs.
//
// Note: identical seed + inputs reproduce identical state on the same build and
// platform. Across platforms float math may differ slightly; that is fine for the
// planned server-authoritative model (no lockstep).
class World {
public:
    static constexpr std::size_t kMaxPlayers = 8;

    explicit World(std::uint64_t seed = 1);

    void setMap(Tilemap map);
    const Tilemap& map() const noexcept { return map_; }

    // Activates the next free player slot at the map's spawn point. Returns an
    // invalid id if full. inputs[i] passed to step() drive player slot i.
    EntityId addPlayer();

    void step(std::span<const PlayerInput> inputs);

    Tick tick() const noexcept { return tick_; }
    std::span<const Player> players() const noexcept { return players_; }
    const PlayerTuning& playerTuning() const noexcept { return playerTuning_; }

    // Order-dependent hash of the full simulation state; used for determinism
    // tests now and desync detection later.
    std::uint64_t stateHash() const noexcept;

private:
    void stepPlayer(Player& p, const PlayerInput& in);

    Tick tick_ = 0;
    Rng rng_;
    Tilemap map_;
    PlayerTuning playerTuning_;
    std::vector<Player> players_; // fixed size kMaxPlayers, slot == index
};

} // namespace td
