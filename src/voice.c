/*
 * STDL - Planar Display Library for Atari ST
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * STDL_Voice: fixed-function sample music mixer (see stdl_voice.h).
 *
 * The DMA loops over a small mono ring; a VBL callback runs the
 * sequencer tick and then mixes forward in quarter-ring blocks up to
 * (but not into) the quarter the hardware is playing. At the default
 * music rate of 6258Hz the ring holds ~82ms, a quarter ~20ms, so
 * voice programming is audible within a tick or two of the 50Hz
 * sequencer - tight enough for module playback.
 *
 * Volume is a table, not a multiply: one 256-byte signed row per
 * volume level, built at open. The mixer's inner loop is then one
 * byte fetch, one table fetch and an add per voice-sample; a 68000
 * multiply would cost more than the rest of the loop together.
 *
 * Everything the VBL touches is preallocated at open; SetVoice and
 * friends only write voice state (interrupts briefly masked, so a
 * mainline caller cannot race the tick).
 */

#include <stdlib.h>
#include <string.h>
#include "stdl_internal.h"

/*
 * A ring of vc.nblocks blocks of BLOCK_FRAMES mono s8 frames, mixed a
 * block at a time behind the play head. Four blocks is 82ms at 6258Hz,
 * the slack a late VBL or a disk transfer has before the hardware
 * replays a block. A Falcon plays 12517 where 6258 is asked for (it has
 * no 6258), and four blocks there would be 41ms: so it gets eight, the
 * same 82ms. A device opened at 12517 on purpose keeps its four, and
 * its 41ms of latency.
 */
#define BLOCK_FRAMES 128                 /* a multiple of 4: see mix_block */

typedef struct {
    const int8_t *data;
    uint32_t pos;       /* 16.16 frame position                     */
    uint32_t end;       /* 16.16 end of the current stretch         */
    uint32_t loopstart; /* 16.16 restart point after the first pass */
    uint32_t loopsize;  /* 16.16 loop length, 0 = one-shot          */
    uint32_t step;      /* 16.16 resampling step                    */
    const int8_t *vt;   /* volume table row (VT_ROW)                */
    int16_t repeats;    /* loop passes left; -1 until stopped       */
    uint8_t active;
    uint8_t module;     /* the module player's note, not a program's */
} voice_t;

#ifdef __m68k__
/* 32 bytes, so vc.v[i] and v - vc.v are shifts: at 44, with a short
 * loop's state in here, each was a chain of adds and subtracts */
typedef char voice_t_is_32_bytes[sizeof(voice_t) == 32 ? 1 : -1];
#endif

/*
 * Short loops, written out. Each time a voice reaches the end of a
 * stretch, voice_mix works out the wrap and the next run and calls the
 * inner loop again: about 800 cycles on an 8MHz 68000 however short
 * the stretch. A module's loops can be 8 or 16 frames, so a voice
 * wrapped several times in every block - a fifth of what one port's
 * music cost an STE. A loop under XLOOP_MIN frames that repeats until
 * stopped is copied end to end, at its first wrap, into the voice's own
 * XLOOP_BUF bytes until it is at least XLOOP_MIN long, and plays from
 * there: a whole number of copies, so every frame is the one the short
 * loop would have played, and the voice wraps about once a block. A
 * loop with a pass count keeps its own length, so the count stays
 * exact. The copy is kept for the voice's next note of the same loop
 * started while it plays: a module's channel plays one instrument note
 * after note, and copying again for each was 5K cycles a note, more
 * than the wraps it saved (one port's cutscenes 0.8% slower than its
 * own load-time copies). Any other start drops it (stdl_voice_start), so
 * a voice only ever holds a copy of the loop it is playing - which the
 * caller must leave be anyway - never of a sample it has let go and
 * the caller may have freed, or rewritten in place.
 *
 * Measured and left for later:
 *  - The wrap itself in the inner loop's asm: subtract the loop length
 *    and carry on, a divu for the next run, no return to C - about 250
 *    cycles a wrap instead of 800, and no copy, but a rewrite of every
 *    inner loop and its C twin.
 *  - voice_mix itself in asm: a voice costs about 1.9K cycles a block
 *    before its first frame (the register saves either side of the
 *    call, seven arguments pushed, a 32x16 multiply before each run and
 *    after it); asm might save 1K of that, ~2.4% of an 8MHz STE with
 *    four voices. Unrolling the inner loops to eight frames a pass
 *    took another 2.3% off the mixer, tests/hatari/voicechk.c timed.
 */
#define XLOOP_MIN 1024
#define XLOOP_BUF (2 * XLOOP_MIN)

/* the volume rows: vt[vol][byte] for vol 0..64 (see STDL_OpenVoices) */
#define VOLTAB_BYTES (65 * 256)
#define VT_OFFSET(vol) ((uint32_t)(vol) * 256)
#define VT_ROW(vol) (vc.voltab + VT_OFFSET(vol))

/* the tests' switches (STDL_VT_*, stdl_internal.h): the C loops, the
 * 16-bit sums always, no short-loop copies - one feature at a time, on
 * the host and on the machine (tests/hatari/voicechk.c) */
int stdl_voice_test;

static struct {
    int      open;
    int      dma_freq;
    uint8_t  dma_mode;
    int8_t  *ring;
    void    *ring_alloc;
    int8_t  *voltab;            /* 65 rows of 256 */
    int8_t  *xbuf;              /* XLOOP_BUF a voice, or NULL     */
    const int8_t *xsrc[STDL_VOICES]; /* the loop each holds, or NULL */
    uint16_t xlen[STDL_VOICES]; /* its length in frames            */
    voice_t  v[STDL_VOICES];
    int      fill_block;        /* next block to mix */
    uint8_t  nblocks;           /* 4, or 8 (a power of two) */
    uint16_t ring_frames;       /* nblocks * BLOCK_FRAMES */
    uint8_t  pause_req;         /* stop asked for, not yet taken   */
    uint8_t  paused;            /* DMA actually stopped            */
    uint8_t  silent;            /* consecutive blocks mixed silent */
    uint8_t  fresh;             /* first tick after a (re)start    */
    uint8_t  tick_acc;          /* sequencer 50Hz against the VBL  */
    void   (*tick)(void *);
    void    *tick_ud;
} vc;

