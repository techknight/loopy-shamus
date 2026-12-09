#!/usr/bin/env python3
"""Compare the port's screen and colour RAM against the original's, cell by cell.

Run tools/dump_rooms.py first to get the original's side.

Only the *shared* cells are compared, and it is worth being precise about which
those are:

  screen  the two wall codes ($FE, $FF) and the cells a room clears to 0.
          Everything else is a framebuffer cell whose code is just its own
          storage offset, identical by construction, and comparing it would
          only prove shamus_vic_reset agrees with itself.

  colour  every cell, low nybble only. VIC colour RAM is four bits wide and
          the high nybble reads back as bus noise. The low nybble is one
          foreground per cell and nothing else writes it, so this checks the
          per-room wall colours (sub_A358 and sub_A369) and the item and
          inventory cells (loc_A273, loc_A31B, loc_A229) in one go.

A mismatch here is a real rendering bug. This is how the horizontal walls were
found to be a cell short in every room: the golden fingerprint had been holding
that wrong rendering stable since the rooms were first drawn, because a
fingerprint pins the renderer against itself.

Usage:
    python3 tools/compare_cells.py --orig build/orig_cells --host ./shamushost
"""

import argparse
import os
import subprocess
import sys

COLS = 22
CELLS = 242
WALLS = (0xFE, 0xFF)


def load(path):
    with open(path, "rb") as f:
        data = f.read()
    # VICE's `save` writes a two-byte load address first.
    return list(data[2:2 + CELLS])


def host_cells(host, room, items):
    out = subprocess.run([host, "cells", str(room), str(items)],
                         capture_output=True, text=True, check=True).stdout
    screen = colour = None
    for line in out.splitlines():
        parts = line.split()
        if parts and parts[0] == "screen":
            screen = [int(v, 16) for v in parts[1:]]
        elif parts and parts[0] == "colour":
            colour = [int(v, 16) for v in parts[1:]]
    return screen, colour


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--orig", required=True)
    ap.add_argument("--host", default="./shamushost")
    ap.add_argument("--items", type=lambda s: int(s, 0), default=0,
                    help="the $88 value the original was dumped with")
    ap.add_argument("--verbose", action="store_true")
    args = ap.parse_args()

    rooms = sorted({int(n.split("_")[1], 16)
                    for n in os.listdir(args.orig) if n.endswith("_screen.bin")})
    if not rooms:
        sys.exit("no dumps in %s -- run tools/dump_rooms.py first" % args.orig)

    bad = 0
    for room in rooms:
        base = os.path.join(args.orig, "room_%02X" % room)
        o_screen = load(base + "_screen.bin")
        o_colour = load(base + "_colour.bin")
        p_screen, p_colour = host_cells(args.host, room, args.items)

        s_diff = [i for i in range(CELLS)
                  if (o_screen[i] in WALLS or p_screen[i] in WALLS or
                      o_screen[i] == 0 or p_screen[i] == 0)
                  and o_screen[i] != p_screen[i]]
        # VIC colour RAM is four bits wide. The high nybble is whatever the
        # bus happened to be holding and reads back as noise, so only the low
        # nybble is real.
        c_diff = [i for i in range(CELLS)
                  if (o_colour[i] & 0x0F) != (p_colour[i] & 0x0F)]

        status = "ok" if not (s_diff or c_diff) else "DIFFERS"
        print("room %2d ($%02X): screen %2d differ, colour %2d differ   %s"
              % (room, room, len(s_diff), len(c_diff), status))
        if s_diff or c_diff:
            bad += 1
        for i in (s_diff if args.verbose else s_diff[:6]):
            print("    screen cell %3d (row %d col %2d): original %02X, "
                  "port %02X" % (i, i // COLS, i % COLS,
                                 o_screen[i], p_screen[i]))
        for i in (c_diff if args.verbose else c_diff[:6]):
            print("    colour cell %3d (row %d col %2d): original %02X, "
                  "port %02X" % (i, i // COLS, i % COLS,
                                 o_colour[i], p_colour[i]))

    print("\n%d of %d rooms differ" % (bad, len(rooms)))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
