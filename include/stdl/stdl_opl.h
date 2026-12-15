/*
 * STDL - Planar Display Library for Atari ST
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * STDL_Opl: an OPL2 register stream as notes on the YM2149.
 *
 * The AdLib-era games (Commander Keen, Wolfenstein 3D, Bio Menace,
 * Duke Nukem II and the rest of the IMF family) keep their music as
 * the raw register writes their sound driver sent to the OPL2, and
 * their effects the same way. A port replays that data at its own
 * rate and hands each write to STDL_OplWrite, which keeps the nine
 * OPL channels' state and turns them into notes on the STDL_Tone
 * device: a key-on keys the channel's tone slot on at the OPL pitch,
 * a frequency change while keyed bends it, the carrier's total level
 * sets its volume, and a key-off keys it off. The result is a
 * three-voice square-wave cover, not the FM sound.
 *
 * Channels 0-8 use tone slots 0-8; slots 9-15 stay free for the
 * program (a PC-speaker tone, say). Timbre registers, rhythm mode
 * and the noise generator are ignored.
 *
 * STDL_OplWrite is safe from the program's own timer or VBL
 * service, as the tone calls are - provided STDL_OplReset has been
 * called once from the main line first. That is what installs the
 * shared sound service, which claims a VBL slot and touches TOS's
 * console byte, and neither belongs inside an interrupt.
 *
 * With MD/SideBlaster (a Multi-device cartridge that plays an OPL3,
 * published as the SBLA cookie), the writes go to that
 * chip instead and the game sounds as it did on an AdLib: STDL_OplReset
 * opens it, the tone slots stay free, and STDL_OplDelay spaces the
 * writes as the game's own timer did. Where it is heard:
 *
 *  - With the voices open (STDL_OpenVoices, and so SDL_mixer's
 *    chunks), mixed into them as one more voice, at their rate and
 *    STDL_OplVolume's volume: music and effects together, on any
 *    machine with DMA sound.
 *  - Without them, through the sound DMA on its own, at STDL_OplRate's
 *    rate.
 *  - Voices opened or closed while it plays move it between the two,
 *    and the music carries on.
 *  - With a mixer of the program's own (STDL_OplOwnMix), as mono signed
 *    bytes at its rate, which it reads with STDL_OplRead and mixes into
 *    what it plays: a ring of its own on STDL_PlaySampleLoop, say.
 *
 * The YM cover plays where there is no cookie, or where the DMA is
 * STDL_OpenAudio's or STDL_PlaySample's and the program has no mixer of
 * its own (open those first and the cover plays; open them after and
 * they fail, the DMA in use).
 */

#ifndef STDL_OPL_H
#define STDL_OPL_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stdl/stdl_types.h>

#define STDL_OPL_CHANNELS 9

/* Apply one OPL2 register write (register 0x00-0xFF, value). */
void STDL_OplWrite(uint8_t reg, uint8_t val);

/* Key every channel off and forget the register state (the OPL reset
 * a sound driver does at start-up and shutdown). */
void STDL_OplReset(void);

/* us microseconds have passed since the last call: the writes after
 * it are played that much later. A replay calls it once a tick - an
 * IMF player at 560Hz, STDL_OplDelay(1786) - so a burst of ticks run
 * at once from a VBL keeps its spacing. Only the SBLA chip keeps
 * time; the YM cover plays each write as it comes and ignores it. */
void STDL_OplDelay(uint32_t us);

/* 1 when the writes reach a real OPL (SBLA), 0 for the YM cover;
 * known after STDL_OplReset. */
int STDL_OplIsFM(void);

/* The rate asked of the DMA for the real OPL without the voices, which
 * plays at its nearest of 6258, 12517 and 25033 (0 is 25033; a Falcon
 * has no 6258, and gets 12517). 12517 unless set; about 2%, 3% and
 * 4.5% of an 8MHz STE. Used from the next STDL_OplReset, or the next
 * move. Returns the previous; a negative hz only asks. */
int STDL_OplRate(int hz);

/* For a program that mixes its own sound (a ring it fills, played by
 * STDL_PlaySampleLoop): the real OPL as mono signed bytes at hz, which
 * it reads with STDL_OplRead. 2410-25033Hz; the cookie must play it at
 * hz exactly, or the cover plays. Used from the next STDL_OplReset; 0,
 * the default, leaves it to the voices or the DMA. Returns the
 * previous; a negative hz only asks. */
int STDL_OplOwnMix(int hz);

/* The real OPL's next frames for STDL_OplOwnMix's mixer, into dst;
 * returns how many were the music's, the rest silence. Call it for
 * every frame played, muted or not: the music waits for the reads.
 * Not scaled by STDL_OplVolume. Fills dst with silence and returns 0
 * where the writes do not reach a real OPL's own mix. From the main
 * line or an interrupt: a VBL routine, say. */
long STDL_OplRead(void *dst, long frames);

/* The real OPL's volume in the voices, 0-64 as a voice's: 64, the
 * default, is as loud as a voice at full volume. Returns the previous;
 * a negative vol only asks. SDL_mixer's Mix_VolumeMusic sets it too. */
int STDL_OplVolume(int vol);

#ifdef __cplusplus
}
#endif

#endif /* STDL_OPL_H */
