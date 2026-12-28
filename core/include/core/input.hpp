#pragma once

#include "core/sim.hpp"

#include <cstdint>

namespace td {

enum class InputButton : std::uint8_t {
    None   = 0,
    Fire   = 1u << 0,
    Reload = 1u << 1,
    Walk   = 1u << 2, // move slowly and quietly
    Melee  = 1u << 3, // strike with whatever is in hand (edge-triggered)
};

// One player's input for one simulation tick. Plain data so it can be sent over
// the network unchanged later.
struct PlayerInput {
    Tick tick = 0;
    float moveX = 0.0f;   // [-1, 1]
    float moveY = 0.0f;   // [-1, 1]
    float aimAngle = 0.0f; // radians, world space
    std::uint8_t buttons = 0;
    // Selected weapon (a WeaponType). Absolute rather than "next/previous", so a
    // lost or repeated input can never skip or double a switch.
    std::uint8_t weapon = 0;
    // Lag compensation, filled in by the server (never sent or predicted): the
    // tick the client was rendering other players at when it produced this input.
    // 0 = unknown, no rewind.
    Tick viewTick = 0;

    constexpr bool has(InputButton b) const noexcept {
        return (buttons & static_cast<std::uint8_t>(b)) != 0;
    }
    constexpr void set(InputButton b) noexcept { buttons |= static_cast<std::uint8_t>(b); }
};

} // namespace td
