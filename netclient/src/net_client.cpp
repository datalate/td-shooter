#include "netclient/net_client.hpp"

#include "core/collision.hpp"
#include "core/weapons.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>

namespace td::netclient {

namespace {

constexpr std::uint32_t kMaxCatchUpTicks = 30;   // per update; beyond that the clock jumps
constexpr float kHardResyncSlack = 8.0f;         // ticks of slack error that trigger a jump
constexpr float kMaxClockAdjust = 0.03f;         // +-3% tick rate nudging
constexpr float kMaxInterpDelay = 10.0f;         // ticks
constexpr double kErrorSmoothingSeconds = 0.1;   // correction offsets decay with this time constant
constexpr float kMaxSmoothedError = 32.0f;       // px; bigger corrections snap
constexpr double kRate = static_cast<double>(kTickRate);

float lerpAngle(float a, float b, float t) noexcept {
    float d = std::remainder(b - a, 6.28318530717958647692f);
    return a + d * t;
}

} // namespace

NetClient::NetClient(std::unique_ptr<net::Transport> transport, const Tilemap& map, std::string_view name,
                     std::optional<std::uint64_t> expectedMapHash)
    : transport_(std::move(transport)), map_(map), expectedMapHash_(expectedMapHash) {
    name_.set(name);
    for (net::Snapshot& s : ring_) {
        s.players.reserve(World::kMaxPlayers);
        s.enemies.reserve(64);
        s.projectiles.reserve(128);
        s.events.reserve(64);
    }
    ownProjectiles_.reserve(64);
    targets_.reserve(World::kMaxPlayers + World::kMaxEnemies);
    pending_.reserve(512);
    events_.reserve(256);
    buffer_.reserve(4096);
    projStamp_.assign(65536, 0);
    projIndex_.assign(65536, 0);
    if (!transport_) fail("no transport");
}

NetClient::~NetClient() {
    if (transport_ && state_ != ConnectionState::Disconnected) {
        transport_->disconnect(0);
        transport_->flush();
    }
}

void NetClient::fail(std::string_view reason) {
    if (state_ == ConnectionState::Disconnected) return;
    state_ = ConnectionState::Disconnected;
    reason_ = reason;
}

void NetClient::disconnect() {
    if (state_ == ConnectionState::Disconnected) return;
    transport_->disconnect(0);
    transport_->flush();
    fail("disconnected");
}

void NetClient::request(net::RequestKind kind, std::uint8_t arg) {
    if (state_ != ConnectionState::Connected) return;
    net::encode(net::Request{kind, arg}, buffer_);
    transport_->send(0, net::Channel::Reliable, buffer_);
}

std::string_view NetClient::playerName(std::uint8_t slot) const noexcept {
    return slot < names_.size() ? names_[slot].view() : std::string_view{};
}

const net::Snapshot* NetClient::latest() const noexcept {
    return ringCount_ ? &ring_[(ringHead_ + kSnapshotRing - 1) % kSnapshotRing] : nullptr;
}

bool NetClient::serverPaused() const noexcept {
    const net::Snapshot* s = latest();
    return s && (s->flags & net::kSnapPaused) != 0;
}

float NetClient::baseInterpDelay() const noexcept {
    // One snapshot interval plus margin for arrival jitter.
    const float jitterTicks = transport_->stats(0).rttVarianceMs * 0.06f;
    return static_cast<float>(welcome_.snapshotInterval) + 0.5f + std::min(jitterTicks, 4.0f);
}

float NetClient::targetSlack() const noexcept {
    const float jitterTicks = transport_->stats(0).rttVarianceMs * 0.06f;
    return 2.0f + std::min(jitterTicks, 4.0f);
}

float NetClient::predictionAlpha() const noexcept {
    if (!prediction_.started()) return 1.0f;
    const double a = predTime_ - static_cast<double>(prediction_.nextTick() - 1);
    return static_cast<float>(std::clamp(a, 0.0, 1.0));
}

// ---- Per frame ------------------------------------------------------------------

void NetClient::update(double dtSeconds, const PlayerInput& input) {
    events_.clear();
    ticksThisUpdate_ = 0;
    if (state_ == ConnectionState::Disconnected) return;

    receive();
    reconcileLatest();
    if (state_ == ConnectionState::Connected && welcomed_) {
        const bool paused = serverPaused();
        if (!paused) predTime_ += dtSeconds * kRate * static_cast<double>(clockRate_);
        predictTicks(input);
        advanceRenderTime(dtSeconds, paused);
        releaseEvents();
        const double decay = std::exp(-dtSeconds / kErrorSmoothingSeconds);
        errorOffset_ *= static_cast<float>(decay);
    }
    updateStats(dtSeconds);
    transport_->flush();
}

void NetClient::receive() {
    net::NetEvent ev;
    while (state_ != ConnectionState::Disconnected && transport_->poll(ev)) {
        switch (ev.kind) {
        case net::NetEvent::Kind::Connected: {
            net::Hello hello;
            hello.name = name_;
            net::encode(hello, buffer_);
            transport_->send(0, net::Channel::Reliable, buffer_);
            break;
        }
        case net::NetEvent::Kind::Disconnected:
            fail(welcomed_ ? "connection lost" : "could not connect");
            break;
        case net::NetEvent::Kind::Packet: onPacket(ev.data); break;
        }
    }
}

void NetClient::onPacket(std::span<const std::byte> data) {
    net::MsgType type{};
    if (!net::peekType(data, type)) return;
    switch (type) {
    case net::MsgType::Welcome: {
        net::Welcome w;
        if (!welcomed_ && net::decode(data, w)) onWelcome(w);
        break;
    }
    case net::MsgType::Reject: {
        net::Reject r;
        if (net::decode(data, r)) fail(net::rejectReasonText(r.reason));
        break;
    }
    case net::MsgType::PlayerJoined: {
        net::PlayerJoined pj;
        if (net::decode(data, pj)) names_[pj.slot] = pj.name;
        break;
    }
    case net::MsgType::PlayerLeft: {
        net::PlayerLeft pl;
        if (net::decode(data, pl)) names_[pl.slot] = {};
        break;
    }
    case net::MsgType::Snapshot:
        if (welcomed_) onSnapshot(data);
        break;
    default: break;
    }
}

void NetClient::onWelcome(const net::Welcome& w) {
    if (welcomed_) return;
    if (resolver_) {
        const auto hash = resolver_(w);
        if (!hash) {
            transport_->disconnect(0);
            fail(hash.error());
            return;
        }
        expectedMapHash_ = *hash;
    }
    if (w.mapHash != expectedMapHash_.value_or(map_.contentHash())) {
        transport_->disconnect(0);
        fail("server runs a different map");
        return;
    }
    welcome_ = w;
    welcomed_ = true;
    state_ = ConnectionState::Connected;
    // Our inputs need about one round trip (plus slack) to be in time.
    const double rttTicks = static_cast<double>(transport_->stats(0).rttMs) * kRate / 1000.0;
    predTime_ = static_cast<double>(w.serverTick) + rttTicks + static_cast<double>(targetSlack());
    interpDelay_ = baseInterpDelay();
    renderTime_ = static_cast<double>(w.serverTick) - static_cast<double>(interpDelay_);
    latestSnapTick_ = w.serverTick;
    lastEventTick_ = w.serverTick;
    slackAvg_ = targetSlack();
}

void NetClient::onSnapshot(std::span<const std::byte> data) {
    // Decode into scratch first: a bad or stale packet must not clobber the ring.
    if (!net::decode(data, scratch_)) return;
    if (ringCount_ > 0 && scratch_.tick < latestSnapTick_) return; // reordered
    if (ringCount_ > 0 && scratch_.tick == latestSnapTick_) {
        // Same tick again: the server is paused (the world doesn't step). Only
        // the flags can have changed; refresh the newest entry.
        std::swap(ring_[(ringHead_ + kSnapshotRing - 1) % kSnapshotRing], scratch_);
        timeSinceSnapshot_ = 0.0;
        return;
    }
    net::Snapshot& slot = ring_[ringHead_];
    std::swap(slot, scratch_); // swaps buffers, no allocation
    ringHead_ = (ringHead_ + 1) % kSnapshotRing;
    ringCount_ = std::min(ringCount_ + 1, kSnapshotRing);
    latestSnapTick_ = slot.tick;
    timeSinceSnapshot_ = 0.0;
    starvedThisGap_ = false;
    ++statsSnapshots_;

    // Events: each snapshot carries everything after our last ack, so anything
    // newer than what we've already taken is new.
    for (const net::SnapEvent& se : slot.events) {
        if (se.tick <= lastEventTick_ || isPredictedEvent(se.event)) continue;
        pending_.push_back(se);
    }
    lastEventTick_ = std::max(lastEventTick_, slot.tick);

    // Local player: checked once per receive batch, against the newest snapshot
    // (after a hitch many arrive at once; the older ones add nothing).
    reconcilePending_ = slot.hasLocal;
    syncClock(slot);
}

void NetClient::reconcileLatest() {
    if (!reconcilePending_) return;
    reconcilePending_ = false;
    const net::Snapshot* latestSnap = latest();
    if (latestSnap == nullptr || !latestSnap->hasLocal) return;
    const net::Snapshot& slot = *latestSnap;
    {
        if (!prediction_.started()) {
            prediction_.reset(slot.local, slot.tick);
            predTime_ = std::max(predTime_, static_cast<double>(slot.tick));
        } else if (slot.tick > 0) {
            const Player before = prediction_.current();
            if (prediction_.reconcile(slot.local, slot.tick - 1, welcome_.matchSeed, map_, tuning_)) {
                ++statsCorrections_;
                ++totalCorrections_;
                const Player& after = prediction_.current();
                const Vec2 jump = before.pos - after.pos;
                if (before.alive && after.alive) {
                    statsMaxCorrection_ = std::max(statsMaxCorrection_, length(jump));
                    largestCorrection_ = std::max(largestCorrection_, length(jump));
                }
                if (before.alive && after.alive && length(errorOffset_ + jump) < kMaxSmoothedError)
                    errorOffset_ += jump;
                else
                    errorOffset_ = {};
            }
        }
    }
}

void NetClient::syncClock(const net::Snapshot& snap) {
    if ((snap.flags & net::kSnapPaused) != 0) return;
    if (snap.inputSlack == -127) return; // the server has no inputs from us yet

    // Behind a tick the server has provably simulated (we stalled, e.g. a long
    // frame): our inputs can't be in time. Jump ahead now, whatever the guard says;
    // queued snapshots after a stall must not hold us back.
    const double rttTicks = static_cast<double>(transport_->stats(0).rttMs) * kRate / 1000.0;
    const double floorTime = static_cast<double>(snap.tick) + rttTicks + static_cast<double>(targetSlack());
    if (predTime_ < static_cast<double>(snap.tick)) {
        predTime_ = floorTime;
        resyncGuardTick_ = std::max(prediction_.nextTick(), static_cast<Tick>(predTime_)) + 1;
        slackAvg_ = targetSlack();
        clockRate_ = 1.0f;
        clockGuessed_ = true; // RTT is unreliable right after a stall
        return;
    }
    // Still measuring inputs sent before the last jump (with a timeout, in case
    // those never arrive).
    if (snap.ackInputTick < resyncGuardTick_ && predTime_ < static_cast<double>(resyncGuardTick_) + kRate) return;

    const float target = targetSlack();
    const auto slack = static_cast<float>(snap.inputSlack);
    if (std::fabs(slack - target) > (clockGuessed_ ? 1.0f : kHardResyncSlack)) {
        clockGuessed_ = false;
        predTime_ += static_cast<double>(target - slack);
        // The slack report is clamped (and stale after a long stall): never stay
        // behind what this snapshot proves the server has already simulated.
        predTime_ = std::max(predTime_, floorTime);
        resyncGuardTick_ = std::max(prediction_.nextTick(), static_cast<Tick>(std::max(predTime_, 0.0))) + 1;
        slackAvg_ = target;
        clockRate_ = 1.0f;
        return;
    }
    clockGuessed_ = false;
    slackAvg_ += (slack - slackAvg_) * 0.1f;
    clockRate_ = 1.0f + std::clamp((target - slackAvg_) * 0.01f, -kMaxClockAdjust, kMaxClockAdjust);
}

void NetClient::predictTicks(const PlayerInput& rawInput) {
    if (!prediction_.started()) return;
    const auto target = static_cast<Tick>(std::max(predTime_, 0.0));
    if (target >= prediction_.nextTick() + kMaxCatchUpTicks) {
        // Far behind (a hitch, or a clock resync forward): skip the gap instead of
        // simulating stale input for it. The server repeats our last input there;
        // the next snapshot corrects us. Never pull predTime_ back, or the client
        // stays behind and every input it sends arrives too late.
        prediction_.reset(prediction_.current(), target);
    }
    PlayerInput input = rawInput;
    net::quantizeInput(input); // simulate exactly what the server will receive

    const net::Snapshot* snap = latest();
    const bool frozen = snap && phaseFreezesPlayers(snap->phase);
    PlayerSimOutput out;
    while (static_cast<double>(prediction_.nextTick()) <= predTime_) {
        prediction_.step(input, frozen, welcome_.matchSeed, map_, tuning_, out);
        ++ticksThisUpdate_;
        for (std::uint8_t i = 0; i < out.eventCount; ++i) events_.push_back(out.events[i]);
        if (out.fired) {
            // Same as World::fireShot, but local and instant.
            const PlayerSimOutput::Shot& shot = out.shot;
            const WeaponDef& w = weaponDef(shot.weapon);
            events_.push_back({EventType::Shot, Team::Player, {}, shot.muzzle, fromAngle(shot.angle), welcome_.slot,
                               shot.weapon});
            if (const auto hit = raycastTiles(map_, shot.origin, shot.muzzle)) {
                events_.push_back({EventType::ProjectileHitWall, Team::Player, {}, hit->point, hit->normal, welcome_.slot});
            } else {
                for (std::uint8_t i = 0; i < shot.pellets && ownProjectiles_.size() < ownProjectiles_.capacity(); ++i) {
                    Projectile pr;
                    pr.pos = pr.prevPos = pr.origin = shot.muzzle;
                    pr.vel = fromAngle(shot.pelletAngles[i]) * w.bulletSpeed;
                    pr.team = Team::Player;
                    pr.ownerSlot = welcome_.slot;
                    pr.ticksLeft = w.bulletLifetime;
                    ownProjectiles_.push_back(pr);
                }
            }
        }
        stepOwnProjectiles(); // the server moves new bullets in their spawn tick too
    }
    if (ticksThisUpdate_ > 0) sendInputs();
}

void NetClient::stepOwnProjectiles() {
    for (std::size_t i = 0; i < ownProjectiles_.size();) {
        Projectile& pr = ownProjectiles_[i];
        pr.prevPos = pr.pos;
        const Vec2 from = pr.pos;
        const Vec2 to = pr.pos + pr.vel * kTickDt;
        const auto wallHit = raycastTiles(map_, from, to);
        float bestT = wallHit ? wallHit->t : std::numeric_limits<float>::max();
        bool hitTarget = false;
        for (const Aabb& box : targets_) {
            if (const auto t = segmentVsAabb(from, to, box); t && *t <= bestT) {
                bestT = *t;
                hitTarget = true;
            }
        }
        bool remove = false;
        if (hitTarget) {
            remove = true; // the server's hurt/death events show the hit
        } else if (wallHit) {
            events_.push_back({EventType::ProjectileHitWall, Team::Player, {}, wallHit->point, wallHit->normal, welcome_.slot});
            remove = true;
        } else {
            pr.pos = to;
            remove = --pr.ticksLeft == 0;
        }
        if (remove) {
            ownProjectiles_[i] = ownProjectiles_.back();
            ownProjectiles_.pop_back();
        } else {
            ++i;
        }
    }
}

void NetClient::sendInputs() {
    const Tick newest = prediction_.nextTick() - 1;
    std::uint8_t n = 0;
    // Stop at a gap: ticks we filled in ourselves aren't real inputs, and the server
    // would take their cleared trigger for a release. It fills them the same way.
    while (n < net::kMaxInputsPerPacket && newest >= n) {
        const PlayerInput* in = prediction_.inputAt(newest - n);
        if (!in || in->filled) break;
        ++n;
    }
    if (n == 0) return;
    inputMsg_.ackSnapshotTick = latestSnapTick_;
    inputMsg_.viewTick = static_cast<std::uint32_t>(std::max(renderTime_, 0.0));
    inputMsg_.firstTick = newest + 1 - n;
    inputMsg_.count = n;
    for (std::uint8_t i = 0; i < n; ++i) inputMsg_.inputs[i] = *prediction_.inputAt(inputMsg_.firstTick + i);
    net::encode(inputMsg_, buffer_);
    transport_->send(0, net::Channel::Unreliable, buffer_);
}

void NetClient::advanceRenderTime(double dt, bool paused) {
    if (!paused) {
        timeSinceSnapshot_ += dt;
        renderTime_ += dt * kRate;
    }
    const double target = static_cast<double>(latestSnapTick_) + timeSinceSnapshot_ * kRate - static_cast<double>(interpDelay_);
    const double diff = target - renderTime_;
    if (std::fabs(diff) > 6.0)
        renderTime_ = target;
    else
        renderTime_ += diff * std::min(1.0, dt * 3.0);

    const float base = baseInterpDelay();
    if (renderTime_ > static_cast<double>(latestSnapTick_)) {
        // Out of snapshots: never extrapolate. Buffer a bit more from now on.
        renderTime_ = static_cast<double>(latestSnapTick_);
        if (!starvedThisGap_ && !paused) {
            interpDelay_ = std::min(interpDelay_ + 0.5f, kMaxInterpDelay);
            starvedThisGap_ = true;
        }
    } else {
        interpDelay_ = std::max(base, interpDelay_ - static_cast<float>(dt) * 0.1f);
    }
}

bool NetClient::isPredictedEvent(const Event& e) const noexcept {
    const std::uint8_t slot = welcome_.slot;
    switch (e.type) {
    case EventType::Shot:
    case EventType::ProjectileHitWall: return e.team == Team::Player && e.value == slot;
    case EventType::ReloadStarted:
    case EventType::ReloadFinished:
    case EventType::WeaponSwitched:
    case EventType::ShellLoaded:
    case EventType::ActionCycled:
    case EventType::Melee:
    case EventType::DryFire: return e.team == Team::Player && e.entity.index == slot;
    default: return false;
    }
}

void NetClient::releaseEvents() {
    const std::uint32_t localIndex = welcome_.slot;
    std::size_t keep = 0;
    for (std::size_t i = 0; i < pending_.size(); ++i) {
        const net::SnapEvent& se = pending_[i];
        // Things happening to us are shown right away; the rest in sync with the
        // interpolated entities they belong to.
        const bool aboutUs = se.event.team == Team::Player && se.event.entity.index == localIndex &&
                             se.event.type != EventType::Shot;
        if (aboutUs || static_cast<double>(se.tick) <= renderTime_ + 1.0) {
            events_.push_back(se.event);
            if (aboutUs && se.event.type == EventType::PickedUp) {
                const std::vector<PickupSpawn>& pickups = map_.pickups();
                for (std::size_t k = 0; k < pickups.size() && k < kMaxPickups; ++k) {
                    if (pickups[k].pos.x != se.event.pos.x || pickups[k].pos.y != se.event.pos.y) continue;
                    takenMask_ |= std::uint64_t{1} << k;
                    takenTick_[k] = se.tick;
                    break;
                }
            }
        }
        else
            pending_[keep++] = se;
    }
    pending_.resize(keep);
}

void NetClient::updateStats(double dt) {
    statsTimer_ += dt;
    if (statsTimer_ < 1.0) return;
    const net::PeerStats ps = transport_->stats(0);
    stats_.rttMs = ps.rttMs;
    stats_.lossPct = ps.lossPct;
    stats_.snapshotsPerSec = static_cast<float>(statsSnapshots_ / statsTimer_);
    stats_.correctionsPerSec = static_cast<float>(statsCorrections_ / statsTimer_);
    stats_.maxCorrectionPx = statsMaxCorrection_;
    stats_.interpDelayTicks = interpDelay_;
    stats_.inputSlack = slackAvg_;
    stats_.clockRate = clockRate_;
    statsTimer_ = 0.0;
    statsSnapshots_ = 0;
    statsCorrections_ = 0;
    statsMaxCorrection_ = 0.0f;
}

// ---- View ----------------------------------------------------------------------

void NetClient::buildView(ViewState& v) {
    v.rules = welcome_.rules;
    v.localSlot = welcome_.slot;
    v.names = names_;
    v.enemies.clear();
    v.projectiles.clear();
    for (std::uint32_t i = 0; i < v.players.size(); ++i) {
        v.players[i] = Player{};
        v.players[i].id = {i, 0};
    }
    targets_.clear();
    const net::Snapshot* newest = latest();
    v.hasLocal = prediction_.started();
    v.pickupMask = 0;
    if (!newest) return;

    v.phase = newest->phase;
    v.phaseTicks = newest->phaseTicks;
    v.wave = newest->wave;
    v.enemiesRemaining = newest->enemiesRemaining;
    v.stage = newest->stage;
    v.paused = (newest->flags & net::kSnapPaused) != 0;
    v.gameOver = (newest->flags & net::kSnapGameOver) != 0;

    // Bracketing snapshots: a.tick <= renderTime < b.tick (or just the newest).
    const net::Snapshot* a = nullptr;
    const net::Snapshot* b = newest;
    for (std::size_t k = 0; k < ringCount_; ++k) {
        const net::Snapshot& s = ring_[(ringHead_ + kSnapshotRing - 1 - k) % kSnapshotRing];
        if (static_cast<double>(s.tick) <= renderTime_) {
            a = &s;
            break;
        }
        b = &s;
    }
    if (a == b) a = nullptr;
    float t = 1.0f;
    if (a) t = static_cast<float>(std::clamp((renderTime_ - a->tick) / static_cast<double>(b->tick - a->tick), 0.0, 1.0));
    const bool useA = a && t < 0.5f; // discrete state: nearest snapshot

    // Pickups as of render time, minus the ones we just took ourselves.
    const net::Snapshot& discrete = useA ? *a : *b;
    for (std::uint64_t m = takenMask_; m != 0; m &= m - 1) {
        const auto k = static_cast<std::size_t>(std::countr_zero(m));
        if (discrete.tick >= takenTick_[k]) takenMask_ &= ~(std::uint64_t{1} << k);
    }
    v.pickupMask = discrete.pickupMask & ~takenMask_;

    const bool dm = welcome_.rules.mode == GameMode::Deathmatch;
    const PlayerTuning& pt = tuning_;

    // Players (both lists are sorted by slot).
    std::size_t ai = 0;
    for (const net::NetPlayer& pb : b->players) {
        const net::NetPlayer* pa = nullptr;
        if (a) {
            while (ai < a->players.size() && a->players[ai].slot < pb.slot) ++ai;
            if (ai < a->players.size() && a->players[ai].slot == pb.slot && a->players[ai].generation == pb.generation)
                pa = &a->players[ai];
        }
        const net::NetPlayer& d = (useA && pa) ? *pa : pb;
        Player& p = v.players[pb.slot];
        p.id = {pb.slot, pb.generation};
        p.active = true;
        p.alive = (d.flags & net::kPlayerAlive) != 0;
        const bool sameLife = pa && ((pa->flags ^ pb.flags) & net::kPlayerAlive) == 0;
        p.pos = p.prevPos = sameLife ? lerp(pa->pos, pb.pos, t) : d.pos;
        p.aim = sameLife ? lerpAngle(pa->aim, pb.aim, t) : d.aim;
        p.hp = d.hp;
        p.weapon = d.weapon;
        p.spawnProtectTicks = (d.flags & net::kPlayerProtected) ? 1 : 0;
        p.reloadTicks = (d.flags & net::kPlayerReloading) ? 1 : 0;
        p.invulnTicks = (d.flags & net::kPlayerHurt) ? 1 : 0;
        p.kills = pb.kills;
        p.deaths = pb.deaths;
        p.ready = (pb.flags & net::kPlayerReady) != 0;
        p.respawnTicks = pb.respawnTicks;
        if (dm && p.alive && pb.slot != welcome_.slot) targets_.push_back(p.bounds(pt));
    }

    // Local player: prediction (smoothed), scores from the newest snapshot.
    if (v.hasLocal) {
        Player& p = v.players[welcome_.slot];
        const bool ready = p.ready; // server state, not predicted
        p = prediction_.current();
        p.ready = ready;
        p.pos += errorOffset_;
        p.prevPos += errorOffset_;
        p.active = true;
    }

    // Enemies (sorted by index).
    ai = 0;
    for (const net::NetEnemy& eb : b->enemies) {
        const net::NetEnemy* ea = nullptr;
        if (a) {
            while (ai < a->enemies.size() && a->enemies[ai].index < eb.index) ++ai;
            if (ai < a->enemies.size() && a->enemies[ai].index == eb.index && a->enemies[ai].generation == eb.generation)
                ea = &a->enemies[ai];
        }
        const net::NetEnemy& d = (useA && ea) ? *ea : eb;
        Enemy& e = v.enemies.emplace_back();
        e.id = {eb.index, eb.generation};
        e.type = eb.type;
        e.alive = true;
        e.state = d.state;
        e.seesTarget = (d.flags & net::kEnemySeesTarget) != 0;
        e.noticing = (d.flags & net::kEnemyNoticing) != 0;
        e.flashTicks = (d.flags & net::kEnemyFlash) ? 1 : 0;
        e.pos = e.prevPos = ea ? lerp(ea->pos, eb.pos, t) : eb.pos;
        e.aim = ea ? lerpAngle(ea->aim, eb.aim, t) : eb.aim;
        e.awareness = ea ? lerp(ea->awareness, eb.awareness, t) : eb.awareness;
        e.stateTicks = d.stateTicks;
        e.hp = d.hp;
        targets_.push_back(e.bounds());
    }

    // Projectiles: match by id; ours come from prediction instead.
    ++stamp_;
    if (stamp_ == 0) {
        std::ranges::fill(projStamp_, 0u);
        stamp_ = 1;
    }
    if (a) {
        for (std::size_t i = 0; i < a->projectiles.size(); ++i) {
            projStamp_[a->projectiles[i].id] = stamp_;
            projIndex_[a->projectiles[i].id] = static_cast<std::uint16_t>(i);
        }
    }
    for (const net::NetProjectile& pb : b->projectiles) {
        if (pb.team == Team::Player && pb.ownerSlot == welcome_.slot) continue;
        Projectile& pr = v.projectiles.emplace_back();
        const bool inA = a && projStamp_[pb.id] == stamp_;
        // New bullets fly out of their muzzle during the interval.
        const Vec2 from = inA ? a->projectiles[projIndex_[pb.id]].pos : pb.origin;
        pr.pos = pr.prevPos = lerp(from, pb.pos, t);
        pr.origin = pb.origin;
        pr.vel = fromAngle(pb.angle);
        pr.team = pb.team;
        pr.ownerSlot = pb.ownerSlot;
        pr.id = pb.id;
    }
    for (const Projectile& own : ownProjectiles_) v.projectiles.push_back(own);
}

} // namespace td::netclient
