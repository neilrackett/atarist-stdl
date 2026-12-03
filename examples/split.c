/*
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: CC0-1.0
 *
 * STDL example program, dedicated to the public domain so it can
 * be used as a starting point without licence concerns.
 */
/*
 * split - a scene and a panel below it, sixteen colours each.
 *
 * The scene is a sky in bands of colours 1-15; the panel below it is
 * fifteen buttons in the same colours 1-15. STDL_OpenSplit sets all
 * sixteen registers again at the panel's first line, so the sky shows
 * the palette, a sunset, and the panel sixteen colours of its own,
 * greys and a highlight. The highlight pulses: STDL_SetSplitColours
 * every frame, shown with the flip, as the palette is while a split is
 * open. A black gap either side of the line keeps the edge out of
 * sight on a frame where the split comes late.
 *
 * Up and Down move the split (opening it again moves it, keeping its
 * colours), to show the sky's lower bands in the panel's colours; ESC
 * quits. The split closes on the way out, however the program ends.
 */

#include <stdio.h>
#include <stdl/stdl.h>

#define PANEL 152               /* the panel's first line */

int main(int argc, char *argv[])
{
    STDL_Surface *s;
    STDL_Colour sky[16], panel[16];
    int line = PANEL, k, i, frame = 0, quit = 0;

    (void)argc;
    (void)argv;
    s = STDL_SetVideoMode(320, 200, 4, STDL_DOUBLEBUF);
    if (s == NULL) {
        fprintf(stderr, "video: %s\n", STDL_GetError());
        return 1;
    }
    /* the sky: dark blue at the top to orange at the horizon; the
     * panel: black, greys, and colour 15 the highlight */
    for (i = 0; i < 16; i++) {
        sky[i].r = (uint8_t)(i * 17);
        sky[i].g = (uint8_t)(i * 8);
        sky[i].b = (uint8_t)(i < 8 ? 136 - i * 17 : 0);
        panel[i].r = panel[i].g = panel[i].b = (uint8_t)(i * 12);
    }
    sky[0].r = sky[0].g = sky[0].b = 0;
    STDL_SetColours(s, sky, 0, 16);

    /* drawn once, on both pages: fifteen bands of nine lines, then
     * after the gap fifteen buttons */
    for (k = 0; k < 2; k++) {
        STDL_FillRect(s, NULL, 0);
        for (i = 1; i < 16; i++) {
            STDL_Rect band = { 0, (int16_t)((i - 1) * 9), 320, 9 };
            STDL_Rect button = { (int16_t)(8 + ((i - 1) % 5) * 62),
                                 (int16_t)(PANEL + 4 + ((i - 1) / 5) * 14),
                                 56, 10 };

            STDL_FillRect(s, &band, (uint32_t)i);
            STDL_FillRect(s, &button, (uint32_t)i);
        }
        STDL_Flip();
    }
    if (STDL_OpenSplit(line) < 0) {
        STDL_Quit();
        fprintf(stderr, "split: %s\n", STDL_GetError());
        return 1;
    }

    while (!quit) {
        STDL_Event e;
        int t;

        while (STDL_PollEvent(&e)) {
            if (e.type != STDL_KEYDOWN) {
                continue;
            }
            if (e.key.keysym.sym == STDLK_ESCAPE) {
                quit = 1;
            } else if (e.key.keysym.sym == STDLK_UP && line > 2) {
                STDL_OpenSplit(--line);
            } else if (e.key.keysym.sym == STDLK_DOWN && line < 199) {
                STDL_OpenSplit(++line);
            }
        }
        /* colour 15 between yellow and white, a period of 64 frames */
        t = frame & 63;
        t = t < 32 ? t : 63 - t;
        panel[15].r = 255;
        panel[15].g = 255;
        panel[15].b = (uint8_t)(t * 8);
        STDL_SetSplitColours(panel, 0, 16);
        STDL_Flip();
        frame++;
    }
    STDL_CloseSplit();
    STDL_Quit();
    return 0;
}
