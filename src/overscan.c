/*
 * STDL - Planar Display Library for Atari ST
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * STDL_Overscan: border overscan. Top: 228 seamless visible lines.
 * Bottom: 245 seamless visible lines. Both: 273.
 *
 * The GLUE decides between border and picture per scanline by
 * looking at the sync rate. Top: during scanlines 25-33 a 60Hz
 * screen starts its picture at line 34 where a 50Hz one waits for
 * line 63 - show it 60Hz inside that nine-line window, restore
 * 50Hz once the first line has been fetched, and 229 rows fetch,
 * the first (the one fetched at 60Hz while the restore is pinned)
 * showing border colour.
 * Bottom: flick to 60Hz across the border test at the end of
 * picture line 200 and the border never turns on - lines continue
 * to 244.
 *
 * The bottom flick has to fit a window the top one does not. A
 * line whose display starts while the sync rate is 60Hz starts
 * four cycles early and fetches its planes one word out of step
 * (the "+2/-2 line" of the overscan literature), which is what an
 * earlier version of this code showed as a seam at picture line
 * 200: it left 60Hz on until the next line had ended. The GLUE
 * tests for the bottom border at cycle ~502 of frame line 262 and
 * for the start of a 60Hz line at cycle 52 of the next, so 60Hz
 * has to be on across 502 and off again by 564 (line 263's cycle
 * 52) - a 62-cycle window, ~7.7us, which an interrupt cannot hit
 * at every CPU speed and which cycle-counted code hits only on the
 * machine it was counted for.
 *
 * What hits it here is the Shifter's video counter. During the
 * fetch of a line ($ff8209 increments by two every four cycles) it
 * is a position sensor readable to four cycles, and it parks at the
 * next line's start address in between - the ISR reads it to know
 * both which line it is on and where the beam is. From the moment
 * line 262's fetch passes byte 130 (cycle ~326) a short dbra loop
 * runs out the rest of the distance; the counter value picked up by
 * that read selects the loop count from a small table, so the poll
 * loop's own period is not an error. The loop counts come from a
 * calibration at open time that times 7680 iterations of the same
 * dbra against displayed scanlines (Timer B counting Display Enable
 * ends), i.e. against the clock the GLUE itself runs on - a plain
 * ST measures ten cycles a turn, a 16MHz Mega STE five, an
 * accelerator whatever it is. Fixed costs between the read and the
 * writes are the 68000's own instruction times scaled by the same
 * ratio, with the bus cycles of the register writes held at their
 * 8MHz width. The 60Hz write lands at cycle ~456, the 50Hz one at
 * ~533: about thirty cycles clear of each edge of the window, which
 * is what the calibration's residual (under one percent of a
 * 200-cycle delay), the counter's four-cycle grain and a couple of
 * cycles of bus phase add up to with room to spare.
 *
 * A cached CPU (the Mega STE) would run that path cold once a
 * frame, and the difference between cold and warm instruction
 * fetches is bigger than the window; the ISR therefore runs the
 * path once against a scratch byte before it polls, which is the
 * classic demo answer and costs ~250 cycles a frame. Once means all
 * of it, and the table too: the Mega STE's cache has one-word lines
 * and is emptied by every BLiTTER operation, so a warm-up that
 * skips a word leaves that word cold - see the ISR.
 *
 * Nothing else is cycle-counted: Timer A in delay mode hits the top
 * window from the VBL at any CPU speed because it runs off the
 * MFP's own clock, Timer B counting Display Enable events fires on
 * an exact line for the bottom, and every sub-line wait is pinned
 * to hardware events (bounded polls). Cost is one interrupt plus
 * two to three lines of polling per frame for each border, under
 * 1% of an 8MHz frame each - nearly all of it spent waiting on the
 * beam.
 *
 * Cooperative by design, where the classic demo versions of these
 * tricks own the machine: the VBL hook is a register-free prefix
 * on the $70 autovector that forces 50Hz (the safety net - a
 * missed window shows one normal border and recovers), arms the
 * timer and falls through to the original handler, so the TOS VBL
 * queue, screenpt handling and STDL's sound tick keep running; the
 * ISRs end with a software EOI and the only MFP resources claimed
 * are the one timer slot (top: Timer A, vector $134, IERA/IMRA bit
 * 5, plus Timer B's counter with its interrupt left masked;
 * bottom: Timer B, vector $120, IERA/IMRA bit 0).
 *
 * One more vector is borrowed while a border is open: TOS's 200Hz
 * Timer C handler ($114) gets a register-free prefix that lowers
 * the CPU mask to 5 before falling through to it. TOS runs that
 * handler at mask 6 for over two scanlines at a time (EmuTOS
 * measured at ~1140 cycles, once per frame when its fourth-tick
 * work runs), and its phase drifts across the frame by 165 cycles
 * a frame, so any interrupt that has to land on a given line loses
 * a run of frames every twenty seconds - unless it fires two or
 * three lines early and spins, which is what earlier versions did.
 * At mask 5 the MFP delivers the channels above Timer C (Timer A
 * is 13, Timer B 8, the ACIA 6) into the handler instead, so each
 * ISR fires on the line it wants and spends nothing waiting for it.
 * The handler itself does not mind: our ISRs touch only their own
 * state, and under STDL the keyboard path TOS's key-repeat code
 * shares with the ACIA is idle, ikbdsys being ours.
 *
 * Each ISR still guards against being late (a long interrupts-off
 * section, a keyboard byte's handler in progress, or a BLiTTER hog
 * blit - though while a border is open blitter.c asks
 * ovsc_blit_policy() below before every operation, which places
 * it from the beam's position so that no hog blit of STDL's runs
 * into an ISR's window or across the VBL; see there for the
 * estimate, the reserve and the measured cost).
 * The top ISR reads the Shifter's video counter, and if fetching
 * has started the window is gone, so it skips the sync flip
 * entirely rather than glitch mid-frame, counts the miss and shows
 * one normal-bordered frame. The bottom ISR's guard is the same
 * register: it must read line 262's start address when the ISR
 * gets there, and the flick is skipped and counted when it does
 * not, when the counter's phase was lost to a stall, or when line
 * 263 then fails to display.
 *
 * While an ISR runs (including the bounded polls) its in-service
 * bit blocks lower-priority MFP interrupts - the ACIA/IKBD among
 * them - for ~130us once per frame. Harmless, but if a keyboard
 * byte ever drops under stress, look here before suspecting the
 * border code.
 */

#include <stdlib.h>
#include <string.h>
#include "stdl_internal.h"
#include <stdl/stdl_overscan.h>
#include <stdl/stdl_vbl.h>

#ifdef __m68k__

#include <mint/osbind.h>

/* top: 229 rows fetched (frame lines 34-262), the first shows
 * border colour, visible picture is rows 1..228.
 * bottom: 245 rows fetched and visible (picture lines 0-244).
 * both: 274 rows fetched (frame lines 34-307); row 0 hidden,
 * rows 1-273 display - the surface exposes rows 1..273. */
#define TOP_HIDDEN_ROWS   1
#define BOTH_FETCH_ROWS   274
#define MAX_FETCH_BYTES   (BOTH_FETCH_ROWS * STDL_SCREEN_STRIDE)

#define MODE_TOP 1
#define MODE_BOT 2

/* The two things overscan_host.c, the build for a program that runs
 * the machine itself, does its own way: it links no C library, so a
 * page is cleared without memset, and its program sets a Mega STE's
 * speed in the register rather than through STDL_UseMegaSteSpeedup,
 * so the calibration is keyed on what the register says. Here they
 * are what they always were, and this object is unchanged by them. */
#ifndef OVSC_CLEAR
#define OVSC_CLEAR(p)     memset((p), 0, MAX_FETCH_BYTES)
#endif
#ifndef OVSC_SPEED_KEY
#define OVSC_SPEED_KEY()  stdl_megaste_mode
#endif

/* Bottom flick placement, in cycles from the start of frame line
 * 262 as the GLUE counts them (512 per 50Hz line). The line's
 * fetch runs 56..376; the GLUE samples the sync rate for its
 * bottom-border test at ~502 (STF) / ~500 (STE) and for a 60Hz
 * display start at cycle 52 of line 263, i.e. 564. */
#define OVSC_HIT_READ   326     /* the read that first sees fetch
                                 * byte 130 lands here, +4 per table
                                 * slot (two bytes), mid-grain      */
#define OVSC_PARK_READ  384     /* byte 160 (parked) shows from here */
#define OVSC_TICK_READ  400     /* Timer B's count steps here       */
#define OVSC_TEST       500     /* the GLUE's bottom-border test:
                                 * 500 on an STE, 502 on an STF. The
                                 * 60Hz pulse is centred a cycle
                                 * before it, so the 60Hz write is
                                 * at ~491 on a plain ST and ~495 at
                                 * 16MHz, the 50Hz one at ~507/503:
                                 * past the test, and before line
                                 * 263 begins - the real GLUE fixes
                                 * the line's length and the frame's
                                 * end at the boundary, not at cycle
                                 * 52 as emulated, and a 50Hz write
                                 * into line 263 leaves the Shifter's
                                 * plane phase a word out for the
                                 * rest of the frame                */
#define OVSC_NOP_CPU    (4 * 16) /* ladder step: one nop            */
#define OVSC_PAIR_CPU   (28 * 16) /* 60Hz write to 50Hz write: the
                                 * move, a dbra falling through, the
                                 * move - measured 28 on a plain ST */
#define OVSC_AFTER      6       /* the 50Hz write's target past the
                                 * test: inside (test, boundary)    */
#define OVSC_LEAD       0       /* see stdl_ovsc_lead               */
#define OVSC_SEARCH_LO  486     /* the test search: first position  */
#define OVSC_SEARCH_HI  530     /* ...last, in steps of 2; frames   */
#define OVSC_SEARCH_K   3       /* that must open at a position     */
#define OVSC_SEARCH_PAD 2       /* cycles past the first opener     */
/* Fixed costs, x16: from the poll's last read to the 60Hz write in
 * counter mode (TB) and tick mode (TT), between the writes (TM),
 * and half a poll period for the reads that catch an edge rather
 * than a value (PARK: the counter's parking, TICK: Timer B's step).
 * Each has a CPU part in plain-ST cycles, scaled by the measured
 * turn / 192, and a bus part the register accesses spend at 8MHz
 * whatever the CPU does. Measured in Hatari with zeroed tables at
 * 8 and 16MHz, see the ISR comment. */
#define OVSC_TB_CPU     (90 * 16)
#define OVSC_TB_BUS     (8 * 16)
#define OVSC_TT_CPU     (7 * 16)
#define OVSC_TT_BUS     (25 * 16)
#define OVSC_PARK_CPU   (0 * 16)
#define OVSC_PARK_BUS   (0 * 16)
#define OVSC_TICK_CPU   (15 * 16)
#define OVSC_TICK_BUS   (1 * 16)
/* a loop's first turn follows the table read in bus phase and
 * costs four cycles less than the rest; the first loop only, the
 * second's count load is a register move */
#define OVSC_FIRST_TURN (4 * 16)
#define OVSC_SPIN       7680    /* calibration turns: 150 lines on
                                 * a plain ST, the slowest case, so
                                 * it always ends inside the picture */
#define OVSC_C16_8MHZ   192     /* dbra turn on a plain ST, x16: 10
                                 * cycles rounded up to the 4-cycle
                                 * bus slot                         */
/* the stopwatch: Timer B in delay mode at 26us a tick from 255,
 * started at ~34/500 by the top ISR (top only) or at ~262/560 by
 * the bottom ISR (combined), read by a VBL prefix that ran on
 * time. Measured in Hatari at 83 and 135 (the same on ST, STE and
 * Mega STE - it is MFP time, not CPU cycles), and set one higher
 * so a tick of start phase never reads as early and disables the
 * correction: an on-time frame then arms Timer A a tick early at
 * most, a third of a line of extra spin. */
#define OVSC_TBREF_TOP  84
#define OVSC_TBREF_BOTH 136

uint32_t stdl_ovsc_old70;    /* original $70 vector, read by asm  */
uint32_t stdl_ovsc_oldtc;    /* original $114 vector, read by asm */
uint8_t  stdl_ovsc_tbref;    /* Timer B stopwatch reading the VBL
                              * prefix expects when it ran on time */
uint8_t  stdl_ovsc_tbarm;    /* what the top ISR arms Timer B with:
                              * a DE count for the bottom ISR, or 0
                              * for the stopwatch                  */
uint8_t  stdl_ovsc_tbseen;   /* last stopwatch reading (diagnostic) */
uint8_t  stdl_ovsc_tacnt;    /* the count the prefix armed Timer A
                              * with, which its ISR's lateness guard
                              * is relative to                    */
uint8_t  stdl_ovsc_blit;     /* the machine has a BLiTTER: the ISRs
                              * may pause it across a flick      */
uint8_t  stdl_ovsc_bpaused;  /* ...and did, so resume it on exit  */
uint8_t  stdl_ovsc_tbn;      /* the count Timer B was armed with
                              * this frame (event mode): it reads
                              * that at the ISR, one less per line
                              * end after, so a line is identified
                              * by its value, not by "the next step"
                              */
