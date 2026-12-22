#include "core/world.hpp"

#include <doctest/doctest.h>

#include <array>

using namespace td;

namespace {
Tilemap openMap() {
    Tilemap m(64, 64, Tile::Floor);
    m.setSpawnPoint({512.0f, 512.0f});
    return m;
}

PlayerInput moveInput(Tick t, float x, float y) {
    PlayerInput in{};
    in.tick = t;
    in.moveX = x;
    in.moveY = y;
    return in;
}
} // namespace

TEST_CASE("World advances one tick per step") {
    World w{1};
    CHECK(w.tick() == 0);
    w.step({});
    w.step({});
    CHECK(w.tick() == 2);
}

TEST_CASE("Player accelerates to max speed and stops with friction") {
    World w{1};
    w.setMap(openMap());
    const EntityId id = w.addPlayer();
    REQUIRE(id.valid());
    const Vec2 start = w.players()[id.index].pos;

    for (Tick t = 0; t < 30; ++t) {
        const std::array in{moveInput(t, 1.0f, 0.0f)};
        w.step(in);
    }
    const Player& p = w.players()[id.index];
    CHECK(p.vel.x == doctest::Approx(w.playerTuning().maxSpeed));
    CHECK(p.pos.x > start.x);
    CHECK(p.pos.y == doctest::Approx(start.y));

    for (Tick t = 0; t < 30; ++t) w.step({});
    CHECK(w.players()[id.index].vel == Vec2{});
}

TEST_CASE("Diagonal movement is not faster") {
    World w{1};
    w.setMap(openMap());
    const EntityId id = w.addPlayer();
    for (Tick t = 0; t < 30; ++t) {
        const std::array in{moveInput(t, 1.0f, 1.0f)};
        w.step(in);
    }
    CHECK(length(w.players()[id.index].vel) == doctest::Approx(w.playerTuning().maxSpeed));
}

TEST_CASE("Player cannot pass walls in the test arena") {
    World w{1};
    w.setMap(makeTestArena());
    const EntityId id = w.addPlayer();
    for (Tick t = 0; t < 600; ++t) {
        const std::array in{moveInput(t, -1.0f, -1.0f)};
        w.step(in);
        CHECK_FALSE(overlapsSolid(w.map(), w.players()[id.index].bounds(w.playerTuning())));
    }
    const Player& p = w.players()[id.index];
    CHECK(p.bounds(w.playerTuning()).minX() >= kTileSize);
    CHECK(p.bounds(w.playerTuning()).minY() >= kTileSize);
}

TEST_CASE("Same seed and inputs give identical state") {
    World a{7}, b{7};
    a.setMap(makeTestArena());
    b.setMap(makeTestArena());
    a.addPlayer();
    b.addPlayer();
    for (Tick t = 0; t < 600; ++t) {
        PlayerInput in = moveInput(t, (t % 90 < 45) ? 1.0f : -0.5f, (t % 50 < 20) ? -1.0f : 0.3f);
        in.aimAngle = static_cast<float>(t) * 0.01f;
        const std::array inputs{in};
        a.step(inputs);
        b.step(inputs);
    }
    CHECK(a.stateHash() == b.stateHash());
    World c{8};
    CHECK(a.stateHash() != c.stateHash());
}
