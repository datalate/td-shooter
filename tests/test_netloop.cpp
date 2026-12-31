// Client netcode tests: Prediction against the authoritative World, and full
// end-to-end matches (GameServer + NetClients) over a simulated lossy link on a
// manual clock, so they are deterministic and fast.

#include "game_server.hpp"
#include "netclient/net_client.hpp"
#include "netclient/prediction.hpp"

#include <doctest/doctest.h>

#include <array>
#include <cmath>
#include <memory>
#include <vector>

using namespace td;

namespace {

constexpr Vec2 kSpawnA{100.0f, 160.0f};
constexpr Vec2 kSpawnB{400.0f, 160.0f};

Tilemap arenaBox() {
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

PlayerInput scriptedInput(int t) {
    PlayerInput in{};
    in.moveX = (t / 40) % 2 ? 1.0f : -1.0f;
    in.moveY = (t / 25) % 3 == 0 ? 1.0f : -0.5f;
    in.aimAngle = static_cast<float>(t) * 0.03f;
    if (t % 9 < 4) in.set(InputButton::Fire);
    if (t % 120 == 100) in.set(InputButton::Reload);
    net::quantizeInput(in);
    return in;
}

} // namespace

TEST_CASE("Prediction: matches the World, and a wrong prediction is rewound and replayed") {
    MatchRules rules;
    rules.mode = GameMode::Deathmatch;
    World w(9, rules);
    w.setMap(arenaBox());
    REQUIRE(w.addPlayer().index == 0);

    netclient::Prediction pred;
    pred.reset(w.players()[0], w.tick());
    std::vector<Player> serverHistory; // index = input tick
    serverHistory.resize(400);

    constexpr int kDelay = 6; // snapshot of tick t arrives when the client is at t + kDelay
    std::uint64_t corrections = 0;
    for (int t = 0; t < 300; ++t) {
        PlayerInput in = scriptedInput(t);
        in.tick = pred.nextTick();
        PlayerSimOutput out;
        pred.step(in, false, w.matchSeed(), w.map(), w.playerTuning(), out);

        // The server got a different input for tick 150 (e.g. lost packets).
        PlayerInput serverIn = in;
        serverIn.tick = w.tick();
        if (t == 150) serverIn.moveX = -serverIn.moveX;
        const std::array inputs{serverIn};
        w.step(inputs);
        serverHistory[static_cast<std::size_t>(t)] = w.players()[0];

        if (t >= kDelay) {
            const auto ackTick = static_cast<Tick>(t - kDelay);
            if (pred.reconcile(serverHistory[ackTick], ackTick, w.matchSeed(), w.map(), w.playerTuning())) {
                ++corrections;
                CHECK(ackTick == 150);
            }
            // After reconciling, the prediction is what the server will compute
            // (except while the divergence at 150 hasn't been acked yet).
            if (t < 150 || ackTick >= 150) CHECK(netclient::Prediction::matches(pred.current(), w.players()[0]));
        }
    }
    CHECK(corrections == 1);
}

namespace {

// A server and some clients over one simulated network, driven by a manual
// clock in 1 ms steps. Clients render at their own frame rates.
struct Harness {
    double clockMs = 0.0;
    net::LoopbackNetwork network;
    std::unique_ptr<net::Transport> serverTransport;
    std::unique_ptr<server::GameServer> server;
    Tilemap clientMap = arenaBox();

    struct Client {
        std::unique_ptr<netclient::NetClient> net;
        double frameMs = 1000.0 / 60.0;
        double nextFrameMs = 0.0;
        double lastUpdateMs = 0.0;
        double stallUntilMs = 0.0; // simulated hitch: no frames until then
        PlayerInput input;
        netclient::ViewState view;
        std::vector<Event> events; // everything received
    };
    std::vector<std::unique_ptr<Client>> clients;
    double nextServerTickMs = 0.0;

    Harness(net::LinkSim link, MatchRules rules, const Tilemap& map = arenaBox())
        : network(link, &clockMs), clientMap(map) {
        serverTransport = network.listen();
        server::ServerConfig cfg;
        cfg.rules = rules;
        cfg.seed = 77;
        cfg.snapshotInterval = 2;
        server = std::make_unique<server::GameServer>(*serverTransport, map, cfg);
    }

    Client& connect(const char* name, double fps) {
        auto c = std::make_unique<Client>();
        c->net = std::make_unique<netclient::NetClient>(network.connect(), clientMap, name);
        c->frameMs = 1000.0 / fps;
        c->nextFrameMs = clockMs;
        c->lastUpdateMs = clockMs - c->frameMs;
        clients.push_back(std::move(c));
        return *clients.back();
    }