uint8_t  stdl_ovsc_topok;    /* this frame's top border opened:    */
uint8_t  stdl_ovsc_botok;    /* ...and bottom; the beam estimate   */
                             /* reads them (each ISR sets its own) */
uint8_t  stdl_ovsc_bhi;      /* screen base bytes the top ISR      */
uint8_t  stdl_ovsc_bmid;     /* compares the video counter against */
/*
 * The second page's bytes, when double-buffered; a copy of the
 * first otherwise. The ISR accepts either, because on the frame
 * where a flip takes effect the counter reads one page while the
 * variable says the other - measured as exactly one failed border
 * per flip when only one base was accepted, which is fifty a second
 * and plainly visible. Both values are a page start, so accepting
 * two of them keeps the check's meaning: the beam is at the top of
 * a frame, not somewhere in the middle of one.
 */
uint8_t  stdl_ovsc_bhi2;
uint8_t  stdl_ovsc_bmid2;
uint32_t stdl_ovsc_missed;   /* frames whose flip was skipped      */

/* bottom ISR data: dbra turns before the 60Hz write, indexed by
 * the fetch byte the poll caught line 262 at (slot 0 = byte 130,
 * one slot per two bytes, slot 15 = parked at 160); turns between
 * the writes; the address bytes of frame line 262's first word,
 * which the counter shows while parked after line 261; and the
 * byte the warm-up pass writes to. Everything the ISR reads from
 * the warm-up to its 50Hz write is defined in the asm below, in
 * the same block as its code, not here: see "the hot set" there. */
extern uint16_t stdl_ovsc_n1[32];   /* [0..15] turns, [16..31] ladder */
uint16_t stdl_ovsc_test = OVSC_TEST;
uint8_t  stdl_ovsc_wide;       /* probe only: the first version's
                                * shape, 60Hz at test-44, 50Hz at
                                * test+33 via a dbra between the
                                * writes - the known-bad reference
                                * for the slip metric              */ /* the GLUE test cycle the pulse is
                                * centred on; a probe may move it   */
/* placement diagnostic for the hardware probe: with stdl_ovsc_diag
 * set, the ISR counts polls from its 50Hz write until the counter
 * leaves its parked value at line 263's fetch start (cycle 56), so
 * the probe sees how far before the line boundary the restore
 * landed - the quantity the Shifter's plane phase depends on, which
 * no line length or register reflects (a slipped frame reads
 * exactly like a good one to every timing measurement tried). A
 * poll is 12-16 cycles on a plain ST, so the count is coarse per
 * frame but its distribution over a hundred is not. 255 = never
 * moved within the bound (the border did not open) */
uint8_t  stdl_ovsc_diag;
uint8_t  stdl_ovsc_dpolls, stdl_ovsc_dfirst, stdl_ovsc_dlast;
extern uint16_t stdl_ovsc_n2;
extern uint16_t stdl_ovsc_n2t;  /* tick mode: turns between the writes */
uint16_t stdl_ovsc_postn;    /* poll bound for line 263's DE end     */
extern uint16_t stdl_ovsc_waitn; /* poll bound of ~8 lines, any wait */
extern uint8_t  stdl_ovsc_tick; /* 1 = time from Timer B, not the counter */
extern uint8_t  stdl_ovsc_l262lo;
extern uint8_t  stdl_ovsc_l262mid;
extern uint8_t  stdl_ovsc_scratch;
/* the CPU runs from a cache (a Mega STE at 16MHz with it on, or an
 * accelerator): the calibrated dbra turn is quicker than the 8MHz
 * bus could fetch it. The ISR then reads the whole flick table in
 * before it polls. Set with the tables. */
extern uint8_t  stdl_ovsc_cached;
/* probe only: 0 puts back the warm-up this library had before the
 * cache was understood - the tail of the flick from slot 15, no
 * table read-in - so that one binary can compare the two
 * (tests/hatari/ovcache.c) */
extern uint8_t  stdl_ovsc_prime;
/* a dbra turn quicker than this (x16, 9 cycles) is running from a
 * cache: a plain ST's is 12 cycles (192) and a 16MHz Mega STE with
 * its cache off measures the same, the bus being the limit, while
 * with it on it measures 5 (80) */
#define OVSC_CACHED_C16 144
/* the calibration's raw measurement, kept for the hardware probe
 * (tests/hatari/ovprobe.c): the polls spent finding the vertical
 * blank and then the first Display Enable event after it, the
 * event counter before and after the spin, the displayed lines
 * that gives, the turn cost x16 it became, the counter-liveness
 * verdict and how many measurements it took */
uint16_t stdl_ovsc_cal_gap, stdl_ovsc_cal_wait;
uint16_t stdl_ovsc_cal_v0, stdl_ovsc_cal_v1;
uint16_t stdl_ovsc_cal_lines, stdl_ovsc_cal_c;
uint8_t  stdl_ovsc_cal_live, stdl_ovsc_cal_try;
uint8_t  stdl_ovsc_cal_off[5];  /* the liveness check's five samples */
/* the flick path measured on this machine, in counter bytes x16
 * (a byte is two cycles): the fixed cost from the poll's read to
 * the counter read after the 50Hz write, a dbra turn, the first
 * turn's discount (signed), a nop; how many samples went in; and
 * whether the tables were built from them or from the plain ST's
 * scaled constants */
uint16_t stdl_ovsc_mF, stdl_ovsc_mTURN, stdl_ovsc_mNOP;
int16_t  stdl_ovsc_mFIRST;
uint16_t stdl_ovsc_msamples;
uint8_t  stdl_ovsc_measured;
/* the counter's lead on the emulated model, reported for the probe
 * and not yet applied: an STE that prefetches moves its counter
 * before cycle 56, and every counter-placed write then lands that
 * much earlier against the GLUE than the model says. pre_cyc is the
 * moving time of a line as this poll measures it (not yet agreeing
 * with the emulator's 320), pre the excess in bytes */
uint8_t  stdl_ovsc_pre;
uint16_t stdl_ovsc_pre_cyc, stdl_ovsc_pre_np, stdl_ovsc_pre_nm;
/* the counter's lead on the emulated model, in cycles: a byte that
 * Hatari returns from a read at cycle X is returned this much
 * earlier by the hardware. Found by sweep on a Mega STE (the
 * self-measured tables, exact in the emulator, placed the 50Hz edge
 * 12-16 cycles early there, with the counter's moving fraction and
 * the measured costs both checking out); applied to the measured
 * tables only, since the scaled ones carry a cancelling error in
 * their 16MHz cost scaling. A probe can set it. */
int16_t  stdl_ovsc_lead = OVSC_LEAD;
/* the GLUE test position found at open time (0 = not searched);
 * see ovsc_search() */
uint16_t stdl_ovsc_found;
uint16_t stdl_ovsc_search_frames;
uint16_t stdl_ovsc_pre_parks;
static uint8_t pre_buf[256];

static void *buf_alloc;
static uint8_t *buf;                /* page given to the hardware */
static uint8_t *buf_base;           /* first page, aligned start  */
static uint8_t *draw;               /* the one being drawn into  */
static uint8_t *buf2_alloc;         /* second page, DOUBLEBUF    */
static uint8_t *page2;              /* its 256-aligned start     */

/*
 * Which page the video counter is walking right now.
 *
 * With two pages the base the hardware fetches from changes a frame
 * after the register write, and the border ISRs run before the main
 * line resumes from its wait - so a variable saying "the displayed
 * page" is stale for exactly one frame, every frame, and the beam
 * estimate is then wrong by the distance between the pages. The
 * counter is never ambiguous: the two pages are separate
 * allocations, so the address itself says which one. This costs a
 * compare against a decision that already costs hundreds of cycles.
 */
static __inline__ uintptr_t live_base(uintptr_t addr)
{
    if (page2 != NULL && addr >= (uintptr_t)page2
        && addr < (uintptr_t)page2 + MAX_FETCH_BYTES) {
        return (uintptr_t)page2;
    }
    return (uintptr_t)buf_base;
}
static uint32_t old_ta_vec;      /* original $134 and $120 vectors */
static uint32_t old_tb_vec;
static uint32_t old_tc_vec;      /* original $114 (Timer C) vector   */
static uint8_t  old_sync;        /* sync rate before the first open */
static uint8_t  old_ier;         /* previous IERA/IMRA state of both */
static uint8_t  old_imr;         /* timer bits (0x21 mask)           */
static int      mode;            /* MODE_TOP | MODE_BOT */
static int      c16;             /* calibrated dbra turn, x16, or 0 */
static int      cal_mode = -1;   /* speed mode it was taken at       */

#define MFP_IERA (*(volatile uint8_t *)0xFFFFFA07UL)
#define MFP_IPRA (*(volatile uint8_t *)0xFFFFFA0BUL)
#define MFP_ISRA (*(volatile uint8_t *)0xFFFFFA0FUL)
#define MFP_IMRA (*(volatile uint8_t *)0xFFFFFA13UL)
#define MFP_TACR (*(volatile uint8_t *)0xFFFFFA19UL)
#define MFP_TBCR (*(volatile uint8_t *)0xFFFFFA1BUL)
#define MFP_TBDR (*(volatile uint8_t *)0xFFFFFA21UL)
#define SYNC_REG STDL_SYNC_REG
#define VEC_VBL  (*(volatile uint32_t *)0x70UL)
#define VEC_TA   (*(volatile uint32_t *)0x134UL)
#define VEC_TB   (*(volatile uint32_t *)0x120UL)
#define VEC_TC   (*(volatile uint32_t *)0x114UL)

/* 16x16 multiply and 32/16 divide on the 68000's own instructions:
 * promoted to int, gcc 4.6 calls __mulsi3 and __udivsi3 for these,
 * 300-700 cycles a time, and the blit policy runs them per
 * operation. The divide's quotient has to fit a word. */
static __inline__ uint32_t ovsc_mulu(uint16_t a, uint16_t b)
{
    uint32_t r = a;

    __asm__("mulu.w %1,%0" : "+d"(r) : "d"(b));
    return r;
}

static __inline__ uint16_t ovsc_divu(uint32_t a, uint16_t b)
{
    __asm__("divu.w %1,%0" : "+d"(a) : "d"(b));
    return (uint16_t)a;
}

