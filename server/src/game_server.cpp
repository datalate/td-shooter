#include "game_server.hpp"

#include <algorithm>
#include <chrono>
#include <format>
#include <thread>

namespace td::server {

namespace {

constexpr std::uint32_t kHelloTimeoutFrames = 5 * kTickRate;

// -127 is reserved for "no inputs yet".
std::int8_t clampSlack(std::int64_t v) noexcept { return static_cast<std::int8_t>(std::clamp<std::int64_t>(v, -126, 127)); }

} // namespace

GameServer::GameServer(net::Transport& transport, Tilemap map, ServerConfig config)
    : transport_(transport), config_(std::move(config)), world_(config_.seed, config_.rules) {
    config_.maxPlayers = std::clamp<std::size_t>(config_.maxPlayers, 1, World::kMaxPlayers);
    config_.snapshotInterval = std::max<std::uint8_t>(config_.snapshotInterval, 1);
    if (config_.mission) {
        mapHash_ = missionHash(*config_.mission);
        world_.setMission(std::move(*config_.mission));
        config_.mission.reset();
    } else {
        mapHash_ = map.contentHash();
        world_.setMap(std::move(map));
    }
    sessions_.reserve(World::kMaxPlayers * 2);
    eventHistory_.resize(kEventHistory);
    snapshot_.players.reserve(World::kMaxPlayers);
    snapshot_.enemies.reserve(World::kMaxEnemies);
    snapshot_.projectiles.reserve(256);
    snapshot_.events.reserve(net::kMaxSnapshotEvents);
    buffer_.reserve(4096);
}

std::size_t GameServer::playerCount() const noexcept {
    return static_cast<std::size_t>(std::ranges::count_if(sessions_, [](const Session& s) { return s.used && s.joined; }));
}

void GameServer::log(std::string_view msg) const {
    if (config_.log) config_.log(msg);
}

void GameServer::run(const std::atomic<bool>& stop) {
    using Clock = std::chrono::steady_clock;
    const auto dt = std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(kTickDtSeconds));
    auto next = Clock::now();
    while (!stop.load(std::memory_order_relaxed)) {
        tick();
        next += dt;
        const auto now = Clock::now();
        if (now - next > std::chrono::milliseconds(250)) next = now; // stalled (debugger, sleep): don't spiral
        std::this_thread::sleep_until(next);
    }
}

void GameServer::tick() {
    receive();
    if (!paused_) {
        gatherInputs();
        world_.step(stepInputs_);
        recordEvents();
    }
    sendSnapshots();
    transport_.flush();

    // Drop connections that never completed the handshake.
    for (Session& s : sessions_) {
        if (s.used && !s.joined && s.peer != net::kInvalidPeer && frame_ - s.connectedFrame > kHelloTimeoutFrames) {
            transport_.disconnect(s.peer);
            s.connectedFrame = frame_; // don't spam disconnects while waiting for the event
        }
    }
    ++frame_;
}

// ---- Receiving --------------------------------------------------------------

GameServer::Session* GameServer::sessionFor(net::PeerId peer) noexcept {
    for (Session& s : sessions_)
        if (s.used && s.peer == peer) return &s;
    return nullptr;
}

void GameServer::receive() {
    net::NetEvent ev;
    while (transport_.poll(ev)) {
        switch (ev.kind) {
        case net::NetEvent::Kind::Connected: onConnected(ev.peer); break;
        case net::NetEvent::Kind::Disconnected: onDisconnected(ev.peer); break;
        case net::NetEvent::Kind::Packet:
            if (Session* s = sessionFor(ev.peer)) onPacket(*s, ev.data);
            break;
        }
    }
}

void GameServer::onConnected(net::PeerId peer) {
    if (sessionFor(peer)) return;
    auto it = std::ranges::find_if(sessions_, [](const Session& s) { return !s.used; });
    if (it == sessions_.end()) it = sessions_.insert(sessions_.end(), Session{});
    *it = Session{};
    it->used = true;
    it->peer = peer;
    it->connectedFrame = frame_;
}

