/*
 * STDL - Planar Display Library for Atari ST
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * Responsive screens (stdl_responsive.h): on a TT or a Falcon, the
 * display mode, its pages, its colours and Flip, for a program that
 * asked for more than an ST has.
 *
 * The screen's surfaces are the model's: 8-plane ones for the colour
 * (planes8.c), whose drawing calls widen the box of the page drawn
 * into (resp_touch) so that Flip presents that box alone; or a 4-plane
 * screen for a tall one without it (tall4.c). On a TT each row goes on
 * two lines (TT Low cannot double them itself); on a Falcon the VIDEL
 * doubles them on VGA, and an RGB monitor or a TV has 200 lines, or 240
 * with the VIDEL's window opened (resp_falcon_window), its lines 320
 * pixels as on VGA. A page's box is what changed on it since it was
 * last shown, as each page keeps its own picture.
 */

#include <stdlib.h>
#include <string.h>
#include "responsive.h"

#ifdef __m68k__
#include <osbind.h>
#include <mint/falcon.h>

/* the VIDEL's vertical blank's start and end, and the picture's first
 * line and the line after its last: in half-lines of a field */
#define VIDEL_VBB (*(volatile uint16_t *)0xFFFF82A4UL)
#define VIDEL_VBE (*(volatile uint16_t *)0xFFFF82A6UL)
#define VIDEL_VDB (*(volatile uint16_t *)0xFFFF82A8UL)
#define VIDEL_VDE (*(volatile uint16_t *)0xFFFF82AAUL)
#else
/* host tests: the machine the screen is set on, a TT unless these say
 * a Falcon, on VGA or RGB */
int stdl_host_resp_falcon, stdl_host_resp_vga;
/* the TT's or the Falcon's 256 colour registers, as their words */
uint32_t stdl_host_resp_regs[256];
/* a Falcon's RGB with no room to open its window, and how often it
 * was asked to */
int stdl_host_resp_noroom, stdl_host_resp_windows;
#endif

resp_state stdl_rs;

/*
 * The console on a TT. TOS writes its text to page 0, its Logbase
 * since the mode set, in TT Low's own layout: eight planes, both lines
 * of each row, the bands outside the picture too. The present writes
 * only what the program drew - a tall 16-colour screen compares planes
 * 0-3 of the even lines, an 8-plane one copies the box drawn to the odd
 * lines - so text printed after the mode set stayed through the picture
 * for good. Every character TOS sends to the screen goes through its
 * xconout vectors (CON: and the raw console), and a hook there sets a
 * flag on its way to TOS's own routine; the Flip that next shows page 0
 * puts the page back whole. A Falcon's console writes the program's
 * own page, as an ST's does.
 */
volatile uint8_t stdl_resp_con_wrote;

#ifdef __m68k__
#define XCONOUT ((volatile uint32_t *)0x57EUL)   /* a BIOS device's */
uint32_t stdl_resp_con_old[2];
void stdl_resp_con2(void), stdl_resp_con5(void);

/* the flag, then TOS's routine, the stack as TOS left it */
__asm__(
"    .text\n"
"    .even\n"
"    .globl " STDL_ASM_SYM(stdl_resp_con2) "\n"
STDL_ASM_SYM(stdl_resp_con2) ":\n"
"    st " STDL_ASM_SYM(stdl_resp_con_wrote) "\n"
"    move.l " STDL_ASM_SYM(stdl_resp_con_old) ",-(%sp)\n"
"    rts\n"
"    .even\n"
"    .globl " STDL_ASM_SYM(stdl_resp_con5) "\n"
STDL_ASM_SYM(stdl_resp_con5) ":\n"
"    st " STDL_ASM_SYM(stdl_resp_con_wrote) "\n"
"    move.l " STDL_ASM_SYM(stdl_resp_con_old) "+4,-(%sp)\n"
"    rts\n");

static void resp_con_release(void)
{
    XCONOUT[2] = stdl_resp_con_old[0];
    XCONOUT[5] = stdl_resp_con_old[1];
}
#endif

/* page 0 after the console wrote it: the bands cleared, and the box
 * the whole picture - every group of it, on the tall 16-colour screen,
 * whose box is otherwise empty (tall4.c) */
