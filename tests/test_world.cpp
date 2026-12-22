#include "core/world.hpp"

#include <doctest/doctest.h>

#include <array>

using namespace td;

TEST_CASE("World advances one tick per step") {
    World w{1};
    CHECK(w.tick() == 0);
    w.step({});
    w.step({});
    CHECK(w.tick() == 2);
}

TEST_CASE("Same seed and inputs give identical state") {
    World a{7}, b{7};
    for (Tick t = 0; t < 600; ++t) {
        PlayerInput in{};
        in.tick = t;
        in.moveX = (t % 3 == 0) ? 1.0f : -0.5f;
        const std::array inputs{in};
        a.step(inputs);
        b.step(inputs);
    }
    CHECK(a.stateHash() == b.stateHash());
    CHECK(a.stateHash() != World{8}.stateHash());
}
