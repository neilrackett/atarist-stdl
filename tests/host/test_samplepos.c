/*
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
/*
 * STDL_SamplePosition against the fake DMA counter: -1 with nothing
 * playing, the counter's offset into the block at every place in it,
 * 0 at the block's end (a loop going back to its start) and past it,
 * and on a Falcon's copy of a 6258Hz sample, twice the caller's
 * length, half the copy's offset.
 */
#include <stdio.h>
#include <stdint.h>
#include <stdl/stdl.h>
#include "stdl_internal.h"

extern uint32_t stdl_host_dma_pos;
extern int stdl_host_sample_playing;

static int failures;

#define CHECK(cond, ...) do { \
    if (!(cond)) { \
        failures++; \
        printf("FAIL %s:%d: ", __FILE__, __LINE__); \
        printf(__VA_ARGS__); \
        printf("\n"); \
    } \
} while (0)

static int8_t block[1024];

/* the fake counter at `off` bytes into the block */
static int32_t at(uint32_t off)
{
    stdl_host_dma_pos = (uint32_t)(uintptr_t)block + off;
    return STDL_SamplePosition();
}

int main(void)
{
    uint32_t off;

    stdl_sample_base = block;
    stdl_sample_bytes = sizeof block;
    stdl_sample_doubled = 0;

    stdl_host_sample_playing = 0;
    CHECK(at(100) == -1, "nothing playing: %ld", (long)at(100));

    stdl_host_sample_playing = 1;
    for (off = 0; off < sizeof block; off++) {
        CHECK(at(off) == (int32_t)off, "at %lu: %ld", (unsigned long)off,
              (long)at(off));
    }
    CHECK(at(sizeof block) == 0, "at the end: %ld", (long)at(sizeof block));
    CHECK(at(sizeof block + 6) == 0, "past the end: %ld",
          (long)at(sizeof block + 6));
    /* below the block, as the counter wraps under it */
    stdl_host_dma_pos = (uint32_t)(uintptr_t)block - 2;
    CHECK(STDL_SamplePosition() == 0, "below the block: %ld",
          (long)STDL_SamplePosition());

    /* a Falcon's copy: the caller's 512 bytes as 1024 */
    stdl_sample_doubled = 1;
    for (off = 0; off < sizeof block; off++) {
        CHECK(at(off) == (int32_t)(off / 2), "copy at %lu: %ld",
              (unsigned long)off, (long)at(off));
    }
    CHECK(at(sizeof block) == 0, "copy at the end: %ld",
          (long)at(sizeof block));

    printf("test_samplepos: %s (%d failures)\n", failures ? "FAIL" : "ok",
           failures);
    return failures != 0;
}
