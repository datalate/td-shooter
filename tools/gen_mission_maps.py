#!/usr/bin/env python3
"""Generates the mission levels: assets/maps/m<mission>_s<stage>.tmj and assets/missions.json.

Each level has one player_spawn and placed "enemy" point objects (custom
properties: enemy = grunt|rusher|heavy|shotgunner|gunman|thug, facing = degrees, 0 = east,
90 = south), plus a few one-time item pickups in later stages (type "pickup",
string property item = medkit, ...). Random spawns per stage are listed in missions.json; the game puts
them on reachable floor far from the player. Fails if an enemy is unreachable,
inside a wall or too close to the player spawn, or a pickup is unreachable.
"""
import json
import sys
from collections import deque
from pathlib import Path

from mapgen_common import MapBuilder, point

ROOT = Path(__file__).resolve().parent.parent
FACING = {"E": 0, "S": 90, "W": 180, "N": 270}
MIN_ENEMY_DISTANCE = 10  # tiles of walking distance from the player spawn


class Level:
    def __init__(self, name, w, h, seed):
        self.file = None  # set from the stage position: m<mission>_s<stage>.tmj
        self.name, self.seed = name, seed
        self.m = MapBuilder(w, h)
        self.m.border()
        self.player = None
        self.enemies = []  # (type, tx, ty, facing degrees)
        self.random = []   # (type, count)
        self.pickups = []  # (item key, tx, ty); one-time in missions, so used sparingly
        self.random_pickups = []  # (item key, count): placed at stage load from the match seed

    def enemy(self, kind, tx, ty, face):
        self.enemies.append((kind, tx, ty, FACING[face]))

    def pickup(self, item, tx, ty):
        self.pickups.append((item, tx, ty))

    def random_pickup(self, item, count=1):
        self.random_pickups.append((item, count))

    def distances(self):
        m = self.m
        sx, sy = int(self.player[0]), int(self.player[1])
        dist = {(sx, sy): 0}
        q = deque([(sx, sy)])
        while q:
            x, y = q.popleft()
            for nx, ny in ((x + 1, y), (x - 1, y), (x, y + 1), (x, y - 1)):
                if 0 <= nx < m.w and 0 <= ny < m.h and not m.solid[ny][nx] and (nx, ny) not in dist:
                    dist[(nx, ny)] = dist[(x, y)] + 1
                    q.append((nx, ny))
        return dist

    def validate(self):
        if self.player is None:
            sys.exit(f"{self.file}: no player spawn")
        dist = self.distances()
        for kind, tx, ty, _ in self.enemies:
            d = dist.get((int(tx), int(ty)))
            if d is None:
                sys.exit(f"{self.file}: {kind} at {tx},{ty} is unreachable or inside a wall")
            if d < MIN_ENEMY_DISTANCE:
                sys.exit(f"{self.file}: {kind} at {tx},{ty} is only {d} tiles from the player")
        for item, tx, ty in self.pickups:
            if (int(tx), int(ty)) not in dist:
                sys.exit(f"{self.file}: pickup {item} at {tx},{ty} is unreachable or inside a wall")
        if not self.enemies and not self.random:
            sys.exit(f"{self.file}: no enemies")

    def write(self):
        self.validate()
        objects = [point(1, "player_spawn", *self.player)]
        for kind, tx, ty, face in self.enemies:
            objects.append(point(len(objects) + 1, "enemy", tx, ty, [
                {"name": "enemy", "type": "string", "value": kind},
                {"name": "facing", "type": "float", "value": face},
            ]))
        for item, tx, ty in self.pickups:
            objects.append(point(len(objects) + 1, "pickup", tx, ty,
                                 [{"name": "item", "type": "string", "value": item}]))
        self.m.write_tmj(ROOT / "assets" / "maps" / self.file, self.seed, objects, object_layer="objects")

    def stage_json(self):
        s = {"name": self.name, "map": f"maps/{self.file}"}
        if self.random:
            s["random"] = [{"enemy": k, "count": c} for k, c in self.random]
        if self.random_pickups:
            s["random_pickups"] = [{"item": k, "count": c} for k, c in self.random_pickups]
        return s

    def enemy_total(self):
        return len(self.enemies) + sum(c for _, c in self.random)


# ---- Mission 1: DOCKLANDS ---------------------------------------------------

