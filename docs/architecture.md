# Code layout and rendering

## Layout
- **`core/` → `game_core`:** the simulation. No SDL, no I/O.
  - `world.hpp/.cpp`: World, entities, tuning structs (`PlayerTuning`, `EnemyTuning`) and `step()`.
  - `ai.cpp`: enemy perception and behaviour.
  - `weapons.hpp/.cpp`: the `WeaponDef` table (M4, Glock 17, Remington 870, Uzi), `World::fireShot` (one Shot event, N pellet projectiles) and damage (and mission bounties).
  - `enemy_types.hpp`: `EnemyType` (Grunt = M4, Rusher = melee, Heavy, Shotgunner, Gunman = Glock, Thug = Uzi) and the `kEnemyTuning` table (`key` for mission files, `label`, pellets, `weapon` for the client's shot sound, `bounty`).
  - `mission.hpp/.cpp`: `MissionDef`/`StageDef` (map + placed and random enemies), `missionHash`, and the shop (`ShopItem`, `kShopItems`, `shopPrice`/`shopCheck`/`applyPurchase`, `sellPrice`/`sellCheck`/`applySale`, `maxReserve`, MaxHp upgrades).
  - `collision`: tile AABB moves and `raycastTiles` (DDA).
  - `spatial_grid`: broad phase.
  - `rng`: PCG32.
  - `sim.hpp`: 60 Hz tick constants.
  - `input.hpp`: `PlayerInput`, the only thing a player feeds into the sim.
  - `events.hpp`: sim → client events.
  - `pickups.hpp/.cpp`: `PickupType` (m4, glock, m870, ammo_556, ammo_9mm, ammo_12ga, medkit, uzi, armor; appended so indices stay stable), the `kPickups` table (key, HUD label, world `tag`, kind, amount, `respawnTicks`), `applyPickup` (returns false when it would give nothing), and the Deathmatch start loadout.
  - `player.hpp`, `player_sim.hpp/.cpp`: `Player`, `PlayerTuning` and `simulatePlayer()`, the movement/weapon step shared by the World and client prediction.
- **`mapio/` → `td_mapio`:** Tiled `.tmj` loader. Fills a core `Tilemap` plus the visual layers, and `MapData::enemies` from point objects of type `enemy` (custom properties `enemy` = grunt|rusher|heavy|shotgunner|gunman|thug and `facing` in degrees), and `Tilemap::pickups()` from point objects of type `pickup` (string property `item` = pickup key; it rejects unknown items, pickups in walls and more than 64). `mission.hpp/.cpp`: `parseMissionList` (`assets/missions.json`) and `buildMission(info, mapLoader)`, which loads the stage maps and validates them (enemy in a wall, stage with no enemies, ...).
- **`net/` → `td_net`:** SDL-free.
  - `transport.hpp`: the `Transport` interface, the swap boundary. ENet appears only in `enet_transport.cpp`; `loopback_transport.cpp` is in-memory, with a `LinkSim` (latency/jitter/loss) for tests.
  - `serialize.hpp`: `ByteWriter`/`ByteReader` (bounds-checked) and quantization helpers.
  - `protocol.hpp/.cpp`: messages (Hello, Welcome, Reject, roster, Input, Snapshot, Request with a `kind` and a `uint8 arg`) with encode/decode.
- **`netclient/` → `td_netclient`:** SDL-free. `NetClient` (connection, clock sync, snapshot ring, interpolation, event release, stats), `Prediction` (input/state ring, reconcile and replay) and `view_state.hpp` (what the renderer reads). Used by the client, the bots and the tests.
- **`client/src/` → `td_client`:**
  - `main.cpp`: our own `main()` loop (not SDL's main callbacks, which pump events a second time and deliver them a frame late; see `docs/mac-frame-pacing.md`).
  - `app.cpp`: frame (`iterate()`: pace, acquire, one `pumpEvents()` that handles every event, update, submit), frame building, draw routing and tuning constants at the top.
  - `input_mapper`: SDL → `PlayerInput`.
  - `menu`: main menu (missions list, survival; multiplayer with address and name fields, async connect via `ConnectJob` in `app.hpp`) and the prefs file. `address.hpp`: `parseEndpoint` (host[:port]), unit-tested in `test_address`.
  - `shop`: the between-stages shop screen (items, loadout, the stage's hostiles with bounties, START STAGE, which is a READY toggle in co-op). It sends `Buy`/`Sell`/`Ready` requests and runs `shopCheck` locally only to grey items out.
  - `audio`: SFX voices and variants.
  - `vfx`: particles, decals, shake and recoil kick.
  - `hud`, `text`: bitmap font. `ui_style.hpp`: shared UI palette.
  - `visibility`: fog-of-war geometry.
  - `sprites.hpp`: atlas regions.
  - `gpu/`: device, renderer, sprite and triangle batches, camera, shaders and textures, RAII handles, `display_link` (macOS 14+ vblank times on its own thread, `display_link_mac.mm`, ARC, the only Objective-C++ file; inline stubs elsewhere) and `vblank_clock.hpp` (the PLL over those samples plus the frame scheduling, SDL-free, tested in `test_pacing`).
- **`server/`:** `td_server_lib` (`GameServer`: 60 Hz loop, sessions, input buffers, snapshots, event history), `td_server` (main.cpp) and `td_bots` (bot_main.cpp). `assets.hpp`: asset and mission loading shared by the two.
- **`tests/`:** doctest tests. `test_deathmatch` (DM rules, lag compensation), `test_net` (serialization and protocol, fuzzing) and `test_netloop` (server and NetClients over a lossy loopback, with a manual clock, including a mission run) and `test_mission` (mission JSON and maps, stage flow, shop, limited ammo, determinism; it also loads the shipped missions), `test_pickups` (pickup rules, respawn and priority, the mission one-time rule, the DM loadout, Tiled parsing) and `test_pacing` (the vblank clock and frame scheduling). They also compile `client/src/visibility.cpp`, since it only depends on core.
- **`tools/`:** generators for the arena map (`gen_arena_map.py`), the mission maps and `missions.json` (`gen_mission_maps.py`), the placeholder atlas and the SFX (layered synthesis). Shared map helpers (tile ids, rooms, decor/shadow passes, reachability) live in `mapgen_common.py`; `arena.tmj` must stay byte-identical when they change. `gen_arena_map.py` places the DM pickups (at least 5 tiles from any player spawn; two of each gun crate); `gen_mission_maps.py` has `level.pickup(item, tx, ty)` (fixed) and `level.random_pickup(item, count)` (placed at stage load).
  - The map has tile layers `ground`, `decor` (grime, cracks, rubble, trash), `shadows` (cast by walls, light from the top-left) and `walls`. The atlas ids are listed at the top of `gen_arena_map.py`. Solid walls are ids 2, 3, 46 and 47.
- **`assets/`:** maps, sprites, sfx, compiled shaders.
- **`docs/`:** these notes; `CLAUDE.md` has the index.

## Architecture and invariants
- **Determinism:**
  - The simulation advances only through `World::step(inputs)` at a fixed 60 Hz.
  - It never reads wall-clock time, and its only randomness is the World's seeded PCG32.
  - `stateHash()` (FNV-1a) covers the sim state; the determinism tests rely on it. Add new sim state to the hash.
- **Events:** cleared at the start of every step. The server records them each step and resends them in snapshots.
- **Client frame:** the renderer only reads `NetClient::view()` (a `ViewState`), never a World. The local player's aim uses the live cursor, so there is zero aim lag.
- **Entity IDs:** `EntityId` (index + generation) is stable, ready for replication.
- **Rendering:**
  1. The world is drawn at a virtual 480×270 (+1 px margin) into four low-res targets:
     - `Layer::World` → scene: tiles, ground decals, muzzle flashes (`Particle::lit`), debug lines.
     - `Layer::Actors` → actors target: players, enemies, shadows, bullets, air VFX, enemy "?"/"!" markers. Straight-alpha blending onto transparent gives premultiplied colour.
     - `Layer::Focus` → focus target: only the player on screen (us, or the co-op teammate we spectate) and its shadow, on its own pixel grid offset by the player's rounding error (`Renderer::setFocus`). Composited with its own sub-pixel shift, so the followed player glides with the camera instead of wobbling ±0.5 virtual px per frame. It draws under the other actors.
     - Visibility triangles → fog mask.
  2. `present.frag` composites them. Outside the mask the scene is darkened and desaturated and actors are hidden. The result is upscaled by an integer factor with a sub-pixel camera offset.
  3. The `Layer::Ui` layer is drawn last, on the swapchain.
  - Things the player should only see when in view go on `Layer::Actors`.
  - Frame order: `App::paceFrame()` (fps cap, or vblank pacing on macOS 14+ - one frame per refresh, started so the present lands just before the vblank, with an adaptive lead; counted as WAIT), then `Renderer::beginFrame()` (`SDL_WaitAndAcquireGPUSwapchainTexture`: the frame-in-flight fence and, on Metal, the wait for a drawable) runs *before* events and input are sampled, then `render()` submits. Swapchain parameters (vsync) only change between frames (`App::applyPendingVsync`). The title's `cpu` time excludes every GPU/vsync wait. On macOS the client is an app bundle (`MACOSX_BUNDLE`, `client/macos/Info.plist`) so it can get Game Mode. Frame pacing on macOS (SDL's Metal backend, the display link, the frame time step, measurements and open issues) is documented in `docs/mac-frame-pacing.md`; read it before touching `paceFrame`, `frameSeconds` or present modes. The client inits only `SDL_INIT_VIDEO | SDL_INIT_AUDIO`: nothing uses gamepads, and on macOS the gamepad subsystem polls and rescans controllers inside every `SDL_PumpEvents`.
