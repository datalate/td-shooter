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

**Release CI** (`.github/workflows/{linux,macos,windows}-release.yml`, on a published Release or manual dispatch; actions pinned to commit SHAs, keep them pinned when bumping; all configure with `-DFETCHCONTENT_TRY_FIND_PACKAGE_MODE=NEVER`):
- Linux: Ubuntu 24.04, GCC 14 (the minimum, for `<print>`/`std::expected`). Tarball with stripped binaries, `libSDL3.so.0` (client rpath `$ORIGIN`), `assets/`, README.txt.
- macOS: `macos-15` arm64 AppleClang, deployment target 13.3 (needed for float `std::format`). `TD Shooter.app` (`libSDL3.0.dylib` in `Contents/Frameworks`, rpath `@executable_path/../Frameworks`; `assets/` in `Contents/Resources`, where `SDL_GetBasePath()` points inside a bundle) plus `td_server`/`td_bots` with their own `assets/`. Re-signed ad hoc after `strip`, the bundle last. Not notarized (README.txt says `xattr -dr com.apple.quarantine`).
- Windows: MSYS2 UCRT64 GCC, not MSVC (never compiled this code; it would choke on `#pragma GCC` under `/WX`). Zip with `SDL3.dll` plus MinGW runtime DLLs found with `ldd`.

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
  - `shop`: the between-stages shop screen (items, loadout, the stage's hostiles with bounties, START STAGE). It sends `Buy`/`Ready` requests and runs `shopCheck` locally only to grey items out.
  - `audio`: SFX voices and variants.
  - `vfx`: particles, decals, shake and recoil kick.
  - `hud`, `text`: bitmap font. `ui_style.hpp`: shared UI palette.
  - `visibility`: fog-of-war geometry.
  - `sprites.hpp`: atlas regions.
  - `gpu/`: device, renderer, sprite and triangle batches, camera, shaders and textures, RAII handles, `display_link` (macOS 14+ vblank times on its own thread, `display_link_mac.mm`, ARC, the only Objective-C++ file; inline stubs elsewhere) and `vblank_clock.hpp` (the PLL over those samples plus the frame scheduling, SDL-free, tested in `test_pacing`).
- **`server/`:** `td_server_lib` (`GameServer`: 60 Hz loop, sessions, input buffers, snapshots, event history), `td_server` (main.cpp) and `td_bots` (bot_main.cpp). `assets.hpp`: asset and mission loading shared by the two.
- **`tests/`:** doctest tests. `test_deathmatch` (DM rules, lag compensation), `test_net` (serialization and protocol, fuzzing) and `test_netloop` (server and NetClients over a lossy loopback, with a manual clock, including a mission run) and `test_mission` (mission JSON and maps, stage flow, shop, limited ammo, determinism; it also loads the shipped missions), , `test_pickups` (pickup rules, respawn and priority, the mission one-time rule, the DM loadout, Tiled parsing) and `test_pacing` (the vblank clock and frame scheduling). They also compile `client/src/visibility.cpp`, since it only depends on core.
- **`tools/`:** generators for the arena map (`gen_arena_map.py`), the mission maps and `missions.json` (`gen_mission_maps.py`), the placeholder atlas and the SFX (layered synthesis). Shared map helpers (tile ids, rooms, decor/shadow passes, reachability) live in `mapgen_common.py`; `arena.tmj` must stay byte-identical when they change. `gen_arena_map.py` places the DM pickups (at least 5 tiles from any player spawn; two of each gun crate); `gen_mission_maps.py` has `level.pickup(item, tx, ty)` (fixed) and `level.random_pickup(item, count)` (placed at stage load).
  - The map has tile layers `ground`, `decor` (grime, cracks, rubble, trash), `shadows` (cast by walls, light from the top-left) and `walls`. The atlas ids are listed at the top of `gen_arena_map.py`. Solid walls are ids 2, 3, 46 and 47.
- **`assets/`:** maps, sprites, sfx, compiled shaders.
- **`docs/`:** longer investigation notes kept out of this file (`mac-frame-pacing.md`).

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
     - `Layer::Focus` → focus target: only the local player and its shadow, on its own pixel grid offset by the player's rounding error (`Renderer::setFocus`). Composited with its own sub-pixel shift, so the followed player glides with the camera instead of wobbling ±0.5 virtual px per frame. It draws under the other actors.
     - Visibility triangles → fog mask.
  2. `present.frag` composites them. Outside the mask the scene is darkened and desaturated and actors are hidden. The result is upscaled by an integer factor with a sub-pixel camera offset.
  3. The `Layer::Ui` layer is drawn last, on the swapchain.
  - Things the player should only see when in view go on `Layer::Actors`.
  - Frame order: `App::paceFrame()` (fps cap, or vblank pacing on macOS 14+ - one frame per refresh, started so the present lands just before the vblank, with an adaptive lead; counted as WAIT), then `Renderer::beginFrame()` (`SDL_WaitAndAcquireGPUSwapchainTexture`: the frame-in-flight fence and, on Metal, the wait for a drawable) runs *before* events and input are sampled, then `render()` submits. Swapchain parameters (vsync) only change between frames (`App::applyPendingVsync`). The title's `cpu` time excludes every GPU/vsync wait. On macOS the client is an app bundle (`MACOSX_BUNDLE`, `client/macos/Info.plist`) so it can get Game Mode. Frame pacing on macOS (SDL's Metal backend, the display link, the frame time step, measurements and open issues) is documented in `docs/mac-frame-pacing.md`; read it before touching `paceFrame`, `frameSeconds` or present modes. The client inits only `SDL_INIT_VIDEO | SDL_INIT_AUDIO`: nothing uses gamepads, and on macOS the gamepad subsystem polls and rescans controllers inside every `SDL_PumpEvents`.