def pier_9():
    L = Level("PIER 9", 48, 32, 101)
    m = L.m
    m.room(28, 3, 44, 14, [(28, 8, 1, 3), (34, 14, 3, 1)])  # warehouse
    m.rect(33, 6, 34, 7)
    m.rect(39, 10, 40, 11)
    for y in (6, 10):  # stacked containers
        m.rect(6, y, 11, y + 1)
    m.rect(16, 18, 17, 23)
    m.rect(24, 20, 29, 21)
    m.rect(36, 20, 41, 21)
    m.room(3, 18, 12, 27, [(12, 21, 1, 3)])  # shed
    m.rect(5, 25, 6, 25)
    L.player = (22.5, 28.5)
    L.enemy("gunman", 36.5, 9.5, "W")
    L.enemy("gunman", 30.5, 5.5, "S")
    L.enemy("gunman", 9.5, 8.5, "E")
    L.enemy("gunman", 7.5, 22.5, "E")
    return L


def container_yard():
    L = Level("CONTAINER YARD", 56, 40, 102)
    m = L.m
    for col in range(4):
        for row in range(4):
            x, y = 8 + col * 9, 6 + row * 8
            if (col + row) % 3 == 2:
                m.rect(x + 2, y - 2, x + 3, y + 3)  # turned container
            else:
                m.rect(x, y, x + 5, y + 1)
    m.room(45, 12, 53, 27, [(45, 18, 1, 3)])  # site office
    m.rect(50, 22, 51, 23)
    L.player = (3.5, 20.5)
    L.enemy("gunman", 15.5, 10.5, "S")
    L.enemy("gunman", 24.5, 18.5, "N")
    L.enemy("gunman", 33.5, 26.5, "W")
    L.enemy("gunman", 42.5, 9.5, "S")
    L.enemy("thug", 49.5, 19.5, "W")
    L.enemy("rusher", 49.5, 15.5, "S")
    L.enemy("rusher", 38.5, 35.5, "W")
    L.random = [("gunman", 1)]
    return L

def fish_market():
    L = Level("FISH MARKET", 56, 36, 105)
    m = L.m
    m.room(6, 4, 49, 31, [(6, 16, 1, 4), (26, 31, 4, 1), (49, 20, 1, 3)])  # market hall
    for y in (9, 15, 21, 26):  # stalls
        for x in (10, 18, 26, 33):
            m.rect(x, y, x + 4, y)
    m.room(40, 4, 49, 12, [(43, 12, 3, 1)])  # cold storage
    m.rect(46, 6, 47, 7)
    L.player = (2.5, 18.5)
    L.enemy("gunman", 15.5, 12.5, "S")
    L.enemy("thug", 31.5, 18.5, "W")
    L.enemy("gunman", 24.5, 28.5, "N")
    L.enemy("grunt", 44.5, 9.5, "S")
    L.enemy("gunman", 44.5, 24.5, "W")
    L.enemy("rusher", 36.5, 12.5, "W")
    L.enemy("rusher", 20.5, 23.5, "E")
    L.enemy("thug", 52.5, 30.5, "N")
    L.random = [("gunman", 2)]
    L.pickup("uzi", 42.5, 6.5)  # in the cold storage, behind the grunt
    return L


def warehouse():
    L = Level("WAREHOUSE", 60, 40, 103)
    m = L.m
    m.room(8, 5, 51, 34, [(8, 18, 1, 4), (28, 34, 4, 1), (51, 20, 1, 3)])
    for k in range(4):  # shelving
        x = 14 + k * 8
        m.rect(x, 9, x + 1, 15)
        m.rect(x, 22, x + 1, 29)
    m.room(42, 5, 51, 12, [(44, 12, 3, 1)])  # foreman's office
    m.rect(48, 7, 49, 7)
    L.player = (3.5, 20.5)
    L.enemy("grunt", 18.5, 12.5, "S")
    L.enemy("gunman", 26.5, 25.5, "N")
    L.enemy("thug", 34.5, 12.5, "W")
    L.enemy("grunt", 42.5, 24.5, "W")
    L.enemy("gunman", 46.5, 9.5, "S")
    L.enemy("gunman", 55.5, 12.5, "S")
    L.enemy("rusher", 22.5, 32.5, "E")
    L.enemy("rusher", 38.5, 18.5, "W")
    L.enemy("rusher", 47.5, 30.5, "N")
    L.random = [("gunman", 1), ("thug", 1)]
    L.pickup("medkit", 49.5, 6.5)
    return L

