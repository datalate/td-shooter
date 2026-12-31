// Mission mode: mission list parsing, stage maps with placed enemies, the stage
// flow in the World (shop -> playing -> cleared -> next shop -> complete), the
// shop rules, limited ammo, bounties and determinism.

#include "core/mission.hpp"
#include "core/player_sim.hpp"
#include "core/world.hpp"
#include "mapio/mission.hpp"
#include "mapio/tiled.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <limits>
#include <sstream>
#include <string>

using namespace td;

namespace {

constexpr Vec2 kSpawn{56.0f, 168.0f}; // tile (3, 10)

Tilemap boxMap(int w = 40, int h = 20) {
    Tilemap m(w, h, Tile::Floor);
    for (int x = 0; x < w; ++x) {
        m.set(x, 0, Tile::Wall);
        m.set(x, h - 1, Tile::Wall);
    }
    for (int y = 0; y < h; ++y) {
        m.set(0, y, Tile::Wall);
        m.set(w - 1, y, Tile::Wall);
    }
    m.setSpawnPoint(kSpawn);
    m.addPlayerSpawn(kSpawn);
    return m;
}

StageDef stage(std::string name, std::vector<EnemyPlacement> placed, std::vector<RandomSpawn> random = {},
               Tilemap map = boxMap()) {
    StageDef s;
    s.name = std::move(name);
    s.map = std::move(map);
    s.placed = std::move(placed);
    s.random = std::move(random);
    return s;
}

// A tough, well-armed player, so the stage-flow tests are about the flow.
MissionDef strongMission(std::vector<StageDef> stages) {
    MissionDef m;
    m.id = "test";
    m.name = "TEST";
    m.startHp = 5000;
    m.startOwned = kAllWeapons;
    m.startReserve = {maxReserve(AmmoType::Rifle556), 0, 0};
    m.stages = std::move(stages);
    return m;
}

World missionWorld(MissionDef m, std::uint64_t seed = 3) {
    MatchRules rules;
    rules.mode = GameMode::Mission;
    World w(seed, rules);
    w.setMission(std::move(m));
    REQUIRE(w.addPlayer().index == 0);
    return w;
}

int countEvents(const World& w, EventType type) {
    int n = 0;
    for (const Event& e : w.events()) n += e.type == type;
    return n;
}

// Slot 0 with the M4: aims at the nearest living enemy and holds the trigger,
// reloading when empty.
PlayerInput hunt(const World& w) {
    PlayerInput in{};
    in.tick = w.tick();
    in.weapon = static_cast<std::uint8_t>(WeaponType::AssaultRifle);
    const Player& p = w.players()[0];
    float best = std::numeric_limits<float>::max();
    for (const Enemy& e : w.enemies()) {
        if (!e.alive) continue;
        if (const float d = lengthSq(e.pos - p.pos); d < best) {
            best = d;
            in.aimAngle = std::atan2(e.pos.y - p.pos.y, e.pos.x - p.pos.x);
        }
    }
    if (best < std::numeric_limits<float>::max()) in.set(InputButton::Fire);
    if (p.mag() == 0) in.set(InputButton::Reload);
    return in;
}

// Steps until the phase changes away from Playing (or the budget runs out).
// Returns the money earned through MoneyEarned events.
std::int32_t clearStage(World& w, int budget = 6000) {
    std::int32_t earned = 0;
    for (int t = 0; t < budget && w.matchPhase() == MatchPhase::Playing; ++t) {
        const std::array in{hunt(w)};
        w.step(in);
        for (const Event& e : w.events())
            if (e.type == EventType::MoneyEarned && e.entity.index == 0) earned += e.value;
    }
    return earned;
}

void idle(World& w, int ticks) {
    for (int t = 0; t < ticks; ++t) {
        PlayerInput in{};
        in.tick = w.tick();
        in.weapon = static_cast<std::uint8_t>(w.players()[0].weapon);
        const std::array a{in};
        w.step(a);
    }
}

std::string readAsset(const std::string& relative) {
    std::ifstream f(std::string(TD_SOURCE_ASSET_DIR) + "/" + relative, std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

const char* kMissionJson = R"({ "missions": [
  { "id": "alpha", "name": "ALPHA", "description": "First.",
    "start": { "money": 100, "hp": 60, "weapons": ["glock", "m870"], "reserve": { "9mm": 17, "12ga": 7 } },
    "stages": [ { "name": "ONE", "map": "maps/a.tmj" },
                { "name": "TWO", "map": "maps/b.tmj", "random": [ { "enemy": "heavy", "count": 2 } ],
                  "random_pickups": [ { "item": "medkit", "count": 1 }, { "item": "ammo_9mm", "count": 2 } ] } ] },
  { "id": "beta", "name": "BETA", "description": "Second.",
    "stages": [ { "name": "ONLY", "map": "maps/a.tmj" } ] } ] })";

// 6x5 map, walls around, two placed enemies.
const char* kEnemyMap = R"({
  "orientation":"orthogonal","infinite":false,"width":6,"height":5,"tilewidth":16,"tileheight":16,
  "tilesets":[{"firstgid":1,"columns":8,"image":"../sprites/atlas.png",
               "tiles":[{"id":2,"properties":[{"name":"solid","type":"bool","value":true}]}]}],
  "layers":[
    {"type":"tilelayer","name":"walls","width":6,"height":5,
     "data":[3,3,3,3,3,3, 3,0,0,0,0,3, 3,0,0,0,0,3, 3,0,0,0,0,3, 3,3,3,3,3,3]},
    {"type":"objectgroup","name":"objects","objects":[
      {"type":"player_spawn","point":true,"x":24,"y":24},
      {"type":"enemy","point":true,"x":72,"y":24,
       "properties":[{"name":"enemy","type":"string","value":"shotgunner"},{"name":"facing","type":"float","value":90}]},
      {"type":"enemy","point":true,"x":72,"y":56,
       "properties":[{"name":"enemy","type":"string","value":"heavy"}]}]}
  ]})";

} // namespace

// ---- Loading ---------------------------------------------------------------------

