#pragma once

#include "core/math.hpp"

#include <cmath>

namespace td::detail {

// Moves `v` toward `target` by at most `maxDelta` (vector length).
inline Vec2 approach(Vec2 v, Vec2 target, float maxDelta) noexcept {
    const Vec2 d = target - v;
    const float dist = length(d);
    if (dist <= maxDelta || dist <= 1e-6f) return target;
    return v + d * (maxDelta / dist);
}

inline float angleOf(Vec2 v) noexcept { return std::atan2(v.y, v.x); }

template <typename T>
inline void decrement(T& timer) noexcept {
    if (timer > 0) --timer;
}

} // namespace td::detail