#ifndef __m68k__
/* Host tests read the volume table directly - it is built once at
 * open and its symmetry is the property worth asserting, which no
 * amount of mixing through the ring shows as clearly. Compiled out
 * on target, so it costs a port nothing. */
const int8_t *stdl_host_voltab(void)
{
    return vc.voltab;
}

/* a voice as the module player left it (test_module.c): what it plays,
 * where, to where, its step, and its volume row as the 0..64 it was
 * given */
int stdl_host_voice(int v, const int8_t **data, uint32_t *pos,
                    uint32_t *end, uint32_t *step, int *vol)
{
    const voice_t *p = &vc.v[v];

    *data = p->data;
    *pos = p->pos;
    *end = p->end;
    *step = p->step;
    *vol = -1;
    if (p->vt != NULL) {
        int i;

        for (i = 0; i <= 64; i++) {
            if (VT_ROW(i) == p->vt) {
                *vol = i;
            }
        }
    }
    return p->active;
}
#endif

/* refills that arrived too late to stay ahead of the play head;
 * see the tick below. Free to read, never reset except at open. */
uint32_t stdl_voice_late;

static void voice_shutdown(void)
{
    /* terminate-vector context: hardware and vectors only */
    stdl_dma_stop();
    vc.open = 0;
    stdl_voice_hz = 0;
    stdl.dma_owner = STDL_DMA_FREE;
}

/*
 * Mixing. Each voice adds into a block of 16-bit sums, and the sums
 * go to the ring through one clamp table at the end - rather than
 * each voice adding into the s8 ring and clamping there. Two
 * reasons, one of each kind:
 *
 *  - Speed. The old per-voice loop clamped every sample with two
 *    compares and compiled, under gcc 4.6, to about 170 cycles a
 *    voice-sample; four voices at 6258Hz took 45% of an 8MHz STE,
 *    measured under a port playing four-channel modules. The loop
 *    below is a byte fetch, a table fetch and an add, with the
 *    16.16 step split so the carry does the work, and the one clamp
 *    costs a table lookup a frame. Both loops are unrolled four
 *    times. Four voices now mix a block in 5.2ms on an 8MHz STE,
 *    everything in: 25% of the machine at 6258Hz (5.8ms and 28%
 *    before the unrolling). tests/hatari/voicechk.c is that
 *    measurement.
 *  - Correctness. Clamping after each voice saturates the partial
 *    sums: three loud voices clipped at +127 before a fourth
 *    negative one came back down. The sum clamped once is the sum.
 *
 * Each voice also works out how many frames it can run before its
 * stretch ends, once per stretch, so the inner loop carries no end
 * test at all.
 *
 * The inner loop is 68000 assembly on target with the same loop in
 * C beside it (voice_run_c): the C is what tests/host exercises, and
 * both are built on target so tests/hatari/voicechk.c can run the
 * same mixes through each and compare them byte for byte.
 */

static int16_t mixacc[BLOCK_FRAMES];

/* s16 sum of up to four half-scale voices, -256..252, to s8 */
static int8_t clamp_tab[512];
#define CLAMP_MID (clamp_tab + 256)

static void clamp_build(void)
{
    int i;
    for (i = -256; i < 256; i++) {
        CLAMP_MID[i] = (int8_t)(i > 127 ? 127 : (i < -128 ? -128 : i));
    }
}

/*
 * Where a voice's frames go. Voices that could overflow a byte together
 * each add into mixacc's 16-bit sums, the first storing, and the clamp
 * table takes the sums to the ring. Voices that cannot overflow one go
 * straight into the ring: no 16-bit block, no clamp pass, the same
 * bytes. A row at volume v holds -v..v-1 (v * s / 128 toward zero for
 * s from -128), so voices whose volumes add up to 128 or less sum
 * within -128..127: any one or two, the usual case for sound effects,
 * and the four channels of a module at a quarter of full volume or
 * less, as a port playing music under its effects does. With the
 * one-frame step below,
 * SDL_mixer chunks went from 9% to 5% of an 8MHz STE for one at
 * 6258Hz, 15% to 9% for two and 26% to 20% for four
 * (tests/hatari/mixbench.c). Four resampled voices, a module at 16 a
 * channel (one port's default music volume): that port's cutscenes
 * took 5.3% less of an 8MHz STE with the music playing, cycle-exact.
 */
enum { MIX_WSTORE, MIX_WADD, MIX_BSTORE, MIX_BADD };

/* run frames of one voice into dst, in one of the modes above. pos is
 * 16.16. */
static uint32_t voice_run_c(void *dst, const int8_t *data,
                            const int8_t *vt, uint32_t pos,
                            uint32_t step, int run, int mode)
{
    int16_t *acc = (int16_t *)dst;
    int8_t *out = (int8_t *)dst;

    switch (mode) {
    case MIX_WSTORE:
        while (run-- > 0) {
            *acc++ = vt[(uint8_t)data[pos >> 16]];
            pos += step;
        }
        break;
    case MIX_WADD:
        while (run-- > 0) {
            *acc = (int16_t)(*acc + vt[(uint8_t)data[pos >> 16]]);
            acc++;
            pos += step;
        }
        break;
    case MIX_BSTORE:
        while (run-- > 0) {
            *out++ = vt[(uint8_t)data[pos >> 16]];
            pos += step;
        }
        break;
    default:
        while (run-- > 0) {
            *out = (int8_t)(*out + vt[(uint8_t)data[pos >> 16]]);
            out++;
            pos += step;
        }
        break;
    }
    return pos;
}

#ifdef __m68k__

