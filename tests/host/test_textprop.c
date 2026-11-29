/*
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
/*
 * Proportional and outlined fonts (STDL_FontEx, STDL_DrawTextEx)
 * against a model drawn a pixel at a time: each glyph's outline layer
 * in outline_col, then its glyph in the text's colour, the pen moved by
 * the glyph's advance, and a character outside the font moving it
 * nothing (or cw, in a cell font with only an outline). Random fonts,
 * text, places and clips, plane budgets 4 and 2, and STDL_TextWidthEx
 * against the model's pen.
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

static uint32_t rs = 0x13579bdu;
static int rnd(int n)
{
    rs ^= rs << 13;
    rs ^= rs >> 17;
    rs ^= rs << 5;
    return (int)(rs % (uint32_t)n);
}

enum { W = 96, H = 40 };

static uint8_t bits[96 * 2 * 16], outl[96 * 2 * 16], adv[96];

static int bit(const STDL_Font *f, const uint8_t *layer, int c, int x, int y)
{
    const uint8_t *g = layer + (c - f->first) * f->bytes_per_row * f->ch
                     + y * f->bytes_per_row;

    return (g[x >> 3] >> (7 - (x & 7))) & 1;
}

/* the model: what STDL_DrawText should draw, a pixel at a time, and
 * where its pen ends */
static int model(STDL_Surface *s, const STDL_FontEx *fx, int x, int y,
                 const char *t, uint8_t col)
{
    const STDL_Font *f = &fx->font;
    const int x0 = x;
    int i, gx, gy;

    for (i = 0; t[i] != '\0'; i++) {
        const int c = (uint8_t)t[i];

        if (c < f->first || c > f->last) {
            if (fx->advance == NULL) {
                x += f->cw;
            }
            continue;
        }
        if (fx->outline != NULL) {
            for (gy = 0; gy < f->ch; gy++) {
                for (gx = 0; gx < f->cw; gx++) {
                    if (bit(f, fx->outline, c, gx, gy)) {
                        STDL_PutPixel(s, x + gx, y + gy, fx->outline_col);
                    }
                }
            }
        }
        for (gy = 0; gy < f->ch; gy++) {
            for (gx = 0; gx < f->cw; gx++) {
                if (bit(f, f->bits, c, gx, gy)) {
                    STDL_PutPixel(s, x + gx, y + gy, col);
                }
            }
        }
        x += fx->advance != NULL ? fx->advance[c - f->first] : f->cw;
    }
    return x - x0;
}

static void scribble(STDL_Surface *s)
{
    int k;

    for (k = 0; k < s->stride * s->h; k++) {
        s->pixels[k] = (uint8_t)rnd(256);
    }
}

int main(void)
{
    int it;

    for (it = 0; it < 3000; it++) {
        const int budget = (it % 7 == 6) ? 2 : 4;
        STDL_FontEx f;
        STDL_Surface *a = STDL_CreateSurface(W, H);
        STDL_Surface *b = STDL_CreateSurface(W, H);
        STDL_Rect clip;
        char text[12];
        int k, x, y, n, kind = it % 3;
        uint8_t col;

        STDL_SetPlaneBudget(budget);
        f.font.cw = (int16_t)(1 + rnd(16));
        f.font.ch = (int16_t)(1 + rnd(16));
        f.font.first = 32;
        f.font.last = (uint8_t)(32 + rnd(90));
        f.font.bytes_per_row = (uint16_t)((f.font.cw + 7) / 8);
        f.font.bits = bits;
        /* kind 0: proportional and outlined; 1: proportional; 2: a
         * cell font with an outline */
        f.advance = kind < 2 ? adv : NULL;
        f.outline = kind != 1 ? outl : NULL;
        f.outline_col = (uint8_t)rnd(16);
        for (k = 0; k < (int)sizeof(bits); k++) {
            bits[k] = (uint8_t)rnd(256);
            outl[k] = (uint8_t)rnd(256);
        }
        for (k = 0; k < (int)sizeof(adv); k++) {
            adv[k] = (uint8_t)rnd(20);
        }
        n = rnd((int)sizeof(text));
        for (k = 0; k < n; k++) {
            text[k] = (char)(24 + rnd(110));
        }
        text[n] = '\0';
        scribble(a);
        if (budget == 2) {
            /* at budget 2 a surface holds no colour above 3 */
            for (k = 0; k < a->stride * a->h; k += 8) {
                memset(a->pixels + k + 4, 0, 4);
            }
        }
        memcpy(b->pixels, a->pixels, (size_t)(a->stride * a->h));
        if (rnd(3) == 0) {
            clip.x = (int16_t)rnd(W / 2);
            clip.y = (int16_t)rnd(H / 2);
            clip.w = (uint16_t)(1 + rnd(W - clip.x));
            clip.h = (uint16_t)(1 + rnd(H - clip.y));
            STDL_SetClipRect(a, &clip);
            STDL_SetClipRect(b, &clip);
        }
        x = rnd(W + 40) - 30;
        y = rnd(H + 20) - 16;
        col = (uint8_t)rnd(16);
        STDL_DrawTextEx(a, &f, x, y, text, col);
        k = model(b, &f, x, y, text, col);
        CHECK(memcmp(a->pixels, b->pixels, (size_t)(a->stride * a->h)) == 0,
              "%d: text differs (cw %d ch %d kind %d budget %d at %d,%d)",
              it, f.font.cw, f.font.ch, kind, budget, x, y);
        CHECK(STDL_TextWidthEx(&f, text) == k, "%d: width %d, the pen went %d",
              it, STDL_TextWidthEx(&f, text), k);
        STDL_FreeSurface(a);
        STDL_FreeSurface(b);
        STDL_SetPlaneBudget(4);
    }
    printf("test_textprop: %s (%d failures)\n", failures ? "FAIL" : "ok", failures);
    return failures != 0;
}
