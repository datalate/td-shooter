#include "core/player_sim.hpp"
#include "core/world.hpp"

#include <doctest/doctest.h>

#include <array>
#include <cmath>

using namespace td;

namespace {

constexpr Vec2 kSpawnA{100.0f, 160.0f};
constexpr Vec2 kSpawnB{500.0f, 160.0f};

Tilemap dmMap() {
    Tilemap m(40, 20, Tile::Floor);
    for (int x = 0; x < 40; ++x) {
        m.set(x, 0, Tile::Wall);
        m.set(x, 19, Tile::Wall);
    }
    for (int y = 0; y < 20; ++y) {
        m.set(0, y, Tile::Wall);
        m.set(39, y, Tile::Wall);
    }
    m.setSpawnPoint(kSpawnA);
    m.addPlayerSpawn(kSpawnA);
    m.addPlayerSpawn(kSpawnB);
    return m;
}

MatchRules dmRules() {
    MatchRules r;
    r.mode = GameMode::Deathmatch;
    r.spawnProtectTicks = 0;
    r.fragLimit = 3;
    r.respawnTicks = 30;
    r.intermissionTicks = 20;
    return r;
}

struct Duel {
    World w;
    std::uint32_t a = 0, b = 1;
    explicit Duel(MatchRules r = dmRules(), std::uint64_t seed = 5) : w(seed, r) {
        w.setMap(dmMap());
        REQUIRE(w.addPlayer().index == 0);
        REQUIRE(w.addPlayer().index == 1);
    }
    const Player& pa() const { return w.players()[a]; }
    const Player& pb() const { return w.players()[b]; }
    // Slot a aims at slot b; optionally fires.
    void step(bool fire) {
        std::array<PlayerInput, 2> in{};
        const Vec2 d = pb().pos - pa().pos;
        in[0].aimAngle = std::atan2(d.y, d.x);
        in[0].tick = w.tick();
        if (fire && pb().alive) in[0].set(InputButton::Fire);
        in[1].aimAngle = std::atan2(-d.y, -d.x);
        w.step(in);
    }
    int count(EventType t) const {
        int n = 0;
        for (const Event& e : w.events()) n += e.type == t;
        return n;
    }
};

} // namespace

TEST_CASE("Deathmatch: second player spawns at the spawn farthest from the first") {
    for (std::uint64_t seed = 1; seed < 8; ++seed) {
        Duel d(dmRules(), seed);
        CHECK(length(d.pa().pos - d.pb().pos) == doctest::Approx(400.0f));
    }
}

TEST_CASE("Deathmatch: players shoot each other, kill is credited, no self hits") {
    Duel d;
    bool killed = false;
    int killEvents = 0;
    for (int t = 0; t < 240 && !killed; ++t) {
        d.step(true);
        killEvents += d.count(EventType::PlayerKilled);
        for (const Event& e : d.w.events()) {
            if (e.type != EventType::PlayerKilled) continue;
            CHECK(e.entity == d.pb().id);
            CHECK(e.value == 0);
            killed = true;
        }
        CHECK(d.pa().hp == 100); // the shooter never hurts himself
    }
    REQUIRE(killed);
    CHECK(killEvents == 1);
    CHECK_FALSE(d.pb().alive);
    CHECK(d.pa().kills == 1);
    CHECK(d.pb().deaths == 1);
    CHECK(d.pb().respawnTicks > 0);
}

TEST_CASE("Deathmatch: dead players respawn after the delay, away from the killer") {
    Duel d;
    while (d.pb().alive) d.step(true);
    int ticks = 0;
    bool spawned = false;
    while (!d.pb().alive && ticks < 200) {
        d.step(false);
        ++ticks;
        spawned |= d.count(EventType::PlayerSpawned) > 0;
    }
    CHECK(spawned);
    CHECK(ticks == dmRules().respawnTicks);
    CHECK(d.pb().hp == 100);
    CHECK(d.pb().mag() == weaponDef(d.pb().weapon).magazine);
    CHECK(length(d.pb().pos - d.pa().pos) > 300.0f);
    CHECK(d.pb().deaths == 1); // scores survive respawn
}

