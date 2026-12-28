#!/usr/bin/env python3
"""Generates assets/sprites/atlas.png: placeholder 16x16 pixel art.

Pure standard library (zlib + struct), deterministic output.
Layout (cell = 16x16 px, atlas = 128x128):
  row 0: concrete, grimy concrete, wall, cracked wall, cracked concrete,
         oil-stained concrete, drain grate, indoor tiles
  row 1: player, enemy, bullet, enemy bullet, crosshair, muzzle flash, rusher,
         broken indoor tiles (7,1)
  row 4: wall shadows (N, W, NW, corner), cracks x2, rubble, rubble pile
  row 5: oil stain, trash, scorch, dried blood, dirt, puddle, wall, patched wall
  row 6: player with pistol, player with pump shotgun (row 1 player holds the rifle),
         heavy (armoured enemy), shotgunner (enemy with a pump shotgun),
         gunman (enemy with a pistol), player with Uzi, thug (enemy with an Uzi)
  row 7: pickups (sprites::kPickupByType): weapon crate, armor vest, (1 free cell), 5.56 can, 9 mm box,
         12 ga box, medkit; cell (7,7) is the white cell
  (32,48): 3x3 bullet hole decal
  y=32..43: 3x5 bitmap font, ASCII 32..95 in 4x6 cells, 32 glyphs per row
  y=48: HUD icons (heart full/empty 7x6, ammo pip full/empty 2x4, puff 5x5)
  cell (7,7): solid white (used for solid rectangles / UI bars)
Sprites face +X (right); the game rotates them toward the aim direction.
Keep in sync with client/src/sprites.hpp.
"""
import random
import struct
import sys
import zlib
from pathlib import Path

CELL = 16
SIZE = 128
img = [[(0, 0, 0, 0)] * SIZE for _ in range(SIZE)]
rng = random.Random(1234)


def put(cx, cy, x, y, c):
    if 0 <= x < CELL and 0 <= y < CELL:
        img[cy * CELL + y][cx * CELL + x] = c


def blend(cx, cy, x, y, c):
    """Alpha-composites c over the existing pixel (keeps opaque tiles opaque)."""
    if not (0 <= x < CELL and 0 <= y < CELL):
        return
    dst = img[cy * CELL + y][cx * CELL + x]
    a, da = c[3] / 255, dst[3] / 255
    oa = a + da * (1 - a)
    if oa <= 0:
        return
    rgb = tuple(clamp8((c[i] * a + dst[i] * da * (1 - a)) / oa) for i in range(3))
    put(cx, cy, x, y, rgb + (clamp8(oa * 255),))


def clamp8(v):
    return max(0, min(255, int(round(v))))


def shade(c, k, a=255):
    """Scale an (r, g, b) colour by k."""
    return (clamp8(c[0] * k), clamp8(c[1] * k), clamp8(c[2] * k), a)


# Tileable value noise. Lattice values on the tile border are shared by every
# tile (same `edge` table), so different floor variants join without seams.
_edge_tables = {}


def value_noise(seed, period):
    edge = _edge_tables.setdefault(period, [random.Random(9000 + period * 31 + i).random() for i in range(period)])
    r = random.Random(seed)
    lat = [[r.random() for _ in range(period)] for _ in range(period)]
    for i in range(period):
        lat[0][i] = edge[i]
        lat[i][0] = edge[(i * 7 + 3) % period]
    step = CELL / period

    def sample(x, y):
        gx, gy = x / step, y / step
        x0, y0 = int(gx) % period, int(gy) % period
        x1, y1 = (x0 + 1) % period, (y0 + 1) % period
        fx, fy = gx - int(gx), gy - int(gy)
        fx, fy = fx * fx * (3 - 2 * fx), fy * fy * (3 - 2 * fy)
        top = lat[y0][x0] + (lat[y0][x1] - lat[y0][x0]) * fx
        bot = lat[y1][x0] + (lat[y1][x1] - lat[y1][x0]) * fx
        return top + (bot - top) * fy

    return sample


def grit_field(seed):
    """Blotchy low-frequency grime + mid-frequency mottling, roughly in [-1, 1]."""
    lo, mid = value_noise(seed, 2), value_noise(seed + 1, 4)
    return lambda x, y: (lo(x, y) - 0.5) * 1.3 + (mid(x, y) - 0.5) * 0.7


