/*
 * STDL - Planar Display Library for Atari ST
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * STDL_Opl: OPL2 register writes to STDL_Tone notes (see
 * stdl_opl.h). Extracted from the Omnispeak (Commander Keen) port,
 * where it drives the game's own 560Hz IMF replay.
 *
 * Three register groups matter for a square-wave cover: A0-A8, the
 * low byte of a channel's F-number; B0-B8, its high bits with the
 * octave block and the key-on bit; and 40-55, the operators' total
 * level, of which the carrier's is the note's loudness. Everything
 * else sets timbre the YM cannot reproduce and is dropped.
 *
 * The OPL pitch is F-number * 49716 / 2^(20 - block) Hz and the YM
 * period 125000 / Hz; the two divides happen per note event, not
 * per frame. Total level is 0.75dB a step against the YM volume
 * register's roughly 3dB, so four OPL steps lose one YM step. (The
 * YM's 1.5dB figure belongs to its 32-step envelope table, which
 * this does not use - reading it as the step here would halve the
 * dynamic range.)
 *
 * Where the machine has a real OPL to hand, none of that runs: an
 * SBLA cookie (MD/SideBlaster, a Multi-device cartridge whose RP2040
 * plays an OPL3) takes every write as it is. STDL_OplReset opens it:
 * mixed into the voices as one more, at their rate, while they are
 * open (its mix output, read by voice.c's mixer), and otherwise through
 * the sound DMA at STDL_OplRate's rate, if the DMA is free. Its YM
 * outputs are not used: the YM stays STDL's, for the tone device and
 * the effects. Without a cookie, or with the DMA STDL's ring's or a
 * sample's, it is the cover.
 *
 * The voices opening or closing moves the music between the two
 * (stdl_opl_move): a new session on the cookie, which starts with the
 * chip reset, so every register written since STDL_OplReset is kept
 * (shadow) and written again, key-ons last.
 */

#include <string.h>
#include "stdl_internal.h"
#include <stdl/stdl_tone.h>
#include <stdl/stdl_opl.h>

#if STDL_OPL_CHANNELS > STDL_TONE_SLOTS
#error "OPL channels map onto tone slots 0-8; there are not enough"
#endif

#define REG_LEVEL   0x40
#define REG_FNUM_LO 0xA0
#define REG_FNUM_HI 0xB0

/*
 * What the SBLA cookie points at, as far as this needs it: the
 * publisher's struct blaster_api (md-sidepad's
 * target/atarist/blaster/src/blaster.h), whose layout is its ABI.
 * Every argument is a long on the stack. Each entry point touches only
 * RAM and the chip, so it may be called from an interrupt and from the
 * terminate vector.
 */
#define SBLA_ID        0x53424C41UL    /* 'SBLA' */
#define SBLA_FLAG_OPL2 2               /* adlibWrite reaches an OPL */
#define SBLA_OUT_DMA   1               /* adlibOpenAs: the DMA      */
#define SBLA_OUT_MIX   4               /* mono, read by our mixer   */

typedef struct {
    uint32_t magic;
    uint16_t version;                  /* 5: the rates, the mix */
    uint16_t backend;
    uint32_t flags;
    void (*write)(long reg, long val);
    long (*status)(void);
    void *stats, *log;
    long (*open)(void);
    void (*close)(void);
    void (*delay)(long us);            /* later writes, us later */
    void (*out)(long port, long val);
    long (*in)(long port);
    const void *levels;
    long (*open_as)(long out, long hz);  /* the rate; <0: not here */
    long (*read)(void *dst, long frames);  /* the mix's next frames */
} sbla_api;

/* the open device, or NULL for the YM cover; the voices' rate it was
 * opened into, or 0 for the DMA */
static const sbla_api *sbla;
static uint16_t sbla_hz;

/* every register as last written since STDL_OplReset, for a new
 * session to start from */
static uint8_t shadow[256];

/* the DMA's rate without the voices (STDL_OplRate) */
static uint16_t dma_hz = 12517;

/* between two sessions (opl_move): a write from the program's
 * interrupt is only kept, for the replay, rather than reaching the
 * cover and leaving a note on the YM */
static volatile uint8_t moving;

#ifdef __m68k__
#include <mint/osbind.h>

/* The cookie's value, or 0: in supervisor mode through Supexec, safe
 * from either mode, as xpad_find is. */
static long sbla_seek(void)
{
    const uint32_t *jar = *(const uint32_t *const *)0x5A0UL;

    for (; jar != NULL && jar[0] != 0; jar += 2) {
        if (jar[0] == SBLA_ID) {
            return (long)jar[1];
        }
    }
    return 0;
}
#define SBLA_FIND() ((const sbla_api *)Supexec(sbla_seek))
#else
const void *stdl_host_sbla;            /* the host suite's cookie */
#define SBLA_FIND() ((const sbla_api *)stdl_host_sbla)
#endif

