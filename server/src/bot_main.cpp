// Headless bot clients for testing deathmatch or co-op missions alone and for soak
// runs. The server decides which: against a mission server the bots ready up, hunt
// the enemies and restart a finished mission after a while. Each bot
// is a full NetClient (prediction, interpolation) over its own ENet connection.
//
//   td_bots [--connect host[:port]] [--count 4] [--skill 0..1] [--seconds N] [--map path.tmj]
//
// Bots wander between random reachable points (BFS over the tile grid) and
// shoot at players they spot. Perception is human-like: a vision cone the size
// of the player's plus a small all-round radius, a reaction delay before
// opening fire, a turn-rate limit on aiming, and aim error that grows when the
// target moves. --skill scales all of these (default 0.5). Getting shot makes a
// bot turn toward the nearest visible player, as if it heard the shooter.
#include "assets.hpp"
#include "cli.hpp"
#include "core/mission.hpp"
#include "core/collision.hpp"
#include "core/rng.hpp"
#include "mapio/tiled.hpp"
#include "net/protocol.hpp"
#include "net/transport.hpp"
#include "netclient/net_client.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cmath>
#include <csignal>
#include <cstdlib>
#include <format>
#include <memory>
#include <optional>
#include <print>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {

volatile std::sig_atomic_t gStop = 0;
extern "C" void onSignal(int) { gStop = 1; }

// An explicit --map must load; otherwise the arena the server uses by default.
td::Tilemap loadMap(const std::optional<std::string>& explicitPath, const char* argv0) {
    if (explicitPath) {
        auto map = td::mapio::loadTiledMapFile(*explicitPath);
        if (map) return std::move(map->tilemap);
        std::println(stderr, "td_bots: --map {}: {}", *explicitPath, map.error());
        std::exit(2);
    }
    if (const auto path = td::server::findAsset(argv0, "maps/arena.tmj")) {
        if (auto map = td::mapio::loadTiledMapFile(*path)) return std::move(map->tilemap);
    }
    std::println("td_bots: using built-in test arena");
    return td::makeTestArena();
}

[[noreturn]] void usage() {
    std::println(stderr, "usage: td_bots [--connect host[:port]] [--count N] [--skill 0..1] [--seconds N] [--map path]");
    std::exit(2);
}

std::uint64_t number(std::string_view option, std::string_view text, std::uint64_t min, std::uint64_t max) {
    return td::cli::numberOption("td_bots", option, text, min, max);
}

constexpr float kSightRange = 220.0f;   // about what a player sees on screen
constexpr float kFovHalf = 0.96f;       // ~55 deg, matches the client's vision cone
constexpr float kNearRadius = 26.0f;    // all-round awareness, like the client's
constexpr float kPi = 3.14159265f;
constexpr float kMemorySeconds = 0.4f;  // keep a target through brief occlusion
constexpr float kFireTolerance = 0.15f; // radians off-target before holding fire

float lerpf(float a, float b, float t) { return a + (b - a) * t; }

float wrapAngle(float a) {
    while (a > kPi) a -= 2.0f * kPi;
    while (a < -kPi) a += 2.0f * kPi;
    return a;
}

// Everything --skill controls, derived once. skill 0 = easy, 1 = sharp.
struct Skill {
    float reaction;    // seconds from spotting to first shot (+-30% per sighting)
    float turnRate;    // rad/s aiming speed while engaging
    float aimError;    // radians, at a standing target
    float moveError;   // extra radians at a target running at full speed
    // Pickups: better bots look for them more often, from farther away, and top
    // up earlier (good ones stack medkits past full health).
    int pickupInterval; // ticks between looks for a useful pickup
    float pickupRange;  // px (straight line) a pickup is considered from
    float ammoWant;     // go for ammo below this fraction of the carry limit
    float hpWant;       // go for medkits below this fraction of maxHp
    float armorWant;    // go for vests below this fraction of kMaxArmor
    explicit Skill(float s)
        : reaction(lerpf(0.55f, 0.15f, s)), turnRate(lerpf(3.5f, 12.0f, s)), aimError(lerpf(0.16f, 0.03f, s)),
          moveError(lerpf(0.18f, 0.05f, s)), pickupInterval(static_cast<int>(lerpf(240.0f, 8.0f, s))),
          pickupRange(lerpf(64.0f, 900.0f, s)), ammoWant(lerpf(0.1f, 0.9f, s)), hpWant(lerpf(0.3f, 1.8f, s)),
          armorWant(lerpf(0.2f, 1.0f, s)) {}
};

