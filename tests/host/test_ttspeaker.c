/*
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
/*
 * A TT's internal speaker (ttspeaker.c, and stdl_internal.h's apply
 * and restore, which video.c's STDL_Init and release_hardware call
 * and this test calls as they do): bit 6 of the YM's port A, set for
 * off. Port A is a byte of its own on the host, so every check here
 * reads what the chip would hold: bit 6 as asked, every other bit as
 * it stood, the latch moved off port A, and nothing at all on a
 * machine that is not a TT.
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

#define OFF STDL_TTSPK_OFF

/* STDL_Init and release_hardware, as far as the speaker goes */
static void init(int tt)
{
    memset(&stdl, 0, sizeof(stdl));
    stdl.mach.is_tt = (uint8_t)tt;
    stdl.old_ttspk = stdl_ttspk_apply();
    stdl.initialised = 1;
}

static void quit(void)
{
    stdl_ttspk_restore();
    stdl.initialised = 0;
}

int main(void)
{
    int was;

    /* before any init: the setting, off, and the chip left alone */
    stdl_host_ym_porta = 0x27;          /* a drive selected, strobe up */
    stdl_host_ym_sel = 3;
    CHECK(STDL_UseTTSpeaker(-1) == 0, "default not off");
    CHECK(stdl_host_ym_porta == 0x27 && stdl_host_ym_sel == 3,
          "a query before init touched the chip: %02x, sel %d",
          stdl_host_ym_porta, stdl_host_ym_sel);

    /* a TT as TOS leaves it, speaker on: STDL_Init turns it off and
     * keeps the rest of port A */
    init(1);
    CHECK(stdl_host_ym_porta == (0x27 | OFF),
          "init: port A %02x, wanted %02x", stdl_host_ym_porta,
          0x27 | OFF);
    CHECK(stdl.old_ttspk == 0, "init kept %d, wanted 0 (on)",
          stdl.old_ttspk);
    CHECK(stdl_host_ym_sel == 8, "latch left on %d", stdl_host_ym_sel);
    CHECK(STDL_UseTTSpeaker(-1) == 0, "query after init: not off");

    /* TOS moves the floppy selects while the program runs; switching
     * the speaker keeps what they are now */
    stdl_host_ym_porta = (uint8_t)((stdl_host_ym_porta & ~7u) | 0x05);
    was = STDL_UseTTSpeaker(1);
    CHECK(was == 0, "on: returned %d, wanted 0", was);
    CHECK(stdl_host_ym_porta == 0x25, "on: port A %02x, wanted 25",
          stdl_host_ym_porta);
    CHECK(STDL_UseTTSpeaker(-1) == 1, "query: not on");
    CHECK(stdl_host_ym_porta == 0x25, "a query changed port A");
    was = STDL_UseTTSpeaker(0);
    CHECK(was == 1 && stdl_host_ym_porta == (0x25 | OFF),
          "off: returned %d, port A %02x", was, stdl_host_ym_porta);

    /* the query reads the chip, not the setting: a speaker someone
     * else switched is reported as it is */
    stdl_host_ym_porta &= (uint8_t)~OFF;
    CHECK(STDL_UseTTSpeaker(-1) == 1, "query did not read the chip");
    stdl_host_ym_porta |= OFF;

    /* the exit: bit 6 back as found, the rest as it stands */
    stdl_host_ym_porta = (uint8_t)((stdl_host_ym_porta & ~7u) | 0x06);
    quit();
    CHECK(stdl_host_ym_porta == 0x26, "exit: port A %02x, wanted 26",
          stdl_host_ym_porta);
    CHECK(stdl.old_ttspk == -1, "exit kept %d", stdl.old_ttspk);
    CHECK(stdl_host_ym_sel == 8, "exit left the latch on %d",
          stdl_host_ym_sel);
    /* a second release (the terminate path after STDL_Quit) changes
     * nothing */
    stdl_host_ym_porta |= OFF;
    stdl_ttspk_restore();
    CHECK(stdl_host_ym_porta == (0x26 | OFF), "second exit wrote");
    stdl_host_ym_porta = 0x26;

    /* after the exit the call only records: the setting, off, last
     * asked */
    CHECK(STDL_UseTTSpeaker(-1) == 0, "after exit: not the setting");
    CHECK(stdl_host_ym_porta == 0x26, "after exit: port A touched");

    /* asked on before init: STDL_Init leaves it on, and the exit
     * leaves it as found - here, off, as a user had it */
    was = STDL_UseTTSpeaker(1);
    CHECK(was == 0 && stdl_host_ym_porta == 0x26,
          "on before init: returned %d, port A %02x", was,
          stdl_host_ym_porta);
    stdl_host_ym_porta = 0x26 | OFF;
    init(1);
    CHECK(stdl_host_ym_porta == 0x26, "init asked on: port A %02x",
          stdl_host_ym_porta);
    CHECK(stdl.old_ttspk == OFF, "init asked on kept %d",
          stdl.old_ttspk);
    quit();
    CHECK(stdl_host_ym_porta == (0x26 | OFF),
          "exit: the user's off not put back: %02x", stdl_host_ym_porta);

    /* not a TT: nothing touches port A, whatever is asked */
    stdl_ttspk_on = 0;
    stdl_host_ym_porta = 0x07;
    stdl_host_ym_sel = 2;
    init(0);
    CHECK(stdl.old_ttspk == -1, "not a TT: kept %d", stdl.old_ttspk);
    was = STDL_UseTTSpeaker(1);
    CHECK(was == 0, "not a TT: returned %d, wanted the setting", was);
    CHECK(STDL_UseTTSpeaker(-1) == 1, "not a TT: setting not kept");
    STDL_UseTTSpeaker(0);
    quit();
    CHECK(stdl_host_ym_porta == 0x07 && stdl_host_ym_sel == 2,
          "not a TT: port A %02x, sel %d", stdl_host_ym_porta,
          stdl_host_ym_sel);

    if (failures) {
        printf("test_ttspeaker: %d failure(s)\n", failures);
        return 1;
    }
    printf("test_ttspeaker: ok\n");
    return 0;
}
