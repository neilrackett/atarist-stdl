/*
 * STDL - Planar Display Library for Atari ST
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * STDL_Video: init, machine detection, video mode, page flipping.
 */

#include <mint/osbind.h>
#include <mint/falcon.h>
#include <stdlib.h>
#include <string.h>
#include "stdl_internal.h"

stdl_state_t stdl;
STDL_Surface stdl_screen;

void (*stdl_shutdown_audio)(void);
void (*stdl_shutdown_opl)(void);
uint16_t stdl_voice_hz;
long (*stdl_opl_mix)(void *dst, long frames);
uint8_t stdl_opl_vol = 64;
void (*stdl_opl_move)(int before);
void (*stdl_shutdown_music)(void);
void (*stdl_shutdown_vbl)(void);
void (*stdl_shutdown_console)(void);
void (*stdl_console_set)(void);
void (*stdl_shutdown_overscan)(void);
void (*stdl_shutdown_hwscroll)(void);
void (*stdl_shutdown_rasters)(void);
void (*stdl_shutdown_split)(void);
void (*stdl_shutdown_route)(void);
uint8_t stdl_timerb_owner;
uint16_t (*stdl_blit_policy)(uint16_t nlines, uint32_t cpl);
const stdl_resp_ops_t *stdl_resp;
const stdl_resp_video_t *stdl_resp_video;
STDL_Surface *stdl_resp_screen;
const resp_banks *stdl_resp_bank;
void (*stdl_pal_apply_hook)(void);
void (*stdl_pal_write)(int index, uint16_t word);
int (*stdl_pal_raw_hook)(int index, uint16_t word);
void (*stdl_pal_vbl)(void);
void (*stdl_pal_flush8)(void);

static STDL_Palette screen_palette;
static STDL_PixelFormat screen_format;

static char error_buf[128] = "no error";

const char *STDL_GetError(void)
{
    return error_buf;
}

void STDL_SetError(const char *msg)
{
    strncpy(error_buf, msg, sizeof(error_buf) - 1);
    error_buf[sizeof(error_buf) - 1] = '\0';
}

const STDL_MachineInfo *STDL_GetMachineInfo(void)
{
    return &stdl.mach;
}

/* ---------------------------------------------------------------- */

/*
 * Whether this machine has RAM the BLiTTER cannot reach, asked in
 * supervisor mode. Presence, not what happens to be free: a program
 * loaded there (ALTLOAD) can hold all of it, and the surfaces it then
 * allocates are exactly the ones that must stay off the chip. Any one
 * of these says yes. Mxalloc on a GEMDOS without it returns -32 (no
 * such function), which reads as none.
 */
static int altram_present(uintptr_t phystop)
{
    long *jar = *(long **)0x5A0UL;
    void *probe;
    int found = 0;

    if (Mxalloc(-1L, 1) > 0) {
        return 1;                       /* free alt-RAM now */
    }
    if ((uintptr_t)&stdl >= phystop) {
        return 1;                       /* this program lives there */
    }
    if (*(volatile uint32_t *)0x5A8UL == 0x1357BD13UL   /* ramvalid */
        && *(volatile uint32_t *)0x5A4UL > phystop) {   /* ramtop */
        return 1;                       /* TOS's own fast-RAM record */
    }
    if (jar != NULL) {
        for (; jar[0] != 0; jar += 2) {
            if (jar[0] == 0x5F465242L) {                /* '_FRB' */
                return 1;               /* a driver's DMA bounce buffer */
            }
        }
    }
    probe = malloc(16);                 /* where the heap is now */
    if (probe != NULL) {
        found = (uintptr_t)probe >= phystop;
        free(probe);
    }
    return found;
}