static void resp_whole(resp_box *b)
{
    const uint32_t a = stdl_row_off(stdl_rs.top, (uint16_t)stdl_rs.line);
    const uint32_t z = stdl_row_off(stdl_rs.top + (stdl_rs.h << stdl_rs.dbl),
                                    (uint16_t)stdl_rs.line);

    stdl_resp_con_wrote = 0;
    memset(stdl_rs.page[0], 0, a);
    memset(stdl_rs.page[0] + z, 0, stdl_rs.page_bytes - z);
    b->x0 = 0;
    b->y0 = 0;
    b->x1 = (int16_t)(stdl_rs.w - 1);
    b->y1 = (int16_t)(stdl_rs.h - 1);
}

static int resp_enter(int w, int h, int bpp);
static const resp_model *resp_pick(int w, int h, int bpp);
static void resp_st_mode(int h);
static void resp_update(int n, const STDL_Rect *rects);
static void resp_fade(const STDL_Palette *target, int frames);

static const stdl_resp_video_t resp_video = {
    resp_enter, resp_set_mode, resp_flip, resp_shutdown, resp_st_mode,
    resp_update, resp_fade
};

int stdl_use_responsive(unsigned what, const struct stdl_resp_model *colour,
                        const struct stdl_resp_model *tall,
                        void (*st_tall)(int h),
                        const struct stdl_resp_banks *banks,
                        const struct stdl_resp_model *wide)
{
    if (what & ~(STDL_RESPONSIVE_COLOUR | STDL_RESPONSIVE_TALL
                 | STDL_RESPONSIVE_HEIGHT | STDL_RESPONSIVE_BANKS
                 | STDL_RESPONSIVE_WIDE | STDL_RESPONSIVE_PIXELS)) {
        STDL_SetError("unknown responsive option");
        return -1;
    }
    if (stdl_resp_screen != NULL) {
        STDL_SetError("a responsive screen is already set");
        return -1;
    }
    stdl_rs.colour = colour;
    stdl_rs.tall = tall;
    stdl_rs.wide = wide;
    stdl_rs.st_tall = st_tall;
    stdl_resp_bank = banks;
    stdl_resp_video = (colour != NULL || tall != NULL || wide != NULL)
                    ? &resp_video : NULL;
    return 0;
}

/*
 * First in every mode set (video.c): whether a responsive screen takes
 * it. Only a TT or a Falcon has its own screen for these; an ST's tall
 * screen is its own, with the bottom border open (resp_st_mode), and
 * the display's own height is its 200 lines. A screen of its already up
 * goes first, whichever way the set goes: kept, a second request got
 * the first one's screen back, and under an ST mode set its mode stayed
 * up beneath the ST's pages, surfaces made after it with 8 planes. For
 * an ST set the display is ST Low again before the set's own work, its
 * colours to the ST's registers (the shutdown drops the sink). The wide
 * screen asked for on an ST is its 320 pixels, which the error says.
 */
static int resp_enter(int w, int h, int bpp)
{
    const resp_model *m = resp_pick(w, h, bpp);
    const int take = m != NULL && stdl.mach.mch_cookie >= 0x00020000UL;

    if (m != NULL && m == stdl_rs.wide && !take) {
        STDL_SetError("640x480: an ST has 320 pixels");
    }
    if (stdl_resp_screen != NULL) {
        resp_shutdown();
#ifdef __m68k__
        if (!take) {
            (void)Setscreen(stdl.page[0], stdl.page[0], 0);
            stdl_vbl_hz = stdl_measure_vbl();
        }
#endif
    }
    return take;
}

/* after an ST mode set (video.c): what an ST does itself */
static void resp_st_mode(int h)
{
    if (stdl_rs.st_tall != NULL) {
        stdl_rs.st_tall(h);
    }
}

/* what a program drew on the screen itself (STDL_UpdateRects, the SDL
 * shim's SDL_UpdateRect): an 8-plane screen's box widens with it; a
 * 4-plane one's Flip finds every change itself */
static void resp_update(int n, const STDL_Rect *rects)
{
    int i;

    if (stdl_rs.model == NULL || stdl_rs.model->planes != 8) {
        return;
    }
    if (rects == NULL || n <= 0) {
        resp_touch(&stdl_rs.screen.s, 0, 0, stdl_rs.w - 1, stdl_rs.h - 1);
        return;
    }
    for (i = 0; i < n; i++) {
        resp_touch(&stdl_rs.screen.s, rects[i].x, rects[i].y,
                   rects[i].x + rects[i].w - 1, rects[i].y + rects[i].h - 1);
    }
}

