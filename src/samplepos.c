/*
 * STDL - Planar Display Library for Atari ST
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * STDL_SamplePosition: where the DMA reads the sample STDL_PlaySample
 * or STDL_PlaySampleLoop plays, for a program that mixes into a buffer
 * it loops, a little ahead of the DMA. An object of its own, so a
 * program that only plays samples links none of it.
 */

#include "stdl_internal.h"

int32_t STDL_SamplePosition(void)
{
    uint32_t off;

    if (!STDL_SamplePlaying()) {
        return -1;
    }
    off = stdl_dma_counter() - (uint32_t)(uintptr_t)stdl_sample_base;
    /* the counter at the end, as a loop goes back to its start, or a
     * reading of the end and the start together: the start comes next */
    if (off >= stdl_sample_bytes) {
        off = 0;
    }
    return (int32_t)(off >> stdl_sample_doubled);
}
