/*
 * STDL - Planar Display Library for Atari ST
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * Internal shared state. The whole library runs in supervisor mode
 * (entered in STDL_Init) for direct access to the 200Hz counter,
 * palette registers and the blitter without trap overhead.
 */

#ifndef STDL_INTERNAL_H
#define STDL_INTERNAL_H

#include <stddef.h>
#include <string.h>             /* stdl_be_words */
#include <stdl/stdl.h>

/* A C symbol's name inside inline assembler, as a string: with a.out's
 * leading underscore (gcc 4.6's m68k-atari-mint), without it in ELF
 * (gcc 13's m68k-atari-mintelf), from the compiler's own prefix, so
 * one source assembles for both. STDL_ASM_SYM(stdl_x) is "_stdl_x"
 * there and "stdl_x" here. */
#define STDL_STR_(x)        #x
#define STDL_STR(x)         STDL_STR_(x)
#define STDL_ASM_SYM(name)  STDL_STR(__USER_LABEL_PREFIX__) #name

#ifdef __m68k__
#define STDL_HZ200      (*(volatile uint32_t *)0x4BAUL)
#define STDL_FRCLOCK    (*(volatile uint32_t *)0x466UL)
#define STDL_HWPAL      ((volatile uint16_t *)0xFFFF8240UL)
/* a TT's 256 colour registers (0x0RGB), and a Falcon's VIDEL ones
 * (6 bits a channel, R and G in the upper word, B in the low byte) */
#define STDL_TTPAL      ((volatile uint16_t *)0xFFFF8400UL)
#define STDL_FALCONPAL  ((volatile uint32_t *)0xFFFF9800UL)
/* TOS vertical-blank queue: nvbls entries at *_vblqueue, each either
 * NULL or a routine the VBL interrupt calls. Shared by the YM sound
 * tick (ym.c) and the public callback API (vbl.c). */
#define STDL_NVBLS      (*(volatile uint16_t *)0x454UL)
#define STDL_VBLQUEUE   (*(void (***)(void))0x456UL)
/* Video address counter, three bytes of a 24-bit address. During the
 * vertical blank it holds the base the next frame will fetch, which
 * is how overscan.c places its flicks and how hwscroll.c knows a
 * base has been latched. Read it inside a line's fetch or in the
 * blanking - AGENTS.md records that Hatari parks it at the line end
 * at 16MHz, so a mid-line read is not trustworthy there. */
/* Video base, the address the Shifter starts each frame from. The
 * high two bytes exist on every ST; the low byte is STE-only, so a
 * base that must work on both is 256-byte aligned and only the two
 * are written. The Shifter latches this about three lines before
 * the VBL, so a write has until then to land for the next frame. */
#define STDL_VB_HI      (*(volatile uint8_t *)0xFFFF8201UL)
#define STDL_VB_MID     (*(volatile uint8_t *)0xFFFF8203UL)
#define STDL_VC_HI      (*(volatile uint8_t *)0xFFFF8205UL)
#define STDL_VC_MID     (*(volatile uint8_t *)0xFFFF8207UL)
#define STDL_VC_LO      (*(volatile uint8_t *)0xFFFF8209UL)
/* YM2149: write a register number to SELECT, then its value to
 * DATA; reading SELECT returns the selected register's contents
 * (READBACK), which is how the mixer's port-direction bits are
 * preserved. CONTERM is TOS's console-attributes byte, bit 0 the
 * key click that would otherwise fight over the chip. */
#define STDL_YM_SELECT  (*(volatile uint8_t *)0xFFFF8800UL)
#define STDL_YM_DATA    (*(volatile uint8_t *)0xFFFF8802UL)
/* const: read-only by construction, because this names the select
 * port here and the data register on the host - an assignment
 * through it would pass the host tests and select a stray register
 * on the chip. */
#define STDL_YM_READBACK (*(const volatile uint8_t *)0xFFFF8800UL)
/* Port A (register 14), whose bit 6 is a TT's internal speaker: read
 * and written through stdl_ym_porta alone, each with its own select,
 * and nowhere else in the library (AGENTS.md) */
#define STDL_YM_PORTA_READ()   (STDL_YM_SELECT = 14, STDL_YM_READBACK)
#define STDL_YM_PORTA_WRITE(v) \
    do { STDL_YM_SELECT = 14; STDL_YM_DATA = (uint8_t)(v); } while (0)
#define STDL_CONTERM    (*(volatile uint8_t *)0x484UL)
#else
/* host-test builds: the "registers" are plain memory provided by
 * tests/host/stubs.c, so every module compiles natively */
extern volatile uint32_t stdl_host_clock;
extern volatile uint16_t stdl_host_hwpal[16];
extern volatile uint16_t stdl_host_nvbls;
extern void (**stdl_host_vblqueue)(void);
extern volatile uint8_t stdl_host_vidcnt[3];
#define STDL_HZ200      stdl_host_clock
/* one clock for both, but for a suite that moves the VBL apart from
 * the 200Hz clock (test_joystick, for the pump's beat) */
#ifdef STDL_HOST_FRCLOCK
extern volatile uint32_t stdl_host_frclock;
#define STDL_FRCLOCK    stdl_host_frclock
#else
#define STDL_FRCLOCK    stdl_host_clock
#endif
#define STDL_HWPAL      stdl_host_hwpal
#define STDL_NVBLS      stdl_host_nvbls
#define STDL_VBLQUEUE   stdl_host_vblqueue
extern volatile uint8_t stdl_host_vidbase[2];
#define STDL_VB_HI      stdl_host_vidbase[0]
#define STDL_VB_MID     stdl_host_vidbase[1]
#define STDL_VC_HI      stdl_host_vidcnt[0]
#define STDL_VC_MID     stdl_host_vidcnt[1]
#define STDL_VC_LO      stdl_host_vidcnt[2]
/* the YM as a register file: SELECT is the index, DATA the selected
 * entry, so a test reads the chip state straight out of the array */
/* the MFP's registers by offset from $FFFFFA00, and two vectors */
extern volatile uint8_t stdl_host_mfp[0x30];
extern volatile uint32_t stdl_host_vec_tb, stdl_host_vec_tc;
extern volatile uint32_t stdl_host_vec_vbl;
/* Timer B events in a TT's frame, as raster.c would count them */
extern uint16_t stdl_host_tt_events;
extern volatile uint8_t stdl_host_ym_sel;
extern volatile uint8_t stdl_host_ym[16];
extern volatile uint8_t stdl_host_conterm;
/* Writes go through stdl_host_ym_at, which fails the test if the
 * selected register is 14 or 15: those are the chip's port pins,
 * which on an ST drive floppy select, and the register numbers in
 * sfx.c and music.c are computed (2*v, 8+v) rather than literal.
 * A host test is the only place that can be caught. */
unsigned stdl_host_ym_at(unsigned sel);
#define STDL_YM_SELECT  stdl_host_ym_sel
#define STDL_YM_DATA    stdl_host_ym[stdl_host_ym_at(stdl_host_ym_sel)]
#define STDL_YM_READBACK \
    ((const volatile uint8_t *)stdl_host_ym)[stdl_host_ym_sel & 15]
/* Port A is a byte of its own here, so that the guard above stays on
 * every other write; its select is the chip's, so a DATA write after
 * it without a select of its own fails the guard */
extern volatile uint8_t stdl_host_ym_porta;
#define STDL_YM_PORTA_READ()   (stdl_host_ym_sel = 14, stdl_host_ym_porta)
#define STDL_YM_PORTA_WRITE(v) \
    do { stdl_host_ym_sel = 14; stdl_host_ym_porta = (uint8_t)(v); } while (0)
#define STDL_CONTERM    stdl_host_conterm
#endif

/*
 * Byte offset of a half-group inside a plane (or mask) word: on the
 * 68000 pixels 0-7 are the word's most significant byte, i.e. byte
 * 0. Host-test builds on a little-endian machine see the two bytes
 * the other way round; the pixel layout itself is unchanged.
 * half is 0 for pixels 0-7 of the group, 1 for pixels 8-15.
 */
#if defined(__m68k__) || (defined(__BYTE_ORDER__) \
                          && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__)
#define STDL_WORD_BYTE(half) (half)
#else
#define STDL_WORD_BYTE(half) (1 - (half))
#endif

/*
 * Pack two adjacent plane words into one long so that `first` lands
 * at the lower address - i.e. what a single long store writes on the
 * 68000. Host-test builds may be little-endian, where the halves
 * have to be swapped to produce the same bytes.
 */
#if defined(__m68k__) || (defined(__BYTE_ORDER__) \
                          && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__)
#define STDL_PACK2(first, second) \
    (((uint32_t)(first) << 16) | (uint32_t)(second))
#else
#define STDL_PACK2(first, second) \
    (((uint32_t)(second) << 16) | (uint32_t)(first))
#endif

/*
 * A long in plane memory: at an even address that need not be a
 * multiple of four - a group of a surface borrowed through
 * STDL_CreateSurfaceFrom, which promises words. A 68000 takes a long
 * at any even address, and its ABI already aligns uint32_t to two,
 * so on the target this is uint32_t exactly. On the host it tells the
 * tests' alignment sanitizer the 68000's rule rather than the host's:
 * an odd address still fails, a word-aligned one is fine. Every
 * plane-pair access in C goes through it.
 */
typedef uint32_t stdl_wlong __attribute__((aligned(2)));

/*
 * Plane budget (planes.c): the number of low bitplanes the drawing
 * paths maintain. 4 is the default and means "all of them" - the
 * behaviour of every build before the budget existed. A lower value
 * is the program's promise that no colour index >= 2^stdl_planes is
 * drawn, so planes stdl_planes..3 are zero everywhere and writing
 * them is a no-op that can be skipped.
 *
 * gcc 4.6 does not unswitch loops, so a runtime plane count in an
 * inner loop would cost more than it saves. Hot paths put the loop
 * body in an STDL_PLANE_INLINE helper taking a `const int np` and
 * call it through STDL_PLANE_DISPATCH, placed outside every loop;
 * each instantiation then unrolls with np as a constant.
 *
 * A budget only ever licenses skipping a write, never forces one,
 * so a path may still write a high plane when the value it would
 * write is provably zero (whole-block clears use memset for that).
 * That is also why there are two instantiations and not four: a
 * budget is rounded UP to the nearest one (1 -> 2, 3 -> 4), which
 * maintains a plane the caller promised never to use - and that
 * plane is zero everywhere, so every word written to it is a zero
 * on top of a zero. Four instantiations cost 12K of text in every
 * linked program, unreachable in the default-budget case; on a
 * 512K-1M machine that is the difference between a port fitting
 * and not (it broke FreeNukum at 1M). Two cost half as much and
 * leave the two budgets ports actually use - 4 and 2 - unrolled.
 */
extern int stdl_planes;
void stdl_planes_clear_screens(void);
void stdl_planes_normalise(uint8_t *base, int stride, int h);

/* colour indices are effectively masked to the budget: the XOR ops
 * use this directly (a plane whose colour bit is clear is never
 * touched), the rest get it for free by not writing high planes */
#define STDL_COL_MASK ((uint8_t)((1u << stdl_planes) - 1u))

#define STDL_PLANE_INLINE \
    static __inline__ __attribute__((always_inline))

/*
 * The two composition flags as a compile-time class, the same trick
 * the plane count already gets: inside the loops they stop being
 * values tested per group per row and become constants the compiler
 * folds away, freeing the registers that held them. Four classes
 * times two plane classes is eight instances of a row loop, which
 * is most of why PIXEL_MAX is where it is - measured at 6548 bytes
 * for 13-19% on masked blits.
 */