__asm__(
"    .text\n"
"    .even\n"

/* -- top border (and combined) ------------------------------------ */
/* VBL prefix: 50Hz safety, then Timer A armed to fire at line
 * ~32.2 - 100 ticks of 20.3us from a VBL taken on time, fewer
 * from one taken late. The VBL is level 4 and TOS's Timer C
 * handler, even opened up (see the prefix below), still runs above
 * it for over two lines at a time, so a few frames in every
 * thousand see this prefix up to two lines late, which a fixed
 * count would pass straight on to Timer A. The ISR that closed the
 * previous frame left Timer B running as a stopwatch (delay mode,
 * 26us ticks), and its reading against the on-time value says how
 * late: each late tick is 1.28 of Timer A's, so the count drops by
 * the lateness plus a quarter. Readings out of range (the previous
 * frame skipped, the first frame after opening) count as on time.
 * Both timers are then stopped, Timer A restarted, and Timer B set
 * running as a stopwatch again, so the blit policy can place the
 * beam through the blank before the picture. That restart is
 * compensated the same way: it starts from 253 less the lateness,
 * which reads as a stopwatch started at the frame's first line
 * whether this prefix ran on time or two lines late (mask at 7
 * from the reading to the restart, or Timer C could still slip in
 * between them and delay the restart by its whole handler,
 * uncompensated); the VBL's own level 4 is put back for TOS's
 * handler. */
STDL_ASM_SYM(stdl_ovsc_vbl_top) ":\n"
"    move.w #0x2700,%sr\n"
"    move.b #2,0xffff820a.w\n"
"    movem.l %d0-%d2,-(%sp)\n"
"    move.b 0xfffffa21.w,%d1\n"
"    move.b %d1," STDL_ASM_SYM(stdl_ovsc_tbseen) "\n"
"    move.b " STDL_ASM_SYM(stdl_ovsc_tbref) ",%d0\n"
"    sub.b  %d1,%d0\n"
"    bmi.s  1f\n"
"    cmp.b  #12,%d0\n"
"    bls.s  2f\n"
"1:  moveq  #0,%d0\n"
"2:  move.b %d0,%d2\n"
"    move.b %d0,%d1\n"
"    lsr.b  #2,%d1\n"
"    add.b  %d1,%d0\n"
"    moveq  #100,%d1\n"
"    sub.b  %d0,%d1\n"
"    move.b %d1," STDL_ASM_SYM(stdl_ovsc_tacnt) "\n"
"    clr.b  0xfffffa19.w\n"
"    clr.b  0xfffffa1b.w\n"
"    move.b %d1,0xfffffa1f.w\n"
"    move.b #4,0xfffffa19.w\n"
"    not.b  %d2\n"
"    subq.b #2,%d2\n"
"    move.b %d2,0xfffffa21.w\n"
"    move.b #5,0xfffffa1b.w\n"
"    movem.l (%sp)+,%d0-%d2\n"
"    move.w #0x2400,%sr\n"
"    move.l " STDL_ASM_SYM(stdl_ovsc_old70) ",-(%sp)\n"
"    rts\n"
"\n"
/* Timer A ISR, serving top-only and combined modes alike. Two
 * lateness guards decide whether the window is still open before
 * anything touches the sync rate:
 *
 * 1. The timer itself is the clock. In delay mode it reloads and
 *    keeps counting after firing, so its data register reads as
 *    the armed count minus the ticks since the scheduled fire at
 *    line ~32.2 - a delivery delayed past what the window can
 *    absorb (a blit that could not be interrupted, an
 *    interrupts-off stretch) shows as a low count. 4 ticks = a
 *    line and a quarter of grace keeps the 60Hz write ahead of the
 *    test at line 33. The count is whatever the prefix armed,
 *    fewer than 100 after a late VBL, so the guard is relative.
 * 2. The video counter must still sit at the base - if fetching
 *    has started the frame is displaying, and a sync flip now
 *    would glitch it. This also catches a delivery so late the
 *    timer count has wrapped back into range.
 *
 * On time, 60Hz starts the picture at line 34 and Timer B, silent
 * in event-count mode, pins the 50Hz restore into the blanking gap
 * after line 34 - anywhere between that line's display end and
 * line 35's start at 60Hz, a 184-cycle window the poll cannot
 * miss, so line 34 is the only row fetched at 60Hz timing and the
 * surface starts at row 1. Timer B is then re-armed: in the
 * combined mode to count DE ends up to the end of frame line 260,
 * which chains into the bottom ISR; top-only, as the stopwatch the
 * VBL prefix reads. A late delivery or a timed-out pin skips the
 * flip and counts the miss; the top border is then closed for the
 * frame, so in the combined mode Timer B is armed to count DE ends
 * from line 63 instead (198 of them reach line 260, and the
 * bottom still opens), and top-only it is left cleared so the next
 * prefix reads no stopwatch and arms Timer A plainly. */
"    .even\n"
STDL_ASM_SYM(stdl_ovsc_ta) ":\n"
"    movem.l %d0-%d2/%a0,-(%sp)\n"
"    bsr    stdl_ovsc_bpause\n"
"    move.b 0xfffffa1f.w,%d0\n"
"    clr.b  0xfffffa19.w\n"
"    move.b " STDL_ASM_SYM(stdl_ovsc_tacnt) ",%d1\n"
"    subq.b #4,%d1\n"
"    cmp.b  %d1,%d0\n"
"    blo    ovsc_ta_late\n"
"    move.b 0xffff8205.w,%d0\n"
"    move.b 0xffff8207.w,%d1\n"
"    cmp.b  " STDL_ASM_SYM(stdl_ovsc_bhi) ",%d0\n"
"    bne.s  2f\n"
"    cmp.b  " STDL_ASM_SYM(stdl_ovsc_bmid) ",%d1\n"
"    beq.s  3f\n"
"2:  cmp.b  " STDL_ASM_SYM(stdl_ovsc_bhi2) ",%d0\n"
"    bne    ovsc_ta_late\n"
"    cmp.b  " STDL_ASM_SYM(stdl_ovsc_bmid2) ",%d1\n"
"    bne    ovsc_ta_late\n"
"3:  tst.b  0xffff8209.w\n"
"    bne    ovsc_ta_late\n"
"    clr.b  0xffff820a.w\n"
"    lea    0xfffffa21.w,%a0\n"
"    clr.b  0xfffffa1b.w\n"
"    move.b #200,(%a0)\n"
"    move.b #8,0xfffffa1b.w\n"
"    bsr    stdl_ovsc_wait_de\n"
"    bmi    ovsc_ta_fail\n"
"    move.b #2,0xffff820a.w\n"
"    st     " STDL_ASM_SYM(stdl_ovsc_topok) "\n"
"    clr.b  0xfffffa1b.w\n"
"    move.b " STDL_ASM_SYM(stdl_ovsc_tbarm) ",%d1\n"
"    beq.s  1f\n"
"    move.b %d1,(%a0)\n"
"    move.b %d1," STDL_ASM_SYM(stdl_ovsc_tbn) "\n"
"    move.b #8,0xfffffa1b.w\n"
"    bra    ovsc_ta_out\n"
"1:  move.b #255,(%a0)\n"
"    move.b #5,0xfffffa1b.w\n"
"ovsc_ta_out:\n"
"    bsr    stdl_ovsc_bresume\n"
"    move.b #0xDF,0xfffffa0f.w\n"
"    movem.l (%sp)+,%d0-%d2/%a0\n"
"    rte\n"
"ovsc_ta_fail:\n"
"    move.b #2,0xffff820a.w\n"
"ovsc_ta_late:\n"
"    addq.l #1," STDL_ASM_SYM(stdl_ovsc_missed) "\n"
"    clr.b  " STDL_ASM_SYM(stdl_ovsc_topok) "\n"
"    clr.b  0xfffffa1b.w\n"
"    move.b " STDL_ASM_SYM(stdl_ovsc_tbarm) ",%d1\n"
"    beq.s  1f\n"
"    move.b #198,0xfffffa21.w\n"
"    move.b #198," STDL_ASM_SYM(stdl_ovsc_tbn) "\n"
"    move.b #8,0xfffffa1b.w\n"
"    bra    ovsc_ta_out\n"
"1:  move.b #255,0xfffffa21.w\n"
"    move.b #5,0xfffffa1b.w\n"
"    bra    ovsc_ta_out\n"
"\n"

/* -- Timer C prefix ------------------------------------------------ */
/* Lower the CPU mask inside TOS's 200Hz handler so the border
 * timers (MFP channels 13 and 8, above Timer C's 5) are taken while
 * it runs. The handler's own rte restores the interrupted mask.
 * Touches no registers. */
"    .even\n"
STDL_ASM_SYM(stdl_ovsc_tc) ":\n"
"    move.w #0x2500,%sr\n"
"    move.l " STDL_ASM_SYM(stdl_ovsc_oldtc) ",-(%sp)\n"
"    rts\n"
"\n"

/* -- bottom border ------------------------------------------------- */
/* VBL prefix: 50Hz safety, re-arm Timer B to fire after 198
 * displayed lines - two lines before the end of the picture. */
"    .even\n"
STDL_ASM_SYM(stdl_ovsc_vbl_bot) ":\n"
"    move.b #2,0xffff820a.w\n"
"    clr.b  0xfffffa1b.w\n"
"    move.b #198,0xfffffa21.w\n"
"    move.b #198," STDL_ASM_SYM(stdl_ovsc_tbn) "\n"
"    move.b #8,0xfffffa1b.w\n"
"    move.l " STDL_ASM_SYM(stdl_ovsc_old70) ",-(%sp)\n"
"    rts\n"
"\n"
/* Timer B ISR, at the end of picture line 197 (frame line 260).
 * That is a line earlier than it needs to be: with Timer C's
 * handler opened up (see the prefix above) the interrupt is taken
 * within a long instruction or a keyboard byte's handler, a few
 * hundred cycles at most, and from line 260 the ISR can be more
 * than a line late and still find the counter parked at line 262's
 * start address, which is what it polls for first (both bytes: the
 * low one alone recurs a line earlier). Not finding it within the
 * bound means the ISR is later still, and the frame is skipped.
 * Then the flick path runs once against a scratch byte (the
 * warm-up: a cached CPU fetches it cold otherwise, and
 * cold-versus-warm is wider than the window), and the polls
 * begin.
 *
 * The warm-up has to fetch every word the real pass will, and on a
 * Mega STE that is a stricter demand than it looks. Its cache is
 * 8192 lines of one word each, direct-mapped, and the whole of it
 * is emptied whenever another bus master takes the bus - every
 * BLiTTER operation - while any word the CPU reads or writes
 * replaces the line it maps to. So by the time this ISR runs, the
 * frame's drawing has decided what is cold, word by word, and a
 * missed word costs a 16MHz CPU up to a whole 8MHz bus slot. This
 * warm-up used to enter the path at the table read with slot 15's
 * entries, which left the poll's branch target, the nops slot 15
 * skips, and both table words of the slot the poll actually caught
 * to be fetched cold inside the timed path. On a real Mega STE at
 * 16MHz with the cache on, a frame that so much as cleared and set
 * the cache bit opened the border 30 times in 150, one BLiTTER
 * operation of one word 25, a 16-row fill 43; with the cache off,
 * 150 every time (tests/hatari/ovcache.c). Hatari's Mega STE takes
 * the tick path, which reads no table, and cannot show it.
 *
 * Hence, on a cached CPU: all 32 table words are read in at the
 * head, while the ISR is early anyway; the warm pass runs the whole
 * path from the poll's entry - a threshold the first read is
 * already past, a table of zeros, so no turns and every rung of the
 * ladder; and between the warm pass and the 50Hz write nothing
 * touches memory outside this block, which holds the code, the
 * tables and the variables together so that no two of them can map
 * to the same line, whatever the link order. That rules out the
 * stack too: the flick returns through a4, not rts, because a push
 * can land on a line the timed path is about to read, and where the
 * stack is depends on what was interrupted.
 *
 * The flick itself is a short 60Hz pulse: a register write, two
 * nops, a register write - 16 cycles on a plain ST, 8 at 16MHz -
 * placed so the GLUE's bottom-border test (cycle 500 on an STE,
 * 502 on an STF) falls inside it and the 50Hz write still lands
 * before line 262 ends. It has to: real hardware fixes the next
 * line's length and the frame's end at the line boundary, and a
 * 50Hz write that arrives in line 263 leaves the Shifter's plane
 * phase a word out for the rest of the frame - every colour wrong,
 * every shape in place - which Hatari, rendering from the counter,
 * cannot show. (The first version restored 50Hz 21 cycles into
 * line 263, clean in the emulator, and did exactly that on a Mega
 * STE.) The window is a few cycles wide, so the placement is
 * exact to the bus slot.
 *
 * Counter mode: wait for the counter to leave its parked value,
 * then for line 262's fetch to pass byte 130 - the cheapest loop
 * there is, the counter minus base-plus-2 goes negative exactly
 * there - and hand the byte offset to the flick as the table
 * index: a dbra count for the bulk of the distance and a ladder
 * entry, a jump into zero to three nops, for the residual, so the
 * write lands within four cycles of its target from any of the
 * sixteen read positions (measured in Hatari: 492 on every frame,
 * ST and STE alike). Byte 160 is the counter parked again at the
 * end of the line: a stall ate the moving phase, and that slot of
 * the table is timed from the parking edge instead.
 *
 * Tick mode (the open-time check found the counter does not move
 * mid-line, which no ST should do but an emulator's 16MHz mode
 * does): wait for line 262's own Display Enable end on Timer B -
 * by its count, armed at a known value each frame and one less per
 * line end, not by "the next step": the emulator's counter parks a
 * line early, the parked-address poll then passes on line 261, and
 * the next step is 261's end, which put the pulse a line early on
 * most frames - and time the pulse from that read, at the cost of
 * the poll period as jitter, a 14-cycle spread at 16MHz. This path
 * exists so an emulator still shows a border.
 *
 * Afterwards line 263 has to end with a DE event - Timer B reading
 * its count for that line, so an event from the wrong line cannot
 * pass - or the border did not open and the frame is counted;
 * Timer B is then restarted
 * as the stopwatch the top's VBL prefix reads (harmless in
 * bottom-only mode, whose prefix re-arms it anyway).
 *
 * From the poll's last read to the 60Hz write the paths are
 * sub/bmi/and/move/move/dbra-exit/jmp/nops/move (counter mode) and
 * bne/move/dbra-exit/move (tick mode): the fixed costs
 * ovsc_table() scales. Change an instruction and re-measure them:
 * OVZERO.FLG beside the probe zeroes the tables, and the sync-write
 * trace then shows each read position's own cost. */
"    .even\n"
STDL_ASM_SYM(stdl_ovsc_tb) ":\n"
"    movem.l %d0-%d7/%a0-%a4,-(%sp)\n"
"    bsr    stdl_ovsc_bpause\n"
/* the table read in, 32 words, on a cached CPU only: early, while
 * the ISR waits for line 261 to end anyway, and before the variables
 * are loaded, since it takes every data register */
"    move.b " STDL_ASM_SYM(stdl_ovsc_cached) ",%d0\n"
"    and.b  " STDL_ASM_SYM(stdl_ovsc_prime) ",%d0\n"
"    beq.s  1f\n"
"    movem.l " STDL_ASM_SYM(stdl_ovsc_n1) ",%d0-%d7\n"
"    movem.l " STDL_ASM_SYM(stdl_ovsc_n1) "+32,%d0-%d7\n"
"1:  moveq  #0,%d6\n"
"    moveq  #2,%d7\n"
"    lea    0xfffffa21.w,%a0\n"
"    lea    0xffff8209.w,%a1\n"
"    move.b " STDL_ASM_SYM(stdl_ovsc_l262lo) ",%d0\n"
"    move.b " STDL_ASM_SYM(stdl_ovsc_l262mid) ",%d1\n"
"    move.w " STDL_ASM_SYM(stdl_ovsc_waitn) ",%d2\n"
"1:  cmp.b  (%a1),%d0\n"
"    bne.s  2f\n"
"    cmp.b  0xffff8207.w,%d1\n"
"    beq.s  3f\n"
"2:  dbra   %d2,1b\n"
"    bra    ovsc_tb_late\n"
"3:  move.w " STDL_ASM_SYM(stdl_ovsc_n2) ",%d3\n"
"    move.w " STDL_ASM_SYM(stdl_ovsc_n2t) ",%d4\n"
"    lea    " STDL_ASM_SYM(stdl_ovsc_scratch) ",%a2\n"
"    tst.b  " STDL_ASM_SYM(stdl_ovsc_tick) "\n"
"    bne    ovsc_tb_tick_warm\n"
"    tst.b  " STDL_ASM_SYM(stdl_ovsc_prime) "\n"
"    beq.s  4f\n"
/* the warm pass: the whole path from the poll, which exits on its
 * first read (the threshold is the counter now plus 64, and the
 * counter moves a few bytes at most before that read), into a table
 * of zeros - no turns, all three nops. d4 keeps line 262's byte; it
 * is tick mode's, and this is counter mode */
"    move.b %d0,%d4\n"
"    move.b (%a1),%d0\n"
"    add.b  #64,%d0\n"
"    lea    ovsc_zeros,%a3\n"
"    lea    5f(%pc),%a4\n"
"    bra    " STDL_ASM_SYM(stdl_ovsc_flick) "\n"
"5:  move.b %d4,%d0\n"
"    bra.s  6f\n"
/* prime off: the warm-up as it was, the tail from slot 15 */
"4:  lea    " STDL_ASM_SYM(stdl_ovsc_n1) ",%a3\n"
"    moveq  #30,%d1\n"
"    lea    6f(%pc),%a4\n"
"    bra    ovsc_flick_tail\n"
"6:  lea    " STDL_ASM_SYM(stdl_ovsc_n1) ",%a3\n"
"    lea    0xffff820a.w,%a2\n"
"    move.w #127,%d2\n"
"1:  cmp.b  (%a1),%d0\n"
"    bne.s  2f\n"
"    dbra   %d2,1b\n"
"    bra    ovsc_tb_late\n"
"2:  addq.b #2,%d0\n"
"    lea    1f(%pc),%a4\n"
"    bra    " STDL_ASM_SYM(stdl_ovsc_flick) "\n"
"1:  tst.w  %d1\n"
"    bmi    ovsc_tb_late\n"
"    bra    ovsc_tb_check\n"
"ovsc_tb_tick_warm:\n"
"    bra    9f\n"
"ovsc_tb_tick:\n"
"    move.w #127,%d2\n"
"    move.b " STDL_ASM_SYM(stdl_ovsc_tbn) ",%d1\n"
"    subq.b #2,%d1\n"
"8:  cmp.b  (%a0),%d1\n"
"    beq.s  9f\n"
"    dbra   %d2,8b\n"
"    bra    ovsc_tb_late\n"
"9:  move.w %d4,%d2\n"
"10: dbra   %d2,10b\n"
"    move.b %d6,(%a2)\n"
"    move.w %d3,%d2\n"
"6:  dbra   %d2,6b\n"
"    move.b %d7,(%a2)\n"
"    cmp.l  #0xffff820a,%a2\n"
"    beq    ovsc_tb_check\n"
"    lea    0xffff820a.w,%a2\n"
"    bra    ovsc_tb_tick\n"
"ovsc_tb_check:\n"
"    tst.b  " STDL_ASM_SYM(stdl_ovsc_diag) "\n"
"    beq.s  11f\n"
"    move.b (%a1),%d1\n"
"    move.b %d1," STDL_ASM_SYM(stdl_ovsc_dfirst) "\n"
"    moveq  #0,%d2\n"
"12: cmp.b  (%a1),%d1\n"
"    bne.s  13f\n"
"    addq.w #1,%d2\n"
"    cmp.w  #254,%d2\n"
"    bne.s  12b\n"
"13: move.b %d2," STDL_ASM_SYM(stdl_ovsc_dpolls) "\n"
"    move.b (%a1)," STDL_ASM_SYM(stdl_ovsc_dlast) "\n"
"11: move.w " STDL_ASM_SYM(stdl_ovsc_postn) ",%d2\n"
"    move.b " STDL_ASM_SYM(stdl_ovsc_tbn) ",%d1\n"
"    subq.b #3,%d1\n"
"    bsr    stdl_ovsc_wait_val\n"
"    bmi    ovsc_tb_late\n"
"    st     " STDL_ASM_SYM(stdl_ovsc_botok) "\n"
"ovsc_tb_out:\n"
"    bsr    stdl_ovsc_bresume\n"
"    clr.b  0xfffffa1b.w\n"
"    move.b #255,0xfffffa21.w\n"
"    move.b #5,0xfffffa1b.w\n"
"    move.b #0xFE,0xfffffa0f.w\n"
"    movem.l (%sp)+,%d0-%d7/%a0-%a4\n"
"    rte\n"
"ovsc_tb_late:\n"
"    addq.l #1," STDL_ASM_SYM(stdl_ovsc_missed) "\n"
"    clr.b  " STDL_ASM_SYM(stdl_ovsc_botok) "\n"
"    bra    ovsc_tb_out\n"
"\n"
/* The poll and the flick, shared by the ISR and the calibration
 * that measures it. In: d0 = the byte the counter's low byte is
 * compared against (the ISR: line 262's start plus 2, so the loop
 * ends when the fetch passes byte 130; the calibration: 100 less,
 * so it ends at byte 30 with the same arithmetic), a1 = $ff8209,
 * a2 = where the two writes go, a3 = the tables, d3 = turns
 * between the writes, d6 = 0, d7 = 2, a4 = where to return to.
 * Out: d1 = the table slot
 * times 2, or negative when the counter never got there, and d2 =
 * the counter's low byte read straight after the 50Hz write - the
 * calibration's clock; in the ISR the counter is parked by then
 * and the read is harmless. Registers d1, d2, d5 are clobbered.
 * The tail entry runs everything after the poll, for the old
 * warm-up (stdl_ovsc_prime off). Entered by bra and left by jmp
 * (a4), so a call writes nothing to the stack: see the ISR. */
STDL_ASM_SYM(stdl_ovsc_flick) ":\n"
"    move.w #63,%d2\n"
"3:  move.b (%a1),%d1\n"
"    sub.b  %d0,%d1\n"
"    bmi.s  4f\n"
"    dbra   %d2,3b\n"
"    moveq  #-1,%d1\n"
"    jmp    (%a4)\n"
"4:  and.w  #0x3e,%d1\n"
"ovsc_flick_tail:\n"
"    move.w 0(%a3,%d1.w),%d2\n"
"    move.w 32(%a3,%d1.w),%d5\n"
"5:  dbra   %d2,5b\n"
"    jmp    7f(%pc,%d5.w)\n"
"7:  nop\n"
"    nop\n"
"    nop\n"
"    move.b %d6,(%a2)\n"
"    move.w %d3,%d2\n"
"6:  dbra   %d2,6b\n"
"    move.b %d7,(%a2)\n"
"    move.b (%a1),%d2\n"
"    jmp    (%a4)\n"
"\n"
/* void stdl_ovsc_burst(uint8_t *buf, int n): n reads of the
 * counter's low byte back to back into buf - 24 cycles apart on a
 * plain ST, the bus alone between them */
STDL_ASM_SYM(stdl_ovsc_burst) ":\n"
"    move.l 4(%sp),%a1\n"
"    move.l 8(%sp),%d0\n"
"    subq.l #1,%d0\n"
"    lea    0xffff8209.w,%a0\n"
"1:  move.b (%a0),(%a1)+\n"
"    dbra   %d0,1b\n"
"    rts\n"
"\n"
/* long stdl_ovsc_sample(const uint16_t *table, int n2): one
 * calibration sample of the flick path. Waits for the counter to
 * park (two reads a few cycles apart equal: the end of a line, or
 * the blank), then to move (the next fetch's start), then runs the
 * poll and the flick against the scratch byte with the given
 * tables and turns. Returns the slot times 2 in bits 16-20, the
 * threshold byte in bits 8-15 and the counter byte after the write
 * in bits 0-7, or -1. Interrupts must be off. */
STDL_ASM_SYM(stdl_ovsc_sample) ":\n"
"    movem.l %d2-%d7/%a2-%a4,-(%sp)\n"
"    move.l 40(%sp),%a3\n"
"    move.w 46(%sp),%d3\n"
"    lea    0xffff8209.w,%a1\n"
"    lea    " STDL_ASM_SYM(stdl_ovsc_scratch) ",%a2\n"
"    moveq  #0,%d6\n"
"    moveq  #2,%d7\n"
"    move.w #4000,%d4\n"
"1:  move.b (%a1),%d0\n"
"    nop\n"
"    nop\n"
"    nop\n"
"    nop\n"
"    cmp.b  (%a1),%d0\n"
"    beq.s  2f\n"
"    dbra   %d4,1b\n"
"    bra.s  9f\n"
"2:  move.w #-1,%d4\n"
"3:  cmp.b  (%a1),%d0\n"
"    bne.s  4f\n"
"    dbra   %d4,3b\n"
"    bra.s  9f\n"
"4:  sub.b  #98,%d0\n"
"    lea    5f(%pc),%a4\n"
"    bra    " STDL_ASM_SYM(stdl_ovsc_flick) "\n"
"5:  tst.w  %d1\n"
"    bmi.s  9f\n"
"    and.l  #0xff,%d2\n"
"    and.l  #0xff,%d0\n"
"    lsl.l  #8,%d0\n"
"    or.l   %d2,%d0\n"
"    and.l  #0x3e,%d1\n"
"    swap   %d1\n"
"    or.l   %d1,%d0\n"
"    bra.s  10f\n"
"9:  moveq  #-1,%d0\n"
"10: movem.l (%sp)+,%d2-%d7/%a2-%a4\n"
"    rts\n"
"\n"

/* Pause a shared-mode BLiTTER operation for the length of a flick,
 * and resume it afterwards. Only on a machine that has one (the
 * registers bus-error otherwise). Writing 0 to the busy bit stops
 * the transfer where it is without ending it - busy still reads 1,
 * so the driver's poll keeps waiting - and writing 1 continues it.
 * Resume only what was running, and only while its line count says
 * it has not finished: a finished blit restarted with a count of
 * zero runs 65536 lines. Uses d1 and the flags. */
"stdl_ovsc_bpause:\n"
"    tst.b  " STDL_ASM_SYM(stdl_ovsc_blit) "\n"
"    beq.s  1f\n"
"    move.b 0xffff8a3c.w,%d1\n"
"    bpl.s  1f\n"
"    bclr   #7,0xffff8a3c.w\n"
"    st     " STDL_ASM_SYM(stdl_ovsc_bpaused) "\n"
"1:  rts\n"
"\n"
"stdl_ovsc_bresume:\n"
"    tst.b  " STDL_ASM_SYM(stdl_ovsc_bpaused) "\n"
"    beq.s  1f\n"
"    clr.b  " STDL_ASM_SYM(stdl_ovsc_bpaused) "\n"
"    tst.w  0xffff8a38.w\n"
"    beq.s  1f\n"
"    bset   #7,0xffff8a3c.w\n"
"1:  rts\n"
"\n"
/* Wait for Timer B to tick: the end of the next displayed line.
 * Bounded (about eight lines, see stdl_ovsc_waitn) so a missed
 * window can never hang the machine or hold off the VBL; returns N
 * set on timeout, N clear on success. The _n entry takes the bound
 * in d2 for waits that know how soon the tick is due. */
"stdl_ovsc_wait_de:\n"
"    move.w " STDL_ASM_SYM(stdl_ovsc_waitn) ",%d2\n"
"    move.b (%a0),%d1\n"
"1:  cmp.b  (%a0),%d1\n"
"    bne.s  2f\n"
"    dbra   %d2,1b\n"
"2:  tst.w  %d2\n"
"    rts\n"
/* Wait for Timer B to read the value in d1, the count that
 * identifies a particular line's end - the bottom ISR uses it for
 * line 263's, so a pulse that fell a line early cannot pass the
 * check on line 262's own event (it did, and the miss counter read
 * zero with the border closed). Bound in d2; N on timeout. */
"stdl_ovsc_wait_val:\n"
"1:  cmp.b  (%a0),%d1\n"
"    beq.s  2f\n"
"    dbra   %d2,1b\n"
"2:  tst.w  %d2\n"
"    rts\n"
"\n"

/* Calibration loop: the flick's dbra, run for the count on the
 * stack. Same instruction, same two-word self-loop, so it takes the
 * same time per turn in the ISR's cache state as here. */
"    .even\n"
STDL_ASM_SYM(stdl_ovsc_spin) ":\n"
"    move.l 4(%sp),%d0\n"
"1:  dbra   %d0,1b\n"
"    rts\n"
"\n"
/* The bottom ISR's hot set: everything it reads between the table
 * read-in and its 50Hz write that is not an I/O register. Here in
 * the code's own section, a few hundred bytes from the code, rather
 * than in .bss wherever the linker puts it: the Mega STE's cache
 * maps each word to one of 8192 lines by address bits 1-13, so two
 * words 16K apart evict each other, and a variable that happened to
 * share a line with a word of the flick would empty it on every
 * read - every frame, on the slots it shares, for one link order
 * and not another. Within one block under 16K nothing can. Written
 * by the C above (TOS does not protect text). */
"    .even\n"
"    .globl " STDL_ASM_SYM(stdl_ovsc_n1) "\n"
STDL_ASM_SYM(stdl_ovsc_n1) ":\n"
"    .skip  64\n"
"ovsc_zeros:\n"                     /* the warm pass's table */
"    .skip  64\n"
"    .globl " STDL_ASM_SYM(stdl_ovsc_n2) "\n"
STDL_ASM_SYM(stdl_ovsc_n2) ":\n"
"    .skip  2\n"
"    .globl " STDL_ASM_SYM(stdl_ovsc_n2t) "\n"
STDL_ASM_SYM(stdl_ovsc_n2t) ":\n"
"    .skip  2\n"
"    .globl " STDL_ASM_SYM(stdl_ovsc_waitn) "\n"
STDL_ASM_SYM(stdl_ovsc_waitn) ":\n"
"    .skip  2\n"
"    .globl " STDL_ASM_SYM(stdl_ovsc_l262lo) "\n"
STDL_ASM_SYM(stdl_ovsc_l262lo) ":\n"
"    .skip  1\n"
"    .globl " STDL_ASM_SYM(stdl_ovsc_l262mid) "\n"
STDL_ASM_SYM(stdl_ovsc_l262mid) ":\n"
"    .skip  1\n"
"    .globl " STDL_ASM_SYM(stdl_ovsc_tick) "\n"
STDL_ASM_SYM(stdl_ovsc_tick) ":\n"
"    .skip  1\n"
"    .globl " STDL_ASM_SYM(stdl_ovsc_cached) "\n"
STDL_ASM_SYM(stdl_ovsc_cached) ":\n"
"    .skip  1\n"
"    .globl " STDL_ASM_SYM(stdl_ovsc_prime) "\n"
STDL_ASM_SYM(stdl_ovsc_prime) ":\n"
"    .byte  1\n"
"    .globl " STDL_ASM_SYM(stdl_ovsc_scratch) "\n"
STDL_ASM_SYM(stdl_ovsc_scratch) ":\n"
"    .skip  1\n"
"    .even\n"
);

