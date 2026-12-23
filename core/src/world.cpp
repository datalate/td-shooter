#include "core/world.hpp"

#include <algorithm>
#include <bit>
#include <limits>

namespace td {

namespace {

constexpr std::uint64_t kFnvOffset = 0xcbf29ce484222325ULL;
constexpr std::uint64_t kFnvPrime = 0x100000001b3ULL;

constexpr void hashU64(std::uint64_t& h, std::uint64_t v) noexcept {
    for (int i = 0; i < 8; ++i) {
        h ^= (v >> (i * 8)) & 0xffu;
        h *= kFnvPrime;
    }
}
void hashF(std::uint64_t& h, float f) noexcept { hashU64(h, std::bit_cast<std::uint32_t>(f)); }
void hashV(std::uint64_t& h, Vec2 v) noexcept {
    hashF(h, v.x);
    hashF(h, v.y);
}
void hashI(std::uint64_t& h, std::int64_t v) noexcept { hashU64(h, static_cast<std::uint64_t>(v)); }

} // namespace

World::World(std::uint64_t seed, MatchRules rules)
    : seed_(seed), rules_(rules), rng_(seed), players_(kMaxPlayers), enemies_(kMaxEnemies) {
    wavesEnabled_ = rules_.mode == GameMode::Waves;
    for (std::uint32_t i = 0; i < kMaxPlayers; ++i) players_[i].id = EntityId{i, 0};
    freeEnemySlots_.reserve(kMaxEnemies);
    for (std::uint32_t i = 0; i < kMaxEnemies; ++i) {
        enemies_[i].id = EntityId{i, 0};
        freeEnemySlots_.push_back(static_cast<std::uint32_t>(kMaxEnemies) - 1 - i); // pop lowest first
    }
    projectiles_.reserve(kMaxProjectiles);
    gridPositions_.reserve(kMaxEnemies);
    gridIds_.reserve(kMaxEnemies);
    events_.reserve(256);
}

void World::setMap(Tilemap map) {
    map_ = std::move(map);
    enemyGrid_.configure(map_.sizePixels(), 32.0f, kMaxEnemies);
    const auto tiles = static_cast<std::size_t>(map_.width()) * static_cast<std::size_t>(map_.height());
    flowField_.assign(tiles, 0xffff);
    flowQueue_.assign(tiles, 0);
}

EntityId World::addPlayer() {
    for (Player& p : players_) {
        if (p.active) continue;
        const EntityId id{p.id.index, p.id.generation + 1};
        p = Player{};
        p.id = id;
        p.active = true;
        spawnPlayer(p);
        return p.id;
    }
    return {};
}

void World::removePlayer(std::uint32_t slot) {
    if (slot >= players_.size()) return;
    Player& p = players_[slot];
    p.active = false;
    p.alive = false;
}

void World::spawnPlayer(Player& p) {
    const EntityId id = p.id;
    const std::uint32_t kills = p.kills;
    const std::uint32_t deaths = p.deaths;
    p = Player{};
    p.id = id;
    p.active = true;
    p.alive = true;
    p.kills = kills;
    p.deaths = deaths;
    p.hp = playerTuning_.maxHp;
    for (std::size_t w = 0; w < kWeaponCount; ++w) p.ammo[w] = kWeapons[w].magazine;
    p.pos = p.prevPos = pickSpawn(id.index);
    p.aim = p.pos.x < map_.sizePixels().x * 0.5f ? 0.0f : 3.14159265f; // face into the map
    if (rules_.mode == GameMode::Deathmatch) p.spawnProtectTicks = rules_.spawnProtectTicks;
    // Teleported: never rewind this player to where they were before.
    for (PlayerHistory& h : history_) h.aliveMask &= ~(1u << id.index);
    emit({EventType::PlayerSpawned, Team::Player, p.id, p.pos, {}, 0});
}

Vec2 World::pickSpawn(std::uint32_t forSlot) {
    const auto& spawns = map_.playerSpawns();
    if (rules_.mode != GameMode::Deathmatch || spawns.empty()) return map_.spawnPoint();

    // Farthest from the nearest living opponent; ties (e.g. nobody else alive)
    // are broken randomly so spawns vary.
    constexpr float kTieEpsilon = 1.0f;
    float bestScore = -1.0f;
    std::uint32_t ties = 0;
    std::size_t best = 0;
    for (std::size_t i = 0; i < spawns.size(); ++i) {
        float nearest = std::numeric_limits<float>::max();
        for (const Player& o : players_) {
            if (!o.active || !o.alive || o.id.index == forSlot) continue;
            nearest = std::min(nearest, length(o.pos - spawns[i]));
        }
        if (nearest > bestScore + kTieEpsilon) {
            bestScore = nearest;
            best = i;
            ties = 1;
        } else if (nearest >= bestScore - kTieEpsilon) {
            // Reservoir sampling among equally good spawns.
            if (rng_.next() % ++ties == 0) best = i;
        }
    }
    return spawns[best];
}

void World::restartWaves() {
    for (Enemy& e : enemies_) e.alive = false;
    freeEnemySlots_.clear();
    for (std::uint32_t i = 0; i < kMaxEnemies; ++i) freeEnemySlots_.push_back(static_cast<std::uint32_t>(kMaxEnemies) - 1 - i);
    enemiesAlive_ = 0;
    projectiles_.clear();
    wave_ = 0;
    spawnQueue_ = 0;
    spawnTimer_ = 0;
    intermission_ = 90;
    for (Player& p : players_) {
        if (!p.active) continue;
        p.kills = p.deaths = 0;
        spawnPlayer(p);
    }
}

std::uint32_t World::roundTicksLeft() const noexcept {
    if (rules_.mode != GameMode::Deathmatch || rules_.timeLimitTicks == 0) return 0;
    if (phase_ != MatchPhase::Playing) return 0;
    return rules_.timeLimitTicks > phaseTicks_ ? rules_.timeLimitTicks - phaseTicks_ : 0;
}

void World::stepMatch() {
    if (rules_.mode != GameMode::Deathmatch) return;
    if (phase_ == MatchPhase::Intermission) {
        if (phaseTicks_ > 0) --phaseTicks_;
        if (phaseTicks_ == 0) startRound();
        return;
    }
    ++phaseTicks_;
    for (Player& p : players_) {
        if (!p.active || p.alive) continue;
        if (p.respawnTicks == 0) spawnPlayer(p); // (the death tick itself doesn't count)
        else --p.respawnTicks;
    }
    if (rules_.timeLimitTicks > 0 && phaseTicks_ >= rules_.timeLimitTicks) endRound();
}

void World::endRound() {
    if (phase_ == MatchPhase::Intermission) return;
    // Winner: most kills, then fewest deaths, then lowest slot.
    std::uint8_t winner = kNoSlot;
    for (const Player& p : players_) {
        if (!p.active) continue;
        if (winner == kNoSlot) {
            winner = static_cast<std::uint8_t>(p.id.index);
            continue;
        }
        const Player& w = players_[winner];
        if (p.kills > w.kills || (p.kills == w.kills && p.deaths < w.deaths))
            winner = static_cast<std::uint8_t>(p.id.index);
    }
    phase_ = MatchPhase::Intermission;
    phaseTicks_ = std::max<std::uint32_t>(rules_.intermissionTicks, 1);
    emit({EventType::RoundEnded, Team::Player, {}, {}, {}, winner});
}

void World::startRound() {
    phase_ = MatchPhase::Playing;
    phaseTicks_ = 0;
    projectiles_.clear();
    for (Player& p : players_) {
        if (!p.active) continue;
        p.kills = p.deaths = 0;
        spawnPlayer(p);
    }
    emit({EventType::RoundStarted, Team::Player, {}, {}, {}, 0});
}

EntityId World::spawnEnemy(EnemyType type, Vec2 pos, std::optional<float> facing) {
    if (freeEnemySlots_.empty()) return {};
    const std::uint32_t slot = freeEnemySlots_.back();
    freeEnemySlots_.pop_back();

    Enemy& e = enemies_[slot];
    const EntityId id{slot, e.id.generation + 1};
    e = Enemy{};
    e.id = id;
    e.type = type;
    e.alive = true;
    e.hp = e.tuning().hp;
    e.pos = e.prevPos = e.lastSeen = pos;
    e.strafeSign = (rng_.next() & 1u) ? 1 : -1;
    const float randomFacing = rng_.range(-3.14159265f, 3.14159265f);
    e.aim = e.lookAngle = facing.value_or(randomFacing);
    e.attackCooldown = static_cast<std::uint16_t>(30 + rng_.next() % 60); // no instant shots on spawn
    ++enemiesAlive_;
    emit({EventType::EnemySpawned, Team::Enemy, id, pos, {}, static_cast<std::int32_t>(type)});
    return id;
}

void World::step(std::span<const PlayerInput> inputs) {
    events_.clear();

    const std::size_t n = std::min(inputs.size(), players_.size());
    for (std::size_t i = 0; i < players_.size(); ++i) {
        Player& p = players_[i];
        p.prevPos = p.pos;
        if (!p.active || !p.alive) continue;
        // Intermission freezes everyone: inputs are ignored (players coast to a stop).
        const bool frozen = phase_ != MatchPhase::Playing;
        stepPlayer(p, (i < n && !frozen) ? inputs[i] : PlayerInput{});
    }

    if (tick_ % 10 == 0) rebuildFlowField();
    rebuildEnemyGrid();
    stepEnemies();
    rebuildEnemyGrid(); // enemies moved; projectiles query fresh positions
    stepProjectiles();
    if (wavesEnabled_) stepWaves();
    stepMatch();

    ++tick_;
    recordPlayerHistory();
}

bool World::gameOver() const noexcept {
    if (rules_.mode != GameMode::Waves) return false;
    bool any = false;
    for (const Player& p : players_) {
        if (!p.active) continue;
        any = true;
        if (p.alive) return false;
    }
    return any;
}

std::uint64_t World::stateHash() const noexcept {
    std::uint64_t h = kFnvOffset;
    hashU64(h, tick_);
    hashU64(h, rng_.state());
    hashI(h, wave_);
    hashI(h, spawnQueue_);
    hashI(h, spawnTimer_);
    hashI(h, intermission_);
    hashU64(h, seed_);
    hashI(h, static_cast<int>(rules_.mode));
    hashI(h, static_cast<int>(phase_));
    hashI(h, phaseTicks_);
    hashI(h, nextProjectileId_);
    for (const Player& p : players_) {
        if (!p.active) continue;
        hashI(h, p.id.index);
        hashI(h, p.id.generation);
        hashV(h, p.pos);
        hashV(h, p.vel);
        hashF(h, p.aim);
        hashI(h, p.alive);
        hashI(h, p.hp);
        for (const std::int32_t a : p.ammo) hashI(h, a);
        hashI(h, p.fireCooldown);
        hashI(h, p.switchTicks);
        hashI(h, p.reloadEmpty);
        hashI(h, p.triggerReleased);
        hashI(h, p.reloadTicks);
        hashI(h, p.reloadTotal);
        hashI(h, p.ticksSinceShot);
        hashF(h, p.bloom);
        hashI(h, static_cast<int>(p.weapon));
        hashI(h, p.invulnTicks);
        hashI(h, p.kills);
        hashI(h, p.deaths);
        hashI(h, p.respawnTicks);
        hashI(h, p.spawnProtectTicks);
    }
    for (const Enemy& e : enemies_) {
        if (!e.alive) continue;
        hashI(h, e.id.index);
        hashI(h, e.id.generation);
        hashI(h, static_cast<int>(e.type));
        hashI(h, static_cast<int>(e.state));
        hashV(h, e.pos);
        hashV(h, e.vel);
        hashI(h, e.hp);
        hashI(h, e.attackCooldown);
        hashI(h, e.burstLeft);
        hashF(h, e.aim);
        hashF(h, e.lookAngle);
        hashF(h, e.awareness);
        hashV(h, e.lastSeen);
        hashI(h, e.stateTicks);
        hashI(h, e.aggroTicks);
        hashI(h, e.noticing);
    }
    for (const Projectile& pr : projectiles_) {
        hashV(h, pr.pos);
        hashV(h, pr.vel);
        hashI(h, pr.ticksLeft);
        hashV(h, pr.origin);
        hashI(h, pr.damage);
        hashI(h, pr.id);
        hashI(h, pr.ownerSlot);
        hashI(h, static_cast<int>(pr.team));
        hashI(h, pr.rewind);
    }
    for (const PlayerHistory& ph : history_) {
        hashI(h, ph.aliveMask);
        for (std::uint32_t i = 0; i < kMaxPlayers; ++i)
            if ((ph.aliveMask >> i) & 1u) hashV(h, ph.pos[i]);
    }
    return h;
}

} // namespace td
