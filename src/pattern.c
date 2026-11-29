/*
 * STDL - Planar Display Library for Atari ST
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * STDL_MakePattern: a 4x4 pattern's plane words and mask, for the
 * patterned polygons (polypat.c) and the sprite shapes (spriteshape.c).
 * An object of its own, so a program drawing shapes and no patterned
 * polygon links none of the polygons' 9K.
 */

#include "stdl_internal.h"

void STDL_MakePattern(STDL_Pattern *p, uint8_t col0, uint8_t col1,
                      uint16_t bits, int transparent)
{
    int r, k;

    if (p == NULL) {
        return;
    }
    for (r = 0; r < 4; r++) {
        /* the row's four pixels, repeated across the group: pixel x
         * is bit 15 - (x & 15), and x & 3 picks the nibble's bit */
        const unsigned nib = (bits >> (12 - 4 * r)) & 0xFu;
        const uint16_t w = (uint16_t)(nib | nib << 4 | nib << 8
                                      | nib << 12);

        for (k = 0; k < 4; k++) {
            uint16_t v = 0;

            if ((col0 >> k) & 1) {
                v |= (uint16_t)~w;
            }
            if (!transparent && ((col1 >> k) & 1)) {
                v |= w;
            }
            p->planes[r][k] = v;
        }
        p->mask[r] = transparent ? w : 0;
    }
}
