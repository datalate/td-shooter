#include "net/protocol.hpp"
#include "net/serialize.hpp"
#include "net/transport.hpp"

#include <doctest/doctest.h>

#include <chrono>
#include <cmath>
#include <thread>
#include <vector>

using namespace td;
using namespace td::net;

namespace {

std::span<const std::byte> asBytes(const std::vector<std::byte>& v) { return {v.data(), v.size()}; }

Snapshot sampleSnapshot() {
    Snapshot s;
    s.tick = 1234;
    s.ackInputTick = 1236;
    s.inputSlack = 2;
    s.flags = kSnapPaused;
    s.phase = MatchPhase::Intermission;
    s.phaseTicks = 77;
    s.wave = 3;
    s.enemiesRemaining = 9;
    s.stage = 3;
    s.pickupMask = 0x8000'0000'0000'0005u;
    s.hasLocal = true;
    s.local.id = {2, 5};
    s.local.pos = {123.456f, 78.9f};
    s.local.prevPos = {122.0f, 78.0f};
    s.local.vel = {-3.25f, 99.5f};
    s.local.aim = 1.2345f;
    s.local.active = true;
    s.local.alive = true;
    s.local.hp = 73;
    s.local.ammo = {17, 9, 4};
    s.local.weapon = WeaponType::Shotgun;
    s.local.switchTicks = 11;
    s.local.reloadEmpty = true;
    s.local.triggerReleased = false;
    s.local.fireCooldown = 3;
    s.local.stowedCooldown = {5, 0, 41, 2};
    s.local.unpumpedMask = 0b0100;
    s.local.meleeCooldown = 9;
    s.local.meleeReleased = false;
    s.local.reloadTicks = 40;
    s.local.reloadTotal = 120;
    s.local.ticksSinceShot = 9;
    s.local.bloom = 0.0123f;
    s.local.invulnTicks = 2;
    s.local.spawnProtectTicks = 50;
    s.local.respawnTicks = 0;
    s.local.kills = 7;
    s.local.deaths = 4;
    s.local.money = 1234;
    s.local.maxHp = 150;
    s.local.hpUpgrades = 2;
    s.local.armor = 57;
    s.local.ownedMask = 0b101;
    s.local.god = true;
    s.local.reserve = {-1, 34, 7};

    NetPlayer p;
    p.slot = 2;
    p.generation = 5;
    p.flags = kPlayerAlive | kPlayerReloading | kPlayerReady;
    p.pos = {123.5f, 78.875f};
    p.aim = -2.0f;
    p.hp = 73;
    p.kills = 7;
    p.deaths = 4;
    s.players.push_back(p);
    p.slot = 9;
    p.flags = 0;
    p.respawnTicks = 120;
    s.players.push_back(p);

    NetEnemy e;
    e.index = 17;
    e.generation = 3;
    e.type = EnemyType::Rusher;
    e.state = AiState::Search;
    e.flags = kEnemyNoticing;
    e.pos = {500.0f, 300.0625f};
    e.aim = 0.5f;
    e.awareness = 0.6f;
    e.stateTicks = 400;
    e.hp = 55;
    s.enemies.push_back(e);

    NetProjectile pr;
    pr.id = 65530;
    pr.team = Team::Enemy;
    pr.ownerSlot = kNoSlot;
    pr.pos = {10.0f, 20.0f};
    pr.origin = {5.0f, 6.0f};
    pr.angle = 3.0f;
    s.projectiles.push_back(pr);

    SnapEvent ev;
    ev.tick = 1230;
    ev.event = {EventType::PlayerKilled, Team::Player, {2, 5}, {100.0f, 50.0f}, {0.6f, -0.8f}, kNoSlot};
    s.events.push_back(ev);
    ev.tick = 1234;
    ev.event = {EventType::ActionCycled, Team::Player, {}, {}, {}, 3, WeaponType::Shotgun, 2};
    s.events.push_back(ev);
    return s;
}

} // namespace