void p8_init_surface(STDL_Surface *s, int w, int h)
{
    s->w = (int16_t)w;
    s->h = (int16_t)h;
    s->planes = 8;
    s->clip.x = 0;
    s->clip.y = 0;
    s->clip.w = (uint16_t)w;
    s->clip.h = (uint16_t)h;
    s->format = &stdl_rs.format;
}

void resp_touch_points(const STDL_Surface *d, const STDL_Point *p, int n)
{
    int x0, y0, x1, y1;

    if (d != stdl_rs.track || n <= 0) {
        return;
    }
    x0 = x1 = p->x;
    y0 = y1 = p->y;
    while (--n > 0) {
        p++;
        if (p->x < x0) x0 = p->x;
        if (p->x > x1) x1 = p->x;
        if (p->y < y0) y0 = p->y;
        if (p->y > y1) y1 = p->y;
    }
    resp_touch(d, x0, y0, x1, y1);
}

/* ---------------------------------------------------------------- */
/* the bench's view of Flip (stdl_bench.h)                          */

const STDL_PresentStats *STDL_GetPresentStats(void)
{
    return &stdl_rs.stats;
}

/* ---------------------------------------------------------------- */
/* the colours                                                      */

/* a colour as its register's word: the Falcon's 6 bits a channel, the
 * TT's 4 */
static uint32_t resp_word(const STDL_Colour *c)
{
    if (stdl_rs.falcon) {
        return ((uint32_t)(c->r & 0xFC) << 24) | ((uint32_t)(c->g & 0xFC) << 16)
             | (uint32_t)(c->b & 0xFC);
    }
    return (uint32_t)(((c->r >> 4) << 8) | (c->g & 0xF0) | (c->b >> 4));
}

/* words [first, first + n) into the TT's or the Falcon's registers */
static void resp_put(const uint32_t *w, int first, int n)
{
#ifdef __m68k__
    if (stdl_rs.falcon) {
        volatile uint32_t *r = STDL_FALCONPAL + first;

        while (--n >= 0) {
            *r++ = *w++;
        }
    } else {
        volatile uint16_t *r = STDL_TTPAL + stdl_rs.bank + first;

        while (--n >= 0) {
            *r++ = (uint16_t)*w++;
        }
    }
#else
    first += stdl_rs.bank;
    while (--n >= 0) {
        stdl_host_resp_regs[first++] = *w++;
    }
#endif
}

/* colours [first, first + n) of `c` into the registers, now */
static void resp_registers(const STDL_Colour *c, int first, int n)
{
    int i;

    for (i = 0; i < n; i++) {
        const uint32_t w = resp_word(c + i);

        resp_put(&w, first + i, 1);
    }
}

/*
 * Staged colours (STDL_StagePalette) on an 8-plane screen: the
 * registers' words, worked out where a change is made and written in
 * the next blank by staging's flush (palstage.c), as the sixteen are.
 * A triple-buffered Flip comes back before its page is shown, and its
 * wait can span the blank that takes the page before, so it holds the
 * colours staged before it out of that blank (resp_flip); and a change
 * staged while a flip's colours still wait waits for them to go, so
 * each set is shown with the page it came with.
 */
static uint32_t *resp_pend;             /* 256, from the first staged */
static volatile uint16_t resp_lo, resp_hi;  /* the entries waiting    */
static volatile uint8_t resp_dirty;
static volatile uint8_t resp_hold;      /* not in this blank          */
static volatile uint8_t resp_flipset;   /* what waits is a flip's     */

/* in the blank (stdl_pal_flush8) */
static void resp_flush(void)
{
    if (resp_dirty && !resp_hold) {
        resp_put(resp_pend + resp_lo, resp_lo, resp_hi + 1 - resp_lo);
        resp_dirty = 0;
        resp_flipset = 0;
    }
}

/* the screen's colours [first, first + n), staged; 0 without the
 * memory for them, and they go now, as unstaged ones do */
