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

// Stateless per-shot randomness: a pure function of (match seed, player slot,
// tick). The client predicts the exact bullet the server will fire because both
// derive its spread from the same three numbers. SplitMix64 finaliser.
constexpr std::uint64_t mixBits(std::uint64_t z) noexcept {
    z = (z ^ (z >> 30u)) * 0xbf58476d1ce4e5b9ULL;
    z = (z ^ (z >> 27u)) * 0x94d049bb133111ebULL;
    return z ^ (z >> 31u);
}

// Triangular-distributed value in (-1, 1): most samples land near zero.
constexpr float shotRandom(std::uint64_t seed, std::uint32_t slot, std::uint32_t tick) noexcept {
    const std::uint64_t h = mixBits(seed + 0x9e3779b97f4a7c15ULL * ((static_cast<std::uint64_t>(slot) << 32u) | tick));
    const float a = static_cast<float>(static_cast<std::uint32_t>(h) >> 8) * (1.0f / 16777216.0f);
    const float b = static_cast<float>(static_cast<std::uint32_t>(h >> 32u) >> 8) * (1.0f / 16777216.0f);
    return a + b - 1.0f;
}

} // namespace td
