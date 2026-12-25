/*
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
/*
 * 8-plane surfaces (STDL_RESPONSIVE_COLOUR) against their reference.
 *
 * The reference (p8ref.c) is the planar routines run twice, on the
 * colours' low and high nibbles, so it is as right as they are and as
 * the nibble split; planes8.c is code of its own throughout. The same
 * seeded run of calls - fills, lines, points, blits plain, shifted and
 * keyed, sprites pre-shifted and not, text on and off its grid, clips,
 * converters - goes through each, and every display page after every
 * Flip must be byte for byte the same, on a TT's 480 doubled lines and
 * a Falcon's 240 and 200, and tall, 240 rows on each (a Falcon's RGB
 * with its window opened). Off-screen surfaces and their masks are
 * compared pixel by pixel at the end.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../../src/responsive.h"

#ifdef __m68k__
/* the machine's own screen; these only name it in the messages */
static int stdl_host_resp_falcon, stdl_host_resp_vga;
#define SET_MACHINE(f, v) ((void)(f), (void)(v))
#else
extern int stdl_host_resp_falcon, stdl_host_resp_vga;
extern int stdl_host_resp_noroom, stdl_host_resp_windows;
extern int stdl_host_resp_bank;
extern uint32_t stdl_host_resp_regs[256];
#define SET_MACHINE(f, v) (stdl_host_resp_falcon = (f), \
                           stdl_host_resp_vga = (v))
#endif
int p8ref_use(unsigned what);

/* the options and the height a run asks for; over 200 rows, g_tall:
 * the tall screen, or the display's own height, which a TT and a
 * Falcon show alike */
static unsigned g_what = STDL_RESPONSIVE_COLOUR;
static uint32_t g_flags = STDL_DOUBLEBUF;   /* the random run's mode */
static unsigned g_tall = STDL_RESPONSIVE_TALL;
static int g_h = 200;
/* which of the later calls a run makes (TEST_OPS, a bitmask, for
 * finding which one two runs part on) */
static unsigned g_ops = ~0u;
#define OP(b) (g_ops & (1u << (b)))

static int use_lib(void)
{
    return STDL_UseResponsive(g_what);
}

static int use_ref(void)
{
    return p8ref_use(g_what);
}

static int failures;

#define CHECK(cond, ...) do { \
    if (!(cond)) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); \
        fprintf(stderr, __VA_ARGS__); \
        fprintf(stderr, "\n"); \
    } \
} while (0)

static unsigned rng_state;
static unsigned rnd(void)
{
    rng_state = rng_state * 1103515245u + 12345u;
    return (rng_state >> 16) & 0x7FFF;
}
static int rr(int lo, int hi)            /* lo..hi inclusive */
{
    return lo + (int)(rnd() % (unsigned)(hi - lo + 1));
}

#define FRAMES  48
#define NSPR    10

/*
 * Built for the machine as well (RESPCHK.TOS, the header of main says
 * how): there it runs on that machine's own screen, and keeps a hash
 * of each page where the host keeps the page, as 48 frames of two
 * pages twice over would not fit.
 */
static uint32_t fnv(const uint8_t *p, uint32_t n)
{
    const uint32_t *w = (const uint32_t *)p;
    uint32_t h = 2166136261u;

    /* h * 33 + each long, a shift and an add on a 68000: FNV's byte
     * multiply was a __mulsi3 call a byte there, every page of every
     * frame. Pages are whole longs (153.6K, 64-77K) */
    for (n >>= 2; n-- > 0; ) {
        h = (h << 5) + h + *w++;
    }
    return h;
}

typedef struct {
    uint8_t *pages[FRAMES][3];
    uint32_t hash[FRAMES][3];
    int npages;
    uint8_t *surf[4];           /* off-screen surfaces, a byte a pixel */
    uint8_t *mask[4];           /* their masks, a byte a pixel       */
    uint32_t page_bytes;
} run_t;

static uint8_t font8[96 * 8], font12[96 * 2 * 10];
static STDL_Font f8 = { 8, 8, 32, 127, 1, font8 };
static STDL_Font f12 = { 12, 10, 32, 127, 2, font12 };

static int mask_bit(const STDL_Surface *s, int x, int y)
{
    const uint16_t *m;

    if (s->mask == NULL) {
        return 0;
    }
    m = (const uint16_t *)(s->mask + (size_t)y * s->maskstride);
    return (m[x >> 4] >> (15 - (x & 15))) & 1;
}

/* the first of a TT page's lines from..to-1, a row's first, that the
 * line under it does not repeat, or -1 */
static int undoubled(const uint8_t *page, int line, int from, int to)
{
    int l;

    for (l = from; l < to; l += 2) {
        if (memcmp(page + (size_t)l * line, page + (size_t)(l + 1) * line,
                   (size_t)line) != 0) {
            return l;
        }
    }
    return -1;
}

static void snap(const STDL_Surface *s, uint8_t **pix, uint8_t **msk)
{
    int x, y;

    *pix = malloc((size_t)s->w * s->h);
    *msk = malloc((size_t)s->w * s->h);
    for (y = 0; y < s->h; y++) {
        for (x = 0; x < s->w; x++) {
            (*pix)[y * s->w + x] = STDL_GetPixel(s, x, y);
            (*msk)[y * s->w + x] = (uint8_t)mask_bit(s, x, y);
        }
    }
}

static STDL_Rect rect(int x, int y, int w, int h)
{
    STDL_Rect r;

    r.x = (int16_t)x; r.y = (int16_t)y;
    r.w = (uint16_t)w; r.h = (uint16_t)h;
    return r;
}

/* the first byte two pages differ at, as a pixel */
static void where(const uint8_t *a, const uint8_t *b, uint32_t n)
{
    uint32_t i;

    for (i = 0; i < n && a[i] == b[i]; i++) {
    }
    if (i < n) {
        printf("      first difference: line %u, x %u, plane %u\n",
               (unsigned)(i / (unsigned)stdl_rs.line),
               (unsigned)((i % (unsigned)stdl_rs.line) / 16 * 16),
               (unsigned)((i % 16) / 2));
    }
}