static int resp_stage(int first, int n)
{
    int i, lo, hi;

    if (resp_pend == NULL) {
        resp_pend = malloc(256 * sizeof(uint32_t));
        if (resp_pend == NULL) {
            return 0;
        }
    }
    while (resp_flipset) {
    }
    resp_hold = 1;
    lo = first;
    hi = first + n - 1;
    if (resp_dirty) {
        if (resp_lo < lo) {
            lo = resp_lo;
        }
        if (resp_hi > hi) {
            hi = resp_hi;
        }
    }
    /* the whole span the blank writes, from the colours as they stand:
     * the entries between two changes are what the registers hold */
    for (i = lo; i <= hi; i++) {
        resp_pend[i] = resp_word(&stdl_rs.colours[i]);
    }
    resp_lo = (uint16_t)lo;
    resp_hi = (uint16_t)hi;
    resp_dirty = 1;
    resp_hold = 0;
    return 1;
}

/* every word written to the ST's sixteen registers (stdl_pal_write),
 * staged or not, onto the TT's or the Falcon's: their modes read their
 * own. A word is the ST's 4 bits a channel, so an 8-plane screen keeps
 * that entry at 4 bits too, and a staged set waiting keeps it as well */
static void resp_pal_word(int index, uint16_t word)
{
    uint32_t w;

    stdl_hw_to_rgb(word, &stdl_rs.colours[index]);
    w = resp_word(&stdl_rs.colours[index]);
    resp_put(&w, index, 1);
    /* outside the span waiting, the next change's conversion covers it */
    if (resp_pend != NULL) {
        resp_pend[index] = w;
    }
}

int resp_set_colours(STDL_Surface *s, const STDL_Colour *c, int first,
                     int n)
{
    int i;

    /* the screen's colours alone: an 8-plane surface has no palette of
     * its own */
    if (s != &stdl_rs.screen.s || c == NULL || first < 0 || first > 255) {
        return 0;
    }
    if (n > 256 - first) {
        n = 256 - first;
    }
    if (n <= 0) {
        return 1;
    }
    for (i = 0; i < n; i++) {
        stdl_rs.colours[first + i] = c[i];
    }
    if (stdl_pal_apply_hook == NULL || !resp_stage(first, n)) {
        resp_registers(&stdl_rs.colours[first], first, n);
    }
    return 1;
}

/* STDL_FadeTo on an 8-plane screen: all 256, each step worked out
 * before its blank and written after it, as the sixteen's are, or in
 * it, staged */
static void resp_fade(const STDL_Palette *target, int frames)
{
    STDL_Colour from[256], step[256];
    int f, i, n;

    if (frames > 32767) {
        frames = 32767;
    }
    n = target->ncolors > 256 ? 256 : target->ncolors;
    memcpy(from, stdl_rs.colours, sizeof(from));
    for (f = 1; f <= frames; f++) {
        for (i = 0; i < n; i++) {
            step[i].r = (uint8_t)(from[i].r + STDL_DivS16(STDL_MulS16(
                target->colors[i].r - from[i].r, f), frames));
            step[i].g = (uint8_t)(from[i].g + STDL_DivS16(STDL_MulS16(
                target->colors[i].g - from[i].g, f), frames));
            step[i].b = (uint8_t)(from[i].b + STDL_DivS16(STDL_MulS16(
                target->colors[i].b - from[i].b, f), frames));
            step[i].unused = 0;
        }
        /* staged, a step goes in the blank waited for */
        if (stdl_pal_apply_hook == NULL) {
            STDL_WaitVBL();
        }
        resp_set_colours(&stdl_rs.screen.s, step, 0, n);
        if (stdl_pal_apply_hook != NULL) {
            STDL_WaitVBL();
        }
    }
}

/* ---------------------------------------------------------------- */
/* the mode                                                         */

/* no memory for a third page, or for the model's own copy of one
 * (tall4.c): double-buffered, told why, as an ST's screen is
 * (stdl_video.h) */
void resp_third_lost(void)
{
    STDL_SetError("out of memory for a third responsive screen page");
    stdl_stram_free(stdl_rs.page_alloc[2]);
    stdl_rs.page_alloc[2] = NULL;
    stdl_rs.page[2] = NULL;
    stdl_rs.npages = 2;
}