/* The same loop by hand. The 16.16 position is split: the integer
 * part in a long whose upper word stays clear (frames are at most
 * 65535) to index the sample, the fraction in a word. add.w of the
 * step's fraction sets X on overflow and addx.w of its integer part
 * takes the carry into the index; nothing between the two touches X.
 * The index register's upper byte is cleared once, before the loop,
 * and only its low byte is ever loaded. The position the run ends
 * at is worked out here rather than read back, so the word add may
 * wrap past a stretch's end without it mattering.
 *
 * A voice at the device's own rate - every SDL_mixer chunk, which is
 * converted to that rate when it loads - steps exactly one frame, and
 * then the sample is walked with a post-increment instead: no index,
 * no fraction, 14 cycles a sample less.
 *
 * Four samples to a pass: .rept writes the body out four times, so
 * the dbra closing the loop is paid once in four samples rather than
 * on each - it was 12 of the 68 cycles a sample cost. A run that is
 * not a multiple of four enters its first pass part-way in, (-run & 3)
 * bodies along: every instruction in a body is a fixed size, and the
 * jmp adds the body's size times the skip to the block's start. The
 * sizes: an indexed move.b is 4 bytes, a post-increment move.b, ext,
 * add.b, add.w, addx.w and a word move to (An)+ 2 each.
 */
#define VOICE_RUN_ASM(body)             \
    "moveq #0,%%d0\n\t"                 \
    "jmp (1f,%%pc,%4.w)\n"               \
    "1:\n\t"                             \
    ".rept 4\n\t"                        \
    body                                 \
    ".endr\n\t"                          \
    "dbra %3,1b"

/* resampled: %1 data, %5 index, %6 fraction, %7/%8 the step's parts */
#define VR_STEP "add.w %8,%6\n\taddx.w %7,%5\n\t"
#define VR_W(store) "move.b (%1,%5.l),%%d0\n\t" \
    "move.b (%2,%%d0.w),%%d1\n\text.w %%d1\n\t" store " %%d1,(%0)+\n\t" VR_STEP
#define VR_BSTORE "move.b (%1,%5.l),%%d0\n\t" \
    "move.b (%2,%%d0.w),(%0)+\n\t" VR_STEP
#define VR_BADD "move.b (%1,%5.l),%%d0\n\t" \
    "move.b (%2,%%d0.w),%%d1\n\tadd.b %%d1,(%0)+\n\t" VR_STEP
/* one frame a step: %1 walks the sample */
#define V1_W(store) "move.b (%1)+,%%d0\n\t" \
    "move.b (%2,%%d0.w),%%d1\n\text.w %%d1\n\t" store " %%d1,(%0)+\n\t"
#define V1_BSTORE "move.b (%1)+,%%d0\n\tmove.b (%2,%%d0.w),(%0)+\n\t"
#define V1_BADD "move.b (%1)+,%%d0\n\t" \
    "move.b (%2,%%d0.w),%%d1\n\tadd.b %%d1,(%0)+\n\t"

#define VR_ASM(body)                                                     \
    __asm__ volatile(VOICE_RUN_ASM(body)                                 \
        : "+a"(dst), "+a"(data), "+a"(vt), "+d"(count)                   \
        : "d"(skip)                                                      \
        : "d0", "d1", "cc", "memory")
/* the resampled bodies move the index and fraction: outputs there */
#define VRS_ASM(body)                                                    \
    __asm__ volatile(VOICE_RUN_ASM(body)                                 \
        : "+a"(dst), "+a"(data), "+a"(vt), "+d"(count), "+d"(skip),      \
          "+d"(ipos), "+d"(fpos)                                         \
        : "d"(istep), "d"(fstep)                                         \
        : "d0", "d1", "cc", "memory")

/* One function per kind, so each carries only its own loop and the
 * choice is made once a block rather than on every run: with the four
 * kinds in one function, four resampled voices - a module - mixed 2%
 * slower than before any of this, for the switch and the registers. */
#define VR_SETUP(bytes)                                                  \
    uint32_t ipos = pos >> 16;                                           \
    uint16_t fpos = (uint16_t)pos, fstep = (uint16_t)step;               \
    uint16_t istep = (uint16_t)(step >> 16);                             \
    int16_t count = (int16_t)(((run + 3) >> 2) - 1);                     \
    uint16_t skip = (uint16_t)((-run & 3) * (bytes))

static uint32_t vr_word(void *dst, const int8_t *data, const int8_t *vt,
                        uint32_t pos, uint32_t step, int run, int mode)
{
    VR_SETUP(16);
    if (mode & 1) {
        VRS_ASM(VR_W("add.w"));
    } else {
        VRS_ASM(VR_W("move.w"));
    }
    return pos + stdl_mul32x16(step, (uint16_t)run);
}

static uint32_t vr_byte(void *dst, const int8_t *data, const int8_t *vt,
                        uint32_t pos, uint32_t step, int run, int mode)
{
    if (mode & 1) {
        VR_SETUP(14);
        VRS_ASM(VR_BADD);
    } else {
        VR_SETUP(12);
        VRS_ASM(VR_BSTORE);
    }
    return pos + stdl_mul32x16(step, (uint16_t)run);
}

static uint32_t v1_word(void *dst, const int8_t *data, const int8_t *vt,
                        uint32_t pos, uint32_t step, int run, int mode)
{
    int16_t count = (int16_t)(((run + 3) >> 2) - 1);
    uint16_t skip = (uint16_t)((-run & 3) * 10);

    (void)step;
    data += pos >> 16;
    if (mode & 1) {
        VR_ASM(V1_W("add.w"));
    } else {
        VR_ASM(V1_W("move.w"));
    }
    return pos + ((uint32_t)run << 16);
}