static void one_run(int (*use)(void), unsigned seed, run_t *out)
{
    STDL_Surface *scr, *bg, *keyed, *dmask, *glyphs;
    STDL_Sprite *spr[NSPR];
    STDL_Tileset *ts[4];
    STDL_Point pts[300];
    STDL_Span spans[24];
    uint8_t c0, c1, c2, c3;
    int a0, a1, a2;
    STDL_SpriteAt at[6];
    uint8_t chunky[23 * 17], cmap[16];
    STDL_Surface *dup = NULL, *made = NULL;
    uint8_t cols[300], idx[37 * 21], bits[5 * 9], map[16];
    char text[24];
    int i, f, n, k;

    rng_state = seed;
    CHECK(use() == 0, "use");
    scr = stdl_resp_video->set_mode(320, g_h, 8, g_flags);
    CHECK(scr != NULL && scr == stdl_resp_screen, "set_mode");
    out->npages = stdl_rs.npages;
    CHECK(scr == NULL
          || (out->npages == ((g_flags & STDL_TRIPLEBUF) ? 3 : 2)
              && !(scr->flags & STDL_TRIPLEBUF) == (out->npages == 2)),
          "%d pages", out->npages);
    CHECK(scr == NULL || scr->h == (g_h > 200 ? 240 : 200), "height");
    if (scr == NULL) {
        return;
    }
    out->page_bytes = stdl_rs.page_bytes;
    CHECK(scr->format->BitsPerPixel == 8, "8 bits");

    /* the background: noise and bands, through the calls themselves */
    bg = STDL_CreateSurface(320, 200);
    CHECK(bg != NULL && STDL_IS_RESP(bg), "8-plane background");
    for (i = 0; i < 400; i++) {
        STDL_Rect r = rect(rr(-20, 330), rr(-20, 210), rr(1, 60),
                           rr(1, 40));
        STDL_FillRect(bg, &r, (uint8_t)rnd());
    }
    for (i = 0; i < 3000; i++) {
        STDL_PutPixel(bg, rr(-5, 324), rr(-5, 204), (uint8_t)rnd());
    }

    /* sprites: strips of frames, keyed on 0 or another colour */
    for (k = 0; k < NSPR; k++) {
        static const int fws[NSPR] = { 5, 8, 16, 17, 23, 32, 40, 9, 31, 1 };
        const int fw = fws[k], nf = rr(1, 3), h = rr(1, 20);
        const uint8_t key = (k & 1) ? 0 : (uint8_t)rr(1, 255);
        STDL_Surface *s = STDL_CreateSurface(fw * nf, h);
        int x, y;

        CHECK(s != NULL, "sprite surface");
        for (y = 0; y < h; y++) {
            for (x = 0; x < fw * nf; x++) {
                STDL_PutPixel(s, x, y,
                              (rnd() & 3) == 0 ? key : (uint8_t)rnd());
            }
        }
        CHECK(STDL_SetColourKey(s, 1, key) == 0, "key");
        spr[k] = STDL_SpriteFromSurface(s, fw, (k % 3) ? STDL_PRESHIFT : 0);
        CHECK(spr[k] != NULL && STDL_IS_RESP(spr[k]), "8-plane sprite");
        STDL_FreeSurface(s);
    }

    /* tilesets: 8 planes, plain and keyed, and 4 planes, plain and
     * keyed, which draw in colours 0-15; each sheet with a remainder
     * past its last whole tile */
    for (k = 0; k < 4; k++) {
        static const int tws[4] = { 16, 32, 48, 16 };
        static const int ths[4] = { 12, 10, 7, 16 };
        /* keys with bits of their own, which the planes must lose
         * under the mask */
        const uint8_t key = k < 2 ? 0xA5 : 3;
        STDL_Surface *s = k < 2
            ? STDL_CreateSurface(tws[k] * 3 + 5, ths[k] * 2 + 1)
            : stdl_surface_create(tws[k] * 2 + 9, ths[k] * 2 + 3);
        int x, y;

        CHECK(s != NULL, "tile sheet");
        for (y = 0; y < s->h; y++) {
            for (x = 0; x < s->w; x++) {
                const uint8_t c = (uint8_t)(k < 2 ? rnd() : rnd() & 15);

                STDL_PutPixel(s, x, y, (rnd() & 3) == 0 ? key : c);
            }
        }
        if (k & 1) {
            CHECK(STDL_SetColourKey(s, 1, key) == 0, "tile key");
        }
        ts[k] = STDL_TilesetFromSurface(s, tws[k], ths[k]);
        CHECK(ts[k] != NULL && ts[k]->planes == (k < 2 ? 8 : 4)
              && ts[k]->masked == (k & 1)
              && ts[k]->ntiles == (k < 2 ? 6 : 4), "tileset %d", k);
        STDL_FreeSurface(s);
    }

    /* a keyed converter surface, and a 1bpp one remapped */
    for (i = 0; i < (int)sizeof(idx); i++) {
        idx[i] = (rnd() % 5) == 0 ? 77 : (uint8_t)rnd();
    }
    keyed = STDL_SurfaceFromIndexed8(idx, 37, 21, 37, 77);
    CHECK(keyed != NULL && STDL_IS_RESP(keyed) && keyed->mask != NULL,
          "keyed converter");
    for (i = 0; i < (int)sizeof(bits); i++) {
        bits[i] = (uint8_t)rnd();
    }
    glyphs = STDL_SurfaceFrom1bpp(bits, 35, 9, 3, 0);
    for (i = 0; i < 16; i++) {
        map[i] = (uint8_t)rnd();
    }
    STDL_RemapSurface(glyphs, map);
    for (i = 0; i < 9; i++) {
        STDL_PutPixel(glyphs, rr(0, 34), rr(0, 8), (uint8_t)rr(0, 15));
    }
    STDL_RemapSurface(glyphs, map);

    /* a masked destination: drawn on, then used as a keyed source */
    dmask = STDL_SurfaceFromIndexed8(idx, 37, 21, 37, 77);
    STDL_FillRect(dmask, NULL, 0);
    {
        STDL_Rect r = rect(3, 2, 11, 7);
        STDL_FillRect(dmask, &r, 200);
    }
    STDL_PutPixel(dmask, 30, 15, 9);
    STDL_HLine(dmask, 2, 33, 18, 140);
    STDL_VLine(dmask, 20, 0, 20, 141);
    STDL_BlitSurface(keyed, NULL, dmask, NULL);
    {
        /* holes, as on 4 planes, from every call that SETs a colour */
        static const STDL_Point tri[3] = { { 2, 10 }, { 16, 12 }, { 6, 20 } };
        static const STDL_Point pp[3] = { { 30, 2 }, { 31, 3 }, { 32, 4 } };
        static const STDL_Span sp[2] = { { 1, 3, 12 }, { 25, 19, 8 } };
        static const uint8_t pc[3] = { STDL_TRANSPARENT, 9, STDL_TRANSPARENT };
        STDL_Rect r = rect(20, 1, 9, 5);

        STDL_FillRect(dmask, &r, STDL_TRANSPARENT);
        STDL_PutPixel(dmask, 10, 4, STDL_TRANSPARENT);
        STDL_HLine(dmask, 0, 36, 7, STDL_TRANSPARENT);
        STDL_VLine(dmask, 15, 0, 20, STDL_TRANSPARENT);
        STDL_HSpans(dmask, sp, 2, STDL_TRANSPARENT);
        STDL_VSpans(dmask, sp, 2, STDL_TRANSPARENT);
        STDL_Points(dmask, pp, 3, STDL_TRANSPARENT);
        STDL_PointsC(dmask, pp + 1, pc, 2);
        STDL_FillPolygon(dmask, tri, 3, STDL_TRANSPARENT, STDL_DRAW_SET);
        STDL_FillCircle(dmask, 28, 14, 5, STDL_TRANSPARENT);
    }

    STDL_BlitSurface(bg, NULL, scr, NULL);
    for (f = 0; f < FRAMES; f++) {
        if ((f % 7) == 3) {
            STDL_Rect c = rect(rr(-10, 100), rr(-10, 80), rr(50, 300),
                               rr(40, 200));
            STDL_SetClipRect(scr, &c);
        } else if ((f % 7) == 5) {
            STDL_SetClipRect(scr, NULL);
        }
        /* restores, aligned and not */
        for (i = 0; i < 12; i++) {
            const int w = rr(1, 90), h = rr(1, 50);
            STDL_Rect s = rect(rr(-10, 300), rr(-10, 190), w, h);
            STDL_Rect d = (i & 1) ? s : rect(rr(-30, 320), rr(-20, 200), 0, 0);
            STDL_BlitSurface(bg, &s, scr, &d);
        }
        if ((f % 11) == 0) {
            STDL_BlitSurface(bg, NULL, scr, NULL);
        }
        for (i = 0; i < 30; i++) {
            k = rr(0, NSPR - 1);
            STDL_BlitSprite(spr[k], rr(0, spr[k]->nframes - 1), scr,
                            rr(-45, 330), rr(-25, 205));
        }
        n = rr(1, 300);
        for (i = 0; i < n; i++) {
            pts[i].x = (int16_t)rr(-3, 322);
            pts[i].y = (int16_t)rr(-3, 202);
            cols[i] = (uint8_t)rnd();
        }
        STDL_Points(scr, pts, n / 2 + 1, (uint8_t)rnd());
        STDL_PointsC(scr, pts, cols, n);
        for (i = 0; i < 6; i++) {
            STDL_Rect r = rect(rr(-20, 330), rr(-20, 210), rr(0, 70),
                               rr(0, 40));
            STDL_FillRect(scr, &r, (uint8_t)rnd());
        }
        STDL_HLine(scr, rr(-20, 340), rr(-20, 340), rr(-2, 201),
                   (uint8_t)rnd());
        {
            /* the rows a tall screen adds */
            STDL_Rect r = rect(rr(-20, 330), rr(190, 250), rr(1, 70),
                               rr(1, 40));
            STDL_FillRect(scr, &r, (uint8_t)rnd());
            k = rr(0, NSPR - 1);
            STDL_BlitSprite(spr[k], 0, scr, rr(-45, 330), rr(200, 245));
        }
        STDL_VLine(scr, rr(-2, 321), rr(-20, 220), rr(-20, 220),
                   (uint8_t)rnd());
        STDL_Line(scr, rr(-20, 340), rr(-20, 220), rr(-20, 340),
                  rr(-20, 220), (uint8_t)rnd());
        STDL_PutPixel(scr, rr(-1, 320), rr(-1, 200), (uint8_t)rnd());
        for (i = 0; i < (int)sizeof(text) - 1; i++) {
            text[i] = (char)rr(28, 130);
        }
        text[rr(1, (int)sizeof(text) - 1)] = '\0';
        STDL_DrawText(scr, &f8, rr(-30, 20) * 8, rr(-6, 198), text,
                      (uint8_t)rnd());
        STDL_DrawText(scr, &f8, rr(-30, 330), rr(-6, 198), text,
                      (uint8_t)rnd());
        STDL_DrawText(scr, &f12, rr(-30, 330), rr(-9, 198), text,
                      (uint8_t)rnd());
        {
            STDL_Rect d = rect(rr(-40, 330), rr(-25, 205), 0, 0);
            STDL_Rect s = rect(rr(-5, 30), rr(-5, 18), rr(1, 40), rr(1, 25));
            STDL_Rect e = rect(rr(-40, 330), rr(-25, 205), 0, 0);

            STDL_BlitSurface(keyed, NULL, scr, &d);
            STDL_BlitSurface(dmask, &s, scr, &e);
            d = rect(rr(-40, 330), rr(-25, 205), 0, 0);
            STDL_BlitSurface(glyphs, NULL, scr, &d);
        }
        /* spans, the XOR calls, polygons, circles, single characters */
        n = rr(1, 24);
        for (i = 0; i < n; i++) {
            spans[i].x = (int16_t)rr(-30, 330);
            spans[i].y = (int16_t)rr(-10, 250);
            spans[i].len = (int16_t)rr(-2, 90);
        }
        c0 = (uint8_t)rnd(); c1 = (uint8_t)rnd();
        c2 = (uint8_t)rnd(); c3 = (uint8_t)rnd();
        if (OP(0)) STDL_HSpans(scr, spans, n, c0);
        if (OP(1)) STDL_VSpans(scr, spans, n / 2, c1);
        if (OP(2)) STDL_XorHSpans(scr, spans, n, c2);
        if (OP(3)) STDL_XorVSpans(scr, spans + n / 2, n - n / 2, c3);
        {
            STDL_Rect r = rect(rr(-20, 330), rr(-20, 250), rr(0, 80),
                               rr(0, 60));
            c0 = (uint8_t)rnd();
            if (OP(4)) STDL_XorRect(scr, &r, c0);
        }
        a0 = rr(-20, 340); a1 = rr(-20, 340); a2 = rr(-2, 245);
        c0 = (uint8_t)rnd();
        if (OP(5)) STDL_XorHLine(scr, a0, a1, a2, c0);
        a0 = rr(-2, 321); a1 = rr(-20, 260); a2 = rr(-20, 260);
        c0 = (uint8_t)rnd();
        if (OP(6)) STDL_XorVLine(scr, a0, a1, a2, c0);
        a0 = rr(-1, 320); a1 = rr(-1, 240); c0 = (uint8_t)rnd();
        if (OP(7)) STDL_XorPixel(scr, a0, a1, c0);
        for (i = 0; i < 4; i++) {          /* SET, XOR, OR and CLEAR */
            STDL_Point tri[5];
            int v;

            for (v = 0; v < 5; v++) {
                tri[v].x = (int16_t)rr(-40, 360);
                tri[v].y = (int16_t)rr(-40, 280);
            }
            c0 = (uint8_t)rnd();
            if (OP(8)) STDL_FillPolygon(scr, tri, 3 + (i & 1), c0, i);
        }
        a0 = rr(-10, 330); a1 = rr(-10, 250); a2 = rr(0, 40);
        c0 = (uint8_t)rnd();
        if (OP(9)) STDL_FillCircle(scr, a0, a1, a2, c0);
        a0 = rr(-10, 330); a1 = rr(-10, 250); a2 = rr(0, 40);
        c0 = (uint8_t)rnd();
        if (OP(10)) STDL_Circle(scr, a0, a1, a2, c0);
        a0 = rr(-10, 325); a1 = rr(-10, 245); a2 = rr(0, 140);
        c0 = (uint8_t)rnd();
        if (OP(11)) STDL_DrawChar(scr, &f8, a0, a1, a2, c0);
        a0 = rr(-10, 325); a1 = rr(-10, 245); a2 = rr(0, 140);
        c0 = (uint8_t)rnd();
        if (OP(11)) STDL_DrawChar(scr, &f12, a0, a1, a2, c0);
        /* chunky through a map, every walk, and onto a masked surface */
        for (i = 0; i < (int)sizeof(chunky); i++) {
            chunky[i] = (rnd() & 3) == 0 ? 0 : (uint8_t)rnd();
        }
        for (i = 0; i < 16; i++) {
            cmap[i] = (uint8_t)rnd();
        }
        k = rr(0, 3);
        a0 = rr(-30, 330); a1 = rr(-20, 250);
        if (OP(12))
        /* mirrored, the walk starts at the last pixel of a row: 22
         * on, or the last column's 16 x 23 on when column-major */
        STDL_BlitIndexed8(scr, chunky + ((k & 1) ? ((k & 2) ? 368 : 22) : 0),
                          23,
                          a0, a1, (k & 2) ? 17 : 23,
                          (k & 2) ? 23 : 17, cmap,
                          (unsigned)((k & 1) ? STDL_I8_XFLIP : 0)
                          | ((k & 2) ? STDL_I8_COLMAJOR : 0));
        a0 = rr(-5, 30); a1 = rr(-5, 18); a2 = rr(0, 2);
        if (OP(13))
        STDL_BlitIndexed8(dmask, chunky, 23, a0, a1, 23, 17,
                          cmap, (unsigned)(a2 == 0 ? STDL_I8_UNDER
                                           : STDL_I8_MARK));
        /* a batch of sprites */
        for (i = 0; i < 6; i++) {
            at[i].x = (int16_t)rr(-45, 330);
            at[i].y = (int16_t)rr(-25, 245);
            at[i].frame = 0;
        }
        k = rr(0, NSPR - 1);
        if (OP(14)) STDL_BlitSprites(spr[k], at, 6, scr);
        if (OP(18)) {
            /* tiles at any x, which a group boundary takes, and clipped */
            for (i = 0; i < 8; i++) {
                k = rr(0, 3);
                STDL_BlitTile(ts[k], rr(0, ts[k]->ntiles - 1), scr,
                              rr(-60, 330), rr(-20, 245));
            }
            k = rr(0, 3);
            STDL_BlitTile(ts[k], rr(0, ts[k]->ntiles - 1), dmask,
                          rr(-40, 40), rr(-10, 25));
        }
        if (f == 5) {
            dup = STDL_DuplicateSurface(dmask);
            made = STDL_CreateSurface(29, 13);
            CHECK(made != NULL && STDL_CreateMask(made, 1) == 0, "mask");
            STDL_PutPixel(made, 3, 3, 77);
            STDL_FillRect(made, NULL, 0);
            {
                STDL_Rect r = rect(5, 2, 10, 6);
                STDL_FillRect(made, &r, 250);
            }
            /* a hole, and the key that keeps it */
            STDL_FillCircle(made, 14, 6, 4, STDL_TRANSPARENT);
            CHECK(STDL_SetColourKey(made, 1, STDL_TRANSPARENT) == 0, "key");
        }
        if (OP(16)) {
            uint16_t pw[4];
            uint8_t pb[4];

            for (i = 0; i < 4; i++) {
                pw[i] = (uint16_t)rnd();
                pb[i] = (uint8_t)rnd();
            }
            STDL_PutGroup(scr, rr(-20, 340), rr(-2, 241), pw, 0);
            STDL_PutGroup8(scr, rr(0, 340), rr(-2, 241), pb, 0);
            STDL_PutGroup(dmask, rr(0, 36), rr(0, 20), pw,
                          (uint16_t)rnd());
            STDL_PutGroup8(dmask, rr(0, 36), rr(0, 20), pb, (uint8_t)rnd());
        }
        if (OP(17)) {
            /* the blit flags onto the masked surface, keyed and plain
             * sources, shifted: the mask a priority plane */
            static const unsigned fl[3] = {
                STDL_BLIT_UNDER, STDL_BLIT_MARK,
                STDL_BLIT_UNDER | STDL_BLIT_MARK
            };
            STDL_Rect sr = rect(rr(-5, 30), rr(-5, 18), rr(1, 40), rr(1, 25));
            STDL_Rect d = rect(rr(-20, 36), rr(-10, 20), 0, 0);
            STDL_Rect e = rect(rr(-20, 36), rr(-10, 20), 0, 0);

            STDL_BlitSurfaceEx(keyed, &sr, dmask, &d, fl[rr(0, 2)]);
            STDL_BlitSurfaceEx(glyphs, NULL, dmask, &e, fl[rr(0, 2)]);
        }
        if (OP(19)) {
            /* a polygon onto the masked surface, last, so the end's
             * snapshot sees it: its colour marks the mask opaque, a
             * hole marks it and leaves colour 0 */
            STDL_Point tri[3];
            int v;

            for (v = 0; v < 3; v++) {
                tri[v].x = (int16_t)rr(-10, 46);
                tri[v].y = (int16_t)rr(-5, 25);
            }
            c0 = (rnd() % 3) == 0 ? STDL_TRANSPARENT : (uint8_t)rnd();
            STDL_FillPolygon(dmask, tri, 3, c0, rr(0, 3));
        }
        if (dup != NULL && OP(15)) {
            STDL_Rect d = rect(rr(-40, 330), rr(-25, 245), 0, 0);
            STDL_Rect e = rect(rr(-40, 330), rr(-25, 245), 0, 0);

            STDL_BlitSurface(dup, NULL, scr, &d);
            STDL_BlitSurface(made, NULL, scr, &e);
        }
        stdl_resp_video->flip();
        for (i = 0; i < out->npages; i++) {
            out->hash[f][i] = fnv(stdl_rs.page[i], stdl_rs.page_bytes);
#ifndef __m68k__
            out->pages[f][i] = malloc(stdl_rs.page_bytes);
            memcpy(out->pages[f][i], stdl_rs.page[i], stdl_rs.page_bytes);
#endif
        }
    }

    snap(bg, &out->surf[0], &out->mask[0]);
    snap(keyed, &out->surf[1], &out->mask[1]);
    snap(dmask, &out->surf[2], &out->mask[2]);
    snap(glyphs, &out->surf[3], &out->mask[3]);

    for (k = 0; k < NSPR; k++) {
        STDL_FreeSprite(spr[k]);
    }
    for (k = 0; k < 4; k++) {
        STDL_FreeTileset(ts[k]);
    }
    STDL_FreeSurface(dup);
    STDL_FreeSurface(made);
    STDL_FreeSurface(bg);
    STDL_FreeSurface(keyed);
    STDL_FreeSurface(dmask);
    STDL_FreeSurface(glyphs);
    stdl_resp_video->shutdown();
    stdl_resp_screen = NULL;
}

static void free_run(run_t *r)
{
    int f, i;

    for (f = 0; f < FRAMES; f++) {
        for (i = 0; i < 3; i++) {
            free(r->pages[f][i]);
        }
    }
    for (i = 0; i < 4; i++) {
        free(r->surf[i]);
        free(r->mask[i]);
    }
    memset(r, 0, sizeof(*r));
}

static const char *cfg(void)
{
    static char b[64];

    snprintf(b, sizeof(b), "%s%s, %d rows%s%s", stdl_host_resp_falcon
                                                ? "Falcon " : "TT",
            stdl_host_resp_falcon ? (stdl_host_resp_vga ? "VGA" : "RGB")
                                  : "", g_h,
            g_tall == STDL_RESPONSIVE_HEIGHT ? " (height)" : "",
            (g_flags & STDL_TRIPLEBUF) ? ", three pages" : "");
    return b;
}

static void compare(int falcon, int vga, int h, unsigned seed)
{
    static run_t a, b;
    int f, i, bad = 0;

    SET_MACHINE(falcon, vga);
    g_h = h;
    g_what = STDL_RESPONSIVE_COLOUR | (h > 200 ? g_tall : 0);
    one_run(use_ref, seed, &a);
    one_run(use_lib, seed, &b);
    CHECK(a.npages == b.npages, "%s: the models' pages", cfg());
    for (f = 0; f < FRAMES && !bad; f++) {
        for (i = 0; i < a.npages; i++) {
            if (a.hash[f][i] != b.hash[f][i]) {
                CHECK(0, "%s, seed %u: frame %d page %d differs", cfg(),
                      seed, f, i);
                if (a.pages[f][i] && b.pages[f][i]) {
                    where(a.pages[f][i], b.pages[f][i], a.page_bytes);
                }
                bad = 1;
                break;
            }
        }
    }
    for (i = 0; i < 4; i++) {
        CHECK(a.surf[i] && b.surf[i]
              && memcmp(a.surf[i], b.surf[i], 1) == 0, "surfaces");
    }
    CHECK(memcmp(a.surf[0], b.surf[0], 320 * 200) == 0,
          "%s: the background", cfg());
    CHECK(memcmp(a.surf[1], b.surf[1], 37 * 21) == 0
          && memcmp(a.mask[1], b.mask[1], 37 * 21) == 0,
          "%s: the keyed converter's pixels and mask", cfg());
    CHECK(memcmp(a.surf[2], b.surf[2], 37 * 21) == 0
          && memcmp(a.mask[2], b.mask[2], 37 * 21) == 0,
          "%s: the masked destination's pixels and mask", cfg());
    CHECK(memcmp(a.surf[3], b.surf[3], 35 * 9) == 0,
          "%s: the remapped 1bpp surface", cfg());

#ifndef __m68k__
    /* a TT's lines come in equal pairs */
    if (!falcon) {
        const int l = undoubled(b.pages[FRAMES - 1][0], stdl_rs.line, 0, 480);

        CHECK(l < 0, "TT line %d is not doubled", l);
    }
#endif
    free_run(&a);
    free_run(&b);
}

/*
 * A tall screen without the colour: a 4-plane surface. On a TT, Flip
 * must leave each row's groups on both of its lines, upper planes zero,
 * whatever drew them - the library's calls or writes of the program's
 * own; on a Falcon the surface must be the display page.
 */