static void sbla_close(void)
{
    if (sbla != NULL) {
        stdl_opl_mix = NULL;            /* the mixer stops reading   */
        sbla->close();
        sbla = NULL;
        if (stdl.dma_owner == STDL_DMA_OPL) {
            stdl.dma_owner = STDL_DMA_FREE;
        }
        stdl_shutdown_opl = NULL;
    }
}

/* Open the cookie's OPL: into the voices while they are open, at their
 * rate; on the DMA if it is free; the cover otherwise. */
static void sbla_open(void)
{
    const sbla_api *api = SBLA_FIND();

    if (api == NULL || api->magic != SBLA_ID || api->version < 5
        || !(api->flags & SBLA_FLAG_OPL2)) {
        return;
    }
    if (stdl_voice_hz != 0) {
        long hz = api->open_as(SBLA_OUT_MIX, stdl_voice_hz);

        if (hz != stdl_voice_hz) {
            if (hz >= 0) {
                api->close();           /* not the voices' rate      */
            }
            return;
        }
        stdl_opl_mix = api->read;
    } else if (stdl.dma_owner != STDL_DMA_FREE
               || api->open_as(SBLA_OUT_DMA, dma_hz) < 0) {
        return;                         /* no DMA here, or not ours  */
    } else {
        stdl.dma_owner = STDL_DMA_OPL;
    }
    sbla = api;
    sbla_hz = stdl_voice_hz;
    stdl_shutdown_opl = sbla_close;
}

/* One register again, as last written: masked, so a write from the
 * program's interrupt cannot land between the read and the write and
 * be undone by an older value. */
static void replay_one(int r)
{
    const uint16_t sr = stdl_int_off();

    STDL_OplWrite((uint8_t)r, shadow[r]);
    stdl_int_restore(sr);
}

/* What was written since the reset, again, as a new session's start:
 * the key-ons (B0-B8) and the rhythm register last, so every note is
 * struck with its sound already set; never the timers (2-4). Through
 * STDL_OplWrite, so the cover takes it as well, should a move have
 * left it to the cover. */
static void replay(void)
{
    int r;

    for (r = 0x01; r < 0x100; r++) {
        if ((r < 0x02 || r > 0x04) && (r < 0xB0 || r > 0xB8) && r != 0xBD) {
            replay_one(r);
        }
    }
    for (r = 0xB0; r <= 0xB8; r++) {
        replay_one(r);
    }
    replay_one(0xBD);
}

/* The voices are about to take the DMA (before), or have opened or
 * closed: off it first, then wherever now fits, carrying on where
 * the music was. */
static void opl_move(int before)
{
    if (before) {
        if (sbla != NULL && stdl.dma_owner == STDL_DMA_OPL) {
            moving = 1;
            sbla_close();
        }
        return;
    }
    if (!moving && sbla != NULL && sbla_hz == stdl_voice_hz) {
        return;                         /* where it should be        */
    }
    moving = 1;
    sbla_close();
    sbla_open();
    moving = 0;
    replay();
}

/* The register state, per channel: what the chip would hold. Whether
 * a channel is sounding is not kept here but asked of the tone device
 * (STDL_ToneActive), so a slot keyed off behind the translator's back
 * - STDL_ToneOff(-1) at a level change, say - is seen as off and the
 * next key-on strikes it again rather than bending a silent slot. */
static uint8_t fnum_lo[STDL_OPL_CHANNELS];
static uint8_t fnum_hi[STDL_OPL_CHANNELS];   /* block, key-on, F-number 9:8 */
static uint8_t level[STDL_OPL_CHANNELS];     /* carrier total level 0-63 */

/*
 * Both halves stay on the 68000's own instructions. fnum is 10 bits
 * and the OPL constant fits a word, so the product is a mulu.w
 * through stdl_row_off rather than a __mulsi3 call; the quotient of
 * 125000/hz is under 65536 for any hz the chip can ask for, so it
 * is a divu.w rather than __udivsi3. Written as plain 32-bit
 * arithmetic the pair costs about 600 cycles on an 8MHz machine,
 * and this runs from a replay interrupt.
 *
 * No clamp at the bottom: fnum <= 1023 and block <= 7 cap the pitch
 * near 6.2kHz, so the period cannot come out zero.
 */
static uint16_t period_of(int fnum, int block)
{
    uint32_t hz = stdl_row_off(fnum, 49716u) >> (20 - block);
    uint32_t p;

    if (hz < 2) {
        return 0;                   /* below the YM's range      */
    }
    p = stdl_divu((uint32_t)STDL_YM_CLOCK, (uint16_t)hz);
    return p > 0x0FFF ? (uint16_t)0x0FFF : (uint16_t)p;
}

/* level is stored masked to 0-63, so this is always 0-15 */
static uint8_t volume_of(uint8_t total_level)
{
    return (uint8_t)(15 - (total_level >> 2));
}

/* The channel whose carrier an operator offset (0x00-0x15) belongs
 * to, or -1 for a modulator or a gap: operators come in rows of
 * eight, three modulators then three carriers then two unused. */
static int carrier_channel(int op)
{
    int row = op >> 3, col = op & 7;

    if (col < 3 || col > 5) {
        return -1;
    }
    return row * 3 + (col - 3);
}

