/*
 * STDL - Planar Display Library for Atari ST
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * BLiTTER driver (STE / Mega STE / Mega ST).
 *
 * The BLiTTER moves one bitplane rectangle per operation. STDL's
 * word-interleaved layout walks a plane with an x increment of 8
 * bytes (2 for the separate mask, whose words cover the same 16
 * pixels); spans are word-aligned by construction, so the CPU
 * paths' edge masks map directly onto endmask1/endmask3. Unaligned
 * blits use the chip's barrel shifter (SKEW, with FXSR for left
 * shifts, never NFSR); see stdl_blitter_blit.
 *
 * Runs in hog mode with a busy-wait: operations are short and the
 * bus is ours. While a border is open, overscan.c installs a policy
 * that is asked before each operation, with an estimate of its bus
 * time; see stdl_blit_policy. Availability comes from Blitmode() at
 * STDL_Init; STDL_UseBlitter() lets benchmarks and debugging force
 * the CPU paths at runtime.
 */

#include "stdl_internal.h"

/* the registers and the inline pass (stdl_blit_pass) live in
 * stdl_internal.h, shared with sprite.c's BLiTTER path */

/* STDL_UseBlitter's setting; stdl_blitter_active() reads it inline */
uint8_t stdl_blit_user = 1;

/*
 * A copy onto the screen being shown, when the program draws there
 * (single-buffered: stdl_drawn_visibly). A plane at a time, the beam
 * can show a band where some planes are the new picture and some the
 * old: a scroll's window copy is a quarter of a frame on an STE, and
 * the band moves with it. Whole groups with no mask can go in one
 * pass instead, every plane's word in memory order (an x increment of
 * 2), so each row is the old picture or the new one, as the CPU leaves
 * it. A shifted copy goes through a buffer of its own first, at the
 * destination's phase, a plane at a time where no beam reads it, and
 * from there in that one pass: two copies on the chip, against the
 * CPU's shift chain, which on a Mega STE took four times as long for a
 * 208x160 window moved by 8 pixels.
 *
 * Four planes only: under a smaller plane budget one pass would write
 * the planes the budget leaves alone.
 */
static int visible_whole(int dph, int w)
{
    return dph == 0 && (w & 15) == 0 && stdl_planes == 4;
}

/* The bounce buffer: ST RAM, which the chip can reach, taken the first
 * time a copy wants it and kept; rows of a band of the copy go
 * through it at a time. 8K holds 51 rows of a whole screen's width,
 * and three bands are about 1.5ms of set-ups on an STE. */
#define BOUNCE_BYTES 8192u
static uint8_t *bounce;
static uint8_t bounce_refused;

static int bounce_ready(void)
{
    if (bounce == NULL && !bounce_refused) {
        bounce = (uint8_t *)stdl_stram_alloc(BOUNCE_BYTES);
        if (bounce == NULL) {
            bounce_refused = 1;     /* the CPU takes them, as before */
        }
    }
    return bounce != NULL;
}

/*
 * Whether a clipped blit is worth the BLiTTER, by its shape (the
 * constants and how they were fitted are in stdl_internal.h). Same
 * phase: whole groups copy fast on the CPU, inline up to
 * BLIT_INLINE_MAX bytes a row and through memcpy beyond, and the
 * BLiTTER wins once h * (ROW + CELL * ng) passes its set-up - with
 * cells = ng * h that is ROW * h + CELL * cells, one multiply; a
 * partial edge group costs the CPU a merge a row and the BLiTTER wins
 * sooner; a keyed copy is a cell count. Different phases: the CPU's
 * shift chain is dear enough that the BLiTTER wins from a handful of
 * cells.
 */
int stdl_blitter_wants(int sx, int dx, int w, int h, int masked,
                       const STDL_Surface *dst)
{
    const int bph = dx & 15;
    const int bng = (bph + w + 15) >> 4;
    const uint32_t cells = stdl_row_off(bng, (uint16_t)h);

    if (stdl_drawn_visibly(dst) && (masked || (sx & 15) != bph)) {
        /* passes the beam would show; but a shifted copy onto whole
         * groups reaches the screen in one pass through the bounce
         * buffer (stdl_blitter_blit) */
        if (masked || !visible_whole(bph, w) || !bounce_ready()) {
            return 0;
        }
        return cells >= STDL_BLIT_BOUNCE_MIN_CELLS;
    }
    if ((sx & 15) != bph) {
        return cells >= (masked ? STDL_BLIT_SHIFT_KEYED_MIN_CELLS
                                : STDL_BLIT_SHIFT_MIN_CELLS);
    }
    if (stdl_blit_policy != NULL) {
        return cells >= STDL_BLIT_BORDER_SAME_MIN_CELLS;
    }
    if (masked) {
        return cells >= STDL_BLIT_MASKED_MIN_CELLS;
    }
    if ((bph | ((bph + w) & 15)) != 0) {
        return cells >= STDL_BLIT_EDGE_MIN_CELLS;
    }
    if (bng * 8 <= BLIT_INLINE_MAX) {
        return STDL_BLIT_CPU_ROW * (uint32_t)h
             + STDL_BLIT_CPU_CELL * cells > STDL_BLIT_SETUP;
    }
    return STDL_BLIT_MEM_ROW * (uint32_t)h
         + STDL_BLIT_MEM_CELL * cells > STDL_BLIT_SETUP;
}