#define STDL_FLAG_DISPATCH(fl, BODY) \
    do {                                                        \
        if (((fl) & (STDL_BLIT_UNDER | STDL_BLIT_MARK)) == 0) { \
            BODY(0u);                                           \
        } else if (((fl) & STDL_BLIT_MARK) == 0) {              \
            BODY(STDL_BLIT_UNDER);                              \
        } else if (((fl) & STDL_BLIT_UNDER) == 0) {             \
            BODY(STDL_BLIT_MARK);                               \
        } else {                                                \
            BODY(STDL_BLIT_UNDER | STDL_BLIT_MARK);             \
        }                                                       \
    } while (0)

#define STDL_PLANE_DISPATCH(np, BODY) \
    do {                              \
        if ((np) <= 2) { BODY(2); }   \
        else { BODY(4); }             \
    } while (0)

/*
 * Store / merge the low np plane words of one group. The words are
 * passed as scalars, not an array: an array parameter escapes and
 * gcc 4.6 then reloads it after every store to the destination.
 */
STDL_PLANE_INLINE void stdl_put_planes(uint16_t *grp,
    uint16_t w0, uint16_t w1, uint16_t w2, uint16_t w3, const int np)
{
    grp[0] = w0;
    if (np > 1) grp[1] = w1;
    if (np > 2) grp[2] = w2;
    if (np > 3) grp[3] = w3;
}

/* grp = (grp & ~m) | (w & m), low np planes only */
STDL_PLANE_INLINE void stdl_merge_planes(uint16_t *grp, uint16_t m,
    uint16_t w0, uint16_t w1, uint16_t w2, uint16_t w3, const int np)
{
    uint16_t keep = (uint16_t)~m;

    grp[0] = (uint16_t)((grp[0] & keep) | (w0 & m));
    if (np > 1) grp[1] = (uint16_t)((grp[1] & keep) | (w1 & m));
    if (np > 2) grp[2] = (uint16_t)((grp[2] & keep) | (w2 & m));
    if (np > 3) grp[3] = (uint16_t)((grp[3] & keep) | (w3 & m));
}

#define STDL_SCREEN_W       320
#define STDL_SCREEN_H       200
#define STDL_SCREEN_PLANES  4
#define STDL_SCREEN_STRIDE  160
#define STDL_SCREEN_BYTES   32000

typedef struct {
    int              initialised;
    int              video_set;
    STDL_MachineInfo mach;

    /* who owns the sound DMA (see STDL_DMA_*): the ring device, a
     * one-shot/looping sample, and the voice mixer are mutually
     * exclusive users of the one channel */
    uint8_t          dma_owner;

    /* screen pages: page[0] = TOS screen, page[1] and page[2] (with
     * STDL_TRIPLEBUF) allocated */
    uint8_t         *page[3];
    void            *page1_alloc, *page2_alloc;
    int              backpage;    /* page currently drawn into */
    int              doublebuf;
    int              triplebuf;
    uint32_t         asked;       /* FRCLOCK at the last page request */

    /* state saved for restore on quit */
    long             old_ssp;
    int              old_rez;
    uint16_t         old_palette[16];
    int              old_cpuspeed;
    int              old_sync;    /* -1 until we change the rate  */
    /* a Falcon's desktop, in a VIDEL mode a Getrez() cannot say: its
     * VsetMode word and the VIDEL's 256 colours, allocated on a
     * Falcon only (old_palette holds the 16 ST ones). A TT's 256
     * colour registers go in the same 1K, a word apiece */
    int              old_vmode;
    uint32_t        *old_vpal;

    /* logical palette for the screen */
    STDL_Colour      colours[16];

    /* PHYSTOP at STDL_Init: the top of ST RAM, the only memory the
     * BLiTTER (and the Shifter, and the sound DMA) can reach */
    uintptr_t        stram_top;
    /* whether the machine has alt-RAM at all; without it nothing a
     * program allocates can be out of the BLiTTER's reach */
    uint8_t          altram;
    /* a TT's port A bit 6 (its speaker, set = off) as STDL_Init found
     * it, for the way out; -1 on anything else. Last, so that no other
     * field moves. */
    int16_t          old_ttspk;
} stdl_state_t;

extern stdl_state_t stdl;

/* the default palette: colour 0 black, 15 white, the rest the ST
 * desktop-ish spread; ports normally set their own right away. Inline
 * in its two callers (video.c, responsive.c): as a function, the call
 * let gcc copy the rest of STDL_SetVideoMode onto an error path, 212
 * bytes more in every program */
static __inline__ void stdl_default_colours(void)
{
    int i;

    for (i = 0; i < 16; i++) {
        stdl.colours[i].r = (uint8_t)((i & 1) ? 0xAA : 0) + ((i & 8) ? 0x55 : 0);
        stdl.colours[i].g = (uint8_t)((i & 2) ? 0xAA : 0) + ((i & 8) ? 0x55 : 0);
        stdl.colours[i].b = (uint8_t)((i & 4) ? 0xAA : 0) + ((i & 8) ? 0x55 : 0);
    }
    stdl.colours[0].r = stdl.colours[0].g = stdl.colours[0].b = 0;
    stdl.colours[15].r = stdl.colours[15].g = stdl.colours[15].b = 255;
}
extern STDL_Surface stdl_screen;

void stdl_palette_apply_hw(void);       /* program all 16 registers  */
void stdl_events_install(void);
void stdl_banner(void);                 /* banner.c: STDL_Init's line */
void stdl_events_remove(void);
void stdl_time_init(void);
STDL_Sprite *stdl_sprite_preshift(STDL_Sprite *spr);

/* cooperative service hooks, run from the event pump (and the
 * compat SDL_Delay): audio ring refill and software cursor motion.
 * Defined in event.c, installed by ring.c / cursor.c so programs
 * that use neither don't link them. */
extern void (*stdl_audio_hook)(void);
extern void (*stdl_cursor_hook)(int x, int y);

/* shutdown hooks run before leaving supervisor mode: stop DMA
 * playback, remove the music VBL slot and drop public VBL callbacks
 * even when the program exits without closing them. They run from
 * the GEMDOS terminate vector too, so they may only touch hardware
 * and vectors - no GEMDOS calls, no heap. Defined in video.c. */
extern void (*stdl_shutdown_audio)(void);
extern void (*stdl_shutdown_music)(void);
extern void (*stdl_shutdown_vbl)(void);
extern void (*stdl_shutdown_console)(void);
extern void (*stdl_shutdown_overscan)(void);
/* TOS's console off the screen (STDL_UseConsole, console.c): video.c
 * calls this at the end of each mode set that worked, where the
 * program asked. On the host the vectors are an array, and the
 * routines two numbers no TOS has */
extern void (*stdl_console_set)(void);
#ifndef __m68k__
extern uint32_t stdl_host_xconout[8];
#define STDL_HOST_CON_DROP2 0xC0DE0002UL
#define STDL_HOST_CON_DROP5 0xC0DE0005UL
#endif
/* a Falcon's sound crossbar, put back as the program found it (audio.c
 * routes the DMA to the DAC on its first start): registers and the
 * XBIOS only, as the others */
extern void (*stdl_shutdown_route)(void);
/* an OPL device found through the SBLA cookie (opl.c), closed so its
 * DMA stops: its calls touch only RAM and the chip, as these must */
extern void (*stdl_shutdown_opl)(void);

/* Sync rate. Bit 1 of $FFFF820A: 2 = 50Hz, 0 = 60Hz (bit 0 is the
 * mono rate and is not ours to touch in low resolution).
 *   stdl_vbl_hz    the rate actually in effect, 50 or 60, which is
 *                  the VBL rate everything timed off the VBL has
 *                  to divide by - see music.c.
 *   stdl_sync_want the register value the application asked for,
 *                  or -1 if it never asked. Overscan owns the
 *                  register while a border is open (its tricks are
 *                  PAL-timed), so a request made then is recorded
 *                  and applied on the final close. */
#ifdef __m68k__
#define STDL_SYNC_REG (*(volatile uint8_t *)0xFFFF820AUL)
#else
extern volatile uint8_t stdl_host_sync_reg;
#define STDL_SYNC_REG stdl_host_sync_reg
#endif

/* _MCH 0x00020000. A TT runs ST Low as an ST does, line-doubled on its
 * monitor, but keeps its desktop in modes and colours of its own, has
 * no BLiTTER and no STE scrolling, and its display rate is not the
 * sync register's. */
static __inline__ int stdl_is_tt(void)
{
    return (stdl.mach.mch_cookie >> 16) == 2;
}

/* _MCH 0x00030000. The Falcon runs ST programs as an STE does, but
 * keeps its desktop in VIDEL modes a Getrez() cannot describe, and
 * its DMA has no 6258Hz. */
static __inline__ int stdl_is_falcon(void)
{
    return (stdl.mach.mch_cookie >> 16) == 3;
}

/* The rate the display is running at now, from the register: what
 * TOS set at boot is the machine's region, and an NTSC machine (or
 * one switched before the program ran) starts at 60. Assuming 50
 * ran every VBL-counted sequencer 20% fast there. TT and Falcon video
 * does not run from this register: their rate is measured instead
 * (stdl_measure_vbl), and this keeps whatever that last found. */
extern uint8_t stdl_vbl_hz;
static __inline__ uint8_t stdl_sync_hz(void)
{
    if (stdl.mach.mch_cookie >= 0x00020000UL) {
        return stdl_vbl_hz;
    }
    return (STDL_SYNC_REG & 2) ? 50 : 60;
}
uint8_t stdl_measure_vbl(void);
#ifdef __m68k__
/* The 200Hz clock with the count inside its tick, 38,400 a second:
 * TOS runs Timer C at a prescale of 64 (TCDCR's bits 4-6 at 5), and it
 * counts 192 down to 1 a tick. STDL_GetHz38400 (hz38400.c, an object of
 * its own for the programs that profile) and the rate's measurement
 * read it here. */
#define STDL_MFP_TCDCR  (*(volatile uint8_t *)0xFFFFFA1DUL)
#define STDL_MFP_TCDR   (*(volatile uint8_t *)0xFFFFFA23UL)
static __inline__ uint32_t stdl_hz38400(void)
{
    uint32_t t;
    uint8_t c;

    /* read again if the tick moved on between the two reads */
    do {
        t = STDL_HZ200;
        c = STDL_MFP_TCDR;
    } while (t != STDL_HZ200);
    return (t << 7) + (t << 6) + (uint32_t)(192 - c);
}
#endif
/*
 * Memory the hardware has to reach, which is not the same as memory
 * the CPU can reach. The Shifter and the sound DMA see ST RAM only;
 * alt-RAM (TT RAM, and whatever an accelerator adds) is invisible to
 * both. A program linked with the ALTALLOC flag - which is the
 * toolchain default - gets alt-RAM back from malloc whenever a
 * machine has any, so every buffer a video base or a DMA pointer is
 * aimed at has to be allocated through here instead.
 *
 * Getting it wrong is silent and horrible: a screen page in alt-RAM
 * displays whatever happens to sit at the aliased ST RAM address, so
 * the machine shows garbage with no error at all. Reported from an
 * accelerated STF and an STE, both with alt-RAM enabled, and
 * confirmed by the same binary working with the border closed -
 * where the page comes from Physbase() and is therefore ST RAM by
 * construction.
 *
 * Returns NULL rather than falling back to alt-RAM. A caller that
 * cannot have ST RAM must fail loudly; a tester who sees a garbled
 * screen has no way to know what went wrong, where an open that
 * refuses with a message says it in one line.
 */
#ifdef __m68k__
void *stdl_stram_alloc(uint32_t bytes);
void  stdl_stram_free(void *p);
/* whether a block the hardware must read is somewhere it can. For
 * buffers the caller allocated: STDL_PlaySample points the DMA
 * straight at one, and a port that loaded it with plain malloc on
 * an alt-RAM machine would otherwise get silence or noise with no
 * error at all. */
int   stdl_is_stram(const void *p, uint32_t bytes);
#else
#include <stdlib.h>
/* host tests: blocks still to be had before one fails, or < 0 for no
 * end (tests/host/stubs.c) */
