/*
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
/*
 * TOS's console off the screen (console.c, STDL_UseConsole): its two
 * vectors, CON:'s and the raw console's, an array here. This test is
 * video.c and responsive.c as far as the console goes, as
 * test_ttspeaker.c is video.c for the speaker: a mode set that worked
 * calls stdl_console_set, a TT's responsive screen has put its own
 * routines in the vectors before that (once, while no console shutdown
 * is set), and release_hardware calls stdl_shutdown_console and clears
 * it, at STDL_Quit and on the terminate path alike. After every step
 * the vectors must hold exactly what they should, and after the exit
 * what TOS had.
 */
#include <stdio.h>
#include <string.h>
#include "stdl_internal.h"

static int failures;

#define CHECK(cond, ...) do { \
    if (!(cond)) { \
        failures++; \
        printf("FAIL %s:%d: ", __FILE__, __LINE__); \
        printf(__VA_ARGS__); \
        printf("\n"); \
    } \
} while (0)

#define TOS2 0x00E0A000UL       /* TOS's own routines */
#define TOS5 0x00E0A500UL
#define TT2  0x00012000UL       /* a TT's responsive screen's */
#define TT5  0x00012500UL
#define DROP2 STDL_HOST_CON_DROP2
#define DROP5 STDL_HOST_CON_DROP5

static int tt_released;

/* responsive.c's resp_con_release */
static void tt_release(void)
{
    stdl_host_xconout[2] = TOS2;
    stdl_host_xconout[5] = TOS5;
    tt_released++;
}

static void boot(void)
{
    memset(stdl_host_xconout, 0, sizeof(stdl_host_xconout));
    stdl_host_xconout[2] = TOS2;
    stdl_host_xconout[5] = TOS5;
    tt_released = 0;
}

/* STDL_SetVideoMode: the first sets video_set; on a TT the responsive
 * screen's routines go in once (responsive.c's test), then the hook */
static void mode_set(int tt)
{
    stdl.video_set = 1;
    if (tt && stdl_shutdown_console == NULL) {
        stdl_host_xconout[2] = TT2;
        stdl_host_xconout[5] = TT5;
        stdl_shutdown_console = tt_release;
    }
    if (stdl_console_set != NULL) {
        stdl_console_set();
    }
}

/* release_hardware, as far as the console goes. After a failure the
 * console's shutdown may be chained onto itself, which never returns:
 * it is not called then, so the test fails rather than hangs */
static void quit(void)
{
    if (stdl_shutdown_console != NULL && !failures) {
        stdl_shutdown_console();
        stdl_shutdown_console = NULL;
    }
    stdl.video_set = 0;
}

static void vectors(unsigned long v2, unsigned long v5, const char *what)
{
    CHECK(stdl_host_xconout[2] == v2 && stdl_host_xconout[5] == v5,
          "%s: vectors %08lx %08lx, wanted %08lx %08lx", what,
          (unsigned long)stdl_host_xconout[2],
          (unsigned long)stdl_host_xconout[5], v2, v5);
}

/* nothing but 2 and 5 is ever written */
static void others(const char *what)
{
    int i;

    for (i = 0; i < 8; i++) {
        if (i != 2 && i != 5) {
            CHECK(stdl_host_xconout[i] == 0, "%s: vector %d written", what,
                  i);
        }
    }
}

static void machine(int tt)
{
    const char *m = tt ? "TT" : "ST";
    int was;

    boot();

    /* the default: on, and a mode set leaves TOS's (or a TT's) alone */
    CHECK(STDL_UseConsole(-1) == 1, "%s: the default is not on", m);
    CHECK(stdl_console_set == NULL, "%s: a hook with the console on", m);
    mode_set(tt);
    vectors(tt ? TT2 : TOS2, tt ? TT5 : TOS5, "on, mode set");
    quit();
    vectors(TOS2, TOS5, "on, quit");

    /* off before the mode set: nothing until it, the drops from it */
    tt_released = 0;
    was = STDL_UseConsole(0);
    CHECK(was == 1, "%s: off returned %d", m, was);
    CHECK(STDL_UseConsole(-1) == 0, "%s: query after off", m);
    vectors(TOS2, TOS5, "off, before the mode set");
    mode_set(tt);
    vectors(DROP2, DROP5, "off, mode set");
    CHECK(stdl_shutdown_console != NULL && stdl_shutdown_console !=
          tt_release, "%s: the shutdown is not the console's", m);

    /* a second mode set chains nothing onto itself: given back, the
     * vectors are what they were before the first */
    mode_set(tt);
    vectors(DROP2, DROP5, "off, second mode set");
    (void)STDL_UseConsole(1);
    vectors(tt ? TT2 : TOS2, tt ? TT5 : TOS5, "on after a second mode set");
    CHECK(stdl_shutdown_console == (tt ? tt_release : NULL),
          "%s: the shutdown not given back after a second mode set", m);
    (void)STDL_UseConsole(0);
    vectors(DROP2, DROP5, "off after a second mode set");

    /* the exit: TOS's back, through a TT's own shutdown, once */
    quit();
    vectors(TOS2, TOS5, "off, quit");
    CHECK(tt_released == (tt ? 1 : 0), "%s: a TT's released %d times", m,
          tt_released);
    CHECK(stdl_shutdown_console == NULL, "%s: a shutdown left", m);
    CHECK(STDL_UseConsole(-1) == 0, "%s: the setting went with quit", m);

    /* a program that inits again and sets a mode: off again */
    mode_set(tt);
    vectors(DROP2, DROP5, "off, mode set after a quit");

    /* on while the mode is up: a TT's routines back, and its
     * shutdown; then the exit puts TOS's back */
    was = STDL_UseConsole(1);
    CHECK(was == 0, "%s: on returned %d", m, was);
    vectors(tt ? TT2 : TOS2, tt ? TT5 : TOS5, "on, in the mode");
    CHECK(stdl_shutdown_console == (tt ? tt_release : NULL),
          "%s: the shutdown not given back", m);
    CHECK(stdl_console_set == NULL, "%s: the hook left after on", m);
    /* off again while the mode is up, at once; twice is once */
    (void)STDL_UseConsole(0);
    vectors(DROP2, DROP5, "off, in the mode");
    (void)STDL_UseConsole(0);
    vectors(DROP2, DROP5, "off twice, in the mode");
    quit();
    vectors(TOS2, TOS5, "quit after the switches");

    /* on, off and on again before any mode: nothing is touched */
    (void)STDL_UseConsole(1);
    (void)STDL_UseConsole(0);
    (void)STDL_UseConsole(1);
    vectors(TOS2, TOS5, "switched with no mode");
    mode_set(tt);
    vectors(tt ? TT2 : TOS2, tt ? TT5 : TOS5, "on at the mode set");
    quit();
    vectors(TOS2, TOS5, "on, the last quit");
    others(m);
}

int main(void)
{
    machine(0);
    machine(1);
    if (failures) {
        printf("test_console: %d failure(s)\n", failures);
        return 1;
    }
    printf("test_console: ok\n");
    return 0;
}
