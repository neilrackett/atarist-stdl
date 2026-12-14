/*
 * STDL - Planar Display Library for Atari ST
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * CONQUIET: TOS's console kept off the screen (STDL_UseConsole). A
 * mode is set with the console off - on a TT or a Falcon the colour at
 * 200 rows, whose console a TT's responsive screen hooks already, on an
 * ST its own - and nothing is drawn, so the console's page, its
 * Logbase, holds only what TOS draws there. Each step prints, flips a
 * few frames and counts the page's bytes that are not zero:
 *
 *  - off from the mode set: the lines printed draw nothing, and the
 *    console's two vectors (CON:'s and the raw console's) are not
 *    TOS's;
 *  - on in the mode: the vectors are what they were before (TOS's on
 *    an ST or a Falcon, a TT's screen's own on a TT), and a line draws:
 *    the count goes up, so the count can fail;
 *  - off again in the mode, at once: nothing more drawn;
 *  - STDL_Quit: TOS's vectors back, and a line after it goes to the
 *    desktop;
 *  - abort() in a child started with "abort", the console off and a
 *    mode set: TOS's vectors back after it, by the terminate path.
 *
 * The lines printed while the console is off must still be in the
 * emulator's console capture (CQ:quiet), which the run's log shows.
 *
 *   STCMD_NO_TTY=1 stcmd m68k-atari-mint-gcc -O2 -std=gnu99 -Iinclude \
 *       -o dist/CONQUIET.TOS tests/hatari/conquiet.c libstdl.a
 *   TOS=$PWD/tmp/tos/etos512uk.img MACHINE=tt LATE="--mmu off" \
 *       tests/hatari/run.sh cq dist/CONQUIET.TOS 12 "waitfor CQ:done"
 *   grep CQ tests/hatari/out/cq.log
 *
 * "CQ: ok" at the end, or the failures above it; MACHINE=st, ste and
 * falcon too.
 */
#include <stdio.h>
#include <string.h>
#include <mint/osbind.h>
#include <stdl/stdl.h>
#include "../../examples/hold.h"

#define XCONOUT ((volatile unsigned long *)0x57EUL)
#define SCAN 32000L             /* every machine's page has this */

static int failures;
static unsigned long v2, v5;

#define CHECK(cond, ...) do { \
    if (!(cond)) { \
        failures++; \
        fprintf(stderr, "CQ: FAIL line %d: ", __LINE__); \
        fprintf(stderr, __VA_ARGS__); \
        fprintf(stderr, "\r\n"); \
    } \
} while (0)

static long vectors_sup(void)
{
    v2 = XCONOUT[2];
    v5 = XCONOUT[5];
    return 0;
}

/* from user mode (outside STDL) or supervisor mode (inside) */
static void vectors(void)
{
    if (Super(1L)) {
        (void)vectors_sup();
    } else {
        (void)Supexec(vectors_sup);
    }
}

static STDL_Surface *screen(void)
{
    const STDL_MachineInfo *m = STDL_GetMachineInfo();

    if (m->is_tt || m->is_falcon) {
        STDL_UseResponsive(STDL_RESPONSIVE_COLOUR);
        return STDL_SetVideoMode(320, 200, 8, STDL_DOUBLEBUF);
    }
    return STDL_SetVideoMode(320, 200, 4, STDL_DOUBLEBUF);
}

/* a few frames, so that a page the console wrote is shown and put
 * back as the screen puts it back */
static void frames(void)
{
    int i;

    for (i = 0; i < 6; i++) {
        STDL_Flip();
    }
}

static long lit(void)
{
    const unsigned char *p = (const unsigned char *)Logbase();
    long i, n = 0;

    for (i = 0; i < SCAN; i++) {
        n += p[i] != 0;
    }
    return n;
}

int main(int argc, char *argv[])
{
    unsigned long t2, t5, q2, q5;
    long n0, n1, n2, n3;
    int was, tt;
    long ret;

    if (argc > 1 && strcmp(argv[1], "abort") == 0) {
        /* the child: off, a mode, then out without atexit */
        STDL_UseBanner(0);
        STDL_UseConsole(0);
        STDL_Init(STDL_INIT_VIDEO);
        if (screen() == NULL) {
            fprintf(stderr, "CQ: child, no screen: %s\r\n",
                    STDL_GetError());
        }
        fprintf(stderr, "CQ:quiet in the child\r\n");
        abort();
    }
    hold_on_exit("CONQUIET");
    STDL_UseBanner(0);

    vectors();
    t2 = v2;
    t5 = v5;
    fprintf(stderr, "CQ: TOS's %08lx %08lx\r\n", t2, t5);
    CHECK(STDL_UseConsole(-1) == 1, "the default is not on");
    was = STDL_UseConsole(0);
    CHECK(was == 1, "off returned %d", was);
    vectors();
    CHECK(v2 == t2 && v5 == t5, "off before init moved the vectors");

    STDL_Init(STDL_INIT_VIDEO);
    tt = STDL_GetMachineInfo()->is_tt;
    if (screen() == NULL) {
        fprintf(stderr, "CQ: no screen: %s\r\nCQ:done\r\n", STDL_GetError());
        STDL_Quit();
        return 1;
    }
    vectors();
    q2 = v2;
    q5 = v5;
    CHECK(q2 != t2 && q5 != t5 && q2 != q5, "off, mode set: %08lx %08lx",
          q2, q5);

    frames();
    n0 = lit();
    fprintf(stderr, "CQ:quiet line one\r\nCQ:quiet line two\r\n");
    printf("CQ:quiet through printf\n");
    fflush(stdout);
    frames();
    n1 = lit();
    CHECK(n1 == n0, "off: %ld bytes lit, %ld before", n1, n0);

    was = STDL_UseConsole(1);
    CHECK(was == 0, "on returned %d", was);
    vectors();
    CHECK(v2 != q2 && v5 != q5, "on in the mode: still %08lx %08lx", v2,
          v5);
    if (!tt) {
        CHECK(v2 == t2 && v5 == t5, "on in the mode: %08lx %08lx", v2, v5);
    }
    fprintf(stderr, "CQ:loud line, drawn\r\n");
    frames();
    n2 = lit();
    CHECK(n2 > n1, "on: %ld bytes lit, %ld before", n2, n1);

    (void)STDL_UseConsole(0);
    vectors();
    CHECK(v2 == q2 && v5 == q5, "off again: %08lx %08lx", v2, v5);
    fprintf(stderr, "CQ:quiet line three\r\n");
    frames();
    n3 = lit();
    CHECK(n3 == n2, "off again: %ld bytes lit, %ld before", n3, n2);

    STDL_Quit();
    vectors();
    CHECK(v2 == t2 && v5 == t5, "quit: %08lx %08lx", v2, v5);
    fprintf(stderr, "CQ: lit %ld %ld %ld %ld; after quit, on the "
            "desktop\r\n", n0, n1, n2, n3);

    /* abort() in a child: only the terminate path is left */
    ret = Pexec(0, "CONQUIET.TOS", "\005abort", NULL);
    vectors();
    fprintf(stderr, "CQ: child returned %ld, vectors %08lx %08lx\r\n", ret,
            v2, v5);
    CHECK(ret >= 0, "the child did not run: %ld", ret);
    CHECK(v2 == t2 && v5 == t5, "after abort: %08lx %08lx", v2, v5);

    if (failures) {
        fprintf(stderr, "CQ: %d failure(s)\r\n", failures);
    } else {
        fprintf(stderr, "CQ: ok\r\n");
    }
    fprintf(stderr, "CQ:done\r\n");
    return failures != 0;
}