extern int stdl_host_stram_left;
static __inline__ void *stdl_stram_alloc(uint32_t bytes)
{
    if (stdl_host_stram_left == 0) {
        return NULL;
    }
    if (stdl_host_stram_left > 0) {
        stdl_host_stram_left--;
    }
    return malloc((size_t)bytes);   /* no such distinction on a host */
}
static __inline__ void stdl_stram_free(void *p)
{
    free(p);
}
static __inline__ int stdl_is_stram(const void *p, uint32_t bytes)
{
    (void)p; (void)bytes;
    return 1;               /* no such distinction on a host */
}
#endif

/* One command byte to the keyboard ACIA, and whether the IKBD
 * should be reporting the mouse. event.c owns both; src/mouse.c
 * holds the public call that sets the second. */
void stdl_ikbd_send(uint8_t b);

/* dirty.c's lists, one a page (STDL_DirtyRestore) and one more after
 * them that STDL_DirtyBackground (dirtybg.c) fills for pages not yet
 * seen; stdl_dirty_claimed, set by dirtybg.c, is told when a list is
 * claimed for a new page so it can be given those changes */
typedef struct {
    const uint8_t *key;         /* the page's pixels; NULL = unclaimed */
    STDL_Rect *rects;
    int n;
    int overflowed;             /* full restore instead of the list  */
} stdl_dirty_list_t;
#define STDL_DIRTY_LISTS 3
extern stdl_dirty_list_t stdl_dirty_lists[STDL_DIRTY_LISTS + 1];
extern int stdl_dirty_max;
extern void (*stdl_dirty_claimed)(int list);
extern uint8_t stdl_mouse_on;

/*
 * More than one joystick (STDL_SetNumJoysticks, src/joysticks.c). The
 * count and the one pointer are event.c's, so a program that never
 * asks has one joystick, as it always had, and links none of that
 * code: joystick 0 - the joystick port and pad 0 - stays event.c's
 * own, and the readers (STDL_GetJoystickState and the rest) reach
 * joysticks 1-5 through the pointer, which is set whenever the count
 * is above one. Whether the pads are kept apart from the ports
 * (STDL_UseJoystickMerge, src/joymerge.c) is joystick 0's pad slot,
 * -1 apart (stdl_pad0, stdl_xpad.h).
 */
extern uint8_t stdl_joy_count;      /* 1 to STDL_MAX_JOYSTICKS */
extern int stdl_events_installed;   /* the keyboard is the library's */
extern uint8_t stdl_joy_devices;    /* device events asked for       */

/*
 * Tell the IKBD what the mouse port is, from the one place: a
 * joystick when there are two or more ($12 mouse off, $14 joystick
 * reporting), otherwise a mouse ($08), off again ($12) if the program
 * said so (STDL_EnableMouse). The install, STDL_EnableMouse and a
 * change of count call it while the library has the keyboard. event.c.
 */
void stdl_ikbd_mode(void);

/* A joystick event (event.c): an axis's value, a button's
 * STDL_PRESSED or STDL_RELEASED, a hat's bits. */
void stdl_joy_event(uint8_t type, int which, int index, int value);

/* STDL_JOYDEVICEADDED or REMOVED for joystick `which`, where the
 * program asked for them (stdl_joy_devices). event.c. */
void stdl_joy_device(uint8_t type, int which);

/* Joystick 0 as its pad record reads now: its events and keys.
 * event.c, for the pump and the merge setting. */
void stdl_pad0_report(uint32_t now);

/* How many more events the queue takes now, where that matters
 * (event.c): a pad is read only when there is room for all it could
 * say (STDL_XPAD_EVENTS), so a program taking its events loses none.
 * The whole queue for a program that pumps without taking. */
int stdl_event_room(void);

/* Joysticks 1-5 as the pump last reported them: the state byte and
 * axes 0 and 1, which merge a port with a pad and so are not the
 * pad's own reading. The SDL 1.2 shim reads the axes. */
typedef struct {
    uint8_t  state;     /* the classic five, IKBD shape: port | pad   */
    uint8_t  spare;
    int16_t  axis[2];   /* SDL's axes 0 and 1                         */
} stdl_joy_t;

struct stdl_pad;        /* stdl_xpad.h */

typedef struct {
    /* the mouse port's byte, from a $FE or a $FD packet */
    void (*port0)(uint8_t state);
    /* once a pump, ahead of the IKBD's packets: joysticks 1-5's pads,
     * and their rumble's end */
    void (*poll)(uint32_t now);
    /* every exit, the terminate path's included: joysticks 1-5's
     * rumble off. Memory writes only. */
    void (*stop)(void);
    /* STDL_JoystickInputHeld for joysticks 1-5 (`what` an
     * STDL_JOYSTICK_ input, 0 for one out of range), or with
     * STDL_JOYN_STATE and STDL_JOYN_PAD STDL_GetJoystickState and
     * STDL_HasPad: one entry for the three, so event.c carries one
     * call */
    int (*read)(int which, int what);
    /* the joysticks again after the merge setting changed
     * (STDL_UseJoystickMerge, src/joymerge.c); returns the count */
    int (*remap)(void);
    struct stdl_pad *pads;  /* [STDL_MAX_JOYSTICKS]; [0] is unused:
                               joystick 0's is stdl_pad0            */
    stdl_joy_t *joy;        /* [STDL_MAX_JOYSTICKS]; [0] is unused     */
} stdl_joyn_ops;
#define STDL_JOYN_STATE (-1)
#define STDL_JOYN_PAD   (-2)
extern const stdl_joyn_ops *stdl_joyn;

extern int     stdl_sync_want;
extern void (*stdl_shutdown_hwscroll)(void);
extern void (*stdl_shutdown_rasters)(void);
extern void (*stdl_shutdown_split)(void);

/* Timer B has one user at a time: an open border (overscan.c), the
 * raster service (raster.c) or a split (split.c). Each refuses to
 * start while another holds it. Defined in video.c (always linked), so
 * none of the objects pulls in another. */
#define STDL_TB_BORDER  1
#define STDL_TB_RASTERS 2
#define STDL_TB_SPLIT   3
extern uint8_t stdl_timerb_owner;

/* Mega STE speed/cache control: the register, the requested mode
 * (see STDL_UseMegaSteSpeedup) and the read-modify-write that
 * applies it. video.c owns them because STDL_Init sets the speed;
 * src/cpuspeed.c holds the public call. */
#ifdef __m68k__
#define STDL_MSTE_CTL (*(volatile uint8_t *)0xFFFF8E21UL)
#else
extern volatile uint8_t stdl_host_mste_ctl;
#define STDL_MSTE_CTL stdl_host_mste_ctl
#endif
/* Set by overscan.c while a border is open: STDL_Flip routes the
 * page flip through the module that owns the video base, instead of
 * Setscreen, which would fight it. Returns non-zero if it handled
 * the flip. */
extern int (*stdl_ovsc_flip)(void);

extern int stdl_megaste_mode;
void stdl_megaste_apply(int mode);

/* A TT's internal speaker as asked (STDL_UseTTSpeaker): 0, off, is
 * the default, which STDL_Init applies; video.c's, as the Mega STE's
 * mode is, and ttspeaker.c holds the public call. */
extern uint8_t stdl_ttspk_on;

/* while set, blitter.c asks this before starting an operation of
 * nlines lines costing cpl bus cycles each: the answer is how many
 * of them may run now in hog mode - all of them, or the ones that
 * end before the next border ISR window, or none, in which case the
 * driver runs the operation in shared mode. The policy may wait
 * for a window to pass before answering; the driver splits the
 * operation and asks again for the rest. The overscan border
 * tricks need Timer A/B interrupts taken inside a scanline window,
 * and a hog blit stalls the CPU past it. Set and cleared by
 * overscan.c; defined in video.c (always linked). */
extern uint16_t (*stdl_blit_policy)(uint16_t nlines, uint32_t cpl);

/* while set, stdl_palette_apply_hw routes through this instead of
 * writing the registers - palstage.c stages writes into the
 * vertical blanking with it. Defined in video.c (always linked). */
extern void (*stdl_pal_apply_hook)(void);

/* every word written to an ST colour register is handed to this as
 * well, while it is set: a responsive screen on a TT or a Falcon
 * (responsive.c), whose own registers are the ones shown, sets it, so
 * the staged writes, STDL_SetColour and the SDL shim reach them too.
 * Defined in video.c. */
extern void (*stdl_pal_write)(int index, uint16_t word);

/*
 * Hide a pointer's provenance from the optimiser.
 *
 * gcc knows malloc returns memory aligned to MALLOC_ABI_ALIGNMENT,
 * which is 4 on m68k-atari-mint, so it can prove a block is long
 * aligned, fold the rounding up to a long to a constant zero and
 * drop the arithmetic entirely. mintlib's malloc does not honour
 * that at run time - it hands back word-aligned blocks, which is
 * the one case the adjustment exists for. So the compiler assumes
 * away precisely the situation being guarded against, and the
 * result compiles to `clrb` with no and-with-3 anywhere in the
 * function. Verified by disassembly, not by reading the source,
 * because the source looks right either way.
 */
static __inline__ void *stdl_launder(void *p)
{
    __asm__("" : "+g"(p));
    return p;
}

/* an ST/STE register word (STDL_HWColour's rotated nibbles) as RGB888 */
static __inline__ void stdl_hw_to_rgb(uint16_t hw, STDL_Colour *c)
{
    int i;
    uint8_t v[3];

    for (i = 0; i < 3; i++) {
        uint8_t n = (uint8_t)((hw >> (8 - i * 4)) & 0x0F);
        v[i] = (uint8_t)((((n & 7) << 1) | ((n >> 3) & 1)) * 17);
    }
    c->r = v[0];
    c->g = v[1];
    c->b = v[2];
    c->unused = 0;
}

/* while staging, one register's raw word into the staged set (1), or
 * 0 to write it now: SDL_SetPalette(SDL_PHYSPAL), which sets the
 * registers without the logical palette. Defined in video.c. */
extern int (*stdl_pal_raw_hook)(int index, uint16_t word);

/* palette staging's users (palstage.c): it runs while either holds
 * its bit. on returns -1 when no VBL slot is free, and writes then
 * stay immediate. */
#define STDL_PAL_STAGE_USER   1     /* STDL_StagePalette             */
#define STDL_PAL_STAGE_BORDER 2     /* an open border (overscan.c)   */
#define STDL_PAL_STAGE_SPLIT  4     /* an open split (split.c)       */
int  stdl_pal_stage_on(int who);
void stdl_pal_stage_off(int who);
/* while staging runs, the sixteen words its blank-time writes last
 * put in the registers, all sixteen: a split's VBL writes them back
 * over the lower colours each frame (palstage.c) */
extern uint16_t stdl_pal_shown[16];

/* staging's blank-time write (palstage.c's flush) while it runs, for
 * the voices' VBL to call before it mixes: their slot can come first
 * in TOS's queue, and the mixing takes the beam into the picture. And
 * what the flush writes besides the sixteen: an 8-plane screen's
 * staged colours (responsive.c, which clears it at its shutdown). Both
 * defined in video.c; a release leaves them, as stdl_pal_apply_hook
 * says whether staging runs. */
extern void (*stdl_pal_vbl)(void);
extern void (*stdl_pal_flush8)(void);

/* brief interrupt masking (supervisor mode) for state shared with
 * interrupt context; no-ops when built for host-side unit tests */
#ifdef __m68k__
static __inline__ uint16_t stdl_int_off(void)
{
    uint16_t sr;
    __asm__ volatile("move.w %%sr,%0\n\tori.w #0x0700,%%sr"
                     : "=d"(sr) :: "memory");
    return sr;
}

static __inline__ void stdl_int_restore(uint16_t sr)
{
    __asm__ volatile("move.w %0,%%sr" :: "d"(sr) : "memory");
}
#else
static __inline__ uint16_t stdl_int_off(void) { return 0; }
static __inline__ void stdl_int_restore(uint16_t sr) { (void)sr; }
#endif