void GameServer::onDisconnected(net::PeerId peer) {
    Session* s = sessionFor(peer);
    if (!s) return;
    if (s->joined) {
        log(std::format("{} left (slot {})", s->name.view(), s->slot));
        world_.removePlayer(s->slot);
        net::encode(net::PlayerLeft{s->slot}, buffer_);
        broadcastReliable(s);
        if (playerCount() == 0) paused_ = false;
    }
    s->used = false;
}

void GameServer::onPacket(Session& s, std::span<const std::byte> data) {
    net::MsgType type{};
    if (!net::peekType(data, type)) return;
    switch (type) {
    case net::MsgType::Hello: {
        net::Hello hello;
        if (!net::decode(data, hello)) {
            net::encode(net::Reject{net::RejectReason::BadHello}, buffer_);
            sendReliable(s);
            transport_.disconnect(s.peer);
            return;
        }
        onHello(s, hello);
        break;
    }
    case net::MsgType::Input: {
        net::InputMsg msg;
        if (s.joined && net::decode(data, msg)) onInput(s, msg);
        break;
    }
    case net::MsgType::Request: {
        net::Request req;
        if (s.joined && net::decode(data, req)) onRequest(s, req);
        break;
    }
    default: break; // server-to-client types or garbage: ignore
    }
}

void GameServer::onHello(Session& s, const net::Hello& hello) {
    if (s.joined) return;
    auto reject = [&](net::RejectReason reason) {
        log(std::format("rejected '{}': {}", hello.name.view(), net::rejectReasonText(reason)));
        net::encode(net::Reject{reason}, buffer_);
        sendReliable(s);
        transport_.disconnect(s.peer);
    };
    if (hello.version != net::kProtocolVersion) return reject(net::RejectReason::VersionMismatch);
    if (playerCount() >= config_.maxPlayers) return reject(net::RejectReason::ServerFull);
    const EntityId id = world_.addPlayer();
    if (!id.valid()) return reject(net::RejectReason::ServerFull);

    s.joined = true;
    s.slot = static_cast<std::uint8_t>(id.index);
    s.name = hello.name;
    if (s.name.len == 0) s.name.set(std::format("player{}", s.slot + 1));
    s.ackSnapshot = world_.tick(); // nothing older is relevant to a newcomer
    s.viewLag = 0;
    log(std::format("{} joined (slot {}, {} players)", s.name.view(), s.slot, playerCount()));

    net::Welcome w;
    w.slot = s.slot;
    w.serverTick = world_.tick();
    w.matchSeed = world_.matchSeed();
    w.rules = world_.rules();
    w.mapHash = mapHash_;
    const std::size_t n = std::min(config_.mapName.size(), w.mapName.size());
    std::copy_n(config_.mapName.begin(), n, w.mapName.begin());
    w.mapNameLen = static_cast<std::uint8_t>(n);
    w.snapshotInterval = config_.snapshotInterval;
    net::encode(w, buffer_);
    sendReliable(s);

    // Roster: everyone (including themselves) to the newcomer, the newcomer to everyone else.
    for (const Session& o : sessions_) {
        if (!o.used || !o.joined) continue;
        net::PlayerJoined pj;
        pj.slot = o.slot;
        pj.name = o.name;
        net::encode(pj, buffer_);
        sendReliable(s);
    }
    net::PlayerJoined pj;
    pj.slot = s.slot;
    pj.name = s.name;
    net::encode(pj, buffer_);
    broadcastReliable(&s);
}