static void update(int ch)
{
    uint8_t hi = fnum_hi[ch];
    uint8_t vol;
    uint16_t period;

    /*
     * Key-off first, and the cheap tests before the pitch: half of
     * all note events are key-offs, and computing a period for one
     * is a multiply and a divide thrown away. Volume 0 is silence
     * on the YM, and a silent channel that took a slot would evict
     * an audible one from the three voices, so a level of 60 or
     * more is a key-off here and a later level rise keys it on
     * again.
     */
    vol = volume_of(level[ch]);
    if ((hi & 0x20) == 0 || vol == 0) {
        STDL_ToneOff(ch);
        return;
    }
    period = period_of(((hi & 3) << 8) | fnum_lo[ch], (hi >> 2) & 7);
    if (period == 0) {
        STDL_ToneOff(ch);
    } else if (!STDL_ToneActive(ch)) {
        STDL_ToneOn(ch, period, vol);
    } else {
        STDL_ToneSet(ch, period, vol);   /* bend or level change  */
    }
}

/*
 * Whether the game has this channel keyed on, from the B0 byte this
 * module keeps - its own state, not a shadow of the tone device's.
 * The device is still asked the on-versus-set question, so a slot
 * keyed off behind our back is seen as off and restruck; but a
 * channel the game holds down stays ours to update, including one
 * this module keyed off because its level said silence.
 */
static int keyed(int ch)
{
    return (fnum_hi[ch] & 0x20) != 0;
}

/* whether the tone device and this module agree about the channel */
static int in_sync(int ch)
{
    return !STDL_ToneActive(ch) == !keyed(ch);
}

void STDL_OplWrite(uint8_t reg, uint8_t val)
{
    shadow[reg] = val;
    if (moving) {
        return;                         /* opl_move replays it       */
    }
    if (sbla != NULL) {
        sbla->write(reg, val);
        return;
    }
    /*
     * A write that changes nothing is dropped, but only while the
     * tone device still agrees with this module about whether the
     * channel is sounding. IMF streams re-send state constantly -
     * the same key-off byte, an unchanged F-number under a
     * sustained note - and acting on those costs a multiply, a
     * divide and a slot call inside the replay interrupt to reach
     * the state already held. When the two disagree, because
     * something keyed the slot off behind this module's back, an
     * identical byte has to be acted on: that is what makes the
     * next key-on restrike instead of bending a silent slot.
     */
    if (reg >= REG_FNUM_LO && reg < REG_FNUM_LO + STDL_OPL_CHANNELS) {
        int ch = reg - REG_FNUM_LO;

        if (fnum_lo[ch] == val && in_sync(ch)) {
            return;
        }
        fnum_lo[ch] = val;
        if (keyed(ch)) {
            update(ch);
        }
    } else if (reg >= REG_FNUM_HI
               && reg < REG_FNUM_HI + STDL_OPL_CHANNELS) {
        int ch = reg - REG_FNUM_HI;

        if (fnum_hi[ch] == val && in_sync(ch)) {
            return;
        }
        fnum_hi[ch] = val;
        update(ch);
    } else if (reg >= REG_LEVEL && reg < REG_LEVEL + 0x16) {
        int ch = carrier_channel(reg - REG_LEVEL);

        if (ch >= 0) {
            uint8_t lv = (uint8_t)(val & 0x3F);

            if (level[ch] == lv && in_sync(ch)) {
                return;
            }
            level[ch] = lv;
            if (keyed(ch)) {
                update(ch);
            }
        }
    }
}

void STDL_OplReset(void)
{
    int ch;

    /* From the main line, so an IMF replay fed from the program's
     * own timer never installs the sound service inside the
     * interrupt. */
    (void)STDL_ToneOpen();
    for (ch = 0; ch < STDL_OPL_CHANNELS; ch++) {
        STDL_ToneOff(ch);
    }
    memset(fnum_lo, 0, sizeof(fnum_lo));
    memset(fnum_hi, 0, sizeof(fnum_hi));
    memset(level, 0, sizeof(level));
    memset(shadow, 0, sizeof(shadow));
    /* a real OPL is reset by opening it afresh: closing resets it */
    sbla_close();
    sbla_open();
    stdl_opl_move = sbla != NULL ? opl_move : NULL;
}

void STDL_OplDelay(uint32_t us)
{
    if (sbla != NULL) {
        sbla->delay((long)us);
    }
}

int STDL_OplIsFM(void)
{
    return sbla != NULL;
}

int STDL_OplRate(int hz)
{
    int old = dma_hz;

    if (hz >= 0) {
        dma_hz = (uint16_t)(hz == 0 || hz >= 18775 ? 25033
                            : hz >= 9388 ? 12517 : 6258);
    }
    return old;
}

int STDL_OplVolume(int vol)
{
    int old = stdl_opl_vol;

    if (vol >= 0) {
        stdl_opl_vol = (uint8_t)(vol > 64 ? 64 : vol);
    }
    return old;
}
