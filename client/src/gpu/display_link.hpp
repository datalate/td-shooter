#pragma once

#include <SDL3/SDL.h>

#include <cstdint>

namespace td::gpu {

// When the window's display last refreshed (vblank) and its refresh period, so
// App::paceFrame() can start each frame at a fixed point in the refresh cycle.
// Why: SDL 3.4.8's Metal backend presents as soon as the GPU finishes, without
// pacing to the display (SDL issue #14456). A frame timer that isn't locked to
// the display drifts against it, so presents now and then land just after a
// refresh's deadline; frames queue up and nextDrawable blocks for a refresh.
//
// macOS 14+ only (NSView's CADisplayLink); elsewhere start() returns false and
// the caller keeps its own timer.
struct DisplayTiming {
    std::uint64_t vblankNs = 0; // a recent vblank, in SDL_GetTicksNS() time
    std::uint64_t periodNs = 0; // refresh period
};

#if defined(__APPLE__)

class DisplayLink {
public:
    DisplayLink() = default;
    ~DisplayLink();
    DisplayLink(const DisplayLink&) = delete;
    DisplayLink& operator=(const DisplayLink&) = delete;
    DisplayLink(DisplayLink&&) = delete;
    DisplayLink& operator=(DisplayLink&&) = delete;

    // Follows the display the window is on. Must be stopped (or destroyed)
    // before the window. The link's callback runs on the main run loop, i.e.
    // inside SDL_PumpEvents, so timing() is only read on the main thread.
    bool start(SDL_Window* window);
    void stop();

    // False until the first callback, and when the link has gone quiet (window
    // hidden or minimized), so the caller falls back to its timer.
    bool timing(std::uint64_t nowNs, DisplayTiming& out) const noexcept;

private:
    struct Impl;
    Impl* impl_ = nullptr;
};

#else

class DisplayLink {
public:
    bool start(SDL_Window*) { return false; }
    void stop() {}
    bool timing(std::uint64_t, DisplayTiming&) const noexcept { return false; }
};

#endif

} // namespace td::gpu