extern void stdl_ovsc_vbl_top(void);
extern void stdl_ovsc_vbl_bot(void);
extern void stdl_ovsc_ta(void);
extern void stdl_ovsc_tb(void);
extern void stdl_ovsc_tc(void);
extern void stdl_ovsc_spin(int turns);
extern long stdl_ovsc_sample(const uint16_t *table, int n2);
extern void stdl_ovsc_burst(uint8_t *buf, int n);

/*
 * Time the flick's dbra against displayed scanlines. Timer B counts
 * Display Enable ends, one per picture line of exactly 512 cycles
 * while the sync rate is 50Hz and no border trick is running -
 * interrupts are off, so none is. The picture's start is found
 * from the events themselves rather than from the VBL: the counter
 * stands still through the 113-line vertical blank and nowhere
 * else, so a run of polls without an event is the blank, and the
 * event that ends it is line 63's. (The first version took TOS's
 * frame counter for the frame start and the first event after it
 * for line 63, and on one machine that put the spin at the end of
 * the picture: seven lines counted for seventy-five, every table
 * ten times too long.) The spin then runs 150 lines on a plain ST
 * (the slowest machine there is) and fewer on anything faster,
 * ending inside the 200-line picture, and the events it spanned
 * bound its length to one line either way. The middle of that
 * bound is the estimate: a third of a percent at 8MHz, two thirds
 * at 16MHz, on a delay of ~200 cycles - well under the window's
 * margins. A count outside what any ST can produce (fewer than 20
 * lines, or more than the picture holds) is measured again, up to
 * three times, before the plain ST's numbers are used instead.
 * Costs one to two frames with interrupts masked, once per open.
 * Returns the cycles per turn x16, or 0 when no displayed line was
 * seen.
 */
