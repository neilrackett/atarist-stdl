# What STDL will not do, and why

STDL is incomplete on purpose. Anything that cannot be done cheaply
in planar is absent rather than emulated, so porters know when to
stop trying and redesign instead.

## Non-goals

| Omitted | Reason |
|---|---|
| Arbitrary bpp surfaces | 4 planes, and 8 on a TT or a Falcon when a program asks for the colour (`stdl_responsive.h`); 1bpp and 2bpp deferred |
| Per-pixel alpha / blending | no sane planar implementation; `SDL_SetAlpha` returns -1 |
| Blit-time colour remap | too expensive in planar; remap the surface once instead (below) |
| Runtime scaling / rotation | pre-render or redesign |
| `SDL_LockSurface` semantics | surfaces are always directly addressable |
| Threads, timers-as-threads | cooperative single-thread model; timer callbacks fire inside `SDL_Delay` |
| Arbitrary palette depth | ST 512-colour / STE 4096-colour, and 256 at a time on a TT or a Falcon with the colour |
| TrueType / SDL_ttf | bitmap fonts converted offline |
| Gamma / gamma ramps | `SDL_SetGamma*` return -1 |
| Chunky pixel access | there is no 8bpp buffer in the core; see docs/porting.md. The optional SDL2 add-on for a TT or a Falcon (docs/sdl2.md) is chunky by design, and apart from the core, as is the experimental SDL1 add-on on top of it (docs/sdl1.md), which runs an SDL 1.2 program's chunky drawing while it is being ported off it |
| General mixing streams as the default | a callback mixing in C is a port's own CPU, and at 6258Hz four channels of it ran an 8MHz STE out of time; use `STDL_PlaySample` for effects, `STDL_Voice` (or the SDL_mixer shim, which plays chunks on it) for anything mixed, and reach for `STDL_OpenAudio` only when a continuous arbitrary stream is genuinely needed |
| YUV overlays, OpenGL, CD-ROM | see section 8.2 of the design doc |

## Practical limits of v1

* `STDL_SetVideoMode` yields the 320x200x4 screen; requested
  width/height/bpp are accepted for source compatibility and
  ignored, unless a program has asked for a responsive option
  (`stdl_responsive.h`), when a bpp of 8 asks for the colour, a
  height over 200 for the tall screen and a width over 320 for the
  wide one (640x480 in 16 colours on a TT or a Falcon only; an ST has
  no such screen and gets its 320 pixels with the error set). On a monochrome monitor it fails (mono emulation is a
  post-v1 feature, see the design overview section 3.4). On a TT or
  a Falcon that screen is ST Low, the TT's line-doubled by its
  monitor, unless the program asks for more: `stdl_responsive.h`
  gives 256 colours there (8-plane surfaces), and a 320x240 screen on
  every machine or only where the display has the lines, each an
  option a program names.
