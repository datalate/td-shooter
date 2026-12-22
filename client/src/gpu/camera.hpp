#pragma once

#include "core/math.hpp"

#include <cmath>

namespace td::gpu {

// 2D camera over the virtual (low-res) view. position is the world-space center.
struct Camera {
    Vec2 position;
    Vec2 viewSize{480.0f, 270.0f};

    Vec2 topLeft() const noexcept { return position - viewSize * 0.5f; }

    // The scene is rendered from an integer-aligned origin; the fractional rest is
    // applied when upscaling, giving smooth sub-pixel scrolling without shimmer.
    Vec2 snappedTopLeft() const noexcept {
        const Vec2 tl = topLeft();
        return {std::floor(tl.x), std::floor(tl.y)};
    }
    Vec2 subPixel() const noexcept { return topLeft() - snappedTopLeft(); }

    Vec2 virtualToWorld(Vec2 v) const noexcept { return topLeft() + v; }
    Vec2 worldToVirtual(Vec2 w) const noexcept { return w - topLeft(); }

    // Frame-rate independent exponential follow.
    void follow(Vec2 target, float sharpness, float dt) noexcept {
        const float t = 1.0f - std::exp(-sharpness * dt);
        position = lerp(position, target, t);
    }
};

} // namespace td::gpu
