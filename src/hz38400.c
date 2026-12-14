/*
 * STDL - Planar Display Library for Atari ST
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * STDL_GetHz38400: the 200Hz clock with the count inside its tick.
 * An object of its own, as time.c is in every program and this is
 * for the programs that profile.
 */

#include "stdl_internal.h"

uint32_t STDL_GetHz38400(void)
{
#ifdef __m68k__
    return stdl_hz38400();
#else
    return (STDL_HZ200 << 7) + (STDL_HZ200 << 6);
#endif
}