    void run(double ms) {
        const double end = clockMs + ms;
        while (clockMs < end) {
            clockMs += 1.0;
            while (nextServerTickMs <= clockMs) {
                server->tick();
                nextServerTickMs += 1000.0 / 60.0;
            }
            for (auto& c : clients) {
                if (c->nextFrameMs > clockMs || !c->net) continue;
                if (clockMs < c->stallUntilMs) {
                    c->nextFrameMs = c->stallUntilMs;
                    continue;
                }
                // Like the app: real elapsed time, capped at 0.25 s per frame.
                const double dtMs = std::min(clockMs - c->lastUpdateMs, 250.0);
                c->lastUpdateMs = clockMs;
                c->net->update(dtMs / 1000.0, c->input);
                for (const Event& e : c->net->events()) c->events.push_back(e);
                c->net->buildView(c->view);
                c->nextFrameMs += c->frameMs;
            }
        }
    }

    static int count(const Client& c, EventType type, std::int32_t value = -1) {
        int n = 0;
        for (const Event& e : c.events) n += e.type == type && (value < 0 || e.value == value);
        return n;
    }
};

MatchRules duelRules() {
    MatchRules r;
    r.mode = GameMode::Deathmatch;
    r.fragLimit = 2;
    r.spawnProtectTicks = 0;
    r.respawnTicks = 30;
    r.intermissionTicks = 120;
    return r;
}

const net::LinkSim kBadLink{.latencyMs = 60.0f, .jitterMs = 10.0f, .lossPct = 5.0f, .seed = 11};

} // namespace

TEST_CASE("Netloop: clients connect, see each other and predict without corrections") {
    Harness h(kBadLink, duelRules());
    auto& a = h.connect("alice", 144.0);
    auto& b = h.connect("bob", 60.0);
    h.run(1500.0);

    REQUIRE(a.net->state() == netclient::ConnectionState::Connected);
    REQUIRE(b.net->state() == netclient::ConnectionState::Connected);
    REQUIRE(a.net->hasLocalPlayer());
    REQUIRE(b.net->hasLocalPlayer());
    CHECK(a.net->localSlot() != b.net->localSlot());
    CHECK(h.server->playerCount() == 2);
    CHECK(a.net->playerName(b.net->localSlot()) == "bob");
    CHECK(b.net->playerName(a.net->localSlot()) == "alice");
    CHECK(a.view.players[b.net->localSlot()].active);

    // Wander around (no shooting: nothing external pushes anyone) for 6 s.
    const std::uint64_t corrA = a.net->totalCorrections();
    const std::uint64_t corrB = b.net->totalCorrections();
    for (int s = 0; s < 360; ++s) {
        a.input = scriptedInput(s);
        a.input.buttons = 0;
        b.input = scriptedInput(s + 77);
        b.input.buttons = 0;
        h.run(1000.0 / 60.0);
    }
    CHECK(a.net->totalCorrections() - corrA <= 1);
    CHECK(b.net->totalCorrections() - corrB <= 1);
    // The clock settles near its target slack.
    CHECK(std::fabs(a.net->stats().inputSlack - 2.0f) < 2.0f);
    CHECK(std::fabs(b.net->stats().inputSlack - 2.0f) < 2.0f);

    // The predicted local player agrees with the server.
    const Player& serverA = h.server->world().players()[a.net->localSlot()];
    CHECK(length(a.net->localPlayer().pos - serverA.pos) < 20.0f); // the client runs a few ticks ahead
    // B as seen by A (interpolated, ~0.2 s behind) is near B's true position.
    const Player& serverB = h.server->world().players()[b.net->localSlot()];
    CHECK(length(a.view.players[b.net->localSlot()].pos - serverB.pos) < 40.0f);
}

TEST_CASE("Netloop: switching guns and firing over a lossy link predicts without corrections") {
    Harness h(kBadLink, duelRules());
    auto& a = h.connect("alice", 144.0);
    auto& b = h.connect("bob", 60.0);
    h.run(1500.0);
    REQUIRE(a.net->hasLocalPlayer());
    const std::uint8_t sa = a.net->localSlot();
    const std::uint8_t sb = b.net->localSlot();

    // A fires into the wall away from B (nothing pushes A), cycling all guns with
    // reloads, the shotgun last.
    constexpr std::array<WeaponType, kWeaponCount> kOrder{WeaponType::AssaultRifle, WeaponType::Pistol, WeaponType::Smg,
                                                          WeaponType::Shotgun};
    const std::uint64_t corr = a.net->totalCorrections();
    for (int f = 0; f < 60 * 4 * static_cast<int>(kWeaponCount); ++f) {
        const Player& me = a.net->localPlayer();
        const Vec2 away = me.pos - a.view.players[sb].pos;
        a.input = {};
        a.input.aimAngle = std::atan2(away.y, away.x);
        a.input.weapon = static_cast<std::uint8_t>(kOrder[static_cast<std::size_t>(f / 240)]);
        if (f % 6 < 3) a.input.set(InputButton::Fire);
        if (f % 240 == 200) a.input.set(InputButton::Reload);
        h.run(1000.0 / 60.0);
    }
    h.run(500.0);
    CHECK(a.net->totalCorrections() - corr <= 1);

    const Player& server = h.server->world().players()[sa];
    CHECK(server.weapon == WeaponType::Shotgun);
    CHECK(a.net->localPlayer().weapon == WeaponType::Shotgun);
    CHECK(a.net->localPlayer().ammo == server.ammo);
    // Every gun was fired, and the shotgun pump was predicted locally.
    for (std::size_t i = 0; i < kWeaponCount; ++i) {
        bool fired = false;
        for (const Event& e : a.events)
            fired |= e.type == EventType::Shot && e.value == sa && e.weapon == static_cast<WeaponType>(i);
        CHECK(fired);
    }
    CHECK(Harness::count(a, EventType::ActionCycled) > 0);
    // B heard A's shotgun with the right weapon tag.
    bool heard = false;
    for (const Event& e : b.events) heard |= e.type == EventType::Shot && e.value == sa && e.weapon == WeaponType::Shotgun;
    CHECK(heard);
}

TEST_CASE("Netloop: a held semi-auto trigger fires once, however many inputs go missing") {
    // Loss far beyond the input redundancy, then hitches long enough to skip ticks.
    const net::LinkSim awful{.latencyMs = 60.0f, .jitterMs = 20.0f, .lossPct = 60.0f, .seed = 5};
    for (const bool hitch : {false, true}) {
        CAPTURE(hitch);
        Harness h(hitch ? kBadLink : awful, duelRules());
        auto& a = h.connect("alice", 60.0);
        h.run(3000.0);
        REQUIRE(a.net->hasLocalPlayer());
        const std::uint8_t slot = a.net->localSlot();
        const auto mag = [&] {
            return h.server->world().players()[slot].ammo[static_cast<std::size_t>(WeaponType::Pistol)];
        };
        a.input = {};
        a.input.weapon = static_cast<std::uint8_t>(WeaponType::Pistol);
        h.run(1500.0); // drawn
        const std::int32_t before = mag();

        a.input.set(InputButton::Fire);
        h.run(1000.0);
        for (int i = 0; i < 8; ++i) {
            if (hitch) a.stallUntilMs = h.clockMs + 300.0 + 70.0 * i;
            h.run(1500.0);
        }
        CHECK(before - mag() == 1);
        CHECK(a.net->localPlayer().ammo == h.server->world().players()[slot].ammo);
    }
}

TEST_CASE("Netloop: a client doesn't send the inputs it filled in after a hitch") {
    // With this much latency the server hasn't reached the end of the skipped gap
    // yet, so filled-in inputs would arrive in time and release the trigger.
    for (double hitchMs = 270.0; hitchMs <= 480.0; hitchMs += 35.0) {
        CAPTURE(hitchMs);
        Harness h({.latencyMs = 120.0f, .jitterMs = 10.0f, .lossPct = 5.0f, .seed = 11}, duelRules());
        auto& a = h.connect("alice", 60.0);
        h.run(1500.0);
        REQUIRE(a.net->hasLocalPlayer());
        const std::uint8_t slot = a.net->localSlot();
        const auto mag = [&] {
            return h.server->world().players()[slot].ammo[static_cast<std::size_t>(WeaponType::Pistol)];
        };
        a.input = {};
        a.input.weapon = static_cast<std::uint8_t>(WeaponType::Pistol);
        h.run(800.0); // drawn
        const std::int32_t before = mag();
        a.input.set(InputButton::Fire);
        h.run(500.0);
        a.stallUntilMs = h.clockMs + hitchMs;
        h.run(hitchMs + 1000.0);
        CHECK(before - mag() == 1);
    }
}

TEST_CASE("Netloop: a Deathmatch pickup vanishes at once for the taker and lands in the predicted state") {
    Tilemap map = arenaBox();
    const Vec2 m4Pos = kSpawnA + Vec2{40.0f, 24.0f};
    const Vec2 medPos = kSpawnB; // stays: everyone is at full health
    map.addPickup({PickupType::M4, m4Pos});
    map.addPickup({PickupType::Medkit, medPos});
    Harness h(kBadLink, duelRules(), map);
    auto& a = h.connect("alice", 144.0);
    h.run(1500.0);
    REQUIRE(a.net->hasLocalPlayer());
    CHECK(a.view.pickupMask == 0b11u);
    CHECK_FALSE(a.net->localPlayer().owns(WeaponType::AssaultRifle)); // Glock start on pickup maps

    // Walk to the M4; the view drops it on the frame the pickup event arrives.
    bool got = false;
    for (int f = 0; f < 60 * 5 && !got; ++f) {
        const Vec2 d = m4Pos - a.net->localPlayer().pos;
        const float len = length(d);
        a.input = {};
        if (len > 0.5f) {
            a.input.moveX = d.x / len;
            a.input.moveY = d.y / len;
        }
        a.input.weapon = static_cast<std::uint8_t>(WeaponType::Pistol);
        net::quantizeInput(a.input);
        h.run(1000.0 / 60.0);
        if (Harness::count(a, EventType::PickedUp, static_cast<std::int32_t>(PickupType::M4)) > 0) {
            got = true;
            CHECK((a.view.pickupMask & 1u) == 0u);
            CHECK((a.view.pickupMask & 2u) != 0u);
        }
    }
    REQUIRE(got);
    a.input = {};
    a.input.weapon = static_cast<std::uint8_t>(WeaponType::AssaultRifle);
    h.run(1000.0);
    const Player& server = h.server->world().players()[a.net->localSlot()];
    CHECK(server.owns(WeaponType::AssaultRifle));
    CHECK(a.net->localPlayer().owns(WeaponType::AssaultRifle));
    CHECK(a.net->localPlayer().weapon == WeaponType::AssaultRifle);
    CHECK(a.net->localPlayer().ammo == server.ammo);
    CHECK(a.net->localPlayer().reserve == server.reserve);
    CHECK(a.view.pickupMask == 0b10u); // still gone (30 s respawn)
    // The pickup's correction only touched owned/ammo/reserve: no visible jump.
    CHECK(a.net->totalCorrections() >= 1);
    CHECK(a.net->largestCorrectionPx() < 0.05f);
}

TEST_CASE("Netloop: a kill shows up on both clients, the round ends at the frag limit") {
    Harness h(kBadLink, duelRules());
    auto& a = h.connect("alice", 120.0);
    auto& b = h.connect("bob", 60.0);
    h.run(1500.0);
    REQUIRE(a.net->hasLocalPlayer());
    REQUIRE(b.net->hasLocalPlayer());
    const std::uint8_t sa = a.net->localSlot();
    const std::uint8_t sb = b.net->localSlot();

    // A aims at B as A sees B, and fires; B stands still.
    for (int f = 0; f < 60 * 20 && h.count(a, EventType::RoundEnded) == 0; ++f) {
        const Player& target = a.view.players[sb];
        const Player& me = a.net->localPlayer();
        a.input = {};
        if (target.active && target.alive) {
            const Vec2 d = target.pos - me.pos;
            a.input.aimAngle = std::atan2(d.y, d.x);
            if (f % 2 == 0) a.input.set(InputButton::Fire);
        }
        if (me.mag() == 0) a.input.set(InputButton::Reload);
        h.run(1000.0 / 60.0);
    }
    h.run(500.0); // let the last events arrive

    const World& w = h.server->world();
    CHECK(w.players()[sa].kills == 2);
    CHECK(w.players()[sb].deaths == 2);
    CHECK(w.matchPhase() == MatchPhase::Intermission);

    // Both clients got exactly the server's kill events, once each.
    for (const auto* c : {&a, &b}) {
        int kills = 0;
        for (const Event& e : c->events)
            if (e.type == EventType::PlayerKilled) {
                ++kills;
                CHECK(e.entity.index == sb);
                CHECK(e.value == sa);
            }
        CHECK(kills == 2);
        CHECK(Harness::count(*c, EventType::RoundEnded, sa) == 1);
        CHECK(c->view.phase == MatchPhase::Intermission);
        CHECK(c->view.players[sa].kills == 2);
        CHECK(c->view.players[sb].deaths == 2);
    }
    // A's own shots came from prediction (instantly), not echoed by the server.
    CHECK(Harness::count(a, EventType::Shot, sa) > 0);
    CHECK(Harness::count(b, EventType::Shot, sa) > 0);

    // Intermission ends, a new round starts with fresh scores.
    h.run(3000.0);
    CHECK(h.server->world().matchPhase() == MatchPhase::Playing);
    CHECK(Harness::count(a, EventType::RoundStarted) >= 1);
    CHECK(a.view.players[sa].kills == 0);
}

TEST_CASE("Netloop: leaving frees the slot, a new client takes it") {
    Harness h(kBadLink, duelRules());
    auto& a = h.connect("alice", 60.0);
    auto& b = h.connect("bob", 60.0);
    h.run(1500.0);
    REQUIRE(b.net->hasLocalPlayer());
    const std::uint8_t sb = b.net->localSlot();

    b.net->disconnect();
    CHECK(b.net->state() == netclient::ConnectionState::Disconnected);
    h.run(1000.0);
    CHECK(h.server->playerCount() == 1);
    CHECK(a.net->playerName(sb).empty());
    CHECK_FALSE(a.view.players[sb].active);

    auto& c = h.connect("carol", 60.0);
    h.run(1500.0);
    REQUIRE(c.net->hasLocalPlayer());
    CHECK(c.net->localSlot() == sb);
    CHECK(a.net->playerName(sb) == "carol");
    CHECK(h.server->playerCount() == 2);
}

TEST_CASE("Netloop: a full server rejects with a reason") {
    MatchRules rules = duelRules();
    double clock = 0.0;
    net::LoopbackNetwork network({}, &clock);
    auto st = network.listen();
    server::ServerConfig cfg;
    cfg.rules = rules;
    cfg.maxPlayers = 1;
    server::GameServer srv(*st, arenaBox(), cfg);
    const Tilemap map = arenaBox();
    netclient::NetClient a(network.connect(), map, "a");
    netclient::NetClient b(network.connect(), map, "b");
    for (int i = 0; i < 60; ++i) {
        clock += 1000.0 / 60.0;
        srv.tick();
        a.update(1.0 / 60.0, {});
        b.update(1.0 / 60.0, {});
    }
    CHECK(a.state() == netclient::ConnectionState::Connected);
    CHECK(b.state() == netclient::ConnectionState::Disconnected);
    CHECK_FALSE(b.disconnectReason().empty());
}

TEST_CASE("Netloop: single player (Waves) pauses and resumes on request") {
    double clock = 0.0;
    net::LoopbackNetwork network({}, &clock);
    auto st = network.listen();
    server::ServerConfig cfg;
    cfg.rules.mode = GameMode::Waves;
    cfg.maxPlayers = 1;
    cfg.snapshotInterval = 1;
    cfg.allowRequests = true;
    server::GameServer srv(*st, arenaBox(), cfg);
    const Tilemap map = arenaBox();
    netclient::NetClient client(network.connect(), map, "solo");
    auto frames = [&](int n, const PlayerInput& in) {
        for (int i = 0; i < n; ++i) {
            clock += 1000.0 / 60.0;
            srv.tick();
            client.update(1.0 / 60.0, in);
        }
    };
    frames(30, {});
    REQUIRE(client.hasLocalPlayer());

    client.request(net::RequestKind::Pause);
    frames(5, {});
    REQUIRE(srv.paused());
    CHECK(client.serverPaused());
    const Tick serverTick = srv.world().tick();
    const Vec2 pos = client.localPlayer().pos;
    PlayerInput move{};
    move.moveX = 1.0f;
    frames(60, move); // the game stays frozen even if input arrives
    CHECK(srv.world().tick() == serverTick);
    CHECK(client.localPlayer().pos == pos);

    client.request(net::RequestKind::Resume);
    frames(60, move);
    CHECK_FALSE(srv.paused());
    CHECK(srv.world().tick() > serverTick + 50);
    CHECK(client.localPlayer().pos.x > pos.x + 20.0f);
    CHECK(client.totalCorrections() <= 1);

    client.request(net::RequestKind::God, 1);
    frames(5, move);
    CHECK(srv.world().players()[0].god);
    CHECK(client.localPlayer().god);
    client.request(net::RequestKind::God, 0);
    frames(5, move);
    CHECK_FALSE(client.localPlayer().god);
}

TEST_CASE("Netloop: a client recovers from a long hitch (inputs register again)") {
    for (const double hitchMs : {700.0, 1500.0, 4000.0}) {
        CAPTURE(hitchMs);
        Harness h(kBadLink, duelRules());
        auto& a = h.connect("alice", 60.0);
        h.run(1500.0);
        REQUIRE(a.net->hasLocalPlayer());
        a.input = PlayerInput{};
        a.input.moveX = 1.0f;
        h.run(500.0);

        a.stallUntilMs = h.clockMs + hitchMs;
        h.run(hitchMs);
        const std::uint64_t beforeRecovery = a.net->totalCorrections();
        h.run(2000.0);
        // A few corrections while catching up, not one per snapshot.
        CHECK(a.net->totalCorrections() - beforeRecovery <= 6);
        REQUIRE(a.net->state() == netclient::ConnectionState::Connected);
        CHECK(std::fabs(a.net->stats().inputSlack - 2.0f) < 3.0f);

        // Reverse: the server's player must follow within a moment.
        a.input.moveX = -1.0f;
        h.run(600.0);
        const Player& sp = h.server->world().players()[a.net->localSlot()];
        CHECK(sp.vel.x < 0.0f);
        CHECK(length(a.net->localPlayer().pos - sp.pos) < 20.0f);

        // And prediction settles again (no ongoing corrections).
        const std::uint64_t corr = a.net->totalCorrections();
        h.run(2000.0);
        CHECK(a.net->totalCorrections() - corr <= 2);
    }
}

TEST_CASE("Netloop: a mission over the loopback (shop, ready, kills, next stage)") {
    double clock = 0.0;
    net::LoopbackNetwork network({}, &clock);
    auto st = network.listen();

    const auto stageDef = [](Vec2 enemyPos) {
        StageDef s;
        s.name = "S";
        s.map = arenaBox();
        s.placed = {{EnemyType::Grunt, enemyPos, 3.14159f}};
        return s;
    };
    MissionDef mission;
    mission.id = "loop";
    mission.startHp = 5000;
    mission.startMoney = 300;
    mission.startOwned = kAllWeapons;
    mission.startReserve = {60, 34, 7};
    mission.stages = {stageDef({160.0f, 160.0f}), stageDef({170.0f, 160.0f})};
    const std::uint64_t hash = missionHash(mission);

    server::ServerConfig cfg;
    cfg.rules.mode = GameMode::Mission;
    cfg.maxPlayers = 1;
    cfg.snapshotInterval = 1;
    cfg.allowRequests = true;
    cfg.mission = mission;
    server::GameServer srv(*st, arenaBox(), cfg);
    const Tilemap map = arenaBox();
    netclient::NetClient client(network.connect(), map, "solo", hash);

    auto frames = [&](int n, auto&& input) {
        for (int i = 0; i < n; ++i) {
            clock += 1000.0 / 60.0;
            srv.tick();
            client.update(1.0 / 60.0, input());
        }
    };
    netclient::ViewState viewState;
    const auto view = [&]() -> const netclient::ViewState& {
        client.buildView(viewState);
        return viewState;
    };
    const auto none = [] { return PlayerInput{}; };
    frames(30, none);
    REQUIRE(client.state() == netclient::ConnectionState::Connected);
    CHECK(view().phase == MatchPhase::Shop);
    CHECK(view().stage == 0);

    client.request(net::RequestKind::Buy, static_cast<std::uint8_t>(ShopItem::MaxHp));
    frames(10, none);
    CHECK(client.localPlayer().maxHp == 5000 + kMaxHpStep);
    CHECK(client.localPlayer().money == 300 - kMaxHpPrices[0]);

    client.request(net::RequestKind::Ready, 1);
    frames(10, none);
    REQUIRE(view().phase == MatchPhase::Playing);
    REQUIRE(client.hasLocalPlayer());
    CHECK(client.localPlayer().alive);

    std::uint64_t combatCorrections = 0;
    int reloads = 0;
    // A few M4 rounds into the wall behind us and a tactical reload (the reserve
    // is limited, so prediction has to agree on it), then the enemy.
    bool warmedUp = false;
    const auto hunt = [&] {
        PlayerInput in{};
        in.weapon = static_cast<std::uint8_t>(WeaponType::AssaultRifle);
        const Player& p = client.localPlayer();
        if (!warmedUp) {
            in.aimAngle = 3.14159f;
            if (p.mag() > 24 && p.reloadTicks == 0) in.set(InputButton::Fire);
            else if (reloads == 0 && p.reloadTicks == 0) in.set(InputButton::Reload);
            warmedUp = reloads > 0;
            return in;
        }
        for (const Enemy& e : srv.world().enemies()) {
            if (!e.alive) continue;
            in.aimAngle = std::atan2(e.pos.y - p.pos.y, e.pos.x - p.pos.x);
            in.set(InputButton::Fire);
        }
        return in;
    };
    // Corrections while fighting, apart from the server-driven ones (spawn,
    // purchase, end-of-stage despawn and taking hits).
    for (int i = 0; i < 1200 && view().stage == 0; ++i) {
        const auto c0 = client.totalCorrections();
        const std::int32_t magBefore = client.localPlayer().mag();
        const std::int32_t hpBefore = client.localPlayer().hp;
        frames(1, hunt);
        const bool hit = client.localPlayer().hp != hpBefore; // server-only damage always corrects
        if (view().phase == MatchPhase::Playing && !hit) combatCorrections += client.totalCorrections() - c0;
        reloads += client.localPlayer().mag() > magBefore;
    }
    CHECK(view().stage == 1);
    CHECK(view().phase == MatchPhase::Shop);
    CHECK(client.localPlayer().money == 300 - kMaxHpPrices[0] + tuningFor(EnemyType::Grunt).bounty + kStageClearBonus);
    CHECK(reloads >= 1);
    CHECK(client.localPlayer().reserve[static_cast<std::size_t>(AmmoType::Rifle556)] < 60);
    CHECK(combatCorrections == 0);
}

namespace {

// Two tiny stages; the first enemy stands next to where the second player spawns.
MissionDef coopMission() {
    const auto stageDef = [](EnemyType type, Vec2 enemyPos) {
        StageDef s;
        s.name = "S";
        s.map = arenaBox();
        s.placed = {{type, enemyPos, 3.14159f}};
        return s;
    };
    MissionDef m;
    m.id = "coop";
    m.startHp = 100;
    m.startOwned = kAllWeapons;
    m.startReserve = {180, 34, 7};
    m.stages = {stageDef(EnemyType::Grunt, {230.0f, 160.0f}), stageDef(EnemyType::Grunt, {230.0f, 160.0f})};
    return m;
}

} // namespace

TEST_CASE("Netloop: a co-op mission over a bad link (content on join, ready, stages, leaving, restart)") {
    double clock = 0.0;
    net::LoopbackNetwork network(kBadLink, &clock);
    auto st = network.listen();
    const MissionDef mission = coopMission();
    server::ServerConfig cfg;
    cfg.rules.mode = GameMode::Mission;
    cfg.mapName = mission.id;
    cfg.seed = 5;
    cfg.mission = mission;
    server::GameServer srv(*st, Tilemap{}, cfg);

    struct Peer {
        Tilemap map; // filled in when the Welcome names the mission
        std::unique_ptr<netclient::NetClient> net;
        netclient::ViewState view;
        PlayerInput input;
        int resolved = 0;
        int cleared = 0;
    };
    std::array<Peer, 2> peers;
    const auto join = [&](Peer& p, const char* name) {
        p.net = std::make_unique<netclient::NetClient>(network.connect(), p.map, name);
        p.net->setContentResolver([&p, &mission](const net::Welcome& w) -> std::expected<std::uint64_t, std::string> {
            ++p.resolved;
            if (w.rules.mode != GameMode::Mission || w.mapNameView() != mission.id) return std::unexpected("unknown mission");
            p.map = mission.stages[0].map;
            return missionHash(mission);
        });
    };
    const auto frames = [&](int n) {
        for (int i = 0; i < n; ++i) {
            clock += 1000.0 / 60.0;
            srv.tick();
            for (Peer& p : peers) {
                if (!p.net) continue;
                p.net->update(1.0 / 60.0, p.input);
                p.net->buildView(p.view);
                for (const Event& e : p.net->events()) p.cleared += e.type == EventType::StageCleared;
            }
        }
    };
    // Player 0 shoots the enemy.
    const auto hunt = [&] {
        Peer& p = peers[0];
        p.input = {};
        p.input.weapon = static_cast<std::uint8_t>(WeaponType::AssaultRifle);
        for (const Enemy& e : p.view.enemies) {
            const Vec2 d = e.pos - p.net->localPlayer().pos;
            p.input.aimAngle = std::atan2(d.y, d.x);
            p.input.set(InputButton::Fire);
        }
    };
    const auto ready = [](Peer& p, std::uint8_t on = 1) { p.net->request(net::RequestKind::Ready, on); };

    join(peers[0], "ann");
    join(peers[1], "bob");
    frames(90);
    for (Peer& p : peers) {
        REQUIRE(p.net->state() == netclient::ConnectionState::Connected);
        CHECK(p.resolved == 1);
        CHECK(p.view.phase == MatchPhase::Shop);
    }

    // Ready shows on both screens, for the own player too, and can be taken back.
    const std::uint8_t a = peers[0].net->localSlot(), b = peers[1].net->localSlot();
    ready(peers[0]);
    frames(40);
    CHECK(srv.world().matchPhase() == MatchPhase::Shop);
    CHECK(peers[0].view.players[a].ready);
    CHECK(peers[1].view.players[a].ready);
    CHECK_FALSE(peers[0].view.players[b].ready);
    ready(peers[0], 0);
    frames(40);
    CHECK_FALSE(peers[1].view.players[a].ready);
    ready(peers[0]);
    ready(peers[1]);
    frames(40);
    REQUIRE(peers[0].view.phase == MatchPhase::Playing);
    REQUIRE(peers[1].view.players[a].alive);
    CHECK(peers[1].view.players[b].alive);
    CHECK(length(srv.world().players()[a].pos - srv.world().players()[b].pos) > 7.0f);

    for (int i = 0; i < 1800 && peers[0].view.stage == 0 && !peers[0].view.gameOver; ++i) {
        hunt();
        frames(1);
    }
    frames(40);
    REQUIRE(peers[0].view.stage == 1);
    CHECK(peers[1].view.stage == 1);
    for (const Peer& p : peers) CHECK(p.cleared == 1);
    const std::int32_t bounty = tuningFor(EnemyType::Grunt).bounty;
    CHECK(srv.world().players()[a].money == bounty + kStageClearBonus);
    CHECK(srv.world().players()[b].money == kStageClearBonus);

    // Ann waits for Bob, who leaves instead: the stage starts. She then does
    // nothing until the enemy gets her, and restarts.
    peers[0].input = {};
    ready(peers[0]);
    frames(40);
    CHECK(srv.world().matchPhase() == MatchPhase::Shop);
    peers[1].net->disconnect();
    peers[1].net.reset();
    frames(40);
    CHECK(srv.world().matchPhase() == MatchPhase::Playing);
    peers[0].net->request(net::RequestKind::Restart); // not while it's going
    frames(40);
    CHECK(srv.world().stage() == 1);
    for (int i = 0; i < 6000 && !peers[0].view.gameOver; ++i) {
        // Pacing in front of the enemy, so it notices.
        peers[0].input.moveX = (i / 40) % 2 == 0 ? 0.5f : -0.5f;
        frames(1);
    }
    REQUIRE(peers[0].view.gameOver);
    // Bob comes back: still failed, and either of them can restart.
    peers[1].map = {};
    join(peers[1], "bob");
    frames(90);
    REQUIRE(peers[1].net->state() == netclient::ConnectionState::Connected);
    CHECK(peers[1].view.gameOver);
    peers[1].net->request(net::RequestKind::Restart);
    frames(40);
    for (const Peer& p : peers) {
        CHECK(p.view.phase == MatchPhase::Shop);
        CHECK(p.view.stage == 0);
        CHECK_FALSE(p.view.gameOver);
    }
}

TEST_CASE("Netloop: joining a server whose content we don't have says so") {
    double clock = 0.0;
    net::LoopbackNetwork network({}, &clock);
    auto st = network.listen();
    server::ServerConfig cfg;
    cfg.rules.mode = GameMode::Mission;
    cfg.mapName = "secret";
    cfg.mission = coopMission();
    server::GameServer srv(*st, Tilemap{}, cfg);
    const Tilemap map = arenaBox();
    netclient::NetClient client(network.connect(), map, "x");
    client.setContentResolver([](const net::Welcome& w) -> std::expected<std::uint64_t, std::string> {
        return std::unexpected("unknown mission " + std::string(w.mapNameView()));
    });
    for (int i = 0; i < 30; ++i) {
        clock += 1000.0 / 60.0;
        srv.tick();
        client.update(1.0 / 60.0, PlayerInput{});
    }
    CHECK(client.state() == netclient::ConnectionState::Disconnected);
    CHECK(client.disconnectReason() == "unknown mission secret");
    CHECK(srv.playerCount() == 0);
}
