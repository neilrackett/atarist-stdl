/*
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
/*
 * stdlconv's fonts, end to end: the bank fontconv.py makes - a cell
 * font, a proportional one and one with an outline - loaded by
 * STDL_LoadFontEx, and by STDL_LoadFont as cell fonts, against the
 * glyphs, advances and outlines the script worked out without
 * stdlconv. Skipped where the host has no Pillow.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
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

#define DIR "test_fontconv.dir/"

static unsigned row_at(const STDL_Font *f, const uint8_t *layer, int g, int y)
{
    const uint8_t *p = layer + (g * f->ch + y) * f->bytes_per_row;

    return (unsigned)(p[0] << 8 | (f->bytes_per_row > 1 ? p[1] : 0));
}

int main(void)
{
    static uint8_t want[4096];
    FILE *fp;
    size_t n;
    int id, r = system("python3 fontconv.py");
    int cw, ch, first, last, g, y;

    if (r != 0) {
        printf(WEXITSTATUS(r) == 2 ? "test_fontconv: skipped (no Pillow)\n"
                                   : "test_fontconv: fontconv.py failed\n");
        return WEXITSTATUS(r) == 2 ? 0 : 1;
    }
    fp = fopen(DIR "EXPECT.BIN", "rb");
    if (fp == NULL) {
        printf("test_fontconv: no EXPECT.BIN\n");
        return 1;
    }
    n = fread(want, 1, sizeof(want), fp);
    fclose(fp);
    cw = want[0];
    ch = want[1];
    first = want[2];
    last = want[3];
    CHECK(n == 4 + (size_t)(last - first + 1) * (4u * ch + 2), "EXPECT.BIN is %u bytes", (unsigned)n);
    for (id = 1; id <= 3; id++) {
        STDL_FontEx *fx = STDL_LoadFontEx(DIR "FONTS.BNK", id);
        STDL_Font *cell = STDL_LoadFont(DIR "FONTS.BNK", id);
        const STDL_Font *f;

        CHECK(fx != NULL && cell != NULL, "font %d did not load: %s", id, STDL_GetError());
        if (fx == NULL || cell == NULL) {
            continue;
        }
        f = &fx->font;
        CHECK(f->cw == cw && f->ch == ch && f->first == first && f->last == last,
              "font %d: %dx%d %d-%d", id, f->cw, f->ch, f->first, f->last);
        CHECK(cell->cw == cw && cell->ch == ch && cell->first == first && cell->last == last,
              "font %d as a cell font: %dx%d %d-%d", id, cell->cw, cell->ch, cell->first, cell->last);
        CHECK((fx->advance != NULL) == (id >= 2), "font %d: advance %p", id, (void *)fx->advance);
        CHECK((fx->outline != NULL) == (id == 3), "font %d: outline %p", id, (void *)fx->outline);
        if (id == 3) {
            CHECK(fx->outline_col == 11, "font 3: outline colour %d", fx->outline_col);
        }
        for (g = 0; g <= last - first; g++) {
            const uint8_t *w = want + 4 + g * (4 * ch + 2);

            for (y = 0; y < ch; y++) {
                const unsigned want_row = (unsigned)(w[2 * y] << 8 | w[2 * y + 1]);

                CHECK(row_at(f, f->bits, g, y) == want_row,
                      "font %d glyph %d row %d: %04x", id, g, y, row_at(f, f->bits, g, y));
                CHECK(row_at(cell, cell->bits, g, y) == want_row,
                      "font %d as a cell font, glyph %d row %d", id, g, y);
                if (fx->outline != NULL) {
                    const uint8_t *o = w + 2 * ch;

                    CHECK(row_at(f, fx->outline, g, y) == (unsigned)(o[2 * y] << 8 | o[2 * y + 1]),
                          "font %d glyph %d outline row %d: %04x", id, g, y,
                          row_at(f, fx->outline, g, y));
                }
            }
            if (fx->advance != NULL) {
                const int a = id == 3 ? w[4 * ch] : w[4 * ch + 1];

                CHECK(fx->advance[g] == a, "font %d glyph %d: advance %d, not %d",
                      id, g, fx->advance[g], a);
            }
        }
        STDL_FreeFontEx(fx);
        STDL_FreeFont(cell);
    }
    printf("test_fontconv: %s (%d failures)\n", failures ? "FAIL" : "ok", failures);
    return failures != 0;
}
