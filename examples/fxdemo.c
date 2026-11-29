/*
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: CC0-1.0
 *
 * STDL example program, dedicated to the public domain so it can
 * be used as a starting point without licence concerns.
 */
/*
 * fxdemo - three calls for the many small things a game draws a frame:
 *
 * - STDL_BlitRects: what the bobs covered on a page, put back from the
 *   background in one call, a list for each page. Most of a 16-row
 *   copy's cost is the call, so a list of them costs much less than
 *   as many STDL_BlitSurface calls (5.1ms against 8.9 for sixteen on a
 *   plain ST). Each rectangle is widened to whole groups, which keeps
 *   every entry a plain row copy.
 * - STDL_BlitSpriteShape: each bob's shadow, its shape through a
 *   transparent checker in dark grey, and a white flash, its shape
 *   in solid white, for a few frames after it hits a wall: no
 *   recoloured copy of the art for either.
 * - STDL_FontEx: a proportional font with an outline, loaded with
 *   STDL_LoadFontEx from the bank stdlconv made with the font's `prop`
 *   and `outline=0` (examples/art/fxfont.png; `make fxdemo-art`), and
 *   measured with STDL_TextWidthEx to centre the title.
 *
 * Three pages where there is ST RAM for them, so a page's list is the
 * one it was given three frames ago. The title is in the background,
 * drawn once; the line of figures at the bottom is drawn each frame
 * and put back with the bobs. Escape quits, printing the frames drawn
 * and the time they took.
 */

#include <stdio.h>
#include <stdl/stdl.h>
#include "hold.h"

#define BANK        "FXDEMO.BNK"
#define ID_PALETTE  0
#define ID_TILES    1
#define ID_HERO     2
#define ID_FONT     3

#define BOBS        12
#define SHADOW_X    3           /* the shadow's offset from the bob  */
#define SHADOW_Y    4
#define FLASH       6           /* frames a bob flashes for          */
#define LINE_Y      188         /* the line of figures               */

typedef struct {
    int x, y, dx, dy, frame, flash;
} Bob;

static Bob bobs[BOBS];
static STDL_RectAt lists[3][BOBS + 1];   /* a page's: what it drew    */
static int counts[3];

/* x .. x + w - 1 widened to the 16-pixel groups it meets */
static void rect_at(STDL_RectAt *r, int x, int y, int w, int h)
{
    const int x0 = x & ~15, x1 = (x + w + 15) & ~15;

    r->sx = r->x = (int16_t)x0;
    r->sy = r->y = (int16_t)y;
    r->w = (uint16_t)(x1 - x0);
    r->h = (uint16_t)h;
}

static void draw_background(STDL_Surface *bg, STDL_Tileset *tiles,
                            const STDL_FontEx *font)
{
    static const char *title = "BATCHED COPIES, SHAPES AND TEXT";
    int x, y;

    for (y = 0; y < 200; y += 16) {
        for (x = 0; x < 320; x += 16) {
            STDL_BlitTile(tiles, ((x ^ y) >> 4) & 1, bg, x, y);
        }
    }
    STDL_DrawTextEx(bg, font, (320 - STDL_TextWidthEx(font, title)) / 2, 6,
                    title, 7);
}

