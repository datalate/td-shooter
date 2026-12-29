#pragma once

// Where the display's vblanks are, and when to start a frame so its present
// lands just before one. No SDL, no platform code: unit-tested in test_pacing.
//
// Why a clock rather than the raw display-link sample: a sample can be late or
// skewed (see docs/mac-frame-pacing.md), and feeding one straight into the wake
// time makes the loop oscillate, because the wake decides when the next sample
// is taken. Locking onto the grid instead averages the noise away.

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace td::gpu {

class VblankClock {
public:
    // One display-link reading: a vblank and the refresh period, in ns on the
    // same clock the caller paces with. Out-of-range periods are ignored.
    void sample(std::uint64_t vblankNs, std::uint64_t periodNs) noexcept {
        const auto p = static_cast<double>(periodNs);
        if (!(p >= kMinPeriodNs && p <= kMaxPeriodNs)) return;
        const auto t = static_cast<double>(vblankNs);
        // A different display (or a refresh-rate change): start over.
        if (period_ <= 0.0 || std::abs(p - period_) > period_ * 0.1) {
            period_ = p;
            anchor_ = t;
            misses_ = 0;
            return;
        }
        period_ += kPeriodGain * (p - period_);
        const double k = std::round((t - anchor_) / period_);
        const double predicted = anchor_ + k * period_;
        const double err = t - predicted;
        // Beyond a quarter period the sample is noise, not drift. Enough of them
        // in a row means the grid really moved, so re-anchor.
        if (std::abs(err) > period_ * 0.25) {
            if (++misses_ >= kMissesToReanchor) {
                anchor_ = t;
                misses_ = 0;
            }
            return;
        }
        misses_ = 0;
        anchor_ = predicted + kPhaseGain * err;
    }

    void reset() noexcept {
        period_ = 0.0;
        anchor_ = 0.0;
        misses_ = 0;
    }

    bool valid() const noexcept { return period_ > 0.0; }
    double periodNs() const noexcept { return period_; }

    // The first vblank at or after t.
    std::uint64_t nextAfter(std::uint64_t t) const noexcept {
        const double x = static_cast<double>(t);
        const double k = std::ceil((x - anchor_) / period_);
        return static_cast<std::uint64_t>(std::max(0.0, anchor_ + k * period_));
    }

private:
    static constexpr double kMinPeriodNs = 2'000'000.0;   // 500 Hz
    static constexpr double kMaxPeriodNs = 50'000'000.0;  // 20 Hz
    static constexpr double kPhaseGain = 0.0625;
    static constexpr double kPeriodGain = 0.02;
    static constexpr int kMissesToReanchor = 30;

    double period_ = 0.0;
    double anchor_ = 0.0;
    int misses_ = 0;
};

// A present that lands after its target vblank joins the display's queue for the
// next refresh, and on Metal a full queue makes the following acquire block until a
// vblank - which lands that frame late too. The state feeds itself: measured as a
// permanent extra refresh of latency (every present ~4 ms late, 100% missed) that
// holds until something else disturbs it. Giving up one refresh lets the queue
// drain and puts the schedule back in phase, at the price of a single frame.
class Rephaser {
public:
    // One present: did it land after the vblank it was aimed at?
    void present(bool missed) noexcept { missRun_ = missed ? missRun_ + 1 : 0; }
    // Once per paced frame: true when this frame should aim a refresh further out
    // than the cadence asks for. The hold afterwards means a cause we can't fix
    // this way costs one frame in kHoldFrames, not one in every few.
    bool takeSkip() noexcept {
        if (hold_ > 0) {
            --hold_;
            return false;
        }
        if (missRun_ < kMissRunToSkip) return false;
        missRun_ = 0;
        hold_ = kHoldFrames;
        return true;
    }
    void reset() noexcept {
        missRun_ = 0;
        hold_ = 0;
    }

private:
    static constexpr std::uint32_t kMissRunToSkip = 4;
    static constexpr std::uint32_t kHoldFrames = 30;

    std::uint32_t missRun_ = 0;
    std::uint32_t hold_ = 0;
};

// When to wake for the next frame, and which vblank it is aimed at.
struct PacePlan {
    std::uint64_t wakeNs = 0;   // start the frame here
    std::uint64_t targetNs = 0; // the vblank the present should land just before
};

// Keeps a steady cadence: the next frame targets prevTarget + interval, and only
// jumps forward when that vblank is already too close to hit (a hitch), so one
// slow frame costs one refresh rather than resetting the whole schedule.
inline PacePlan planFrame(const VblankClock& clock, std::uint64_t nowNs, std::uint64_t prevTargetNs,
                          std::uint64_t intervalNs, std::uint64_t leadNs) noexcept {
    PacePlan plan;
    if (!clock.valid()) return plan;
    const auto period = static_cast<std::uint64_t>(clock.periodNs());
    std::uint64_t target = 0;
    if (prevTargetNs != 0 && prevTargetNs + intervalNs > period / 2)
        target = clock.nextAfter(prevTargetNs + intervalNs - period / 2);
    // Too late for that one (or no previous frame): take the first vblank we can
    // still render for.
    if (target < nowNs + leadNs) target = clock.nextAfter(nowNs + leadNs);
    plan.targetNs = target;
    plan.wakeNs = target > leadNs ? target - leadNs : 0;
    return plan;
}

// How long before the target vblank the frame has to start: what a frame costs
// (acquire, events, update, submit) plus room for a frame that runs long. Capped
// at half the interval so a hitch can't push the schedule into the next refresh.
inline std::uint64_t paceLead(std::uint64_t costNs, std::uint64_t intervalNs) noexcept {
    constexpr std::uint64_t kMarginNs = 1'500'000;
    constexpr std::uint64_t kMinLeadNs = 2'000'000;
    const std::uint64_t want = costNs + costNs / 2 + kMarginNs;
    return std::clamp(want, kMinLeadNs, std::max(kMinLeadNs, intervalNs / 2));
}

} // namespace td::gpu