TEST_CASE("Mission list: parses missions, defaults and stages") {
    auto list = mapio::parseMissionList(kMissionJson);
    REQUIRE_MESSAGE(list.has_value(), (list ? std::string{} : list.error()));
    REQUIRE(list->size() == 2);
    const mapio::MissionInfo& a = (*list)[0];
    CHECK(a.id == "alpha");
    CHECK(a.name == "ALPHA");
    CHECK(a.startMoney == 100);
    CHECK(a.startHp == 60);
    CHECK(a.startOwned == (weaponBit(WeaponType::Pistol) | weaponBit(WeaponType::Shotgun)));
    CHECK(a.startReserve[static_cast<std::size_t>(AmmoType::Pistol9mm)] == 17);
    CHECK(a.startReserve[static_cast<std::size_t>(AmmoType::Shell12ga)] == 7);
    REQUIRE(a.stages.size() == 2);
    CHECK(a.stages[1].map == "maps/b.tmj");
    REQUIRE(a.stages[1].random.size() == 1);
    CHECK(a.stages[1].random[0].type == EnemyType::Heavy);
    CHECK(a.stages[1].random[0].count == 2);
    CHECK(a.stages[0].randomPickups.empty());
    REQUIRE(a.stages[1].randomPickups.size() == 2);
    CHECK(a.stages[1].randomPickups[0].type == PickupType::Medkit);
    CHECK(a.stages[1].randomPickups[0].count == 1);
    CHECK(a.stages[1].randomPickups[1].type == PickupType::Ammo9mm);
    CHECK(a.stages[1].randomPickups[1].count == 2);

    const mapio::MissionInfo& b = (*list)[1];
    CHECK(b.startOwned == weaponBit(WeaponType::Pistol)); // default loadout
    CHECK(b.startHp == 100);
}

TEST_CASE("Mission list: bad data is rejected") {
    const auto bad = [](const char* json) { return !mapio::parseMissionList(json).has_value(); };
    CHECK(bad("not json"));
    CHECK(bad(R"({"missions": 3})"));
    CHECK(bad(R"({"missions": [{"id": "Bad Id", "name": "X", "stages": [{"name": "A", "map": "m"}]}]})"));
    CHECK(bad(R"({"missions": [{"id": "a", "name": "X", "stages": []}]})"));
    CHECK(bad(R"({"missions": [{"id": "a", "name": "X", "stages": [{"name": "A", "map": "m"}]},
                                {"id": "a", "name": "Y", "stages": [{"name": "A", "map": "m"}]}]})"));
    CHECK(bad(R"({"missions": [{"id": "a", "name": "X", "start": {"weapons": ["bfg"]},
                                "stages": [{"name": "A", "map": "m"}]}]})"));
    CHECK(bad(R"({"missions": [{"id": "a", "name": "X",
                                "stages": [{"name": "A", "map": "m", "random": [{"enemy": "dragon", "count": 1}]}]}]})"));
    CHECK(bad(R"({"missions": [{"id": "a", "name": "X",
                                "stages": [{"name": "A", "map": "m", "random_pickups": [{"item": "bfg", "count": 1}]}]}]})"));
    CHECK(bad(R"({"missions": [{"id": "a", "name": "X",
                                "stages": [{"name": "A", "map": "m", "random_pickups": [{"item": "medkit", "count": 65}]}]}]})"));
    CHECK(bad(R"({"missions": [{"id": "a", "name": "X", "start": {"hp": 0},
                                "stages": [{"name": "A", "map": "m"}]}]})"));
}

TEST_CASE("Tiled map: enemy objects with type and facing") {
    auto map = mapio::parseTiledMap(kEnemyMap);
    REQUIRE_MESSAGE(map.has_value(), (map ? std::string{} : map.error()));
    REQUIRE(map->enemies.size() == 2);
    CHECK(map->enemies[0].type == EnemyType::Shotgunner);
    CHECK(map->enemies[0].pos.x == 72.0f);
    CHECK(map->enemies[0].pos.y == 24.0f);
    CHECK(map->enemies[0].facing == doctest::Approx(1.5708f).epsilon(1e-3)); // 90 degrees: south
    CHECK(map->enemies[1].type == EnemyType::Heavy);
    CHECK(map->enemies[1].facing == 0.0f);
}

TEST_CASE("buildMission: loads stage maps; rejects enemies in walls and empty stages") {
    auto list = mapio::parseMissionList(kMissionJson);
    REQUIRE(list.has_value());
    const mapio::MapLoader loader = [](const std::string& path) -> std::expected<mapio::MapData, std::string> {
        if (path == "maps/a.tmj" || path == "maps/b.tmj") return mapio::parseTiledMap(kEnemyMap);
        return std::unexpected("no such map");
    };
    auto loaded = mapio::buildMission((*list)[0], loader);
    REQUIRE_MESSAGE(loaded.has_value(), (loaded ? std::string{} : loaded.error()));
    REQUIRE(loaded->def.stages.size() == 2);
    REQUIRE(loaded->maps.size() == 2);
    CHECK(loaded->def.id == "alpha");
    CHECK(loaded->def.startMoney == 100);
    CHECK(loaded->def.stages[0].placed.size() == 2);
    CHECK(loaded->def.stages[1].enemyCount() == 4);
    const auto roster = loaded->def.stages[1].roster();
    CHECK(roster[static_cast<std::size_t>(EnemyType::Heavy)] == 3);
    CHECK(roster[static_cast<std::size_t>(EnemyType::Shotgunner)] == 1);

    // The hash covers the stages: a different mission hashes differently.
    MissionDef other = loaded->def;
    other.stages[1].random[0].count = 3;
    CHECK(missionHash(other) != missionHash(loaded->def));

    std::string inWall = kEnemyMap;
    inWall.replace(inWall.find("\"x\":72,\"y\":24"), 13, "\"x\":8,\"y\":8");
    const mapio::MapLoader wallLoader = [&](const std::string&) { return mapio::parseTiledMap(inWall); };
    CHECK_FALSE(mapio::buildMission((*list)[0], wallLoader).has_value());

    const mapio::MapLoader emptyLoader = [](const std::string&) -> std::expected<mapio::MapData, std::string> {
        return mapio::fromTilemap(boxMap());
    };
    CHECK_FALSE(mapio::buildMission((*list)[1], emptyLoader).has_value()); // no enemies at all
    CHECK_FALSE(mapio::buildMission((*list)[0], [](const std::string&) -> std::expected<mapio::MapData, std::string> {
                    return std::unexpected("missing");
                }).has_value());
}

