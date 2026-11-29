/*
 * STDL - Planar Display Library for Atari ST
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * STDL_Audio: STE/Mega STE DMA sample playback.
 *
 * Cooperative model, like the timers: the DMA loops over a ring
 * buffer in hardware, and the refill (which invokes the user
 * callback) happens inside STDL_PumpEvents / STDL_Delay / the
 * compat SDL_Delay. Keep the pump running at least every ~150ms
 * while audio plays. On a plain ST (no DMA hardware) STDL_OpenAudio
 * fails cleanly - most ports can ship silent first.
 */

#ifndef STDL_AUDIO_H
#define STDL_AUDIO_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stdl/stdl_types.h>

/* format words match SDL 1.2 */
#define STDL_AUDIO_U8     0x0008
#define STDL_AUDIO_S8     0x8008
#define STDL_AUDIO_S16LSB 0x8010
#define STDL_AUDIO_S16MSB 0x9010
#define STDL_AUDIO_S16SYS STDL_AUDIO_S16MSB   /* 68000 is big-endian */

typedef struct STDL_AudioSpec {
    int      freq;
    uint16_t format;
    uint8_t  channels;      /* 1 or 2 */
    uint8_t  silence;
    uint16_t samples;       /* callback granularity hint */
    uint16_t padding;
    uint32_t size;
    void (*callback)(void *userdata, uint8_t *stream, int len);
    void    *userdata;
} STDL_AudioSpec;

typedef enum {
    STDL_AUDIO_STOPPED = 0,
    STDL_AUDIO_PLAYING,
    STDL_AUDIO_PAUSED
} STDL_audiostatus;

/*
 * Playback runs at the STE DMA rate nearest desired->freq (6258,
 * 12517, 25033 or 50066 Hz) with nearest-neighbour resampling from
 * the desired rate; feed data at an exact DMA rate (stdlconv wav)
 * for a pass-through. A Falcon has no 6258Hz, so there 12517 stands
 * in for it. If `obtained` is non-NULL it receives the
 * actual spec; the callback always sees the *desired* format.
 *
 * Cost on an 8MHz STE with a callback that does nothing (measured,
 * tests/hatari/mixbench.c): 2% when the callback's format is the
 * hardware's - signed 8-bit at a DMA rate - since it then writes
 * straight into the ring. Anything else is converted at every
 * refill: 13% for unsigned 8-bit mono at 12517Hz, 48% for a PC
 * game's 16-bit stereo at 22050, which plays at 25033 in stereo.
 * Whatever the callback does is on top.
 */
int  STDL_OpenAudio(STDL_AudioSpec *desired, STDL_AudioSpec *obtained);
void STDL_CloseAudio(void);
void STDL_PauseAudio(int pause_on);
STDL_audiostatus STDL_GetAudioStatus(void);

/* Load an uncompressed PCM WAV (u8 / s16le, mono or stereo). For
 * anything else - ADPCM included - convert offline with
 * `stdlconv wav`. */
STDL_AudioSpec *STDL_LoadWAV(const char *file, STDL_AudioSpec *spec,
                             uint8_t **audio_buf, uint32_t *audio_len);
void STDL_FreeWAV(uint8_t *audio_buf);

/*
 * One-shot playback, the cheap path.
 *
 * STDL_OpenAudio is a streaming device: it loops a ring and the pump
 * refills it through your callback, which pays for any mixing done
 * in it. For mixed samples STDL_Voice (and the SDL_mixer shim on it)
 * is the cheaper way. A game whose frame budget is already spent
 * wants this instead: STDL_PlaySample points the DMA straight at a
 * buffer you already hold and lets the hardware read it once, so
 * playback costs six register writes and nothing per frame.
 *
 * The price is that it is monophonic: a second call replaces
 * whatever is playing (do your own priority arbitration). `data`
 * must be signed 8-bit mono at an even address, **in ST RAM**, stay
 * valid until playback ends, and be sampled at an exact DMA rate - `freq`
 * snaps to the nearest of 6258/12517/25033/50066. `bytes` is
 * rounded down to even.
 *
 * A Falcon's DMA has no 6258Hz: there a 6258Hz sample plays from a
 * copy at 12517, twice its length, made when the call is (so the
 * buffer is read once there, not live) in ST RAM the library keeps
 * for the next one and grows when a longer one comes.
 *
 * Returns 0, or -1 with STDL_GetError set: no DMA hardware, another
 * device (STDL_OpenAudio ring, STDL_OpenVoices) currently owns the
 * chip - the DMA has one channel and its users cannot coexist - a
 * buffer outside ST RAM, or no ST RAM for a Falcon's copy.
 *
 * That last one deserves a word, because it will catch ports that
 * do everything else right. The DMA cannot see alt-RAM, and a
 * program linked with ALTALLOC - the toolchain default - gets
 * alt-RAM back from malloc on any machine that has some. So a
 * buffer for these calls wants Mxalloc with mode 0 rather than
 * malloc. The call refuses rather than playing noise, because the
 * alternative is a silent failure on exactly the machines a port
 * is least likely to own. STDL_LoadWAV's buffer is ordinary memory
 * for the same reason in reverse: it is usually handed to the CPU
 * mixer, where alt-RAM is perfectly good, so paying ST RAM for it
 * unconditionally would be the wrong default.
 *
 * Ownership sharp edge: the hardware reads the buffer live for the
 * whole playback. Call STDL_StopSample (or start a replacement)
 * BEFORE freeing or rewriting a buffer handed to either call - on
 * real hardware a freed block may be reused and scribbled while the
 * DMA is still fetching it.
 */
int  STDL_PlaySample(const void *data, uint32_t bytes, int freq);

/* Looping variant: replays the buffer until STDL_StopSample (or a
 * replacement Play*). Ambient loops and simple music beds at zero
 * per-frame CPU cost; STDL_SamplePlaying stays true while looping. */
int  STDL_PlaySampleLoop(const void *data, uint32_t bytes, int freq);

void STDL_StopSample(void);
int  STDL_SamplePlaying(void);

/*
 * Where the DMA reads the sample STDL_PlaySample or STDL_PlaySampleLoop
 * plays: an offset in bytes into the caller's buffer, or -1 when none
 * plays. It is for a program that mixes its own sound into a buffer
 * it loops, a little ahead of the DMA, as the ring device does with
 * whole halves: what lies before the offset has been heard, what lies
 * after it is still to come, so a sound started now is mixed in just
 * after it and heard in a frame or two, where a half of the ring
 * device holds it back as long as the half lasts. A Falcon's 6258Hz
 * sample plays from a copy at twice the length, made when the play
 * began: the offset is still the caller's, but what the program writes
 * into its buffer after that is not heard, so a buffer to mix into
 * loops at 12517Hz or more. At the end of a looping buffer, as the DMA
 * goes back to its start, it is 0. One reading of the DMA's counter,
 * made so that a carry between its three bytes cannot tear it.
 * `examples/mixahead.c` (MIXAHEAD) is the pattern.
 */
int32_t STDL_SamplePosition(void);

#ifdef __cplusplus
}
#endif

#endif /* STDL_AUDIO_H */
