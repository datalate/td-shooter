// Item pickups: applyPickup rules, World collection / respawn / priority, the
// mission one-time rule, the Deathmatch start loadout, and Tiled parsing.

#include "core/mission.hpp"
#include "core/pickups.hpp"
#include "core/world.hpp"
#include "mapio/tiled.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <string>

using namespace td;

namespace {

constexpr Vec2 kSpawnA{100.0f, 160.0f};
constexpr Vec2 kSpawnB{500.0f, 160.0f};
constexpr Vec2 kRight{24.0f, 0.0f}; // pickups placed this far right of a spawn

Tilemap boxMap(std::initializer_list<Vec2> spawns = {kSpawnA, kSpawnB}) {
    Tilemap m(40, 20, Tile::Floor);
    for (int x = 0; x < 40; ++x) {
        m.set(x, 0, Tile::Wall);
        m.set(x, 19, Tile::Wall);
    }
    for (int y = 0; y < 20; ++y) {
        m.set(0, y, Tile::Wall);
        m.set(39, y, Tile::Wall);
    }
    m.setSpawnPoint(*spawns.begin());
    for (const Vec2 s : spawns) m.addPlayerSpawn(s);
    return m;
}

MatchRules dmRules() {
    MatchRules r;
    r.mode = GameMode::Deathmatch;
    r.spawnProtectTicks = 0;
    return r;
}

int countEvents(const World& w, EventType t) {
    int n = 0;
    for (const Event& e : w.events()) n += e.type == t;
    return n;
}

// Steps with every player walking `dir` (+1 right, -1 left, 0 idle).
void walk(World& w, float dir, int ticks = 1) {
    for (int t = 0; t < ticks; ++t) {
        std::array<PlayerInput, 2> in{};
        for (std::size_t i = 0; i < in.size() && i < w.players().size(); ++i) {
            in[i].tick = w.tick();
            in[i].moveX = dir;
            in[i].weapon = static_cast<std::uint8_t>(w.players()[i].weapon);
        }
        w.step(std::span(in.data(), std::min(in.size(), w.players().size())));
    }
}

// Walks right until slot 0 picks something up; returns the ticks it took (-1 = never).
int walkUntilPickup(World& w, int budget = 120) {
    for (int t = 0; t < budget; ++t) {
        walk(w, 1.0f);
        if (countEvents(w, EventType::PickedUp) > 0) return t;
    }
    return -1;
}

Player limitedPlayer() {
    Player p;
    p.ownedMask = kDeathmatchStartOwned;
    p.reserve = kDeathmatchStartReserve;
    p.ammo = {0, 17, 0};
    p.weapon = WeaponType::Pistol;
    return p;
}

std::size_t ai(AmmoType a) { return static_cast<std::size_t>(a); }
std::size_t wi(WeaponType w) { return static_cast<std::size_t>(w); }

} // namespace

// ---- applyPickup ------------------------------------------------------------------

TEST_CASE("applyPickup: an unowned gun comes loaded with a spare magazine; an owned one gives a magazine") {
    Player p = limitedPlayer();
    REQUIRE_FALSE(p.owns(WeaponType::AssaultRifle));
    CHECK(applyPickup(p, PickupType::M4));
    CHECK(p.owns(WeaponType::AssaultRifle));
    CHECK(p.ammo[wi(WeaponType::AssaultRifle)] == weaponDef(WeaponType::AssaultRifle).magazine);
    const std::int32_t mag = weaponDef(WeaponType::AssaultRifle).magazine;
    CHECK(p.reserve[ai(AmmoType::Rifle556)] == mag);
    CHECK(p.weapon == WeaponType::Pistol); // no auto-switch (the input carries the weapon)

    CHECK(applyPickup(p, PickupType::M4));
    CHECK(p.reserve[ai(AmmoType::Rifle556)] == 2 * mag);

    // A new gun is taken even when its ammo is already full (the gun is the point).
    p.reserve[ai(AmmoType::Shell12ga)] = maxReserve(AmmoType::Shell12ga);
    CHECK(applyPickup(p, PickupType::M870));
    CHECK(p.owns(WeaponType::Shotgun));
    CHECK(p.reserve[ai(AmmoType::Shell12ga)] == maxReserve(AmmoType::Shell12ga));
}

