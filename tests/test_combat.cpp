#include "core/collision.hpp"
#include "core/world.hpp"

#include <doctest/doctest.h>

#include <array>
#include <cmath>

using namespace td;

namespace {

World makeWorld() {
    World w{3};
    Tilemap m(40, 20, Tile::Floor);
    for (int x = 0; x < 40; ++x) {
        m.set(x, 0, Tile::Wall);
        m.set(x, 19, Tile::Wall);
    }
    for (int y = 0; y < 20; ++y) {
        m.set(0, y, Tile::Wall);
        m.set(39, y, Tile::Wall);
    }
    m.setSpawnPoint({80.0f, 160.0f});
    w.setMap(std::move(m));
    w.setWavesEnabled(false);
    w.addPlayer();
    return w;
}

PlayerInput aimAt(const World& w, Vec2 target, bool fire) {
    PlayerInput in{};
    const Vec2 d = target - w.players()[0].pos;
    in.aimAngle = std::atan2(d.y, d.x);
    if (fire) in.set(InputButton::Fire);
    return in;
}

int countEvents(const World& w, EventType t) {
    int n = 0;
    for (const Event& e : w.events()) n += (e.type == t);
    return n;
}

} // namespace

TEST_CASE("Firing spends ammo, respects fire rate and auto-reloads") {
    World w = makeWorld();
    const WeaponDef& wt = weaponDef(w.players()[0].weapon);
    int shots = 0;
    for (int t = 0; t < wt.fireInterval * 3; ++t) {
        const std::array in{aimAt(w, {300.0f, 160.0f}, true)};
        w.step(in);
        shots += countEvents(w, EventType::Shot);
    }
    CHECK(shots == 3);
    CHECK(w.players()[0].mag() == wt.magazine - 3);

    // Empty the magazine, then keep holding fire: a reload starts and completes.
    bool reloadStarted = false, reloadFinished = false;
    for (int t = 0; t < wt.fireInterval * wt.magazine + wt.emptyReloadTicks + 10; ++t) {
        const std::array in{aimAt(w, {300.0f, 160.0f}, true)};
        w.step(in);
        reloadStarted |= countEvents(w, EventType::ReloadStarted) > 0;
        if (countEvents(w, EventType::ReloadFinished) > 0) {
            reloadFinished = true;
            CHECK(w.players()[0].mag() == wt.magazine); // empty reload: nothing chambered
            break;
        }
    }
    CHECK(reloadStarted);
    CHECK(reloadFinished);
}

TEST_CASE("Tactical reload keeps a round chambered") {
    World w = makeWorld();
    const WeaponDef& wt = weaponDef(w.players()[0].weapon);
    {
        const std::array in{aimAt(w, {300.0f, 160.0f}, true)};
        w.step(in);
    }
    PlayerInput reload{};
    reload.set(InputButton::Reload);
    const std::array in{reload};
    w.step(in);
    CHECK(w.players()[0].reloadTicks == wt.reloadTicks);
    for (int t = 0; t < wt.reloadTicks + 2; ++t) w.step({});
    CHECK(w.players()[0].mag() == wt.magazine + 1);
}

TEST_CASE("Sustained fire blooms the spread, which recovers after releasing") {
    World w = makeWorld();
    const WeaponDef& wt = weaponDef(w.players()[0].weapon);
    for (int t = 0; t < wt.fireInterval * 10; ++t) {
        const std::array in{aimAt(w, {300.0f, 160.0f}, true)};
        w.step(in);
    }
    const float bloomed = w.players()[0].bloom;
    CHECK(bloomed > wt.spreadPerShot * 3.0f);
    CHECK(currentSpread(wt, bloomed, 0.0f) <= wt.spreadMax);
    for (int t = 0; t < 60; ++t) w.step({});
    CHECK(w.players()[0].bloom == doctest::Approx(0.0f));
}

TEST_CASE("Bullets kill an enemy and credit the player") {
    World w = makeWorld();
    const EntityId enemy = w.spawnEnemy(EnemyType::Grunt, {200.0f, 160.0f});
    REQUIRE(enemy.valid());
    CHECK(w.enemiesAlive() == 1);

    bool died = false;
    for (int t = 0; t < 240 && !died; ++t) {
        const Vec2 target = w.enemies()[enemy.index].pos;
        const std::array in{aimAt(w, target, true)};
        w.step(in);
        for (const Event& e : w.events()) {
            if (e.type == EventType::EnemyHurt || e.type == EventType::EnemyDied) CHECK(e.source == 0); // HUD hit / kill markers
        }
        died = countEvents(w, EventType::EnemyDied) > 0;
    }
    CHECK(died);
    CHECK(w.enemiesAlive() == 0);
    CHECK(w.players()[0].kills == 1);
    CHECK_FALSE(w.enemies()[enemy.index].alive);
}