static uint32_t v1_byte(void *dst, const int8_t *data, const int8_t *vt,
                        uint32_t pos, uint32_t step, int run, int mode)
{
    int16_t count = (int16_t)(((run + 3) >> 2) - 1);
    uint16_t skip;

    (void)step;
    data += pos >> 16;
    if (mode & 1) {
        skip = (uint16_t)((-run & 3) * 8);
        VR_ASM(V1_BADD);
    } else {
        skip = (uint16_t)((-run & 3) * 6);
        VR_ASM(V1_BSTORE);
    }
    return pos + ((uint32_t)run << 16);
}

typedef uint32_t (*voice_run_fn)(void *, const int8_t *, const int8_t *,
                                 uint32_t, uint32_t, int, int);

/* the loop for a voice's step and the block's mode, or the C */
static __inline__ __attribute__((always_inline))
voice_run_fn voice_runner(uint32_t step, int bytes)
{
    if (stdl_voice_test & STDL_VT_C) {
        return voice_run_c;
    }
    if (step == 0x10000u) {
        return bytes ? v1_byte : v1_word;
    }
    return bytes ? vr_byte : vr_word;
}
#endif

/*
 * Frames a stretch has left, d (16.16) short of its end: ceil(d /
 * step), or a frame under it, never 0. The caller has already found
 * d under a block's worth of steps, so the quotient fits a word and
 * divu.w does it, not __udivsi3 - which cost several hundred cycles
 * a stretch and made a short loop, a stretch a frame or two long,
 * dearer than the samples it plays. A step past a word is shifted
 * down with d and rounded up, so the quotient can only come out low;
 * stopping a frame early costs one more pass round the stretch loop
 * and changes nothing that is heard.
 */
static int frames_left(uint32_t d, uint32_t step)
{
    uint32_t n = d - 1;

    if (step > 0xFFFF) {
        do {
            step >>= 1;
            n >>= 1;
        } while (step > 0x7FFF);
        step++;
    }
    return stdl_divu(n, (uint16_t)step) + 1;
}

/* A short loop's copies in the voice's buffer (see XLOOP_MIN), doubled
 * until at least XLOOP_MIN frames - under XLOOP_BUF, as the loop is
 * under XLOOP_MIN - and the voice moved onto them: the loop starts at
 * the buffer's first frame. A first doubling of an odd length copies
 * to an odd address a byte at a time; every one after it is even. */
static const int8_t *loop_written_out(voice_t *v)
{
    const int i = (int)(v - vc.v);
    int8_t *buf = vc.xbuf + i * XLOOP_BUF;
    const int8_t *src = v->data + (v->loopstart >> 16);
    const uint32_t len = v->loopsize >> 16;
    uint32_t n = len;

    if (src != vc.xsrc[i] || len != vc.xlen[i]) {
        memcpy(buf, src, len);
        for (; n < XLOOP_MIN; n += n) {
            memcpy(buf + n, buf, n);
        }
        vc.xsrc[i] = src;
        vc.xlen[i] = (uint16_t)len;
    } else {
        while (n < XLOOP_MIN) {
            n += n;
        }
    }
    v->data = buf;
    v->loopstart = 0;
    v->loopsize = n << 16;
    return buf;
}

/* one voice through the block into dst - mixacc or the ring, as mode
 * says - looping or ending as it goes; or, with skip, through the block
 * unmixed, its position moved on by the steps each run would have
 * taken, through the same wraps and to the same end. Inlined into one
 * function per kind of block (below), so the word blocks a module
 * mixes compile to what they were before the byte blocks existed. */
static __inline__ __attribute__((always_inline))
void voice_mix(voice_t *v, int mode, void *dst, const int bytes, const int skip)
{
    const int8_t *vt = v->vt;
    const int8_t *data = v->data;
    uint32_t pos = v->pos, step = v->step, end = v->end;
    int n = 0;
#ifdef __m68k__
    const voice_run_fn run_fn = skip ? NULL : voice_runner(step, bytes);
#endif

    while (n < BLOCK_FRAMES) {
        int run = BLOCK_FRAMES - n;
        if (pos >= end) {
            uint32_t over = pos - end;
            if (v->loopsize == 0 || v->repeats == 0) {
                v->active = 0;
                if (mode == MIX_WSTORE) {
                    memset((int16_t *)dst + n, 0,
                           (BLOCK_FRAMES - n) * sizeof(int16_t));
                } else if (mode == MIX_BSTORE) {
                    memset((int8_t *)dst + n, 0, BLOCK_FRAMES - n);
                }
                break;
            }
            /* Paula-style: after the current stretch ends, playback
             * confines to the loop region. The overshoot carries in,
             * as Paula's period counter would carry it: dropped, a
             * loop a few frames long came back late every time round
             * and played flat. It is under a step, so only a loop
             * shorter than a step needs the remainder. */
            if (over >= v->loopsize) {
                over %= v->loopsize;
            }
            if (v->repeats > 0) {
                v->repeats--;
            }
            if (v->repeats < 0 && v->loopsize < ((uint32_t)XLOOP_MIN << 16)
                && vc.xbuf != NULL && !(stdl_voice_test & STDL_VT_NOXLOOP)) {
                data = loop_written_out(v);
            }
            pos = v->loopstart + over;
            end = v->loopstart + v->loopsize;
            v->end = end;
        }
        /* stop where pos reaches end: every frame reads inside */
        if (stdl_mul32x16(step, (uint16_t)(run - 1)) >= end - pos) {
            run = frames_left(end - pos, step);
        }
        if (skip) {
            pos += stdl_mul32x16(step, (uint16_t)run);
        } else {
#ifdef __m68k__
            pos = run_fn(bytes ? (void *)((int8_t *)dst + n)
                               : (void *)((int16_t *)dst + n),
                         data, vt, pos, step, run, mode);
#else
            pos = voice_run_c(bytes ? (void *)((int8_t *)dst + n)
                                    : (void *)((int16_t *)dst + n),
                              data, vt, pos, step, run, mode);
#endif
        }
        n += run;
    }
    v->pos = pos;
}

static __attribute__((noinline))
void voice_mix_w(voice_t *v, int mode)
{
    voice_mix(v, mode, mixacc, 0, 0);
}

