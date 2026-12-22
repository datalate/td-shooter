#include "core/world.hpp"

#include <algorithm>
#include <bit>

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

World::World(std::uint64_t seed) : rng_(seed), players_(kMaxPlayers), enemies_(kMaxEnemies) {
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
        p.alive = true;
        p.hp = playerTuning_.maxHp;
        p.ammo = weaponDef(p.weapon).magazine;
        p.pos = p.prevPos = map_.spawnPoint();
        return p.id;
    }
    return {};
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
        stepPlayer(p, i < n ? inputs[i] : PlayerInput{});
    }

    if (tick_ % 10 == 0) rebuildFlowField();
    rebuildEnemyGrid();
    stepEnemies();
    rebuildEnemyGrid(); // enemies moved; projectiles query fresh positions
    stepProjectiles();
    if (wavesEnabled_) stepWaves();

    ++tick_;
}

bool World::gameOver() const noexcept {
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
    for (const Player& p : players_) {
        if (!p.active) continue;
        hashI(h, p.id.index);
        hashI(h, p.id.generation);
        hashV(h, p.pos);
        hashV(h, p.vel);
        hashF(h, p.aim);
        hashI(h, p.alive);
        hashI(h, p.hp);
        hashI(h, p.ammo);
        hashI(h, p.fireCooldown);
        hashI(h, p.reloadTicks);
        hashI(h, p.reloadTotal);
        hashI(h, p.ticksSinceShot);
        hashF(h, p.bloom);
        hashI(h, static_cast<int>(p.weapon));
        hashI(h, p.invulnTicks);
        hashI(h, p.kills);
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
    }
    return h;
}

} // namespace td
