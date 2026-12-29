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

SDL's Metal backend (`SDL_gpu_metal.m`; measured on 3.4.8, unchanged in this path as of
3.4.22) gets a drawable with `nextDrawable` (around line 3936 in 3.4.22) and presents with
`[cmd presentDrawable:]` (around 4094) as soon as the GPU is done, with no display-link
pacing. `displaySyncEnabled = (presentMode != IMMEDIATE)` (around 3681 and 4030). macOS
throttles the app through `nextDrawable`, so frames sometimes miss a refresh and the rate drops to about 80 or 60 Hz for a while on a 120 Hz screen, even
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

- **A deferred Core Animation commit inside the pump** (2026-12-29): a
  `[CATransaction flush]` after every submit always took 0 ms and changed nothing, so
  there is no pending implicit transaction there; the pump time is something else.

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

## The second cause: a display link on the main run loop

The first display-link pacing made things *worse* (see the table below). The reason is where
the link was running: `[view displayLinkWithTarget:...]` was added to the **main** run loop,
and a main-run-loop source is only serviced inside `SDL_PumpEvents` - i.e. once per frame,
at the moment the pacing itself chose. So the loop read its own output:

- the `link.timestamp` values it reported landed in two stable clusters about 8.2 ms apart;
- the implied vblank phase had a standard deviation of 3.1-3.9 ms and a range of 9 ms;
- the wake time was computed straight from that sample, so the schedule oscillated and
  regularly jumped a whole refresh.

A control experiment (`CADisplayLink` on a free run loop, no Metal, no SDL) showed the link
itself is exact: 16.666 ms spacing, no drift. Moving the link onto its **own thread** with
its own run loop (`NSQualityOfServiceUserInteractive`) gave, measured against the reported
grid: phase 0.00, delivery delay 0.03-0.10 ms, exactly 60.0 Hz. The pair (vblank, period) is
published under a seqlock and read by the frame loop.

## Measurements

Measured with a standalone probe (SDL3 + Metal, same acquire/present path as the client) on
the **M1, 60 Hz**. The probe reconstructs the vblank grid and asks, per refresh, which
rendered frame was the newest one presented before it:

- *repeat* = refreshes showing the same frame again (judder);
- *new* = refreshes showing a fresh frame;
- *age* = vblank − present time, i.e. roughly the photon latency of what is shown.

| configuration | repeat | new | age p50 |
|---|---|---|---|
| vsync off, uncapped, no pacing (**the old default**) | 3.1 % | 0.0 % | - (68.5 % of refreshes skipped 2+ frames, shown-dt p99 30.6 ms) |
| display-link pacing on the main run loop (the old macOS path) | 12.4-16.9 % | - | shown-dt p95 ≈ 41 ms |
| vsync on, plain FIFO | low | - | 14.75 ms |
| **threaded link + present-before-vblank, lead 3 ms, vsync on** | **1.0 %** | **98.2 %** | **2.31 ms** (p95 2.55) |
| threaded link + lead 4-5 ms, vsync on | 0.4-0.8 % | 98.7-99.3 % | 7.3-9.1 ms |
| threaded link + lead 2 ms, vsync **off** | 1.1 % | - | 3.29 ms |
| threaded link + lead 4 ms, vsync **off** | 0.8 % | - | 7.37 ms |

Notes:
- The old default (vsync off, uncapped) rendered ~300 fps and showed *no* fresh frame on a
  typical refresh: `nextDrawable` blocked at random (acquire p95 12.4 ms, p99 17.6 ms) and
  the queued frames arrived in bursts. That is the "not playable" report.
- `age ≈ 1.8 × lead`, monotonic and stable (p95 within ~0.3 ms of p50), so the lead is the
  single knob for the latency/miss trade-off.
- With an artificial 6 ms of CPU work per frame the age collapsed to 1.74 ms and repeats
  rose: the lead has to track the measured frame cost, it can't be a constant.
