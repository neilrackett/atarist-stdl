/*
 * STDL - Planar Display Library for Atari ST
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * STDL_Module: four-channel ProTracker modules on the voices (stdl_module.h).
 *
 * The sequencer runs in the voice tick (STDL_SetVoiceTick), 50 times a
 * second, in VBL context: each tick of the song reads a row or applies
 * its effects, as ProTracker's replay does, and the voices are told
 * what changed afterwards - a note started, a new step, a new volume -
 * so a voice is touched only when something moved. Nothing is
 * allocated or read from disk there.
 *
 * A voice the program starts a sound on is the program's until that
 * sound ends (stdl_voice_taken): its channel goes on being sequenced,
 * and tells the voice nothing.
 *
 * A channel's pitch is a Paula period: the Amiga plays a sample at
 * 3546895 / period frames a second (a PAL machine's clock). The voices
 * want a 16.16 step against their own rate, which is K / period with K
 * that clock times 65536 over the rate, worked out once per song. The
 * division is two divu.w (stdl_div32x16), and only where a period
 * changed: gcc's __udivsi3 is two to three times that, and this is the
 * VBL.
 *
 * Nothing here multiplies two variables but through STDL_MulU16, and
 * nothing divides but by the two divu.w: the tick runs at every
 * machine's 50Hz, and an 8MHz 68000 is the one it has to fit.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "stdl_internal.h"

#define CHANNELS    4
#define SAMPLES     31
#define ROWS        64
#define PAULA_CLOCK 3546895UL       /* a PAL Amiga's, as the modules assume */
#define TEMPO       125             /* the tick at 50Hz */
#define MIN_PERIOD  54              /* 65,683 frames a second, at most */
#define SLIDE_HIGH  113             /* B-3: slides stop here... */
#define SLIDE_LOW   856             /* ...and at C-1 */

typedef struct {
    const int8_t *data;             /* NULL for none */
    uint16_t len;                   /* frames played: to the loop's end */
    uint16_t loop_off, loop_len;    /* loop_len 0 plays once */
    uint8_t  finetune, volume;
} mod_sample_t;

struct STDL_Module {
    void *alloc;                    /* the file read whole, or NULL */
    const uint8_t *patterns;        /* 1024 bytes each */
    uint8_t songlen;
    uint8_t order[128];
    mod_sample_t s[SAMPLES];
};

/*
 * ProTracker's periods: 36 notes, C-1 to B-3, for each finetune (0 to
 * 7, then -8 to -1), as its replay routine and the format's documents
 * give them.
 */