// Distance-to-goal field over the tiles (BFS, 8-connected without cutting
// corners). Rebuilt only when a bot picks a new goal.
struct PathField {
    static constexpr std::uint16_t kUnreachable = 0xffff;
    std::vector<std::uint16_t> dist;
    std::vector<int> queue;

    bool walkable(const td::Tilemap& m, int x, int y) const {
        return x >= 0 && y >= 0 && x < m.width() && y < m.height() && !m.solid(x, y);
    }
    static constexpr std::array<std::array<int, 2>, 8> kDirs{
        {{1, 0}, {-1, 0}, {0, 1}, {0, -1}, {1, 1}, {1, -1}, {-1, 1}, {-1, -1}}};
    bool step(const td::Tilemap& m, int x, int y, int dx, int dy) const {
        if (!walkable(m, x + dx, y + dy)) return false;
        return dx == 0 || dy == 0 || (walkable(m, x + dx, y) && walkable(m, x, y + dy));
    }

    void build(const td::Tilemap& m, int gx, int gy) {
        dist.assign(static_cast<std::size_t>(m.width() * m.height()), kUnreachable);
        queue.clear();
        dist[static_cast<std::size_t>(gy * m.width() + gx)] = 0;
        queue.push_back(gy * m.width() + gx);
        for (std::size_t head = 0; head < queue.size(); ++head) {
            const int x = queue[head] % m.width(), y = queue[head] / m.width();
            const std::uint16_t d = dist[static_cast<std::size_t>(queue[head])];
            for (const auto& dir : kDirs) {
                if (!step(m, x, y, dir[0], dir[1])) continue;
                const auto i = static_cast<std::size_t>((y + dir[1]) * m.width() + x + dir[0]);
                if (dist[i] != kUnreachable) continue;
                dist[i] = static_cast<std::uint16_t>(d + 1);
                queue.push_back(static_cast<int>(i));
            }
        }
    }
    std::uint16_t at(const td::Tilemap& m, int x, int y) const {
        return walkable(m, x, y) ? dist[static_cast<std::size_t>(y * m.width() + x)] : kUnreachable;
    }
    // Centre of the neighbouring tile that is closest to the goal.
    td::Vec2 next(const td::Tilemap& m, td::Vec2 pos) const {
        const int x = static_cast<int>(pos.x / td::kTileSize), y = static_cast<int>(pos.y / td::kTileSize);
        int bx = x, by = y;
        std::uint16_t best = at(m, x, y);
        for (const auto& dir : kDirs) {
            if (!step(m, x, y, dir[0], dir[1])) continue;
            const std::uint16_t d = at(m, x + dir[0], y + dir[1]);
            if (d < best) {
                best = d;
                bx = x + dir[0];
                by = y + dir[1];
            }
        }
        return {(static_cast<float>(bx) + 0.5f) * td::kTileSize, (static_cast<float>(by) + 0.5f) * td::kTileSize};
    }
};