def dry_dock():
    L = Level("DRY DOCK", 64, 40, 106)
    m = L.m
    m.outline(14, 10, 49, 29)  # the basin
    m.rect(14, 18, 14, 21, False)
    m.rect(49, 14, 49, 16, False)
    m.rect(30, 29, 33, 29, False)
    m.rect(20, 14, 25, 15)  # keel blocks
    m.rect(29, 19, 35, 20)
    m.rect(39, 23, 44, 24)
    m.room(52, 4, 61, 15, [(52, 9, 1, 3)])  # workshop
    m.rect(56, 7, 57, 8)
    for x, y in ((6, 6), (6, 32), (56, 32), (24, 4), (38, 34)):  # crane footings
        m.rect(x, y, x + 1, y + 1)
    m.rect(4, 18, 9, 19)  # containers
    L.player = (3.5, 36.5)
    L.enemy("gunman", 10.5, 24.5, "S")
    L.enemy("thug", 27.5, 12.5, "S")
    L.enemy("grunt", 32.5, 24.5, "N")
    L.enemy("grunt", 46.5, 19.5, "W")
    L.enemy("shotgunner", 40.5, 12.5, "W")
    L.enemy("grunt", 56.5, 12.5, "W")
    L.enemy("thug", 58.5, 24.5, "N")
    L.enemy("gunman", 30.5, 6.5, "E")
    L.enemy("rusher", 20.5, 34.5, "E")
    L.enemy("rusher", 48.5, 35.5, "W")
    L.enemy("rusher", 36.5, 16.5, "S")
    L.random = [("gunman", 2)]
    L.random_pickup("medkit")
    return L


def freighter():
    L = Level("THE FREIGHTER", 64, 36, 104)
    m = L.m
    m.room(2, 8, 61, 33, [(6, 8, 3, 1), (44, 8, 3, 1)])  # hull, two gangways
    for bx, gaps in ((14, ((12, 3), (27, 3))), (26, ((16, 2), (24, 3))), (38, ((11, 3), (29, 2))), (50, ((18, 4),))):
        m.rect(bx, 9, bx, 32)
        for gy, gh in gaps:
            m.rect(bx, gy, bx, gy + gh - 1, False)
    for x0, x1, gap in ((3, 13, 7), (27, 37, 31), (51, 60, 55)):  # decks
        m.rect(x0, 20, x1, 20)
        m.rect(gap, 20, gap + 2, 20, False)
    for x, y in ((19, 12), (31, 26), (43, 14), (56, 26)):
        m.rect(x, y, x + 1, y + 1)
    m.rect(20, 2, 23, 3)  # dock crates
    m.rect(32, 4, 35, 5)
    L.player = (4.5, 3.5)
    L.enemy("grunt", 8.5, 14.5, "E")
    L.enemy("gunman", 8.5, 27.5, "N")
    L.enemy("gunman", 20.5, 25.5, "N")
    L.enemy("grunt", 32.5, 14.5, "S")
    L.enemy("thug", 44.5, 24.5, "W")
    L.enemy("grunt", 56.5, 14.5, "S")
    L.enemy("shotgunner", 45.5, 4.5, "W")
    L.enemy("rusher", 20.5, 16.5, "S")
    L.enemy("rusher", 32.5, 30.5, "E")
    L.enemy("rusher", 44.5, 11.5, "S")
    L.enemy("rusher", 56.5, 30.5, "N")
    L.enemy("shotgunner", 58.5, 24.5, "W")
    L.random = [("rusher", 2), ("grunt", 1)]
    L.pickup("medkit", 12.5, 31.5)
    return L


# ---- Mission 2: THE COMPOUND ------------------------------------------------