void GameServer::onInput(Session& s, const net::InputMsg& msg) {
    const Tick next = world_.tick();
    for (std::uint8_t i = 0; i < msg.count; ++i) {
        const PlayerInput& in = msg.inputs[i];
        // Late inputs still count for the slack/ack report: that's how a client
        // that fell behind learns how far, and catches up.
        if (!s.hasInput || in.tick > s.newestInput) s.newestInput = in.tick;
        s.hasInput = true;
        if (in.tick < next || in.tick >= next + kInputRing) continue; // too late / absurdly early
        const std::size_t idx = in.tick % kInputRing;
        s.inputs[idx] = in;
        s.inputTicks[idx] = in.tick + 1; // 0 = empty
    }
    if (msg.ackSnapshotTick <= next) s.ackSnapshot = std::max(s.ackSnapshot, msg.ackSnapshotTick);
    // The view tick belongs to the newest input in the packet.
    const Tick newestInMsg = msg.firstTick + msg.count - 1u;
    if (msg.count > 0 && msg.viewTick > 0 && msg.viewTick <= next && msg.viewTick <= newestInMsg)
        s.viewLag = std::min<Tick>(newestInMsg - msg.viewTick, 4u * World::kMaxRewindTicks);
}

void GameServer::onRequest(const Session& s, const net::Request& req) {
    const GameMode mode = world_.rules().mode;
    if (mode == GameMode::Mission) {
        if (req.kind == net::RequestKind::Buy) {
            if (req.arg < static_cast<std::uint8_t>(ShopItem::Count)) world_.buy(s.slot, static_cast<ShopItem>(req.arg));
            return;
        }
        if (req.kind == net::RequestKind::Sell) {
            if (req.arg < static_cast<std::uint8_t>(ShopItem::Count)) world_.sell(s.slot, static_cast<ShopItem>(req.arg));
            return;
        }
        if (req.kind == net::RequestKind::Ready) {
            world_.setReady(s.slot, req.arg != 0);
            return;
        }
        if (req.kind == net::RequestKind::Restart) {
            if (world_.gameOver() || world_.matchPhase() == MatchPhase::MissionComplete) {
                log(std::format("{} restarted the mission", s.name.view()));
                world_.restartMission();
                missionFailed_ = false;
                paused_ = false;
            }
            return;
        }
    }
    const bool singlePlayer = config_.allowRequests && playerCount() == 1;
    if (!singlePlayer || (mode != GameMode::Waves && mode != GameMode::Mission)) return;
    switch (req.kind) {
    case net::RequestKind::Pause: paused_ = true; break;
    case net::RequestKind::Resume: paused_ = false; break;
    case net::RequestKind::Restart:
        if (world_.gameOver()) {
            world_.restartWaves();
            paused_ = false;
        }
        break;
    case net::RequestKind::God: // testing cheat; arg = on/off
        world_.setGodMode(s.slot, req.arg != 0);
        break;
    case net::RequestKind::Buy:
    case net::RequestKind::Sell:
    case net::RequestKind::Ready: break;
    }
}

// ---- Simulation ---------------------------------------------------------------

void GameServer::gatherInputs() {
    const Tick t = world_.tick();
    stepInputs_.fill(PlayerInput{});
    for (Session& s : sessions_) {
        if (!s.used || !s.joined) continue;
        const std::size_t idx = t % kInputRing;
        PlayerInput in;
        if (s.inputTicks[idx] == t + 1) {
            in = s.inputs[idx];
            s.last = in;
        } else {
            in = fillMissingInput(s.last); // lost or late
        }
        in.tick = t;
        in.viewTick = (s.viewLag > 0 && t > s.viewLag) ? t - s.viewLag : 0;
        stepInputs_[s.slot] = in;
    }
}

void GameServer::recordEvents() {
    const Tick t = world_.tick();
    for (const Event& e : world_.events()) {
        eventHistory_[eventHead_] = {t, e};
        eventHead_ = (eventHead_ + 1) % kEventHistory;
        eventCount_ = std::min(eventCount_ + 1, kEventHistory);
        if (e.type == EventType::RoundEnded && config_.log) {
            std::string_view winner = "nobody";
            for (const Session& s : sessions_)
                if (s.used && s.joined && s.slot == e.value) winner = s.name.view();
            const auto players = world_.players();
            const std::uint32_t frags = e.value >= 0 && static_cast<std::size_t>(e.value) < players.size()
                                            ? players[static_cast<std::size_t>(e.value)].kills
                                            : 0;
            log(std::format("round over: {} wins with {} frags", winner, frags));
        } else if (e.type == EventType::RoundStarted) {
            log("new round");
        } else if (e.type == EventType::StageStarted) {
            log(std::format("stage {} started ({} players)", e.value + 1, playerCount()));
        } else if (e.type == EventType::StageCleared) {
            log(std::format("stage {} cleared", e.value + 1));
        } else if (e.type == EventType::MissionComplete) {
            log("mission complete");
        }
    }
    const bool failed = world_.mission() != nullptr && world_.gameOver();
    if (failed && !missionFailed_) log(std::format("mission failed on stage {}", world_.stage() + 1));
    missionFailed_ = failed;
}

