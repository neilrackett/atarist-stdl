/*
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
/*
 * STDL_BlitSpriteShape against a model drawn a pixel at a time: each of
 * the sprite's opaque pixels inside the clip set to the pattern's
 * colour for its place on the surface, or left alone where the pattern
 * is transparent. Pre-shifted and unshifted sprites at every phase,
 * several sizes and frames, solid and dithered and transparent
 * patterns, random clips, masked destinations (whose drawn pixels
 * become opaque) and plane budgets 4 and 2.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdl/stdl.h>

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

static uint32_t rs = 0x9e3779b9u;
static int rnd(int n)
{
    rs ^= rs << 13;
    rs ^= rs >> 17;
    rs ^= rs << 5;
    return (int)(rs % (uint32_t)n);
}

enum { W = 112, H = 64, KEY = 0 };

int main(void)
{
    static const int sizes[4][2] = { { 16, 16 }, { 24, 9 }, { 40, 13 }, { 7, 5 } };
    int it;

    for (it = 0; it < 1500; it++) {
        const int budget = (it % 9 == 8) ? 2 : 4, colours = budget == 2 ? 4 : 16;
        const int *sz = sizes[it % 4], frames = 1 + rnd(3), frame = rnd(frames);
        const int pre = (it >> 2) & 1, masked = (it % 5) == 4;
        STDL_Surface *art, *a, *b;
        STDL_Sprite *spr;
        STDL_Pattern pat;
        uint16_t bits = (uint16_t)rnd(0x10000);
        uint8_t c0 = (uint8_t)rnd(colours), c1 = (uint8_t)rnd(colours);
        int transparent = rnd(2), x, y, px, py, k;

        STDL_SetPlaneBudget(budget);
        art = STDL_CreateSurface(sz[0] * frames, sz[1]);
        for (py = 0; py < sz[1]; py++) {
            for (px = 0; px < sz[0] * frames; px++) {
                STDL_PutPixel(art, px, py,
                              (uint8_t)(rnd(3) ? rnd(colours) : KEY));
            }
        }
        STDL_SetColourKey(art, 1, KEY);
        spr = STDL_SpriteFromSurface(art, sz[0], pre ? STDL_PRESHIFT : 0);
        CHECK(spr != NULL, "%d: no sprite", it);
        if (spr == NULL) {
            continue;
        }
        STDL_MakePattern(&pat, c0, c1, bits, transparent);
        a = STDL_CreateSurface(W, H);
        b = STDL_CreateSurface(W, H);
        for (k = 0; k < a->stride * a->h; k++) {
            a->pixels[k] = (uint8_t)rnd(256);
        }
        if (budget == 2) {
            /* at budget 2 a surface holds no colour above 3 */
            for (k = 0; k < a->stride * a->h; k += 8) {
                memset(a->pixels + k + 4, 0, 4);
            }
        }
        memcpy(b->pixels, a->pixels, (size_t)(a->stride * a->h));
        if (masked) {
            STDL_SetColourKey(a, 1, (uint8_t)rnd(colours));
            STDL_SetColourKey(b, 1, a->colourkey);
        }
        if (rnd(3) == 0) {
            STDL_Rect clip;

            clip.x = (int16_t)rnd(W / 2);
            clip.y = (int16_t)rnd(H / 2);
            clip.w = (uint16_t)(1 + rnd(W - clip.x));
            clip.h = (uint16_t)(1 + rnd(H - clip.y));
            STDL_SetClipRect(a, &clip);
            STDL_SetClipRect(b, &clip);
        }
        x = rnd(W + 2 * sz[0]) - sz[0];
        y = rnd(H + 2 * sz[1]) - sz[1];
        STDL_BlitSpriteShape(spr, frame, a, x, y, &pat);
        /* the model */
        for (py = 0; py < sz[1]; py++) {
            for (px = 0; px < sz[0]; px++) {
                const int dx = x + px, dy = y + py;
                const int pbit = (bits >> (15 - ((dy & 3) * 4 + (dx & 3)))) & 1;

                if (STDL_GetPixel(art, frame * sz[0] + px, py) == KEY) {
                    continue;
                }
                if (dx < b->clip.x || dx >= b->clip.x + b->clip.w
                    || dy < b->clip.y || dy >= b->clip.y + b->clip.h) {
                    continue;
                }
                if (pbit && transparent) {
                    continue;
                }
                STDL_PutPixel(b, dx, dy, pbit ? c1 : c0);
            }
        }
        CHECK(memcmp(a->pixels, b->pixels, (size_t)(a->stride * a->h)) == 0,
              "%d: pixels differ (%dx%d pre %d at %d,%d budget %d)", it,
              sz[0], sz[1], pre, x, y, budget);
        if (masked) {
            CHECK(memcmp(a->mask, b->mask, (size_t)(a->maskstride * a->h)) == 0,
                  "%d: masks differ", it);
        }
        STDL_FreeSprite(spr);
        STDL_FreeSurface(art);
        STDL_FreeSurface(a);
        STDL_FreeSurface(b);
        STDL_SetPlaneBudget(4);
    }
    printf("test_spriteshape: %s (%d failures)\n", failures ? "FAIL" : "ok", failures);
    return failures != 0;
}
