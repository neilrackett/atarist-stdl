/*
 * STDL - Planar Display Library for Atari ST
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * Surface and sprite copying.
 *
 * Dispatch, in order of preference:
 *   1. Same 16px phase, unmasked  - word copies with edge masks
 *   2. Same phase, masked         - per-group mask/or
 *   3. Pre-shifted sprite variant - select variant, use (1)/(2)
 *   4. Unaligned                  - runtime shift chain (slow path)
 */

#ifndef STDL_BLIT_H
#define STDL_BLIT_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stdl/stdl_types.h>
#include <stdl/stdl_draw.h>  /* STDL_Pattern, for STDL_BlitSpriteShape */

/*
 * SDL 1.2 semantics: srcrect NULL = whole source, dstrect NULL =
 * top-left; only dstrect x/y are read, and the final clipped
 * rectangle is written back to dstrect. Uses the source mask when
 * STDL_SRCKEY is set (see STDL_SetColourKey).
 *
 * A whole source onto a destination the same size - srcrect NULL,
 * dstrect NULL or at 0,0, no colour key, no masks, no clipping, a
 * width that is a multiple of 16 - is one memcpy on a machine without
 * a BLiTTER: 19.3ms for 320x200 on an 8MHz ST. A full-size srcrect is
 * not spotted, so pass NULL: it takes the row path, whose rows of
 * whole groups over 64 bytes go to a movem copy, 20.7ms the same
 * 320x200 (a window out of a wider buffer costs that too).
 *
 * A source of 8 planes (stdl_responsive.h) onto a destination of 4
 * sets the error and draws nothing: 4 planes hold no colour above 15.
 * A 4-plane source onto 8 planes draws in colours 0-15.
 */
int STDL_BlitSurface(STDL_Surface *src, const STDL_Rect *srcrect,
                     STDL_Surface *dst, STDL_Rect *dstrect);

/*
 * As STDL_BlitSurface, plus destination-mask semantics for engines
 * that keep a foreground/priority plane in the mask:
 *
 *   STDL_BLIT_UNDER  destination mask bits protect their pixels, so
 *                    the blit passes behind marked foreground
 *   STDL_BLIT_MARK   set the destination mask under blitted pixels
 *                    (default maintenance clears it there)
 *
 * The bit values match STDL_I8_UNDER / STDL_I8_MARK, so a caller
 * composing the same scene from indexed and planar sources can use
 * one set of flags. flags == 0 is exactly STDL_BlitSurface, down to
 * the BLiTTER fast paths, save the whole-surface memcpy above (every
 * blit through here would pay to test for it); UNDER and MARK take
 * the CPU route. Onto an 8-plane surface (stdl_responsive.h), from 8
 * planes or from 4, they take a CPU path of their own, its rows a
 * group at a time: slower than the plain 8-plane blit, which keeps its
 * own code.
 */
#define STDL_BLIT_UNDER  0x0004u
#define STDL_BLIT_MARK   0x0008u

int STDL_BlitSurfaceEx(STDL_Surface *src, const STDL_Rect *srcrect,
                       STDL_Surface *dst, STDL_Rect *dstrect,
                       unsigned flags);

/* An 8-plane sprite (stdl_responsive.h) onto a 4-plane surface sets
 * the error and draws nothing, as STDL_BlitSurface does; a 4-plane one
 * draws onto 8 planes in colours 0-15. */
void STDL_BlitSprite(STDL_Sprite *spr, int frame, STDL_Surface *dst,
                     int x, int y);

/*
 * One sprite at many places: each entry drawn as STDL_BlitSprite would
 * draw it, in list order. What does not change between them is worked
 * out once, and each one wholly inside the clip that STDL_BlitSprite
 * would give its aligned four-plane loop - a pre-shifted sprite, or an
 * unshifted one on a group edge, on the CPU - goes straight to that
 * loop; any other is drawn by STDL_BlitSprite. For the bobs and
 * particles of a scene, where most of a small sprite's cost was the
 * call. Its own object: a program that never calls it does not carry
 * it.
 */
typedef struct { int16_t x, y; uint16_t frame; } STDL_SpriteAt;
void STDL_BlitSprites(STDL_Sprite *spr, const STDL_SpriteAt *at,
                      int count, STDL_Surface *dst);

/*
 * Many rectangles from one surface to another: each entry copied as
 * STDL_BlitSurface would copy srcrect {sx, sy, w, h} to x, y, in list
 * order (the clipped rectangles are not written back). What holds for
 * the whole list is asked once - no colour key, no destination mask,
 * no origins, four planes, no BLiTTER to hand anything to, and two
 * surfaces over blocks that do not meet - and then each entry of whole
 * groups (sx, x and w multiples of 16) wholly inside both surfaces and
 * the destination's clip is a plain row copy, without the call's fixed
 * cost; any other entry is copied by STDL_BlitSurface. For a list of
 * restores of what changed, or a window copied out of a ring in its
 * pieces, where most of a short copy's cost was the call. Returns 0,
 * or -1 with STDL_GetError set. Its own object.
 */
typedef struct { int16_t sx, sy; uint16_t w, h; int16_t x, y; } STDL_RectAt;
/*
 * A sprite's shape - its opaque pixels - filled with a pattern
 * (STDL_MakePattern, stdl_draw.h) instead of drawn in its colours: a
 * hit flash or a shadow (a solid pattern), a ghost or a unit seen
 * through a screen door (a transparent checker), without a recoloured
 * copy of the art for each. Placed and clipped as STDL_BlitSprite
 * places it, the pattern anchored to the surface as a polygon's is; a
 * clip rectangle over part of the sprite fills only that part, so a
 * thing half built is its shape above a line and its sprite below.
 * The planes the budget keeps are written, and a masked destination's
 * drawn pixels become opaque. CPU only, in C: an effect for a few
 * sprites a frame. 4 planes only: on an 8-plane surface it sets the
 * error and draws nothing. Its own object.
 */
void STDL_BlitSpriteShape(STDL_Sprite *spr, int frame, STDL_Surface *dst,
                          int x, int y, const STDL_Pattern *pat);
int STDL_BlitRects(STDL_Surface *src, const STDL_RectAt *at, int count,
                   STDL_Surface *dst);
/* Onto an 8-plane surface (stdl_responsive.h) a 4-plane tile draws in
 * colours 0-15; an 8-plane tile onto a 4-plane surface sets the error
 * and draws nothing. */
void STDL_BlitTile(STDL_Tileset *ts, int index, STDL_Surface *dst,
                   int x, int y);

#ifdef __cplusplus
}
#endif

#endif /* STDL_BLIT_H */