/* the same test out of line, for blit.c: see stdl_internal.h */
int stdl_blitter_allowed(void)
{
    return stdl_blitter_active();
}

int STDL_UseBlitter(int enable)
{
    int old = stdl_blit_user;

    if (enable >= 0) {
        stdl_blit_user = (uint8_t)(enable != 0);
    }
    return old;
}

/*
 * Everything the BLiTTER needs that does not change between the
 * planes of one operation. A four-plane copy used to write these
 * eleven registers four times over, and a masked one twelve: at
 * I/O speed that is 400-500 cycles of pure repetition against a
 * fitted setup cost of 860, so half the preamble was the same
 * numbers going back into the same registers. Callers that issue
 * one plane still use stdl_blitter_go, which is this plus a run.
 */
/*
 * The increments and fetch count, for the split path below: the
 * BLiTTER is one global device and these mirror registers it already
 * holds. How far a line moves each address - every fetch and write
 * adds the x increment but the last of a line, which adds the y
 * increment, and under FXSR a line fetches one word more than it
 * writes - is worked out there, when a split needs it: two
 * multiplies in every setup cost every BLiTTER operation about 1%.
 */
static int16_t bl_sxinc, bl_syinc, bl_dxinc, bl_dyinc;
static uint8_t bl_fxsr;

void stdl_blitter_setup(int16_t sxinc, int16_t syinc,
                        int16_t dxinc, int16_t dyinc,
                        uint16_t em1, uint16_t em3, uint16_t nwords,
                        uint8_t hop, uint8_t op, uint8_t skew)
{
    volatile stdl_blitregs_t *b = STDL_BLITREGS;

    bl_sxinc = sxinc;
    bl_syinc = syinc;
    bl_dxinc = dxinc;
    bl_dyinc = dyinc;
    bl_fxsr = (uint8_t)(skew >> 7);

    b->src_xinc = sxinc;
    b->src_yinc = syinc;
    b->endmask1 = (nwords == 1) ? (uint16_t)(em1 & em3) : em1;
    b->endmask2 = 0xFFFF;
    b->endmask3 = em3;
    b->dst_xinc = dxinc;
    b->dst_yinc = dyinc;
    b->hop = hop;
    b->op = op;
    b->skew = skew;
}

/*
 * One plane-rectangle operation, then wait for completion.
 * endmask1 masks the first word of each line, endmask3 the last
 * (merged when the line is a single word). hop: 0 = all ones,
 * 2 = source. op: 0 zeros, 1 src AND dst, 3 src, 6 src XOR dst,
 * 7 src OR dst, 15 ones.
 */
void stdl_blitter_go(uintptr_t src, int16_t sxinc, int16_t syinc,
                     uintptr_t dst, int16_t dxinc, int16_t dyinc,
                     uint16_t em1, uint16_t em3,
                     uint16_t nwords, uint16_t nlines,
                     uint8_t hop, uint8_t op, uint8_t skew)
{
    stdl_blitter_setup(sxinc, syinc, dxinc, dyinc, em1, em3, nwords,
                       hop, op, skew);
    stdl_blitter_run(src, dst, nwords, nlines, hop);
}