TEST_CASE("Shipped missions (assets/missions.json) load") {
    auto list = mapio::parseMissionList(readAsset("missions.json"));
    REQUIRE_MESSAGE(list.has_value(), (list ? std::string{} : list.error()));
    CHECK(list->size() >= 2);
    const mapio::MapLoader loader = [](const std::string& path) { return mapio::parseTiledMap(readAsset(path)); };
    for (const mapio::MissionInfo& info : *list) {
        auto loaded = mapio::buildMission(info, loader);
        REQUIRE_MESSAGE(loaded.has_value(), (loaded ? std::string{} : loaded.error()));
        CHECK(loaded->def.stages.size() == info.stages.size());
        // Later stages are at least as big.
        for (std::size_t i = 1; i < loaded->def.stages.size(); ++i)
            CHECK(loaded->def.stages[i].enemyCount() >= loaded->def.stages[i - 1].enemyCount());
        // Every stage can be started: all enemies get spawned.
        MatchRules rules;
        rules.mode = GameMode::Mission;
        World w(1, rules);
        w.setMission(loaded->def);
        REQUIRE(w.addPlayer().valid());
        for (std::size_t s = 0; s < loaded->def.stages.size(); ++s) {
            INFO(info.id << " stage " << s);
            // Pickups are used sparingly: a medkit or two from stage 4 on (fixed or
            // random), none earlier; at most one gun crate (the Uzi) besides.
            const StageDef& sd = loaded->def.stages[s];
            std::size_t pickups = sd.map.pickups().size();
            std::size_t medkits = 0;
            std::size_t guns = 0;
            for (const PickupSpawn& ps : sd.map.pickups()) {
                medkits += ps.type == PickupType::Medkit ? 1u : 0u;
                guns += pickupDef(ps.type).kind == PickupKind::Weapon ? 1u : 0u;
            }
            for (const RandomPickup& r : sd.randomPickups) {
                pickups += r.count;
                medkits += r.type == PickupType::Medkit ? r.count : 0u;
            }
            if (s >= 3) CHECK(medkits > 0);
            else CHECK(medkits == 0);
            CHECK(medkits <= 2);
            CHECK(guns <= 1);
            // Jump to stage s by restarting there: clear stages via the public flow is
            // covered elsewhere, here only the spawn counts matter.
            MissionDef single = loaded->def;
            single.stages = {loaded->def.stages[s]};
            World ws(7, rules);
            ws.setMission(std::move(single));
            REQUIRE(ws.addPlayer().valid());
            CHECK(ws.map().pickups().size() == pickups); // every random pickup found a spot
            REQUIRE(ws.startStage());
            CHECK(ws.enemiesAlive() == loaded->def.stages[s].enemyCount());
        }
    }
}

// ---- World flow -------------------------------------------------------------------

TEST_CASE("Mission: opens on the first stage's shop; starting spawns placed and random enemies") {
    const EnemyPlacement placed{EnemyType::Heavy, {300.0f, 100.0f}, 1.0f};
    World w = missionWorld(strongMission({stage("A", {placed}, {{EnemyType::Grunt, 5}})}));

    CHECK(w.matchPhase() == MatchPhase::Shop);
    CHECK(w.stage() == 0);
    CHECK(w.rules().mode == GameMode::Mission);
    const Player& p = w.players()[0];
    CHECK(p.active);
    CHECK_FALSE(p.alive);
    CHECK(p.maxHp == 5000);
    CHECK(w.enemiesAlive() == 0);
    CHECK_FALSE(w.gameOver()); // not spawned is not dead

    // The shop waits.
    idle(w, 120);
    CHECK(w.matchPhase() == MatchPhase::Shop);

    REQUIRE(w.startStage());
    CHECK_FALSE(w.startStage()); // only from the shop
    CHECK(countEvents(w, EventType::StageStarted) == 1);
    CHECK(w.matchPhase() == MatchPhase::Playing);
    CHECK(p.alive);
    CHECK(p.hp == p.maxHp);
    CHECK(w.enemiesAlive() == 6);

    int heavies = 0;
    for (const Enemy& e : w.enemies()) {
        if (!e.alive) continue;
        CHECK_FALSE(overlapsSolid(w.map(), Aabb{e.pos, {tuningFor(e.type).halfExtent, tuningFor(e.type).halfExtent}}));
        if (e.type == EnemyType::Heavy) {
            ++heavies;
            CHECK(e.pos == placed.pos);
            CHECK(e.aim == doctest::Approx(1.0f));
        } else {
            // Random spawns keep their distance from the player.
            CHECK(length(e.pos - kSpawn) > 5.0f * kTileSize);
        }
    }
    CHECK(heavies == 1);
}

TEST_CASE("Mission: clearing stages pays bounties, goes through the shop and completes") {
    Tilemap second = boxMap(30, 20);
    World w = missionWorld(strongMission({
        stage("A", {{EnemyType::Grunt, {140.0f, 168.0f}, 3.14f}, {EnemyType::Rusher, {150.0f, 120.0f}, 3.14f}}),
        stage("B", {{EnemyType::Shotgunner, {140.0f, 168.0f}, 3.14f}}, {}, second),
    }));
    REQUIRE(w.startStage());

    const std::int32_t earned1 = clearStage(w);
    REQUIRE(w.matchPhase() == MatchPhase::StageCleared);
    CHECK(countEvents(w, EventType::StageCleared) == 1);
    CHECK(earned1 == tuningFor(EnemyType::Grunt).bounty + tuningFor(EnemyType::Rusher).bounty + kStageClearBonus);
    CHECK(w.players()[0].money == earned1);
    CHECK(w.players()[0].kills == 2);

    // The cleared pause, then the next stage's shop on its own map.
    idle(w, 200);
    CHECK(w.matchPhase() == MatchPhase::Shop);
    CHECK(w.stage() == 1);
    CHECK(w.map().width() == 30);
    CHECK_FALSE(w.players()[0].alive);
    CHECK(w.players()[0].money == earned1); // money carries over

    REQUIRE(w.startStage());
    CHECK(w.players()[0].hp == w.players()[0].maxHp); // full heal
    const std::int32_t earned2 = clearStage(w);
    CHECK(earned2 == tuningFor(EnemyType::Shotgunner).bounty + kStageClearBonus);
    idle(w, 200);
    CHECK(w.matchPhase() == MatchPhase::MissionComplete);
    CHECK_FALSE(w.gameOver());
    // It stays complete.
    idle(w, 60);
    CHECK(w.matchPhase() == MatchPhase::MissionComplete);
}