TEST_CASE("Projectiles stop at walls") {
    World w = makeWorld();
    bool hitWall = false;
    for (int t = 0; t < 120; ++t) {
        const std::array in{aimAt(w, {80.0f, 0.0f}, t == 0)};
        w.step(in);
        hitWall |= countEvents(w, EventType::ProjectileHitWall) > 0;
        for (const Projectile& p : w.projectiles()) CHECK(p.pos.y > kTileSize - 1.0f);
    }
    CHECK(hitWall);
    CHECK(w.projectiles().empty());
}

TEST_CASE("Enemies see, chase and hurt the player") {
    World w = makeWorld();
    w.spawnEnemy(EnemyType::Rusher, {200.0f, 160.0f}, 3.14159265f);
    bool hurt = false;
    for (int t = 0; t < 600 && !hurt; ++t) {
        w.step({});
        for (const Event& e : w.events()) {
            if (e.type != EventType::PlayerHurt) continue;
            CHECK(e.source == kNoSlot); // an AI, not a player
            // dir is the way the hit travelled: from the rusher toward the player (HUD direction arc).
            const Vec2 fromAttacker = normalizeOrZero(w.players()[0].pos - w.enemies()[0].pos);
            CHECK(e.dir.x * fromAttacker.x + e.dir.y * fromAttacker.y > 0.5f);
        }
        hurt = countEvents(w, EventType::PlayerHurt) > 0;
    }
    CHECK(hurt);
    CHECK(w.players()[0].hp < w.playerTuning().maxHp);
    CHECK(w.players()[0].invulnTicks > 0);
}

TEST_CASE("Enemies only see inside their vision cone") {
    constexpr float kPi = 3.14159265f;
    SUBCASE("facing away: unaware") {
        World w = makeWorld();
        const EntityId e = w.spawnEnemy(EnemyType::Grunt, {200.0f, 160.0f}, 0.0f); // player is at x=80
        for (int t = 0; t < 20; ++t) {
            w.step({});
            CHECK(w.enemies()[e.index].awareness == 0.0f);
            CHECK(w.enemies()[e.index].state == AiState::Idle);
        }
    }
    SUBCASE("facing the player: spotted") {
        World w = makeWorld();
        const EntityId e = w.spawnEnemy(EnemyType::Grunt, {200.0f, 160.0f}, kPi);
        bool noticed = false;
        for (int t = 0; t < 90 && w.enemies()[e.index].state != AiState::Chase; ++t) {
            w.step({});
            noticed |= w.enemies()[e.index].noticing; // there's a moment of "huh?" first
        }
        CHECK(noticed);
        CHECK(w.enemies()[e.index].state == AiState::Chase);
    }
}

TEST_CASE("Gunfire alerts enemies that are facing away") {
    World w = makeWorld();
    const EntityId e = w.spawnEnemy(EnemyType::Grunt, {200.0f, 160.0f}, 0.0f);
    const std::array shot{aimAt(w, {80.0f, 0.0f}, true)}; // shoot at the wall, not at the enemy
    w.step(shot);
    const Enemy& en = w.enemies()[e.index];
    CHECK(en.state == AiState::Investigate);
    CHECK(en.awareness > 0.4f);
    for (int t = 0; t < 120 && en.state != AiState::Chase; ++t) w.step({});
    CHECK(en.state == AiState::Chase); // turned around and found the shooter
}

