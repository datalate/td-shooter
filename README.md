# TD Shooter

A top-down pixel-art shooter in C++23 for Windows, macOS and Linux, built on SDL3 and SDL_GPU.

The shooting is meant to feel grounded rather than arcade: bullets are thin and fast, guns have recoil, spread bloom, damage falloff and ejected casings, and the sound effects are synthesized to sound like real guns. Enemies are stealth-style. They see in a cone, hear gunshots and footsteps, and investigate what they notice. Your own view is limited the same way, through a vision cone with fog of war.

## Features

- **Missions:** campaigns made of 6–8 stages each (DOCKLANDS, THE COMPOUND, BLACKSITE, STEELWORKS). Between stages there is a shop where you buy and sell guns, ammo, armor and max-HP upgrades with the money you earn from kills and cleared stages. Ammo is limited, and dying ends the run.
- **Co-op missions:** the same missions with friends, on a dedicated server (`td_server --mission steelworks`). STEELWORKS is made for it: bigger maps and about twice the enemies. The stage starts when everyone is ready. If you die you watch a teammate and come back at the next stage; the mission fails when everyone is down. Kills pay the player who made them, and clearing a stage pays everyone.
- **Survival:** endless waves of AI enemies.
- **Deathmatch:** online multiplayer against a dedicated server, with client-side prediction, interpolation and lag compensation. Headless bots can fill the server.
- **Weapons:** Glock 17, Uzi, Remington 870 (pump, shell-by-shell reloads, 8 pellets) and M4, plus melee. Magazines and spare rounds are tracked per gun and per cartridge.
- **Pickups:** gun crates, ammo, medkits (which overheal up to 200) and an armor vest.

## Playing

Prebuilt binaries for Linux x86_64, macOS (Apple Silicon, 13.3 or newer) and Windows x86_64 are attached to each GitHub Release. Each archive has a `README.txt` that covers its platform. The macOS build is not notarized, so after unpacking, run `xattr -dr com.apple.quarantine .` in the folder once.

Running the client with no arguments opens the main menu (Missions, Survival, Multiplayer, Options). Its preferences (volume, vsync, FPS cap, fullscreen, last address and name, completed missions) are saved to `menu.txt` in the SDL pref path for `td-shooter`.

### Controls

| Input | Action |
|---|---|
| WASD | Move |
| Mouse | Aim |
| LMB | Fire (while spectating in co-op: next teammate) |
| RMB / V | Melee (while spectating, RMB: previous teammate) |
| R | Reload (or restart after a single-player game over; in co-op, any player can restart a failed or completed mission) |
| Shift | Walk: slower and quieter, with tighter spread |
| 1–4 | Glock, Uzi, M870, M4 (only the guns you own) |
| Mouse wheel | Cycle through owned guns |
| Tab | Scoreboard (online) |
| Esc | Pause in single player; menu online (the game keeps running) |
| Q | Back to the main menu (from the pause menu, game over or disconnect screens) |
| F11 | Toggle fullscreen |

In the mission shop, right click or Delete/Backspace sells the highlighted gun. In co-op the start button is a ready toggle, and you can keep shopping after readying up.

Debug keys:

| Key | Action |
|---|---|
| F3 | Frame-time graph, pacing and net stats, enemy vision cones |
| F4 | Cycle the fog-of-war mode |
| F9 | God mode (single player only) |

## Building

You need CMake 3.25+, Ninja, and a C++23 compiler: GCC 14 or newer, or AppleClang on macOS. The release builds use GCC 14 on Linux, MSYS2 UCRT64 GCC on Windows, and AppleClang on macOS. MSVC is not supported. CMake FetchContent pulls in every dependency (SDL3, stb_image, nlohmann/json, doctest, ENet), so nothing has to be installed separately.

```sh
cmake --preset debug && cmake --build --preset debug
ctest --preset debug                                  # or ./build/debug/tests/td_tests
```

| Preset | Description |
|---|---|
| `debug` | Debug build |
| `asan` | Debug build with ASan + UBSan (`cmake --build --preset asan && ctest --preset asan`) |
| `release` | RelWithDebInfo |
| `server-only` | Headless server, bots and tests, with no SDL (`TD_BUILD_CLIENT=OFF`) |

The build treats warnings as errors (`TD_WARNINGS_AS_ERRORS`, on by default).

On macOS the client is an app bundle: run `build/debug/client/td_client.app/Contents/MacOS/td_client`.

## Running

```sh
./build/debug/server/td_server                                  # dedicated Deathmatch server on port 25015
./build/debug/client/td_client --connect 127.0.0.1 --name A     # join it (no arguments = main menu)
./build/debug/server/td_bots --connect 127.0.0.1 --count 3      # add 3 bots
./build/debug/server/td_server --mission docklands              # co-op mission server; join and add bots the same way
```