static void test_tall4(int falcon, int vga)
{
    STDL_Surface *scr;
    uint8_t *copy;
    int f, i, y, g;

    SET_MACHINE(falcon, vga);
    g_h = 240;
    g_what = g_tall;
    CHECK(use_lib() == 0, "use");
    scr = stdl_resp_video->set_mode(320, 240, 4, STDL_DOUBLEBUF);
    CHECK(scr != NULL && scr->planes == 4 && scr->h == 240
          && scr->format->BitsPerPixel == 4, "%s: a 4-plane tall screen",
          cfg());
    if (scr == NULL) {
        return;
    }
    /* every register write reaches the machine's own registers, a
     * word for the ST's set straight too */
    CHECK(stdl_pal_write != NULL, "the colours go to its registers");
    STDL_SetColour(3, 0x0F01);
    CHECK(stdl_rs.colours[3].r == 255 && stdl_rs.colours[3].g == 0
          && stdl_rs.colours[3].b == 34, "STDL_SetColour reaches it");
    /* the screen's own machine: on the host what was asked for, on
     * the machine (RESPCHK) the machine */
    falcon = stdl_rs.falcon;
    copy = malloc((size_t)scr->stride * 240);
    for (f = 0; f < 12; f++) {
        const int p = stdl_rs.back;
        const uint8_t *page;

        if (f == 6 && !falcon) {
            /* the console's text, on every plane and line of page 0
             * (its Logbase): the next present of it puts it all back */
            uint32_t k;

            for (k = 0; k < stdl_rs.page_bytes; k++) {
                stdl_rs.page[0][k] = (uint8_t)rnd();
            }
            stdl_resp_con_wrote = 0xFF;
        }
        for (i = 0; i < 20; i++) {
            STDL_Rect r = rect(rr(-20, 330), rr(-20, 250), rr(0, 90),
                               rr(0, 60));
            STDL_FillRect(scr, &r, (uint8_t)rr(0, 15));
        }
        STDL_Line(scr, rr(-20, 340), rr(-20, 260), rr(-20, 340),
                  rr(-20, 260), (uint8_t)rr(0, 15));
        for (i = 0; i < 50; i++) {
            /* the program's own writes */
            scr->pixels[(size_t)rr(0, 239) * scr->stride
                        + rr(0, 159)] = (uint8_t)rnd();
        }
        memcpy(copy, scr->pixels, (size_t)scr->stride * 240);
        stdl_resp_video->flip();
        page = stdl_rs.page[p];
        if (falcon) {
            CHECK(memcmp(page + (size_t)stdl_rs.top * stdl_rs.line, copy,
                         (size_t)scr->stride) == 0
                  && scr->stride == stdl_rs.line,
                  "%s: the surface is the display page", cfg());
            continue;
        }
        for (y = 0; y < 240; y++) {
            for (g = 0; g < 20; g++) {
                const uint8_t *src = copy + (size_t)y * scr->stride + g * 8;
                const uint8_t *d0 = page + (size_t)(2 * y) * stdl_rs.line
                                  + g * 16;
                const uint8_t *d1 = d0 + stdl_rs.line;
                static const uint8_t zero[8];

                if (memcmp(d0, src, 8) || memcmp(d1, src, 8)
                    || memcmp(d0 + 8, zero, 8) || memcmp(d1 + 8, zero, 8)) {
                    CHECK(0, "TT, frame %d: row %d group %d not presented",
                          f, y, g);
                    y = 240;
                    break;
                }
            }
        }
    }
    free(copy);
    stdl_resp_video->shutdown();
    stdl_resp_screen = NULL;
}

/*
 * The wide screen (STDL_RESPONSIVE_WIDE): 640x480 in 4 planes, the
 * display page itself, on a TT (TT Medium) and a Falcon's VGA and RGB,
 * and 640x400 on RGB without room for 480 lines. Fills, pixels, lines,
 * blits plain and keyed and sprites pre-shifted and not, at random over
 * the whole screen - rows past 64K of the page included - against a
 * model a byte a pixel; every page shown decoded and compared. The
 * colours go to the TT's selected bank, and the call is the colour's
 * or the tall screen's where it asks 320 pixels.
 */
static uint8_t wmodel[480][640];

/* pixel x of a 4-plane row, the planes as the machine's words */
static int wpix(const uint8_t *row, int x)
{
    const uint16_t *g = (const uint16_t *)(const void *)(row + (x >> 4) * 8);
    const int b = 15 - (x & 15);

    return ((g[0] >> b) & 1) | (((g[1] >> b) & 1) << 1)
         | (((g[2] >> b) & 1) << 2) | (((g[3] >> b) & 1) << 3);
}

static void wfill(int x, int y, int w, int h, int c, int sh)
{
    int i, j;

    for (j = y; j < y + h; j++) {
        for (i = x; i < x + w; i++) {
            if (i >= 0 && j >= 0 && i < 640 && j < sh) {
                wmodel[j][i] = (uint8_t)c;
            }
        }
    }
}

static void test_wide4(int falcon, int vga, int no480, uint32_t flags)
{
    STDL_Surface *scr, *src;
    STDL_Sprite *spr[2];
    uint8_t srcm[48][64];
    int f, i, x, y, sh, k;

    SET_MACHINE(falcon, vga);
    g_h = 480;
    g_tall = STDL_RESPONSIVE_TALL;
    g_flags = flags;
#ifndef __m68k__
    stdl_host_resp_noroom = no480;
    stdl_host_resp_bank = falcon ? 0 : 3;
#else
    (void)no480;
#endif
    g_what = STDL_RESPONSIVE_WIDE | STDL_RESPONSIVE_COLOUR
           | STDL_RESPONSIVE_TALL;
    CHECK(use_lib() == 0, "wide: use");
    /* 320 pixels asked: the colour's screen, as without the option */
    scr = stdl_resp_video->set_mode(320, 200, 8, STDL_DOUBLEBUF);
    CHECK(scr != NULL && scr->w == 320 && scr->planes == 8,
          "%s: 320 asked, the colour", cfg());
    /* down first, as video.c's enter takes a screen down before each
     * mode set: called straight, a second set_mode would leak the
     * first's pages (LeakSanitizer, on Linux only) */
    stdl_resp_video->shutdown();
    scr = stdl_resp_video->set_mode(640, 480, 8, flags);
    sh = no480 && falcon && !vga ? 400 : 480;
    CHECK(scr != NULL && scr->w == 640 && scr->h == sh && scr->planes == 4
          && scr->format->BitsPerPixel == 4 && scr->stride == 320
          && scr->clip.w == 640 && scr->clip.h == sh,
          "%s: 640x%d in 4 planes", cfg(), sh);
    if (scr == NULL) {
        goto done;
    }
    CHECK(stdl_rs.npages == ((flags & STDL_TRIPLEBUF) ? 3 : 2)
          && stdl_rs.page_bytes == 153600u && stdl_rs.dbl == 0
          && stdl_rs.top == 0,
          "%s: the display's pages", cfg());
#ifndef __m68k__
    /* the colours: TT Medium's are the selected bank's */
    STDL_SetColour(5, 0x0F00);
    k = falcon ? 5 : 48 + 5;
    CHECK(stdl_host_resp_regs[k] == (falcon ? 0xFC000000u : 0x0F00u),
          "%s: colour 5 into register %d", cfg(), k);
#endif
    /* a source of rows 64 wide, colour 0 its key, and sprites of it */
    src = STDL_CreateSurface(64, 48);
    for (y = 0; y < 48; y++) {
        for (x = 0; x < 64; x++) {
            srcm[y][x] = (uint8_t)(((x * 7 + y * 3) >> 2) & 15);
            if ((x ^ y) % 5 == 0) {
                srcm[y][x] = 0;
            }
            STDL_PutPixel(src, x, y, srcm[y][x]);
        }
    }
    spr[0] = NULL;
    spr[1] = NULL;
    memset(wmodel, 0, sizeof(wmodel));
    for (f = 0; f < 10; f++) {
        const int p = stdl_rs.back;
        const uint8_t *page;

        CHECK(scr->pixels == stdl_rs.page[p], "%s: the page drawn",
              cfg());
        if (f == 0) {
            /* every page starts as the model does */
            for (k = 0; k < stdl_rs.npages; k++) {
                memset(stdl_rs.page[k], 0, stdl_rs.page_bytes);
            }
        }
        for (i = 0; i < 12; i++) {
            STDL_Rect r = rect(rr(-30, 660), rr(-30, 500), rr(0, 200),
                               rr(0, 160));
            const int c = rr(0, 15);

            wfill(r.x, r.y, r.w, r.h, c, sh);
            STDL_FillRect(scr, &r, (uint8_t)c);
        }
        /* the corners and the last rows, past 64K */
        STDL_PutPixel(scr, 639, sh - 1, 9);
        wmodel[sh - 1][639] = 9;
        STDL_PutPixel(scr, 0, sh - 1, 10);
        wmodel[sh - 1][0] = 10;
        for (i = 0; i < 40; i++) {
            x = rr(0, 639);
            y = rr(0, sh - 1);
            k = rr(0, 15);
            STDL_PutPixel(scr, x, y, (uint8_t)k);
            wmodel[y][x] = (uint8_t)k;
        }
        for (i = 0; i < 4; i++) {
            const int l = rr(0, 400);

            y = rr(0, sh - 1);
            x = rr(-10, 300);
            k = rr(0, 15);
            STDL_HLine(scr, x, x + l, y, (uint8_t)k);  /* both ends */
            wfill(x, y, l + 1, 1, k, sh);
            STDL_VLine(scr, x + 300, y - l, y, (uint8_t)k);
            wfill(x + 300, y - l, 1, l + 1, k, sh);
        }
        /* blits, plain then keyed, at any phase */
        for (i = 0; i < 8; i++) {
            STDL_Rect sr = rect(rr(0, 20), rr(0, 10), rr(1, 44), rr(1, 38));
            STDL_Rect dr = rect(rr(-40, 650), rr(-40, sh + 10), 0, 0);
            const int keyed = i & 1;
            int dx, dy;

            if (keyed) {
                STDL_SetColourKey(src, 1, 0);
            } else {
                STDL_SetColourKey(src, 0, 0);
            }
            for (dy = 0; dy < sr.h; dy++) {
                for (dx = 0; dx < sr.w; dx++) {
                    const int c = srcm[sr.y + dy][sr.x + dx];

                    if (keyed && c == 0) {
                        continue;
                    }
                    wfill(dr.x + dx, dr.y + dy, 1, 1, c, sh);
                }
            }
            STDL_BlitSurface(src, &sr, scr, &dr);
        }
        if (f == 1) {
            STDL_SetColourKey(src, 1, 0);
            spr[0] = STDL_SpriteFromSurface(src, 32, 0);
            spr[1] = STDL_SpriteFromSurface(src, 32, STDL_PRESHIFT);
        }
        for (i = 0; i < 6 && spr[0] != NULL && spr[1] != NULL; i++) {
            const int fr = i & 1;
            int dx, dy;

            x = rr(-40, 660);
            y = rr(-60, sh + 10);
            for (dy = 0; dy < 48; dy++) {
                for (dx = 0; dx < 32; dx++) {
                    const int c = srcm[dy][fr * 32 + dx];

                    if (c != 0) {
                        wfill(x + dx, y + dy, 1, 1, c, sh);
                    }
                }
            }
            STDL_BlitSprite(spr[(i >> 1) & 1], fr, scr, x, y);
        }
        stdl_resp_video->flip();
        page = stdl_rs.page[p];
        for (y = 0; y < sh; y++) {
            for (x = 0; x < 640; x++) {
                if (wpix(page + (size_t)y * 320, x) != wmodel[y][x]) {
                    CHECK(0, "%s, frame %d: pixel %d,%d is %d, not %d",
                          cfg(), f, x, y, wpix(page + (size_t)y * 320, x),
                          wmodel[y][x]);
                    y = sh;
                    break;
                }
            }
        }
        /* the next page drawn catches up with the model: what the
         * program does when it redraws, here a copy of the shown */
        memcpy(stdl_rs.page[stdl_rs.back], page, stdl_rs.page_bytes);
    }
    STDL_FreeSprite(spr[0]);
    STDL_FreeSprite(spr[1]);
    STDL_FreeSurface(src);
done:
    stdl_resp_video->shutdown();
    stdl_resp_screen = NULL;
#ifndef __m68k__
    stdl_host_resp_noroom = 0;
    stdl_host_resp_bank = 0;
#endif
    g_flags = STDL_DOUBLEBUF;
}

#ifndef __m68k__
/*
 * A Falcon's RGB or TV: 240 rows from its 200-line mode, the VIDEL's
 * window opened after the mode set, the page laid out as on VGA (320
 * pixels a line, the picture at its start); no window opened for 200
 * rows or on VGA; and where a mode leaves no room for it, 200 rows,
 * the screen saying so and drawing no further.
 */
static void test_falcon_window(void)
{
    static const struct {
        int vga, h, bpp, noroom, rows, opens;
    } c[] = {
        { 0, 240, 8, 0, 240, 1 }, { 0, 240, 4, 0, 240, 1 },
        { 0, 200, 8, 0, 200, 0 }, { 1, 240, 8, 0, 240, 0 },
        { 1, 240, 4, 0, 240, 0 }, { 1, 200, 8, 0, 200, 0 },
        { 0, 240, 8, 1, 200, 1 }, { 0, 240, 4, 1, 200, 1 },
    };
    unsigned i;

    g_what = STDL_RESPONSIVE_COLOUR | STDL_RESPONSIVE_HEIGHT;
    CHECK(use_lib() == 0, "window: use");
    for (i = 0; i < sizeof(c) / sizeof(c[0]); i++) {
        const int line = c[i].bpp == 8 ? 320 : 160;
        const int lines = c[i].vga ? 240 : c[i].h;
        const int opens = stdl_host_resp_windows;
        STDL_Surface *scr;
        const uint8_t *page;
        size_t k;
        int lit = 0, past = 0;

        /* the last case's screen down, as video.c's enter does */
        stdl_resp_video->shutdown();
        SET_MACHINE(1, c[i].vga);
        stdl_host_resp_noroom = c[i].noroom;
        scr = stdl_resp_video->set_mode(320, c[i].h, c[i].bpp,
                                        STDL_DOUBLEBUF);
        CHECK(scr != NULL && scr->w == 320 && scr->h == c[i].rows
              && scr->clip.h == c[i].rows && stdl_rs.h == c[i].rows
              && scr->planes == c[i].bpp,
              "window %u: %d rows asked, %d given", i, c[i].h,
              scr ? scr->h : -1);
        if (scr == NULL) {
            continue;
        }
        CHECK(stdl_rs.line == line && scr->stride == line
              && stdl_rs.page_bytes == (uint32_t)lines * line
              && stdl_rs.top == (lines - c[i].h) / 2
              && scr->pixels == stdl_rs.page[stdl_rs.back]
                                + (size_t)stdl_rs.top * line,
              "window %u: the page's layout (line %d, top %d, %lu bytes)",
              i, stdl_rs.line, stdl_rs.top,
              (unsigned long)stdl_rs.page_bytes);
        CHECK(stdl_host_resp_windows - opens == c[i].opens,
              "window %u: opened %d times", i,
              stdl_host_resp_windows - opens);
        /* the whole screen filled: every row given, none past them */
        STDL_FillRect(scr, NULL, 1);
        page = scr->pixels;
        for (k = 0; k < (size_t)c[i].rows * line; k++) {
            lit += page[k] != 0;
        }
        for (; k < (size_t)(lines - stdl_rs.top) * line; k++) {
            past += page[k] != 0;
        }
        /* colour 1: plane 0's word of each of 20 groups */
        CHECK(lit == c[i].rows * 40 && past == 0,
              "window %u: %d bytes lit in the rows, %d past them", i,
              lit, past);
    }
    stdl_resp_video->shutdown();
    stdl_host_resp_noroom = 0;
}
#endif

#ifndef __m68k__
/* the wide screen on an ST: not taken, the error set; on a TT taken
 * only where more than 320 pixels are asked */
