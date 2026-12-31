// Weapon roster: switching, semi-auto, the pump shotgun's pellets, pump and shell-by-shell reload.
#include "core/player_sim.hpp"
#include "core/world.hpp"

#include <doctest/doctest.h>

#include <array>
#include <cmath>

using namespace td;

namespace {

constexpr Vec2 kTarget{400.0f, 160.0f};

Tilemap boxMap() {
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
    return m;
}

World makeWorld() {
    World w{11};
    w.setMap(boxMap());
    w.setWavesEnabled(false);
    w.addPlayer();
    return w;
}

PlayerInput input(const World& w, WeaponType weapon, bool fire, bool reload = false) {
    PlayerInput in{};
    const Vec2 d = kTarget - w.players()[0].pos;
    in.aimAngle = std::atan2(d.y, d.x);
    in.tick = w.tick();
    in.weapon = static_cast<std::uint8_t>(weapon);
    if (fire) in.set(InputButton::Fire);
    if (reload) in.set(InputButton::Reload);
    return in;
}

int count(const World& w, EventType t) {
    int n = 0;
    for (const Event& e : w.events()) n += e.type == t;
    return n;
}

const Player& me(const World& w) { return w.players()[0]; }

// Steps one tick; returns the number of Shot events.
int step(World& w, WeaponType weapon, bool fire, bool reload = false) {
    const std::array in{input(w, weapon, fire, reload)};
    w.step(in);
    return count(w, EventType::Shot);
}

} // namespace

TEST_CASE("Weapons: every gun starts full, each keeps its own magazine") {
    World w = makeWorld();
    for (std::size_t i = 0; i < kWeaponCount; ++i)
        CHECK(me(w).ammo[i] == weaponDef(static_cast<WeaponType>(i)).magazine);

    CHECK(step(w, WeaponType::AssaultRifle, true) == 1);
    CHECK(me(w).mag() == weaponDef(WeaponType::AssaultRifle).magazine - 1);

    step(w, WeaponType::Pistol, false);
    CHECK(count(w, EventType::WeaponSwitched) == 1);
    CHECK(me(w).weapon == WeaponType::Pistol);
    CHECK(me(w).mag() == weaponDef(WeaponType::Pistol).magazine);
    CHECK(me(w).ammo[0] == weaponDef(WeaponType::AssaultRifle).magazine - 1); // the rifle's mag is kept
}

TEST_CASE("Weapons: a switch has a draw time before the new gun can fire") {
    World w = makeWorld();
    const WeaponDef& pistol = weaponDef(WeaponType::Pistol);
    int shots = 0, ticks = 0;
    while (shots == 0 && ticks < 200) {
        shots += step(w, WeaponType::Pistol, true);
        ++ticks;
    }
    // Draw ticks pass first, then the shot goes off on the next tick.
    CHECK(ticks == pistol.drawTicks + 1);
}

TEST_CASE("Weapons: switching cancels a reload in progress") {
    World w = makeWorld();
    step(w, WeaponType::AssaultRifle, true);
    for (int t = 0; t < 10; ++t) step(w, WeaponType::AssaultRifle, false);
    step(w, WeaponType::AssaultRifle, false, true);
    REQUIRE(me(w).reloadTicks > 0);
    const std::int32_t before = me(w).mag();
    step(w, WeaponType::Pistol, false);
    CHECK(me(w).reloadTicks == 0);
    for (int t = 0; t < 60; ++t) step(w, WeaponType::AssaultRifle, false);
    CHECK(me(w).ammo[0] == before); // the cancelled reload added nothing
}

TEST_CASE("Weapons: the pistol is semi-automatic") {
    World w = makeWorld();
    for (int t = 0; t < 40; ++t) step(w, WeaponType::Pistol, false); // drawn
    int held = 0;
    for (int t = 0; t < 60; ++t) held += step(w, WeaponType::Pistol, true);
    CHECK(held == 1); // holding the trigger fires once

    // Tapping fires each press, but no faster than the fire interval.
    const WeaponDef& pistol = weaponDef(WeaponType::Pistol);
    int tapped = 0;
    for (int t = 0; t < 60; ++t) tapped += step(w, WeaponType::Pistol, t % 2 == 0);
    CHECK(tapped > 1);
    CHECK(tapped <= 60 / pistol.fireInterval + 1);
}

