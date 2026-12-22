#include "core/collision.hpp"
#include "core/spatial_grid.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <vector>

using namespace td;

TEST_CASE("raycastTiles hits the first wall") {
    Tilemap m(10, 3, Tile::Floor);
    m.set(5, 1, Tile::Wall);

    const auto hit = raycastTiles(m, {8.0f, 24.0f}, {150.0f, 24.0f});
    REQUIRE(hit);
    CHECK(hit->point.x == doctest::Approx(80.0f));
    CHECK(hit->normal == Vec2{-1.0f, 0.0f});

    CHECK_FALSE(raycastTiles(m, {8.0f, 24.0f}, {70.0f, 24.0f}));
    CHECK(lineOfSight(m, {20.0f, 24.0f}, {20.0f, 30.0f}));
}

TEST_CASE("raycastTiles does not tunnel through diagonal corners") {
    Tilemap m(4, 4, Tile::Floor);
    m.set(2, 1, Tile::Wall);
    // Diagonal ray passing through tile (2,1).
    CHECK(raycastTiles(m, {24.0f, 8.0f}, {56.0f, 40.0f}));
}

TEST_CASE("segmentVsAabb") {
    const Aabb box{{10.0f, 0.0f}, {2.0f, 2.0f}};
    const auto t = segmentVsAabb({0.0f, 0.0f}, {20.0f, 0.0f}, box);
    REQUIRE(t);
    CHECK(*t == doctest::Approx(0.4f));
    CHECK_FALSE(segmentVsAabb({0.0f, 5.0f}, {20.0f, 5.0f}, box));
    CHECK_FALSE(segmentVsAabb({0.0f, 0.0f}, {5.0f, 0.0f}, box));
    CHECK(*segmentVsAabb({10.0f, 0.0f}, {11.0f, 0.0f}, box) == 0.0f); // starts inside
}

TEST_CASE("SpatialGrid finds items in queried area only") {
    SpatialGrid g;
    g.configure({256.0f, 256.0f}, 32.0f, 16);
    const std::array<Vec2, 4> pos{{{10, 10}, {40, 10}, {200, 200}, {250, 5}}};
    const std::array<std::uint32_t, 4> ids{7, 8, 9, 10};
    g.build(pos, ids);

    std::vector<std::uint32_t> found;
    g.query(Aabb{{20, 10}, {25, 8}}, [&](std::uint32_t id) { found.push_back(id); });
    std::ranges::sort(found);
    CHECK(found == std::vector<std::uint32_t>{7, 8});
}
