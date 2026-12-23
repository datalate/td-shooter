#pragma once

#include "core/math.hpp"
#include "core/tilemap.hpp"

#include <span>
#include <vector>

namespace td {

struct VisionCone {
    float aimAngle = 0.0f;
    float fovHalf = 3.14159265f; // radians; >= pi means all-round vision
    float range = 400.0f;        // how far the viewer can see (px)
    float nearRadius = 0.0f;     // all-round awareness circle around the viewer (px)
};

// The viewer's visible area as world-space triangles, for the fog-of-war mask.
// Rays are cast at every wall corner near the view (plus a hair either side), so
// shadow edges line up exactly with tile edges; extra evenly spaced rays round
// off the range limit and cone sides. Wall tiles whose exposed faces are in
// view are added whole, so seen walls light up instead of staying in shadow.
// Reuses its buffers: no allocations once warmed up.
class Visibility {
public:
    // viewMin/viewMax: the world rect on screen. Corners are gathered slightly
    // beyond it so off-screen walls still cast correct shadows into view.
    void compute(const Tilemap& map, Vec2 origin, const VisionCone& cone, Vec2 viewMin, Vec2 viewMax);

    std::span<const Vec2> triangles() const noexcept { return tris_; }

    // Whether the viewer of the last compute() can see any part of a body of
    // `radius` at `p`: its centre or one of four rim points must be inside the
    // cone (or the near circle) with clear line of sight. Used for overlays that
    // float above an entity (name tags, "?"/"!"), which the per-pixel fog mask
    // alone would leak when the entity stands just behind a wall.
    bool canSee(const Tilemap& map, Vec2 p, float radius) const noexcept;

private:
    struct TileRect {
        int x0, y0, x1, y1;
    };

    void fan(const Tilemap& map, Vec2 origin, float start, float sweep, float range, TileRect corners);
    void litWalls(const Tilemap& map, Vec2 origin, const VisionCone& cone, TileRect tiles);

    Vec2 origin_{};
    VisionCone cone_{};
    std::vector<float> angles_;
    std::vector<Vec2> points_;
    std::vector<Vec2> tris_;
};

} // namespace td