void stdl_blitter_run(uintptr_t src, uintptr_t dst, uint16_t nwords,
                      uint16_t nlines, uint8_t hop)
{
    volatile stdl_blitregs_t *b = STDL_BLITREGS;
    /* bus cycles per line: ~4.5 a word for a fill, ~9 for a copy,
     * plus a little per line (measured on an STE, and the same on
     * a Mega STE - the blitter runs on the 8MHz bus whatever the
     * CPU does) */
    const uint32_t cpl = (hop == STDL_BLIT_HOP_ONES)
                       ? (uint32_t)nwords * 5u + 16 : (uint32_t)nwords * 10u + 16;

    /* Hog mode stalls the CPU for the whole operation, which is
     * fine until something needs an interrupt serviced on time: the
     * border overscan trick must take Timer A/B inside a scanline
     * window, and a multi-millisecond hog blit across it drops the
     * border for that frame. Shared mode (64 bus accesses each in
     * turn) lets the interrupt in, at about twice the wall time and
     * still with the blitter's slices stretching the ISR's own
     * timing. So while a border is open the policy is asked, per
     * operation, how many lines may run now in hog mode from where
     * the beam is: the operation is split around an ISR window,
     * the part before it runs in hog, the policy waits the few
     * lines the window lasts, and the rest runs in hog after it.
     * Shared mode is the fallback for what cannot be placed, and
     * the ISRs pause a shared blit across their flick. Do NOT
     * "help" a shared blit by re-setting the busy bit inside the
     * poll loop: that read-modify-write races the blitter's own
     * control state and re-arms a finished blit with a spent line
     * count. It measures faster and passes BLITCHK, and it turns
     * palette fades into wrong colours on screen.
     *
     * The poll waits on the line count as well as busy: a paused
     * blit still reads busy, but the count is what says the
     * transfer is done. */
    while (nlines != 0) {
        uint16_t n = nlines;
        uint8_t ctrl = 0xC0;                /* start, hog */

        if (stdl_blit_policy != NULL) {
            n = stdl_blit_policy(nlines, cpl);
            if (n == 0) {
                n = nlines;
                ctrl = 0x80;                /* start, shared */
            } else if (n > nlines) {
                n = nlines;
            }
        }
        b->src_addr = src;
        b->dst_addr = dst;
        b->xcount = nwords;
        b->ycount = n;
        b->ctrl = ctrl;
        STDL_BLIT_STARTED();
        while ((b->ctrl & 0x80) || b->ycount != 0)
            ;
        nlines = (uint16_t)(nlines - n);
        if (nlines != 0) {
            /* advance to the first unblitted line; 16-bit multiplies,
             * the 32-bit kind being a library call */
            const int16_t sl = (int16_t)(stdl_mul16(
                (int16_t)(nwords - 1 + bl_fxsr), bl_sxinc) + bl_syinc);
            const int16_t dl = (int16_t)(stdl_mul16(
                (int16_t)(nwords - 1), bl_dxinc) + bl_dyinc);
            src = (uintptr_t)((intptr_t)src + stdl_mul16((int16_t)n, sl));
            dst = (uintptr_t)((intptr_t)dst + stdl_mul16((int16_t)n, dl));
        }
    }
}

/*
 * The BLiTTER path, one plane rectangle per pass, at any pair of
 * phases, using its barrel shifter (SKEW) where they differ.
 *
 * A right shift (source phase below destination) fetches the words
 * it needs as it goes; a left shift primes the source buffer with one
 * extra fetch at the start of each line (FXSR). NFSR is never set (see
 * stdl_blitter_setup), so a line can read one source word past the
 * span it copies - within the next group of the row, or the guard
 * bytes every surface carries past its last row. The endmasks are the
 * destination's, as in the CPU paths, and the source's y increment
 * accounts for the extra fetch, so each line starts one stride on.
 * Masked blits are the same-phase path's XOR-AND-XOR with the mask
 * pass shifted by the same skew.
 *
 * At equal phases all of this reduces to the registers the same-phase
 * path always wrote: skew 0, no extra fetch.
 *
 * Here rather than in blit.c so that each plane's pass is written
 * inline (stdl_blit_pass): as a call to stdl_blitter_run, every pass saved
 * and restored eight registers, four passes to a copy and thirteen
 * to a keyed blit. And out of STDL_BlitSurfaceEx, whose CPU paths
 * are compiled the same whatever the BLiTTER code does.
 */