* An 8-plane surface (`stdl_responsive.h`'s colour) refuses three
  things, each setting the error and drawing nothing:
  - **a blit, a sprite or a tile from it onto a 4-plane surface**: 4
    planes hold no colour above 15, and dropping the upper planes or
    putting each colour on its nearest would both change the picture.
    This one stays refused; the other way round, 4-plane data onto 8
    planes, draws in colours 0-15.
  - **patterned polygons**: `STDL_MakePattern`'s patterns are per-plane
    words for 4 planes, drawn by 68000 walkers of their own; the
    8-plane polygon fills in one colour.
  - **the cursor**, on any responsive screen: it saves what is under it
    and draws on the ST's own screen pages, which a responsive screen
    replaces.

  The last two are not built yet rather than impossible: neither was
  needed by the program the 8-plane path was built against, and every
  8-plane routine is code each program asking for the colour links, so
  each waits for a program that needs it. The blit flags
  (`STDL_BLIT_UNDER`, `STDL_BLIT_MARK`) and surfaces over a program's
  own 8-plane block (`STDL_CreateSurfaceFrom8Planes`) were added for a
  port whose layer keeps a priority plane in its mask: 1.5K. 8-plane
  tilesets followed, 1.5K, so that a bank's 256-colour art covers
  every kind of picture a bank holds.
* Borders and STE hardware scrolling need an ST, STE or Mega STE's
  video timing and are refused on a TT or a Falcon. Rasters run on a
  TT in ST Low, where each open counts a frame's Timer B events first,
  and are refused on a Falcon and on a TT's responsive screen; a split
  is refused on a TT and a Falcon. A Falcon's
  BLiTTER is not used (the 68030's data cache does not see its
  writes).
  `STDL_OpenInput` gives a program the events without the mode, on
  whatever screen it was started on or sets itself.
* Colour-key masks are snapshots: re-key after modifying pixels.
* A blit whose source and destination overlap (a surface onto itself,
  or onto another surface over the same memory) is right in every
  direction, through the BLiTTER and on 8 planes as well (since
  November 2026; before, only leftwards and upwards). What it costs
  depends on the direction (SCRLCOST, a 320x200 page):
  - leftwards and upwards, nothing but the test (0.2ms on an STE);
  - downwards, the rows run from the bottom: moved down a row with its
    strip, 23.8ms on a plain ST, 22.3 on an STE, 9.8 on a TT;
  - rightwards by whole groups, a `memmove` a row: 304x200 pixels
    moved right 16 with their column, 44.8ms on a plain ST or an STE
    (24.2 as one `memmove` of an unpadded page, which a program can do
    itself);
  - rightwards by anything else, through a 1K buffer on the stack a
    few rows at a time: moved right a pixel, 161ms on a plain ST, 77 on
    an STE, 45.6 on a TT. A keyed source, or rows wider than the
    buffer (2,048 pixels on 4 planes, 1,024 on 8), goes a column at a
    time, none wider than the move: the same pixel's move took 3.6s
    on a plain ST that way.
  A scroller moving right is cheaper copying its window from a ring or
  a second surface.
* `SDL_SetPalette(SDL_PHYSPAL)` clamps to the 16 hardware entries.
* The whole program runs in supervisor mode between `STDL_Init` and
  `STDL_Quit`/exit; keep that in mind if you spawn GEMDOS
  subprocesses (don't).
* While STDL owns the IKBD, BIOS console *input* is dead
  (`Cconin`, `Bconin`); console output still works.
* Timer callbacks only run inside `SDL_Delay`, `SDL_PollEvent` and
  the pump - a busy main loop that neither delays nor polls never
  fires timers. Use `STDL_GetTicks` directly for frame pacing.
* Audio is STE/Mega STE DMA only and cooperative: the ring refill
  (and the user callback) runs inside `STDL_PollEvent`,
  `STDL_PumpEvents` and `SDL_Delay`. `STDL_PollEvent` pumps once a VBL
  and serves the refill and the timers between, once a 200Hz tick, so
  a loop that polls once a frame is enough; keep it running at least
  every ~150ms while audio plays. Plain ST: `STDL_OpenAudio` fails cleanly - ship
  silent, as the design intends. Playback rates are the four DMA
  rates; other rates are nearest-neighbour resampled (convert
  offline with `stdlconv wav` for a bit-exact path).
  The ring device itself costs 2% of an 8MHz STE with a callback that
  does nothing, when the callback is in the hardware's own format -
  signed 8-bit at a DMA rate - and writes straight into the ring.
  Any other format is converted at every refill: 13% for unsigned
  8-bit mono at 12517Hz, 48% for a PC game's 16-bit stereo at 22050,
  which plays at 25033 in stereo. Whatever the callback does is on
  top, in the pump. Mixed sample sound
  belongs on `STDL_Voice` instead: a fixed-function four-voice
  mixer driven from the VBL, table-driven volume, no callback in
  the audio path (see stdl_voice.h), at 25% of an 8MHz STE with
  four voices busy at 6258Hz. A voice at volume 0 is moved on and not
  mixed, at about a seventh of a heard voice's cost. The SDL_mixer shim's chunks play on
  it, so they need no pump either. A game with no frame budget
  to spare wants `STDL_PlaySample` instead, which hands the DMA a
  buffer to read once and costs nothing per frame - at the price of
  being monophonic. Only one of the two may own the chip at a time;
  whichever is second fails cleanly.
* Music is interrupt-driven: the YM replay runs from a VBL queue
  slot (register updates cannot tolerate pump jitter). So are the
  borders, rasters and a split, on the MFP's timers, and the program's own
  `STDL_AddVBL` callbacks; everything else runs from the pump. It is three square-wave voices plus noise - MIDI
  converted with `stdlconv midi` gives each instrument one voice
  before any gets a chord (the bass, then melodic instruments, then
  pads, by General MIDI program) and plays percussion as short noise
  or falling-tone bursts over a free voice or the least important
  note; notes beyond three voices are dropped. A YM2151 log (VGM)
  converted with `stdlconv opm` keeps each FM channel's envelope and
  pitch but not its timbre: the eight channels become the three
  loudest parts, a unison or octave doubling counted once, the two
  most important on voices A and B and the third on C, where its
  drums (instruments that keep to one or two pitches, or are tuned
  inharmonically) sound as noise or falling tones - and where
  `STDL_PlaySfx` puts effects first. Chords keep one note. Streams replay at 50Hz and
  assume a 50Hz display (colour low resolution). There is no OGG or
  MP3 path, and sample-based music has no YM equivalent. STDL plays
  no SNDH or YM files either, only its own streams, so music reaches
  the YM2149 as MIDI (`stdlconv midi`: write or re-score it in any
  sequencer that saves a MIDI file, and expect a chiptune cover) or as
  a YM2151 log (`stdlconv opm`). With DMA sound (an STE or later) a
  four-channel ProTracker module plays as it is on the voices
  (`STDL_Module`), or a sample sequencer of a program's own on
  `STDL_Voice`.
* `STDL_Module` plays the 31-sample, four-channel formats ("M.K.",
  "M!K!", "FLT4", "4CHN"): not the 15-sample Soundtracker modules, nor
  six or eight channels, nor S3M, XM or IT. It has ProTracker's effects
  but panning (8xx, everything is mono), the Amiga's filter (E0x),
  glissando (E3x) and two that did nothing (E8x, EFx). A note is the
  first at or below its period, as ProTracker finds it, and an
  arpeggio that runs past B-3 stays there, where ProTracker reads on
  into the next finetune's periods. The tick is the
  voices' 50Hz, so a tempo other than 125 runs its ticks on that grid
  (two in one 50th, none in the next) rather than at its own spacing,
  and a sample plays its first 65,535 bytes at most. It needs all four
  voices and their tick: a sound effect over it (`STDL_SetVoice`, or
  `Mix_PlayChannel` with a channel named) silences one of its channels
  until the effect ends, and `Mix_PlayChannel(-1)` finds a channel free
  only where the tune leaves one silent.
* Effects share the three YM voices with music: a playing effect
  owns its voice (music skips it, then gets it back with its state
  restored). The speaker is always voice A; `STDL_PlaySfx` prefers
  voice C. More than three simultaneous effects steal voices.
* `STDL_Tone` plays the three most recently keyed of its sixteen
  slots (last-note priority); a displaced
  note returns when a voice frees. Tones override music on the
  voices they use, and effects override tones. Square waves only:
  no envelopes, no noise, no per-slot priority yet.
* `STDL_OplWrite` follows only the OPL2 note registers (F-number,
  block, key-on) and the carrier total level; timbre, rhythm mode
  and the noise generator are ignored, so drums are silent. Not with
  the OPL3 of MD/SideBlaster (formerly MD/Sidepad), which plays all of it,
  but only through the DMA, alone or mixed with the voices: its YM
  outputs are not used, as the YM stays STDL's. With `STDL_OpenAudio` or `STDL_PlaySample`
  holding the DMA, the cover plays. The FM music is heard about 0.2s
  after its writes; a game's effects are not delayed.
* The surface origin applies to blits and rect fills only; draw
  primitives (lines, circles, polygons, PutPixel) ignore it.
* All draw primitives maintain surface masks (fills, spans,
  `STDL_PutPixel`, and the line/circle shapes built on them), and
  all accept `STDL_TRANSPARENT`.
* `STDL_FillPolygon` takes `STDL_TRANSPARENT` for `STDL_DRAW_SET`
  (a hole in a masked surface); its `STDL_DRAW_XOR`, `STDL_DRAW_OR`
  and `STDL_DRAW_CLEAR` are plane operations and use bits 0-3 of the
  colour, like the XOR primitives below.
* `STDL_FillPolygonPattern` takes colours (via `STDL_MakePattern`)
  as bits 0-3 only - no `STDL_TRANSPARENT`: a pattern's own mask
  leaves pixels untouched instead, and every pixel it does draw is
  marked opaque on a masked surface. It has no XOR/OR/CLEAR form.
* The XOR primitives (`STDL_XorRect` and friends) are the one
  exception to `STDL_TRANSPARENT`: only bits 0-3 of the colour are
  used, colour 0 is a no-op, and the pixels they touch are marked
  opaque in a masked surface. They are always CPU paths - including
  the batched `STDL_XorVSpans` / `STDL_XorHSpans`. The BLiTTER is
  deliberately not used for them: the spans worth XORing are one or
  two words wide, an order of magnitude below the measured
  fill/blit break-even, so the register setup alone would cost more
  than the whole span, and staying on the CPU keeps BLITCHK's
  "both paths byte-identical" invariant covering every accelerated
  path.
* The batched span calls (`STDL_HSpans`, `STDL_VSpans`,
  `STDL_XorHSpans`, `STDL_XorVSpans`) take spans in `int16_t`
  coordinates, skip entries with `len <= 0` (a negative length is
  not a reversed span), and read the list only. They are a
  call-overhead optimisation, not a different renderer: for a
  handful of long spans they are worth nothing.
* `STDL_Points` (and `STDL_PointsC`, the colour-per-point form) is
  the same idea one step further down: a span list still charges a
  one-pixel entry for a length clamp, two edge masks and a straddle
  test, which measured about a third of the cost of a particle on a
  plain ST. Use them for particle fields and starfields; they are
  defined to equal `STDL_PutPixel` per entry, so they are a drop-in
  for that loop and nothing more. They do not make per-pixel
  rendering viable - measured on a plain ST, 250 points cost 11ms to
  draw one colour, 13.5ms with a colour each and 9ms to erase, so a
  few hundred particles is still most of an 8MHz frame. The
  unmasked, unclipped, long-aligned case has a dedicated loop that
  merges two bitplanes per long; a masked destination or a clip
  origin away from (0,0) falls back to the general path, which is
  roughly twice as slow per point.
* Hardware scrolling (`STDL_SetScrollWindow` / `STDL_SetScrollOrigin`)
  is STE and Mega STE only: the plain ST has no LINEWIDTH or HSCROLL
  register and a 256-byte base granularity. The calls fail cleanly
  there, and a port scrolls by copying (`docs/porting.md`, "Scrolling
  without the STE's registers", has what it costs). The buffer stride is
  a multiple of 8 from 160 to 670 bytes (LINEWIDTH is a byte of
  words), fine scrolling needs a stride of at least 168, and the
  base is word aligned. A request is on screen at the next VBL,
  however late in the frame it was made (a frame later only if the
  VBL interrupt itself is held off into the picture; a long VBL
  callback cannot delay it). Hardware scrolling
  and an open overscan border both program the video base and do not
  arbitrate, so a program uses one or the other; `STDL_Flip` now
  composes with either, because the module that owns the base at the
  time performs the flip.
* The software cursor's save-under is a snapshot: hide the cursor
  before drawing beneath it, and prefer sprites for pointers in
  games that redraw every frame. Cursors are at most 32x32 with
  width a multiple of 8; "inverted" cursor pixels render black.
* SDL joystick support is the IKBD's two ports and an Xpad
  provider's pads. A program has one joystick, the joystick port
  (with pad 0), until it asks for more with `STDL_SetNumJoysticks`:
  two make the mouse port joystick 1 and turn the mouse off until it
  goes back to one, so a game cannot have a second stick and the
  mouse at once; more are pads, only where a provider has the slots -
  up to four joysticks with the pads merged into the ports' (the
  default), up to six with them apart (`STDL_UseJoystickMerge`). A stick in a port is two digital axes and
  one button; analogue values and hats come only from a pad, and
  there are no balls. Joystick key emulation is joystick 0's alone.
  The STE's and the Falcon's enhanced joystick ports (Jaguar pads)
  are not read.
* `STDL_DrawText` fonts are limited to 16-pixel-wide cells.
* Tiles blit at group-aligned x only (`x & ~15`); use sprites for
  free positioning.
* `STDL_SetPlaneBudget(N)` trades colours for speed: promise never
  to draw an index `>= 2^N` and every primitive (including the
  BLiTTER passes) stops maintaining the higher planes, moving `N/4`
  of the memory. It is a whole-program mode, not a per-surface or
  per-region one - set it once, next to `STDL_SetVideoMode`. It is
  global on purpose: a per-surface budget would put an extra load
  in every inner loop and cost more than it saved. Lowering it
  zeroes the high planes of the screen pages; surfaces the program
  already filled with out-of-budget colours are *not* rescanned and
  will render wrong until re-created. Colour indices above the
  budget are truncated, not rejected.
* There is **no blit-time colour remap**, and that is a measurement,
  not an oversight. A pixel's index lives one bit per bitplane, so
  applying a 16-entry map while blitting means, per 16-pixel group,
  intersecting the four plane words into a mask for each source
  colour and OR-ing the survivors into the output planes: 40-60
  register operations against the five a plain masked sprite blit
  costs, in the hottest loop most ports have. Recolour once instead -
  `STDL_RemapSurface` before `STDL_SpriteFromSurface` - and every
  variant then draws through the ordinary aligned and pre-shifted
  paths at full speed. The cost is one copy of the artwork per
  colour scheme, which is small: Sopwith's nine factions over its
  whole symbol set measured 5,632 bytes.
* `STDL_AddVBL` is the only interrupt STDL hands out, and it is a
  raw one: the callback runs at level 4 in supervisor mode from
  TOS's VBL dispatcher, and may not call GEMDOS/BIOS/XBIOS, allocate,
  draw, or touch the YM2149 while STDL_Music / STDL_Sfx /
  STDL_Speaker own it. Everything with any slack in its timing -
  audio refill, compat timers, the cursor - stays on the cooperative
  pump by design. See `include/stdl/stdl_vbl.h` for the full
  contract.
* Large fills and blits are BLiTTER-accelerated when the hardware
  has one (Mega ST/STE/Mega STE, detected at init), unaligned blits
  included - the BLiTTER shifts them itself; small ones stay on the
  CPU, where they are faster. Correctness never depends on it,
  `STDL_UseBlitter(0)` forces the CPU paths, and BLITCHK.TOS proves
  both paths byte-identical on target. The BLiTTER reads only ST
  RAM: on a machine with alt-RAM, a surface allocated there takes
  the CPU paths. Sprites go to the BLiTTER too, shifted by the chip
  (aligned ones only from 32 rows, under which the CPU is faster),
  so pre-shifting pays mainly on a plain ST, where pre-shifted sprites
  remain the designed answer for free positioning. Except onto the
  screen of a single-buffered program: the chip draws a keyed blit or
  a sprite in several whole-rectangle passes, and on the page being
  displayed the beam shows the state between them, so keyed blits and
  sprites there stay on the CPU. Double-buffer (`STDL_DOUBLEBUF`) to
  have the BLiTTER draw them. An unmasked copy onto whole groups of
  that screen does go to the chip, in one pass of every plane's words
  so each row is old or new, and shifted through a bounce buffer
  first (8K of ST RAM, taken when first wanted): a 208x160 window
  8 pixels off its groups is 20.0ms on an STE and 10.9 on a Mega STE,
  where the CPU took 72.0 and 44.1.