/*
 * A Falcon's RGB or TV, its mode set, made 1.2 times as tall: the
 * VIDEL's window opened by 40 half-lines at each end, 20 lines of the
 * beam, the window TOS's overscan modes have. 200 lines make 240, and
 * 400 interlaced 480. TOS's overscan widens the line as well, to 384
 * pixels with the picture 32 in, and the VIDEL reads those margins
 * from the page every line; opened here, the line is the mode's own,
 * laid out as on VGA, and the VIDEL draws the sides as the border.
 * NTSC has too few lines below the picture for 20 more, so the window
 * moves up into those above by what it lacks. 0, the window as it
 * was, where a mode set some other way leaves no room above either.
 * Read after the VBL that takes the mode set.
 */
static int resp_falcon_window(void)
{
#ifdef __m68k__
    int vdb, vde, vbb, vbe;

    STDL_WaitVBL();
    vdb = (VIDEL_VDB & 0x7FF) - 40;
    vde = (VIDEL_VDE & 0x7FF) + 40;
    vbb = VIDEL_VBB & 0x7FF;
    vbe = VIDEL_VBE & 0x7FF;
    if (vde > vbb) {
        vdb -= vde - vbb;
        vde = vbb;
    }
    if (vdb < vbe) {
        return 0;
    }
    VIDEL_VDB = (uint16_t)vdb;
    VIDEL_VDE = (uint16_t)vde;
    return 1;
#else
    stdl_host_resp_windows++;
    return !stdl_host_resp_noroom;
#endif
}

/* the screen a call asks for of those asked for: the wide one for more
 * than 320 pixels, the colour or the tall one for 320, or none */
static const resp_model *resp_pick(int w, int h, int bpp)
{
    return stdl_rs.wide != NULL && w > 320 ? stdl_rs.wide
         : stdl_rs.colour != NULL && bpp >= 8 ? stdl_rs.colour
         : stdl_rs.tall != NULL && h > 200 ? stdl_rs.tall : NULL;
}