static void test_wide_enter(void)
{
    const uint32_t mch = stdl.mach.mch_cookie;

    g_what = STDL_RESPONSIVE_WIDE;
    CHECK(use_lib() == 0, "wide alone: use");
    stdl.mach.mch_cookie = 0x00010000UL;            /* an STE */
    STDL_SetError("");
    CHECK(!stdl_resp_video->enter(640, 480, 4), "wide: an ST's own screen");
    CHECK(strstr(STDL_GetError(), "640x480") != NULL,
          "wide: an ST says why (%s)", STDL_GetError());
    stdl.mach.mch_cookie = 0x00020000UL;            /* a TT */
    STDL_SetError("");
    CHECK(stdl_resp_video->enter(640, 480, 4)
          && STDL_GetError()[0] == '\0', "wide: a TT's own");
    CHECK(!stdl_resp_video->enter(320, 200, 4), "wide: 320 on a TT");
    CHECK(!stdl_resp_video->enter(320, 240, 8),
          "wide alone: 320x240x8 is no wide screen");
    stdl.mach.mch_cookie = mch;
    CHECK(STDL_UseResponsive(0x0100) < 0, "an unknown option refused");
}
#endif

/*
 * The console's text on a TT's 8-plane screen: once it has written,
 * page 0's next present clears its bands and copies every row to the
 * line under it, where the box drawn would have copied a little.
 */
static void test_console8(void)
{
    STDL_Surface *scr;
    uint8_t *page;
    int f, l, k, line, top, bottom, lines;

    SET_MACHINE(0, 0);
    g_what = STDL_RESPONSIVE_COLOUR;
    CHECK(use_lib() == 0, "use");
    scr = stdl_resp_video->set_mode(320, 200, 8, STDL_DOUBLEBUF);
    CHECK(scr != NULL, "mode");
    if (scr == NULL || stdl_rs.falcon) {
        goto done;
    }
    page = stdl_rs.page[0];
    line = stdl_rs.line;
    top = stdl_rs.top;
    bottom = top + (stdl_rs.h << stdl_rs.dbl);
    lines = (int)(stdl_rs.page_bytes / (uint32_t)line);
    for (f = 0; f < 2; f++) {
        STDL_FillRect(scr, NULL, 77);
        stdl_resp_video->flip();
    }
    /* the bands and the odd lines, as the console writes them */
    for (l = 0; l < lines; l++) {
        if (l < top || l >= bottom || ((l - top) & 1)) {
            for (k = 0; k < line; k++) {
                page[(size_t)l * line + k] = (uint8_t)rnd();
            }
        }
    }
    stdl_resp_con_wrote = 0xFF;
    for (f = 0; f < 2; f++) {
        STDL_Rect r = rect(30, 40, 20, 10);

        STDL_FillRect(scr, &r, (uint8_t)(f + 1));
        stdl_resp_video->flip();
    }
    for (l = 0; l < lines; l++) {
        if (l >= top && l < bottom) {
            continue;
        }
        for (k = 0; k < line && page[(size_t)l * line + k] == 0; k++) {
        }
        if (k < line) {
            CHECK(0, "band line %d not cleared", l);
            break;
        }
    }
    l = undoubled(page, line, top, bottom);
    CHECK(l < 0, "line %d's odd line not the even one's", l);
done:
    stdl_resp_video->shutdown();
    stdl_resp_screen = NULL;
}

/*
 * The screen of pixels alone (STDL_RESPONSIVE_PIXELS): the colour's own
 * pages, colours and Flip, a program's writes going up as they do
 * there - on a TT each reported row on its second line too - while the
 * library's drawing says no and leaves it be. A surface over a
 * program's own 4-plane block still works as on an ST.
 */
static void test_pixels(int falcon, int vga, int h, uint32_t flags)
{
    static uint16_t block[2][16 * 4 * 2];
    const STDL_Colour c = { 0xFF, 0, 0, 0 };
    STDL_Surface *scr, *s[2];
    STDL_Rect r = rect(8, 4, 40, 20), z;
    int f, i, k, y, line, top;

    SET_MACHINE(falcon, vga);
    CHECK(STDL_UseResponsive(STDL_RESPONSIVE_COLOUR | STDL_RESPONSIVE_BANKS
                             | STDL_RESPONSIVE_HEIGHT
                             | STDL_RESPONSIVE_PIXELS) == 0, "pixels: use");
    CHECK(stdl_resp_bank == NULL, "pixels: no bank art linked");
    scr = stdl_resp_video->set_mode(320, h, 8, flags);
    CHECK(scr != NULL && scr->planes == 8 && scr->h == h, "pixels: mode");
    if (scr == NULL) {
        return;
    }
    /* an entry left out is a jump to 0 */
    for (i = 0; i < (int)(sizeof(*stdl_resp) / sizeof(void (*)(void)));
         i++) {
        void (*fn)(void);

        memcpy(&fn, (const char *)stdl_resp + i * sizeof(fn), sizeof(fn));
        CHECK(fn != NULL, "pixels: call %d of the table empty", i);
    }
    line = stdl_rs.line;
    top = stdl_rs.top;
    for (f = 0; f < 6; f++) {
        uint8_t *shown = scr->pixels;

        /* a row a frame, all of it, and rows it does not report */
        for (y = f; y < h; y += 6) {
            for (k = 0; k < 320; k++) {
                scr->pixels[(size_t)y * scr->stride + k] = (uint8_t)rnd();
            }
        }
        stdl_resp_video->update(0, NULL);
        stdl_resp_video->flip();
        CHECK(scr->pixels != shown, "pixels: the next page after a Flip");
        /* the machine's own answer: on one, `falcon` only names it */
        i = stdl_rs.falcon ? -1
            : undoubled(shown - (size_t)top * line, line, top, top + (h << 1));
        CHECK(i < 0, "pixels: line %d not doubled", i);
    }
    /* the library's drawing: each says why, and the page stays */
    for (k = 0; k < 320; k++) {
        scr->pixels[k] = (uint8_t)(k * 7);
    }
#define REFUSED(call, what) do { \
        STDL_SetError(""); \
        call; \
        CHECK(STDL_GetError()[0] != '\0', "pixels: %s not refused", what); \
    } while (0)
    REFUSED(STDL_FillRect(scr, &r, 5), "a fill");
    REFUSED(STDL_HLine(scr, 0, 300, 0, 5), "a line");
    REFUSED(STDL_PutPixel(scr, 3, 0, 5), "a pixel");
    REFUSED(CHECK(STDL_GetPixel(scr, 3, 0) == 0, "pixels: read"), "a read");
    REFUSED(STDL_DrawText(scr, &f8, 0, 0, "text", 1), "text");
    REFUSED(CHECK(STDL_CreateSurface(16, 16) == NULL, "pixels: made"),
            "a surface");
    memset(block, 0, sizeof(block));
    for (i = 0; i < 2; i++) {
        s[i] = STDL_CreateSurfaceFrom(block[i], 32, 16, 16, NULL, 0);
        CHECK(s[i] != NULL && s[i]->planes != 8, "pixels: a 4-plane block");
    }
    if (s[0] != NULL && s[1] != NULL) {
        r = rect(3, 2, 20, 10);
        z = rect(0, 0, 0, 0);
        STDL_FillRect(s[0], &r, 9);
        CHECK(STDL_BlitSurface(s[0], NULL, s[1], &z) == 0
              && STDL_GetPixel(s[1], 3, 2) == 9
              && memcmp(block[0], block[1], sizeof(block[0])) == 0,
              "pixels: 4 planes to 4");
        REFUSED(CHECK(STDL_BlitSurface(s[0], NULL, scr, &z) == -1,
                      "pixels: a blit on it"), "a blit");
        STDL_FreeSurface(s[0]);
        STDL_FreeSurface(s[1]);
    }
#undef REFUSED
    for (k = 0; k < 320 && scr->pixels[k] == (uint8_t)(k * 7); k++) {
    }
    CHECK(k == 320, "pixels: byte %d drawn over", k);
    CHECK(STDL_SetColours(scr, &c, 200, 1) == 1, "pixels: a colour set");
#ifndef __m68k__
    CHECK(stdl_host_resp_regs[200] == (stdl_rs.falcon ? 0xFC000000u
                                                      : 0x0F00u),
          "pixels: register 200 %08lx",
          (unsigned long)stdl_host_resp_regs[200]);
#endif
    stdl_resp_video->shutdown();
    stdl_resp_screen = NULL;
}

#ifndef __m68k__
extern int stdl_host_bottom_opens;

/*
 * The display's own height on an ST: its own 200-line screen, with no
 * border opened and no error; a TT's and a Falcon's 240 are its tall
 * screen's (compare, test_tall4). Asked for with the tall screen, the
 * tall screen.
 */
static void test_height(void)
{
    const uint32_t mch = stdl.mach.mch_cookie;
    const int opens = stdl_host_bottom_opens;

    g_what = STDL_RESPONSIVE_HEIGHT;
    CHECK(use_lib() == 0, "height: use");
    stdl.mach.mch_cookie = 0x00020000UL;            /* a TT */
    CHECK(stdl_resp_video->enter(320, 240, 4), "height: a TT's 240 lines");
    CHECK(!stdl_resp_video->enter(320, 200, 4), "height: 200 on a TT");
    stdl.mach.mch_cookie = 0x00010010UL;            /* a Mega STE */
    CHECK(!stdl_resp_video->enter(320, 240, 4), "height: an ST's own screen");
    STDL_SetError("");
    stdl_resp_video->st_mode(240);
    CHECK(stdl_host_bottom_opens == opens && stdl_ovsc_cap == 0
          && STDL_GetError()[0] == '\0', "height: no border on an ST");
    g_what = STDL_RESPONSIVE_TALL | STDL_RESPONSIVE_HEIGHT;
    CHECK(use_lib() == 0, "tall and height: use");
    stdl_resp_video->st_mode(240);
    CHECK(stdl_host_bottom_opens == opens + 1,
          "tall and height: the tall screen opens the border");
    stdl.mach.mch_cookie = mch;
}
#endif

/*
 * 4-plane sources on an 8-plane screen: a keyed surface blitted, and
 * sprites made from one, pre-shifted or not, drawn - each a pixel at a
 * time against what the 4-plane surface holds, over a background no
 * 4-plane colour can be.
 */
static uint8_t expect[240][320];

static void test_mixed(void)
{
    STDL_Surface *scr, *s4;
    STDL_Sprite *spr[2];
    int t, x, y, i, k, bad = 0;

    SET_MACHINE(0, 0);
    g_what = STDL_RESPONSIVE_COLOUR;
    CHECK(use_lib() == 0, "use");
    scr = stdl_resp_video->set_mode(320, 200, 8, STDL_DOUBLEBUF);
    if (scr == NULL) {
        CHECK(0, "mode");
        return;
    }
    rng_state = 99;
    s4 = stdl_surface_create(37, 21);
    for (y = 0; y < 21; y++) {
        for (x = 0; x < 37; x++) {
            STDL_PutPixel(s4, x, y, (uint8_t)rr(0, 15));
        }
    }
    STDL_SetColourKey(s4, 1, 5);
    spr[0] = STDL_SpriteFromSurface(s4, 37, STDL_PRESHIFT);
    spr[1] = STDL_SpriteFromSurface(s4, 37, 0);
    CHECK(spr[0] != NULL && spr[0]->planes != 8 && spr[1] != NULL,
          "4-plane sprites");
    STDL_FillRect(scr, NULL, 200);
    memset(expect, 200, sizeof(expect));
    for (t = 0; t < 120 && !bad; t++) {
        const int dx = rr(-45, 330), dy = rr(-25, 210);

        if (t & 1) {
            STDL_Rect r = rect(dx, dy, 0, 0);

            STDL_BlitSurface(s4, NULL, scr, &r);
        } else {
            STDL_BlitSprite(spr[(t >> 1) & 1], 0, scr, dx, dy);
        }
        for (y = 0; y < 21; y++) {
            for (x = 0; x < 37; x++) {
                const int px = dx + x, py = dy + y;
                const uint16_t *m = (const uint16_t *)(s4->mask
                                     + (size_t)y * s4->maskstride);

                if (px < 0 || px >= 320 || py < 0 || py >= 200
                    || (m[x >> 4] & (0x8000u >> (x & 15)))) {
                    continue;
                }
                expect[py][px] = STDL_GetPixel(s4, x, y);
            }
        }
        /* the box and a group round it each time, the whole screen
         * every eighth and at the end: read back a pixel at a time,
         * the whole of it each time was most of RESPCHK's minutes */
        {
            const int whole = (t & 7) == 7 || t == 119;
            const int x0 = whole ? 0 : (dx - 16 < 0 ? 0 : dx - 16);
            const int x1 = whole ? 320 : (dx + 53 > 320 ? 320 : dx + 53);
            const int y0 = whole ? 0 : (dy - 1 < 0 ? 0 : dy - 1);
            const int y1 = whole ? 200 : (dy + 22 > 200 ? 200 : dy + 22);

            for (y = y0; y < y1 && !bad; y++) {
                for (x = x0; x < x1; x++) {
                    k = STDL_GetPixel(scr, x, y);
                    if (k != expect[y][x]) {
                        CHECK(0, "%s %d at (%d,%d): (%d,%d) is %d, want %d",
                              (t & 1) ? "blit" : "sprite", t, dx, dy, x, y,
                              k, expect[y][x]);
                        bad = 1;
                        break;
                    }
                }
            }
        }
    }
    for (i = 0; i < 2; i++) {
        STDL_FreeSprite(spr[i]);
    }
    STDL_FreeSurface(s4);
    stdl_resp_video->shutdown();
    stdl_resp_screen = NULL;
}

/*
 * STDL_TRANSPARENT as on 4 planes, in both models: a colour on a
 * surface without a mask, a hole over colour 0 in one with, and a key
 * that keeps the mask; and the library's opacity cache told of holes.
 */
static void test_transparent(void)
{
    int model, x, y;

    for (model = 0; model < 2; model++) {
        STDL_Surface *scr, *s, *c;
        STDL_Rect r = rect(4, 2, 20, 5), d = rect(0, 0, 0, 0);

        SET_MACHINE(0, 0);
        g_what = STDL_RESPONSIVE_COLOUR;
        (model ? use_lib : use_ref)();
        scr = stdl_resp_video->set_mode(320, 200, 8, 0);
        s = STDL_CreateSurface(40, 10);
        if (scr == NULL || s == NULL) {
            CHECK(0, "model %d: mode", model);
            return;
        }
        STDL_FillRect(s, NULL, STDL_TRANSPARENT);
        CHECK(STDL_GetPixel(s, 0, 0) == STDL_TRANSPARENT,
              "model %d: 16 a colour without a mask", model);
        CHECK(STDL_CreateMask(s, 0) == 0, "mask");
        CHECK(!model || STDL_SurfaceIsOpaque(s), "opaque");
        STDL_FillRect(s, &r, STDL_TRANSPARENT);
        STDL_PutPixel(s, 30, 8, STDL_TRANSPARENT);
        CHECK(!model || !STDL_SurfaceIsOpaque(s), "holes not seen");
        CHECK(STDL_SetColourKey(s, 1, STDL_TRANSPARENT) == 0, "key");
        c = STDL_DuplicateSurface(s);
        CHECK(c != NULL && c->mask != NULL, "model %d: copy", model);
        STDL_FillRect(scr, NULL, 5);
        STDL_BlitSurface(s, NULL, scr, &d);
        for (y = 0; y < 10; y++) {
            for (x = 0; x < 40; x++) {
                const int in = (x >= 4 && x < 24 && y >= 2 && y < 7)
                               || (x == 30 && y == 8);

                CHECK(mask_bit(s, x, y) == in
                      && STDL_GetPixel(s, x, y) == (in ? 0 : 16)
                      && STDL_GetPixel(scr, x, y) == (in ? 5 : 16),
                      "model %d (%d,%d): mask %d, %u, shown %u", model, x,
                      y, mask_bit(s, x, y), STDL_GetPixel(s, x, y),
                      STDL_GetPixel(scr, x, y));
                CHECK(c == NULL || mask_bit(c, x, y) == in,
                      "model %d (%d,%d): the copy's mask", model, x, y);
            }
        }
        STDL_FreeSurface(c);
        STDL_FreeSurface(s);
        stdl_resp_video->shutdown();
        stdl_resp_screen = NULL;
    }
}

