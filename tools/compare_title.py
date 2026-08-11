#!/usr/bin/env python3
"""Compare the title screen's framebuffer against the original's, pixel for pixel.

The title is the one screen in the game that can be compared this way: it is
drawn entirely from fixed data, so unlike a game screen it does not depend on
the RNG or on where anything has walked. That makes it a pixel-exact check on
the XOR plotter, the character-ROM text path, the legend, and the animated
icons -- none of which a screen-RAM comparison can see, because all of it lives
in the character generator rather than in screen codes.

It has already earned its keep twice. It found "Robo-Droids" missing its s,
because the name lengths in tools/extract_text.py were a transcription and one
was short. And it found every animated sprite in the game being drawn from the
wrong address, because tools/extract_gfx.py had converted frame-table targets
to block indices with a truncating divide and not one of those targets is
block-aligned.

Three regions are compared separately, because two of them depend on counters
whose phase the port does not reproduce:

  static text   the credits, the eight legend names and the difficulty name.
                Depends on nothing; must match exactly, always.

  icon columns  the eight animated legend icons, x 0-15. Depends on $0C, so
                run the port to the same frame count the dump was taken at.

  walker band   the two figures walking along the bottom, y >= $A0. Depends on
                *both* $0A (position) and $0C (which frame of the walk), and
                the original's two run at a relative phase set by whatever $0C
                held when the title was entered -- which is arbitrary. The port
                ties them together, so this region can be brought close but not
                to zero. That is a phase artefact, not a rendering difference.

Get the original's side with a VICE monitor script that breaks in the title
loop at $A998 -- after the player is drawn -- and dumps $1000-$1FFF plus zero
page, so the two counters come with it. tools/dump_title.mon does that.

Usage:
    python3 tools/compare_title.py --chargen title_chargen.bin --zp title_zp.bin
"""

import argparse
import subprocess
import sys

COLS, ROWS = 22, 11
CELL_BYTES = 16
CELLS = 242


def cell(col, row):
    """Screen code for a cell, in the column-major numbering the VIC uses."""
    return col * ROWS + row


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--chargen", required=True)
    ap.add_argument("--zp", required=True)
    ap.add_argument("--host", default="./shamushost")
    args = ap.parse_args()

    orig = open(args.chargen, "rb").read()[2:]
    zraw = open(args.zp, "rb").read()
    zbase, zp = zraw[0] | (zraw[1] << 8), zraw[2:]
    frames, walk = zp[0x0C - zbase], zp[0x0A - zbase]
    print("original: $0C = %d (icons), $0A = %d (walker)" % (frames, walk))

    out = subprocess.run([args.host, "title", str(frames)],
                         capture_output=True, text=True, check=True
                         ).stdout.splitlines()
    port = [int(v, 16) for v in out[1].split()[1:]]
    print("port:     %s\n" % out[0])

    icons = {cell(c, r) for c in (0, 1) for r in range(ROWS)}
    walker = {cell(c, 10) for c in range(COLS)}
    static = set(range(CELLS)) - icons - walker

    bad = 0
    for name, cells, must_match in (("static text", static, True),
                                    ("icon columns", icons, True),
                                    ("walker band", walker, False)):
        same = diff = 0
        for c in cells:
            for b in range(CELL_BYTES):
                i = c * CELL_BYTES + b
                if i >= len(orig) or i >= len(port):
                    continue
                if orig[i] == port[i]:
                    same += 1
                else:
                    diff += 1
        note = ""
        if diff and not must_match:
            note = "  (phase; see the module docstring)"
        elif diff:
            note = "  MISMATCH"
            bad += 1
        print("%-13s %4d bytes, %4d identical, %4d differing%s"
              % (name, same + diff, same, diff, note))

    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