static const uint16_t periods[16][36] = {
    { 856, 808, 762, 720, 678, 640, 604, 570, 538, 508, 480, 453,
      428, 404, 381, 360, 339, 320, 302, 285, 269, 254, 240, 226,
      214, 202, 190, 180, 170, 160, 151, 143, 135, 127, 120, 113 },
    { 850, 802, 757, 715, 674, 637, 601, 567, 535, 505, 477, 450,
      425, 401, 379, 357, 337, 318, 300, 284, 268, 253, 239, 225,
      213, 201, 189, 179, 169, 159, 150, 142, 134, 126, 119, 113 },
    { 844, 796, 752, 709, 670, 632, 597, 563, 532, 502, 474, 447,
      422, 398, 376, 355, 335, 316, 298, 282, 266, 251, 237, 224,
      211, 199, 188, 177, 167, 158, 149, 141, 133, 125, 118, 112 },
    { 838, 791, 746, 704, 665, 628, 592, 559, 528, 498, 470, 444,
      419, 395, 373, 352, 332, 314, 296, 280, 264, 249, 235, 222,
      209, 198, 187, 176, 166, 157, 148, 140, 132, 125, 118, 111 },
    { 832, 785, 741, 699, 660, 623, 588, 555, 524, 495, 467, 441,
      416, 392, 370, 350, 330, 312, 294, 278, 262, 247, 233, 220,
      208, 196, 185, 175, 165, 156, 147, 139, 131, 124, 117, 110 },
    { 826, 779, 736, 694, 655, 619, 584, 551, 520, 491, 463, 437,
      413, 390, 368, 347, 328, 309, 292, 276, 260, 245, 232, 219,
      206, 195, 184, 174, 164, 155, 146, 138, 130, 123, 116, 109 },
    { 820, 774, 730, 689, 651, 614, 580, 547, 516, 487, 460, 434,
      410, 387, 365, 345, 325, 307, 290, 274, 258, 244, 230, 217,
      205, 193, 183, 172, 163, 154, 145, 137, 129, 122, 115, 109 },
    { 814, 768, 725, 684, 646, 610, 575, 543, 513, 484, 457, 431,
      407, 384, 363, 342, 323, 305, 288, 272, 256, 242, 228, 216,
      204, 192, 181, 171, 161, 152, 144, 136, 128, 121, 114, 108 },
    { 907, 856, 808, 762, 720, 678, 640, 604, 570, 538, 508, 480,
      453, 428, 404, 381, 360, 339, 320, 302, 285, 269, 254, 240,
      226, 214, 202, 190, 180, 170, 160, 151, 143, 135, 127, 120 },
    { 900, 850, 802, 757, 715, 675, 636, 601, 567, 535, 505, 477,
      450, 425, 401, 379, 357, 337, 318, 300, 284, 268, 253, 238,
      225, 212, 200, 189, 179, 169, 159, 150, 142, 134, 126, 119 },
    { 894, 844, 796, 752, 709, 670, 632, 597, 563, 532, 502, 474,
      447, 422, 398, 376, 355, 335, 316, 298, 282, 266, 251, 237,
      223, 211, 199, 188, 177, 167, 158, 149, 141, 133, 125, 118 },
    { 887, 838, 791, 746, 704, 665, 628, 592, 559, 528, 498, 470,
      444, 419, 395, 373, 352, 332, 314, 296, 280, 264, 249, 235,
      222, 209, 198, 187, 176, 166, 157, 148, 140, 132, 125, 118 },
    { 881, 832, 785, 741, 699, 660, 623, 588, 555, 524, 494, 467,
      441, 416, 392, 370, 350, 330, 312, 294, 278, 262, 247, 233,
      220, 208, 196, 185, 175, 165, 156, 147, 139, 131, 123, 117 },
    { 875, 826, 779, 736, 694, 655, 619, 584, 551, 520, 491, 463,
      437, 413, 390, 368, 347, 328, 309, 292, 276, 260, 245, 232,
      219, 206, 195, 184, 174, 164, 155, 146, 138, 130, 123, 116 },
    { 868, 820, 774, 730, 689, 651, 614, 580, 547, 516, 487, 460,
      434, 410, 387, 365, 345, 325, 307, 290, 274, 258, 244, 230,
      217, 205, 193, 183, 172, 163, 154, 145, 137, 129, 122, 115 },
    { 862, 814, 768, 725, 684, 646, 610, 575, 543, 513, 484, 457,
      431, 407, 384, 363, 342, 323, 305, 288, 272, 256, 242, 228,
      216, 203, 192, 181, 171, 161, 152, 144, 136, 128, 121, 114 }
};

/* a quarter of a sine wave's cycle and the next, 0 to 255: vibrato's
 * and tremolo's first waveform, as ProTracker has it */
static const uint8_t sine[32] = {
      0,  24,  49,  74,  97, 120, 141, 161, 180, 197, 212, 224,
    235, 244, 250, 253, 255, 253, 250, 244, 235, 224, 212, 197,
    180, 161, 141, 120,  97,  74,  49,  24
};

/* vibrato's or tremolo's: 4xy's or 7xy's speed and depth, kept, where
 * it is in its cycle of 64, and E4x's or E7x's waveform */
typedef struct {
    uint8_t speed, depth, pos, wave;
} osc_t;