TEST_CASE("serialize: integers, floats and strings round-trip little-endian") {
    std::vector<std::byte> buf;
    ByteWriter w(buf);
    w.u8(0xab);
    w.u16(0x1234);
    w.u32(0xdeadbeef);
    w.u64(0x0123456789abcdefULL);
    w.i8(-5);
    w.i16(-1234);
    w.i32(-123456789);
    w.f32(3.5f);
    w.vec2({-1.25f, 1e6f});
    w.str("hello");
    CHECK(buf[1] == std::byte{0x34}); // little-endian

    ByteReader r(asBytes(buf));
    CHECK(r.u8() == 0xab);
    CHECK(r.u16() == 0x1234);
    CHECK(r.u32() == 0xdeadbeef);
    CHECK(r.u64() == 0x0123456789abcdefULL);
    CHECK(r.i8() == -5);
    CHECK(r.i16() == -1234);
    CHECK(r.i32() == -123456789);
    CHECK(r.f32() == 3.5f);
    const Vec2 v = r.vec2();
    CHECK(v.x == -1.25f);
    CHECK(v.y == 1e6f);
    std::array<char, 3> small{};
    CHECK(r.str(small) == 3); // truncated, but the whole string is consumed
    CHECK(small[2] == 'l');
    CHECK(r.ok());
    CHECK(r.atEnd());
    CHECK(r.u8() == 0); // past the end
    CHECK_FALSE(r.ok());
}

TEST_CASE("serialize: non-finite floats are rejected") {
    std::vector<std::byte> buf;
    ByteWriter w(buf);
    w.f32(std::numeric_limits<float>::quiet_NaN());
    ByteReader r(asBytes(buf));
    CHECK(r.f32() == 0.0f);
    CHECK_FALSE(r.ok());
}

TEST_CASE("serialize: quantization") {
    for (float x : {0.0f, 0.0625f, 17.3f, 1023.9f, 4095.9f}) CHECK(std::fabs(dequantizePos(quantizePos(x)) - x) <= 1.0f / 32.0f);
    CHECK(dequantizePos(quantizePos(-5.0f)) == 0.0f);
    for (float a = -3.14f; a < 3.14f; a += 0.1f) {
        const float d = dequantizeAngle(quantizeAngle(a));
        CHECK(std::fabs(std::remainder(d - a, kTwoPi)) < 1e-4f);
        // Idempotent: the client quantizes before predicting, the server re-quantizes nothing.
        CHECK(dequantizeAngle(quantizeAngle(d)) == d);
    }
    CHECK(dequantizeAngle(quantizeAngle(7.0f)) == doctest::Approx(7.0f - kTwoPi).epsilon(1e-3));
    CHECK(dequantizeAxis(quantizeAxis(1.0f)) == 1.0f);
    CHECK(dequantizeAxis(quantizeAxis(-1.0f)) == -1.0f);
    CHECK(dequantizeAxis(quantizeAxis(0.0f)) == 0.0f);
    CHECK(dequantizeAxis(quantizeAxis(5.0f)) == 1.0f);
}

TEST_CASE("protocol: quantizeInput is idempotent and matches the wire") {
    PlayerInput in;
    in.moveX = 0.7071f;
    in.moveY = -0.3f;
    in.aimAngle = 2.71828f;
    in.buttons = 0xff;
    quantizeInput(in);
    PlayerInput again = in;
    quantizeInput(again);
    CHECK(again.moveX == in.moveX);
    CHECK(again.aimAngle == in.aimAngle);
    CHECK(in.buttons == 0x0f);

    PlayerInput bad;
    bad.weapon = 200; // out of range from a hostile client: falls back to the rifle
    quantizeInput(bad);
    CHECK(bad.weapon == 0);
    in.weapon = static_cast<std::uint8_t>(WeaponType::Pistol);

    InputMsg m;
    m.ackSnapshotTick = 10;
    m.viewTick = 8;
    m.firstTick = 100;
    m.count = 2;
    m.inputs[0] = in;
    m.inputs[1] = in;
    m.inputs[1].buttons = static_cast<std::uint8_t>(InputButton::Fire);
    std::vector<std::byte> buf;
    encode(m, buf);
    InputMsg d;
    REQUIRE(decode(asBytes(buf), d));
    CHECK(d.ackSnapshotTick == 10);
    CHECK(d.viewTick == 8);
    CHECK(d.count == 2);
    CHECK(d.inputs[0].tick == 100);
    CHECK(d.inputs[1].tick == 101);
    CHECK(d.inputs[0].moveX == in.moveX);
    CHECK(d.inputs[0].moveY == in.moveY);
    CHECK(d.inputs[0].aimAngle == in.aimAngle);
    CHECK(d.inputs[1].has(InputButton::Fire));
    CHECK(d.inputs[0].weapon == static_cast<std::uint8_t>(WeaponType::Pistol));
}

