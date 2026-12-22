#!/usr/bin/env python3
"""Generates assets/sprites/atlas.png: placeholder 16x16 pixel art.

Pure standard library (zlib + struct), deterministic output.
Layout (cell = 16x16 px, atlas = 128x128):
  row 0: floor A, floor B, wall, wall (cracked)
  row 1: player, enemy, bullet, enemy bullet, crosshair, muzzle flash
  row 1 cont.: rusher (6,1)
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


def floor(cx, cy, base):
    for y in range(CELL):
        for x in range(CELL):
            n = rng.randint(-6, 6)
            r, g, b = (max(0, min(255, v + n)) for v in base)
            put(cx, cy, x, y, (r, g, b, 255))
    # subtle tile seam
    for i in range(CELL):
        put(cx, cy, i, 0, tuple(max(0, v - 10) for v in base) + (255,))
        put(cx, cy, 0, i, tuple(max(0, v - 10) for v in base) + (255,))


def wall(cx, cy, cracked):
    mortar = (52, 48, 60, 255)
    for y in range(CELL):
        for x in range(CELL):
            row = y // 4
            off = 4 if row % 2 else 0
            edge = (y % 4 == 3) or ((x + off) % 8 == 7)
            if edge:
                c = mortar
            else:
                n = rng.randint(-8, 8)
                c = (118 + n, 96 + n, 104 + n, 255)
            put(cx, cy, x, y, c)
    for x in range(CELL):  # top highlight
        put(cx, cy, x, 0, (160, 140, 150, 255))
    if cracked:
        for x, y in [(5, 2), (6, 3), (6, 4), (7, 5), (8, 6), (8, 7), (9, 8)]:
            put(cx, cy, x, y, mortar)


def disc(cx, cy, r, fill, outline, ox=7.5, oy=7.5):
    for y in range(CELL):
        for x in range(CELL):
            d = ((x - ox) ** 2 + (y - oy) ** 2) ** 0.5
            if d <= r - 1:
                put(cx, cy, x, y, fill)
            elif d <= r:
                put(cx, cy, x, y, outline)


def character(cx, cy, body, dark, gun):
    disc(cx, cy, 5.5, body, dark)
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


floor(0, 0, (58, 62, 70))
floor(1, 0, (54, 58, 66))
wall(2, 0, False)
wall(3, 0, True)
character(0, 1, (70, 140, 220, 255), (30, 60, 110, 255), (200, 200, 210, 255))
character(1, 1, (210, 70, 70, 255), (100, 25, 30, 255), (90, 90, 90, 255))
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
disc(6, 1, 5.0, (240, 140, 40, 255), (120, 60, 10, 255))
for x, y in [(2, 7), (2, 8), (7, 2), (8, 2), (7, 13), (8, 13), (4, 4), (11, 4), (4, 11), (11, 11)]:
    put(6, 1, x, y, (120, 60, 10, 255))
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


out = Path(sys.argv[1]) if len(sys.argv) > 1 else Path(__file__).resolve().parent.parent / "assets/sprites/atlas.png"
out.parent.mkdir(parents=True, exist_ok=True)
write_png(out, img)
print(f"wrote {out}")