typedef struct {
    const mod_sample_t *smp;        /* the sample, or NULL */
    uint16_t period;                /* the note's, slides applied */
    uint16_t out;                   /* what plays this tick */
    uint16_t port_to;               /* 3xx's target */
    uint16_t start;                 /* the next start's frame (9xx) */
    uint8_t  finetune;              /* the row of periods its notes use */
    uint8_t  vol;                   /* 0..64 */
    int8_t   trem;                  /* tremolo's this tick */
    uint8_t  cmd, arg;              /* the row's effect */
    uint8_t  port_speed;
    osc_t    vibrato, tremolo;
    uint8_t  offset;                /* 9xx's last */
    uint8_t  loop_row, loop_count;  /* E6x */
    uint8_t  count;                 /* E9x's, ECx's or EDx's ticks left */
    uint8_t  delay_note;
    uint8_t  trigger;               /* a note starts at the next sync */
    uint8_t  taken;                 /* the program's sound is on its voice */
    /* what the voice was last given: v_out 0 once the player stops it */
    uint8_t  v_vol;
    uint16_t v_out;
} chan_t;

enum { STOPPED, PLAYING, PAUSED };

static struct {
    STDL_Module *mod;
    chan_t   ch[CHANNELS];
    uint32_t k;                     /* PAULA_CLOCK << 16 / the voices' rate */
    int16_t  loops;                 /* passes left; -1 forever */
    uint16_t tempo_acc;             /* the tempo summed, a tick a TEMPO */
    uint8_t  pos, row, tick, speed, tempo, arp;
    uint8_t  pat_delay, delaying;
    uint8_t  jump, jump_to, brk, brk_row, loop, loop_row;
    uint8_t  state;                 /* STOPPED, PLAYING or PAUSED */
    uint8_t  volume;                /* 0..128 */
    uint8_t  voltab[65];            /* a channel's 0..64 to a voice's */
} mp = { .volume = 128 };

/*
 * The first of a row's notes at or below a period, found by halves:
 * ProTracker's own search, not the nearest note. A new note is the
 * one found in finetune 0's row, then played at the channel's finetune;
 * 3xx's target and an arpeggio's note are found in the channel's own
 * row. 36 where the period is below the row's last, which ProTracker
 * would read past the row for; the callers take the last.
 */
static uint8_t at_or_below(const uint16_t *row, uint16_t period)
{
    uint8_t lo = 0, hi = 36;

    while (lo < hi) {
        const uint8_t mid = (uint8_t)((lo + hi) >> 1);

        if (row[mid] > period) {
            lo = (uint8_t)(mid + 1);
        } else {
            hi = mid;
        }
    }
    return lo;
}

static void build_voltab(void)
{
    uint8_t t[65];
    uint16_t sr;
    int v;

    for (v = 0; v <= 64; v++) {
        t[v] = (uint8_t)(STDL_MulU16((unsigned)v, mp.volume) >> 8);
    }
    sr = stdl_int_off();
    memcpy(mp.voltab, t, sizeof(t));
    stdl_int_restore(sr);
}

/* the song's voices stopped, and not a sound of the program's */
static void silence(void)
{
    int c;

    for (c = 0; c < CHANNELS; c++) {
        if (!stdl_voice_taken(c)) {
            STDL_StopVoice(c);
        }
        mp.ch[c].v_out = 0;
    }
}

/* vibrato's or tremolo's offset this tick, its waveform times its depth
 * over 2^SHIFT, negative in the second half of its cycle; then the next
 * position */
static int osc(osc_t *o, int shift)
{
    int d;

    switch (o->wave & 3) {
    case 1:                         /* a ramp down */
        d = (o->pos & 31) << 3;
        if (o->pos & 32) {
            d = 255 - d;
        }
        break;
    case 2:                         /* a square */
        d = 255;
        break;
    default:                        /* a sine, and ProTracker's "random" */
        d = sine[o->pos & 31];
        break;
    }
    d = (int)(STDL_MulU16((unsigned)d, o->depth) >> shift);
    if (o->pos & 32) {
        d = -d;
    }
    o->pos = (uint8_t)((o->pos + o->speed) & 63);
    return d;
}

/* 4xy or 7xy: a speed and a depth, each kept where it is 0 */
static void osc_set(osc_t *o, uint8_t x, uint8_t y)
{
    if (x != 0) {
        o->speed = x;
    }
    if (y != 0) {
        o->depth = y;
    }
}

/* a note starts: the cycle too, unless E4x or E7x asked it not to */
static void osc_restart(osc_t *o)
{
    if (!(o->wave & 4)) {
        o->pos = 0;
    }
}