static void detect_machine(void)
{
    long *jar = *(long **)0x5A0UL;
    uint32_t snd = 0;

    stdl.mach.mch_cookie = 0;
    stdl.mach.cpu = 0;
    if (jar != NULL) {
        for (; jar[0] != 0; jar += 2) {
            if (jar[0] == 0x5F4D4348L) {          /* '_MCH' */
                stdl.mach.mch_cookie = (uint32_t)jar[1];
            } else if (jar[0] == 0x5F435055L) {   /* '_CPU' */
                stdl.mach.cpu = (uint16_t)jar[1];
            } else if (jar[0] == 0x5F534E44L) {   /* '_SND' */
                snd = (uint32_t)jar[1];
            }
        }
    }
    /* 0x00010000 STE, 0x00010010 Mega STE, TT/Falcon count as
     * STE-class for the palette (4 bits per channel) */
    stdl.mach.is_ste = (stdl.mach.mch_cookie >= 0x00010000UL);
    stdl.mach.is_megaste = (stdl.mach.mch_cookie == 0x00010010UL);
    stdl.mach.is_tt = (uint8_t)stdl_is_tt();
    stdl.mach.is_falcon = (uint8_t)stdl_is_falcon();
    /* _SND bit 1, 8-bit DMA sound, alone: TOS sets it on an STE, a
     * Mega STE, a TT (whose DIP switch can take it away) and a Falcon,
     * and a DMA sound emulator on an ST can set it; with no cookie
     * there is none (TOS 1.00-1.04, which has no jar, runs only on an
     * ST) */
    stdl.mach.has_dma_sound = (uint8_t)((snd & 2) != 0);
}

/*
 * A TT's or a Falcon's display rate, measured: their video does not
 * run from the sync register stdl_sync_hz() reads on an ST. The 50
 * assumed there before was wrong on a Falcon on a VGA monitor (60) and
 * in Hatari's TT (60.6 in ST Low), and every VBL-paced sequencer -
 * music, effects, the voice tick - ran 20% fast. Snapped to 50 or 60
 * within 2, the rates those sequencers are written for, so the
 * timer's jitter cannot move a tempo between runs. Bounded both ways,
 * keeping what it had if the VBL stands still.
 *
 * Six frames against the 38,400Hz clock (stdl_hz38400), a tenth of a
 * second, to a count of 26us at each end. It was twenty against the
 * 200Hz timer, a third of a second and still a tick either way: taken
 * at the init and again after the mode set, one port's start waited a
 * second for them. Twenty against the 200Hz timer still where Timer C
 * runs at some other prescale than TOS's, which leaves the finer clock
 * wrong.
 */
uint8_t stdl_measure_vbl(void)
{
    uint32_t f, t0, t1;
    uint16_t hz10;
    int n;
    const int fine = (STDL_MFP_TCDCR & 0x70) == 0x50;
    const int frames = fine ? 6 : 20;

    t0 = STDL_HZ200;
    f = STDL_FRCLOCK;
    while (STDL_FRCLOCK == f) {
        if (STDL_HZ200 - t0 > 100) {
            return stdl_vbl_hz;
        }
    }
    t0 = STDL_HZ200;
    t1 = fine ? stdl_hz38400() : 0;
    for (n = 0; n < frames; n++) {
        f = STDL_FRCLOCK;
        while (STDL_FRCLOCK == f) {
            if (STDL_HZ200 - t0 > 400) {
                return stdl_vbl_hz;
            }
        }
    }
    if (fine) {
        /* counts for six frames: 3,840 at 60, 4,608 at 50 */
        t1 = stdl_hz38400() - t1;
        if (t1 < 64 || t1 > 0xFFFFUL) {
            return stdl_vbl_hz;
        }
        hz10 = stdl_divu(6UL * 384000UL + t1 / 2, (uint16_t)t1);
    } else {
        t1 = STDL_HZ200 - t0;
        if (t1 == 0) {
            return stdl_vbl_hz;
        }
        hz10 = stdl_divu(40000UL + t1 / 2, (uint16_t)t1);  /* tenths */
    }
    if (hz10 >= 480 && hz10 <= 520) {
        return 50;
    }
    if (hz10 >= 580 && hz10 <= 620) {
        return 60;
    }
    return (uint8_t)stdl_divu((uint32_t)hz10 + 5, 10);
}

