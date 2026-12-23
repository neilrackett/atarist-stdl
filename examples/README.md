# STDL examples

`make` builds these into `dist/` with the assets they load, and each
release ships them as `stdl-examples.zip` on the
[release page](https://github.com/neilrackett/atarist-stdl/releases/tag/latest).
They all run under EmuTOS or TOS in Hatari; `dist/` doubles as its
GEMDOS drive:

```
hatari --machine ste dist/TSPRITE.TOS
```

Each source file's header comment says what it shows and which keys it
takes. The examples are dedicated to the public domain (CC0,
[LICENSE](LICENSE)), so take whatever is useful as a starting point.

## Starting a new game

| Program     | Source      | Exercises                                                                  |
| ----------- | ----------- | -------------------------------------------------------------------------- |
| STARTER.TOS | `starter.c` | the shape of a game to copy: one screen of platforms, the art from a bank, a background put back under the sprite by `STDL_Dirty`, three pages, a fixed 50Hz step, joystick or keys, YM music and effects. 50 frames a second on a plain ST in Hatari |

Its art is three indexed PNGs in `art/` sharing one 16-colour palette,
and its music `assets/DEMO.MID`. `make starter-art`, run on the host
(the bank needs Python 3 with Pillow), makes `assets/STARTER.BNK` and
`assets/DEMO.STM` from them with `stdlconv`: the Makefile's rule is the
pipeline to copy into a game's own Makefile. The results are tracked, so
`make` alone never needs Python.

## Ported from SDL 1.2's tests

| Program      | Source            | Exercises                                                                        |
| ------------ | ----------------- | -------------------------------------------------------------------------------- |
| TBITMAP.TOS  | `testbitmap.c`    | 1bpp expansion, band fills, mouse events                                         |
| GRAYWIN.TOS  | `graywin.c`       | fills, clipping, palette                                                         |
| TESTWIN.TOS  | `testwin.c`       | BMP loading, surface blits, palette fades                                        |
| TSPRITE.TOS  | `testsprite.c`    | colour-keyed sprite blits, dirty rects, FPS                                      |
| TSPRITEW.TOS | `testsprite.c`    | the same at SDL's own 640x480 on the SDL 1.2 shim: 640x480 in 16 colours on a TT or a Falcon (`STDL_RESPONSIVE_WIDE`), 320x200 on an ST |
| TPALETTE.TOS | `testpalette.c`   | palette animation on a 16-entry budget; `-stage` lands each change in the blank  |
| CHECKKEY.TOS | `checkkeys.c`     | raw IKBD keyboard, no video mode: key-ups, modifiers, unicode                    |
| TTIMER.TOS   | `testtimer.c`     | 200Hz timing, cooperative timers                                                 |
| TBLITSPD.TOS | `testblitspeed.c` | blit throughput baseline                                                         |
| TVIDINFO.TOS | `testvidinfo.c`   | capability report + fill/blit/flip benchmarks                                    |
| TKEYS.TOS    | `testkeys.c`      | keysym name table dump                                                           |
| TJOY.TOS     | `testjoystick.c`  | joystick port 1 as SDL joystick 0; 6 axes/13 buttons when an Xpad pad is present, shoulders rumble; keys 1-6 ask for that many joysticks (`STDL_SetNumJoysticks`: 2 is the mouse port as stick 1, more are Xpad pads), M merges or parts the pads (`STDL_UseJoystickMerge`: apart, pads 0-3 are sticks 2-5), each stick drawn in its own colour |
| LOOPWAVE.TOS | `loopwave.c`      | STE/Mega STE DMA sample playback (STDL_Audio)                                    |
| TCURSOR.TOS  | `testcursor.c`    | software mouse cursor with save-under                                            |
| PLAYMUS.TOS  | `playmus.c`       | YM music (stdlconv midi -> STDL_Music) + sample chunks via the SDL_mixer shim    |

## STDL's own

| Program      | Source        | Exercises                                                                        |
| ------------ | ------------- | -------------------------------------------------------------------------------- |
| JOYBOXES.TOS | `joyboxes.c`  | two joysticks, two boxes: `STDL_SetNumJoysticks(2)` makes the mouse port joystick 1, `STDL_GetJoystickState(0)` and `(1)` move a box each, fire lights it; the mouse comes back at exit |
| CHUNKY.TOS   | `chunky.c`    | engine-porting APIs: chunky sprites through a colour map, a borrowed playfield, priority masks, four-voice music |
| MULDIV.TOS   | `muldiv.c`    | linked with `STDL_ARITH020` (`arith020.mk`): ordinary 32-bit `x * fov / z`, one `muls.l` and `divs.l` on a TT or a Falcon, libgcc's on an ST; prints points projected a second both ways. In Hatari over twice as many on a TT or a Falcon, 3% fewer on an STE |
| SFXDEMO.TOS  | `sfxdemo.c`   | Degas splash, YM effects stealing/restoring music voices, joystick key emulation |
| TONEDEMO.TOS | `tonedemo.c`  | live notes on the three YM voices: a fourth note displacing and returning        |
| OPLDEMO.TOS  | `opldemo.c`   | an OPL2 register stream (the IMF games' music format) replayed as YM notes, or as FM on the OPL3 of MD/SideBlaster (formerly MD/Sidepad), mixed with a hi-hat sample on the voices |
| MUSICVU.TOS  | `musicvu.c`   | YM music from memory: VU meter from the stream's registers, position, seeking; on a TT, T switches its internal speaker (`STDL_UseTTSpeaker`) |
| POLYDEMO.TOS | `polydemo.c`  | convex polygons XORed into single planes, a glenz look; T: triple buffering      |
| PATDEMO.TOS  | `patdemo.c`   | pattern-filled polygons: Bayer dither shading, a screen door, sub-pixel motion   |
| HWSCROLL.TOS | `hwscroll.c`  | STE hardware scrolling: a 512x320 field scrolled to the pixel, nothing copied    |
| OVERSCAN.TOS | `overscan.c`  | border overscan: T top (228), B bottom (245), both combine (273), SPACE closes   |
| OVHOST.TOS   | `ovhost.c`    | both borders in a program that owns the machine: its own VBL, three pages, no libstdl.a |
| RASTERS.TOS  | `rasters.c`   | Timer B rasters: copper bars in colour 0 edge to edge, a gradient in colour 15   |
| SPLIT.TOS    | `split.c`     | a split: a sky in the palette's 16 colours and a panel below it in 16 of its own (`STDL_OpenSplit`), its highlight pulsing (`STDL_SetSplitColours`); Up and Down move the line |
| RESPDEMO.TOS | `respdemo.c`  | one binary, each machine's best screen: 256 colours and 240 rows on a TT or Falcon |
| WIDEDEMO.TOS | `widedemo.c`  | 640x480 in 16 colours on a TT or a Falcon (`STDL_RESPONSIVE_WIDE`), 24 balls over a background a page restores where they were; an ST's 320x200 elsewhere |
| FXDEMO.TOS   | `fxdemo.c`    | bobs with dithered shadows that flash as they bounce (`STDL_BlitSpriteShape`), put back a page at a time in one call (`STDL_BlitRects`), and a proportional outlined font from a bank (`STDL_FontEx`, `stdlconv` font `prop` and `outline=`); `make fxdemo-art` remakes its bank |
| MIXAHEAD.TOS | `mixahead.c`  | four channels of a sample mixed into a looping buffer of ST RAM just ahead of the DMA (`STDL_PlaySampleLoop`, `STDL_SamplePosition`): Space starts one, heard 41ms later at most, where the ring device holds a sound back up to a half of its ring. Needs DMA sound |
| MODDEMO.TOS  | `moddemo.c`   | a ProTracker module on the four voices (`STDL_Module`): `TUNE.MOD` if it is there, or else a tune written into memory as a module's bytes, with its own samples; Space plays a sound effect over it, P pauses, + and - set the volume, left and right the tempo, and it prints what the playing takes of the CPU. Needs DMA sound |
| SDL2DEMO.TOS | `sdl2demo.c`  | (`make sdl2`) the SDL2 add-on on a TT or a Falcon: INDEX8 textures, palette cycling, copying what changed (the background in pixel pairs, `STDL_SDL2_RenderCopyPairs`), a box made in a surface and moved by the keys, a pad or the mouse (relative motion), with a tone. `make sdl2st` builds it for every machine against the add-on's experimental 68000 build, not shipped: SDL2ST.TOS, SDL2ST16.TOS, which gives an ST 16 colours of its own (`STDL_SDL2_SetSTColours`, S to switch) and writes a panel of its own planes into the pages (`STDL_SDL2_SetOwnBox`), and SDL2WIDE.TOS, a 640x480 window: 640x480 in 16 colours on a TT or a Falcon |
| SDL2C2P.TOS  | `sdl2c2p.c`   | (`make sdl2`) a program's own chunky screen converted by the SDL2 add-on's conversion alone (`SDL_stdl_c2p.h`), no SDL and no renderer: a 68000 program on STDL's 256-colour screen, its picture drawn at half the width, P switching between `STDL_SDL2_ConvertBox` and `STDL_SDL2_ConvertBoxPairs`, the conversion's time on a bar. Needs a TT or a Falcon |

## The SDL1 add-on's (experimental, `make sdl1`, not shipped)

SDL 1.2's own tests, unchanged, running through the SDL1 add-on
([docs/sdl1.md](../docs/sdl1.md)): the sources are in
`addons/sdl1/examples/`.

| Program      | Source                              | Exercises                                                        |
| ------------ | ----------------------------------- | ---------------------------------------------------------------- |
| S1SPRITE.TOS | SDL's `testsprite.c`                | an unported program's blits, colour key, `SDL_DisplayFormat` and BMP, in SDL 1.2's 8-bit picture on every machine |
| S1GRAY.TOS   | SDL's `graywin.c`                   | writes to the screen surface's own pixels, which a planar port cannot keep |
| S1SPRW.TOS, S1GRAYW.TOS | SDL's `testsprite.c`, `graywin.c` | the same two at their own 640x480: on a TT or a Falcon STDL's 640x480 in 16 colours, through the SDL2 add-on's experimental build |
| S1PORTED.TOS | `testsprite.c` here (TSPRITE's)     | the planar port's source built on the add-on with `STDL_SDL1_STRICT`: one source, both front ends |

## Checks

| Program     | Source      | Exercises                                                                  |
| ----------- | ----------- | -------------------------------------------------------------------------- |
| BLITCHK.TOS | `blitchk.c` | BLiTTER vs CPU byte-identical verification at three plane budgets + timing |
| VBLCHK.TOS  | `vblchk.c`  | 50Hz VBL callbacks, then an abnormal exit - the desktop coming back is the pass |

## Adding one

An example added to the Makefile's `EXAMPLES` list is built by `make`
and ships on the release page; add its row here too. `chunky.c` is the
shape to copy: small, the intended usage rather than every parameter,
and a comment saying why the pattern is the right one. An example whose
assets are made from sources gets a host-only rule like `starter-art`,
with the results tracked in `assets/`. An example that runs to its end
by itself, rather than until a key or Escape, calls `hold_on_exit(NULL)`
(`hold.h`) first thing in `main`: on a real machine it would otherwise
drop back to the desktop and take what it printed with it.