/* 1xx and E1x up in pitch, 2xx and E2x down: a period less or more */
static void slide_up(chan_t *ch, uint8_t by)
{
    ch->period = ch->period > SLIDE_HIGH + by
               ? (uint16_t)(ch->period - by) : SLIDE_HIGH;
}

static void slide_down(chan_t *ch, uint8_t by)
{
    ch->period = (uint16_t)(ch->period + by);
    if (ch->period > SLIDE_LOW) {
        ch->period = SLIDE_LOW;
    }
}

static void vol_slide(chan_t *ch, uint8_t arg)
{
    int v = ch->vol;

    if (arg >> 4) {
        v += arg >> 4;
        if (v > 64) {
            v = 64;
        }
    } else {
        v -= arg & 15;
        if (v < 0) {
            v = 0;
        }
    }
    ch->vol = (uint8_t)v;
}

static void porta(chan_t *ch)
{
    if (ch->port_to == 0) {
        return;
    }
    if (ch->period < ch->port_to) {
        ch->period = (uint16_t)(ch->period + ch->port_speed);
        if (ch->period > ch->port_to) {
            ch->period = ch->port_to;
        }
    } else if (ch->period > ch->port_to) {
        ch->period = ch->period > ch->port_to + ch->port_speed
                   ? (uint16_t)(ch->period - ch->port_speed) : ch->port_to;
    }
}

/* a note starts: its period, the vibrato's and tremolo's positions */
static void start_note(chan_t *ch, uint8_t n, uint16_t start)
{
    ch->period = periods[ch->finetune][n];
    ch->start = start;
    ch->trigger = 1;
    osc_restart(&ch->vibrato);
    osc_restart(&ch->tremolo);
}

/* tick 0 of a row: its notes, and the effects that act once */
static void row_start(void)
{
    const uint8_t *cell = mp.mod->patterns
        + ((uint32_t)mp.mod->order[mp.pos] << 10) + ((uint16_t)mp.row << 4);
    chan_t *ch = mp.ch;
    int c;

    for (c = 0; c < CHANNELS; c++, ch++, cell += 4) {
        const uint8_t s = (uint8_t)((cell[0] & 0xF0) | (cell[2] >> 4));
        const uint16_t period = (uint16_t)(((cell[0] & 0x0F) << 8) | cell[1]);
        const uint8_t cmd = cell[2] & 0x0F, arg = cell[3];
        const uint8_t x = arg >> 4, y = arg & 15;

        ch->cmd = cmd;
        ch->arg = arg;
        ch->trem = 0;
        ch->count = 0;                  /* this row's E9x, ECx or EDx */
        if (s != 0 && s <= SAMPLES) {
            ch->smp = &mp.mod->s[s - 1];
            ch->vol = ch->smp->volume;
            ch->finetune = ch->smp->finetune;
        }
        if (cmd == 0xE && x == 5) {
            ch->finetune = y;
        }
        if (period != 0) {
            uint8_t n = at_or_below(periods[0], period);

            if (n > 35) {
                n = 35;
            }
            if (cmd == 0x3 || cmd == 0x5) {
                /* in the channel's own row, where a negative
                 * finetune's are higher: one back there */
                const uint16_t *row = periods[ch->finetune];

                n = at_or_below(row, period);
                if (n > 35) {
                    n = 35;
                }
                if ((ch->finetune & 8) && n > 0) {
                    n--;
                }
                ch->port_to = row[n];
            } else if (cmd == 0xE && x == 0xD && y != 0) {
                ch->count = y;              /* EDx: at tick y */
                ch->delay_note = n;
            } else {
                if (cmd == 0x9 && arg != 0) {
                    ch->offset = arg;
                }
                start_note(ch, n, cmd == 0x9 ? (uint16_t)(ch->offset << 8) : 0);
            }
        }
        switch (cmd) {
        case 0x3:
            if (arg != 0) {
                ch->port_speed = arg;
            }
            break;
        case 0x4:
            osc_set(&ch->vibrato, x, y);
            break;
        case 0x7:
            osc_set(&ch->tremolo, x, y);
            break;
        case 0xB:
            mp.jump = 1;
            mp.jump_to = arg;
            break;
        case 0xC:
            ch->vol = arg > 64 ? 64 : arg;
            break;
        case 0xD:
            mp.brk = 1;
            mp.brk_row = (uint8_t)((x << 3) + (x << 1) + y);
            if (mp.brk_row >= ROWS) {
                mp.brk_row = 0;
            }
            break;
        case 0xE:
            switch (x) {
            case 0x1:
                slide_up(ch, y);
                break;
            case 0x2:
                slide_down(ch, y);
                break;
            case 0x4:
                ch->vibrato.wave = y;
                break;
            case 0x6:
                if (y == 0) {
                    ch->loop_row = mp.row;
                } else if (ch->loop_count == 0 || --ch->loop_count != 0) {
                    if (ch->loop_count == 0) {
                        ch->loop_count = y;
                    }
                    mp.loop = 1;
                    mp.loop_row = ch->loop_row;
                }
                break;
            case 0x7:
                ch->tremolo.wave = y;
                break;
            case 0x9:
                ch->count = y;
                break;
            case 0xA:
                vol_slide(ch, (uint8_t)(y << 4));
                break;
            case 0xB:
                vol_slide(ch, y);
                break;
            case 0xC:
                if (y == 0) {
                    ch->vol = 0;
                } else {
                    ch->count = y;
                }
                break;
            case 0xE:
                mp.pat_delay = y;
                break;
            default:                    /* E0, E3, E5 above, E8, EF */
                break;
            }
            break;
        case 0xF:
            if (arg != 0 && arg < 0x20) {
                mp.speed = arg;
            } else if (arg >= 0x20) {
                mp.tempo = arg;
            }
            break;
        default:
            break;
        }
        ch->out = ch->period;
    }
}