int main(void)
{
    static STDL_Colour colours[16];
    STDL_Palette pal;
    STDL_Surface *screen, *bg;
    STDL_Tileset *tiles;
    STDL_Sprite *hero;
    STDL_FontEx *font;
    STDL_Pattern shadow, white;
    STDL_Event ev;
    unsigned long frames = 0;
    uint32_t ms, t0, last = 0;
    int pages, running = 1, i;
    char line[48];

    hold_on_exit(NULL);
    if (STDL_Init(STDL_INIT_VIDEO) < 0) {
        fprintf(stderr, "FXDEMO: %s\n", STDL_GetError());
        return 1;
    }
    screen = STDL_SetVideoMode(320, 200, 4, STDL_TRIPLEBUF);
    pal.ncolors = 16;
    pal.colors = colours;
    tiles = STDL_LoadTileset(BANK, ID_TILES);
    /* pre-shifted where there is no BLiTTER to shift them, as the
     * starter's are: the shapes take a pre-shifted sprite's variant too */
    hero = STDL_LoadSprite(BANK, ID_HERO, STDL_GetMachineInfo()->has_blitter
                                          ? 0 : STDL_PRESHIFT);
    font = STDL_LoadFontEx(BANK, ID_FONT);
    bg = STDL_CreateSurface(320, 200);
    if (screen == NULL || tiles == NULL || hero == NULL || font == NULL
        || bg == NULL || STDL_LoadPalette(BANK, ID_PALETTE, &pal) < 0) {
        fprintf(stderr, "FXDEMO: %s\n", STDL_GetError());
        STDL_Quit();
        return 1;
    }
    pages = (screen->flags & STDL_TRIPLEBUF) ? 3 : 2;
    STDL_SetPalette(screen, &pal);
    /* the shadow: colour 13 where the checker's bits are clear, the
     * rest left alone; the flash: solid white */
    STDL_MakePattern(&shadow, 13, 0, 0xA5A5, 1);
    STDL_MakePattern(&white, 15, 15, 0, 0);
    draw_background(bg, tiles, font);
    /* the marker before the pages are filled, which covers it */
    fprintf(stderr, "FXDEMO:ready pages=%d\n", pages);
    for (i = 0; i < pages; i++) {
        STDL_BlitSurface(bg, NULL, screen, NULL);
        STDL_Flip();
    }
    for (i = 0; i < BOBS; i++) {
        bobs[i].x = 16 + (i * 37) % 260;
        bobs[i].y = 24 + (i * 53) % 130;
        bobs[i].dx = (i & 1) ? 2 : -1 - (i & 2);
        bobs[i].dy = (i & 2) ? 1 : -2 + (i & 1);
        bobs[i].frame = i & 3;
    }

    ms = STDL_GetTicks();
    while (running) {
        const int page = (int)(frames % (unsigned long)pages);
        STDL_RectAt *list = lists[page];
        int n = 0;

        while (STDL_PollEvent(&ev)) {
            if (ev.type == STDL_QUIT || (ev.type == STDL_KEYDOWN
                && ev.key.keysym.sym == STDLK_ESCAPE)) {
                running = 0;
            }
        }
        t0 = STDL_GetTicks();
        /* what this page drew last time, back from the background */
        STDL_BlitRects(bg, list, counts[page], screen);

        for (i = 0; i < BOBS; i++) {
            Bob *b = &bobs[i];

            b->x += b->dx;
            b->y += b->dy;
            if (b->x < 0 || b->x > 320 - 16 - SHADOW_X) {
                b->dx = -b->dx;
                b->x += 2 * b->dx;
                b->flash = FLASH;
            }
            if (b->y < 20 || b->y > LINE_Y - 16 - SHADOW_Y) {
                b->dy = -b->dy;
                b->y += 2 * b->dy;
                b->flash = FLASH;
            }
            if ((frames & 7) == 0) {
                b->frame = (b->frame + 1) & 3;
            }
            STDL_BlitSpriteShape(hero, b->frame, screen, b->x + SHADOW_X,
                                 b->y + SHADOW_Y, &shadow);
            if (b->flash > 0) {
                STDL_BlitSpriteShape(hero, b->frame, screen, b->x, b->y,
                                     &white);
                b->flash--;
            } else {
                STDL_BlitSprite(hero, b->frame, screen, b->x, b->y);
            }
            rect_at(&list[n++], b->x, b->y, 16 + SHADOW_X, 16 + SHADOW_Y);
        }
        sprintf(line, "FRAME %lu  LAST %lu MS", frames, (unsigned long)last);
        STDL_DrawTextEx(screen, font, 8, LINE_Y, line, 15);
        rect_at(&list[n++], 0, LINE_Y, 320, 10);
        counts[page] = n;
        last = STDL_GetTicks() - t0;
        STDL_Flip();
        frames++;
    }

    ms = STDL_GetTicks() - ms;
    STDL_FreeFontEx(font);
    STDL_FreeSprite(hero);
    STDL_FreeTileset(tiles);
    STDL_FreeSurface(bg);
    STDL_Quit();
    printf("FXDEMO frames=%lu ms=%lu\n", frames, (unsigned long)ms);
    return 0;
}