TEST_CASE("protocol: names from the wire keep only printable ASCII") {
    // Written straight into the struct, as a modified client would send it.
    constexpr std::string_view kRaw = "\x1b[2J\nA\x7f\xc2\x9b" "b c";
    Name dirty;
    std::copy(kRaw.begin(), kRaw.end(), dirty.chars.begin());
    dirty.len = static_cast<std::uint8_t>(kRaw.size());

    std::vector<std::byte> buf;
    Hello h;
    h.name = dirty;
    encode(h, buf);
    Hello h2;
    REQUIRE(decode(asBytes(buf), h2));
    CHECK(h2.name.view() == "[2JAb c");

    PlayerJoined j;
    j.name = dirty;
    encode(j, buf);
    PlayerJoined j2;
    REQUIRE(decode(asBytes(buf), j2));
    CHECK(j2.name.view() == "[2JAb c");
}

TEST_CASE("protocol: small messages round-trip") {
    std::vector<std::byte> buf;
    MsgType t{};

    Hello h;
    h.name.set("Ann\x01ie the very long name");
    CHECK(h.name.view() == "Annie the very l");
    encode(h, buf);
    REQUIRE(peekType(asBytes(buf), t));
    CHECK(t == MsgType::Hello);
    Hello h2;
    REQUIRE(decode(asBytes(buf), h2));
    CHECK(h2.version == kProtocolVersion);
    CHECK(h2.name.view() == h.name.view());

    Welcome w;
    w.slot = 3;
    w.serverTick = 999;
    w.matchSeed = 0xfeedULL;
    w.rules.mode = GameMode::Deathmatch;
    w.rules.fragLimit = 10;
    w.mapHash = 42;
    const std::string_view mapName = "maps/arena.tmj";
    std::copy(mapName.begin(), mapName.end(), w.mapName.begin());
    w.mapNameLen = static_cast<std::uint8_t>(mapName.size());
    w.snapshotInterval = 2;
    encode(w, buf);
    Welcome w2;
    REQUIRE(decode(asBytes(buf), w2));
    CHECK(w2.slot == 3);
    CHECK(w2.serverTick == 999);
    CHECK(w2.matchSeed == 0xfeedULL);
    CHECK(w2.rules.mode == GameMode::Deathmatch);
    CHECK(w2.rules.fragLimit == 10);
    CHECK(w2.rules.timeLimitTicks == w.rules.timeLimitTicks);
    CHECK(w2.mapHash == 42);
    CHECK(w2.mapNameView() == mapName);
    CHECK(w2.snapshotInterval == 2);
    Hello wrong;
    CHECK_FALSE(decode(asBytes(buf), wrong)); // type mismatch

    encode(Reject{RejectReason::ServerFull}, buf);
    Reject rj;
    REQUIRE(decode(asBytes(buf), rj));
    CHECK(rj.reason == RejectReason::ServerFull);

    PlayerJoined pj;
    pj.slot = 15;
    pj.name.set("Bob");
    encode(pj, buf);
    PlayerJoined pj2;
    REQUIRE(decode(asBytes(buf), pj2));
    CHECK(pj2.slot == 15);
    CHECK(pj2.name.view() == "Bob");

    encode(PlayerLeft{4}, buf);
    PlayerLeft pl;
    REQUIRE(decode(asBytes(buf), pl));
    CHECK(pl.slot == 4);
    encode(PlayerLeft{200}, buf);
    CHECK_FALSE(decode(asBytes(buf), pl)); // slot out of range

    encode(Request{RequestKind::Restart}, buf);
    Request rq;
    REQUIRE(decode(asBytes(buf), rq));
    CHECK(rq.kind == RequestKind::Restart);
    encode(Request{RequestKind::Buy, 5}, buf);
    REQUIRE(decode(asBytes(buf), rq));
    CHECK(rq.kind == RequestKind::Buy);
    CHECK(rq.arg == 5);
    encode(Request{RequestKind::Sell, 1}, buf);
    REQUIRE(decode(asBytes(buf), rq));
    CHECK(rq.kind == RequestKind::Sell);
    CHECK(rq.arg == 1);
    buf.back() = std::byte{0}; // arg
    buf[buf.size() - 2] = std::byte{200}; // kind out of range
    CHECK_FALSE(decode(asBytes(buf), rq));
}

