#!/usr/bin/env python3
"""Extract Shamus's character graphics from the cartridge.

Shamus reprograms the VIC for 8x16 character cells and builds its character
set in RAM at $1000. The glyph data in ROM is stored as 8-byte blocks -- 8x8
hires bitmaps, one bit per pixel, MSB leftmost -- which are copied in pairs to
form the tall cells.

The animation frame tables are 6502 split pointer tables: because the CPU has
no 16-bit load, an address array is kept as a run of high bytes followed by a
run of low bytes, indexed by the same register. Rather than hand-transcribing
those tables, this script finds them, by looking for exactly that shape
pointing into the graphics band. Hand-copied offset tables are the classic way
an extractor silently goes wrong six months later.

Usage:
    python3 tools/extract_gfx.py --report        # what is where
    python3 tools/extract_gfx.py --sheet out.png # every block, as a sheet
    python3 tools/extract_gfx.py --sets outdir/  # one PNG per animation set
    python3 tools/extract_gfx.py --c > gfx.h     # C tables
"""

import argparse
import os
import sys

import vicrom

# The graphics band.
#
# These bounds are PROVISIONAL. They come from eyeballing the ROM map for
# regions that do not disassemble as code, and they are certainly too generous
# at the low end -- the block at $B6C0 is "B6 18 65 09 85 00 A5 01", which
# reads perfectly well as 6502 and not at all as a picture.
#
# The addresses that are actually confirmed graphics are the ones the frame
# tables point at, currently $B739-$B83B. The band is kept wide on purpose so
# the scanner can still find tables pointing at blocks outside that span;
# tightening it is a job for the disassembly, which will say where the code
# ends rather than guessing. Anything reported outside $B739-$B83B should be
# treated as unconfirmed.
GFX_START = 0xB6C0
GFX_END = 0xB950  # exclusive

# The span reachable from a frame table, i.e. the part known to be graphics.
GFX_CONFIRMED_START = 0xB739
GFX_CONFIRMED_END = 0xB83B  # exclusive

BLOCK_SIZE = 8    # one 8x8 hires bitmap

# Where split pointer tables plausibly live: the code band that indexes the
# graphics. Scanning wider than this costs nothing but produces coincidences.
SCAN_START = 0xA000
SCAN_END = GFX_START

MIN_TABLE = 4  # shorter "tables" are overwhelmingly coincidence


def block_addresses():
    return list(range(GFX_START, GFX_END, BLOCK_SIZE))


def decode_block(rom, addr):
    """One 8x8 block as 8 rows of 8 ints (0 or 1)."""
    rows = []
    for b in rom.slice(addr, BLOCK_SIZE):
        rows.append([(b >> (7 - x)) & 1 for x in range(8)])
    return rows


def find_pointer_tables(rom):
    """Locate split pointer tables that address the graphics band.

    Returns a list of (hi_addr, lo_addr, count, [targets]).

    The blocks are not laid out on one global grid -- $B771 and $B7DB are both
    frame-table targets and they are not congruent mod 8 -- so alignment
    against the band start is not a usable test. What does identify a frame
    table is that its entries are consecutive blocks: a constant stride, which
    for 8x8 blocks is 8, or 16 where a set indexes whole 8x16 cells.

    Requiring a constant stride over at least MIN_TABLE entries is strict
    enough to reject coincidental runs while making no assumption about where
    any particular set happens to start.
    """
    hi_bytes = {(a >> 8) for a in range(GFX_START, GFX_END)}
    found = []

    addr = SCAN_START
    while addr < SCAN_END:
        # How long a run of plausible high bytes starts here?
        run = 0
        while (addr + run < SCAN_END
               and rom.byte(addr + run) in hi_bytes):
            run += 1

        matched = 0
        if run >= MIN_TABLE:
            # Try every length from the longest down; the low-byte array is
            # expected to follow immediately.
            for count in range(run, MIN_TABLE - 1, -1):
                hi_addr = addr
                lo_addr = addr + count
                if lo_addr + count > SCAN_END:
                    continue
                try:
                    targets = rom.split_pointers(hi_addr, lo_addr, count)
                except vicrom.RomError:
                    continue
                if not all(GFX_START <= t < GFX_END for t in targets):
                    continue
                strides = {targets[i + 1] - targets[i]
                           for i in range(count - 1)}
                if len(strides) != 1:
                    continue
                stride = strides.pop()
                if stride not in (BLOCK_SIZE, 2 * BLOCK_SIZE):
                    continue
                found.append((hi_addr, lo_addr, count, targets))
                matched = 2 * count
                break

        addr += max(matched, run, 1)

    return found


# ---------------------------------------------------------------------------
# Rendering
# ---------------------------------------------------------------------------