TEST_CASE("applyPickup: the Uzi comes loaded with a spare 9 mm magazine, shared with the Glock") {
    Player p = limitedPlayer();
    const std::int32_t before = p.reserve[ai(AmmoType::Pistol9mm)];
    REQUIRE_FALSE(p.owns(WeaponType::Smg));
    CHECK(applyPickup(p, PickupType::Uzi));
    CHECK(p.owns(WeaponType::Smg));
    CHECK(p.ammo[wi(WeaponType::Smg)] == weaponDef(WeaponType::Smg).magazine);
    CHECK(p.reserve[ai(AmmoType::Pistol9mm)] == before + weaponDef(WeaponType::Smg).magazine);
}

TEST_CASE("applyPickup: ammo is clamped to the cap; full or infinite reserve takes nothing") {
    Player p = limitedPlayer();
    const std::int32_t cap = maxReserve(AmmoType::Pistol9mm);
    CHECK(applyPickup(p, PickupType::Ammo9mm));
    CHECK(p.reserve[ai(AmmoType::Pistol9mm)] == kDeathmatchStartReserve[ai(AmmoType::Pistol9mm)] +
                                                    pickupDef(PickupType::Ammo9mm).amount);
    p.reserve[ai(AmmoType::Pistol9mm)] = cap - 1;
    CHECK(applyPickup(p, PickupType::Ammo9mm));
    CHECK(p.reserve[ai(AmmoType::Pistol9mm)] == cap);
    CHECK_FALSE(applyPickup(p, PickupType::Ammo9mm));
    CHECK_FALSE(applyPickup(p, PickupType::Glock)); // owned and its ammo is full

    Player inf; // Waves/DM-without-pickups default: everything owned, infinite reserve
    CHECK_FALSE(applyPickup(inf, PickupType::Ammo556));
    CHECK_FALSE(applyPickup(inf, PickupType::M870));
}

TEST_CASE("applyPickup: a medkit overheals up to 200 (or maxHp if higher) and is left at the cap") {
    const std::int32_t heal = pickupDef(PickupType::Medkit).amount;
    Player p;
    p.maxHp = 100;
    p.hp = 30;
    CHECK(applyPickup(p, PickupType::Medkit));
    CHECK(p.hp == 30 + heal);
    p.hp = 100;
    CHECK(applyPickup(p, PickupType::Medkit));
    CHECK(p.hp == 100 + heal);
    p.hp = kMedkitHpCap - 10;
    CHECK(applyPickup(p, PickupType::Medkit));
    CHECK(p.hp == kMedkitHpCap);
    CHECK_FALSE(applyPickup(p, PickupType::Medkit));

    p.maxHp = p.hp = 250; // mission MaxHp upgrades past the cap: heals to maxHp only
    CHECK_FALSE(applyPickup(p, PickupType::Medkit));
    p.hp = 240;
    CHECK(applyPickup(p, PickupType::Medkit));
    CHECK(p.hp == 250);
}

TEST_CASE("applyPickup: a vest gives full armor, tops up a damaged one and is left when full") {
    Player p;
    CHECK(p.armor == 0);
    CHECK(applyPickup(p, PickupType::Armor));
    CHECK(p.armor == kMaxArmor);
    CHECK_FALSE(applyPickup(p, PickupType::Armor));
    CHECK(p.armor == kMaxArmor);
    p.armor = 30;
    CHECK(applyPickup(p, PickupType::Armor));
    CHECK(p.armor == kMaxArmor);
}

TEST_CASE("Armor absorbs 3/5 of each hit (rounded) while it lasts") {
    CHECK(absorbedByArmor(0, 30) == 0);
    CHECK(absorbedByArmor(100, 0) == 0);
    CHECK(absorbedByArmor(100, 30) == 18);
    CHECK(absorbedByArmor(100, 22) == 13); // 13.2
    CHECK(absorbedByArmor(100, 9) == 5);   // 5.4
    CHECK(absorbedByArmor(100, 1) == 1);   // 0.6 rounds up
    CHECK(absorbedByArmor(4, 30) == 4);    // a worn-out vest passes the rest through
}

