/*
 * STDL - Planar Display Library for Atari ST
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * The SDL2 add-on's Atari-only calls, which no SDL2 has: what a TT's
 * or a Falcon's screen needs said that SDL2 has no words for, and
 * what a program that manages its own screen (pushing the boxes it
 * changed, fading by the palette) needs to stay as it was. A program
 * includes this itself; SDL.h does not. It includes SDL_stdl_c2p.h,
 * the conversion alone, which a program with no SDL.h can include by
 * itself.
 */

#ifndef STDL_SDL2_STDL_H
#define STDL_SDL2_STDL_H

#include "SDL_render.h"
#include "SDL_stdl_c2p.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Hints, set before SDL_CreateWindow / SDL_CreateRenderer */

/* "2" or "3" (the default): the screen's pages. Three let a frame be
 * drawn while the display still waits to take the last; without the
 * ST-RAM for a third (153.6K on a TT, 76.8K on a Falcon) STDL gives
 * two. Read by the first SDL_CreateWindow. */
#define STDL_SDL2_HINT_PAGES "STDL_SDL2_PAGES"

/* "1": the screen check. The renderer keeps a chunky model of the
 * screen, drawn as each copy and clear is made, and before every flip
 * compares the page about to be shown with the model converted -
 * margins and all. 230K of memory and a whole page's conversion a
 * flip, for testing; STDL_SDL2_GetCheck reads the result. */
#define STDL_SDL2_HINT_CHECK "STDL_SDL2_CHECK"

/* "1": copies compared. The renderer keeps a chunky copy of the screen,
 * compares each copy of whole 16-pixel groups with it and converts only
 * the groups that differ: for a program that copies what it drew on,
 * changed or not (an engine pushing its dirty blocks, most of them a
 * sprite drawn again as it was). The compare reads every pixel copied,
 * so a program whose copies are all new pixels pays for it and gains
 * nothing, and a texture's pixels are read at the copy as well as when
 * converted. 76.8K; without the memory, no compare. An ST's screen in
 * the experimental 68000 build always compares. Read by
 * SDL_CreateRenderer; STDL_SDL2_SetCompare turns it on or off later,
 * for one copy of a frame too. */
#define STDL_SDL2_HINT_COMPARE "STDL_SDL2_COMPARE"

/* "0": in the experimental 68000 build (docs/sdl2.md), an ST's screen
 * is ST Low whatever the window's height: 200 rows, the middle ones of
 * a taller window, and three pages, where the tall screen's two make
 * every present wait for the blank. Nothing on a TT or a Falcon, or in
 * the build for them. Read by the first SDL_CreateWindow. */
#define STDL_SDL2_HINT_ST_TALL "STDL_SDL2_ST_TALL"

/* "0": in the experimental 68000 build, an ST's 16 colours with no
 * checkerboard: each of the palette's colours is shown as one of the
 * 16, where by default a colour between two of them is shown as the
 * two, pixel about. For a display sharp enough to show the pattern.
 * Read by SDL_CreateRenderer. */
#define STDL_SDL2_HINT_ST_DITHER "STDL_SDL2_ST_DITHER"

/*
 * In the experimental 68000 build (libstdl-sdl2-st.a) on an ST: the
 * program's own 16 colours and the map onto them, in place of the
 * add-on's, for a program that has a way of its own to choose them (a
 * port's ST version's). map[i] is palette index i's slot, 0-15, and
 * colours[] the 16 slots' colours, which go to the registers. Both take
 * effect at the next present or STDL_SDL2_StagePalette. A new map is a
 * whole screen converted again; with the checkerboard
 * (STDL_SDL2_HINT_ST_DITHER) its colours also get second slots, made
 * then from these colours and the palette as it is. Under the same map,
 * new colours, as at a fade's steps, and palette changes are the 16
 * registers alone, as on an ST without the add-on. While they are
 * given the add-on counts and checks nothing. A NULL map hands the
 * colours back to the add-on, which makes its own from a count at the
 * next present. -1 on a TT's or a Falcon's screen; in the build for
 * them there is no such call.
 */
