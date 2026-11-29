/*
 * STDL - Planar Display Library for Atari ST
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * STDL_BlitSpriteShape: a sprite's shape - its opaque pixels - filled
 * with a pattern rather than drawn in its own colours: a hit flash, a
 * shadow, a ghost where a building would go, a unit seen through a
 * screen door, without a recoloured copy of the art for each.
 *
 * The opaque pixels come from the sprite's mask, a group at a time,
 * shifted to x as STDL_BlitSprite's are (a pre-shifted sprite's
 * variant, or an unshifted one's two neighbouring groups), ANDed with
 * the clip's columns and with the pattern row's drawn pixels, and
 * merged into each plane the budget keeps from the pattern's words. A
 * masked destination has the drawn pixels made opaque, as a fill does.
 * CPU only, in C: an effect drawn on a few sprites a frame, so neither
 * the BLiTTER nor assembler. Its own object.
 */

#include "stdl_internal.h"

#define SPR_WORDS 5     /* words per group: mask + 4 planes */

/*
 * One row: its groups k0..k1 - 1 of output, the opaque pixels of source
 * group k shifted right by `shift` with those of group k - 1 carried in
 * (each fetched once), the edge groups' columns cut by cover0 and
 * cover1, ANDed with the pattern row's drawn pixels and merged into the
 * planes the budget keeps.
 */
STDL_PLANE_INLINE void shape_row(uint16_t *d, uint16_t *mrow,
                                 const uint16_t *src, int groups,
                                 int k0, int k1, int shift,
                                 uint16_t cover0, uint16_t cover1,
                                 uint16_t draw, uint16_t p0, uint16_t p1,
                                 uint16_t p2, uint16_t p3, const int np)
{
    uint16_t prev = 0;
    int k;

    /* the group before k0, carried into k0 when the rows are shifted */
    if (shift != 0 && k0 > 0 && k0 - 1 < groups) {
        prev = (uint16_t)~src[(k0 - 1) * SPR_WORDS];
    }
    for (k = k0; k < k1; k++, d += 4) {
        const uint16_t cur = k < groups
            ? (uint16_t)~src[k * SPR_WORDS] : 0;
        uint16_t m = shift == 0 ? cur
            : (uint16_t)((cur >> shift) | (prev << (16 - shift)));

        prev = cur;
        if (k == k0) {
            m &= cover0;
        }
        if (k == k1 - 1) {
            m &= cover1;
        }
        m &= draw;
        if (m == 0) {
            continue;
        }
        d[0] = (uint16_t)((d[0] & ~m) | (p0 & m));
        d[1] = (uint16_t)((d[1] & ~m) | (p1 & m));
        if (np > 2) {
            d[2] = (uint16_t)((d[2] & ~m) | (p2 & m));
            d[3] = (uint16_t)((d[3] & ~m) | (p3 & m));
        }
        if (mrow != NULL) {
            mrow[k - k0] &= (uint16_t)~m;
        }
    }
}

void STDL_BlitSpriteShape(STDL_Sprite *spr, int frame, STDL_Surface *dst,
                          int x, int y, const STDL_Pattern *pat)
{
    const uint16_t *fdata;
    uint32_t rowwords, idx;
    int phase, shift, ng, r, np, row0, row1, cx1, cx2, cy1, cy2, xbase;
    int k0, k1;
    uint16_t cover0 = 0xFFFFu, cover1 = 0xFFFFu;

    if (spr == NULL || dst == NULL || pat == NULL || frame < 0
        || frame >= spr->nframes) {
        return;
    }
    if ((spr->planes | dst->planes) & 8) {
        STDL_SetError("STDL_BlitSpriteShape draws on 4 planes");
        return;
    }
    phase = x & 15;
    idx = (uint32_t)frame;
    ng = spr->groups;
    shift = 0;
    if (spr->nvariants == 16) {
        idx += stdl_row_off(phase, spr->nframes);
    } else if (phase != 0) {
        ng = spr->groups + 1;       /* the shifted rows reach a group more */
        shift = phase;
    }
    fdata = spr->data + stdl_mul32x16(spr->framesize, (uint16_t)idx);
    rowwords = (uint32_t)spr->groups * SPR_WORDS;

    cx1 = dst->clip.x;
    cy1 = dst->clip.y;
    cx2 = dst->clip.x + dst->clip.w;
    cy2 = dst->clip.y + dst->clip.h;
    row0 = 0;
    row1 = spr->h;
    if (y < cy1) row0 = cy1 - y;
    if (y + row1 > cy2) row1 = cy2 - y;
    if (row0 >= row1) {
        return;
    }
    /* the output groups the clip's columns meet, and their edges */
    xbase = x - phase;
    k0 = 0;
    k1 = ng;
    while (k0 < k1 && xbase + k0 * 16 + 15 < cx1) k0++;
    while (k1 > k0 && xbase + (k1 - 1) * 16 >= cx2) k1--;
    if (k0 >= k1) {
        return;
    }
    if (xbase + k0 * 16 < cx1) {
        cover0 = (uint16_t)(0xFFFFu >> (cx1 - xbase - k0 * 16));
    }
    if (xbase + (k1 - 1) * 16 + 15 >= cx2) {
        cover1 = (uint16_t)(0xFFFFu << (xbase + k1 * 16 - cx2));
    }
    np = stdl_planes;
    if (dst->mask != NULL) {
        dst->opaque_state = 0;
    }
    for (r = row0; r < row1; r++) {
        const uint16_t *srow = fdata + stdl_row_off(r, (uint16_t)rowwords);
        const int py = y + r, pr = py & 3;
        const uint16_t draw = (uint16_t)~pat->mask[pr];
        const uint16_t p0 = pat->planes[pr][0], p1 = pat->planes[pr][1];
        const uint16_t p2 = pat->planes[pr][2], p3 = pat->planes[pr][3];
        uint16_t *d = (uint16_t *)(dst->pixels
                                   + stdl_row_off(py, dst->stride))
                    + ((xbase >> 4) + k0) * 4;
        uint16_t *mrow = dst->mask != NULL
            ? (uint16_t *)(dst->mask + stdl_row_off(py, dst->maskstride))
              + (xbase >> 4) + k0
            : NULL;

#define SHAPE_ROW(np) \
        shape_row(d, mrow, srow, spr->groups, k0, k1, shift, cover0, \
                  cover1, draw, p0, p1, p2, p3, (np))
        STDL_PLANE_DISPATCH(np, SHAPE_ROW);
#undef SHAPE_ROW
    }
}