/* the ticks after the first: the effects that act on every one */
static void row_tick(void)
{
    chan_t *ch = mp.ch;
    int c;

    for (c = 0; c < CHANNELS; c++, ch++) {
        const uint8_t arg = ch->arg, x = arg >> 4, y = arg & 15;
        int out, off = 0;               /* off: the period's this tick */

        ch->trem = 0;
        switch (ch->cmd) {
        case 0x0:
            /* the note at or below the period as it is, slides and
             * all, then x or y notes up; the period itself at tick 0
             * of each three */
            if (arg != 0 && mp.arp != 0) {
                const uint16_t *row = periods[ch->finetune];
                uint8_t n = at_or_below(row, ch->period);

                if (n <= 35) {
                    n = (uint8_t)(n + (mp.arp == 1 ? x : y));
                    off = row[n > 35 ? 35 : n] - ch->period;
                }
            }
            break;
        case 0x1:
            slide_up(ch, arg);
            break;
        case 0x2:
            slide_down(ch, arg);
            break;
        case 0x5:                       /* 3 and A */
            vol_slide(ch, arg);
            /* fall through */
        case 0x3:
            porta(ch);
            break;
        case 0x6:                       /* 4 and A */
            vol_slide(ch, arg);
            /* fall through */
        case 0x4:
            off = osc(&ch->vibrato, 7);
            break;
        case 0x7:
            ch->trem = (int8_t)osc(&ch->tremolo, 6);
            break;
        case 0xA:
            vol_slide(ch, arg);
            break;
        case 0xE:
            /* the row's E9x, ECx or EDx: 0 for any other */
            if (ch->count != 0 && --ch->count == 0) {
                if (x == 0x9) {
                    ch->count = y;
                    ch->start = 0;
                    ch->trigger = 1;
                } else if (x == 0xC) {
                    ch->vol = 0;
                } else {
                    if (ch->smp != NULL) {
                        ch->vol = ch->smp->volume;
                    }
                    start_note(ch, ch->delay_note, 0);
                }
            }
            break;
        default:
            break;
        }
        out = ch->period + off;
        ch->out = (uint16_t)(out < MIN_PERIOD ? MIN_PERIOD : out);
    }
}