## Networking
- **Model:** the server is authoritative. Clients send inputs (the last ≤8 ticks per packet, unsequenced) and receive snapshots (30 Hz online, 60 Hz in single player).
- **Prediction:** the client predicts its own player with `simulatePlayer()`. On each snapshot it compares the server's state at `ackInputTick` with its history and, on mismatch, resets and replays. Visual error is smoothed over ~0.1 s. Remote players, enemies and projectiles are interpolated at `renderTime = latest snapshot − interpDelay`, with no extrapolation.
- **Clock sync:** the client runs ahead so its input for tick T arrives before the server steps T. The server reports `inputSlack`; the client nudges its rate by up to ±3% to hold ~2 ticks plus jitter, and hard-resyncs when off by more than 8. Stall recovery: the server counts late inputs for slack/ack; a snapshot newer than the client's clock jumps the clock forward immediately (ignoring the resync guard), and prediction skips the gap and fills it with the last input, as the server does. Covered by the "recovers from a long hitch" netloop test.
- **Invariants (break these and prediction diverges):**
  - Inputs are quantized (`quantizeInput`) *before* prediction, so client and server consume identical values.
  - Shot spread comes from `shotRandom(matchSeed, slot, tick)` and pellet offsets from `pelletRandom(..., i)`, never from the World's RNG.
  - The input carries the absolute selected weapon (`PlayerInput::weapon`), not a "next weapon" press, so lost or repeated inputs can't desync the selection.
  - Missing inputs are filled by `fillMissingInput` on both sides (last input, Fire/Reload cleared, `PlayerInput::filled` set). A filled input never counts as releasing the trigger, or a held semi-auto would fire again after packet loss. `filled` isn't on the wire, so the client never sends filled inputs.
  - `game_core` is built with `-ffp-contract=off`.
  - Snapshot tick S = `world.tick()` after the step; the local player state in it is the result of input tick S−1.
  - While the server is paused (single player), snapshots repeat the same tick; the client replaces its newest ring entry.