/* Only the Mega STE has the speed register at $FF8E21; touching it
 * elsewhere bus-errors. Returns previous setting or -1. */
/*
 * The Mega STE's speed and cache control. Bit 0 is the cache, bit 1
 * the 16MHz clock, so 3 is both - and 2, the clock without the
 * cache, is worth very little, because the bus stays at 8MHz either
 * way.
 *
 * Read-modify-write, touching only those two bits: the rest of the
 * byte is not ours. Atari's own control panel and the MSTE_CC
 * utilities leave the high bits set (they write $FF, $FE and $F4),
 * where writing a bare 3 would clear them - including bit 3, which
 * those utilities set for both 16MHz modes and clear for 8MHz.
 */
#define MSTE_BITS 0x03u

/* Shared with src/cpuspeed.c, which holds the public call: only a
 * program that asks for it should link that. */
int stdl_megaste_mode = 1;
uint8_t stdl_ttspk_on;          /* off, unless asked (src/ttspeaker.c) */
uint8_t stdl_vbl_hz = 50;       /* see stdl_internal.h */
int     stdl_sync_want = -1;

/* Both callers have already established the machine has this
 * register - STDL_Init from megaste_speedup, and the public call in
 * cpuspeed.c - so the test is not repeated here, in an object every
 * program links. */
void stdl_megaste_apply(int mode)
{
    STDL_MSTE_CTL = (uint8_t)((STDL_MSTE_CTL & ~MSTE_BITS)
                              | ((mode == 1 ? 3 : mode) & MSTE_BITS));
}

static int megaste_speedup(void)
{
    if (stdl.mach.is_megaste && stdl_megaste_mode != 0) {
        uint8_t old = STDL_MSTE_CTL;
        stdl_megaste_apply(stdl_megaste_mode);
        return old;
    }
    return -1;
}

/*
 * Leave supervisor mode. Super(old_ssp) via the library is only safe
 * at the exact stack depth of the matching Super(0), because the USP
 * still points at the stack as it was then; resuming user mode deep
 * in a call chain would continue on a stale stack and jump into
 * garbage on return. Point the USP at the live stack before the
 * mode switch so execution continues seamlessly.
 */
static void exit_supervisor(long old_ssp)
{
    __asm__ volatile(
        "move.l %0,-(%%sp)\n\t"
        "move.w #0x20,-(%%sp)\n\t"
        "move.l %%sp,%%a0\n\t"
        "move.l %%a0,%%usp\n\t"
        "trap   #1\n\t"
        "addq.l #6,%%sp"
        :
        : "g"(old_ssp)
        : "d0", "d1", "d2", "a0", "a1", "a2", "memory", "cc");
}

static void megaste_speedrestore(void)
{
    if (stdl.old_cpuspeed >= 0) {
        STDL_MSTE_CTL = (uint8_t)stdl.old_cpuspeed;
        stdl.old_cpuspeed = -1;
    }
}

/* ---------------------------------------------------------------- */

/*
 * A Falcon's desktop is a VIDEL mode, which Getrez() cannot describe
 * (TOS 4.04 in Hatari, VGA): under 640x480 in 16 colours it answers
 * 2, which refused the mode as a mono monitor's, and a Setscreen()
 * back to what it said under 320x480 in 256, with 16 colours put
 * back, left that desktop in the wrong mode and colours until a
 * reset. So a Falcon's mode is its VsetMode word, put back through
 * Setscreen's mode 3 (a resolution change, the console with it), and
 * its colours are the registers' own: VgetRGB read all black under a
 * desktop whose colours the VDI had set. Both run in supervisor mode,
 * which the library holds from STDL_Init.
 */
