/*
 * STDL - Planar Display Library for Atari ST
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * STDL_Tone: live notes on the YM's three tone voices (see
 * stdl_tone.h).
 *
 * The program writes slot intent (period, volume, and where the slot
 * comes in the order of key-ons) with interrupts masked and sets a
 * dirty flag; the tick, run by
 * the YM service between the music stream and the effects, returns
 * at once unless the flag is set and otherwise re-allocates: the
 * three newest keyed slots get the voices, keeping any voice whose
 * slot is still among them, and only registers whose shadow
 * differs are written.
 *
 * Voices are claimed through stdl_ym_owned exactly as effects claim
 * them, so the music stream leaves them alone and gets them back
 * restored. Effects sit above tones: when an effect takes a voice
 * the YM service tells the tone hook, which marks it stolen and
 * stops writing it; when the effect ends the hook re-writes the
 * note that is due on that voice and claims it again, or declines
 * so the music stream's own restore runs.
 *
 * A voice an effect holds is not an idle voice. A note keyed while
 * one is taken goes to a free voice and sounds at once rather than
 * waiting for the hand-back, and a note already parked on a stolen
 * voice moves to a free one if the wait would otherwise keep it
 * silent - with three voices and a game firing effects, the
 * alternative drops notes it need not drop. Only when there is no
 * free voice does a note wait on the one it is parked on. The
 * ownership mask is what says which voices are taken, which also
 * covers an effect that was already sounding when the first
 * STDL_ToneOn installed the hook and was announced to nobody.
 */

#include <string.h>
#include "stdl_internal.h"
#include <stdl/stdl_tone.h>

typedef struct {
    /* written by the program with interrupts masked */
    volatile uint16_t period;       /* 0 = not keyed             */
    volatile uint8_t  volume;
} slot_t;

typedef struct {
    /* owned by the tick */
    int8_t   slot;                  /* -1 = idle                 */
    uint8_t  held;                  /* claimed on the chip       */
    uint16_t period;                /* register shadow           */
    uint8_t  volume;
} voice_t;

static slot_t  slots[STDL_TONE_SLOTS];
static voice_t voices[3];
static volatile uint8_t dirty;      /* re-allocate               */
static volatile uint8_t params;     /* same notes, new values    */
/* the keyed slots in the order of their key-ons, a list linked both
 * ways so the calls put a slot at the front or take it out in the
 * same few moves wherever it is; kept with interrupts masked, and a
 * slot is in it while its period is not 0 */
static int8_t older[STDL_TONE_SLOTS];
static int8_t newer[STDL_TONE_SLOTS];
static int8_t newest = -1;
static int8_t dropping = -1;        /* the voice allocate() is
                                     * handing back              */

/* ---------------------------------------------------------------- */

/*
 * A voice this module must not drive. The ownership mask is the
 * whole answer: an effect sets the bit before the hook is told and
 * clears it before handing back, so a separate flag would only
 * shadow it - and a flag cannot see an effect that was already
 * sounding when the first STDL_ToneOn installed the hook.
 */
static int voice_taken(int v)
{
    return ((stdl_ym_owned >> v) & 1u) != 0 && !voices[v].held;
}

/* the volume a slot asks for, as the chip takes it */
#define SLOT_VOLUME(s) ((s)->volume > 15 ? 15 : (s)->volume)

/* claim a voice this module does not hold and write all of its
 * slot's note: the rare half of program_voice(), kept out of line */
static __attribute__((noinline)) void claim_voice(int v)
{
    voice_t *vc = &voices[v];
    const slot_t *s = &slots[vc->slot];
    uint16_t period = s->period;
    uint8_t volume = SLOT_VOLUME(s);

    vc->held = 1;
    stdl_ym_owned |= (uint8_t)(1u << v);
    vc->period = period;
    vc->volume = volume;
    stdl_ym_write(2 * v, period & 0xFF);
    stdl_ym_write(2 * v + 1, (period >> 8) & 0x0F);
    stdl_ym_write(8 + v, volume);
    stdl_ym_mix_update(STDL_YM_VOICE_BITS(v),
                       (uint8_t)(1u << (v + 3)));     /* tone on  */
}

/*
 * Write a voice's note, claiming the voice if this tone module does
 * not hold it yet (registers only where the shadow differs).
 *
 * Always inline, and called with a constant voice wherever it can be
 * (program_all() below), so its addresses and register numbers are
 * constants: as a function, called in a loop, it cost about 690
 * cycles a voice, most of it the call, the registers saved and the
 * voice's addresses worked out again (tests/hatari/tonecost.c).
 */
static __inline__ __attribute__((always_inline)) void program_voice(int v)
{
    voice_t *vc = &voices[v];
    const slot_t *s = &slots[vc->slot];
    uint16_t period = s->period;
    uint8_t volume = SLOT_VOLUME(s);

    if (voice_taken(v)) {
        return;                     /* re-written at hand-back   */
    }
    if (!vc->held) {
        claim_voice(v);
        return;
    }
    /* every time, not only when claimed: a voice handed round
     * between the services can come back with the bit clear while
     * this module is still driving it, and music.c reads the bit
     * to decide whether its stream may write the voice. */
    stdl_ym_owned |= (uint8_t)(1u << v);
    if (period != vc->period) {
        vc->period = period;
        stdl_ym_write(2 * v, period & 0xFF);
        stdl_ym_write(2 * v + 1, (period >> 8) & 0x0F);
    }
    if (volume != vc->volume) {
        vc->volume = volume;
        stdl_ym_write(8 + v, volume);
    }
}

