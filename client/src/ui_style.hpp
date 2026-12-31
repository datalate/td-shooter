#pragma once

#include "gpu/color.hpp"

#include <array>

// Shared UI palette (HUD and menus).
namespace td::ui {

inline constexpr gpu::Color kText{222, 220, 210, 255};
inline constexpr gpu::Color kTextDim{150, 148, 138, 255};
inline constexpr gpu::Color kAccent{226, 190, 96, 255};
inline constexpr gpu::Color kDanger{214, 62, 52, 255};
inline constexpr gpu::Color kHealth{186, 196, 170, 255};
inline constexpr gpu::Color kArmor{150, 160, 176, 255};     // armor vest points
inline constexpr gpu::Color kOverheal{140, 196, 226, 255}; // hp past maxHp (medkits)

// Online, each player slot gets its own tint (sprite, name tag, player lists).
inline constexpr std::array<gpu::Color, 16> kSlotTints{{
    {255, 255, 255, 255}, {255, 150, 140, 255}, {150, 200, 255, 255}, {170, 240, 150, 255},
    {255, 220, 120, 255}, {220, 160, 255, 255}, {120, 240, 230, 255}, {255, 170, 210, 255},
    {200, 200, 160, 255}, {255, 190, 150, 255}, {170, 170, 255, 255}, {210, 255, 190, 255},
    {240, 240, 180, 255}, {200, 150, 200, 255}, {150, 220, 190, 255}, {230, 200, 200, 255},
}};

} // namespace td::ui