def outer_fence():
    L = Level("OUTER FENCE", 60, 44, 201)
    m = L.m
    m.outline(6, 6, 53, 34)
    m.rect(28, 34, 31, 34, False)  # gate
    m.rect(53, 12, 53, 14, False)  # breach
    m.room(6, 6, 13, 12, [(13, 9, 1, 2)])   # guard towers
    m.room(46, 6, 53, 12, [(46, 9, 1, 2)])
    m.room(22, 14, 37, 24, [(28, 24, 4, 1), (22, 18, 1, 2)])  # main building
    m.rect(29, 17, 30, 18)
    for x0, y0, x1, y1 in ((17, 28, 20, 28), (39, 28, 42, 28), (10, 20, 10, 24), (49, 20, 49, 24),
                           (20, 38, 23, 38), (36, 38, 39, 38)):  # sandbags
        m.rect(x0, y0, x1, y1)
    L.player = (30.5, 41.5)
    L.enemy("gunman", 24.5, 31.5, "S")
    L.enemy("thug", 35.5, 31.5, "S")
    L.enemy("grunt", 10.5, 9.5, "S")
    L.enemy("gunman", 49.5, 9.5, "S")
    L.enemy("gunman", 33.5, 20.5, "S")
    L.enemy("gunman", 25.5, 17.5, "E")
    L.enemy("rusher", 44.5, 22.5, "W")
    L.random = [("rusher", 2)]
    return L

def checkpoint():
    L = Level("CHECKPOINT", 60, 40, 205)
    m = L.m
    m.rect(1, 20, 58, 20)  # the wall, with the gate and a side gap
    m.rect(27, 20, 32, 20, False)
    m.rect(50, 20, 52, 20, False)
    m.room(18, 22, 25, 28, [(25, 24, 1, 2)])  # guard huts
    m.room(34, 12, 41, 18, [(34, 14, 1, 2)])
    for x0, y0, x1, y1 in ((10, 30, 14, 30), (44, 30, 48, 30), (28, 26, 31, 26), (20, 8, 24, 8), (36, 6, 40, 6),
                           (48, 12, 48, 16), (8, 12, 8, 16)):  # barriers
        m.rect(x0, y0, x1, y1)
    L.player = (30.5, 37.5)
    L.enemy("gunman", 21.5, 25.5, "E")
    L.enemy("gunman", 12.5, 27.5, "S")
    L.enemy("thug", 46.5, 27.5, "W")
    L.enemy("grunt", 37.5, 15.5, "S")
    L.enemy("gunman", 29.5, 16.5, "S")
    L.enemy("gunman", 14.5, 10.5, "E")
    L.enemy("grunt", 50.5, 9.5, "W")
    L.enemy("rusher", 22.5, 4.5, "S")
    L.enemy("rusher", 44.5, 24.5, "N")
    L.enemy("thug", 55.5, 15.5, "W")
    L.random = [("gunman", 1)]
    L.pickup("uzi", 39.5, 16.5)  # in the east guard hut, behind the grunt
    return L


def barracks():
    L = Level("BARRACKS", 60, 44, 202)
    m = L.m
    for i in range(3):
        for j in range(2):
            x0, y0 = 10 + i * 16, 5 + j * 20
            x1, y1 = x0 + 12, y0 + 12
            door = (x0 + 5, y1, 3, 1) if j == 0 else (x0 + 5, y0, 3, 1)
            m.room(x0, y0, x1, y1, [door, (x0, y0 + 5, 1, 3)])
            for bx in (x0 + 2, x0 + 8):  # bunks
                for by in (y0 + 3, y0 + 9):
                    m.rect(bx, by, bx + 2, by)
    L.player = (3.5, 21.5)
    L.enemy("grunt", 16.5, 11.5, "S")
    L.enemy("thug", 32.5, 11.5, "W")
    L.enemy("grunt", 48.5, 11.5, "W")
    L.enemy("gunman", 16.5, 31.5, "N")
    L.enemy("gunman", 27.5, 35.5, "E")
    L.enemy("grunt", 40.5, 21.5, "W")
    L.enemy("rusher", 35.5, 6.5, "S")
    L.enemy("rusher", 32.5, 31.5, "N")
    L.enemy("rusher", 52.5, 35.5, "N")
    L.enemy("thug", 52.5, 6.5, "S")
    L.enemy("gunman", 48.5, 31.5, "W")
    L.random = [("gunman", 1), ("thug", 1)]
    return L

