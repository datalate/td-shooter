// Frame pacing: locking onto the display's vblank grid and scheduling frames
// against it (client/src/gpu/vblank_clock.hpp). See docs/mac-frame-pacing.md.
#include "gpu/vblank_clock.hpp"

#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>

using td::gpu::paceLead;
using td::gpu::PacePlan;
using td::gpu::planFrame;
using td::gpu::Rephaser;
using td::gpu::VblankClock;

namespace {

constexpr std::uint64_t k60Hz = 16'666'667;

// Feeds n refreshes starting at t0, each sample offset by jitter(i) ns.
template <typename Jitter>
VblankClock lock(std::uint64_t t0, std::uint64_t period, int n, Jitter jitter) {
    VblankClock clock;
    for (int i = 0; i < n; ++i) {
        const auto base = static_cast<std::int64_t>(t0 + static_cast<std::uint64_t>(i) * period);
        clock.sample(static_cast<std::uint64_t>(base + jitter(i)), period);
    }
    return clock;
}

constexpr std::int64_t noJitter(int) { return 0; }

} // namespace

TEST_CASE("vblank clock locks onto a clean grid") {
    const VblankClock clock = lock(1'000'000'000, k60Hz, 20, noJitter);
    REQUIRE(clock.valid());
    CHECK(clock.periodNs() == doctest::Approx(static_cast<double>(k60Hz)).epsilon(0.001));
    // The 21st vblank, give or take rounding.
    const std::uint64_t want = 1'000'000'000 + 20 * k60Hz;
    CHECK(static_cast<double>(clock.nextAfter(want - k60Hz / 2)) ==
          doctest::Approx(static_cast<double>(want)).epsilon(0.0001));
}

TEST_CASE("an invalid clock plans nothing") {
    VblankClock clock;
    CHECK_FALSE(clock.valid());
    const PacePlan plan = planFrame(clock, 1'000'000, 0, k60Hz, 4'000'000);
    CHECK(plan.wakeNs == 0);
    CHECK(plan.targetNs == 0);
}

TEST_CASE("out-of-range periods are ignored") {
    VblankClock clock;
    clock.sample(1'000'000'000, 500'000);     // 2000 Hz
    clock.sample(1'000'000'000, 100'000'000); // 10 Hz
    CHECK_FALSE(clock.valid());
}

TEST_CASE("the grid survives sample jitter") {
    // Samples scattered a few ms either way, as a display link delivered on a
    // busy run loop does: the locked grid must still be the real one.
    const auto jitter = [](int i) -> std::int64_t {
        constexpr std::int64_t kPattern[] = {0, 3'000'000, -2'000'000, 1'500'000, -3'500'000};
        return kPattern[static_cast<std::size_t>(i) % 5];
    };
    const VblankClock clock = lock(1'000'000'000, k60Hz, 200, jitter);
    REQUIRE(clock.valid());
    CHECK(clock.periodNs() == doctest::Approx(static_cast<double>(k60Hz)).epsilon(0.002));
    const std::uint64_t t = 1'000'000'000 + 200 * k60Hz;
    // Within a small fraction of a refresh of the true vblank, not a few ms off.
    const auto off = static_cast<std::int64_t>(clock.nextAfter(t - k60Hz / 2)) - static_cast<std::int64_t>(t);
    CHECK(off > -1'000'000);
    CHECK(off < 1'000'000);
}

TEST_CASE("a one-off outlier doesn't move the grid") {
    VblankClock clock = lock(1'000'000'000, k60Hz, 60, noJitter);
    const std::uint64_t t = 1'000'000'000 + 60 * k60Hz;
    const std::uint64_t before = clock.nextAfter(t - 1);
    clock.sample(t + k60Hz / 2 + 1'000'000, k60Hz); // half a refresh late: rejected
    CHECK(clock.nextAfter(t - 1) == before);
}

TEST_CASE("a new display re-anchors the clock") {
    VblankClock clock = lock(1'000'000'000, k60Hz, 60, noJitter);
    constexpr std::uint64_t k120Hz = 8'333'333;
    // Window dragged to a 120 Hz display: the period jumps, so the grid restarts.
    clock.sample(5'000'000'000, k120Hz);
    CHECK(clock.periodNs() == doctest::Approx(static_cast<double>(k120Hz)).epsilon(0.001));
    CHECK(clock.nextAfter(5'000'000'000) == 5'000'000'000);
}

TEST_CASE("a moved grid is picked up after enough misses") {
    VblankClock clock = lock(1'000'000'000, k60Hz, 60, noJitter);
    // Same refresh rate, but the phase jumped (a display woke up again). Every
    // sample is an outlier until the clock gives up and re-anchors on one.
    const std::uint64_t base = 2'000'000'000 + k60Hz / 2;
    for (int i = 0; i < 60; ++i) clock.sample(base + static_cast<std::uint64_t>(i) * k60Hz, k60Hz);
    const std::uint64_t t = base + 60 * k60Hz;
    CHECK(static_cast<double>(clock.nextAfter(t - k60Hz / 2)) ==
          doctest::Approx(static_cast<double>(t)).epsilon(0.001));
}

TEST_CASE("frames are planned one per refresh") {
    const VblankClock clock = lock(1'000'000'000, k60Hz, 60, noJitter);
    constexpr std::uint64_t kLead = 4'000'000;
    const std::uint64_t now = 1'000'000'000 + 60 * k60Hz;

    PacePlan plan = planFrame(clock, now, 0, k60Hz, kLead);
    CHECK(plan.targetNs >= now + kLead);
    CHECK(plan.wakeNs == plan.targetNs - kLead);

    // Each following frame takes the next vblank, and only that one.
    std::uint64_t prev = plan.targetNs;
    for (int i = 0; i < 10; ++i) {
        const std::uint64_t woke = prev - kLead;           // on time
        plan = planFrame(clock, woke + 1'000'000, prev, k60Hz, kLead);
        CHECK(static_cast<double>(plan.targetNs - prev) ==
              doctest::Approx(static_cast<double>(k60Hz)).epsilon(0.001));
        prev = plan.targetNs;
    }
}

TEST_CASE("a lower cap skips refreshes evenly") {
    const VblankClock clock = lock(1'000'000'000, k60Hz, 60, noJitter);
    constexpr std::uint64_t kLead = 4'000'000;
    const std::uint64_t interval = 2 * k60Hz; // 30 fps on a 60 Hz display
    std::uint64_t prev = planFrame(clock, 1'000'000'000 + 60 * k60Hz, 0, interval, kLead).targetNs;
    for (int i = 0; i < 10; ++i) {
        const PacePlan plan = planFrame(clock, prev - kLead + 1'000'000, prev, interval, kLead);
        CHECK(static_cast<double>(plan.targetNs - prev) ==
              doctest::Approx(static_cast<double>(interval)).epsilon(0.001));
        prev = plan.targetNs;
    }
}

TEST_CASE("a hitch costs refreshes, not the schedule") {
    const VblankClock clock = lock(1'000'000'000, k60Hz, 60, noJitter);
    constexpr std::uint64_t kLead = 4'000'000;
    const std::uint64_t prev = clock.nextAfter(1'000'000'000 + 60 * k60Hz);

    // The frame ran 40 ms long: its target is gone, so take the first one we can
    // still render for - never a vblank in the past.
    const std::uint64_t now = prev + 40'000'000;
    const PacePlan plan = planFrame(clock, now, prev, k60Hz, kLead);
    CHECK(plan.targetNs >= now + kLead);
    CHECK(plan.targetNs < now + kLead + k60Hz);
    CHECK(plan.wakeNs >= now);
}

TEST_CASE("frames that land on time never give up a refresh") {
    Rephaser rephaser;
    for (int i = 0; i < 200; ++i) {
        CHECK_FALSE(rephaser.takeSkip());
        rephaser.present(false);
    }
}

TEST_CASE("a run of misses gives up one refresh") {
    Rephaser rephaser;
    // Presents stuck behind the vblank: a few are tolerated, then one frame is
    // given up to let the display's queue drain.
    int skips = 0;
    for (int i = 0; i < 10; ++i) {
        if (rephaser.takeSkip()) ++skips;
        rephaser.present(true);
    }
    CHECK(skips == 1);

    // Still missing afterwards: it tries again now and then, but the hold keeps it
    // to roughly one frame in 30 rather than one in every few.
    skips = 0;
    for (int i = 0; i < 300; ++i) {
        if (rephaser.takeSkip()) ++skips;
        rephaser.present(true);
    }
    CHECK(skips >= 8);
    CHECK(skips <= 11);
}

TEST_CASE("one good present clears the miss run") {
    Rephaser rephaser;
    for (int i = 0; i < 100; ++i) {
        CHECK_FALSE(rephaser.takeSkip());
        rephaser.present(i % 4 == 3); // never four in a row
    }
}

TEST_CASE("the lead covers the frame cost and stays inside the interval") {
    // A cheap frame still leaves a minimum of room.
    CHECK(paceLead(0, k60Hz) == 2'000'000);
    // A typical 3 ms frame: more than the cost, less than half a refresh.
    const std::uint64_t typical = paceLead(3'000'000, k60Hz);
    CHECK(typical > 3'000'000);
    CHECK(typical <= k60Hz / 2);
    // An expensive frame can't push the wake into the previous refresh.
    CHECK(paceLead(50'000'000, k60Hz) == k60Hz / 2);
    // The lead grows with the cost.
    CHECK(paceLead(5'000'000, 4 * k60Hz) > paceLead(2'000'000, 4 * k60Hz));
}
