#!/usr/bin/env python3
"""Generates assets/maps/arena.tmj: a Tiled JSON map (open it in Tiled to edit).

Layers: "ground" (floor variants), "decor" (grime, cracks, rubble, trash),
"shadows" (soft shadows cast by walls, light from the top-left), "walls" (solid
via tileset property), "spawns" (point objects: player_spawn / enemy_spawn).
The embedded tileset references ../sprites/atlas.png (8 columns of 16x16).
Fails if any spawn point is unreachable from the player spawn.
"""
import sys
from pathlib import Path

from mapgen_common import MapBuilder, point

W, H = 64, 44
m = MapBuilder(W, H)
rect, room = m.rect, m.room

# Outer wall.
m.border()

# Central plaza: four 2x2 pillars around the player spawn.
for px, py in [(27, 17), (35, 17), (27, 25), (35, 25)]:
    rect(px, py, px + 1, py + 1)

# North-west room with two doors.
room(4, 4, 18, 13, [(11, 13, 3, 1), (18, 7, 1, 3)])
rect(8, 7, 9, 8)  # crate inside
# North-east room.
room(45, 4, 59, 12, [(45, 8, 1, 3), (50, 12, 3, 1)])
rect(53, 6, 54, 7)
# South-west L-shaped cover.
rect(5, 30, 16, 30)
rect(16, 30, 16, 38)
# South-east room with a wide opening.
room(44, 30, 59, 39, [(44, 33, 1, 4), (49, 30, 4, 1)])
rect(51, 34, 52, 35)
# Mid-field cover walls.
rect(22, 8, 40, 8)
rect(29, 8, 33, 8, False)  # gap in the north wall
rect(22, 35, 40, 35)
rect(30, 35, 32, 35, False)
rect(10, 19, 10, 26)
rect(53, 18, 53, 25)

player_spawn = (31.5, 21.5)  # tile coords (centre of the plaza); the single-player spawn
# Extra player spawns for deathmatch, spread around the map (the server picks the
# one farthest from living opponents).
dm_spawns = [(11.5, 7.5), (50.5, 9.5), (8.5, 33.5), (52.5, 36.5), (31.5, 12.5), (31.5, 31.5),
             (5.5, 22.5), (58.5, 22.5), (20.5, 2.5), (43.5, 41.5), (22.5, 21.5), (41.5, 21.5)]
enemy_spawns = [(2.5, 2.5), (31.5, 2.5), (61.5, 2.5), (2.5, 21.5), (61.5, 21.5),
                (2.5, 41.5), (31.5, 41.5), (61.5, 41.5), (11.5, 9.5), (48.5, 37.5)]

reach = m.reachable_from(int(player_spawn[0]), int(player_spawn[1]))
for kind, spawns in (("enemy", enemy_spawns), ("player", dm_spawns)):
    for sx, sy in spawns:
        if (int(sx), int(sy)) not in reach:
            sys.exit(f"{kind} spawn {sx},{sy} is unreachable or inside a wall")

# The first player_spawn is the single-player spawn; all of them are used in deathmatch.
objects = [point(1, "player_spawn", *player_spawn)]
objects += [point(len(objects) + 1, "enemy_spawn", *p) for p in enemy_spawns]
objects += [point(len(objects) + i + 1, "player_spawn", *p) for i, p in enumerate(dm_spawns)]

out = Path(__file__).resolve().parent.parent / "assets" / "maps" / "arena.tmj"
m.write_tmj(out, 7, objects)
print(f"wrote {out} ({W}x{H}, {len(enemy_spawns)} enemy spawns, {1 + len(dm_spawns)} player spawns)")
