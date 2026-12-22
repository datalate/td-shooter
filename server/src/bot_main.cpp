// Headless bot clients for testing deathmatch alone and for soak runs. Each bot
// is a full NetClient (prediction, interpolation) over its own ENet connection.
//
//   td_bots [--connect host[:port]] [--count 4] [--seconds N] [--map path.tmj]
//
// Bots wander between random reachable points (BFS over the tile grid), and shoot at players they can see (line of sight, in range),
// with some aim error. They see exactly what a real client sees.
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
#include <filesystem>
#include <format>
#include <memory>
#include <print>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {

volatile std::sig_atomic_t gStop = 0;
extern "C" void onSignal(int) { gStop = 1; }

td::Tilemap loadMap(const std::string& explicitPath, const char* argv0) {
    std::vector<std::filesystem::path> candidates;
    if (!explicitPath.empty()) candidates.emplace_back(explicitPath);
    candidates.push_back(std::filesystem::path(argv0).parent_path() / "assets/maps/arena.tmj");
    candidates.emplace_back(TD_SOURCE_ASSET_DIR "/maps/arena.tmj");
    for (const auto& path : candidates) {
        if (!std::filesystem::exists(path)) continue;
        if (auto map = td::mapio::loadTiledMapFile(path)) return std::move(map->tilemap);
    }
    std::println("td_bots: using built-in test arena");
    return td::makeTestArena();
}

[[noreturn]] void usage() {
    std::println(stderr, "usage: td_bots [--connect host[:port]] [--count N] [--seconds N] [--map path]");
    std::exit(2);
}

unsigned long number(std::string_view s) {
    char* end = nullptr;
    const std::string str(s);
    const unsigned long v = std::strtoul(str.c_str(), &end, 10);
    if (str.empty() || *end != '\0') usage();
    return v;
}

constexpr float kSightRange = 220.0f; // about what a player sees on screen
constexpr float kAimErrorMax = 0.12f; // radians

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
    PathField path;
    td::netclient::ViewState view;
    td::Rng rng{1};
    td::Vec2 goal{};
    int goalTicks = 0;
    td::Vec2 lastPos{};
    int stuckTicks = 0;
    float travelled = 0.0f; // px, for the summary
    int burstTicks = 0;
    int pauseTicks = 0;
    float aimError = 0.0f;
    bool reported = false;

    td::PlayerInput think(const td::Tilemap& map) {
        td::PlayerInput in{};
        if (!net->hasLocalPlayer()) return in;
        const td::Player& me = net->localPlayer();
        if (!me.alive || view.phase != td::MatchPhase::Playing) return in;

        // Wander: walk toward a random open point; re-pick when there, stuck or bored.
        const int tx = static_cast<int>(me.pos.x / td::kTileSize), ty = static_cast<int>(me.pos.y / td::kTileSize);
        if (--goalTicks <= 0 || td::length(goal - me.pos) < 12.0f || stuckTicks > 30) {
            for (int tries = 0; tries < 20; ++tries) {
                const int gx = static_cast<int>(rng.range(0.0f, static_cast<float>(map.width())));
                const int gy = static_cast<int>(rng.range(0.0f, static_cast<float>(map.height())));
                if (!path.walkable(map, gx, gy)) continue;
                path.build(map, gx, gy);
                if (path.at(map, tx, ty) == PathField::kUnreachable) continue;
                goal = {(static_cast<float>(gx) + 0.5f) * td::kTileSize, (static_cast<float>(gy) + 0.5f) * td::kTileSize};
                break;
            }
            goalTicks = 240 + static_cast<int>(rng.range(0.0f, 360.0f));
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
        in.aimAngle = std::atan2(dir.y, dir.x);

        // Nearest visible enemy player.
        const td::Player* target = nullptr;
        float best = kSightRange;
        for (const td::Player& p : view.players) {
            if (!p.active || !p.alive || p.id.index == net->localSlot()) continue;
            const float d = td::length(p.pos - me.pos);
            if (d < best && td::lineOfSight(map, me.pos, p.pos)) {
                best = d;
                target = &p;
            }
        }
        if (target) {
            const td::Vec2 d = target->pos - me.pos;
            if (burstTicks == 0 && pauseTicks == 0) aimError = rng.range(-kAimErrorMax, kAimErrorMax);
            in.aimAngle = std::atan2(d.y, d.x) + aimError;
            in.moveX *= 0.4f; // slow down while shooting
            in.moveY *= 0.4f;
            if (pauseTicks > 0) {
                --pauseTicks;
            } else {
                in.set(td::InputButton::Fire);
                if (++burstTicks > 20) {
                    burstTicks = 0;
                    pauseTicks = 15 + static_cast<int>(rng.range(0.0f, 30.0f));
                }
            }
        } else {
            burstTicks = 0;
        }
        if (me.ammo == 0 && me.reloadTicks == 0) in.set(td::InputButton::Reload);
        return in;
    }
};

} // namespace

int main(int argc, char* argv[]) {
    using Clock = std::chrono::steady_clock;
    std::string host = "127.0.0.1";
    std::uint16_t port = td::net::kDefaultPort;
    unsigned long count = 4;
    unsigned long seconds = 0;
    std::string mapPath;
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
            if (colon != std::string_view::npos) port = static_cast<std::uint16_t>(number(v.substr(colon + 1)));
        } else if (arg == "--count") count = number(value());
        else if (arg == "--seconds") seconds = number(value());
        else if (arg == "--map") mapPath = value();
        else usage();
    }
    if (count == 0 || count > td::World::kMaxPlayers) usage();

    const td::Tilemap map = loadMap(mapPath, argv[0]);
    std::vector<Bot> bots(count);
    for (std::size_t i = 0; i < bots.size(); ++i) {
        std::string error;
        auto transport = td::net::connectEnet(host, port, &error);
        if (!transport) {
            std::println(stderr, "td_bots: {}", error);
            return 1;
        }
        bots[i].net = std::make_unique<td::netclient::NetClient>(std::move(transport), map, std::format("bot{}", i + 1));
        bots[i].rng = td::Rng(0x9e3779b97f4a7c15ull * (i + 1));
    }
    std::println("td_bots: {} bots -> {}:{}", count, host, port);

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
            b.net->update(frameDt, b.think(map));
            b.net->buildView(b.view);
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
        if (me) std::println("td_bots: {} kills {} deaths {} corrections {} travelled {:.0f} px",
                             b.net->playerName(b.net->localSlot()), me->kills, me->deaths, b.net->totalCorrections(),
                             b.travelled);
        b.net->disconnect();
    }
    return 0;
}