void stdl_blitter_blit(const STDL_Surface *src, STDL_Surface *dst,
                       int sx, int sy, int dx, int dy, int w, int h,
                       int masked)
{
    const int np = stdl_planes;
    const int sph = sx & 15, dph = dx & 15;
    const int dn = (dph + w + 15) >> 4;         /* destination words  */
    const int fxsr = STDL_BLIT_FXSR(sph, dph);
    const int reads = dn + fxsr;                /* source words/line  */
    const uint8_t skew = STDL_BLIT_SKEW(fxsr, sph, dph);
    const uint16_t lm = (uint16_t)(0xFFFFu >> dph);
    const uint16_t rm = (uint16_t)(0xFFFFu << (15 - ((dph + w - 1) & 15)));
    const uintptr_t sbase = (uintptr_t)(src->pixels
        + stdl_row_off(sy, src->stride) + (sx >> 4) * 8);
    const uintptr_t dbase = (uintptr_t)(dst->pixels
        + stdl_row_off(dy, dst->stride) + (dx >> 4) * 8);
    const int16_t s_yinc = (int16_t)(src->stride - (reads - 1) * 8);
    const int16_t d_yinc = (int16_t)(dst->stride - (dn - 1) * 8);
    uintptr_t smbase = 0;
    int16_t sm_yinc = 0;
    int p;

    /* the copy's own passes: a plane at a time, or onto the shown
     * screen every plane's word in turn in one (visible_whole) */
    int16_t xinc = 8, cs_yinc = s_yinc, cd_yinc = d_yinc;
    int nw = dn, passes = np;

    if (!masked && stdl_drawn_visibly(dst) && visible_whole(dph, w)) {
        if (sph != 0) {
            if (bounce_ready()) {
                /* a band at a time: shifted into the buffer, which no
                 * beam reads, then from there in one pass, the
                 * same-phase case below; each call is this one */
                const int band = (int)stdl_divu(BOUNCE_BYTES,
                                                (uint16_t)(dn * 8));
                STDL_Surface t;

                t.pixels = bounce;
                t.stride = (uint16_t)(dn * 8);
                t.mask = NULL;
                while (h > 0) {
                    const int n = h < band ? h : band;
                    stdl_blitter_blit(src, &t, sx, sy, 0, 0, w, n, 0);
                    stdl_blitter_blit(&t, dst, 0, 0, dx, dy, w, n, 0);
                    sy += n;
                    dy += n;
                    h -= n;
                }
                return;
            }
        } else {
            xinc = 2;
            nw = dn * 4;
            passes = 1;
            cs_yinc = (int16_t)(src->stride - (nw - 1) * 2);
            cd_yinc = (int16_t)(dst->stride - (nw - 1) * 2);
        }
    }
    if (masked) {
        smbase = (uintptr_t)(src->mask
            + stdl_row_off(sy, src->maskstride) + (sx >> 4) * 2);
        sm_yinc = (int16_t)(src->maskstride - (reads - 1) * 2);
        stdl_blitter_setup(8, s_yinc, 8, d_yinc, lm, rm, (uint16_t)dn,
                           STDL_BLIT_HOP_SRC, STDL_BLIT_OP_XOR, skew);
        for (p = 0; p < np; p++) {
            stdl_blit_pass(sbase + (uintptr_t)(p * 2),
                           dbase + (uintptr_t)(p * 2),
                           (uint16_t)dn, (uint16_t)h);
        }
        stdl_blitter_setup(2, sm_yinc, 8, d_yinc, lm, rm, (uint16_t)dn,
                           STDL_BLIT_HOP_SRC, STDL_BLIT_OP_AND, skew);
        for (p = 0; p < np; p++) {
            stdl_blit_pass(smbase, dbase + (uintptr_t)(p * 2),
                           (uint16_t)dn, (uint16_t)h);
        }
    }
    /* the copy, or the masked blit's second XOR: same registers */
    stdl_blitter_setup(xinc, cs_yinc, xinc, cd_yinc, lm, rm, (uint16_t)nw,
                       STDL_BLIT_HOP_SRC,
                       masked ? STDL_BLIT_OP_XOR : STDL_BLIT_OP_SRC, skew);
    for (p = 0; p < passes; p++) {
        stdl_blit_pass(sbase + (uintptr_t)(p * 2),
                       dbase + (uintptr_t)(p * 2),
                       (uint16_t)nw, (uint16_t)h);
    }
    if (dst->mask != NULL) {
        const uintptr_t dmbase = (uintptr_t)(dst->mask
            + stdl_row_off(dy, dst->maskstride) + (dx >> 4) * 2);
        const int16_t dm_yinc =
            (int16_t)(dst->maskstride - (dn - 1) * 2);

        if (masked) {
            /* dstmask &= srcmask inside the span */
            stdl_blitter_go(smbase, 2, sm_yinc, dmbase, 2, dm_yinc,
                            lm, rm, (uint16_t)dn, (uint16_t)h,
                            STDL_BLIT_HOP_SRC, STDL_BLIT_OP_AND, skew);
        } else {
            stdl_blitter_go(0, 0, 0, dmbase, 2, dm_yinc,
                            lm, rm, (uint16_t)dn, (uint16_t)h,
                            STDL_BLIT_HOP_ONES, STDL_BLIT_OP_ZERO, 0);
        }
    }
}