/*
 * A bank's art for an 8-plane screen (asset8.c, docs/format.md 6.1),
 * written here from one piece of index art: its own 256 colours
 * (surface8, sprite8, tileset8, palette8), planes 4-7 over the ST's art
 * (their form byte 2), and the ST's alone. On an 8-plane screen the loaders give
 * each id's 8-plane form, pixel for pixel, and the 4-plane one where
 * the bank has nothing else; with no such screen, the ST's chunks.
 */
#define BK_W 32                 /* two sprite frames of 16 */
#define BK_H 6
#define BK_TH 3                 /* four tiles of 16 x 3 */
static uint8_t bk_art[BK_H][BK_W];
static uint8_t bk_buf[8192];
static uint32_t bk_len;
static struct { uint16_t type, id; uint32_t off, len; } bk_dir[32];
static int bk_n;

static void bk8(unsigned v) { bk_buf[bk_len++] = (uint8_t)v; }
static void bk16(unsigned v) { bk8(v >> 8); bk8(v); }
static void bk32(uint32_t v) { bk16(v >> 16); bk16(v & 0xFFFF); }

static void bk_begin(int type, int id)
{
    bk_dir[bk_n].type = (uint16_t)type;
    bk_dir[bk_n].id = (uint16_t)id;
    bk_dir[bk_n].off = bk_len;
}

static void bk_end(void)
{
    bk_dir[bk_n].len = bk_len - bk_dir[bk_n].off;
    bk_n++;
}

/* rows of `planes` planes from bit `shift` of the art: a group is
 * planes words, plane p's word holding bit shift + p of each pixel */
static void bk_rows(int planes, int shift)
{
    int y, g, p, b;

    for (y = 0; y < BK_H; y++) {
        for (g = 0; g < BK_W / 16; g++) {
            for (p = 0; p < planes; p++) {
                unsigned w = 0;

                for (b = 0; b < 16; b++) {
                    if ((bk_art[y][g * 16 + b] >> (shift + p)) & 1) {
                        w |= 0x8000u >> b;
                    }
                }
                bk16(w);
            }
        }
    }
}

/* the group at (x, y) of the art's low nibbles: its mask where it has
 * one (the key's pixels), then four planes clear under it */
static void bk_group4(int x, int y, int masked, unsigned key)
{
    unsigned m = 0, w[4] = { 0, 0, 0, 0 };
    int p, b;

    for (b = 0; b < 16; b++) {
        const unsigned v = bk_art[y][x + b] & 15u;

        if (masked && v == key) {
            m |= 0x8000u >> b;
            continue;
        }
        for (p = 0; p < 4; p++) {
            if ((v >> p) & 1) {
                w[p] |= 0x8000u >> b;
            }
        }
    }
    if (masked) {
        bk16(m);
    }
    bk16(w[0]); bk16(w[1]); bk16(w[2]); bk16(w[3]);
}

/* the ST's sprite format: a frame of 16, each row's group masked */
static void bk_sprite4(int id, unsigned key)
{
    int f, y;

    bk_begin(CHUNK_SPRITE, id);
    bk16(16); bk16(BK_H); bk16(BK_W / 16); bk8(1); bk8(4); bk16(1);
    bk32(5 * BK_H);
    for (f = 0; f < BK_W / 16; f++) {
        for (y = 0; y < BK_H; y++) {
            bk_group4(f * 16, y, 1, key);
        }
    }
    bk_end();
}

/* the ST's tileset format: tiles of 16 x BK_TH, cut across the art and
 * then down, masked or not */
static void bk_tiles4(int id, int masked, unsigned key)
{
    int tx, ty, y;

    bk_begin(CHUNK_TILESET, id);
    bk16(16); bk16(BK_TH); bk16((BK_W / 16) * (BK_H / BK_TH)); bk16(1);
    bk8((unsigned)masked); bk8(4);
    bk32((masked ? 5 : 4) * BK_TH);
    for (ty = 0; ty < BK_H; ty += BK_TH) {
        for (tx = 0; tx < BK_W; tx += 16) {
            for (y = ty; y < ty + BK_TH; y++) {
                bk_group4(tx, y, masked, key);
            }
        }
    }
    bk_end();
}

/* the ST's surface chunk, 4-plane rows of the art's low nibbles */
static void bk_surface4(int id, int haskey, unsigned key)
{
    bk_begin(CHUNK_SURFACE, id);
    bk16(BK_W); bk16(BK_H); bk8((unsigned)haskey); bk8(key);
    bk_rows(4, 0);
    bk_end();
}

/* an 8-plane screen's chunk: a surface8, a sprite8 (a frame width in
 * front) or a tileset8 (a tile size); form 2's rows planes 4-7, the
 * others' all eight */
static void bk_art8(int type, int id, unsigned form, unsigned key)
{
    bk_begin(type, id);
    if (type != CHUNK_SURFACE8) {
        bk16(16);
    }
    if (type == CHUNK_TILESET8) {
        bk16(BK_TH);
    }
    bk16(BK_W); bk16(BK_H); bk8(form); bk8(key);
    if (form == 2) {
        bk_rows(4, 4);
    } else {
        bk_rows(8, 0);
    }
    bk_end();
}

/* the directory, then the payloads; the directory written after them
 * in bk_buf and moved to the front */
static void bk_write(const char *path)
{
    FILE *f = fopen(path, "wb");
    const uint32_t base = 8 + 12 * (uint32_t)bk_n, payloads = bk_len;
    int i;

    bk8('S'); bk8('T'); bk8('D'); bk8('L'); bk16(1); bk16((unsigned)bk_n);
    for (i = 0; i < bk_n; i++) {
        bk16(bk_dir[i].type);
        bk16(bk_dir[i].id);
        bk32(base + bk_dir[i].off);
        bk32(bk_dir[i].len);
    }
    fwrite(bk_buf + payloads, 1, bk_len - payloads, f);
    fwrite(bk_buf, 1, payloads, f);
    fclose(f);
}

/* a sprite drawn over colour 77 at an odd x, against the art: `want`
 * gives a pixel's colour, or -1 where it is transparent */
static void bk_drawn(STDL_Surface *scr, STDL_Sprite *spr, const char *what,
                     int (*want)(unsigned v))
{
    int f, x, y;

    for (f = 0; f < BK_W / 16; f++) {
        STDL_FillRect(scr, NULL, 77);
        STDL_BlitSprite(spr, f, scr, 37, 11);
        for (y = 0; y < BK_H; y++) {
            for (x = 0; x < 16; x++) {
                const int v = want(bk_art[y][f * 16 + x]);
                const int got = STDL_GetPixel(scr, 37 + x, 11 + y);

                if (got != (v < 0 ? 77 : v)) {
                    CHECK(0, "%s frame %d (%d,%d): %d, want %d", what, f,
                          x, y, got, v < 0 ? 77 : v);
                    return;
                }
            }
        }
    }
}

/* the same for a tileset's tiles, which go to a group boundary */
static void bk_tiles_drawn(STDL_Surface *scr, STDL_Tileset *ts,
                           const char *what, int (*want)(unsigned v))
{
    int t, x, y;

    for (t = 0; t < ts->ntiles; t++) {
        const int tx = (t & 1) * 16, ty = (t >> 1) * BK_TH;

        STDL_FillRect(scr, NULL, 77);
        STDL_BlitTile(ts, t, scr, 37, 11);
        for (y = 0; y < BK_TH; y++) {
            for (x = 0; x < 16; x++) {
                const int v = want(bk_art[ty + y][tx + x]);
                const int got = STDL_GetPixel(scr, 32 + x, 11 + y);

                if (got != (v < 0 ? 77 : v)) {
                    CHECK(0, "%s tile %d (%d,%d): %d, want %d", what, t,
                          x, y, got, v < 0 ? 77 : v);
                    return;
                }
            }
        }
    }
}

static int bk_own(unsigned v) { return v == 200 ? -1 : (int)v; }
static int bk_over(unsigned v) { return (v & 15) == 5 ? -1 : (int)v; }
static int bk_st(unsigned v) { return (v & 15) == 3 ? -1 : (int)(v & 15); }
static int bk_all(unsigned v) { return (int)v; }

static void test_bank8(void)
{
    static const char *path = "bank8.tmp";
    static STDL_Colour cols[256];
    STDL_Palette pal = { 256, cols };
    STDL_Surface *scr, *s[4];
    STDL_Sprite *spr;
    STDL_Tileset *ts;
    int i, x, y, k, pass;

    rng_state = 4242;
    for (y = 0; y < BK_H; y++) {
        for (x = 0; x < BK_W; x++) {
            k = rr(0, 7);
            bk_art[y][x] = (uint8_t)(k == 0 ? 200 : k == 1 ? 0x35
                                     : k == 2 ? 0xA3 : rnd());
        }
    }
    bk_len = 0;
    bk_n = 0;
    bk_begin(CHUNK_PALETTE, 0);
    bk16(16);
    for (i = 0; i < 16; i++) {
        bk8((unsigned)i * 16); bk8((unsigned)i * 16); bk8((unsigned)i * 16);
        bk8(0);
    }
    bk_end();
    bk_begin(CHUNK_PALETTE8, 0);
    bk16(256);
    for (i = 0; i < 256; i++) {
        bk8((unsigned)i); bk8(255u - (unsigned)i); bk8((unsigned)i ^ 0x55u);
        bk8(0);
    }
    bk_end();
    bk_surface4(1, 1, 3);
    bk_art8(CHUNK_SURFACE8, 1, 1, 200); /* its own, keyed on 200 */
    bk_surface4(2, 1, 5);
    bk_art8(CHUNK_SURFACE8, 2, 2, 0);   /* over the ST's, keyed on 5 */
    bk_surface4(3, 0, 0);
    bk_sprite4(4, 3);
    bk_art8(CHUNK_SPRITE8, 4, 1, 200);
    bk_sprite4(5, 5);
    bk_art8(CHUNK_SPRITE8, 5, 2, 0);
    bk_sprite4(6, 3);
    bk_tiles4(7, 1, 3);
    bk_art8(CHUNK_TILESET8, 7, 1, 200);
    bk_tiles4(8, 1, 5);
    bk_art8(CHUNK_TILESET8, 8, 2, 0);
    bk_tiles4(9, 0, 0);                 /* over the ST's, no mask */
    bk_art8(CHUNK_TILESET8, 9, 2, 0);
    bk_tiles4(10, 1, 3);
    bk_write(path);

    /* the colour alone: the bank's 8-plane art is an option of its own */
    SET_MACHINE(0, 0);
    g_what = STDL_RESPONSIVE_COLOUR;
    CHECK(use_lib() == 0, "use");
    scr = stdl_resp_video->set_mode(320, 200, 8, 0);
    s[1] = STDL_LoadSurface(path, 1);
    CHECK(s[1] != NULL && s[1]->planes == 4,
          "the ST's art without STDL_RESPONSIVE_BANKS");
    STDL_FreeSurface(s[1]);
    stdl_resp_video->shutdown();
    stdl_resp_screen = NULL;

    g_what = STDL_RESPONSIVE_COLOUR | STDL_RESPONSIVE_BANKS;
    CHECK(use_lib() == 0, "use");
    scr = stdl_resp_video->set_mode(320, 200, 8, 0);
    CHECK(scr != NULL && STDL_RESP_DEEP(), "an 8-plane screen");

    /* the palette: its 256 colours */
    CHECK(STDL_LoadPalette(path, 0, &pal) == 256
          && cols[9].r == 9 && cols[9].g == 246 && cols[9].b == (9 ^ 0x55)
          && cols[255].r == 255 && cols[255].g == 0,
          "an 8-plane screen's 256 colours");

    /* surfaces: their own, over the ST's, and the ST's alone */
    for (i = 1; i <= 3; i++) {
        s[i] = STDL_LoadSurface(path, i);
        CHECK(s[i] != NULL && s[i]->planes == (i == 3 ? 4 : 8),
              "surface %d: %d planes", i, s[i] ? s[i]->planes : 0);
    }
    for (y = 0; y < BK_H && s[1] && s[2] && s[3]; y++) {
        for (x = 0; x < BK_W; x++) {
            const unsigned v = bk_art[y][x];

            CHECK(STDL_GetPixel(s[1], x, y) == v
                  && mask_bit(s[1], x, y) == (v == 200),
                  "surface8 (%d,%d): %u mask %d, want %u", x, y,
                  STDL_GetPixel(s[1], x, y), mask_bit(s[1], x, y), v);
            CHECK(STDL_GetPixel(s[2], x, y) == v
                  && mask_bit(s[2], x, y) == ((v & 15) == 5),
                  "surface over the ST's (%d,%d): %u mask %d, want %u", x,
                  y, STDL_GetPixel(s[2], x, y), mask_bit(s[2], x, y), v);
            CHECK(STDL_GetPixel(s[3], x, y) == (v & 15),
                  "the ST's surface (%d,%d)", x, y);
        }
    }
    for (i = 1; i <= 3; i++) {
        STDL_FreeSurface(s[i]);
    }

    /* sprites, pre-shifted and not, drawn on the screen */
    for (pass = 0; pass < 2; pass++) {
        const uint32_t flags = pass ? STDL_PRESHIFT : 0;

        spr = STDL_LoadSprite(path, 4, flags);
        CHECK(spr != NULL && spr->planes == 8, "sprite8");
        if (spr != NULL) {
            bk_drawn(scr, spr, "sprite8", bk_own);
            STDL_FreeSprite(spr);
        }
        spr = STDL_LoadSprite(path, 5, flags);
        CHECK(spr != NULL && spr->planes == 8, "sprite over the ST's");
        if (spr != NULL) {
            bk_drawn(scr, spr, "sprite over the ST's", bk_over);
            STDL_FreeSprite(spr);
        }
        spr = STDL_LoadSprite(path, 6, flags);
        CHECK(spr != NULL && spr->planes == 4, "the ST's sprite");
        if (spr != NULL) {
            bk_drawn(scr, spr, "the ST's sprite", bk_st);
            STDL_FreeSprite(spr);
        }
    }

    /* tilesets: their own, over the ST's keyed and plain, the ST's */
    for (i = 7; i <= 10; i++) {
        static const char *what[4] = {
            "tileset8", "tiles over the ST's", "plain tiles over the ST's",
            "the ST's tiles"
        };
        static int (*const want[4])(unsigned) = {
            bk_own, bk_over, bk_all, bk_st
        };

        ts = STDL_LoadTileset(path, i);
        CHECK(ts != NULL && ts->planes == (i == 10 ? 4 : 8)
              && ts->ntiles == 4 && ts->masked == (i != 9),
              "%s: %d planes", what[i - 7], ts ? ts->planes : 0);
        if (ts != NULL) {
            bk_tiles_drawn(scr, ts, what[i - 7], want[i - 7]);
            STDL_FreeTileset(ts);
        }
    }
    stdl_resp_video->shutdown();
    stdl_resp_screen = NULL;

    /* no 8-plane screen: the ST's chunks, whatever else the bank has */
    CHECK(STDL_LoadPalette(path, 0, &pal) == 16 && cols[9].r == 144,
          "the ST's 16 colours");
    s[1] = STDL_LoadSurface(path, 1);
    CHECK(s[1] != NULL && s[1]->planes == 4
          && STDL_GetPixel(s[1], 0, 0) == (bk_art[0][0] & 15u),
          "the ST's surface without an 8-plane screen");
    STDL_FreeSurface(s[1]);
    spr = STDL_LoadSprite(path, 4, 0);
    CHECK(spr != NULL && spr->planes == 4, "the ST's sprite there");
    STDL_FreeSprite(spr);
    ts = STDL_LoadTileset(path, 8);
    CHECK(ts != NULL && ts->planes == 4, "the ST's tiles there");
    STDL_FreeTileset(ts);
    remove(path);
}