def armory():
    L = Level("ARMORY", 64, 44, 206)
    m = L.m
    m.room(6, 6, 57, 37, [(6, 20, 1, 4), (30, 37, 4, 1), (57, 12, 1, 3)])
    m.rect(22, 7, 22, 36)  # partitions
    m.rect(22, 12, 22, 14, False)
    m.rect(22, 28, 22, 30, False)
    m.rect(40, 7, 40, 36)
    m.rect(40, 18, 40, 20, False)
    m.rect(40, 31, 40, 33, False)
    for y in (10, 16, 24, 32):  # gun racks
        m.rect(10, y, 18, y)
    for x, y in ((27, 10), (34, 16), (27, 24), (33, 31)):  # crates
        m.rect(x, y, x + 1, y + 1)
    m.rect(44, 10, 53, 10)
    m.rect(44, 17, 53, 17)
    m.room(46, 26, 57, 37, [(46, 30, 1, 3)])  # vault
    L.player = (2.5, 22.5)
    L.enemy("gunman", 14.5, 13.5, "E")
    L.enemy("gunman", 14.5, 28.5, "E")
    L.enemy("grunt", 31.5, 20.5, "W")
    L.enemy("shotgunner", 30.5, 14.5, "S")
    L.enemy("thug", 36.5, 28.5, "N")
    L.enemy("grunt", 48.5, 13.5, "W")
    L.enemy("shotgunner", 50.5, 21.5, "N")
    L.enemy("gunman", 52.5, 31.5, "W")
    L.enemy("grunt", 60.5, 30.5, "N")
    L.enemy("rusher", 31.5, 40.5, "E")
    L.enemy("rusher", 48.5, 40.5, "W")
    L.enemy("rusher", 12.5, 40.5, "E")
    L.random = [("gunman", 2)]
    L.pickup("medkit", 50.5, 28.5)
    return L


def motor_pool():
    L = Level("MOTOR POOL", 64, 44, 203)
    m = L.m
    m.room(8, 3, 55, 14, [(14, 14, 4, 1), (30, 14, 4, 1), (46, 14, 4, 1)])  # garage
    m.rect(20, 7, 21, 9)
    m.rect(36, 7, 37, 9)
    for x in (11, 26, 42, 50):  # parked trucks
        m.rect(x, 6, x + 1, 10)
    for r, y in enumerate((20, 27, 34)):  # vehicles in the lot
        for x in (8, 18, 28, 38, 48):
            x += 4 if r % 2 else 0
            m.rect(x, y, x + 3, y + 1)
    m.room(56, 18, 63, 30, [(56, 23, 1, 3)])  # fuel depot
    m.rect(60, 20, 61, 21)
    L.player = (4.5, 40.5)
    L.enemy("grunt", 17.5, 11.5, "S")
    L.enemy("gunman", 33.5, 5.5, "S")
    L.enemy("grunt", 47.5, 11.5, "W")
    L.enemy("thug", 24.5, 24.5, "E")
    L.enemy("grunt", 44.5, 31.5, "W")
    L.enemy("grunt", 59.5, 25.5, "W")
    L.enemy("shotgunner", 14.5, 5.5, "E")
    L.enemy("shotgunner", 36.5, 24.5, "S")
    L.enemy("gunman", 53.5, 37.5, "W")
    L.enemy("heavy", 31.5, 11.5, "S")
    L.random = [("rusher", 4), ("gunman", 1)]
    L.random_pickup("medkit")
    return L

def comms_tower():
    L = Level("COMMS TOWER", 64, 44, 207)
    m = L.m
    m.room(26, 16, 37, 27, [(31, 16, 2, 1), (31, 27, 2, 1), (26, 21, 1, 2), (37, 21, 1, 2)])  # tower base
    m.rect(30, 20, 33, 23)
    m.room(4, 4, 15, 13, [(15, 8, 1, 2)])  # generator rooms
    m.room(48, 4, 59, 13, [(48, 8, 1, 2)])
    m.room(48, 30, 59, 39, [(48, 34, 1, 2)])
    m.rect(20, 6, 20, 12)  # fences
    m.rect(43, 30, 43, 38)
    m.rect(20, 31, 20, 38)
    for x0, y0, x1, y1 in ((10, 22, 12, 24), (52, 20, 54, 22), (30, 6, 33, 7), (30, 35, 33, 36)):  # dish pads
        m.rect(x0, y0, x1, y1)
    L.player = (4.5, 38.5)
    L.enemy("gunman", 10.5, 30.5, "S")
    L.enemy("grunt", 9.5, 8.5, "E")
    L.enemy("grunt", 53.5, 8.5, "W")
    L.enemy("grunt", 53.5, 35.5, "W")
    L.enemy("shotgunner", 28.5, 25.5, "E")
    L.enemy("heavy", 35.5, 18.5, "W")
    L.enemy("shotgunner", 24.5, 10.5, "S")
    L.enemy("grunt", 40.5, 32.5, "N")
    L.enemy("gunman", 44.5, 22.5, "W")
    L.enemy("gunman", 16.5, 20.5, "E")
    L.enemy("grunt", 31.5, 40.5, "N")
    L.enemy("rusher", 58.5, 25.5, "W")
    L.enemy("rusher", 40.5, 4.5, "W")
    L.enemy("shotgunner", 24.5, 34.5, "N")
    L.random = [("rusher", 3), ("gunman", 1)]
    L.pickup("medkit", 12.5, 6.5)
    return L


