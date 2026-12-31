// Dedicated server: authoritative simulation at 60 Hz over ENet.
//
//   td_server [--port 25015] [--map path.tmj] [--mode dm|waves] [--frags 25]
//             [--time 10] [--max-players 16] [--snapshot-hz 30] [--seed N] [--ticks N]
//   td_server --mission docklands   (co-op; not with --map, --mode, --frags or --time)
//
// --ticks N stops after N ticks (0 = run until Ctrl+C); handy for headless
// ASan runs. A bare number is accepted as --ticks for compatibility.
#include "assets.hpp"
#include "cli.hpp"
#include "game_server.hpp"
#include "mapio/tiled.hpp"
#include "net/protocol.hpp"
#include "net/transport.hpp"

#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <optional>
#include <print>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

namespace {

volatile std::sig_atomic_t gStop = 0;
extern "C" void onSignal(int) { gStop = 1; }

// An explicit --map must load (the server never falls back to another map than
// the one asked for). Otherwise: next to the executable, then the source tree.
td::Tilemap loadMap(const std::optional<std::string>& explicitPath, const char* argv0) {
    if (explicitPath) {
        auto map = td::mapio::loadTiledMapFile(*explicitPath);
        if (!map) {
            std::println(stderr, "td_server: --map {}: {}", *explicitPath, map.error());
            std::exit(2);
        }
        std::println("td_server: map {}", *explicitPath);
        return std::move(map->tilemap);
    }
    if (const auto path = td::server::findAsset(argv0, "maps/arena.tmj")) {
        if (auto map = td::mapio::loadTiledMapFile(*path)) {
            std::println("td_server: map {}", path->string());
            return std::move(map->tilemap);
        } else {
            std::println(stderr, "td_server: {}: {}", path->string(), map.error());
        }
    }
    std::println("td_server: using built-in test arena");
    return td::makeTestArena();
}

[[noreturn]] void usage() {
    std::println(stderr,
                 "usage: td_server [--port N] [--map path] [--mode dm|waves] [--frags N] [--time MIN]\n"
                 "       td_server [--port N] --mission ID   (co-op)\n"
                 "                 [--max-players N] [--snapshot-hz HZ] [--seed N] [--ticks N]");
    std::exit(2);
}

std::uint64_t number(std::string_view option, std::string_view text, std::uint64_t min, std::uint64_t max) {
    return td::cli::numberOption("td_server", option, text, min, max);
}

} // namespace

int main(int argc, char* argv[]) {
    using Clock = std::chrono::steady_clock;

    std::uint16_t port = td::net::kDefaultPort;
    std::optional<std::string> mapPath;
    std::optional<std::string> missionId;
    std::string_view notForMissions; // an option given that a mission would ignore
    td::server::ServerConfig config;
    config.rules.mode = td::GameMode::Deathmatch;
    config.seed = static_cast<std::uint64_t>(Clock::now().time_since_epoch().count());
    constexpr std::uint64_t kAnyNumber = std::numeric_limits<std::uint64_t>::max();
    constexpr std::uint64_t kTicksPerMinute = 60 * td::kTickRate;
    std::uint64_t maxTicks = 0;
    std::uint64_t snapshotHz = 30;

    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        auto value = [&]() -> std::string_view {
            if (i + 1 >= argc) usage();
            return argv[++i];
        };
        if (arg == "--map" || arg == "--mode" || arg == "--frags" || arg == "--time") notForMissions = arg;
        if (arg == "--port") port = static_cast<std::uint16_t>(number(arg, value(), 1, 65535));
        else if (arg == "--mission") missionId = value();
        else if (arg == "--map") mapPath = value();
        else if (arg == "--mode") {
            const std::string_view m = value();
            if (m == "dm" || m == "deathmatch") config.rules.mode = td::GameMode::Deathmatch;
            else if (m == "waves") config.rules.mode = td::GameMode::Waves;
            else usage();
        } else if (arg == "--frags") config.rules.fragLimit = static_cast<std::uint16_t>(number(arg, value(), 0, 65535));
        else if (arg == "--time") {
            constexpr std::uint64_t kMaxMinutes = std::numeric_limits<std::uint32_t>::max() / kTicksPerMinute;
            config.rules.timeLimitTicks =
                static_cast<std::uint32_t>(number(arg, value(), 0, kMaxMinutes) * kTicksPerMinute);
        }
        else if (arg == "--max-players") config.maxPlayers = static_cast<std::size_t>(number(arg, value(), 1, td::World::kMaxPlayers));
        else if (arg == "--snapshot-hz") snapshotHz = number(arg, value(), 1, td::kTickRate);
        else if (arg == "--seed") config.seed = number(arg, value(), 0, kAnyNumber);
        else if (arg == "--ticks") maxTicks = number(arg, value(), 0, kAnyNumber);
        else if (!arg.empty() && arg[0] != '-') maxTicks = number("--ticks", arg, 0, kAnyNumber);
        else usage();
    }
    if (td::kTickRate % snapshotHz != 0) {
        std::println(stderr, "td_server: --snapshot-hz must divide {} evenly (such as 20, 30 or 60), got {}", td::kTickRate,
                     snapshotHz);
        return 2;
    }
    config.snapshotInterval = static_cast<std::uint8_t>(td::kTickRate / snapshotHz);
    config.log = [](std::string_view msg) { std::println("td_server: {}", msg); };

    td::Tilemap map;
    if (missionId) {
        if (!notForMissions.empty()) {
            std::println(stderr, "td_server: {} can't be combined with --mission", notForMissions);
            return 2;
        }
        auto mission = td::server::loadMission(argv[0], *missionId);
        if (!mission) {
            std::println(stderr, "td_server: --mission: {}", mission.error());
            return 2;
        }
        std::println("td_server: mission {} ({} stages)", mission->def.name, mission->def.stages.size());
        config.rules.mode = td::GameMode::Mission;
        config.mapName = *missionId;
        config.mission = std::move(mission->def);
    } else {
        map = loadMap(mapPath, argv[0]);
    }

    std::string error;
    auto transport = td::net::listenEnet(port, config.maxPlayers + 4, &error);
    if (!transport) {
        std::println(stderr, "td_server: {}", error);
        return 1;
    }

    td::server::GameServer server(*transport, std::move(map), config);
    std::println("td_server: {} on UDP port {}, up to {} players, {} Hz snapshots",
                 config.rules.mode == td::GameMode::Deathmatch ? "deathmatch"
                 : missionId                                   ? "co-op mission"
                                                               : "waves",
                 port, config.maxPlayers,
                 td::kTickRate / config.snapshotInterval);

    std::signal(SIGINT, onSignal);
    std::signal(SIGTERM, onSignal);

    const auto dt = std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(td::kTickDtSeconds));
    auto next = Clock::now();
    std::uint64_t ticks = 0;
    while (!gStop && (maxTicks == 0 || ticks < maxTicks)) {
        server.tick();
        ++ticks;
        if (ticks % kTicksPerMinute == 0)
            std::println("td_server: status: tick {}, {} players, state hash {:016x}", server.world().tick(), server.playerCount(),
                         server.world().stateHash());
        next += dt;
        const auto now = Clock::now();
        if (now - next > std::chrono::milliseconds(250)) next = now;
        std::this_thread::sleep_until(next);
    }
    std::println("td_server: shutting down");
    return 0; // transport destructor says goodbye to connected clients
}
