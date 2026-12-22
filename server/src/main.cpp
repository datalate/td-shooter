// Headless server stub: runs the authoritative simulation at the fixed tick rate
// with no SDL dependency. Networking is added in a later milestone.
#include "core/input.hpp"
#include "core/world.hpp"

#include <chrono>
#include <cstdlib>
#include <print>
#include <span>
#include <string_view>
#include <thread>

int main(int argc, char* argv[]) {
    using Clock = std::chrono::steady_clock;

    // Usage: td_server [ticks]   (0 = run forever)
    std::uint32_t maxTicks = 5 * td::kTickRate;
    if (argc > 1) maxTicks = static_cast<std::uint32_t>(std::strtoul(argv[1], nullptr, 10));

    td::World world{1};
    world.setMap(td::makeTestArena());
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