/*
 * A TT's internal speaker is bit 6 of the YM's port A, and setting it
 * turns the speaker off; TOS leaves it clear, the speaker on. That
 * polarity was taken on a real TT: a cartridge program that had it the
 * other way round started with the speaker on. Hatari has no speaker,
 * so only the machine can say. The other bits of port A are the
 * floppy selects, RTS and DTR and the printer strobe among them, so
 * bit 6 alone is changed, read-modify-write with interrupts masked
 * from the select to the write: TOS deselects its drives from the VBL
 * the same way, and Timer C plays Dosound on the same chip.
 *
 * stdl_ym_porta returns port A as it was, after putting bit (0 or
 * STDL_TTSPK_OFF) into bit 6, or nothing with STDL_PORTA_ASK. The
 * latch is left on register 8, not port A: code that writes DATA
 * without a select of its own, as a sample replay latching a volume
 * may, then moves a volume and not the floppy selects. Inline here
 * for video.c and ttspeaker.c, and for the host test, which has no
 * video.c.
 */
#define STDL_TTSPK_OFF 0x40u
#define STDL_PORTA_ASK 0xFFu

static __inline__ uint8_t stdl_ym_porta(uint8_t bit)
{
    const uint16_t sr = stdl_int_off();
    const uint8_t a = STDL_YM_PORTA_READ();

    if (bit != STDL_PORTA_ASK) {
        STDL_YM_PORTA_WRITE((a & ~STDL_TTSPK_OFF) | bit);
    }
    STDL_YM_SELECT = 8;
    stdl_int_restore(sr);
    return a;
}

/* STDL_Init's, once the machine is known: a TT's speaker as asked,
 * and bit 6 as it was returned for the way out; -1 elsewhere. The bit
 * is worked out, not chosen: given ?: gcc 4.6 copied the masked
 * section into both arms, 60 bytes more in every program. */
static __inline__ int16_t stdl_ttspk_apply(void)
{
    if (!stdl.mach.is_tt) {
        return -1;
    }
    return (int16_t)(stdl_ym_porta((uint8_t)((stdl_ttspk_on ^ 1) << 6))
                     & STDL_TTSPK_OFF);
}

/* release_hardware's, so the terminate path's too: bit 6 back as
 * STDL_Init found it, the rest of port A as it stands now */
static __inline__ void stdl_ttspk_restore(void)
{
    if (stdl.old_ttspk >= 0) {
        (void)stdl_ym_porta((uint8_t)stdl.old_ttspk);
        stdl.old_ttspk = -1;
    }
}

/*
 * Shared YM2149 service (ym.c): one VBL tick drives the music tick,
 * then the tone tick, then the effects tick, so live tones override
 * music and effects override both. stdl_ym_owned is a bitmask of
 * voices (bit 0..2 = A..C, bit 3 = noise generator) currently owned
 * above the music stream; the stream skips their registers and gets
 * them back through stdl_ym_release_voice (which offers the voice to
 * the tone hook first, then the restore hook music.c installs). The
 * hooks keep music, tones and effects independently linkable.
 */
int  stdl_ym_install(void);             /* claim the VBL slot        */
/*
 * Write a register. On the chip the select and the value go in one
 * move.l to $FF8800: its high word selects, its low word lands on the
 * write port at $FF8802, and no interrupt can come between the two
 * (TOS's Timer C plays Dosound sequences on the same chip, and a
 * write it split would land in the wrong register). Inline: as a
 * call that masked interrupts around two byte writes it cost about
 * 200 cycles a register, and the services write a dozen a frame.
 */
static __inline__ void stdl_ym_write(int reg, int val)
{
#ifdef __m68k__
    *(volatile uint32_t *)0xFFFF8800UL =
        (((uint32_t)(uint8_t)reg << 16) | (uint8_t)val) << 8;
#else
    STDL_YM_SELECT = (uint8_t)reg;
    STDL_YM_DATA = (uint8_t)val;
#endif
}
void stdl_ym_mix_update(uint8_t clr, uint8_t set); /* r7, shadowed   */
void stdl_ym_release_voice(int voice);
extern volatile uint8_t stdl_ym_owned;
extern void (*stdl_music_tick)(void);   /* stream player per VBL     */
extern void (*stdl_tone_tick)(void);    /* live notes, after music   */
extern void (*stdl_sfx_tick)(void);     /* effects, after tones      */
extern void (*stdl_ym_restore_voice)(int voice); /* stream re-write  */
/* tone.c's notice of an effect taking a voice (lost) or handing it
 * back (not lost); returns non-zero when a tone re-took the voice,
 * so the stream restore is skipped. Effects claim voices through
 * stdl_ym_claim_voice so the notice is sent. */
extern int (*stdl_ym_tone_hook)(int voice, int lost);
void stdl_ym_claim_voice(int voice);    /* effects context only      */

/* mixer-register bits (tone + noise enable) of one voice */
#define STDL_YM_VOICE_BITS(v) ((uint8_t)((1u << (v)) | (1u << ((v) + 3))))

/* cooperative timer service (compat SDL timers register here so
 * they fire from the pump and the native delays too) */
extern void (*stdl_timer_hook)(void);

/* The timer and audio hooks, at most once a 200Hz tick (time.c): the
 * waits' service, and STDL_PollEvent's between its pumps. */
void stdl_idle_services(void);

/*
 * BLiTTER (blitter.c). stdl_blitter_go runs one plane-rectangle
 * operation; callers decide per-op whether the area amortises the
 * register setup (the *_MIN_CELLS thresholds, in words-per-plane).
 *
 * The driver is the same code on the host: there the registers are
 * a plain struct, and starting an operation runs a software model of
 * the chip (tests/host/blitmodel.c) to completion before the busy
 * poll looks. Every BLiTTER path in the library therefore runs under
 * AddressSanitizer in tests/host - an overread the hardware would
 * silently fetch from a neighbour becomes a failure - and host tests
 * turn it on by setting stdl.mach.has_blitter. The model is written
 * from the chip's documented behaviour, and only the paths STDL uses
 * are modelled: it asserts on anything else (NFSR among them - see
 * AGENTS.md).
 */
/*
 * Whether this blit may use the BLiTTER: the machine has one and
 * STDL_UseBlitter has not refused it. Inline, because every same-
 * phase blit and every fill asks - on a plain ST as well, where the
 * answer is always no and a call to find that out was the dearest
 * part of asking.
 */
extern uint8_t stdl_blit_user;
static __inline__ int stdl_blitter_active(void)
{
    return stdl_blit_user && stdl.mach.has_blitter;
}
/*
 * The same test as a call. STDL_BlitSurfaceEx uses this one: inlined
 * there, the test measured faster on the paths that ask and 1% slower
 * on unaligned blits that never do - gcc allocating that function's
 * registers differently around it.
 */
int stdl_blitter_allowed(void);
/* page 0 is on the screen again (a border closed, the scroll window
 * reset): drawing moves off it, and a triple buffer counts its next
 * flip from now. Memory writes only, so the terminate path may call
 * it. */
void stdl_page0_shown(void);
/* the invariant registers once, then one call per plane: a
 * four-plane copy was writing eleven identical registers four times
 * over, half the fitted setup cost */
/*
 * skew is the SKEW register as written: bit 7 FXSR, low four bits
 * the shift. NFSR (bit 6) is never set - on the real chip it does not
 * behave as the commonly quoted description says, and with one-word
 * lines it gives wrong results; an FXSR-only scheme costs at most one
 * extra source read a line (AGENTS.md).
 */
void stdl_blitter_setup(int16_t sxinc, int16_t syinc,
                        int16_t dxinc, int16_t dyinc,
                        uint16_t em1, uint16_t em3, uint16_t nwords,
                        uint8_t hop, uint8_t op, uint8_t skew);
void stdl_blitter_run(uintptr_t src, uintptr_t dst, uint16_t nwords,
                      uint16_t nlines, uint8_t hop);
void stdl_blitter_go(uintptr_t src, int16_t sxinc, int16_t syinc,
                     uintptr_t dst, int16_t dxinc, int16_t dyinc,
                     uint16_t em1, uint16_t em3,
                     uint16_t nwords, uint16_t nlines,
                     uint8_t hop, uint8_t op, uint8_t skew);

/*
 * Sprites on the BLiTTER (spr_blitter in sprite.c). Shifted by the
 * chip, it wins from a handful of cells (destination words x rows):
 * 16x8 in half the CPU's time on an emulated STE, 0.8 on a Mega STE
 * at 16MHz. Aligned (pre-shifted, or unshifted at a group edge), it
 * pays eight passes of set-up, about 700us on an STE, against a CPU
 * loop that skips transparent groups and stores opaque ones, so what
 * decides is rows, hardly width: under 32 the CPU wins or ties
 * everywhere, at 64 the chip wins mixed art by up to 1.6x and loses
 * solid art by up to 1.3x (1.6 on a Mega STE). Fitted 2026-10-26 on
 * 16-96 wide by 8-64 rows, solid, disc and ring art: against the
 * better path in each case this costs 2.7% on an STE and 3.9% on a
 * Mega STE (geometric means), where the previous 9-cell threshold
 * for aligned sprites cost 17% and 34%; tests/hatari/sprfit.c is the
 * sweep, to rerun when a sprite path changes. With a border open
 * aligned sprites stay on the CPU and shifted ones need
 * STDL_SPR_BORDER_MIN_CELLS.
 */
#define STDL_SPR_MIN_ROWS         32
#define STDL_SPR_SHIFT_MIN_CELLS   4
#define STDL_SPR_BORDER_MIN_CELLS 32
/*
 * Whether drawing into s shows while it happens: the screen of a
 * single-buffered program. The BLiTTER draws a masked blit as three
 * whole-rectangle passes a plane - XOR, AND, XOR - and a sprite as an
 * AND pass then an OR, and on the page being displayed the beam shows
 * the rectangle between passes: XOR garbage, holes. On real hardware
 * the sprites of a single-buffered demo came and went, tore and
 * flashed. The CPU finishes a group before it starts the next, so
 * masked blits, shifted blits and sprites onto that page stay with it,
 * as they did before the BLiTTER could shift; a double-buffered
 * program draws into the hidden page and keeps the chip.
 */
static __inline__ int stdl_drawn_visibly(const STDL_Surface *s)
{
    return s == &stdl_screen && !stdl.doublebuf;
}
/* whether a clipped blit is worth the BLiTTER (blitter.c) */
int stdl_blitter_wants(int sx, int dx, int w, int h, int masked,
                       const STDL_Surface *dst);
/*
 * Rows up to this many bytes are copied inline rather than through
 * memcpy. The call costs about 650 cycles before it moves anything,
 * which is most of the cost of a tile-sized row; past this size the
 * library call's own loop is the better bet. Tuned by measurement -
 * see the numbers in tests/hatari/blitcost.c. The BLiTTER's size
 * rules follow the same line, so it is shared.
 */
#define BLIT_INLINE_MAX 64
/* a surface blit, clipped and chosen by STDL_BlitSurfaceEx, at any
 * pair of phases (blitter.c) */
void stdl_blitter_blit(const STDL_Surface *src, STDL_Surface *dst,
                       int sx, int sy, int dx, int dy, int w, int h,
                       int masked);
#ifndef __m68k__
/* the host's BLiTTER registers: the chip's layout, except that the
 * two address registers hold host pointers */
typedef struct {
    uint16_t halftone[16];
    int16_t  src_xinc;
    int16_t  src_yinc;
    uintptr_t src_addr;
    uint16_t endmask1;
    uint16_t endmask2;
    uint16_t endmask3;
    int16_t  dst_xinc;
    int16_t  dst_yinc;
    uintptr_t dst_addr;
    uint16_t xcount;
    uint16_t ycount;
    uint8_t  hop;
    uint8_t  op;
    uint8_t  ctrl;
    uint8_t  skew;
} stdl_host_blitregs_t;
extern volatile stdl_host_blitregs_t stdl_host_blit;
/* runs the operation the registers describe (tests/host/blitmodel.c) */
void stdl_host_blitter_exec(void);
#endif

