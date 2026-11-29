#!/usr/bin/env python3
# STDL - Planar Display Library for Atari ST
# Copyright (C) 2026 Neil Rackett
# SPDX-License-Identifier: LGPL-2.1-or-later
"""
stdlconv - host-side asset converter for STDL.

Subcommands:

  bmp16 IN OUT [--colors N] [--st-palette] [--keycolor RRGGBB]
      Quantise any image Pillow can read to an indexed 4bpp BMP
      (loadable by STDL_LoadBMP on the ST). --st-palette snaps
      colours to the ST's 3-bit grid; --keycolor keeps that exact
      colour at index 15, excluded from quantisation.

  bmp8 IN [IN...] [-o DIR] [--colors N] [--tt] [--key RRGGBB[=N]]
       [--zero RRGGBB] [--border X] [--dither] [--pal FILE]
      Images Pillow can read to uncompressed 8-bit BMPs, DIR/STEM.BMP,
      for the SDL2 add-on's SDL_LoadBMP on a TT or a Falcon. They all
      share ONE palette of up to N colours (256), quantised together,
      since the screen has one: the art's own colours when they fit,
      else a median cut over every image at once. Art already indexed
      through one palette keeps its indices, unless an option below
      needs entries of its own. Every BMP carries the whole palette.
        --tt        snap the palette to a TT's 4 bits a channel (n * 17,
                    rounded, which its registers show as written). A
                    Falcon keeps 6 bits and shows each of those 16
                    levels within 2.4 of 255. Without --tt a TT shows a
                    channel's top 4 bits, up to 15 of 255 darker than
                    the file says, and a Falcon its top 6.
        --key       pixels of exactly this colour, and transparent ones,
                    as index N (default N-1), which no other colour
                    takes: the colour key for SDL_SetColorKey
        --zero      index 0 this colour, otherwise one like the rest.
                    Register 0 is also the border round a TT's or a
                    Falcon's picture, so 000000 makes it black
        --border    index X (a multiple of 16) left unused and black,
                    for art whose colour 0 is not black: the add-on's
                    STDL_SDL2_SetBorderIndex(renderer, X)
        --dither    Floyd-Steinberg onto the palette (default none)
        --pal       the palette alone too, 4 bytes an entry (r, g, b,
                    255), to read into SDL_Color[] for
                    SDL_SetPaletteColors

  pi1 IN OUT
      Convert an image to a Degas PI1 (320x200, 16 colours) for
      STDL_LoadDegas / STDL_ShowDegas.

  embed IN OUT.c [--name SYMBOL]
      Embed any file as a C array (linked-in splashes etc.).

  wav IN OUT [--rate HZ]
      Decode a WAV (PCM or mono MS ADPCM) to unsigned 8-bit mono at
      an exact STE DMA rate for STDL_LoadWAV.

  midi IN OUT [--loop FRAME]
      Render a General MIDI file (SMF) to a YM2149 register stream
      (STM) for STDL_Music: one voice per instrument before chords,
      going by its program (bass, melody, then pads), envelopes and
      vibrato, and drums as noise or falling-tone bursts.

  opm IN OUT [-v]
      Reduce a YM2151 (OPM) VGM or VGZ log to a YM2149 register
      stream (STM) for STDL_Music: each FM channel's loudness from
      its envelopes and its pitch from its key code and operator
      multiples, the loudest parts on the three voices (the two most
      important on A and B, the third on C), and instruments that
      keep to one or two pitches, or are tuned inharmonically, as
      noise or falling-tone drums on C. The VGM's loop is the
      stream's. -v lists the instruments taken for drums.

  bank OUT SPEC [SPEC...]
      Build an STDL asset bank. Each SPEC is one chunk:
        surface:ID:FILE[:key=N]
        sprite:ID:FILE:framew=N[:key=N]
        tileset:ID:FILE:tile=WxH[:key=N]
        palette:ID:FILE            (palette taken from image)
        font:ID:FILE:cell=WxH[:first=N][:last=N][:prop][:outline=COL]
             [:prop[:gap=N][:space=N]][:outline=COL]
      Images must already be <= 16 colours (use bmp16 first).
      A font's prop makes it proportional: each glyph's advance is its
      ink's (and outline's) width and gap pixels (1), an inkless one's
      space (half the cell); outline=COL adds a layer one pixel round
      each glyph's ink, drawn under it in colour COL (the cell must
      leave it room).
      Pre-shifting happens on the ST at load (STDL_PRESHIFT).

      A TT's or a Falcon's 256 colours (STDL_RESPONSIVE_BANKS): a
      surface, sprite, tileset or palette SPEC may take, from art of up
      to 256 colours (docs/format.md section 6):
        :depth=8    the 8-plane chunk and palette as they are; the
                    ST's of the same ID from the same art with
                    :map=PAL, every colour on the nearest of PAL's 16
                    (an image), the key keeping a colour of its own
        :depth=hi   planes 4-7 alone, of art made of 16 families of 16
                    (index = shade << 4 | ST colour); the ST's chunk of
                    the same ID is :low, the art's low nibbles and its
                    palette's first 16, keyed on an ST colour
      An ST loads only its own chunks.

Everything in a bank is big-endian, matching the 68000.
"""

import argparse
import gzip
import math
import os
import struct
import sys
from collections import Counter

try:
    # only the image subcommands (bmp16, bmp8, pi1, bank) need Pillow;
    # wav, midi, opm and embed run on the standard library alone
    from PIL import Image
except ImportError:
    Image = None

# ------------------------------------------------------------------
# audio

STE_RATES = (6258, 12517, 25033, 50066)

MSADPCM_COEFS = ((256, 0), (512, -256), (0, 0), (192, 64),
                 (240, 0), (460, -208), (392, -232))
MSADPCM_ADAPT = (230, 230, 230, 230, 307, 409, 512, 614,
                 768, 614, 512, 409, 307, 230, 230, 230)


def clamp16(v):
    return -32768 if v < -32768 else (32767 if v > 32767 else v)


def msadpcm_decode_mono(data, block_align):
    """Decode mono MS ADPCM blocks to a list of 16-bit samples."""
    out = []
    for boff in range(0, len(data) - 6, block_align):
        block = data[boff : boff + block_align]
        if len(block) < 7:
            break
        pred = block[0]
        if pred > 6:
            pred = 6
        c1, c2 = MSADPCM_COEFS[pred]
        delta, s1, s2 = struct.unpack("<hhh", block[1:7])
        out.append(s2)
        out.append(s1)
        for byte in block[7:]:
            for nib in (byte >> 4, byte & 0x0F):
                signed = nib - 16 if nib >= 8 else nib
                predicted = (s1 * c1 + s2 * c2) >> 8
                sample = clamp16(predicted + signed * delta)
                out.append(sample)
                s2, s1 = s1, sample
                delta = max(16, (MSADPCM_ADAPT[nib] * delta) >> 8)
    return out