static __attribute__((noinline))
void voice_mix_b(voice_t *v, int mode, int8_t *dst)
{
    voice_mix(v, mode, dst, 1, 0);
}

/* a voice at volume 0, whose row is zeroes, through the block: it adds
 * nothing, so it is not mixed, only moved on. Mixed, it cost what a
 * heard voice does - a module's channel faded out or cut by C00 or ECx
 * among them - 1.1ms a block on an STE, where moved on it is 0.16ms
 * (VOICECHK). */
static __attribute__((noinline))
void voice_skip(voice_t *v)
{
    voice_mix(v, MIX_BADD, NULL, 1, 1);
}

/*
 * The OPL's music, while it plays into the voices (opl.c, stdl_opl_mix):
 * each block, the next BLOCK_FRAMES of it are read into opl_buf and
 * mixed as one more voice, at stdl_opl_vol, stepping a frame at a time.
 * Read even at volume 0, since the reads are what keep the music going.
 * A word array, so the buffer is even and the read can copy longs.
 */
static int16_t opl_words[BLOCK_FRAMES / 2];
static voice_t opl_voice;

static int opl_block(void)
{
    voice_t *const v = &opl_voice;

    if (stdl_opl_mix == NULL) {
        return 0;
    }
    (void)stdl_opl_mix(opl_words, BLOCK_FRAMES);
    if (stdl_opl_vol == 0) {
        return 0;
    }
    v->data = (const int8_t *)opl_words;
    v->pos = 0;
    v->end = (uint32_t)BLOCK_FRAMES << 16;
    v->loopsize = 0;
    v->step = 0x10000UL;
    v->vt = VT_ROW(stdl_opl_vol);
    v->active = 1;
    return 1;
}

/* mix one quarter of the ring; returns 0 if it wrote pure silence with
 * no voice playing, which is what the deferred stop in the tick below
 * waits for. The OPL's music counts as playing. */
static int mix_block(int8_t *dst)
{
    int active = 0, mode;
    uint8_t heard = 0;              /* a bit for each voice to mix */
    uint32_t rows = 0;
    const int opl = opl_block();
    int i, n;

    for (i = 0; i < STDL_VOICES; i++) {
        voice_t *const v = &vc.v[i];

        if (!v->active) {
            continue;
        }
        active = 1;
        /* the volumes, as their rows' offsets (VT_ROW): from the rows
         * themselves, so a volume changed under the mix cannot
         * disagree with the row it reads */
        if (v->vt != vc.voltab || (stdl_voice_test & STDL_VT_NOSKIP)) {
            heard |= (uint8_t)(1 << i);
            rows += (uint32_t)(v->vt - vc.voltab);
        } else {
            voice_skip(v);
        }
    }
    if (heard == 0 && !opl) {
        memset(dst, 0, BLOCK_FRAMES);
        return active;
    }
    if (opl) {
        rows += (uint32_t)(opl_voice.vt - vc.voltab);
    }
    if (rows <= VT_OFFSET(128) && !(stdl_voice_test & STDL_VT_WORDS)) {
        /* no sum that can clip: straight into the ring (see above) */
        mode = MIX_BSTORE;
        if (opl) {
            voice_mix_b(&opl_voice, mode, dst);
            mode = MIX_BADD;
        }
        for (i = 0; i < STDL_VOICES; i++) {
            if (heard & (1 << i)) {
                voice_mix_b(&vc.v[i], mode, dst);
                mode = MIX_BADD;
            }
        }
        return 1;
    }
    mode = MIX_WSTORE;
    if (opl) {
        voice_mix_w(&opl_voice, mode);
        mode = MIX_WADD;
    }
    for (i = 0; i < STDL_VOICES; i++) {
        if (heard & (1 << i)) {
            voice_mix_w(&vc.v[i], mode);
            mode = MIX_WADD;
        }
    }
#ifdef __m68k__
    if (!(stdl_voice_test & STDL_VT_C)) {
        /* four frames a pass, as the voices are; a block is a whole
         * number of passes, so there is no part-way entry here */
        const int16_t *acc = mixacc;
        const int8_t *mid = CLAMP_MID;
        int16_t count = BLOCK_FRAMES / 4 - 1;
        __asm__ volatile(
            "1:\n\t"
            ".rept 4\n\t"
            "move.w (%0)+,%%d0\n\t"
            "move.b (%1,%%d0.w),(%2)+\n\t"
            ".endr\n\t"
            "dbra %3,1b"
            : "+a"(acc), "+a"(mid), "+a"(dst), "+d"(count)
            :
            : "d0", "cc", "memory");
        return 1;
    }
#endif
    for (n = 0; n < BLOCK_FRAMES; n++) {
        dst[n] = CLAMP_MID[mixacc[n]];
    }
    return 1;
}

#ifdef __m68k__
/* tests/hatari/voicechk.c: mix one block into dst from the current
 * voices, as the tick would */
int stdl_voice_mix_block(int8_t *dst)
{
    return mix_block(dst);
}
#endif