STDL_Surface *resp_set_mode(int w, int h, int bpp, uint32_t flags)
{
    const int tall = stdl_rs.tall != NULL && h > 200;
    const resp_model *m = resp_pick(w, h, bpp);
    int i, rows, bytes, vga, lines, own;
    uint8_t *p;
#ifdef __m68k__
    int16_t mode = 0;
#endif

    if (m == NULL) {
        STDL_SetError("no responsive screen asked for");
        return NULL;
    }
#ifdef __m68k__
    stdl_rs.falcon = (uint8_t)stdl_is_falcon();
    vga = stdl_rs.falcon && VgetMonitor() == MON_VGA;
#else
    stdl_rs.falcon = (uint8_t)stdl_host_resp_falcon;
    vga = stdl_host_resp_vga;
#endif
    stdl_rs.dbl = 0;
    stdl_rs.bank = 0;
    stdl_rs.w = 320;
    if (m->w != 0) {
        /* a screen of the model's own size (wide4.c): a line a row */
        stdl_rs.w = m->w;
        lines = rows = m->h;
        stdl_rs.line = (int16_t)(m->w >> (m->planes == 8 ? 0 : 1));
    } else {
        rows = tall ? 240 : 200;
        /* 320 pixels in the screen's planes, in bytes */
        bytes = m->planes == 8 ? 320 : 160;
        if (!stdl_rs.falcon) {
            /* TT Low, 8 planes whatever the screen's */
            lines = 480;
            stdl_rs.line = 320;
            stdl_rs.dbl = 1;
        } else {
            /* VGA's 240 lines, doubled; RGB's or a TV's 200, or 240
             * with the window opened after the mode set */
            lines = vga ? 240 : rows;
            stdl_rs.line = (int16_t)bytes;
        }
#ifdef __m68k__
        if (stdl_rs.falcon) {
            mode = (int16_t)((m->planes == 8 ? BPS8 : BPS4) | COL40
                             | (vga ? (VGA | VERTFLAG)
                                    /* the desktop's PAL or NTSC: a set
                                     * or a monitor made for one may not
                                     * sync to the other */
                                    : (stdl.old_vmode & PAL)));
        }
#endif
    }
    stdl_rs.page_bytes = stdl_row_off(lines, (uint16_t)stdl_rs.line);
    /* always double-buffered: a page is shown while the next is drawn,
     * and a third asked for lets the next frame start before the VBL */
    stdl_rs.npages = (flags & STDL_TRIPLEBUF) ? 3 : 2;
    for (i = 0; i < stdl_rs.npages; i++) {
        stdl_rs.page_alloc[i] = stdl_stram_alloc(stdl_rs.page_bytes + 256);
        if (stdl_rs.page_alloc[i] == NULL && i == 2) {
            resp_third_lost();
            break;
        }
        if (stdl_rs.page_alloc[i] == NULL) {
            STDL_SetError("out of memory for a responsive screen page");
            resp_shutdown();
            return NULL;
        }
        p = (uint8_t *)(((uintptr_t)stdl_rs.page_alloc[i] + 255)
                        & ~(uintptr_t)255);
        memset(p, 0, stdl_rs.page_bytes);
        stdl_rs.page[i] = p;
    }
    stdl_rs.h = (int16_t)rows;
    stdl_rs.top = (int16_t)((((lines >> stdl_rs.dbl) - rows) >> 1)
                            << stdl_rs.dbl);
    for (i = 0; i < 3; i++) {
        stdl_rs.box[i].x0 = 1;
        stdl_rs.box[i].x1 = 0;
    }

    /* the ST's default sixteen, as an ST screen has; an 8-plane
     * screen's other 240 black */
    stdl_default_colours();
    memset(stdl_rs.colours, 0, sizeof(stdl_rs.colours));
    memcpy(stdl_rs.colours, stdl.colours, 16 * sizeof(STDL_Colour));
    if (m->planes == 8) {
        stdl_rs.palette.ncolors = 256;
        stdl_rs.palette.colors = stdl_rs.colours;
    } else {
        stdl_rs.palette.ncolors = 16;
        stdl_rs.palette.colors = stdl.colours;
    }
    stdl_rs.format.palette = &stdl_rs.palette;
    stdl_rs.format.BitsPerPixel = m->planes;
    stdl_rs.format.BytesPerPixel = 1;

    memset(&stdl_rs.screen, 0, sizeof(stdl_rs.screen));
    p8_init_surface(&stdl_rs.screen.s, stdl_rs.w, rows);
    stdl_rs.screen.s.planes = m->planes;
    stdl_rs.model = m;
    /* kept after a tall screen, for 8-plane surfaces an earlier
     * screen left */
    if (m->ops != NULL) {
        stdl_resp = m->ops;
    }
    stdl_rs.track = &stdl_rs.screen.s;  /* a model's init may clear it */
    if (m->screen_init() < 0) {
        resp_shutdown();
        return NULL;
    }
    stdl_rs.screen.s.flags = STDL_SCREEN | STDL_HWSURFACE | STDL_FULLSCREEN
                           | STDL_HWPALETTE | STDL_DOUBLEBUF
                           | (stdl_rs.npages == 3 ? STDL_TRIPLEBUF : 0);
    stdl_rs.back = 1;
    m->screen_page(1);

    /* a resolution change clears the screen, as the console is reset
     * with it, and sets its own colours: ours go after */
    if (m->display != NULL) {
        m->display(vga);
    }
#ifdef __m68k__
    else if (stdl_rs.falcon) {
        (void)VsetScreen(stdl_rs.page[0], stdl_rs.page[0], 3, mode);
    } else {
        (void)Setscreen(stdl_rs.page[0], stdl_rs.page[0], 7);
    }
#endif
    /* a Falcon's RGB or TV: rows past its mode's own lines (400
     * interlaced for the wide screen, 200 for the others) are the
     * window opened; where it cannot be, the mode's */
    own = m->w != 0 ? 400 : 200;
    if (stdl_rs.falcon && !vga && rows > own && !resp_falcon_window()) {
        stdl_rs.h = stdl_rs.screen.s.h = (int16_t)own;
        stdl_rs.screen.s.clip.h = (uint16_t)own;
    }
#ifdef __m68k__
    stdl_vbl_hz = stdl_measure_vbl();
    stdl.asked = STDL_FRCLOCK - 1;
    if (stdl_rs.top > 0) {
        /*
         * The console writes at the top of page 0, and a screen of 200
         * rows centred has rows above it that nothing redraws: what a
         * program printed stayed there, every other frame. The cursor
         * goes past them, into the picture, where the program's own
         * drawing covers it as an ST's does (a cell 8 or 16 lines
         * high: the line is at least `top` either way).
         */
        char esc[7] = { 27, 'f', 27, 'Y', 0, 32, 0 };

        esc[4] = (char)(32 + ((stdl_rs.top + 7) >> 3));
        (void)Cconws(esc);
    }
    /* once: a second mode set would chain the hook onto itself. Only
     * where a row is two lines: TT Medium's console writes the screen's
     * own layout, as an ST's and a Falcon's do */
    if (stdl_rs.dbl && stdl_shutdown_console == NULL) {
        stdl_resp_con_old[0] = XCONOUT[2];
        stdl_resp_con_old[1] = XCONOUT[5];
        XCONOUT[2] = (uint32_t)(uintptr_t)stdl_resp_con2;
        XCONOUT[5] = (uint32_t)(uintptr_t)stdl_resp_con5;
        stdl_shutdown_console = resp_con_release;
    }
#endif
    stdl_resp_con_wrote = 0;
    stdl_pal_write = resp_pal_word;
    if (m->planes == 8) {
        stdl_pal_flush8 = resp_flush;
        resp_registers(stdl_rs.colours, 0, 256);
    } else {
        stdl_palette_apply_hw();
    }
    stdl_resp_screen = &stdl_rs.screen.s;
    return stdl_resp_screen;
}

