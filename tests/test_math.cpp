#include "core/math.hpp"
#include "core/rng.hpp"

#include <doctest/doctest.h>

using namespace td;

TEST_CASE("Vec2 basics") {
    constexpr Vec2 a{3.0f, 4.0f};
    static_assert(lengthSq(a) == 25.0f);
    CHECK(length(a) == doctest::Approx(5.0f));
    CHECK(length(normalizeOrZero(a)) == doctest::Approx(1.0f));
    CHECK(normalizeOrZero(Vec2{}) == Vec2{});
}

TEST_CASE("Aabb overlap") {
    constexpr Aabb a{{0, 0}, {1, 1}};
    static_assert(overlaps(a, Aabb{{1.5f, 0}, {1, 1}}));
    static_assert(!overlaps(a, Aabb{{2.0f, 0}, {1, 1}})); // touching is not overlapping
}

TEST_CASE("Rng is deterministic and in range") {
    Rng a{42}, b{42}, c{43};
    bool differs = false;
    for (int i = 0; i < 1000; ++i) {
        const auto va = a.next();
        CHECK(va == b.next());
        differs |= (va != c.next());
        const float f = a.nextFloat();
        b.nextFloat();
        CHECK(f >= 0.0f);
        CHECK(f < 1.0f);
    }
    CHECK(differs);
}
