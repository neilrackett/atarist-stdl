/*
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
/*
 * STDL_BlitRects against STDL_BlitSurface called once an entry, in the
 * same order, byte for byte, pixels and masks: entries of whole groups
 * inside both surfaces (the direct route) and ones off the groups,
 * across or beyond the edges and the clip, or empty (handed to
 * STDL_BlitSurface); random clip rectangles; and the cases asked once
 * for the whole list - a keyed source, a masked destination, origins,
 * a plane budget of 2, one surface onto itself, and two surfaces
 * borrowed over one block, whose copies meet.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "stdl_internal.h"

static int failures;

#define CHECK(cond, ...) do { \
    if (!(cond)) { \
        if (failures++ < 10) { \
            printf("FAIL %s:%d: ", __FILE__, __LINE__); \
            printf(__VA_ARGS__); \
            printf("\n"); \
        } \
    } \
} while (0)

static uint32_t rs = 0x2468aceu;
static int rnd(int n)
{
    rs ^= rs << 13;
    rs ^= rs >> 17;
    rs ^= rs << 5;
    return (int)(rs % (uint32_t)n);
}

enum { W = 160, H = 96, BLOCK = W / 2 * H * 2 };

static void scribble(STDL_Surface *s)
{
    int k;

    for (k = 0; k < s->stride * s->h; k++) {
        s->pixels[k] = (uint8_t)rnd(256);
    }
}

/* an entry: whole groups and inside most of the time, so that the
 * direct route is taken, and anything at all otherwise */
static void entry(STDL_RectAt *a, int sw, int sh, int dw, int dh)
{
    if (rnd(4)) {
        a->w = (uint16_t)(16 * (1 + rnd(sw / 16 > 6 ? 6 : sw / 16)));
        a->h = (uint16_t)(1 + rnd(sh));
        a->sx = (int16_t)(16 * rnd((sw - a->w) / 16 + 1));
        a->sy = (int16_t)rnd(sh - a->h + 1);
        a->x = (int16_t)(16 * rnd(dw / 16 + 1) - (rnd(8) ? 0 : 16));
        a->y = (int16_t)(rnd(dh + 8) - 4);
    } else {
        a->w = (uint16_t)rnd(80);
        a->h = (uint16_t)rnd(40);
        a->sx = (int16_t)(rnd(sw + 32) - 16);
        a->sy = (int16_t)(rnd(sh + 16) - 8);
        a->x = (int16_t)(rnd(dw + 32) - 16);
        a->y = (int16_t)(rnd(dh + 16) - 8);
    }
}

/* the list through STDL_BlitRects onto b, and an entry at a time
 * through STDL_BlitSurface onto c, then b and c compared */
static void compare(STDL_Surface *src, STDL_Surface *b, STDL_Surface *c,
                    STDL_Surface *src_c, const STDL_RectAt *at, int n,
                    const char *what, int it)
{
    int k;

    CHECK(STDL_BlitRects(src, at, n, b) == 0, "%s %d: returned -1", what, it);
    for (k = 0; k < n; k++) {
        STDL_Rect sr, dr;

        sr.x = at[k].sx;
        sr.y = at[k].sy;
        sr.w = at[k].w;
        sr.h = at[k].h;
        dr.x = at[k].x;
        dr.y = at[k].y;
        STDL_BlitSurface(src_c, &sr, c, &dr);
    }
    CHECK(memcmp(b->pixels, c->pixels, (size_t)(b->stride * b->h)) == 0,
          "%s %d: pixels differ", what, it);
    if (b->mask != NULL) {
        CHECK(memcmp(b->mask, c->mask, (size_t)(b->maskstride * b->h)) == 0,
              "%s %d: masks differ", what, it);
    }
}

static void copy_surface(STDL_Surface *to, const STDL_Surface *from)
{
    memcpy(to->pixels, from->pixels, (size_t)(from->stride * from->h));
    if (from->mask != NULL && to->mask != NULL) {
        memcpy(to->mask, from->mask, (size_t)(from->maskstride * from->h));
    }
}