static int ovsc_counter_live(int c);

#define OVSC_CAL_GAP     300     /* polls without an event = the blank
                                  * (a line is 25-70 polls, the blank
                                  * 113 lines)                       */
#define OVSC_CAL_LIMIT   60000L  /* polls before giving up: frames    */

static int ovsc_calibrate(int *live)
{
    uint16_t sr;
    int try, v0, v1, lines = 0, gap;
    long i;
    uint32_t r = 0;

    sr = stdl_int_off();
    MFP_TBCR = 0;
    MFP_TBDR = 255;
    MFP_TBCR = 8;
    for (try = 0; try < 3; try++) {
        /* the blank: no event for OVSC_CAL_GAP polls */
        v0 = MFP_TBDR;
        gap = 0;
        for (i = 0; i < OVSC_CAL_LIMIT; i++) {
            v1 = MFP_TBDR;
            if (v1 != v0) {
                v0 = v1;
                gap = 0;
            } else if (++gap >= OVSC_CAL_GAP) {
                break;
            }
        }
        stdl_ovsc_cal_gap = (uint16_t)((i > 65535L) ? 65535L : i);
        /* line 63's end: the first event after it */
        for (i = 0; i < OVSC_CAL_LIMIT && MFP_TBDR == v0; i++) {
        }
        stdl_ovsc_cal_wait = (uint16_t)((i > 65535L) ? 65535L : i);
        stdl_ovsc_cal_try = (uint8_t)(try + 1);
        if (i >= OVSC_CAL_LIMIT) {
            lines = 0;
            break;
        }
        v0 = MFP_TBDR;
        stdl_ovsc_spin(OVSC_SPIN);
        v1 = MFP_TBDR;
        lines = (v0 - v1) & 0xFF;
        stdl_ovsc_cal_v0 = (uint16_t)v0;
        stdl_ovsc_cal_v1 = (uint16_t)v1;
        stdl_ovsc_cal_lines = (uint16_t)lines;
        if (lines >= 20 && lines <= 199) {
            break;
        }
    }
    if (lines < 20 || lines > 199) {
        r = 0;
        *live = 1;
    } else {
        /* the spin took between lines*512 and (lines+1)*512 cycles */
        r = ((uint32_t)(2 * lines + 1) * 256UL * 16UL) / OVSC_SPIN;
        *live = ovsc_counter_live((int)r);
    }
    stdl_ovsc_cal_c = (uint16_t)r;
    stdl_ovsc_cal_live = (uint8_t)*live;
    MFP_TBCR = 0;
    MFP_IPRA = (uint8_t)~0x01;              /* drop the pending B */
    stdl_int_restore(sr);
    return (int)r;
}

/*
 * Measure the flick path on this machine instead of scaling the
 * plain ST's instruction costs: a 16MHz CPU on an 8MHz bus with a
 * cache does not simply halve them (measured: the counter path
 * placed its writes over plus or minus five cycles on a Mega STE
 * where the emulator shows none). The sampler runs the very
 * instruction sequence the ISR uses, against a scratch byte, on
 * picture lines where the counter still moves, and reads the
 * counter straight after the write; the counter is then the clock,
 * in steps of two bytes per four cycles. Four table settings give
 * the fixed path, a turn, the first turn's discount and a nop, in
 * counter bytes x16. Up to 32 samples each, a line a sample, under
 * a frame in all with interrupts off. Anything outside what an ST
 * can produce leaves the scaled tables in place.
 */
static long ovsc_measure_one(int n, int pad, int want)
{
    uint16_t table[32];
    int i, k = 0;
    long sum = 0;

    for (i = 0; i < 16; i++) {
        table[i] = (uint16_t)n;
        table[16 + i] = (uint16_t)((3 - pad) * 2);
    }
    for (i = 0; i < want * 4 && k < want; i++) {
        long r = stdl_ovsc_sample(table, 0);
        int slot2, thr, after, oread, oafter, cost;

        if (r < 0) {
            continue;
        }
        if (i < 4) {
            continue;                       /* cold cache: warm-up only */
        }
        slot2 = (int)((r >> 16) & 0x3e);
        thr = (int)((r >> 8) & 0xff);
        after = (int)(r & 0xff);
        oread = 30 + slot2;                 /* the byte the poll saw */
        oafter = (after - (thr + 98)) & 0xff;
        cost = oafter - oread;
        if (cost < 4 || cost > 140) {
            continue;                       /* not within the line */
        }
        sum += cost;
        k++;
    }
    stdl_ovsc_msamples = (uint16_t)(stdl_ovsc_msamples + k);
    return (k >= 8) ? (sum * 16) / k : -1;
}

/* how much of a line the counter spends moving: 320 of 512 cycles
 * when the fetch starts at cycle 56 as emulated; an STE that
 * prefetches starts earlier and moves longer. A burst of reads back
 * to back over several lines, sorted into parked runs and moving
 * runs, gives the fraction with no cycle reference in it, and the
 * excess over 320 cycles, in bytes, is how far every counter-placed
 * write lands ahead of the GLUE. A read is 24 cycles on a plain ST
 * and the runs' ends quantise to that, averaged over the lines. */
static void ovsc_measure_pre(void)
{
    uint16_t sr;
    int i, gap, v0, v1, k;
    long parked = 0, moving, cyc;
    int parks = 0, in_park = 0;

    sr = stdl_int_off();
    MFP_TBCR = 0;
    MFP_TBDR = 255;
    MFP_TBCR = 8;
    /* the blank, then line 63's end: the burst that follows stays
     * inside the picture (256 reads are eleven lines on a plain ST,
     * fewer on anything faster) */
    v0 = MFP_TBDR;
    gap = 0;
    for (i = 0; i < OVSC_CAL_LIMIT; i++) {
        v1 = MFP_TBDR;
        if (v1 != v0) {
            v0 = v1;
            gap = 0;
        } else if (++gap >= OVSC_CAL_GAP) {
            break;
        }
    }
    for (i = 0; i < OVSC_CAL_LIMIT && MFP_TBDR == v0; i++) {
    }
    stdl_ovsc_burst(pre_buf, 32);           /* warm the loop */
    stdl_ovsc_burst(pre_buf, 256);
    MFP_TBCR = 0;
    MFP_IPRA = (uint8_t)~0x01;
    stdl_int_restore(sr);
    /* a run of equal reads is a park; the read that opened it (the
     * last one to differ) was parked too, so each run is one read
     * longer than the equal reads in it */
    for (k = 1; k < 256; k++) {
        if (pre_buf[k] == pre_buf[k - 1]) {
            if (!in_park) {
                in_park = 1;
                parks++;
                parked++;
            }
            parked++;
        } else {
            in_park = 0;
        }
    }
    moving = 256 - parked;
    stdl_ovsc_pre = 0;
    stdl_ovsc_pre_np = (uint16_t)parked;
    stdl_ovsc_pre_nm = (uint16_t)moving;
    stdl_ovsc_pre_parks = (uint16_t)parks;
    stdl_ovsc_pre_cyc = 0;
    if (parks >= 2 && moving > 0 && i < OVSC_CAL_LIMIT) {
        cyc = (moving * 512L) / 256;
        stdl_ovsc_pre_cyc = (uint16_t)cyc;
        if (cyc > 322 && cyc < 400) {
            stdl_ovsc_pre = (uint8_t)((cyc - 320) / 2);
        }
    }
}

static int ovsc_measure(void)
{
    uint16_t sr;
    long s0, s1, s2, s3, turn, nop, first;

    stdl_ovsc_msamples = 0;
    sr = stdl_int_off();
    s0 = ovsc_measure_one(0, 0, 32);
    s1 = ovsc_measure_one(4, 0, 32);
    s2 = ovsc_measure_one(8, 0, 32);
    s3 = ovsc_measure_one(0, 3, 32);
    stdl_int_restore(sr);
    if (s0 < 0 || s1 < 0 || s2 < 0 || s3 < 0) {
        return 0;
    }
    turn = (s2 - s1) / 4;
    first = s1 - s0 - 4 * turn;
    nop = (s3 - s0) / 3;
    /* a turn is 10-12 cycles on any ST, 5-6 bytes, and never under
     * two or over ten; a nop a third of that; the fixed path 30 to
     * 120 bytes */
    if (turn < 2 * 16 || turn > 10 * 16 || nop < 8 || nop > 4 * 16
        || s0 < 10 * 16 || s0 > 120 * 16 || first > 2 * 16
        || first < -6 * 16) {
        return 0;
    }
    stdl_ovsc_mF = (uint16_t)s0;
    stdl_ovsc_mTURN = (uint16_t)turn;
    stdl_ovsc_mFIRST = (int16_t)first;
    stdl_ovsc_mNOP = (uint16_t)nop;
    return 1;
}

