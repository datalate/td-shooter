#include "core/world.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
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
    pickupsEnabled_ = rules_.mode != GameMode::Waves;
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
    pathField_.assign(tiles, 0xffff);
    flowQueue_.assign(tiles, 0);
    resetPickups();
}

EntityId World::addPlayer() {
    for (Player& p : players_) {
        if (p.active) continue;
        const EntityId id{p.id.index, p.id.generation + 1};
        p = Player{};
        p.id = id;
        p.active = true;
        if (mission_) {
            // Never spawned here: whoever joins mid-stage watches until the next
            // one starts. Stages already cleared pay their bonus, to catch up.
            giveMissionLoadout(p);
            p.money += static_cast<std::int32_t>(stage_) * kStageClearBonus;
            p.pos = p.prevPos = map_.spawnPoint();
            return p.id;
        }
        spawnPlayer(p);
        return p.id;
    }
    return {};
}

void World::removePlayer(std::uint32_t slot) {
    if (slot >= players_.size()) return;
    Player& p = players_[slot];
    if (!p.active) return;
    p.active = false;
    p.alive = false;
    p.ready = false;
    if (!mission_) return;
    // Everyone left: a fresh mission for whoever comes next.
    if (std::ranges::none_of(players_, &Player::active)) restartMission();
    else startIfAllReady(); // the others may only have been waiting for this one
}

void World::spawnPlayer(Player& p) {
    const Player old = p;
    const EntityId id = p.id;
    p = Player{};
    p.id = id;
    p.active = true;
    p.alive = true;
    p.kills = old.kills;
    p.deaths = old.deaths;
    p.god = old.god;
    if (mission_) {
        // The loadout carries over between stages; health is topped up.
        p.money = old.money;
        p.maxHp = old.maxHp;
        p.hpUpgrades = old.hpUpgrades;
        p.armor = old.armor; // carries over (damaged stays damaged)
        p.ownedMask = old.ownedMask;
        p.reserve = old.reserve;
        p.ammo = old.ammo;
        // Every owned gun starts the stage reloaded, from its spare rounds.
        for (std::size_t w = 0; w < kWeaponCount; ++w) {
            if (!p.owns(static_cast<WeaponType>(w))) continue;
            const std::int32_t need = kWeapons[w].magazine - p.ammo[w];
            if (need <= 0) continue;
            std::int32_t& spare = p.spareFor(static_cast<WeaponType>(w));
            const std::int32_t got = spare < 0 ? need : std::min(need, spare);
            if (spare >= 0) spare -= got;
            p.ammo[w] += got;
        }
        p.weapon = old.weapon;
        if (!p.owns(p.weapon))
            for (std::size_t w = 0; w < kWeaponCount; ++w)
                if (p.owns(static_cast<WeaponType>(w))) {
                    p.weapon = static_cast<WeaponType>(w);
                    break;
                }
    } else if (limitedLoadout()) {
        p.maxHp = playerTuning_.maxHp;
        p.ownedMask = kDeathmatchStartOwned;
        p.reserve = kDeathmatchStartReserve;
        for (std::size_t w = 0; w < kWeaponCount; ++w)
            p.ammo[w] = p.owns(static_cast<WeaponType>(w)) ? kWeapons[w].magazine : 0;
        p.weapon = WeaponType::Pistol;
    } else {
        p.maxHp = playerTuning_.maxHp;
        for (std::size_t w = 0; w < kWeaponCount; ++w) p.ammo[w] = kWeapons[w].magazine;
    }
    p.hp = p.maxHp;
    p.pos = p.prevPos = pickSpawn(id.index);
    p.aim = p.pos.x < map_.sizePixels().x * 0.5f ? 0.0f : 3.14159265f; // face into the map
    if (rules_.mode == GameMode::Deathmatch) p.spawnProtectTicks = rules_.spawnProtectTicks;
    // Teleported: never rewind this player to where they were before.
    for (PlayerHistory& h : history_) h.aliveMask &= ~(1u << id.index);
    emit({EventType::PlayerSpawned, Team::Player, p.id, p.pos, {}, 0});
}

