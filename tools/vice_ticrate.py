#!/usr/bin/env python3
"""Measure the original's game-loop tic rate, per speed setting, out of VICE.

The port's speed table was derived from one audio measurement of the *title*
theme.  The title loop is raster-locked and does different work per pass than
the game loop, so that number was never evidence about in-game speed --
docs/FIDELITY.md lists verifying it as the top open item.  This measures the
game loop itself.

Method: a monitor tracepoint on $BA52 (the game loop's INC $0C, once per
pass -- see dis6502.py --listing --from BA2D --to BA65).  VICE prints an
absolute cycle counter at the end of every trace line, so consecutive hits
give exact per-pass cycle deltas.  NTSC phi2 is 1022727 Hz; rate = phi2/delta.

The speed setting lives in $86 (0=Beginner .. 3=Expert; sub_B183 spins
($86 EOR 3)*8 inner iterations, so 0 is slowest).  The poke is placed *after*
the first traced pass, so if game init overwrote it the settings would all
measure alike -- the summary prints all four so that failure mode is visible.

The title loop is measured the same way at $A998 (once per title frame, the
anchor tools/dump_title.mon uses).

Usage (Windows, from the repo root):
    python tools/vice_ticrate.py                 # all four settings + title
    python tools/vice_ticrate.py --setting 0     # one setting
    python tools/vice_ticrate.py --title-only
    python tools/vice_ticrate.py --seconds 300   # emulated seconds per run

VICE quirks honoured here (see the vice-must-run-ntsc notes): NTSC always,
monitor scripts end in `x` never `quit`, the cartridge path must be
space-free, -warp is fine because we count emulated cycles, not wall time.
"""

import argparse
import os
import re
import statistics
import subprocess
import sys
import tempfile

PHI2_NTSC = 1022727  # Hz

DEFAULT_XVIC = r"G:\LoopyShamus\vice\xvic.exe"
DEFAULT_CART = r"G:\LoopyShamus\vice\shamus.a0"

GAME_ANCHOR = "ba52"   # INC $0C, once per game-loop pass
TITLE_ANCHOR = "a998"  # once per title frame (dump_title.mon's anchor)

SETTING_NAMES = ["Beginner", "Novice", "Advanced", "Expert"]

# The trace line VICE emits at each hit; the last field is the absolute
# emulated cycle count.
CYCLE_RE = re.compile(r"^\.C:[0-9a-f]{4}\s.*?(\d+)\s*$")


def game_mon_script(setting, log_path):
    """Skip the title (the recipe proven in tools/vice_skiptitle.mon), run one
    full pass so game init is behind us, pin $86, then trace."""
    return "\n".join([
        "r pc=b951",
        "until $b954",
        "r pc=b957",           # skip sub_A8A1, the title's joystick wait
        f"until ${GAME_ANCHOR}",  # one whole pass: init cannot overwrite $86 now
        f"> 0086 {setting:02x}",
        f'logname "{log_path}"',
        "log on",
        f"tr exec {GAME_ANCHOR}",
        "x",
    ]) + "\n"


def title_mon_script(log_path):
    """Trace the title loop itself; nothing skipped, nothing poked."""
    return "\n".join([
        f'logname "{log_path}"',
        "log on",
        f"tr exec {TITLE_ANCHOR}",
        "x",
    ]) + "\n"


def run_vice(xvic, cart, mon_text, cycles, workdir):
    mon_path = os.path.join(workdir, "ticrate.mon")
    with open(mon_path, "w") as f:
        f.write(mon_text)
    cmd = [
        xvic, "-model", "vic20ntsc", "-ntsc", "-warp",
        "-initbreak", "0xB951",
        "-moncommands", mon_path,
        "-limitcycles", str(cycles),
        "-cartA", cart,
    ]
    # xvic exits nonzero on -limitcycles; that is its normal end.
    subprocess.run(cmd, capture_output=True, cwd=workdir)


def parse_cycles(log_path):
    stamps = []
    with open(log_path, "r", errors="replace") as f:
        for line in f:
            m = CYCLE_RE.match(line.rstrip())
            if m:
                stamps.append(int(m.group(1)))
    return stamps


def summarize(name, stamps):
    if len(stamps) < 10:
        print(f"{name}: only {len(stamps)} trace hits -- run too short or "
              f"the tracepoint never fired; not summarizing.")
        return None
    deltas = [b - a for a, b in zip(stamps, stamps[1:])]
    deltas = [d for d in deltas if d > 0]
    deltas.sort()
    n = len(deltas)
    med = statistics.median(deltas)
    mean = statistics.fmean(deltas)
    p5 = deltas[max(0, int(n * 0.05) - 1)]
    p95 = deltas[min(n - 1, int(n * 0.95))]
    # Whole-run rate counts every pass including outliers (deaths, respawns);
    # the median rate is the steady-state cadence.
    span = stamps[-1] - stamps[0]
    rate_all = (len(stamps) - 1) * PHI2_NTSC / span
    rate_med = PHI2_NTSC / med
    print(f"{name}: {n + 1} passes")
    print(f"  cycles/pass  median {med:.0f}  mean {mean:.0f}  "
          f"p5 {p5}  p95 {p95}  (spread p5..p95 "
          f"{100.0 * (p95 - p5) / med:.1f}% of median)")
    print(f"  tics/s       median-based {rate_med:.2f}   "
          f"whole-run {rate_all:.2f}")
    print(f"  tics/10s     median-based {round(rate_med * 10)}   "
          f"whole-run {round(rate_all * 10)}")
    return rate_med


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--xvic", default=DEFAULT_XVIC)
    ap.add_argument("--cart", default=DEFAULT_CART)
    ap.add_argument("--seconds", type=int, default=300,
                    help="emulated seconds per run (default 300)")
    ap.add_argument("--setting", type=int, choices=range(4),
                    help="measure one setting only")
    ap.add_argument("--title-only", action="store_true")
    ap.add_argument("--keep-logs", metavar="DIR",
                    help="keep raw trace logs in DIR")
    args = ap.parse_args()

    if " " in args.cart:
        sys.exit("cartridge path must not contain spaces (xvic argument "
                 "splitting) -- copy it somewhere space-free first")

    cycles = args.seconds * PHI2_NTSC
    settings = [] if args.title_only else (
        [args.setting] if args.setting is not None else [0, 1, 2, 3])
    rates = {}

    with tempfile.TemporaryDirectory() as tmp:
        outdir = args.keep_logs or tmp
        os.makedirs(outdir, exist_ok=True)
        for s in settings:
            log = os.path.join(outdir, f"ticrate_game_{s}.log")
            run_vice(args.xvic, args.cart,
                     game_mon_script(s, log.replace("\\", "/")),
                     cycles, outdir)
            rates[SETTING_NAMES[s]] = summarize(
                f"{SETTING_NAMES[s]} ($86={s})", parse_cycles(log))
        if args.title_only or args.setting is None:
            log = os.path.join(outdir, "ticrate_title.log")
            run_vice(args.xvic, args.cart,
                     title_mon_script(log.replace("\\", "/")),
                     cycles, outdir)
            rates["Title"] = summarize("Title loop", parse_cycles(log))

    good = {k: v for k, v in rates.items() if v}
    if len(good) > 1:
        print("\nSummary (median-based):")
        for k, v in good.items():
            print(f"  {k:<10} {v:6.2f} tics/s   {round(v * 10):4d} tics/10s")


if __name__ == "__main__":
    main()