TEST_CASE("Pickup keys round-trip and every pickup has a label") {
    for (std::size_t i = 0; i < kPickupTypeCount; ++i) {
        const auto t = static_cast<PickupType>(i);
        CHECK(mapio::pickupTypeFromKey(pickupDef(t).key) == t);
        CHECK(std::string(pickupDef(t).label).size() > 0);
    }
    CHECK_FALSE(mapio::pickupTypeFromKey("bazooka").has_value());
}

// ---- World --------------------------------------------------------------------------

TEST_CASE("Deathmatch: maps with pickups start players on a Glock; maps without keep every gun") {
    {
        World w(5, dmRules());
        Tilemap m = boxMap();
        m.addPickup({PickupType::M4, kSpawnA + kRight});
        w.setMap(std::move(m));
        REQUIRE(w.addPlayer().valid());
        const Player& p = w.players()[0];
        CHECK(p.ownedMask == kDeathmatchStartOwned);
        CHECK(p.reserve == kDeathmatchStartReserve);
        CHECK(p.weapon == WeaponType::Pistol);
        CHECK(p.mag() == weaponDef(WeaponType::Pistol).magazine);
    }
    {
        World w(5, dmRules());
        w.setMap(boxMap());
        REQUIRE(w.addPlayer().valid());
        const Player& p = w.players()[0];
        CHECK(p.ownedMask == kAllWeapons);
        CHECK(p.reserve[ai(AmmoType::Rifle556)] < 0);
    }
}

TEST_CASE("Deathmatch: walking over a pickup takes it; it respawns after its timer") {
    World w(5, dmRules());
    Tilemap m = boxMap();
    m.addPickup({PickupType::M4, kSpawnA + kRight});
    w.setMap(std::move(m));
    REQUIRE(w.addPlayer().valid());
    REQUIRE(w.players()[0].pos.x == doctest::Approx(kSpawnA.x));
    CHECK(w.pickupMask() == 1u);

    REQUIRE(walkUntilPickup(w) >= 0);
    const Event* ev = nullptr;
    for (const Event& e : w.events())
        if (e.type == EventType::PickedUp) ev = &e;
    REQUIRE(ev != nullptr);
    CHECK(ev->entity.index == 0);
    CHECK(ev->source == 0);
    CHECK(ev->value == static_cast<std::int32_t>(PickupType::M4));
    CHECK(ev->pos.x == doctest::Approx(kSpawnA.x + kRight.x));
    CHECK(w.players()[0].owns(WeaponType::AssaultRifle));
    CHECK(w.pickupMask() == 0u);

    // Stand on it: it comes back after exactly respawnTicks, then is taken again
    // (an owned M4 gives a magazine of spare 5.56).
    const int respawn = pickupDef(PickupType::M4).respawnTicks;
    walk(w, 0.0f, respawn - 1);
    CHECK(w.pickupMask() == 0u);
    walk(w, 0.0f);
    CHECK(w.pickupMask() == 1u);
    walk(w, 0.0f);
    CHECK(countEvents(w, EventType::PickedUp) == 1);
    CHECK(w.players()[0].reserve[ai(AmmoType::Rifle556)] == 2 * weaponDef(WeaponType::AssaultRifle).magazine);
}