TEST_CASE("Enemies lose track behind walls and search the last known position") {
    // A wall at x=15 with a gap at the bottom. The rusher spots the player through
    // the gap, then the player hides behind the wall. The enemy has no wall-hack:
    // it heads for where it last saw the player and finds them from there.
    World w{5};
    Tilemap m(30, 20, Tile::Floor);
    for (int x = 0; x < 30; ++x) { m.set(x, 0, Tile::Wall); m.set(x, 19, Tile::Wall); }
    for (int y = 0; y < 20; ++y) { m.set(0, y, Tile::Wall); m.set(29, y, Tile::Wall); }
    for (int y = 0; y < 16; ++y) m.set(15, y, Tile::Wall);
    m.setSpawnPoint({13.5f * kTileSize, 17.5f * kTileSize});
    w.setMap(std::move(m));
    w.setWavesEnabled(false);
    w.addPlayer();
    const EntityId e = w.spawnEnemy(EnemyType::Rusher, {21.5f * kTileSize, 17.5f * kTileSize}, 3.14159265f);

    bool chased = false;
    bool lostSight = false;
    bool hurt = false;
    for (int t = 0; t < 900 && !hurt; ++t) {
        PlayerInput in{};
        if (t >= 30 && t < 120) in.moveY = -1.0f; // run up behind the wall
        const std::array inputs{in};
        w.step(inputs);
        const Enemy& en = w.enemies()[e.index];
        chased |= en.state == AiState::Chase;
        lostSight |= chased && !en.seesTarget && (en.state == AiState::Chase || en.state == AiState::Search);
        hurt = w.players()[0].hp < w.playerTuning().maxHp;
    }
    CHECK(chased);
    CHECK(lostSight);
    CHECK(hurt);
}

TEST_CASE("Walking is slower than running") {
    World w = makeWorld();
    PlayerInput in{};
    in.moveX = 1.0f;
    in.set(InputButton::Walk);
    const std::array inputs{in};
    for (int t = 0; t < 60; ++t) w.step(inputs);
    CHECK(length(w.players()[0].vel) == doctest::Approx(w.playerTuning().maxSpeed * w.playerTuning().walkFactor));
}

TEST_CASE("Waves spawn enemies and the game ends when the player dies") {
    World w{11};
    w.setMap(makeTestArena());
    w.addPlayer();
    bool waveStarted = false;
    for (int t = 0; t < 120; ++t) {
        w.step({});
        waveStarted |= countEvents(w, EventType::WaveStarted) > 0;
    }
    CHECK(waveStarted);
    CHECK(w.wave() == 1);

    // Standing still forever: eventually the player dies.
    for (int t = 0; t < 60 * 120 && !w.gameOver(); ++t) w.step({});
    CHECK(w.gameOver());
    CHECK_FALSE(w.players()[0].alive);
}

TEST_CASE("Full game simulation is deterministic") {
    const auto run = [] {
        World w{99};
        w.setMap(makeTestArena());
        w.addPlayer();
        for (Tick t = 0; t < 60 * 30; ++t) {
            PlayerInput in{};
            in.tick = t;
            in.moveX = std::sin(static_cast<float>(t) * 0.02f);
            in.moveY = std::cos(static_cast<float>(t) * 0.013f);
            in.aimAngle = static_cast<float>(t) * 0.05f;
            if (t % 3 != 0) in.set(InputButton::Fire);
            const std::array inputs{in};
            w.step(inputs);
        }
        return w.stateHash();
    };
    CHECK(run() == run());
}

TEST_CASE("Damage falloff: the curve is flat, then linear, then floored") {
    const WeaponDef& uzi = weaponDef(WeaponType::Smg);
    CHECK(uzi.falloffAt(0.0f) == 1.0f);
    CHECK(uzi.falloffAt(uzi.falloffStart) == 1.0f);
    CHECK(uzi.falloffAt((uzi.falloffStart + uzi.falloffEnd) * 0.5f) == doctest::Approx((1.0f + uzi.falloffMin) * 0.5f));
    CHECK(uzi.falloffAt(uzi.falloffEnd) == doctest::Approx(uzi.falloffMin));
    CHECK(uzi.falloffAt(10000.0f) == uzi.falloffMin);
    CHECK(weaponDef(WeaponType::AssaultRifle).falloffAt(10000.0f) == 1.0f); // the M4 has none
    CHECK(falloffDamage(22, 0.4f) == 9);
    CHECK(falloffDamage(1, 0.1f) == 1); // never rounds to nothing
}

namespace {

// Taps the Uzi at an enemy placed `dist` px to the player's right; returns the
// damage of the first hit.
std::int32_t firstUziHit(float dist) {
    World w = makeWorld();
    const Vec2 pos = w.players()[0].pos + Vec2{dist, 0.0f};
    const EntityId enemy = w.spawnEnemy(EnemyType::Heavy, pos, 3.14159f);
    REQUIRE(enemy.valid());
    const std::int32_t hp = w.enemies()[enemy.index].hp;
    for (int t = 0; t < 600; ++t) {
        PlayerInput in = aimAt(w, w.enemies()[enemy.index].pos, t % 20 == 0);
        in.weapon = static_cast<std::uint8_t>(WeaponType::Smg);
        const std::array ins{in};
        w.step(ins);
        if (w.enemies()[enemy.index].hp != hp) return hp - w.enemies()[enemy.index].hp;
    }
    FAIL("never hit");
    return 0;
}

} // namespace