- Vsync on and vsync off behave the same once the pacing lands presents before the vblank.

In the client itself (`--debug`, menu scene, M1 60 Hz) both vsync settings now report a
steady 60 fps with a lead of ~3.2 ms, presents landing 2.7 ms before the vblank and 0.0 %
of frames missing their target.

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

**M1, 60 Hz, under gameplay load** (local `td_server` + `td_bots --count 4 --skill 0.7`, the
client joined over ENet; this is what reproduced the user's report, which the quiet menu
scene above never did):

| | before the acquire cap + re-phaser | after |
| --- | --- | --- |
| worst second, vsync on | **100.0 % missed, held 14+ s** (twice in 65 s) | 77.8 %, recovered in ~2 s |
| lead in that state | pinned at 8.33 ms (`interval/2`) | 8.33 ms briefly, back to 3–5 ms |
| vsync off, 65 s | the original "not playable" case | ≤ 4.8 % missed, no stall |
| fps, 182 s vsync on | — | 180 s at 60–61, 2 s at 59 |

Both residual incidents in the 182 s run were caught in full: a pair of 12–14 ms event pumps
(then a 9.6 and a 10.5 ms blocked acquire), and a 27.5 ms acquire out of nowhere with the
pump at 0.1 ms (a system stall). In both the re-phaser fired and the miss rate fell back to
0.0 % within about two seconds, at a sustained 60 fps throughout.

## What the code does now

- **App bundle with Game Mode** (`MACOSX_BUNDLE`, `client/macos/Info.plist`: games category,
  `LSSupportsGameMode`): macOS only grants Game Mode to bundles. Game Mode can't be forced
  in a window.
