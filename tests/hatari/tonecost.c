/*
 * STDL - Planar Display Library for Atari ST
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * What the tone device's tick costs a VBL under an OPL cover's load:
 * eight notes held, as a stream's channels are, and every VBL one of
 * them changing and two bending, from a VBL callback queued after the
 * YM service, where a game's sound service sits. The tick then
 * allocates every frame, which is what an IMF score asks of it. Built
 * with -DBENDS, two of the three sounding notes bend and nothing is
 * keyed: an OPL stream's usual frame, which only writes registers.
 *
 * The probe only makes the load; Hatari's profiler measures it.
 * Build it by hand against the library:
 *
 *   STCMD_NO_TTY=1 stcmd m68k-atari-mint-gcc -O2 -std=gnu99 \
 *       -Iinclude -Ilib/xpad/src -o dist/TONECOST.TOS \
 *       tests/hatari/tonecost.c libstdl.a
 *
 * Profile it with a debugger script given to Hatari at start-up,
 * which turns the profiler on and saves it 15 seconds in, from a
 * breakpoint on _hz_200. Hatari only takes in a profile's data when
 * the emulator stops in its debugger, so "profile save" sent down
 * the command fifo writes a header and nothing else. In tmp/, with
 * absolute paths, a file prof.ini holding
 *
 *   profile on
 *   b ($4ba).l > 3000 :once :trace :file /ABS/tmp/stop.ini
 *
 * and stop.ini holding "profile save /ABS/tmp/tc.prof", then
 *
 *   SDL_VIDEODRIVER=dummy TOS=$PWD/tmp/tos/etos256uk.img MACHINE=ste \
 *     EXTRA="--parse $PWD/tmp/prof.ini" \
 *     tests/hatari/run.sh tc dist/TONECOST.TOS 8 "waitfor TC:done"
 *
 * It prints where STDL_ToneOn was loaded: the link address from
 * m68k-atari-mint-nm on the binary, against that, places every
 * function in the profile. Skip the nm's local labels (.L*) when
 * placing them, which a.out lists as text symbols: taken as
 * functions, they cut every function short. The tick's cost is the
 * cycles of tone.c's statics (tone_tick, allocate, program_all,
 * claim_voice), stdl_ym_mix_update and the YM service (ym_vbl), over
 * the calls of tone_tick's first instruction.
 */
#include <stdio.h>
#include <stdl/stdl.h>
#include "../../examples/hold.h"

#define SLOTS 8

static const uint16_t period[SLOTS] = {
    568, 506, 451, 426, 379, 338, 301, 284
};
static volatile uint16_t step;

static void drive(void)
{
    const int s = step & (SLOTS - 1);
    const int b1 = (s + 3) & (SLOTS - 1), b2 = (s + 5) & (SLOTS - 1);

#ifdef BENDS
    /* the frames between key-ons: two of the three sounding bend */
    (void)s; (void)b1; (void)b2;
    STDL_ToneSet(SLOTS - 1, (uint16_t)(period[SLOTS - 1] + (step & 3)), 10);
    STDL_ToneSet(SLOTS - 3, (uint16_t)(period[SLOTS - 3] - (step & 3)), 9);
#else
    STDL_ToneOff(s);
    STDL_ToneOn(s, (uint16_t)(period[s] + (step & 16)), 12);
    STDL_ToneSet(b1, (uint16_t)(period[b1] + (step & 3)), 10);
    STDL_ToneSet(b2, (uint16_t)(period[b2] - (step & 3)), 9);
#endif
    step++;
}

int main(void)
{
    int s;

    hold_on_exit("TONECOST");
    STDL_Init(0);
    if (STDL_ToneOpen() < 0) {
        printf("TC: no tones: %s\n", STDL_GetError());
        return 1;
    }
    for (s = 0; s < SLOTS; s++) {
        STDL_ToneOn(s, period[s], 12);
    }
    if (STDL_AddVBL(drive) < 0) {
        printf("TC: no VBL slot: %s\n", STDL_GetError());
        return 1;
    }
    printf("TC: STDL_ToneOn at %p\n", (void *)STDL_ToneOn);
    printf("TC:start\n");
    fflush(stdout);
    STDL_Delay(20000);
    STDL_RemoveVBL(drive);
    STDL_ToneOff(-1);
    printf("TC: %u VBLs driven\n", (unsigned)step);
    printf("TC:done\n");
    STDL_Quit();
    return 0;
}