/*
 * The blit flags on an 8-plane surface (STDL_BlitSurfaceEx), against
 * what was asked for, in both models: a destination whose mask marks a
 * band as foreground, a source blitted across it shifted, under UNDER
 * (the band keeps itself), MARK (what is drawn is marked) and both; and
 * in the library, which the reference does not model, a 4-plane source.
 */
static void test_blitflags(void)
{
    static const unsigned fl[3] = {
        STDL_BLIT_UNDER, STDL_BLIT_MARK, STDL_BLIT_UNDER | STDL_BLIT_MARK
    };
    int model, pass, x, y;

    for (model = 0; model < 2; model++) {
        STDL_Surface *scr, *dst, *src;

        SET_MACHINE(0, 0);
        g_what = STDL_RESPONSIVE_COLOUR;
        (model ? use_lib : use_ref)();
        scr = stdl_resp_video->set_mode(320, 200, 8, 0);
        dst = STDL_CreateSurface(48, 8);
        if (scr == NULL || dst == NULL) {
            CHECK(0, "model %d: mode", model);
            return;
        }
        for (pass = 0; pass < (model ? 4 : 3); pass++) {
            const unsigned flags = fl[pass < 3 ? pass : 2];
            const int deep = pass < 3;
            const unsigned col = deep ? 200 : 5;
            STDL_Rect band = rect(10, 0, 10, 8), at = rect(3, 0, 0, 0);

            STDL_FillRect(dst, NULL, 9);
            CHECK(STDL_CreateMask(dst, 0) == 0, "mask");
            STDL_FillRect(dst, &band, STDL_TRANSPARENT);
            src = deep ? STDL_CreateSurface(32, 8)
                       : stdl_surface_create(32, 8);
            STDL_FillRect(src, NULL, (uint8_t)col);
            CHECK(STDL_BlitSurfaceEx(src, NULL, dst, &at, flags) == 0,
                  "model %d pass %d: the blit", model, pass);
            for (y = 0; y < 8; y++) {
                for (x = 0; x < 48; x++) {
                    const int inband = x >= 10 && x < 20;
                    const int drawn = x >= 3 && x < 35
                        && !((flags & STDL_BLIT_UNDER) && inband);
                    const int pix = drawn ? (int)col : inband ? 0 : 9;
                    const int m = drawn ? ((flags & STDL_BLIT_MARK) != 0
                                           || ((flags & STDL_BLIT_UNDER)
                                               && inband))
                                        : inband;

                    if (STDL_GetPixel(dst, x, y) != pix
                        || mask_bit(dst, x, y) != m) {
                        CHECK(0, "model %d pass %d (%d,%d): %u mask %d, "
                              "want %d mask %d", model, pass, x, y,
                              STDL_GetPixel(dst, x, y), mask_bit(dst, x, y),
                              pix, m);
                        x = 48;
                        y = 8;
                    }
                }
            }
            STDL_FreeSurface(src);
        }
        STDL_FreeSurface(dst);
        stdl_resp_video->shutdown();
        stdl_resp_screen = NULL;
    }
}

/*
 * Unkeyed 8-plane blits of 64 pixels and more go a block at a time
 * (p8_blit_rows, src/planes8row.c): the whole groups between the edges
 * through rowcopy.c's passes at the same phase and stdl_p8_shift_rows
 * at another, the edges a group column at a time at either. Each
 * against a byte-a-pixel model of the two surfaces: every phase, the
 * same one with edge columns and without, rows from 4 groups to 33
 * (two strips and a tail), rectangles against either end of the source
 * row, a destination mask kept, and the overlaps a row at a time is
 * right for, which these must decline or get right too - a surface onto
 * itself left, up and up-right, shifted and not, with edge columns and
 * without, and whole rows over one block a group apart.
 */
static int rows8_cmp(const STDL_Surface *d, const uint8_t *want,
                     const uint8_t *mk, const char *what, int i)
{
    int x, y;

    for (y = 0; y < d->h; y++) {
        /* a row's mask words once: mask_bit's multiply a pixel is a
         * __mulsi3 call on the machine */
        const uint16_t *mr = mk == NULL ? NULL : (const uint16_t *)
            (d->mask + (size_t)y * d->maskstride);

        for (x = 0; x < d->w; x++) {
            const unsigned got = STDL_GetPixel(d, x, y);

            if (got != want[y * d->w + x]
                || (mr != NULL && (int)((mr[x >> 4] >> (15 - (x & 15))) & 1)
                                  != mk[y * d->w + x])) {
                CHECK(0, "%s %d at (%d,%d): %u mask %d, want %u mask %d",
                      what, i, x, y, got, mask_bit(d, x, y),
                      want[y * d->w + x], mk != NULL ? mk[y * d->w + x] : 0);
                return 0;
            }
        }
    }
    return 1;
}

static void test_rows8(void)
{
    /* 150 random cases, and the in-place ones refilled a PutPixel a
     * pixel, took 31s of RESPCHK on a TT; 48 there, refilled a blit */
#ifdef __m68k__
    enum { W = 528, H = 10, NC = 48 };
#else
    enum { W = 528, H = 10, NC = 150 };
#endif
    static uint8_t sm[H * W], want[H * W], mk[H * W];
    static uint8_t blk[(H + 1) * W + 16], bwant[(H + 1) * W + 16];
    STDL_Surface *scr, *src, *dst, *dstm;
    int i, x, y;

    SET_MACHINE(0, 0);
    g_what = STDL_RESPONSIVE_COLOUR;
    CHECK(use_lib() == 0, "use");
    scr = stdl_resp_video->set_mode(320, 200, 8, 0);
    src = STDL_CreateSurface(W, H);
    dst = STDL_CreateSurface(W, H);
    dstm = STDL_CreateSurface(W, H);
    if (scr == NULL || src == NULL || dst == NULL || dstm == NULL) {
        CHECK(0, "rows8: setup");
        goto done;
    }
    for (y = 0; y < H; y++) {
        for (x = 0; x < W; x++) {
            sm[y * W + x] = (uint8_t)(x * 7 + y * 41 + (x >> 4) * 3 + 1);
            STDL_PutPixel(src, x, y, sm[y * W + x]);
        }
    }
    rng_state = 4242;
    for (i = 0; i < NC; i++) {
        const int kind = i % 4, withmask = i % 5 == 2;
        STDL_Surface *d = withmask ? dstm : dst;
        /* not STDL_TRANSPARENT, which punches a masked surface */
        const uint8_t c = (uint8_t)(i * 37 + 5) == STDL_TRANSPARENT
                          ? 0 : (uint8_t)(i * 37 + 5);
        int sx, sy, dx, dy, w, h, ng;
        STDL_Rect sr, at;

        if (kind == 0) {
            /* the same phase, whole groups */
            ng = rr(4, W / 16);
            w = ng * 16;
            sx = 16 * rr(0, W / 16 - ng);
            dx = 16 * rr(0, W / 16 - ng);
        } else if (kind == 3) {
            /* the same phase off the groups: an edge column at one end
             * or both, the source against either end of its row too */
            int kmin, kmax, kk;

            w = rr(64, W - 32);
            dx = rr(0, W - w);
            if (((dx | w) & 15) == 0) {
                w--;
            }
            kmin = -(dx >> 4);                  /* sx = dx + 16k >= 0 */
            kmax = (W - w - dx) >> 4;           /* sx + w <= W */
            kk = (i & 12) == 4 ? kmin : (i & 12) == 8 ? kmax : rr(kmin, kmax);
            sx = dx + 16 * kk;
        } else {
            w = rr(64, W - 16);
            sx = kind == 2 ? ((i & 4) ? 0 : W - w) : rr(0, W - w);
            dx = rr(0, W - w);
            if (((sx - dx) & 15) == 0) {
                dx += dx + 1 <= W - w ? 1 : -1;
            }
        }
        h = rr(1, H);
        sy = rr(0, H - h);
        dy = rr(0, H - h);
        STDL_FillRect(d, NULL, c);
        memset(want, c, sizeof(want));
        if (withmask) {
            CHECK(STDL_CreateMask(d, 1) == 0, "rows8: mask");
            memset(mk, 1, sizeof(mk));
        }
        sr = rect(sx, sy, w, h);
        at = rect(dx, dy, 0, 0);
        /* every fifth clipped by the destination's clip, every seventh
         * by the source's left edge: the blit clips for itself */
        if (i % 5 == 4) {
            STDL_Rect clip = rect(dx + 5, dy, w - 11, h);

            STDL_SetClipRect(d, &clip);
            sx += 5;
            dx += 5;
            w -= 11;
        } else if (i % 7 == 6) {
            sr.x = -9;
            w -= 9;
            dx += 9;
            sx = 0;
        }
        for (y = 0; y < h; y++) {
            memcpy(want + (dy + y) * W + dx, sm + (sy + y) * W + sx,
                   (size_t)w);
            memset(mk + (dy + y) * W + dx, 0, (size_t)w);
        }
        STDL_BlitSurface(src, &sr, d, &at);
        STDL_SetClipRect(d, NULL);
        CHECK(at.x == dx && at.y == dy && at.w == w && at.h == h,
              "rows8 %d: the rectangle back %d,%d %ux%u, want %d,%d %dx%d",
              i, at.x, at.y, at.w, at.h, dx, dy, w, h);
        if (!rows8_cmp(d, want, withmask ? mk : NULL, "rows8", i)) {
            fprintf(stderr, "  rows8 %d: %d,%d %dx%d to %d,%d\n", i, sx, sy,
                    w, h, dx, dy);
            goto done;
        }
    }

    /* onto the screen: a TT's Flip doubles the box the blit touched */
    {
        const resp_box *b = &stdl_rs.box[stdl_rs.back];
        STDL_Rect sr = rect(5, 0, 300, 9), at = rect(17, 30, 0, 0);

        STDL_BlitSurface(src, &sr, scr, &at);
        if (stdl_rs.falcon) {
            CHECK(stdl_rs.track == NULL, "rows8: a Falcon keeps no box");
        } else {
            CHECK(b->x0 <= 17 && b->x1 >= 316 && b->y0 <= 30 && b->y1 >= 38,
                  "rows8: the screen's box %d,%d to %d,%d", b->x0, b->y0,
                  b->x1, b->y1);
        }
        for (y = 0; y < 9; y++) {
            for (x = 0; x < 300; x++) {
                if (STDL_GetPixel(scr, 17 + x, 30 + y) != sm[y * W + 5 + x]) {
                    CHECK(0, "rows8: the screen at (%d,%d)", 17 + x, 30 + y);
                    y = 9;
                    break;
                }
            }
        }
#ifndef __m68k__
        {
            const int pg = stdl_rs.back;

            stdl_resp_video->flip();
            CHECK(undoubled(stdl_rs.page[pg], stdl_rs.line, 0, 480) < 0,
                  "rows8: the blit doubled on a TT");
        }
#endif
    }

    /* a surface onto itself, as if through a copy */
    {
        /* by x and y, from x: whole groups from 48 at the same phase,
         * edge columns from 40 at either */
        static const int16_t mv[8][3] = { { -32, 0, 48 }, { -5, 0, 40 },
                                          { 0, -3, 48 }, { -3, -2, 40 },
                                          { 5, -3, 40 }, { 16, -4, 48 },
                                          { -16, 0, 40 }, { 16, -2, 40 } };
        static const int ws[3] = { 320, 336, 400 };
        int m, k;

        for (m = 0; m < 8; m++) {
            for (k = 0; k < 3; k++) {
                const int sx0 = mv[m][2], sy = 5, w = ws[k], h = 5;
                const int dy = sy + mv[m][1];
                STDL_Rect sr = rect(sx0, sy, w, h), at;

                at = rect(sx0 + mv[m][0], dy, 0, 0);
                /* the pattern back, a copy rather than a PutPixel a
                 * pixel, which was most of this test on the machine */
                STDL_BlitSurface(src, NULL, dst, NULL);
                memcpy(want, sm, sizeof(want));
                for (y = 0; y < h; y++) {
                    memcpy(want + (at.y + y) * W + at.x,
                           sm + (sy + y) * W + sx0, (size_t)w);
                }
                STDL_BlitSurface(dst, &sr, dst, &at);
                if (!rows8_cmp(dst, want, NULL, "rows8 in place", m * 3 + k)) {
                    fprintf(stderr, "  rows8 in place by %d,%d, %d wide\n",
                            mv[m][0], mv[m][1], w);
                    goto done;
                }
            }
        }
    }

    /* two surfaces over one block, the source a group on: whole rows,
     * so a row's last group is the next row's first */
    {
        static const int ws[3] = { 320, 336, 512 };
        int k;
        unsigned j;

        for (k = 0; k < 3; k++) {
            const int w = ws[k];
            STDL_Surface *s, *d;
            STDL_Rect sr = rect(0, 0, w, H - 1);

            for (j = 0; j < sizeof(blk); j++) {
                blk[j] = (uint8_t)rnd();
            }
            memcpy(bwant, blk, sizeof(blk));
            memmove(bwant, bwant + 16, (size_t)w * (H - 1));
            s = STDL_CreateSurfaceFrom8Planes(blk + 16, w, H - 1, w, NULL, 0);
            d = STDL_CreateSurfaceFrom8Planes(blk, w, H - 1, w, NULL, 0);
            CHECK(s != NULL && d != NULL, "rows8: borrowed");
            if (s != NULL && d != NULL) {
                /* a source rectangle, as a program shifting a page has */
                STDL_BlitSurface(s, &sr, d, NULL);
                CHECK(memcmp(blk, bwant, sizeof(blk)) == 0,
                      "rows8 over one block, %d wide", w);
            }
            STDL_FreeSurface(s);
            STDL_FreeSurface(d);
        }
    }
done:
    STDL_FreeSurface(src);
    STDL_FreeSurface(dst);
    STDL_FreeSurface(dstm);
    stdl_resp_video->shutdown();
    stdl_resp_screen = NULL;
}

/*
 * An 8-plane surface onto itself, every way and on every path: whole
 * groups at the same phase (the block copy), edge columns at it, a
 * shift, a blit under 64 pixels (the row loop), keyed (its mask the
 * destination's too), under UNDER and MARK (planes8ex.c), and with a
 * mask but no key, which the blit sets where it lands - moved
 * left, right, up, down and four ways between. The answer is the same
 * blit from a duplicate, which overlaps nothing.
 */
