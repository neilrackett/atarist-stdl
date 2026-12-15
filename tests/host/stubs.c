/*
 * STDL - Planar Display Library for Atari ST
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * Host-test stubs: the ST-specific globals and hardware fallbacks
 * that let the pure pixel-path modules link and run natively.
 */

#include <string.h>
#include <assert.h>
#include "stdl_internal.h"

stdl_state_t stdl;
STDL_Surface stdl_screen;

/* the "hardware" behind the register macros on host builds */
volatile uint32_t stdl_host_clock;
volatile uint16_t stdl_host_hwpal[16];

/*
 * TOS's VBL queue: eight slots at *_vblqueue, with the count at
 * $454. Plain memory here, so vbl.c's slot bookkeeping is testable
 * natively - the tests call the queue entries themselves in place of
 * the interrupt.
 */
static void (*host_vblslots[8])(void);
volatile uint16_t stdl_host_nvbls = 8;
void (**stdl_host_vblqueue)(void) = host_vblslots;

volatile uint8_t stdl_host_vidcnt[3];
volatile uint8_t stdl_host_vidbase[2];
volatile uint8_t stdl_host_mste_ctl;
volatile uint8_t stdl_host_sync_reg = 2;    /* 50Hz, as PAL boots */
/* Normally video.c's, which the host tests do not link: the sync
 * rate in effect, the rate an application asked for, and the hook
 * that says overscan owns the register right now. */
uint8_t stdl_vbl_hz = 50;
/* video.c's, which the host does not build: a TT's or a Falcon's rate
 * is measured on the machine, and here is whatever a test set */
uint8_t stdl_measure_vbl(void)
{
    return stdl_vbl_hz;
}
int     stdl_sync_want = -1;
void  (*stdl_shutdown_overscan)(void);
/* also video.c's: the overscan module's BLiTTER placement policy,
 * NULL while no border is open (test_blitter installs its own) */
uint16_t (*stdl_blit_policy)(uint16_t nlines, uint32_t cpl);
const stdl_resp_ops_t *stdl_resp;      /* video.c's on target */
const stdl_resp_video_t *stdl_resp_video;
STDL_Surface *stdl_resp_screen;
const resp_banks *stdl_resp_bank;
int stdl_host_stram_left = -1;          /* ST RAM without end */
int16_t stdl_ovsc_cap;                  /* overscan.c's on target */
int stdl_host_bottom_opens;             /* the tries, for a test to count */
int STDL_OpenBottomBorder(void)
{
    stdl_host_bottom_opens++;
    return 0;
}

void STDL_CloseBottomBorder(void)
{
}

/* the YM2149 as a register file, and the console-attributes byte */
volatile uint8_t stdl_host_mfp[0x30];
volatile uint32_t stdl_host_vec_tb, stdl_host_vec_tc;
volatile uint32_t stdl_host_vec_vbl;
uint16_t stdl_host_tt_events = 200;
void (*stdl_shutdown_rasters)(void);
void (*stdl_shutdown_split)(void);
uint8_t stdl_timerb_owner;
volatile uint8_t stdl_host_ym_sel;
volatile uint8_t stdl_host_ym[16];
volatile uint8_t stdl_host_conterm;
/* port A, apart from the register file (stdl_internal.h), and the TT
 * speaker's setting, video.c's on target */
volatile uint8_t stdl_host_ym_porta;
uint8_t stdl_ttspk_on;

/* Registers 14 and 15 are the chip's two I/O ports; on an ST they
 * carry floppy drive select, and writing them is the one thing the
 * library must never do (AGENTS.md). Every host write lands here,
 * so the suite catches a computed register number that strays. */
unsigned stdl_host_ym_at(unsigned sel)
{
    assert(sel < 14);
    return sel & 15;
}

void (*stdl_shutdown_audio)(void);
void (*stdl_shutdown_opl)(void);
uint16_t stdl_voice_hz;
long (*stdl_opl_mix)(void *dst, long frames);
uint8_t stdl_opl_vol = 64;
void (*stdl_opl_move)(int before);
void (*stdl_shutdown_music)(void);
void (*stdl_shutdown_vbl)(void);
void (*stdl_shutdown_hwscroll)(void);
/* the console's (console.c, test_console.c) */
void (*stdl_shutdown_console)(void);
void (*stdl_console_set)(void);

/* video.c is the real STDL_Init and takes supervisor mode; on the
 * host there is nothing to claim, so record the state the modules
 * under test check for and move on. */
int STDL_Init(uint32_t flags)
{
    (void)flags;
    stdl.initialised = 1;
    return 0;
}

static char errbuf[128];

const char *STDL_GetError(void)
{
    return errbuf;
}

void STDL_SetError(const char *msg)
{
    strncpy(errbuf, msg, sizeof(errbuf) - 1);
    errbuf[sizeof(errbuf) - 1] = '\0';
}

void STDL_WaitVBL(void)
{
    stdl_host_clock += 4;
}

STDL_Surface *STDL_GetVideoSurface(void)
{
    return NULL;
}

/*
 * Sound DMA stubs for the voice mixer tests: no hardware, so the
 * "registers" are plain state the tests read and steer. The fake
 * counter walks the programmed buffer so voice_vbl's block
 * arithmetic can be exercised by advancing it from the test.
 */
const int stdl_dma_rates[4] = { 6258, 12517, 25033, 50066 };

uint32_t stdl_host_dma_pos;       /* fake frame address counter */
int      stdl_host_dma_running;
const void *stdl_host_dma_buf;
uint32_t stdl_host_dma_bytes;

int stdl_dma_nearest(int freq)
{
    int i, best = 0, bestdiff = 0x7FFFFFFF;

    for (i = 0; i < 4; i++) {
        int diff = stdl_dma_rates[i] - freq;
        if (diff < 0) diff = -diff;
        if (diff < bestdiff) {
            bestdiff = diff;
            best = i;
        }
    }
    /* audio.c's: a Falcon has no 6258Hz, and gets 12517 for it */
    return (best == 0 && stdl_is_falcon()) ? 1 : best;
}

void stdl_dma_start(const void *data, uint32_t bytes, uint8_t mode,
                    int repeat)
{
    (void)mode;
    (void)repeat;
    stdl_host_dma_buf = data;
    stdl_host_dma_bytes = bytes;
    stdl_host_dma_pos = (uint32_t)(uintptr_t)data;
    stdl_host_dma_running = 1;
}

void stdl_dma_stop(void)
{
    stdl_host_dma_running = 0;
}

uint32_t stdl_dma_counter(void)
{
    return stdl_host_dma_pos;
}

/* what STDL_PlaySample would have pointed the DMA at, for samplepos.c:
 * test_samplepos sets them and stdl_host_sample_playing */
const int8_t *stdl_sample_base;
uint32_t stdl_sample_bytes;
uint8_t stdl_sample_doubled;
int stdl_host_sample_playing;

int STDL_SamplePlaying(void)
{
    return stdl_host_sample_playing;
}

/* defined in event.c on target, whose pump calls it, and here only for
 * the suites that do not link event.c (test_joystick does:
 * STDL_HOST_EVENT) */
#ifndef STDL_HOST_EVENT
void (*stdl_audio_hook)(void);
#endif

/* defined in video.c on target, which the host tests do not link */
void (*stdl_pal_apply_hook)(void);
int (*stdl_pal_raw_hook)(int index, uint16_t word);
void (*stdl_pal_write)(int index, uint16_t word);
void (*stdl_pal_vbl)(void);
void (*stdl_pal_flush8)(void);