/*
 * The BLiTTER's registers, and one pass written inline: blitter.c and
 * sprite.c's BLiTTER path both drive the chip. A pass with no border
 * policy installed - the usual case - is a handful of register writes
 * and a poll, written where a caller issues several in a row; with a
 * policy it may have to be split around a border window, which is
 * stdl_blitter_run's job.
 */
#ifdef __m68k__
typedef struct {
    uint16_t halftone[16];
    int16_t  src_xinc;
    int16_t  src_yinc;
    uint32_t src_addr;
    uint16_t endmask1;
    uint16_t endmask2;
    uint16_t endmask3;
    int16_t  dst_xinc;
    int16_t  dst_yinc;
    uint32_t dst_addr;
    uint16_t xcount;
    uint16_t ycount;
    uint8_t  hop;
    uint8_t  op;
    volatile uint8_t ctrl;
    uint8_t  skew;
} stdl_blitregs_t;
#define STDL_BLITREGS ((volatile stdl_blitregs_t *)0xFFFF8A00UL)
/* the chip runs by itself once started */
#define STDL_BLIT_STARTED() ((void)0)
#else
typedef stdl_host_blitregs_t stdl_blitregs_t;
#define STDL_BLITREGS (&stdl_host_blit)
#define STDL_BLIT_STARTED() stdl_host_blitter_exec()
#endif

#define STDL_BLIT_HOP_ONES 0
#define STDL_BLIT_HOP_SRC  2
#define STDL_BLIT_OP_ZERO  0
#define STDL_BLIT_OP_AND   1    /* src AND dst  */
#define STDL_BLIT_OP_SRC   3
#define STDL_BLIT_OP_XOR   6    /* src XOR dst  */
#define STDL_BLIT_OP_OR    7    /* src OR dst   */
#define STDL_BLIT_OP_ONES 15

/*
 * The SKEW register for a copy from source phase sph to destination
 * phase dph: the shift, plus FXSR (bit 7) for a left shift, when a
 * line must fetch one source word before its first write
 * (STDL_BLIT_FXSR, which the caller also needs for its fetch count). NFSR is
 * never set - on the real chip it misbehaves with one-word lines - so
 * a line reads at most one word past its span (surface guards and
 * sprite slack cover it). The caller's y increment counts that word.
 */
#define STDL_BLIT_FXSR(sph, dph) ((sph) > (dph))
#define STDL_BLIT_SKEW(fxsr, sph, dph) \
    ((uint8_t)(((fxsr) << 7) | (((dph) - (sph)) & 15)))

/* one pass of a source copy whose other registers are set, inline;
 * through stdl_blitter_run when a border's placement policy is in */
static __inline__ __attribute__((always_inline))
void stdl_blit_pass(uintptr_t src, uintptr_t dst, uint16_t nwords,
                    uint16_t nlines)
{
    volatile stdl_blitregs_t *b = STDL_BLITREGS;

    if (stdl_blit_policy != NULL) {
        stdl_blitter_run(src, dst, nwords, nlines, STDL_BLIT_HOP_SRC);
        return;
    }
    b->src_addr = src;
    b->dst_addr = dst;
    b->xcount = nwords;
    b->ycount = nlines;
    b->ctrl = 0xC0;                     /* start, hog */
    STDL_BLIT_STARTED();
    while ((b->ctrl & 0x80) || b->ycount != 0)
        ;
}


/* Change only the logic operation between runs that share every
 * other register - the AND and OR passes of a sprite, a fill's
 * planes. One byte write instead of a whole setup. */
#ifdef __m68k__
#define STDL_BLIT_SET_OP(o) \
    (*(volatile uint8_t *)0xFFFF8A3BUL = (uint8_t)(o))
#else
#define STDL_BLIT_SET_OP(o) (stdl_host_blit.op = (uint8_t)(o))
#endif

/*
 * Whether a block starting at `p` is somewhere the BLiTTER can
 * reach. It sits on the ST bus and sees ST RAM only; a surface a
 * program allocated with plain malloc on a machine with alt-RAM (an
 * STE with an accelerator, say) may not be there, and the chip would
 * then read and write whatever ST RAM aliases it - garbage, with no
 * error. The start is enough: ST RAM ends at 14MB at most and alt-RAM
 * begins at 16MB, so no allocation straddles the two. One compare,
 * made only once an operation has chosen the BLiTTER; the CPU path
 * takes whatever it refuses.
 */
static __inline__ int stdl_blit_reach(const void *p)
{
#ifdef __m68k__
    return (uintptr_t)p < stdl.stram_top;
#else
    (void)p;
    return 1;
#endif
}
/*
 * Bytes allocated past the end of every sprite's data: one group. A
 * skewed BLiTTER pass fetches at most one source word beyond the
 * span it copies, and on a sprite's last row that is past the data.
 * The words are never used, only read, but they must be there -
 * the host model reads them under AddressSanitizer.
 */
#define SPR_SLACK 10

/* a surface's pixels and mask both within reach */
#define STDL_SURF_REACH(s) \
    (stdl_blit_reach((s)->pixels) \
     && ((s)->mask == NULL || stdl_blit_reach((s)->mask)))
/*
 * Whether the BLiTTER may take an operation on these surfaces, as
 * far as memory goes. Almost every machine with a BLiTTER has no
 * alt-RAM, and there the answer is yes without looking at the
 * surfaces: asked of every surface, the four compares cost BLiTTER
 * blits 3% on an STE, through what they did to the register
 * allocation around them.
 */
#define STDL_BLIT_REACHES(a, b) \
    (!stdl.altram || (STDL_SURF_REACH(a) && STDL_SURF_REACH(b)))

#define STDL_BLIT_FILL_MIN_CELLS   32   /* fill: ng * rows          */

/* stdl_blit_force (see stdl_types.h) exists only in a stats build;
 * everywhere else the test folds to a constant and costs nothing */
#ifdef STDL_BLIT_STATS
#define STDL_BLIT_FORCED() (stdl_blit_force != 0)
#else
#define STDL_BLIT_FORCED() 0
#endif
/*
 * Is the BLiTTER worth it for an unmasked copy? Both costs are
 * linear and the comparison is one multiply, which is nothing
 * beside a blit: the BLiTTER is a fixed setup plus a rate per cell,
 * the CPU path a smaller per-blit cost plus a per-row term and a
 * per-cell term. So the BLiTTER wins once
 *
 *     h * (ROW + CELL * ng)  >  SETUP
 *
 * A cell count alone cannot express this - 64x8 and 16x32 are both
 * 32 cells, and on an STE the CPU path is 40% faster for the first
 * and 3% slower for the second, because what the CPU pays for is
 * rows.
 *
 * The constants are fitted to measurements from
 * tests/hatari/blitcost.c on an emulated STE, in units where only
 * their ratios matter. They are the 8MHz numbers: a Mega STE at
 * 16MHz runs the CPU path about 1.8x faster, so these hand it a few
 * blits between roughly 128x16 and 192x16 that it would have done
 * slightly quicker itself. That is a few percent on a machine where
 * blits are least likely to be the bottleneck, and it keeps one set
 * of numbers rather than a set per clock - which the speed control
 * can change at run time anyway.
 *
 * Both multiplies stay 16-bit: written as plain ints this test
 * costs two __mulsi3 calls on every blit the BLiTTER is allowed to
 * consider, which measured 8% of a tile blit - on blits it then
 * declines to accelerate.
 *
 * Re-fitted again after the BLiTTER's per-plane register writes
 * were hoisted out of the plane loop, which took 11-13% off every
 * accelerated blit and moved the crossover down: 128x8 and 32x16
 * belong to the BLiTTER now and did not before.
 *
 * They were fitted after the short-row copy went inline; that made
 * the CPU path up to twice as fast for tile-sized blits, which is
 * what made the previous flat 32-cell threshold wrong. Re-measure
 * if either path changes.
 *
 * Re-fitted 2026-09-29, when the CPU's copy of short rows became a
 * loop with its registers fixed (restores 15-25% faster) and the old
 * constants were handing the BLiTTER copies it lost by up to 40%.
 * The CPU now has two regimes and the rule follows them: rows of up
 * to BLIT_INLINE_MAX bytes copied inline, about 3.6 + 7 per group
 * per row in the sweep's microseconds, and longer rows through a
 * memcpy each, about 71 + 6 per group; against the BLiTTER's fixed
 * ~460 more and 1 + 4 per group per row. Hence two (ROW, CELL)
 * pairs, one per regime. On an STE the CPU wins every copy up to
 * 128x16 and 64x32 now, and the BLiTTER every one with rows longer
 * than 64 bytes and a few lines to them.
 */
#define STDL_BLIT_CPU_ROW      3    /* inline rows              */
#define STDL_BLIT_CPU_CELL     3
#define STDL_BLIT_MEM_ROW     70    /* memcpy rows              */
#define STDL_BLIT_MEM_CELL     2
#define STDL_BLIT_SETUP      460
/* masked, same phase: 3 passes a plane against a CPU loop that
 * skips transparent groups and copies opaque ones. Re-measured after
 * that loop went to registers (2026-09-29, STE): 64x16 keyed 3140
 * against the CPU's 3255, 128x8 a tie, 32x16 the CPU's - still 64.
 * A Mega STE's CPU would keep up to ~96 cells; see the note above
 * on why these are the 8MHz numbers. */
#define STDL_BLIT_MASKED_MIN_CELLS 64
/* different phases: the CPU's shift chain is dear enough that the
 * BLiTTER wins far sooner than for a same-phase copy - from 16
 * cells unmasked, 32 keyed (measured: a keyed 16x8 lost 16% on the
 * BLiTTER, a 16x16 won 26%) */
#define STDL_BLIT_SHIFT_MIN_CELLS       16
#define STDL_BLIT_SHIFT_KEYED_MIN_CELLS 32
/* a shifted copy onto the shown screen through the bounce buffer
 * (blitter.c): two copies on the chip and five passes' set-ups,
 * against the CPU's shift chain */
#define STDL_BLIT_BOUNCE_MIN_CELLS      32
/* same phase with a partial edge group - every restore at an
 * unaligned x. The CPU merges its edges a plane pair at a time in
 * registers now, twice as fast as it was, and on an STE still loses
 * from 16 cells (26x8 at x&15=5: BLiTTER 1035, CPU 1210); a Mega
 * STE's CPU would keep up to 32-64 cells */
#define STDL_BLIT_EDGE_MIN_CELLS        16
/* same phase while a border is open: every BLiTTER operation is then
 * placed against the beam first, and the CPU's same-phase paths - a
 * row copy in registers, the edge and keyed merges - beat it at the
 * sizes a game restores (STE, bottom border open: a 32x32 restore
 * 981us on the CPU against 1069 on the chip, 2002 against 2080 at
 * x&15=5; one port's play with both borders open ran 4% slower with
 * the chip allowed than refused). Shifted blits and fills keep their
 * own rules: the chip still wins those by 2-5x under a border. */
#define STDL_BLIT_BORDER_SAME_MIN_CELLS 256

/*
 * Row offset y * stride. gcc 4.6 compiles a plain 32-bit multiply
 * into a __mulsi3 library call - measured at ~270 cycles on an
 * 8MHz 68000, which is more than a short span's worth of pixel
 * writes. Both operands are 16-bit by construction (y is clipped
 * to the surface, stride is a uint16_t), and a 16x16->32 mulu.w is
 * a single instruction. Only valid for a clipped, non-negative y.
 */