/* the tables from the measured costs: the 50Hz write's target in
 * counter bytes, less the read slot's own byte and the fixed path,
 * in turns and nops */
static void ovsc_table_measured(int c)
{
    const long F = stdl_ovsc_mF, T = stdl_ovsc_mTURN;
    const long FI = stdl_ovsc_mFIRST, NP = stdl_ovsc_mNOP;
    /* the counter read after the write is the next bus cycle, ~8
     * cycles past it at any CPU speed (the bus is 8MHz): the write
     * is that much before the measured cost's end */
    const long rd = 8L * 16;
    (void)c;
    const long pair = (OVSC_PAIR_CPU * (long)c) / 192;
    long t50, tw, need, rem;
    int i, n, pad;

    t50 = stdl_ovsc_wide
        ? ((long)stdl_ovsc_test - 44) * 16 + pair
        : ((long)stdl_ovsc_test + OVSC_AFTER) * 16;
    /* a read at cycle X sees the byte fetched at X-64: the line's
     * fetch starts at 56 and the read's bus cycle sees the count as
     * it was 8 cycles before (the same mapping the slot positions
     * OVSC_HIT_READ encodes: byte 130 from cycle 326) */
    tw = (t50 + rd - 64L * 16 + (long)stdl_ovsc_lead * 16) / 2;
    for (i = 0; i < 16; i++) {
        long hit = (i < 15) ? (130 + 2 * i) * 16L : 164 * 16L;
        need = tw - hit - F;
        if (need < 0) {
            need = 0;
        }
        n = (int)(need / T);
        if (n >= 1) {
            n = (int)((need - FI) / T);
            rem = need - FI - n * T;
        } else {
            rem = need;
        }
        pad = (int)((rem + NP / 2) / NP);
        if (pad > 3) {
            pad = 3;
        }
        if (pad < 0) {
            pad = 0;
        }
        stdl_ovsc_n1[i] = (uint16_t)n;
        stdl_ovsc_n1[16 + i] = (uint16_t)((3 - pad) * 2);
    }
}

/*
 * Fill the flick's tables for a dbra turn of c/16 cycles. Costs
 * between the poll's last read and the writes are the flick path's
 * instruction times on an 8MHz 68000 (see the asm) scaled by
 * c/160, plus the register writes' bus cycles at their fixed width.
 * The poll's read that first sees fetch byte 136+2i lands at cycle
 * 338+4i (mid-grain); the 60Hz write is aimed at OVSC_T1 and the
 * 50Hz one at OVSC_T2 from there, rounding to the nearest turn and
 * never below zero - a late catch (a stall lengthened the poll)
 * just gets both writes proportionally later, still inside the
 * windows up to byte 158.
 */
static void ovsc_table(int c)
{
    const int tb = (OVSC_TB_CPU * c) / 192 + OVSC_TB_BUS;
    const int tt = (OVSC_TT_CPU * c) / 192 + OVSC_TT_BUS;
    const int nop = (OVSC_NOP_CPU * c) / 192;
    const int first = (OVSC_FIRST_TURN * c) / 192;
    /* the 60Hz write's target: the pulse centred a cycle before the
     * test, whatever the CPU makes of its two nops */
    /* the 60Hz write early enough that only the 50Hz edge needs
     * precision: the pulse ends OVSC_AFTER past the test, whatever
     * the CPU makes of the instructions between the writes */
    const int pair = (OVSC_PAIR_CPU * c) / 192;
    const int t1 = stdl_ovsc_wide
                 ? ((int)stdl_ovsc_test - 44) * 16
                 : ((int)stdl_ovsc_test + OVSC_AFTER) * 16 - pair;
    int i, n, pad, hit, want;

    stdl_ovsc_cached = (uint8_t)(c < OVSC_CACHED_C16);
    for (i = 0; i < 16; i++) {
        hit = (i < 15) ? (OVSC_HIT_READ + 4 * i) * 16
                       : OVSC_PARK_READ * 16
                         + (OVSC_PARK_CPU * c) / 192 + OVSC_PARK_BUS;
        want = t1 - hit - tb;
        n = want / c;
        if (n >= 1) {
            want += first;
            n = want / c;
        }
        if (n < 0) {
            n = 0;
            want = 0;
        }
        /* the residual, in nops: 0..3, the ladder's four entries */
        pad = (want - n * c + nop / 2) / nop;
        if (pad > 3) {
            pad = 3;
        }
        stdl_ovsc_n1[i] = (uint16_t)n;
        stdl_ovsc_n1[16 + i] = (uint16_t)((3 - pad) * 2);
    }
    /* tick mode: the turns from the read that sees Timer B step to
     * the 60Hz write; no ladder, the poll period is the jitter; the
     * 60Hz edge moves earlier by the turns that widen the pulse */
    hit = OVSC_TICK_READ * 16 + (OVSC_TICK_CPU * c) / 192 + OVSC_TICK_BUS;
    n = (t1 - (int)stdl_ovsc_n2 * c - hit - tt + c / 2) / c;
    stdl_ovsc_n2t = (uint16_t)((n < 0) ? 0 : n);
    /* the first version's 77-cycle gap for the wide shape: the
     * move/dbra-exit/move between the writes costs ~26 plain-ST
     * cycles plus two bus slots, the rest is turns. Tick mode widens
     * its pulse by ~16 cycles of turns instead: its 60Hz edge has
     * room before the test and its jitter needs it */
    n = stdl_ovsc_wide
      ? (77 * 16 - (26 * 16 * c) / 192 - 2 * 16 + c / 2) / c
      : (stdl_ovsc_tick ? (16 * 16 + c / 2) / c : 0);
    stdl_ovsc_n2 = (uint16_t)((n < 0) ? 0 : n);
    /* the check that line 263 displayed: ~1300 plain-ST cycles of
     * polling, a line and a half, in this CPU's turns */
    stdl_ovsc_postn = (uint16_t)((40 * 192) / c);
    if (stdl_ovsc_measured) {
        ovsc_table_measured(c);
    }
}

/*
 * Reseed the Shifter's plane phase. A sync-rate pulse that ends in
 * the next line leaves the phase rotated - every colour wrong - and
 * on hardware the rotation survives the program's exit and a
 * resolution change to medium: the desktop came back rotated after
 * a probe ran the old placement. A moment of hi-res is what the
 * left-border trick does at every line's end on a colour monitor,
 * so it is safe, and switching the Shifter to one plane and back is
 * the demo-era reset - verified on a Mega STE: the same probe run
 * with this at its end left the desktop right. Every final close
 * does it, so no program can leave the desktop rotated whatever
 * happened while its borders were open, and both paths wait for the
 * blanking first: done mid-picture it did not take (a game that
 * quit with its borders open left a Mega STE's desktop rotated;
 * closing them first, which waited, did not).
 */
static void ovsc_shifter_reseed(void)
{
    volatile uint8_t *res = (volatile uint8_t *)0xFFFF8260UL;
    uint16_t sr;
    uint8_t old;

    sr = stdl_int_off();
    old = *res;
    *res = 2;
    stdl_ovsc_spin((60 * 16) / (c16 ? c16 : OVSC_C16_8MHZ));
    *res = old;
    stdl_int_restore(sr);
}

void stdl_ovsc_shifter_reset(void)
{
    STDL_WaitVBL();
    ovsc_shifter_reseed();
}

/* for the probe: rebuild the tables after changing stdl_ovsc_test */
void stdl_ovsc_retable(void)
{
    if (c16 != 0) {
        ovsc_table(c16);
    }
}

/*
 * Where is the GLUE's bottom-border test, in the counter's terms?
 * Not a constant of the machine: on a Mega STE it moved eight
 * cycles between two boots with identical tables (the GLUE and the
 * MMU come up in one of several relative phases - the emulator's
 * "wakeup states" - and the counter is the MMU's), and the
 * emulator's model sits at yet another offset from the hardware.
 * So with the border armed, the pulse is tried from an early
 * position upward, two cycles a step, and the first position at
 * which the ISR reports the border open on OVSC_SEARCH_K frames
 * running is where the 50Hz edge has just cleared the test; the
 * pulse is then placed OVSC_SEARCH_PAD past it - inside the line
 * on any machine, since the line's end is a fixed ten cycles or so
 * past the test on all of them. Four frames a position, so a
 * typical search (five positions) shows the border flickering for
 * a third of a second the first time it opens; a search that finds
 * nothing leaves the default. Once per process, counter path only:
 * the timed path's jitter is wider than the window it would find.
 */
static void ovsc_search(void)
{
    int t, k, f, found = 0;

    stdl_ovsc_search_frames = 0;
    for (t = OVSC_SEARCH_LO; t <= OVSC_SEARCH_HI && !found; t += 2) {
        stdl_ovsc_test = (uint16_t)t;
        ovsc_table(c16);
        STDL_WaitVBL();                     /* the tables take effect */
        stdl_ovsc_search_frames++;
        for (k = 0, f = 0; f < OVSC_SEARCH_K; f++) {
            STDL_WaitVBL();
            stdl_ovsc_search_frames++;
            if (stdl_ovsc_botok) {
                k++;
            }
        }
        if (k == OVSC_SEARCH_K) {
            found = t;
        }
    }
    stdl_ovsc_found = (uint16_t)found;
    stdl_ovsc_test = (uint16_t)(found ? found + OVSC_SEARCH_PAD : OVSC_TEST);
    ovsc_table(c16);
    stdl_ovsc_missed = 0;                   /* the search's own misses
                                             * are part of opening */
}

/*
 * Is the video counter readable as a position while a line is
 * being fetched? On every ST it is: $ff8209 advances two bytes per
 * four cycles from cycle 56 to 376. An emulator's 16MHz mode may
 * only model the parked values, and the ISR then has to time from
 * Timer B instead. Wait for a line end, then for the next fetch to
 * begin, run ~180 plain-ST cycles into it and read: a live counter
 * is still moving, mid-line. Three lines, majority. Interrupts are
 * off and Timer B counts DE ends, as left by the calibration.
 */
static int ovsc_counter_live(int c)
{
    volatile uint8_t *vc = (volatile uint8_t *)0xFFFF8209UL;
    uint8_t burst[32];
    int k, i, live = 0;
    uint8_t v, p;

    (void)c;
    for (k = 0; k < 5; k++) {
        int moving = 0, fast = 0;

        v = MFP_TBDR;
        for (i = 0; i < 8000 && MFP_TBDR == v; i++) {
        }
        p = *vc;
        for (i = 0; i < 400 && *vc == p; i++) {
        }
        /* 32 reads back to back, register-only, so their spacing
         * is the bus and nothing else: 24 cycles on a plain ST (the
         * counter steps 12 bytes a read), less on a faster one */
        __asm__ volatile(
            "    lea    0xffff8209.w,%%a0\n"
            "    move.l %0,%%a1\n"
            "    moveq  #31,%%d0\n"
            "1:  move.b (%%a0),(%%a1)+\n"
            "    dbra   %%d0,1b\n"
            : : "g"(burst) : "d0", "a0", "a1", "memory");
        for (i = 1; i < 32; i++) {
            int step = (uint8_t)(burst[i] - burst[i - 1]);
            if (step >= 2 && step <= 12) {
                moving++;
            } else if (step > 12 && step < 128) {
                fast++;                     /* an emulator's double-
                                             * speed counter: 16 a read */
            }
        }
        stdl_ovsc_cal_off[k] = (uint8_t)((moving << 3) | (fast > 7 ? 7 : fast));
        if (moving >= 6 && fast == 0) {
            live++;
        }
    }
    return live >= 3;
}

/*
 * Where is the beam? A frame line, 0..312, good to about a line.
 * During the picture the video counter says: it walks the tall
 * buffer a row per line, and parks at the next row's start between
 * lines. Parked at the buffer's start or end it says only "in the
 * blank", and Timer B fills that in: while a border is open it runs
 * as a stopwatch (delay mode, 209 cycles a tick, 0.408 lines) from
 * the point that ended the picture - restarted at the VBL prefix in
 * the top modes, so the blank splits at the VBL into an "after"
 * segment counted from the last ISR and a "before" one counted
 * from the prefix, told apart by the reading (a fresh restart reads
 * above 160, the after-picture segment never does). Bottom-only
 * mode keeps Timer B counting lines instead, and there the blank
 * is answered with its worst case; the only window is at the end
 * of the picture, so that costs nothing.
 */
/* the ISR windows, frame lines, wrapping at the frame */
#define OVSC_WIN_TOP_S   30
#define OVSC_WIN_TOP_E   36
#define OVSC_WIN_BOT_S   259
#define OVSC_WIN_BOT_E   265
#define OVSC_WIN_VBL_S   310
#define OVSC_WIN_VBL_E   1
#define OVSC_FRAME_LINES 313
/* lines kept clear before a window: the estimate's grain, two to
 * three lines from the decision to the blit's first bus cycle (the
 * driver's register writes, the poll, the next plane's call) and a
 * Timer C tick landing in between, over two lines on its heavy
 * beat. Measured in the emulator under continuous full-screen
 * blitting: pieces placed with two lines to spare started inside
 * the window once every few hundred frames, four lines left a few
 * frames in two thousand, six left the opening frame alone. Each
 * line costs the blitter one idle line per window it is asked
 * across, about 2% of fill throughput between four and six. */