/* the VBL callback: sequencer tick (50 a second), then mix forward */
static void voice_vbl(void)
{
    uint32_t off;
    int play_block, guard;

    /* staged colours before the mixing, which can take the beam into
     * the picture: their own slot may come after this one in TOS's
     * queue (palstage.c). The hook says staging runs: a release clears
     * it with the slots, and leaves this pointer */
    if (stdl_pal_apply_hook != NULL && stdl_pal_vbl != NULL) {
        stdl_pal_vbl();
    }
    if (!vc.open || vc.paused) {
        /* paused: the DMA is stopped, so there is no play head to
         * chase and no sequencer time to advance. See
         * STDL_PauseVoices - the tick does not run either. */
        return;
    }
    if (vc.tick != NULL) {
        /* The sequencer wants 50 a second whatever the display runs
         * at, or a song written for the 50Hz VBL plays 20% fast
         * after STDL_SetRefresh(60): at 60Hz one VBL in six passes
         * it by. The same accumulator music_tick uses. */
        vc.tick_acc = (uint8_t)(vc.tick_acc + 50);
        if (vc.tick_acc >= stdl_vbl_hz) {
            vc.tick_acc = (uint8_t)(vc.tick_acc - stdl_vbl_hz);
            vc.tick(vc.tick_ud);
        }
    }
    off = stdl_dma_counter() - (uint32_t)(uintptr_t)vc.ring;
    if (off >= (uint32_t)vc.ring_frames) {
        return;                 /* counter mid-reload; next tick */
    }
    play_block = (int)(off / BLOCK_FRAMES);
    /* chase the play head: fill every block behind it, stopping
     * at the one the hardware is reading */
    for (guard = 0; guard < vc.nblocks - 1; guard++) {
        if (vc.fill_block == play_block) {
            break;
        }
        if (mix_block(vc.ring + vc.fill_block * BLOCK_FRAMES)) {
            vc.silent = 0;
        } else if (vc.silent < vc.nblocks) {
            vc.silent++;        /* nblocks = the whole ring is zeroes */
        }
        vc.fill_block = (vc.fill_block + 1) & (vc.nblocks - 1);
    }
    if (guard == vc.nblocks - 1 && !vc.fresh) {
        /* Three blocks filled and still not caught up: this tick
         * arrived so late that the play head has run on past what
         * was ready, and the hardware has replayed or half-read a
         * block. With silence in the ring that is inaudible, which
         * is why it needs counting rather than listening - a probe
         * playing zeroes cannot fail this way, and two of ours
         * could not. A frame the VBL never got is the usual cause;
         * a synchronous disk transfer is two to three blocks of
         * this ring.
         *
         * Not on the first tick after a start, which fills three
         * blocks by construction: playback begins in block 0 with
         * fill_block at 1, so the chase has the whole rest of the
         * ring to do and the count means the opposite of late. It
         * has always been so at open; it only started mattering
         * when resume made it happen repeatedly, which is what a
         * port watching this counter would have read as stalls. */
        stdl_voice_late++;
    }
    vc.fresh = 0;
    /*
     * Deferred stop. STDL_PauseVoices only asks: the DMA stops here,
     * once four consecutive blocks have been mixed as pure silence
     * and the ring therefore holds nothing but zeroes wherever the
     * play head is. Stopping the DMA parks the DAC on whatever byte
     * it last read, so stopping mid-waveform would leave a DC step
     * at the pause and another at the resume - two clicks bought by
     * an API whose whole purpose is to avoid one. Waiting costs at
     * most a ring (82ms at 6258Hz) and nobody can hear the wait.
     */
    if (vc.pause_req && vc.silent >= vc.nblocks) {
        stdl_dma_stop();
        vc.paused = 1;
    }
}

static int open_voices(int freq);

/* The OPL, if it is on the DMA, steps aside first, and once the voices
 * are open (or not) it plays into them (or goes back): opl.c. */
int STDL_OpenVoices(int freq)
{
    int r;

    if (stdl_opl_move != NULL) {
        stdl_opl_move(1);
    }
    r = open_voices(freq);
    if (stdl_opl_move != NULL) {
        stdl_opl_move(0);
    }
    return r;
}