#ifdef __m68k__
static __inline__ uint32_t stdl_row_off(int y, uint16_t stride)
{
    /* spelled out: the cast form `(uint32_t)(uint16_t)y * stride`
     * usually compiles to mulu.w, but gcc 4.6 still reached for
     * __mulsi3 when the stride was a selected constant or came from
     * an inlined argument (blitter.c's cost per line, the tile
     * blit's row advance) - measured, not assumed */
    uint32_t r = (uint16_t)y;

    __asm__("mulu.w %1,%0" : "+d"(r) : "d"(stride));
    return r;
}

/*
 * 32/16 divide on the 68000's own instruction. gcc 4.6 calls
 * __udivsi3 for a 32-bit division even when the quotient provably
 * fits a word - about 350 cycles against 140. The caller must know
 * the quotient fits, or the CPU traps.
 */
static __inline__ uint16_t stdl_divu(uint32_t a, uint16_t b)
{
    __asm__("divu.w %1,%0" : "+d"(a) : "d"(b));
    return (uint16_t)a;
}

/* The signed twin, for products whose operands are known to fit
 * sixteen bits (a clipped count times a pitch, a sample times a
 * gain). */
static __inline__ int32_t stdl_mul16(int a, int b)
{
    int32_t r = (int16_t)a;

    __asm__("muls.w %1,%0" : "+d"(r) : "d"((int16_t)b));
    return r;
}
#else
static __inline__ uint32_t stdl_row_off(int y, uint16_t stride)
{
    return (uint32_t)(uint16_t)y * stride;
}

static __inline__ uint16_t stdl_divu(uint32_t a, uint16_t b)
{
    return (uint16_t)(a / b);
}

static __inline__ int32_t stdl_mul16(int a, int b)
{
    return (int32_t)(int16_t)a * (int16_t)b;
}
#endif

/* A 32-bit value over a 16-bit one, the whole 32-bit quotient, in two
 * divu.w: each quotient fits a word, as the first divides A's top half
 * and the second the remainder (under B) with A's bottom half. About
 * 300 cycles against __udivsi3's two to three times that; B not 0. */
static __inline__ uint32_t stdl_div32x16(uint32_t a, uint16_t b)
{
#ifdef __m68k__
    uint32_t hi = a >> 16, lo = a & 0xFFFFu;

    __asm__("divu.w %1,%0" : "+d"(hi) : "d"(b));
    lo |= hi & 0xFFFF0000u;         /* the remainder over the bottom half */
    __asm__("divu.w %1,%0" : "+d"(lo) : "d"(b));
    return ((hi & 0xFFFFu) << 16) | (lo & 0xFFFFu);
#else
    return a / b;
#endif
}

/* A 32-bit value times a 16-bit one in two mulu.w, for the frame
 * and variant offsets into sprite data, whose frame size can pass
 * sixteen bits: about 150 cycles against __mulsi3's 270-plus. */
static __inline__ uint32_t stdl_mul32x16(uint32_t a, uint16_t b)
{
    return (stdl_row_off((int)(a >> 16), b) << 16)
         + stdl_row_off((int)(a & 0xFFFFu), b);
}

/*
 * Rows of whole groups, no mask: tiles and background restores, the
 * hottest small loop in the library. Written out because gcc 4.6 has
 * kept its strides and row count on the stack in some builds of its
 * callers and in registers in others - the same C measured 7% apart
 * on a 16x16 restore depending on unrelated code elsewhere in the
 * function. Here they are registers by construction. ng >= 1,
 * h >= 1; the skips are each row's stride less the bytes copied.
 * A 68000 needs only an even address for a long move, so word-aligned
 * data is fine; the C twin copies words, which the host's alignment
 * sanitizer accepts at any even address too.
 */
static __inline__ void stdl_copy_rows_groups(uint8_t *dp,
                                             const uint8_t *sp,
                                             int ng, int h,
                                             int32_t sskip,
                                             int32_t dskip)
{
#ifdef __m68k__
    int16_t rows = (int16_t)h;
    const int16_t n = (int16_t)(ng - 1);

    __asm__ volatile(
        "1:\n\t"
        "move.w %[n],%%d0\n"
        "2:\n\t"
        "move.l (%[s])+,(%[d])+\n\t"
        "move.l (%[s])+,(%[d])+\n\t"
        "dbf    %%d0,2b\n\t"
        "adda.l %[sk],%[s]\n\t"
        "adda.l %[dk],%[d]\n\t"
        "subq.w #1,%[h]\n\t"
        "bne.s  1b"
        : [d] "+a"(dp), [s] "+a"(sp), [h] "+d"(rows)
        : [n] "d"(n), [sk] "d"(sskip), [dk] "d"(dskip)
        : "d0", "cc", "memory");
#else
    /* C twin - what tests/host exercises and the asm must match */
    int y, i;

    for (y = 0; y < h; y++) {
        for (i = 0; i < ng * 8; i += 2) {
            *(uint16_t *)(dp + i) = *(const uint16_t *)(sp + i);
        }
        dp += ng * 8 + dskip;
        sp += ng * 8 + sskip;
    }
#endif
}

/*
 * Rows of whole groups too long for the loop above, at movem speed
 * (rowcopy.c, which says how): bytes a multiple of 8, from 8, h from
 * 1. The copy goes in passes, right for rows that do not overlap, and
 * for an overlap in one pass (bytes a multiple of 40 up to 320) where
 * the destination is at the lower address, or with negative strides
 * (rows bottom up) where no row overlaps its own source; this tests
 * for that and returns -1, having copied nothing, where it does not
 * hold. The copy itself has no other entry.
 */
int stdl_copy_rows_checked(uint8_t *dp, const uint8_t *sp, int bytes,
                           int h, int sstride, int dstride);
/*
 * A blit onto its own memory, after its clip (overlap.c): -1 where its
 * rows go top down and left to right as always, 0 done (rows below
 * from the bottom, rows to the right from the right). The pieces go
 * through blit, which is the caller's own: stdl_blit_overlap
 * (overlap4.c) for 4 planes passes STDL_BlitSurfaceEx, and
 * stdl_blit_overlap8 (overlap8.c) the 8-plane blit, so that a program drawing on 8
 * planes does not link blit.o's 4-plane paths for this (13.8K).
 */
typedef int (*stdl_blit_fn)(STDL_Surface *src, const STDL_Rect *sr,
                            STDL_Surface *dst, STDL_Rect *dr,
                            unsigned flags);
int stdl_blit_overlap_by(stdl_blit_fn blit, const STDL_Surface *src,
                         STDL_Surface *dst, int sx, int sy, int dx, int dy,
                         int w, int h, unsigned flags);
int stdl_blit_overlap(const STDL_Surface *src, STDL_Surface *dst, int sx,
                      int sy, int dx, int dy, int w, int h, unsigned flags);
int stdl_blit_overlap8(const STDL_Surface *src, STDL_Surface *dst, int sx,
                       int sy, int dx, int dy, int w, int h, unsigned flags);

/*
 * The rows of one glyph of a 1bpp font, set in colour pw0..pw3 (each
 * 0 or 0xFFFF) where its bits are set: the loop STDL_DrawText and
 * STDL_DrawChar share. g1p is the destination group holding the
 * glyph's first pixel on its first row; the glyph may spill into the
 * next group. clipmask trims the cell (bit 15 = the cell's first
 * pixel), shift is the cell's x & 15.
 *
 * Hand-written for the 68000. The row's bits go into the top word of
 * a long and one lsr.l places them: the high word is what lands in
 * the first group, the low word what spills into the second - one
 * variable shift where the C took two. Each group is updated as two
 * plane pairs, a long each, with old ^= (old ^ colour) & mask, which
 * is (old & ~mask) | (colour & mask) without the inverted mask and
 * with the colour held in two registers. gcc 4.6 compiled the merge
 * a word at a time and spilled the row's masks to the stack: about
 * 740us for an 8x8 glyph on a plain ST. Four variants: plane budget
 * 2 or 4, one or two bytes a glyph row. The C twin below is what
 * tests/host exercises; PIXCHK runs the same checks on the target.
 */
#ifdef __m68k__
/* one group: the mask in d1 (both halves), the pair's colour in pw */
#define STDL_GLYPH_PAIR(off, pw) \
    "move.l " off "(%%a1),%%d3\n\t" \
    "eor.l  " pw ",%%d3\n\t" \
    "and.l  %%d1,%%d3\n\t" \
    "eor.l  %%d3," off "(%%a1)\n\t"
#define STDL_GLYPH_MASK \
    "move.w %%d0,%%d1\n\t" \
    "swap   %%d1\n\t" \
    "move.w %%d0,%%d1\n\t"
/* fetch a row into d0's top bits: one byte, or two */
#define STDL_GLYPH_FETCH1 \
    "moveq  #0,%%d0\n\t" \
    "move.b (%[g]),%%d0\n\t" \
    "ror.l  #8,%%d0\n\t"
#define STDL_GLYPH_FETCH2 \
    "moveq  #0,%%d0\n\t" \
    "move.b (%[g]),%%d0\n\t" \
    "lsl.w  #8,%%d0\n\t" \
    "move.b 1(%[g]),%%d0\n\t" \
    "swap   %%d0\n\t"
#define STDL_GLYPH_LOOP(FETCH, PAIRS1, PAIRS2) \
    "1:\n\t" \
    FETCH \
    "and.l  %[clip],%%d0\n\t" \
    "beq.s  4f\n\t" \
    "lsr.l  %[sh],%%d0\n\t" \
    "swap   %%d0\n\t" \
    "tst.w  %%d0\n\t" \
    "beq.s  2f\n\t" \
    STDL_GLYPH_MASK \
    PAIRS1 \
    "2:\n\t" \
    "swap   %%d0\n\t" \
    "tst.w  %%d0\n\t" \
    "beq.s  4f\n\t" \
    STDL_GLYPH_MASK \
    PAIRS2 \
    "4:\n\t" \
    "adda.l %[bpr],%[g]\n\t" \
    "adda.l %[stride],%%a1\n\t" \
    "dbf    %[rows],1b"
#endif

