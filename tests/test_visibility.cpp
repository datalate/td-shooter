// The fog-of-war geometry lives in the client but only depends on game_core.
#include "visibility.hpp"

#include <doctest/doctest.h>

#include <cmath>

using namespace td;

namespace {

constexpr float kPi = 3.14159265f;

// 20x20 room with a 2x2 pillar at tiles (12..13, 9..10); viewer at (5.5, 10) tiles.
Tilemap room() {
    Tilemap m(20, 20, Tile::Floor);
    for (int i = 0; i < 20; ++i) {
        m.set(i, 0, Tile::Wall);
        m.set(i, 19, Tile::Wall);
        m.set(0, i, Tile::Wall);
        m.set(19, i, Tile::Wall);
    }
    for (int y = 9; y <= 10; ++y)
        for (int x = 12; x <= 13; ++x) m.set(x, y, Tile::Wall);
    return m;
}

float cross(Vec2 a, Vec2 b) { return a.x * b.y - a.y * b.x; }

bool covered(const Visibility& v, Vec2 p) {
    const auto t = v.triangles();
    for (std::size_t i = 0; i + 2 < t.size(); i += 3) {
        const float d1 = cross(t[i + 1] - t[i], p - t[i]);
        const float d2 = cross(t[i + 2] - t[i + 1], p - t[i + 1]);
        const float d3 = cross(t[i] - t[i + 2], p - t[i + 2]);
        const bool neg = d1 < 0 || d2 < 0 || d3 < 0;
        const bool pos = d1 > 0 || d2 > 0 || d3 > 0;
        if (!(neg && pos)) return true;
    }
    return false;
}

Vec2 tileCenter(float tx, float ty) { return {(tx + 0.5f) * kTileSize, (ty + 0.5f) * kTileSize}; }

const Vec2 kViewer{5.5f * kTileSize, 10.0f * kTileSize};
const Vec2 kViewMin{0.0f, 0.0f};
const Vec2 kViewMax{20.0f * kTileSize, 20.0f * kTileSize};

} // namespace

TEST_CASE("All-round vision is blocked only by walls") {
    const Tilemap m = room();
    Visibility v;
    v.compute(m, kViewer, VisionCone{0.0f, kPi, 400.0f, 0.0f}, kViewMin, kViewMax);
    REQUIRE(!v.triangles().empty());
    CHECK(v.triangles().size() % 3 == 0);

    CHECK(covered(v, tileCenter(2, 3)));          // open floor behind the viewer
    CHECK(covered(v, tileCenter(10, 10)));        // in front of the pillar
    CHECK(covered(v, tileCenter(16, 3)));         // past the pillar, but not behind it
    CHECK_FALSE(covered(v, tileCenter(16, 9.5f))); // in the pillar's shadow
    CHECK_FALSE(covered(v, tileCenter(18, 10)));  // ...all the way to the far wall
    // The shadow's upper edge is the ray through the pillar's top-left corner
    // (192, 144); at x = 240 it passes y ~= 136.6.
    CHECK_FALSE(covered(v, {240.0f, 138.5f}));
    CHECK(covered(v, {240.0f, 134.5f}));
}

TEST_CASE("Seen walls light up, hidden ones stay dark") {
    const Tilemap m = room();
    Visibility v;
    v.compute(m, kViewer, VisionCone{0.0f, kPi, 400.0f, 0.0f}, kViewMin, kViewMax);
    CHECK(covered(v, tileCenter(12, 9)));  // pillar face toward the viewer...
    CHECK(covered(v, {12.0f * kTileSize + 15.0f, 9.0f * kTileSize + 1.0f})); // ...lit as a whole tile
    CHECK_FALSE(covered(v, tileCenter(13, 9)));  // the pillar's back column
    CHECK(covered(v, tileCenter(0, 10)));  // wall behind the viewer
    CHECK_FALSE(covered(v, tileCenter(19, 10))); // far wall section behind the pillar
    CHECK(covered(v, tileCenter(0, 0)));   // room corner pieces (no open face) light up too
    CHECK(covered(v, tileCenter(0, 19)));
}

TEST_CASE("A room corner behind the viewer stays dark in cone mode") {
    const Tilemap m = room();
    Visibility v;
    v.compute(m, kViewer, VisionCone{0.0f, 0.96f, 400.0f, 26.0f}, kViewMin, kViewMax);
    CHECK_FALSE(covered(v, tileCenter(0, 0)));
    // Looking at the top-left corner lights it.
    const Vec2 toCorner = Vec2{16.0f, 16.0f} - kViewer;
    v.compute(m, kViewer, VisionCone{std::atan2(toCorner.y, toCorner.x), 0.96f, 400.0f, 26.0f}, kViewMin, kViewMax);
    CHECK(covered(v, tileCenter(0, 0)));
}

TEST_CASE("Vision cone hides what's behind, except right next to you") {
    const Tilemap m = room();
    Visibility v;
    v.compute(m, kViewer, VisionCone{0.0f, 0.96f, 400.0f, 26.0f}, kViewMin, kViewMax);
    CHECK(covered(v, tileCenter(9, 10)));         // ahead
    CHECK(covered(v, tileCenter(10, 7)));         // ahead and to the side, inside the cone
    CHECK_FALSE(covered(v, tileCenter(2, 10)));   // behind
    CHECK_FALSE(covered(v, tileCenter(5.5f, 4))); // 90 degrees to the side
    CHECK(covered(v, kViewer + Vec2{-18.0f, 0.0f})); // right behind, inside the near circle
    CHECK_FALSE(covered(v, kViewer + Vec2{-34.0f, 0.0f}));
}

TEST_CASE("canSee gates overlays on line of sight to the body") {
    const Tilemap m = room();
    Visibility v;
    v.compute(m, kViewer, VisionCone{0.0f, kPi, 400.0f, 0.0f}, kViewMin, kViewMax);
    CHECK(v.canSee(m, tileCenter(10, 10), 4.0f));       // open floor in front of the pillar
    CHECK_FALSE(v.canSee(m, tileCenter(14, 9.5f), 4.0f)); // hugging the pillar's far side
    // A body straddling the shadow edge is seen through its visible rim.
    CHECK(v.canSee(m, {240.0f, 138.5f}, 4.0f));

    // Cone mode: behind the viewer is hidden unless inside the near circle.
    v.compute(m, kViewer, VisionCone{0.0f, 0.96f, 400.0f, 26.0f}, kViewMin, kViewMax);
    CHECK(v.canSee(m, tileCenter(10, 10), 4.0f));
    CHECK_FALSE(v.canSee(m, kViewer - Vec2{60.0f, 0.0f}, 4.0f));
    CHECK(v.canSee(m, kViewer - Vec2{20.0f, 0.0f}, 4.0f));
}
