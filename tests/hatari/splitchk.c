/*
 * STDL - Planar Display Library for Atari ST
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * The split on the machine.
 *
 *  - What it costs: an idle loop counted over 100 frames without a
 *    split, with one open, and with one whose sixteen lower colours
 *    are set every frame; and, for a measure of that, the palette's
 *    sixteen set every frame with no split, staged.
 *  - Timer B has one owner: a border and the rasters refuse to open
 *    over a split, a split refuses to open over either, and each
 *    opens once the other has closed.
 *  - Then it holds a still picture split at line 100 - colour 0 dark
 *    blue above and orange below, so the edge shows in the left
 *    border, and stripes of colours 1-15 across the picture in other
 *    colours on each side - for a few seconds, then a few more with a
 *    VBL callback that spins for about 50,000 cycles, past the top of
 *    the picture, ahead of everything the VBL queue runs after it. An
 *    AVI capture counts the frames whose edge moved; a split restarted
 *    from a queue slot after that callback would come lower.
 *  - With `abort` as its argument (SPLITCHK.TTP), or built with
 *    -DSPLITCHK_ABORT for run.sh, which passes none, it leaves through
 *    abort() with the split open, and the desktop coming back in its
 *    own colours, the same all the way down, is the pass.
 *
 *   STCMD_NO_TTY=1 stcmd m68k-atari-mint-gcc -O2 -std=gnu99 \
 *       -Iinclude -Ilib/xpad/src \
 *       -o dist/SPLITCHK.TOS tests/hatari/splitchk.c libstdl.a
 *   TOS=$PWD/tmp/tos/etos256uk.img MACHINE=st \
 *       tests/hatari/run.sh sc dist/SPLITCHK.TOS 8 "waitfor SC:done"
 *
 * The holds, recorded (EXTRA="--avirecord on --avi-vcodec png
 * --avi-file ...") and counted with tests/hatari/rstill.py, are the
 * edge's stability; tests/hatari/splitedge.py reads a screenshot of
 * the hold for where the edge falls in the picture.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdl/stdl.h>
#include "../../examples/hold.h"

static volatile uint32_t vbls;
static void count_vbl(void) { vbls++; }

/* about 50,000 cycles on a plain ST: past the picture's first line,
 * which comes about 32,000 after the VBL */
static volatile uint16_t spin;
static void busy_vbl(void)
{
    uint16_t i;

    for (i = 0; i < 2500; i++) {
        spin++;
    }
}

static STDL_Surface *s;

/* idle-loop iterations over 100 frames; with `set`, the lower colours
 * set again every frame, or with `pal` too the palette's. The loop is
 * the same either way, so that the difference is the call's */
static uint32_t idle(const STDL_Colour *set, int pal)
{
    uint32_t n = 0, end, last;

    STDL_WaitVBL();
    end = vbls + 100;
    last = vbls;
    while (vbls < end) {
        if (vbls != last) {
            last = vbls;
            if (set != NULL && pal) {
                STDL_SetColours(s, set, 0, 16);
            } else if (set != NULL) {
                STDL_SetSplitColours(set, 0, 16);
            }
        }
        n++;
    }
    return n;
}

static void colour(STDL_Colour *c, unsigned rgb444)
{
    c->r = (uint8_t)(((rgb444 >> 8) & 15) * 17);
    c->g = (uint8_t)(((rgb444 >> 4) & 15) * 17);
    c->b = (uint8_t)((rgb444 & 15) * 17);
}

/* the picture: stripes of colours 1-15, twenty pixels each; above,
 * greens on dark blue; below, reds on orange */
static void picture(STDL_Surface *s, STDL_Colour *lower)
{
    STDL_Colour top[16];
    int i;

    for (i = 1; i < 16; i++) {
        STDL_Rect r = { (int16_t)(i * 20), 0, 20, 200 };

        STDL_FillRect(s, &r, (uint32_t)i);
        colour(&top[i], (unsigned)(i << 4));
        colour(&lower[i], (unsigned)(i << 8));
    }
    colour(&top[0], 0x028);
    colour(&lower[0], 0xF80);
    STDL_SetColours(s, top, 0, 16);
}

