/*
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: CC0-1.0
 *
 * STDL example program, dedicated to the public domain so it can
 * be used as a starting point without licence concerns.
 */
/*
 * mixahead - sounds mixed into a looping buffer just ahead of the DMA.
 *
 * STDL_PlaySampleLoop plays a short buffer of ST RAM over and over, and
 * once a frame the program asks STDL_SamplePosition where the DMA reads
 * it. What the DMA played since the last frame is cleared, so a frame
 * that comes late (a disk read, a slow scene) plays silence rather than
 * the buffer again, and what comes next is mixed from where the last
 * mixing stopped up to LEAD samples ahead of the DMA. A sound started
 * by a key is heard LEAD samples later at most: 41ms here, where the
 * ring device (STDL_OpenAudio) mixes a whole half of its ring at a time
 * and holds a sound back up to as long as a half lasts, 164ms at
 * 12517Hz. The program pays for its own mixing, as with the ring
 * device; STDL_Voice and the SDL_mixer shim mix in the VBL instead.
 *
 * Space starts SAMPLE.WAV (unsigned 8-bit at 12517Hz, as LOOPWAVE
 * plays it) on the first of four channels free, or the oldest, so
 * presses overlap. A bar a channel shows what it has left. Escape
 * quits, printing the frames drawn and the most the DMA ever got
 * ahead of the mixing (0 unless a frame took longer than LEAD).
 * Needs DMA sound: an STE, a Mega STE, a TT or a Falcon.
 */

#include <stdio.h>
#include <string.h>
#include <mint/osbind.h>
#include <stdl/stdl.h>
#include "hold.h"

#define RATE    12517
#define RING    4096            /* the looping buffer, 0.33s         */
#define LEAD    512             /* mixed ahead of the DMA            */
#define RESTART 64              /* after a late frame, mixing begins
                                 * this far ahead of the DMA: a few
                                 * samples' grace for the mixing      */
#define CHANS   4

typedef struct {
    const int8_t *p;
    uint32_t left;
    uint32_t started;           /* the frame it started on           */
} Chan;

static Chan ch[CHANS];
static int8_t *sample;
static uint32_t sample_len;
static int8_t *ring;            /* ST RAM: the DMA reads it          */
static int fill;                /* the next sample to mix            */
static int last_play;           /* where the DMA was last frame      */

static void start_sound(uint32_t frame)
{
    int i, pick = 0;

    for (i = 0; i < CHANS; i++) {
        if (ch[i].left == 0) {
            pick = i;
            break;
        }
        if (ch[i].started < ch[pick].started) {
            pick = i;
        }
    }
    ch[pick].p = sample;
    ch[pick].left = sample_len;
    ch[pick].started = frame;
}

/* a sum of the channels, -512..508, as a sample: clamp + 512 */
static int8_t clamp[CHANS * 256];

static int playing(void)
{
    int k;

    for (k = 0; k < CHANS; k++) {
        if (ch[k].left) {
            return 1;
        }
    }
    return 0;
}

/* n samples (no more than RING - fill, nor LEAD) at ring + fill: a
 * channel at a time into sums, then the sums clamped through a table,
 * which on a 68000 costs a third of summing every channel for each
 * sample in turn. With every channel silent there is nothing to write:
 * mix_ahead() cleared what the DMA played, so the ring is silent there */
static void mix_run(int n)
{
    static int16_t acc[LEAD];
    int8_t *d = ring + fill;
    int i, k;

    if (!playing()) {
        fill = (fill + n) & (RING - 1);
        return;
    }
    memset(acc, 0, (size_t)n * sizeof acc[0]);
    for (k = 0; k < CHANS; k++) {
        Chan *c = &ch[k];
        int m = c->left < (uint32_t)n ? (int)c->left : n;

        for (i = 0; i < m; i++) {
            acc[i] += c->p[i];
        }
        c->p += m;
        c->left -= (uint32_t)m;
    }
    for (i = 0; i < n; i++) {
        d[i] = clamp[acc[i] + CHANS * 128];
    }
    fill = (fill + n) & (RING - 1);
}

/* Once a frame: clear what the DMA played since last time, then mix up
 * to LEAD ahead of it. Returns how far the DMA had passed the mixing,
 * 0 when it had not */