int main(void)
{
    int it;

    for (it = 0; it < 600; it++) {
        const int kind = it % 6, budget = (it % 12 == 11) ? 2 : 4;
        STDL_RectAt at[40];
        const int n = rnd(40);
        STDL_Surface *src = STDL_CreateSurface(W, H);
        STDL_Surface *b = STDL_CreateSurface(W, H);
        STDL_Surface *c = STDL_CreateSurface(W, H);
        STDL_Rect clip;
        int k;

        STDL_SetPlaneBudget(budget);
        scribble(src);
        scribble(b);
        if (budget == 2) {
            STDL_FillRect(src, NULL, (uint8_t)rnd(4));
            STDL_FillRect(b, NULL, (uint8_t)rnd(4));
            for (k = 0; k < 30; k++) {
                STDL_Rect r = { (int16_t)rnd(W), (int16_t)rnd(H), 20, 9 };
                STDL_FillRect(src, &r, (uint8_t)rnd(4));
            }
        }
        if (kind == 1) {
            STDL_SetColourKey(src, 1, (uint8_t)rnd(budget == 2 ? 4 : 16));
        } else if (kind == 2) {
            STDL_CreateMask(b, 0);
            STDL_CreateMask(c, 0);
        } else if (kind == 3) {
            STDL_SetSurfaceOrigin(src, rnd(40) - 20, rnd(20) - 10);
            STDL_SetSurfaceOrigin(b, rnd(40) - 20, rnd(20) - 10);
            STDL_SetSurfaceOrigin(c, b->org_x, b->org_y);
        }
        copy_surface(c, b);
        clip.x = (int16_t)rnd(W / 2);
        clip.y = (int16_t)rnd(H / 2);
        clip.w = (uint16_t)(rnd(W - clip.x) + 1);
        clip.h = (uint16_t)(rnd(H - clip.y) + 1);
        if (rnd(3) == 0) {
            STDL_SetClipRect(b, &clip);
            STDL_SetClipRect(c, &clip);
        }
        for (k = 0; k < n; k++) {
            entry(&at[k], W, H, W, H);
        }
        if (kind == 4) {
            /* one surface onto itself: its copy as the other's source */
            STDL_Surface *src_c = c;

            copy_surface(c, b);
            compare(b, b, c, src_c, at, n, "itself", it);
        } else if (kind == 5) {
            /* two surfaces borrowed over one block, 8 rows apart, and
             * the same pair over a copy of it: each block with a group
             * of slack either side, which a shifted blit reads */
            uint8_t *mem = malloc(BLOCK + 32), *mem2 = malloc(BLOCK + 32);
            uint8_t *blk = mem + 16, *blk2 = mem2 + 16;
            STDL_Surface *s1, *d1, *s2, *d2;

            for (k = 0; k < BLOCK + 32; k++) {
                mem[k] = (uint8_t)rnd(256);
            }
            memcpy(mem2, mem, BLOCK + 32);
            s1 = STDL_CreateSurfaceFrom(blk, W, H, W / 2, NULL, 0);
            d1 = STDL_CreateSurfaceFrom(blk + 8 * (W / 2), W, H, W / 2, NULL, 0);
            s2 = STDL_CreateSurfaceFrom(blk2, W, H, W / 2, NULL, 0);
            d2 = STDL_CreateSurfaceFrom(blk2 + 8 * (W / 2), W, H, W / 2, NULL, 0);
            CHECK(STDL_BlitRects(s1, at, n, d1) == 0, "borrowed %d: returned -1", it);
            for (k = 0; k < n; k++) {
                STDL_Rect sr = { at[k].sx, at[k].sy, at[k].w, at[k].h };
                STDL_Rect dr = { at[k].x, at[k].y, 0, 0 };

                STDL_BlitSurface(s2, &sr, d2, &dr);
            }
            CHECK(memcmp(blk, blk2, BLOCK) == 0, "borrowed %d: pixels differ", it);
            STDL_FreeSurface(s1);
            STDL_FreeSurface(d1);
            STDL_FreeSurface(s2);
            STDL_FreeSurface(d2);
            free(mem);
            free(mem2);
        } else {
            compare(src, b, c, src, at, n, "two surfaces", it);
        }
        STDL_FreeSurface(src);
        STDL_FreeSurface(b);
        STDL_FreeSurface(c);
        STDL_SetPlaneBudget(4);
    }
    {
        STDL_RectAt one = { 0, 0, 16, 16, 0, 0 };

        CHECK(STDL_BlitRects(NULL, &one, 1, NULL) == -1, "null surfaces");
    }
    printf("test_blitrects: %s (%d failures)\n", failures ? "FAIL" : "ok", failures);
    return failures != 0;
}
