/*
 * STDL - Planar Display Library for Atari ST
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * TTSPKCHK: a TT's internal speaker (STDL_UseTTSpeaker), as the YM's
 * port A holds it: bit 6, set for off. Hatari has no speaker but keeps
 * the port, so this checks the bit, and only a real TT says the sound
 * stops. Every step prints port A, and a failure says which:
 *
 *  - STDL_Init sets bit 6 (off by default);
 *  - the call reports the chip's state and switches the bit both ways;
 *  - STDL_Quit puts the bit back as found;
 *  - a speaker the user had off stays off after a program that asked
 *    for it on;
 *  - abort() (no atexit), in a child started with "abort": the
 *    terminate path puts the bit back.
 *
 * On any other machine bit 6 must not move at all. Only bit 6 is
 * compared: TOS deselects its floppy drives from the VBL in its own
 * time (EmuTOS on Hatari's TT took port A from a3 to a7 between the
 * first reading and the next), so the other bits are the host test's
 * to check (tests/host/test_ttspeaker.c), and are printed here.
 *
 *   STCMD_NO_TTY=1 stcmd m68k-atari-mint-gcc -O2 -std=gnu99 -Iinclude \
 *       -o dist/TTSPKCHK.TOS tests/hatari/ttspkchk.c libstdl.a
 *   TOS=$PWD/tmp/tos/etos512uk.img MACHINE=tt LATE="--mmu off" \
 *       EXTRA="--memsize 4" \
 *       tests/hatari/run.sh ttspk dist/TTSPKCHK.TOS 12 "waitfor TTS:done"
 *   grep TTS tests/hatari/out/ttspk.log
 *
 * "TTS: ok" at the end, or the failures above it; MACHINE=st for the
 * other side.
 */
#include <stdio.h>
#include <string.h>
#include <mint/osbind.h>
#include <stdl/stdl.h>
#include "../../examples/hold.h"

#define OFF 0x40

static int failures;

/* bit 6 of port A, against what it should be */
#define BIT(a) ((a) & OFF)
static unsigned char poke_val, poke_mask;

#define CHECK(cond, ...) do { \
    if (!(cond)) { \
        failures++; \
        fprintf(stderr, "TTS: FAIL line %d: ", __LINE__); \
        fprintf(stderr, __VA_ARGS__); \
        fprintf(stderr, "\r\n"); \
    } \
} while (0)

/* port A, in supervisor mode; the latch then left on a volume, as the
 * library leaves it */
static long porta_sup(void)
{
    volatile unsigned char *const sel = (unsigned char *)0xFFFF8800UL;
    volatile unsigned char *const dat = (unsigned char *)0xFFFF8802UL;
    unsigned short sr;
    unsigned char a;

    __asm__ volatile("move.w %%sr,%0\n\tori.w #0x0700,%%sr"
                     : "=d"(sr) :: "memory");
    *sel = 14;
    a = *sel;
    if (poke_mask) {
        *sel = 14;
        *dat = (unsigned char)((a & ~poke_mask) | poke_val);
    }
    *sel = 8;
    __asm__ volatile("move.w %0,%%sr" :: "d"(sr) : "memory");
    return a;
}

/* from user mode (outside STDL) or supervisor mode (inside) */
static unsigned porta(void)
{
    return (unsigned)(Super(1L) ? porta_sup() : Supexec(porta_sup));
}

/* bit 6 to val, from outside the library: a user's own setting */
static void set_bit(unsigned val)
{
    poke_mask = OFF;
    poke_val = (unsigned char)val;
    (void)Supexec(porta_sup);
    poke_mask = 0;
}

int main(int argc, char *argv[])
{
    unsigned a0, a;
    int tt, was;
    long ret;

    if (argc > 1 && strcmp(argv[1], "abort") == 0) {
        /* the child: off by STDL_Init, then out without atexit */
        STDL_Init(STDL_INIT_VIDEO);
        fprintf(stderr, "TTS: child at init %02x\r\n", porta());
        abort();
    }
    hold_on_exit("TTSPKCHK");
    STDL_UseBanner(0);

    a0 = porta();
    fprintf(stderr, "TTS: before %02x\r\n", a0);
    CHECK(STDL_UseTTSpeaker(-1) == 0, "the default is not off");

    STDL_Init(STDL_INIT_VIDEO);
    tt = STDL_GetMachineInfo()->is_tt;
    a = porta();
    fprintf(stderr, "TTS: %s, at init %02x\r\n", tt ? "a TT" : "not a TT",
            a);
    CHECK(BIT(a) == (tt ? OFF : BIT(a0)), "init: %02x", a);
    CHECK(STDL_UseTTSpeaker(-1) == 0, "query at init: not off");

    was = STDL_UseTTSpeaker(1);
    a = porta();
    fprintf(stderr, "TTS: on %02x, was %d\r\n", a, was);
    CHECK(was == 0, "on: was %d", was);
    CHECK(BIT(a) == (tt ? 0 : BIT(a0)), "on: %02x", a);
    CHECK(STDL_UseTTSpeaker(-1) == 1, "query: not on");

    was = STDL_UseTTSpeaker(0);
    a = porta();
    fprintf(stderr, "TTS: off %02x, was %d\r\n", a, was);
    CHECK(was == 1, "off: was %d", was);
    CHECK(BIT(a) == (tt ? OFF : BIT(a0)), "off: %02x", a);

    STDL_Quit();
    a = porta();
    fprintf(stderr, "TTS: after quit %02x\r\n", a);
    CHECK(BIT(a) == BIT(a0), "quit: %02x, found %02x", a, a0);

    /* the user had it off; a program asks for it on, and leaves it
     * off again */
    if (tt) {
        set_bit(OFF);
        STDL_UseTTSpeaker(1);
        STDL_Init(STDL_INIT_VIDEO);
        a = porta();
        fprintf(stderr, "TTS: user off, asked on, at init %02x\r\n", a);
        CHECK(BIT(a) == 0, "asked on: %02x", a);
        STDL_Quit();
        a = porta();
        fprintf(stderr, "TTS: after quit %02x\r\n", a);
        CHECK(BIT(a) == OFF, "the user's off not back: %02x", a);
        set_bit(BIT(a0));
        STDL_UseTTSpeaker(0);
    }

    /* abort() in a child: only the terminate handler is left */
    ret = Pexec(0, "TTSPKCHK.TOS", "\005abort", NULL);
    a = porta();
    fprintf(stderr, "TTS: child returned %ld, after it %02x\r\n", ret, a);
    CHECK(ret >= 0, "the child did not run: %ld", ret);
    CHECK(BIT(a) == BIT(a0), "after abort: %02x, found %02x", a, a0);

    if (failures) {
        fprintf(stderr, "TTS: %d failure(s)\r\n", failures);
    } else {
        fprintf(stderr, "TTS: ok\r\n");
    }
    fprintf(stderr, "TTS:done\r\n");
    return failures != 0;
}
