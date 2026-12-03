/*
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
/*
 * The split's bookkeeping, against the host's MFP and vector
 * stand-ins (the handlers are the machine's; SPLITCHK covers them):
 *  - refusals: no video mode, a bad line, a border or rasters holding
 *    Timer B, a TT, a Falcon, and none of them keeping anything;
 *  - opening: the owner, the terminate hook, the three vectors, the
 *    MFP's Timer B bits, staging on, the lower colours starting as the
 *    palette, and Timer B left stopped until the first VBL;
 *  - the VBL's prefix: the palette's sixteen written back over what
 *    the handler left, a staged change among them, the count armed at
 *    line - 1, and new lower colours taken up then and not before;
 *  - opening it again moving the line from the next frame, keeping
 *    its colours;
 *  - the rasters refusing while a split holds Timer B;
 *  - closing and the terminate path putting back what was there, a
 *    program's own staging left on, and a VBL hooked after ours left
 *    in place, the prefix switched off and not hooked twice.
 */
#include <stdio.h>
#include <string.h>
#include <stdl/stdl.h>
#include "stdl_internal.h"

static int failures;

#define CHECK(cond, ...) do { \
    if (!(cond)) { \
        failures++; \
        printf("FAIL %s:%d: ", __FILE__, __LINE__); \
        printf(__VA_ARGS__); \
        printf("\n"); \
    } \
} while (0)

extern uint16_t stdl_split_live[16];
extern volatile uint8_t stdl_split_on;
extern uint32_t stdl_split_old70;
void stdl_split_frame(void);

/* the VBL: the prefix first, as on the machine, then the queue */
static void vbl(void)
{
    int i;

    if (stdl_split_on) {
        stdl_split_frame();
    }
    for (i = 0; i < STDL_NVBLS; i++) {
        if (STDL_VBLQUEUE[i] != NULL) {
            STDL_VBLQUEUE[i]();
        }
    }
}

static int slots(void)
{
    int i, n = 0;

    for (i = 0; i < STDL_NVBLS; i++) {
        n += STDL_VBLQUEUE[i] != NULL;
    }
    return n;
}

static void palette(int k)
{
    int i;

    for (i = 0; i < 16; i++) {
        stdl.colours[i].r = (uint8_t)(i * 16 + k);
        stdl.colours[i].g = (uint8_t)(k * 16);
        stdl.colours[i].b = (uint8_t)(255 - i * 16);
    }
}

static uint16_t word(int i)
{
    return STDL_HWColour(stdl.colours[i].r, stdl.colours[i].g,
                         stdl.colours[i].b);
}

