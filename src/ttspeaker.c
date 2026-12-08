/*
 * STDL - Planar Display Library for Atari ST
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * STDL_UseTTSpeaker: a TT's internal speaker on or off. STDL_Init
 * turns it off and the exit puts it back as it was (video.c, which
 * every program links); this is the call that changes that, an object
 * of its own as cpuspeed.c is, so a program that never asks links none
 * of it. The bit, its polarity and why it is changed a bit at a time
 * are stdl_ym_porta's, in stdl_internal.h.
 */
#include "stdl_internal.h"

int STDL_UseTTSpeaker(int on)
{
    /* what the speaker is: the chip's own bit where there is one to
     * read, the setting where there is not (before STDL_Init, after
     * the exit, or not a TT) */
    const int here = stdl.initialised && stdl.mach.is_tt;
    const int was = here
        ? !(stdl_ym_porta(STDL_PORTA_ASK) & STDL_TTSPK_OFF)
        : stdl_ttspk_on;

    if (on >= 0) {
        stdl_ttspk_on = (uint8_t)(on != 0);
        if (here) {
            (void)stdl_ym_porta(on ? 0 : STDL_TTSPK_OFF);
        }
    }
    return was;
}