#define OVSC_RESERVE     6

/* This frame's picture is what its borders made it: a border that
 * failed to open leaves the counter parked at row 200 or 245, and
 * read against the open layout that is a line in the picture when
 * the beam is anywhere in the blank. */
static __inline__ int pic_first(void)
{
    return ((mode & MODE_TOP) && stdl_ovsc_topok) ? 34 : 63;
}

static __inline__ uintptr_t pic_end(uintptr_t base)
{
    int rows = 200;

    if ((mode & MODE_TOP) && stdl_ovsc_topok) {
        rows = 229;
    }
    if ((mode & MODE_BOT) && stdl_ovsc_botok) {
        rows += 45;
    }
    return base + ((uintptr_t)rows << 7) + ((uintptr_t)rows << 5);
}

/* the counter address at which the reserve before the next window
 * begins, for a beam at `addr` in the picture: the bottom window
 * while the beam is above it, else the VBL's (top modes) or the
 * frame's end (bottom-only: nothing to protect after the bottom) */
static uintptr_t pic_win_addr(uintptr_t addr, uintptr_t base)
{
    /* rows from row 0 to the reserve's start, times 160, for a
     * picture starting at line 34 or 63 */
    static const uint16_t bot_open = (OVSC_WIN_BOT_S - OVSC_RESERVE - 34)
                                     * STDL_SCREEN_STRIDE;
    static const uint16_t bot_closed = (OVSC_WIN_BOT_S - OVSC_RESERVE - 63)
                                       * STDL_SCREEN_STRIDE;
    static const uint16_t vbl_open = (OVSC_WIN_VBL_S - OVSC_RESERVE - 34)
                                     * STDL_SCREEN_STRIDE;
    static const uint16_t vbl_closed = (OVSC_WIN_VBL_S - OVSC_RESERVE - 63)
                                       * STDL_SCREEN_STRIDE;
    const int open = pic_first() == 34;
    uintptr_t w;

    if (mode & MODE_BOT) {
        w = base + (open ? bot_open : bot_closed);
        if (addr < w) {
            return w;
        }
        /* in the reserve or the window itself: nothing fits, the
         * slow path waits it out */
        if (addr < w + (OVSC_WIN_BOT_E - OVSC_WIN_BOT_S + 1 + OVSC_RESERVE)
                       * STDL_SCREEN_STRIDE) {
            return 0;
        }
        if (!(mode & MODE_TOP)) {
            return base + (OVSC_FRAME_LINES - 63)
                            * STDL_SCREEN_STRIDE;
        }
    }
    return base + (open ? vbl_open : vbl_closed);
}

static int ovsc_beam(void)
{
    uintptr_t addr, end;
    uint32_t off;
    int tb, r, first;

    uintptr_t base;

    first = pic_first();
    addr = ((uintptr_t)STDL_VC_HI << 16)
         | ((uintptr_t)STDL_VC_MID << 8) | STDL_VC_LO;
    base = live_base(addr);
    end = pic_end(base);
    if (addr > base && addr < end) {
        /* the row: a 32-bit dividend for divu.w, whose quotient
         * comes back in the low word */
        off = (uint32_t)(addr - base);
        __asm__("divu.w #160,%0" : "+d"(off));
        r = first + (int)(off & 0xFFFFU);
        return r;
    }
    tb = MFP_TBDR;
    if (!(mode & MODE_TOP)) {
        r = (addr == base) ? 62 : 312;
        return r;
    }
    if (addr == base) {
        /* before the picture: restarted at the prefix, or not yet */
        r = (tb >= 160) ? (int)(ovsc_mulu((uint16_t)(255 - tb), 209) >> 9) : 312;
        return r;
    }
    /* after the picture: combined mode counts from the bottom
     * ISR at ~263.9 whether or not it opened; top-only from the
     * top ISR at ~35 with two wraps taken by line 263 (the reading
     * is 206 there). A failed top restarts it too, from the fail
     * itself, up to eight lines later: the estimate then reads late
     * by as much, which errs towards the window, never past it */
    if (mode & MODE_BOT) {
        r = 264 + (int)(ovsc_mulu((uint16_t)(255 - tb), 209) >> 9);
        return r;
    }
    r = (tb <= 206) ? 263 + (int)(ovsc_mulu((uint16_t)(206 - tb), 209) >> 9) : 263;
    return r;
}

/*
 * The blitter driver's question: how many lines of this operation
 * may run now in hog mode? The ISRs own the CPU on frame lines
 * 30-36 (top) and 259-265 (bottom), padded for the beam estimate,
 * and in the top modes the VBL prefix must run near line 0 (310 to
 * 1 is kept clear); a hog blit running into any of them makes the
 * interrupt late and costs the frame. The answer is what ends a line before
 * the next window - all of it, usually - and the driver runs that,
 * then asks again for the rest. Asked at or just before a window,
 * the policy waits for it to pass (six lines at most, the ISR
 * running meanwhile) and answers from beyond it. Zero means the
 * operation cannot be placed at all and runs in shared mode, with
 * the ISRs pausing it across their flick.
 */

/* lines from `line` to the next window start, and that window's
 * end; the windows the mode has, wrapping at the frame */
static int ovsc_next_window(int line, int *end)
{
    int best = OVSC_FRAME_LINES, e = 0, d;

    if (line < 0) {
        line = 0;
    } else if (line >= OVSC_FRAME_LINES) {
        line = OVSC_FRAME_LINES - 1;
    }
    if (mode & MODE_TOP) {
        d = OVSC_WIN_TOP_S - line;
        if (line >= OVSC_WIN_TOP_S && line <= OVSC_WIN_TOP_E) {
            d = 0;
        } else if (d < 0) {
            d += OVSC_FRAME_LINES;
        }
        if (d < best) {
            best = d;
            e = OVSC_WIN_TOP_E;
        }
    }
    if (mode & MODE_BOT) {
        d = OVSC_WIN_BOT_S - line;
        if (line >= OVSC_WIN_BOT_S && line <= OVSC_WIN_BOT_E) {
            d = 0;
        } else if (d < 0) {
            d += OVSC_FRAME_LINES;
        }
        if (d < best) {
            best = d;
            e = OVSC_WIN_BOT_E;
        }
    }
    if (mode & MODE_TOP) {
        /* the VBL too: its prefix arms Timer A, and a hog blit
         * across the frame boundary delays it by the blit's whole
         * remaining length, past what the stopwatch can put back */
        d = OVSC_WIN_VBL_S - line;
        if (line >= OVSC_WIN_VBL_S || line <= OVSC_WIN_VBL_E) {
            d = 0;
        }
        if (d < best) {
            best = d;
            e = OVSC_WIN_VBL_E;
        }
    }
    *end = e;
    return best;
}


static uint16_t ovsc_blit_policy(uint16_t nlines, uint32_t cpl)
{
    uintptr_t addr, w;
    int32_t room;
    uint32_t cost;
    int line, gap, end, i;
    uint16_t fit;

    uintptr_t base;
    /* Fast path, the common case: the beam is in the picture, so
     * the video counter places it exactly, and the whole operation
     * ends the reserve short of the next window. Bytes of picture
     * left before the window against the operation's bus time in
     * lines: (room / 160) * 512 >= nlines * cpl, cross-multiplied
     * so that no divide is needed - two 16x16 multiplies and shifts. */
    addr = ((uintptr_t)STDL_VC_HI << 16)
         | ((uintptr_t)STDL_VC_MID << 8) | STDL_VC_LO;
    base = live_base(addr);
    if (addr > base && addr < pic_end(base)) {
        w = pic_win_addr(addr, base);
        room = (int32_t)(w - addr);
        if (w != 0 && room > 0) {
            cost = ovsc_mulu(nlines, (uint16_t)cpl);
            if ((uint32_t)room << 9 >= (cost << 7) + (cost << 5)) {
                return nlines;
            }
        }
    }
    line = ovsc_beam();
    gap = ovsc_next_window(line, &end);
    if (gap > OVSC_RESERVE) {
        /* what ends before the window with the reserve to spare,
         * in the estimate's own grain of a line */
        fit = ovsc_divu((uint32_t)(gap - OVSC_RESERVE) << 9,
                        (uint16_t)cpl);
        if (fit >= nlines) {
            return nlines;
        }
        if (fit != 0) {
            return fit;
        }
    }
    /* at or just before a window: let it pass (it lasts six lines
     * at most, the ISR runs meanwhile), then place the rest */
    for (i = 0; i < 400; i++) {
        line = ovsc_beam();
        gap = ovsc_next_window(line, &end);
        if (gap > OVSC_RESERVE) {
            break;
        }
    }
    if (gap <= OVSC_RESERVE) {
        return 0;                           /* shared, and paused */
    }
    fit = ovsc_divu((uint32_t)(gap - OVSC_RESERVE) << 9, (uint16_t)cpl);
    if (fit >= nlines) {
        return nlines;
    }
    return fit;                             /* 0 falls back to shared */
}

/* Hardware-only teardown, shared with the terminate path: vectors,
 * timers and sync rate back, both timer bits released. No GEMDOS,
 * no heap - release_hardware() repoints the screen afterwards. */
static void ovsc_release(void)
{
    uint16_t sr;

    stdl_ovsc_cap = 0;
    if (!mode) {
        return;
    }
    sr = stdl_int_off();
    VEC_VBL = stdl_ovsc_old70;
    MFP_TACR = 0;
    MFP_TBCR = 0;
    MFP_IPRA &= (uint8_t)~0x21;
    MFP_ISRA &= (uint8_t)~0x21;
    MFP_IERA = (uint8_t)((MFP_IERA & ~0x21) | old_ier);
    MFP_IMRA = (uint8_t)((MFP_IMRA & ~0x21) | old_imr);
    VEC_TA = old_ta_vec;
    VEC_TB = old_tb_vec;
    VEC_TC = old_tc_vec;
    /* back to what the application asked for, not to what TOS had:
     * a port that chose 60Hz before opening a border still wants
     * it afterwards. stdl_sync_want is -1 when it never asked. */
    {
        uint8_t r = (uint8_t)(stdl_sync_want >= 0 ? stdl_sync_want
                                                  : old_sync);
        SYNC_REG = r;
        stdl_vbl_hz = (uint8_t)((r & 2) ? 50 : 60);
    }
    stdl_int_restore(sr);
    /* the reseed wants the blanking: done mid-picture it left a
     * Mega STE's desktop rotated after a program quit with its
     * borders open (the same reseed from the close path, which
     * waits, put it right). Wait for the frame counter to step -
     * hardware only, so the terminate path may - but not for ever:
     * the counter stands still if the VBL is masked at exit */
    {
        uint32_t fc = STDL_FRCLOCK;
        long i;
        for (i = 0; i < 400000L && STDL_FRCLOCK == fc; i++) {
        }
    }
    ovsc_shifter_reseed();
    mode = 0;
    stdl_blit_policy = NULL;
    stdl_shutdown_overscan = NULL;
    stdl_timerb_owner = 0;
}

/* (Re)program prefixes, vectors and enable bits for a mode. The
 * screen must already point at the tall buffer. */
