#pragma once
// Mouse wheel -> weapon step. SDL-free so it can be unit tested.
//
// Made for a notched mouse wheel: every wheel event that crosses a notch is one
// step, whatever its size. macOS scroll acceleration reports a quick spin as
// several notches in one event; stepping that many times would wrap around the
// few guns and land somewhere seemingly random. Fractional deltas (trackpads,
// smooth scrolling) are already accumulated into whole notches by SDL
// (integer_y), so they're not specially handled.

namespace td {

// notches: SDL_MouseWheelEvent::integer_y, positive = away from the user (already
// un-flipped). Returns -1 (previous weapon), +1 (next) or 0.
constexpr int weaponStepFromWheel(int notches) noexcept {
    if (notches > 0) return -1;
    if (notches < 0) return +1; // wheel down = next weapon
    return 0;
}

} // namespace td
