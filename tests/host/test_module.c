/*
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
/*
 * STDL_Module against what ProTracker does with each row.
 *
 * Each test builds a module in memory, plays it on the voices and
 * calls the device's VBL through the fake TOS queue, as the interrupt
 * would, with the fake play head outside the ring so nothing is mixed
 * and a voice's position is where the player put it (but for the test
 * of a program's sounds over a song, which have to end). What each channel
 * plays is read from the player (its period and volume) and from the
 * voice it drives (its sample, position, step and volume).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdl/stdl.h>
#include "stdl_internal.h"
#include "ymtest.h"

extern int stdl_host_dma_running;
extern uint8_t stdl_vbl_hz;
extern void stdl_host_module_channel(int c, int *period, int *vol, int *sample);
extern int stdl_host_voice(int v, const int8_t **data, uint32_t *pos,
                           uint32_t *end, uint32_t *step, int *vol);

static int failures;

#define CHECK(cond, ...) do { \
    if (!(cond)) { \
        failures++; \
        printf("FAIL %s:%d: ", __FILE__, __LINE__); \
        printf(__VA_ARGS__); \
        printf("\n"); \
    } \
} while (0)

#define PAULA 3546895u

/* ---- a module, built in memory ---- */

#define MAXPAT  3
#define MAXDATA (4 * 65535 + 4096)

static uint8_t mod[1084 + MAXPAT * 1024 + MAXDATA];
static uint32_t slen[31];               /* each sample's bytes */
static int npat;