static __inline__ __attribute__((always_inline))
void stdl_glyph_rows(uint8_t *g1p, int stride, const uint8_t *glyph,
                     int bpr, int rows, uint16_t clipmask, int shift,
                     uint16_t pw0, uint16_t pw1, uint16_t pw2,
                     uint16_t pw3, const int np)
{
#ifdef __m68k__
    const uint32_t clip = (uint32_t)clipmask << 16;
    const uint32_t pw01 = ((uint32_t)pw0 << 16) | pw1;
    const uint32_t pw23 = ((uint32_t)pw2 << 16) | pw3;
    int16_t n = (int16_t)(rows - 1);
    register uint8_t *a1 __asm__("a1") = g1p;

    if (rows <= 0) {
        return;
    }
    if (np > 2 && bpr == 1) {
        __asm__ volatile(
            STDL_GLYPH_LOOP(STDL_GLYPH_FETCH1,
                STDL_GLYPH_PAIR("0", "%[p01]") STDL_GLYPH_PAIR("4", "%[p23]"),
                STDL_GLYPH_PAIR("8", "%[p01]") STDL_GLYPH_PAIR("12", "%[p23]"))
            : [g] "+a"(glyph), "+a"(a1), [rows] "+d"(n)
            : [clip] "d"(clip), [sh] "d"(shift), [p01] "d"(pw01),
              [p23] "d"(pw23), [bpr] "a"((int32_t)bpr),
              [stride] "a"((int32_t)stride)
            : "d0", "d1", "d3", "memory", "cc");
    } else if (np > 2) {
        __asm__ volatile(
            STDL_GLYPH_LOOP(STDL_GLYPH_FETCH2,
                STDL_GLYPH_PAIR("0", "%[p01]") STDL_GLYPH_PAIR("4", "%[p23]"),
                STDL_GLYPH_PAIR("8", "%[p01]") STDL_GLYPH_PAIR("12", "%[p23]"))
            : [g] "+a"(glyph), "+a"(a1), [rows] "+d"(n)
            : [clip] "d"(clip), [sh] "d"(shift), [p01] "d"(pw01),
              [p23] "d"(pw23), [bpr] "a"((int32_t)bpr),
              [stride] "a"((int32_t)stride)
            : "d0", "d1", "d3", "memory", "cc");
    } else if (bpr == 1) {
        (void)pw23;
        __asm__ volatile(
            STDL_GLYPH_LOOP(STDL_GLYPH_FETCH1,
                STDL_GLYPH_PAIR("0", "%[p01]"),
                STDL_GLYPH_PAIR("8", "%[p01]"))
            : [g] "+a"(glyph), "+a"(a1), [rows] "+d"(n)
            : [clip] "d"(clip), [sh] "d"(shift), [p01] "d"(pw01),
              [bpr] "a"((int32_t)bpr), [stride] "a"((int32_t)stride)
            : "d0", "d1", "d3", "memory", "cc");
    } else {
        __asm__ volatile(
            STDL_GLYPH_LOOP(STDL_GLYPH_FETCH2,
                STDL_GLYPH_PAIR("0", "%[p01]"),
                STDL_GLYPH_PAIR("8", "%[p01]"))
            : [g] "+a"(glyph), "+a"(a1), [rows] "+d"(n)
            : [clip] "d"(clip), [sh] "d"(shift), [p01] "d"(pw01),
              [bpr] "a"((int32_t)bpr), [stride] "a"((int32_t)stride)
            : "d0", "d1", "d3", "memory", "cc");
    }
#else
    /* C twin - what tests/host exercises and the asm must match */
    const uint16_t pw[4] = { pw0, pw1, pw2, pw3 };
    int row, p;

    for (row = 0; row < rows; row++, glyph += bpr, g1p += stride) {
        uint16_t bits = (uint16_t)(glyph[0] << 8);
        uint32_t w;
        uint16_t *g = (uint16_t *)g1p;
        int half;

        if (bpr > 1) {
            bits |= glyph[1];
        }
        bits &= clipmask;
        if (bits == 0) {
            continue;
        }
        w = ((uint32_t)bits << 16) >> shift;
        for (half = 0; half < 2; half++, g += 4) {
            const uint16_t m = (uint16_t)(half ? w : w >> 16);
            if (m == 0) {
                continue;
            }
            for (p = 0; p < (np > 2 ? 4 : 2); p++) {
                g[p] = (uint16_t)(g[p] ^ ((g[p] ^ pw[p]) & m));
            }
        }
    }
#endif
}

/*
 * The rows of an 8-pixel glyph standing on a byte boundary (x & 7 ==
 * 0, unclipped across), the common case of an 8x8 font set on its
 * own grid. A glyph row is then one byte of each plane, the bytes two
 * apart, and movep.l reads or writes all four in one instruction: per
 * row, the byte doubled out to a long mask m and d ^= (d ^ c) & m.
 * Its gain over stdl_glyph_rows is less in the row than around it:
 * five operands where that one takes nine, which gcc otherwise
 * reloads for every character. d is the row's byte in plane 0 (the
 * group plus 0 or 1); c32 the colour, a byte a plane, plane 0 on
 * top. At a budget of 2, movep.w and planes 0-1 only.
 */
static __inline__ __attribute__((always_inline))
void stdl_glyph8_rows(uint8_t *d, int stride, const uint8_t *glyph,
                      int rows, uint32_t c32, const int np)
{
#ifdef __m68k__
    int16_t n = (int16_t)(rows - 1);

    if (np > 2) {
        __asm__ volatile(
            "1:\n\t"
            "move.b (%[g])+,%%d0\n\t"
            "beq.s  2f\n\t"
            "move.b %%d0,%%d1\n\t"
            "lsl.w  #8,%%d0\n\t"
            "move.b %%d1,%%d0\n\t"
            "move.w %%d0,%%d1\n\t"
            "swap   %%d0\n\t"
            "move.w %%d1,%%d0\n\t"        /* the row in all four bytes */
            "movep.l 0(%[d]),%%d1\n\t"
            "move.l %%d1,%%d2\n\t"
            "eor.l  %[c],%%d2\n\t"
            "and.l  %%d0,%%d2\n\t"
            "eor.l  %%d2,%%d1\n\t"
            "movep.l %%d1,0(%[d])\n"
            "2:\n\t"
            "adda.l %[st],%[d]\n\t"
            "dbf    %[n],1b"
            : [d] "+a"(d), [g] "+a"(glyph), [n] "+d"(n)
            : [c] "d"(c32), [st] "a"((int32_t)stride)
            : "d0", "d1", "d2", "cc", "memory");
    } else {
        __asm__ volatile(
            "1:\n\t"
            "move.b (%[g])+,%%d0\n\t"
            "beq.s  2f\n\t"
            "move.b %%d0,%%d1\n\t"
            "lsl.w  #8,%%d0\n\t"
            "move.b %%d1,%%d0\n\t"
            "movep.w 0(%[d]),%%d1\n\t"
            "move.w %%d1,%%d2\n\t"
            "eor.w  %[c],%%d2\n\t"
            "and.w  %%d0,%%d2\n\t"
            "eor.w  %%d2,%%d1\n\t"
            "movep.w %%d1,0(%[d])\n"
            "2:\n\t"
            "adda.l %[st],%[d]\n\t"
            "dbf    %[n],1b"
            : [d] "+a"(d), [g] "+a"(glyph), [n] "+d"(n)
            : [c] "d"((uint16_t)(c32 >> 16)), [st] "a"((int32_t)stride)
            : "d0", "d1", "d2", "cc", "memory");
    }
#else
    /* C twin - what tests/host exercises and the asm must match.
     * In words, not bytes: the host keeps plane words in its own
     * byte order, so "the group's byte 0" is the high half of the
     * word only on the 68000. Groups start on even addresses. */
    const int lo = (int)((uintptr_t)d & 1);
    int row, p;

    d -= lo;
    for (row = 0; row < rows; row++, d += stride) {
        const uint16_t m = (uint16_t)(*glyph++ << (lo ? 0 : 8));
        uint16_t *w = (uint16_t *)d;

        for (p = 0; p < (np > 2 ? 4 : 2); p++) {
            const uint16_t c = (c32 >> (24 - 8 * p)) & 0xFF ? 0xFFFFu : 0;

            w[p] = (uint16_t)(w[p] ^ ((w[p] ^ c) & m));
        }
    }
#endif
}

/*
 * The aligned loop again, written out for the 68000: four planes and
 * no clip cover, the case a pre-shifted sprite away from the screen's
 * edges always is. Each group's mask is doubled into a long and the
 * planes go two at a time, an and.l and an or.l a pair; transparent
 * groups are skipped and opaque ones stored, as in the C. About 160
 * cycles a mixed group against the C's 300 - gcc 4.6 merges a word at
 * a time and reloads around every store. s and d start at the first
 * group drawn; the skips are each row's stride less what it moved.
 * Here rather than in sprite.c so STDL_BlitSprites (spritebatch.c)
 * draws with the same loop.
 */
static __inline__ void stdl_spr_rows4(const uint16_t *s, uint8_t *d, int ng, int rows,
                      int32_t sskip, int32_t dskip)
{
#ifdef __m68k__
    int16_t h = (int16_t)rows;
    const int16_t n = (int16_t)(ng - 1);

    __asm__ volatile(
        "1:\n\t"
        "move.w %[n],%%d2\n"
        "2:\n\t"
        "move.w (%[s])+,%%d0\n\t"     /* mask; Z: opaque          */
        "beq.s  5f\n\t"
        "not.w  %%d0\n\t"             /* Z: transparent           */
        "beq.s  4f\n\t"
        "not.w  %%d0\n\t"
        "move.w %%d0,%%d1\n\t"        /* the mask in both words   */
        "swap   %%d0\n\t"
        "move.w %%d1,%%d0\n\t"
        "and.l  %%d0,(%[d])\n\t"
        "move.l (%[s])+,%%d1\n\t"
        "or.l   %%d1,(%[d])+\n\t"
        "and.l  %%d0,(%[d])\n\t"
        "move.l (%[s])+,%%d1\n\t"
        "or.l   %%d1,(%[d])+\n\t"
        "dbf    %%d2,2b\n\t"
        "bra.s  6f\n"
        "4:\n\t"
        "addq.l #8,%[s]\n\t"
        "addq.l #8,%[d]\n\t"
        "dbf    %%d2,2b\n\t"
        "bra.s  6f\n"
        "5:\n\t"
        "move.l (%[s])+,(%[d])+\n\t"
        "move.l (%[s])+,(%[d])+\n\t"
        "dbf    %%d2,2b\n"
        "6:\n\t"
        "adda.l %[sk],%[s]\n\t"
        "adda.l %[dk],%[d]\n\t"
        "subq.w #1,%[h]\n\t"
        "bne.s  1b"
        : [d] "+a"(d), [s] "+a"(s), [h] "+d"(h)
        : [n] "d"(n), [sk] "d"(sskip), [dk] "d"(dskip)
        : "d0", "d1", "d2", "cc", "memory");
#else
    /* C twin - what tests/host exercises and the asm must match */
    int y, g, p;

    for (y = 0; y < rows; y++) {
        for (g = 0; g < ng; g++) {
            uint16_t m = *s++;
            uint16_t *dw = (uint16_t *)d;

            for (p = 0; p < 4; p++) {
                if (m == 0) {
                    dw[p] = s[p];
                } else if (m != 0xFFFFu) {
                    dw[p] = (uint16_t)((dw[p] & m) | s[p]);
                }
            }
            s += 4;
            d += 8;
        }
        s = (const uint16_t *)((const uint8_t *)s + sskip);
        d += dskip;
    }
#endif
}

/* case-normalising fopen for GEMDOS: retries with an uppercased
 * basename so lowercase asset names in ported code just work */
void *stdl_fopen_ci(const char *path, const char *mode);

/* byte-order readers shared by the loaders */
static __inline__ uint16_t stdl_rd16(const uint8_t *p)
{
    return (uint16_t)((p[0] << 8) | p[1]);
}

static __inline__ uint32_t stdl_rd32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16)
         | ((uint32_t)p[2] << 8) | p[3];
}

/* a file's big-endian plane words into memory: one memcpy on the
 * machine, each word swapped for the host tests, which are
 * little-endian (no loader's pixels were tested there before) */
static __inline__ void stdl_be_words(void *dst, const uint8_t *src,
                                     uint32_t bytes)
{
#ifdef __m68k__
    memcpy(dst, src, bytes);
#else
    uint16_t *d = (uint16_t *)dst;

    for (; bytes >= 2; bytes -= 2, src += 2) {
        *d++ = stdl_rd16(src);
    }
#endif
}

static __inline__ uint16_t stdl_le16(const uint8_t *p)
{
    return (uint16_t)(p[0] | (p[1] << 8));
}

static __inline__ uint32_t stdl_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8)
         | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/* sound DMA ownership states (stdl.dma_owner) */
#define STDL_DMA_FREE   0
#define STDL_DMA_RING   1   /* STDL_OpenAudio                        */
#define STDL_DMA_SAMPLE 2   /* STDL_PlaySample / STDL_PlaySampleLoop */
#define STDL_DMA_VOICES 3   /* STDL_OpenVoices                       */
#define STDL_DMA_OPL    4   /* STDL_OplReset, through an SBLA cookie */

/* Where the OPL (opl.c) and the voices (voice.c) meet, defined in
 * video.c so neither links the other in: a port using one pays for
 * that one only.
 *  - stdl_voice_hz: the voices' rate while they are open, else 0.
 *  - stdl_opl_mix: while the OPL plays into the voices (SBLA's mix
 *    output), its read, which the mixer calls for every block; NULL
 *    otherwise. stdl_opl_vol is its volume, 0-64, as a voice's.
 *  - stdl_opl_move: set while an SBLA OPL is in use. STDL_OpenVoices
 *    calls it with 1 before it takes the DMA and with 0 once done,
 *    STDL_CloseVoices with 0, and the OPL moves between the DMA and the
 *    mix. From the main line only. */