TEST_CASE("Weapons: the Uzi is full auto, sits in slot 2, and the M4 moved to slot 4") {
    CHECK(weaponSlot(WeaponType::Pistol) == 0);
    CHECK(weaponSlot(WeaponType::Smg) == 1);
    CHECK(weaponSlot(WeaponType::Shotgun) == 2);
    CHECK(weaponSlot(WeaponType::AssaultRifle) == 3);
    const WeaponDef& uzi = weaponDef(WeaponType::Smg);
    CHECK(uzi.ammo == weaponDef(WeaponType::Pistol).ammo); // shares the Glock's 9 mm
    World w = makeWorld();
    for (int t = 0; t < 40; ++t) step(w, WeaponType::Smg, false); // drawn
    int held = 0;
    for (int t = 0; t < 60; ++t) held += step(w, WeaponType::Smg, true);
    CHECK(held == 60 / uzi.fireInterval);
}

TEST_CASE("Weapons: a shotgun blast is one Shot event and a spread of pellets, then the pump cycles") {
    World w = makeWorld();
    const WeaponDef& sg = weaponDef(WeaponType::Shotgun);
    for (int t = 0; t < 40; ++t) step(w, WeaponType::Shotgun, false);
    const std::size_t before = w.projectiles().size();
    REQUIRE(step(w, WeaponType::Shotgun, true) == 1);
    CHECK(w.projectiles().size() == before + sg.pellets);
    CHECK(me(w).mag() == sg.magazine - 1);

    float lo = 10.0f, hi = -10.0f;
    for (const Projectile& p : w.projectiles()) {
        const float a = std::atan2(p.vel.y, p.vel.x);
        lo = std::min(lo, a);
        hi = std::max(hi, a);
    }
    CHECK(hi - lo > 0.01f); // pellets fan out
    CHECK(hi - lo <= 2.0f * (sg.pelletSpread + sg.spreadMax));

    int pumps = 0, pumpTick = -1;
    for (int t = 1; t <= sg.fireInterval; ++t) {
        step(w, WeaponType::Shotgun, false);
        if (count(w, EventType::ActionCycled) > 0) {
            ++pumps;
            pumpTick = t;
        }
    }
    CHECK(pumps == 1);
    CHECK(pumpTick == sg.pumpTicks);
}

TEST_CASE("Weapons: swapping away and back doesn't shorten the shotgun's cycle or skip its pump") {
    World w = makeWorld();
    const WeaponDef& sg = weaponDef(WeaponType::Shotgun);
    for (int t = 0; t < 40; ++t) step(w, WeaponType::Shotgun, false);

    // Shot, one tick of Glock, back to the shotgun with the trigger tapped until it fires.
    int lastShot = -1, shots = 0, pumps = 0;
    for (int t = 0; t < 200; ++t) {
        const bool swap = lastShot >= 0 && t == lastShot + 1;
        const int fired = step(w, swap ? WeaponType::Pistol : WeaponType::Shotgun, !swap && t % 2 == 0);
        pumps += count(w, EventType::ActionCycled);
        if (fired == 0) continue;
        CHECK(pumps == shots); // every earlier shot was pumped before this one
        if (lastShot >= 0) CHECK(t - lastShot == sg.fireInterval);
        lastShot = t;
        ++shots;
    }
    CHECK(shots == 4);
}

TEST_CASE("Weapons: a pump put off by a switch is worked once, on the next draw") {
    World w = makeWorld();
    const WeaponDef& sg = weaponDef(WeaponType::Shotgun);
    for (int t = 0; t < 40; ++t) step(w, WeaponType::Shotgun, false);
    REQUIRE(step(w, WeaponType::Shotgun, true) == 1);

    // The other gun only waits for its own draw, not for the shotgun's cooldown.
    int ticks = 0;
    for (int shots = 0; shots == 0 && ticks < 200; ++ticks) {
        shots = step(w, WeaponType::Pistol, ticks > 0);
        CHECK(count(w, EventType::ActionCycled) == 0);
    }
    CHECK(ticks == weaponDef(WeaponType::Pistol).drawTicks + 1);
    for (int t = 0; t < 100; ++t) step(w, WeaponType::Pistol, false);

    int pumps = 0, pumpTick = -1;
    for (int t = 1; t <= 100; ++t) {
        step(w, WeaponType::Shotgun, false);
        if (count(w, EventType::ActionCycled) == 0) continue;
        ++pumps;
        pumpTick = t;
    }
    CHECK(pumps == 1);
    CHECK(pumpTick <= sg.drawTicks);

    // Already pumped: another round trip is silent.
    step(w, WeaponType::Pistol, false);
    for (int t = 0; t < 100; ++t) {
        step(w, WeaponType::Shotgun, false);
        CHECK(count(w, EventType::ActionCycled) == 0);
    }
}

