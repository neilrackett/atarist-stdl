/*
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: CC0-1.0
 *
 * STDL example program, dedicated to the public domain so it can
 * be used as a starting point without licence concerns.
 */
/*
 * moddemo - a ProTracker module on the voices (STDL_Module).
 *
 * Plays TUNE.MOD where there is one beside the program, or else a short
 * tune this program writes into memory as a module's bytes: three
 * samples of its own (a square, a sawtooth and a burst of noise) and
 * two patterns that use arpeggio, vibrato, tone portamento, a note cut
 * and the speed. Writing one by hand like this is the format's whole
 * contract; a real one comes from a tracker and is loaded with
 * STDL_LoadModule. Its four channels are the four voices, sequenced
 * from the voice tick and mixed in the VBL, so the loop below only
 * draws: a bar for the row, a block for each voice sounding.
 *
 * Before it plays, a second of counting with the voices silent and a
 * second with the tune playing say what the player and its mixing take
 * of the CPU, printed as "MODDEMO: cpu N.N%". Space plays a sound effect
 * over the tune, on the last voice: the channel is unheard until it
 * ends, and nothing else about the tune changes. P pauses, + and - set
 * the volume, left and right the tempo, Escape quits. Needs DMA sound (an STE, a Mega STE, a TT or a
 * Falcon): on a plain ST, play the YM2149's version of a tune instead,
 * as `stdlconv midi` makes it for STDL_Music.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdl/stdl.h>
#include "hold.h"

#ifndef RATE
#define RATE 12517              /* the voices' DMA rate */
#endif

/* ---- a module, written into memory ---- */

#define PATTERNS 2
#define SQUARE   32             /* a cycle of each, looped */
#define SAW      32
#define NOISE    2048

static uint8_t tune[1084 + PATTERNS * 1024 + SQUARE + SAW + NOISE];

/* ProTracker's periods at finetune 0, C-1 to B-3 */
static const uint16_t periods[36] = {
    856, 808, 762, 720, 678, 640, 604, 570, 538, 508, 480, 453,
    428, 404, 381, 360, 339, 320, 302, 285, 269, 254, 240, 226,
    214, 202, 190, 180, 170, 160, 151, 143, 135, 127, 120, 113
};

enum { C1 = 0, D1 = 2, E1 = 4, F1 = 5, G1 = 7, A1 = 9, C2 = 12, E2 = 16,
       F2 = 17, G2 = 19, A2 = 21, C3 = 24, D3 = 26, E3 = 28, G3 = 31,
       A3 = 33, NONE = -1 };

static void sample_header(int s, uint32_t bytes, uint32_t loop_len, int volume)
{
    uint8_t *h = tune + 20 + 30 * (s - 1);

    h[22] = (uint8_t)(bytes >> 9);      /* lengths are in words */
    h[23] = (uint8_t)(bytes >> 1);
    h[25] = (uint8_t)volume;
    h[28] = (uint8_t)(loop_len >> 9);   /* the loop from the start */
    h[29] = (uint8_t)(loop_len >> 1);
}

/* a row's cell: the sample (0 none), the note (NONE none), the effect */
static void cell(int pat, int row, int ch, int s, int note, int cmd, int arg)
{
    uint8_t *p = tune + 1084 + pat * 1024 + row * 16 + ch * 4;
    const int period = note == NONE ? 0 : periods[note];

    p[0] = (uint8_t)((s & 0xF0) | (period >> 8));
    p[1] = (uint8_t)period;
    p[2] = (uint8_t)(((s & 15) << 4) | cmd);
    p[3] = (uint8_t)arg;
}

