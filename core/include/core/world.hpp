#pragma once

#include "core/enemy_types.hpp"
#include "core/entity.hpp"
#include "core/events.hpp"
#include "core/input.hpp"
#include "core/math.hpp"
#include "core/mission.hpp"
#include "core/pickups.hpp"
#include "core/player.hpp"
#include "core/player_sim.hpp"
#include "core/rng.hpp"
#include "core/sim.hpp"
#include "core/spatial_grid.hpp"
#include "core/tilemap.hpp"
#include "core/weapons.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace td {

// ---- Tuning (pixels, seconds, ticks) ---------------------------------------

enum class GameMode : std::uint8_t { Waves, Deathmatch, Mission };

// Match rules. Waves: co-op against AI waves, game over when everyone is dead.
// Deathmatch: free-for-all, respawns, rounds end at a frag or time limit.
// Mission: predefined stages with a shop in between (see setMission()).
struct MatchRules {
    GameMode mode = GameMode::Waves;
    std::uint16_t fragLimit = 25;                     // 0 = none
    std::uint32_t timeLimitTicks = 10 * 60 * kTickRate; // 0 = none
    std::uint16_t respawnTicks = 3 * kTickRate;
    std::uint16_t spawnProtectTicks = 90;
    std::uint16_t intermissionTicks = 10 * kTickRate;
};

// Mission: Shop (between stages, players not spawned) -> Playing -> StageCleared
// (a short pause, players still move) -> Shop for the next stage, or MissionComplete.
enum class MatchPhase : std::uint8_t { Playing, Intermission, StageCleared, Shop, MissionComplete };

// Players ignore their inputs (coast to a stop) in these phases. Shared by the
// World and client prediction.
constexpr bool phaseFreezesPlayers(MatchPhase p) noexcept {
    return p != MatchPhase::Playing && p != MatchPhase::StageCleared;
}

// ---- State -----------------------------------------------------------------

// Idle: patrol / loiter, unaware. Investigate: heading to a noise or a glimpse.
// Search: looking around where the player was last seen. Chase: in combat.
enum class AiState : std::uint8_t { Idle, Investigate, Search, Chase };

struct Enemy {
    EntityId id;
    EnemyType type = EnemyType::Grunt;
    bool alive = false;
    AiState state = AiState::Idle;
    bool seesTarget = false; // spotted and currently visible
    bool noticing = false;   // something is in view but not yet identified: stop and stare
    std::int8_t strafeSign = 1;
    std::uint8_t target = kNoSlot; // player slot it is looking at while seesTarget / noticing
    Vec2 pos;
    Vec2 prevPos;
    Vec2 vel;
    Vec2 lastSeen; // last known player position (or noise source) while alert
    Vec2 wanderDir;
    Vec2 home; // mission: where it was placed; idle enemies stay around it
    Vec2 waypoint;           // next point on the way around walls, while `detour`
    bool detour = false;     // the straight line to the goal is blocked
    bool returning = false;  // mission: walking back to `home`
    std::uint8_t pathTicks = 0; // ticks until the route is checked again
    float aim = 0.0f;        // facing; turns at a limited rate, defines the vision cone
    float lookAngle = 0.0f;  // facing to turn toward when standing (idle glances, searching)
    float awareness = 0.0f;  // 0..1: fills while the player is visible, 1 = spotted
    std::int32_t hp = 0;
    std::uint16_t attackCooldown = 0;
    std::uint8_t burstLeft = 0;
    std::uint16_t aggroTicks = 0;  // Chase without sight: ticks left before giving up and searching
    std::uint16_t stateTicks = 0;  // ticks since entering the current state (saturating)
    std::uint16_t lookTicks = 0;   // ticks until the next glance while standing
    std::uint16_t wanderTicks = 0;
    std::uint16_t flashTicks = 0; // >0 right after taking damage

    const EnemyTuning& tuning() const noexcept { return tuningFor(type); }
    Aabb bounds() const noexcept { return {pos, {tuning().halfExtent, tuning().halfExtent}}; }
};

struct Projectile {
    Vec2 pos;
    Vec2 prevPos;
    Vec2 origin; // muzzle position (tracers never extend behind it)
    Vec2 vel;
    Team team = Team::Player;
    std::uint8_t ownerSlot = 0;
    std::uint16_t ticksLeft = 0;
    std::uint16_t id = 0;     // running counter: lets clients match projectiles across snapshots
    std::uint8_t rewind = 0;  // lag compensation: PvP hits test players as they were this many ticks ago
    std::int32_t damage = 0;  // at the muzzle; reduced with distance (WeaponDef::falloffAt)
    float knockback = 0.0f;
    WeaponType weapon = WeaponType::AssaultRifle; // falloff curve
};

// Authoritative game state. Advanced only through step(); never reads wall-clock
// time, never touches rendering/audio/platform APIs.
//
// Note: identical seed + inputs reproduce identical state on the same build and
// platform. Across platforms float math may differ slightly; that is fine for the
// planned server-authoritative model (no lockstep).
class World {
public:
    static constexpr std::size_t kMaxPlayers = 16;
    // Longest lag-compensation rewind (~533 ms); laggier shooters aren't favoured further.
    static constexpr std::uint32_t kMaxRewindTicks = 32;
    static constexpr std::size_t kMaxEnemies = 256;
    static constexpr std::size_t kMaxProjectiles = 2048;