struct Bot {
    std::unique_ptr<td::netclient::NetClient> net;
    // Its own copy, because the bots reach a new mission stage at different times.
    td::Tilemap map;
    std::uint32_t shownStage = 0xffffffffu;
    int requestTicks = 0; // mission: until the next Ready/Restart request
    PathField path;
    td::netclient::ViewState view;
    // What the bot shoots at: the other players, or the enemies in a mission.
    struct Target {
        std::uint32_t index = kNoTarget;
        td::Vec2 pos;
    };
    static constexpr std::uint32_t kNoTarget = 0xffffffffu;
    std::vector<Target> targets; // reused
    td::Rng rng{1};
    td::Vec2 goal{};
    int goalTicks = 0;
    td::Vec2 lastPos{};
    int stuckTicks = 0;
    float travelled = 0.0f; // px, for the summary
    int burstTicks = 0;
    int pauseTicks = 0;
    float aimError = 0.0f;
    float facing = 0.0f;       // where the bot looks; aim follows it at a limited rate
    std::uint32_t targetIndex = kNoTarget;
    td::Vec2 targetLastPos{};
    float targetSpeed = 0.0f;  // smoothed px/s
    float reactTimer = 0.0f;   // > 0: target spotted but not reacted to yet
    float memoryTimer = 0.0f;  // time left to keep a target that went out of sight
    bool meleeHeld = false;    // melee pressed last tick (released in between strikes)
    std::int32_t lastHp = 0;
    float hurtLook = 0.0f;     // direction to turn after being shot by an unseen player
    float hurtLookTimer = 0.0f;
    bool reported = false;
    int pickupGoal = -1;   // map pickup index the bot is heading for, or -1 (wandering)
    int pickupCheck = 0;   // ticks until the next look for a useful pickup
    std::uint32_t pickedUp = 0; // collected, for the summary

    // Would picking it up help (by this bot's standards)? Guns it lacks, ammo it's
    // low on, health when hurt.
    static bool wants(const td::Player& me, td::PickupType type, const Skill& skill) {
        const td::PickupDef& d = td::pickupDef(type);
        auto low = [&](td::AmmoType a) {
            const std::int32_t r = me.reserve[static_cast<std::size_t>(a)];
            return r >= 0 && static_cast<float>(r) < static_cast<float>(td::ammoDef(a).maxReserve) * skill.ammoWant;
        };
        switch (d.kind) {
        case td::PickupKind::Weapon: return !me.owns(d.weapon) || low(td::weaponDef(d.weapon).ammo);
        case td::PickupKind::Ammo: return low(d.ammo);
        case td::PickupKind::Health:
            return me.hp < td::medkitHpCap(me.maxHp) &&
                   static_cast<float>(me.hp) < static_cast<float>(me.maxHp) * skill.hpWant;
        case td::PickupKind::Armor:
            return me.armor < td::kMaxArmor &&
                   static_cast<float>(me.armor) < static_cast<float>(td::kMaxArmor) * skill.armorWant;
        }
        return false;
    }

    // Best gun with rounds left: M4, then the shotgun, the Uzi, the pistol.
    static std::uint8_t bestWeapon(const td::Player& me) {
        for (const td::WeaponType w : {td::WeaponType::AssaultRifle, td::WeaponType::Shotgun, td::WeaponType::Smg,
                                       td::WeaponType::Pistol}) {
            const auto i = static_cast<std::size_t>(w);
            const std::int32_t spare = me.reserve[static_cast<std::size_t>(td::weaponDef(w).ammo)];
            if (me.owns(w) && (me.ammo[i] > 0 || spare != 0)) return static_cast<std::uint8_t>(w);
        }
        return static_cast<std::uint8_t>(me.weapon);
    }

    static bool hasAnyAmmo(const td::Player& me) {
        for (std::size_t i = 0; i < td::kWeaponCount; ++i) {
            const auto w = static_cast<td::WeaponType>(i);
            if (me.owns(w) && (me.ammo[i] > 0 || me.reserve[static_cast<std::size_t>(td::weaponDef(w).ammo)] != 0))
                return true;
        }
        return false;
    }