/* every voice that has a slot */
static __attribute__((noinline)) void program_all(void)
{
    if (voices[0].slot >= 0) {
        program_voice(0);
    }
    if (voices[1].slot >= 0) {
        program_voice(1);
    }
    if (voices[2].slot >= 0) {
        program_voice(2);
    }
}

/* the voice no longer has a slot: hand it back unless an effect is
 * using it, in which case the effect's own release will do so */
static void drop_voice(int v)
{
    voice_t *vc = &voices[v];

    vc->slot = -1;
    if (vc->held) {         /* a taken voice has held == 0 */
        vc->held = 0;
        dropping = (int8_t)v;
        stdl_ym_release_voice(v);
        dropping = -1;
    }
}

/* which voice is sounding a slot, or -1 */
static int voice_of(int slot)
{
    int v;

    for (v = 0; v < 3; v++) {
        if (voices[v].slot == slot) {
            return v;
        }
    }
    return -1;
}

/* a keyed slot out of the order (interrupts masked) */
static void order_remove(int slot)
{
    int o = older[slot], w = newer[slot];

    if (w >= 0) {
        older[w] = (int8_t)o;
    } else {
        newest = (int8_t)o;
    }
    if (o >= 0) {
        newer[o] = (int8_t)w;
    }
}

/*
 * The allocation policy, all of it: the three newest keyed slots
 * sound. Changing the policy (say, keeping the lowest note) means
 * changing how `chosen` is filled and nothing else.
 *
 * They are the first three of the order the calls keep. Found here,
 * by recency stamps over all sixteen slots and an insertion sort,
 * they cost about 3,800 cycles a tick with eight notes held
 * (tests/hatari/tonecost.c); a key-on or key-off now relinks one
 * slot instead. Copied masked: a program's timer service may key a
 * note while this runs. Out of line, so that a tick with only bends
 * to write does not save the registers this needs.
 */
static __attribute__((noinline)) void allocate(void)
{
    int8_t chosen[3];
    int n;
    int v, i, j;
    uint16_t sr;

    sr = stdl_int_off();
    for (n = 0, i = newest; n < 3 && i >= 0; i = older[i]) {
        chosen[n++] = (int8_t)i;
    }
    stdl_int_restore(sr);

    /*
     * Voices whose slot is no longer chosen let it go but stay held:
     * a chosen slot without a voice takes one of them below as it
     * would an idle voice, and only those left over go back, at the
     * end. Handed back here and claimed again, as they were, a new
     * note displacing the oldest cost a write of volume 0, two mixer
     * updates and every register written again, to reach what the
     * registers would have held anyway: over 1,100 cycles a tick
     * (tests/hatari/tonecost.c).
     */
    for (v = 0; v < 3; v++) {
        int keep = 0;

        if (voices[v].slot < 0) {
            continue;
        }
        for (i = 0; i < n; i++) {
            if (chosen[i] == voices[v].slot) {
                keep = 1;
                break;
            }
        }
        if (!keep) {
            voices[v].slot = -1;
        }
    }
    /* chosen slots without a voice take the idle ones, oldest first
     * so notes keyed in sequence land on A, B, C in that order. A
     * voice an effect holds is not idle - but one holding a note of
     * this module's own is parked, keeps its note, and resumes it
     * at hand-back. */
    for (i = n - 1; i >= 0; i--) {
        int cur = voice_of(chosen[i]);

        if (cur >= 0 && !voice_taken(cur)) {
            continue;           /* already sounding            */
        }
        for (v = 0; v < 3; v++) {
            if (voices[v].slot < 0 && !voice_taken(v)) {
                if (cur >= 0) {
                    voices[cur].slot = -1;
                }
                voices[v].slot = chosen[i];
                break;
            }
        }
    }
    /*
     * Anything still without a voice, newest first: an effect has
     * left fewer voices than there are notes, so the newest notes
     * take them from the oldest. Without this the note that misses
     * out is whichever failed to find a voice rather than the
     * oldest, which is not the policy this module documents.
     */
    for (i = 0; i < n; i++) {
        if (voice_of(chosen[i]) >= 0) {
            continue;           /* sounding, or parked on a
                                 * voice an effect holds       */
        }
        /* chosen[] is newest first, so anything older than this
         * entry is after it and the oldest is last */
        for (j = n - 1; j > i; j--) {
            v = voice_of(chosen[j]);
            if (v >= 0 && !voice_taken(v)) {
                voices[v].slot = chosen[i];
                break;
            }
        }
    }
    /* the ones left over go back, then every voice that has a slot
     * is written */
    for (v = 0; v < 3; v++) {
        if (voices[v].slot < 0) {
            drop_voice(v);
        }
    }
    program_all();
}

