#!/usr/bin/env python3
"""Generates assets/maps/arena.tmj: a Tiled JSON map (open it in Tiled to edit).

Layers: "ground" (floor variants), "decor" (grime, cracks, rubble, trash),
"shadows" (soft shadows cast by walls, light from the top-left), "walls" (solid
via tileset property), "spawns" (point objects: player_spawn / enemy_spawn).
The embedded tileset references ../sprites/atlas.png (8 columns of 16x16).
Fails if any spawn point is unreachable from the player spawn.
"""
import json
import random
import sys
from collections import deque
from pathlib import Path

W, H = 64, 44
# Atlas local ids (see tools/gen_placeholder_atlas.py).
CONCRETE, CONCRETE_GRIMY, WALL, WALL_CRACKED = 0, 1, 2, 3
CONCRETE_CRACKED, CONCRETE_OIL, DRAIN, INDOOR, INDOOR_BROKEN = 4, 5, 6, 7, 15
SHADOW_N, SHADOW_W, SHADOW_NW, SHADOW_CORNER = 32, 33, 34, 35
CRACK_A, CRACK_B, RUBBLE, RUBBLE_PILE = 36, 37, 38, 39
OIL, TRASH, SCORCH, BLOOD_OLD, DIRT, PUDDLE, WALL_B, WALL_PATCHED = 40, 41, 42, 43, 44, 45, 46, 47
SOLID_IDS = (WALL, WALL_CRACKED, WALL_B, WALL_PATCHED)
FIRST_GID = 1

solid = [[False] * W for _ in range(H)]


def rect(x0, y0, x1, y1, value=True):
    """Fill inclusive tile rect."""
    for y in range(y0, y1 + 1):
        for x in range(x0, x1 + 1):
            solid[y][x] = value


rooms = []  # interiors (x0, y0, x1, y1), floored with indoor tiles


def room(x0, y0, x1, y1, doors):
    """Hollow room outline; doors = list of (x, y, w, h) gaps carved afterwards."""
    rooms.append((x0 + 1, y0 + 1, x1 - 1, y1 - 1))
    rect(x0, y0, x1, y0)
    rect(x0, y1, x1, y1)
    rect(x0, y0, x0, y1)
    rect(x1, y0, x1, y1)
    for (dx, dy, dw, dh) in doors:
        rect(dx, dy, dx + dw - 1, dy + dh - 1, False)


# Outer wall.
rect(0, 0, W - 1, 0)
rect(0, H - 1, W - 1, H - 1)
rect(0, 0, 0, H - 1)
rect(W - 1, 0, W - 1, H - 1)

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


def reachable_from(sx, sy):
    seen = {(sx, sy)}
    q = deque([(sx, sy)])
    while q:
        x, y = q.popleft()
        for nx, ny in ((x + 1, y), (x - 1, y), (x, y + 1), (x, y - 1)):
            if 0 <= nx < W and 0 <= ny < H and not solid[ny][nx] and (nx, ny) not in seen:
                seen.add((nx, ny))
                q.append((nx, ny))
    return seen


reach = reachable_from(int(player_spawn[0]), int(player_spawn[1]))
for kind, spawns in (("enemy", enemy_spawns), ("player", dm_spawns)):
    for sx, sy in spawns:
        if (int(sx), int(sy)) not in reach:
            sys.exit(f"{kind} spawn {sx},{sy} is unreachable or inside a wall")

def pick(table):
    """Weighted choice from [(weight, value), ...]."""
    t = rng.random() * sum(w for w, _ in table)
    for w, v in table:
        t -= w
        if t <= 0:
            return v
    return table[-1][1]


def is_wall(x, y):
    return 0 <= x < W and 0 <= y < H and solid[y][x]


def indoors(x, y):
    return any(x0 <= x <= x1 and y0 <= y <= y1 for x0, y0, x1, y1 in rooms)


def outdoor_floor(dirt):
    return [(60 - 40 * dirt, CONCRETE), (10 + 50 * dirt, CONCRETE_GRIMY), (2.5, CONCRETE_CRACKED),
            (1 + 8 * dirt, CONCRETE_OIL)]



INDOOR_FLOOR = [(85, INDOOR), (15, INDOOR_BROKEN)]
WALLS = [(70, WALL), (15, WALL_B), (9, WALL_CRACKED), (6, WALL_PATCHED)]
# Grime collects along walls; open ground gets the occasional stain or crack.
DECOR_WALLSIDE = [(3, DIRT), (2, RUBBLE), (1, RUBBLE_PILE), (2, TRASH), (1, CRACK_A), (1, CRACK_B)]
DECOR_OPEN = [(1, CRACK_A), (1, CRACK_B), (1, OIL), (2, DIRT), (1, PUDDLE), (0.5, SCORCH), (0.5, BLOOD_OLD), (1, RUBBLE)]
DECOR_INDOOR = [(2, DIRT), (2, TRASH), (1, RUBBLE), (1, BLOOD_OLD), (1, CRACK_A)]