    explicit World(std::uint64_t seed = 1, MatchRules rules = {});

    void setMap(Tilemap map);
    const Tilemap& map() const noexcept { return map_; }

    // Activates the next free player slot at a spawn point (Waves: the map's
    // spawn; Deathmatch: the spawn farthest from opponents). Returns an invalid
    // id if full. inputs[i] passed to step() drive player slot i.
    EntityId addPlayer();
    // Frees a slot (player left). Their projectiles keep flying.
    void removePlayer(std::uint32_t slot);
    // Waves mode: start over with the same players (fresh enemies, scores, hp).
    void restartWaves();
    // `facing` defaults to a random direction.
    EntityId spawnEnemy(EnemyType type, Vec2 pos, std::optional<float> facing = {});
    void setWavesEnabled(bool enabled) noexcept { wavesEnabled_ = enabled; }

    // Mission mode (rules().mode == Mission). Takes the mission and opens the shop
    // for its first stage on that stage's map (the briefing). Players added later
    // get the mission's starting loadout too.
    void setMission(MissionDef mission);
    // Shop -> Playing: spawns the players (full health) and the stage's enemies.
    // Returns false outside the shop.
    bool startStage();
    // Shop phase: marks a player ready (or not). The stage starts as soon as
    // every active player is ready, so a lone player starts it at once.
    bool setReady(std::uint32_t slot, bool ready);
    // Shop only: buys `item` for player `slot` (see applyPurchase()).
    bool buy(std::uint32_t slot, ShopItem item);
    // Shop only: sells gun `item` back for player `slot` (see applySale()).
    bool sell(std::uint32_t slot, ShopItem item);
    // Testing cheat: the player takes no damage (kept across respawns and stages).
    bool setGodMode(std::uint32_t slot, bool on) noexcept;
    // Back to the first stage's shop with every player's starting loadout.
    void restartMission();
    const MissionDef* mission() const noexcept { return mission_ ? &*mission_ : nullptr; }
    std::uint32_t stage() const noexcept { return stage_; }

    void step(std::span<const PlayerInput> inputs);

    // Events emitted by the most recent step(), plus any emitted since (by
    // startStage(), buy(), ...). Each step() drops the previous step's events.
    std::span<const Event> events() const noexcept { return events_; }

    Tick tick() const noexcept { return tick_; }
    std::span<const Player> players() const noexcept { return players_; }
    std::span<const Enemy> enemies() const noexcept { return enemies_; } // check .alive
    std::span<const Projectile> projectiles() const noexcept { return projectiles_; }
    std::uint32_t enemiesAlive() const noexcept { return enemiesAlive_; }
    // Bit i: map pickup i (map().pickups()[i]) is there to be picked up. Always 0 in Waves.
    std::uint64_t pickupMask() const noexcept;
    std::uint32_t wave() const noexcept { return wave_; }
    std::uint32_t enemiesPendingSpawn() const noexcept { return spawnQueue_; }
    bool gameOver() const noexcept; // Waves, or Mission while Playing: every player is dead

    const MatchRules& rules() const noexcept { return rules_; }
    std::uint64_t matchSeed() const noexcept { return seed_; }
    MatchPhase matchPhase() const noexcept { return phase_; }
    // Playing: ticks into the round. Intermission: ticks left until the next round.
    std::uint32_t phaseTicks() const noexcept { return phaseTicks_; }
    std::uint32_t roundTicksLeft() const noexcept;

    const PlayerTuning& playerTuning() const noexcept { return playerTuning_; }

    // Order-dependent hash of the full simulation state; used for determinism
    // tests now and desync detection later.
    std::uint64_t stateHash() const noexcept;

private:
    // weapons.cpp
    void stepPlayer(Player& p, const PlayerInput& in);
    struct ShotParams {
        Team team;
        std::uint8_t owner; // player slot, kNoSlot for AI
        WeaponType weapon = WeaponType::AssaultRifle;
        Vec2 origin;        // shooter centre: the muzzle ray starts here
        Vec2 muzzle;
        float angle;        // shot direction (for the event)
        float speed;
        std::uint16_t lifetime;
        std::int32_t damage;
        float knockback;
        std::uint8_t rewind = 0;
    };
    // One trigger pull: a single Shot event and a projectile per pellet angle.
    void fireShot(const ShotParams& s, std::span<const float> pelletAngles);
    // A player's melee strike at `angle`: sweeps a short arc, stopped by walls, and
    // hits the nearest enemy (or, in deathmatch, player as seen `rewind` ticks ago).
    void resolveMelee(const Player& p, float angle, std::uint8_t rewind);
    // Player `slot` as seen `rewind` ticks ago (current state if no history).
    Vec2 rewoundPlayerPos(std::uint32_t slot, std::uint8_t rewind) const noexcept;
    void recordPlayerHistory() noexcept;
    void stepProjectiles();
    // attackerSlot: the shooting player's slot, or kNoSlot for AI.
    // projectile: bullets ignore the post-hit invulnerability (it only spaces out melee).
    bool damagePlayer(Player& p, std::int32_t amount, Vec2 knockback, std::uint8_t attackerSlot,
                      bool projectile = false);
    void damageEnemy(Enemy& e, std::int32_t amount, Vec2 knockback, std::uint8_t killerSlot, Vec2 sourcePos);

