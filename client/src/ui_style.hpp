#pragma once

#include "gpu/color.hpp"

// Shared UI palette (HUD and menus).
namespace td::ui {

inline constexpr gpu::Color kText{222, 220, 210, 255};
inline constexpr gpu::Color kTextDim{150, 148, 138, 255};
inline constexpr gpu::Color kAccent{226, 190, 96, 255};
inline constexpr gpu::Color kDanger{214, 62, 52, 255};
inline constexpr gpu::Color kHealth{186, 196, 170, 255};
inline constexpr gpu::Color kArmor{150, 160, 176, 255};     // armor vest points
inline constexpr gpu::Color kOverheal{140, 196, 226, 255}; // hp past maxHp (medkits)

} // namespace td::ui
