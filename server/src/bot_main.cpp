// Headless bot clients for testing deathmatch alone and for soak runs. Each bot
// is a full NetClient (prediction, interpolation) over its own ENet connection.
//
//   td_bots [--connect host[:port]] [--count 4] [--seconds N] [--map path.tmj]
//
// Bots wander, and shoot at players they can see (line of sight, in range),
// with some aim error. They see exactly what a real client sees.
#include "core/collision.hpp"
#include "core/rng.hpp"
#include "mapio/tiled.hpp"
#include "net/protocol.hpp"
#include "net/transport.hpp"
#include "netclient/net_client.hpp"

#include <chrono>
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

struct Bot {
    std::unique_ptr<td::netclient::NetClient> net;
    td::netclient::ViewState view;
    td::Rng rng{1};
    td::Vec2 goal{};
    int goalTicks = 0;
    td::Vec2 lastPos{};
    int stuckTicks = 0;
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
        if (--goalTicks <= 0 || td::length(goal - me.pos) < 12.0f || stuckTicks > 30) {
            for (int tries = 0; tries < 20; ++tries) {
                const td::Vec2 size = map.sizePixels();
                const td::Vec2 p{rng.range(0.0f, size.x), rng.range(0.0f, size.y)};
                if (!map.solid(static_cast<int>(p.x / td::kTileSize), static_cast<int>(p.y / td::kTileSize))) {
                    goal = p;
                    break;
                }
            }
            goalTicks = 120 + static_cast<int>(rng.range(0.0f, 180.0f));
            stuckTicks = 0;
        }
        stuckTicks = td::length(me.pos - lastPos) < 0.2f ? stuckTicks + 1 : 0;
        lastPos = me.pos;
        const td::Vec2 dir = td::normalizeOrZero(goal - me.pos);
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
    while (!gStop) {
        if (seconds > 0 && Clock::now() - start > std::chrono::seconds(seconds)) break;
        std::size_t alive = 0;
        for (std::size_t i = 0; i < bots.size(); ++i) {
            Bot& b = bots[i];
            b.net->update(td::kTickDtSeconds, b.think(map));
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
        if (me) std::println("td_bots: {} kills {} deaths {} corrections {}", b.net->playerName(b.net->localSlot()),
                             me->kills, me->deaths, b.net->totalCorrections());
        b.net->disconnect();
    }
    return 0;
}