TEST_CASE("Mission: dying fails it; restart goes back to stage 1 with the starting loadout") {
    MissionDef m;
    m.id = "fragile";
    m.startHp = 1;
    m.startMoney = 200;
    m.stages = {stage("A", {{EnemyType::Rusher, {80.0f, 168.0f}, 3.14f}}),
                stage("B", {{EnemyType::Rusher, {80.0f, 168.0f}, 3.14f}})};
    World w = missionWorld(m);
    REQUIRE(w.buy(0, ShopItem::Ammo9mm));
    CHECK(w.players()[0].money < 200);
    REQUIRE(w.startStage());

    for (int t = 0; t < 1200 && !w.gameOver(); ++t) idle(w, 1);
    REQUIRE(w.gameOver());
    CHECK(w.matchPhase() == MatchPhase::Playing);
    idle(w, 300);
    CHECK(w.gameOver()); // no respawn in a mission

    w.restartMission();
    CHECK_FALSE(w.gameOver());
    CHECK(w.matchPhase() == MatchPhase::Shop);
    CHECK(w.stage() == 0);
    CHECK(w.enemiesAlive() == 0);
    const Player& p = w.players()[0];
    CHECK(p.money == 200);
    CHECK(p.maxHp == 1);
    CHECK(p.ownedMask == weaponBit(WeaponType::Pistol));
    CHECK(p.reserve == m.startReserve);
    CHECK(p.kills == 0);
}

TEST_CASE("Gunman: shoots pistol rounds") {
    World w = missionWorld(strongMission({stage("A", {{EnemyType::Gunman, {130.0f, 168.0f}, 3.14159f}})}));
    REQUIRE(w.startStage());
    int shots = 0;
    for (int t = 0; t < 600 && shots == 0; ++t) {
        idle(w, 1);
        for (const Event& e : w.events()) {
            if (e.type != EventType::Shot || e.team == Team::Player) continue;
            ++shots;
            CHECK(e.weapon == WeaponType::Pistol);
        }
    }
    CHECK(shots > 0);
    idle(w, 30); // the round in flight
    CHECK(w.players()[0].hp < w.players()[0].maxHp);
}

TEST_CASE("Thug: sprays Uzi bursts, a step up from the gunman") {
    const EnemyTuning& thug = tuningFor(EnemyType::Thug);
    const EnemyTuning& gunman = tuningFor(EnemyType::Gunman);
    const EnemyTuning& grunt = tuningFor(EnemyType::Grunt);
    CHECK(thug.hp > gunman.hp);
    CHECK(thug.hp < grunt.hp);
    CHECK(thug.burstCount * thug.bulletDamage > gunman.burstCount * gunman.bulletDamage);
    CHECK(thug.bounty > gunman.bounty);
    CHECK(thug.bounty < grunt.bounty);

    World w = missionWorld(strongMission({stage("A", {{EnemyType::Thug, {130.0f, 168.0f}, 3.14159f}})}));
    REQUIRE(w.startStage());
    int shots = 0;
    for (int t = 0; t < 600 && shots < 2; ++t) {
        idle(w, 1);
        for (const Event& e : w.events()) {
            if (e.type != EventType::Shot || e.team == Team::Player) continue;
            ++shots;
            CHECK(e.weapon == WeaponType::Smg);
        }
    }
    CHECK(shots >= 2);
    idle(w, 30);
    CHECK(w.players()[0].hp < w.players()[0].maxHp);
}

TEST_CASE("Shop: the Uzi is cheaper than the shotgun and shares 9 mm with the Glock") {
    CHECK(shopItem(ShopItem::Uzi).price < shopItem(ShopItem::M870).price);
    Player p;
    p.ownedMask = weaponBit(WeaponType::Pistol);
    p.reserve = {0, 0, 0};
    p.money = shopItem(ShopItem::Uzi).price;
    REQUIRE(shopCheck(p, ShopItem::Uzi) == ShopStatus::Ok);
    REQUIRE(applyPurchase(p, ShopItem::Uzi));
    CHECK(p.owns(WeaponType::Smg));
    CHECK(p.money == 0);
    CHECK(shopCheck(p, ShopItem::Uzi) == ShopStatus::AlreadyOwned);
}

TEST_CASE("Mission: every owned gun starts a stage reloaded from its spare rounds") {
    World w = missionWorld(strongMission({
        stage("A", {{EnemyType::Grunt, {140.0f, 168.0f}, 3.14f}}),
        stage("B", {{EnemyType::Grunt, {140.0f, 168.0f}, 3.14f}}),
    }));
    REQUIRE(w.startStage());
    clearStage(w);
    constexpr auto rifle = static_cast<std::size_t>(WeaponType::AssaultRifle);
    const std::int32_t mag = w.players()[0].ammo[rifle];
    const std::int32_t spare = w.players()[0].reserve[static_cast<std::size_t>(AmmoType::Rifle556)];
    const std::int32_t cap = weaponDef(WeaponType::AssaultRifle).magazine;
    REQUIRE(mag < cap); // shots were fired
    REQUIRE(spare >= cap - mag);
    idle(w, 200);
    REQUIRE(w.matchPhase() == MatchPhase::Shop);
    REQUIRE(w.startStage());
    CHECK(w.players()[0].ammo[rifle] == cap);
    CHECK(w.players()[0].reserve[static_cast<std::size_t>(AmmoType::Rifle556)] == spare - (cap - mag)); // nothing created from thin air
}