static void falcon_save_desktop(void)
{
    int i;

    stdl.old_vmode = VsetMode(-1);
    for (i = 0; i < 16; i++) {
        stdl.old_palette[i] = STDL_HWPAL[i];
    }
    /* without the memory, only these colours are lost */
    if (stdl.old_vpal == NULL) {
        stdl.old_vpal = malloc(256 * sizeof(uint32_t));
    }
    if (stdl.old_vpal != NULL) {
        for (i = 0; i < 256; i++) {
            stdl.old_vpal[i] = STDL_FALCONPAL[i];
        }
    }
}

/* hardware and the XBIOS only, as release_hardware is */
static void falcon_restore_desktop(void)
{
    uint32_t fc;
    long n;
    int i;

    (void)VsetScreen(stdl.page[0], stdl.page[0], 3, stdl.old_vmode);
    /* the colours after the next VBL, which lands any the XBIOS
     * still holds for it; bounded as overscan.c's wait is, since
     * the counter stands still if the VBL is masked at exit */
    fc = STDL_FRCLOCK;
    for (n = 0; n < 400000L && STDL_FRCLOCK == fc; n++) {
    }
    for (i = 0; i < 16; i++) {
        STDL_HWPAL[i] = stdl.old_palette[i];
    }
    if (stdl.old_vpal != NULL) {
        for (i = 0; i < 256; i++) {
            STDL_FALCONPAL[i] = stdl.old_vpal[i];
        }
    }
}

/*
 * A TT's desktop: Getrez() describes its modes (4 TT Medium, 6 TT
 * High, 7 TT Low), and Setscreen() puts them back, but the 16 Setcolor
 * reaches are one bank of the 256 TT registers at $FF8400, and a TT Low
 * desktop uses all of them. So all 256 go back after a VBL, from the 1K
 * the Falcon uses for its own. Not the EgetShift word as well: written
 * back after the Setscreen, it left Hatari's TT Medium desktop (TOS
 * 3.06) shown in another mode, and the library never changes the bank
 * or the other bits it holds.
 */
static void tt_save_desktop(void)
{
    int i;

    if (stdl.old_vpal == NULL) {
        stdl.old_vpal = malloc(256 * sizeof(uint32_t));
    }
    if (stdl.old_vpal != NULL) {
        for (i = 0; i < 256; i++) {
            stdl.old_vpal[i] = STDL_TTPAL[i];
        }
    }
}

/* hardware and the XBIOS only, as release_hardware is */
static void tt_restore_desktop(void)
{
    uint32_t fc;
    long n;
    int i;

    (void)Setscreen(stdl.page[0], stdl.page[0], stdl.old_rez);
    fc = STDL_FRCLOCK;
    for (n = 0; n < 400000L && STDL_FRCLOCK == fc; n++) {
    }
    if (stdl.old_vpal != NULL) {
        for (i = 0; i < 256; i++) {
            STDL_TTPAL[i] = (uint16_t)stdl.old_vpal[i];
        }
    }
}

/*
 * Everything that outlives the process if it is left installed:
 * interrupt vectors and hardware registers. No GEMDOS calls and no
 * free() - this also runs from the terminate vector below, where the
 * process is already being torn down and the heap is not ours.
 */