def render_blocks(blocks, cols, scale=1, gap=1):
    """Render a list of decoded blocks into a PIL image."""
    from PIL import Image

    rows = (len(blocks) + cols - 1) // cols
    cell = 8 * scale + gap
    img = Image.new("RGB", (cols * cell + gap, rows * cell + gap), (24, 24, 32))
    px = img.load()

    for i, block in enumerate(blocks):
        bx = gap + (i % cols) * cell
        by = gap + (i // cols) * cell
        for y in range(8):
            for x in range(8):
                colour = (255, 255, 255) if block[y][x] else (0, 0, 0)
                for sy in range(scale):
                    for sx in range(scale):
                        px[bx + x * scale + sx, by + y * scale + sy] = colour
    return img


def ascii_block(block):
    return ["".join("#" if v else "." for v in row) for row in block]


# ---------------------------------------------------------------------------
# Commands
# ---------------------------------------------------------------------------

def cmd_report(rom):
    addrs = block_addresses()
    print("Graphics band $%04X-$%04X: %d bytes, %d blocks of %d"
          % (GFX_START, GFX_END - 1, GFX_END - GFX_START, len(addrs), BLOCK_SIZE))

    blank = sum(1 for a in addrs if all(b == 0 for b in rom.slice(a, BLOCK_SIZE)))
    print("  %d blank, %d with data" % (blank, len(addrs) - blank))

    tables = find_pointer_tables(rom)
    print("\nSplit pointer tables addressing the graphics band: %d found"
          % len(tables))
    for hi_addr, lo_addr, count, targets in tables:
        print("\n  hi $%04X / lo $%04X, %d entries" % (hi_addr, lo_addr, count))
        print("    " + " ".join("$%04X" % t for t in targets))
        # A constant stride is the signature of an animation set laid out
        # back to back.
        if count > 1:
            strides = {targets[i + 1] - targets[i] for i in range(count - 1)}
            if len(strides) == 1:
                print("    stride %d bytes (contiguous frames)" % strides.pop())

    print("\n\nSample blocks")
    print("=" * 72)
    for hi_addr, lo_addr, count, targets in tables:
        print("\n  table at $%04X (%d frames):" % (hi_addr, count))
        arts = [ascii_block(decode_block(rom, t)) for t in targets]
        for row in range(8):
            print("    " + "   ".join(a[row] for a in arts))


def cmd_sheet(rom, path):
    addrs = block_addresses()
    blocks = [decode_block(rom, a) for a in addrs]
    img = render_blocks(blocks, cols=16, scale=4, gap=2)
    img.save(path)
    print("wrote %s (%d blocks, $%04X-$%04X)"
          % (path, len(blocks), GFX_START, GFX_END - 1))


def cmd_sets(rom, outdir):
    os.makedirs(outdir, exist_ok=True)
    tables = find_pointer_tables(rom)
    for hi_addr, lo_addr, count, targets in tables:
        blocks = [decode_block(rom, t) for t in targets]
        img = render_blocks(blocks, cols=count, scale=6, gap=2)
        path = os.path.join(outdir, "set_%04X.png" % hi_addr)
        img.save(path)
        print("wrote %s (%d frames)" % (path, count))


def cmd_c(rom):
    addrs = block_addresses()
    tables = find_pointer_tables(rom)

    print("// Generated by tools/extract_gfx.py -- do not edit.")
    print("//")
    print("// 8x8 hires character blocks from the Shamus VIC-20 cartridge,")
    print("// $%04X-$%04X. One bit per pixel, MSB leftmost, 8 bytes per block."
          % (GFX_START, GFX_END - 1))
    print("// The VIC's 8x16 cells are formed from two of these stacked.")
    print()
    print("#ifndef __SHAMUS_GFX_H__")
    print("#define __SHAMUS_GFX_H__")
    print()
    print("#include <stdint.h>")
    print()
    print("#define SHAMUS_GFX_BLOCKS %d" % len(addrs))
    print("#define SHAMUS_GFX_BLOCK_BYTES %d" % BLOCK_SIZE)
    print()
    print("static const uint8_t shamus_gfx[SHAMUS_GFX_BLOCKS]"
          "[SHAMUS_GFX_BLOCK_BYTES] = {")
    for a in addrs:
        data = rom.slice(a, BLOCK_SIZE)
        print("\t{ %s }, // $%04X"
              % (", ".join("0x%02X" % b for b in data), a))
    print("};")
    print()

    # Frame tables are emitted as the bytes at their own addresses, not as
    # indices into shamus_gfx.
    #
    # They used to be indices, computed as `(target - GFX_START) // 8`. Every
    # one of the four tables in this cartridge points at addresses that are
    # *not* multiples of 8 from the band start -- the Robo-Droid's frames sit
    # one byte past a block boundary and the bullets' three -- so that division
    # silently rounded each frame down to the block below it. Every sprite the
    # game animates was then drawn from an address one to three rows out.
    #
    # find_pointer_tables above says so in as many words: "The blocks are not
    # laid out on one global grid". The scanner knew; the emitter threw it
    # away. Reading the bytes at the address the table actually holds removes
    # the assumption rather than correcting it.
    for hi_addr, lo_addr, count, targets in tables:
        print("// Frame table, hi $%04X / lo $%04X -- the bytes at the"
              % (hi_addr, lo_addr))
        print("// addresses it holds, which are not block-aligned.")
        print("static const uint8_t shamus_frames_%04X[%d]"
              "[SHAMUS_GFX_BLOCK_BYTES] = {" % (hi_addr, count))
        for t in targets:
            print("\t{ %s }, // $%04X"
                  % (", ".join("0x%02X" % b
                               for b in rom.slice(t, BLOCK_SIZE)), t))
        print("};")
        print()

    print("#endif")


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--rom")
    ap.add_argument("--report", action="store_true")
    ap.add_argument("--sheet", metavar="PNG")
    ap.add_argument("--sets", metavar="DIR")
    ap.add_argument("--c", action="store_true")
    args = ap.parse_args()

    try:
        rom = vicrom.load(args.rom)
    except vicrom.RomError as e:
        print("error: %s" % e, file=sys.stderr)
        return 1

    did = False
    if args.report:
        cmd_report(rom)
        did = True
    if args.sheet:
        cmd_sheet(rom, args.sheet)
        did = True
    if args.sets:
        cmd_sets(rom, args.sets)
        did = True
    if args.c:
        cmd_c(rom)
        did = True

    if not did:
        cmd_report(rom)
    return 0


if __name__ == "__main__":
    sys.exit(main())