TEST_CASE("Weapons: a filled-in input doesn't count as releasing the trigger") {
    World w = makeWorld();
    for (int t = 0; t < 40; ++t) step(w, WeaponType::Pistol, false);
    int shots = 0;
    for (int t = 0; t < 60; ++t) {
        PlayerInput in = input(w, WeaponType::Pistol, true);
        if (t % 20 == 15) in = fillMissingInput(in);
        CHECK(in.has(InputButton::Fire) != in.filled);
        const std::array inputs{in};
        w.step(inputs);
        shots += count(w, EventType::Shot);
    }
    CHECK(shots == 1);
    step(w, WeaponType::Pistol, false); // a real release
    CHECK(step(w, WeaponType::Pistol, true) == 1);
}

TEST_CASE("Weapons: the shotgun reloads shell by shell; from empty one port load readies it") {
    World w = makeWorld();
    const WeaponDef& sg = weaponDef(WeaponType::Shotgun);
    for (int t = 0; t < 40; ++t) step(w, WeaponType::Shotgun, false);
    // Empty the tube, tapping the trigger.
    int fired = 0;
    for (int t = 0; t < 1000 && me(w).mag() > 0; ++t) fired += step(w, WeaponType::Shotgun, t % 2 == 0);
    REQUIRE(fired == sg.magazine);
    for (int t = 0; t < sg.fireInterval; ++t) step(w, WeaponType::Shotgun, false);

    // Pull the trigger on empty: reload starts.
    step(w, WeaponType::Shotgun, true);
    REQUIRE(count(w, EventType::ReloadStarted) == 1);
    CHECK(me(w).reloadEmpty);

    int shells = 0, pumped = 0, ticks = 0;
    std::int32_t magAtPump = -1;
    while (me(w).mag() < sg.magazine && ticks < 2000) {
        step(w, WeaponType::Shotgun, false);
        ++ticks;
        shells += count(w, EventType::ShellLoaded);
        if (shells == 0) CHECK(me(w).mag() <= 1); // nothing reaches the tube before the port load
        if (count(w, EventType::ReloadFinished) > 0) {
            ++pumped;
            magAtPump = me(w).mag();
        }
    }
    CHECK(shells == sg.magazine - 1); // the first shell goes in through the port, not the tube
    CHECK(pumped == 1);
    CHECK(magAtPump == 1);
    CHECK_FALSE(me(w).reloadEmpty);
    // The port load, then one shell per remaining round (the trigger-pull tick only arms it).
    CHECK(ticks == sg.emptyReloadTicks + (sg.magazine - 1) * sg.shellTicks);
    step(w, WeaponType::Shotgun, false);
    CHECK(me(w).reloadTicks == 0); // tube full: done, no extra shell
    CHECK(me(w).mag() == sg.magazine);
}

TEST_CASE("Weapons: firing interrupts a shell reload when a round is chambered") {
    World w = makeWorld();
    const WeaponDef& sg = weaponDef(WeaponType::Shotgun);
    for (int t = 0; t < 40; ++t) step(w, WeaponType::Shotgun, false);
    // Two shots, so the tube can't refill before the next shot is allowed.
    int fired = 0;
    for (int t = 0; t < 200 && fired < 2; ++t) fired += step(w, WeaponType::Shotgun, t % 2 == 0);
    REQUIRE(me(w).mag() == sg.magazine - 2);
    step(w, WeaponType::Shotgun, false, true); // reload during the cooldown
    REQUIRE(me(w).reloadTicks > 0);

    // Pulling during the fire cooldown must not throw the reload away.
    step(w, WeaponType::Shotgun, true);
    CHECK(me(w).reloadTicks > 0);

    int shells = 0, shots = 0;
    for (int t = 0; t < 200 && shots == 0; ++t) {
        shots += step(w, WeaponType::Shotgun, t % 2 == 0);
        shells += count(w, EventType::ShellLoaded);
    }
    CHECK(shots == 1);
    CHECK(me(w).reloadTicks == 0); // the reload stopped part-way
    REQUIRE(shells >= 1);
    CHECK(shells < 2);
    // The shell loaded before the interrupt was kept: 5 + 1 - 1.
    CHECK(me(w).mag() == sg.magazine - 2 + shells - 1);
}

