/*
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
/*
 * STDL_Voice mixer against hand-computed expectations.
 *
 * The host stubs stand in for the hardware: the fake DMA records the
 * ring the device programs and the test steers the fake frame
 * counter, then invokes the device's VBL callback through the fake
 * TOS queue - the same call path as the interrupt. Covers the
 * volume table, resampling steps, one-shot end, loop confinement,
 * multi-voice summing, ring chase logic and the sequencer tick.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdl/stdl.h>
#include "stdl_internal.h"
#include "ymtest.h"

extern int stdl_host_dma_running;
extern uint32_t stdl_host_dma_bytes;

extern const int8_t *stdl_host_voltab(void);
extern uint32_t stdl_voice_late;

static int failures;

#define CHECK(cond, ...) do { \
    if (!(cond)) { \
        failures++; \
        printf("FAIL %s:%d: ", __FILE__, __LINE__); \
        printf(__VA_ARGS__); \
        printf("\n"); \
    } \
} while (0)

static void open_fresh(void)
{
    STDL_CloseVoices();
    CHECK(STDL_OpenVoices(6258) == 0, "open: %s", STDL_GetError());
    find_vbl();
    CHECK(vbl_fn != NULL, "no VBL slot claimed");
    CHECK(stdl_host_dma_running, "DMA not started");
}

/* the comparison tests' random numbers: the usual LCG, 24 bits */
static uint32_t rnd_seed;
static uint32_t rnd(void)
{
    rnd_seed = rnd_seed * 1103515245u + 12345u;
    return rnd_seed >> 8;
}

static void fill_random(int8_t *p, int n)
{
    while (n-- > 0) {
        *p++ = (int8_t)(rnd() >> 8);
    }
}

/* a voice for the comparison tests, as STDL_SetVoice takes it */
typedef struct {
    const int8_t *data;
    uint32_t len, loop, llen, freq;
    uint8_t vol;
} vcase;

static void start_voices(const vcase *c, int nv)
{
    int v;
    for (v = 0; v < nv; v++) {
        STDL_SetVoice(v, c[v].data, c[v].len, c[v].loop, c[v].llen, c[v].freq, c[v].vol);
    }
}

/* blocks [from, to) mixed as the interrupt would, the ring after each
 * into out[k] */
static void mix_blocks(int8_t (*out)[RING], int from, int to)
{
    int k;
    for (k = from; k < to; k++) {
        tick_at((uint32_t)(k % 4) * BLOCK);
        memcpy(out[k], ring_base(), RING);
    }
}

/* opl.c's side, faked: the music a constant 100, and the moves asked
 * for, a digit each (2 before, 1 after) */
static long opl_reads;
static int move_log;

static long fake_opl(void *dst, long frames)
{
    memset(dst, 100, (size_t)frames);
    opl_reads += frames;
    return frames;
}

static void fake_move(int before)
{
    move_log = move_log * 16 + before + 1;
}

/* the samples rewritten where they are */
static void flip_samples(int8_t (*s)[4000], int nv)
{
    int v, i;
    for (v = 0; v < nv; v++) {
        for (i = 0; i < 4000; i++) {
            s[v][i] ^= 0x55;
        }
    }
}