extern int STDL_SDL2_SetSTColours(SDL_Renderer *renderer, const Uint8 *map,
                                  const SDL_Color *colours);

/*
 * In the experimental 68000 build, on an ST's screen: a box the program
 * writes on the pages itself, as an ST's four planes, into the page
 * about to be shown (STDL_GetVideoSurface()->pixels), for a picture that
 * comes ready in planes. The box is in the program's coordinates, as a
 * copy's dstrect is; its x on the screen and its width are multiples of
 * 16, else -1 with the error set, and it is cut to the screen's rows the
 * page has. From here on the renderer writes nothing in its groups on
 * any page: copies made into it go into the renderer's chunky copy of
 * the screen alone, the clears and a page converted again for new maps
 * go round it, and no page is caught up there from another. The screen
 * check (STDL_SDL2_HINT_CHECK) leaves it out. Copies made before the
 * call are converted first, as they were made. A new box, or NULL for
 * none, gives the old one back: its groups the new one does not take
 * are converted at their next copy, whatever the pixels, and until
 * something is drawn there (or new maps convert a page again) the pages
 * keep what the program left. Give the box before writing in it. -1 on a
 * TT's or a Falcon's 256-colour screen; in the build for them there is no
 * such call.
 */
extern int STDL_SDL2_SetOwnBox(SDL_Renderer *renderer, const SDL_Rect *box);

/* a file name: where SDL_Log writes, a line a message, from the first
 * message on. Unset, the log goes nowhere; never to the console (see
 * SDL_log.h). */
#define STDL_SDL2_HINT_LOGFILE "STDL_SDL2_LOGFILE"

/* The renderer's palette: the screen has one, of 256 registers. The
 * renderer reads it at each present and stages it when it has changed
 * (its version), so SDL_SetPaletteColors on it is how a program
 * changes colours. The palette stays the program's to free, after the
 * renderer. */
extern int STDL_SDL2_SetRenderPalette(SDL_Renderer *renderer,
                                      SDL_Palette *palette);

/* the draw colour as an index, for SDL_RenderClear, until the next
 * SDL_SetRenderDrawColor */
extern int STDL_SDL2_SetRenderDrawIndex(SDL_Renderer *renderer, Uint8 index);

/*
 * A texture over the program's own 8-bit pixels, w by h, pitch bytes a
 * row (any pitch, any alignment), with no copy: the renderer reads
 * them when it converts a copy's batch (SDL_render.h says when), so a
 * program drawing into its buffer and copying the boxes it changed
 * pays for no copy of its own. Locked and updated as a streaming
 * texture is; destroying it leaves the pixels alone.
 */
extern SDL_Texture *STDL_SDL2_CreateTextureFrom(SDL_Renderer *renderer,
                                                void *pixels, int w, int h,
                                                int pitch);

/*
 * The border index X: a palette index the program never shows, a
 * multiple of 16 from 0x10 to 0xF0, which goes to register 0 and is
 * held black, so the border round the screen's memory (a Falcon's on
 * RGB or a TV, which nothing drawn reaches) is black whatever colour 0
 * is. Every pixel is XORed with X as it is converted, as an inversion
 * of some of planes 4-7, and the palette goes to the registers
 * permuted to match: register i takes colour i ^ X. 0, the default,
 * swaps nothing. Set before anything is drawn.
 *
 * Inline, so that a constant X links only its own loops, costing what X
 * = 0 does; an X known only at run time links the loops that read it,
 * a little slower (docs/sdl2.md, "The border index").
 */
/* the variants are SDL_stdl_c2p.h's */
extern int stdl_sdl2_set_border(SDL_Renderer *renderer, unsigned x,
                                const struct stdl_sdl2_c2pv *v);

static __inline__ __attribute__((always_inline))
int STDL_SDL2_SetBorderIndex(SDL_Renderer *renderer, unsigned x)
{
    return stdl_sdl2_set_border(renderer, x, stdl_sdl2_c2p_variant(x));
}