TEST_CASE("God mode: no damage, kept across stages") {
    MissionDef m;
    m.id = "god";
    m.startHp = 1;
    m.stages = {stage("A", {{EnemyType::Rusher, {80.0f, 168.0f}, 3.14f}})};
    World w = missionWorld(m);
    CHECK_FALSE(w.setGodMode(3, true));
    REQUIRE(w.setGodMode(0, true));
    REQUIRE(w.startStage());
    CHECK(w.players()[0].god);
    idle(w, 600); // the rusher keeps hitting
    CHECK(w.players()[0].alive);
    CHECK(w.players()[0].hp == 1);
    REQUIRE(w.setGodMode(0, false));
    for (int t = 0; t < 600 && !w.gameOver(); ++t) idle(w, 1);
    CHECK(w.gameOver());
}

TEST_CASE("Armor: soaks part of every hit, carries into the next stage and is lost on a restart") {
    MissionDef m = strongMission({
        stage("A", {{EnemyType::Rusher, {80.0f, 168.0f}, 3.14f}}),
        stage("B", {{EnemyType::Grunt, {140.0f, 168.0f}, 3.14f}}),
    });
    m.startHp = 1000;
    m.startMoney = shopItem(ShopItem::Armor).price;
    World w = missionWorld(m);
    REQUIRE(w.buy(0, ShopItem::Armor));
    CHECK(w.players()[0].armor == kMaxArmor);
    CHECK(w.players()[0].money == 0);
    REQUIRE(w.startStage());
    CHECK(w.players()[0].armor == kMaxArmor);

    // The rusher's first hit: 22 = 13 to the vest + 9 to health.
    const std::int32_t contact = tuningFor(EnemyType::Rusher).contactDamage;
    for (int t = 0; t < 1200 && countEvents(w, EventType::PlayerHurt) == 0; ++t) idle(w, 1);
    REQUIRE(countEvents(w, EventType::PlayerHurt) == 1);
    const std::int32_t absorbed = absorbedByArmor(kMaxArmor, contact);
    CHECK(absorbed > 0);
    CHECK(w.players()[0].armor == kMaxArmor - absorbed);
    CHECK(w.players()[0].hp == 1000 - (contact - absorbed));

    // Clear the stage; the damaged vest carries into the next one while health refills.
    clearStage(w);
    REQUIRE(w.matchPhase() == MatchPhase::StageCleared);
    const std::int32_t armorLeft = w.players()[0].armor;
    CHECK(armorLeft < kMaxArmor);
    idle(w, 200);
    REQUIRE(w.matchPhase() == MatchPhase::Shop);
    CHECK(w.players()[0].armor == armorLeft);
    REQUIRE(w.startStage());
    CHECK(w.players()[0].hp == w.players()[0].maxHp);
    CHECK(w.players()[0].armor == armorLeft);

    w.restartMission();
    CHECK(w.players()[0].armor == 0);
}

// ---- Shop ------------------------------------------------------------------------

TEST_CASE("Shop: prices, ownership, caps and effects") {
    Player p;
    p.money = 0;
    p.maxHp = p.hp = 50;
    p.ownedMask = weaponBit(WeaponType::Pistol);
    p.reserve = {0, 0, 0};
    p.ammo = {0, 17, 0};

    CHECK(shopCheck(p, ShopItem::M870) == ShopStatus::TooExpensive);
    CHECK(shopCheck(p, ShopItem::Ammo12ga) == ShopStatus::NotOwned);
    CHECK_FALSE(applyPurchase(p, ShopItem::Ammo9mm));

    p.money = 10000;
    CHECK(shopCheck(p, ShopItem::Ammo12ga) == ShopStatus::NotOwned);
    REQUIRE(applyPurchase(p, ShopItem::M870));
    CHECK(p.money == 10000 - shopItem(ShopItem::M870).price);
    CHECK(p.owns(WeaponType::Shotgun));
    CHECK(p.ammo[static_cast<std::size_t>(WeaponType::Shotgun)] == weaponDef(WeaponType::Shotgun).magazine);
    CHECK(shopCheck(p, ShopItem::M870) == ShopStatus::AlreadyOwned);

    // Ammo packs up to the reserve cap.
    int packs = 0;
    while (applyPurchase(p, ShopItem::Ammo9mm)) ++packs;
    CHECK(packs == maxReserve(AmmoType::Pistol9mm) / ammoPackRounds(AmmoType::Pistol9mm));
    CHECK(p.reserve[static_cast<std::size_t>(AmmoType::Pistol9mm)] == maxReserve(AmmoType::Pistol9mm));
    CHECK(shopCheck(p, ShopItem::Ammo9mm) == ShopStatus::Full);

    // Max health: rising prices, capped; raises hp along with the max.
    std::int32_t lastPrice = 0;
    for (std::uint8_t i = 0; i < kMaxHpUpgrades; ++i) {
        const std::int32_t price = shopPrice(p, ShopItem::MaxHp);
        CHECK(price == kMaxHpPrices[i]);
        CHECK(price > lastPrice);
        lastPrice = price;
        const std::int32_t before = p.money;
        REQUIRE(applyPurchase(p, ShopItem::MaxHp));
        CHECK(p.money == before - price);
    }
    CHECK(p.maxHp == 50 + kMaxHpStep * kMaxHpUpgrades);
    CHECK(p.hpUpgrades == kMaxHpUpgrades);
    CHECK(shopCheck(p, ShopItem::MaxHp) == ShopStatus::Maxed);

    // Armor vest: a flat price for a full vest; also replaces a damaged one.
    p.money = shopItem(ShopItem::Armor).price - 1;
    CHECK(shopCheck(p, ShopItem::Armor) == ShopStatus::TooExpensive);
    p.money = shopItem(ShopItem::Armor).price;
    CHECK(shopPrice(p, ShopItem::Armor) == 1000);
    REQUIRE(applyPurchase(p, ShopItem::Armor));
    CHECK(p.armor == kMaxArmor);
    CHECK(p.money == 0);
    p.money = 5000;
    CHECK(shopCheck(p, ShopItem::Armor) == ShopStatus::Full);
    CHECK_FALSE(applyPurchase(p, ShopItem::Armor));
    p.armor = 40;
    REQUIRE(applyPurchase(p, ShopItem::Armor));
    CHECK(p.armor == kMaxArmor);
    CHECK(p.money == 4000);
}

