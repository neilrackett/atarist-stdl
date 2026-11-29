/*
 * STDL - Planar Display Library for Atari ST
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * Sprites, tilesets, fonts, and the on-disk asset container
 * produced by tools/stdlconv (see docs/format.md for the layout).
 */

#ifndef STDL_ASSET_H
#define STDL_ASSET_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stdl/stdl_types.h>

/*
 * Sprite storage, per 16-pixel group, in draw order:
 *   [ mask ][ plane0 ][ plane1 ][ plane2 ][ plane3 ]
 * mask is 1 where the destination is preserved, so the inner loop is
 *   *dst = (*dst & mask) | *src;
 * Pre-shifted sprites store 16 complete variants, one per x & 15,
 * each padded one extra group horizontally.
 */
struct STDL_Sprite {
    int16_t   w, h;         /* visible pixel size                     */
    uint16_t  groups;       /* 16px groups per row (padded variant)   */
    uint16_t  nframes;
    uint8_t   nvariants;    /* 1, or 16 when pre-shifted              */
    uint8_t   planes;
    uint32_t  framesize;    /* words per frame in one variant         */
    uint16_t *data;
};

struct STDL_Tileset {
    int16_t   tw, th;       /* tile size; tw is a multiple of 16      */
    uint16_t  ntiles;
    uint16_t  groups;       /* groups per tile row                    */
    uint8_t   masked;       /* tiles carry masks like sprites         */
    uint8_t   planes;
    uint32_t  tilesize;     /* words per tile                         */
    uint16_t *data;
};

struct STDL_Font {
    int16_t   cw, ch;       /* fixed cell size                        */
    uint8_t   first, last;  /* covered ASCII range                    */
    uint16_t  bytes_per_row;
    uint8_t  *bits;         /* 1bpp glyph rows, glyph-major           */
};

/* 16x RAM for zero-cost unaligned use on a plain ST; with a BLiTTER
 * the chip shifts sprites itself and pre-shifting only costs RAM */
#define STDL_PRESHIFT 0x0001u

/* Build sprites/tilesets in RAM from a surface (mask from colourkey
 * when the surface has one). A sprite's frames lie side by side,
 * frame_w each, any width: s->w / frame_w of them. */
STDL_Sprite  *STDL_SpriteFromSurface(const STDL_Surface *s,
                                     int frame_w, uint32_t flags);
/* A tileset from an 8-plane surface (stdl_responsive.h) has 8 planes,
 * as the surface does. */
STDL_Tileset *STDL_TilesetFromSurface(const STDL_Surface *s,
                                      int tw, int th);
void STDL_FreeSprite(STDL_Sprite *spr);
void STDL_FreeTileset(STDL_Tileset *ts);
void STDL_FreeFont(STDL_Font *font);

/* Asset container: chunked "STDL" bank file written by stdlconv. On
 * an 8-plane screen asking for STDL_RESPONSIVE_BANKS the surface,
 * sprite, tileset and palette loaders give an id's 256-colour art where
 * the bank has it (stdl_responsive.h), the ST's chunk where it does
 * not. */
STDL_Sprite  *STDL_LoadSprite(const char *bank, int id, uint32_t flags);
STDL_Tileset *STDL_LoadTileset(const char *bank, int id);
STDL_Font    *STDL_LoadFont(const char *bank, int id);
STDL_Surface *STDL_LoadSurface(const char *bank, int id);
int           STDL_LoadPalette(const char *bank, int id,
                               STDL_Palette *out);

void STDL_DrawText(STDL_Surface *dst, const STDL_Font *font,
                   int x, int y, const char *text, uint8_t col);

/* One glyph. Identical output to a one-character STDL_DrawText, but
 * without the string: use it wherever ported text code draws a
 * character at a time (status bars, scores, menus) rather than
 * assembling a buffer per call. Characters outside the font's range
 * draw nothing. */
void STDL_DrawChar(STDL_Surface *dst, const STDL_Font *font,
                   int x, int y, int ch, uint8_t col);

/*
 * A font with more than cells: proportional, outlined or both. Its
 * glyphs are an ordinary cell font's (`font`, cw at most 16, the glyph
 * left in its cell), and with them:
 *   advance      each glyph's advance in pixels, first to last, where
 *                the pen moves on after it; a character outside the
 *                range moves it nothing. NULL: cw each, as a cell font.
 *   outline      a second layer laid out as font.bits, drawn under
 *                each glyph in outline_col, glyph by glyph (a glyph's
 *                outline may cover the glyph before it, never its own).
 *                NULL: none.
 * STDL_Font itself is as it was, so a font a program fills field by
 * field is still a cell font. A program can fill one of these with its
 * own tables, or load it from a bank (stdlconv font's prop and
 * outline=COL); STDL_LoadFont reads the same chunk as a cell font.
 * STDL_DrawTextEx draws each glyph through STDL_DrawChar - the outline
 * then the glyph - so it clips, keeps the plane budget and draws on an
 * 8-plane screen as that does. Its own object.
 */
typedef struct {
    STDL_Font  font;
    uint8_t   *advance;
    uint8_t   *outline;
    uint8_t    outline_col;
} STDL_FontEx;

STDL_FontEx *STDL_LoadFontEx(const char *bank, int id);
void STDL_FreeFontEx(STDL_FontEx *font);
void STDL_DrawTextEx(STDL_Surface *dst, const STDL_FontEx *font,
                     int x, int y, const char *text, uint8_t col);
/* How far STDL_DrawTextEx moves the pen over `text`. */
int  STDL_TextWidthEx(const STDL_FontEx *font, const char *text);

/* Load-time BMP reader: uncompressed 1/4/8bpp indexed BMPs with at
 * most 16 used colours (a one-off conversion, not a rendering
 * path; anything richer goes through stdlconv offline). */
STDL_Surface *STDL_LoadBMP(const char *file);

/* Degas PI1 pictures (uncompressed low-res). LoadDegas returns a
 * surface with the picture's palette in its format (and optionally
 * copied to pal_out); ShowDegas splats the picture onto the current
 * draw page and programs its palette - the classic loading splash. */
STDL_Surface *STDL_LoadDegas(const char *file, STDL_Palette *pal_out);
int           STDL_ShowDegas(const char *file);

/* The same picture read from the END of an arbitrary file - the
 * last 32034 bytes - classically the program's own .TOS/.PRG with
 * the PI1 appended after the executable image (cat PROG.TOS
 * SPLASH.PI1 > combined). GEMDOS loads only the segments named in
 * the program header, so a splash shipped this way needs no
 * separate file and occupies no memory. */
STDL_Surface *STDL_LoadDegasTrailer(const char *file,
                                    STDL_Palette *pal_out);
int           STDL_ShowDegasTrailer(const char *file);

#ifdef __cplusplus
}
#endif

#endif /* STDL_ASSET_H */