// Slot 0 stands on the map's spawn point, the others on the closest floor tiles
// around it (by walking distance).
Vec2 World::missionSpawn(std::uint32_t slot) const noexcept {
    struct Cell {
        int x, y;
    };
    const Vec2 origin = map_.spawnPoint();
    if (slot == 0 || slot >= kMaxPlayers) return origin;
    std::array<Cell, kMaxPlayers> cells{};
    std::size_t count = 0;
    cells[count++] = {static_cast<int>(std::floor(origin.x / kTileSize)), static_cast<int>(std::floor(origin.y / kTileSize))};
    constexpr std::array<Cell, 4> kDirs{{{1, 0}, {-1, 0}, {0, 1}, {0, -1}}};
    for (std::size_t head = 0; head < count; ++head) {
        for (const Cell d : kDirs) {
            const Cell c{cells[head].x + d.x, cells[head].y + d.y};
            if (map_.solid(c.x, c.y)) continue;
            const auto end = cells.begin() + static_cast<std::ptrdiff_t>(count);
            if (std::any_of(cells.begin(), end, [c](Cell o) { return o.x == c.x && o.y == c.y; })) continue;
            if (count == slot) return {(static_cast<float>(c.x) + 0.5f) * kTileSize, (static_cast<float>(c.y) + 0.5f) * kTileSize};
            cells[count++] = c;
        }
    }
    return origin; // a tiny pocket: share the spot
}