TEST_CASE("protocol: snapshot round-trip") {
    const Snapshot s = sampleSnapshot();
    std::vector<std::byte> buf;
    encode(s, buf);
    Snapshot d;
    REQUIRE(decode(asBytes(buf), d));

    CHECK(d.tick == s.tick);
    CHECK(d.ackInputTick == s.ackInputTick);
    CHECK(d.inputSlack == 2);
    CHECK(d.flags == kSnapPaused);
    CHECK(d.phase == MatchPhase::Intermission);
    CHECK(d.phaseTicks == 77);
    CHECK(d.wave == 3);
    CHECK(d.enemiesRemaining == 9);

    // The local player is bit-exact.
    REQUIRE(d.hasLocal);
    CHECK(d.local.id == s.local.id);
    CHECK(d.local.pos.x == s.local.pos.x);
    CHECK(d.local.pos.y == s.local.pos.y);
    CHECK(d.local.prevPos.x == s.local.prevPos.x);
    CHECK(d.local.vel.y == s.local.vel.y);
    CHECK(d.local.aim == s.local.aim);
    CHECK(d.local.active);
    CHECK(d.local.alive);
    CHECK(d.local.hp == 73);
    CHECK(d.local.ammo == s.local.ammo);
    CHECK(d.local.mag() == 4);
    CHECK(d.local.weapon == WeaponType::Shotgun);
    CHECK(d.local.switchTicks == 11);
    CHECK(d.local.reloadEmpty);
    CHECK_FALSE(d.local.triggerReleased);
    CHECK(d.local.fireCooldown == 3);
    CHECK(d.local.stowedCooldown == s.local.stowedCooldown);
    CHECK(d.local.unpumpedMask == 0b0100);
    CHECK(d.local.meleeCooldown == 9);
    CHECK_FALSE(d.local.meleeReleased);
    CHECK(d.local.reloadTicks == 40);
    CHECK(d.local.reloadTotal == 120);
    CHECK(d.local.ticksSinceShot == 9);
    CHECK(d.local.bloom == s.local.bloom);
    CHECK(d.local.invulnTicks == 2);
    CHECK(d.local.spawnProtectTicks == 50);
    CHECK(d.local.kills == 7);
    CHECK(d.local.deaths == 4);
    CHECK(d.stage == 3);
    CHECK(d.pickupMask == s.pickupMask);
    CHECK(d.local.money == 1234);
    CHECK(d.local.maxHp == 150);
    CHECK(d.local.hpUpgrades == 2);
    CHECK(d.local.armor == 57);
    CHECK(d.local.ownedMask == 0b101);
    CHECK(d.local.god);
    CHECK(d.local.reserve == s.local.reserve);

    REQUIRE(d.players.size() == 2);
    CHECK(d.players[0].slot == 2);
    CHECK(d.players[0].generation == 5);
    CHECK(d.players[0].flags == (kPlayerAlive | kPlayerReloading | kPlayerReady));
    CHECK(d.players[0].pos.x == 123.5f);
    CHECK(d.players[0].pos.y == 78.875f);
    CHECK(d.players[0].aim == doctest::Approx(-2.0f).epsilon(1e-3));
    CHECK(d.players[1].slot == 9);
    CHECK(d.players[1].respawnTicks == 120);

    REQUIRE(d.enemies.size() == 1);
    CHECK(d.enemies[0].index == 17);
    CHECK(d.enemies[0].type == EnemyType::Rusher);
    CHECK(d.enemies[0].state == AiState::Search);
    CHECK(d.enemies[0].flags == kEnemyNoticing);
    CHECK(d.enemies[0].pos.y == 300.0625f);
    CHECK(d.enemies[0].awareness == doctest::Approx(0.6f).epsilon(0.01));
    CHECK(d.enemies[0].stateTicks == 400);
    CHECK(d.enemies[0].hp == 55);

    REQUIRE(d.projectiles.size() == 1);
    CHECK(d.projectiles[0].id == 65530);
    CHECK(d.projectiles[0].team == Team::Enemy);
    CHECK(d.projectiles[0].ownerSlot == kNoSlot);
    CHECK(d.projectiles[0].origin.x == 5.0f);
    CHECK(d.projectiles[0].angle == doctest::Approx(3.0f).epsilon(1e-3));

    REQUIRE(d.events.size() == 2);
    CHECK(d.events[0].tick == 1230);
    CHECK(d.events[0].event.type == EventType::PlayerKilled);
    CHECK(d.events[0].event.entity == EntityId{2, 5});
    CHECK(d.events[0].event.value == kNoSlot);
    CHECK(d.events[0].event.dir.x == doctest::Approx(0.6f).epsilon(1e-3));
    CHECK(d.events[1].tick == 1234);
    CHECK_FALSE(d.events[1].event.entity.valid());
    CHECK(d.events[1].event.value == 3);
    CHECK(d.events[0].event.weapon == WeaponType::AssaultRifle);
    CHECK(d.events[1].event.type == EventType::ActionCycled);
    CHECK(d.events[1].event.weapon == WeaponType::Shotgun);
    CHECK(d.events[0].event.source == kNoSlot);
    CHECK(d.events[1].event.source == 2);

    // Decoding into a used snapshot replaces its contents.
    REQUIRE(decode(asBytes(buf), d));
    CHECK(d.players.size() == 2);
}

