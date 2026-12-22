#pragma once

#include "core/math.hpp"
#include "core/tilemap.hpp"

#include <optional>

namespace td {

struct RayHit {
    Vec2 point;
    Vec2 normal; // surface normal of the tile face that was hit (zero if started inside)
    float t = 0.0f; // fraction along the segment [0, 1]
};

// First solid tile intersected by the segment from->to (grid DDA, no tunnelling).
std::optional<RayHit> raycastTiles(const Tilemap& map, Vec2 from, Vec2 to) noexcept;

inline bool lineOfSight(const Tilemap& map, Vec2 a, Vec2 b) noexcept {
    return !raycastTiles(map, a, b).has_value();
}

// Entry fraction t in [0, 1] of the segment into the box (0 if it starts inside).
std::optional<float> segmentVsAabb(Vec2 from, Vec2 to, const Aabb& box) noexcept;

} // namespace td
