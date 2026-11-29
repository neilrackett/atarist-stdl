/*
 * STDL - Planar Display Library for Atari ST
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * STDL_BlitRects: many rectangles copied from one surface to another
 * in one call.
 *
 * A restore of what changed, or a view copied out of a ring in its
 * pieces, is many short copies between the same two surfaces, and
 * STDL_BlitSurface spends most of a short one on being a call: the
 * checks, the clip, the SDL write-back, the overlap question a
 * borrowed surface always asks, the BLiTTER's question, the masks.
 * Here what holds for the whole list is asked once - no colour key,
 * no destination mask, no origins, four planes, no BLiTTER to give
 * anything to, and two blocks that do not meet - and each entry of
 * whole groups wholly inside both surfaces and the destination's clip
 * goes straight to the row copies STDL_BlitSurface itself ends in
 * (stdl_copy_rows_groups, and the movem copy for long rows). Anything
 * else is handed to STDL_BlitSurface, so the pixels are the same
 * whichever way an entry goes.
 *
 * Its own translation unit: a program that copies one rectangle at a
 * time does not carry it.
 */

#include "stdl_internal.h"

/* Whether the blocks under two surfaces meet: one surface, or two
 * borrowed over one block */
static int blocks_meet(const STDL_Surface *a, const STDL_Surface *b)
{
    const uint8_t *a0 = a->pixels, *b0 = b->pixels;
    const uint8_t *a1 = a0 + stdl_row_off(a->h, a->stride);
    const uint8_t *b1 = b0 + stdl_row_off(b->h, b->stride);

    return a0 < b1 && b0 < a1;
}

int STDL_BlitRects(STDL_Surface *src, const STDL_RectAt *at, int count,
                   STDL_Surface *dst)
{
    int i, plain;
    int16_t cx0, cy0, cx1, cy1;

    if (src == NULL || dst == NULL || src->pixels == NULL
        || dst->pixels == NULL || (at == NULL && count > 0)) {
        STDL_SetError("null surface in blit");
        return -1;
    }
    plain = !((src->planes | dst->planes) & 8)
            && !((src->flags & STDL_SRCKEY) && src->mask != NULL)
            && dst->mask == NULL && stdl_planes == 4
            && (src->org_x | src->org_y | dst->org_x | dst->org_y) == 0
            && !stdl_blitter_active() && !blocks_meet(src, dst);
    cx0 = dst->clip.x;
    cy0 = dst->clip.y;
    cx1 = (int16_t)(dst->clip.x + dst->clip.w);
    cy1 = (int16_t)(dst->clip.y + dst->clip.h);
    for (i = 0; i < count; i++, at++) {
        const int sx = at->sx, sy = at->sy, w = at->w, h = at->h;
        const int dx = at->x, dy = at->y;

        if (plain && ((sx | dx | w) & 15) == 0 && w > 0 && h > 0
            && sx >= 0 && sy >= 0 && sx + w <= src->w && sy + h <= src->h
            && dx >= cx0 && dy >= cy0 && dx + w <= cx1 && dy + h <= cy1) {
            const int ng = w >> 4, bytes = ng << 3;
            const uint8_t *sp = src->pixels
                                + stdl_row_off(sy, src->stride) + (sx >> 1);
            uint8_t *dp = dst->pixels
                          + stdl_row_off(dy, dst->stride) + (dx >> 1);

            if (bytes <= BLIT_INLINE_MAX) {
                stdl_copy_rows_groups(dp, sp, ng, h,
                                      (int32_t)src->stride - bytes,
                                      (int32_t)dst->stride - bytes);
            } else {
                /* the blocks do not meet, so its passes hold */
                (void)stdl_copy_rows_checked(dp, sp, bytes, h,
                                             src->stride, dst->stride);
            }
        } else {
            STDL_Rect sr, dr;

            sr.x = at->sx;
            sr.y = at->sy;
            sr.w = at->w;
            sr.h = at->h;
            dr.x = at->x;
            dr.y = at->y;
            if (STDL_BlitSurface(src, &sr, dst, &dr) < 0) {
                return -1;
            }
        }
    }
    return 0;
}
