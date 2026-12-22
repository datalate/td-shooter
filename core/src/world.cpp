#include "core/world.hpp"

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

} // namespace

World::World(std::uint64_t seed) noexcept : rng_(seed) {}

void World::step(std::span<const PlayerInput> inputs) {
    (void)inputs; // consumed once entities exist (milestone 3)
    ++tick_;
}

std::uint64_t World::stateHash() const noexcept {
    std::uint64_t h = kFnvOffset;
    hashU64(h, tick_);
    hashU64(h, rng_.state());
    return h;
}

} // namespace td