TEST_CASE("Deathmatch: spawn protection blocks damage until the protected player fires") {
    MatchRules r = dmRules();
    r.spawnProtectTicks = 600;
    Duel d(r);
    for (int t = 0; t < 120; ++t) d.step(true);
    CHECK(d.pb().hp == 100);
    CHECK(d.pa().spawnProtectTicks == 0); // the shooter gave his up by firing
    CHECK(d.pb().spawnProtectTicks > 0);
}

TEST_CASE("Deathmatch: frag limit ends the round; intermission freezes; new round resets scores") {
    Duel d;
    bool ended = false;
    for (int t = 0; t < 60 * 60 && !ended; ++t) {
        d.step(true);
        for (const Event& e : d.w.events()) {
            if (e.type == EventType::RoundEnded) {
                ended = true;
                CHECK(e.value == 0);
            }
        }
    }
    REQUIRE(ended);
    CHECK(d.w.matchPhase() == MatchPhase::Intermission);
    CHECK(d.pa().kills == 3);

    // Frozen: firing does nothing.
    const std::int32_t ammo = d.pa().mag();
    d.step(true);
    CHECK(d.count(EventType::Shot) == 0);
    CHECK(d.pa().mag() == ammo);

    bool started = false;
    for (int t = 0; t < 100 && !started; ++t) {
        d.step(false);
        started = d.count(EventType::RoundStarted) > 0;
    }
    REQUIRE(started);
    CHECK(d.w.matchPhase() == MatchPhase::Playing);
    CHECK(d.pa().kills == 0);
    CHECK(d.pb().deaths == 0);
    CHECK(d.pb().alive);
}

TEST_CASE("Deathmatch: time limit ends the round") {
    MatchRules r = dmRules();
    r.timeLimitTicks = 50;
    Duel d(r);
    for (int t = 0; t < 49; ++t) d.step(false);
    CHECK(d.w.matchPhase() == MatchPhase::Playing);
    CHECK(d.w.roundTicksLeft() == 1);
    d.step(false);
    CHECK(d.count(EventType::RoundEnded) == 1);
    CHECK(d.w.matchPhase() == MatchPhase::Intermission);
}

TEST_CASE("Deathmatch: leaving frees the slot for the next player") {
    Duel d;
    d.w.removePlayer(0);
    CHECK_FALSE(d.pa().active);
    const EntityId id = d.w.addPlayer();
    CHECK(id.index == 0);
    CHECK(id.generation == 2);
}

TEST_CASE("Deathmatch: same seed and inputs give identical state") {
    Duel x(dmRules(), 9), y(dmRules(), 9);
    for (int t = 0; t < 900; ++t) {
        x.step(t % 100 < 70);
        y.step(t % 100 < 70);
    }
    CHECK(x.w.stateHash() == y.w.stateHash());
}