- **Events:** stamped with their snapshot tick and resent until acked; the client dedupes by tick. The client skips the server copies of events it already predicted (own Shot, ProjectileHitWall, Reload*, DryFire, WeaponSwitched, ShellLoaded, ActionCycled, Melee). Events about the local player are released immediately, the rest when `renderTime` reaches their tick.
- **Own projectiles:** predicted locally (they stop at walls and at other players' boxes). The server's copies owned by the local slot are hidden.
- **Lag compensation:** the World keeps a 33-state ring of alive player positions (`history_`, hashed). The server fills `PlayerInput::viewTick` from the client's render tick (sent as a lag behind its newest input). At fire time `Projectile::rewind = clamp(stateTick − viewTick, 0, 32)`, and PvP hits test players where they were `rewind` ticks ago. Walls and enemies stay current. A respawn clears that player's history.
- **Modes:** `GameMode::Waves` (single player, AI) and `GameMode::Deathmatch` (players only; join anytime; 3 s respawn; spawn protection until the player fires; rounds end at the frag or time limit, followed by an intermission scoreboard). Pause/Restart requests are honoured only in Waves with one client.
- **Mission mode (`GameMode::Mission`, single player and co-op):**
  - The server gets `ServerConfig::mission`; Welcome carries `mapName` = mission id and `mapHash` = `missionHash` (the client passes it as the NetClient's expected hash).
  - Phases: `Shop` (players not spawned; the stage map is loaded) → `startStage()` once every player is ready (`Ready` request, arg 1/0 → `World::setReady`) → `Playing` → every enemy dead → `StageCleared` (150 ticks) → the next stage's `Shop`, or `MissionComplete`. `gameOver()` = nobody alive while Playing (no respawns within a stage); a `Restart` request then calls `restartMission()`. `Buy` and `Sell` requests (arg = `ShopItem`) work only in the Shop. Selling (`sellCheck`/`applySale`, `World::sell`, `Sold` event) refunds `kSellPercent` (50%) of an owned shop gun's price, however it was obtained; the magazine is unloaded into the reserve (clamped), and the last owned gun can't be sold. Client: right click or Delete/Backspace on an owned gun row; the highlighted row shows `SELL $n`.
  - Random spawns use the World RNG, on floor at least 12 flow-field tiles from the player spawn (fallback 5), 16 px apart.
  - Economy on `Player` (hashed, in the full-player snapshot): `money`, `maxHp`, `hpUpgrades`, `armor`, `ownedMask`, `reserve[AmmoType]` (spare rounds per cartridge, shared by every gun that fires it; −1 = infinite, used in Waves/DM). Shop ammo items and mission `reserve` keys (`556`, `9mm`, `12ga`) are per ammo type too (`kAmmo` in `weapons.hpp`: name, key, pack size, max reserve). Reloads draw from the reserve, an empty gun with no reserve dry-fires, unowned guns can't be selected (all in `simulatePlayer`, so prediction agrees). Full heal at every stage start, and every owned gun is reloaded from its reserve (`spawnPlayer`). Kills pay `bounty`, and clearing a stage pays every player `kStageClearBonus` ($200); both emit `MoneyEarned`. Armor carries over between stages (not refilled) and is lost on a restart (`giveMissionLoadout`).
  - The client copy-assigns the stage's `MapData` into `App::map_` when `view.stage` changes (the NetClient keeps a reference to that Tilemap).
  - Content comes from `tools/gen_mission_maps.py`: `assets/maps/m<mission>_s<stage>.tmj` (named by position in the mission's level list, so reordering renumbers files) and `assets/missions.json` (DOCKLANDS 6 stages, THE COMPOUND 7, BLACKSITE 8; the user aims for 6–8 stages per mission; start 100 HP and a Glock). BLACKSITE (2026-12-28) is linear close quarters by request, so the player can't miss enemies: each map is carved out of solid rock (`Level.fill/carve/hall`) as one snake of 3-wide corridors and rooms, and `Level.exit` turns on `validate_linear`, which requires every floor tile to be in line of sight of some shortest spawn→exit route within 10 tiles and at most 12 tiles of walking off it (keep obstacles against walls, rooms shallow, and side rooms open-fronted). Its enemy counts are 10→24 (2 more per stage), with an M870 crate in LOADING BAY. The Uzi costs $700 in the shop (below the M870's $1200) and there is one Uzi crate per mission (FISH MARKET, CHECKPOINT, each guarded by a grunt). The M4 is priced high in the shop ($1800, mags $40) because it otherwise makes missions too easy; the gun itself is unchanged so DM feels the same. Difficulty ramp agreed with the user: early stages use gunmen (pistol) and rushers, then thugs (Uzi bursts, 90 hp, a step between gunman and grunt; sprite (6,6)) from DOCKLANDS stage 2 and THE COMPOUND stage 1; M4 grunts arrive mid-mission, shotgunners and heavies only late. Enemy shots sound like their `weapon` (the M4 has its own enemy variant), so new guns can get new enemy types by adding a `kEnemyTuning` row plus a sprite in `kEnemyByType`.
- **Co-op missions (2027-01-01; `td_server --mission <id>`, up to 16 players, dedicated server only; hosting from the menu maybe later):**
  - Agreed with the user: dead players spectate until the next stage; bounty to the killer only, the stage-clear bonus to everyone; no difficulty scaling. My defaults: buying and selling still work after readying up; anyone can restart after a failure or `MissionComplete`; no friendly fire; pause and god mode stay single player only; teammates are hidden by the fog (the HUD list shows their HP); no timeout for someone who never readies up.
  - `Player::ready` (hashed, not predicted, `kPlayerReady` on the wire) is cleared by `enterShop`. `removePlayer` re-checks readiness, and an empty mission restarts. `addPlayer` never spawns in a mission: a mid-stage joiner waits for the next stage with the start loadout plus $200 per cleared stage.
  - Spawns: slot 0 gets the exact `spawnPoint()`, slot n the nth floor tile of a small BFS around it (`World::missionSpawn`, no RNG). `test_mission` checks all 16 on every shipped stage.
  - Joining: the client can't know the content beforehand, so `NetClient::setContentResolver` is called with the Welcome and returns the expected hash (or an error that becomes the disconnect reason). `App::loadServerContent` matches `mapName` against its own mission list, never as a path. It may replace the Tilemap the NetClient refers to, in place.
  - Client: `App::viewSlot_` is whose eyes we see through (camera, fog, listener, `Layer::Focus`): our own, or after death (1.5 s on the body first) a living teammate's. `App::inCoop()` = online and in a mission. Slot tints (`ui::kSlotTints`) and name tags show in every online game.
  - Bots join missions (`Bot::stepMission`): ready at once, no shopping, head for the nearest enemy, restart 10 s after the end.
- **Item pickups:**
  - Pickup spawns are part of the map (`Tilemap::pickups()`, covered by `contentHash`), so only availability is replicated: `Snapshot::pickupMask` (u64, bit i = pickup i is there). The World holds `pickupTimer_[i]` (0 = available, >0 = respawn countdown, `0xffff` = gone for good), and it is hashed.
  - `World::stepPickups()` runs after the player loop, only in Playing/StageCleared. The first alive player in slot order who overlaps the pickup's 4 px half box and for whom `applyPickup` succeeds takes it. That emits `PickedUp` (entity = player, pos = pickup, value = `PickupType`, source = slot).
  - Rules: an unowned gun gives that gun, loaded, plus a spare magazine (if the reserve has room); an owned one gives a magazine of spare rounds. Ammo is clamped to `maxReserve`. A medkit heals 50 and overheals up to `medkitHpCap(maxHp)` (200, or maxHp if higher; the HUD shows the overheal as a blue bar over the full one). Nothing is taken with an infinite or full reserve or at the HP cap. There is no auto-switch, because the input carries the absolute weapon.
  - **Armor vest** (`armor` pickup, `ShopItem::Armor` at $1000 in the mission shop): `Player::armor` 0..`kMaxArmor` (100). `World::damagePlayer` takes `absorbedByArmor(armor, dmg)` = min(armor, round(3/5 × dmg)) off the vest and the rest off HP, for every damage source. The pickup refuses at 100 and tops up otherwise; buying sets 100 (a repair costs full price). Lost on death (`Player{}` on respawn). DM: one vest on the arena (31.5, 37.5), 40 s respawn; missions support it but have none. Client: vest sprite (1,7), `VEST` world label, `pickup_armor` sound, a thin steel-grey bar under the HP bar with `AR n`, an ARMOR line in the shop loadout. Bots go for it below `armorWant` (20% → 100% of the max by skill).
  - Modes: off in Waves (the mask is 0). In DM they respawn on their timers. A DM map *with* pickups spawns players with only a loaded Glock and 34 spare 9 mm (`kDeathmatchStartOwned`/`Reserve`); a map without pickups keeps every gun with infinite ammo. In missions pickups are one-time and reset when a stage map loads (shop, restart); content is a medkit per stage from stage 4 on (two in THE COMPOUND's last stage), used sparingly by agreement with the user.
  - **Random mission pickups:** a stage can also list `random_pickups` in `missions.json` (`[{"item": "medkit", "count": 1}]`, `StageDef::randomPickups`, in `missionHash`). `placeRandomPickups(map, stage, matchSeed, stageIndex)` (`mission.hpp`) appends them after the fixed ones: reachable floor ≥ 8 path tiles from the player spawn (fallback 3), ≥ 4 tiles from other pickups, from its own PCG stream seeded by (match seed, stage), independent of the World RNG. It is a pure function, so `World::enterShop` and the client (`App::syncMissionState`, on a stage swap once welcomed, with `welcome().matchSeed`) produce identical lists and positions never go over the wire. The same match gives the same spots on every attempt; a new match rerolls them. The user wanted only some random: DRY DOCK and MOTOR POOL have a random medkit, COMMAND BUNKER one fixed + one random, the rest fixed.
  - Pickups are not predicted. The server's change to hp/owned/reserve shows up as one reconcile with replay, and since the position is unchanged it can't be seen. `ViewState::pickupMask` follows the snapshot at `renderTime`, except that the local player's own pickups (whose events are released immediately) are cleared at once.
  - Client: sprites on `Layer::Actors` (atlas row 7, `sprites::kPickupByType`; every gun is the same generic wooden weapon crate) with a shadow, a glint and a small world label (`PickupDef::tag`: M4, GLOCK, M870, 5.56, 9MM, 12GA; none on the medkit), so labels hide in the fog like the pickups; sounds `pickup_gun`/`pickup_ammo`/`pickup_med`; a HUD toast above the weapon list.
  - Bots switch to their best gun with ammo and head for useful pickups. `--skill` scales how often they look (every 240 → 8 ticks), how far (64 → 900 px), and how early they top up (ammo under 10% → 90% of the carry limit, HP under 30% → 180% of maxHp, so good bots stack medkits). Measured over 60 s with 4 bots: about 2.5 pickups per bot at skill 0, 9.5 at 0.5 and 10 at 1.
- **Protocol version:** `kProtocolVersion` is 12 (v3: missions, i.e. Request arg, Snapshot stage, economy fields in the full player; v4: the God request; v5: `Event::source`, the player slot behind EnemyHurt/EnemyDied/PlayerHurt; v6: pickups, i.e. `Snapshot::pickupMask` and the PickedUp event; v7: the Uzi, a fourth `Player::ammo` entry, plus the Thug and uzi pickup; v8: melee, i.e. the Melee input bit, `meleeCooldown`/`meleeReleased` in the full player, Melee/MeleeHit events; v9: `armor` in the full player; v10: the Sell request and Sold event; v11: `stowedCooldown`/`unpumpedMask` in the full player; v12: the ready flag, and Ready's arg). Bump it whenever the wire format changes.
- **Map identity:** Welcome carries `Tilemap::contentHash()`. The client loads the map (or mission) locally and refuses on mismatch.

## Gameplay systems (current state)
- **Player:**
  - Controls, menu screens, CLI flags and debug keys are listed in `README.md`. Implementation notes:
  - Weapon slots Glock 1, Uzi 2, M870 3, M4 4 (`kWeaponSlots` in `weapons.hpp`; the `WeaponType` enum order is separate and indexes tables/sprites/wire). The wheel steps once per wheel event using SDL's whole-notch `integer_y`, so macOS scroll acceleration can't skip guns (`client/src/weapon_wheel.hpp`; trackpads aren't a target). The HUD's weapon list after a switch shows only owned guns.
  - Esc also pauses in missions, including the shop. Tab's scoreboard is also shown during the DM intermission.
  - Main menu (`App::Mode::Menu`, over a slow pan of the map). Prefs in `menu.txt` (`SDL_GetPrefPath("td-shooter", "td-shooter")`): `completed=` mission ids, last address and name, `volume=` (default 80, saved when leaving OPTIONS, `Audio::setMasterGain`), `vsync=` (default on; `Menu::Action::VsyncChanged` → `GpuDevice::setVsync`: on = FIFO, off = IMMEDIATE, else MAILBOX, else FIFO; no hotkey), `fps_cap=` (`Menu::kFpsCaps` 60/120/unlimited, 0 = unlimited, default), `fullscreen=` (`Menu::Action::FullscreenChanged` → `App::setFullscreen`; F11 and `--fullscreen` use the same helper so the toggle shows the window's state). Multiplayer DNS lookup runs on a worker thread, Esc cancels. Leaving an online game lands on the multiplayer screen with the disconnect reason.
  - `--debug` → `App::debugLog_` (lines prefixed `debug:`); put any new verbose/diagnostic output behind it. It logs the pacing mode, a per-second pacing summary, slow frames (see `docs/mac-frame-pacing.md`) and weapon selection changes with their source. `--fullscreen` is what Game Mode needs (measured as no help for frame pacing). Title stats are off on macOS because `SDL_SetWindowTitle` caused hitches (`App::titleStats_`). `--name` isn't saved unless edited in the menu.
  - F3 graph, stacked per frame bottom up: WORK = update/build/submit (orange), EVENTS = `pumpEvents()` (magenta), OUTSIDE = between `iterate()` calls (blue, ~0 with the own loop), WAIT = `beginFrame` GPU/vsync wait (green); lines at 60 Hz and the display's refresh. Plus a PACE line under vblank pacing (lead, present slack to its vblank, missed-vblank share), frame stats, net stats (RTT, slack, corrections/s, largest correction px) and enemy vision cones. F9 god mode: `RequestKind::God` → `World::setGodMode`, `Player::god` skips all damage, single player only, GOD MODE on the HUD.
- **Weapons (`core/weapons.hpp`):**
  - M4 (auto, 30-round mag), Glock 17 (semi-auto, 17), Remington M870 (semi, pump, 7-shell tube, 8 pellets) and Uzi (`WeaponType::Smg`: auto at 600 RPM, 32-round mag, 9 mm like the Glock, about half the M4's DPS with more spray; steep bloom on sustained fire; pistol brass, its own `smg_shoot` sound and player sprite (5,6)). Everyone carries all four outside missions, each with its own magazine (`Player::ammo[weapon]`, `mag()`). `WeaponDef::ammo` names the cartridge (5.56, 9 mm, 12 ga); spare rounds are per `AmmoType` so a new gun on an existing cartridge (an Uzi on 9 mm) shares them. Reserve ammo is infinite outside missions.
  - Damage falloff (`WeaponDef::falloffStart/End/Min`, `falloffAt`, `falloffDamage`): full damage up to the start distance, linear down to `damage × falloffMin` at the end, measured muzzle (`Projectile::origin`) to hit point at impact. `Projectile::weapon` (hashed) picks the curve, so enemy shots use their gun's falloff with their own damage. Uzi 100→220 px down to 0.4 (22 → 9), M870 pellets 80→200 px down to 0.5, Glock 140→260 px down to 0.7, M4 none. It keeps the Uzi a close-range gun (agreed with the user).
  - Switching takes `drawTicks` and cancels a reload. Guns put away keep their own fire cooldown (`Player::stowedCooldown`), so swapping away and back can't shorten the M870's cycle, and the other gun only waits for its draw. A pump cut off by the switch (`unpumpedMask`) is worked during the next draw of that gun, so `pumpTicks` must fit in `drawTicks` (static_assert). Semi-auto needs the trigger released between shots (`Player::triggerReleased`).
  - Magazine guns: a tactical reload keeps the chambered round (mag + 1); an empty reload is slower.
  - Shell-fed (`shellTicks > 0`): every reload step adds exactly one shell, so the HUD bar fills once per shell. The first step takes `reloadTicks` (getting ready is folded in), later ones `shellTicks` (ShellLoaded). From empty, the first step is a port load instead (`emptyReloadTicks`: a shell straight into the chamber, action closed, ReloadFinished value 1), then the tube is filled shell by shell. Firing interrupts the reload once a round is chambered and the fire cooldown is over.
  - The pump emits `ActionCycled` `pumpTicks` after a shot; the client ejects the hull and plays the rack then. Guns with `pumpTicks == 0` eject on the Shot.
  - Bullets and pellets ignore `invulnTicks` (it only spaces out melee); otherwise it swallowed every other M4 round and all but one pellet.
  - Client side: per-weapon player sprite (`sprites::kPlayerByWeapon`, atlas row 6), shot sound, casing type (rifle/pistol brass, red shotgun hull) and HUD (weapon name, slot list on switch, shell bars for the shotgun). The crosshair adds `pelletSpread` for shotguns.
- **Melee (`kMelee` in `weapons.hpp`):** always available, whatever gun is in hand, so a player who is out of ammo can still fight. `InputButton::Melee` is edge-triggered (`Player::meleeReleased`, `meleeCooldown` 30 ticks). In `simulatePlayer` it cancels a reload, takes priority over firing that tick and sets `fireCooldown` to at least `recovery` (14). `World::resolveMelee` casts 3 segments (aim and ±0.6 rad, 15 px from the centre, clipped by walls) and hits the nearest enemy (a linear scan, because players step before the enemy grid is rebuilt) or, in DM, a player at the rewound position. It does 35 damage with 140 px/s knockback and the same noise as running footsteps (70 px). Events: `Melee` (the swing, predicted) and `MeleeHit` (server only, source = striker). Client: `melee_swing`/`melee_hit` sounds, a 3 px sprite shove (`meleeAnim_`), and an `RMB/V MELEE` hint on the HUD when the gun is dry with no spare. Bots strike in reach and walk straight at the target when they have no ammo. Plain melee by agreement with the user (no stealth-takedown bonus).
- **Enemy AI:**
  - Stealth-style. States are `Idle`, `Investigate`, `Search` and `Chase`.
  - Vision is a cone (`sightRange`, `fovHalf`) plus short peripheral vision. An awareness meter fills faster when the player is close or moving.
  - With several players an enemy looks at all of them, not just the nearest: it takes the nearest *visible* one (`Enemy::target`, a slot, set only while `seesTarget`/`noticing`) and switches to another visible player only when that one is clearly closer (`kTargetStickiness`). `World::enemyTarget` is what the behaviour code acts on.
  - Enemies hear gunshots (`WeaponDef::noiseRadius`, muffled by walls) and running footsteps.
  - When they lose sight they go to the last seen position and search there.
  - Walking to a goal (last seen position, noise, post, visible target) goes through `World::steerToward`: straight if the body fits (`walkClear`), otherwise a BFS to that goal (`findWaypoint`, rechecked every 6 ticks per enemy, no allocations) and the furthest tile on the route it can walk straight to. It only uses what the enemy knows; the player flow field is just for the idle drift in Waves.
  - Sight ranges are kept short because the view is only 270 px tall, so enemies must not see the player from off-screen.
  - Grunts shoot in bursts; rushers do melee.
  - Waves come from spawners, and enemies path along a flow field.
- **Fog of war (`client/src/visibility.cpp`):**
  - Rays are cast to wall corners (±ε) plus evenly spaced arc rays, then built into a triangle fan.
  - The default mode is a ~110° cone plus a 26 px all-round circle. Tunables: `kVisionFovHalf`, `kVisionRange` and `kVisionNearRadius` in `app.cpp`.
  - Seen wall tiles are lit as whole tiles: open faces are sampled, and inner corner pieces light up when the floor at the corner is visible. The user specifically wanted the corner pieces lit.
  - Fog tint: `kFogTint` in `gpu/renderer.cpp`.
  - Fog turns off when the player is dead.
- **Combat feedback (HUD):** red arcs around the local player point toward where each hit came from (`PlayerHurt.dir` is the hit's travel direction; `Hud::drawDamageDirections`). Hits by the local player (`Event::source`) flash white diagonal ticks on the crosshair; kills flash the same ticks in red and play `kill_confirm` (`Hud::drawHitMarker`). After any menu/shop/pause click, the trigger stays blocked until LMB is released (`App::fireBlocked_`), so START STAGE doesn't fire a shot.

## History and direction
- **Approved by the user:**
  - milestones 1–8 of the original plan (`~/.claude/plans/im-creating-a-top-down-immutable-lecun.md`);
  - the realistic-guns pass;
  - stealth AI;
  - fog of war with the vision cone.
  - networked Deathmatch with a dedicated server (ENet), tested by the user on the Mac (netcode and bots work; bots were too hard, so `--skill` was added).
  - the main menu (single player / multiplayer with an address field).
  - mission mode (2026-12-27): "good for now", and the user will tweak it later.
  - item pickups (2026-12-27): approved by the user, including the crate sprite, the world labels, medkit overheal to 200 and the bot `--skill` scaling (0.1 easy, 0.5 in between, 0.9 hard).
  - the Uzi (2026-12-28): slot 2 (M4 moved to 4), $600 in the shop, `uzi` pickup, the Thug enemy, plus damage falloff (all guns but the M4) and steeper Uzi bloom so it isn't viable at long range. "Weapons seem pretty good now."
  - melee (2026-12-28): RMB/V strike with whatever is in hand, plain melee (no stealth bonus); "feels good".
  - the armor vest (2026-12-28): 60% absorb, $1000 in the mission shop, carries over between stages, one vest on the DM arena; "armor feels great".
  - selling guns in the mission shop (2026-12-28): 50% of the shop price, right click or Delete/Backspace; tested and working.
  - the BLACKSITE mission (2026-12-28): 8 linear close-quarters stages, 10→24 enemies; "spot on", no tweaks for now. Use the same linear style (`Level.exit` + `validate_linear`) for future missions in that vein.
- **Known small bugs (from the review of 2027-01-01, not fixed yet):**
  - IPv6: `parseEndpoint` (`client/src/address.hpp`) and `td_bots --connect` split at the last `:`, so a bare IPv6 address is cut up. Accept `[addr]:port` and treat an address with several colons as host only; also check that ENet as we use it can connect over IPv6 at all.
  - Quitting during a server lookup waits for it: `~ConnectJob` (`client/src/app.hpp`) joins the DNS thread, also for `abandonedJobs_`. The job's state would have to outlive the App (shared with a detached thread) or the lookup be cancellable.
  - Kill credit after a player leaves: projectiles keep only `ownerSlot`, so if the slot is reused while a bullet is in the air, the newcomer gets the kill. Compare the player's `EntityId` generation too, or drop the credit in `removePlayer`.
- **Deferred or possible next steps:**
  - co-op follow-ups: hosting from the menu, difficulty scaling with the player count, reviving, a timeout for idle players in the shop;
  - grittier world pass (worn tiles, decor/shadow layers, persistent bullet holes and blood) approved by the user ("spot on"). Possible follow-up: a vignette or film grain in `present.frag` (`spirv-cross` is now installed here, so shader edits can regenerate both SPIR-V and MSL);
  - pickup follow-ups: maybe weapon drops on death (declined for now);
  - more weapons (the `WeaponDef` table, `kPlayerByWeapon`, the sounds and casings are all indexed by `WeaponType`);
  - real art to replace the placeholder atlas;
  - networking follow-ups: a server browser, `--host` listen server, delta-compressed snapshots, server-side fog culling (anti-wallhack), chat.
- **Fun ideas (brainstorm 2026-12-28, the user may pick some; none agreed yet):**
  - Quick wins: a shop suppressor (lower `noiseRadius`, a little less damage) plus an undetected-stage bonus or "ghost" rating and enemies finding bodies, i.e. a stealth reward on the gun rather than on melee (recommended first); suppression (near misses make enemies flinch, aim worse and take cover) and low cover that blocks movement but not shots; a stage report (time, accuracy, damage taken, detected, money) with a star rating or best time per mission saved in `menu.txt`; grenades and flashbangs (G to throw, bouncing off tiles; flashbangs blind vision cones; also recommended first).
  - Bigger: stage objectives beyond kill-all (hostage rescue/escort, intel grab and extract, hold a point, an assassination target that escapes); enemies that need new tactics (a shield you must flank, a sniper with a visible laser line, a dog that smells you through walls).
  - Polish: doors that block sight and sound (peek or kick open); wounded enemies that limp, call for help or retreat; dark areas that shorten enemy vision, plus a flashlight that gives the player away.
