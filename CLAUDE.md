# TD Shooter

Top-down pixel-art shooter in C++23 that runs on Windows, macOS and Linux.
- **Stack:** SDL3 with SDL_GPU (Vulkan, Metal and D3D12 backends; Windows uses Vulkan, no DXIL). Dependencies come through CMake FetchContent: SDL3, stb_image, nlohmann/json and doctest.
- **Plan:** the client comes first. The design is client-server so networking can be added later. The game simulation lives in an SDL-free library shared with a future headless authoritative server.
- **Feel:** grounded, realistic shooting, not arcade. Bullets are thin and fast, there is recoil, spread bloom and ejected casings, and the sound effects aim to sound like real guns.

## Working rules
- **Never commit, stage or push.** The user handles git. Tell them which new files to add.
- **The Claude shell has no display**, so the client can't be run here. Verify with builds and tests, plus headless tests or benchmarks for client-side logic. Then ask the user to test on their Mac (`./build/debug/client/td_client`).
- **Performance:** the user cares about smooth gameplay, best practices and optimized code. In the hot path:
  - no per-frame heap allocations (reuse buffers);
  - data-oriented plain structs;
  - batched draws;
  - low input latency.
- **Warnings:** the build uses `-Werror -Wall -Wextra -Wpedantic -Wconversion` etc. on GCC 16. Keep it clean.
- **Tool scripts** (`tools/`) are Python standard library only.

## Build and test
```sh
cmake --preset debug && cmake --build --preset debug
ctest --preset debug                 # or ./build/debug/tests/td_tests
cmake --build --preset asan && ctest --preset asan   # ASan + UBSan
./build/debug/server/td_server 6000  # headless sim run for N ticks (good under ASan)
```
Other presets: `release` and `server-only` (sets `TD_BUILD_CLIENT=OFF`).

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
- Check the MSL texture/sampler indices after adding samplers.
- `loadShader()` takes the sampler and uniform-buffer counts. Update them when a shader changes.

## Layout
- **`core/` → `game_core`:** the simulation. No SDL, no I/O.
  - `world.hpp/.cpp`: World, entities, tuning structs (`PlayerTuning`, `EnemyTuning`) and `step()`.
  - `ai.cpp`: enemy perception and behaviour.
  - `weapons.hpp/.cpp`: the `WeaponDef` table (M4 only so far; more guns planned), firing and damage.
  - `collision`: tile AABB moves and `raycastTiles` (DDA).
  - `spatial_grid`: broad phase.
  - `rng`: PCG32.
  - `sim.hpp`: 60 Hz tick constants.
  - `input.hpp`: `PlayerInput`, the only thing a player feeds into the sim.
  - `events.hpp`: sim → client events.
- **`mapio/` → `td_mapio`:** Tiled `.tmj` loader. Fills a core `Tilemap` plus the visual layers.
- **`client/src/` → `td_client`:**
  - `app.cpp`: main loop, frame building, draw routing and tuning constants at the top.
  - `input_mapper`: SDL → `PlayerInput`.
  - `audio`: SFX voices and variants.
  - `vfx`: particles, decals, shake and recoil kick.
  - `hud`, `text`: bitmap font.
  - `visibility`: fog-of-war geometry.
  - `sprites.hpp`: atlas regions.
  - `gpu/`: device, renderer, sprite and triangle batches, camera, shaders and textures, RAII handles.
- **`server/`:** headless stub that runs the World.
- **`tests/`:** doctest tests. They also compile `client/src/visibility.cpp`, since it only depends on core.
- **`tools/`:** generators for the arena map, the placeholder atlas and the SFX (layered synthesis).
  - The map has tile layers `ground`, `decor` (grime, cracks, rubble, trash), `shadows` (cast by walls, light from the top-left) and `walls`. The atlas ids are listed at the top of `gen_arena_map.py`. Solid walls are ids 2, 3, 46 and 47.
- **`assets/`:** maps, sprites, sfx, compiled shaders.

## Architecture and invariants
- **Determinism:**
  - The simulation advances only through `World::step(inputs)` at a fixed 60 Hz.
  - It never reads wall-clock time, and its only randomness is the World's seeded PCG32.
  - `stateHash()` (FNV-1a) covers the sim state; the determinism tests rely on it. Add new sim state to the hash.
- **Events:** cleared at the start of every step, so the client must consume them after each step (see `App::iterate`).
- **Client frame:** the client renders with interpolation (`prevPos` → `pos` by alpha). The local player's aim uses the live cursor, so there is zero aim lag. The renderer only reads the World.
- **Entity IDs:** `EntityId` (index + generation) is stable, ready for replication.
- **Rendering:**
  1. The world is drawn at a virtual 480×270 (+1 px margin) into three low-res targets:
     - `Layer::World` → scene: tiles, ground decals, muzzle flashes (`Particle::lit`), debug lines.
     - `Layer::Actors` → actors target: players, enemies, shadows, bullets, air VFX, enemy "?"/"!" markers. Straight-alpha blending onto transparent gives premultiplied colour.
     - Visibility triangles → fog mask.
  2. `present.frag` composites them. Outside the mask the scene is darkened and desaturated and actors are hidden. The result is upscaled by an integer factor with a sub-pixel camera offset.
  3. The `Layer::Ui` layer is drawn last, on the swapchain.
  - Things the player should only see when in view go on `Layer::Actors`.

## Gameplay systems (current state)
- **Player:**
  - WASD to move, mouse to aim, LMB to fire, R to reload, Shift to walk (quieter, slower, more accurate).
  - Esc pauses, Q quits from pause, R restarts after game over.
  - F2 toggles vsync, F3 shows the debug frame graph and enemy vision cones, F4 cycles the fog mode, F11 toggles fullscreen.
- **Enemy AI:**
  - Stealth-style. States are `Idle`, `Investigate`, `Search` and `Chase`.
  - Vision is a cone (`sightRange`, `fovHalf`) plus short peripheral vision. An awareness meter fills faster when the player is close or moving.
  - Enemies hear gunshots (`WeaponDef::noiseRadius`, muffled by walls) and running footsteps.
  - When they lose sight they go to the last seen position and search there.
  - Sight ranges are kept short because the view is only 270 px tall, so enemies must not see the player from off-screen.
  - Grunts shoot in bursts; rushers do melee.
  - Waves come from spawners, and enemies path along a flow field.
- **Fog of war (`client/src/visibility.cpp`):**
  - Rays are cast to wall corners (±ε) plus evenly spaced arc rays, then built into a triangle fan.
  - The default mode is a ~110° cone plus a 26 px all-round circle. Tunables: `kVisionFovHalf`, `kVisionRange` and `kVisionNearRadius` in `app.cpp`.
  - Seen wall tiles are lit as whole tiles: open faces are sampled, and inner corner pieces light up when the floor at the corner is visible. The user specifically wanted the corner pieces lit.
  - Fog tint: `kFogTint` in `gpu/renderer.cpp`.
  - Fog turns off when the player is dead.

## History and direction
- **Approved by the user:**
  - milestones 1–8 of the original plan (`~/.claude/plans/im-creating-a-top-down-immutable-lecun.md`);
  - the realistic-guns pass;
  - stealth AI;
  - fog of war with the vision cone.
- **Deferred or possible next steps:**
  - grittier world pass done (worn tiles, decor/shadow layers, persistent bullet holes and blood), awaiting the user's review. Possible follow-up: a vignette or film grain in `present.frag` (needs `spirv-cross` for the MSL, which this machine lacks);
  - more weapons;
  - real art to replace the placeholder atlas;
  - networking (client prediction and reconciliation; transport not chosen yet).
