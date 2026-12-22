// Headless server stub: runs the authoritative simulation at the fixed tick rate
// with no SDL dependency. Networking is added in a later milestone.
#include "core/input.hpp"
#include "core/world.hpp"
#include "mapio/tiled.hpp"

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <print>
#include <span>
#include <string_view>
#include <thread>
#include <vector>

namespace {

// Map lookup: explicit path, then next to the executable, then the source tree.
td::Tilemap loadMap(int argc, char* argv[]) {
    std::vector<std::filesystem::path> candidates;
    if (argc > 2) candidates.emplace_back(argv[2]);
    if (argc > 0) candidates.push_back(std::filesystem::path(argv[0]).parent_path() / "assets/maps/arena.tmj");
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

} // namespace

int main(int argc, char* argv[]) {
    using Clock = std::chrono::steady_clock;

    // Usage: td_server [ticks] [map.tmj]   (ticks 0 = run forever)
    std::uint32_t maxTicks = 5 * td::kTickRate;
    if (argc > 1) maxTicks = static_cast<std::uint32_t>(std::strtoul(argv[1], nullptr, 10));

    td::World world{1};
    world.setMap(loadMap(argc, argv));
    world.addPlayer();
    const auto tickDuration = std::chrono::duration_cast<Clock::duration>(
        std::chrono::duration<double>(td::kTickDtSeconds));
    auto nextTick = Clock::now();

    std::println("td_server: simulating at {} Hz", td::kTickRate);
    while (maxTicks == 0 || world.tick() < maxTicks) {
        world.step(std::span<const td::PlayerInput>{});
        if (world.tick() % td::kTickRate == 0)
            std::println("tick {:>6}  hash {:016x}", world.tick(), world.stateHash());

        nextTick += tickDuration;
        std::this_thread::sleep_until(nextTick);
    }
    return 0;
}