def load_wav_samples(path):
    """Read a WAV (PCM 8/16-bit or mono MS ADPCM) as mono 16-bit."""
    d = open(path, "rb").read()
    if d[:4] != b"RIFF" or d[8:12] != b"WAVE":
        die(path + " is not a WAV file")
    fmt = None
    data = None
    i = 12
    while i < len(d) - 8:
        cid = d[i : i + 4]
        sz = struct.unpack("<I", d[i + 4 : i + 8])[0]
        body = d[i + 8 : i + 8 + sz]
        if cid == b"fmt ":
            fmt = struct.unpack("<HHIIHH", body[:16])
        elif cid == b"data":
            data = body
        i += 8 + sz + (sz & 1)
    if fmt is None or data is None:
        die(path + ": missing fmt/data chunk")
    wformat, channels, rate, _bps, align, bits = fmt

    if wformat == 2:
        if channels != 1:
            die("MS ADPCM: only mono supported")
        samples = msadpcm_decode_mono(data, align)
    elif wformat == 1 and bits == 8:
        samples = [(b - 128) << 8 for b in data]
    elif wformat == 1 and bits == 16:
        samples = list(struct.unpack("<%dh" % (len(data) // 2), data))
    else:
        die("unsupported WAV format %d/%d-bit" % (wformat, bits))

    if channels == 2:
        samples = [(samples[j] + samples[j + 1]) // 2
                   for j in range(0, len(samples) - 1, 2)]
    return rate, samples


def cmd_wav(args):
    rate, samples = load_wav_samples(args.input)
    out_rate = args.rate
    if out_rate not in STE_RATES:
        die("rate must be one of %s (STE DMA rates)"
            % ", ".join(map(str, STE_RATES)))
    n_out = int(len(samples) * out_rate / rate)
    out = bytearray()
    for j in range(n_out):
        s = samples[(j * rate) // out_rate]
        out.append(((s >> 8) + 128) & 0xFF)      # unsigned 8-bit
    if len(out) & 1:                             # DMA wants even counts
        out.append(128)
    with open(args.output, "wb") as f:
        datalen = len(out)
        f.write(b"RIFF" + struct.pack("<I", 36 + datalen) + b"WAVE")
        f.write(b"fmt " + struct.pack("<IHHIIHH", 16, 1, 1, out_rate,
                                      out_rate, 1, 8))
        f.write(b"data" + struct.pack("<I", datalen))
        f.write(out)
    print("wrote %s (%d Hz u8 mono, %d samples, %.1fs)"
          % (args.output, out_rate, datalen, datalen / out_rate))

CHUNK_PALETTE = 1
CHUNK_SURFACE = 2
CHUNK_SPRITE = 3
CHUNK_TILESET = 4
CHUNK_FONT = 5
# an 8-plane screen's own (stdl_responsive.h, STDL_RESPONSIVE_BANKS)
CHUNK_SURFACE8 = 6
CHUNK_SPRITE8 = 7
CHUNK_PALETTE8 = 8
CHUNK_TILESET8 = 9
# a surface8's form byte: its own art, keyed or not, or planes 4-7 over
# the 4-plane chunk of the same id
FORM_OWN, FORM_KEYED, FORM_OVER = 0, 1, 2


def die(msg):
    sys.exit("stdlconv: " + msg)


def need_pillow():
    if Image is None:
        die("this subcommand needs Pillow (pip install pillow)")


def load_indexed(path, max_colors=16):
    """Load an image as (width, height, index-array, palette[(r,g,b)])."""
    need_pillow()
    img = Image.open(path)
    if img.mode != "P":
        img = img.convert("RGB").quantize(colors=max_colors)
    pal = img.getpalette()[: 256 * 3]
    px = list(img.getdata())
    used = max(px) + 1
    if used > max_colors:
        die("%s uses %d colours (max %d); run bmp16 first"
            % (path, used, max_colors))
    palette = [tuple(pal[i * 3 : i * 3 + 3]) for i in range(used)]
    return img.width, img.height, px, palette


def to_planar(w, h, px, planes=4, shift=0):
    """Convert an index array to interleaved planar rows: `planes`
    words a group (4, the ST's; 8, a TT's or a Falcon's 256 colours),
    plane p from bit shift + p of each index (shift 4: planes 4-7)."""
    groups = (w + 15) // 16
    gbytes = planes * 2
    out = bytearray(groups * gbytes * h)
    for y in range(h):
        base = y * groups * gbytes
        for g in range(groups):
            words = [0] * planes
            for b in range(16):
                x = g * 16 + b
                if x >= w:
                    continue
                v = px[y * w + x] >> shift
                bit = 0x8000 >> b
                for p in range(planes):
                    if v & (1 << p):
                        words[p] |= bit
            for p in range(planes):
                struct.pack_into(">H", out, base + g * gbytes + p * 2,
                                 words[p])
    return bytes(out)


def snap_st(c):
    """Snap an 8-bit channel to the ST's 3-bit grid."""
    return (c >> 5) * 255 // 7


def cmd_bmp16(args):
    need_pillow()
    img = Image.open(args.input).convert("RGB")
    keyrgb = None
    if args.keycolor:
        keyrgb = parse_rgb(args.keycolor)

    if keyrgb is None:
        q = img.quantize(colors=args.colors)
        if args.st_palette:
            pal = q.getpalette()[: args.colors * 3]
            pal = [snap_st(c) for c in pal]
            q.putpalette(pal + [0] * (768 - len(pal)))
        write_bmp4(args.output, q)
    else:
        # reserve index 15 for the exact key colour so colour-keyed
        # blits survive quantisation; key pixels are excluded from
        # the quantiser so no palette slot is wasted on (or left
        # near) the key colour
        ncol = min(args.colors, 15)
        data = list(img.getdata())
        keymask = [1 if p == keyrgb else 0 for p in data]
        opaque = [p for p, m in zip(data, keymask) if not m]
        filler = (Counter(opaque).most_common(1)[0][0] if opaque
                  else (0, 0, 0))
        cleaned = Image.new("RGB", img.size)
        cleaned.putdata([filler if m else p
                         for p, m in zip(data, keymask)])
        q = cleaned.quantize(colors=ncol)
        pal = q.getpalette()[: ncol * 3]
        if args.st_palette:
            pal = [snap_st(c) for c in pal]
        px = list(q.getdata())
        for i, m in enumerate(keymask):
            if m:
                px[i] = 15
        out = Image.new("P", img.size)
        out.putdata(px)
        # pad the palette so the key colour sits exactly at index 15
        pal = pal + [0] * (45 - len(pal))
        out.putpalette(pal + list(keyrgb) + [0] * 720)
        write_bmp4(args.output, out)
    print("wrote %s (%dx%d)" % (args.output, img.width, img.height))


def write_bmp(path, w, h, bits, data, palette, important):
    """An uncompressed BMP, bottom-up, BITMAPINFOHEADER: `data` its
    rows already packed and padded, `palette` (r, g, b) entries, whose
    length is the file's colour count."""
    off = 14 + 40 + 4 * len(palette)
    with open(path, "wb") as f:
        f.write(b"BM" + struct.pack("<IHHI", off + len(data), 0, 0, off))
        f.write(struct.pack("<IiiHHIIiiII", 40, w, h, 1, bits, 0, len(data),
                            2835, 2835, len(palette), important))
        for r, g, b in palette:
            f.write(bytes((b, g, r, 0)))
        f.write(data)


def write_bmp4(path, img):
    """Write a P-mode image (<=16 colours) as an uncompressed 4bpp BMP."""
    w, h = img.width, img.height
    px = list(img.getdata())
    if max(px) > 15:
        die("more than 16 colours after quantise?")
    pal = img.getpalette()[: 16 * 3]
    pal += [0] * (48 - len(pal))
    rowbytes = (w * 4 + 31) // 32 * 4
    data = bytearray()
    for y in range(h - 1, -1, -1):
        row = bytearray(rowbytes)
        for x in range(w):
            v = px[y * w + x] & 15
            if x % 2 == 0:
                row[x // 2] |= v << 4
            else:
                row[x // 2] |= v
        data += row
    write_bmp(path, w, h, 4, data,
              [tuple(pal[i * 3 : i * 3 + 3]) for i in range(16)], 16)


# ------------------------------------------------------------------
# 8-bit BMPs for the SDL2 add-on (addons/sdl2, SDL_LoadBMP): a TT's or
# a Falcon's one palette of 256, shared by every image converted
# together


def parse_rgb(text):
    """RRGGBB (or #RRGGBB) as an (r, g, b) tuple."""
    t = text.lstrip("#")
    try:
        if len(t) == 6:
            return tuple(int(t[i : i + 2], 16) for i in (0, 2, 4))
    except ValueError:
        pass
    die("not a colour (RRGGBB): " + text)


def snap_tt(c):
    """An 8-bit channel on a TT's 4-bit grid, rounded: n * 17, whose
    top 4 bits (all a TT's register keeps) are n, so the TT shows it
    as written. A Falcon keeps 6 bits and shows n * 17 within 2.4."""
    return (c * 15 + 127) // 255 * 17


def write_bmp8(path, w, h, px, palette):
    """An uncompressed 8-bit BMP of `px`, one index a pixel."""
    pad = bytes(((w + 3) & ~3) - w)
    data = bytearray()
    for y in range(h - 1, -1, -1):
        data += bytes(px[y * w : (y + 1) * w]) + pad
    write_bmp(path, w, h, 8, data, palette, 0)


def bmp8_name(outdir, path):
    """DIR/STEM.BMP, upper case as TOS keeps names; a stem past 8
    characters is said, since TOS cuts it."""
    stem = os.path.splitext(os.path.basename(path))[0].upper()
    if len(stem) > 8 or not stem:
        print("stdlconv: %s.BMP is not an 8.3 name; TOS will cut it"
              % stem, file=sys.stderr)
    return os.path.join(outdir, stem + ".BMP")


def cmd_bmp8(args):
    need_pillow()
    ncol = args.colors
    if not 2 <= ncol <= 256:
        die("--colors is 2-256")
    snap = ((lambda c: tuple(snap_tt(v) for v in c)) if args.tt
            else (lambda c: tuple(c)))
    names = [bmp8_name(args.out_dir, p) for p in args.input]
    if len(set(names)) < len(names):
        die("two inputs would both be written as one STEM.BMP")
    os.makedirs(args.out_dir, exist_ok=True)
    imgs = [Image.open(p) for p in args.input]

    # entries no quantiser chooses: index 0's colour, the key's (which
    # nothing else maps to) and the border index (unused, black)
    fixed = {}
    keyidx = keyrgb = border = None

    def reserve(i, c, what):
        if not 0 <= i < ncol:
            die("%s index %d is outside the %d colours" % (what, i, ncol))
        if i in fixed:
            die("%s index %d is taken" % (what, i))
        fixed[i] = c

    if args.zero:
        reserve(0, snap(parse_rgb(args.zero)), "--zero's")
    if args.key:
        rgb, _, idx = args.key.partition("=")
        keyrgb = parse_rgb(rgb)
        keyidx = int(idx, 0) if idx else ncol - 1
        reserve(keyidx, snap(keyrgb), "--key's")
    if args.border is not None:
        border = int(args.border, 0)
        if border % 16 or not 16 <= border <= 0xF0:
            die("--border is a multiple of 16, 0x10-0xF0 (the add-on's "
                "border index)")
        reserve(border, (0, 0, 0), "--border's")

    # art already indexed through one palette keeps its indices: a
    # program may count on them (a key, a range it cycles)
    pals = {bytes(i.getpalette() or b"") for i in imgs}
    if (all(i.mode == "P" for i in imgs) and len(pals) == 1
            and not fixed and ncol == 256):
        flat = imgs[0].getpalette()
        palette = [snap(flat[i : i + 3]) for i in range(0, len(flat), 3)]
        outs = []
        for path, im in zip(args.input, imgs):
            px = list(im.getdata())
            if max(px) >= len(palette):
                die(path + " uses an index past its palette")
            note = None
            if isinstance(im.info.get("transparency"), int):
                note = ("  its transparent index, %d, is the colour key to"
                        " give SDL_SetColorKey" % im.info["transparency"])
            outs.append((im.width, im.height, px, note))
        summary = ("kept the art's own indices and palette (%d entries%s)"
                   % (len(palette), ", snapped to a TT's" if args.tt else ""))
        bmp8_write(args, names, outs, palette, summary)
        return

    # every pixel as a colour, or None for the key's: its exact colour,
    # or a transparent pixel when a key is given
    arts = []
    for path, im in zip(args.input, imgs):
        alpha = im.mode in ("RGBA", "LA", "PA") or "transparency" in im.info
        rgba = list(im.convert("RGBA").getdata())
        if alpha and keyrgb is None and any(p[3] < 128 for p in rgba):
            print("stdlconv: %s has transparent pixels; give --key to keep"
                  " them so" % path, file=sys.stderr)
        px = [None if keyrgb is not None and (p[3] < 128 or p[:3] == keyrgb)
              else snap(p[:3]) for p in rgba]
        arts.append((path, im.width, im.height, px))

    # the rest of the palette: the art's own colours when they fit,
    # else a median cut over every image at once (so they share it)
    slots = [i for i in range(ncol) if i not in fixed]
    taken = set(c for i, c in fixed.items() if i != keyidx and i != border)
    counts = Counter(c for _p, _w, _h, px in arts for c in px
                     if c is not None and c not in taken)
    if len(counts) <= len(slots):
        chosen = sorted(counts, key=lambda c: (-counts[c], c))
        how = "the art's %d colours, exact" % len(counts)
    else:
        every = [c for c in counts.elements()]
        sheet = Image.new("RGB", (len(every), 1))
        sheet.putdata(every)
        # k-means after the median cut halved its error on a picture of
        # 74,931 colours (a mean square of 645 to 300, 0.1s to 0.5)
        q = sheet.quantize(colors=len(slots), method=Image.Quantize.MEDIANCUT,
                           kmeans=1, dither=Image.Dither.NONE)
        flat = q.getpalette()
        used = sorted(q.getcolors(len(slots)), reverse=True)
        chosen = []
        for _n, i in used:
            c = snap(flat[i * 3 : i * 3 + 3])
            if c not in chosen and c not in taken:
                chosen.append(c)
        how = "%d colours quantised from %d" % (len(chosen), len(counts))
    palette = dict(fixed)
    palette.update(zip(slots, chosen))
    size = max(palette) + 1
    palette = [palette.get(i, (0, 0, 0)) for i in range(size)]

    # each pixel on its nearest entry, never the key's or the border's,
    # the lowest of equals
    given = set(fixed) | set(slots[: len(chosen)])
    cand = [(i, palette[i]) for i in sorted(given)
            if i != keyidx and i != border]
    near = {}
    for i, c in reversed(cand):
        near[c] = i
    # Pillow maps onto those entries alone (the rest padded with the
    # first), for the colours not in the palette and for dithering.
    # Its nearest is to 6 bits a channel, so a colour that is in the
    # palette is looked up instead. On a picture of 74,931 colours the
    # exact nearest in Python took 14.8s and this 0.2, its error 1.2%
    # more (a mean square of 622 against 615)
    sub = Image.new("P", (1, 1))
    flat = [v for _i, c in cand for v in c]
    if cand:
        sub.putpalette(flat + flat[:3] * (256 - len(cand)))

    def onto(colours, dither):
        im = Image.new("RGB", (len(colours), 1))
        im.putdata(colours)
        return [cand[g if g < len(cand) else 0][0]
                for g in im.quantize(palette=sub, dither=dither).getdata()]

    outs = []
    for path, w, h, px in arts:
        if not cand:
            out = [keyidx] * len(px)
        elif args.dither:
            got = onto([c if c is not None else cand[0][1] for c in px],
                       Image.Dither.FLOYDSTEINBERG)
            out = [keyidx if c is None else g for c, g in zip(px, got)]
        else:
            new = list(set(c for c in px if c is not None and c not in near))
            if new:
                near.update(zip(new, onto(new, Image.Dither.NONE)))
            out = [keyidx if c is None else near[c] for c in px]
        outs.append((w, h, out, None))
    notes = []
    if keyidx is not None:
        notes.append("key at %d" % keyidx)
    if border is not None:
        notes.append("border index 0x%02X" % border)
    if args.tt:
        notes.append("snapped to a TT's 4 bits a channel")
    bmp8_write(args, names, outs, palette,
               "palette: %d entries, %s%s"
               % (size, how, "".join("; " + n for n in notes)))


def bmp8_write(args, names, outs, palette, summary):
    """The files: each image, what was done, and with --pal the
    palette alone, 4 bytes an entry in SDL_Color's order (r, g, b,
    255), to read into an SDL_Color array."""
    for name, (w, h, px, note) in zip(names, outs):
        write_bmp8(name, w, h, px, palette)
        print("wrote %s (%dx%d)" % (name, w, h))
        if note:
            print(note)
    print(summary)
    if args.pal:
        with open(args.pal, "wb") as f:
            for r, g, b in palette:
                f.write(bytes((r, g, b, 255)))
        print("wrote %s (%d entries)" % (args.pal, len(palette)))


def pack_group(px, w, y, x0, key):
    """One 16px group as (mask, planes[4]): mask bit set =
    transparent (key pixel), plane bits cleared under the mask."""
    mask = 0
    planes = [0, 0, 0, 0]
    for b in range(16):
        x = x0 + b
        v = px[y * w + x]
        bit = 0x8000 >> b
        if key is not None and v == key:
            mask |= bit
        else:
            for p in range(4):
                if v & (1 << p):
                    planes[p] |= bit
    return mask, planes


def pack_words(words):
    return struct.pack(">%dH" % len(words), *words)


# ------------------------------------------------------------------
# 256-colour art for a TT or a Falcon (docs/format.md section 6.1;
# the options in the usage above)


def nearest(c, pal, skip=None):
    """The index of pal's colour nearest c, never `skip`."""
    best, bi = None, 0
    for i, t in enumerate(pal):
        if i == skip:
            continue
        d = sum((a - b) * (a - b) for a, b in zip(c, t))
        if best is None or d < best:
            best, bi = d, i
    return bi


def load_art(spec):
    """The spec's image as (w, h, px, palette, key): up to 16 colours,
    or 256 for depth=, low and map=, the last two made the ST's."""
    w, h, px, pal = load_indexed(spec["file"],
                                 256 if spec["deep"] else 16)
    key = spec.get("key")
    if spec.get("low"):
        return w, h, [v & 15 for v in px], pal[:16], key
    if "map" in spec:
        target = load_indexed(spec["map"])[3]
        # the key's colour keeps an ST colour of its own: another
        # landing on it would turn transparent there
        tkey = None if key is None else nearest(pal[key], target)
        lut = [tkey if i == key else nearest(c, target, tkey)
               for i, c in enumerate(pal)]
        return w, h, [lut[v] for v in px], target, tkey
    return w, h, px, pal, key


def surface8(spec, w, h, px, key):
    """A surface8 payload: its own 8-plane rows (depth=8), keyed or
    not, or planes 4-7 over the ST's chunk (depth=hi)."""
    if spec["depth"] == "hi":
        return struct.pack(">HHBB", w, h, FORM_OVER, 0) \
            + to_planar(w, h, px, 4, 4)
    form = FORM_OWN if key is None else FORM_KEYED
    return struct.pack(">HHBB", w, h, form, key or 0) \
        + to_planar(w, h, px, 8)


def chunk_surface(spec):
    w, h, px, _pal, key = load_art(spec)
    if spec.get("depth"):
        return CHUNK_SURFACE8, surface8(spec, w, h, px, key)
    payload = struct.pack(">HHBB", w, h, 1 if key is not None else 0,
                          key or 0)
    return CHUNK_SURFACE, payload + to_planar(w, h, px)


def chunk_palette(spec):
    _w, _h, _px, pal, _key = load_art(spec)
    payload = struct.pack(">H", len(pal))
    for r, g, b in pal:
        payload += struct.pack(">BBBB", r, g, b, 0)
    return (CHUNK_PALETTE8 if spec.get("depth") == "8"
            else CHUNK_PALETTE), payload


def chunk_sprite(spec):
    w, h, px, _pal, key = load_art(spec)
    fw = spec["framew"]
    if fw % 16:
        die("sprite frame width must be a multiple of 16")
    if w % fw:
        die("image width %d is not a multiple of frame width %d"
            % (w, fw))
    if spec.get("depth"):
        return CHUNK_SPRITE8, (struct.pack(">H", fw)
                               + surface8(spec, w, h, px, key))
    nframes = w // fw
    groups = fw // 16
    words = []
    for f in range(nframes):
        for y in range(h):
            for g in range(groups):
                mask, planes = pack_group(px, w, y, f * fw + g * 16,
                                          key)
                words.append(mask)
                words.extend(planes)
    framesize = groups * 5 * h
    payload = struct.pack(">HHHBBHI", fw, h, nframes, 1, 4, groups,
                          framesize)
    return CHUNK_SPRITE, payload + pack_words(words)


def chunk_tileset(spec):
    w, h, px, _pal, key = load_art(spec)
    tw, th = spec["tile"]
    if tw % 16:
        die("tile width must be a multiple of 16")
    cols, rows = w // tw, h // th
    if spec.get("depth"):
        if cols < 1 or rows < 1:
            die("image smaller than one tile")
        # the art's whole tiles, so that tile for tile it is the ST's
        cw, ch = cols * tw, rows * th
        art = [px[y * w + x] for y in range(ch) for x in range(cw)]
        return CHUNK_TILESET8, (struct.pack(">HH", tw, th)
                                + surface8(spec, cw, ch, art, key))
    ntiles = cols * rows
    groups = tw // 16
    masked = 1 if key is not None else 0
    words = []
    for t in range(ntiles):
        tx, ty = (t % cols) * tw, (t // cols) * th
        for y in range(th):
            for g in range(groups):
                mask, planes = pack_group(px, w, ty + y,
                                          tx + g * 16, key)
                if masked:
                    words.append(mask)
                words.extend(planes)
    tilesize = groups * (5 if masked else 4) * th
    payload = struct.pack(">HHHHBBI", tw, th, ntiles, groups, masked,
                          4, tilesize)
    return CHUNK_TILESET, payload + pack_words(words)


def chunk_font(spec):
    """Glyphs in a horizontal strip, non-background = ink."""
    w, h, px, _pal = load_indexed(spec["file"])
    cw, ch = spec["cell"]
    first = spec.get("first", 32)
    nglyphs = w // cw
    last = spec.get("last", first + nglyphs - 1)
    if h < ch:
        die("font image shorter than cell height")
    bpr = (cw + 7) // 8
    outline = spec.get("outline")
    if outline is not None and not 0 <= outline <= 255:
        die("outline= is a colour, 0-255")

    def pack(cells):
        out = bytearray()
        for cell in cells:
            for y in range(ch):
                row = bytearray(bpr)
                for x in range(cw):
                    if cell[y][x]:
                        row[x // 8] |= 0x80 >> (x % 8)
                out += row
        return out

    ink = [[[px[y * w + gl * cw + x] != 0 for x in range(cw)]
            for y in range(ch)] for gl in range(last - first + 1)]
    # the outline: the eight pixels round the ink that are not ink
    ring = []
    for cell in ink:
        ring.append([[not cell[y][x] and any(
            cell[y + dy][x + dx]
            for dy in (-1, 0, 1) for dx in (-1, 0, 1)
            if 0 <= y + dy < ch and 0 <= x + dx < cw)
            for x in range(cw)] for y in range(ch)])
    payload = (struct.pack(">HHBBH", cw, ch, first, last, bpr)
               + bytes(pack(ink)))
    if spec.get("prop"):
        gap, space = spec.get("gap", 1), spec.get("space", max(1, cw // 2))
        adv = bytearray()
        for gl, cell in enumerate(ink):
            cols = [x for x in range(cw) for y in range(ch)
                    if cell[y][x] or (outline is not None and ring[gl][y][x])]
            a = max(cols) + 1 + gap if cols else space
            if not 0 < a < 256:
                die("a glyph's advance must be 1-255")
            adv.append(a)
        if len(adv) & 1:
            adv.append(0)
        payload += b"PROP" + bytes(adv)
    if outline is not None:
        payload += b"OUTL" + bytes([outline, 0]) + bytes(pack(ring))
    return CHUNK_FONT, payload


# ------------------------------------------------------------------
# Degas PI1

def rot_nibble(v):
    """4-bit channel value -> ST/STE rotated hardware nibble."""
    return ((v >> 1) | ((v & 1) << 3)) & 0x0F


def cmd_pi1(args):
    need_pillow()
    img = Image.open(args.input).convert("RGB")
    if img.size != (320, 200):
        img = img.resize((320, 200))
    q = img.quantize(colors=16)
    pal = q.getpalette()[: 48] + [0] * 48
    px = list(q.getdata())
    planar = to_planar(320, 200, px)
    with open(args.output, "wb") as f:
        f.write(struct.pack(">H", 0))            # low resolution
        for i in range(16):
            r, g, b = pal[i * 3 : i * 3 + 3]
            f.write(struct.pack(">H",
                    (rot_nibble(r >> 4) << 8)
                    | (rot_nibble(g >> 4) << 4)
                    | rot_nibble(b >> 4)))
        f.write(planar)
    print("wrote %s (Degas PI1, 32034 bytes)" % args.output)


def cmd_embed(args):
    data = open(args.input, "rb").read()
    name = args.name
    with open(args.output, "w") as f:
        f.write("/* generated by stdlconv embed from %s */\n"
                % args.input.replace("\\", "/").split("/")[-1])
        f.write("const unsigned char %s[%d] = {\n" % (name, len(data)))
        for i in range(0, len(data), 16):
            f.write(",".join(str(b) for b in data[i : i + 16]) + ",\n")
        f.write("};\n")
    print("wrote %s (%d bytes embedded as %s[])"
          % (args.output, len(data), name))


# ------------------------------------------------------------------
# MIDI -> YM register stream (STM)
#
# A General MIDI score reduced to the YM2149's 3 square voices and
# noise, tuned by ear against a GeneralUser GS rendering of a game
# score. Each instrument (channel) gets one voice before any gets
# two, going by its General MIDI program: the bass first, then the
# melodic instruments, then the pads, and only then a second note
# of a chord; a part plays its lowest note if a bass, else its
# highest, and a note keeps the voice it has. Notes below C2 play an
# octave up (a lower square wave is a buzz more than a note), with a
# short accent, a settle on long melodic notes, a swell on pads, a
# fade on plucked and struck notes and a vibrato on held ones. Drums
# are short noise or falling-tone bursts over a free voice, else
# over the bass (a kick or tom) or the least important note, so the
# parts play on. Levels follow the perceived loudness of each
# program and octave. The synth runs on a 120Hz clock, sampled at
# the stream's frame rate.

YM_CLOCK = 125000            # 2MHz / 16: tone period unit
TICK_HZ = 50
SYNTH_HZ = 120               # the clock the times below count in

NOTE_FLOOR = 36              # C2: lower notes play an octave up
ACCENT = 6                   # ticks of the accent starting a note
SETTLE = 30                  # ticks after which a melodic note settles
SWELL = 6                    # ticks per level of a pad's swell, 3 levels
VIBRATO_DELAY = 40           # ticks before a held note gets a vibrato
VIBRATO_TOP = 80             # notes from G#5 up get none
CRASH_OVER = 8               # ticks a cymbal may replace a melody/bass
HEADROOM = 2                 # levels under full scale, so the loudest
                             # program still fits in 15
VIBRATO = (0, 1, 2, 1, 0, -1, -2, -1)   # in 1/16 semitone

# levels of a note velocity, and taken off by a channel's volume or
# expression: about 3dB a level
VEL_LEVEL = [0] + [max(0, 15 - round(-40 * math.log10(v / 127) / 3))
                   for v in range(1, 128)]
ATTENUATION = [15] + [min(15, round(-40 * math.log10(v / 127) / 3))
                      for v in range(1, 128)]

# what a General MIDI program is, for the voice allocation
PAD, LEAD, BASS = 1, 2, 3
PRIORITY = 0x07
DECAY = 0x08                 # plucked or struck: the note fades
DRUM = 0x10                  # percussion: played as a drum
_L, _LD, _B, _P, _D = LEAD, LEAD | DECAY, BASS, PAD, DRUM
PROGRAMS = ([_LD] * 8                             # pianos
            + [_LD] * 8                           # chromatic percussion
            + [_L] * 8                            # organs
            + [_LD] * 8                           # guitars
            + [_B] * 8                            # basses
            + [_L, _L, _L, _B, _L, _LD, _LD, _D]  # strings, harp, timpani
            + [_P] * 7 + [_LD]                    # ensembles, orchestra hit
            + [_L] * 32                           # brass, reeds, pipes, leads
            + [_P] * 16                           # synth pads and effects
            + [_LD] * 5 + [_L] * 3                # ethnic
            + [_D] * 8                            # percussive
            + [0] * 8)                            # sound effects: left out

KICK, SNARE, CLAP, TOM, HIHAT, OPEN_HIHAT, CYMBAL, CLICK = range(8)
# noise period (0 none), ticks, level lost per tick in 1/4, level
# added to the velocity's, tone period (0 none), period added per
# tick (1 = a 16th of the period): kick and tom are falling tones
DRUM_KINDS = ((0, 8, 4, 0, 400, 160), (10, 10, 5, 0, 0, 0),
              (6, 5, 8, -1, 0, 0), (0, 12, 4, 0, 700, 1),
              (1, 3, 10, -3, 0, 0), (1, 14, 3, -3, 0, 0),
              (2, 36, 1, -1, 0, 0), (4, 4, 8, -2, 0, 0))
# the drum of General MIDI percussion notes 35 to 81
DRUM_NOTES = (
    KICK, KICK, CLAP, SNARE, CLAP, SNARE,                          # 35
    TOM, HIHAT, TOM, HIHAT, TOM, OPEN_HIHAT,                       # 41
    TOM, TOM, CYMBAL, TOM, OPEN_HIHAT, CYMBAL,                     # 47
    OPEN_HIHAT, HIHAT, CYMBAL, CLICK, CYMBAL, CLICK,               # 53
    OPEN_HIHAT, CLICK, CLICK, CLICK, CLICK, CLICK,                 # 59
    CLICK, CLICK, CLICK, CLICK, HIHAT, HIHAT,                      # 65
    CLICK, CLICK, HIHAT, HIHAT, CLICK, CLICK,                      # 71
    CLICK, CLICK, CLICK, HIHAT, HIHAT)                             # 77

# level of each program at C1 C2 .. C7 next to a lead instrument: its
# perceived (A-weighted) loudness in the GeneralUser GS SoundFont,
# minus that of the square wave playing the note, over 3dB a level.
# Deep strings and pads sit in the background, high notes, where
# square waves are harshest, lower.
LOUDNESS = (
    (0, 1, 1, -1, -2, -4, -8), (0, 1, 0, -1, -2, -4, -7),
    (-2, -1, -1, -1, -3, -2, -3), (0, 1, 0, -1, -2, -4, -7),
    (-4, -1, -2, 0, -1, -1, -2), (-3, -2, -2, -1, -2, -2, -2),
    (-1, 0, 0, -2, -3, -2, -4), (1, 1, 1, 0, 0, -1, -3),
    (-8, -4, -2, -1, -2, -2, -3), (-2, 0, 0, -1, -2, -5, -6),
    (-7, -4, -3, -3, -3, -4, -5), (0, 1, 1, 0, 0, 0, 0),
    (-1, -2, -2, -1, -2, -4, -7), (-1, -2, -4, -5, -8, -8, -8),
    (0, 2, 2, 1, -1, -2, -4), (-1, 0, 0, -2, -2, -5, -4),
    (-3, 0, 0, -1, -1, -1, -1), (-3, -1, -1, 0, -1, -1, -1),
    (-3, -1, 0, -1, -1, -1, 0), (-2, -1, 0, 0, -1, -1, -2),
    (-1, 0, 0, 1, -1, 0, -4), (-2, 0, 0, -1, -1, -1, -2),
    (-8, -3, -1, 0, -1, 0, 0), (-2, 0, 0, 0, -1, 0, 0),
    (0, 0, 0, -2, -3, -4, -4), (0, 0, -2, -1, -2, -4, -6),
    (-2, 0, -1, -2, -1, -2, -2), (-2, 0, 0, 0, -1, -2, -3),
    (-3, -1, -6, -7, -8, -8, -8), (1, 2, 1, 0, 0, 0, 1),
    (2, 2, 2, 1, 1, 0, -1), (-2, 2, 2, 2, 2, 1, -4),
    (-3, -2, -2, -3, -3, -4, -7), (-2, 0, 0, 0, -1, -2, -5),
    (-2, 0, -1, -2, -3, -3, -5), (-1, -1, 1, 1, 0, -1, -8),
    (-1, -1, 0, 0, -1, -2, -8), (-1, -1, -2, -2, -5, -7, -8),
    (-1, 0, 0, 0, -1, -2, -6), (0, 1, -1, -2, -3, -8, -8),
    (-4, -1, 1, 2, 1, 0, -1), (0, 2, 1, -1, -1, -1, -4),
    (-2, 1, 0, 0, 0, -1, 0), (-2, -1, -1, 0, 0, -1, -1),
    (-2, 0, -1, -1, -2, -1, -2), (-7, -4, -4, -5, -7, -8, -8),
    (-4, -2, 0, -1, -2, -2, -6), (-1, 0, -1, -1, -3, -4, -8),
    (-2, 0, 0, 0, -1, -1, -2), (-2, 0, -1, -1, -2, -1, -2),
    (-2, -1, 0, -1, -1, -2, -3), (-6, -6, -4, -3, -4, -4, -5),
    (-3, -1, -1, -1, -1, -1, -1), (-4, -2, -1, -1, 0, -1, 0),
    (-4, -3, -2, -2, -2, -2, -1), (-4, -2, 0, -1, -2, -5, -8),
    (-3, 1, 1, 1, 1, -2, -3), (-1, 1, 1, 1, 0, 0, 0),
    (-1, 0, 1, 1, 1, -3, -5), (-2, 1, -1, -2, 0, -2, -2),
    (-2, 1, 2, 2, 1, 1, 1), (-1, 2, 2, 1, 0, 0, -1),
    (-1, 0, 0, 0, -1, -1, -1), (-1, 0, 0, -1, 0, -1, -1),
    (-7, -1, 0, -1, 0, 1, 0), (0, 1, 1, 0, 0, 1, 1),
    (-1, 1, 1, 1, 1, -1, -1), (0, 1, 0, 0, 0, 0, -1),
    (-3, 1, 1, 0, 0, 1, 1), (-6, -1, 0, 0, 0, 1, 1),
    (1, 2, 2, 2, 1, 0, 0), (-6, 1, 2, 1, 1, 1, 1),
    (-8, -6, -3, 0, 1, 2, 1), (-8, -2, 0, 0, 1, 2, 0),
    (-8, -5, -2, -1, 0, 1, 1), (-8, -5, -2, -1, 0, 0, 0),
    (-1, -1, -2, -1, 0, 0, -2), (-1, 2, 2, 0, -2, -1, -2),
    (-6, -2, 0, 2, 2, 2, 2), (-8, -2, 0, 1, 1, 2, 2),
    (-1, 0, 0, 0, 0, -1, -1), (-1, 0, 0, 0, 0, 0, -1),
    (0, 0, 0, 1, 1, 1, -3), (-3, -2, -1, 0, -1, -1, -1),
    (0, 0, 0, 0, -1, -1, -4), (-2, 0, 1, 1, 2, 0, 1),
    (-2, -1, -1, -1, -1, -2, -1), (-1, 0, 0, 1, 0, 1, 1),
    (-1, 0, 0, 0, 0, -1, -2), (-4, -2, -3, -4, -6, -5, -6),
    (-2, -1, -1, -1, -1, -2, -2), (-2, 0, 0, 0, -1, -1, -1),
    (-2, -2, -2, 0, -2, -3, -4), (0, 1, -2, 0, -1, -1, -2),
    (-2, -1, -1, -1, -2, -3, -3), (-3, -2, -2, -3, -3, -4, -4),
    (-1, -2, -2, -2, -2, -2, -3), (-2, -2, -1, -2, -1, -6, -8),
    (-2, -1, -1, -1, 0, 0, 0), (-1, 0, 0, 0, -1, -3, -4),
    (-1, 0, 1, 0, 0, 0, -1), (-4, -7, -8, -6, -5, -3, -5),
    (-1, 0, 1, 1, 0, -1, -3), (-3, -1, 0, 1, 0, 1, 0),
    (1, 2, 2, 1, -2, -5, -8), (0, 0, -1, -2, -5, -8, -8),
    (-3, -3, -3, -4, -5, -8, -8), (2, 2, 1, 0, -2, -6, -8),
    (-4, -5, -4, -3, -3, -2, -2), (-1, 1, 1, 2, 1, 0, -2),
    (-4, 0, 1, 2, 0, 0, -1), (1, 2, 2, 2, 0, -1, -2),
    (-3, 0, 0, 0, -1, -2, -4), (-2, -1, -2, -5, -8, -8, -8),
    (-3, 1, 2, 0, -3, -8, -8), (-7, -8, -8, -8, -8, -8, -8),
    (-3, -3, -3, -4, -5, -7, -4), (-5, -5, -6, -6, -8, -8, -8),
    (-2, -3, -5, -6, -8, -8, -8), (-4, -3, -4, -5, -5, -5, -5),
    (1, 1, 0, -3, -6, -8, -8), (-8, -8, -8, -8, -8, -8, -8),
    (-2, 0, -1, -2, -4, -5, -5), (2, 2, 1, 0, -2, -3, -3),
    (2, 2, 1, 0, -2, -2, -2), (-7, -8, -8, -8, -8, -8, -8),
    (-4, -1, -2, -3, -4, -5, -5), (2, 1, -1, -3, -5, -7, -8),
)


def read_varint(d, i):
    v = 0
    while True:
        b = d[i]
        i += 1
        v = (v << 7) | (b & 0x7F)
        if not (b & 0x80):
            return v, i


def parse_smf(path):
    """Parse an SMF file into (division, [(tick, kind, ...)])."""
    d = open(path, "rb").read()
    if d[:4] != b"MThd":
        die(path + " is not a MIDI file")
    fmt, ntrk, division = struct.unpack(">HHH", d[8:14])
    if division & 0x8000:
        die("SMPTE-timed MIDI not supported")
    events = []
    i = 14
    for _ in range(ntrk):
        if d[i : i + 4] != b"MTrk":
            die("bad MIDI track header")
        length = struct.unpack(">I", d[i + 4 : i + 8])[0]
        j = i + 8
        end = j + length
        tick = 0
        status = 0
        while j < end:
            dt, j = read_varint(d, j)
            tick += dt
            b = d[j]
            if b & 0x80:
                status = b
                j += 1
            if status == 0xFF:                    # meta
                mtype = d[j]
                mlen, j2 = read_varint(d, j + 1)
                if mtype == 0x51:                 # set tempo
                    us = (d[j2] << 16) | (d[j2 + 1] << 8) | d[j2 + 2]
                    events.append((tick, "tempo", us))
                j = j2 + mlen
            elif status in (0xF0, 0xF7):          # sysex
                slen, j2 = read_varint(d, j)
                j = j2 + slen
            else:
                kind = status & 0xF0
                ch = status & 0x0F
                if kind in (0x80, 0x90, 0xA0, 0xB0, 0xE0):
                    a, b2 = d[j], d[j + 1]
                    j += 2
                    if kind == 0x90 and b2 > 0:
                        events.append((tick, "on", ch, a, b2))
                    elif kind == 0x80 or (kind == 0x90 and b2 == 0):
                        events.append((tick, "off", ch, a))
                    elif kind == 0xB0:
                        events.append((tick, "cc", ch, a, b2))
                    elif kind == 0xE0:
                        bend = ((b2 << 7) | a) - 8192
                        events.append((tick, "bend", ch, bend))
                elif kind in (0xC0, 0xD0):
                    if kind == 0xC0:
                        events.append((tick, "prog", ch, d[j]))
                    j += 1
        i = end
    # stable sort; note-offs first and note-ons last at the same tick
    order = {"tempo": 0, "off": 1, "cc": 2, "prog": 3, "bend": 4, "on": 5}
    events.sort(key=lambda e: (e[0], order[e[1]]))
    return division, events


class _Note:
    """A keyed note."""
    __slots__ = ("count", "ch", "note", "vel", "level", "kind", "stamp",
                 "tick")


def _period(pitch):
    """YM period of a pitch in (fractional) MIDI notes."""
    p = round(YM_CLOCK / (440.0 * 2.0 ** ((pitch - 69) / 12.0)))
    return max(1, min(0xFFF, p))


def _note_first(kind, n1, n2):
    """Whether a part plays note n1 before n2: a bass its lowest,
    the others their highest."""
    return n1 < n2 if (kind & PRIORITY) == BASS else n1 > n2


def midi_to_frames(path):
    """Render a MIDI file to a list of 14-byte YM register frames."""
    division, events = parse_smf(path)

    # event times in synth ticks, through the tempo map
    us_per_qn = 500000
    timed = []
    last_tick = 0
    t_us = 0.0
    for ev in events:
        t_us += (ev[0] - last_tick) * us_per_qn / division
        last_tick = ev[0]
        if ev[1] == "tempo":
            us_per_qn = ev[2]
            continue
        timed.append((int(t_us * SYNTH_HZ / 1e6 + 0.5),) + ev[1:])
    if not timed:
        die("no notes in MIDI file")
    total = timed[-1][0] * TICK_HZ // SYNTH_HZ + TICK_HZ // 2 + 1

    program = [0] * 16
    volume = [100] * 16          # General MIDI's defaults
    expression = [127] * 16
    bend = [0.0] * 16            # in 1/16 semitone
    notes = []                   # keyed notes
    voices = [None, None, None]  # the note each voice plays
    periods = [0, 0, 0]
    noise = 0
    drum = None
    stamp = 0

    def level_of(ch, vel):
        return (VEL_LEVEL[vel] - ATTENUATION[volume[ch]]
                - ATTENUATION[expression[ch]] - HEADROOM)

    def rank(n):
        # higher priority, then louder when keyed, then the part's own
        # order (see _note_first), then newer
        return (n.kind & PRIORITY, n.level,
                -n.note if (n.kind & PRIORITY) == BASS else n.note,
                n.stamp)

    def drum_level(now):
        """The drum's level now, 0 once over or faded out."""
        if drum is None:
            return 0
        age = now - drum["tick"]
        fade = DRUM_KINDS[drum["kind"]][2] * age
        if age >= drum["ticks"] or drum["level"] <= fade:
            return 0
        return (drum["level"] - fade) >> 2

    def drum_hit(t, ch, note, vel, kind):
        nonlocal drum
        # a hi-hat does not cut a kick or a snare short
        if drum_level(t) and drum["kind"] <= TOM < kind:
            return
        k = DRUM_KINDS[kind]
        level = level_of(ch, vel) + k[3]
        if level <= 0:
            return
        period = k[4]
        if kind == TOM and ch != 9:
            # a timpani is tuned
            while note < NOTE_FLOOR:
                note += 12
            period = _period(note)
        # timed from the next frame, so a drum shorter than a frame
        # still sounds its attack
        t = -(-t * TICK_HZ // SYNTH_HZ) * SYNTH_HZ // TICK_HZ
        drum = {"kind": kind, "ch": ch, "level": level << 2,
                "period": period, "ticks": k[1], "tick": t,
                "sweep": (period >> 4) if k[5] == 1 else k[5]}

    def note_on(t, ch, note, vel):
        nonlocal stamp
        if ch == 9:
            drum_hit(t, ch, note, vel, DRUM_NOTES[note - 35]
                     if 35 <= note < 35 + len(DRUM_NOTES) else HIHAT)
            return
        prog = program[ch]
        kind = PROGRAMS[prog]
        if kind & DRUM:
            # timpani, taiko / melodic tom / synth drum, reverse
            # cymbal, or bells and blocks
            drum_hit(t, ch, note, vel,
                     TOM if prog == 47 else
                     KICK if 116 <= prog <= 118 else
                     CYMBAL if prog == 119 else HIHAT)
            return
        if kind == 0:
            return
        for n in notes:
            if n.ch == ch and n.note == note:
                n.count += 1
                break
        else:
            n = _Note()
            n.count, n.ch, n.note = 1, ch, note
            notes.append(n)
        stamp += 1
        n.vel, n.level = vel, level_of(ch, vel)
        n.kind, n.stamp, n.tick = kind, stamp, t

    def note_off(ch, note):
        for n in notes:
            if n.ch == ch and n.note == note:
                n.count -= 1
                if n.count == 0:
                    notes.remove(n)
                return

    def channel_off(ch):
        nonlocal drum
        notes[:] = [n for n in notes if n.ch != ch]
        if drum is not None and drum["ch"] == ch:
            drum = None

    def allocate():
        # one voice per part first, then the other notes
        parts = {}
        for n in notes:
            p = parts.get(n.ch)
            if p is None or _note_first(n.kind, n.note, p.note):
                parts[n.ch] = n
        chosen = []
        while len(chosen) < 3:
            pool = [n for n in parts.values() if n not in chosen]
            if not pool:
                pool = [n for n in notes if n not in chosen]
            if not pool:
                break
            chosen.append(max(pool, key=rank))
        # a note keeps its voice; the others take a free one from A up
        for v in range(3):
            if voices[v] not in chosen:
                voices[v] = None
        for n in chosen:
            if n not in voices:
                voices[voices.index(None)] = n

    def drum_voice():
        # a free voice, else for a kick or tom the bass, else the one
        # playing the least important note
        host, host_prio = 0, 0xFF
        for v in (2, 1, 0):
            n = voices[v]
            if n is None:
                return v
            p = n.kind & PRIORITY
            if drum["period"] and p == BASS:
                p = 0
            if p < host_prio:
                host, host_prio = v, p
        return host

    # the synth runs tick by tick, sharing the voices again after each
    # tick's messages; the frames sample its registers
    ei = 0
    out = []
    for now in range((total - 1) * SYNTH_HZ // TICK_HZ + 1):
        while ei < len(timed) and timed[ei][0] <= now:
            ev = timed[ei]
            ei += 1
            kind, ch = ev[1], ev[2]
            if kind == "on":
                note_on(ev[0], ch, ev[3], ev[4])
            elif kind == "off":
                note_off(ch, ev[3])
            elif kind == "cc":
                if ev[3] == 7:
                    volume[ch] = ev[4]
                elif ev[3] == 11:
                    expression[ch] = ev[4]
                elif ev[3] in (120, 123):       # sound / notes off
                    channel_off(ch)
                elif ev[3] == 121:              # reset controllers
                    expression[ch] = 127
                    bend[ch] = 0.0
            elif kind == "prog":
                program[ch] = ev[3]
            elif kind == "bend":                # +/- 2 semitones
                bend[ch] = ev[3] / 256.0
        allocate()
        if now != len(out) * SYNTH_HZ // TICK_HZ:
            continue

        levels = [0, 0, 0]
        mix = 0x3F                       # all off (1 = disabled)
        for v in range(3):
            mix &= ~(1 << v)             # tone on: silent at level 0
            n = voices[v]
            if n is None:
                continue
            age = now - n.tick
            prio = n.kind & PRIORITY

            # a held melodic note gets a vibrato after a while
            vib = 0
            if (not n.kind & DECAY and prio in (LEAD, PAD)
                    and n.note < VIBRATO_TOP and age >= VIBRATO_DELAY):
                vib = VIBRATO[((age - VIBRATO_DELAY) * 3 >> 3) & 7]
            note = n.note
            while note < NOTE_FLOOR:
                note += 12
            periods[v] = _period(note + (bend[n.ch] + vib) / 16.0)

            octave = 0
            nn = n.note
            while nn >= 30 and octave < 6:
                nn -= 12
                octave += 1
            level = level_of(n.ch, n.vel) + LOUDNESS[program[n.ch]][octave]

            # plucked and struck notes fade, the others have an
            # accent, melodic notes settle and pads swell
            if n.kind & DECAY:
                level -= min(age >> 4, 6)
            elif prio == PAD:
                level -= 1 + sum(age < SWELL * i for i in (1, 2, 3))
            elif prio == LEAD:
                level -= (age >= ACCENT) + (age >= SETTLE)
            elif prio == BASS:
                level -= age >= ACCENT
            levels[v] = max(0, min(15, level))

        # the drum sounds over a voice
        dl = drum_level(now)
        if drum is not None and dl == 0:
            drum = None
        if drum is not None:
            k = DRUM_KINDS[drum["kind"]]
            age = now - drum["tick"]
            v = drum_voice()
            if drum["period"]:
                # a kick or tom: its own falling tone
                periods[v] = min(drum["period"] + drum["sweep"] * age,
                                 0xFFF)
                levels[v] = min(15, dl)
                if k[0]:
                    mix &= ~(8 << v)
            else:
                # noise: on a free voice, or instead of the least
                # important note (noise over a tone sounds its pitch),
                # a cymbal only briefly instead of a melody or the bass
                n = voices[v]
                if (n is None or age < CRASH_OVER
                        or (n.kind & PRIORITY) < LEAD
                        or drum["kind"] < OPEN_HIHAT):
                    mix |= 1 << v
                    mix &= ~(8 << v)
                    levels[v] = min(15, dl)
            if mix & 0x38 != 0x38:
                noise = k[0]

        regs = [0] * 14
        for v in range(3):
            regs[2 * v] = periods[v] & 0xFF
            regs[2 * v + 1] = (periods[v] >> 8) & 0x0F
            regs[8 + v] = levels[v]
        regs[6] = noise
        regs[7] = mix
        out.append(regs)
    return out


def delta_encode(frames, keyframes=()):
    """Pack register frames as (mask, changed bytes) deltas. A keyframe
    (the loop's start) sets registers 0-12 whether they changed or not,
    so the song loops back to exactly its state."""
    shadow = [None] * 14
    blob = bytearray()
    for n, regs in enumerate(frames):
        if n in keyframes:
            shadow[:13] = [None] * 13
        mask = 0
        payload = bytearray()
        for r in range(14):
            if regs[r] != shadow[r]:
                mask |= 1 << r
                payload.append(regs[r])
                shadow[r] = regs[r]
        blob += struct.pack(">H", mask) + payload
    return blob


def cmd_midi(args):
    frames = midi_to_frames(args.input)
    loop = min(args.loop, len(frames) - 1)
    blob = delta_encode(frames, (loop,))
    with open(args.output, "wb") as f:
        f.write(b"STM1")
        f.write(struct.pack(">HHHH", TICK_HZ, len(frames), loop, 0))
        f.write(blob)
    print("wrote %s (%d frames = %.1fs at %dHz, %d bytes)"
          % (args.output, len(frames), len(frames) / TICK_HZ,
             TICK_HZ, 12 + len(blob)))


# ------------------------------------------------------------------
# YM2151 (OPM) music
#
# `opm` reads a VGM log of a YM2151 (eight FM channels of four
# operators) and reduces it to the YM2149's three square-wave voices
# and noise. It models each channel frame by frame: its loudness from
# its carrier operators' total levels and envelopes (the envelope
# generator worked out stage by stage from its rates), and its pitch
# from the key code and fraction, the operators' multiples and coarse
# detunes. Each instrument (a channel's operator settings at a key-on)
# that keeps to one or two pitches, or whose operators are tuned
# inharmonically, is a drum, played by kind as noise or a falling tone
# with the FM envelope's level. The voices go, frame by frame, to the
# loudest melodic parts, a part keeping its rank while its note
# sounds; a unison or an octave doubling counts once. The two most
# important parts play on voices A and B, each keeping its voice, the
# third on C, where a drum sounds over it (or on a free voice): a
# player whose YM2149 also plays sound effects can give them voice C
# and lose the least. The writes take effect in order, as on a chip
# they reach with time between them: a key off then on restarts a note
# even within one VGM sample (a log made a tick at a time often has
# them so).

OPM_REF_CLOCK = 3579545      # the clock the YM2151's note table is for
VGM_RATE = 44100
OPM_SUB = 8                  # envelope samples per frame (peak taken)
OPM_FLOOR = 42               # dB under the song's peak: silent
OPM_HELD = 6                 # dB of rank a sounding part keeps its voice by
OPM_KEYED = 6                # dB of rank a keyed note has over a tail
OPM_MOD_ACTIVE = 0x1C0       # attenuation under which a modulator counts
OPM_KICK_TOP = 36            # MIDI note: drums under it kick, harmonic
                             # ones over it are toms
OPM_HAT_HZ = 2000            # noisy drums brighter than this are hats

# the envelope generator's attenuation increments: per rate, eight
# steps of four bits (the YM2151's table, as documented by ymfm)
OPM_EG_STEPS = (
    0x00000000, 0x00000000, 0x10101010, 0x10101010,
    0x10101010, 0x10101010, 0x11101110, 0x11101110) + (
    0x10101010, 0x10111010, 0x11101110, 0x11111110) * 10 + (
    0x11111111, 0x21112111, 0x21212121, 0x22212221,
    0x22222222, 0x42224222, 0x42424242, 0x44424442,
    0x44444444, 0x84448444, 0x84848484, 0x88848884,
    0x88888888, 0x88888888, 0x88888888, 0x88888888)
OPM_EG_STEP = [sum((v >> (4 * i)) & 15 for i in range(8)) / 8
               for v in OPM_EG_STEPS]
OPM_EG_PERIOD = [1 << max(0, 11 - (r >> 2)) for r in range(64)]

# per algorithm: each carrier and the operators modulating it, as
# register slot offsets (M1 0, M2 8, C1 16, C2 24)
OPM_CHAINS = ({24: (0, 16, 8)},) * 4 + (
    {16: (0,), 24: (8,)}, {8: (0,), 16: (0,), 24: (0,)},
    {16: (0,), 8: (), 24: ()}, {0: (), 8: (), 16: (), 24: ()})
OPM_KEYON = (0, 16, 8, 24)   # register $08 bits 3-6: M1 C1 M2 C2
# a key code's note in semitones over C#: twelve over sixteen codes, the
# gaps sounding the note above (15 the next octave's C#)
OPM_NOTE = tuple(c - (c >> 2) for c in range(16))
OPM_DT2 = (0, 600, 781, 950)  # coarse detune, cents
EG_ATTACK, EG_DECAY, EG_SUSTAIN, EG_RELEASE = range(4)


def read_vgm(path):
    """YM2151 writes of a VGM (or gzipped VGZ) file: (clock,
    [(seconds, register, value)], loop start in seconds or None,
    length in seconds)."""
    d = open(path, "rb").read()
    if d[:2] == b"\x1f\x8b":
        d = gzip.decompress(d)
    if d[:4] != b"Vgm ":
        die(path + " is not a VGM file")
    version = struct.unpack("<I", d[8:12])[0]
    total, loop_off, loop_samples = struct.unpack("<III", d[0x18:0x24])
    clock = struct.unpack("<I", d[0x30:0x34])[0] & 0x3FFFFFFF \
        if version >= 0x110 else 0
    if not clock:
        die(path + " has no YM2151")
    start = 0x34 + struct.unpack("<I", d[0x34:0x38])[0] \
        if version >= 0x150 else 0x40
    loop_at = 0x1C + loop_off if loop_off else None
    loop = None
    events = []
    t = 0
    i = start
    # operand bytes of the commands that are not the YM2151's
    sizes = {0x4F: 1, 0x50: 1, 0x90: 4, 0x91: 4, 0x92: 5, 0x93: 10,
             0x94: 1, 0x95: 4}
    while i < len(d):
        if i == loop_at:
            loop = t
        c = d[i]
        if c == 0x54:
            events.append((t / VGM_RATE, d[i + 1], d[i + 2]))
            i += 3
        elif c == 0x61:
            t += d[i + 1] | d[i + 2] << 8
            i += 3
        elif c in (0x62, 0x63):
            t += 735 if c == 0x62 else 882
            i += 1
        elif 0x70 <= c <= 0x8F:
            t += (c & 15) + (c < 0x80)
            i += 1
        elif c == 0x66:
            break
        elif c == 0x67:
            i += 7 + struct.unpack("<I", d[i + 3:i + 7])[0]
        elif c in sizes:
            i += 1 + sizes[c]
        elif 0x30 <= c <= 0x3F:
            i += 2
        elif 0x40 <= c <= 0x5F or 0xA0 <= c <= 0xBF:
            i += 3
        elif 0xC0 <= c <= 0xDF:
            i += 4
        elif c >= 0xE0:
            i += 5
        else:
            die("unknown VGM command 0x%02X at 0x%X" % (c, i))
    return (clock, events, None if loop is None else loop / VGM_RATE,
            max(t, total) / VGM_RATE)


class _OpmOp:
    __slots__ = ("att", "state", "key")

    def __init__(self):
        self.att = 1023.0
        self.state = EG_RELEASE
        self.key = False


class _Opm:
    """The registers, and each operator's envelope."""

    def __init__(self, clock):
        self.clock = clock
        self.reg = [0] * 256
        self.ops = [_OpmOp() for _ in range(32)]
        self.eg_hz = clock / 192.0    # one envelope step per 3 samples

    def rate(self, slot, state):
        r = self.reg
        ksr = (r[0x28 + (slot & 7)] >> 2 & 31) >> (r[0x80 + slot] >> 6 ^ 3)
        if state == EG_RELEASE:
            raw = (r[0xE0 + slot] & 15) * 4 + 2
        else:
            raw = (r[(0x80, 0xA0, 0xC0)[state] + slot] & 31) * 2
        return min(63, raw + ksr) if raw else 0

    def write(self, a, v):
        """Returns whether a carrier was keyed on (a note starts)."""
        r = self.reg
        r[a] = v
        if a != 0x08:
            return False
        ch = v & 7
        chains = OPM_CHAINS[r[0x20 + ch] & 7]
        started = False
        for i, base in enumerate(OPM_KEYON):
            op = self.ops[base + ch]
            on = bool(v & (8 << i))
            if on and not op.key:
                op.state = EG_ATTACK
                if self.rate(base + ch, EG_ATTACK) >= 62:
                    op.att = 0.0
                started |= base in chains
            elif op.key and not on:
                op.state = EG_RELEASE
            op.key = on
        return started

    def advance(self, seconds):
        """Run every envelope on by this time, each stage in closed
        form from its average step."""
        ticks = seconds * self.eg_hz
        for slot, op in enumerate(self.ops):
            t = ticks
            while t > 0 and (op.att < 1023 or op.state == EG_ATTACK):
                rate = self.rate(slot, op.state)
                if op.state == EG_ATTACK:
                    if rate >= 62 or op.att <= 0:
                        op.att = 0.0
                        op.state = EG_DECAY
                        continue
                    if not rate:
                        break
                    k = 1 - OPM_EG_STEP[rate] / 16   # per step taken
                    p = OPM_EG_PERIOD[rate]
                    need = math.log(op.att + 1) / -math.log(k) * p
                    if need >= t:
                        op.att = (op.att + 1) * k ** (t / p) - 1
                        break
                    t -= need
                    op.att = 0.0
                    op.state = EG_DECAY
                    continue
                slope = OPM_EG_STEP[rate] / OPM_EG_PERIOD[rate]
                if op.state == EG_DECAY:
                    sl = self.reg[0xE0 + slot] >> 4
                    sl = (31 if sl == 15 else sl) << 5
                    if op.att >= sl:
                        op.state = EG_SUSTAIN
                        continue
                    if not slope:
                        break
                    need = (sl - op.att) / slope
                    if need < t:
                        t -= need
                        op.att = float(sl)
                        op.state = EG_SUSTAIN
                        continue
                op.att = min(1023.0, op.att + slope * t)
                break

    def attenuation(self, slot):
        return min(1023.0, self.ops[slot].att
                   + (self.reg[0x60 + slot] & 127) * 8)

    def channel(self, ch):
        """(amplitude, pitch as a MIDI note, loudest carrier's frequency
        in Hz, inharmonic): amplitude 1 is one carrier at full level on
        both sides, the mono mix's, so a channel on one side has half."""
        r = self.reg
        sides = (r[0x20 + ch] >> 6 & 1) + (r[0x20 + ch] >> 7)
        if not sides:
            return 0.0, 0.0, 0.0, False
        chains = OPM_CHAINS[r[0x20 + ch] & 7]
        amps = {base: 2.0 ** (-self.attenuation(base + ch) / 64)
                for base in chains}
        loudest = max(amps, key=amps.get)
        if amps[loudest] < 1e-4:
            return 0.0, 0.0, 0.0, False
        # the fundamental: the base frequency times the greatest
        # common divisor of the multiples of the carriers heard (within
        # 12dB of the loudest) and of the modulators that count on
        # them; coarse detunes that differ make the sound inharmonic
        ops = set()
        for base, a in amps.items():
            if a * 4 >= amps[loudest]:
                ops.add(base)
                ops.update(m for m in chains[base]
                           if self.attenuation(m + ch) < OPM_MOD_ACTIVE)
        g = 0
        for s in ops:
            g = math.gcd(g, (r[0x40 + s + ch] & 15) * 2 or 1)
        dt2 = {r[0xC0 + s + ch] >> 6 for s in ops}
        kc = r[0x28 + ch]
        base = ((kc >> 4 & 7) * 12 + OPM_NOTE[kc & 15]
                + (r[0x30 + ch] >> 2) / 64.0
                + OPM_DT2[r[0xC0 + loudest + ch] >> 6] / 100.0
                + 12 * math.log2(self.clock / OPM_REF_CLOCK) + 13)
        carrier = (440.0 * 2 ** ((base - 69) / 12)
                   * ((r[0x40 + loudest + ch] & 15) or 0.5))
        noise = ch == 7 and loudest == 24 and r[0x0F] & 0x80
        amp = math.sqrt(sum(a * a for a in amps.values())) * sides / 2
        return (amp, base + 12 * math.log2(g / 2), carrier,
                len(dt2) > 1 or bool(noise))


def _opm_instrument(r, ch):
    """A channel's instrument: its connection, feedback and operator
    settings, but for the carriers' total levels (its volume)."""
    chains = OPM_CHAINS[r[0x20 + ch] & 7]
    return (r[0x20 + ch] & 0x3F, ch == 7 and r[0x0F] & 0x80) + tuple(
        (r[0x40 + s + ch], r[0x80 + s + ch], r[0xA0 + s + ch] & 31,
         r[0xC0 + s + ch], r[0xE0 + s + ch],
         None if s in chains else r[0x60 + s + ch] & 127)
        for s in (0, 8, 16, 24))


class _OpmPart:
    """A channel in one frame."""
    __slots__ = ("amp", "pitch", "hz", "inharmonic", "keyed", "start",
                 "inst")


def opm_analyse(clock, events, nframes):
    """Each frame's eight channels (_OpmPart, at the frame's loudest
    moment), and per instrument the notes it starts."""
    opm = _Opm(clock)
    inst_ids = {}
    notes = []                    # per instrument: (frame, channel, kc)
    inst = [None] * 8
    start = [-1] * 8              # frame the channel's note started
    out = []
    i, t = 0, 0.0
    step = 1.0 / (TICK_HZ * OPM_SUB)
    for f in range(nframes):
        row = []
        for ch in range(8):
            p = _OpmPart()
            p.amp = 0.0
            p.pitch = p.hz = 0.0
            p.inharmonic = False
            row.append(p)
        for s in range(OPM_SUB):
            end = (f * OPM_SUB + s + 1) * step
            while i < len(events) and events[i][0] < end:
                et, a, v = events[i]
                i += 1
                if et > t:
                    opm.advance(et - t)
                    t = et
                if opm.write(a, v):
                    ch = v & 7
                    sig = _opm_instrument(opm.reg, ch)
                    n = inst_ids.setdefault(sig, len(inst_ids))
                    if n == len(notes):
                        notes.append([])
                    notes[n].append((f, ch, opm.reg[0x28 + ch]))
                    inst[ch], start[ch] = n, f
            opm.advance(end - t)
            t = end
            for ch in range(8):
                amp, pitch, hz, inharmonic = opm.channel(ch)
                p = row[ch]
                if amp > p.amp:
                    p.amp, p.pitch, p.hz, p.inharmonic = (amp, pitch, hz,
                                                          inharmonic)
        for ch in range(8):
            p = row[ch]
            p.keyed = any(opm.ops[b + ch].key
                          for b in OPM_CHAINS[opm.reg[0x20 + ch] & 7])
            p.start, p.inst = start[ch], inst[ch]
        out.append(row)
    return out, notes


def opm_drums(frames, notes):
    """The drum kind of each instrument (None: melodic). A drum keeps
    to one or two pitches, or is inharmonic; then by its pitch,
    brightness and length: kick, snare, hi-hats or cymbal, else a
    (tuned) tom."""
    kinds = []
    for n, hits in enumerate(notes):
        pitches = len({kc for _f, _ch, kc in hits})
        firsts = [frames[f][ch] for f, ch, _kc in hits]
        inharmonic = sum(p.inharmonic for p in firsts) * 2 > len(firsts)
        if not ((pitches <= 2 and len(hits) >= 4)
                or (inharmonic and pitches <= 4)):
            kinds.append(None)
            continue
        # how long a hit lasts: frames until 18dB under its peak
        lengths = []
        for f, ch, _kc in hits:
            peak = frames[f][ch].amp
            g = f
            while (g + 1 < len(frames) and frames[g + 1][ch].start == f
                   and frames[g + 1][ch].amp * 8 > peak):
                g += 1
            lengths.append(g - f + 1)
        lengths.sort()
        length = lengths[len(lengths) // 2]
        pitch = sorted(p.pitch for p in firsts)[len(firsts) // 2]
        hz = sorted(p.hz for p in firsts)[len(firsts) // 2]
        if pitch < OPM_KICK_TOP:
            kind = KICK
        elif not inharmonic:
            kind = TOM
        elif hz < OPM_HAT_HZ:
            kind = SNARE
        else:
            kind = HIHAT if length <= 4 else (OPEN_HIHAT if length <= 15
                                              else CYMBAL)
        kinds.append(kind)
    return kinds


def opm_to_frames(clock, events, length):
    """Render YM2151 writes to 14-byte YM register frames."""
    nframes = max(1, int(length * TICK_HZ + 0.5))
    frames, notes = opm_analyse(clock, events, nframes)
    drums = opm_drums(frames, notes)

    # levels: 3dB a level, the song's loudest moment at 15
    peaks = sorted(max(p.amp for p in row) for row in frames)
    ref = peaks[min(len(peaks) - 1, len(peaks) * 999 // 1000)] or 1.0
    floor = ref * 10 ** (-OPM_FLOOR / 20)

    def level(amp):
        if amp <= floor:
            return 0
        return max(0, min(15, 15 + round(20 * math.log10(amp / ref) / 3)))

    voices = [None, None, None]       # the channel each voice plays
    periods = [0, 0, 0]
    noise = 0
    out = []
    for row in frames:
        # the melodic parts by rank: louder, keyed before a tail, a part
        # already on a voice keeping it; unisons and octave doublings
        # (started together) count once
        parts = []
        for ch, p in enumerate(row):
            if p.inst is None or drums[p.inst] is not None or p.amp <= floor:
                continue
            rank = (20 * math.log10(p.amp / ref) + OPM_KEYED * p.keyed
                    + OPM_HELD * (ch in voices))
            parts.append((rank, ch))
        parts.sort(reverse=True)
        chosen = []
        for rank, ch in parts:
            p = row[ch]
            for c in chosen:
                q = row[c]
                d = abs(p.pitch - q.pitch)
                if abs(p.start - q.start) <= 1 and min(
                        abs(d), abs(d - 12), abs(d - 24)) < 0.5:
                    break
            else:
                chosen.append(ch)
                if len(chosen) == 3:
                    break
        # the two most important parts on voices A and B, each keeping
        # its voice, the third on C
        top = chosen[:2]
        for v in (0, 1):
            if voices[v] not in top:
                voices[v] = None
        for ch in top:
            if ch not in voices[:2]:
                voices[voices.index(None)] = ch
        voices[2] = chosen[2] if len(chosen) == 3 else None

        levels = [0, 0, 0]
        mix = 0x3F
        for v in range(3):
            mix &= ~(1 << v)
            ch = voices[v]
            if ch is None:
                continue
            p = row[ch]
            pitch = p.pitch
            while pitch < NOTE_FLOOR:
                pitch += 12
            periods[v] = _period(pitch)
            levels[v] = level(p.amp)

        # the drum: the most important sounding, a new hit before a tail
        drum = None
        for ch, p in enumerate(row):
            if p.inst is None or drums[p.inst] is None:
                continue
            lv = level(p.amp) + DRUM_KINDS[drums[p.inst]][3]
            if lv <= 0:
                continue
            key = (drums[p.inst] <= TOM, p.start, lv)
            if drum is None or key > drum[0]:
                drum = (key, ch, lv)
        if drum is not None:
            _key, ch, lv = drum
            p = row[ch]
            kind = drums[p.inst]
            k = DRUM_KINDS[kind]
            age = (len(out) - p.start) * SYNTH_HZ // TICK_HZ
            if k[4] and age >= k[1]:
                lv = 0                    # a falling tone is short
            if lv > 0:
                # C, unless it plays a part and A or B is free
                v = 2
                if voices[2] is not None and None in voices:
                    v = voices.index(None)
                if k[4]:
                    if kind == TOM:
                        pitch = p.pitch
                        while pitch < NOTE_FLOOR:
                            pitch += 12
                        period = _period(pitch)
                        sweep = period >> 4
                    else:
                        period, sweep = k[4], k[5]
                    periods[v] = min(period + sweep * age, 0xFFF)
                    mix &= ~(1 << v)
                    mix |= 8 << v
                else:
                    mix |= 1 << v
                    mix &= ~(8 << v)
                    noise = k[0]
                levels[v] = min(15, lv)

        regs = [0] * 14
        for v in range(3):
            regs[2 * v] = periods[v] & 0xFF
            regs[2 * v + 1] = periods[v] >> 8
            regs[8 + v] = levels[v]
        regs[6] = noise
        regs[7] = mix
        out.append(regs)
    return out, drums, notes


def cmd_opm(args):
    clock, events, loop, length = read_vgm(args.input)
    frames, drums, notes = opm_to_frames(clock, events, length)
    looped = loop is not None
    loop_frame = min(int(loop * TICK_HZ + 0.5), len(frames) - 1) \
        if looped else len(frames) - 1
    if not looped:
        frames.append([0] * 7 + [0x3F] + [0] * 6)   # then silence
        loop_frame = len(frames) - 1
    blob = delta_encode(frames, (loop_frame,))
    with open(args.output, "wb") as f:
        f.write(b"STM1")
        f.write(struct.pack(">HHHH", TICK_HZ, len(frames), loop_frame, 0))
        f.write(blob)
    kinds = ("kick", "snare", "clap", "tom", "hi-hat", "open hi-hat",
             "cymbal", "click")
    for n, hits in enumerate(notes):
        if drums[n] is not None and args.verbose:
            print("  drum: instrument %d on channel %s, %d hits: %s"
                  % (n, ",".join(str(c) for c in sorted({h[1] for h in hits})),
                     len(hits), kinds[drums[n]]))
    print("wrote %s (%d frames = %.1fs at %dHz, loop from %d, %d bytes)"
          % (args.output, len(frames), len(frames) / TICK_HZ, TICK_HZ,
             loop_frame, 12 + len(blob)))


def parse_spec(text):
    parts = text.split(":")
    if len(parts) < 3:
        die("bad chunk spec: " + text)
    spec = {"type": parts[0], "id": int(parts[1]), "file": parts[2]}
    for opt in parts[3:]:
        if "=" in opt:
            k, v = opt.split("=", 1)
            if k in ("key", "framew", "first", "last", "gap", "space",
                     "outline"):
                spec[k] = int(v)
            elif k in ("tile", "cell"):
                a, b = v.split("x")
                spec[k] = (int(a), int(b))
            elif k == "depth" and v in ("8", "hi"):
                spec[k] = v
            elif k == "map":
                spec[k] = v
            else:
                die("unknown option " + opt)
        elif opt == "low":
            spec["low"] = True
        elif opt == "prop":
            spec["prop"] = True
        else:
            die("unknown option " + opt)
    if spec["type"] != "font" and any(k in spec for k in
                                      ("prop", "gap", "space", "outline")):
        die("prop, gap=, space= and outline= are for fonts")
    # art of up to 256 colours: the 8-plane chunk, or the ST's made
    # from it
    spec["deep"] = bool(spec.get("depth") or spec.get("low")
                        or "map" in spec)
    key = spec.get("key")
    if spec.get("depth") and (spec.get("low") or "map" in spec):
        die("depth= is the 8-plane chunk; low and map= the ST's: "
            "give them on separate specs")
    if spec.get("depth") == "hi" and spec["type"] == "palette":
        die("a palette over the ST's is its depth=8 palette")
    if spec["deep"] and spec["type"] not in ("surface", "sprite",
                                             "tileset", "palette"):
        die("depth=, low and map= are for surfaces, sprites, tilesets "
            "and palettes")
    if spec.get("low") and key is not None and key > 15:
        die("with low, the key is an ST colour, 0-15")
    if spec.get("depth") == "8" and key == 16:
        die("an 8-plane key cannot be 16: it is STDL_TRANSPARENT there")
    if spec.get("depth") == "hi" and key is not None:
        die("with depth=hi the key is the ST chunk's (low:key=N)")
    return spec


# each builder returns (chunk type, payload): depth= picks the type
BUILDERS = {
    "surface": chunk_surface,
    "palette": chunk_palette,
    "sprite": chunk_sprite,
    "tileset": chunk_tileset,
    "font": chunk_font,
}


def cmd_bank(args):
    chunks = []
    for text in args.spec:
        spec = parse_spec(text)
        if spec["type"] not in BUILDERS:
            die("unknown chunk type " + spec["type"])
        ctype, payload = BUILDERS[spec["type"]](spec)
        chunks.append((ctype, spec["id"], payload))
    dirsize = 8 + 12 * len(chunks)
    off = dirsize
    with open(args.output, "wb") as f:
        f.write(b"STDL" + struct.pack(">HH", 1, len(chunks)))
        for ctype, cid, payload in chunks:
            f.write(struct.pack(">HHII", ctype, cid, off, len(payload)))
            off += len(payload)
        for _ctype, _cid, payload in chunks:
            f.write(payload)
    print("wrote %s (%d chunks, %d bytes)"
          % (args.output, len(chunks), off))


def main():
    ap = argparse.ArgumentParser(prog="stdlconv")
    sub = ap.add_subparsers(dest="cmd", required=True)

    p = sub.add_parser("bmp16", help="quantise image to 4bpp BMP")
    p.add_argument("input")
    p.add_argument("output")
    p.add_argument("--colors", type=int, default=16)
    p.add_argument("--st-palette", action="store_true")
    p.add_argument("--keycolor", metavar="RRGGBB",
                   help="preserve this exact colour as index 15")
    p.set_defaults(func=cmd_bmp16)

    p = sub.add_parser("bmp8", help="quantise images together to 8-bit "
                                    "BMPs sharing one palette (SDL2 "
                                    "add-on, SDL_LoadBMP)")
    p.add_argument("input", nargs="+")
    p.add_argument("-o", "--out-dir", default=".",
                   help="where IN's STEM.BMP goes (default .)")
    p.add_argument("--colors", type=int, default=256,
                   help="palette entries at most, 2-256 (default 256)")
    p.add_argument("--tt", action="store_true",
                   help="snap the palette to a TT's 4 bits a channel")
    p.add_argument("--key", metavar="RRGGBB[=N]",
                   help="this exact colour, and transparent pixels, as "
                        "index N alone (default the last)")
    p.add_argument("--zero", metavar="RRGGBB",
                   help="index 0, the border's register, this colour")
    p.add_argument("--border", metavar="X",
                   help="leave index X (0x10-0xF0) unused and black, for "
                        "STDL_SDL2_SetBorderIndex")
    p.add_argument("--dither", action="store_true",
                   help="Floyd-Steinberg (default none: flat areas stay "
                        "flat)")
    p.add_argument("--pal", metavar="FILE",
                   help="also write the palette alone, r g b 255 an entry")
    p.set_defaults(func=cmd_bmp8)

    p = sub.add_parser("bank", help="build an STDL asset bank")
    p.add_argument("output")
    p.add_argument("spec", nargs="+")
    p.set_defaults(func=cmd_bank)

    p = sub.add_parser("pi1", help="convert image to a Degas PI1 "
                                   "(320x200, 16 colours)")
    p.add_argument("input")
    p.add_argument("output")
    p.set_defaults(func=cmd_pi1)

    p = sub.add_parser("embed", help="embed any file as a C array")
    p.add_argument("input")
    p.add_argument("output")
    p.add_argument("--name", default="embedded_data")
    p.set_defaults(func=cmd_embed)

    p = sub.add_parser("midi",
                       help="render a MIDI file to a YM2149 register "
                            "stream (STM) for STDL_Music")
    p.add_argument("input")
    p.add_argument("output")
    p.add_argument("--loop", type=int, default=0,
                   help="frame to loop back to (default 0)")
    p.set_defaults(func=cmd_midi)

    p = sub.add_parser("opm",
                       help="reduce a YM2151 VGM log to a YM2149 "
                            "register stream (STM) for STDL_Music")
    p.add_argument("input")
    p.add_argument("output")
    p.add_argument("-v", "--verbose", action="store_true",
                   help="list the instruments taken for drums")
    p.set_defaults(func=cmd_opm)

    p = sub.add_parser("wav",
                       help="convert WAV (incl. MS ADPCM) to u8 mono "
                            "PCM at an exact STE DMA rate")
    p.add_argument("input")
    p.add_argument("output")
    p.add_argument("--rate", type=int, default=12517,
                   help="6258, 12517, 25033 or 50066 (default 12517)")
    p.set_defaults(func=cmd_wav)

    args = ap.parse_args()
    args.func(args)


if __name__ == "__main__":
    main()
