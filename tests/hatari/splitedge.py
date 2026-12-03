#!/usr/bin/env python3
# STDL - Planar Display Library for Atari ST
# Copyright (C) 2026 Neil Rackett
# SPDX-License-Identifier: LGPL-2.1-or-later
#
# Where does SPLITCHK's split fall? Reads a screenshot of its hold
# (tests/hatari/splitchk.c: greens on dark blue above the split at line
# 100, reds on orange from it down) and says, for each picture line
# near it, how many of its 320 pixels are in the upper colours and how
# many in the lower; black, which a plain ST makes of the darkest
# stripe on both sides, is neither. A clean split has no lower pixel on
# line 99 and no upper one on line 100; a handler that wrote inside
# line 100 leaves its left end in the upper colours.
#
#   tests/hatari/splitedge.py SHOT.png
#
# Hatari's screenshot of an ST Low screen with its borders: 832x552,
# the picture at (96, 58), each pixel two by two. Needs Pillow.
import sys

from PIL import Image

img = Image.open(sys.argv[1]).convert("RGB")
for line in range(96, 104):
    y = 58 + line * 2
    upper = lower = 0
    for x in range(320):
        r, g, b = img.getpixel((96 + x * 2, y))
        upper += g > r or b > r
        lower += r > g
    print("line %d: %3d upper, %3d lower" % (line, upper, lower))