TEST_CASE("Deathmatch: a vest pickup gives armor and respawns on its own timer") {
    World w(5, dmRules());
    Tilemap m = boxMap();
    m.addPickup({PickupType::Armor, kSpawnA + kRight});
    w.setMap(std::move(m));
    REQUIRE(w.addPlayer().valid());
    CHECK(w.players()[0].armor == 0);
    REQUIRE(walkUntilPickup(w) >= 0);
    CHECK(w.players()[0].armor == kMaxArmor);
    bool sawArmor = false;
    for (const Event& e : w.events())
        sawArmor |= e.type == EventType::PickedUp && e.value == static_cast<std::int32_t>(PickupType::Armor);
    CHECK(sawArmor);
    // Standing on it with a full vest: it comes back but stays there.
    walk(w, 0.0f, pickupDef(PickupType::Armor).respawnTicks + 2);
    CHECK(w.pickupMask() == 1u);
    CHECK(w.players()[0].armor == kMaxArmor);
}

TEST_CASE("Deathmatch: the lowest slot wins a tie (useless ones are covered by applyPickup)") {
    World w(5, dmRules());
    Tilemap m = boxMap({kSpawnA, kSpawnA}); // both players spawn on the same point
    m.addPickup({PickupType::M870, kSpawnA});
    m.addPickup({PickupType::Medkit, kSpawnA});
    m.addPickup({PickupType::Glock, kSpawnA}); // both own it, but it gives 9 mm spares
    w.setMap(std::move(m));
    REQUIRE(w.addPlayer().index == 0);
    REQUIRE(w.addPlayer().index == 1);
    REQUIRE(w.players()[1].pos.x == doctest::Approx(kSpawnA.x));
    walk(w, 0.0f);
    CHECK(countEvents(w, EventType::PickedUp) == 3); // all to slot 0 (the medkit overheals)
    CHECK(w.players()[0].owns(WeaponType::Shotgun));
    CHECK_FALSE(w.players()[1].owns(WeaponType::Shotgun));
    CHECK(w.players()[0].hp == 100 + pickupDef(PickupType::Medkit).amount);
    CHECK(w.players()[1].hp == 100);
    CHECK(w.pickupMask() == 0u);
}

TEST_CASE("Waves: pickups are disabled") {
    World w(5, MatchRules{});
    Tilemap m = boxMap();
    m.addPickup({PickupType::Medkit, kSpawnA});
    w.setMap(std::move(m));
    REQUIRE(w.addPlayer().valid());
    walk(w, 0.0f, 3);
    CHECK(w.pickupMask() == 0u);
    CHECK(countEvents(w, EventType::PickedUp) == 0);
}

TEST_CASE("Mission: pickups are one-time; a restart puts them back") {
    MissionDef def;
    def.id = "test";
    def.startHp = 5000;
    StageDef s;
    s.name = "ONE";
    s.map = boxMap({kSpawnA});
    s.map.addPickup({PickupType::Ammo9mm, kSpawnA + kRight});
    s.placed.push_back({EnemyType::Grunt, {560.0f, 280.0f}, 0.0f}); // far away, keeps the stage going
    def.stages.push_back(std::move(s));

    MatchRules rules;
    rules.mode = GameMode::Mission;
    World w(3, rules);
    w.setMission(std::move(def));
    REQUIRE(w.addPlayer().valid());
    CHECK(w.pickupMask() == 1u); // visible in the shop, but nobody is there to take it
    REQUIRE(w.startStage());
    REQUIRE(walkUntilPickup(w) >= 0);
    CHECK(w.players()[0].reserve[ai(AmmoType::Pistol9mm)] ==
          34 + pickupDef(PickupType::Ammo9mm).amount);
    walk(w, -1.0f, 30);
    walk(w, 0.0f, pickupDef(PickupType::Ammo9mm).respawnTicks + 30);
    REQUIRE(w.matchPhase() == MatchPhase::Playing);
    CHECK(w.pickupMask() == 0u);

    w.restartMission();
    CHECK(w.pickupMask() == 1u);
}

