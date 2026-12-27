"""Shared helpers for the map generators (gen_arena_map.py, gen_mission_maps.py).

A MapBuilder holds a solid-tile grid plus room interiors; paint() runs the
decoration passes (floor variants, grime, decor, wall shadows) and write_tmj()
emits a Tiled JSON map with an embedded tileset referencing ../sprites/atlas.png.
"""
import json
import random
from collections import deque

# Atlas local ids (see tools/gen_placeholder_atlas.py).
CONCRETE, CONCRETE_GRIMY, WALL, WALL_CRACKED = 0, 1, 2, 3
CONCRETE_CRACKED, CONCRETE_OIL, DRAIN, INDOOR, INDOOR_BROKEN = 4, 5, 6, 7, 15
SHADOW_N, SHADOW_W, SHADOW_NW, SHADOW_CORNER = 32, 33, 34, 35
CRACK_A, CRACK_B, RUBBLE, RUBBLE_PILE = 36, 37, 38, 39
OIL, TRASH, SCORCH, BLOOD_OLD, DIRT, PUDDLE, WALL_B, WALL_PATCHED = 40, 41, 42, 43, 44, 45, 46, 47
SOLID_IDS = (WALL, WALL_CRACKED, WALL_B, WALL_PATCHED)
FIRST_GID = 1

INDOOR_FLOOR = [(85, INDOOR), (15, INDOOR_BROKEN)]
WALLS = [(70, WALL), (15, WALL_B), (9, WALL_CRACKED), (6, WALL_PATCHED)]
# Grime collects along walls; open ground gets the occasional stain or crack.
DECOR_WALLSIDE = [(3, DIRT), (2, RUBBLE), (1, RUBBLE_PILE), (2, TRASH), (1, CRACK_A), (1, CRACK_B)]
DECOR_OPEN = [(1, CRACK_A), (1, CRACK_B), (1, OIL), (2, DIRT), (1, PUDDLE), (0.5, SCORCH), (0.5, BLOOD_OLD), (1, RUBBLE)]
DECOR_INDOOR = [(2, DIRT), (2, TRASH), (1, RUBBLE), (1, BLOOD_OLD), (1, CRACK_A)]

GRID = 6  # grime lattice cell size in tiles


def outdoor_floor(dirt):
    return [(60 - 40 * dirt, CONCRETE), (10 + 50 * dirt, CONCRETE_GRIMY), (2.5, CONCRETE_CRACKED),
            (1 + 8 * dirt, CONCRETE_OIL)]


def pick(rng, table):
    """Weighted choice from [(weight, value), ...]."""
    t = rng.random() * sum(w for w, _ in table)
    for w, v in table:
        t -= w
        if t <= 0:
            return v
    return table[-1][1]


def point(obj_id, kind, tx, ty, properties=None):
    """Point object at tile coords (tx, ty)."""
    obj = {"id": obj_id, "name": "", "type": kind, "point": True, "rotation": 0,
           "visible": True, "x": tx * 16, "y": ty * 16, "width": 0, "height": 0}
    if properties:
        obj["properties"] = properties
    return obj