static void put16(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

/* NPAT patterns, the song's order SONG of LEN positions */
static void mk(int n, const uint8_t *song, int len)
{
    memset(mod, 0, sizeof(mod));
    memset(slen, 0, sizeof(slen));
    npat = n;
    memcpy(mod, "test", 4);
    mod[950] = (uint8_t)len;
    mod[951] = 127;
    memcpy(mod + 952, song, (size_t)len);
    memcpy(mod + 1080, "M.K.", 4);
}

static void mk_sample(int s, uint32_t bytes, uint32_t loop_off,
                      uint32_t loop_len, int finetune, int volume)
{
    uint8_t *h = mod + 20 + 30 * (s - 1);

    slen[s - 1] = bytes;
    put16(h + 22, bytes >> 1);
    h[24] = (uint8_t)finetune;
    h[25] = (uint8_t)volume;
    put16(h + 26, loop_off >> 1);
    put16(h + 28, loop_len >> 1);
}

static void mk_cell(int pat, int row, int c, int s, int period, int cmd,
                    int arg)
{
    uint8_t *p = mod + 1084 + pat * 1024 + row * 16 + c * 4;

    p[0] = (uint8_t)((s & 0xF0) | (period >> 8));
    p[1] = (uint8_t)period;
    p[2] = (uint8_t)(((s & 15) << 4) | cmd);
    p[3] = (uint8_t)arg;
}

/* where sample S's data lies in the module */
static const int8_t *sample_at(int s)
{
    uint32_t off = 1084 + (uint32_t)npat * 1024;
    int i;

    for (i = 0; i < s - 1; i++) {
        off += slen[i];
    }
    return (const int8_t *)(mod + off);
}

/* the module's bytes, its samples' data filled */
static uint32_t mk_bytes(void)
{
    uint32_t n = 1084 + (uint32_t)npat * 1024;
    int s;

    for (s = 0; s < 31; s++) {
        uint32_t i;

        for (i = 0; i < slen[s]; i++) {
            mod[n + i] = (uint8_t)(s * 16 + (i & 15));
        }
        n += slen[s];
    }
    return n;
}

/* ---- playing it ---- */

static void open_fresh(void)
{
    STDL_HaltModule();
    STDL_CloseVoices();
    CHECK(STDL_OpenVoices(6258) == 0, "open: %s", STDL_GetError());
    find_vbl();
    CHECK(vbl_fn != NULL, "no VBL slot claimed");
    stdl_host_dma_pos = 0;              /* outside the ring: no mixing */
}

static STDL_Module *play(int loops)
{
    STDL_Module *m;

    open_fresh();
    m = STDL_ModuleFromMemory(mod, mk_bytes());
    CHECK(m != NULL, "module refused: %s", STDL_GetError());
    if (m != NULL) {
        CHECK(STDL_PlayModule(m, loops) == 0, "play: %s", STDL_GetError());
    }
    return m;
}

static void vbls(int n)
{
    while (n-- > 0) {
        vbl_fn();
    }
}

/* the same with the play head moving, a 50th of a second at 6258Hz a
 * VBL, so the voices are mixed and their sounds run out */
static void vbls_mixed(int n)
{
    static uint32_t at;

    while (n-- > 0) {
        at = (at + 6258 / 50) % RING;
        tick_at(at);
    }
}

static int period_of(int c)
{
    int p, v, s;

    stdl_host_module_channel(c, &p, &v, &s);
    return p;
}

static int vol_of(int c)
{
    int p, v, s;

    stdl_host_module_channel(c, &p, &v, &s);
    return v;
}

typedef struct {
    int active, vol;
    const int8_t *data;
    uint32_t pos, end, step;
} vstate;

static vstate voice(int v)
{
    vstate s;

    s.active = stdl_host_voice(v, &s.data, &s.pos, &s.end, &s.step, &s.vol);
    return s;
}

/* the 16.16 step the voices want for a Paula period at their rate */
static uint32_t step_of(uint32_t period)
{
    return (uint32_t)(((uint64_t)PAULA << 16)
                      / ((uint64_t)stdl_voice_rate() * period));
}

/* ---- the tests ---- */

static void test_parse(void)
{
    static const uint8_t song[1] = { 0 };
    STDL_Module *m;
    uint32_t n;

    mk(1, song, 1);
    mk_sample(1, 1000, 0, 0, 0, 64);
    n = mk_bytes();
    m = STDL_ModuleFromMemory(mod, n);
    CHECK(m != NULL, "a module refused");
    STDL_FreeModule(m);
    CHECK(STDL_ModuleFromMemory(NULL, n) == NULL, "no module taken");
    CHECK(STDL_ModuleFromMemory(mod, 1083) == NULL, "a header cut short taken");
    CHECK(STDL_ModuleFromMemory(mod, 1084 + 1023) == NULL,
          "a pattern cut short taken");
    memcpy(mod + 1080, "6CHN", 4);
    CHECK(STDL_ModuleFromMemory(mod, n) == NULL, "six channels taken");
    memcpy(mod + 1080, "FLT4", 4);
    m = STDL_ModuleFromMemory(mod, n);
    CHECK(m != NULL, "FLT4 refused");
    STDL_FreeModule(m);
    mod[950] = 0;
    CHECK(STDL_ModuleFromMemory(mod, n) == NULL, "a song of no positions taken");
    mod[950] = 129;
    CHECK(STDL_ModuleFromMemory(mod, n) == NULL, "a song of 129 positions taken");

    /* a sample cut short by the file's end plays what is there */
    mk(1, song, 1);
    mk_sample(1, 1000, 0, 0, 0, 64);
    mk_cell(0, 0, 0, 1, 428, 0, 0);
    n = mk_bytes();
    open_fresh();
    m = STDL_ModuleFromMemory(mod, n - 400);
    CHECK(m != NULL && STDL_PlayModule(m, -1) == 0, "a short sample refused");
    vbls(1);
    {
        const vstate s = voice(0);

        CHECK(s.active && s.end == 600u << 16, "short sample: end %u",
              (unsigned)(s.end >> 16));
    }
    STDL_FreeModule(m);
}

static void test_samples(void)
{
    static const uint8_t song[1] = { 0 };
    STDL_Module *m;
    vstate s;

    mk(1, song, 1);
    mk_sample(1, 1000, 0, 0, 0, 64);        /* once */
    mk_sample(2, 1000, 200, 300, 0, 64);    /* a loop in the middle */
    mk_sample(3, 1000, 0, 2, 0, 64);        /* ProTracker's "no loop" */
    mk_sample(4, 2 * 65535, 70000, 2000, 0, 64);    /* past the voices' */
    mk_sample(5, 2 * 65535, 1000, 2000, 0, 64);
    mk_cell(0, 0, 0, 1, 428, 0, 0);
    mk_cell(0, 0, 1, 2, 428, 0, 0);
    mk_cell(0, 0, 2, 3, 428, 0, 0);
    mk_cell(0, 0, 3, 4, 428, 0, 0);
    mk_cell(0, 1, 3, 5, 428, 0, 0);
    m = play(-1);
    vbls(1);

    s = voice(0);
    CHECK(s.active, "sample 1 not playing");
    CHECK(s.data == sample_at(1), "sample 1: wrong data");
    CHECK(s.pos == 0, "sample 1: starts at %u", (unsigned)(s.pos >> 16));
    CHECK(s.end == 1000u << 16, "sample 1: end %u", (unsigned)(s.end >> 16));
    CHECK(s.step == step_of(428), "step %u, not %u", (unsigned)s.step,
          (unsigned)step_of(428));
    CHECK(s.vol == 32, "full volume is voice %d, not 32", s.vol);
    /* a loop ends the sample at the loop's end */
    s = voice(1);
    CHECK(s.active && s.data == sample_at(2), "sample 2 not playing");
    CHECK(s.end == 500u << 16, "sample 2: end %u, not the loop's 500",
          (unsigned)(s.end >> 16));
    s = voice(2);
    CHECK(s.active && s.end == 1000u << 16, "sample 3: end %u",
          (unsigned)(s.end >> 16));
    /* 65,535 bytes at most; a loop past them goes */
    s = voice(3);
    CHECK(s.active && s.end == 65535u << 16, "sample 4: end %u",
          (unsigned)(s.end >> 16));
    vbls(6);
    s = voice(3);
    CHECK(s.active && s.data == sample_at(5) && s.end == 3000u << 16,
          "sample 5: end %u, not the loop's 3000", (unsigned)(s.end >> 16));
    STDL_FreeModule(m);
}

static void test_rows(void)
{
    static const uint8_t song[2] = { 0, 1 };
    STDL_Module *m;

    /* speed 6 at tempo 125: a row every 6 VBLs */
    mk(2, song, 2);
    m = play(-1);
    CHECK(STDL_ModulePosition() == 0, "start at %x", STDL_ModulePosition());
    vbls(5);
    CHECK(STDL_ModulePosition() == 0, "row 0 after 5 VBLs: %x", STDL_ModulePosition());
    vbls(1);
    CHECK(STDL_ModulePosition() == 1, "row 1 after 6 VBLs: %x", STDL_ModulePosition());
    vbls(6 * 63);
    CHECK(STDL_ModulePosition() == 0x100, "position 1 after 64 rows: %x",
          STDL_ModulePosition());
    vbls(6 * 64);
    CHECK(STDL_ModulePosition() == 0 && STDL_PlayingModule(),
          "for ever: back to the start, %x", STDL_ModulePosition());
    STDL_FreeModule(m);
    CHECK(STDL_ModulePosition() == -1, "freed: still at %x", STDL_ModulePosition());

    /* F03: a row every 3 */
    mk(1, song, 1);
    mk_cell(0, 0, 2, 0, 0, 0xF, 3);
    m = play(-1);
    vbls(2);
    CHECK(STDL_ModulePosition() == 0, "speed 3: %x after 2", STDL_ModulePosition());
    vbls(1);
    CHECK(STDL_ModulePosition() == 1, "speed 3: %x after 3", STDL_ModulePosition());
    vbls(30);
    CHECK(STDL_ModulePosition() == 11, "speed 3: %x after 33", STDL_ModulePosition());
    STDL_FreeModule(m);

    /* FFA: tempo 250, two ticks a VBL after the first */
    mk(1, song, 1);
    mk_cell(0, 0, 0, 0, 0, 0xF, 0xFA);
    m = play(-1);
    vbls(30);
    CHECK(STDL_ModulePosition() == 9, "tempo 250: %x after 30", STDL_ModulePosition());
    vbls(1);
    CHECK(STDL_ModulePosition() == 10, "tempo 250: %x after 31", STDL_ModulePosition());
    STDL_FreeModule(m);

    /* F64: tempo 100, four ticks in five VBLs */
    mk(1, song, 1);
    mk_cell(0, 0, 0, 0, 0, 0xF, 100);
    m = play(-1);
    vbls(73);
    CHECK(STDL_ModulePosition() == 9, "tempo 100: %x after 73", STDL_ModulePosition());
    vbls(1);
    CHECK(STDL_ModulePosition() == 10, "tempo 100: %x after 74", STDL_ModulePosition());
    STDL_FreeModule(m);

    /* at 60Hz the tick is still 50 a second */
    mk(1, song, 1);
    stdl_vbl_hz = 60;
    m = play(-1);
    vbls(60);
    CHECK(STDL_ModulePosition() == 8, "60Hz: %x after a second", STDL_ModulePosition());
    STDL_FreeModule(m);
    stdl_vbl_hz = 50;
}

static void test_jumps(void)
{
    static const uint8_t song3[3] = { 0, 1, 2 };
    static const uint8_t song2[2] = { 0, 1 };
    STDL_Module *m;

    /* B02 forward, then to the end: once through is the song */
    mk(3, song3, 3);
    mk_cell(0, 0, 1, 0, 0, 0xB, 2);
    m = play(1);
    vbls(6);
    CHECK(STDL_ModulePosition() == 0x200, "B02: %x", STDL_ModulePosition());
    vbls(6 * 64 - 1);
    CHECK(STDL_PlayingModule(), "B02: ended a row early");
    vbls(1);
    CHECK(!STDL_PlayingModule(), "B02: still playing past the end");
    CHECK(STDL_ModulePosition() == -1, "ended: at %x", STDL_ModulePosition());
    STDL_FreeModule(m);

    /* D10: the next position's row 10, as decimal */
    mk(2, song2, 2);
    mk_cell(0, 0, 3, 0, 0, 0xD, 0x10);
    m = play(-1);
    vbls(6);
    CHECK(STDL_ModulePosition() == 0x10A, "D10: %x", STDL_ModulePosition());
    STDL_FreeModule(m);

    /* B00 at position 1 goes back: the song ends there */
    mk(2, song2, 2);
    mk_sample(1, 1000, 0, 0, 0, 64);
    mk_cell(0, 0, 0, 1, 428, 0, 0);
    mk_cell(1, 0, 0, 0, 0, 0xB, 0);
    m = play(2);
    vbls(6 * 64 + 6);
    CHECK(STDL_ModulePosition() == 0, "B00, twice: at %x", STDL_ModulePosition());
    vbls(6 * 64 + 6);
    CHECK(!STDL_PlayingModule(), "B00, twice: still playing");
    CHECK(!voice(0).active, "ended: a voice still playing");
    STDL_FreeModule(m);

    /* B01 at position 1 goes nowhere new: the song ends there too */
    mk(2, song2, 2);
    mk_cell(1, 0, 0, 0, 0, 0xB, 1);
    m = play(1);
    vbls(6 * 64 + 5);
    CHECK(STDL_PlayingModule(), "B01: ended a tick early");
    vbls(1);
    CHECK(!STDL_PlayingModule(), "B01: still playing");
    STDL_FreeModule(m);

    /* E60 and E62: rows 0 and 1 three times, then row 2 */
    mk(1, song2, 1);
    mk_cell(0, 0, 0, 0, 0, 0xE, 0x60);
    mk_cell(0, 1, 0, 0, 0, 0xE, 0x62);
    m = play(-1);
    {
        static const int want[7] = { 0, 1, 0, 1, 0, 1, 2 };
        int i;

        for (i = 0; i < 7; i++) {
            CHECK(STDL_ModulePosition() == want[i], "E6x: row %d is %x, not %d",
                  i, STDL_ModulePosition(), want[i]);
            vbls(6);
        }
    }
    STDL_FreeModule(m);

    /* EE2: row 0 three times as long */
    mk(1, song2, 1);
    mk_cell(0, 0, 0, 0, 0, 0xE, 0xE2);
    m = play(-1);
    vbls(17);
    CHECK(STDL_ModulePosition() == 0, "EE2: %x after 17", STDL_ModulePosition());
    vbls(1);
    CHECK(STDL_ModulePosition() == 1, "EE2: %x after 18", STDL_ModulePosition());
    vbls(6);
    CHECK(STDL_ModulePosition() == 2, "EE2: %x after 24", STDL_ModulePosition());
    STDL_FreeModule(m);
}

/* one row's note on channel 0 with an effect, sample 1 (1000 bytes,
 * volume 64, finetune FT) */
static STDL_Module *one(int ft, int period, int cmd, int arg)
{
    static const uint8_t song[1] = { 0 };

    mk(1, song, 1);
    mk_sample(1, 1000, 0, 0, ft, 64);
    mk_cell(0, 0, 0, 1, period, cmd, arg);
    return play(-1);
}

static void test_effects(void)
{
    static const uint8_t song[1] = { 0 };
    STDL_Module *m;
    vstate s;
    int i;

    /* volume: Cxx, and the player's own */
    mk(1, song, 1);
    mk_sample(1, 1000, 0, 0, 0, 40);
    mk_cell(0, 0, 0, 1, 428, 0, 0);
    mk_cell(0, 0, 1, 1, 428, 0xC, 0x20);
    mk_cell(0, 0, 2, 1, 428, 0xC, 0x50);
    m = play(-1);
    vbls(1);
    CHECK(voice(0).vol == 20, "sample's 40: voice %d", voice(0).vol);
    CHECK(voice(1).vol == 16, "C20: voice %d", voice(1).vol);
    CHECK(voice(2).vol == 32 && vol_of(2) == 64, "C50: %d, voice %d, not 64's",
          vol_of(2), voice(2).vol);
    CHECK(STDL_VolumeModule(64) == 128, "the default volume is not 128");
    CHECK(STDL_VolumeModule(-1) == 64, "volume not 64");
    vbls(1);
    CHECK(voice(0).vol == 10 && voice(1).vol == 8,
          "at 64: voices %d and %d", voice(0).vol, voice(1).vol);
    STDL_VolumeModule(128);
    STDL_FreeModule(m);

    /* A02: down 2 a tick after the first */
    m = one(0, 428, 0xA, 0x02);
    vbls(2);
    CHECK(vol_of(0) == 62, "A02: %d after a tick", vol_of(0));
    vbls(4);
    CHECK(vol_of(0) == 54 && voice(0).vol == 27, "A02: %d, voice %d",
          vol_of(0), voice(0).vol);
    STDL_FreeModule(m);

    /* 104: the period down 4 a tick; 1FF stops at B-3 */
    m = one(0, 428, 0x1, 0x04);
    vbls(6);
    CHECK(period_of(0) == 408, "104: %d", period_of(0));
    CHECK(voice(0).step == step_of(408), "104: the voice's step");
    STDL_FreeModule(m);
    m = one(0, 428, 0x1, 0xFF);
    vbls(3);
    CHECK(period_of(0) == 113, "1FF: %d", period_of(0));
    STDL_FreeModule(m);
    m = one(0, 428, 0x2, 0xFF);
    vbls(3);
    CHECK(period_of(0) == 856, "2FF: %d", period_of(0));
    STDL_FreeModule(m);

    /* 037: C-2, D#2, G-2 */
    m = one(0, 428, 0x0, 0x37);
    {
        static const int want[6] = { 428, 360, 285, 428, 360, 285 };

        for (i = 0; i < 6; i++) {
            vbls(1);
            CHECK(period_of(0) == want[i], "037 tick %d: %d", i, period_of(0));
            CHECK(voice(0).step == step_of((uint32_t)want[i]),
                  "037 tick %d: the voice's step", i);
        }
    }
    STDL_FreeModule(m);

    /* 448: speed 4, depth 8, the period up first */
    m = one(0, 428, 0x4, 0x48);
    {
        static const int want[4] = { 428, 428, 434, 439 };

        for (i = 0; i < 4; i++) {
            vbls(1);
            CHECK(period_of(0) == want[i], "448 tick %d: %d", i, period_of(0));
        }
    }
    STDL_FreeModule(m);

    /* 400 goes on with the last speed and depth; a new note starts
     * the wave again */
    mk(1, song, 1);
    mk_sample(1, 1000, 0, 0, 0, 64);
    mk_cell(0, 0, 0, 1, 428, 0x4, 0x48);
    mk_cell(0, 1, 0, 0, 0, 0x4, 0x00);
    mk_cell(0, 2, 0, 0, 428, 0x4, 0x00);
    m = play(-1);
    vbls(8);
    CHECK(period_of(0) == 442, "400 tick 1: %d", period_of(0));
    vbls(1);
    CHECK(period_of(0) == 439, "400 tick 2: %d", period_of(0));
    vbls(5);
    CHECK(period_of(0) == 428, "a new note's tick 1: %d", period_of(0));
    vbls(1);
    CHECK(period_of(0) == 434, "a new note's tick 2: %d", period_of(0));
    STDL_FreeModule(m);

    /* 4F8: the wave's second half takes the period down */
    m = one(0, 428, 0x4, 0xF8);
    {
        static const int want[6] = { 428, 428, 443, 431, 413, 422 };

        for (i = 0; i < 6; i++) {
            vbls(1);
            CHECK(period_of(0) == want[i], "4F8 tick %d: %d", i, period_of(0));
        }
    }
    STDL_FreeModule(m);

    /* E41, then 4F8: the ramp down, from the next note's start */
    mk(1, song, 1);
    mk_sample(1, 1000, 0, 0, 0, 64);
    mk_cell(0, 0, 0, 1, 428, 0xE, 0x41);
    mk_cell(0, 1, 0, 0, 428, 0x4, 0xF8);
    m = play(-1);
    vbls(6);
    {
        static const int want[6] = { 428, 428, 435, 443, 419, 427 };

        for (i = 0; i < 6; i++) {
            vbls(1);
            CHECK(period_of(0) == want[i], "E41 4F8 tick %d: %d", i, period_of(0));
        }
    }
    STDL_FreeModule(m);

    /* 7F8: the volume, by a depth twice vibrato's, both ways */
    mk(1, song, 1);
    mk_sample(1, 1000, 0, 0, 0, 32);
    mk_cell(0, 0, 0, 1, 428, 0x7, 0xF8);
    m = play(-1);
    {
        static const int want[6] = { 32, 32, 63, 38, 2, 20 };

        for (i = 0; i < 6; i++) {
            vbls(1);
            CHECK(vol_of(0) == want[i], "7F8 tick %d: %d", i, vol_of(0));
            CHECK(voice(0).vol == want[i] >> 1, "7F8 tick %d: voice %d",
                  i, voice(0).vol);
        }
    }
    STDL_FreeModule(m);

    /* 502 and 602 slide the volume as A02 does, beside the slide and
     * the vibrato they go on with */
    for (i = 0x5; i <= 0x6; i++) {
        mk(1, song, 1);
        mk_sample(1, 1000, 0, 0, 0, 64);
        mk_cell(0, 0, 0, 1, 428, 0, 0);
        mk_cell(0, 1, 0, 0, 0, i, 0x02);
        m = play(-1);
        vbls(8);
        CHECK(vol_of(0) == 62, "%X02: %d after a tick", i, vol_of(0));
        vbls(4);
        CHECK(vol_of(0) == 54, "%X02: %d", i, vol_of(0));
        STDL_FreeModule(m);
    }

    /* a period between two notes plays the first at or below it, as
     * ProTracker finds it, however near the one above is; at finetune
     * 1, that note's period in finetune 1's row */
    m = one(0, 427, 0, 0);
    vbls(1);
    CHECK(period_of(0) == 404, "427: %d, not C#2's 404", period_of(0));
    STDL_FreeModule(m);
    m = one(0, 405, 0, 0);
    vbls(1);
    CHECK(period_of(0) == 404, "405: %d, not C#2's 404", period_of(0));
    STDL_FreeModule(m);
    m = one(1, 420, 0, 0);
    vbls(1);
    CHECK(period_of(0) == 401, "420 at finetune 1: %d, not 401", period_of(0));
    STDL_FreeModule(m);
    m = one(0, 100, 0, 0);
    vbls(1);
    CHECK(period_of(0) == 113, "100: %d, not B-3's 113", period_of(0));
    STDL_FreeModule(m);

    /* 902: from byte 512; 905 is past a sample that does not loop */
    m = one(0, 428, 0x9, 0x02);
    vbls(1);
    s = voice(0);
    CHECK(s.active && s.pos == 512u << 16, "902: from %u",
          (unsigned)(s.pos >> 16));
    STDL_FreeModule(m);
    m = one(0, 428, 0x9, 0x05);
    vbls(1);
    CHECK(!voice(0).active, "905: playing past the end");
    STDL_FreeModule(m);

    /* 903 past the end of a sample that loops: from the loop */
    mk(1, song, 1);
    mk_sample(1, 1000, 200, 300, 0, 64);
    mk_cell(0, 0, 0, 1, 428, 0x9, 0x03);
    m = play(-1);
    vbls(1);
    s = voice(0);
    CHECK(s.active && s.pos == 200u << 16, "903 looped: from %u",
          (unsigned)(s.pos >> 16));
    STDL_FreeModule(m);

    /* EC2: silent at tick 2 */
    m = one(0, 428, 0xE, 0xC2);
    vbls(2);
    CHECK(voice(0).vol == 32, "EC2: cut at tick 1");
    vbls(1);
    CHECK(voice(0).vol == 0, "EC2: not cut at tick 2");
    STDL_FreeModule(m);

    /* ED3: the note at tick 3 */
    m = one(0, 428, 0xE, 0xD3);
    vbls(3);
    CHECK(!voice(0).active, "ED3: started before tick 3");
    vbls(1);
    CHECK(voice(0).active && period_of(0) == 428, "ED3: not started at tick 3");
    STDL_FreeModule(m);

    /* ED9 at speed 6 never plays its note, nor does ED0 next row */
    mk(1, song, 1);
    mk_sample(1, 1000, 0, 0, 0, 64);
    mk_cell(0, 0, 0, 1, 428, 0xE, 0xD9);
    mk_cell(0, 1, 0, 0, 0, 0xE, 0xD0);
    m = play(-1);
    vbls(12);
    CHECK(!voice(0).active, "ED9: played in the next row");
    STDL_FreeModule(m);

    /* E92: again at ticks 2 and 4 */
    m = one(0, 428, 0xE, 0x92);
    vbls(1);
    STDL_StopVoice(0);
    vbls(1);
    CHECK(!voice(0).active, "E92: again at tick 1");
    vbls(1);
    CHECK(voice(0).active, "E92: not again at tick 2");
    STDL_StopVoice(0);
    vbls(1);
    CHECK(!voice(0).active, "E92: again at tick 3");
    vbls(1);
    CHECK(voice(0).active, "E92: not again at tick 4");
    STDL_FreeModule(m);

    /* finetune: the sample's, then E5x's */
    m = one(1, 428, 0, 0);
    vbls(1);
    CHECK(period_of(0) == 425, "finetune 1: %d", period_of(0));
    STDL_FreeModule(m);
    m = one(15, 428, 0, 0);
    vbls(1);
    CHECK(period_of(0) == 431, "finetune -1: %d", period_of(0));
    STDL_FreeModule(m);
    m = one(0, 428, 0xE, 0x51);
    vbls(1);
    CHECK(period_of(0) == 425, "E51: %d", period_of(0));
    STDL_FreeModule(m);

    /* 302 to C#2 from C-2: no new start, two a tick, then held */
    mk(1, song, 1);
    mk_sample(1, 1000, 0, 0, 0, 64);
    mk_cell(0, 0, 0, 1, 428, 0, 0);
    mk_cell(0, 1, 0, 0, 404, 0x3, 0x02);
    mk_cell(0, 2, 0, 0, 0, 0x3, 0x10);
    m = play(-1);
    vbls(6);
    STDL_StopVoice(0);
    vbls(1);
    CHECK(!voice(0).active, "302: the note started again");
    CHECK(period_of(0) == 428, "302 tick 0: %d", period_of(0));
    vbls(5);
    CHECK(period_of(0) == 418, "302 tick 5: %d", period_of(0));
    vbls(6);
    CHECK(period_of(0) == 404, "310: %d, past the target", period_of(0));
    STDL_FreeModule(m);

    /* 3FF to 410 at finetune -1: its target found in the channel's own
     * row, one back from the first at or below, as ProTracker does -
     * C-2's 431 there, where the note 410 plays is C#2's 407 */
    mk(1, song, 1);
    mk_sample(1, 1000, 0, 0, 15, 64);
    mk_cell(0, 0, 0, 1, 856, 0, 0);
    mk_cell(0, 1, 0, 0, 410, 0x3, 0xFF);
    m = play(-1);
    vbls(1);
    CHECK(period_of(0) == 862, "C-1 at finetune -1: %d", period_of(0));
    vbls(11);
    CHECK(period_of(0) == 431, "3FF to 410 at finetune -1: %d, not 431",
          period_of(0));
    STDL_FreeModule(m);

    /* 037 after 104 took C-2 to 408: the notes from C#2, the first at
     * or below 408, not from C-2, and 408 itself each third tick */
    mk(1, song, 1);
    mk_sample(1, 1000, 0, 0, 0, 64);
    mk_cell(0, 0, 0, 1, 428, 0x1, 0x04);
    mk_cell(0, 1, 0, 0, 0, 0x0, 0x37);
    m = play(-1);
    vbls(6);
    {
        static const int want[5] = { 408, 339, 269, 408, 339 };

        for (i = 0; i < 5; i++) {
            vbls(1);
            CHECK(period_of(0) == want[i], "104 037 tick %d: %d", i, period_of(0));
        }
    }
    STDL_FreeModule(m);

    /* 3FF from C#2 down to C-2: there in a tick, and no further */
    mk(1, song, 1);
    mk_sample(1, 1000, 0, 0, 0, 64);
    mk_cell(0, 0, 0, 1, 404, 0, 0);
    mk_cell(0, 1, 0, 0, 428, 0x3, 0xFF);
    m = play(-1);
    vbls(8);
    CHECK(period_of(0) == 428, "3FF up: %d after a tick", period_of(0));
    vbls(1);
    CHECK(period_of(0) == 428, "3FF up: %d after two", period_of(0));
    STDL_FreeModule(m);
}

static void test_control(void)
{
    static const uint8_t song[1] = { 0 };
    STDL_Module *m;
    FILE *f;
    uint32_t n;

    /* paused, the voices stop; resumed, a looping sample starts again */
    mk(1, song, 1);
    mk_sample(1, 1000, 0, 0, 0, 64);
    mk_sample(2, 1000, 200, 800, 0, 64);
    mk_cell(0, 0, 0, 2, 428, 0, 0);
    mk_cell(0, 0, 1, 1, 428, 0, 0);
    m = play(-1);
    vbls(1);
    CHECK(voice(0).active && voice(1).active, "not playing");
    STDL_PauseModule();
    CHECK(STDL_PausedModule() && STDL_PlayingModule(), "not paused");
    CHECK(!voice(0).active && !voice(1).active, "paused: still sounding");
    vbls(20);
    CHECK(STDL_ModulePosition() == 0 && !voice(0).active, "paused: moved on");
    STDL_ResumeModule();
    CHECK(!STDL_PausedModule(), "still paused");
    vbls(1);
    CHECK(voice(0).active && voice(0).pos == 0, "resumed: the loop silent");
    CHECK(!voice(1).active, "resumed: a sample that ended again");

    /* halted, nothing; the voices closed, the song with them */
    STDL_HaltModule();
    CHECK(!STDL_PlayingModule() && !voice(0).active, "halted: still playing");
    CHECK(STDL_PlayModule(m, -1) == 0, "again: %s", STDL_GetError());
    STDL_CloseVoices();
    CHECK(!STDL_PlayingModule(), "voices closed: still playing");
    CHECK(STDL_PlayModule(m, -1) == -1, "played with the voices closed");
    /* a tick the program set since is its own: freeing leaves it */
    CHECK(STDL_OpenVoices(6258) == 0, "open: %s", STDL_GetError());
    find_vbl();
    STDL_SetVoiceTick(count_tick, NULL);
    STDL_FreeModule(m);
    vbls(1);
    CHECK(ticks_seen == 1, "freeing took the program's tick");

    /* from a file: its own copy */
    n = mk_bytes();
    f = fopen("test_module.tmp", "wb");
    CHECK(f != NULL, "cannot write test_module.tmp");
    if (f != NULL) {
        fwrite(mod, 1, n, f);
        fclose(f);
        m = STDL_LoadModule("test_module.tmp");
        CHECK(m != NULL, "LoadMod: %s", STDL_GetError());
        if (m != NULL) {
            vstate s;

            CHECK(STDL_PlayModule(m, -1) == 0, "play: %s", STDL_GetError());
            vbls(1);
            s = voice(0);
            CHECK(s.active && s.data != sample_at(2)
                  && memcmp(s.data, sample_at(2), 500) == 0,
                  "LoadMod: not its own copy of the sample");
            STDL_FreeModule(m);
            CHECK(!STDL_PlayingModule() && !voice(0).active,
                  "freed while playing: still playing");
        }
        remove("test_module.tmp");
    }
    CHECK(STDL_LoadModule("no_such.mod") == NULL, "a missing file loaded");
    STDL_CloseVoices();
}

/* the program's own tempo, as an Fxx would set it */
static void test_tempo(void)
{
    static const uint8_t song[1] = { 0 };
    STDL_Module *m;
    int first;

    mk(1, song, 1);
    mk_sample(1, 1000, 0, 0, 0, 64);
    mk_cell(0, 0, 0, 1, 428, 0xF, 1);       /* a row a tick */
    mk_cell(0, 60, 0, 0, 0, 0xF, 100);
    open_fresh();
    CHECK(STDL_TempoModule(200) == -1, "a tempo with nothing playing");
    m = play(-1);
    CHECK(STDL_TempoModule(-1) == 125, "a song starts at %d, not 125",
          STDL_TempoModule(-1));
    CHECK(STDL_TempoModule(250) == 125, "the old tempo not given back");
    CHECK(STDL_TempoModule(-1) == 250, "a query set it");
    vbls(1);
    first = STDL_ModulePosition();
    vbls(20);
    CHECK(STDL_ModulePosition() - first == 40, "at 250, %d rows in 20 VBLs, not 40",
          STDL_ModulePosition() - first);
    vbls(10);
    CHECK(STDL_TempoModule(-1) == 100, "the song's own Fxx left it at %d",
          STDL_TempoModule(-1));
    CHECK(STDL_TempoModule(5) == 100 && STDL_TempoModule(999) == 32
          && STDL_TempoModule(-1) == 255, "not kept to 32..255");
    STDL_PauseModule();
    CHECK(STDL_TempoModule(-1) == 255, "paused: no tempo");
    STDL_HaltModule();
    CHECK(STDL_PlayModule(m, -1) == 0 && STDL_TempoModule(-1) == 125,
          "played again: the last tempo kept");
    STDL_FreeModule(m);
    CHECK(STDL_TempoModule(-1) == -1, "halted: still a tempo");
}

/* a sound of the program's over the song: the voice is its own until
 * it ends, and the channel goes on under it */
static void test_shared(void)
{
    static const uint8_t song[1] = { 0 };
    static int8_t bang[2000], drone[1200];
    const uint32_t bang_step = (uint32_t)(((uint64_t)8000 << 16) / 6258);
    STDL_Module *m;
    vstate s;
    int i;

    /* a held note that slides, its loop past its attack, and a row of
     * short ones beside it, two ticks a row. The loops are of more than
     * the 1,024 frames under which the mixer plays a copy of its own,
     * so that a voice's data says whose sound it is */
    mk(1, song, 1);
    mk_sample(1, 2000, 800, 1200, 0, 64);
    mk_sample(2, 1000, 0, 0, 0, 64);
    mk_cell(0, 0, 0, 1, 428, 0xF, 2);
    for (i = 1; i < 60; i++) {
        mk_cell(0, i, 0, 0, 0, 1, 1);       /* up a period a tick */
    }
    for (i = 0; i < 60; i += 4) {
        mk_cell(0, i, 1, 2, 428, 0, 0);
    }
    m = play(-1);
    vbls_mixed(5);
    CHECK(voice(0).active && voice(0).data == sample_at(1), "not playing");

    STDL_SetVoice(0, bang, 2000, 0, 0, 8000, 60);
    STDL_SetVoice(1, bang, 2000, 0, 0, 8000, 50);
    for (i = 0; i < 12; i++) {              /* 2000 frames at 8000: 12.5 */
        vbls_mixed(1);
        s = voice(0);
        CHECK(s.active && s.data == bang, "VBL %d: the song took the voice", i);
        CHECK(s.step == bang_step, "VBL %d: the song's pitch on it", i);
        CHECK(s.vol == 60, "VBL %d: the song's volume on it: %d", i, s.vol);
        s = voice(1);
        CHECK(s.active && s.data == bang && s.vol == 50,
              "VBL %d: a note started over it", i);
    }
    CHECK(STDL_ModulePosition() >= 7, "the song stopped under it");
    for (i = 0; i < 12 && voice(0).data == bang; i++) {
        vbls_mixed(1);
    }
    s = voice(0);
    CHECK(s.active && s.data == sample_at(1), "the held note not back");
    CHECK(s.pos >> 16 >= 800, "the held note back from its start: %u",
          (unsigned)(s.pos >> 16));
    CHECK(s.step == step_of((uint32_t)period_of(0)), "back at another pitch");
    CHECK(period_of(0) < 428 - 5, "its slide stopped under the sound");
    CHECK(s.vol == 32, "back at volume %d", s.vol);
    for (i = 0; i < 10 && voice(1).data == bang; i++) {
        vbls_mixed(1);
    }
    s = voice(1);
    CHECK(s.data == sample_at(2) && s.active, "the next note not played");
    CHECK((STDL_ModulePosition() & 3) == 0,
          "a sample that plays once back before its next note, at row %d",
          STDL_ModulePosition());

    /* stopped, the voice goes back; the song halted or paused, a sound
     * plays on, one that loops as well */
    STDL_SetVoice(0, drone, 1200, 0, 1200, 6258, 64);
    vbls_mixed(40);
    CHECK(voice(0).data == drone && voice(0).active, "a looping sound taken over");
    STDL_StopVoice(0);
    vbls_mixed(2);
    CHECK(voice(0).data == sample_at(1) && voice(0).active,
          "stopped, the voice not given back");
    STDL_SetVoice(0, drone, 1200, 0, 1200, 6258, 64);
    STDL_PauseModule();
    CHECK(voice(0).active && voice(0).data == drone, "the pause stopped a sound");
    CHECK(!voice(1).active, "the pause left the song's voice");
    STDL_ResumeModule();
    vbls_mixed(2);
    CHECK(voice(0).active && voice(0).data == drone, "the resume took the voice");
    STDL_HaltModule();
    CHECK(voice(0).active && voice(0).data == drone, "the halt stopped a sound");

    /* what sounded before the song gives way to its first note */
    CHECK(STDL_PlayModule(m, -1) == 0, "again: %s", STDL_GetError());
    vbls_mixed(1);
    CHECK(voice(0).data == sample_at(1), "a sound from before kept its voice");
    STDL_FreeModule(m);
}

int main(void)
{
    STDL_Init(0);
    stdl.mach.is_ste = 1;
    stdl.mach.has_dma_sound = 1;

    test_parse();
    test_samples();
    test_rows();
    test_jumps();
    test_effects();
    test_control();
    test_tempo();
    test_shared();
    STDL_HaltModule();
    STDL_CloseVoices();
    if (failures != 0) {
        printf("test_module: %d failure(s)\n", failures);
        return 1;
    }
    printf("test_module: ok\n");
    return 0;
}
