#include "core/collision.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace td {

std::optional<RayHit> raycastTiles(const Tilemap& map, Vec2 from, Vec2 to) noexcept {
    int tx = Tilemap::toTile(from.x);
    int ty = Tilemap::toTile(from.y);
    if (map.solid(tx, ty)) return RayHit{from, {}, 0.0f};

    const Vec2 d = to - from;
    constexpr float kInf = std::numeric_limits<float>::infinity();
    const int stepX = d.x > 0.0f ? 1 : -1;
    const int stepY = d.y > 0.0f ? 1 : -1;

    const float tDeltaX = d.x != 0.0f ? kTileSize / std::abs(d.x) : kInf;
    const float tDeltaY = d.y != 0.0f ? kTileSize / std::abs(d.y) : kInf;
    float tMaxX = d.x != 0.0f
        ? (static_cast<float>(tx + (stepX > 0 ? 1 : 0)) * kTileSize - from.x) / d.x
        : kInf;
    float tMaxY = d.y != 0.0f
        ? (static_cast<float>(ty + (stepY > 0 ? 1 : 0)) * kTileSize - from.y) / d.y
        : kInf;

    while (true) {
        Vec2 normal;
        float t = 0.0f;
        if (tMaxX < tMaxY) {
            t = tMaxX;
            tx += stepX;
            tMaxX += tDeltaX;
            normal = {static_cast<float>(-stepX), 0.0f};
        } else {
            t = tMaxY;
            ty += stepY;
            tMaxY += tDeltaY;
            normal = {0.0f, static_cast<float>(-stepY)};
        }
        if (t > 1.0f) return std::nullopt;
        if (map.solid(tx, ty)) return RayHit{from + d * t, normal, t};
    }
}

std::optional<float> segmentVsAabb(Vec2 from, Vec2 to, const Aabb& box) noexcept {
    const Vec2 d = to - from;
    float tMin = 0.0f;
    float tMax = 1.0f;

    const float origin[2] = {from.x, from.y};
    const float dir[2] = {d.x, d.y};
    const float lo[2] = {box.minX(), box.minY()};
    const float hi[2] = {box.maxX(), box.maxY()};

    for (int axis = 0; axis < 2; ++axis) {
        if (std::abs(dir[axis]) < 1e-8f) {
            if (origin[axis] < lo[axis] || origin[axis] > hi[axis]) return std::nullopt;
            continue;
        }
        const float inv = 1.0f / dir[axis];
        float t1 = (lo[axis] - origin[axis]) * inv;
        float t2 = (hi[axis] - origin[axis]) * inv;
        if (t1 > t2) std::swap(t1, t2);
        tMin = std::max(tMin, t1);
        tMax = std::min(tMax, t2);
        if (tMin > tMax) return std::nullopt;
    }
    return tMin;
}

} // namespace td