static void test_inplace8(void)
{
    enum { W = 400, H = 20 };
    static const struct {
        int16_t sx, w;
        uint8_t keyed;
        unsigned flags;
    } cf[] = {
        { 48, 256, 0, 0 },          /* whole groups */
        { 32, 320, 0, 0 },          /* 320 bytes a row: movem, one pass */
        { 40, 250, 0, 0 },          /* edge columns at the same phase */
        { 48, 250, 0, 0 },          /* from a group, a ragged end */
        { 40, 40, 0, 0 },           /* the row loop */
        { 40, 250, 1, 0 },          /* keyed */
        { 40, 250, 1, STDL_BLIT_UNDER },
        { 48, 256, 1, STDL_BLIT_MARK },
        { 48, 256, 2, 0 },          /* a mask, not keyed: the blit sets it */
    };
    static const int16_t mv[][2] = {
        { -16, 0 }, { 16, 0 }, { 0, -3 }, { 0, 3 }, { -5, 0 }, { 5, 0 },
        { -5, -2 }, { 5, 2 }, { 32, -1 }, { -3, 1 }, { 48, 0 }, { 1, 0 },
        { 0, 1 }, { 16, 5 }
    };
    STDL_Surface *scr, *pat;
    int c, m, x, y;

    SET_MACHINE(0, 0);
    g_what = STDL_RESPONSIVE_COLOUR;
    CHECK(use_lib() == 0, "use");
    scr = stdl_resp_video->set_mode(320, 200, 8, 0);
    pat = STDL_CreateSurface(W, H);
    if (scr == NULL || pat == NULL) {
        CHECK(0, "inplace8: setup");
        goto done;
    }
    for (y = 0; y < H; y++) {
        for (x = 0; x < W; x++) {
            /* colour 3 the key, about one pixel in nine */
            STDL_PutPixel(pat, x, y, (uint8_t)((x * 29 + y * 13
                                                + (x >> 3) * 7) % 9 == 0
                                               ? 3 : x * 7 + y * 41 + 5));
        }
    }
    for (c = 0; c < (int)(sizeof cf / sizeof cf[0]); c++) {
        for (m = 0; m < (int)(sizeof mv / sizeof mv[0]); m++) {
            STDL_Surface *sf = STDL_CreateSurface(W, H), *ref, *cpy;
            STDL_Rect sr = rect(cf[c].sx, 4, cf[c].w, 10), at, at2;
            int bad = 0;

            STDL_BlitSurface(pat, NULL, sf, NULL);
            if (cf[c].keyed) {
                STDL_SetColourKey(sf, 1, 3);
            }
            if (cf[c].keyed == 2) {
                sf->flags &= ~STDL_SRCKEY;
            }
            ref = STDL_DuplicateSurface(sf);
            cpy = STDL_DuplicateSurface(sf);
            if (sf == NULL || ref == NULL || cpy == NULL) {
                CHECK(0, "inplace8: surfaces");
                goto done;
            }
            at = rect(cf[c].sx + mv[m][0], 4 + mv[m][1], 0, 0);
            at2 = at;
            STDL_BlitSurfaceEx(cpy, &sr, ref, &at2, cf[c].flags);
            STDL_BlitSurfaceEx(sf, &sr, sf, &at, cf[c].flags);
            for (y = 0; y < H && !bad; y++) {
                for (x = 0; x < W; x++) {
                    if (STDL_GetPixel(sf, x, y) != STDL_GetPixel(ref, x, y)
                        || mask_bit(sf, x, y) != mask_bit(ref, x, y)) {
                        CHECK(0, "inplace8: %d wide from x %d, keyed %d, "
                              "flags %u, by %d,%d: (%d,%d) %u mask %d, "
                              "want %u mask %d", cf[c].w, cf[c].sx,
                              cf[c].keyed, cf[c].flags, mv[m][0], mv[m][1],
                              x, y, STDL_GetPixel(sf, x, y),
                              mask_bit(sf, x, y), STDL_GetPixel(ref, x, y),
                              mask_bit(ref, x, y));
                        bad = 1;
                        break;
                    }
                }
            }
            STDL_FreeSurface(sf);
            STDL_FreeSurface(ref);
            STDL_FreeSurface(cpy);
        }
    }
done:
    STDL_FreeSurface(pat);
    stdl_resp_video->shutdown();
    stdl_resp_screen = NULL;
}

/*
 * A surface over a caller's block of 8 planes
 * (STDL_CreateSurfaceFrom8Planes), and STDL_CreateSurfaceFrom's still
 * 4 planes: a stride wider than it needs, drawing that lands in the
 * caller's bytes, a blit keyed on the caller's mask, an UNDER blit that
 * takes that mask for a priority plane, and a free that leaves both
 * blocks (the sanitizer would see a free of them).
 */
static void test_borrowed(void)
{
    enum { BW = 40, BH = 6, BS = 64, MS = 8 };
    uint32_t *pix = calloc(1, BS * BH);
    uint16_t *msk = calloc(1, MS * BH);
    STDL_Surface *scr, *b, *src;
    STDL_Rect r = rect(5, 1, 20, 3), at = rect(0, 0, 0, 0);
    int x, y;

    /* with another model's routines in charge, refused */
    SET_MACHINE(0, 0);
    g_what = STDL_RESPONSIVE_COLOUR;
    CHECK(use_ref() == 0, "use");
    CHECK(stdl_resp_video->set_mode(320, 200, 8, 0) != NULL
          && STDL_CreateSurfaceFrom8Planes(pix, BW, BH, BS, NULL, 0) == NULL,
          "no 8-plane block without the 8-plane routines");
    stdl_resp_video->shutdown();
    stdl_resp_screen = NULL;

    CHECK(use_lib() == 0, "use");
    scr = stdl_resp_video->set_mode(320, 200, 8, 0);
    CHECK(STDL_CreateSurfaceFrom8Planes(pix, BW, BH, 40, NULL, 0) == NULL,
          "a stride not of 16-byte groups refused");
    b = STDL_CreateSurfaceFrom(pix, BW, BH, BS, NULL, 0);
    CHECK(b != NULL && b->planes == 4, "STDL_CreateSurfaceFrom 4 planes");
    STDL_FreeSurface(b);
    b = STDL_CreateSurfaceFrom8Planes(pix, BW, BH, BS, (uint8_t *)msk, MS);
    CHECK(b != NULL && b->planes == 8 && b->stride == BS
          && (b->flags & STDL_SRCKEY), "borrowed 8 planes");
    if (scr == NULL || b == NULL) {
        goto done;
    }
    /* the caller's mask marks x 26-39 */
    for (y = 0; y < BH; y++) {
        msk[y * (MS / 2) + 1] = 0x003Fu;
        msk[y * (MS / 2) + 2] = 0xFFFFu;
    }
    STDL_FillRect(b, &r, 200);
    /* the caller's bytes hold it: row 2, pixel 10's planes 3, 6 and 7 */
    {
        const uint16_t *g = (const uint16_t *)((uint8_t *)pix + 2 * BS);
        const unsigned bit = 0x8000u >> 10;

        CHECK((g[3] & bit) && (g[6] & bit) && (g[7] & bit)
              && !(g[0] & bit) && STDL_GetPixel(b, 10, 2) == 200,
              "the drawing in the caller's block");
    }
    STDL_FillRect(scr, NULL, 7);
    STDL_BlitSurface(b, NULL, scr, &at);
    CHECK(STDL_GetPixel(scr, 10, 2) == 200 && STDL_GetPixel(scr, 35, 2) == 7,
          "keyed on the caller's mask");
    /* UNDER: the marked band keeps itself */
    src = STDL_CreateSurface(BW, BH);
    STDL_FillRect(src, NULL, 99);
    at = rect(0, 0, 0, 0);
    STDL_BlitSurfaceEx(src, NULL, b, &at, STDL_BLIT_UNDER);
    for (x = 0; x < BW; x++) {
        CHECK(STDL_GetPixel(b, x, 4) == (x >= 26 ? 0 : 99),
              "UNDER over the caller's mask at %d: %u", x,
              STDL_GetPixel(b, x, 4));
    }
    STDL_FreeSurface(src);
    STDL_FreeSurface(b);
done:
    free(pix);
    free(msk);
    stdl_resp_video->shutdown();
    stdl_resp_screen = NULL;
}

/*
 * Mode sets in turn: an ST set after a responsive screen takes it down
 * (its pages, the palette's sink), and a second responsive set replaces
 * the first rather than getting it back.
 */
static void test_modesets(void)
{
    STDL_Surface *scr;
#ifndef __m68k__
    const uint32_t mch = stdl.mach.mch_cookie;

    stdl.mach.mch_cookie = 0x00020000UL;        /* a TT: its own screens */
#endif

    SET_MACHINE(0, 0);
    g_what = STDL_RESPONSIVE_COLOUR | STDL_RESPONSIVE_TALL;
    CHECK(use_lib() == 0, "use");
    scr = stdl_resp_video->set_mode(320, 200, 8, 0);
    CHECK(scr != NULL && scr->h == 200, "the 8-plane screen");
    CHECK(!stdl_resp_video->enter(320, 200, 4) && stdl_resp_screen == NULL
          && stdl_pal_write == NULL && stdl_rs.page[0] == NULL,
          "an ST set takes the responsive screen down");
    CHECK(stdl_resp_video->enter(320, 240, 8), "a tall 8-plane set");
    scr = stdl_resp_video->set_mode(320, 240, 8, 0);
    CHECK(scr != NULL && scr->h == 240, "the tall 8-plane screen");
    CHECK(stdl_resp_video->enter(320, 200, 8) && stdl_resp_screen == NULL,
          "a second responsive set takes the first down");
    scr = stdl_resp_video->set_mode(320, 200, 8, 0);
    CHECK(scr != NULL && scr->h == 200, "the second set's own rows");
    stdl_resp_video->shutdown();
#ifndef __m68k__
    /* an ST's tall border, closed again by a 200-line set */
    stdl_ovsc_cap = 240;
    stdl_resp_tall_st(200);
    CHECK(stdl_ovsc_cap == 0, "a 200-line set after a tall one");
    stdl.mach.mch_cookie = mch;
#endif
}

/*
 * Tiles alone in a frame: the box Flip doubles on a TT is the tile's
 * groups and no more; an 8-plane tile's pixels are its sheet's, and a
 * 4-plane one's its colours 0-15, the upper planes cleared, keyed ones
 * keeping what is under their transparent pixels; an 8-plane tile onto
 * 4 planes is refused and draws nothing.
 */
static void test_tiles(void)
{
    STDL_Surface *scr, *s8, *s4, *d4;
    STDL_Tileset *t8, *t4, *k4;
    STDL_Rect r = rect(96, 60, 16, 8);
    const resp_box *b;
    int x, y, ok;

    SET_MACHINE(0, 0);
    g_what = STDL_RESPONSIVE_COLOUR;
    CHECK(use_lib() == 0, "use");
    scr = stdl_resp_video->set_mode(320, 200, 8, STDL_DOUBLEBUF);
    s8 = STDL_CreateSurface(32, 8);
    s4 = stdl_surface_create(32, 8);
    d4 = stdl_surface_create(32, 8);
    if (scr == NULL || s8 == NULL || s4 == NULL || d4 == NULL) {
        CHECK(0, "tile surfaces");
        return;
    }
    for (y = 0; y < 8; y++) {
        for (x = 0; x < 32; x++) {
            STDL_PutPixel(s8, x, y, (uint8_t)(x * 7 + y * 3 + 100));
            STDL_PutPixel(s4, x, y, (uint8_t)((x + y) & 15));
        }
    }
    t8 = STDL_TilesetFromSurface(s8, 16, 8);
    t4 = STDL_TilesetFromSurface(s4, 16, 8);
    CHECK(STDL_SetColourKey(s4, 1, 5) == 0, "key");
    k4 = STDL_TilesetFromSurface(s4, 16, 8);
    CHECK(t8 != NULL && t8->planes == 8 && t4 != NULL && t4->planes == 4
          && k4 != NULL && k4->masked, "the tilesets");
    if (t8 == NULL || t4 == NULL || k4 == NULL) {
        return;
    }

    /* the first frame's box is the one tile's groups on a TT, and a
     * Falcon keeps none (p8_screen_init clears the track: the page
     * drawn into is the one shown). Keyed on the machine, not on the
     * track: SET_MACHINE does nothing on the machine, so RESPCHK on a
     * Falcon used to check a TT's box and fail with the empty one,
     * "1,0 to 0,199", and a guard on the track itself would pass a TT
     * that lost it */
    STDL_BlitTile(t8, 1, scr, 37, 50);
    b = &stdl_rs.box[stdl_rs.back];
    if (stdl_rs.falcon) {
        CHECK(stdl_rs.track == NULL, "a Falcon keeps no box");
    } else {
        CHECK(b->x0 == 32 && b->x1 == 47 && b->y0 == 50 && b->y1 == 57,
              "the tile's box: %d,%d to %d,%d", b->x0, b->y0, b->x1, b->y1);
    }
    for (ok = 1, y = 0; y < 8; y++) {
        for (x = 0; x < 16; x++) {
            ok &= STDL_GetPixel(scr, 32 + x, 50 + y)
                  == STDL_GetPixel(s8, 16 + x, y);
        }
    }
    CHECK(ok, "an 8-plane tile's pixels");
    stdl_resp_video->flip();
#ifndef __m68k__
    CHECK(undoubled(stdl_rs.page[1], stdl_rs.line, 0, 480) < 0,
          "the tile doubled on a TT");
#endif

    /* a 4-plane tile, plain and keyed, over colours with high bits */
    STDL_FillRect(scr, &r, 0xF0);
    STDL_BlitTile(t4, 0, scr, 96, 60);
    for (ok = 1, y = 0; y < 8; y++) {
        for (x = 0; x < 16; x++) {
            ok &= STDL_GetPixel(scr, 96 + x, 60 + y) == ((x + y) & 15);
        }
    }
    CHECK(ok, "a 4-plane tile in colours 0-15");
    STDL_FillRect(scr, &r, 0xF0);
    STDL_BlitTile(k4, 0, scr, 96, 60);
    for (ok = 1, y = 0; y < 8; y++) {
        for (x = 0; x < 16; x++) {
            const unsigned c = (unsigned)((x + y) & 15);

            ok &= STDL_GetPixel(scr, 96 + x, 60 + y) == (c == 5 ? 0xF0 : c);
        }
    }
    CHECK(ok, "a keyed 4-plane tile");

    /* refused: nothing drawn, the error set */
    STDL_SetError("");
    STDL_BlitTile(t8, 0, d4, 0, 0);
    for (ok = 1, y = 0; y < 8; y++) {
        for (x = 0; x < 32; x++) {
            ok &= STDL_GetPixel(d4, x, y) == 0;
        }
    }
    CHECK(ok && strstr(STDL_GetError(), "8-plane tile") != NULL,
          "an 8-plane tile onto 4 planes refused");

    STDL_FreeTileset(t8);
    STDL_FreeTileset(t4);
    STDL_FreeTileset(k4);
    STDL_FreeSurface(s8);
    STDL_FreeSurface(s4);
    STDL_FreeSurface(d4);
    stdl_resp_video->shutdown();
    stdl_resp_screen = NULL;
}

/*
 * A program's own writes to an 8-plane screen's pixels
 * (stdl_responsive.h): on a TT a row's second line is half the stride
 * on, and Flip copies there only what STDL_UpdateRects reported, all of
 * it for none named; the pixels are the next page's after each Flip.
 */
static void test_update8(void)
{
    STDL_Surface *scr;
    STDL_Rect r = rect(64, 50, 16, 1);
    uint8_t *page, *pix, *row, *other;
    int f, k, line, top;

    SET_MACHINE(0, 0);
    g_what = STDL_RESPONSIVE_COLOUR;
    CHECK(use_lib() == 0, "use");
    scr = stdl_resp_video->set_mode(320, 200, 8, STDL_DOUBLEBUF);
    CHECK(scr != NULL, "mode");
    if (scr == NULL || stdl_rs.falcon) {
        goto done;
    }
    line = stdl_rs.line;
    top = stdl_rs.top;
    CHECK(scr->stride == 2 * line, "a TT's stride %d is not two lines",
          (int)scr->stride);
    /* unreported, then one rect (a second write left out of it), then
     * the whole screen */
    for (f = 0; f < 3; f++) {
        page = stdl_rs.page[stdl_rs.back];
        pix = scr->pixels;
        row = pix + 50 * scr->stride + 64;
        other = pix + 120 * scr->stride + 192;
        for (k = 0; k < 16; k++) {
            row[k] = (uint8_t)(0x11 * (f + 1) + k);
            other[k] = (uint8_t)(0x23 * (f + 1) + k);
        }
        if (f == 1) {
            stdl_resp_video->update(1, &r);
        } else if (f == 2) {
            stdl_resp_video->update(0, NULL);
        }
        stdl_resp_video->flip();
        CHECK(scr->pixels != pix, "the pixels the same page after a Flip");
        row = page + (size_t)(top + 101) * line + 64;
        other = page + (size_t)(top + 241) * line + 192;
        if (f == 0) {
            CHECK(row[0] == 0 && other[0] == 0, "an unreported write copied");
        } else if (f == 1) {
            CHECK(memcmp(row, row - line, 16) == 0,
                  "a reported write not on its second line");
            CHECK(other[0] == 0, "a write outside the rect copied");
        } else {
            CHECK(undoubled(page, line, top, top + 400) < 0,
                  "the whole screen not on its second lines");
        }
    }
done:
    stdl_resp_video->shutdown();
    stdl_resp_screen = NULL;
}

