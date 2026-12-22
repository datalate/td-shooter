#pragma once

#include <cmath>

namespace td {

struct Vec2 {
    float x = 0.0f;
    float y = 0.0f;

    constexpr Vec2 operator+(Vec2 o) const noexcept { return {x + o.x, y + o.y}; }
    constexpr Vec2 operator-(Vec2 o) const noexcept { return {x - o.x, y - o.y}; }
    constexpr Vec2 operator*(float s) const noexcept { return {x * s, y * s}; }
    constexpr Vec2 operator/(float s) const noexcept { return {x / s, y / s}; }
    constexpr Vec2 operator-() const noexcept { return {-x, -y}; }
    constexpr Vec2& operator+=(Vec2 o) noexcept { x += o.x; y += o.y; return *this; }
    constexpr Vec2& operator-=(Vec2 o) noexcept { x -= o.x; y -= o.y; return *this; }
    constexpr Vec2& operator*=(float s) noexcept { x *= s; y *= s; return *this; }
    constexpr bool operator==(const Vec2&) const noexcept = default;
};

constexpr Vec2 operator*(float s, Vec2 v) noexcept { return v * s; }

constexpr float dot(Vec2 a, Vec2 b) noexcept { return a.x * b.x + a.y * b.y; }
constexpr float lengthSq(Vec2 v) noexcept { return dot(v, v); }
inline float length(Vec2 v) noexcept { return std::sqrt(lengthSq(v)); }

inline Vec2 normalizeOrZero(Vec2 v) noexcept {
    const float lsq = lengthSq(v);
    if (lsq <= 1e-12f) return {};
    return v / std::sqrt(lsq);
}

constexpr Vec2 lerp(Vec2 a, Vec2 b, float t) noexcept { return a + (b - a) * t; }
constexpr float lerp(float a, float b, float t) noexcept { return a + (b - a) * t; }

inline Vec2 fromAngle(float radians) noexcept { return {std::cos(radians), std::sin(radians)}; }

// Axis-aligned bounding box stored as center + half extents.
struct Aabb {
    Vec2 center;
    Vec2 half;

    constexpr float minX() const noexcept { return center.x - half.x; }
    constexpr float maxX() const noexcept { return center.x + half.x; }
    constexpr float minY() const noexcept { return center.y - half.y; }
    constexpr float maxY() const noexcept { return center.y + half.y; }
};

constexpr bool overlaps(const Aabb& a, const Aabb& b) noexcept {
    return a.minX() < b.maxX() && a.maxX() > b.minX() &&
           a.minY() < b.maxY() && a.maxY() > b.minY();
}

} // namespace td