/* the next row, where the row's jumps, breaks and loops send it */
static void advance(void)
{
    const uint8_t from = mp.pos;
    int end = 0;

    if (mp.jump) {
        mp.pos = mp.jump_to;
        mp.row = mp.brk ? mp.brk_row : 0;
        end = mp.pos <= from;
    } else if (mp.brk) {
        mp.pos++;
        mp.row = mp.brk_row;
    } else if (mp.loop) {
        mp.row = mp.loop_row;
    } else if (++mp.row == ROWS) {
        mp.row = 0;
        mp.pos++;
    }
    mp.jump = mp.brk = mp.loop = 0;
    if (mp.pos >= mp.mod->songlen) {
        mp.pos = 0;
        end = 1;
    }
    if (end && mp.loops > 0 && --mp.loops == 0) {
        mp.state = STOPPED;
        silence();
    }
}

/* one tick of the song */
static void song_tick(void)
{
    if (mp.tick == 0 && !mp.delaying) {
        mp.arp = 0;
        row_start();
    } else {
        row_tick();
    }
    mp.arp = (uint8_t)(mp.arp == 2 ? 0 : mp.arp + 1);
    if (++mp.tick >= mp.speed) {
        mp.tick = 0;
        if (mp.pat_delay != 0) {
            mp.pat_delay--;
            mp.delaying = 1;
        } else {
            mp.delaying = 0;
            advance();
        }
    }
}

/* the voices told what changed */
static void sync_voices(void)
{
    chan_t *ch = mp.ch;
    int c;

    for (c = 0; c < CHANNELS; c++, ch++) {
        const mod_sample_t *smp = ch->smp;
        int v = ch->vol + ch->trem;
        uint8_t vol;

        if (stdl_voice_taken(c)) {
            ch->taken = 1;
            ch->trigger = 0;                /* this note is not heard */
            continue;
        }
        if (ch->taken) {
            ch->taken = 0;
            /* a held note comes back in its loop, its attack long gone;
             * one that plays once is over, or as good as */
            if (!ch->trigger && smp != NULL && smp->loop_len != 0) {
                ch->start = smp->loop_off;
                ch->trigger = 1;
            }
        }
        vol = mp.voltab[v < 0 ? 0 : v > 64 ? 64 : v];
        if (smp == NULL || smp->data == NULL || ch->out == 0) {
            ch->trigger = 0;
            if (ch->v_out != 0) {
                STDL_StopVoice(c);
                ch->v_out = 0;
            }
            continue;
        }
        if (ch->trigger) {
            uint16_t start = ch->start;

            ch->trigger = 0;
            if (start >= smp->len && smp->loop_len != 0) {
                start = smp->loop_off;      /* past the end: the loop */
            }
            stdl_voice_play(c, smp->data, smp->len, smp->loop_off, smp->loop_len,
                            stdl_div32x16(mp.k, ch->out), vol, -1, start, 1);
            ch->v_out = ch->out;
            ch->v_vol = vol;
        } else if (ch->v_out != 0) {
            if (ch->out != ch->v_out) {
                stdl_voice_step(c, stdl_div32x16(mp.k, ch->out));
                ch->v_out = ch->out;
            }
            if (vol != ch->v_vol) {
                STDL_SetVoiceVolume(c, vol);
                ch->v_vol = vol;
            }
        }
    }
}

/* the voice tick, 50 a second: the song's ticks that fall in it, as
 * many as its tempo runs in a 50th of a second (one at 125, sometimes
 * none below it, sometimes two above), then the voices once */
static void mod_tick(void *ud)
{
    int ticked = 0;

    (void)ud;
    if (mp.state != PLAYING) {
        return;
    }
    mp.tempo_acc = (uint16_t)(mp.tempo_acc + mp.tempo);
    while (mp.state == PLAYING && mp.tempo_acc >= TEMPO) {
        mp.tempo_acc = (uint16_t)(mp.tempo_acc - TEMPO);
        song_tick();
        ticked = 1;
    }
    if (ticked && mp.state == PLAYING) {
        sync_voices();
    }
}

/* the song's state, where its tick is still the voices': STDL_CloseVoices
 * forgets the tick, and the song with it */
static uint8_t state(void)
{
    return mp.mod != NULL && stdl_voice_ticking(mod_tick) ? mp.state : STOPPED;
}