static void release_hardware(void)
{
    int i;

    if (stdl_shutdown_music != NULL) {
        stdl_shutdown_music();
        stdl_shutdown_music = NULL;
    }
    if (stdl_shutdown_audio != NULL) {
        stdl_shutdown_audio();
        stdl_shutdown_audio = NULL;
    }
    if (stdl_shutdown_opl != NULL) {
        stdl_shutdown_opl();
        stdl_shutdown_opl = NULL;
    }
    if (stdl_shutdown_route != NULL) {
        /* after the DMA has stopped */
        stdl_shutdown_route();
        stdl_shutdown_route = NULL;
    }
    if (stdl_shutdown_vbl != NULL) {
        stdl_shutdown_vbl();
        stdl_shutdown_vbl = NULL;
    }
    if (stdl_shutdown_console != NULL) {
        /* TOS's console vectors (responsive.c) */
        stdl_shutdown_console();
        stdl_shutdown_console = NULL;
    }
    /* staging's flush went with the VBL slots; writes are immediate
     * again, and staging starts afresh if the program inits again */
    stdl_pal_apply_hook = NULL;
    stdl_pal_raw_hook = NULL;
    stdl_pal_write = NULL;
    if (stdl_shutdown_hwscroll != NULL) {
        /* LINEWIDTH and HSCROLL back to stock before the Setscreen
         * below repoints the display at page[0] */
        stdl_shutdown_hwscroll();
        stdl_shutdown_hwscroll = NULL;
    }
    if (stdl_shutdown_rasters != NULL) {
        /* Timer B and the Timer C prefix back; the VBL slot went
         * with the queue above */
        stdl_shutdown_rasters();
        stdl_shutdown_rasters = NULL;
    }
    if (stdl_shutdown_split != NULL) {
        /* Timer B and the VBL and Timer C prefixes back */
        stdl_shutdown_split();
        stdl_shutdown_split = NULL;
    }
    if (stdl_shutdown_overscan != NULL) {
        /* border, timers and vectors back before the Setscreen
         * below repoints the display at page[0] */
        stdl_shutdown_overscan();
        stdl_shutdown_overscan = NULL;
    }
    if (stdl.old_sync >= 0) {
        /* after the overscan release above, which owns the
         * register while a border is open */
        STDL_SYNC_REG = (uint8_t)stdl.old_sync;
        stdl.old_sync = -1;
    }
    stdl_vbl_hz = stdl_sync_hz();
    stdl_sync_want = -1;
    stdl_events_remove();
    if (stdl.video_set) {
        if (stdl_is_falcon()) {
            falcon_restore_desktop();
        } else if (stdl_is_tt()) {
            tt_restore_desktop();
        } else {
            for (i = 0; i < 16; i++) {
                (void)Setcolor(i, stdl.old_palette[i]);
            }
            (void)Setscreen(stdl.page[0], stdl.page[0], stdl.old_rez);
        }
        stdl.video_set = 0;
    }
    megaste_speedrestore();
    stdl_ttspk_restore();
}

/*
 * GEMDOS terminate vector - etv_term at $0408, reached through
 * Setexc vector number 0x102. atexit is not enough: abort(), a
 * failed assert(), a signal handler and a TOS exception all reach
 * Pterm without running atexit handlers, and libcmini runs the ones
 * it does have in registration order rather than LIFO. Whatever the
 * route, GEMDOS is about to give this program's memory to someone
 * else while a VBL queue slot still points into it - which turns an
 * out-of-memory into a machine crash one frame later. (Measured:
 * Sopwith at 512K asserts on a failed calloc and EmuTOS then panics
 * with an illegal instruction taken from the level-4 autovector.)
 */
static void (*old_term)(void);

static void term_handler(void)
{
    (void)Setexc(0x102, (void *)old_term);
    if (stdl.initialised) {
        release_hardware();
        stdl.initialised = 0;
    }
    if (old_term != NULL) {
        old_term();
    }
}

static void restore_all(void)
{
    if (!stdl.initialised) {
        return;
    }
    (void)Setexc(0x102, (void *)old_term);
    release_hardware();
    if (stdl_resp_screen != NULL) {
        /* its pages and surfaces; the desktop is back already */
        stdl_resp_video->shutdown();
    }
    stdl_stram_free(stdl.page1_alloc);
    stdl.page1_alloc = NULL;
    stdl_stram_free(stdl.page2_alloc);
    stdl.page2_alloc = NULL;
    free(stdl.old_vpal);
    stdl.old_vpal = NULL;
    (void)Cconws("\33e");                               /* cursor back on */
    if (stdl.old_ssp != 0) {
        exit_supervisor(stdl.old_ssp);
        stdl.old_ssp = 0;
    }
    stdl.initialised = 0;
}