TEST_CASE("Mission: random pickups are reproducible from the seed, on reachable floor, apart from the rest") {
    // Box map with a walled-off pocket on the right (x >= 30): never a target.
    Tilemap map = boxMap({kSpawnA});
    for (int y = 1; y < 19; ++y) map.set(30, y, Tile::Wall);
    map.addPickup({PickupType::Ammo9mm, {200.0f, 100.0f}});
    StageDef stage;
    stage.map = map;
    stage.randomPickups = {{PickupType::Medkit, 3}, {PickupType::Ammo556, 2}};

    Tilemap a = map;
    placeRandomPickups(a, stage, 1234, 2);
    REQUIRE(a.pickups().size() == 6);
    CHECK(a.pickups()[0].type == PickupType::Ammo9mm); // fixed ones stay first
    for (std::size_t i = 1; i < 6; ++i) {
        const PickupSpawn& p = a.pickups()[i];
        CHECK(p.type == (i <= 3 ? PickupType::Medkit : PickupType::Ammo556));
        const int tx = static_cast<int>(p.pos.x / kTileSize);
        const int ty = static_cast<int>(p.pos.y / kTileSize);
        CHECK_FALSE(a.solid(tx, ty));
        CHECK(tx < 30); // reachable side only
        CHECK(length(p.pos - kSpawnA) >= 3.0f * kTileSize);
        for (std::size_t j = 0; j < i; ++j) {
            const Vec2 d = p.pos - a.pickups()[j].pos;
            CHECK(std::max(std::fabs(d.x), std::fabs(d.y)) >= 3.0f * kTileSize);
        }
    }

    // Same inputs, same spots (the client relies on this); another seed or stage moves them.
    Tilemap again = map;
    placeRandomPickups(again, stage, 1234, 2);
    Tilemap otherSeed = map;
    placeRandomPickups(otherSeed, stage, 4321, 2);
    Tilemap otherStage = map;
    placeRandomPickups(otherStage, stage, 1234, 3);
    bool seedMoved = false, stageMoved = false;
    for (std::size_t i = 0; i < 6; ++i) {
        CHECK(again.pickups()[i].pos == a.pickups()[i].pos);
        seedMoved |= otherSeed.pickups()[i].pos != a.pickups()[i].pos;
        stageMoved |= otherStage.pickups()[i].pos != a.pickups()[i].pos;
    }
    CHECK(seedMoved);
    CHECK(stageMoved);
}

TEST_CASE("Mission: the World places random pickups at stage load, the same way on a restart") {
    MissionDef def;
    def.id = "test";
    StageDef s;
    s.name = "ONE";
    s.map = boxMap({kSpawnA});
    s.map.addPickup({PickupType::Ammo9mm, kSpawnA + kRight});
    s.randomPickups = {{PickupType::Medkit, 2}};
    s.placed.push_back({EnemyType::Grunt, {560.0f, 280.0f}, 0.0f});
    def.stages.push_back(s);

    MatchRules rules;
    rules.mode = GameMode::Mission;
    World w(99, rules);
    w.setMission(std::move(def));
    REQUIRE(w.addPlayer().valid());

    // What the client computes from the Welcome's match seed.
    Tilemap expected = s.map;
    placeRandomPickups(expected, s, w.matchSeed(), 0);
    REQUIRE(w.map().pickups().size() == 3);
    CHECK(w.pickupMask() == 0b111u);
    for (std::size_t i = 0; i < 3; ++i) CHECK(w.map().pickups()[i].pos == expected.pickups()[i].pos);

    w.restartMission();
    REQUIRE(w.map().pickups().size() == 3); // not appended twice
    for (std::size_t i = 0; i < 3; ++i) CHECK(w.map().pickups()[i].pos == expected.pickups()[i].pos);
}

TEST_CASE("Pickups: same seed and inputs give identical state hashes") {
    auto run = [] {
        World w(9, dmRules());
        Tilemap m = boxMap();
        m.addPickup({PickupType::M4, kSpawnA + kRight});
        m.addPickup({PickupType::Ammo12ga, kSpawnB + kRight});
        w.setMap(std::move(m));
        REQUIRE(w.addPlayer().valid());
        REQUIRE(w.addPlayer().valid());
        walk(w, 1.0f, 60);
        walk(w, 0.0f, 100);
        return w.stateHash();
    };
    const std::uint64_t a = run();
    CHECK(a == run());
}

// ---- Tiled ----------------------------------------------------------------------------