def command_bunker():
    L = Level("COMMAND BUNKER", 64, 44, 204)
    m = L.m
    rows = ((11, (6, 26, 40, 56)), (22, (12, 36, 52)), (33, (6, 22, 42, 58)))
    for y, gaps in rows:
        m.rect(1, y, 62, y)
        for gx in gaps:
            m.rect(gx, y, gx + 2, y, False)
    bands = ((1, 10, ((16, 4), (32, 7), (48, 2))), (12, 21, ((16, 15), (32, 16), (48, 13))),
             (23, 32, ((16, 28), (32, 25), (48, 29))), (34, 42, ((16, 37), (32, 36), (48, 38))))
    for y0, y1, walls in bands:
        for x, gy in walls:
            m.rect(x, y0, x, y1)
            m.rect(x, gy, x, gy + 2, False)
        for x0, x1 in ((1, 15), (17, 31), (33, 47), (49, 62)):
            m.rooms.append((x0, y0, x1, y1))
    for x, y in ((23, 15), (39, 26), (8, 26), (55, 15), (24, 38)):
        m.rect(x, y, x + 1, y + 1)
    m.rect(54, 37, 57, 37)  # command desk
    L.player = (3.5, 3.5)
    L.enemy("grunt", 24.5, 5.5, "W")
    L.enemy("grunt", 40.5, 5.5, "S")
    L.enemy("grunt", 8.5, 17.5, "N")
    L.enemy("grunt", 40.5, 17.5, "W")
    L.enemy("grunt", 24.5, 28.5, "E")
    L.enemy("grunt", 56.5, 27.5, "N")
    L.enemy("grunt", 8.5, 38.5, "E")
    L.enemy("shotgunner", 56.5, 5.5, "S")
    L.enemy("shotgunner", 24.5, 19.5, "S")
    L.enemy("shotgunner", 44.5, 29.5, "W")
    L.enemy("shotgunner", 40.5, 40.5, "E")
    L.enemy("heavy", 55.5, 40.5, "N")
    L.enemy("heavy", 58.5, 35.5, "W")
    L.random = [("rusher", 4), ("thug", 2)]
    L.pickup("medkit", 28.5, 13.5)
    L.random_pickup("medkit")
    return L


MISSIONS = [
    {"id": "docklands", "name": "DOCKLANDS",
     "description": "Clear the smugglers out of the harbour, from the pier to the freighter. Light resistance at first.",
     "start": {"money": 0, "hp": 100, "weapons": ["glock"], "reserve": {"9mm": 34}},
     "levels": [pier_9, container_yard, fish_market, warehouse, dry_dock, freighter]},
    {"id": "compound", "name": "THE COMPOUND",
     "description": "Breach a fortified militia compound. Rifles from the start; shotguns and heavy armour further in.",
     "start": {"money": 300, "hp": 100, "weapons": ["glock"], "reserve": {"9mm": 34}},
     "levels": [outer_fence, checkpoint, barracks, armory, motor_pool, comms_tower, command_bunker]},
]


def main():
    out = {"missions": []}
    for mi, mission in enumerate(MISSIONS, 1):
        stages = []
        for si, make in enumerate(mission["levels"], 1):
            level = make()
            level.file = f"m{mi}_s{si}.tmj"
            level.write()
            stages.append(level.stage_json())
            print(f"wrote {level.file} ({level.m.w}x{level.m.h}, {level.name}, {level.enemy_total()} enemies)")
        entry = {k: v for k, v in mission.items() if k != "levels"}
        entry["stages"] = stages
        out["missions"].append(entry)
    path = ROOT / "assets" / "missions.json"
    path.write_text(json.dumps(out, indent=2) + "\n")
    print(f"wrote {path}")


if __name__ == "__main__":
    main()