int main(int argc, char *argv[])
{
    STDL_Colour lower[16], top[16];
    uint32_t base, open1, set1, pal1;
    int fails = 0, ok[8], k;

    hold_on_exit("SPLITCHK");

    s = STDL_SetVideoMode(320, 200, 4, 0);
    if (s == NULL || STDL_AddVBL(count_vbl) < 0) {
        return 1;
    }
    STDL_FillRect(s, NULL, 0);
    picture(s, lower);
#ifdef SPLITCHK_ABORT
    argc = 2;
    argv[1] = "abort";
#endif
    if (argc > 1 && strcmp(argv[1], "abort") == 0) {
        STDL_OpenSplit(100);
        STDL_SetSplitColours(lower, 0, 16);
        STDL_Delay(1000);
        abort();
    }

    base = idle(NULL, 0);
    STDL_OpenSplit(100);
    open1 = idle(NULL, 0);
    set1 = idle(lower, 0);
    STDL_CloseSplit();
    memcpy(top, s->format->palette->colors, sizeof top);
    STDL_StagePalette(1);
    pal1 = idle(top, 1);
    STDL_StagePalette(0);

    /* one owner for Timer B */
    STDL_OpenSplit(100);
    ok[0] = STDL_OpenBottomBorder() == 0;   /* refused */
    ok[1] = STDL_OpenRasters(2, 0, -1) < 0; /* refused */
    STDL_CloseSplit();
    ok[2] = STDL_OpenBottomBorder() != 0;   /* now opens */
    ok[3] = STDL_OpenSplit(100) < 0;        /* refused */
    STDL_CloseBottomBorder();
    ok[4] = STDL_OpenRasters(2, 0, -1) > 0; /* now open */
    ok[5] = STDL_OpenSplit(100) < 0;        /* refused */
    STDL_CloseRasters();
    ok[6] = STDL_OpenSplit(100) == 0;       /* now opens */
    STDL_CloseSplit();
    for (k = 0; k < 7; k++) {
        fails += !ok[k];
    }

    /* a still picture, held for the capture: then with the callback
     * spinning in the VBL */
    STDL_OpenSplit(100);
    STDL_SetSplitColours(lower, 0, 16);
    printf("SC:hold\n");
    fflush(stdout);
    STDL_Delay(3000);
    STDL_AddVBL(busy_vbl);
    printf("SC:busy\n");
    fflush(stdout);
    STDL_Delay(3000);
    STDL_RemoveVBL(busy_vbl);
    STDL_CloseSplit();
    STDL_Quit();

    printf("SC: idle %lu; open %lu, lower colours set each frame %lu; "
           "no split, the palette set each frame %lu\n",
           (unsigned long)base, (unsigned long)open1, (unsigned long)set1,
           (unsigned long)pal1);
    printf("SC: cost a frame, in tenths of a percent: open %lu, setting "
           "the lower colours %lu more; setting the palette %lu\n",
           (unsigned long)((base - open1) * 1000 / base),
           (unsigned long)((open1 - set1) * 1000 / base),
           (unsigned long)((base - pal1) * 1000 / base));
    printf("SC: over a split: border refused %s, rasters refused %s; "
           "border opens after %s\n",
           ok[0] ? "yes" : "NO", ok[1] ? "yes" : "NO", ok[2] ? "yes" : "NO");
    printf("SC: split over a border refused %s, over rasters refused %s, "
           "opens after %s\n",
           ok[3] ? "yes" : "NO", ok[5] ? "yes" : "NO", ok[6] ? "yes" : "NO");
    printf("SC:done %s\n", fails ? "FAIL" : "PASS");
    fflush(stdout);
    return fails;
}