TEST_CASE("Damage falloff: an Uzi round hits for full damage up close and much less across the room") {
    const WeaponDef& uzi = weaponDef(WeaponType::Smg);
    CHECK(firstUziHit(50.0f) == uzi.damage);
    CHECK(firstUziHit(300.0f) == falloffDamage(uzi.damage, uzi.falloffMin));
}

// ---- pathfinding ---------------------------------------------------------------

namespace {

constexpr Vec2 tile(int x, int y) {
    return {(static_cast<float>(x) + 0.5f) * kTileSize, (static_cast<float>(y) + 0.5f) * kTileSize};
}

// 30x20 room split by a wall at x = 15 with a one-tile gap at y = 14. Pillars and
// dead ends on both sides catch anyone walking in a straight line.
Tilemap splitMap(Vec2 playerSpawn) {
    Tilemap m(30, 20, Tile::Floor);
    for (int x = 0; x < 30; ++x) { m.set(x, 0, Tile::Wall); m.set(x, 19, Tile::Wall); }
    for (int y = 0; y < 20; ++y) { m.set(0, y, Tile::Wall); m.set(29, y, Tile::Wall); }
    for (int y = 1; y < 19; ++y) if (y != 14) m.set(15, y, Tile::Wall);
    for (int x = 16; x < 19; ++x) m.set(x, 12, Tile::Wall); // pocket on the enemy's side
    m.set(12, 12, Tile::Wall);
    m.setSpawnPoint(playerSpawn);
    m.addPlayerSpawn(playerSpawn);
    return m;
}

} // namespace

TEST_CASE("Enemies walk around walls to a noise they heard") {
    for (const EnemyType type : {EnemyType::Grunt, EnemyType::Rusher, EnemyType::Heavy}) {
        CAPTURE(static_cast<int>(type));
        World w{5};
        w.setMap(splitMap(tile(13, 10)));
        w.setWavesEnabled(false);
        w.addPlayer();
        const EntityId e = w.spawnEnemy(type, tile(17, 10), 0.0f); // looking away
        // One shot at the outer wall, then stand still.
        bool found = false;
        for (int t = 0; t < 900 && !found; ++t) {
            PlayerInput in{};
            in.aimAngle = 3.14159265f;
            if (t == 0) in.set(InputButton::Fire);
            const std::array inputs{in};
            w.step(inputs);
            if (t == 0) REQUIRE(w.enemies()[e.index].state == AiState::Investigate);
            found = w.enemies()[e.index].seesTarget;
        }
        CHECK(found);
        CHECK(w.enemies()[e.index].pos.x < 16.0f * kTileSize); // through the gap or in it
    }
}

TEST_CASE("Mission enemies find the way back to their post") {
    // The post is close to the noise in a straight line, but on the other side of the wall.
    MatchRules rules;
    rules.mode = GameMode::Mission;
    World w(3, rules);
    MissionDef mission;
    mission.id = "t";
    mission.startHp = 5000;
    mission.startOwned = kAllWeapons;
    StageDef s;
    s.name = "S";
    s.map = splitMap(tile(13, 10));
    s.placed = {{EnemyType::Rusher, tile(17, 10), 0.0f}};
    mission.stages = {s};
    w.setMission(mission);
    REQUIRE(w.addPlayer().valid());
    REQUIRE(w.startStage());

    const auto run = [&](int ticks, PlayerInput in, auto&& until) {
        for (int t = 0; t < ticks; ++t) {
            const std::array inputs{in};
            w.step(inputs);
            in.buttons = 0;
            if (until(w.enemies()[0])) return true;
        }
        return false;
    };
    PlayerInput shot{};
    shot.aimAngle = 3.14159265f;
    shot.set(InputButton::Fire);
    const float wallX = 15.0f * kTileSize;
    CHECK(run(900, shot, [&](const Enemy& e) { return e.pos.x < wallX; }));
    // The player is gone (someone else still waits for the next stage, so the
    // mission goes on): the enemy gives up and goes home.
    REQUIRE(w.addPlayer().valid());
    w.removePlayer(0);
    CHECK(run(2400, {}, [&](const Enemy& e) {
        return e.state == AiState::Idle && length(e.pos - e.home) < 40.0f && lineOfSight(w.map(), e.pos, e.home);
    }));
}