int STDL_Init(uint32_t flags)
{
    (void)flags;
    if (stdl.initialised) {
        return 0;
    }
    stdl_banner();
    memset(&stdl, 0, sizeof(stdl));
    /* -1 is "never changed": left at 0, every program that inits
     * without a video mode wrote 60Hz into the sync register on its
     * way out - seen on a Mega STE whose desktop came back at 60Hz
     * after a test program */
    stdl.old_sync = -1;

    /*
     * Supervisor mode from here on - low memory (the cookie jar
     * pointer at $5A0, the 200Hz counter at $4BA) bus-errors in user
     * mode. Super(0) is a *toggle*, not an idempotent "enter": called
     * when the caller is already supervisor it drops to USER mode,
     * and detect_machine() below then bus-errors on $5A0. Ports that
     * took supervisor themselves before reaching STDL are entitled to
     * a library that notices, so ask first and only claim the mode -
     * and the responsibility for giving it back - when it is ours.
     */
    if (Super(1L) == 0L) {
        stdl.old_ssp = (long)Super(0L);
    }
    detect_machine();
    stdl.old_cpuspeed = megaste_speedup();
    /* a TT's internal speaker off, unless the program asked for it on
     * (STDL_UseTTSpeaker); put back as found by release_hardware */
    stdl.old_ttspk = stdl_ttspk_apply();
    stdl_time_init();

    {
        long bm = Blitmode(-1);
        /* Not a Falcon's: its 68030 runs with the data cache on, which
         * the BLiTTER's writes to memory do not update, so a CPU read
         * after a BLiTTER restore or fill can see what was there before.
         * Untested on the machine either way, and the 68030 at 16MHz
         * with its caches has the CPU paths' speed to spare. */
        stdl.mach.has_blitter = (bm >= 0 && (bm & 2) && !stdl_is_falcon())
                                ? 1 : 0;
    }
    /* PHYSTOP, in supervisor mode: what the BLiTTER can reach; and
     * whether there is anything beyond it at all */
    stdl.stram_top = (uintptr_t)*(volatile uint32_t *)0x42EUL;
    stdl.altram = (uint8_t)altram_present(stdl.stram_top);
    if (stdl.mach.mch_cookie >= 0x00020000UL) {
        /* the desktop's rate, for a program that plays music without
         * ever setting a mode of ours */
        stdl_vbl_hz = stdl_measure_vbl();
    }

    stdl.initialised = 1;
    old_term = (void (*)(void))Setexc(0x102, (void *)term_handler);
    atexit(restore_all);
    return 0;
}

void STDL_Quit(void)
{
    restore_all();
}

/* ---------------------------------------------------------------- */

/* a mode set that worked: TOS's console off its pages, where the
 * program asked (STDL_UseConsole, console.c), after any routines of
 * the mode set's own are in its vectors */
static STDL_Surface *mode_set(STDL_Surface *s)
{
    if (s != NULL && stdl_console_set != NULL) {
        stdl_console_set();
    }
    return s;
}