static STDL_Module *mod_parse(const uint8_t *b, uint32_t n, void *alloc)
{
    STDL_Module *m;
    const uint8_t *p, *end = b + n;
    uint32_t pat_bytes;
    int i, top = 0;

    if (n < 1084 || !(memcmp(b + 1080, "M.K.", 4) == 0
                      || memcmp(b + 1080, "M!K!", 4) == 0
                      || memcmp(b + 1080, "FLT4", 4) == 0
                      || memcmp(b + 1080, "4CHN", 4) == 0)) {
        STDL_SetError("not a four-channel ProTracker module");
        return NULL;
    }
    if (b[950] == 0 || b[950] > 128) {
        STDL_SetError("module's song length out of range");
        return NULL;
    }
    m = calloc(1, sizeof(*m));
    if (m == NULL) {
        STDL_SetError("out of memory");
        return NULL;
    }
    m->alloc = alloc;
    m->songlen = b[950];
    for (i = 0; i < 128; i++) {
        m->order[i] = b[952 + i] & 127;
        if (m->order[i] > top) {
            top = m->order[i];      /* ProTracker counts all 128 */
        }
    }
    pat_bytes = (uint32_t)(top + 1) << 10;
    if (pat_bytes > n - 1084) {
        free(m);
        STDL_SetError("module's patterns cut short");
        return NULL;
    }
    m->patterns = b + 1084;
    p = m->patterns + pat_bytes;
    for (i = 0; i < SAMPLES; i++) {
        const uint8_t *h = b + 20 + 30 * i;
        mod_sample_t *s = &m->s[i];
        uint32_t len = (uint32_t)stdl_rd16(h + 22) << 1;
        uint32_t loop_off = (uint32_t)stdl_rd16(h + 26) << 1;
        uint32_t loop_len = (uint32_t)stdl_rd16(h + 28) << 1;

        if (len > (uint32_t)(end - p)) {
            len = (uint32_t)(end - p);  /* a file cut short: what is there */
        }
        s->data = len != 0 ? (const int8_t *)p : NULL;
        s->finetune = h[24] & 15;
        s->volume = h[25] > 64 ? 64 : h[25];
        p += len;
        /* a loop plays the sample to the loop's end, then the loop;
         * a loop of a word or less is ProTracker's "none" */
        if (loop_len > 2 && loop_off < len) {
            if (loop_len > len - loop_off) {
                loop_len = len - loop_off;
            }
            len = loop_off + loop_len;
        } else {
            loop_off = loop_len = 0;
        }
        if (len > 0xFFFF) {             /* the voices' limit */
            len = 0xFFFF;
            if (loop_off >= len) {
                loop_off = loop_len = 0;
            } else if (loop_len > len - loop_off) {
                loop_len = len - loop_off;
            }
        }
        s->len = (uint16_t)len;
        s->loop_off = (uint16_t)loop_off;
        s->loop_len = (uint16_t)loop_len;
    }
    return m;
}

STDL_Module *STDL_LoadModule(const char *file)
{
    FILE *f;
    STDL_Module *m;
    uint8_t *block;
    long fsize;

    f = stdl_fopen_ci(file, "rb");
    if (f == NULL) {
        STDL_SetError("cannot open module");
        return NULL;
    }
    fseek(f, 0, SEEK_END);
    fsize = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (fsize < 1084) {
        STDL_SetError("not a four-channel ProTracker module");
        fclose(f);
        return NULL;
    }
    block = malloc((size_t)fsize);
    if (block == NULL) {
        STDL_SetError("out of memory");
        fclose(f);
        return NULL;
    }
    if (fread(block, 1, (size_t)fsize, f) != (size_t)fsize) {
        STDL_SetError("module cut short");
        free(block);
        fclose(f);
        return NULL;
    }
    fclose(f);
    m = mod_parse(block, (uint32_t)fsize, block);
    if (m == NULL) {
        free(block);
    }
    return m;
}

STDL_Module *STDL_ModuleFromMemory(const void *data, uint32_t bytes)
{
    if (data == NULL) {
        STDL_SetError("no module");
        return NULL;
    }
    return mod_parse((const uint8_t *)data, bytes, NULL);
}