rng = random.Random(7)

# Map-scale grime field in [0, 1]: dirty patches spanning several tiles, so the
# ground isn't uniformly noisy.
GRID = 6
lattice = [[rng.random() for _ in range(W // GRID + 2)] for _ in range(H // GRID + 2)]


def grime(x, y):
    gx, gy = x / GRID, y / GRID
    ix, iy = int(gx), int(gy)
    fx, fy = gx - ix, gy - iy
    fx, fy = fx * fx * (3 - 2 * fx), fy * fy * (3 - 2 * fy)
    top = lattice[iy][ix] + (lattice[iy][ix + 1] - lattice[iy][ix]) * fx
    bot = lattice[iy + 1][ix] + (lattice[iy + 1][ix + 1] - lattice[iy + 1][ix]) * fx
    return max(0.0, min(1.0, (top + (bot - top) * fy - 0.3) / 0.5))


ground, decor, shadows, walls = [], [], [], []
for y in range(H):
    for x in range(W):
        inside = indoors(x, y)
        dirt = grime(x, y)
        near_wall = any(is_wall(x + dx, y + dy) for dx in (-1, 0, 1) for dy in (-1, 0, 1))
        if inside:
            floor = pick(INDOOR_FLOOR)
        elif not near_wall and rng.random() < 0.006:
            floor = DRAIN
        else:
            floor = pick(outdoor_floor(dirt))
        ground.append(FIRST_GID + floor)
        if solid[y][x]:
            walls.append(FIRST_GID + pick(WALLS))
            decor.append(0)
            shadows.append(0)
            continue
        walls.append(0)

        if inside:
            chance, table = (0.22 if near_wall else 0.06), DECOR_INDOOR
        elif near_wall:
            chance, table = 0.30, DECOR_WALLSIDE
        else:
            chance, table = 0.03 + 0.12 * dirt, DECOR_OPEN
        decor.append(FIRST_GID + pick(table) if rng.random() < chance else 0)

        n, w, nw = is_wall(x, y - 1), is_wall(x - 1, y), is_wall(x - 1, y - 1)
        shade_id = (SHADOW_NW if n and w else SHADOW_N if n else SHADOW_W if w
                    else SHADOW_CORNER if nw else None)
        shadows.append(FIRST_GID + shade_id if shade_id is not None else 0)


def point(obj_id, kind, tx, ty):
    return {"id": obj_id, "name": "", "type": kind, "point": True, "rotation": 0,
            "visible": True, "x": tx * 16, "y": ty * 16, "width": 0, "height": 0}


# The first player_spawn is the single-player spawn; all of them are used in deathmatch.
objects = [point(1, "player_spawn", *player_spawn)]
objects += [point(len(objects) + 1, "enemy_spawn", *p) for p in enemy_spawns]
objects += [point(len(objects) + i + 1, "player_spawn", *p) for i, p in enumerate(dm_spawns)]

def tile_layer(layer_id, name, data):
    return {"id": layer_id, "name": name, "type": "tilelayer", "x": 0, "y": 0, "width": W,
            "height": H, "opacity": 1, "visible": True, "data": data}


tmj = {
    "type": "map", "version": "1.10", "tiledversion": "1.11.0", "orientation": "orthogonal",
    "renderorder": "right-down", "infinite": False, "width": W, "height": H,
    "tilewidth": 16, "tileheight": 16, "nextlayerid": 6, "nextobjectid": len(objects) + 1,
    "tilesets": [{
        "firstgid": FIRST_GID, "name": "atlas", "image": "../sprites/atlas.png",
        "imagewidth": 128, "imageheight": 128, "tilewidth": 16, "tileheight": 16,
        "columns": 8, "tilecount": 64, "margin": 0, "spacing": 0,
        "tiles": [{"id": t, "properties": [{"name": "solid", "type": "bool", "value": True}]}
                  for t in SOLID_IDS],
    }],
    "layers": [
        tile_layer(1, "ground", ground),
        tile_layer(4, "decor", decor),
        tile_layer(5, "shadows", shadows),
        tile_layer(2, "walls", walls),
        {"id": 3, "name": "spawns", "type": "objectgroup", "x": 0, "y": 0, "opacity": 1,
         "visible": True, "draworder": "topdown", "objects": objects},
    ],
}

out = Path(__file__).resolve().parent.parent / "assets" / "maps" / "arena.tmj"
out.write_text(json.dumps(tmj, separators=(",", ":")) + "\n")
print(f"wrote {out} ({W}x{H}, {len(enemy_spawns)} enemy spawns, {1 + len(dm_spawns)} player spawns)")
