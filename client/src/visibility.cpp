#include "visibility.hpp"

#include "core/collision.hpp"

#include <algorithm>
#include <cmath>

namespace td {

namespace {

constexpr float kPi = 3.14159265358979f;
constexpr float kTwoPi = 2.0f * kPi;
constexpr float kCornerEps = 0.0004f; // radians either side of a corner ray
constexpr float kArcStep = 0.025f;    // ~1.4 degrees between the evenly spaced rays
constexpr int kCornerMargin = 3;      // tiles beyond the view searched for corners

float wrapPositive(float a) noexcept {
    a = std::fmod(a, kTwoPi);
    return a < 0.0f ? a + kTwoPi : a;
}

float angleDiff(float a, float b) noexcept {
    const float d = wrapPositive(a - b);
    return d > kPi ? d - kTwoPi : d;
}

} // namespace

void Visibility::compute(const Tilemap& map, Vec2 origin, const VisionCone& cone, Vec2 viewMin, Vec2 viewMax) {
    tris_.clear();
    origin_ = origin;
    cone_ = cone;
    const int maxX = map.width() - 1;
    const int maxY = map.height() - 1;
    auto clampRect = [&](int x0, int y0, int x1, int y1) {
        return TileRect{std::max(0, x0), std::max(0, y0), std::min(maxX, x1), std::min(maxY, y1)};
    };
    const int vx0 = Tilemap::toTile(viewMin.x);
    const int vy0 = Tilemap::toTile(viewMin.y);
    const int vx1 = Tilemap::toTile(viewMax.x);
    const int vy1 = Tilemap::toTile(viewMax.y);
    const TileRect wide = clampRect(vx0 - kCornerMargin, vy0 - kCornerMargin, vx1 + kCornerMargin, vy1 + kCornerMargin);

    if (cone.fovHalf >= kPi) {
        fan(map, origin, cone.aimAngle - kPi, kTwoPi, cone.range, wide);
    } else {
        fan(map, origin, cone.aimAngle - cone.fovHalf, 2.0f * cone.fovHalf, cone.range, wide);
        if (cone.nearRadius > 0.0f) {
            const int r = static_cast<int>(std::ceil(cone.nearRadius / kTileSize)) + 1;
            const int ox = Tilemap::toTile(origin.x);
            const int oy = Tilemap::toTile(origin.y);
            fan(map, origin, cone.aimAngle - kPi, kTwoPi, cone.nearRadius, clampRect(ox - r, oy - r, ox + r, oy + r));
        }
    }
    litWalls(map, origin, cone, clampRect(vx0, vy0, vx1, vy1));
}

bool Visibility::canSee(const Tilemap& map, Vec2 p, float radius) const noexcept {
    const Vec2 samples[] = {p, p + Vec2{radius, 0.0f}, p - Vec2{radius, 0.0f}, p + Vec2{0.0f, radius},
                            p - Vec2{0.0f, radius}};
    for (const Vec2 s : samples) {
        const Vec2 d = s - origin_;
        const float dist2 = dot(d, d);
        if (dist2 > cone_.range * cone_.range) continue;
        const bool inCone = cone_.fovHalf >= kPi || dist2 <= cone_.nearRadius * cone_.nearRadius ||
                            std::abs(angleDiff(std::atan2(d.y, d.x), cone_.aimAngle)) <= cone_.fovHalf;
        if (inCone && lineOfSight(map, origin_, s)) return true;
    }
    return false;
}

void Visibility::fan(const Tilemap& map, Vec2 origin, float start, float sweep, float range, TileRect r) {
    angles_.clear();
    points_.clear();

    const int steps = std::max(2, static_cast<int>(std::ceil(sweep / kArcStep)));
    for (int i = 0; i <= steps; ++i) angles_.push_back(sweep * static_cast<float>(i) / static_cast<float>(steps));

    // Corners where solid and open tiles meet: the only places a shadow edge can start.
    const float reach = range + kTileSize * 1.5f;
    const float reach2 = reach * reach;
    for (int ty = r.y0; ty <= r.y1 + 1; ++ty) {
        for (int tx = r.x0; tx <= r.x1 + 1; ++tx) {
            const bool a = map.solid(tx - 1, ty - 1);
            const bool b = map.solid(tx, ty - 1);
            const bool c = map.solid(tx - 1, ty);
            const bool d = map.solid(tx, ty);
            if (a == b && b == c && c == d) continue;
            const Vec2 delta = Vec2{static_cast<float>(tx) * kTileSize, static_cast<float>(ty) * kTileSize} - origin;
            if (dot(delta, delta) > reach2) continue;
            const float rel = wrapPositive(std::atan2(delta.y, delta.x) - start);
            for (const float v : {rel - kCornerEps, rel, rel + kCornerEps}) {
                if (v >= 0.0f && v <= sweep) angles_.push_back(v);
            }
        }
    }

    std::sort(angles_.begin(), angles_.end());
    angles_.erase(std::unique(angles_.begin(), angles_.end(), [](float x, float y) { return y - x < 1e-6f; }),
                  angles_.end());

    for (const float rel : angles_) {
        const float a = start + rel;
        const Vec2 end = origin + Vec2{std::cos(a), std::sin(a)} * range;
        const auto hit = raycastTiles(map, origin, end);
        points_.push_back(hit ? hit->point : end);
    }
    for (std::size_t i = 1; i < points_.size(); ++i) {
        tris_.push_back(origin);
        tris_.push_back(points_[i - 1]);
        tris_.push_back(points_[i]);
    }
}

void Visibility::litWalls(const Tilemap& map, Vec2 origin, const VisionCone& cone, TileRect r) {
    const bool allRound = cone.fovHalf >= kPi;
    const float range2 = cone.range * cone.range;
    const float near2 = cone.nearRadius * cone.nearRadius;

    auto inView = [&](Vec2 q) {
        const Vec2 d = q - origin;
        const float dist2 = dot(d, d);
        if (dist2 > range2) return false;
        return allRound || dist2 <= near2 ||
               std::abs(angleDiff(std::atan2(d.y, d.x), cone.aimAngle)) <= cone.fovHalf;
    };
    // q lies just inside tile (tx, ty): seen if the first wall the ray meets is that tile.
    auto seen = [&](Vec2 q, int tx, int ty) {
        if (!inView(q)) return false;
        const auto hit = raycastTiles(map, origin, q);
        if (!hit) return false;
        const Vec2 inside = hit->point - hit->normal * 0.5f;
        return Tilemap::toTile(inside.x) == tx && Tilemap::toTile(inside.y) == ty;
    };

    struct Dir {
        int x, y;
    };
    constexpr Dir kFaces[4]{{-1, 0}, {1, 0}, {0, -1}, {0, 1}};
    constexpr Dir kDiagonals[4]{{-1, -1}, {1, -1}, {-1, 1}, {1, 1}};
    // Mid-face first (most likely seen); the near-end samples catch convex
    // corners viewed at a grazing angle.
    constexpr float kSamples[5]{0.5f, 0.15f, 0.85f, 0.04f, 0.96f};

    for (int ty = r.y0; ty <= r.y1; ++ty) {
        for (int tx = r.x0; tx <= r.x1; ++tx) {
            if (!map.solid(tx, ty)) continue;
            const float x0 = static_cast<float>(tx) * kTileSize;
            const float y0 = static_cast<float>(ty) * kTileSize;
            const float x1 = x0 + kTileSize;
            const float y1 = y0 + kTileSize;

            auto anyFaceSeen = [&] {
                for (const Dir& f : kFaces) {
                    if (map.solid(tx + f.x, ty + f.y)) continue;
                    // Back faces can't be seen.
                    if ((f.x < 0 && origin.x > x0) || (f.x > 0 && origin.x < x1) ||
                        (f.y < 0 && origin.y > y0) || (f.y > 0 && origin.y < y1))
                        continue;
                    for (const float s : kSamples) {
                        // Sample along the face, nudged just inside the tile.
                        const Vec2 q = f.x != 0
                            ? Vec2{f.x < 0 ? x0 + 0.5f : x1 - 0.5f, y0 + s * kTileSize}
                            : Vec2{x0 + s * kTileSize, f.y < 0 ? y0 + 0.5f : y1 - 0.5f};
                        if (seen(q, tx, ty)) return true;
                    }
                }
                return false;
            };
            // Inner corner pieces (walls on both sides, floor only diagonally) have
            // no open face: light them when the floor right at the corner is in view,
            // so a seen room corner doesn't leave a dark notch between lit walls.
            auto innerCornerSeen = [&] {
                for (const Dir& d : kDiagonals) {
                    if (map.solid(tx + d.x, ty + d.y) || !map.solid(tx + d.x, ty) || !map.solid(tx, ty + d.y))
                        continue;
                    const Vec2 corner{d.x < 0 ? x0 : x1, d.y < 0 ? y0 : y1};
                    const Vec2 q = corner + Vec2{static_cast<float>(d.x), static_cast<float>(d.y)} * 1.0f;
                    if (inView(q) && lineOfSight(map, origin, q)) return true;
                }
                return false;
            };
            if (!anyFaceSeen() && !innerCornerSeen()) continue;
            tris_.insert(tris_.end(), {{x0, y0}, {x1, y0}, {x1, y1}, {x0, y0}, {x1, y1}, {x0, y1}});
        }
    }
}

} // namespace td