static uint32_t write_tune(void)
{
    /* four bars of 16 rows a pattern: C, A minor, F, G */
    static const int root[4] = { C1, A1, F1, G1 };
    static const int chord[4] = { 0x47, 0x37, 0x47, 0x47 };
    /* the second pattern's tune, a note every four rows; 3 slides */
    static const int melody[16] = { E3, NONE, G3, E3, C3, NONE, A3, G3,
                                    A3, NONE, C3, NONE, D3, E3, G3, NONE };
    static const int slide[16] = { 0, 0, 0, 1, 0, 0, 0, 0,
                                   0, 0, 0, 0, 0, 1, 0, 0 };
    uint8_t *d;
    uint32_t seed = 1, i;
    int pat, row;

    memcpy(tune, "STDL", 4);
    tune[950] = 2;                      /* positions in the song */
    tune[951] = 127;
    tune[952] = 0;                      /* the order: 0, then 1 */
    tune[953] = 1;
    memcpy(tune + 1080, "M.K.", 4);
    sample_header(1, SQUARE, SQUARE, 44);
    sample_header(2, SAW, SAW, 36);
    sample_header(3, NOISE, 0, 64);

    for (pat = 0; pat < PATTERNS; pat++) {
        for (row = 0; row < 64; row++) {
            const int bar = row >> 4, beat = row & 15;

            /* the bass: the root, then its octave */
            if ((beat & 7) == 0) {
                cell(pat, row, 0, 1, root[bar] + ((beat & 8) ? 12 : 0), 0, 0);
            }
            /* the chord, arpeggiated: the note once, 0xy every row */
            cell(pat, row, 1, beat == 0 ? 2 : 0,
                 beat == 0 ? root[bar] + 24 : NONE, 0x0, chord[bar]);
            /* the drums: noise, low on the beat, high and cut between */
            if ((beat & 3) == 0) {
                cell(pat, row, 2, 3, (beat & 7) == 0 ? C1 : C3, 0, 0);
            } else if ((beat & 3) == 2) {
                cell(pat, row, 2, 3, A3, 0xE, 0xC2);
            }
            /* the tune: vibrato on held notes, a slide where marked */
            if (pat == 1 && (row & 3) == 0 && melody[row >> 2] != NONE) {
                const int k = row >> 2;

                if (slide[k]) {
                    cell(pat, row, 3, 0, melody[k], 0x3, 0x08);
                } else {
                    cell(pat, row, 3, 2, melody[k], 0x4, 0x43);
                }
            } else if (pat == 1) {
                cell(pat, row, 3, 0, NONE, 0x4, 0x00);
            }
        }
    }
    cell(0, 0, 3, 0, NONE, 0xF, 6);     /* speed 6: a row a 50th * 6 */

    /* the samples, signed 8-bit, after the patterns */
    d = tune + 1084 + PATTERNS * 1024;
    for (i = 0; i < SQUARE; i++) {
        *d++ = (uint8_t)(i < SQUARE / 2 ? 48 : -48);
    }
    for (i = 0; i < SAW; i++) {
        *d++ = (uint8_t)(int8_t)(i * 8 - 128);
    }
    for (i = 0; i < NOISE; i++) {
        const int fade = (int)(NOISE - i) >> 4;     /* 128 down to 0 */

        seed = seed * 1103515245u + 12345u;
        *d++ = (uint8_t)(int8_t)(((int)((seed >> 16) & 255) - 128) * fade >> 7);
    }
    return (uint32_t)(d - tune);
}

/* ---- a sound effect ---- */

#define BANG 3000

static int8_t bang[BANG];       /* in any RAM: the CPU mixes it */

static void write_bang(void)
{
    uint32_t seed = 7;
    int i;

    for (i = 0; i < BANG; i++) {
        const int fade = (BANG - i) >> 5;           /* 93 down to 0 */

        seed = seed * 1103515245u + 12345u;
        bang[i] = (int8_t)((((int)((seed >> 16) & 255) - 128) * fade) >> 7);
    }
}

/* ---- what it costs ---- */

/* a busy loop's count over a second: the CPU the program has left */
static uint32_t spin(void)
{
    volatile uint32_t n = 0;
    const uint32_t t0 = STDL_GetHz200();

    while (STDL_GetHz200() - t0 < 200) {
        n++;
    }
    return n;
}