TEST_CASE("Shop: purchases go through the World only in the shop") {
    MissionDef m = strongMission({stage("A", {{EnemyType::Grunt, {300.0f, 100.0f}, 0.0f}})});
    m.startOwned = weaponBit(WeaponType::Pistol);
    m.startMoney = 1800;
    World w = missionWorld(m);
    CHECK_FALSE(w.buy(5, ShopItem::M4)); // no such player
    REQUIRE(w.buy(0, ShopItem::M4));
    CHECK(countEvents(w, EventType::Purchased) == 1);
    CHECK(w.players()[0].owns(WeaponType::AssaultRifle));
    CHECK(w.players()[0].money == 1800 - shopItem(ShopItem::M4).price);
    CHECK_FALSE(w.buy(0, ShopItem::M870)); // too expensive
    REQUIRE(w.startStage());
    CHECK_FALSE(w.buy(0, ShopItem::Ammo9mm)); // not while playing
    // Bought guns survive the stage start.
    CHECK(w.players()[0].owns(WeaponType::AssaultRifle));
}

TEST_CASE("Shop: guns sell back for half price") {
    Player p;
    p.ownedMask = static_cast<std::uint8_t>(weaponBit(WeaponType::Pistol) | weaponBit(WeaponType::Shotgun));
    p.reserve = {0, 10, 5};
    p.ammo[static_cast<std::size_t>(WeaponType::Shotgun)] = 4;
    p.weapon = WeaponType::Shotgun;
    p.money = 0;
    CHECK(sellPrice(ShopItem::M870) == shopItem(ShopItem::M870).price / 2);
    CHECK(sellCheck(p, ShopItem::M4) == SellStatus::NotOwned);
    CHECK(sellCheck(p, ShopItem::Ammo9mm) == SellStatus::NotWeapon);
    CHECK(sellCheck(p, ShopItem::MaxHp) == SellStatus::NotWeapon);
    CHECK(sellCheck(p, ShopItem::Count) == SellStatus::NotWeapon);
    REQUIRE(applySale(p, ShopItem::M870));
    CHECK_FALSE(p.owns(WeaponType::Shotgun));
    CHECK(p.money == shopItem(ShopItem::M870).price / 2);
    CHECK(p.ammo[static_cast<std::size_t>(WeaponType::Shotgun)] == 0);
    CHECK(p.reserve[static_cast<std::size_t>(AmmoType::Shell12ga)] == 9); // the tube is unloaded into the reserve
    CHECK(p.weapon == WeaponType::Pistol);
    CHECK_FALSE(applySale(p, ShopItem::M870)); // already sold
    // Buying it back costs the full price.
    p.money = shopItem(ShopItem::M870).price;
    REQUIRE(applyPurchase(p, ShopItem::M870));
    CHECK(p.money == 0);

    // The unloaded magazine is clamped to the carry limit.
    p.reserve[static_cast<std::size_t>(AmmoType::Shell12ga)] = maxReserve(AmmoType::Shell12ga);
    REQUIRE(applySale(p, ShopItem::M870));
    CHECK(p.reserve[static_cast<std::size_t>(AmmoType::Shell12ga)] == maxReserve(AmmoType::Shell12ga));

    // The last gun can't be sold.
    Player solo;
    solo.ownedMask = weaponBit(WeaponType::Smg);
    CHECK(sellCheck(solo, ShopItem::Uzi) == SellStatus::LastGun);
    CHECK_FALSE(applySale(solo, ShopItem::Uzi));
}

TEST_CASE("Shop: selling goes through the World only in the shop") {
    MissionDef m = strongMission({stage("A", {{EnemyType::Grunt, {300.0f, 100.0f}, 0.0f}})});
    m.startOwned = static_cast<std::uint8_t>(weaponBit(WeaponType::Pistol) | weaponBit(WeaponType::Smg) |
                                             weaponBit(WeaponType::AssaultRifle));
    m.startMoney = 0;
    World w = missionWorld(m);
    CHECK_FALSE(w.sell(5, ShopItem::Uzi)); // no such player
    REQUIRE(w.sell(0, ShopItem::Uzi));
    CHECK(countEvents(w, EventType::Sold) == 1);
    CHECK_FALSE(w.players()[0].owns(WeaponType::Smg));
    CHECK(w.players()[0].money == sellPrice(ShopItem::Uzi));
    REQUIRE(w.startStage());
    CHECK_FALSE(w.sell(0, ShopItem::M4)); // not while playing
    CHECK(w.players()[0].owns(WeaponType::AssaultRifle));
    CHECK_FALSE(w.players()[0].owns(WeaponType::Smg)); // still sold after the stage start
}

// ---- Limited ammo and ownership -------------------------------------------------

TEST_CASE("Limited ammo: reloads draw from the reserve; empty means a dry fire") {
    // The only enemy is sealed away in its own room.
    Tilemap map = boxMap();
    for (int y = 1; y < 19; ++y) map.set(30, y, Tile::Wall);
    MissionDef m;
    m.id = "ammo";
    m.startReserve = {0, 5, 0};
    m.stages = {stage("A", {{EnemyType::Grunt, {560.0f, 100.0f}, 0.0f}}, {}, map)};
    World w = missionWorld(m);
    REQUIRE(w.startStage());
    const auto glock = static_cast<std::size_t>(WeaponType::Pistol);
    const auto stepWith = [&](bool fire, bool reload) {
        PlayerInput in{};
        in.tick = w.tick();
        in.weapon = static_cast<std::uint8_t>(WeaponType::Pistol);
        in.aimAngle = 3.14159f; // at the west wall
        if (fire) in.set(InputButton::Fire);
        if (reload) in.set(InputButton::Reload);
        const std::array a{in};
        w.step(a);
    };
    const Player& p = w.players()[0];
    CHECK(p.weapon == WeaponType::Pistol);
    CHECK(p.ammo[glock] == 17);

    // Empty the magazine (semi-auto: press and release).
    for (int i = 0; i < 400 && p.ammo[glock] > 0; ++i) stepWith(i % 2 == 0, false);
    REQUIRE(p.ammo[glock] == 0);
    stepWith(false, true);
    for (int i = 0; i < 300 && p.reloadTicks > 0; ++i) stepWith(false, false);
    CHECK(p.ammo[glock] == 5);
    CHECK(p.reserve[static_cast<std::size_t>(AmmoType::Pistol9mm)] == 0);

    for (int i = 0; i < 100 && p.ammo[glock] > 0; ++i) stepWith(i % 2 == 0, false);
    REQUIRE(p.ammo[glock] == 0);
    // No reserve: no reload, and pulling the trigger clicks once per pull.
    stepWith(false, true);
    CHECK(countEvents(w, EventType::ReloadStarted) == 0);
    CHECK(p.reloadTicks == 0);
    for (int i = 0; i < 20; ++i) stepWith(false, false);
    int dry = 0;
    for (int i = 0; i < 10; ++i) {
        stepWith(true, false);
        dry += countEvents(w, EventType::DryFire);
    }
    CHECK(dry == 1);
}

