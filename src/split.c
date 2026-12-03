/*
 * STDL - Planar Display Library for Atari ST
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * A split: all sixteen colour registers set again at one line of the
 * picture, so the picture above it shows the palette and the picture
 * from it down sixteen colours of its own.
 *
 * Timer B in event-count mode counts the Shifter's Display Enable, a
 * pulse at the end of each displayed line. It is armed to interrupt a
 * line early, at the end of the line two above the split. The handler
 * loads the sixteen words into registers, polls the timer's count
 * until the line above the split ends, and writes them with one movem
 * in that line's right border and blanking, before the split's first
 * line starts. Written as the interrupt came, a line later, they would
 * land in the split's first line after a varying number of its pixels:
 * the interrupt waits for the instruction it lands in, and saving the
 * registers and loading the words take about 200 cycles more.
 *
 * Before each picture, a prefix on the VBL vector stops the timer,
 * writes the palette's sixteen back and arms the timer again. A prefix
 * rather than a VBL queue slot, as the rasters have: a callback ahead
 * of the slot in TOS's queue (a voice mixer's) can take the beam into
 * the picture, and a count restarted there puts the split lower.
 *
 * The palette is staged while a split is open (palstage.c): a change
 * written from the main loop while the beam was below the split would
 * show there until the next frame. The prefix writes the staged
 * changes first, then all sixteen as staging last wrote them
 * (stdl_pal_shown), over the lower colours the handler left.
 *
 * As with the rasters, a prefix on TOS's 200Hz Timer C handler lowers
 * the CPU's mask inside it, so Timer B is taken while it runs. Timer B
 * has one owner, an open border, the rasters or a split
 * (stdl_timerb_owner), and the teardown is on the terminate path.
 *
 * Its own translation unit: a program without a split does not carry
 * it.
 */

#include "stdl_internal.h"

/* shared with the handlers below */
uint16_t stdl_split_live[16];           /* this frame's lower colours  */
uint8_t stdl_split_count;               /* Timer B armed with: line-1  */
static volatile uint8_t want;           /* line-1 from the next frame  */
volatile uint8_t stdl_split_on;         /* the VBL prefix's switch     */
uint32_t stdl_split_old70, stdl_split_oldtc;
void stdl_split_frame(void);

static uint16_t pend[16];               /* the next frame's, all 16    */
static volatile uint8_t pend_ready;
static uint8_t open_;
static uint32_t old_tb;
static uint8_t old_ier, old_imr;
/* the prefixes stay in their vectors' chains when someone hooked
 * after them, the VBL's switched off: a reopen must not hook again,
 * or the saved vector would be the prefix itself, or a chain back to
 * it, and the first interrupt would loop for ever */
static uint8_t vbl_hooked, tc_hooked;

#ifdef __m68k__
#define MFP_IERA (*(volatile uint8_t *)0xFFFFFA07UL)
#define MFP_IPRA (*(volatile uint8_t *)0xFFFFFA0BUL)
#define MFP_ISRA (*(volatile uint8_t *)0xFFFFFA0FUL)
#define MFP_IMRA (*(volatile uint8_t *)0xFFFFFA13UL)
#define MFP_TBCR (*(volatile uint8_t *)0xFFFFFA1BUL)
#define MFP_TBDR (*(volatile uint8_t *)0xFFFFFA21UL)
#define VEC_TB   (*(volatile uint32_t *)0x120UL)
#define VEC_TC   (*(volatile uint32_t *)0x114UL)
#define VEC_VBL  (*(volatile uint32_t *)0x70UL)
#else
/* tests/host/stubs.c: the MFP's registers by their offset, and the
 * vectors, as plain memory */
#define MFP_IERA stdl_host_mfp[0x07]
#define MFP_IPRA stdl_host_mfp[0x0B]
#define MFP_ISRA stdl_host_mfp[0x0F]
#define MFP_IMRA stdl_host_mfp[0x13]
#define MFP_TBCR stdl_host_mfp[0x1B]
#define MFP_TBDR stdl_host_mfp[0x21]
#define VEC_TB   stdl_host_vec_tb
#define VEC_TC   stdl_host_vec_tc
#define VEC_VBL  stdl_host_vec_vbl
#endif

#ifdef __m68k__
void stdl_split_isr(void);
void stdl_split_vbl(void);
void stdl_split_tc(void);

