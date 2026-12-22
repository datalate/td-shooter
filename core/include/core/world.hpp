#pragma once

#include "core/entity.hpp"
#include "core/events.hpp"
#include "core/input.hpp"
#include "core/math.hpp"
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

struct PlayerTuning {
    float maxSpeed = 110.0f;
    float acceleration = 1400.0f;
    float friction = 1600.0f;
    Vec2 halfExtents{5.0f, 5.0f};
    std::int32_t maxHp = 100;
    std::uint16_t invulnTicks = 6; // only prevents several hits landing in one instant
    float walkFactor = 0.45f;      // speed multiplier while walking (quiet)
};

enum class EnemyType : std::uint8_t { Grunt, Rusher, Count };

struct EnemyTuning {
    float speed;
    float wanderSpeed;
    float acceleration;
    std::int32_t hp;
    float halfExtent;
    float sightRange;            // how far they can spot you, inside the vision cone
    float fovHalf;               // radians, half-angle of the vision cone
    float preferredRange;        // 0 = rush into contact
    float shootRange;            // 0 = never shoots
    std::uint16_t shootCooldown; // ticks between bursts (plus random 0..39)
    std::uint8_t burstCount;
    std::uint8_t burstInterval;  // ticks between shots in a burst
    float bulletSpeed;
    float bulletSpread;          // radians, cone half-angle
    std::int32_t bulletDamage;
    std::int32_t contactDamage;
    std::uint16_t meleeCooldown; // ticks between contact hits
};

inline constexpr std::array<EnemyTuning, static_cast<std::size_t>(EnemyType::Count)> kEnemyTuning{{
    // Grunt: keeps distance and fires short bursts.
    {.speed = 55.0f, .wanderSpeed = 22.0f, .acceleration = 600.0f, .hp = 100, .halfExtent = 5.0f,
     .sightRange = 240.0f, .fovHalf = 0.95f, .preferredRange = 110.0f, .shootRange = 230.0f, .shootCooldown = 90,
     .burstCount = 3, .burstInterval = 6, .bulletSpeed = 1000.0f, .bulletSpread = 0.06f, .bulletDamage = 9,
     .contactDamage = 10, .meleeCooldown = 45},
    // Rusher: fast melee.
    {.speed = 95.0f, .wanderSpeed = 30.0f, .acceleration = 900.0f, .hp = 70, .halfExtent = 5.0f,
     .sightRange = 220.0f, .fovHalf = 0.95f, .preferredRange = 0.0f, .shootRange = 0.0f, .shootCooldown = 0,
     .burstCount = 0, .burstInterval = 0, .bulletSpeed = 0.0f, .bulletSpread = 0.0f, .bulletDamage = 0,
     .contactDamage = 22, .meleeCooldown = 40},
}};

constexpr const EnemyTuning& tuningFor(EnemyType t) noexcept {
    return kEnemyTuning[static_cast<std::size_t>(t)];
}

// ---- State -----------------------------------------------------------------

struct Player {
    EntityId id;
    Vec2 pos;
    Vec2 prevPos; // position at the start of the last tick, for render interpolation
    Vec2 vel;
    float aim = 0.0f;
    bool active = false; // slot in use
    bool alive = false;
    std::int32_t hp = 0;
    std::int32_t ammo = 0;
    WeaponType weapon = WeaponType::AssaultRifle;
    std::uint16_t fireCooldown = 0;
    std::uint16_t reloadTicks = 0;    // >0 while reloading (counts down)
    std::uint16_t reloadTotal = 0;    // length of the current reload, for progress display
    std::uint16_t ticksSinceShot = 0xffff;
    float bloom = 0.0f;               // extra spread from sustained fire (radians)
    std::uint16_t invulnTicks = 0;
    std::uint32_t kills = 0;

    Aabb bounds(const PlayerTuning& t) const noexcept { return {pos, t.halfExtents}; }
};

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
    Vec2 pos;
    Vec2 prevPos;
    Vec2 vel;
    Vec2 lastSeen; // last known player position (or noise source) while alert
    Vec2 wanderDir;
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
    std::int32_t damage = 0;
    float knockback = 0.0f;
};

