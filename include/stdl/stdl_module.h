/*
 * STDL - Planar Display Library for Atari ST
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * STDL_Module: four-channel ProTracker modules played on STDL_Voice.
 *
 * A module is an Amiga's music: four channels of 8-bit samples, each
 * note a Paula period, and a pattern of effects (slides, vibrato,
 * arpeggio, volume) for each. The player reads the patterns from the
 * voice tick, 50 times a second, and gives each channel to one of the
 * four voices: its sample, its pitch as a step, its volume. The voices
 * mix it into the DMA, as stdl_voice.h says, so it needs what they
 * need: an STE, a Mega STE, a TT or a Falcon. A plain ST has no DMA
 * sound; there, play the music on the YM2149 (stdl_music.h), as
 * `stdlconv midi` makes it.
 *
 * What it plays: the 31-sample format with "M.K.", "M!K!", "FLT4" or
 * "4CHN" at byte 1080, and ProTracker's effects 0-F but 8 (panning)
 * and E0, E3, E8 and EF (the Amiga's filter, glissando, and two that
 * did nothing). Speed and tempo are Fxx's: the tick is 50Hz at the
 * default tempo of 125, and other tempos run more or fewer ticks a
 * second on that 50Hz grid. A sample plays its first 65,535 bytes at
 * most (the voices' limit).
 *
 * Its cost is the voices' and its own tick's: one tune
 * (examples/moddemo.c) took 17% of an 8MHz STE at 6258Hz and 31% at
 * 12517Hz in Hatari, 3% of a TT. At the default volume a module's
 * channels mix on the voices' cheaper byte path.
 *
 * Usage:
 *
 *     if (STDL_OpenVoices(12517) == 0) {
 *         STDL_Module *m = STDL_LoadModule("TUNE.MOD");
 *         STDL_PlayModule(m, -1);
 *         ...
 *         STDL_FreeModule(m);         // halts it first
 *         STDL_CloseVoices();
 *     } else {
 *         ... the YM2149's version of the tune
 *     }
 */

#ifndef STDL_MODULE_H
#define STDL_MODULE_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>

typedef struct STDL_Module STDL_Module;

/* Load a module, read whole into memory (alt-RAM will do: the CPU
 * mixes it, the DMA never reads it). NULL with STDL_GetError set if it
 * cannot be read or is not a module this plays. */
STDL_Module *STDL_LoadModule(const char *file);

/* The same from memory: a module linked into the program, or one the
 * program unpacked. Played where it lies, not copied: it must stay
 * put until STDL_FreeModule, which does not free it. */
STDL_Module *STDL_ModuleFromMemory(const void *data, uint32_t bytes);

/* Halts it first if it is playing. */
void STDL_FreeModule(STDL_Module *mod);

/*
 * Play it on the voices, which must be open (STDL_OpenVoices): all
 * four, and the voice tick (STDL_SetVoiceTick), until it ends or is
 * halted. Closing the voices halts it too. loops: < 0 forever,
 * otherwise the song `loops` times (0 is treated as 1). The song ends
 * where it would go back: past its last position, or a jump (Bxx) to a
 * position at or before the one it leaves. Returns 0, or -1 with
 * STDL_GetError set.
 *
 * A sound effect over the music: start it on any voice (STDL_SetVoice)
 * while the module plays, and that voice is the program's until the
 * sound ends or is stopped. The channel under it plays on unheard, and
 * is back with its next note, or at once where its sample loops. Halting
 * and pausing the module leave such a sound alone. What was sounding
 * before STDL_PlayModule is not kept so: the channel's first note takes
 * its voice. Choose the voice whose channel is missed least (a tune's
 * drums or its echo), and keep to it: STDL_VoiceActive says a voice is
 * sounding, the module's note or the program's alike.
 */
int  STDL_PlayModule(STDL_Module *mod, int loops);
void STDL_HaltModule(void);

/* Pausing stops the song and its voices where they are; a channel
 * whose sample loops is heard again from its sample's start at the
 * resume, another at its next note. The voice device stays open:
 * STDL_PauseVoices is the program's, as ever. */
void STDL_PauseModule(void);
void STDL_ResumeModule(void);
int  STDL_PausedModule(void);
int  STDL_PlayingModule(void);

/* 0..128, the default 128; -1 queries. At 128 a channel at the
 * module's own full volume (64) is a voice at 32, so the four together
 * reach the voices' full range and cannot clip. */
int  STDL_VolumeModule(int volume);

/* The tempo, 32..255 as the module's own Fxx sets it: 125 is 50 ticks a
 * second. Set it straight after STDL_PlayModule, which starts every
 * module at 125, for a tune whose tempo is kept outside it, or at any
 * time to hurry a tune along. It holds until the song's next Fxx of 32
 * or more. Returns what it was; -1 only queries, and with no module
 * playing the answer is -1 and nothing is set. */
int  STDL_TempoModule(int tempo);

/* Where the song is: its position in the order list times 256 plus
 * the row, or -1 with nothing playing. */
int  STDL_ModulePosition(void);

#ifdef __cplusplus
}
#endif

#endif /* STDL_MODULE_H */