TEST_CASE("Weapons: a point-blank shotgun blast lands every pellet on a player") {
    MatchRules r;
    r.mode = GameMode::Deathmatch;
    r.spawnProtectTicks = 0;
    Tilemap m = boxMap();
    m.addPlayerSpawn({100.0f, 160.0f});
    m.addPlayerSpawn({130.0f, 160.0f});
    World w{4, r};
    w.setMap(std::move(m));
    w.addPlayer();
    w.addPlayer();
    REQUIRE(std::abs(w.players()[0].pos.x - w.players()[1].pos.x) == doctest::Approx(30.0f));

    const WeaponDef& sg = weaponDef(WeaponType::Shotgun);
    std::array<PlayerInput, 2> in{};
    in[0].weapon = static_cast<std::uint8_t>(WeaponType::Shotgun);
    const Vec2 d = w.players()[1].pos - w.players()[0].pos;
    in[0].aimAngle = std::atan2(d.y, d.x);
    for (int t = 0; t < sg.drawTicks; ++t) w.step(in);
    in[0].set(InputButton::Fire);
    int hits = 0;
    for (int t = 0; t < 10; ++t) {
        w.step(in);
        in[0].buttons = 0;
        hits += count(w, EventType::PlayerHurt) + count(w, EventType::PlayerKilled);
    }
    // Invulnerability frames used to swallow all but the first pellet.
    CHECK(hits >= sg.pellets - 1);
    CHECK_FALSE(w.players()[1].alive);
}

TEST_CASE("Weapons: prediction matches the World through switches, semi-auto, pump and shell reloads") {
    World w = makeWorld();
    Player predicted = me(w);
    for (int t = 0; t < 900; ++t) {
        // Cycle the guns every 150 ticks, fire in irregular bursts, reload now and then.
        const auto weapon = static_cast<WeaponType>(static_cast<std::size_t>(t / 150) % kWeaponCount);
        PlayerInput in = input(w, weapon, t % 11 < 6, t % 97 == 50);
        if (t % 23 < 2) in.set(InputButton::Melee);
        in.moveX = (t / 40) % 2 ? 1.0f : -1.0f;
        in.aimAngle += static_cast<float>(t % 30) * 0.01f;

        PlayerSimOutput out;
        predicted.prevPos = predicted.pos;
        simulatePlayer(predicted, in, w.tick(), w.matchSeed(), w.map(), w.playerTuning(), out);
        const std::array inputs{in};
        w.step(inputs);

        const Player& real = me(w);
        CHECK(out.fired == (count(w, EventType::Shot) == 1));
        if (out.fired) {
            // The predicted pellets fly exactly where the server's do.
            std::size_t matched = 0;
            for (std::uint8_t i = 0; i < out.shot.pellets; ++i) {
                const Vec2 want = fromAngle(out.shot.pelletAngles[i]);
                bool found = false;
                for (const Projectile& p : w.projectiles())
                    found |= std::abs(normalizeOrZero(p.vel).x - want.x) < 1e-5f &&
                             std::abs(normalizeOrZero(p.vel).y - want.y) < 1e-5f;
                matched += found;
            }
            CHECK(matched >= out.shot.pellets);
        }
        REQUIRE(predicted.pos == real.pos);
        REQUIRE(predicted.weapon == real.weapon);
        REQUIRE(predicted.ammo == real.ammo);
        REQUIRE(predicted.switchTicks == real.switchTicks);
        REQUIRE(predicted.reloadTicks == real.reloadTicks);
        REQUIRE(predicted.reloadTotal == real.reloadTotal);
        REQUIRE(predicted.reloadEmpty == real.reloadEmpty);
        REQUIRE(predicted.triggerReleased == real.triggerReleased);
        REQUIRE(predicted.fireCooldown == real.fireCooldown);
        REQUIRE(predicted.stowedCooldown == real.stowedCooldown);
        REQUIRE(predicted.unpumpedMask == real.unpumpedMask);
        REQUIRE(predicted.meleeCooldown == real.meleeCooldown);
        REQUIRE(predicted.meleeReleased == real.meleeReleased);
        REQUIRE(predicted.bloom == real.bloom);
        CHECK(out.melee == (count(w, EventType::Melee) == 1));
    }
}