/*
 * The handler. Ten registers saved, the sixteen words loaded into
 * eight of them, then the wait: after the interrupt the count reads
 * line-1 again (reloaded), until the line above the split ends and it
 * steps down. A handler that came late, after that line had ended,
 * finds it stepped already and writes at once. The wait gives up
 * after 128 reads, a few lines, in case no line ends. Then the timer
 * stops until the next VBL arms it.
 */
__asm__(
"    .text\n"
"    .even\n"
"    .globl " STDL_ASM_SYM(stdl_split_isr) "\n"
STDL_ASM_SYM(stdl_split_isr) ":\n"
"    movem.l %d0-%d7/%a0-%a1,-(%sp)\n"
"    movem.l " STDL_ASM_SYM(stdl_split_live) ",%d2-%d7/%a0-%a1\n"
"    move.b " STDL_ASM_SYM(stdl_split_count) ",%d0\n"
"    moveq  #127,%d1\n"
"1:  cmp.b  0xfffffa21.w,%d0\n"
"    dbne   %d1,1b\n"
"    movem.l %d2-%d7/%a0-%a1,0xffff8240.w\n"
"    move.b #0,0xfffffa1b.w\n"          /* Timer B stopped */
"    movem.l (%sp)+,%d0-%d7/%a0-%a1\n"
"    move.b #0xFE,0xfffffa0f.w\n"       /* Timer B's in-service bit */
"    rte\n"
/* VBL prefix: the frame's restart, then TOS's handler (or whoever's
 * is next in the chain) */
"    .even\n"
"    .globl " STDL_ASM_SYM(stdl_split_vbl) "\n"
STDL_ASM_SYM(stdl_split_vbl) ":\n"
"    tst.b  " STDL_ASM_SYM(stdl_split_on) "\n"
"    beq.s  1f\n"
"    movem.l %d0-%d1/%a0-%a1,-(%sp)\n"
"    jsr    " STDL_ASM_SYM(stdl_split_frame) "\n"
"    movem.l (%sp)+,%d0-%d1/%a0-%a1\n"
"1:  move.l " STDL_ASM_SYM(stdl_split_old70) ",-(%sp)\n"
"    rts\n"
/* Timer C prefix: TOS's handler opened to Timer B, as raster.c's */
"    .even\n"
"    .globl " STDL_ASM_SYM(stdl_split_tc) "\n"
STDL_ASM_SYM(stdl_split_tc) ":\n"
"    move.w #0x2500,%sr\n"
"    move.l " STDL_ASM_SYM(stdl_split_oldtc) ",-(%sp)\n"
"    rts\n"
);
#define ISR ((uint32_t)(uintptr_t)stdl_split_isr)
#define VBL ((uint32_t)(uintptr_t)stdl_split_vbl)
#define TC  ((uint32_t)(uintptr_t)stdl_split_tc)
#else
/* the host has no MFP: the vectors are tokens the tests read */
#define ISR 0x21u
#define VBL 0x22u
#define TC  0x23u
#endif

/* Each frame, before the picture and before TOS's VBL handler: the
 * palette's sixteen back where the handler left the lower ones, a
 * change to the lower ones taken up, and the count restarted, so a
 * frame that ran long cannot carry its position into the next */
void stdl_split_frame(void)
{
    int i;

    MFP_TBCR = 0;
    if (stdl_pal_apply_hook != NULL && stdl_pal_vbl != NULL) {
        stdl_pal_vbl();         /* staged changes, into stdl_pal_shown */
    }
#ifdef __m68k__
    /* the sixteen in two movem, about 150 cycles: gcc's loop of moves
     * took some 830, every frame */
    __asm__ volatile(
        "movem.l " STDL_ASM_SYM(stdl_pal_shown) ",%%d0-%%d7\n\t"
        "movem.l %%d0-%%d7,0xffff8240.w"
        :
        :
        : "d0", "d1", "d2", "d3", "d4", "d5", "d6", "d7", "memory");
#else
    for (i = 0; i < 16; i++) {
        STDL_HWPAL[i] = stdl_pal_shown[i];
    }
#endif
    if (pend_ready) {
        for (i = 0; i < 16; i++) {
            stdl_split_live[i] = pend[i];
        }
        pend_ready = 0;
    }
    stdl_split_count = want;    /* a moved line, from this frame */
    MFP_TBDR = stdl_split_count;
    MFP_TBCR = 8;               /* event count: Display Enable */
}

/* the teardown, here and on the terminate path: vectors and MFP
 * registers only */