// ---- Sending -------------------------------------------------------------------

void GameServer::sendReliable(const Session& s) {
    transport_.send(s.peer, net::Channel::Reliable, buffer_);
}

void GameServer::broadcastReliable(const Session* except) {
    for (const Session& s : sessions_)
        if (s.used && s.joined && &s != except) sendReliable(s);
}

void GameServer::sendSnapshots() {
    if (frame_ % config_.snapshotInterval != 0) return;
    if (playerCount() == 0) return;

    net::Snapshot& snap = snapshot_;
    const Tick now = world_.tick();
    snap.tick = now;
    snap.flags = static_cast<std::uint8_t>((paused_ ? net::kSnapPaused : 0u) | (world_.gameOver() ? net::kSnapGameOver : 0u));
    snap.phase = world_.matchPhase();
    snap.phaseTicks = world_.phaseTicks();
    snap.wave = static_cast<std::uint16_t>(std::min<std::uint32_t>(world_.wave(), 0xffff));
    snap.stage = static_cast<std::uint8_t>(std::min<std::uint32_t>(world_.stage(), 0xff));
    snap.pickupMask = world_.pickupMask();
    snap.enemiesRemaining =
        static_cast<std::uint16_t>(std::min<std::uint32_t>(world_.enemiesAlive() + world_.enemiesPendingSpawn(), 0xffff));
    snap.players.clear();
    for (const Player& p : world_.players())
        if (p.active) snap.players.push_back(net::toNet(p));
    snap.enemies.clear();
    for (const Enemy& e : world_.enemies())
        if (e.alive) snap.enemies.push_back(net::toNet(e));
    snap.projectiles.clear();
    for (const Projectile& p : world_.projectiles()) snap.projectiles.push_back(net::toNet(p));

    const Tick oldestAllowed = now > kMaxEventAge ? now - kMaxEventAge : 0;
    for (const Session& s : sessions_) {
        if (!s.used || !s.joined) continue;
        snap.ackInputTick = s.newestInput;
        // Inputs buffered ahead of the next tick to simulate (target ~2).
        snap.inputSlack = s.hasInput ? clampSlack(static_cast<std::int64_t>(s.newestInput) + 1 - static_cast<std::int64_t>(now))
                                     : std::int8_t{-127};
        snap.hasLocal = true;
        snap.local = world_.players()[s.slot];

        // Events the client hasn't acknowledged yet (resent until acked, up to a second).
        snap.events.clear();
        const Tick after = std::max(s.ackSnapshot, oldestAllowed);
        const std::size_t start = (eventHead_ + kEventHistory - eventCount_) % kEventHistory;
        std::size_t pending = 0;
        for (std::size_t i = 0; i < eventCount_; ++i) {
            const net::SnapEvent& se = eventHistory_[(start + i) % kEventHistory];
            pending += se.tick > after && se.tick <= now;
        }
        std::size_t skip = pending > net::kMaxSnapshotEvents ? pending - net::kMaxSnapshotEvents : 0; // keep the newest
        for (std::size_t i = 0; i < eventCount_; ++i) {
            const net::SnapEvent& se = eventHistory_[(start + i) % kEventHistory];
            if (se.tick <= after || se.tick > now) continue;
            if (skip > 0) {
                --skip;
                continue;
            }
            snap.events.push_back(se);
        }

        net::encode(snap, buffer_);
        transport_.send(s.peer, net::Channel::Unreliable, buffer_);
    }
}

} // namespace td::server
