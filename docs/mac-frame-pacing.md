# Frame pacing on macOS

Notes from the frame-pacing investigation (December 2026). The client runs smoothly on
Linux (Vulkan); on macOS (Metal) frames were uneven. This file records what was measured,
what was ruled out, what the code does now and what is still open.

## Test machines

- **M5 Pro:** macOS 27.3, built-in display at a fixed 120 Hz. Low Power Mode off, nothing
  else running. TestUFO in Safari holds a steady 120 Hz.
- **M1:** an older Mac with a 60 Hz display.
- **Linux desktop (reference):** Vulkan. Debug build 3000+ fps uncapped (avg 0.28 ms,
  worst 0.3–0.7 ms); release 15k+ fps, GPU-limited (CPU ~6 %, GPU ~80 %).

## The cause

SDL 3.4.8's Metal backend (`SDL_gpu_metal.m`) gets a drawable with `nextDrawable` (around
line 3927) and presents with `[cmd presentDrawable:]` (around 4077) as soon as the GPU is
done, with no display-link pacing. `displaySyncEnabled = (presentMode != IMMEDIATE)`
(around 3676 and 4021). macOS throttles the app through `nextDrawable`, so frames sometimes
miss a refresh and the rate drops to about 80 or 60 Hz for a while on a 120 Hz screen, even
for a frame that only clears the screen. The wait shows up wherever the game first waits
on macOS: usually the swapchain acquire (WAIT), sometimes `SDL_PumpEvents` (EVENTS).

- SDL issue: <https://github.com/libsdl-org/SDL/issues/14456> (open).
- SDL PR #15279 ("Macos latency fix", +1341/−985) is open and unmerged; its author calls it
  "a very bad attempt" and another user saw no improvement on an M2 Pro.
- Apple's recommended `CAMetalDisplayLink` is not reachable through SDL_GPU.
- Metal has no mailbox mode, so with vsync off the game can't drop surplus frames: above the
  refresh rate it runs out of drawables and blocks in `nextDrawable` at random moments
  (spikes that get more frequent at higher fps).

## Ruled out

- **The game's own work:** release builds use about 0.3–0.5 ms of CPU per frame; the spikes
  were waiting.
- **Our GPU work:** a clear-only test frame had the same spikes.
- **Input/events:** event-pump spikes happened with zero or one event per frame. The gamepad
  subsystem (which polls and rescans controllers inside every pump on macOS) is no longer
  started, with no change.
- **Frames in flight and Retina resolution:** 3 frames in flight and half resolution did
  not help (both removed again; the client uses 2 frames in flight).
- **The fps cap's sleep:** `SDL_DelayPrecise` hits its target exactly (`--debug` logs the
  requested vs actual sleep).
- **The local player's motion:** it is interpolated between 60 Hz ticks
  (`NetClient::predictionAlpha`) and the camera follows it with an exponential filter, so
  nothing snaps to whole ticks.

## Measurements

**M5 Pro, 120 Hz:**
- Uncapped vsync off: ~300 fps with uneven frame times.
- 60 cap: a flat frame-time line, but it feels laggier.
- Game Mode, fullscreen, vsync off, 120 cap: holds ~120 fps with small jitter, the best
  setup so far. The remaining hitches were `nextDrawable` blocking 5–9 ms in the acquire,
  plus separate bursts of 5–17 ms in `SDL_PumpEvents` during gameplay.
- The Metal HUD (`MTL_HUD_ENABLED=1`) confirmed the uneven present intervals.

**M1, 60 Hz, with display-link pacing:**
- Vsync on: the acquire waits ~4.7 ms after the wake, and the pump takes another 3–6 ms; macOS
  splits its vsync wait between the two. The Metal HUD graph is smooth and gameplay is OK.
- Vsync off, 60 cap: wakes exactly every 16.7 ms and the acquire takes 0.1 ms. Pump times
  alternate ~3.7 ms / under 1 ms. Measuring the time step after the pump therefore gave
  alternating 20/13 ms steps; it is now taken before the pump (see below).
- Vsync off, 120 cap: timer pacing, no real slow frames, the pump takes 2–4 ms. Feels smoother
  than 60 (fresher frames, lower latency), but the Metal HUD shows spikes, more often the
  higher the fps.
- An isolated 27.8 ms event pump appeared once.

## What the code does now

- **App bundle with Game Mode** (`MACOSX_BUNDLE`, `client/macos/Info.plist`: games category,
  `LSSupportsGameMode`): macOS only grants Game Mode to bundles. Game Mode can't be forced
  in a window.
- **Swapchain acquire before input:** `Renderer::beginFrame()` (the frame-in-flight fence
  and, on Metal, the wait for a drawable) runs before events and input are read.
- **Vsync and FPS CAP in OPTIONS.** Vsync on = FIFO, never MAILBOX (MAILBOX doesn't block:
  3000+ fps on Linux). Vsync off = IMMEDIATE, else MAILBOX, else FIFO. The cap has the
  steps 60 / 120 / UNLIMITED.
- **`App::paceFrame()`:**
  - **Display-link pacing** (macOS 14+, `client/src/gpu/display_link_mac.mm`: NSView's
    `displayLinkWithTarget:selector:`, timestamps moved onto the `SDL_GetTicksNS` clock).
    Each frame wakes half a refresh (`kDisplayLinkLeadDiv`) before a vblank, never twice
    per vblank slot, so presents can't drift into the refresh deadline. It runs every
    refresh with vsync on, and every round(cap/refresh) refreshes with vsync off and a cap
    at or below the refresh rate.
  - **Timer pacing** otherwise, including vsync off with a cap above the refresh rate:
    `SDL_DelayPrecise` to a fixed schedule, restarted when a frame is over a period late.
    It is skipped when vsync is on and the cap is at or above the refresh rate, so only one
    limiter runs.
  - Capping vsync off at the refresh rate on macOS removes the spikes, but it was tried and
    reverted: the user prefers 120 fps on a 60 Hz screen for its lower latency.
- **Frame time step (`frameSeconds`):** under display-link pacing it is the interval between
  the targeted vblanks, i.e. when frames are actually shown. Otherwise it is measured right
  after `beginFrame()` and before the event pump, because the pump's time varies by several
  ms per frame on macOS.
- **Diagnostics:**
  - The F3 graph stacks WORK / EVENTS / OUTSIDE / WAIT per frame.
  - `--debug` logs:
    - whether display-link pacing is on, with its refresh period and how many refreshes
      each frame takes;
    - slow frames (over 1.5× the budget, or a pump over 2 ms), with WAIT split into the
      cap sleep (actual vs requested) and the acquire.
  - The title's `cpu` time excludes every GPU/vsync wait.

## Open

- **Event-pump stalls** (5–17 ms bursts during gameplay; one 27.8 ms). Next step: run
  `sleep 10; sample td_client 5 -file ~/td_sample.txt` while playing and look at what
  Cocoa's run loop does on the main thread.
- **M5 Pro retest** with display-link pacing: 120 Hz with vsync on (the fair comparison with
  Linux), and vsync off with a 120 cap.
- **Adaptive lead (idea):** with vsync off, wake closer to the vblank, as late as the
  measured frame time (pump + work + submit) plus a safety margin. That would give the
  freshness of 120 fps without the drawable spikes. Risk: the M1's pump alone takes 3–4
  ms, so a lead that is too short misses vblanks.
- **Upstream:** watch SDL #14456. A proper fix in SDL's Metal backend (display-link
  presents) would make most of this unnecessary.