    // Heads for the nearest wanted pickup in range (straight-line distance); false if none.
    bool seekPickup(const td::Player& me, const Skill& skill, int tx, int ty) {
        const std::vector<td::PickupSpawn>& pickups = map.pickups();
        int best = -1;
        float bestDist = 0.0f;
        for (std::size_t i = 0; i < pickups.size() && i < td::kMaxPickups; ++i) {
            if (((view.pickupMask >> i) & 1u) == 0 || !wants(me, pickups[i].type, skill)) continue;
            const float d = td::length(pickups[i].pos - me.pos);
            if (d > skill.pickupRange) continue;
            if (best < 0 || d < bestDist) {
                best = static_cast<int>(i);
                bestDist = d;
            }
        }
        if (best < 0) return false;
        if (best == pickupGoal) return true;
        const td::Vec2 pos = pickups[static_cast<std::size_t>(best)].pos;
        const int gx = static_cast<int>(pos.x / td::kTileSize), gy = static_cast<int>(pos.y / td::kTileSize);
        path.build(map, gx, gy);
        if (path.at(map, tx, ty) == PathField::kUnreachable) return false;
        pickupGoal = best;
        goal = pos;
        goalTicks = 600;
        stuckTicks = 0;
        return true;
    }

    bool canSee(const td::Player& me, const Target& p) const {
        const td::Vec2 d = p.pos - me.pos;
        const float dist = td::length(d);
        if (dist > kSightRange) return false;
        if (dist > kNearRadius && std::abs(wrapAngle(std::atan2(d.y, d.x) - facing)) > kFovHalf) return false;
        return td::lineOfSight(map, me.pos, p.pos);
    }

    bool inMission() const { return view.rules.mode == td::GameMode::Mission; }

    void gatherTargets() {
        targets.clear();
        if (inMission()) {
            for (const td::Enemy& e : view.enemies) targets.push_back({e.id.index, e.pos});
            return;
        }
        for (const td::Player& p : view.players)
            if (p.active && p.alive && p.id.index != net->localSlot()) targets.push_back({p.id.index, p.pos});
    }

    const Target* targetWithIndex(std::uint32_t index) const {
        for (const Target& t : targets)
            if (t.index == index) return &t;
        return nullptr;
    }

    // Follows the server's stage and does what a player does between stages.
    void stepMission(const td::MissionDef& mission) {
        const td::Player* me = view.local();
        if (!net->welcomed() || !inMission() || !me) return;
        if (view.stage != shownStage && view.stage < mission.stages.size()) {
            const td::StageDef& stage = mission.stages[view.stage];
            map = stage.map; // in place: the NetClient refers to it
            td::placeRandomPickups(map, stage, net->welcome().matchSeed, view.stage);
            shownStage = view.stage;
            path.dist.clear();
            goalTicks = 0;
            pickupGoal = -1;
        }
        const bool over = view.gameOver || view.phase == td::MatchPhase::MissionComplete;
        const bool unready = view.phase == td::MatchPhase::Shop && !me->ready;
        if (!over && !unready) {
            requestTicks = kRestartDelay;
        } else if (unready) {
            requestTicks = std::min(requestTicks, 30) - 1;
            if (requestTicks > 0) return;
            net->request(td::net::RequestKind::Ready, 1);
            requestTicks = 30;
        } else if (--requestTicks <= 0) {
            net->request(td::net::RequestKind::Restart);
            requestTicks = kRestartDelay;
        }
    }
    static constexpr int kRestartDelay = 10 * static_cast<int>(td::kTickRate); // people get to press R first

    // Mission: the way to the nearest enemy (straight-line distance).
    bool headForEnemy(const td::Player& me, int tx, int ty) {
        const Target* nearest = nullptr;
        for (const Target& t : targets)
            if (!nearest || td::length(t.pos - me.pos) < td::length(nearest->pos - me.pos)) nearest = &t;
        if (!nearest) return false;
        const int gx = static_cast<int>(nearest->pos.x / td::kTileSize), gy = static_cast<int>(nearest->pos.y / td::kTileSize);
        if (!path.walkable(map, gx, gy)) return false;
        path.build(map, gx, gy);
        if (path.at(map, tx, ty) == PathField::kUnreachable) return false;
        goal = nearest->pos;
        return true;
    }

    void turnToward(float angle, float rate, float dt) {
        const float diff = wrapAngle(angle - facing);
        const float step = rate * dt;
        facing = wrapAngle(facing + std::clamp(diff, -step, step));
    }