static void split_release(void)
{
    uint16_t sr;

    if (!open_) {
        return;
    }
    sr = stdl_int_off();
    stdl_split_on = 0;
    MFP_TBCR = 0;
    MFP_IPRA &= (uint8_t)~0x01;
    MFP_ISRA &= (uint8_t)~0x01;
    MFP_IERA = (uint8_t)((MFP_IERA & ~0x01) | old_ier);
    MFP_IMRA = (uint8_t)((MFP_IMRA & ~0x01) | old_imr);
    VEC_TB = old_tb;
    if (VEC_VBL == VBL) {       /* unless someone hooked it after us */
        VEC_VBL = stdl_split_old70;
        vbl_hooked = 0;
    }
    if (VEC_TC == TC) {
        VEC_TC = stdl_split_oldtc;
        tc_hooked = 0;
    }
    stdl_int_restore(sr);
    open_ = 0;
    stdl_timerb_owner = 0;
    stdl_shutdown_split = NULL;
}

int STDL_OpenSplit(int line)
{
    uint16_t sr;
    int i;

    if (open_) {
        /* moved, from the next frame: the handler of this one compares
         * the count it was armed with */
        if (line < 2 || line > 199) {
            STDL_SetError("bad split line");
            return -1;
        }
        want = (uint8_t)(line - 1);
        return 0;
    }
    if (!stdl.video_set) {
        STDL_SetError("no video mode set");
        return -1;
    }
    if (stdl.mach.mch_cookie >= 0x00020000UL) {
        /* a TT counts ST Low's picture lines as an ST does, but where
         * in a line its event comes has not been measured, nor a
         * Falcon's count at all */
        STDL_SetError("a split needs an ST, STE or Mega STE (not a TT "
                      "or a Falcon)");
        return -1;
    }
    if (stdl_timerb_owner == STDL_TB_BORDER) {
        STDL_SetError("a border is using Timer B");
        return -1;
    }
    if (stdl_timerb_owner == STDL_TB_RASTERS) {
        STDL_SetError("rasters are using Timer B");
        return -1;
    }
    if (line < 2 || line > 199) {
        STDL_SetError("bad split line");
        return -1;
    }
    if (stdl_pal_stage_on(STDL_PAL_STAGE_SPLIT) < 0) {
        return -1;
    }
    /* the lower colours start as the palette, so nothing changes on
     * screen until the program sets them */
    for (i = 0; i < 16; i++) {
        stdl_split_live[i] = pend[i] = stdl_pal_shown[i];
    }
    pend_ready = 0;
    want = (uint8_t)(line - 1);

    sr = stdl_int_off();
    old_tb = VEC_TB;
    old_ier = (uint8_t)(MFP_IERA & 0x01);
    old_imr = (uint8_t)(MFP_IMRA & 0x01);
    if (!tc_hooked) {
        stdl_split_oldtc = VEC_TC;
        VEC_TC = TC;
        tc_hooked = 1;
    }
    if (!vbl_hooked) {
        stdl_split_old70 = VEC_VBL;
        VEC_VBL = VBL;
        vbl_hooked = 1;
    }
    MFP_TBCR = 0;               /* the next VBL starts it */
    VEC_TB = ISR;
    MFP_IERA |= 0x01;
    MFP_IMRA |= 0x01;
    open_ = 1;
    stdl_split_on = 1;
    stdl_timerb_owner = STDL_TB_SPLIT;
    stdl_shutdown_split = split_release;
    stdl_int_restore(sr);
    return 0;
}

int STDL_SetSplitColours(const STDL_Colour *cols, int first, int n)
{
    int i;

    if (!open_ || cols == NULL || first < 0) {
        return 0;
    }
    /* only those set are converted: pend holds the rest still, a copy
     * is all the VBL takes of it. With the flag down, so a VBL landing
     * halfway takes none of them, and all of them at the next */
    pend_ready = 0;
    for (i = 0; i < n && first + i < 16; i++) {
        pend[first + i] = STDL_HWColour(cols[i].r, cols[i].g, cols[i].b);
    }
    pend_ready = 1;
    return 1;
}

void STDL_CloseSplit(void)
{
    if (!open_) {
        return;
    }
    split_release();
    stdl_pal_stage_off(STDL_PAL_STAGE_SPLIT);
    /* the handler may have left the lower colours in the registers
     * this frame, and no VBL puts the palette back now */
    stdl_palette_apply_hw();
}