TEST_CASE("simulatePlayer reproduces the World's player exactly (prediction)") {
    Duel d(dmRules(), 21);
    Player predicted = d.pa();
    for (int t = 0; t < 300; ++t) {
        PlayerInput in{};
        in.tick = d.w.tick();
        in.moveX = (t / 40) % 2 ? 1.0f : -1.0f;
        in.moveY = (t / 25) % 3 == 0 ? 1.0f : 0.0f;
        in.aimAngle = static_cast<float>(t) * 0.02f;
        if (t % 7 < 5) in.set(InputButton::Fire);
        if (t == 150) in.set(InputButton::Reload);

        PlayerSimOutput out;
        const Tick tick = d.w.tick();
        predicted.prevPos = predicted.pos;
        simulatePlayer(predicted, in, tick, d.w.matchSeed(), d.w.map(), d.w.playerTuning(), out);

        const std::array inputs{in, PlayerInput{}};
        d.w.step(inputs);
        float serverShotAngle = 0.0f;
        bool serverShot = false;
        for (const Event& e : d.w.events()) {
            if (e.type == EventType::Shot && e.value == 0) {
                serverShot = true;
                serverShotAngle = std::atan2(e.dir.y, e.dir.x);
            }
        }
        CHECK(out.fired == serverShot);
        if (out.fired && serverShot) CHECK(std::atan2(std::sin(out.shot.angle), std::cos(out.shot.angle)) ==
                                           doctest::Approx(serverShotAngle).epsilon(1e-5));
        const Player& real = d.pa();
        REQUIRE(predicted.pos == real.pos);
        REQUIRE(predicted.vel == real.vel);
        REQUIRE(predicted.ammo == real.ammo);
        REQUIRE(predicted.reloadTicks == real.reloadTicks);
        REQUIRE(predicted.bloom == real.bloom);
    }
}

TEST_CASE("Deathmatch: lag compensation tests hits against where the shooter saw the target") {
    // B stands still, then runs out of A's line of fire. A (rendering 32 ticks in
    // the past) fires at B's old position: a hit only with the rewind.
    const auto run = [](bool lagComp) {
        Duel d;
        for (int i = 0; i < 40; ++i) d.step(false);
        const Vec2 seenPos = d.pb().pos;
        for (int i = 0; i < 12; ++i) {
            std::array<PlayerInput, 2> in{};
            in[1].moveY = 1.0f;
            in[1].tick = d.w.tick();
            d.w.step(in);
        }
        REQUIRE(length(d.pb().pos - seenPos) > 12.0f);

        std::array<PlayerInput, 2> in{};
        const Vec2 dir = seenPos - d.pa().pos;
        in[0].aimAngle = std::atan2(dir.y, dir.x);
        in[0].tick = d.w.tick();
        in[0].set(InputButton::Fire);
        if (lagComp) in[0].viewTick = d.w.tick() + 1 - World::kMaxRewindTicks;
        int hurt = 0;
        for (int i = 0; i < 30; ++i) {
            d.w.step(in);
            in[0].buttons = 0;
            in[0].tick = d.w.tick();
            if (lagComp) in[0].viewTick = d.w.tick() + 1 - World::kMaxRewindTicks;
            hurt += d.count(EventType::PlayerHurt);
        }
        return hurt;
    };
    CHECK(run(false) == 0);
    CHECK(run(true) == 1);
}

TEST_CASE("Deathmatch: lag compensation never rewinds a player to before a respawn") {
    Duel d;
    // B runs off its spawn and stands still at `before` (filling the history).
    for (int i = 0; i < 80; ++i) {
        std::array<PlayerInput, 2> in{};
        in[1].moveY = i < 40 ? 1.0f : 0.0f;
        in[1].tick = d.w.tick();
        d.w.step(in);
    }
    const Vec2 before = d.pb().pos;
    d.w.removePlayer(d.b);
    REQUIRE(d.w.addPlayer().index == d.b);
    REQUIRE(length(d.pb().pos - before) > 30.0f); // back at the spawn

    // Max-rewind shot at the pre-respawn spot: the history there must be ignored.
    std::array<PlayerInput, 2> in{};
    const Vec2 dir = before - d.pa().pos;
    in[0].aimAngle = std::atan2(dir.y, dir.x);
    in[0].tick = d.w.tick();
    in[0].viewTick = d.w.tick() + 1 - World::kMaxRewindTicks;
    in[0].set(InputButton::Fire);
    int hurt = 0, shots = 0;
    for (int i = 0; i < 30; ++i) {
        d.w.step(in);
        in[0].buttons = 0;
        hurt += d.count(EventType::PlayerHurt);
        shots += d.count(EventType::Shot);
    }
    CHECK(shots == 1);
    CHECK(hurt == 0);
}