static void ovsc_program(int m)
{
    const uint8_t bits = (uint8_t)(((m & MODE_TOP) ? 0x20 : 0)
                                 | ((m & MODE_BOT) ? 0x01 : 0));
    /* frame line 262 is the last picture line: row 199 of a bottom
     * screen, row 228 of a combined one (rows count from line 34) */
    const uintptr_t l262 = (uintptr_t)buf
        + (uintptr_t)((m & MODE_TOP) ? 228 : 199) * STDL_SCREEN_STRIDE;
    uint16_t sr = stdl_int_off();

    if (!mode) {
        /* first open: save both timers' state and hook the VBL */
        old_ta_vec = VEC_TA;
        old_tb_vec = VEC_TB;
        old_tc_vec = VEC_TC;
        stdl_ovsc_oldtc = old_tc_vec;
        old_ier = (uint8_t)(MFP_IERA & 0x21);
        old_imr = (uint8_t)(MFP_IMRA & 0x21);
        stdl_ovsc_old70 = VEC_VBL;
    } else {
        VEC_VBL = stdl_ovsc_old70;      /* prefix swap below */
    }
    MFP_TACR = 0;
    MFP_TBCR = 0;
    MFP_IPRA &= (uint8_t)~0x21;
    MFP_ISRA &= (uint8_t)~0x21;
    VEC_TA = (uint32_t)(uintptr_t)stdl_ovsc_ta;
    VEC_TB = (uint32_t)(uintptr_t)stdl_ovsc_tb;
    VEC_TC = (uint32_t)(uintptr_t)stdl_ovsc_tc;
    MFP_IERA = (uint8_t)((MFP_IERA & ~0x21) | bits);
    MFP_IMRA = (uint8_t)((MFP_IMRA & ~0x21) | bits);
    stdl_ovsc_bhi = (uint8_t)((uintptr_t)buf >> 16);
    stdl_ovsc_bmid = (uint8_t)((uintptr_t)buf >> 8);
    stdl_ovsc_bhi2 = (uint8_t)((uintptr_t)(page2 ? page2 : buf) >> 16);
    stdl_ovsc_bmid2 = (uint8_t)((uintptr_t)(page2 ? page2 : buf) >> 8);
    stdl_ovsc_l262lo = (uint8_t)l262;
    stdl_ovsc_l262mid = (uint8_t)(l262 >> 8);
    /* every bounded wait gives up after ~8 lines (4096 plain-ST
     * cycles of ~32-cycle polls): a border that failed to open has
     * no more DE events this frame, and a longer wait at MFP
     * priority would hold off the VBL, arm Timer B late and make
     * the next frame miss too - a cascade that was measured at a
     * dozen frames before this bound existed */
    stdl_ovsc_waitn = (uint16_t)((128 * 192) / (c16 ? c16 : OVSC_C16_8MHZ));
    stdl_ovsc_tbref = (m & MODE_BOT) ? OVSC_TBREF_BOTH : OVSC_TBREF_TOP;
    stdl_ovsc_tbarm = (m & MODE_BOT) ? 226 : 0;
    stdl_ovsc_missed = 0;
    VEC_VBL = (uint32_t)(uintptr_t)
        ((m & MODE_TOP) ? stdl_ovsc_vbl_top : stdl_ovsc_vbl_bot);
    stdl_int_restore(sr);

    mode = m;
    stdl_ovsc_topok = 0;
    stdl_ovsc_botok = 0;
    stdl_ovsc_blit = (uint8_t)stdl.mach.has_blitter;
    stdl_ovsc_bpaused = 0;
    stdl_blit_policy = ovsc_blit_policy;
    stdl_shutdown_overscan = ovsc_release;
    stdl_timerb_owner = STDL_TB_BORDER;
}

static int ovsc_flip(void);

int16_t stdl_ovsc_cap;

static void ovsc_surface(void)
{
    switch (mode) {
    case MODE_TOP:
        stdl_screen.pixels = draw + TOP_HIDDEN_ROWS * STDL_SCREEN_STRIDE;
        stdl_screen.h = STDL_OVERSCAN_TOP_H;
        break;
    case MODE_BOT:
        stdl_screen.pixels = draw;
        stdl_screen.h = STDL_OVERSCAN_BOTTOM_H;
        break;
    case MODE_TOP | MODE_BOT:
        stdl_screen.pixels = draw + TOP_HIDDEN_ROWS * STDL_SCREEN_STRIDE;
        stdl_screen.h = STDL_OVERSCAN_BOTH_H;
        break;
    default:
        stdl_screen.pixels = stdl.page[stdl.backpage];
        stdl_screen.h = STDL_SCREEN_H;
        break;
    }
    if (stdl_ovsc_cap != 0 && mode == MODE_BOT
        && stdl_screen.h > stdl_ovsc_cap) {
        stdl_screen.h = stdl_ovsc_cap;
    }
    stdl_screen.clip.x = 0;
    stdl_screen.clip.y = 0;
    stdl_screen.clip.w = STDL_SCREEN_W;
    stdl_screen.clip.h = (uint16_t)stdl_screen.h;
}

/* Open one border, combining with the other if it is already open.
 * Returns the resulting surface height or 0 with the error set. */
static int ovsc_open(int which)
{
    int m = mode | which;

    if (m == mode) {
        return stdl_screen.h;
    }
    if (!stdl.video_set) {
        STDL_SetError("no video mode set");
        return 0;
    }
    if (stdl.mach.mch_cookie >= 0x00020000UL) {
        STDL_SetError("TT/Falcon video has no GLUE borders");
        return 0;
    }
    if (stdl_timerb_owner == STDL_TB_RASTERS) {
        STDL_SetError("rasters are using Timer B");
        return 0;
    }
    if (stdl_timerb_owner == STDL_TB_SPLIT) {
        STDL_SetError("a split is using Timer B");
        return 0;
    }
    /* The tricks are built on a 50Hz frame: the top border only
     * exists because a 50Hz picture waits for line 63, and the
     * bottom trick's line counts are PAL's. Opening a border is an
     * active choice, so a 60Hz base screen is not refused - it is
     * switched to 50Hz for as long as a border stays open (the VBL
     * prefix asserts it every frame anyway) and put back on the
     * final close. ST colour monitors sync both rates; a TV fed
     * through a modulator follows its region as it always did. */
    if (!mode) {
        old_sync = (uint8_t)(SYNC_REG & 3);
        SYNC_REG = 2;
        stdl_vbl_hz = 50;       /* the tricks are PAL-timed */
    }
    if (buf_alloc == NULL) {
        /* 256-byte alignment satisfies the plain ST's screen base
         * granularity; unused rows stay zero = border colour. One
         * buffer sized for the largest mode serves them all, so a
         * mode change never reallocates */
        /*
         * ST RAM, not malloc. The video base is handed to the
         * Shifter, which cannot see alt-RAM at all - and a program
         * linked ALTALLOC, the toolchain default, gets alt-RAM from
         * malloc on any machine that has some. The symptom is a
         * screen of garbage with no error: reported from an
         * accelerated STF and an STE, both with alt-RAM, and
         * confirmed by the same binary being clean with the border
         * closed, where the page comes from Physbase() instead.
         */
        buf_alloc = stdl_stram_alloc(MAX_FETCH_BYTES + 256);
        if (buf_alloc == NULL) {
            STDL_SetError("no ST RAM for the overscan screen (the "
                          "Shifter cannot reach alt-RAM)");
            return 0;
        }
        buf = (uint8_t *)(((uintptr_t)buf_alloc + 255)
                          & ~(uintptr_t)255);
        buf_base = buf;
    }
    OVSC_CLEAR(buf);
    /*
     * A second page when the caller asked for STDL_DOUBLEBUF. The
     * display keeps fetching `buf` while the game draws into
     * `draw`, and STDL_Flip swaps them - which is why the flip has
     * to be here rather than in video.c: this module owns the video
     * base while a border is open, and the beam estimator measures
     * the video counter against the page being displayed.
     *
     * Opening the second border comes back through here with the
     * pages already allocated and possibly already swapped, so the
     * drawing page is whichever one is not being displayed - not
     * unconditionally `buf`, which would hand the game the live
     * page and turn every flip into a swap with itself. Silent, and
     * the only symptom would be tearing.
     */
    if (stdl.doublebuf && buf2_alloc == NULL) {
        buf2_alloc = stdl_stram_alloc(MAX_FETCH_BYTES + 256);
        if (buf2_alloc == NULL) {
            STDL_SetError("no ST RAM for the second overscan page");
            stdl_stram_free(buf_alloc);
            buf_alloc = NULL;
            buf = NULL;
            return 0;
        }
        page2 = (uint8_t *)(((uintptr_t)buf2_alloc + 255)
                            & ~(uintptr_t)255);
        draw = page2;
        OVSC_CLEAR(draw);
    } else if (page2 != NULL) {
        /* re-open: keep the pages, take whichever is not live */
        draw = (buf == page2) ? buf_base : page2;
        OVSC_CLEAR(draw);
    } else {
        draw = buf;
    }

    if (!mode) {
        /* point the display at the tall buffer and let the switch
         * land before the border trick starts, so no frame ever
         * fetches past the end of the old 200-row screen */
        stdl_ovsc_flip = ovsc_flip;
        (void)Setscreen(buf, buf, -1);
        STDL_WaitVBL();
        /* palette writes land in the blanking from here on: with a
         * border open the picture starts at line 34, so a write from
         * the main loop is likelier than ever to land in it. If no
         * VBL slot is free they stay immediate, as before. */
        (void)stdl_pal_stage_on(STDL_PAL_STAGE_BORDER);
    }
    if ((which & MODE_BOT)
        && (c16 == 0 || cal_mode != OVSC_SPEED_KEY())) {
        /*
         * Once per process used to be enough, on the grounds that
         * the CPU speed does not change under a running program.
         * STDL_UseMegaSteSpeedup made that false, and the symptom
         * on real hardware is unambiguous: a Mega STE calibrated at
         * 16MHz and then dropped to 8 does not open the bottom
         * border at all, because every timing in the table is
         * measured in the wrong clock's cycles. So the calibration
         * is redone whenever the requested speed has changed since
         * it was taken.
         *
         * Change speed with the borders closed: this recalibrates
         * on the next open, and a border already open goes on
         * running against the table it was given. A port that
         * writes the speed register itself rather than through the
         * library gets no notification and no recalibration.
         *
         * A failed measurement (no displayed line seen) falls back
         * to the plain ST's numbers rather than refuse the border.
         */
        int live;
        c16 = ovsc_calibrate(&live);
        if (c16 == 0) {
            c16 = OVSC_C16_8MHZ;
        }
        stdl_ovsc_tick = (uint8_t)!live;
        if (live) {
            ovsc_measure_pre();
        }
        stdl_ovsc_measured = (uint8_t)(live ? ovsc_measure() : 0);
        ovsc_table(c16);
        cal_mode = OVSC_SPEED_KEY();
    }
    ovsc_program(m);
    ovsc_surface();
    if ((which & MODE_BOT) && !stdl_ovsc_tick && stdl_ovsc_found == 0
        && !stdl_ovsc_wide) {
        ovsc_search();
    }
    return stdl_screen.h;
}

static int ovsc_close(int which)
{
    int m = mode & ~which;

    if (!(mode & which)) {
        return stdl_screen.h;
    }
    if (m) {
        OVSC_CLEAR(buf);
        ovsc_program(m);
        ovsc_surface();
        return stdl_screen.h;
    }
    stdl_pal_stage_off(STDL_PAL_STAGE_BORDER);
    ovsc_release();                     /* reseeds in the blanking */
    stdl_palette_apply_hw();            /* immediate unless the
                                         * program stages too */
    stdl_ovsc_flip = NULL;
    (void)Setscreen(stdl.page[0], stdl.page[0], -1);
    stdl_page0_shown();
    STDL_WaitVBL();
    stdl_stram_free(buf_alloc);
    buf_alloc = NULL;
    buf = NULL;
    stdl_stram_free(buf2_alloc);
    buf2_alloc = NULL;
    page2 = NULL;
    draw = NULL;
    buf_base = NULL;
    ovsc_surface();
    return 0;
}

/*
 * The page flip, while a border is open.
 *
 * The base registers are written directly rather than through
 * Setscreen: a trap here would disable interrupts inside a frame
 * whose Timer B has to identify a scanline, and this module's whole
 * timing story is about that ISR not being late. Both pages are
 * 256-byte aligned, so only the two bytes every ST has are written
 * and the STE's low byte can stay zero.
 *
 * The Shifter latches the base about three lines before the VBL, so
 * a write landing anywhere earlier in the frame takes effect at the
 * next one - which is what the wait below returns on. After it, the
 * page just completed is the one being fetched, `buf` names it for
 * the beam estimator, and the game draws into the other.
 */
static int ovsc_flip(void)
{
    uint8_t *shown;

    if (mode == 0 || buf2_alloc == NULL) {
        return 0;               /* single-buffered: caller's job */
    }
    shown = draw;
    STDL_VB_HI = (uint8_t)(((uintptr_t)shown >> 16) & 0xFF);
    STDL_VB_MID = (uint8_t)(((uintptr_t)shown >> 8) & 0xFF);
    STDL_WaitVBL();
    draw = buf;
    buf = shown;
    /*
     * The bottom ISR polls for the counter reaching line 262 of the
     * page being displayed, so that address moves with the flip.
     * Updated here, after the wait, because unlike the top ISR this
     * one fires at the end of a frame - long after this function
     * has resumed - so the frame just ended was still polling for
     * the page it was actually showing.
     */
    stdl_ovsc_l262mid = (uint8_t)(((uintptr_t)buf
        + (uintptr_t)((mode & MODE_TOP) ? 228 : 199)
          * STDL_SCREEN_STRIDE) >> 8);
    ovsc_surface();
    return 1;
}

int STDL_OpenTopBorder(void)
{
    return ovsc_open(MODE_TOP);
}

int STDL_OpenBottomBorder(void)
{
    return ovsc_open(MODE_BOT);
}

void STDL_CloseTopBorder(void)
{
    (void)ovsc_close(MODE_TOP);
}

void STDL_CloseBottomBorder(void)
{
    (void)ovsc_close(MODE_BOT);
}

uint32_t STDL_OverscanMisses(void)
{
    return stdl_ovsc_missed;
}

#else /* !__m68k__ */

int STDL_OpenTopBorder(void)
{
    STDL_SetError("border overscan needs ST hardware");
    return 0;
}

int STDL_OpenBottomBorder(void)
{
    STDL_SetError("border overscan needs ST hardware");
    return 0;
}

void STDL_CloseTopBorder(void)
{
}

void STDL_CloseBottomBorder(void)
{
}

uint32_t STDL_OverscanMisses(void)
{
    return 0;
}

#endif