// ---- melee ---------------------------------------------------------------------

namespace {

// Steps with the melee button held (or not); returns the number of Melee events.
int meleeStep(World& w, bool melee, Vec2 aimAt) {
    PlayerInput in = input(w, me(w).weapon, false);
    const Vec2 d = aimAt - me(w).pos;
    in.aimAngle = std::atan2(d.y, d.x);
    if (melee) in.set(InputButton::Melee);
    const std::array inputs{in};
    w.step(inputs);
    return count(w, EventType::Melee);
}

const Enemy& firstEnemy(const World& w) {
    for (const Enemy& e : w.enemies())
        if (e.alive) return e;
    return w.enemies().front();
}

} // namespace

TEST_CASE("Melee: a strike hits an enemy in reach and in front, nothing behind or too far") {
    SUBCASE("in front, in reach") {
        World w = makeWorld();
        const Vec2 at = me(w).pos + Vec2{14.0f, 0.0f};
        w.spawnEnemy(EnemyType::Heavy, at, 0.0f);
        const std::int32_t hp = firstEnemy(w).hp;
        CHECK(meleeStep(w, true, at) == 1);
        CHECK(count(w, EventType::MeleeHit) == 1);
        CHECK(firstEnemy(w).hp == hp - kMelee.damage);
    }
    SUBCASE("slightly off the aim, inside the arc") {
        World w = makeWorld();
        const Vec2 at = me(w).pos + Vec2{12.0f, 7.0f};
        w.spawnEnemy(EnemyType::Heavy, at, 0.0f);
        const std::int32_t hp = firstEnemy(w).hp;
        meleeStep(w, true, me(w).pos + Vec2{20.0f, 0.0f});
        CHECK(firstEnemy(w).hp == hp - kMelee.damage);
    }
    SUBCASE("behind") {
        World w = makeWorld();
        const Vec2 at = me(w).pos + Vec2{-14.0f, 0.0f};
        w.spawnEnemy(EnemyType::Heavy, at, 0.0f);
        const std::int32_t hp = firstEnemy(w).hp;
        CHECK(meleeStep(w, true, me(w).pos + Vec2{20.0f, 0.0f}) == 1); // the swing still happens
        CHECK(count(w, EventType::MeleeHit) == 0);
        CHECK(firstEnemy(w).hp == hp);
    }
    SUBCASE("out of reach") {
        World w = makeWorld();
        const Vec2 at = me(w).pos + Vec2{40.0f, 0.0f};
        w.spawnEnemy(EnemyType::Heavy, at, 0.0f);
        const std::int32_t hp = firstEnemy(w).hp;
        meleeStep(w, true, at);
        CHECK(count(w, EventType::MeleeHit) == 0);
        CHECK(firstEnemy(w).hp == hp);
    }
}

TEST_CASE("Melee: one strike per press, then a cooldown; the gun waits for the recovery") {
    World w = makeWorld();
    const Vec2 aim = me(w).pos + Vec2{20.0f, 0.0f};
    for (int t = 0; t < weaponDef(me(w).weapon).drawTicks + 1; ++t) meleeStep(w, false, aim);
    int strikes = 0;
    for (int t = 0; t < 20; ++t) strikes += meleeStep(w, true, aim); // held down
    CHECK(strikes == 1);
    CHECK(me(w).fireCooldown == 0); // recovery (14) is over after 20 ticks
    meleeStep(w, false, aim);
    CHECK(meleeStep(w, true, aim) == 0); // released, but still cooling down
    for (int t = 0; t < kMelee.cooldown; ++t) meleeStep(w, false, aim);
    CHECK(meleeStep(w, true, aim) == 1);
    CHECK(me(w).fireCooldown == kMelee.recovery);
    CHECK(step(w, me(w).weapon, true) == 0); // can't fire straight after a strike
}