void resp_flip(void)
{
    resp_box *b = &stdl_rs.box[stdl_rs.back];
    /* colours staged for this page wait for the blank that shows it,
     * not one landing in the present (a TT's whole page takes the
     * best part of a frame) or one taking the page before; a triple
     * flip's still waiting go in that one, as they should */
    const int hold = !resp_flipset;

    if (hold) {
        resp_hold = 1;
    }
    if (stdl_rs.model->present != NULL) {
        const uint32_t t0 = STDL_GetHz38400();

        if (stdl_rs.back == 0 && stdl_resp_con_wrote) {
            resp_whole(b);
        }
        stdl_rs.model->present(stdl_rs.back, b);
        stdl_rs.stats.present_time += STDL_GetHz38400() - t0;
    }
    b->x0 = 1;
    b->x1 = 0;
    stdl_rs.stats.flips++;
    stdl_rs.stats.shown = stdl_rs.page[stdl_rs.back]
                        + stdl_row_off(stdl_rs.top, (uint16_t)stdl_rs.line);
    stdl_rs.stats.shown_bytes = stdl_row_off(stdl_rs.h << stdl_rs.dbl,
                                             (uint16_t)stdl_rs.line);
#ifdef __m68k__
    /*
     * Triple-buffered, as an ST's flip (video.c): the wait is for the
     * last request to have been taken, so the page asked for two flips
     * ago is off the screen, before this one goes in; the next frame
     * starts in that page at once, and one longer than a VBL never
     * waits. Double-buffered, for the VBL that shows this page.
     */
    while (stdl_rs.npages == 3 && STDL_FRCLOCK == stdl.asked) {
    }
    (void)Setscreen((void *)-1L, stdl_rs.page[stdl_rs.back], -1);
    if (stdl_rs.npages == 3) {
        stdl.asked = STDL_FRCLOCK;
    }
#endif
    if (hold) {
        /* triple-buffered, a change staged next waits for these */
        resp_flipset = (uint8_t)(stdl_rs.npages == 3 && resp_dirty);
        resp_hold = 0;
    }
#ifdef __m68k__
    if (stdl_rs.npages != 3) {
        STDL_WaitVBL();
    }
#endif
    if (++stdl_rs.back == stdl_rs.npages) {
        stdl_rs.back = 0;
    }
    stdl_rs.model->screen_page(stdl_rs.back);
}

/* after the desktop is back (restore_all), or a failed mode set */
void resp_shutdown(void)
{
    int i;

    if (stdl_rs.model != NULL) {
        stdl_rs.model->screen_free();
        stdl_rs.model = NULL;
    }
    stdl_pal_write = NULL;
    /* before the words go, as the blank may be reading them */
    stdl_pal_flush8 = NULL;
    free(resp_pend);
    resp_pend = NULL;
    resp_dirty = 0;
    resp_flipset = 0;
    resp_hold = 0;
    stdl_rs.track = NULL;
    for (i = 0; i < 3; i++) {
        stdl_stram_free(stdl_rs.page_alloc[i]);
        stdl_rs.page_alloc[i] = NULL;
        stdl_rs.page[i] = NULL;
    }
    stdl_rs.page_bytes = 0;
    stdl_resp_screen = NULL;
}