class MapBuilder:
    def __init__(self, w, h):
        self.w, self.h = w, h
        self.solid = [[False] * w for _ in range(h)]
        self.rooms = []  # interiors (x0, y0, x1, y1), floored with indoor tiles

    def rect(self, x0, y0, x1, y1, value=True):
        """Fill inclusive tile rect."""
        for y in range(y0, y1 + 1):
            for x in range(x0, x1 + 1):
                self.solid[y][x] = value

    def outline(self, x0, y0, x1, y1):
        self.rect(x0, y0, x1, y0)
        self.rect(x0, y1, x1, y1)
        self.rect(x0, y0, x0, y1)
        self.rect(x1, y0, x1, y1)

    def room(self, x0, y0, x1, y1, doors):
        """Hollow room outline; doors = list of (x, y, w, h) gaps carved afterwards."""
        self.rooms.append((x0 + 1, y0 + 1, x1 - 1, y1 - 1))
        self.outline(x0, y0, x1, y1)
        for (dx, dy, dw, dh) in doors:
            self.rect(dx, dy, dx + dw - 1, dy + dh - 1, False)

    def border(self):
        self.outline(0, 0, self.w - 1, self.h - 1)

    def is_wall(self, x, y):
        return 0 <= x < self.w and 0 <= y < self.h and self.solid[y][x]

    def indoors(self, x, y):
        return any(x0 <= x <= x1 and y0 <= y <= y1 for x0, y0, x1, y1 in self.rooms)

    def reachable_from(self, sx, sy):
        seen = {(sx, sy)}
        q = deque([(sx, sy)])
        while q:
            x, y = q.popleft()
            for nx, ny in ((x + 1, y), (x - 1, y), (x, y + 1), (x, y - 1)):
                if 0 <= nx < self.w and 0 <= ny < self.h and not self.solid[ny][nx] and (nx, ny) not in seen:
                    seen.add((nx, ny))
                    q.append((nx, ny))
        return seen

    def paint(self, seed):
        """Decoration passes. Returns (ground, decor, shadows, walls) gid lists."""
        w, h = self.w, self.h
        rng = random.Random(seed)
        # Map-scale grime field in [0, 1]: dirty patches spanning several tiles, so
        # the ground isn't uniformly noisy.
        lattice = [[rng.random() for _ in range(w // GRID + 2)] for _ in range(h // GRID + 2)]

        def grime(x, y):
            gx, gy = x / GRID, y / GRID
            ix, iy = int(gx), int(gy)
            fx, fy = gx - ix, gy - iy
            fx, fy = fx * fx * (3 - 2 * fx), fy * fy * (3 - 2 * fy)
            top = lattice[iy][ix] + (lattice[iy][ix + 1] - lattice[iy][ix]) * fx
            bot = lattice[iy + 1][ix] + (lattice[iy + 1][ix + 1] - lattice[iy + 1][ix]) * fx
            return max(0.0, min(1.0, (top + (bot - top) * fy - 0.3) / 0.5))

        is_wall = self.is_wall
        ground, decor, shadows, walls = [], [], [], []
        for y in range(h):
            for x in range(w):
                inside = self.indoors(x, y)
                dirt = grime(x, y)
                near_wall = any(is_wall(x + dx, y + dy) for dx in (-1, 0, 1) for dy in (-1, 0, 1))
                if inside:
                    floor = pick(rng, INDOOR_FLOOR)
                elif not near_wall and rng.random() < 0.006:
                    floor = DRAIN
                else:
                    floor = pick(rng, outdoor_floor(dirt))
                ground.append(FIRST_GID + floor)
                if self.solid[y][x]:
                    walls.append(FIRST_GID + pick(rng, WALLS))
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
                decor.append(FIRST_GID + pick(rng, table) if rng.random() < chance else 0)

                n, wl, nw = is_wall(x, y - 1), is_wall(x - 1, y), is_wall(x - 1, y - 1)
                shade_id = (SHADOW_NW if n and wl else SHADOW_N if n else SHADOW_W if wl
                            else SHADOW_CORNER if nw else None)
                shadows.append(FIRST_GID + shade_id if shade_id is not None else 0)
        return ground, decor, shadows, walls

    def write_tmj(self, path, seed, objects, object_layer="spawns"):
        ground, decor, shadows, walls = self.paint(seed)
        w, h = self.w, self.h

        def tile_layer(layer_id, name, data):
            return {"id": layer_id, "name": name, "type": "tilelayer", "x": 0, "y": 0, "width": w,
                    "height": h, "opacity": 1, "visible": True, "data": data}

        tmj = {
            "type": "map", "version": "1.10", "tiledversion": "1.11.0", "orientation": "orthogonal",
            "renderorder": "right-down", "infinite": False, "width": w, "height": h,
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
                {"id": 3, "name": object_layer, "type": "objectgroup", "x": 0, "y": 0, "opacity": 1,
                 "visible": True, "draworder": "topdown", "objects": objects},
            ],
        }
        path.write_text(json.dumps(tmj, separators=(",", ":")) + "\n")
