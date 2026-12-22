#!/usr/bin/env python3
"""Generates assets/maps/arena.tmj: a Tiled JSON map (open it in Tiled to edit).

Layers: "ground" (floor variants), "walls" (solid via tileset property),
"spawns" (point objects: player_spawn / enemy_spawn).
The embedded tileset references ../sprites/atlas.png (8 columns of 16x16).
Fails if any spawn point is unreachable from the player spawn.
"""
import json
import random
import sys
from collections import deque
from pathlib import Path

W, H = 64, 44
FLOOR_A, FLOOR_B, WALL, WALL_CRACKED = 0, 1, 2, 3  # atlas local ids
FIRST_GID = 1

solid = [[False] * W for _ in range(H)]


def rect(x0, y0, x1, y1, value=True):
    """Fill inclusive tile rect."""
    for y in range(y0, y1 + 1):
        for x in range(x0, x1 + 1):
            solid[y][x] = value


def room(x0, y0, x1, y1, doors):
    """Hollow room outline; doors = list of (x, y, w, h) gaps carved afterwards."""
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

player_spawn = (31.5, 21.5)  # tile coords (centre of the plaza)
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
for sx, sy in enemy_spawns:
    if (int(sx), int(sy)) not in reach:
        sys.exit(f"enemy spawn {sx},{sy} is unreachable or inside a wall")

rng = random.Random(7)
ground, walls = [], []
for y in range(H):
    for x in range(W):
        ground.append(FIRST_GID + (FLOOR_B if rng.random() < 0.3 else FLOOR_A))
        if solid[y][x]:
            walls.append(FIRST_GID + (WALL_CRACKED if rng.random() < 0.12 else WALL))
        else:
            walls.append(0)


def point(obj_id, kind, tx, ty):
    return {"id": obj_id, "name": "", "type": kind, "point": True, "rotation": 0,
            "visible": True, "x": tx * 16, "y": ty * 16, "width": 0, "height": 0}


objects = [point(1, "player_spawn", *player_spawn)]
objects += [point(i + 2, "enemy_spawn", *p) for i, p in enumerate(enemy_spawns)]

def tile_layer(layer_id, name, data):
    return {"id": layer_id, "name": name, "type": "tilelayer", "x": 0, "y": 0, "width": W,
            "height": H, "opacity": 1, "visible": True, "data": data}


tmj = {
    "type": "map", "version": "1.10", "tiledversion": "1.11.0", "orientation": "orthogonal",
    "renderorder": "right-down", "infinite": False, "width": W, "height": H,
    "tilewidth": 16, "tileheight": 16, "nextlayerid": 4, "nextobjectid": len(objects) + 1,
    "tilesets": [{
        "firstgid": FIRST_GID, "name": "atlas", "image": "../sprites/atlas.png",
        "imagewidth": 128, "imageheight": 128, "tilewidth": 16, "tileheight": 16,
        "columns": 8, "tilecount": 64, "margin": 0, "spacing": 0,
        "tiles": [{"id": t, "properties": [{"name": "solid", "type": "bool", "value": True}]}
                  for t in (WALL, WALL_CRACKED)],
    }],
    "layers": [
        tile_layer(1, "ground", ground),
        tile_layer(2, "walls", walls),
        {"id": 3, "name": "spawns", "type": "objectgroup", "x": 0, "y": 0, "opacity": 1,
         "visible": True, "draworder": "topdown", "objects": objects},
    ],
}

out = Path(__file__).resolve().parent.parent / "assets" / "maps" / "arena.tmj"
out.write_text(json.dumps(tmj, separators=(",", ":")) + "\n")
print(f"wrote {out} ({W}x{H}, {len(enemy_spawns)} enemy spawns)")