    td::PlayerInput think(const Skill& skill, float dt) {
        td::PlayerInput in{};
        in.aimAngle = facing;
        if (!net->hasLocalPlayer()) return in;
        const td::Player& me = net->localPlayer();
        if (!me.alive || view.phase != td::MatchPhase::Playing) {
            targetIndex = kNoTarget;
            lastHp = me.hp;
            return in;
        }
        gatherTargets();
        const bool hurt = me.hp < lastHp;
        lastHp = me.hp;

        // Pickups first: head for a useful one (re-checked every skill.pickupInterval);
        // drop the goal once it's gone or no longer needed.
        const int tx = static_cast<int>(me.pos.x / td::kTileSize), ty = static_cast<int>(me.pos.y / td::kTileSize);
        if (pickupGoal >= 0) {
            const auto i = static_cast<std::size_t>(pickupGoal);
            if (i >= map.pickups().size() || ((view.pickupMask >> i) & 1u) == 0 || !wants(me, map.pickups()[i].type, skill)) {
                pickupGoal = -1;
                goalTicks = 0;
            }
        }
        if (--pickupCheck <= 0) {
            pickupCheck = skill.pickupInterval;
            if (!seekPickup(me, skill, tx, ty) && pickupGoal >= 0) {
                pickupGoal = -1;
                goalTicks = 0;
            }
        }
        // Wander: walk toward a random open point; re-pick when there, stuck or bored.
        if (pickupGoal >= 0 && stuckTicks > 30) {
            pickupGoal = -1; // can't get there: wander for a bit
            pickupCheck = 180;
        }
        if (pickupGoal < 0 && (--goalTicks <= 0 || td::length(goal - me.pos) < 12.0f || stuckTicks > 30)) {
            const bool hunting = inMission() && stuckTicks <= 30 && headForEnemy(me, tx, ty);
            for (int tries = 0; !hunting && tries < 20; ++tries) {
                const int gx = static_cast<int>(rng.range(0.0f, static_cast<float>(map.width())));
                const int gy = static_cast<int>(rng.range(0.0f, static_cast<float>(map.height())));
                if (!path.walkable(map, gx, gy)) continue;
                path.build(map, gx, gy);
                if (path.at(map, tx, ty) == PathField::kUnreachable) continue;
                goal = {(static_cast<float>(gx) + 0.5f) * td::kTileSize, (static_cast<float>(gy) + 0.5f) * td::kTileSize};
                break;
            }
            goalTicks = hunting ? 60 : 240 + static_cast<int>(rng.range(0.0f, 360.0f));
            stuckTicks = 0;
        }
        const float moved = td::length(me.pos - lastPos);
        if (moved < 8.0f) travelled += moved; // (not respawn teleports)
        stuckTicks = moved < 0.2f ? stuckTicks + 1 : 0;
        lastPos = me.pos;
        const bool havePath = !path.dist.empty() && path.at(map, tx, ty) != PathField::kUnreachable;
        const td::Vec2 waypoint = havePath && path.at(map, tx, ty) > 1 ? path.next(map, me.pos) : goal;
        const td::Vec2 dir = td::normalizeOrZero(waypoint - me.pos);
        in.moveX = dir.x;
        in.moveY = dir.y;

        // Keep the current target while it stays visible (or briefly occluded),
        // otherwise look for the nearest one inside the vision cone.
        const Target* target = targetIndex != kNoTarget ? targetWithIndex(targetIndex) : nullptr;
        if (target && canSee(me, *target)) {
            memoryTimer = kMemorySeconds;
        } else if (target && (memoryTimer -= dt) > 0.0f) {
            // remembered: keep tracking its last known motion
        } else {
            target = nullptr;
            float best = kSightRange;
            for (const Target& p : targets) {
                const float d = td::length(p.pos - me.pos);
                if (d < best && canSee(me, p)) {
                    best = d;
                    target = &p;
                }
            }
            if (target) {
                targetIndex = target->index;
                targetLastPos = target->pos;
                targetSpeed = 0.0f;
                reactTimer = skill.reaction * rng.range(0.7f, 1.3f);
                memoryTimer = kMemorySeconds;
                burstTicks = 0;
                pauseTicks = 0;
            } else {
                targetIndex = kNoTarget;
            }
        }

        if (!target && hurt) {
            // Shot by someone unseen: turn toward the nearest target with a clear
            // line (the shooter, most likely), still limited by turn rate.
            float best = kSightRange;
            for (const Target& p : targets) {
                const float d = td::length(p.pos - me.pos);
                if (d < best && td::lineOfSight(map, me.pos, p.pos)) {
                    best = d;
                    const td::Vec2 v = p.pos - me.pos;
                    hurtLook = std::atan2(v.y, v.x);
                    hurtLookTimer = 1.0f;
                }
            }
        }

        if (target) {
            if (dt > 0.0f) {
                const float speed = td::length(target->pos - targetLastPos) / dt;
                targetSpeed += (std::min(speed, 400.0f) - targetSpeed) * std::min(1.0f, dt * 8.0f);
            }
            targetLastPos = target->pos;
            const td::Vec2 d = target->pos - me.pos;
            if (burstTicks == 0 && pauseTicks == 0) {
                const float moving = std::min(targetSpeed / td::PlayerTuning{}.maxSpeed, 1.0f);
                const float spread = skill.aimError + skill.moveError * moving;
                aimError = rng.range(-spread, spread);
            }
            const float want = std::atan2(d.y, d.x) + aimError;
            turnToward(want, skill.turnRate, dt);
            const float dist = td::length(d);
            const bool dry = !hasAnyAmmo(me);
            if (dry && dist > 1.0f) {
                in.moveX = d.x / dist; // nothing to shoot with: close in for a melee strike
                in.moveY = d.y / dist;
            } else {
                in.moveX *= 0.4f; // slow down while shooting
                in.moveY *= 0.4f;
            }
            reactTimer -= dt;
            const bool onTarget = std::abs(wrapAngle(want - facing)) < kFireTolerance;
            // Melee when in reach (centre distance: reach plus the target's half
            // width). Alternate ticks so the button is released between strikes.
            meleeHeld = !meleeHeld && reactTimer <= 0.0f && onTarget && dist < td::kMelee.reach + 4.0f;
            if (meleeHeld) in.set(td::InputButton::Melee);
            if (pauseTicks > 0) {
                --pauseTicks;
            } else if (reactTimer <= 0.0f && onTarget) {
                in.set(td::InputButton::Fire);
                if (++burstTicks > 20) {
                    burstTicks = 0;
                    pauseTicks = 15 + static_cast<int>(rng.range(0.0f, 30.0f));
                }
            }
        } else {
            burstTicks = 0;
            if (hurtLookTimer > 0.0f) {
                hurtLookTimer -= dt;
                turnToward(hurtLook, skill.turnRate, dt);
            } else if (dir.x != 0.0f || dir.y != 0.0f) {
                turnToward(std::atan2(dir.y, dir.x), 6.0f, dt); // look where walking
            }
        }
        in.aimAngle = facing;
        in.weapon = bestWeapon(me);
        if (me.mag() == 0 && me.reloadTicks == 0) in.set(td::InputButton::Reload);
        return in;
    }
};

} // namespace

