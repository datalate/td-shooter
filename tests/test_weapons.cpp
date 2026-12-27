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
        REQUIRE(predicted.bloom == real.bloom);
    }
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
