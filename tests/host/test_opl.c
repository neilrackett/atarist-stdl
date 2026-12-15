/*
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
/*
 * STDL_Opl against the host YM register file, with the real tone.c,
 * ym.c and sfx.c linked: a key-on landing at the OPL pitch and the
 * carrier's volume, modulator levels ignored, a level or F-number
 * change while keyed bending in place, a rewritten key-on not
 * restriking, operator offsets mapping to the right channel, key-off
 * freeing the voice, and reset keying everything off while leaving
 * the program's own slots alone. Then an SBLA cookie: writes and
 * delays passed through untouched with the YM left alone, the DMA
 * claimed at STDL_OplRate's rate and given back, a reset reopening
 * it, the exit closing it; the mix output at the voices' rate while
 * they are open, its read handed to the mixer; the voices opening and
 * closing moving it between the two without closing it; the volume;
 * a program's own mixer, read through STDL_OplRead whoever has the
 * DMA; and the cover kept where the cookie is too old, has no OPL, has
 * no DMA to play through, or the DMA is a sample's.
 */
#include <stdio.h>
#include <string.h>
#include <stdl/stdl.h>
#include "stdl_internal.h"
#include "ymtest.h"

static int failures;

#define CHECK(cond, ...) do { \
    if (!(cond)) { \
        failures++; \
        printf("FAIL %s:%d: ", __FILE__, __LINE__); \
        printf(__VA_ARGS__); \
        printf("\n"); \
    } \
} while (0)

/* key channel ch at block 4 with F-number fnum */
static void key_on(int ch, int fnum)
{
    STDL_OplWrite((uint8_t)(0xA0 + ch), (uint8_t)(fnum & 0xFF));
    STDL_OplWrite((uint8_t)(0xB0 + ch),
                  (uint8_t)(0x20 | (4 << 2) | ((fnum >> 8) & 3)));
}


/* A stand-in SBLA: what it was asked, in order. */
typedef struct {
    uint32_t magic;
    uint16_t version, backend;
    uint32_t flags;
    void (*write)(long, long);
    long (*status)(void);
    void *stats, *log;
    long (*open_as)(long, long);
    void (*close)(void);
    void (*delay)(long);
    long (*read)(void *, long);
    const void *levels;
} fake_sbla;

extern const void *stdl_host_sbla;
static long calls[512][3];
static int ncalls;
static long open_result;

static void note(long what, long a, long b)
{
    if (ncalls < 512) {
        calls[ncalls][0] = what;
        calls[ncalls][1] = a;
        calls[ncalls][2] = b;
        ncalls++;
    }
}
static void f_write(long reg, long val) { note('W', reg, val); }
static void f_close(void) { note('C', 0, 0); }
static void f_delay(long us) { note('D', us, 0); }
/* the rate asked for, unless open_result says otherwise */
static long f_open_as(long out, long hz)
{
    note('O', out, hz);
    return open_result ? open_result : hz;
}
static long f_read(void *dst, long frames)
{
    (void)dst;
    return frames;
}

static fake_sbla api = {
    0x53424C41UL, 2, 1, 2 | 4 | 8, f_write, NULL, NULL, NULL,
    f_open_as, f_close, f_delay, f_read, NULL
};

/* the cover's state now: nothing keyed, the mixer all off */
static int ym_quiet(void)
{
    return STDL_ToneActive(-1) == 0;
}

