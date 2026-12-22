#pragma once

// Client-side prediction of the local player. Runs the exact player sim the
// server runs (core simulatePlayer) on the client's own quantized inputs, keeps
// a history so server snapshots can be checked against what was predicted for
// the same tick, and on a mismatch rewinds to the server state and replays the
// inputs the server hasn't processed yet.

#include "core/player.hpp"
#include "core/player_sim.hpp"
#include "core/tilemap.hpp"

#include <array>
#include <cstdint>

namespace td::netclient {

class Prediction {
public:
    static constexpr std::size_t kHistory = 128;

    // Starts predicting from `state`, the result of all inputs before `nextTick`.
    void reset(const Player& state, Tick nextTick) noexcept;
    bool started() const noexcept { return started_; }

    // Simulates tick nextTick() with `in` (already quantized). `frozen`: the
    // match is in intermission (the server ignores inputs then).
    void step(const PlayerInput& in, bool frozen, std::uint64_t seed, const Tilemap& map, const PlayerTuning& tuning,
              PlayerSimOutput& out) noexcept;

    // `server` is the authoritative result of input tick `inputTick`. Returns
    // true if the prediction was wrong and got corrected (rewind + replay).
    bool reconcile(const Player& server, Tick inputTick, std::uint64_t seed, const Tilemap& map,
                   const PlayerTuning& tuning) noexcept;

    Tick nextTick() const noexcept { return nextTick_; }
    const Player& current() const noexcept { return current_; }
    // Recorded inputs (for resending); null if `t` is not in the history.
    const PlayerInput* inputAt(Tick t) const noexcept;

    // Close enough to count as the same prediction (tolerates last-bit float
    // differences between client and server platforms).
    static bool matches(const Player& a, const Player& b) noexcept;

private:
    struct Entry {
        Tick tick = 0;
        bool valid = false;
        bool frozen = false;
        PlayerInput input;
        Player state; // after applying input
    };
    void replayFrom(const Player& server, Tick inputTick, std::uint64_t seed, const Tilemap& map,
                    const PlayerTuning& tuning) noexcept;
    static void simulate(Player& p, const PlayerInput& in, Tick t, bool frozen, std::uint64_t seed, const Tilemap& map,
                         const PlayerTuning& tuning, PlayerSimOutput& out) noexcept;

    std::array<Entry, kHistory> history_{};
    Player current_;
    Tick nextTick_ = 0;
    PlayerInput gapInput_; // last input before the latest reset (fills skipped ticks)
    bool started_ = false;
};

} // namespace td::netclient