void STDL_FreeModule(STDL_Module *mod)
{
    if (mod == NULL) {
        return;
    }
    if (mp.mod == mod) {
        STDL_HaltModule();
    }
    free(mod->alloc);
    free(mod);
}

int STDL_PlayModule(STDL_Module *mod, int loops)
{
    uint32_t rate, q;

    if (mod == NULL) {
        STDL_SetError("no module");
        return -1;
    }
    rate = (uint32_t)stdl_voice_rate();
    if (rate == 0) {
        STDL_SetError("voices not open (STDL_OpenVoices)");
        return -1;
    }
    STDL_HaltModule();
    memset(mp.ch, 0, sizeof(mp.ch));
    mp.mod = mod;
    /* the clock << 16 / the rate, which would not fit 32 bits before
     * the divide: its whole part, then its remainder's */
    q = stdl_div32x16(PAULA_CLOCK, (uint16_t)rate);
    mp.k = (q << 16) + stdl_div32x16((PAULA_CLOCK - stdl_mul32x16(q, (uint16_t)rate)) << 16,
                                     (uint16_t)rate);
    mp.loops = (int16_t)(loops < 0 ? -1 : loops == 0 ? 1 : loops > 0x7FFF ? 0x7FFF : loops);
    mp.pos = mp.row = mp.tick = mp.arp = 0;
    mp.speed = 6;
    mp.tempo = TEMPO;
    mp.tempo_acc = TEMPO - 1;       /* the first tick at the first VBL */
    mp.pat_delay = mp.delaying = 0;
    mp.jump = mp.brk = mp.loop = 0;
    build_voltab();
    stdl_voices_claim();            /* its first notes take all four */
    mp.state = PLAYING;
    STDL_SetVoiceTick(mod_tick, NULL);
    return 0;
}

void STDL_HaltModule(void)
{
    if (mp.mod == NULL) {
        return;
    }
    /* the tick first, which reads the module; then the voices, which
     * read its samples; then it may go. A tick the program set since
     * the voices were closed and opened again is its own */
    if (stdl_voice_ticking(mod_tick)) {
        STDL_SetVoiceTick(NULL, NULL);
        silence();
    }
    mp.state = STOPPED;
    mp.mod = NULL;
}

void STDL_PauseModule(void)
{
    if (state() == PLAYING) {
        mp.state = PAUSED;          /* the tick stops here */
        silence();
    }
}

void STDL_ResumeModule(void)
{
    int c;

    if (state() != PAUSED) {
        return;
    }
    for (c = 0; c < CHANNELS; c++) {
        chan_t *ch = &mp.ch[c];

        if (ch->smp != NULL && ch->smp->loop_len != 0) {
            ch->start = 0;
            ch->trigger = 1;
        }
    }
    mp.state = PLAYING;
}

int STDL_PausedModule(void)
{
    return state() == PAUSED;
}

int STDL_PlayingModule(void)
{
    return state() != STOPPED;
}

int STDL_VolumeModule(int volume)
{
    const int was = mp.volume;

    if (volume >= 0) {
        mp.volume = (uint8_t)(volume > 128 ? 128 : volume);
        build_voltab();             /* the next sync sends what changed */
    }
    return was;
}

int STDL_TempoModule(int tempo)
{
    const int was = state() != STOPPED ? mp.tempo : -1;

    if (was >= 0 && tempo >= 0) {
        mp.tempo = (uint8_t)(tempo < 32 ? 32 : tempo > 255 ? 255 : tempo);
    }
    return was;
}

int STDL_ModulePosition(void)
{
    return STDL_PlayingModule() ? (mp.pos << 8) | mp.row : -1;
}

#ifndef __m68k__
/* the host tests' view of a channel (tests/host/test_module.c) */
void stdl_host_module_channel(int c, int *period, int *vol, int *sample)
{
    const chan_t *ch = &mp.ch[c];

    *period = ch->out;
    *vol = ch->vol + ch->trem;
    *sample = (ch->smp != NULL && mp.mod != NULL) ? (int)(ch->smp - mp.mod->s) + 1 : 0;
}
#endif
