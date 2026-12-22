#pragma once

#include <cstdint>

namespace td::gpu {

struct Color {
    std::uint8_t r = 255, g = 255, b = 255, a = 255;
};
static_assert(sizeof(Color) == 4);

inline constexpr Color kWhite{255, 255, 255, 255};

} // namespace td::gpu