namespace {

// Open room with a horizontal wall below the middle (gap on the left). Player 0
// walks under it to (224, 232), next to the enemies but out of their sight;
// player 1 stays in the open at the spawn (64, 160).
World makeTwoPlayerWorld() {
    World w{7};
    Tilemap m(40, 20, Tile::Floor);
    for (int x = 0; x < 40; ++x) {
        m.set(x, 0, Tile::Wall);
        m.set(x, 19, Tile::Wall);
        if (x >= 6) m.set(x, 12, Tile::Wall);
    }
    for (int y = 0; y < 20; ++y) {
        m.set(0, y, Tile::Wall);
        m.set(39, y, Tile::Wall);
    }
    m.setSpawnPoint({64.0f, 160.0f});
    w.setMap(std::move(m));
    w.setWavesEnabled(false);
    for (std::uint32_t slot = 0; slot < 2; ++slot) {
        w.addPlayer();
        w.setGodMode(slot, true);
    }
    return w;
}

void walkTo(World& w, std::size_t slot, Vec2 goal) {
    for (int t = 0; t < 600 && length(goal - w.players()[slot].pos) > 4.0f; ++t) {
        std::array<PlayerInput, 2> in{};
        const Vec2 dir = normalizeOrZero(goal - w.players()[slot].pos);
        in[slot].moveX = dir.x;
        in[slot].moveY = dir.y;
        w.step(in);
    }
    REQUIRE(length(goal - w.players()[slot].pos) <= 4.0f);
    for (int t = 0; t < 60; ++t) w.step({}); // come to a stop
}

} // namespace

TEST_CASE("Enemies spot a player in plain sight while a nearer one is behind a wall") {
    World w = makeTwoPlayerWorld();
    walkTo(w, 0, {64.0f, 232.0f});
    walkTo(w, 0, {184.0f, 232.0f});
    const EntityId id = w.spawnEnemy(EnemyType::Grunt, {184.0f, 160.0f}, 3.14159265f);
    const Enemy& e = w.enemies()[id.index];
    REQUIRE(length(w.players()[0].pos - e.pos) < length(w.players()[1].pos - e.pos));

    bool shotAtPlayer1 = false;
    for (int t = 0; t < 180; ++t) {
        w.step({});
        if (e.seesTarget) CHECK(e.target == 1);
        for (const Event& ev : w.events())
            if (ev.type == EventType::Shot) shotAtPlayer1 |= ev.dir.x < -0.9f;
    }
    CHECK(e.state == AiState::Chase);
    CHECK(shotAtPlayer1);
}

TEST_CASE("Enemies stay on their target unless another player is much closer") {
    World w = makeTwoPlayerWorld();
    walkTo(w, 0, {64.0f, 120.0f});
    const EntityId id = w.spawnEnemy(EnemyType::Grunt, {184.0f, 144.0f}, 3.14159265f);
    const Enemy& e = w.enemies()[id.index];
    for (int t = 0; t < 120 && !e.seesTarget; ++t) w.step({});
    REQUIRE(e.seesTarget);
    const std::uint8_t first = e.target;
    const std::uint8_t other = first == 0 ? 1 : 0;

    SUBCASE("standing still: it circles, but only changes target for a much closer player") {
        std::uint8_t last = first;
        for (int t = 0; t < 300; ++t) {
            const Vec2 from = e.pos; // it looks before it moves
            w.step({});
            if (!e.seesTarget || e.target == last) continue;
            CHECK(length(w.players()[e.target].pos - from) < 0.75f * length(w.players()[last].pos - from));
            last = e.target;
        }
    }
    SUBCASE("the other one comes right up") {
        bool switched = false;
        for (int t = 0; t < 240 && !switched; ++t) {
            std::array<PlayerInput, 2> in{};
            const Vec2 dir = normalizeOrZero(e.pos - w.players()[other].pos);
            in[other].moveX = dir.x;
            in[other].moveY = dir.y;
            w.step(in);
            switched = e.target == other;
        }
        CHECK(switched);
    }
    SUBCASE("the target leaves: straight on to the other one") {
        w.removePlayer(first);
        w.step({});
        CHECK(e.target != first);
        for (int t = 0; t < 12; ++t) w.step({});
        CHECK(e.seesTarget);
        CHECK(e.target == other);
    }
}
