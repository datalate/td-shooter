#pragma once

#include <cstdint>

namespace td {

// Small, fast, deterministic PRNG (PCG32). Lives inside the World so that the
// same seed + inputs always produce the same simulation on client and server.
class Rng {
public:
    constexpr explicit Rng(std::uint64_t seed = 0x853c49e6748fea9bULL,
                           std::uint64_t stream = 0xda3e39cb94b95bdbULL) noexcept {
        inc_ = (stream << 1u) | 1u;
        next();
        state_ += seed;
        next();
    }

    constexpr std::uint32_t next() noexcept {
        const std::uint64_t old = state_;
        state_ = old * 6364136223846793005ULL + inc_;
        const auto xorshifted = static_cast<std::uint32_t>(((old >> 18u) ^ old) >> 27u);
        const auto rot = static_cast<std::uint32_t>(old >> 59u);
        return (xorshifted >> rot) | (xorshifted << ((~rot + 1u) & 31u));
    }

    // Uniform float in [0, 1).
    constexpr float nextFloat() noexcept {
        return static_cast<float>(next() >> 8) * (1.0f / 16777216.0f);
    }

    // Uniform float in [lo, hi).
    constexpr float range(float lo, float hi) noexcept { return lo + (hi - lo) * nextFloat(); }

    constexpr std::uint64_t state() const noexcept { return state_; }

private:
    std::uint64_t state_ = 0;
    std::uint64_t inc_ = 0;
};

} // namespace td
