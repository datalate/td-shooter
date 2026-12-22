#pragma once

#include "core/input.hpp"
#include "core/math.hpp"

namespace td {

namespace gpu { class Renderer; }

struct SampledInput {
    PlayerInput input;   // what goes to the simulation
    Vec2 mouseVirtual;   // cursor in virtual-resolution pixels
    Vec2 mouseWorld;     // cursor in world space
};

// Polls current keyboard/mouse state (not events) so input is as fresh as possible.
class InputMapper {
public:
    SampledInput sample(const gpu::Renderer& renderer, Vec2 playerWorldPos) const;
};

} // namespace td
