#!/usr/bin/env python3
# Copyright (C) 2026 Neil Rackett
# SPDX-License-Identifier: LGPL-2.1-or-later
"""
The fonts test_fontconv.c loads: a strip of glyphs made here with
Pillow, a bank of it made by stdlconv three ways (a cell font, prop,
and prop with outline=11), and what each font must hold, worked out
here and not by stdlconv: each glyph's rows, its advance (its ink's
and outline's width and the gap, or the space for an inkless one) and
its outline (the eight pixels round the ink that are not ink).

Writes test_fontconv.dir/: FONTS.BNK, and EXPECT.BIN: cw, ch, first,
last (u8 each), then for each glyph ch rows of the ink, of the
outline (a u16 each, bit 15 the cell's left), and its advance with
outline and without (u8 each). Exits 2 without Pillow.
"""

import os
import random
import struct
import subprocess
import sys

try:
    from PIL import Image
except ImportError:
    sys.exit(2)

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "test_fontconv.dir")
CONV = os.path.join(HERE, "..", "..", "tools", "stdlconv", "stdlconv.py")
CW, CH, FIRST, N = 11, 9, 32, 20
GAP, SPACE = 2, 4

random.seed(7)
os.makedirs(OUT, exist_ok=True)
img = Image.new("P", (CW * N, CH), 0)
img.putpalette([0, 0, 0, 255, 255, 255] + [0] * 762)
ink = []
for g in range(N):
    # glyph 0 (the space) and 5 have no ink; the rest a blob that
    # leaves the cell's edge columns and rows clear for the outline
    cell = [[False] * CW for _ in range(CH)]
    if g not in (0, 5):
        w = random.randint(1, CW - 2)
        for y in range(1, CH - 1):
            for x in range(1, 1 + w):
                cell[y][x] = random.random() < 0.5
    ink.append(cell)
    for y in range(CH):
        for x in range(CW):
            if cell[y][x]:
                img.putpixel((g * CW + x, y), 1)
png = os.path.join(OUT, "font.png")
img.save(png)
subprocess.check_call([sys.executable, CONV, "bank", os.path.join(OUT, "FONTS.BNK"),
                       "font:1:%s:cell=%dx%d" % (png, CW, CH),
                       "font:2:%s:cell=%dx%d:prop:gap=%d:space=%d" % (png, CW, CH, GAP, SPACE),
                       "font:3:%s:cell=%dx%d:prop:gap=%d:space=%d:outline=11"
                       % (png, CW, CH, GAP, SPACE)])


def word(row):
    return sum(0x8000 >> x for x in range(CW) if row[x])


out = bytearray(struct.pack("BBBB", CW, CH, FIRST, FIRST + N - 1))
for cell in ink:
    ring = [[not cell[y][x] and any(
        0 <= y + dy < CH and 0 <= x + dx < CW and cell[y + dy][x + dx]
        for dy in (-1, 0, 1) for dx in (-1, 0, 1)) for x in range(CW)]
        for y in range(CH)]
    inkcols = [x for y in range(CH) for x in range(CW) if cell[y][x]]
    allcols = inkcols + [x for y in range(CH) for x in range(CW) if ring[y][x]]
    adv_out = max(allcols) + 1 + GAP if allcols else SPACE
    adv = max(inkcols) + 1 + GAP if inkcols else SPACE
    out += b"".join(struct.pack(">H", word(r)) for r in cell)
    out += b"".join(struct.pack(">H", word(r)) for r in ring)
    out += struct.pack("BB", adv_out, adv)
open(os.path.join(OUT, "EXPECT.BIN"), "wb").write(out)