Vec2 World::pickSpawn(std::uint32_t forSlot) {
    if (mission_) return missionSpawn(forSlot);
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

void World::clearEnemies() noexcept {
    for (Enemy& e : enemies_) e.alive = false;
    freeEnemySlots_.clear();
    for (std::uint32_t i = 0; i < kMaxEnemies; ++i) freeEnemySlots_.push_back(static_cast<std::uint32_t>(kMaxEnemies) - 1 - i);
    enemiesAlive_ = 0;
    projectiles_.clear();
}

void World::restartWaves() {
    clearEnemies();
    wave_ = 0;
    spawnQueue_ = 0;
    spawnTimer_ = 0;
    intermission_ = 90;
    resetPickups();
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
    if (mission_) {
        stepMission();
        return;
    }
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
    resetPickups();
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
    e.pos = e.prevPos = e.lastSeen = e.home = pos;
    e.strafeSign = (rng_.next() & 1u) ? 1 : -1;
    const float randomFacing = rng_.range(-3.14159265f, 3.14159265f);
    e.aim = e.lookAngle = facing.value_or(randomFacing);
    e.attackCooldown = static_cast<std::uint16_t>(30 + rng_.next() % 60); // no instant shots on spawn
    ++enemiesAlive_;
    emit({EventType::EnemySpawned, Team::Enemy, id, pos, {}, static_cast<std::int32_t>(type)});
    return id;
}

void World::step(std::span<const PlayerInput> inputs) {
    // Drop the last step's events; keep those emitted since (startStage(), buy()).
    events_.erase(events_.begin(), events_.begin() + static_cast<std::ptrdiff_t>(stepEventsEnd_));

    const std::size_t n = std::min(inputs.size(), players_.size());
    for (std::size_t i = 0; i < players_.size(); ++i) {
        Player& p = players_[i];
        p.prevPos = p.pos;
        if (!p.active || !p.alive) continue;
        // Intermission etc. freeze everyone: inputs are ignored (players coast to a stop).
        const bool frozen = phaseFreezesPlayers(phase_);
        stepPlayer(p, (i < n && !frozen) ? inputs[i] : PlayerInput{});
    }
    stepPickups();

    if (tick_ % 10 == 0) rebuildFlowField();
    rebuildEnemyGrid();
    stepEnemies();
    rebuildEnemyGrid(); // enemies moved; projectiles query fresh positions
    stepProjectiles();
    if (wavesEnabled_) stepWaves();
    stepMatch();

    ++tick_;
    recordPlayerHistory();
    stepEventsEnd_ = events_.size();
}

bool World::gameOver() const noexcept {
    if (mission_) {
        if (phase_ != MatchPhase::Playing) return false;
    } else if (rules_.mode != GameMode::Waves) {
        return false;
    }
    bool any = false;
    for (const Player& p : players_) {
        if (!p.active) continue;
        any = true;
        if (p.alive) return false;
    }
    return any;
}

// ---- Pickups -------------------------------------------------------------------

bool World::limitedLoadout() const noexcept {
    return rules_.mode == GameMode::Deathmatch && !map_.pickups().empty();
}

void World::resetPickups() noexcept { pickupTimer_.fill(0); }

std::uint64_t World::pickupMask() const noexcept {
    if (!pickupsEnabled_) return 0;
    std::uint64_t mask = 0;
    const std::size_t n = std::min(map_.pickups().size(), kMaxPickups);
    for (std::size_t i = 0; i < n; ++i)
        if (pickupTimer_[i] == 0) mask |= std::uint64_t{1} << i;
    return mask;
}

void World::stepPickups() {
    if (!pickupsEnabled_) return;
    if (phase_ != MatchPhase::Playing && phase_ != MatchPhase::StageCleared) return;
    const std::span<const PickupSpawn> pickups = map_.pickups();
    const std::size_t n = std::min(pickups.size(), kMaxPickups);
    for (std::size_t i = 0; i < n; ++i) {
        std::uint16_t& timer = pickupTimer_[i];
        if (timer == kPickupGone) continue;
        if (timer > 0) {
            --timer;
            continue;
        }
        const PickupSpawn& pk = pickups[i];
        const Aabb box{pk.pos, {kPickupHalfExtent, kPickupHalfExtent}};
        for (Player& p : players_) {
            if (!p.active || !p.alive || !overlaps(p.bounds(playerTuning_), box)) continue;
            if (!applyPickup(p, pk.type)) continue;
            timer = mission_ ? kPickupGone : std::max<std::uint16_t>(pickupDef(pk.type).respawnTicks, 1);
            Event e{EventType::PickedUp, Team::Player, p.id, pk.pos, {}, static_cast<std::int32_t>(pk.type)};
            e.source = static_cast<std::uint8_t>(p.id.index);
            emit(e);
            break;
        }
    }
}

// ---- Mission -------------------------------------------------------------------

namespace {
constexpr std::uint16_t kStageClearedTicks = 150;     // "stage clear" pause before the shop
constexpr std::uint16_t kRandomSpawnMinTiles = 12;    // path distance from the players
constexpr std::uint16_t kRandomSpawnFallbackTiles = 5; // small maps: accept closer after a while
constexpr float kRandomSpawnSpacing = 16.0f;          // px between enemies
} // namespace

void World::setMission(MissionDef mission) {
    if (mission.stages.empty()) return;
    mission_ = std::move(mission);
    rules_.mode = GameMode::Mission;
    wavesEnabled_ = false;
    pickupsEnabled_ = true;
    restartMission();
}

bool World::setGodMode(std::uint32_t slot, bool on) noexcept {
    if (slot >= players_.size() || !players_[slot].active) return false;
    players_[slot].god = on;
    return true;
}

void World::giveMissionLoadout(Player& p) const noexcept {
    const MissionDef& m = *mission_;
    p.money = m.startMoney;
    p.maxHp = p.hp = m.startHp;
    p.hpUpgrades = 0;
    p.armor = 0;
    p.ownedMask = m.startOwned;
    p.reserve = m.startReserve;
    bool picked = false;
    for (std::size_t w = 0; w < kWeaponCount; ++w) {
        const bool owned = p.owns(static_cast<WeaponType>(w));
        p.ammo[w] = owned ? kWeapons[w].magazine : 0;
        if (owned && !picked) {
            p.weapon = static_cast<WeaponType>(w);
            picked = true;
        }
    }
}

void World::restartMission() {
    if (!mission_) return;
    stage_ = 0;
    for (Player& p : players_) {
        if (!p.active) continue;
        p.kills = p.deaths = 0;
        giveMissionLoadout(p);
    }
    enterShop();
}

void World::enterShop() {
    const StageDef& stage = mission_->stages[stage_];
    setMap(stage.map);
    placeRandomPickups(map_, stage, seed_, stage_); // the client does the same (see placeRandomPickups)
    resetPickups();
    clearEnemies();
    for (Player& p : players_) {
        if (!p.active) continue;
        p.alive = false;
        p.ready = false;
        p.vel = {};
        p.pos = p.prevPos = map_.spawnPoint();
        p.reloadTicks = p.reloadTotal = 0;
        p.reloadEmpty = false;
    }
    for (PlayerHistory& h : history_) h.aliveMask = 0;
    phase_ = MatchPhase::Shop;
    phaseTicks_ = 0;
}

bool World::startStage() {
    if (!mission_ || phase_ != MatchPhase::Shop) return false;
    phase_ = MatchPhase::Playing;
    phaseTicks_ = 0;
    for (Player& p : players_)
        if (p.active) spawnPlayer(p);
    spawnStageEnemies(mission_->stages[stage_]);
    emit({EventType::StageStarted, Team::Player, {}, {}, {}, static_cast<std::int32_t>(stage_)});
    return true;
}

bool World::setReady(std::uint32_t slot, bool ready) {
    if (!mission_ || phase_ != MatchPhase::Shop || slot >= players_.size() || !players_[slot].active) return false;
    players_[slot].ready = ready;
    startIfAllReady();
    return true;
}

bool World::startIfAllReady() {
    if (phase_ != MatchPhase::Shop) return false;
    for (const Player& p : players_)
        if (p.active && !p.ready) return false;
    return startStage();
}

void World::spawnStageEnemies(const StageDef& stage) {
    for (const EnemyPlacement& e : stage.placed) spawnEnemy(e.type, e.pos, e.facing);

    // Random spawns: floor tiles far enough (by path) from the players, never in
    // walls or unreachable pockets, spaced apart.
    rebuildFlowField();
    const auto tileCount = static_cast<std::uint32_t>(flowField_.size());
    if (tileCount == 0) return;
    const int w = map_.width();
    for (const RandomSpawn& rs : stage.random) {
        for (std::uint16_t n = 0; n < rs.count; ++n) {
            for (int attempt = 0; attempt < 256; ++attempt) {
                const std::uint32_t idx = rng_.next() % tileCount;
                const std::uint16_t dist = flowField_[idx];
                const std::uint16_t minDist = attempt < 160 ? kRandomSpawnMinTiles : kRandomSpawnFallbackTiles;
                if (dist == 0xffff || dist < minDist) continue;
                const Vec2 pos{(static_cast<float>(static_cast<int>(idx) % w) + 0.5f) * kTileSize,
                               (static_cast<float>(static_cast<int>(idx) / w) + 0.5f) * kTileSize};
                bool crowded = false;
                for (const Enemy& o : enemies_)
                    if (o.alive && lengthSq(o.pos - pos) < kRandomSpawnSpacing * kRandomSpawnSpacing) crowded = true;
                if (crowded) continue;
                spawnEnemy(rs.type, pos);
                break;
            }
        }
    }
}

bool World::buy(std::uint32_t slot, ShopItem item) {
    if (!mission_ || phase_ != MatchPhase::Shop || slot >= players_.size()) return false;
    Player& p = players_[slot];
    if (!p.active || !applyPurchase(p, item)) return false;
    emit({EventType::Purchased, Team::Player, p.id, p.pos, {}, static_cast<std::int32_t>(item)});
    return true;
}

bool World::sell(std::uint32_t slot, ShopItem item) {
    if (!mission_ || phase_ != MatchPhase::Shop || slot >= players_.size()) return false;
    Player& p = players_[slot];
    if (!p.active || !applySale(p, item)) return false;
    emit({EventType::Sold, Team::Player, p.id, p.pos, {}, static_cast<std::int32_t>(item)});
    return true;
}

void World::stepMission() {
    switch (phase_) {
    case MatchPhase::Playing: {
        ++phaseTicks_;
        bool anyAlive = false;
        for (const Player& p : players_) anyAlive = anyAlive || (p.active && p.alive);
        if (enemiesAlive_ == 0 && anyAlive) {
            phase_ = MatchPhase::StageCleared;
            phaseTicks_ = kStageClearedTicks;
            emit({EventType::StageCleared, Team::Player, {}, {}, {}, static_cast<std::int32_t>(stage_)});
            for (Player& p : players_) {
                if (!p.active) continue;
                p.money += kStageClearBonus;
                emit({EventType::MoneyEarned, Team::Player, p.id, p.pos, {}, kStageClearBonus});
            }
        }
        break;
    }
    case MatchPhase::StageCleared:
        if (phaseTicks_ > 0) --phaseTicks_;
        if (phaseTicks_ > 0) break;
        if (stage_ + 1 >= mission_->stages.size()) {
            phase_ = MatchPhase::MissionComplete;
            emit({EventType::MissionComplete, Team::Player, {}, {}, {}, static_cast<std::int32_t>(stage_)});
        } else {
            ++stage_;
            enterShop();
        }
        break;
    case MatchPhase::Shop:
    case MatchPhase::MissionComplete:
    case MatchPhase::Intermission:
        break;
    }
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
    hashI(h, mission_.has_value());
    hashI(h, stage_);
    hashI(h, pickupsEnabled_);
    for (std::size_t i = 0; i < map_.pickups().size() && i < kMaxPickups; ++i) hashI(h, pickupTimer_[i]);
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
        for (const std::uint16_t c : p.stowedCooldown) hashI(h, c);
        hashI(h, p.unpumpedMask);
        hashI(h, p.switchTicks);
        hashI(h, p.reloadEmpty);
        hashI(h, p.triggerReleased);
        hashI(h, p.meleeReleased);
        hashI(h, p.meleeCooldown);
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
        hashI(h, p.money);
        hashI(h, p.maxHp);
        hashI(h, p.hpUpgrades);
        hashI(h, p.armor);
        hashI(h, p.god ? 1 : 0);
        hashI(h, p.ready ? 1 : 0);
        hashI(h, p.ownedMask);
        for (const std::int32_t r : p.reserve) hashI(h, r);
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
        hashV(h, e.home);
        hashV(h, e.waypoint);
        hashI(h, e.detour);
        hashI(h, e.returning);
        hashI(h, e.pathTicks);
        hashI(h, e.stateTicks);
        hashI(h, e.aggroTicks);
        hashI(h, e.noticing);
        hashI(h, e.seesTarget);
        hashI(h, e.target);
        hashI(h, e.strafeSign);
        hashV(h, e.wanderDir);
        hashI(h, e.wanderTicks);
        hashI(h, e.lookTicks);
    }
    for (const Projectile& pr : projectiles_) {
        hashV(h, pr.pos);
        hashV(h, pr.vel);
        hashI(h, pr.ticksLeft);
        hashV(h, pr.origin);
        hashI(h, pr.damage);
        hashF(h, pr.knockback);
        hashI(h, pr.id);
        hashI(h, pr.ownerSlot);
        hashI(h, static_cast<int>(pr.team));
        hashI(h, pr.rewind);
        hashI(h, static_cast<int>(pr.weapon));
    }
    for (const PlayerHistory& ph : history_) {
        hashI(h, ph.aliveMask);
        for (std::uint32_t i = 0; i < kMaxPlayers; ++i)
            if ((ph.aliveMask >> i) & 1u) hashV(h, ph.pos[i]);
    }
    return h;
}

} // namespace td
