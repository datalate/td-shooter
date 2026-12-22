// Dedicated server: authoritative simulation at 60 Hz over ENet.
//
//   td_server [--port 27015] [--map path.tmj] [--mode dm|waves] [--frags 25]
//             [--time 10] [--max-players 16] [--snapshot-hz 30] [--seed N] [--ticks N]
//
// --ticks N stops after N ticks (0 = run until Ctrl+C); handy for headless
// ASan runs. A bare number is accepted as --ticks for compatibility.
#include "game_server.hpp"
#include "mapio/tiled.hpp"
#include "net/protocol.hpp"
#include "net/transport.hpp"

#include <chrono>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <print>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {

volatile std::sig_atomic_t gStop = 0;
extern "C" void onSignal(int) { gStop = 1; }

// Map lookup: explicit path, then next to the executable, then the source tree.
td::Tilemap loadMap(const std::string& explicitPath, const char* argv0) {
    std::vector<std::filesystem::path> candidates;
    if (!explicitPath.empty()) candidates.emplace_back(explicitPath);
    candidates.push_back(std::filesystem::path(argv0).parent_path() / "assets/maps/arena.tmj");
    candidates.emplace_back(TD_SOURCE_ASSET_DIR "/maps/arena.tmj");
    for (const auto& path : candidates) {
        if (!std::filesystem::exists(path)) continue;
        if (auto map = td::mapio::loadTiledMapFile(path)) {
            std::println("td_server: map {}", path.string());
            return std::move(map->tilemap);
        } else {
            std::println(stderr, "td_server: {}: {}", path.string(), map.error());
        }
    }
    std::println("td_server: using built-in test arena");
    return td::makeTestArena();
}

[[noreturn]] void usage() {
    std::println(stderr,
                 "usage: td_server [--port N] [--map path] [--mode dm|waves] [--frags N] [--time MIN]\n"
                 "                 [--max-players N] [--snapshot-hz 30|60] [--seed N] [--ticks N]");
    std::exit(2);
}

unsigned long number(std::string_view s) {
    char* end = nullptr;
    const std::string str(s);
    const unsigned long v = std::strtoul(str.c_str(), &end, 10);
    if (str.empty() || *end != '\0') usage();
    return v;
}

} // namespace

int main(int argc, char* argv[]) {
    using Clock = std::chrono::steady_clock;

    std::uint16_t port = td::net::kDefaultPort;
    std::string mapPath;
    td::server::ServerConfig config;
    config.rules.mode = td::GameMode::Deathmatch;
    config.seed = static_cast<std::uint64_t>(Clock::now().time_since_epoch().count());
    unsigned long maxTicks = 0;
    unsigned long snapshotHz = 30;

    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        auto value = [&]() -> std::string_view {
            if (i + 1 >= argc) usage();
            return argv[++i];
        };
        if (arg == "--port") port = static_cast<std::uint16_t>(number(value()));
        else if (arg == "--map") mapPath = value();
        else if (arg == "--mode") {
            const std::string_view m = value();
            if (m == "dm" || m == "deathmatch") config.rules.mode = td::GameMode::Deathmatch;
            else if (m == "waves") config.rules.mode = td::GameMode::Waves;
            else usage();
        } else if (arg == "--frags") config.rules.fragLimit = static_cast<std::uint16_t>(number(value()));
        else if (arg == "--time") config.rules.timeLimitTicks = static_cast<std::uint32_t>(number(value()) * 60 * td::kTickRate);
        else if (arg == "--max-players") config.maxPlayers = number(value());
        else if (arg == "--snapshot-hz") snapshotHz = number(value());
        else if (arg == "--seed") config.seed = number(value());
        else if (arg == "--ticks") maxTicks = number(value());
        else if (!arg.empty() && arg[0] != '-') maxTicks = number(arg);
        else usage();
    }
    if (snapshotHz == 0 || snapshotHz > td::kTickRate) usage();
    config.snapshotInterval = static_cast<std::uint8_t>(td::kTickRate / snapshotHz);
    config.log = [](std::string_view msg) { std::println("td_server: {}", msg); };

    std::string error;
    auto transport = td::net::listenEnet(port, config.maxPlayers + 4, &error);
    if (!transport) {
        std::println(stderr, "td_server: {}", error);
        return 1;
    }

    td::server::GameServer server(*transport, loadMap(mapPath, argv[0]), config);
    std::println("td_server: {} on UDP port {}, up to {} players, {} Hz snapshots",
                 config.rules.mode == td::GameMode::Deathmatch ? "deathmatch" : "waves", port, config.maxPlayers,
                 td::kTickRate / config.snapshotInterval);

    std::signal(SIGINT, onSignal);
    std::signal(SIGTERM, onSignal);

    const auto dt = std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(td::kTickDtSeconds));
    auto next = Clock::now();
    unsigned long ticks = 0;
    while (!gStop && (maxTicks == 0 || ticks < maxTicks)) {
        server.tick();
        ++ticks;
        if (ticks % (60ul * td::kTickRate) == 0)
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
