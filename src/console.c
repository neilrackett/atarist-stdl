/*
 * STDL - Planar Display Library for Atari ST
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * STDL_UseConsole: TOS's console kept off the screen while a mode of
 * STDL's is set. TOS draws its text into its Logbase, which after a
 * mode set is a page of the program's screen, so a program that prints
 * as it goes left its lines in the picture on that page alone, shown
 * one frame in two or three. Every character TOS sends to the screen
 * goes through its xconout vectors, CON:'s and the raw console's
 * (responsive.c hooks the same two on a TT), so while the console is
 * off each names a routine here that only returns. An emulator's
 * capture still has the text: Hatari's --conout takes a character
 * where the CPU reaches the routine CON:'s vector names, whatever that
 * routine does with it.
 *
 * An object of its own, as ttspeaker.c is: video.c calls the mode
 * set's hook only where this has set it, and the vectors go back
 * through stdl_shutdown_console, which the terminate path runs too. On
 * a TT that shutdown is a responsive screen's already, its routines in
 * the vectors: these go over them, and given back the vectors and the
 * shutdown are its again, which then puts TOS's back.
 */
#include "stdl_internal.h"

#ifdef __m68k__
#define XCONOUT ((volatile uint32_t *)0x57EUL)   /* a BIOS device's */
void stdl_con_drop2(void), stdl_con_drop5(void);

/* one for each, so that a capture of CON:'s vector catches CON:'s
 * characters alone; d0 -1, a character sent */
__asm__(
"    .text\n"
"    .even\n"
"    .globl " STDL_ASM_SYM(stdl_con_drop2) "\n"
STDL_ASM_SYM(stdl_con_drop2) ":\n"
"    moveq #-1,%d0\n"
"    rts\n"
"    .globl " STDL_ASM_SYM(stdl_con_drop5) "\n"
STDL_ASM_SYM(stdl_con_drop5) ":\n"
"    moveq #-1,%d0\n"
"    rts\n");
#define DROP2 ((uint32_t)(uintptr_t)stdl_con_drop2)
#define DROP5 ((uint32_t)(uintptr_t)stdl_con_drop5)
#else
uint32_t stdl_host_xconout[8];
#define XCONOUT stdl_host_xconout
#define DROP2 STDL_HOST_CON_DROP2
#define DROP5 STDL_HOST_CON_DROP5
#endif

static uint8_t con_off;          /* the program's setting */
static uint8_t con_held;         /* the vectors are these routines */
static uint32_t con_old[2];      /* what they were: TOS's, or a TT's */
static void (*con_next)(void);   /* the shutdown they had */

/* the vectors and the shutdown as they were */
static void con_give(void)
{
    XCONOUT[2] = con_old[0];
    XCONOUT[5] = con_old[1];
    stdl_shutdown_console = con_next;
    con_held = 0;
}

/* release_hardware's, from the terminate path too: vectors only */
static void con_shutdown(void)
{
    void (*const next)(void) = con_next;

    con_give();
    if (next != NULL) {
        next();
    }
}

/* the mode set's (video.c), and the call's while a mode is set */
static void con_take(void)
{
    if (con_held) {
        return;
    }
    con_old[0] = XCONOUT[2];
    con_old[1] = XCONOUT[5];
    con_next = stdl_shutdown_console;
    XCONOUT[2] = DROP2;
    XCONOUT[5] = DROP5;
    stdl_shutdown_console = con_shutdown;
    con_held = 1;
}

int STDL_UseConsole(int on)
{
    const int was = !con_off;

    if (on >= 0) {
        con_off = (uint8_t)(on == 0);
        stdl_console_set = con_off ? con_take : NULL;
        if (con_off && stdl.video_set) {
            con_take();
        } else if (!con_off && con_held) {
            con_give();
        }
    }
    return was;
}