/*
 * SDL_RenderCopy for pixels that come in pairs: the program's word that
 * in the copy, wherever it covers a whole 16-pixel group of the screen,
 * the pixels at screen x and x + 1 (x even) are the same, as a program
 * drawing at half the width (a game's low detail) has them. Those
 * groups are converted from their 8 distinct pixels, 56 instructions a
 * group against 74. A group is converted so only if every copy this
 * frame made of it, before or after, was of pairs: an SDL_RenderCopy
 * that reaches any of it - text drawn over the picture - has it
 * converted whole. The pixels are read when converted (SDL_render.h),
 * so they must still be in pairs then; ones that are not show one of
 * each pair (the screen check, STDL_SDL2_HINT_CHECK, catches that).
 * Linked only by a program that calls it. In the experimental 68000
 * build an ST's screen converts pairs through loops of its own, with
 * 8K of tables made at the first pairs copy (docs/sdl2.md).
 */
extern int STDL_SDL2_RenderCopyPairs(SDL_Renderer *renderer,
                                     SDL_Texture *texture,
                                     const SDL_Rect *srcrect,
                                     const SDL_Rect *dstrect);

/*
 * Copies compared (STDL_SDL2_HINT_COMPARE) on or off from here on, for
 * a program whose copies are sometimes mostly the screen's already and
 * sometimes mostly new: a game whose view, all new pixels every frame,
 * may fill the screen or leave a border that never changes, and one
 * that copies such a view and the displays round it in one frame, off
 * for the view's copy and on for the rest.
 * Off, the renderer stops keeping its chunky copy of the screen (unless
 * the screen check keeps it): a copy costs what it does without one
 * and an AND a row, which takes the groups it touches, in part too, out
 * of those the chunky copy has, and a clear takes them all. The memory
 * stays. On again, every other group is compared as if it had never
 * been off; a copy that reaches a group taken out converts that row of
 * it whole, after which the chunky copy has it, and a clear makes it
 * whole again. So keep what is copied with it off and with it on in
 * different groups. On for a renderer made without the hint, the copy
 * is allocated now (76.8K), with none of the screen: -1 with the error
 * set without the memory. Any time, between copies too. An ST's screen
 * in the experimental 68000 build compares whatever this says.
 */
extern int STDL_SDL2_SetCompare(SDL_Renderer *renderer, int on);

/*
 * The page on show cleared now, margins and all, with no flip; the
 * other pages are cleared when next drawn on, and what this frame had
 * copied is dropped. For a program that clears its screen without
 * presenting a frame, as the one it came from did when it changed
 * picture size.
 */
extern int STDL_SDL2_ClearScreenNow(SDL_Renderer *renderer);

/* the palette staged now, without a present: it lands in the next
 * blank. A fade's steps, each a palette change and a wait. */
extern int STDL_SDL2_StagePalette(SDL_Renderer *renderer);

/* the 256 colours as last staged, in register order: register i's is
 * colour i ^ X, and register 0's black when X is set */
extern const SDL_Color *STDL_SDL2_GetRegisterColours(SDL_Renderer *renderer);

/* the page last shown, from the start of its memory (a Falcon's RGB
 * margins included), and its size; 0 and a NULL base before the first
 * flip. For a program that hashes what it showed. */
extern int STDL_SDL2_GetShownPage(SDL_Renderer *renderer,
                                  const Uint8 **base, long *bytes);

/* STDL_SDL2_HINT_CHECK's result: flips checked, flips unlike the model,
 * and the first of those and its first row unlike (-1: none) */
typedef struct STDL_SDL2_Check {
    Uint32 flips;
    Uint32 bad;
    Uint32 first_flip;
    int first_row;
} STDL_SDL2_Check;

/* -1 with the error set when the check is off */
extern int STDL_SDL2_GetCheck(SDL_Renderer *renderer, STDL_SDL2_Check *check);

#ifdef __cplusplus
}
#endif

#endif /* STDL_SDL2_STDL_H */