### `td_client`

| Option | Description |
|---|---|
| `--connect host[:port]` | Skip the menu and connect to a server (the default port is 25015) |
| `--name NAME` | Player name for this run (it is not saved; it defaults to the saved name or `$USER`) |
| `--fullscreen` | Start fullscreen |
| `--debug` | Diagnostic logging (frame pacing, slow frames, weapon selection) |
| `--title-stats` | Show fps stats in the window title (on by default everywhere except macOS) |
| `--no-vblank-pace` | Use plain timer pacing instead of vblank pacing (macOS 14+) |

### `td_server`

| Option | Default | Description |
|---|---|---|
| `--port N` | 25015 | UDP port, 1–65535 |
| `--map path` | `assets/maps/arena.tmj` | Tiled map |
| `--mode dm\|waves` | `dm` | Deathmatch or wave survival |
| `--mission ID` | | Host a co-op mission from `assets/missions.json` (`docklands`, `compound`, `blacksite`, `steelworks`). Can't be combined with `--map`, `--mode`, `--frags` or `--time`. Starts over when the last player leaves. |
| `--frags N` | 25 | Frag limit, 0 for none |
| `--time N` | 10 | Time limit in minutes, 0 for none |
| `--max-players N` | 16 | 1–16 |
| `--snapshot-hz N` | 30 | Snapshots per second; must divide 60 evenly |
| `--seed N` | time-based | Match seed |
| `--ticks N` | | Stop after N ticks (handy for soak tests) |

### `td_bots`

| Option | Description |
|---|---|
| `--connect host[:port]` | The server to join |
| `--count N` | Number of bots, 1–16 |
| `--skill 0..1` | 0.1 is easy, 0.5 (the default) in between, 0.9 hard. It scales reaction time, turn rate, aim error and how eagerly the bots go for pickups. |
| `--seconds N` | Quit after N seconds |
| `--map path` | The map the server runs (not needed for missions, which the bots load by themselves) |

On a mission server the bots play as teammates: they ready up at once (without buying anything), hunt the enemies, and restart 10 seconds after a failure or a win.

The bots path around the map and shoot the players they spot. They perceive the way a player does (vision cone, reaction delay, limited turn rate), and when they exit they print kills, deaths and prediction-correction stats.

## Development

### Project layout

| Directory | Contents |
|---|---|
| `core/` | The deterministic 60 Hz simulation (`game_core`): world, weapons, AI, missions, pickups. No SDL, no I/O. |
| `mapio/` | Loader for Tiled `.tmj` maps and the mission list |
| `net/` | Transport interface (ENet and in-memory loopback), serialization, protocol |
| `netclient/` | Client networking: clock sync, snapshot interpolation, prediction and reconciliation |
| `server/` | Authoritative server library, `td_server` and `td_bots` |
| `client/` | The SDL3 client: app loop, rendering (`gpu/`), HUD, menus, shop, audio, VFX, fog of war |
| `tests/` | doctest unit and integration tests |
| `shaders/src/` | GLSL shader sources |
| `tools/` | Python (standard library only) generators for maps, missions, the placeholder sprite atlas and the sound effects |
| `assets/` | Maps, `missions.json`, sprites, sound effects, fonts, compiled shaders |
| `docs/` | Technical notes per area: architecture, networking, missions, gameplay, frame pacing, release CI, roadmap |

Single player runs through the same network path as multiplayer: an in-process server thread over an in-memory loopback.

### Maps and content

The maps are Tiled JSON (`.tmj`), so they can be opened and edited in [Tiled](https://www.mapeditor.org/). The shipped maps and `missions.json` are generated:

```sh
python3 tools/gen_arena_map.py        # assets/maps/arena.tmj (Deathmatch)
python3 tools/gen_mission_maps.py     # assets/maps/m*_s*.tmj + assets/missions.json
python3 tools/gen_placeholder_atlas.py
python3 tools/gen_sfx.py
```

### Shaders

The compiled shaders (SPIR-V and MSL) are committed to `assets/shaders/`, so a normal build needs no shader tools. After you edit a GLSL source in `shaders/src/`, regenerate them (this needs `glslangValidator` and `spirv-cross`):

```sh
cmake --preset debug -DTD_COMPILE_SHADERS=ON && cmake --build --preset debug --target td_shaders
cmake --preset debug -DTD_COMPILE_SHADERS=OFF
```

### Releases

Publishing a GitHub Release, or starting the workflows by hand from the Actions tab, runs `.github/workflows/{linux,macos,windows}-release.yml`. They build the `release` preset, run the tests and attach `td-shooter-<tag>-<platform>` archives to the release.