int main(void)
{
    static const STDL_Colour colours[3] = {
        { 0, 0, 0, 0 }, { 64, 160, 255, 0 }, { 255, 200, 64, 0 }
    };
    STDL_Surface *screen;
    STDL_Module *mod;
    STDL_Event ev;
    long idle, busy, permille;
    int running = 1, v;

    hold_on_exit(NULL);
    if (STDL_Init(STDL_INIT_VIDEO) < 0) {
        fprintf(stderr, "MODDEMO: %s\n", STDL_GetError());
        return 1;
    }
    if (STDL_OpenVoices(RATE) < 0) {
        fprintf(stderr, "MODDEMO: %s (needs DMA sound)\n", STDL_GetError());
        STDL_Quit();
        return 1;
    }
    /* a file of its own if there is one; read whole, so any RAM */
    mod = STDL_LoadModule("TUNE.MOD");
    if (mod == NULL) {
        /* played where it lies: tune[] must outlive the module */
        mod = STDL_ModuleFromMemory(tune, write_tune());
    }
    if (mod == NULL) {
        fprintf(stderr, "MODDEMO: %s\n", STDL_GetError());
        STDL_Quit();
        return 1;
    }
    screen = STDL_SetVideoMode(320, 200, 4, STDL_DOUBLEBUF);
    if (screen == NULL) {
        fprintf(stderr, "MODDEMO: %s\n", STDL_GetError());
        STDL_Quit();
        return 1;
    }
    STDL_SetColours(screen, colours, 0, 3);

    write_bang();
    (void)spin();                       /* the mode set settles */
    idle = (long)spin();
    STDL_PlayModule(mod, -1);           /* -1: for ever */
    busy = (long)spin();
    /* within a machine's noise it can come out below nothing */
    permille = (idle - busy) * 1000 / idle;
    fprintf(stderr, "MODDEMO: cpu %s%ld.%ld%% at %dHz\n",
            permille < 0 ? "-" : "", labs(permille) / 10, labs(permille) % 10,
            RATE);

    while (running) {
        STDL_Rect r;
        int at;

        while (STDL_PollEvent(&ev)) {
            if (ev.type == STDL_QUIT || (ev.type == STDL_KEYDOWN
                && ev.key.keysym.sym == STDLK_ESCAPE)) {
                running = 0;
            } else if (ev.type == STDL_KEYDOWN) {
                const int vol = STDL_VolumeModule(-1);

                switch (ev.key.keysym.sym) {
                case STDLK_p:
                    if (STDL_PausedModule()) {
                        STDL_ResumeModule();
                    } else {
                        STDL_PauseModule();
                    }
                    break;
                case STDLK_PLUS:
                case STDLK_KP_PLUS:
                    STDL_VolumeModule(vol + 16 > 128 ? 128 : vol + 16);
                    break;
                case STDLK_MINUS:
                case STDLK_KP_MINUS:
                    STDL_VolumeModule(vol < 16 ? 0 : vol - 16);
                    break;
                case STDLK_LEFT:
                    STDL_TempoModule(STDL_TempoModule(-1) - 5);
                    break;
                case STDLK_RIGHT:
                    STDL_TempoModule(STDL_TempoModule(-1) + 5);
                    break;
                case STDLK_SPACE:
                    /* the voice is the bang's until it ends */
                    STDL_SetVoice(3, bang, BANG, 0, 0, 8000, 48);
                    break;
                default:
                    break;
                }
            }
        }
        /* the row as a bar, the position as its colour */
        at = STDL_ModulePosition();
        r.x = 32;
        r.y = 60;
        r.w = 256;
        r.h = 16;
        STDL_FillRect(screen, &r, 0);
        if (at >= 0) {
            r.w = (uint16_t)(((at & 63) + 1) << 2);
            STDL_FillRect(screen, &r, (uint8_t)(1 + ((at >> 8) & 1)));
        }
        /* a block for each voice sounding */
        for (v = 0; v < 4; v++) {
            r.x = (int16_t)(32 + v * 72);
            r.y = 120;
            r.w = 40;
            r.h = 24;
            STDL_FillRect(screen, &r, STDL_VoiceActive(v) ? 2 : 0);
        }
        STDL_Flip();
    }

    STDL_FreeModule(mod);
    STDL_CloseVoices();
    STDL_Quit();
    return 0;
}