static int open_voices(int freq)
{
    int level, s;

    if (vc.open) {
        STDL_SetError("voices already open");
        return -1;
    }
    if (!stdl.initialised) {
        STDL_Init(STDL_INIT_AUDIO);
    }
    if (!stdl.mach.has_dma_sound) {
        STDL_SetError("no DMA sound (the _SND cookie's bit 1)");
        return -1;
    }
    STDL_SamplePlaying();       /* expire a finished one-shot */
    if (stdl.dma_owner != STDL_DMA_FREE) {
        STDL_SetError("sound DMA in use");
        return -1;
    }

    memset(&vc, 0, sizeof(vc));
    vc.dma_freq = stdl_dma_rates[stdl_dma_nearest(freq)];
    vc.dma_mode = (uint8_t)(stdl_dma_nearest(freq) | 0x80); /* mono */
    /* 6258 asked for and 12517 given (a Falcon): twice the blocks */
    vc.nblocks = (uint8_t)((stdl_dma_nearest(freq) == 1
                            && freq < (stdl_dma_rates[0]
                                       + stdl_dma_rates[1]) / 2) ? 8 : 4);
    vc.ring_frames = (uint16_t)(vc.nblocks * BLOCK_FRAMES);

    /* Guard bytes past the ring, and the whole allocation cleared
     * below - not just the ring_frames the mixer writes.
     *
     * The DMA is handed start = ring and end = ring + ring_frames,
     * and the frame at `end` should not be played. Should: a real
     * STE clicked once per loop with a ring of pure silence, at
     * 12.2Hz against the 81.8ms this ring takes at 6258Hz, and the
     * bytes immediately past it were uninitialised heap. Hatari
     * records that same configuration as digital silence, so the
     * emulator cannot say whether the hardware reads the word at
     * the end address before it stops.
     *
     * Rather than answer that, make it not matter: anything read at
     * or just past the end address is now a zero this code wrote.
     * Four bytes because the DMA fetches words and the ring is
     * aligned up by one. */
    vc.ring_alloc = stdl_stram_alloc(vc.ring_frames + 8UL);
    /* the volume rows, then each voice's buffer for a short loop
     * (XLOOP_MIN); without the room for those, short loops wrap as
     * they are */
    vc.voltab = malloc(VOLTAB_BYTES + STDL_VOICES * XLOOP_BUF);
    if (vc.voltab != NULL) {
        vc.xbuf = vc.voltab + VOLTAB_BYTES;
    } else {
        vc.voltab = malloc(VOLTAB_BYTES);
    }
    if (vc.ring_alloc == NULL || vc.voltab == NULL) {
        stdl_stram_free(vc.ring_alloc);
        free(vc.voltab);
        memset(&vc, 0, sizeof(vc));
        STDL_SetError(vc.ring_alloc == NULL
                      ? "no ST RAM for the voice ring (the sound DMA "
                        "cannot reach alt-RAM)"
                      : "out of memory for voice mixer");
        return -1;
    }
    memset(vc.ring_alloc, 0, vc.ring_frames + 8UL);
    vc.ring = (int8_t *)(((uintptr_t)vc.ring_alloc + 1) & ~(uintptr_t)1);

    /*
     * Volume rows: vt[vol][byte] = (int8)byte * vol / 128, so a
     * voice at vol 64 is the sample halved and two of them sum to
     * the full s8 range exactly. Three or four loud voices clip,
     * which the mixer clamps.
     *
     * Rounded toward zero, not shifted. An arithmetic >> is a floor,
     * which is not symmetric about zero: at vol 16 every negative
     * input from -1 down mapped to -1 while every small positive
     * mapped to 0, so a quiet sample came out as a DC-biased square
     * wave toggling at its own zero crossings. On a DMA DAC in
     * silence that is an audible tick, heard on real hardware as an
     * intermittent spike under an ambient effect playing at vol 16.
     * Even at vol 64 it was lopsided: -1 and -2 gave -1 where +1 and
     * +2 gave 0. Truncating toward zero costs a branch per entry of
     * a table built once at open, and nothing per sample.
     *
     * The divisor is 128 and not 256, which is the other half of
     * the same report. Scaling an 8-bit sample into an 8-bit table
     * loses resolution at low volumes whatever the rounding: the
     * old rule reserved headroom for four voices at once, so full
     * scale was s/4 and a voice at vol 16 was s/16 - only the
     * loudest sixteenth of the range survived, and an ambient
     * effect at that volume was inaudible even once it had stopped
     * clicking. Halving the reserve doubles what survives at every
     * volume. Two voices still sum exactly; three or four loud ones
     * clip instead of wrapping, because the mixer clamps.
     *
     * That is a deliberate trade and it makes every port louder.
     * Clipping needs three voices near peak at the same moment,
     * where the old rule needed none - against six decibels of
     * resolution on every quiet sound, at every volume, all the
     * time. Paula applies volume after the DAC and keeps its
     * resolution regardless, which no table here can match; this is
     * the closest an 8-bit table gets.
     */
    clamp_build();
    for (level = 0; level <= 64; level++) {
        int8_t *row = VT_ROW(level);
        for (s = 0; s < 256; s++) {
            const int v = (int)(int8_t)s * level;
            row[s] = (int8_t)(v < 0 ? -((-v) >> 7) : (v >> 7));
        }
    }

    if (STDL_AddVBL(voice_vbl) < 0) {
        stdl_stram_free(vc.ring_alloc);
        free(vc.voltab);
        memset(&vc, 0, sizeof(vc));
        return -1;
    }
    vc.fill_block = 1;          /* playback starts in block 0 */
    vc.fresh = 1;               /* so the first chase is not "late" */
    stdl_voice_late = 0;
    vc.open = 1;
    stdl_voice_hz = (uint16_t)vc.dma_freq;
    stdl.dma_owner = STDL_DMA_VOICES;
    stdl_shutdown_audio = voice_shutdown;
    stdl_dma_start(vc.ring, vc.ring_frames, vc.dma_mode, 1);
    return 0;
}

void STDL_CloseVoices(void)
{
    if (!vc.open) {
        return;
    }
    STDL_RemoveVBL(voice_vbl);
    stdl_dma_stop();
    if (stdl.dma_owner == STDL_DMA_VOICES) {
        stdl.dma_owner = STDL_DMA_FREE;
    }
    stdl_stram_free(vc.ring_alloc);
    free(vc.voltab);
    memset(&vc, 0, sizeof(vc));
    stdl_voice_hz = 0;
    if (stdl_opl_move != NULL) {
        stdl_opl_move(0);           /* the DMA is free for it again */
    }
}

int STDL_VoicesOpen(void)
{
    return vc.open;
}

/*
 * Ask for the DMA to stop; see the header. A byte write, so it is
 * free to call every frame and safe against the VBL without masking
 * interrupts - which matters, because a port with a border open
 * cannot afford a mask here.
 *
 * The stop itself happens in the tick, once the ring has drained to
 * silence. If a voice is still playing it never does: this is a
 * request to stop when there is nothing left to hear, not a mute.
 */
void STDL_PauseVoices(void)
{
    if (vc.open) {
        vc.pause_req = 1;
    }
}

void STDL_ResumeVoices(void)
{
    if (!vc.open) {
        return;
    }
    vc.pause_req = 0;
    if (!vc.paused) {
        /* Cancelling a pause that never took effect, which is the
         * common case for a port that pauses between effects: the
         * DMA never stopped, the play head never moved, and there
         * is nothing at all to do. */
        return;
    }
    /*
     * Nothing races this: the device is stopped and the VBL returns
     * at its first test while `paused` is set, so the ring and the
     * chase state are ours to rewrite without masking interrupts.
     *
     * The clear is belt-and-braces - the deferred stop only fires on
     * a silent ring - but playback restarts at block 0 whatever got
     * us here, and a resume that can replay a stale block is exactly
     * the click this API exists to avoid.
     */
    memset(vc.ring, 0, vc.ring_frames);
    vc.fill_block = 1;
    vc.fresh = 1;
    vc.silent = 0;
    stdl_dma_start(vc.ring, vc.ring_frames, vc.dma_mode, 1);
    vc.paused = 0;              /* last: re-arms the tick */
}

int STDL_VoicesPaused(void)
{
    return vc.paused;
}

/* a voice started: its step worked out by the caller, its first frame
 * START (0, or a module's sample offset). MODULE says whose it is, in
 * the same masked store as the rest: the module player leaves a voice
 * alone while a program's sound is on it (stdl_voice_taken) */
