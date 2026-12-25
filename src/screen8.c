/*
 * STDL - Planar Display Library for Atari ST
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * The 8-plane screen: the display page itself. Both models that have it
 * use these, the one whose surfaces the library draws on (planes8.c) and
 * the one whose pixels are the program's own (pixels8.c); apart, so that
 * the second links none of the first.
 */

#include "responsive.h"

int p8_screen_init(void)
{
    /* a Falcon shows the page drawn into as it is */
    if (stdl_rs.falcon) {
        stdl_rs.track = NULL;
    }
    return 0;
}

void p8_screen_page(int p)
{
    stdl_rs.screen.s.pixels = stdl_rs.page[p]
        + stdl_row_off(stdl_rs.top, (uint16_t)stdl_rs.line);
    stdl_rs.screen.s.stride = (uint16_t)(stdl_rs.line << stdl_rs.dbl);
}

void p8_screen_free(void)
{
}

/* a TT: each row of the box onto the line under it; a Falcon shows
 * the page as it is */
void p8_present(int p, const resp_box *b)
{
    const int g0 = b->x0 >> 4, ng = (b->x1 >> 4) - g0 + 1;
    const int line = stdl_rs.line;
    uint8_t *row;
    int y, g;

    if (!stdl_rs.dbl || b->x0 > b->x1) {
        return;
    }
    stdl_rs.stats.groups += stdl_row_off(b->y1 - b->y0 + 1, (uint16_t)ng);
    row = stdl_rs.page[p] + stdl_row_off(stdl_rs.top + (b->y0 << 1),
                                         (uint16_t)line) + (g0 << 4);
    for (y = b->y0; y <= b->y1; y++, row += 2 * line) {
        const uint32_t *s = (const uint32_t *)row;
        uint32_t *d = (uint32_t *)(row + line);

        for (g = ng; --g >= 0; ) {
            *d++ = *s++; *d++ = *s++; *d++ = *s++; *d++ = *s++;
        }
    }
}
