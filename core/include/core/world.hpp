#pragma once

#include "core/input.hpp"
#include "core/rng.hpp"
#include "core/sim.hpp"

#include <cstdint>
#include <span>

namespace td {

// Authoritative game state. Advanced only through step(); never reads wall-clock
// time, never touches rendering/audio/platform APIs.
class World {
public:
    explicit World(std::uint64_t seed = 1) noexcept;

    void step(std::span<const PlayerInput> inputs);

    Tick tick() const noexcept { return tick_; }

    // Order-dependent hash of the full simulation state; used for determinism
    // tests now and desync detection later.
    std::uint64_t stateHash() const noexcept;

private:
    Tick tick_ = 0;
    Rng rng_;
};

} // namespace td