/*
 * Two flags, because the two kinds of change cost very differently.
 * A key on or off, or a voice changing hands, can move which slots
 * sound and needs the allocator. A bend or a volume change cannot:
 * the same slots are keyed in the same order, so the allocation
 * is already right and only the registers need catching up. An OPL
 * stream bends and moves levels most frames, and re-running the
 * allocator for that is a few hundred cycles of the frame spent
 * reaching the answer it already had.
 */
static void tone_tick(void)
{
    if (dirty) {
        dirty = 0;
        params = 0;
        allocate();
    } else if (params) {
        params = 0;
        program_all();
    }
}

/* the YM service's notice that an effect took a voice (lost) or is
 * handing it back (not lost); returns non-zero when a tone claimed
 * it back, so the music stream's restore is skipped */
static int voice_event(int v, int lost)
{
    voice_t *vc = &voices[v];

    if (lost) {
        /* the claim set the ownership bit before calling, so
         * voice_taken() reports this voice from here on */
        vc->held = 0;
        return 0;
    }
    if (vc->slot < 0) {
        /* Nothing is due on this voice, so the music stream's
         * restore should run - but a note displaced by a newer one
         * may be waiting, and the tick only allocates when
         * something changed. Mark it, so the next tick offers this
         * voice to that note. Not when allocate() is the one
         * handing it back: every note it chose has a voice by then,
         * and marking it ran the whole allocation again the next
         * frame for nothing. */
        if (v != dropping) {
            dirty = 1;
        }
        return 0;
    }
    /* the effect has cleared the ownership bit, and the voice has
     * not been held since it took it */
    claim_voice(v);                 /* fresh: full re-write       */
    return 1;
}

/* ---------------------------------------------------------------- */

static int tone_install(void)
{
    int v;

    if (stdl_tone_tick == tone_tick) {
        return 0;
    }
    if (stdl_ym_install() < 0) {
        return -1;
    }
    memset(slots, 0, sizeof(slots));
    newest = -1;
    for (v = 0; v < 3; v++) {
        voices[v].slot = -1;
        voices[v].held = 0;
    }
    dirty = 0;
    params = 0;
    stdl_ym_tone_hook = voice_event;
    stdl_tone_tick = tone_tick;
    return 0;
}

int STDL_ToneOpen(void)
{
    return tone_install();
}

int STDL_ToneOn(int slot, uint16_t period, uint8_t volume)
{
    uint16_t sr;

    if (slot < 0 || slot >= STDL_TONE_SLOTS) {
        STDL_SetError("bad tone slot");
        return -1;
    }
    if (period == 0) {
        STDL_ToneOff(slot);
        return 0;
    }
    if (tone_install() < 0) {
        return -1;
    }
    if (period > 0x0FFF) {
        period = 0x0FFF;
    }
    sr = stdl_int_off();
    /* to the front of the order, the newest key-on */
    if (slots[slot].period != 0) {
        order_remove(slot);
    }
    older[slot] = newest;
    newer[slot] = -1;
    if (newest >= 0) {
        newer[newest] = (int8_t)slot;
    }
    newest = (int8_t)slot;
    slots[slot].period = period;
    slots[slot].volume = volume;
    dirty = 1;
    stdl_int_restore(sr);
    return 0;
}

void STDL_ToneSet(int slot, uint16_t period, uint8_t volume)
{
    uint16_t sr;

    if (slot < 0 || slot >= STDL_TONE_SLOTS
        || stdl_tone_tick != tone_tick) {
        return;
    }
    if (period == 0) {
        STDL_ToneOff(slot);
        return;
    }
    if (period > 0x0FFF) {
        period = 0x0FFF;
    }
    sr = stdl_int_off();
    if (slots[slot].period != 0) {
        slots[slot].period = period;
        slots[slot].volume = volume;
        params = 1;
    }
    stdl_int_restore(sr);
}

void STDL_ToneOff(int slot)
{
    uint16_t sr;
    int s;

    if (slot < -1 || slot >= STDL_TONE_SLOTS
        || stdl_tone_tick != tone_tick) {
        return;
    }
    sr = stdl_int_off();
    if (slot >= 0) {
        if (slots[slot].period != 0) {
            slots[slot].period = 0;
            order_remove(slot);
            dirty = 1;
        }
    } else {
        for (s = 0; s < STDL_TONE_SLOTS; s++) {
            if (slots[s].period != 0) {
                slots[s].period = 0;
                dirty = 1;
            }
        }
        newest = -1;
    }
    stdl_int_restore(sr);
}

int STDL_ToneActive(int slot)
{
    int s, n = 0;

    if (stdl_tone_tick != tone_tick) {
        return 0;
    }
    if (slot >= STDL_TONE_SLOTS) {
        return 0;
    }
    if (slot >= 0) {
        return slots[slot].period != 0;
    }
    for (s = 0; s < STDL_TONE_SLOTS; s++) {
        n += slots[s].period != 0 ? 1 : 0;
    }
    return n;
}