namespace {

std::string pickupMapJson(const std::string& objects) {
    return R"({"orientation":"orthogonal","width":4,"height":3,"tilewidth":16,"tileheight":16,
      "tilesets":[{"firstgid":1,"columns":8,
                   "tiles":[{"id":2,"properties":[{"name":"solid","type":"bool","value":true}]}]}],
      "layers":[
        {"type":"tilelayer","name":"ground","width":4,"height":3,"data":[1,1,1,1, 1,1,1,1, 1,1,1,1]},
        {"type":"tilelayer","name":"walls","width":4,"height":3,"data":[3,3,3,3, 0,0,0,0, 3,3,3,3]},
        {"type":"objectgroup","name":"spawns","objects":[
          {"type":"player_spawn","point":true,"x":8,"y":24})" +
           objects + "]}]}";
}

std::string pickupObject(const char* item, float x, float y) {
    return std::format(R"(,{{"type":"pickup","point":true,"x":{},"y":{},
      "properties":[{{"name":"item","type":"string","value":"{}"}}]}})",
                       x, y, item);
}

} // namespace

TEST_CASE("Tiled map: pickup objects are parsed and change the content hash") {
    auto plain = mapio::parseTiledMap(pickupMapJson(""));
    REQUIRE(plain.has_value());
    CHECK(plain->tilemap.pickups().empty());

    auto with = mapio::parseTiledMap(pickupMapJson(pickupObject("medkit", 24, 24) + pickupObject("ammo_12ga", 40, 24)));
    REQUIRE_MESSAGE(with.has_value(), (with ? std::string{} : with.error()));
    const auto pickups = with->tilemap.pickups();
    REQUIRE(pickups.size() == 2);
    CHECK(pickups[0].type == PickupType::Medkit);
    CHECK(pickups[0].pos.x == doctest::Approx(24.0f));
    CHECK(pickups[1].type == PickupType::Ammo12ga);
    CHECK(with->tilemap.contentHash() != plain->tilemap.contentHash());

    auto moved = mapio::parseTiledMap(pickupMapJson(pickupObject("medkit", 25, 24) + pickupObject("ammo_12ga", 40, 24)));
    REQUIRE(moved.has_value());
    CHECK(moved->tilemap.contentHash() != with->tilemap.contentHash());
}

TEST_CASE("Tiled map: bad pickups are rejected") {
    CHECK_FALSE(mapio::parseTiledMap(pickupMapJson(pickupObject("bazooka", 24, 24))).has_value());
    CHECK_FALSE(mapio::parseTiledMap(pickupMapJson(pickupObject("medkit", 24, 8))).has_value()); // in a wall
    CHECK_FALSE(mapio::parseTiledMap(pickupMapJson(
                    R"(,{"type":"pickup","point":true,"x":24,"y":24})")).has_value()); // no item
    std::string many;
    for (std::size_t i = 0; i <= kMaxPickups; ++i) many += pickupObject("medkit", 24, 24);
    CHECK_FALSE(mapio::parseTiledMap(pickupMapJson(many)).has_value());
    many.clear();
    for (std::size_t i = 0; i < kMaxPickups; ++i) many += pickupObject("medkit", 24, 24);
    CHECK(mapio::parseTiledMap(pickupMapJson(many)).has_value());
}

TEST_CASE("Shipped arena has deathmatch pickups of every kind but the starting Glock") {
    auto result = mapio::loadTiledMapFile(TD_SOURCE_ASSET_DIR "/maps/arena.tmj");
    REQUIRE(result.has_value());
    std::array<int, kPickupTypeCount> count{};
    for (const PickupSpawn& p : result->tilemap.pickups()) ++count[static_cast<std::size_t>(p.type)];
    for (std::size_t i = 0; i < kPickupTypeCount; ++i) {
        INFO(pickupDef(static_cast<PickupType>(i)).key);
        if (static_cast<PickupType>(i) != PickupType::Glock) CHECK(count[i] > 0);
    }
    CHECK(count[static_cast<std::size_t>(PickupType::Armor)] == 1); // a single vest to fight over
}