extern uint16_t stdl_voice_hz;
extern long (*stdl_opl_mix)(void *dst, long frames);
extern uint8_t stdl_opl_vol;
extern void (*stdl_opl_move)(int before);

/* shared DMA plumbing (audio.c): rate table and nearest-rate pick,
 * program+start (stops first; registers latch at start), stop, and
 * the frame address counter. Host builds get stubs. */
extern const int stdl_dma_rates[4];
int      stdl_dma_nearest(int freq);
void     stdl_dma_start(const void *data, uint32_t bytes,
                        uint8_t mode, int repeat);
void     stdl_dma_stop(void);
uint32_t stdl_dma_counter(void);

/* What the DMA was pointed at for STDL_PlaySample and
 * STDL_PlaySampleLoop, set by audio.c at each start: the block, its
 * length, and 1 where it is a Falcon's copy of a 6258Hz sample at
 * twice the caller's length (STDL_SamplePosition, samplepos.c). Host
 * builds get them from the stubs. */
extern const int8_t *stdl_sample_base;
extern uint32_t stdl_sample_bytes;
extern uint8_t stdl_sample_doubled;

/* STDL_SetVoice with a loop count: `repeats` more passes, then the
 * voice ends; -1 until stopped. Exact while a step is no longer than
 * the loop (voice.c) */
void stdl_voice_start(int v, const int8_t *data, uint32_t len,
                      uint32_t loop_off, uint32_t loop_len,
                      uint32_t freq, uint8_t vol, int repeats);

/* stdl_voice_start with its 16.16 step against the device's rate
 * given, not a rate to divide, its first frame START (a module's
 * sample offset) and whether it is the module player's; a playing
 * voice's step changed; the device's rate, 0 while closed; whether the
 * voices are open with FN as their tick (a close forgets it, and a
 * program may have set its own since); whether a program's own sound is
 * playing on voice V (0..3); every voice made the module player's,
 * whoever started what is on it. The module player's (module.c) */
void stdl_voice_play(int v, const int8_t *data, uint32_t len,
                     uint32_t loop_off, uint32_t loop_len,
                     uint32_t step, uint8_t vol, int repeats,
                     uint32_t start, int module);
void stdl_voice_step(int v, uint32_t step);
int stdl_voice_rate(void);
int stdl_voice_ticking(void (*fn)(void *));
int stdl_voice_taken(int v);
void stdl_voices_claim(void);

/* the voice mixer's switches for its tests (tests/host/test_voice.c,
 * tests/hatari/voicechk.c), each turning one feature off: the asm
 * inner loops (target only), the byte mix, the short-loop copies, the
 * silent voices moved on unmixed */
enum { STDL_VT_C = 1, STDL_VT_WORDS = 2, STDL_VT_NOXLOOP = 4, STDL_VT_NOSKIP = 8 };
extern int stdl_voice_test;

/* bulk sample conversion to signed 8-bit mono/stereo frames at a
 * new rate (wav.c): the ring device's refill and the mixer's chunk
 * loader */
void stdl_audio_convert(int8_t *dst, uint32_t dst_frames,
                        const uint8_t *src, uint32_t src_frames,
                        uint16_t format, int channels, int mono_mix);

/*
 * Responsive screens (stdl_responsive.h; src/responsive.c): what a TT
 * or a Falcon shows when a program asked for more than an ST has.
 *
 * stdl_resp_video is NULL until STDL_UseResponsive, so a program that
 * never asks links none of it. video.c asks it first, in every mode
 * set, whether the set is its (enter, which takes down a screen of its
 * already up either way), hands that set to it, and sends Flip and the
 * shutdown there while its screen is up; an ST's own mode set calls
 * st_mode, for what an ST does itself (the bottom border, for a tall
 * screen).
 */
typedef struct {
    int  (*enter)(int w, int h, int bpp);
    STDL_Surface *(*set_mode)(int w, int h, int bpp, uint32_t flags);
    void (*flip)(void);
    void (*shutdown)(void);
    void (*st_mode)(int h);
    void (*update)(int n, const STDL_Rect *rects);
    void (*fade)(const STDL_Palette *target, int frames);
} stdl_resp_video_t;

extern const stdl_resp_video_t *stdl_resp_video;
extern STDL_Surface *stdl_resp_screen;  /* while a responsive mode is set */
/* an 8-plane screen is up: surfaces are made with 8 planes */
#define STDL_RESP_DEEP() \
    (stdl_resp_screen != NULL && STDL_IS_RESP(stdl_resp_screen))

/*
 * 8-plane surfaces (STDL_RESPONSIVE_COLOUR; src/planes8.c): one a
 * program draws 256 colours into says so in its `planes` (8), as an
 * 8-plane sprite does in its own; every public pixel call tests that
 * first and hands it on through this table. While an 8-plane screen is
 * up (STDL_RESP_DEEP), surfaces are created through it too. On an ST no
 * surface ever has 8 planes: the test costs a compare and a branch not
 * taken.
 */
typedef void (*stdl_poly_fn)(STDL_Surface *d, const STDL_Point *pts, int n,
                             uint8_t c, int op);

/* the bank container's chunk types (docs/format.md): 6-9 are an
 * 8-plane screen's own, which only asset8.c reads */
#define CHUNK_PALETTE    1
#define CHUNK_SURFACE    2
#define CHUNK_SPRITE     3
#define CHUNK_TILESET    4
#define CHUNK_FONT       5
/* a bank's chunk (type, id; id -1 the first of the type), malloc'd,
 * its length in *out_len; NULL with the error set (asset.c) */
uint8_t *stdl_load_chunk(const char *bank, int type, int id,
                         uint32_t *out_len);
#define CHUNK_SURFACE8   6      /* its own art, or planes 4-7 over the
                                   4-plane chunk of the same id      */
#define CHUNK_SPRITE8    7      /* a frame width, then a surface8     */
#define CHUNK_PALETTE8   8
#define CHUNK_TILESET8   9      /* a tile size, then a surface8       */

/* a bank chunk's payload, malloc'd, or NULL (asset.c's reader) */
typedef uint8_t *(*stdl_chunk_fn)(const char *bank, int type, int id,
                                  uint32_t *len);

typedef struct stdl_resp_ops {
    STDL_Surface *(*create)(int w, int h);
    void (*free_surface)(STDL_Surface *s);
    int  (*set_key)(STDL_Surface *s, int enable, uint8_t key);
    void (*fill_rect)(STDL_Surface *d, STDL_Rect *r, uint8_t c);
    void (*hline)(STDL_Surface *d, int x1, int x2, int y, uint8_t c);
    void (*vline)(STDL_Surface *d, int x, int y1, int y2, uint8_t c);
    void (*put_pixel)(STDL_Surface *d, int x, int y, uint8_t c);
    uint8_t (*get_pixel)(const STDL_Surface *s, int x, int y);
    void (*points)(STDL_Surface *d, const STDL_Point *p, int n,
                   uint8_t c);
    void (*points_c)(STDL_Surface *d, const STDL_Point *p,
                     const uint8_t *c, int n);
    int  (*blit)(STDL_Surface *src, const STDL_Rect *sr,
                 STDL_Surface *dst, STDL_Rect *dr, unsigned flags);
    STDL_Sprite *(*sprite_from)(const STDL_Surface *s, int fw,
                                uint32_t flags);
    void (*blit_sprite)(STDL_Sprite *spr, int frame, STDL_Surface *d,
                        int x, int y);
    void (*free_sprite)(STDL_Sprite *spr);
    void (*draw_text)(STDL_Surface *d, const STDL_Font *f, int x, int y,
                      const char *t, uint8_t c);
    STDL_Surface *(*from_1bpp)(const uint8_t *bits, int w, int h,
                               uint8_t fg, uint8_t bg);
    STDL_Surface *(*from_indexed8)(const uint8_t *bytes, int w, int h,
                                   int stride, int keycolour);
    void (*remap)(STDL_Surface *s, const uint8_t map[16]);
    int  (*set_colours)(STDL_Surface *s, const STDL_Colour *c, int first,
                        int n);
    void (*hspans)(STDL_Surface *d, const STDL_Span *s, int n, uint8_t c);
    void (*vspans)(STDL_Surface *d, const STDL_Span *s, int n, uint8_t c);
    void (*xor_rect)(STDL_Surface *d, STDL_Rect *r, uint8_t c);
    void (*xor_hline)(STDL_Surface *d, int x1, int x2, int y, uint8_t c);
    void (*xor_pixel)(STDL_Surface *d, int x, int y, uint8_t c);
    void (*xor_hspans)(STDL_Surface *d, const STDL_Span *s, int n,
                       uint8_t c);
    void (*xor_vspans)(STDL_Surface *d, const STDL_Span *s, int n,
                       uint8_t c);
    void (*draw_char)(STDL_Surface *d, const STDL_Font *f, int x, int y,
                      int ch, uint8_t c);
    /* `raster` is STDL_FillPolygon, from polygon.c: a program that
     * draws no polygons links no rasteriser */
    void (*fill_polygon)(STDL_Surface *d, const STDL_Point *pts, int n,
                         uint8_t c, int op, stdl_poly_fn raster);
    void (*blit_indexed8)(STDL_Surface *d, const uint8_t *src, int pitch,
                          int x, int y, int w, int h, const uint8_t *map,
                          unsigned flags);
    STDL_Surface *(*dup)(STDL_Surface *s);
    int  (*create_mask)(STDL_Surface *s, int transparent);
    void (*put_group)(STDL_Surface *s, int x, int y,
                      const uint16_t planes[4], uint16_t mask);
    void (*put_group8)(STDL_Surface *s, int x, int y,
                       const uint8_t planes[4], uint8_t transmask);
    STDL_Tileset *(*tileset_from)(const STDL_Surface *s, int tw, int th);
    void (*blit_tile)(STDL_Tileset *ts, int index, STDL_Surface *d,
                      int x, int y);
    void (*free_tileset)(STDL_Tileset *ts);
} stdl_resp_ops_t;

/*
 * STDL_RESPONSIVE_BANKS (asset8.c): on an 8-plane screen, a bank's
 * 8-plane version of a surface, a sprite, a tileset or a palette
 * (CHUNK_SURFACE, CHUNK_SPRITE, CHUNK_TILESET or CHUNK_PALETTE, whose
 * 256 colours come back as the chunk's payload and its length) at `id`,
 * or NULL where it has none and the 4-plane chunk serves. An option of its own, so a program with the colour and no
 * 256-colour art links none of it. `read` is asset.c's: named in
 * asset8.c, it would link the bank reader into a program with no bank.
 */
typedef struct stdl_resp_banks {
    void *(*load)(const char *bank, int type, int id, uint32_t flags,
                  uint32_t *len, stdl_chunk_fn read);
} resp_banks;

extern const resp_banks *stdl_resp_bank;   /* video.c, so as not to link */

extern const stdl_resp_ops_t *stdl_resp;
#define STDL_IS_RESP(s) ((s)->planes & 8)

/* 4-plane surfaces whatever the screen, without the 8-plane hooks */
STDL_Surface *stdl_surface_create(int w, int h);
STDL_Surface *stdl_surface_from_1bpp(const uint8_t *bits, int w, int h,
                                     uint8_t fg, uint8_t bg);
STDL_Surface *stdl_surface_from_indexed8(const uint8_t *bytes, int w,
                                         int h, int stride, int keycolour);

/* overscan.c: the screen surface's height while a border is open is
 * at most this, when it is not 0 (a tall responsive screen: 240) */
extern int16_t stdl_ovsc_cap;

#endif /* STDL_INTERNAL_H */