STDL_Surface *STDL_SetVideoMode(int w, int h, int bpp, uint32_t flags)
{
    int i;
    int resp;

    if (!stdl.initialised && STDL_Init(STDL_INIT_VIDEO) < 0) {
        return NULL;
    }
    /* a TT's or a Falcon's own mode, for a program that asked for
     * more than an ST has (stdl_responsive.h); ST Low everywhere else.
     * After the init: the machine is not known before it */
    resp = stdl_resp_video != NULL && stdl_resp_video->enter(w, h, bpp);

    if (!stdl.video_set) {
        stdl.old_sync = -1;     /* nothing to put back yet */
        stdl.old_rez = Getrez();
        /* a Falcon's Getrez() says 2 under a colour desktop too (one
         * of 640x480 in 16 colours): its monitor is VgetMonitor's to
         * say. A TT shows ST High on its colour monitor as well, and
         * TT High (6) only on a mono one: the MFP's monitor-detect
         * bit (GPIP 7, clear for mono) says which it has. The DMA
         * sound's play line is XORed into that bit, so while a sample
         * plays (STDL's voices, or a program's own, started before the
         * screen) it reads inverted: undo that with the play bit. */
        if (stdl_is_falcon() ? VgetMonitor() == MON_MONO
            : stdl_is_tt() ? ((*(volatile uint8_t *)0xFFFFFA01UL
                               ^ (*(volatile uint8_t *)0xFFFF8901UL << 7))
                              & 0x80) == 0
                           : stdl.old_rez == 2) {
            STDL_SetError("monochrome monitor: low resolution "
                          "unavailable (mono support is post-v1)");
            return NULL;
        }
        if (stdl_is_falcon()) {
            falcon_save_desktop();
        } else if (stdl_is_tt()) {
            tt_save_desktop();
        } else {
            for (i = 0; i < 16; i++) {
                stdl.old_palette[i] = Setcolor(i, -1);
            }
        }
        stdl.page[0] = (uint8_t *)Physbase();
        (void)Cconws("\33f\33E");                       /* cursor off, clear */
        /* on a Falcon whatever Getrez() said: under a VIDEL mode it
         * names some other machine's (7 under 320x480 in 256
         * colours, 2 under 640x480 in 16), so a 0 is no promise of
         * ST Low either */
        if (!resp && (stdl.old_rez != 0 || stdl_is_falcon())) {
            (void)Setscreen((void *)-1L, (void *)-1L, 0);
        }
        /* a TT's or a Falcon's ST Low runs at the monitor's rate, not
         * the desktop's, which STDL_Init measured. Its own mode is
         * measured once set (resp_set_mode): until then the display is
         * the desktop's still */
        if (stdl.mach.mch_cookie < 0x00020000UL) {
            stdl_vbl_hz = stdl_sync_hz();
        } else if (!resp) {
            stdl_vbl_hz = stdl_measure_vbl();
        }
        stdl.video_set = 1;
        stdl_events_install();
    }
    if (resp) {
        return mode_set(stdl_resp_video->set_mode(w, h, bpp, flags));
    }

    stdl.doublebuf = (flags & (STDL_DOUBLEBUF | STDL_TRIPLEBUF)) ? 1 : 0;
    if (stdl.doublebuf && stdl.page[1] == NULL) {
        /* 256-byte alignment satisfies the plain ST's screen base
         * granularity (STE only needs word alignment) */
        /* ST RAM: the Shifter cannot see alt-RAM */
        stdl.page1_alloc = stdl_stram_alloc(STDL_SCREEN_BYTES + 256);
        if (stdl.page1_alloc == NULL) {
            STDL_SetError("out of memory for second screen page");
            stdl.doublebuf = 0;
        } else {
            stdl.page[1] = (uint8_t *)
                (((uintptr_t)stdl.page1_alloc + 255) & ~(uintptr_t)255);
            memset(stdl.page[1], 0, STDL_SCREEN_BYTES);
        }
    }
    /* a third, kept once allocated like the second; without the
     * memory the program is double-buffered and told why */
    stdl.triplebuf = stdl.doublebuf && (flags & STDL_TRIPLEBUF);
    if (stdl.triplebuf && stdl.page[2] == NULL) {
        stdl.page2_alloc = stdl_stram_alloc(STDL_SCREEN_BYTES + 256);
        if (stdl.page2_alloc == NULL) {
            STDL_SetError("out of memory for third screen page");
            stdl.triplebuf = 0;
        } else {
            stdl.page[2] = (uint8_t *)
                (((uintptr_t)stdl.page2_alloc + 255) & ~(uintptr_t)255);
            memset(stdl.page[2], 0, STDL_SCREEN_BYTES);
        }
    }

    stdl_default_colours();
    stdl_palette_apply_hw();

    screen_palette.ncolors = 16;
    screen_palette.colors = stdl.colours;
    screen_format.palette = &screen_palette;
    screen_format.BitsPerPixel = 4;
    screen_format.BytesPerPixel = 1;

    memset(&stdl_screen, 0, sizeof(stdl_screen));
    stdl_screen.w = STDL_SCREEN_W;
    stdl_screen.h = STDL_SCREEN_H;
    stdl_screen.stride = STDL_SCREEN_STRIDE;
    stdl_screen.planes = STDL_SCREEN_PLANES;
    stdl_screen.flags = STDL_SCREEN | STDL_HWSURFACE | STDL_FULLSCREEN
                      | STDL_HWPALETTE
                      | (stdl.doublebuf ? STDL_DOUBLEBUF : 0)
                      | (stdl.triplebuf ? STDL_TRIPLEBUF : 0);
    stdl_screen.clip.x = 0;
    stdl_screen.clip.y = 0;
    stdl_screen.clip.w = STDL_SCREEN_W;
    stdl_screen.clip.h = STDL_SCREEN_H;
    stdl_screen.format = &screen_format;

    if (stdl.doublebuf) {
        stdl.backpage = 1;
        Setscreen(stdl.page[0], stdl.page[0], -1);
        stdl.asked = STDL_FRCLOCK - 1;  /* the first flip never waits */
    } else {
        stdl.backpage = 0;
    }
    stdl_screen.pixels = stdl.page[stdl.backpage];

    /* a budget set before the mode (or before the back page was
     * allocated) still has to leave the high planes zeroed */
    stdl_planes_clear_screens();

    if (stdl_resp_video != NULL) {
        stdl_resp_video->st_mode(h);
    }
    return mode_set(&stdl_screen);
}