int main(void)
{
    memset((void *)stdl_host_ym, 0, sizeof(stdl_host_ym));
    stdl_host_ym[7] = 0xFF;

    /* A4: F-number 0x244 at block 4 is 440Hz, period 284; the
     * carrier level 8 is volume 13 */
    STDL_OplWrite(0x43, 0x08);
    key_on(0, 0x244);
    find_vbl();
    CHECK(vbl_fn != NULL, "no VBL slot claimed");
    vbl_fn();
    CHECK(voice_period(0) == 284, "A period %u", voice_period(0));
    CHECK(stdl_host_ym[8] == 13, "A volume %u", stdl_host_ym[8]);
    CHECK(STDL_ToneActive(0) == 1, "slot 0 not keyed");

    /* the modulator's level is not the note's volume */
    STDL_OplWrite(0x40, 0x3F);
    vbl_fn();
    CHECK(stdl_host_ym[8] == 13, "modulator level changed volume");

    /* a level change while keyed: in place, same voice */
    STDL_OplWrite(0x43, 0x20);
    vbl_fn();
    CHECK(stdl_host_ym[8] == 7 && voice_period(0) == 284,
          "level change: %u/%u", voice_period(0), stdl_host_ym[8]);

    /* an F-number change while keyed bends: 0x260 is 461Hz, 271 */
    STDL_OplWrite(0xA0, 0x60);
    vbl_fn();
    CHECK(voice_period(0) == 271, "bend: A period %u", voice_period(0));

    /* rewriting the key-on register does not restrike: channel 0
     * stays the oldest and is the one a fourth note displaces */
    key_on(1, 0x244);
    key_on(2, 0x244);
    vbl_fn();
    STDL_OplWrite(0xB0, 0x20 | (4 << 2) | 2);
    key_on(3, 0x159);                   /* 345 * 49716 >> 16 = 261Hz */
    vbl_fn();
    CHECK(voice_period(0) == 478, "channel 3 should take A: %u",
          voice_period(0));
    CHECK(voice_period(1) == 284 && voice_period(2) == 284,
          "channels 1 and 2 should keep their voices");
    CHECK(STDL_ToneActive(0), "channel 0 should still be keyed");

    /* key-off frees a voice and the displaced note returns to it */
    STDL_OplWrite(0xB1, (4 << 2) | 2);
    vbl_fn();
    CHECK(!STDL_ToneActive(1), "channel 1 still keyed");
    CHECK(voice_period(1) == 271, "channel 0 should return on B: %u",
          voice_period(1));

    /* a carrier level of 60 is silence on the YM, so the channel
     * gives its voice up rather than holding one at volume 0 and
     * evicting something audible (0x4B is channel 3's carrier) */
    STDL_OplWrite(0x4B, 0x3C);          /* channel 3: volume 0       */
    vbl_fn();
    CHECK(!STDL_ToneActive(3), "channel 3 should be off at level 60");
    CHECK(voice_period(1) == 271 && voice_period(2) == 284,
          "channels 0 and 2 must keep their voices");

    /* operator offsets: 0x53 is channel 6's carrier */
    STDL_OplWrite(0x53, 0x04);          /* channel 6: volume 14      */
    key_on(6, 0x244);
    vbl_fn();
    CHECK(voice_period(0) == 284 && stdl_host_ym[8] == 14,
          "channel 6 should take the freed voice: %u/%u",
          voice_period(0), stdl_host_ym[8]);

    /* and a level rising off silence brings the channel back, since
     * the game never keyed it off */
    STDL_OplWrite(0x4B, 0x08);          /* channel 3: volume 13      */
    vbl_fn();
    CHECK(STDL_ToneActive(3),
          "channel 3 should return when its level rises");

    /* rhythm and timbre registers are ignored */
    STDL_OplWrite(0xBD, 0x3F);
    STDL_OplWrite(0x20, 0x21);
    STDL_OplWrite(0xE0, 0x03);
    vbl_fn();
    CHECK(STDL_ToneActive(-1) == 4, "keyed %d, expected 4",
          STDL_ToneActive(-1));

    /* a slot keyed off behind the translator (the program's own
     * ToneOff at a level change) is seen: the next key-on restrikes */
    STDL_ToneOff(-1);
    vbl_fn();
    STDL_OplWrite(0xB0, 0x20 | (4 << 2) | 2);   /* same key-on again */
    vbl_fn();
    CHECK(STDL_ToneActive(0) && voice_period(0) == 271,
          "key-on after a foreign ToneOff should restrike: %u",
          voice_period(0));
    key_on(1, 0x244);
    key_on(6, 0x244);
    vbl_fn();

    /* reset keys the channels off but leaves the program's slot */
    STDL_ToneOn(9, 125, 12);
    STDL_OplReset();
    vbl_fn();
    CHECK(STDL_ToneActive(-1) == 1 && STDL_ToneActive(9),
          "reset should leave only slot 9 keyed");
    key_on(0, 0x244);                   /* state cleared: level 0    */
    vbl_fn();
    CHECK(STDL_ToneActive(0) && STDL_ToneActive(-1) == 2,
          "channel 0 after reset");
    STDL_ToneOff(-1);
    vbl_fn();
    CHECK(stdl_host_ym[7] == 0xFF, "mixer %02x", stdl_host_ym[7]);

    /* ---- an SBLA cookie ---- */
    stdl_host_sbla = &api;
    open_result = 0;
    stdl.dma_owner = STDL_DMA_FREE;
    ncalls = 0;
    STDL_OplReset();
    CHECK(ncalls == 1 && calls[0][0] == 'O' && calls[0][1] == 1
          && calls[0][2] == 12517, "reset should open the DMA at 12517");
    CHECK(STDL_OplIsFM() == 1, "not FM with the cookie");
    CHECK(stdl.dma_owner == STDL_DMA_OPL, "DMA owner %u", stdl.dma_owner);
    CHECK(stdl_shutdown_opl != NULL, "no shutdown hook");
    CHECK(stdl_opl_move != NULL && stdl_opl_mix == NULL,
          "the move set, no mix");
    ncalls = 0;
    STDL_OplWrite(0x43, 0x08);
    key_on(0, 0x244);
    STDL_OplWrite(0x20, 0x21);          /* timbre: the cover drops it */
    STDL_OplDelay(1786);
    vbl_fn();
    CHECK(ncalls == 5, "calls %d", ncalls);
    CHECK(calls[0][0] == 'W' && calls[0][1] == 0x43 && calls[0][2] == 8,
          "first write");
    CHECK(calls[1][1] == 0xA0 && calls[1][2] == 0x44, "F-number write");
    CHECK(calls[2][1] == 0xB0 && calls[2][2] == (0x20 | (4 << 2) | 2),
          "key-on write");
    CHECK(calls[3][1] == 0x20 && calls[3][2] == 0x21, "timbre write");
    CHECK(calls[4][0] == 'D' && calls[4][1] == 1786, "delay");
    CHECK(ym_quiet(), "the YM should play nothing with the cookie");

    /* the voices open: the DMA theirs to take, writes meanwhile going
     * straight out, then the music moved into them at their rate */
    ncalls = 0;
    stdl_opl_move(1);
    CHECK(ncalls == 0 && stdl.dma_owner == STDL_DMA_FREE,
          "the DMA not free for the voices");
    STDL_OplWrite(0x60, 0xF2);          /* from the replay interrupt  */
    vbl_fn();
    CHECK(ncalls == 1 && calls[0][0] == 'W' && ym_quiet(),
          "a write while moving did not go out");
    stdl.dma_owner = STDL_DMA_VOICES;
    stdl_voice_hz = 6258;
    stdl_opl_move(0);
    CHECK(ncalls == 2 && calls[1][0] == 'O' && calls[1][1] == 4
          && calls[1][2] == 6258, "not moved into the voices at 6258");
    CHECK(stdl_opl_mix == f_read, "the mixer has no read");
    CHECK(STDL_OplIsFM() && stdl.dma_owner == STDL_DMA_VOICES,
          "the voices keep the DMA");

    /* a reset with the voices open opens the mix again */
    ncalls = 0;
    STDL_OplReset();
    CHECK(ncalls == 2 && calls[0][0] == 'C' && calls[1][0] == 'O'
          && calls[1][1] == 4, "a reset in the voices");

    /* the voices close: back on the DMA, at the rate asked for */
    CHECK(STDL_OplRate(6000) == 12517, "the rate");
    CHECK(STDL_OplRate(-1) == 6000, "the rate asked for");
    ncalls = 0;
    stdl.dma_owner = STDL_DMA_FREE;
    stdl_voice_hz = 0;
    stdl_opl_move(0);
    CHECK(ncalls == 1 && calls[0][0] == 'O' && calls[0][1] == 1
          && calls[0][2] == 6000, "not moved back to the DMA at 6000");
    CHECK(stdl_opl_mix == NULL && stdl.dma_owner == STDL_DMA_OPL,
          "the DMA not the OPL's again");
    (void)STDL_OplRate(12517);

    /* the voices at a rate the cookie will not play: closed, the cover */
    stdl_opl_move(1);
    stdl.dma_owner = STDL_DMA_VOICES;
    stdl_voice_hz = 50066;
    open_result = 25033;
    ncalls = 0;
    stdl_opl_move(0);
    CHECK(!STDL_OplIsFM() && stdl_opl_mix == NULL && stdl_opl_move == NULL,
          "the wrong rate kept");
    CHECK(ncalls >= 2 && calls[0][0] == 'O' && calls[ncalls - 1][0] == 'C',
          "a session at the wrong rate left open");
    key_on(1, 0x244);
    vbl_fn();
    CHECK(STDL_ToneActive(1), "the cover did not take the music");
    STDL_ToneOff(-1);
    vbl_fn();
    stdl.dma_owner = STDL_DMA_FREE;
    stdl_voice_hz = 0;
    open_result = 0;

    /* the volume */
    CHECK(STDL_OplVolume(32) == 64 && stdl_opl_vol == 32, "volume 32");
    CHECK(STDL_OplVolume(100) == 32 && STDL_OplVolume(-1) == 64,
          "volume clamped");

    /* a second reset closes and opens afresh */
    STDL_OplReset();
    ncalls = 0;
    STDL_OplReset();
    CHECK(ncalls == 2 && calls[0][0] == 'C' && calls[1][0] == 'O',
          "reset should close then open");
    CHECK(stdl.dma_owner == STDL_DMA_OPL, "DMA kept across reset");

    /* the exit closes it and gives the DMA back */
    ncalls = 0;
    stdl_shutdown_opl();
    CHECK(ncalls == 1 && calls[0][0] == 'C', "exit should close");
    CHECK(STDL_OplIsFM() == 0 && stdl.dma_owner == STDL_DMA_FREE,
          "exit should leave the cover and a free DMA");
    CHECK(stdl_shutdown_opl == NULL, "hook left set");

    /* no DMA output here: the cover, the DMA untouched */
    open_result = -2;
    ncalls = 0;
    STDL_OplReset();
    CHECK(STDL_OplIsFM() == 0 && stdl.dma_owner == STDL_DMA_FREE,
          "no DMA output should mean the cover");
    CHECK(stdl_opl_move == NULL, "a move with nothing to move");
    open_result = 0;

    /* the DMA a sample's: not even asked */
    stdl.dma_owner = STDL_DMA_SAMPLE;
    ncalls = 0;
    STDL_OplReset();
    CHECK(ncalls == 0 && STDL_OplIsFM() == 0, "a sample owns the DMA");
    stdl.dma_owner = STDL_DMA_FREE;

    /* the program's own mixer, the DMA a sample's: the mix at its rate,
     * read through STDL_OplRead, and the voices leave it alone */
    stdl.dma_owner = STDL_DMA_SAMPLE;
    CHECK(STDL_OplOwnMix(12517) == 0, "own mix was set");
    ncalls = 0;
    STDL_OplReset();
    CHECK(ncalls == 1 && calls[0][0] == 'O' && calls[0][1] == 4
          && calls[0][2] == 12517, "own mix not opened at 12517");
    CHECK(STDL_OplIsFM() && stdl_opl_mix == NULL
          && stdl.dma_owner == STDL_DMA_SAMPLE, "own mix took the DMA");
    {
        int8_t buf[64];

        CHECK(STDL_OplRead(buf, 64) == 64, "own read");
    }
    ncalls = 0;
    stdl_opl_move(1);
    stdl_voice_hz = 6258;
    stdl_opl_move(0);
    CHECK(ncalls == 0 && STDL_OplIsFM(), "own mix moved by the voices");
    stdl_voice_hz = 0;
    STDL_OplWrite(0xBD, 0x20);
    CHECK(ncalls == 1 && calls[0][0] == 'W', "own mix write");
    ncalls = 0;
    stdl_shutdown_opl();
    {
        int8_t buf[4] = { 1, 2, 3, 4 };

        CHECK(STDL_OplRead(buf, 4) == 0 && buf[0] == 0 && buf[3] == 0,
              "a read with no OPL is not silence");
    }
    /* at a rate the cookie will not play: the cover */
    open_result = 25033;
    STDL_OplReset();
    CHECK(!STDL_OplIsFM(), "own mix at the wrong rate kept");
    open_result = 0;
    CHECK(STDL_OplOwnMix(0) == 12517 && STDL_OplOwnMix(-1) == 0,
          "own mix rate");
    stdl.dma_owner = STDL_DMA_FREE;
    ncalls = 0;

    /* the emulator's version 1, and an OPL-less one: the cover */
    api.version = 1;
    STDL_OplReset();
    CHECK(ncalls == 0 && STDL_OplIsFM() == 0, "version 1 opened");
    api.version = 2;
    api.flags = 1;
    STDL_OplReset();
    CHECK(ncalls == 0 && STDL_OplIsFM() == 0, "no-OPL cookie opened");
    api.flags = 2 | 4 | 8;

    /* and with the cover back, a key-on is heard on the YM again */
    key_on(0, 0x244);
    vbl_fn();
    CHECK(STDL_ToneActive(0), "the cover after the cookie");
    STDL_ToneOff(-1);
    vbl_fn();
    stdl_host_sbla = NULL;

    stdl_shutdown_music();
    if (failures == 0) {
        printf("test_opl: all checks passed\n");
        return 0;
    }
    printf("test_opl: %d failure(s)\n", failures);
    return 1;
}