TEST_CASE("Melee: works with an empty gun and no spare ammo, and cancels a reload") {
    Tilemap map = boxMap();
    const PlayerTuning tuning{};
    Player p{};
    p.active = p.alive = true;
    p.pos = {80.0f, 160.0f};
    p.weapon = WeaponType::Pistol;
    p.ownedMask = static_cast<std::uint8_t>(1u << static_cast<unsigned>(WeaponType::Pistol));
    p.reserve.fill(0);
    p.ammo.fill(0);

    PlayerInput in{};
    in.weapon = static_cast<std::uint8_t>(WeaponType::Pistol);
    in.set(InputButton::Fire);
    PlayerSimOutput dry;
    simulatePlayer(p, in, 1, 7, map, tuning, dry);
    CHECK_FALSE(dry.fired);

    in.buttons = 0;
    in.set(InputButton::Melee);
    PlayerSimOutput out;
    simulatePlayer(p, in, 2, 7, map, tuning, out);
    CHECK(out.melee);

    // Mid-reload: the strike drops it.
    p.ammo.fill(3);
    p.reserve.fill(50);
    p.meleeCooldown = 0;
    p.meleeReleased = true;
    in.buttons = 0;
    in.set(InputButton::Reload);
    PlayerSimOutput reload;
    simulatePlayer(p, in, 3, 7, map, tuning, reload);
    REQUIRE(p.reloadTicks > 0);
    in.buttons = 0;
    in.set(InputButton::Melee);
    PlayerSimOutput strike;
    simulatePlayer(p, in, 4, 7, map, tuning, strike);
    CHECK(strike.melee);
    CHECK(p.reloadTicks == 0);
    CHECK(p.mag() == 3);
}

TEST_CASE("Melee: in deathmatch a strike hits another player (lag-compensated) and counts the kill") {
    MatchRules r;
    r.mode = GameMode::Deathmatch;
    r.spawnProtectTicks = 0;
    Tilemap m = boxMap();
    m.addPlayerSpawn({100.0f, 160.0f});
    m.addPlayerSpawn({114.0f, 160.0f});
    World w{4, r};
    w.setMap(std::move(m));
    w.addPlayer();
    w.addPlayer();
    REQUIRE(std::abs(w.players()[0].pos.x - w.players()[1].pos.x) == doctest::Approx(14.0f));

    std::array<PlayerInput, 2> in{};
    const Vec2 d = w.players()[1].pos - w.players()[0].pos;
    in[0].aimAngle = std::atan2(d.y, d.x); // facing the other player
    int strikes = 0;
    for (int t = 0; t < 400 && w.players()[1].alive; ++t) {
        // Follow up: each blow knocks the victim back.
        const Vec2 gap = w.players()[1].pos - w.players()[0].pos;
        in[0].aimAngle = std::atan2(gap.y, gap.x);
        in[0].moveX = std::abs(gap.x) > 12.0f ? std::copysign(1.0f, gap.x) : 0.0f;
        in[0].buttons = t % 2 == 0 ? static_cast<std::uint8_t>(InputButton::Melee) : 0;
        in[0].tick = in[1].tick = w.tick();
        in[0].viewTick = w.tick() > 4 ? w.tick() - 4 : 0; // looking at a slightly old state
        w.step(in);
        strikes += count(w, EventType::MeleeHit);
    }
    CHECK_FALSE(w.players()[1].alive);
    CHECK(strikes == (100 + kMelee.damage - 1) / kMelee.damage);
    CHECK(w.players()[0].kills == 1);
}

// ---- client: mouse wheel -> weapon step ----------------------------------------
#include "weapon_wheel.hpp"

TEST_CASE("Weapon wheel: one step per wheel event, however many notches it reports") {
    CHECK(weaponStepFromWheel(0) == 0);
    CHECK(weaponStepFromWheel(-1) == +1); // down = next
    CHECK(weaponStepFromWheel(1) == -1);
    CHECK(weaponStepFromWheel(-5) == +1); // macOS acceleration: a fast spin is still one step
    CHECK(weaponStepFromWheel(4) == -1);
}
