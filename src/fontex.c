/*
 * STDL - Planar Display Library for Atari ST
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * STDL_FontEx: proportional and outlined text over a cell font's
 * glyphs (stdl_asset.h). Each glyph goes through STDL_DrawChar, its
 * outline layer first as a cell font of its own, so the clip, the
 * plane budget and an 8-plane screen are DrawChar's, and the cell
 * fonts' own loops (text.c, drawchar.c) are as they were. Its own
 * object: a program with cell fonts alone does not carry it.
 */

#include <stdlib.h>
#include <string.h>
#include "stdl_internal.h"

void STDL_DrawTextEx(STDL_Surface *dst, const STDL_FontEx *font,
                     int x, int y, const char *text, uint8_t col)
{
    STDL_Font outline;
    const STDL_Font *f;

    if (dst == NULL || font == NULL || text == NULL) {
        return;
    }
    f = &font->font;
    outline = *f;
    outline.bits = font->outline;
    for (; *text != '\0'; text++) {
        const uint8_t c = (uint8_t)*text;

        if (c < f->first || c > f->last) {
            if (font->advance == NULL) {
                x += f->cw;
            }
            continue;
        }
        if (font->outline != NULL) {
            STDL_DrawChar(dst, &outline, x, y, c, font->outline_col);
        }
        STDL_DrawChar(dst, f, x, y, c, col);
        x += font->advance != NULL ? font->advance[c - f->first] : f->cw;
    }
}

int STDL_TextWidthEx(const STDL_FontEx *font, const char *text)
{
    int w = 0;

    if (font == NULL || text == NULL) {
        return 0;
    }
    for (; *text != '\0'; text++) {
        const uint8_t c = (uint8_t)*text;

        if (font->advance == NULL) {
            w += font->font.cw;
        } else if (c >= font->font.first && c <= font->font.last) {
            w += font->advance[c - font->font.first];
        }
    }
    return w;
}

void STDL_FreeFontEx(STDL_FontEx *font)
{
    if (font != NULL) {
        free(font->font.bits);  /* the advances and outline are in it */
        free(font);
    }
}

/*
 * The font chunk as STDL_LoadFont reads it, and after its glyphs the
 * sections older libraries never read: "PROP" and an advance a glyph
 * (padded to even), "OUTL", the outline's colour, a pad byte and its
 * layer laid out as the glyphs (docs/format.md section 5). All in the
 * one block font.bits heads.
 */
STDL_FontEx *STDL_LoadFontEx(const char *bank, int id)
{
    uint32_t len, bits_len, n, room;
    uint8_t *p = stdl_load_chunk(bank, CHUNK_FONT, id, &len);
    const uint8_t *q, *end, *adv = NULL, *out = NULL;
    STDL_FontEx *fx;

    if (p == NULL) {
        return NULL;
    }
    fx = calloc(1, sizeof(STDL_FontEx));
    if (fx == NULL || len < 8) {
        STDL_SetError(fx == NULL ? "out of memory" : "bad font chunk");
        free(fx);
        free(p);
        return NULL;
    }
    fx->font.cw = (int16_t)stdl_rd16(p);
    fx->font.ch = (int16_t)stdl_rd16(p + 2);
    fx->font.first = p[4];
    fx->font.last = p[5];
    fx->font.bytes_per_row = stdl_rd16(p + 6);
    n = (uint32_t)(fx->font.last - fx->font.first + 1);
    bits_len = n * fx->font.bytes_per_row * (uint32_t)fx->font.ch;
    if (fx->font.last < fx->font.first || len < 8 + bits_len) {
        STDL_SetError("bad font chunk");
        free(fx);
        free(p);
        return NULL;
    }
    q = p + 8 + bits_len;
    end = p + len;
    room = bits_len;
    if (end - q >= 4 && memcmp(q, "PROP", 4) == 0
        && (uint32_t)(end - q - 4) >= n) {
        adv = q + 4;
        q += 4 + ((n + 1) & ~1UL);
        room += (n + 1) & ~1UL;
    }
    if (end - q >= 6 && memcmp(q, "OUTL", 4) == 0
        && (uint32_t)(end - q - 6) >= bits_len) {
        out = q + 6;
        fx->outline_col = q[4];
        room += bits_len;
    }
    fx->font.bits = malloc(room);
    if (fx->font.bits == NULL) {
        STDL_SetError("out of memory");
        free(fx);
        free(p);
        return NULL;
    }
    memcpy(fx->font.bits, p + 8, bits_len);
    room = bits_len;
    if (adv != NULL) {
        fx->advance = fx->font.bits + room;
        memcpy(fx->advance, adv, n);
        room += (n + 1) & ~1UL;
    }
    if (out != NULL) {
        fx->outline = fx->font.bits + room;
        memcpy(fx->outline, out, bits_len);
    }
    free(p);
    return fx;
}