// Authoritative game state. Advanced only through step(); never reads wall-clock
// time, never touches rendering/audio/platform APIs.
//
// Note: identical seed + inputs reproduce identical state on the same build and
// platform. Across platforms float math may differ slightly; that is fine for the
// planned server-authoritative model (no lockstep).
class World {
public:
    static constexpr std::size_t kMaxPlayers = 8;
    static constexpr std::size_t kMaxEnemies = 256;
    static constexpr std::size_t kMaxProjectiles = 2048;

    explicit World(std::uint64_t seed = 1);

    void setMap(Tilemap map);
    const Tilemap& map() const noexcept { return map_; }

    // Activates the next free player slot at the map's spawn point. Returns an
    // invalid id if full. inputs[i] passed to step() drive player slot i.
    EntityId addPlayer();
    // `facing` defaults to a random direction.
    EntityId spawnEnemy(EnemyType type, Vec2 pos, std::optional<float> facing = {});
    void setWavesEnabled(bool enabled) noexcept { wavesEnabled_ = enabled; }

    void step(std::span<const PlayerInput> inputs);

    // Events emitted by the most recent step() (cleared at the start of each step).
    std::span<const Event> events() const noexcept { return events_; }

    Tick tick() const noexcept { return tick_; }
    std::span<const Player> players() const noexcept { return players_; }
    std::span<const Enemy> enemies() const noexcept { return enemies_; } // check .alive
    std::span<const Projectile> projectiles() const noexcept { return projectiles_; }
    std::uint32_t enemiesAlive() const noexcept { return enemiesAlive_; }
    std::uint32_t wave() const noexcept { return wave_; }
    std::uint32_t enemiesPendingSpawn() const noexcept { return spawnQueue_; }
    bool gameOver() const noexcept;

    const PlayerTuning& playerTuning() const noexcept { return playerTuning_; }

    // Order-dependent hash of the full simulation state; used for determinism
    // tests now and desync detection later.
    std::uint64_t stateHash() const noexcept;

private:
    // weapons.cpp
    void stepPlayer(Player& p, const PlayerInput& in);
    void stepWeapon(Player& p, const PlayerInput& in);
    void spawnProjectile(Team team, std::uint8_t owner, Vec2 origin, Vec2 muzzle, float angle,
                         float speed, std::uint16_t lifetime, std::int32_t damage, float knockback);
    void stepProjectiles();
    bool damagePlayer(Player& p, std::int32_t amount, Vec2 knockback);
    void damageEnemy(Enemy& e, std::int32_t amount, Vec2 knockback, std::uint8_t killerSlot, Vec2 sourcePos);

    // ai.cpp
    void stepEnemies();
    void thinkEnemy(Enemy& e, std::size_t index);
    void setEnemyState(Enemy& e, AiState s) noexcept;
    // A noise at `pos`: enemies within `radius` (or `blockedRadius` without line
    // of sight) come to investigate. `except` is the noise maker, if an enemy.
    void makeNoise(Vec2 pos, float radius, float blockedRadius, const Enemy* except = nullptr);
    void alertEnemy(Enemy& e, Vec2 pos, float minAwareness) noexcept;
    float enemyFacingTarget(const Enemy& e, const Player* target) const noexcept;
    Vec2 desiredEnemyVelocity(Enemy& e, const Player* target);
    Vec2 flowDirection(Vec2 pos) const noexcept;
    void rebuildFlowField();
    void rebuildEnemyGrid();
    void stepWaves();
    const Player* nearestAlivePlayer(Vec2 pos, float* outDist) const noexcept;

    void emit(const Event& e) { events_.push_back(e); }

    Tick tick_ = 0;
    Rng rng_;
    Tilemap map_;
    PlayerTuning playerTuning_;

    std::vector<Player> players_;          // fixed size kMaxPlayers, slot == index
    std::vector<Enemy> enemies_;           // fixed size kMaxEnemies, slot == index
    std::vector<std::uint32_t> freeEnemySlots_;
    std::uint32_t enemiesAlive_ = 0;
    std::vector<Projectile> projectiles_;  // dense, swap-remove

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
    std::vector<std::uint32_t> flowQueue_;
    std::vector<Event> events_;
};

} // namespace td