void stdl_voice_play(int v, const int8_t *data, uint32_t len,
                     uint32_t loop_off, uint32_t loop_len,
                     uint32_t step, uint8_t vol, int repeats,
                     uint32_t start, int module)
{
    voice_t *p;
    uint32_t end, loopstart, loopsize;
    const int8_t *vt;
    int16_t rep;
    uint16_t sr;

    if (!vc.open || v < 0 || v >= STDL_VOICES) {
        return;
    }
    p = &vc.v[v];
    if (data == NULL || len == 0 || step == 0) {
        p->active = 0;
        return;
    }
    if (len > 0xFFFF) {
        len = 0xFFFF;           /* 16.16 positions; see the header */
    }
    if (loop_off > len) {
        loop_off = len;
    }
    if (loop_len > len - loop_off) {
        loop_len = len - loop_off;
    }
    if (start >= len) {
        p->active = 0;          /* an offset past the sample's end */
        return;
    }
    if (vol > 64) {
        vol = 64;
    }
    end = len << 16;
    loopstart = loop_off << 16;
    loopsize = loop_len << 16;
    vt = VT_ROW(vol);
    rep = (int16_t)((repeats < 0) ? -1 : (repeats > 0x7FFF ? 0x7FFF : repeats));
    sr = stdl_int_off();
    /*
     * Any pending pause starts its drain again from here. Without
     * this, a voice programmed while a pause is waiting can be cut
     * off before it is ever heard: vc.silent saturates at nblocks during
     * the quiet, and the deferred stop only needs a tick that mixes
     * nothing to fire - which happens about once in 44, the block
     * period being 20.45ms against the VBL's 20. The DMA would stop
     * with the voice active, leaving it silent, STDL_VoiceActive
     * stuck at 1 and the eventual resume restarting mid-waveform.
     * Clearing it here is what makes "not a mute" true.
     */
    vc.silent = 0;
    /* the short loop's copy goes unless this note, started on a
     * playing voice, plays the same loop (see XLOOP_MIN) */
    if (!p->active || rep >= 0 || data + loop_off != vc.xsrc[v] || loop_len != vc.xlen[v]) {
        vc.xsrc[v] = NULL;
    }
    p->active = 0;              /* keep the mixer off a half-set voice */
    p->data = data;
    p->pos = start << 16;
    p->end = end;
    p->loopstart = loopstart;
    p->loopsize = loopsize;
    p->step = step;
    p->vt = vt;
    p->repeats = rep;
    p->module = (uint8_t)module;
    p->active = 1;
    stdl_int_restore(sr);
}

/* STDL_SetVoice with a loop count: the loop comes round `repeats`
 * more times, then the voice ends (-1: until stopped). Set in the same
 * masked store as the rest of the voice, so even a sound shorter than
 * a block is counted exactly - provided a step is no longer than the
 * loop, since one wrap counts one pass however many it skips. At the
 * device rate, as the SDL_mixer layer plays every chunk, it always
 * is. Internal: Mix_PlayChannel(channel, chunk, loops) is this with
 * loops. */
void stdl_voice_start(int v, const int8_t *data, uint32_t len,
                      uint32_t loop_off, uint32_t loop_len,
                      uint32_t freq, uint8_t vol, int repeats)
{
    /*
     * Everything is worked out before interrupts go off, so only the
     * stores are masked. The step's division, a __udivsi3 call then (a
     * scanline or so on an 8MHz machine), used to sit inside the mask:
     * a module player retriggering from the tick put these calls about
     * 2ms into the frame, where an open top border's Timer A lands, and
     * held it off past its grace - the border was lost about one frame
     * in forty with a tick timed to hit it (tests/hatari/ovvoice.c
     * sweeps the calls across the window; none now). Closed, the rate
     * is 0 and nothing divides: the step's 0 is refused there anyway.
     */
    stdl_voice_play(v, data, len, loop_off, loop_len,
                    vc.open ? stdl_div32x16(freq << 16, (uint16_t)vc.dma_freq) : 0,
                    vol, repeats, 0, 0);
}

int stdl_voice_taken(int v)
{
    return vc.v[v].active && !vc.v[v].module;
}

/* whatever is sounding is the module player's from here */
void stdl_voices_claim(void)
{
    int v;

    for (v = 0; v < STDL_VOICES; v++) {
        vc.v[v].module = 1;
    }
}

void stdl_voice_step(int v, uint32_t step)
{
    if (vc.open && v >= 0 && v < STDL_VOICES && step != 0) {
        vc.v[v].step = step;
    }
}

int stdl_voice_rate(void)
{
    return vc.open ? vc.dma_freq : 0;
}

int stdl_voice_ticking(void (*fn)(void *))
{
    return vc.open && vc.tick == fn;
}

void STDL_SetVoice(int v, const int8_t *data, uint32_t len,
                   uint32_t loop_off, uint32_t loop_len,
                   uint32_t freq, uint8_t vol)
{
    stdl_voice_start(v, data, len, loop_off, loop_len, freq, vol, -1);
}

void STDL_StopVoice(int v)
{
    if (vc.open && v >= 0 && v < STDL_VOICES) {
        vc.v[v].active = 0;
    }
}

int STDL_VoiceActive(int v)
{
    if (!vc.open || v < 0 || v >= STDL_VOICES) {
        return 0;
    }
    return vc.v[v].active;
}

void STDL_SetVoiceFreq(int v, uint32_t freq)
{
    if (vc.open) {
        stdl_voice_step(v, stdl_div32x16(freq << 16, (uint16_t)vc.dma_freq));
    }
}

void STDL_SetVoiceVolume(int v, uint8_t vol)
{
    if (vc.open && v >= 0 && v < STDL_VOICES) {
        if (vol > 64) {
            vol = 64;
        }
        vc.v[v].vt = VT_ROW(vol);
    }
}

void STDL_SetVoiceTick(void (*fn)(void *), void *userdata)
{
    uint16_t sr = stdl_int_off();

    vc.tick = fn;
    vc.tick_ud = userdata;
    vc.tick_acc = 0;
    stdl_int_restore(sr);
}