    // world.cpp: match flow
    Vec2 pickSpawn(std::uint32_t forSlot);
    Vec2 missionSpawn(std::uint32_t slot) const noexcept;
    bool startIfAllReady();
    void spawnPlayer(Player& p);
    void stepMatch();
    void endRound();
    void startRound();
    void clearEnemies() noexcept;
    void enterShop();
    void giveMissionLoadout(Player& p) const noexcept;
    void spawnStageEnemies(const StageDef& stage);
    void stepMission();
    // Deathmatch on a map with pickups: spawn with a pistol and find the rest.
    bool limitedLoadout() const noexcept;

    // world.cpp: pickups
    void resetPickups() noexcept;
    void stepPickups();

    // ai.cpp
    void stepEnemies();
    void thinkEnemy(Enemy& e, std::size_t index);
    void setEnemyState(Enemy& e, AiState s) noexcept;
    // A noise at `pos`: enemies within `radius` (or `blockedRadius` without line
    // of sight) come to investigate. `except` is the noise maker, if an enemy.
    void makeNoise(Vec2 pos, float radius, float blockedRadius, const Enemy* except = nullptr);
    void alertEnemy(Enemy& e, Vec2 pos, float minAwareness) noexcept;
    // The player an enemy acts on: the one it sees, else (idle drift, "is anyone
    // alive") the nearest. Stops seeing a target that died or left.
    const Player* enemyTarget(Enemy& e, float* outDist) const noexcept;
    float enemyFacingTarget(const Enemy& e, const Player* target) const noexcept;
    // Direction to walk to reach `goal`, around walls if needed.
    Vec2 steerToward(Enemy& e, Vec2 goal);
    // Where to head for `goal` when the straight line is blocked; nullopt if there
    // is no way there.
    std::optional<Vec2> findWaypoint(const Enemy& e, Vec2 goal);
    Vec2 desiredEnemyVelocity(Enemy& e, const Player* target);
    Vec2 flowDirection(Vec2 pos) const noexcept;
    void rebuildFlowField();
    void rebuildEnemyGrid();
    void stepWaves();
    const Player* nearestAlivePlayer(Vec2 pos, float* outDist) const noexcept;

    void emit(const Event& e) { events_.push_back(e); }

    Tick tick_ = 0;
    std::uint64_t seed_ = 1;
    MatchRules rules_;
    MatchPhase phase_ = MatchPhase::Playing;
    std::uint32_t phaseTicks_ = 0;
    std::uint16_t nextProjectileId_ = 0;
    Rng rng_;
    Tilemap map_;
    PlayerTuning playerTuning_;

    std::vector<Player> players_;          // fixed size kMaxPlayers, slot == index
    std::vector<Enemy> enemies_;           // fixed size kMaxEnemies, slot == index
    std::vector<std::uint32_t> freeEnemySlots_;
    std::uint32_t enemiesAlive_ = 0;
    std::vector<Projectile> projectiles_;  // dense, swap-remove

    // Lag compensation: alive player positions for the last kMaxRewindTicks+1
    // states, indexed by state tick % size. Hashed (it affects future hits).
    struct PlayerHistory {
        std::array<Vec2, kMaxPlayers> pos{};
        std::uint32_t aliveMask = 0; // bit i: slot i alive (and unteleported) in this state
    };
    static_assert(kMaxPlayers <= 32);
    std::array<PlayerHistory, kMaxRewindTicks + 1> history_{};

    // Pickups, indexed like map_.pickups(): 0 = available, >0 = ticks until it
    // respawns, kPickupGone = taken for good (missions).
    static constexpr std::uint16_t kPickupGone = 0xffff;
    std::array<std::uint16_t, kMaxPickups> pickupTimer_{};
    bool pickupsEnabled_ = true;

    // Mission
    std::optional<MissionDef> mission_;
    std::uint32_t stage_ = 0;

    // Waves
    bool wavesEnabled_ = true;
    std::uint32_t wave_ = 0;
    std::uint32_t spawnQueue_ = 0;
    std::uint16_t spawnTimer_ = 0;
    std::uint16_t intermission_ = 90;

    // Derived/scratch data (rebuilt from state; not part of the hash).
    SpatialGrid enemyGrid_;
    std::vector<Vec2> gridPositions_;
    std::vector<std::uint32_t> gridIds_;
    std::vector<std::uint16_t> flowField_; // BFS distance (tiles) to nearest player
    std::vector<std::uint16_t> pathField_; // same, to one enemy's goal (findWaypoint)
    std::vector<std::uint32_t> flowQueue_;
    std::vector<Event> events_;
    std::size_t stepEventsEnd_ = 0; // events_[0, this) came from the last step()
};

} // namespace td