TEST_CASE("Ownership: switching to a gun you don't have is ignored") {
    MissionDef m;
    m.id = "own";
    m.stages = {stage("A", {{EnemyType::Grunt, {560.0f, 100.0f}, 0.0f}})};
    World w = missionWorld(m);
    REQUIRE(w.startStage());
    for (int i = 0; i < 60; ++i) {
        PlayerInput in{};
        in.tick = w.tick();
        in.weapon = static_cast<std::uint8_t>(i < 30 ? WeaponType::AssaultRifle : WeaponType::Shotgun);
        const std::array a{in};
        w.step(a);
        CHECK(w.players()[0].weapon == WeaponType::Pistol);
        CHECK(countEvents(w, EventType::WeaponSwitched) == 0);
    }
}

TEST_CASE("Other modes keep everything owned with infinite reserve") {
    MatchRules rules;
    rules.mode = GameMode::Deathmatch;
    World w(1, rules);
    w.setMap(boxMap());
    REQUIRE(w.addPlayer().valid());
    const Player& p = w.players()[0];
    CHECK(p.ownedMask == kAllWeapons);
    for (const std::int32_t r : p.reserve) CHECK(r < 0);
}

// ---- Determinism ------------------------------------------------------------------

TEST_CASE("Mission: identical seeds and inputs give identical states") {
    const auto make = [] {
        return missionWorld(strongMission({
                                stage("A", {{EnemyType::Heavy, {300.0f, 168.0f}, 3.14f}},
                                      {{EnemyType::Grunt, 3}, {EnemyType::Shotgunner, 2}}),
                                stage("B", {}, {{EnemyType::Rusher, 4}}),
                            }),
                            42);
    };
    World a = make();
    World b = make();
    REQUIRE(a.buy(0, ShopItem::MaxHp) == b.buy(0, ShopItem::MaxHp));
    REQUIRE(a.startStage());
    REQUIRE(b.startStage());
    CHECK(a.stateHash() == b.stateHash());
    for (int t = 0; t < 4000; ++t) {
        const std::array in{hunt(a)};
        a.step(in);
        b.step(in);
        if (a.matchPhase() == MatchPhase::Shop) {
            a.startStage();
            b.startStage();
        }
        if (t % 200 == 0) REQUIRE(a.stateHash() == b.stateHash());
    }
    CHECK(a.stateHash() == b.stateHash());
    CHECK(a.stage() == 1);

    // A different seed places the random enemies elsewhere.
    World c = missionWorld(strongMission({stage("A", {}, {{EnemyType::Grunt, 3}})}), 1);
    World d = missionWorld(strongMission({stage("A", {}, {{EnemyType::Grunt, 3}})}), 2);
    REQUIRE(c.startStage());
    REQUIRE(d.startStage());
    CHECK(c.stateHash() != d.stateHash());
}

// ---- Co-op ------------------------------------------------------------------------

namespace {

// Everybody idle except slot 0, who hunts.
void stepCoop(World& w, bool hunting = true) {
    std::array<PlayerInput, World::kMaxPlayers> in{};
    if (hunting) in[0] = hunt(w);
    w.step(in);
}

World coopWorld(MissionDef m, int players, std::uint64_t seed = 3) {
    World w = missionWorld(std::move(m), seed);
    for (int i = 1; i < players; ++i) REQUIRE(w.addPlayer().index == static_cast<std::uint32_t>(i));
    return w;
}

} // namespace

TEST_CASE("Co-op: the stage starts once every player is ready") {
    World w = coopWorld(strongMission({stage("A", {{EnemyType::Grunt, {400.0f, 168.0f}, 0.0f}})}), 3);
    CHECK(w.setReady(0, true));
    CHECK(w.setReady(1, true));
    CHECK(w.matchPhase() == MatchPhase::Shop);
    CHECK(w.players()[0].ready);
    CHECK(w.setReady(0, false)); // changed their mind
    CHECK(w.setReady(2, true));
    CHECK(w.matchPhase() == MatchPhase::Shop);
    CHECK_FALSE(w.setReady(5, true)); // nobody there

    SUBCASE("the last one gets ready") { CHECK(w.setReady(0, true)); }
    SUBCASE("the last one leaves") { w.removePlayer(0); }
    CHECK(w.matchPhase() == MatchPhase::Playing);
    CHECK(w.players()[1].alive);
    CHECK_FALSE(w.players()[1].ready);
    CHECK_FALSE(w.setReady(1, true)); // only in the shop
}

TEST_CASE("Co-op: a lone player starts at once") {
    World w = missionWorld(strongMission({stage("A", {{EnemyType::Grunt, {400.0f, 168.0f}, 0.0f}})}));
    CHECK(w.setReady(0, true));
    CHECK(w.matchPhase() == MatchPhase::Playing);
    CHECK(w.players()[0].pos == kSpawn);
}