TEST_CASE("protocol: truncated and random packets are rejected without crashing") {
    std::vector<std::vector<std::byte>> packets(8);
    Hello h;
    h.name.set("X");
    encode(h, packets[0]);
    encode(Welcome{}, packets[1]);
    encode(Reject{}, packets[2]);
    encode(PlayerJoined{}, packets[3]);
    encode(PlayerLeft{}, packets[4]);
    encode(Request{}, packets[5]);
    InputMsg im;
    im.count = 3;
    encode(im, packets[6]);
    encode(sampleSnapshot(), packets[7]);

    Hello dh;
    Welcome dw;
    Reject dr;
    PlayerJoined dj;
    PlayerLeft dl;
    Request dq;
    InputMsg di;
    Snapshot ds;
    auto decodeAll = [&](std::span<const std::byte> b) {
        int okCount = 0;
        okCount += decode(b, dh);
        okCount += decode(b, dw);
        okCount += decode(b, dr);
        okCount += decode(b, dj);
        okCount += decode(b, dl);
        okCount += decode(b, dq);
        okCount += decode(b, di);
        okCount += decode(b, ds);
        return okCount;
    };

    for (const auto& p : packets) {
        CHECK(decodeAll(asBytes(p)) == 1);
        // Every strict prefix fails.
        for (std::size_t n = 0; n < p.size(); ++n) CHECK(decodeAll({p.data(), n}) == 0);
        // Trailing garbage fails.
        std::vector<std::byte> longer = p;
        longer.push_back(std::byte{0});
        CHECK(decodeAll(asBytes(longer)) == 0);
    }

    // Random bytes and random corruptions: never crash (run under ASan/UBSan).
    Rng rng{99};
    std::vector<std::byte> junk;
    for (int i = 0; i < 20000; ++i) {
        if (i % 2 == 0) {
            junk.resize(rng.next() % 200);
            for (auto& b : junk) b = static_cast<std::byte>(rng.next());
            if (!junk.empty()) junk[0] = static_cast<std::byte>(1 + rng.next() % 8);
        } else {
            junk = packets[rng.next() % packets.size()];
            const std::uint32_t flips = 1 + rng.next() % 4;
            for (std::uint32_t f = 0; f < flips; ++f)
                junk[rng.next() % junk.size()] = static_cast<std::byte>(rng.next());
        }
        (void)decodeAll(asBytes(junk));
    }
}

TEST_CASE("loopback: connect, exchange, ordering, disconnect") {
    double clock = 0.0;
    LoopbackNetwork net({.latencyMs = 50.0f, .jitterMs = 20.0f, .lossPct = 0.0f, .seed = 3}, &clock);
    auto server = net.listen();
    auto client = net.connect();
    NetEvent ev;
    CHECK_FALSE(server->poll(ev)); // latency
    clock = 100.0;
    REQUIRE(server->poll(ev));
    CHECK(ev.kind == NetEvent::Kind::Connected);
    const PeerId peer = ev.peer;
    REQUIRE(client->poll(ev));
    CHECK(ev.kind == NetEvent::Kind::Connected);

    // Reliable packets arrive in order despite jitter.
    for (std::uint8_t i = 0; i < 50; ++i) {
        const std::byte b{i};
        client->send(0, Channel::Reliable, {&b, 1});
    }
    clock = 200.0;
    for (std::uint8_t i = 0; i < 50; ++i) {
        REQUIRE(server->poll(ev));
        CHECK(ev.peer == peer);
        CHECK(ev.channel == Channel::Reliable);
        REQUIRE(ev.data.size() == 1);
        CHECK(ev.data[0] == std::byte{i});
    }
    CHECK_FALSE(server->poll(ev));

    // Unreliable: latest-wins, never goes backwards.
    for (std::uint8_t i = 0; i < 50; ++i) {
        const std::byte b{i};
        server->send(peer, Channel::Unreliable, {&b, 1});
        clock += 1.0;
    }
    clock += 100.0;
    int last = -1;
    int got = 0;
    while (client->poll(ev)) {
        CHECK(static_cast<int>(ev.data[0]) > last);
        last = static_cast<int>(ev.data[0]);
        ++got;
    }
    CHECK(got > 0);
    CHECK(last == 49);

    client.reset(); // goodbye
    clock += 100.0;
    REQUIRE(server->poll(ev));
    CHECK(ev.kind == NetEvent::Kind::Disconnected);
    CHECK(ev.peer == peer);
}