static int mix_ahead(void)
{
    int play = (int)STDL_SamplePosition(), played, mixed, ahead, late = 0;

    if (play < 0) {
        return 0;
    }
    played = (play - last_play) & (RING - 1);
    if (played) {
        int first = RING - last_play < played ? RING - last_play : played;

        memset(ring + last_play, 0, (size_t)first);
        memset(ring, 0, (size_t)(played - first));
    }
    mixed = (fill - last_play) & (RING - 1);
    if (played > mixed) {
        /* the DMA passed what was mixed: begin again just ahead of it */
        late = played - mixed;
        fill = (play + RESTART) & (RING - 1);
    }
    ahead = (fill - play) & (RING - 1);
    while (ahead < LEAD) {
        int n = LEAD - ahead;

        if (n > RING - fill) {
            n = RING - fill;
        }
        mix_run(n);
        ahead += n;
    }
    last_play = play;
    return late;
}

int main(void)
{
    static const STDL_Colour colours[1 + CHANS] = {
        { 0, 0, 0, 0 }, { 255, 64, 64, 0 }, { 64, 255, 64, 0 },
        { 64, 128, 255, 0 }, { 255, 255, 64, 0 }
    };
    STDL_AudioSpec spec;
    STDL_Surface *screen;
    STDL_Event ev;
    uint8_t *wav;
    uint32_t frames = 0, i;
    int running = 1, worst = 0, k;

    hold_on_exit(NULL);
    if (STDL_Init(STDL_INIT_VIDEO | STDL_INIT_AUDIO) < 0) {
        fprintf(stderr, "MIXAHEAD: %s\n", STDL_GetError());
        return 1;
    }
    if (STDL_LoadWAV("SAMPLE.WAV", &spec, &wav, &sample_len) == NULL
        || spec.format != STDL_AUDIO_U8 || spec.channels != 1) {
        fprintf(stderr, "MIXAHEAD: SAMPLE.WAV: %s\n", STDL_GetError());
        STDL_Quit();
        return 1;
    }
    /* signed, as the DMA plays it; the mixer reads it, so any RAM */
    sample = (int8_t *)wav;
    for (i = 0; i < sample_len; i++) {
        sample[i] = (int8_t)(wav[i] ^ 0x80);
    }
    for (k = 0; k < CHANS * 256; k++) {
        const int v = k - CHANS * 128;

        clamp[k] = (int8_t)(v < -128 ? -128 : v > 127 ? 127 : v);
    }
    /* the buffer the DMA loops must be ST RAM: Mxalloc mode 0 */
    ring = (int8_t *)Mxalloc(RING, 0);
    if ((long)ring <= 0) {
        fprintf(stderr, "MIXAHEAD: no ST RAM for the ring\n");
        STDL_Quit();
        return 1;
    }
    memset(ring, 0, RING);
    screen = STDL_SetVideoMode(320, 200, 4, STDL_DOUBLEBUF);
    if (screen == NULL) {
        fprintf(stderr, "MIXAHEAD: %s\n", STDL_GetError());
        STDL_Quit();
        return 1;
    }
    STDL_SetColours(screen, colours, 0, 1 + CHANS);
    /* the marker before the loop starts: a line printed costs time */
    fprintf(stderr, "MIXAHEAD:ready\n");
    if (STDL_PlaySampleLoop(ring, RING, RATE) < 0) {
        fprintf(stderr, "MIXAHEAD: %s\n", STDL_GetError());
        STDL_Quit();
        return 1;
    }
    (void)mix_ahead();          /* the first LEAD, at once */

    while (running) {
        int late;

        while (STDL_PollEvent(&ev)) {
            if (ev.type == STDL_QUIT || (ev.type == STDL_KEYDOWN
                && ev.key.keysym.sym == STDLK_ESCAPE)) {
                running = 0;
            } else if (ev.type == STDL_KEYDOWN
                       && ev.key.keysym.sym == STDLK_SPACE) {
                start_sound(frames);
            }
        }
        late = mix_ahead();
        if (late > worst) {
            worst = late;
        }
        /* each bar's row cleared and drawn again: little to draw, so
         * that a frame is never late for the DMA on an STE */
        for (k = 0; k < CHANS; k++) {
            STDL_Rect r;

            r.x = 32;
            r.y = (int16_t)(40 + k * 32);
            r.w = 256;
            r.h = 16;
            STDL_FillRect(screen, &r, 0);
            r.w = (uint16_t)(ch[k].left * 256 / sample_len);
            if (r.w) {
                STDL_FillRect(screen, &r, (uint8_t)(1 + k));
            }
        }
        STDL_Flip();
        frames++;
    }

    STDL_StopSample();
    STDL_FreeWAV(wav);
    STDL_Quit();
    (void)Mfree(ring);
    printf("MIXAHEAD frames=%lu late=%d\n", (unsigned long)frames, worst);
    return 0;
}