#ifndef __m68k__
extern uint32_t stdl_host_resp_regs[256];
extern void (**stdl_host_vblqueue)(void);

/* the blank: every VBL callback installed, as the interrupt runs them */
static void blank(void)
{
    int i;

    for (i = 0; i < 8; i++) {
        if (stdl_host_vblqueue[i] != NULL) {
            stdl_host_vblqueue[i]();
        }
    }
}

/* a colour as the machine's register holds it */
static uint32_t reg_word(const STDL_Colour *c)
{
    if (stdl_host_resp_falcon) {
        return ((uint32_t)(c->r & 0xFC) << 24)
             | ((uint32_t)(c->g & 0xFC) << 16) | (uint32_t)(c->b & 0xFC);
    }
    return (uint32_t)(((c->r >> 4) << 8) | (c->g & 0xF0) | (c->b >> 4));
}

/*
 * Staged colours on an 8-plane screen (STDL_StagePalette): unstaged, a
 * change is in the registers at once; staged, not before the blank,
 * and then every entry as it stands, the ones between two changes too,
 * and one STDL_SetColour wrote while they waited.
 */
static void test_stage8(void)
{
    static STDL_Colour all[256], want[256];
    STDL_Colour a[2], b[2];
    STDL_Surface *scr;
    int m, i, bad;

    for (m = 0; m < 2; m++) {
        SET_MACHINE(m, m);
        g_what = STDL_RESPONSIVE_COLOUR;
        CHECK(use_lib() == 0, "use");
        scr = stdl_resp_video->set_mode(320, 200, 8, STDL_DOUBLEBUF);
        CHECK(scr != NULL, "mode");
        if (scr == NULL) {
            continue;
        }
        for (i = 0; i < 256; i++) {
            all[i].r = (uint8_t)i;
            all[i].g = (uint8_t)(255 - i);
            all[i].b = (uint8_t)(i * 7 + 16);
            all[i].unused = 0;
        }
        STDL_SetColours(scr, all, 0, 256);
        for (bad = 0, i = 0; i < 256; i++) {
            bad += stdl_host_resp_regs[i] != reg_word(&all[i]);
        }
        CHECK(bad == 0, "%s: %d unstaged colours not written",
              m ? "Falcon" : "TT", bad);

        CHECK(STDL_StagePalette(1) == 0, "staging refused");
        memcpy(want, all, sizeof(want));
        for (i = 0; i < 2; i++) {
            a[i].r = (uint8_t)(0x40 + i); a[i].g = 0x80; a[i].b = 0xC0;
            b[i].r = 0xF0; b[i].g = (uint8_t)(0x10 + i); b[i].b = 0x30;
            a[i].unused = b[i].unused = 0;
            want[5 + i] = a[i];
            want[200 + i] = b[i];
        }
        STDL_SetColours(scr, a, 5, 2);
        STDL_SetColours(scr, b, 200, 2);
        STDL_SetColour(10, 0x0777);
        stdl_hw_to_rgb(0x0777, &want[10]);
        CHECK(stdl_host_resp_regs[5] == reg_word(&all[5])
              && stdl_host_resp_regs[200] == reg_word(&all[200]),
              "%s: staged colours in the registers before the blank",
              m ? "Falcon" : "TT");
        CHECK(stdl_host_resp_regs[10] == reg_word(&want[10]),
              "%s: STDL_SetColour staged", m ? "Falcon" : "TT");
        blank();
        for (bad = 0, i = 0; i < 256; i++) {
            bad += stdl_host_resp_regs[i] != reg_word(&want[i]);
        }
        CHECK(bad == 0, "%s: %d colours wrong after the blank",
              m ? "Falcon" : "TT", bad);
        STDL_StagePalette(0);
        stdl_resp_video->shutdown();
        stdl_resp_screen = NULL;
    }
    SET_MACHINE(0, 0);
}
#endif

/*
 * STDL_TRIPLEBUF on a responsive screen: three pages drawn in turn, each
 * keeping its own picture (on a TT, its rows on both lines), the
 * surface's flags saying so; and without the memory for a third display
 * page, two, with the error set, as an ST's screen gives.
 */
static void test_triple(void)
{
    static const struct {
        int falcon, vga, h;
        unsigned what;
        const char *name;
    } m[4] = {
        { 0, 0, 200, STDL_RESPONSIVE_COLOUR, "TT, 256 colours" },
        { 0, 0, 240, STDL_RESPONSIVE_TALL, "TT, tall in 16" },
        { 1, 1, 200, STDL_RESPONSIVE_COLOUR, "Falcon VGA, 256 colours" },
        { 1, 0, 240, STDL_RESPONSIVE_TALL, "Falcon RGB, tall in 16" },
    };
    STDL_Surface *scr;
    int k, f, i;

    for (k = 0; k < 4; k++) {
        const int bpp = (m[k].what & STDL_RESPONSIVE_COLOUR) ? 8 : 4;

        SET_MACHINE(m[k].falcon, m[k].vga);
        g_what = m[k].what;
        CHECK(use_lib() == 0, "use");
        scr = stdl_resp_video->set_mode(320, m[k].h, bpp, STDL_TRIPLEBUF);
        CHECK(scr != NULL && (scr->flags & STDL_TRIPLEBUF)
              && (scr->flags & STDL_DOUBLEBUF) && stdl_rs.npages == 3,
              "%s: three pages", m[k].name);
        if (scr == NULL) {
            continue;
        }
        /* a colour into each page, then each found again in turn */
        for (f = 0; f < 6; f++) {
            if (f < 3) {
                STDL_FillRect(scr, NULL, (uint8_t)(5 + f));
            } else {
                CHECK(STDL_GetPixel(scr, 100, 100) == 5 + f - 3,
                      "%s: page %d's own picture: %u, want %d", m[k].name,
                      stdl_rs.back, STDL_GetPixel(scr, 100, 100), 5 + f - 3);
            }
            stdl_resp_video->flip();
#ifndef __m68k__
            for (i = 0; !m[k].falcon && i < 3; i++) {
                CHECK(undoubled(stdl_rs.page[i], stdl_rs.line, 0, 480) < 0,
                      "%s: page %d doubled", m[k].name, i);
            }
#endif
        }
        stdl_resp_video->shutdown();
        stdl_resp_screen = NULL;
    }

#ifndef __m68k__
    /* the display's two pages and no third */
    for (k = 0; k < 2; k++) {
        SET_MACHINE(0, 0);
        g_what = m[k].what;
        CHECK(use_lib() == 0, "use");
        STDL_SetError("");
        stdl_host_stram_left = 2;
        scr = stdl_resp_video->set_mode(320, m[k].h, k ? 4 : 8,
                                        STDL_TRIPLEBUF);
        stdl_host_stram_left = -1;
        CHECK(scr != NULL && !(scr->flags & STDL_TRIPLEBUF)
              && (scr->flags & STDL_DOUBLEBUF) && stdl_rs.npages == 2
              && stdl_rs.page[2] == NULL
              && strstr(STDL_GetError(), "third") != NULL,
              "%s: two pages without the memory for a third", m[k].name);
        if (scr != NULL) {
            STDL_FillRect(scr, NULL, 9);
            stdl_resp_video->flip();
            stdl_resp_video->flip();
            CHECK(STDL_GetPixel(scr, 100, 100) == 9 && stdl_rs.back == 1,
                  "%s: two pages in turn", m[k].name);
        }
        stdl_resp_video->shutdown();
        stdl_resp_screen = NULL;
    }
#endif
}

/* the converter's pixels against what was asked for */
static void test_reference(void)
{
    uint8_t idx[19 * 5];
    int model, i, x, y;

    for (i = 0; i < (int)sizeof(idx); i++) {
        idx[i] = (uint8_t)(i * 37 + 11);
    }
    for (model = 0; model < 2; model++) {
        STDL_Surface *s;

        SET_MACHINE(0, 0);
        g_what = STDL_RESPONSIVE_COLOUR;
        (model ? use_lib : use_ref)();
        CHECK(stdl_resp_video->set_mode(320, 200, 8, 0) != NULL, "mode");
        s = STDL_SurfaceFromIndexed8(idx, 19, 5, 19, -1);
        for (y = 0; y < 5; y++) {
            for (x = 0; x < 19; x++) {
                CHECK(STDL_GetPixel(s, x, y) == idx[y * 19 + x],
                      "model %d (%d,%d): %u, want %u", model, x, y,
                      STDL_GetPixel(s, x, y), idx[y * 19 + x]);
            }
        }
        STDL_FreeSurface(s);
        stdl_resp_video->shutdown();
        stdl_resp_screen = NULL;
    }
}

/*
 * On the machine (RESPCHK.TOS), built by hand from the root:
 *   STCMD_NO_TTY=1 stcmd m68k-atari-mint-gcc -O2 -std=gnu99 -Iinclude \
 *       -Isrc -Ilib/xpad/src -o dist/RESPCHK.TOS \
 *       tests/host/test_responsive.c tests/host/p8ref.c libstdl.a
 * and run on a TT or a Falcon: the same comparisons on its own screen,
 * at 200 and 240 rows, printing "RC:ok" or the failures, then "RC:done".
 */
/* each part's time, so a slow one shows: the 200Hz clock on the
 * machine, which the library's supervisor mode lets it read; on the
 * host, with TEST_TIMES set */
#ifdef __m68k__
#define TIMED(call) do { \
    const uint32_t t0_ = *(volatile uint32_t *)0x4BAUL; \
    call; \
    fprintf(stderr, "RC: %s %lus\n", #call, \
            (unsigned long)((*(volatile uint32_t *)0x4BAUL - t0_) / 200)); \
} while (0)
#else
#include <time.h>
#define TIMED(call) do { \
    const clock_t t0_ = clock(); \
    call; \
    if (getenv("TEST_TIMES") != NULL) { \
        fprintf(stderr, "%s %.3fs\n", #call, \
                (double)(clock() - t0_) / CLOCKS_PER_SEC); \
    } \
} while (0)
#endif

#ifdef __m68k__
#include "../../examples/hold.h"
#endif

int main(void)
{
    unsigned i;

#ifdef __m68k__
    hold_on_exit("RESPCHK");     /* RESPCHK: the results stay on screen */
#endif

#ifdef __m68k__
    if (STDL_Init(STDL_INIT_VIDEO) < 0
        || STDL_SetVideoMode(320, 200, 4, 0) == NULL) {
        fprintf(stderr, "RC:no screen\nRC:done\n");
        return 1;
    }
    stdl_host_resp_falcon = STDL_GetMachineInfo()->is_falcon;
#endif
    if (getenv("TEST_OPS") != NULL) {
        g_ops = (unsigned)strtoul(getenv("TEST_OPS"), NULL, 0);
    }
    for (i = 0; i < sizeof(font8); i++) {
        font8[i] = (uint8_t)(i * 151 + 7);
    }
    for (i = 0; i < sizeof(font12); i++) {
        font12[i] = (uint8_t)(i * 89 + 3);
    }
    TIMED(test_reference());
    TIMED(test_transparent());
    TIMED(test_blitflags());
    TIMED(test_rows8());
    TIMED(test_inplace8());
    TIMED(test_borrowed());
    TIMED(test_tiles());
    TIMED(test_triple());
    TIMED(test_update8());
#ifndef __m68k__
    TIMED(test_stage8());
#endif
    TIMED(test_modesets());
    TIMED(test_bank8());
#ifdef __m68k__
    TIMED(compare(0, 0, 200, 1));
    TIMED(compare(0, 0, 240, 4));
    g_flags = STDL_TRIPLEBUF;
    TIMED(compare(0, 0, 200, 8));
    g_flags = STDL_DOUBLEBUF;
    TIMED(test_mixed());
    TIMED(test_tall4(0, 0));
    TIMED(test_console8());
    TIMED(test_pixels(0, 0, 240, STDL_DOUBLEBUF));
    g_tall = STDL_RESPONSIVE_HEIGHT;
    TIMED(compare(0, 0, 240, 7));
    TIMED(test_tall4(0, 0));
    TIMED(test_wide4(0, 0, 0, STDL_DOUBLEBUF));
    TIMED(test_wide4(0, 0, 0, STDL_TRIPLEBUF));
    STDL_Quit();
    fprintf(stderr, failures ? "RC:%d failure(s)\nRC:done\n"
                             : "RC:ok\nRC:done\n", failures);
    return failures != 0;
#else
    TIMED(compare(0, 0, 200, 1));              /* TT */
    TIMED(compare(1, 1, 200, 2));              /* Falcon VGA */
    TIMED(compare(1, 0, 200, 3));              /* Falcon RGB */
    g_flags = STDL_TRIPLEBUF;           /* three pages, every one hashed */
    TIMED(compare(0, 0, 200, 8));
    TIMED(compare(1, 0, 240, 9));
    g_flags = STDL_DOUBLEBUF;
    TIMED(compare(0, 0, 240, 4));              /* tall: TT */
    TIMED(compare(1, 1, 240, 5));              /* Falcon VGA */
    TIMED(compare(1, 0, 240, 6));              /* Falcon RGB, opened */
    TIMED(test_mixed());
    TIMED(test_tall4(0, 0));
    TIMED(test_tall4(1, 1));
    TIMED(test_tall4(1, 0));
    TIMED(test_console8());
    TIMED(test_pixels(0, 0, 200, STDL_DOUBLEBUF));
    TIMED(test_pixels(0, 0, 240, STDL_TRIPLEBUF));
    TIMED(test_pixels(1, 1, 240, STDL_TRIPLEBUF));
    TIMED(test_pixels(1, 0, 240, STDL_DOUBLEBUF));
    /* the display's own height: the same 240 on these, a Falcon's RGB
     * with its window opened too */
    g_tall = STDL_RESPONSIVE_HEIGHT;
    TIMED(compare(1, 0, 240, 7));
    TIMED(test_tall4(0, 0));
    TIMED(test_tall4(1, 0));
    TIMED(test_height());
    TIMED(test_wide4(0, 0, 0, STDL_DOUBLEBUF));    /* TT Medium */
    TIMED(test_wide4(1, 1, 0, STDL_DOUBLEBUF));    /* Falcon VGA */
    TIMED(test_wide4(1, 0, 0, STDL_TRIPLEBUF));    /* Falcon RGB, 480 */
    TIMED(test_wide4(1, 0, 1, STDL_DOUBLEBUF));    /* RGB, no room: 400 */
    TIMED(test_wide4(0, 0, 0, STDL_TRIPLEBUF));
    TIMED(test_wide_enter());
    TIMED(test_falcon_window());
    if (failures) {
        printf("test_responsive: %d failure(s)\n", failures);
        return 1;
    }
    printf("test_responsive: ok\n");
    return 0;
#endif
}