STDL_Surface *STDL_GetVideoSurface(void)
{
    if (stdl_resp_screen != NULL) {
        return stdl_resp_screen;
    }
    return stdl.video_set ? &stdl_screen : NULL;
}

void STDL_WaitVBL(void)
{
    uint32_t fc = STDL_FRCLOCK;
    while (STDL_FRCLOCK == fc)
        ;
}

int (*stdl_ovsc_flip)(void);

void STDL_Flip(void)
{
    /* While a border is open, overscan.c owns the video base and
     * flips between its own two tall pages; Setscreen here would be
     * a second owner of the same register. */
    if (stdl_ovsc_flip != NULL && stdl_ovsc_flip()) {
        return;
    }
    if (stdl_resp_screen != NULL) {
        stdl_resp_video->flip();
        return;
    }
    if (stdl.triplebuf) {
        /*
         * The page drawn is asked for and the next frame starts at
         * once, in the third page: the one asked for two flips ago,
         * on the screen until the last request was taken - at the
         * VBL after it, as the double-buffered flip assumes. So the
         * wait is for that request, before this one: in a frame
         * longer than a VBL it is past and this never waits, and a
         * program drawing faster than the display waits for it, as
         * it would double-buffered, rather than drawing frames that
         * a later request replaces before they are shown.
         */
        while (STDL_FRCLOCK == stdl.asked) {
        }
        Setscreen((void *)-1L, stdl.page[stdl.backpage], -1);
        stdl.asked = STDL_FRCLOCK;
        stdl.backpage = stdl.backpage == 2 ? 0 : stdl.backpage + 1;
        stdl_screen.pixels = stdl.page[stdl.backpage];
    } else if (stdl.doublebuf) {
        Setscreen((void *)-1L, stdl.page[stdl.backpage], -1);
        STDL_WaitVBL();
        stdl.backpage ^= 1;
        stdl_screen.pixels = stdl.page[stdl.backpage];
    } else {
        STDL_WaitVBL();
    }
}

void stdl_page0_shown(void)
{
    stdl.asked = STDL_FRCLOCK;
    if (stdl.doublebuf && stdl.backpage == 0) {
        stdl.backpage = 1;
        stdl_screen.pixels = stdl.page[1];
    }
}

void STDL_UpdateRects(int n, STDL_Rect *rects)
{
    /* single-buffered rendering goes straight to screen RAM; a
     * responsive screen hears what a program drew itself */
    if (stdl_resp_screen != NULL) {
        stdl_resp_video->update(n, rects);
    }
}
