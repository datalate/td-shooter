# TD Shooter

Top-down pixel-art shooter in C++23 that runs on Windows, macOS and Linux.
- **Stack:** SDL3 with SDL_GPU (Vulkan, Metal and D3D12 backends; Windows uses Vulkan, no DXIL). Dependencies come through CMake FetchContent: SDL3, stb_image, nlohmann/json, doctest and ENet.
- **Architecture:** client-server. The game simulation lives in an SDL-free library shared by the client (prediction) and the headless authoritative server. Single player also goes through the network path: an in-process server thread over an in-memory loopback.
- **Feel:** grounded, realistic shooting, not arcade. Bullets are thin and fast, there is recoil, spread bloom and ejected casings, and the sound effects aim to sound like real guns.

## Working rules
- **Never commit, stage or push.** The user handles git. Tell them which new files to add.
- **The Claude shell can open a window on the user's Mac** (SDL video, the `cocoa` driver and window creation all work from it), so the client *can* be launched here for measurements - run it under `timeout` and with `--debug`, since it takes over the screen. It can't be played, so gameplay feel is still verified with builds, tests and headless benchmarks, and then by asking the user to test (`./build/debug/client/td_client.app/Contents/MacOS/td_client`; on macOS the client is an app bundle).
- **Performance:** the user cares about smooth gameplay, best practices and optimized code. In the hot path:
  - no per-frame heap allocations (reuse buffers);
  - data-oriented plain structs;
  - batched draws;
  - low input latency.
- **Warnings:** the build uses `-Werror -Wall -Wextra -Wpedantic -Wconversion` etc. on GCC 16. Keep it clean.
- **Tool scripts** (`tools/`) are Python standard library only.

## Build and test
`README.md` has the user-facing reference: presets, every CLI flag of `td_client`/`td_server`/`td_bots`, controls, tool and shader commands. Keep it in sync when flags, controls or presets change.
```sh
cmake --preset debug && cmake --build --preset debug
ctest --preset debug                 # or ./build/debug/tests/td_tests
cmake --build --preset asan && ctest --preset asan   # ASan + UBSan
./build/debug/server/td_server                       # dedicated DM server, port 25015
./build/debug/client/td_client --connect 127.0.0.1 --name A   # join it (no args = main menu)
./build/debug/server/td_bots --connect 127.0.0.1 --count 3    # headless bot clients
./build/debug/server/td_server --mission docklands   # co-op mission server (bots can join too)
```
- ASan soaks: `td_server --ticks N` with `td_bots ... --seconds N`.
- Bots print kills/deaths/prediction corrections (largest visible correction in px). Their perception: vision cone plus a 26 px radius, a reaction delay, turn-rate-limited aim, aim error that grows when the target moves; a bot that gets shot turns toward the nearest visible player. `--skill` scales all of that and pickup eagerness.

**Shaders:**
- Sources are GLSL in `shaders/src/`. They compile to SPIR-V with glslangValidator and then to MSL with SPIRV-Cross.
- The compiled output is committed in `assets/shaders/`, so normal builds need no shader tooling.
- After editing a shader:
  ```sh
  cmake --preset debug -DTD_COMPILE_SHADERS=ON && cmake --build --preset debug --target td_shaders
  cmake --preset debug -DTD_COMPILE_SHADERS=OFF
  ```
  New `*.vert`/`*.frag` files are picked up automatically by the glob.
- Binding layout (SDL_GPU convention): vertex uniforms in set 1, fragment samplers in set 2, fragment uniforms in set 3.
- Check the MSL texture/sampler indices after adding samplers: SPIRV-Cross numbers them in order of use, so `present.frag` declares its bindings in that order (scene, actors, focus, mask).
- `loadShader()` takes the sampler and uniform-buffer counts. Update them when a shader changes.

**Release CI:** `.github/workflows/{linux,macos,windows}-release.yml`; see `docs/release-ci.md`. The code must build with GCC 14 (the minimum), AppleClang (macOS 13.3 target) and MSYS2 GCC. MSVC isn't supported.

## Detailed notes
Read the one that covers what you're about to change, and put new details there. Keep this file to rules, invariants and pointers.

| File | Covers |
|---|---|
| `docs/architecture.md` | What each source file does, tests and tools, render layers, frame order |
| `docs/networking.md` | Prediction, clock sync, events, lag compensation, game modes, protocol history |
| `docs/missions.md` | Mission phases, shop and economy, map design rules, difficulty ramp, co-op, pickups, armor |
| `docs/gameplay.md` | Player, menu and prefs, debug tools, weapons, melee, enemy AI, fog of war, hit feedback |
| `docs/mac-frame-pacing.md` | Frame pacing on macOS; read before touching `paceFrame`, `frameSeconds` or present modes |
| `docs/release-ci.md` | Release packaging per platform |
| `docs/roadmap.md` | What the user has approved, known bugs, deferred work, ideas |

## Layout
- `core/` (`game_core`): the simulation: world, AI, weapons, missions, pickups. No SDL, no I/O.
- `mapio/`: Tiled `.tmj` maps and `missions.json`.
- `net/`: transport (ENet only in `enet_transport.cpp`), serialization, protocol. SDL-free.
- `netclient/`: `NetClient`, prediction and `ViewState`. SDL-free; shared by the client, the bots and the tests.
- `client/src/`: the SDL client. `app.cpp` is the frame loop and drawing; `menu`, `shop`, `hud`, `audio`, `vfx`, `visibility` (fog), `gpu/`.
- `server/`: `GameServer`, `td_server`, `td_bots`.
- `tests/`: doctest, one file per area.
- `tools/`: generators for maps, missions, the atlas and SFX. Edit the generator, not its output; `arena.tmj` must stay byte-identical when the shared helpers change.
- `assets/`: maps, sprites, sfx, compiled shaders.

## Invariants
**Simulation**
- It advances only through `World::step(inputs)` at a fixed 60 Hz, never reads wall-clock time, and its only randomness is seeded.
- New sim state goes into `stateHash()`.
- `game_core` is built with `-ffp-contract=off`.
- New `PickupType` values are appended, so the indices stay stable.

**Networking** (break these and prediction diverges)
- The server is authoritative. The client predicts only its own player, with the `simulatePlayer()` that the World also uses.
- Inputs are quantized (`quantizeInput`) before prediction.
- Shot spread comes from `shotRandom` and `pelletRandom`, never from the World's RNG.
- The input carries the absolute selected weapon, not a "next weapon" press.
- Missing inputs are filled by `fillMissingInput` on both sides, and a filled input never counts as releasing the trigger.
- Snapshot tick S is `world.tick()` after the step; its local player state is the result of input tick S−1.
- Bump `kProtocolVersion` (now 12) whenever the wire format changes, and add a line to its history in `docs/networking.md`.
- The client loads maps and missions from its own assets and checks the hash. Text from the server never becomes a file path.
- The NetClient keeps a reference to `App::map_.tilemap`, so replace the map in place.

**Client**
- The renderer reads only a `ViewState`, never a World. The local player's aim uses the live cursor (zero aim lag).
- Anything the player should see only when it's in view goes on `Layer::Actors`.
- The GPU and vsync wait comes before input is sampled. Swapchain parameters change only between frames.
- Verbose or diagnostic output goes behind `--debug`.
- Init only SDL video and audio; the gamepad subsystem slows down event pumping on macOS.