TEST_CASE("loopback: unreliable loss is roughly the configured rate; reliable is lossless") {
    double clock = 0.0;
    LoopbackNetwork net({.latencyMs = 0.0f, .jitterMs = 0.0f, .lossPct = 20.0f, .seed = 5}, &clock);
    auto server = net.listen();
    auto client = net.connect();
    NetEvent ev;
    while (server->poll(ev)) {}
    int unreliable = 0;
    int reliable = 0;
    for (int i = 0; i < 1000; ++i) {
        const std::byte b{1};
        client->send(0, Channel::Unreliable, {&b, 1});
        client->send(0, Channel::Reliable, {&b, 1});
        while (server->poll(ev)) (ev.channel == Channel::Reliable ? reliable : unreliable)++;
    }
    CHECK(reliable == 1000);
    CHECK(unreliable > 700);
    CHECK(unreliable < 900);
}

TEST_CASE("enet: localhost handshake and packets both ways") {
    std::string error;
    std::unique_ptr<Transport> server;
    std::uint16_t port = 0;
    for (std::uint16_t p = 47615; p < 47635 && !server; ++p) {
        server = listenEnet(p, 4, &error);
        port = p;
    }
    REQUIRE_MESSAGE(server, error);
    auto client = connectEnet("127.0.0.1", port, &error);
    REQUIRE_MESSAGE(client, error);

    bool serverConnected = false;
    bool clientConnected = false;
    bool serverGot = false;
    bool clientGot = false;
    PeerId peer = kInvalidPeer;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (std::chrono::steady_clock::now() < deadline && !(serverGot && clientGot)) {
        NetEvent ev;
        while (server->poll(ev)) {
            if (ev.kind == NetEvent::Kind::Connected) {
                serverConnected = true;
                peer = ev.peer;
                const std::byte hi[3]{std::byte{1}, std::byte{2}, std::byte{3}};
                server->send(peer, Channel::Unreliable, hi);
            } else if (ev.kind == NetEvent::Kind::Packet) {
                serverGot = ev.data.size() == 2 && ev.channel == Channel::Reliable;
            }
        }
        while (client->poll(ev)) {
            if (ev.kind == NetEvent::Kind::Connected) {
                clientConnected = true;
                const std::byte hi[2]{std::byte{7}, std::byte{8}};
                client->send(0, Channel::Reliable, hi);
            } else if (ev.kind == NetEvent::Kind::Packet) {
                clientGot = ev.data.size() == 3 && ev.channel == Channel::Unreliable;
            }
        }
        server->flush();
        client->flush();
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    CHECK(serverConnected);
    CHECK(clientConnected);
    CHECK(serverGot);
    CHECK(clientGot);

    // Graceful disconnect reaches the server.
    client.reset();
    bool sawDisconnect = false;
    const auto deadline2 = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (std::chrono::steady_clock::now() < deadline2 && !sawDisconnect) {
        NetEvent ev;
        while (server->poll(ev)) sawDisconnect |= ev.kind == NetEvent::Kind::Disconnected && ev.peer == peer;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    CHECK(sawDisconnect);
}

TEST_CASE("enet: connecting to a closed port reports a disconnect") {
    std::string error;
    auto client = connectEnet("127.0.0.1", 47699, &error);
    REQUIRE(client);
    // ENet gives up after its connect timeout (~5 s on default settings); we only
    // check that no Connected event is produced quickly and nothing crashes.
    NetEvent ev;
    bool connected = false;
    for (int i = 0; i < 50; ++i) {
        while (client->poll(ev)) connected |= ev.kind == NetEvent::Kind::Connected;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    CHECK_FALSE(connected);
}