int main(void)
{
    static int8_t ramp[256];
    static int8_t looped[16];
    static int8_t plus[64], minus[64];
    const int8_t *r;
    int i, j;

    STDL_Init(0);
    stdl.mach.is_ste = 1;
    stdl.mach.has_dma_sound = 1;

    for (i = 0; i < 256; i++) {
        ramp[i] = (int8_t)((i & 63) - 32);
    }
    for (i = 0; i < 16; i++) {
        looped[i] = (int8_t)(10 + i * 4);
    }
    memset(plus, 64, sizeof(plus));
    memset(minus, -64, sizeof(minus));

    CHECK(!STDL_VoicesOpen(), "voices open before OpenVoices");
    open_fresh();
    CHECK(STDL_VoicesOpen(), "VoicesOpen after open");
    CHECK(STDL_OpenVoices(6258) < 0, "double open accepted");

    /* one-shot ramp at the device rate, full volume: mixed value is
     * the sample halved toward zero, and the voice ends exactly at
     * len. Halved, not quartered, since v1.8.1 reserves headroom
     * for two voices rather than four; and toward zero rather than
     * >>1, because an arithmetic shift is a floor and the table is
     * symmetric about zero. */
    STDL_SetVoice(0, ramp, 256, 0, 0, 6258, 64);
    CHECK(STDL_VoiceActive(0), "voice 0 not active");
    tick_at(0);                 /* play in block 0: fills 1,2,3 */
    r = ring_base();
    for (i = 0; i < 256; i++) {
        const int rv = ramp[i];
        const int want = rv < 0 ? -((-rv) >> 1) : (rv >> 1);
        if (r[BLOCK + i] != want) {
            CHECK(0, "ramp[%d]: got %d want %d", i, r[BLOCK + i], want);
            break;
        }
    }
    for (i = 256; i < 384; i++) {
        if (r[BLOCK + i] != 0) {
            CHECK(0, "tail[%d] not silent: %d", i, r[BLOCK + i]);
            break;
        }
    }
    CHECK(!STDL_VoiceActive(0), "one-shot still active after end");

    /* ring chase: play head into block 2 -> block 0 gets filled
     * (silence now), blocks stop at the play block */
    tick_at(2 * BLOCK);
    for (i = 0; i < BLOCK; i++) {
        if (r[i] != 0) {
            CHECK(0, "block 0 not refilled silent at %d: %d", i, r[i]);
            break;
        }
    }

    /* loop confinement: after the first pass, playback stays inside
     * [loop_off, loop_off+loop_len) */
    open_fresh();
    STDL_SetVoice(1, looped, 16, 8, 8, 6258, 64);
    tick_at(0);
    r = ring_base();
    for (i = 0; i < 384 - BLOCK; i++) {
        int src = (i < 16) ? i : 8 + ((i - 16) & 7);
        const int lv = looped[src];
        const int want = lv < 0 ? -((-lv) >> 1) : (lv >> 1);
        if (r[BLOCK + i] != want) {
            CHECK(0, "loop[%d]: got %d want %d", i, r[BLOCK + i], want);
            break;
        }
    }
    CHECK(STDL_VoiceActive(1), "looping voice went inactive");

    /* a loop at a fractional step carries its overshoot in, as Paula
     * does, rather than restarting on the loop's first frame: an
     * eight-frame loop at 1.5 repeats every 16 frames, not every 6.
     * The second voice's loop is shorter than a step, the remainder
     * case. Expectations wrap the same 16.16 positions. */
    for (j = 0; j < 2; j++) {
        const uint32_t loff = j ? 15 : 8, llen = j ? 1 : 8;
        const uint32_t step = (9387u << 16) / 6258u;
        uint32_t pos = 0, end = 16u << 16;
        open_fresh();
        STDL_SetVoice(0, looped, 16, loff, llen, 9387, 64);
        tick_at(0);
        r = ring_base();
        for (i = 0; i < 384 - BLOCK; i++) {
            int lv, want;
            if (pos >= end) {
                pos = (loff << 16) + (pos - end) % (llen << 16);
                end = (loff + llen) << 16;
            }
            lv = looped[pos >> 16];
            want = lv < 0 ? -((-lv) >> 1) : (lv >> 1);
            if (r[BLOCK + i] != want) {
                CHECK(0, "loop carry %d [%d]: got %d want %d",
                      j, i, r[BLOCK + i], want);
                break;
            }
            pos += step;
        }
    }

    /* a loop count (stdl_voice_start, the SDL_mixer layer's loops): a
     * 16-frame sample looped whole plays its first pass and two more,
     * then ends - 48 frames, then silence - where STDL_SetVoice alone
     * loops it until stopped */
    open_fresh();
    stdl_voice_start(0, looped, 16, 0, 16, 6258, 64, 2);
    tick_at(0);
    r = ring_base();
    for (i = 0; i < 64; i++) {
        const int lv = looped[i & 15];
        const int want = (i < 48) ? (lv < 0 ? -((-lv) >> 1) : (lv >> 1)) : 0;
        if (r[BLOCK + i] != want) {
            CHECK(0, "repeats[%d]: got %d want %d", i, r[BLOCK + i], want);
            break;
        }
    }
    CHECK(!STDL_VoiceActive(0), "voice still active after its repeats");
    STDL_SetVoice(0, looped, 16, 0, 16, 6258, 64);
    tick_at(BLOCK);
    CHECK(STDL_VoiceActive(0), "a new SetVoice should loop until stopped");

    /* two voices sum; equal and opposite cancel */
    open_fresh();
    STDL_SetVoice(0, plus, 64, 0, 0, 6258, 64);
    STDL_SetVoice(1, minus, 64, 0, 0, 6258, 64);
    tick_at(0);
    r = ring_base();
    for (i = 0; i < 64; i++) {
        if (r[BLOCK + i] != 0) {
            CHECK(0, "sum[%d]: got %d want 0", i, r[BLOCK + i]);
            break;
        }
    }

    /* fractional resampling: expectations computed with the same
     * 16.16 step arithmetic the mixer uses */
    open_fresh();
    STDL_SetVoice(2, looped, 16, 0, 0, 3129, 64);
    tick_at(0);
    r = ring_base();
    {
        uint32_t step = (3129u << 16) / 6258u;
        uint32_t pos = 0;
        for (i = 0; i < 32 && (pos >> 16) < 16; i++) {
            const int lv = looped[pos >> 16];
            const int want = lv < 0 ? -((-lv) >> 1) : (lv >> 1);
            if (r[BLOCK + i] != want) {
                CHECK(0, "frac[%d]: got %d want %d",
                      i, r[BLOCK + i], want);
                break;
            }
            pos += step;
        }
    }

    /* volume: level 32 halves the level-64 contribution. plus[] is
     * +64, so 32 at full volume and 16 at half. */
    open_fresh();
    STDL_SetVoice(0, plus, 64, 0, 0, 6258, 32);
    tick_at(0);
    r = ring_base();
    CHECK(r[BLOCK] == 16, "vol 32: got %d want 16", r[BLOCK]);

    /* sequencer tick runs once per VBL, before mixing */
    open_fresh();
    STDL_SetVoiceTick(count_tick, NULL);
    ticks_seen = 0;
    tick_at(0);
    tick_at(BLOCK);
    CHECK(ticks_seen == 2, "tick ran %d times, want 2", ticks_seen);
    STDL_SetVoiceTick(NULL, NULL);

    /* ... at 50Hz. At 60Hz it still runs 50 times a second, or a
     * song written for the 50Hz VBL plays 20% fast */
    open_fresh();
    stdl_vbl_hz = 60;
    STDL_SetVoiceTick(count_tick, NULL);
    ticks_seen = 0;
    for (i = 0; i < 60; i++) {
        tick_at((uint32_t)((i & 3) * BLOCK));
    }
    CHECK(ticks_seen == 50, "60Hz: tick ran %d times in 60 VBLs, "
          "want 50", ticks_seen);
    stdl_vbl_hz = 50;
    STDL_SetVoiceTick(NULL, NULL);

    /*
     * The volume table is symmetric about zero, and quiet content
     * at a low volume is silent rather than biased. An arithmetic
     * shift is a floor, so before this was rounded toward zero a
     * sample under the rounding threshold came out 0 on its
     * positive half and -1 on its negative one - a DC-biased square
     * wave at the sample's own zero crossings, audible on hardware
     * as a tick under a quiet effect.
     */
    {
        const int8_t *tab = stdl_host_voltab();
        int lvl, v;

        for (lvl = 0; lvl <= 64; lvl++) {
            const int8_t *row = tab + lvl * 256;

            for (v = 1; v < 128; v++) {
                CHECK(row[v & 255] == -row[(-v) & 255],
                      "vol %d: %d -> %d but %d -> %d",
                      lvl, v, row[v & 255], -v, row[(-v) & 255]);
            }
            CHECK(row[0] == 0, "vol %d: silence is not silent", lvl);
            /* -lvl..lvl-1 and no wider: the byte mix counts on it */
            for (v = 0; v < 256; v++) {
                CHECK(row[v] >= -lvl && row[v] <= (lvl ? lvl - 1 : 0),
                      "vol %d: %d -> %d, outside %d..%d", lvl, (int8_t)v, row[v],
                      -lvl, lvl ? lvl - 1 : 0);
            }
            CHECK(row[0x80] == -lvl, "vol %d: -128 -> %d, want %d", lvl, row[0x80], -lvl);
        }
        /* and the specific case heard on the machine: an ambient
         * effect at vol 16 whose content sits inside +/-4. The
         * threshold is half what it was, which is the point of the
         * headroom change - +/-8 is now audible rather than
         * rounded away. */
        for (v = -4; v <= 4; v++) {
            CHECK(tab[16 * 256 + (v & 255)] == 0,
                  "vol 16: %d -> %d, want 0", v,
                  tab[16 * 256 + (v & 255)]);
        }
        CHECK(tab[16 * 256 + (8 & 255)] == 1,
              "vol 16: 8 -> %d, want 1 (it was rounded away before)",
              tab[16 * 256 + (8 & 255)]);
        /* two voices at full volume reach the ends of the range
         * exactly, which is what the reserve now buys */
        CHECK(tab[64 * 256 + (127 & 255)] == 63, "vol 64: 127 -> %d",
              tab[64 * 256 + (127 & 255)]);
        CHECK(tab[64 * 256 + ((-128) & 255)] == -64,
              "vol 64: -128 -> %d", tab[64 * 256 + ((-128) & 255)]);
    }

    /* Four loud voices clamp instead of wrapping. Without the
     * clamp this sums to -256 and comes back as 0 - silence where
     * the loudest possible moment should be, which is the failure
     * that matters: a wrap inverts the waveform, a clip flattens
     * it. */
    {
        int i2;

        open_fresh();
        for (i2 = 0; i2 < STDL_VOICES; i2++) {
            STDL_SetVoice(i2, minus, sizeof minus, 0, 0, 6258, 64);
        }
        tick_at(0);
        r = ring_base();
        CHECK(r[BLOCK] == -128, "four voices at -64 gave %d, want -128",
              r[BLOCK]);
        for (i2 = 0; i2 < STDL_VOICES; i2++) {
            STDL_StopVoice(i2);
        }
    }

    /* The clamp is on the sum, not on each partial sum. Three voices
     * at +63 and one at -64 sum to 125; clamping after each voice,
     * as the mixer once did, pinned the first three at 127 and left
     * 63 - half the level, and a flattened wave where there was
     * none to flatten. */
    {
        static int8_t loud[64], low[64];

        memset(loud, 127, sizeof(loud));
        memset(low, -128, sizeof(low));
        open_fresh();
        STDL_SetVoice(0, loud, sizeof loud, 0, 0, 6258, 64);
        STDL_SetVoice(1, loud, sizeof loud, 0, 0, 6258, 64);
        STDL_SetVoice(2, loud, sizeof loud, 0, 0, 6258, 64);
        STDL_SetVoice(3, low, sizeof low, 0, 0, 6258, 64);
        tick_at(0);
        r = ring_base();
        CHECK(r[BLOCK] == 125, "63*3 - 64 gave %d, want 125", r[BLOCK]);
        for (i = 0; i < STDL_VOICES; i++) {
            STDL_StopVoice(i);
        }
    }

    /*
     * Pause and resume. The contract is in stdl_voice.h: pause is a
     * request that the tick takes once the ring has drained to
     * silence, so the DAC is parked on a zero rather than mid-
     * waveform, and resume restarts at the head of a cleared ring.
     */
    {
        const int8_t *base;

        open_fresh();
        base = ring_base();
        STDL_SetVoice(0, plus, sizeof plus, 0, 0, 6258, 64);
        tick_at(0);             /* fills 1 (content), 2, 3 (silent) */
        CHECK(!STDL_VoicesPaused(), "paused before any request");

        /* asked for while the ring still holds the effect: the DMA
         * keeps running until the zeroes have caught up */
        STDL_PauseVoices();
        CHECK(stdl_host_dma_running, "pause stopped the DMA at once");
        CHECK(!STDL_VoicesPaused(), "reported paused while draining");
        tick_at(BLOCK);         /* fills 0 silent: three in a row */
        CHECK(stdl_host_dma_running, "stopped with content still in "
              "the ring");
        tick_at(2 * BLOCK);     /* fills 1 silent: the ring is zeroes */
        CHECK(!stdl_host_dma_running, "DMA still running after drain");
        CHECK(STDL_VoicesPaused(), "not reported paused after the stop");
        CHECK(STDL_VoicesOpen(), "pause closed the device");
        for (i = 0; i < RING; i++) {
            if (base[i] != 0) {
                CHECK(0, "ring not silent at the stop: [%d] = %d",
                      i, base[i]);
                break;
            }
        }

        /* inert while paused: no mixing, and no sequencer time - a
         * paused song must not advance in silence */
        STDL_SetVoiceTick(count_tick, NULL);
        ticks_seen = 0;
        STDL_SetVoice(1, plus, sizeof plus, 0, 0, 6258, 64);
        tick_at(3 * BLOCK);
        CHECK(ticks_seen == 0, "sequencer tick ran while paused");
        /* block 2 is the one a running chase would have filled with
         * voice 1 from this head position, so the check can fail */
        CHECK(base[2 * BLOCK] == 0, "mixed into the ring while "
              "paused: [%d] = %d", 2 * BLOCK, base[2 * BLOCK]);
        STDL_SetVoiceTick(NULL, NULL);

        STDL_ResumeVoices();
        CHECK(stdl_host_dma_running, "resume did not restart the DMA");
        CHECK(!STDL_VoicesPaused(), "still reported paused after resume");
        /* the voice set while paused plays from the resume */
        tick_at(0);
        CHECK(base[BLOCK] == 32, "no audio after resume: %d",
              base[BLOCK]);

        /*
         * Pause and resume inside the drain window is free: the DMA
         * was never stopped, so the play head must not move. The
         * stub reloads the position on every start, which is what
         * makes a needless restart visible here.
         */
        STDL_StopVoice(1);
        STDL_PauseVoices();
        stdl_host_dma_pos = (uint32_t)(uintptr_t)base + 3 * BLOCK;
        STDL_ResumeVoices();
        CHECK(stdl_host_dma_pos
              == (uint32_t)(uintptr_t)base + 3 * BLOCK,
              "resume restarted a DMA that never stopped");

        /*
         * And none of that is "late". The chase fills three blocks
         * on the first tick after every start by construction, which
         * read as a stalled refill before the counter learned to
         * skip it - a port watching stdl_voice_late would have seen
         * one per resume.
         */
        CHECK(stdl_voice_late == 0, "%u false late refills",
              (unsigned)stdl_voice_late);
    }

    /*
     * A voice programmed while a pause is pending must not be cut
     * off. vc.silent saturates during a long quiet, and the
     * deferred stop needs only a tick that mixes nothing to fire -
     * which happens about once in 44 on hardware, the block period
     * being 20.45ms against the VBL's 20. Before STDL_SetVoice
     * cleared the drain counter, that tick stopped the DMA with the
     * voice active: silent effect, STDL_VoiceActive stuck at 1, and
     * a resume restarting mid-waveform. The header promises this is
     * "not a mute", and this is the test of that sentence.
     */
    open_fresh();
    for (i = 0; i < 6; i++) {           /* a long quiet: silent saturates */
        tick_at((uint32_t)((i + 1) * BLOCK) % (4 * BLOCK));
    }
    STDL_PauseVoices();
    STDL_SetVoice(0, plus, 64, 0, 0, 6258, 64);
    /* a tick that mixes nothing: the chase is already level with
     * the play head, so no block is written and the counter would
     * still be saturated if SetVoice had not cleared it */
    tick_at((uint32_t)(stdl_host_dma_pos
                       - (uint32_t)(uintptr_t)stdl_host_dma_buf));
    CHECK(stdl_host_dma_running,
          "a pending pause stopped the DMA under an active voice");
    CHECK(STDL_VoiceActive(0), "the voice was dropped");
    STDL_ResumeVoices();
    STDL_StopVoice(0);
    STDL_CloseVoices();

    /* Voices whose volumes add up to 128 or less go straight into the
     * ring as bytes; with more they sum in 16 bits and clamp. Where
     * the rule picks bytes, the bytes must be the clamped sums': the
     * same random four-voice mixes both ways, compared over eight
     * blocks, at volume totals under, at and over 128. */
    {
        static int8_t smp[4][3000];
        static int8_t got[2][8][RING];
        vcase vs[4];
        int c, v, byteCases = 0;
        rnd_seed = 0x2468ACE1u;
        for (v = 0; v < 4; v++) {
            fill_random(smp[v], 3000);
        }
        for (c = 0; c < 60; c++) {
            int sum = 0, pass;
            for (v = 0; v < 4; v++) {
                uint32_t r;
                vs[v].data = smp[v];
                vs[v].len = 200 + rnd() % 2800;
                vs[v].loop = rnd() % vs[v].len;
                r = rnd();
                vs[v].llen = (r & 1) ? 1 + (r >> 1) % (vs[v].len - vs[v].loop) : 0;
                vs[v].freq = 2000 + rnd() % 14000;
                r = rnd();
                /* a third each under, at and over the line */
                vs[v].vol = (uint8_t)((c % 3 == 0) ? r % 33 : (c % 3 == 1) ? 32 : 24 + r % 41);
                sum += vs[v].vol;
            }
            byteCases += sum <= 128;
            for (pass = 0; pass < 2; pass++) {
                stdl_voice_test = pass ? STDL_VT_WORDS : 0;
                open_fresh();
                start_voices(vs, 4);
                mix_blocks(got[pass], 0, 8);
            }
            stdl_voice_test = 0;
            if (memcmp(got[0], got[1], sizeof(got[0])) != 0) {
                CHECK(0, "byte mix case %d (volumes %d %d %d %d) differs from the clamped sums",
                      c, vs[0].vol, vs[1].vol, vs[2].vol, vs[3].vol);
            }
        }
        CHECK(byteCases >= 30, "only %d cases took the byte mix", byteCases);
        STDL_CloseVoices();
    }

    /* A loop under 1024 frames that repeats until stopped is written out
     * to 1024 or more at its first wrap and plays from the copy: the
     * frames must be the short loop's own. Random loops from one frame
     * to past the threshold, at pitches from well under to several
     * times the device rate and any first-pass length, over thirty
     * blocks - many wraps of the copy - with the copy and without;
     * then the same notes again, which use the copies again; the
     * samples rewritten after a stop; and the voices moved, with no
     * stop, to samples that take no copy, the first rewritten while
     * it is not playing and started again - which must not play from
     * a copy either. */
    {
        static int8_t src[4][4000], other[4][4000];
        static int8_t got[2][75][RING];
        vcase vs[4], vo[4];
        int c, v, shortLoops = 0;
        rnd_seed = 0x13572468u;
        for (v = 0; v < 4; v++) {
            fill_random(src[v], 4000);
            fill_random(other[v], 4000);
        }
        for (c = 0; c < 48; c++) {
            int nv = 1 + c % 4, pass;
            for (v = 0; v < nv; v++) {
                uint32_t r = rnd();
                vs[v].data = src[v];
                vs[v].llen = (c % 6 == 0) ? 1 + r % 4
                           : (c % 6 == 5) ? 900 + r % 300
                           : 1 + r % 600;
                vs[v].loop = rnd() % 1500;
                r = rnd();
                vs[v].len = vs[v].loop + vs[v].llen + ((r & 1) ? 0 : (r >> 1) % 800);
                vs[v].freq = 1500 + rnd() % 30000;
                vs[v].vol = (uint8_t)(64 / nv);
                /* a loop too long to be copied */
                vo[v] = vs[v];
                vo[v].data = other[v];
                vo[v].len = vo[v].llen = 2000;
                vo[v].loop = 0;
                shortLoops += vs[v].llen < 1024;
            }
            for (pass = 0; pass < 2; pass++) {
                stdl_voice_test = pass ? STDL_VT_NOXLOOP : 0;
                open_fresh();
                start_voices(vs, nv);
                mix_blocks(got[pass], 0, 30);
                start_voices(vs, nv);
                mix_blocks(got[pass], 30, 45);
                for (v = 0; v < nv; v++) {
                    STDL_StopVoice(v);
                }
                flip_samples(src, nv);
                start_voices(vs, nv);
                mix_blocks(got[pass], 45, 60);
                start_voices(vo, nv);
                mix_blocks(got[pass], 60, 66);
                flip_samples(src, nv);          /* and back as they were */
                start_voices(vs, nv);
                mix_blocks(got[pass], 66, 75);
            }
            stdl_voice_test = 0;
            if (memcmp(got[0], got[1], sizeof(got[0])) != 0) {
                CHECK(0, "written-out loop case %d (%d voices, loop %u+%u of %u at %uHz) "
                      "differs from the loop as it was", c, nv,
                      (unsigned)vs[0].loop, (unsigned)vs[0].llen, (unsigned)vs[0].len,
                      (unsigned)vs[0].freq);
            }
        }
        CHECK(shortLoops >= 60, "only %d short loops", shortLoops);
        STDL_CloseVoices();
    }

    /* A voice at volume 0 is not mixed, only moved on. The same random
     * voices, some of them silent, mixed so and with every voice mixed
     * must fill the ring alike - and stay alike once the silent ones
     * are turned up and the others down, then all up: a voice moved on
     * unmixed must be where mixing would have left it, through its
     * wraps, its loop's passes and its end. */
    {
        static int8_t smp[4][3000];
        static int8_t got[2][40][RING];
        vcase vs[4];
        uint8_t later[4];
        int reps[4];
        int c, v, silent = 0;
        rnd_seed = 0x0BADF00Du;
        for (v = 0; v < 4; v++) {
            fill_random(smp[v], 3000);
        }
        for (c = 0; c < 48; c++) {
            int pass;
            for (v = 0; v < 4; v++) {
                uint32_t r;
                vs[v].data = smp[v];
                vs[v].len = 1 + rnd() % 3000;
                vs[v].loop = rnd() % vs[v].len;
                r = rnd();
                vs[v].llen = (r & 1) ? 1 + (r >> 1) % (vs[v].len - vs[v].loop) : 0;
                vs[v].freq = 1500 + rnd() % 30000;
                vs[v].vol = (uint8_t)((rnd() & 1) ? 0 : 1 + rnd() % 32);
                later[v] = (uint8_t)(1 + rnd() % 32);
                reps[v] = (int)(rnd() % 4) - 1;     /* until stopped, or 0-2 */
                silent += vs[v].vol == 0;
            }
            for (pass = 0; pass < 2; pass++) {
                stdl_voice_test = pass ? STDL_VT_NOSKIP : 0;
                open_fresh();
                for (v = 0; v < 4; v++) {
                    stdl_voice_start(v, vs[v].data, vs[v].len, vs[v].loop, vs[v].llen,
                                     vs[v].freq, vs[v].vol, reps[v]);
                }
                mix_blocks(got[pass], 0, 20);
                for (v = 0; v < 4; v++) {
                    STDL_SetVoiceVolume(v, vs[v].vol != 0 ? 0 : later[v]);
                }
                mix_blocks(got[pass], 20, 30);
                for (v = 0; v < 4; v++) {
                    STDL_SetVoiceVolume(v, later[v]);
                }
                mix_blocks(got[pass], 30, 40);
            }
            stdl_voice_test = 0;
            if (memcmp(got[0], got[1], sizeof(got[0])) != 0) {
                CHECK(0, "silent voice case %d (volumes %d %d %d %d) differs from "
                      "the voices mixed", c, vs[0].vol, vs[1].vol, vs[2].vol, vs[3].vol);
            }
        }
        CHECK(silent >= 60, "only %d silent voices", silent);
        STDL_CloseVoices();
    }

    STDL_CloseVoices();
    CHECK(!STDL_VoicesOpen(), "still open after close");
    CHECK(!stdl_host_dma_running, "DMA still running after close");
    CHECK(stdl.dma_owner == STDL_DMA_FREE, "DMA owner not released");

    /*
     * The ring's size. 6258 and 12517 on an STE are four blocks (82ms
     * and 41ms). A Falcon plays 12517 for 6258, and gets eight, so a
     * late VBL has the 82ms there that 6258 gives it on an STE: the
     * first tick then mixes seven blocks ahead, where an STE mixes
     * three.
     */
    STDL_CloseVoices();
    CHECK(STDL_OpenVoices(12517) == 0, "12517: %s", STDL_GetError());
    CHECK(stdl_host_dma_bytes == 4 * BLOCK, "12517 on an STE: ring %u",
          (unsigned)stdl_host_dma_bytes);
    STDL_CloseVoices();
    stdl.mach.mch_cookie = 0x00030000UL;
    CHECK(STDL_OpenVoices(6258) == 0, "Falcon 6258: %s", STDL_GetError());
    find_vbl();
    CHECK(stdl_host_dma_bytes == 8 * BLOCK, "Falcon 6258: ring %u",
          (unsigned)stdl_host_dma_bytes);
    memset(plus, 64, sizeof(plus));
    STDL_SetVoice(0, plus, sizeof(plus), 0, sizeof(plus), 12517, 64);
    tick_at(0);                 /* play in block 0: fills 1..7 */
    r = ring_base();
    for (i = 1; i < 8; i++) {
        CHECK(r[i * BLOCK] == 32, "Falcon ring block %d not mixed: %d",
              i, r[i * BLOCK]);
    }
    CHECK(stdl_voice_late == 0, "a fresh eight-block ring read as late");
    tick_at(7 * BLOCK);         /* play in 7: fills 0..6 again */
    CHECK(r[0] == 32, "Falcon ring block 0 not refilled: %d", r[0]);
    STDL_CloseVoices();
    stdl.mach.mch_cookie = 0;

    /* The real OPL's music in the voices (opl.c's stdl_opl_mix): read a
     * block at a time and mixed as one more voice at stdl_opl_vol, the
     * rate given out while open, the move asked for either side of
     * opening and after closing. */
    move_log = 0;
    stdl_opl_move = fake_move;
    open_fresh();
    CHECK(move_log == 0x21, "the move around the open: %x", move_log);
    CHECK(stdl_voice_hz == 6258, "the voices' rate: %u", stdl_voice_hz);
    stdl_opl_mix = fake_opl;
    opl_reads = 0;
    tick_at(0);                 /* blocks 1-3: the music alone, halved */
    r = ring_base();
    CHECK(opl_reads == 3 * BLOCK, "the music read %ld frames", opl_reads);
    CHECK(r[BLOCK] == 50 && r[3 * BLOCK + BLOCK - 1] == 50,
          "the music alone: %d", r[BLOCK]);
    STDL_SetVoice(0, plus, sizeof(plus), 0, sizeof(plus), 6258, 64);
    tick_at(3 * BLOCK);         /* blocks 0-2: and a voice, 50 + 32 */
    CHECK(r[0] == 82, "the music and a voice: %d", r[0]);
    stdl_opl_vol = 0;           /* silent, but still read */
    opl_reads = 0;
    tick_at(0);                 /* block 3 */
    CHECK(opl_reads == BLOCK && r[3 * BLOCK] == 32,
          "the music at volume 0: %ld, %d", opl_reads, r[3 * BLOCK]);
    stdl_opl_vol = 64;
    STDL_StopVoice(0);
    STDL_SetVoice(0, plus, sizeof(plus), 0, sizeof(plus), 6258, 64);
    STDL_SetVoice(1, plus, sizeof(plus), 0, sizeof(plus), 6258, 64);
    tick_at(BLOCK);             /* block 0: 50 + 32 + 32, in words */
    CHECK(r[0] == 114, "the music and two voices: %d", r[0]);
    stdl_opl_mix = NULL;
    move_log = 0;
    STDL_CloseVoices();
    CHECK(move_log == 0x1 && stdl_voice_hz == 0,
          "the move after closing: %x, %u", move_log, stdl_voice_hz);
    stdl_opl_move = NULL;

    if (failures) {
        printf("%d FAILURES\n", failures);
        return 1;
    }
    printf("test_voice: OK\n");
    return 0;
}