TEST_CASE("Co-op: bounty to the killer, bonus to everyone; late joiners and the dead return next stage") {
    World w = coopWorld(strongMission({
                            stage("A", {{EnemyType::Grunt, {140.0f, 168.0f}, 3.14f}}),
                            stage("B", {{EnemyType::Grunt, {400.0f, 168.0f}, 0.0f}}),
                        }),
                        2);
    REQUIRE(w.startStage());
    // Joins mid-stage: watches, and isn't what keeps the mission alive.
    REQUIRE(w.addPlayer().index == 2);
    CHECK_FALSE(w.players()[2].alive);
    CHECK_FALSE(w.gameOver());

    for (int t = 0; t < 3000 && w.matchPhase() == MatchPhase::Playing; ++t) stepCoop(w);
    REQUIRE(w.matchPhase() == MatchPhase::StageCleared);
    CHECK(w.players()[0].money == tuningFor(EnemyType::Grunt).bounty + kStageClearBonus);
    CHECK(w.players()[1].money == kStageClearBonus);
    CHECK(w.players()[2].money == kStageClearBonus);

    for (int t = 0; t < 200; ++t) stepCoop(w, false);
    REQUIRE(w.matchPhase() == MatchPhase::Shop);
    // Joining now catches up on the bonus for the stage it missed.
    REQUIRE(w.addPlayer().index == 3);
    CHECK(w.players()[3].money == kStageClearBonus);
    for (std::uint32_t s = 0; s < 4; ++s) CHECK(w.setReady(s, true));
    REQUIRE(w.matchPhase() == MatchPhase::Playing);
    for (std::size_t s = 0; s < 4; ++s) CHECK(w.players()[s].alive);
}

TEST_CASE("Co-op: a dead player stays out until the next stage, then returns with their gear") {
    MissionDef m = strongMission({
        stage("A", {{EnemyType::Rusher, {104.0f, 168.0f}, 3.14f}, {EnemyType::Grunt, {560.0f, 40.0f}, 0.0f}}),
        stage("B", {{EnemyType::Grunt, {400.0f, 168.0f}, 0.0f}}),
    });
    m.startHp = 10;
    m.startOwned = kAllWeapons;
    World w = coopWorld(m, 2);
    REQUIRE(w.startStage());
    REQUIRE(w.setGodMode(0, true)); // the rusher only gets the other one
    for (int t = 0; t < 3000 && w.players()[1].alive; ++t) stepCoop(w, false);
    REQUIRE_FALSE(w.players()[1].alive);
    CHECK_FALSE(w.gameOver());
    for (int t = 0; t < 300; ++t) stepCoop(w, false);
    CHECK_FALSE(w.players()[1].alive);

    SUBCASE("the survivor finishes the stage") {
        // The far enemy is out of sight range: walk up to it.
        for (int t = 0; t < 6000 && w.matchPhase() == MatchPhase::Playing; ++t) {
            std::array<PlayerInput, World::kMaxPlayers> in{};
            in[0] = hunt(w);
            float nearest = std::numeric_limits<float>::max();
            for (const Enemy& e : w.enemies())
                if (e.alive) nearest = std::min(nearest, length(e.pos - w.players()[0].pos));
            if (nearest > 80.0f) {
                in[0].moveX = std::cos(in[0].aimAngle);
                in[0].moveY = std::sin(in[0].aimAngle);
            }
            if (t % 2 == 0) in[0].set(InputButton::Melee);
            w.step(in);
        }
        for (int t = 0; t < 200; ++t) stepCoop(w, false);
        REQUIRE(w.matchPhase() == MatchPhase::Shop);
        CHECK(w.players()[1].money == kStageClearBonus);
        REQUIRE(w.startStage());
        CHECK(w.players()[1].alive);
        CHECK(w.players()[1].hp == 10);
        CHECK(w.players()[1].ownedMask == kAllWeapons);
    }
    SUBCASE("the survivor leaves: failed, and it can be restarted") {
        w.removePlayer(0);
        CHECK(w.gameOver());
        REQUIRE(w.addPlayer().valid()); // joining doesn't save it
        CHECK(w.gameOver());
        w.restartMission();
        CHECK(w.matchPhase() == MatchPhase::Shop);
        CHECK_FALSE(w.players()[0].ready);
        CHECK_FALSE(w.players()[1].ready);
    }
    SUBCASE("everyone leaves: the mission starts over") {
        w.removePlayer(1);
        w.removePlayer(0);
        CHECK(w.matchPhase() == MatchPhase::Shop);
        CHECK(w.stage() == 0);
        CHECK(w.enemiesAlive() == 0);
    }
}

TEST_CASE("Co-op: everyone gets their own spot on every shipped stage") {
    auto list = mapio::parseMissionList(readAsset("missions.json"));
    REQUIRE(list.has_value());
    const mapio::MapLoader loader = [](const std::string& path) { return mapio::parseTiledMap(readAsset(path)); };
    for (const mapio::MissionInfo& info : *list) {
        auto loaded = mapio::buildMission(info, loader);
        REQUIRE(loaded.has_value());
        for (const StageDef& sd : loaded->def.stages) {
            INFO(info.id << " " << sd.name);
            MissionDef single = loaded->def;
            single.stages = {sd};
            World w = coopWorld(std::move(single), static_cast<int>(World::kMaxPlayers));
            REQUIRE(w.startStage());
            CHECK(w.players()[0].pos == sd.map.spawnPoint());
            for (std::size_t i = 0; i < World::kMaxPlayers; ++i) {
                const Player& p = w.players()[i];
                CHECK_FALSE(overlapsSolid(w.map(), p.bounds(PlayerTuning{})));
                CHECK(length(p.pos - sd.map.spawnPoint()) < 16.0f * kTileSize);
                for (std::size_t o = 0; o < i; ++o) CHECK(length(p.pos - w.players()[o].pos) >= kTileSize * 0.49f);
            }
        }
    }
}

TEST_CASE("Co-op: two players with identical inputs give identical states; ready is part of the state") {
    const auto make = [] {
        return coopWorld(strongMission({stage("A", {}, {{EnemyType::Grunt, 4}, {EnemyType::Rusher, 3}})}), 2, 11);
    };
    World a = make();
    World b = make();
    a.setReady(1, true);
    CHECK(a.stateHash() != b.stateHash());
    b.setReady(1, true);
    CHECK(a.stateHash() == b.stateHash());
    a.setReady(0, true);
    b.setReady(0, true);
    for (int t = 0; t < 1500; ++t) {
        std::array<PlayerInput, 2> in{hunt(a), PlayerInput{}};
        in[1].moveX = (t / 60) % 2 == 0 ? 1.0f : -1.0f;
        a.step(in);
        b.step(in);
    }
    CHECK(a.stateHash() == b.stateHash());
}
