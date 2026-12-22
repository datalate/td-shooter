#include "core/tilemap.hpp"

#include <doctest/doctest.h>

using namespace td;

namespace {
Tilemap boxMap() {
    // 5x5 room: walls on the border, floor inside (pixels 16..64).
    Tilemap m(5, 5, Tile::Floor);
    for (int i = 0; i < 5; ++i) {
        m.set(i, 0, Tile::Wall);
        m.set(i, 4, Tile::Wall);
        m.set(0, i, Tile::Wall);
        m.set(4, i, Tile::Wall);
    }
    return m;
}
} // namespace

TEST_CASE("Out of bounds is solid") {
    const Tilemap m(2, 2);
    CHECK_FALSE(m.solid(0, 0));
    CHECK(m.solid(-1, 0));
    CHECK(m.solid(0, 2));
}

TEST_CASE("moveAndCollide stops at walls and allows sliding") {
    const Tilemap m = boxMap();
    const Aabb box{{40.0f, 40.0f}, {5.0f, 5.0f}};

    SUBCASE("free move") {
        CHECK(moveAndCollide(m, box, {3.0f, -2.0f}) == Vec2{43.0f, 38.0f});
    }
    SUBCASE("blocked right, flush against wall") {
        Aabb b = box;
        for (int i = 0; i < 20; ++i) b.center = moveAndCollide(m, b, {3.0f, 0.0f});
        CHECK(b.maxX() == doctest::Approx(64.0f));
        CHECK_FALSE(overlapsSolid(m, b));
    }
    SUBCASE("blocked up-left, never enters wall") {
        Aabb b = box;
        for (int i = 0; i < 20; ++i) b.center = moveAndCollide(m, b, {-3.0f, -3.0f});
        CHECK(b.minX() == doctest::Approx(16.0f));
        CHECK(b.minY() == doctest::Approx(16.0f));
        CHECK_FALSE(overlapsSolid(m, b));
    }
    SUBCASE("slides along a wall while blocked on one axis") {
        Aabb b{{40.0f, 21.0f}, {5.0f, 5.0f}}; // touching the top wall
        b.center = moveAndCollide(m, b, {2.0f, -3.0f});
        CHECK(b.center.x == doctest::Approx(42.0f));
        CHECK(b.minY() == doctest::Approx(16.0f));
    }
}

TEST_CASE("Test arena spawn point is open") {
    const Tilemap m = makeTestArena();
    CHECK_FALSE(overlapsSolid(m, Aabb{m.spawnPoint(), {5.0f, 5.0f}}));
}