- **Own main loop, one event pump per frame** (`client/src/main.cpp`, `App::pumpEvents`):
  SDL's main callbacks (`SDL_MAIN_USE_CALLBACKS`, used until 2026-12-28) pump events
  before every `SDL_AppIterate` and only hand them to `SDL_AppEvent` there
  (`src/main/generic/SDL_sysmain_callbacks.c`, `SDL_IterateMainCallbacks`). So macOS ran
  its event loop twice per frame (SDL's pump showed up as OUTSIDE), and events pumped by
  `iterate()` after the frame wait (wheel, number keys, reload, melee, clicks, Esc) were
  handled a whole frame later. Now `iterate()` pumps once and handles every event itself.
  The cost: no frames during a window resize drag on macOS/Windows.
- **No window title updates on macOS** (`App::titleStats_`, `--title-stats` turns them
  back on): the once-a-second `SDL_SetWindowTitle` with the fps stats caused hitches; the
  user saw issues go away with it off (2026-12-29). The F3 overlay shows the same stats.
- **Swapchain acquire before input:** `Renderer::beginFrame()` (the frame-in-flight fence
  and, on Metal, the wait for a drawable) runs before events and input are read.
- **Vsync and FPS CAP in OPTIONS.** Vsync on = FIFO, never MAILBOX (MAILBOX doesn't block:
  3000+ fps on Linux). Vsync off = IMMEDIATE, else MAILBOX, else FIFO. The cap has the
  steps 60 / 120 / UNLIMITED.
- **The display link runs on its own thread** (macOS 14+,
  `client/src/gpu/display_link_mac.mm`: NSView's `displayLinkWithTarget:selector:`, added to
  a run loop on a dedicated `NSThread`, timestamps moved onto the `SDL_GetTicksNS` clock and
  published under a seqlock). Never the main run loop - see above.
- **`gpu::VblankClock`** (`client/src/gpu/vblank_clock.hpp`, SDL-free, unit-tested in
  `tests/test_pacing.cpp`): a phase-locked loop over those samples. It holds an anchor and a
  period, rejects residuals beyond a quarter period as noise (re-anchoring after 30 in a
  row), re-anchors outright when the period changes by more than 10 % (another display), and
  answers `nextAfter(t)`. Locking onto the grid rather than using the newest raw sample is
  what keeps the schedule from chasing its own jitter.
- **`App::paceFrame()`:**
  - **Vblank pacing**, whenever the clock is valid, with vsync **on or off**: the frame is
    started so that its present lands shortly *before* the vblank it is aimed at
    (`gpu::planFrame`). The next frame targets `prevTarget + interval` and only jumps
    forward when that vblank is already too close to hit, so a hitch costs one refresh
    instead of resetting the cadence. `interval = n × refresh` with
    `n = max(1, round(cap / refresh))`: one frame per refresh unless the FPS CAP asks for
    fewer. A cap above the refresh rate (or UNLIMITED) is one per refresh - the display
    cannot show more, and rendering faster only queues frames and makes `nextDrawable`
    block at random.
  - **The lead is adaptive** (`gpu::paceLead`): `cost + cost/2 + 1.5 ms`, clamped to
    [2 ms, interval/2]. `cost` is the measured wake→present time plus what runs after the
    present (stats, the window title once a second), filtered to rise instantly and decay
    slowly (`kFrameCostGain`), so one slow frame widens the margin at once and a quiet
    period narrows it back down. **The acquire's share of `cost` is capped at 4 ms**
    (`kAcquireBudgetNs`): waiting on our own GPU work is worth starting earlier for, but a
    block on a full drawable queue ends at the vblank however early we ask, so feeding the
    whole block in only pulls the wake into a longer block — see below.
  - **Re-phasing after a stuck present** (`gpu::Rephaser`): a present that lands *after* its
    target vblank joins the display's queue for the next refresh, and with the queue full
    `nextDrawable` blocks until a vblank — which lands the next frame late too. The state
    feeds itself. Measured before the fix: a lead pinned at `interval/2` (8.33 ms), every
    present ~4 ms late, **100 % missed for 14+ seconds** at a steady 60 fps, i.e. a
    permanent extra refresh of latency rather than judder. After four missed presents in a
    row the pacing aims one refresh further out for a single frame: the queued picture gets
    its refresh, the acquire stops blocking and the schedule re-phases. A 30-frame hold
    afterwards keeps a cause this cannot fix down to one frame in 30.
  - **Timer pacing** is the fallback (no display link: Linux, Windows, macOS 13):
    `SDL_DelayPrecise` to a fixed schedule, restarted when a frame is over a period late.
    It is skipped when vsync is on and the cap is at or above the refresh rate, so only one
    limiter runs.
  - **`--no-vblank-pace`** turns the whole thing off and falls back to the timer, to A/B it.
  - This replaces the earlier "cap vsync-off to the refresh rate" idea, which was reverted
    because the user preferred 120 fps on a 60 Hz screen for its latency. With the present
    landing just before the vblank that trade is gone: ~3 ms of photon latency at 60 fps,
    against 5.3 ms at an uncapped 300 fps *and* a far worse picture.
- **Frame time step (`frameSeconds`):** under vblank pacing it is the interval between
  the targeted vblanks, i.e. when frames are actually shown. Otherwise it is measured right
  after `beginFrame()` and before the event pump, because the pump's time varies by several
  ms per frame on macOS.
- **Diagnostics:**
  - The F3 graph stacks WORK / EVENTS / OUTSIDE / WAIT per frame, and (when vblank pacing is
    running) a PACE line: the lead, how much of it was left when the frame was presented,
    and the share of frames that missed their vblank.
  - `--debug` logs:
    - whether the display link is on, with its refresh period and how many refreshes
      each frame takes;
    - once a second, the same pacing numbers as the overlay;
    - slow frames (over 1.5× the budget, or a pump over 2 ms), with WAIT split into the
      cap sleep (actual vs requested) and the acquire, and EVENTS split into
      `SDL_PumpEvents` and our handlers;
    - the first miss of every run (`missed the vblank by …`) with the same breakdown. This
      is the one to read for isolated dropped frames: they show on the Metal HUD but stay
      well under the slow-frame threshold, so nothing else catches them;
    - every re-phase skip, with how late the presents were.
  - The title's `cpu` time excludes every GPU/vsync wait.

## Open


- **On macOS, prefer vsync on.** Since the pacing rewrite it costs nothing: UNLIMITED gives
  `n = 1` either way, so the frame rate is identical, and both settings present ~2.5–3 ms
  before the vblank, so latency matches within a millisecond. What vsync adds is
  quantization — a frame that lands before its vblank is shown at exactly one refresh, which
  absorbs our sub-millisecond wake jitter. With vsync off the on-screen interval *is* the
  present interval, so that jitter goes straight to the screen (a continuously wiggling
  Metal HUD line, plus a spike/dip pair for every late present). This is the reverse of the
  pre-rewrite situation, where vsync off was the low-latency option. Linux keeps the old
  trade, since it has no vblank pacing.
- **A blocked acquire, roughly once every 15–30 s.** This is what is left, and it is the
  main reason the Metal HUD shows an occasional doubled frame interval at ~59.5 fps. With
  `--debug` now logging the first miss of every run (`missed the vblank by …`), the
  steady-state episodes are `nextDrawable` blocking **6–9 ms with `pump` at 0.1 ms and
  `work` at 1–3 ms** — nothing of ours is running, the compositor is simply holding the
  drawables. One 27.3 ms block appeared in 90 s. Measured per 90 s DM run (four bots),
  after the startup burst: vsync off 6 episodes, vsync on 3, fullscreen vsync off 4 — small
  samples, no clear winner, all ≈0.1–0.3 % of frames. Since an isolated block is already
  late by the time we see it, the only lever we hold is `paceLead`: absorbing a 9 ms block
  needs a ~12 ms lead, i.e. **+9 ms of latency on every frame to save 0.2 % of them**. Not
  worth it unless the user asks for the opposite trade.
- **Event-pump stalls are no longer the main cause.** Now that `--debug` splits EVENTS into
  the pump and our handlers, every spike measured on the M1 is **entirely inside
  `SDL_PumpEvents`** (`events` and `pump` equal to the tenth of a millisecond), so it is
  Cocoa's run loop, not our handlers. `sample` shows why: inside
  `nextEventMatchingMask:` AppKit runs `CA::Transaction::flush_as_runloop_observer` →
  `commit()` → `mach_msg` to the window server, and via
  `+[CATransaction NS_setFlushesWithDisplayLink]` a `NSDisplayCycleFlush` →
  `-[NSWindow layoutIfNeeded]` → recursive `NSView layoutSubtreeIfNeeded`. But the cost is
  concentrated at startup: a burst of 10–60 ms pumps in the first second or two (the window
  appearing, the connect, and in fullscreen the transition animation), then **one 4–6 ms
  spike per minute or so**. If it ever gets worse, run
  `sleep 10; sample td_client 5 -file ~/td_sample.txt` while playing and look at what
  Cocoa's run loop does on the main thread.
- **Fullscreen and Game Mode do not help the pacing** (measured, 90 s each, same load).
  Windowed 9 miss episodes vs fullscreen 8, with the same 7–9 ms acquire blocks in both;
  the extra fullscreen slow frames were all its transition animation (63.9 and 106.2 ms
  pumps). The HUD reporting `Composited` and `Game Mode Off` is therefore a red herring for
  frame timing — worth having `--fullscreen` for Game Mode's other effects, not for this.
- **M5 Pro retest** with vblank pacing: 120 Hz with vsync on (the fair comparison with
  Linux), and vsync off.
- **Lead tuning:** `paceLead`'s 1.5× factor and 1.5 ms margin come from the M1 probe runs.
  If misses show up on a faster display, widen them; if latency matters more than the last
  fraction of a percent of repeats, narrow them. The numbers are on the F3 overlay.
- **Upstream:** watch SDL #14456. A proper fix in SDL's Metal backend (display-link
  presents) would make most of this unnecessary.