int main(void)
{
    STDL_Colour lo[16];
    uint16_t before[16];
    int i, ok;

    STDL_Init(0);
    palette(0);
    stdl_host_vec_tb = 0x1111;
    stdl_host_vec_tc = 0x2222;
    stdl_host_vec_vbl = 0x3333;
    stdl_host_mfp[0x07] = 0x40;         /* IERA: another channel on */
    stdl_host_mfp[0x13] = 0x40;

    /* refusals */
    stdl.video_set = 0;
    CHECK(STDL_OpenSplit(100) == -1, "opened with no video mode");
    stdl.video_set = 1;
    CHECK(STDL_OpenSplit(1) == -1, "line 1 accepted");
    CHECK(STDL_OpenSplit(200) == -1, "line 200 accepted");
    stdl_timerb_owner = STDL_TB_BORDER;
    CHECK(STDL_OpenSplit(100) == -1, "opened over a border");
    CHECK(stdl_timerb_owner == STDL_TB_BORDER, "border lost Timer B");
    stdl_timerb_owner = STDL_TB_RASTERS;
    CHECK(STDL_OpenSplit(100) == -1, "opened over rasters");
    CHECK(stdl_timerb_owner == STDL_TB_RASTERS, "rasters lost Timer B");
    stdl_timerb_owner = 0;
    {
        const uint32_t mch = stdl.mach.mch_cookie;

        stdl.mach.mch_cookie = 0x00020000UL;
        CHECK(STDL_OpenSplit(100) == -1, "opened on a TT");
        stdl.mach.mch_cookie = 0x00030000UL;
        CHECK(STDL_OpenSplit(100) == -1, "opened on a Falcon");
        stdl.mach.mch_cookie = mch;
    }
    CHECK(slots() == 0 && stdl_pal_apply_hook == NULL
          && stdl_host_vec_tb == 0x1111 && stdl_host_vec_vbl == 0x3333,
          "a refusal kept a VBL slot, staging or a vector");
    CHECK(STDL_SetSplitColours(lo, 0, 16) == 0, "colours set while closed");

    /* open */
    stdl_palette_apply_hw();
    CHECK(STDL_OpenSplit(135) == 0, "refused: %s", STDL_GetError());
    CHECK(stdl_timerb_owner == STDL_TB_SPLIT, "owner not set");
    CHECK(stdl_shutdown_split != NULL, "no terminate hook");
    CHECK(stdl_host_vec_tb != 0x1111 && stdl_host_vec_tc != 0x2222
          && stdl_host_vec_vbl != 0x3333, "vectors not taken");
    CHECK(stdl_split_old70 == 0x3333, "the VBL's chain lost");
    CHECK((stdl_host_mfp[0x07] & 0x41) == 0x41
          && (stdl_host_mfp[0x13] & 0x41) == 0x41,
          "Timer B not enabled, or another channel lost");
    CHECK(stdl_host_mfp[0x1B] == 0, "Timer B running before a VBL");
    CHECK(stdl_pal_apply_hook != NULL && slots() == 1,
          "the palette not staged");
    for (i = 0, ok = 1; i < 16; i++) {
        ok &= stdl_split_live[i] == word(i);
    }
    CHECK(ok, "the lower colours do not start as the palette");

    /* the rasters refuse it */
    CHECK(STDL_OpenRasters(2, 0, -1) == -1, "rasters opened over a split");
    CHECK(stdl_timerb_owner == STDL_TB_SPLIT, "the split lost Timer B");

    /* a frame: the handler left the lower colours, the prefix puts
     * the palette back and arms the count a line early */
    for (i = 0; i < 16; i++) {
        STDL_HWPAL[i] = (uint16_t)(0x700 + i);
    }
    vbl();
    for (i = 0, ok = 1; i < 16; i++) {
        ok &= STDL_HWPAL[i] == word(i);
    }
    CHECK(ok, "the palette not written back");
    CHECK(stdl_host_mfp[0x21] == 134 && stdl_host_mfp[0x1B] == 8,
          "Timer B not armed: data %u control %u",
          stdl_host_mfp[0x21], stdl_host_mfp[0x1B]);

    /* new lower colours: not taken until the VBL, then all of them,
     * the six set over the ten kept */
    memcpy(before, stdl_split_live, sizeof before);
    for (i = 0; i < 6; i++) {
        lo[i].r = 0xF0;
        lo[i].g = (uint8_t)(i * 32);
        lo[i].b = 0x10;
    }
    CHECK(STDL_SetSplitColours(lo, 4, 6) == 1, "colours refused");
    CHECK(memcmp(before, stdl_split_live, sizeof before) == 0,
          "the lower colours changed before the VBL");
    vbl();
    for (i = 0, ok = 1; i < 16; i++) {
        ok &= stdl_split_live[i] == (i >= 4 && i < 10
                                     ? STDL_HWColour(0xF0,
                                                     (uint8_t)((i - 4) * 32),
                                                     0x10)
                                     : before[i]);
    }
    CHECK(ok, "the lower colours not taken up as set");
    CHECK(STDL_SetSplitColours(lo, 14, 6) == 1, "a set past 15 refused");
    vbl();
    CHECK(stdl_split_live[15] == STDL_HWColour(0xF0, 32, 0x10),
          "a set past 15 not cut at 15");

    /* opened again: the line moves at the next VBL, not before (the
     * handler compares the count it was armed with), and the lower
     * colours stay; a bad line leaves it as it was */
    memcpy(before, stdl_split_live, sizeof before);
    CHECK(STDL_OpenSplit(120) == 0, "a move refused");
    CHECK(stdl_host_mfp[0x21] == 134, "moved before the VBL");
    vbl();
    CHECK(stdl_host_mfp[0x21] == 119, "not moved: armed at %u",
          stdl_host_mfp[0x21]);
    CHECK(memcmp(before, stdl_split_live, sizeof before) == 0,
          "a move lost the lower colours");
    CHECK(STDL_OpenSplit(0) == -1, "a move to line 0 accepted");
    vbl();
    CHECK(stdl_host_mfp[0x21] == 119 && stdl_timerb_owner == STDL_TB_SPLIT,
          "a refused move changed the split");

    /* the palette changed: staged, not written now, written by the
     * prefix, and remembered for every frame after */
    palette(5);
    stdl_palette_apply_hw();
    CHECK(STDL_HWPAL[3] != word(3), "the palette written at once");
    for (i = 0; i < 16; i++) {
        STDL_HWPAL[i] = 0;
    }
    vbl();
    for (i = 0, ok = 1; i < 16; i++) {
        ok &= STDL_HWPAL[i] == word(i) && stdl_pal_shown[i] == word(i);
    }
    CHECK(ok, "a staged change not written by the prefix");
    for (i = 0; i < 16; i++) {
        STDL_HWPAL[i] = 0;
    }
    vbl();
    CHECK(STDL_HWPAL[9] == word(9), "the palette not written again");

    /* close */
    for (i = 0; i < 16; i++) {
        STDL_HWPAL[i] = stdl_split_live[i];
    }
    STDL_CloseSplit();
    CHECK(stdl_host_vec_tb == 0x1111 && stdl_host_vec_tc == 0x2222
          && stdl_host_vec_vbl == 0x3333, "vectors not restored");
    CHECK((stdl_host_mfp[0x07] & 0x41) == 0x40
          && (stdl_host_mfp[0x13] & 0x41) == 0x40
          && stdl_host_mfp[0x1B] == 0, "MFP bits not restored");
    CHECK(stdl_timerb_owner == 0 && stdl_shutdown_split == NULL
          && !stdl_split_on, "owner, hook or switch left behind");
    CHECK(stdl_pal_apply_hook == NULL && slots() == 0,
          "staging left on");
    for (i = 0, ok = 1; i < 16; i++) {
        ok &= STDL_HWPAL[i] == word(i);
    }
    CHECK(ok, "the palette not put back over the lower colours");
    CHECK(STDL_SetSplitColours(lo, 0, 16) == 0, "colours set after close");

    /* a program's own staging stays on after a close */
    STDL_StagePalette(1);
    CHECK(STDL_OpenSplit(100) == 0, "refused: %s", STDL_GetError());
    STDL_CloseSplit();
    CHECK(stdl_pal_apply_hook != NULL && slots() == 1,
          "the program's staging turned off");
    STDL_StagePalette(0);
    CHECK(stdl_pal_apply_hook == NULL && slots() == 0, "staging stuck on");

    /* the terminate path's teardown */
    CHECK(STDL_OpenSplit(50) == 0, "refused: %s", STDL_GetError());
    vbl();
    CHECK(stdl_host_mfp[0x21] == 49, "armed at %u for line 50",
          stdl_host_mfp[0x21]);
    stdl_shutdown_split();
    CHECK(stdl_host_vec_tb == 0x1111 && stdl_host_vec_tc == 0x2222
          && stdl_host_vec_vbl == 0x3333 && stdl_timerb_owner == 0,
          "the terminate path left Timer B or a vector");
    stdl_pal_stage_off(STDL_PAL_STAGE_SPLIT);

    /* the VBL hooked by someone else after us, so the close cannot
     * unhook it: the prefix stays, switched off. They unhook back to
     * it and we reopen: hooking again would save our own prefix as
     * the vector to go on to */
    {
        uint32_t ours;

        STDL_OpenSplit(100);
        ours = stdl_host_vec_vbl;
        stdl_host_vec_vbl = 0x7777;     /* a later hook */
        STDL_CloseSplit();
        CHECK(stdl_host_vec_vbl == 0x7777, "unhooked under a later hook");
        CHECK(!stdl_split_on, "the prefix still on after the close");
        stdl_host_vec_vbl = ours;       /* it unhooks */
        STDL_OpenSplit(100);
        CHECK(stdl_split_old70 == 0x3333 && stdl_split_on,
              "prefix saved %lx, its own chain",
              (unsigned long)stdl_split_old70);
        STDL_CloseSplit();
        CHECK(stdl_host_vec_vbl == 0x3333, "the VBL not back to TOS's");
    }

    if (failures == 0) {
        printf("test_split: all passed\n");
    }
    return failures != 0;
}