int main(int argc, char* argv[]) {
    using Clock = std::chrono::steady_clock;
    std::string host = "127.0.0.1";
    std::uint16_t port = td::net::kDefaultPort;
    std::size_t count = 4;
    std::uint64_t seconds = 0;
    float skillLevel = 0.5f;
    std::optional<std::string> mapPath;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        auto value = [&]() -> std::string_view {
            if (i + 1 >= argc) usage();
            return argv[++i];
        };
        if (arg == "--connect") {
            const std::string_view v = value();
            const auto colon = v.rfind(':');
            host = std::string(v.substr(0, colon));
            if (colon != std::string_view::npos)
                port = static_cast<std::uint16_t>(number("--connect port", v.substr(colon + 1), 1, 65535));
            if (host.empty()) usage();
        } else if (arg == "--count") count = static_cast<std::size_t>(number(arg, value(), 1, td::World::kMaxPlayers));
        else if (arg == "--seconds") seconds = number(arg, value(), 0, 1'000'000'000);
        else if (arg == "--skill") {
            const std::string str(value());
            char* end = nullptr;
            const float v = std::strtof(str.c_str(), &end);
            if (str.empty() || *end != '\0' || !(v >= 0.0f && v <= 1.0f)) usage();
            skillLevel = v;
        }
        else if (arg == "--map") mapPath = value();
        else usage();
    }

    const td::Tilemap map = loadMap(mapPath, argv[0]);
    std::optional<td::MissionDef> mission; // loaded when the server says it plays one
    const auto resolve = [&](const td::net::Welcome& w) -> std::expected<std::uint64_t, std::string> {
        if (w.rules.mode != td::GameMode::Mission) return map.contentHash();
        if (!mission) {
            auto loaded = td::server::loadMission(argv[0], w.mapNameView());
            if (!loaded) return std::unexpected(loaded.error());
            mission = std::move(loaded->def);
        }
        return td::missionHash(*mission);
    };
    const Skill skill(skillLevel);
    std::vector<Bot> bots(count);
    for (std::size_t i = 0; i < bots.size(); ++i) {
        bots[i].map = map;
        std::string error;
        auto transport = td::net::connectEnet(host, port, &error);
        if (!transport) {
            std::println(stderr, "td_bots: {}", error);
            return 1;
        }
        bots[i].net = std::make_unique<td::netclient::NetClient>(std::move(transport), bots[i].map, std::format("bot{}", i + 1));
        bots[i].net->setContentResolver(resolve);
        bots[i].rng = td::Rng(0x9e3779b97f4a7c15ull * (i + 1));
    }
    std::println("td_bots: {} bots (skill {:.2f}) -> {}:{}", count, skillLevel, host, port);

    std::signal(SIGINT, onSignal);
    std::signal(SIGTERM, onSignal);
    const auto dt = std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(td::kTickDtSeconds));
    const auto start = Clock::now();
    auto next = start;
    auto last = start;
    while (!gStop) {
        if (seconds > 0 && Clock::now() - start > std::chrono::seconds(seconds)) break;
        // Real elapsed time (capped like the client): if this loop runs slow, the
        // bots' clocks must not fall behind the server's.
        const auto frameStart = Clock::now();
        const double frameDt = std::min(std::chrono::duration<double>(frameStart - last).count(), 0.25);
        last = frameStart;
        std::size_t alive = 0;
        for (std::size_t i = 0; i < bots.size(); ++i) {
            Bot& b = bots[i];
            b.net->update(frameDt, b.think(skill, static_cast<float>(frameDt)));
            b.net->buildView(b.view);
            if (mission) b.stepMission(*mission);
            for (const td::Event& e : b.net->events())
                if (e.type == td::EventType::PickedUp && e.entity.index == b.net->localSlot()) ++b.pickedUp;
            if (b.net->state() == td::netclient::ConnectionState::Disconnected) {
                if (!b.reported) std::println("td_bots: bot{} disconnected: {}", i + 1, b.net->disconnectReason());
                b.reported = true;
            } else {
                ++alive;
            }
        }
        if (alive == 0) return 1;
        next += dt;
        const auto now = Clock::now();
        if (now - next > std::chrono::milliseconds(250)) next = now;
        std::this_thread::sleep_until(next);
    }
    for (Bot& b : bots) {
        const td::Player* me = b.view.local();
        if (me) std::println("td_bots: {} kills {} deaths {} corrections {} (max {:.2f} px) travelled {:.0f} px pickups {}",
                             b.net->playerName(b.net->localSlot()), me->kills, me->deaths, b.net->totalCorrections(), b.net->largestCorrectionPx(),
                             b.travelled, b.pickedUp);
        b.net->disconnect();
    }
    return 0;
}
