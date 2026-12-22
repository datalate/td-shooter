#include "netclient/prediction.hpp"

#include <cmath>

namespace td::netclient {

void Prediction::reset(const Player& state, Tick nextTick) noexcept {
    current_ = state;
    nextTick_ = nextTick;
    started_ = true;
    for (Entry& e : history_) e.valid = false;
}

// Mirrors what World::step does to one player.
void Prediction::simulate(Player& p, const PlayerInput& in, Tick t, bool frozen, std::uint64_t seed, const Tilemap& map,
                          const PlayerTuning& tuning, PlayerSimOutput& out) noexcept {
    p.prevPos = p.pos;
    if (!p.active || !p.alive) return;
    if (frozen) {
        PlayerInput idle;
        idle.tick = t;
        simulatePlayer(p, idle, t, seed, map, tuning, out);
    } else {
        simulatePlayer(p, in, t, seed, map, tuning, out);
    }
}

void Prediction::step(const PlayerInput& in, bool frozen, std::uint64_t seed, const Tilemap& map,
                      const PlayerTuning& tuning, PlayerSimOutput& out) noexcept {
    out = {};
    const Tick t = nextTick_;
    PlayerInput input = in;
    input.tick = t;
    simulate(current_, input, t, frozen, seed, map, tuning, out);
    Entry& e = history_[t % kHistory];
    e.tick = t;
    e.valid = true;
    e.frozen = frozen;
    e.input = input;
    e.state = current_;
    ++nextTick_;
}

const PlayerInput* Prediction::inputAt(Tick t) const noexcept {
    const Entry& e = history_[t % kHistory];
    return e.valid && e.tick == t ? &e.input : nullptr;
}

bool Prediction::matches(const Player& a, const Player& b) noexcept {
    constexpr float kPosEps = 0.01f;
    constexpr float kVelEps = 0.05f;
    auto near = [](Vec2 x, Vec2 y, float eps) { return std::fabs(x.x - y.x) <= eps && std::fabs(x.y - y.y) <= eps; };
    return a.id == b.id && a.active == b.active && a.alive == b.alive && near(a.pos, b.pos, kPosEps) &&
           near(a.vel, b.vel, kVelEps) && std::fabs(a.aim - b.aim) <= 1e-4f && a.hp == b.hp && a.ammo == b.ammo &&
           a.weapon == b.weapon && a.fireCooldown == b.fireCooldown && a.reloadTicks == b.reloadTicks &&
           a.reloadTotal == b.reloadTotal && a.ticksSinceShot == b.ticksSinceShot &&
           std::fabs(a.bloom - b.bloom) <= 1e-4f && a.invulnTicks == b.invulnTicks &&
           a.spawnProtectTicks == b.spawnProtectTicks;
}

bool Prediction::reconcile(const Player& server, Tick inputTick, std::uint64_t seed, const Tilemap& map,
                           const PlayerTuning& tuning) noexcept {
    if (!started_) return false;
    if (inputTick + 1 >= nextTick_) {
        // The server is at (or past) our prediction: nothing to replay.
        reset(server, inputTick + 1);
        return true;
    }
    Entry& e = history_[inputTick % kHistory];
    if (!e.valid || e.tick != inputTick) {
        // Too old for the history (huge lag): take the server state as current.
        reset(server, nextTick_);
        return true;
    }
    // Scores, respawn timers etc. are server-only: always take them.
    e.state.kills = server.kills;
    e.state.deaths = server.deaths;
    e.state.respawnTicks = server.respawnTicks;
    current_.kills = server.kills;
    current_.deaths = server.deaths;
    current_.respawnTicks = server.respawnTicks;
    if (matches(e.state, server)) return false;

    // Rewind and replay everything after inputTick. Outputs (shots, reload
    // events) were already presented when first predicted: discard them.
    Player p = server;
    e.state = server;
    PlayerSimOutput discard;
    for (Tick t = inputTick + 1; t < nextTick_; ++t) {
        Entry& h = history_[t % kHistory];
        if (!h.valid || h.tick != t) break; // can't happen: history is contiguous
        discard = {};
        simulate(p, h.input, t, h.frozen, seed, map, tuning, discard);
        h.state = p;
    }
    current_ = p;
    return true;
}

} // namespace td::netclient