CONCRETE = (71, 69, 63)


def concrete(cx, cy, seed, base=CONCRETE, stain=0.0):
    """Worn, dirty concrete: grime blotches, aggregate speckles, pits."""
    r = random.Random(seed)
    field = grit_field(seed)
    for y in range(CELL):
        for x in range(CELL):
            k = 1.0 + field(x, y) * 0.10 + r.uniform(-0.035, 0.035)
            roll = r.random()
            if roll < 0.04:
                k *= 0.78  # pit
            elif roll < 0.09:
                k *= 1.12  # exposed aggregate
            k -= stain * max(0.0, field(x, y) + 0.2)
            put(cx, cy, x, y, shade(base, k))


def crack(cx, cy, points, base=CONCRETE, depth=0.55, alpha=255):
    """Draws a 1 px crack through `points` with a lighter chipped lip."""
    for (x0, y0), (x1, y1) in zip(points, points[1:]):
        n = max(abs(x1 - x0), abs(y1 - y0))
        for i in range(n + 1):
            x = round(x0 + (x1 - x0) * i / max(1, n))
            y = round(y0 + (y1 - y0) * i / max(1, n))
            blend(cx, cy, x, y, shade(base, depth, alpha))
            blend(cx, cy, x + 1, y - 1, shade(base, 1.15, alpha // 2))


def wall(cx, cy, seed, cracked=False, patched=False):
    """Weathered brick seen from above: soot-darkened, chipped, uneven bricks."""
    r = random.Random(seed)
    field = grit_field(seed + 50)
    brick_tones = {}
    mortar = (38, 35, 33)
    for y in range(CELL):
        for x in range(CELL):
            row = y // 4
            off = 4 if row % 2 else 0
            col = ((x + off) % CELL) // 8
            edge = (y % 4 == 3) or ((x + off) % 8 == 7)
            if (row, col) not in brick_tones:
                brick_tones[(row, col)] = (r.uniform(0.78, 1.1), r.random() < 0.3)
            tone, reddish = brick_tones[(row, col)]
            base = (100, 76, 64) if reddish else (88, 80, 74)
            if edge:
                c = shade(mortar, 1.0 + r.uniform(-0.1, 0.1))
            else:
                k = tone * (1.0 + field(x, y) * 0.16 + r.uniform(-0.05, 0.05))
                # Chipped brick corners show mortar.
                if (x + off) % 8 in (0, 6) and y % 4 in (0, 2) and r.random() < 0.18:
                    k *= 0.6
                c = shade(base, k)
            put(cx, cy, x, y, c)
    if patched:  # cement patch over damaged bricks
        for y in range(5, 12):
            for x in range(3, 12):
                if (x - 7) ** 2 / 20 + (y - 8) ** 2 / 10 < 1 + r.uniform(-0.2, 0.2):
                    put(cx, cy, x, y, shade((84, 84, 80), 1 + r.uniform(-0.06, 0.06)))
    if cracked:
        crack(cx, cy, [(4, 1), (6, 4), (7, 7), (10, 9), (11, 13)], base=(88, 80, 74), depth=0.35)
        for x, y in [(9, 8), (10, 8), (9, 9)]:  # missing chunk
            put(cx, cy, x, y, shade(mortar, 0.7))


def indoor_tiles(cx, cy, seed, broken):
    """Grimy 8 px ceramic tiles with dark grout; `broken` has a shattered tile."""
    r = random.Random(seed)
    field = grit_field(seed)
    base = (76, 75, 68)
    tones = [[r.uniform(0.9, 1.05) for _ in range(2)] for _ in range(2)]
    for y in range(CELL):
        for x in range(CELL):
            if x % 8 == 0 or y % 8 == 0:
                c = shade((54, 52, 47), 1 + r.uniform(-0.1, 0.1))
            else:
                k = tones[y // 8][x // 8] * (1.0 + field(x, y) * 0.14 + r.uniform(-0.03, 0.03))
                if x % 8 == 1 or y % 8 == 1:
                    k *= 1.03  # bevel catching light
                c = shade(base, k)
            put(cx, cy, x, y, c)
    if broken:
        for y in range(9, 16):
            for x in range(9, 16):
                if r.random() < 0.55:
                    put(cx, cy, x, y, shade(CONCRETE, r.uniform(0.6, 0.85)))
        crack(cx, cy, [(2, 2), (4, 4), (6, 5)], base=base, depth=0.5)


def drain(cx, cy, seed):
    concrete(cx, cy, seed, stain=0.25)
    for y in range(4, 12):
        for x in range(4, 12):
            frame = x in (4, 11) or y in (4, 11)
            if frame:
                put(cx, cy, x, y, (58, 56, 54, 255))
            elif x % 2 == 1:
                put(cx, cy, x, y, (14, 13, 12, 255))  # slot
            else:
                put(cx, cy, x, y, (46, 42, 38, 255) if y % 3 else (70, 54, 40, 255))  # rusty bars
    for x in range(4, 12):
        put(cx, cy, x, 12, (40, 38, 35, 255))  # grime lip


# --- Transparent overlay tiles (decor / shadow layers) ---

def shadow(cx, cy, north, west, corner=False):
    """Soft shadow cast by walls to the north/west (light from the top-left)."""
    ramp = [140, 100, 64, 34, 14]
    for y in range(CELL):
        for x in range(CELL):
            a = 0
            if north and y < len(ramp):
                a = max(a, ramp[y])
            if west and x < len(ramp):
                a = max(a, ramp[x])
            if corner and x < len(ramp) and y < len(ramp):
                a = max(a, ramp[max(x, y)])
            if a:
                put(cx, cy, x, y, (8, 7, 10, a))


def splotch(cx, cy, seed, color, radius, alpha, ox=7.5, oy=7.5, wobble=0.35):
    r = random.Random(seed)
    n = value_noise(seed, 4)
    for y in range(CELL):
        for x in range(CELL):
            d = ((x - ox) ** 2 + (y - oy) ** 2) ** 0.5 / radius
            d += (n(x, y) - 0.5) * wobble * 2
            edge = min(x + 0.5, CELL - 0.5 - x, y + 0.5, CELL - 0.5 - y) / 3.0  # never clip at the tile border
            if d < 1.0:
                a = alpha * min(1.0, (1.0 - d) * 2.5, edge) * r.uniform(0.85, 1.0)
                put(cx, cy, x, y, color[:3] + (clamp8(a),))


def rubble(cx, cy, seed, count, spread):
    r = random.Random(seed)
    for _ in range(count):
        x = clamp8(7.5 + r.gauss(0, spread)) % CELL
        y = clamp8(7.5 + r.gauss(0, spread)) % CELL
        k = r.uniform(0.7, 1.25)
        put(cx, cy, x, y, shade((96, 90, 82), k))
        if r.random() < 0.4:  # bigger chunk with a shadowed side
            put(cx, cy, x + 1, y, shade((96, 90, 82), k * 0.9))
            put(cx, cy, x, y + 1, (20, 18, 16, 150))
            put(cx, cy, x + 1, y + 1, (20, 18, 16, 110))
    for _ in range(count * 2):  # dust
        x = clamp8(7.5 + r.gauss(0, spread * 1.3)) % CELL
        y = clamp8(7.5 + r.gauss(0, spread * 1.3)) % CELL
        if img[cy * CELL + y][cx * CELL + x][3] == 0:
            put(cx, cy, x, y, (110, 102, 90, 70))


def trash(cx, cy, seed):
    r = random.Random(seed)
    # Dirty, crumpled paper scraps with a little shadow.
    for px, py, w, h, c in [(3, 4, 3, 2, (112, 108, 96)), (9, 10, 2, 2, (98, 92, 80)), (11, 4, 2, 1, (104, 100, 90))]:
        for y in range(py, py + h):
            for x in range(px, px + w):
                put(cx, cy, x, y, shade(c, r.uniform(0.85, 1.05)))
        for x in range(px, px + w):
            put(cx, cy, x, py + h, (14, 12, 10, 90))
    for x, y in [(6, 11), (12, 8)]:  # cigarette butts
        put(cx, cy, x, y, (128, 120, 104, 255))
        put(cx, cy, x + 1, y, (104, 76, 52, 255))
    for _ in range(10):  # ash and grit
        put(cx, cy, r.randrange(1, 15), r.randrange(1, 15), (40, 38, 36, 120))


def disc(cx, cy, r, fill, outline, ox=7.5, oy=7.5):
    for y in range(CELL):
        for x in range(CELL):
            d = ((x - ox) ** 2 + (y - oy) ** 2) ** 0.5
            if d <= r - 1:
                put(cx, cy, x, y, fill)
            elif d <= r:
                put(cx, cy, x, y, outline)


def character(cx, cy, body, dark, gun, kind="rifle"):
    disc(cx, cy, 5.5, body, dark)
    if kind == "pistol":  # short, held out in both hands
        for x in range(10, 14):
            put(cx, cy, x, 7, gun)
            put(cx, cy, x, 8, gun)
        put(cx, cy, 13, 7, dark)
        put(cx, cy, 13, 8, dark)
    elif kind == "smg":  # stubby receiver, short barrel, magazine in the grip
        for x in range(9, 14):
            put(cx, cy, x, 7, gun)
            put(cx, cy, x, 8, gun)
        put(cx, cy, 14, 7, dark)  # barrel stub
        put(cx, cy, 11, 9, gun)   # magazine
        put(cx, cy, 11, 10, gun)
    elif kind == "shotgun":  # long dark barrel over a wooden pump
        for x in range(9, 16):
            put(cx, cy, x, 7, gun)
            put(cx, cy, x, 8, gun)
        for x in range(11, 14):
            put(cx, cy, x, 8, (112, 74, 44, 255))
        put(cx, cy, 15, 7, (16, 16, 16, 255))
    else:
        for x in range(9, 15):  # gun barrel pointing +X
            put(cx, cy, x, 7, gun)
            put(cx, cy, x, 8, gun)
        put(cx, cy, 15, 7, dark)
        put(cx, cy, 15, 8, dark)
    put(cx, cy, 9, 6, (255, 255, 255, 255))  # eyes, facing +X
    put(cx, cy, 9, 9, (255, 255, 255, 255))


def bullet(cx, cy, core, glow):
    for x in range(5, 11):
        for y in range(7, 9):
            put(cx, cy, x, y, core)
    for x in range(4, 12):
        put(cx, cy, x, 6, glow)
        put(cx, cy, x, 9, glow)
    put(cx, cy, 11, 7, glow)
    put(cx, cy, 11, 8, glow)


# Row 0: ground and wall tiles (Tiled local ids 0..7).
concrete(0, 0, 11)                     # 0 concrete
concrete(1, 0, 12, stain=0.12)         # 1 concrete, grimier
wall(2, 0, 21)                         # 2 wall
wall(3, 0, 22, cracked=True)           # 3 wall, cracked
concrete(4, 0, 13)                     # 4 concrete, cracked
crack(4, 0, [(0, 9), (3, 8), (5, 10), (8, 9), (11, 6), (15, 5)])
crack(4, 0, [(8, 9), (9, 13), (8, 15)])
concrete(5, 0, 14, stain=0.35)         # 5 concrete, oil-stained
drain(6, 0, 15)                        # 6 drain grate
indoor_tiles(7, 0, 16, broken=False)   # 7 indoor tiles
indoor_tiles(7, 1, 17, broken=True)    # 15 indoor tiles, broken
# Row 4: shadows cast by walls (local ids 32..35) and decor (36..39).
shadow(0, 4, north=True, west=False)
shadow(1, 4, north=False, west=True)
shadow(2, 4, north=True, west=True)
shadow(3, 4, north=False, west=False, corner=True)
crack(4, 4, [(1, 3), (4, 5), (6, 5), (9, 8), (10, 12), (13, 14)], alpha=120)   # 36 crack
crack(5, 4, [(14, 2), (11, 4), (10, 7), (6, 9), (2, 9)], alpha=120)            # 37 crack
crack(5, 4, [(10, 7), (12, 11)], alpha=120)
rubble(6, 4, 41, 7, 2.5)               # 38 rubble, scattered
rubble(7, 4, 42, 16, 2.0)              # 39 rubble pile
# Row 5: decor (local ids 40..45) and extra wall variants (46, 47).
splotch(0, 5, 51, (16, 14, 12), 6.5, 150)                 # 40 oil stain
trash(1, 5, 52)                                           # 41 trash
splotch(2, 5, 53, (12, 10, 8), 6.0, 170, wobble=0.5)      # 42 scorch
rubble(2, 5, 54, 4, 2.0)
splotch(3, 5, 55, (58, 14, 12), 4.5, 130, ox=8, oy=6)     # 43 old dried blood
splotch(3, 5, 56, (58, 14, 12), 1.6, 120, ox=12, oy=11)
splotch(4, 5, 57, (52, 44, 32), 7.0, 90, wobble=0.6)      # 44 dirt
splotch(5, 5, 58, (24, 30, 34), 5.5, 120, wobble=0.4)     # 45 puddle
for x, y in [(6, 6), (7, 6), (5, 7)]:
    put(5, 5, x, y, (120, 130, 136, 90))  # sky glint on the water
wall(6, 5, 23)                            # 46 wall
wall(7, 5, 24, patched=True)              # 47 wall, patched

# Bullet hole decal for walls, 3x3 at (32, 48).
for (x, y), c in {(1, 1): (12, 10, 9, 255), (0, 1): (40, 36, 34, 230), (2, 1): (40, 36, 34, 230),
                  (1, 0): (40, 36, 34, 230), (1, 2): (40, 36, 34, 230), (2, 0): (130, 120, 108, 160),
                  (0, 2): (30, 27, 25, 140)}.items():
    img[48 + y][32 + x] = c

character(0, 1, (84, 118, 150, 255), (30, 46, 62, 255), (150, 150, 150, 255))
character(1, 1, (168, 62, 52, 255), (70, 22, 20, 255), (70, 70, 70, 255))
# Row 6: the player with the other guns (sprites::kPlayerByWeapon).
for cx in (0, 1):
    assert all(img[96 + y][cx * CELL + x][3] == 0 for y in range(CELL) for x in range(CELL)), "row 6 is taken"
character(0, 6, (84, 118, 150, 255), (30, 46, 62, 255), (40, 40, 42, 255), kind="pistol")
character(1, 6, (84, 118, 150, 255), (30, 46, 62, 255), (58, 58, 60, 255), kind="shotgun")
# Enemy variants (sprites::kEnemyByType).
for cx in (2, 3):
    assert all(img[96 + y][cx * CELL + x][3] == 0 for y in range(CELL) for x in range(CELL)), "row 6 is taken"
# Heavy: bulky, dark olive armour with lighter plates, rifle.
character(2, 6, (78, 84, 58, 255), (30, 32, 22, 255), (60, 60, 60, 255))
disc(2, 6, 6.5, (78, 84, 58, 255), (30, 32, 22, 255))
for x in range(9, 15):
    put(2, 6, x, 7, (60, 60, 60, 255))
    put(2, 6, x, 8, (60, 60, 60, 255))
put(2, 6, 15, 7, (30, 32, 22, 255))
put(2, 6, 15, 8, (30, 32, 22, 255))
for x, y in [(4, 4), (5, 4), (4, 5), (4, 10), (5, 11), (4, 11), (6, 7), (6, 8)]:  # armour plates
    put(2, 6, x, y, (120, 126, 92, 255))
for x, y in [(9, 5), (9, 6), (9, 9), (9, 10)]:  # visor slit
    put(2, 6, x, y, (220, 200, 120, 255))
# Shotgunner: dark red with a brown vest and a pump shotgun.
character(3, 6, (128, 46, 40, 255), (56, 18, 16, 255), (50, 50, 52, 255), kind="shotgun")
for x, y in [(5, 5), (6, 5), (5, 10), (6, 10), (5, 6), (5, 9)]:
    put(3, 6, x, y, (96, 70, 40, 255))
# Gunman: tan jacket, dark jeans-blue shadow, pistol.
assert all(img[96 + y][4 * CELL + x][3] == 0 for y in range(CELL) for x in range(CELL)), "row 6 is taken"
character(4, 6, (150, 122, 78, 255), (58, 44, 28, 255), (40, 40, 42, 255), kind="pistol")
for x, y in [(6, 6), (6, 9), (7, 7), (7, 8)]:  # dark shirt under the open jacket
    put(4, 6, x, y, (52, 58, 70, 255))
# Player with the Uzi, and the thug: dark grey tracksuit with white stripes, Uzi.
for cx in (5, 6):
    assert all(img[96 + y][cx * CELL + x][3] == 0 for y in range(CELL) for x in range(CELL)), "row 6 is taken"
character(5, 6, (84, 118, 150, 255), (30, 46, 62, 255), (46, 46, 48, 255), kind="smg")
character(6, 6, (70, 72, 80, 255), (26, 26, 32, 255), (46, 46, 48, 255), kind="smg")
for x, y in [(5, 3), (6, 3), (5, 12), (6, 12), (4, 4), (4, 11)]:  # tracksuit stripes over the shoulders
    put(6, 6, x, y, (210, 210, 214, 255))
bullet(2, 1, (255, 240, 150, 255), (255, 170, 40, 160))
bullet(3, 1, (255, 150, 220, 255), (220, 40, 140, 160))
W = (255, 255, 255, 255)
for i in (2, 3, 4, 10, 11, 12):  # crosshair
    put(4, 1, i, 7, W)
    put(4, 1, 7, i, W)
put(4, 1, 7, 7, W)
disc(5, 1, 4.5, (255, 250, 200, 255), (255, 180, 60, 200))  # muzzle flash
for y in range(CELL):
    for x in range(CELL):
        put(7, 7, x, y, W)

# Rusher: spiky orange melee enemy, no gun.
disc(6, 1, 5.0, (196, 118, 50, 255), (96, 52, 16, 255))
for x, y in [(2, 7), (2, 8), (7, 2), (8, 2), (7, 13), (8, 13), (4, 4), (11, 4), (4, 11), (11, 11)]:
    put(6, 1, x, y, (96, 52, 16, 255))
for x, y in [(12, 7), (12, 8), (13, 7), (13, 8)]:  # snout facing +X
    put(6, 1, x, y, (255, 220, 120, 255))
put(6, 1, 10, 5, (255, 255, 255, 255))
put(6, 1, 10, 10, (255, 255, 255, 255))


def pix(x, y, c):
    img[y][x] = c


FONT = {
    " ": "... ... ... ... ...", "!": ".#. .#. .#. ... .#.", '"': "#.# #.# ... ... ...",
    "#": "#.# ### #.# ### #.#", "$": ".## ##. .#. .## ##.", "%": "#.. ..# .#. #.. ..#",
    "&": ".#. #.# .#. #.# .##", "'": ".#. .#. ... ... ...", "(": "..# .#. .#. .#. ..#",
    ")": "#.. .#. .#. .#. #..", "*": "... #.# .#. #.# ...", "+": "... .#. ### .#. ...",
    ",": "... ... ... .#. #..", "-": "... ... ### ... ...", ".": "... ... ... ... .#.",
    "/": "..# ..# .#. #.. #..", "0": "### #.# #.# #.# ###", "1": ".#. ##. .#. .#. ###",
    "2": "### ..# ### #.. ###", "3": "### ..# .## ..# ###", "4": "#.# #.# ### ..# ..#",
    "5": "### #.. ### ..# ###", "6": "### #.. ### #.# ###", "7": "### ..# .#. .#. .#.",
    "8": "### #.# ### #.# ###", "9": "### #.# ### ..# ###", ":": "... .#. ... .#. ...",
    ";": "... .#. ... .#. #..", "<": "..# .#. #.. .#. ..#", "=": "... ### ... ### ...",
    ">": "#.. .#. ..# .#. #..", "?": "### ..# .## ... .#.", "@": "### #.# #.# #.. .##",
    "A": ".#. #.# ### #.# #.#", "B": "##. #.# ##. #.# ##.", "C": ".## #.. #.. #.. .##",
    "D": "##. #.# #.# #.# ##.", "E": "### #.. ##. #.. ###", "F": "### #.. ##. #.. #..",
    "G": ".## #.. #.# #.# .##", "H": "#.# #.# ### #.# #.#", "I": "### .#. .#. .#. ###",
    "J": "..# ..# ..# #.# .#.", "K": "#.# #.# ##. #.# #.#", "L": "#.. #.. #.. #.. ###",
    "M": "#.# ### ### #.# #.#", "N": "##. #.# #.# #.# #.#", "O": ".#. #.# #.# #.# .#.",
    "P": "##. #.# ##. #.. #..", "Q": ".#. #.# #.# ##. .##", "R": "##. #.# ##. #.# #.#",
    "S": ".## #.. .#. ..# ##.", "T": "### .#. .#. .#. .#.", "U": "#.# #.# #.# #.# ###",
    "V": "#.# #.# #.# #.# .#.", "W": "#.# #.# ### ### #.#", "X": "#.# #.# .#. #.# #.#",
    "Y": "#.# #.# .#. .#. .#.", "Z": "### ..# .#. #.. ###", "[": "##. #.. #.. #.. ##.",
    "\\": "#.. #.. .#. ..# ..#", "]": ".## ..# ..# ..# .##", "^": ".#. #.# ... ... ...",
    "_": "... ... ... ... ###",
}
assert len(FONT) == 64, len(FONT)
for ch, rows in FONT.items():
    i = ord(ch) - 32
    ox, oy = (i % 32) * 4, 32 + (i // 32) * 6
    for y, row in enumerate(rows.split()):
        for x, bit in enumerate(row):
            if bit == "#":
                pix(ox + x, oy + y, W)

HEART = [".##.##.", "#######", "#######", ".#####.", "..###..", "...#..."]
for y, row in enumerate(HEART):
    for x, bit in enumerate(row):
        if bit == "#":
            hi = (x, y) in ((1, 1), (1, 2), (2, 1))
            pix(x, 48 + y, (255, 190, 190, 255) if hi else (220, 40, 60, 255))
            edge = (y == 0 or row[x - 1:x] in ("", ".") or row[x + 1:x + 2] in ("", ".")
                    or HEART[y + 1:y + 2] == [] or HEART[y + 1][x] == "."
                    or HEART[y - 1][x] == "." if y > 0 else True)
            pix(8 + x, 48 + y, (110, 100, 120, 255) if edge else (40, 36, 48, 200))
for y in range(4):
    for x in range(2):
        pix(16 + x, 48 + y, (255, 220, 90, 255) if y else (255, 250, 210, 255))
        pix(19 + x, 48 + y, (80, 76, 90, 255))
for y in range(5):
    for x in range(5):
        d = ((x - 2) ** 2 + (y - 2) ** 2) ** 0.5
        if d <= 2.3:
            pix(24 + x, 48 + y, (255, 255, 255, 255 if d < 1.5 else 150))


def write_png(path, pixels):
    raw = b"".join(b"\x00" + bytes(c for px in row for c in px) for row in pixels)

    def chunk(tag, data):
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)

    png = b"\x89PNG\r\n\x1a\n"
    png += chunk(b"IHDR", struct.pack(">IIBBBBB", SIZE, SIZE, 8, 6, 0, 0, 0))
    png += chunk(b"IDAT", zlib.compress(raw, 9))
    png += chunk(b"IEND", b"")
    path.write_bytes(png)


# Row 7: map pickups, drawn as seen from above lying on the floor (dark outline so
# they read on any tile). Cell 2 is free (all guns share the crate in cell 0).
for cx in range(7):
    assert all(img[112 + y][cx * CELL + x][3] == 0 for y in range(CELL) for x in range(CELL)), "row 7 is taken"


def box(cx, cy, x0, y0, x1, y1, fill, outline=(14, 14, 14, 255)):
    for y in range(y0 - 1, y1 + 2):
        for x in range(x0 - 1, x1 + 2):
            inside = x0 <= x <= x1 and y0 <= y <= y1
            put(cx, cy, x, y, fill if inside else outline)


def outline_cell(cx, cy, c=(14, 14, 14, 255)):
    """Dark 1 px outline around every opaque pixel of the cell."""
    solid = {(x, y) for y in range(CELL) for x in range(CELL) if img[cy * CELL + y][cx * CELL + x][3] > 0}
    for x, y in list(solid):
        for dx, dy in ((1, 0), (-1, 0), (0, 1), (0, -1)):
            if (x + dx, y + dy) not in solid:
                put(cx, cy, x + dx, y + dy, c)


# Weapon crate (every gun pickup; the world label says which): long wooden
# case with plank seams, two steel bands, rope handles and a stencil.
CRATE = (126, 90, 52, 255)
CRATE_HI = (156, 116, 70, 255)
CRATE_SEAM = (88, 60, 34, 255)
BAND = (70, 72, 74, 255)
box(0, 7, 2, 4, 13, 11, CRATE)
for x in range(2, 14):
    put(0, 7, x, 4, CRATE_HI)
    put(0, 7, x, 7, CRATE_SEAM)  # plank seams
    put(0, 7, x, 9, CRATE_SEAM)
for y in range(4, 12):
    put(0, 7, 4, y, BAND)
    put(0, 7, 11, y, BAND)
for x in range(6, 10):  # stencil
    put(0, 7, x, 6, (40, 34, 26, 255))
put(0, 7, 1, 7, (196, 178, 132, 255))  # rope handles
put(0, 7, 1, 8, (196, 178, 132, 255))
put(0, 7, 14, 7, (196, 178, 132, 255))
put(0, 7, 14, 8, (196, 178, 132, 255))
# Armor vest: an olive plate carrier lying flat, seen from above. Shoulder straps
# around the neck opening, the front plate's outline, MOLLE webbing rows and a
# coyote cummerbund at the sides.
VEST = (74, 82, 56, 255)
VEST_HI = (98, 108, 74, 255)
VEST_DARK = (50, 56, 38, 255)
COYOTE = (140, 118, 82, 255)
for y in range(2, 4):  # shoulder straps
    for x in list(range(4, 6)) + list(range(10, 12)):
        put(1, 7, x, y, VEST_HI)
for y in range(4, 14):
    for x in range(3, 13):
        if y < 6 and 6 <= x <= 9:
            continue  # neck opening
        put(1, 7, x, y, VEST)
for y in range(8, 13):  # cummerbund
    put(1, 7, 2, y, COYOTE)
    put(1, 7, 13, y, COYOTE)
for x in range(5, 11):  # plate outline
    put(1, 7, x, 6, VEST_HI)
    put(1, 7, x, 12, VEST_DARK)
for y in range(6, 13):
    put(1, 7, 5, y, VEST_HI)
    put(1, 7, 10, y, VEST_DARK)
for y in (8, 10):  # MOLLE webbing
    for x in range(6, 10):
        put(1, 7, x, y, VEST_DARK)
outline_cell(1, 7)
# 5.56 ammo can: olive steel with a lid seam, latch and yellow stencil.
box(3, 7, 3, 5, 12, 10, (78, 88, 52, 255))
for x in range(3, 13):
    put(3, 7, x, 5, (104, 116, 70, 255))
for x in range(5, 9):
    put(3, 7, x, 8, (200, 180, 70, 255))
put(3, 7, 11, 7, (40, 44, 30, 255))
put(3, 7, 11, 8, (40, 44, 30, 255))
# 9 mm box: small cardboard box with a blue band.
box(4, 7, 5, 6, 11, 10, (176, 146, 98, 255))
for y in range(6, 11):
    put(4, 7, 8, y, (60, 84, 150, 255))
for x in range(5, 12):
    put(4, 7, x, 6, (198, 170, 120, 255))
# 12 ga box: red box, open, brass shell heads showing.
box(5, 7, 4, 5, 11, 10, (150, 32, 28, 255))
for y in (6, 8):
    for x in range(5, 11, 2):
        put(5, 7, x, y, (214, 176, 80, 255))
        put(5, 7, x + 1, y, (120, 92, 40, 255))
# Medkit: white case, red cross, grey handle.
box(6, 7, 3, 5, 12, 11, (226, 226, 220, 255))
for i in range(-2, 3):
    put(6, 7, 7 + i, 8, (196, 30, 30, 255))
    put(6, 7, 8 + i, 8, (196, 30, 30, 255))
    put(6, 7, 7, 8 + i, (196, 30, 30, 255))
    put(6, 7, 8, 8 + i, (196, 30, 30, 255))
for x in range(6, 10):
    put(6, 7, x, 4, (110, 110, 110, 255))
put(6, 7, 6, 3, (14, 14, 14, 255))
put(6, 7, 9, 3, (14, 14, 14, 255))

out = Path(sys.argv[1]) if len(sys.argv) > 1 else Path(__file__).resolve().parent.parent / "assets/sprites/atlas.png"
out.parent.mkdir(parents=True, exist_ok=True)
write_png(out, img)
print(f"wrote {out}")
