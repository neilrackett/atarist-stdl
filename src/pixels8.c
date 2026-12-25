/*
 * STDL - Planar Display Library for Atari ST
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * The 256-colour screen of a program that writes every pixel itself
 * (STDL_RESPONSIVE_COLOUR with STDL_RESPONSIVE_PIXELS): the display's
 * pages, its colours, the mode and Flip, and none of planes8.c's
 * drawing, 22K. Every pixel call reaches an 8-plane surface through the
 * table below, so a call on this screen says so and draws nothing
 * rather than jump to nowhere. Its own object, named by the option
 * alone.
 */

#include "responsive.h"

static void px_refuse(void)
{
    STDL_SetError("no drawing calls on a screen of pixels alone");
}

static void px_void(void)
{
    px_refuse();
}

static void *px_null(void)
{
    px_refuse();
    return NULL;
}

static int px_fail(void)
{
    px_refuse();
    return -1;
}

static uint8_t px_zero(void)
{
    px_refuse();
    return 0;
}

/* a refusal in the place of a call that takes arguments: the caller
 * pops them, so it need not know what they were */
#define PX(type, fn) ((type)(void (*)(void))(fn))
#define PX_OP(op, fn) \
    .op = PX(__typeof__(((stdl_resp_ops_t *)0)->op), fn)

static const stdl_resp_ops_t px_ops = {
    PX_OP(create, px_null),
    PX_OP(free_surface, px_void),
    PX_OP(set_key, px_fail),
    PX_OP(fill_rect, px_void),
    PX_OP(hline, px_void),
    PX_OP(vline, px_void),
    PX_OP(put_pixel, px_void),
    PX_OP(get_pixel, px_zero),
    PX_OP(points, px_void),
    PX_OP(points_c, px_void),
    PX_OP(blit, px_fail),
    PX_OP(sprite_from, px_null),
    PX_OP(blit_sprite, px_void),
    PX_OP(free_sprite, px_void),
    PX_OP(draw_text, px_void),
    PX_OP(from_1bpp, px_null),
    PX_OP(from_indexed8, px_null),
    PX_OP(remap, px_void),
    .set_colours = resp_set_colours,
    PX_OP(hspans, px_void),
    PX_OP(vspans, px_void),
    PX_OP(xor_rect, px_void),
    PX_OP(xor_hline, px_void),
    PX_OP(xor_pixel, px_void),
    PX_OP(xor_hspans, px_void),
    PX_OP(xor_vspans, px_void),
    PX_OP(draw_char, px_void),
    PX_OP(fill_polygon, px_void),
    PX_OP(blit_indexed8, px_void),
    PX_OP(dup, px_null),
    PX_OP(create_mask, px_fail),
    PX_OP(put_group, px_void),
    PX_OP(put_group8, px_void),
    PX_OP(tileset_from, px_null),
    PX_OP(blit_tile, px_void),
    PX_OP(free_tileset, px_void),
};

const resp_model stdl_resp_pixels = {
    .ops = &px_ops, .planes = 8,
    .screen_init = p8_screen_init, .screen_page = p8_screen_page,
    .screen_free = p8_screen_free, .present = p8_present
};
