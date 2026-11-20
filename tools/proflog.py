#!/usr/bin/env python3
#
# Shamus for the Casio Loopy
#
"""Read a PROFILE=1 build's log out of a dump of the cartridge's SRAM.

    python3 tools/proflog.py SAVE [--boot N | --every-boot] [--all]
                                  [--stopwatch SECONDS] [--vs OTHER]

A PROFILE=1 or PROFFINE=1 cartridge logs every window of its border readout
(64 presented frames) into SRAM, with what the game was doing over it and a
few moments: START pressed, a game begun, a life lost, a new level, back to
the title (platform/lp_proflog.c). Each power-on is a boot of its own; the
log is only wiped by a build with another layout. Dump the SRAM (or take
LoopyMSE's .sav, beside the ROM) and run this.

  --boot N         report boot N (default: the last one that logged a window)
  --every-boot     report every boot kept
  --all            list every window, not only the grouped table
  --stopwatch S    optional: the seconds a stopwatch measured between the
                   boot's first and last press of START, to check the
                   console's clock against it (the display's field rate
                   already checks it; see FIDELITY.md)
  --vs OTHER       the same situations from another log (LoopyMSE's, say)
                   beside this one's

The log is found by its magic, "SHLG", anywhere in the file, so a dump with
a header of its own works; a dump whose 16-bit words are swapped is
recognised and swapped back. Values are big-endian (SH-1).

Times are in milliseconds a presented frame, the means of the windows' own
means. UPD the game's tics, CMP the compose, BLT the blit, WAI the wait for
the flip, MAX the window's worst UPD + CMP + BLT. PRS is frames presented per
100 fields, TIC clock ticks per 100 fields (834 keeps time), lost the share
of 2 ms ticks the interrupt alone would have missed (the console's free-
running counter keeps them; under LoopyMSE nothing is lost).
"""
import struct
import sys

MAGIC = b"SHLG"
HDR = ">4sHHHHHHIIII"
BOOT = ">IIIHBB"
MARK = ">IHBB"
REC = ">IIIHH4HH3HHHHB3BBBBBBBbBBB"
WINDOW = 64
FINE_PER_MS = 2000
TICK_FINE = 2 * FINE_PER_MS
# Ticks per 100 NTSC fields of 16.683 ms: what TIC reads on a true clock.
TIC_NTSC = 100 * 16.6833 / 2

SPEED = ["Beginner", "Novice", "Advanced", "Expert"]
LEVEL = ["level 1", "level 2", "the Lair"]
MARKS = {1: "START", 2: "game begun", 3: "back to the title", 4: "life lost",
         5: "new level"}

ST_TITLE, ST_PLAY, ST_DYING, ST_FANFARE, ST_SHADOW = 1, 2, 4, 8, 16
F_FINE, F_AUTOPILOT, F_COUNTER, F_ONEWAIT = 1, 2, 4, 8


def find_log(data):
    at = data.find(MAGIC)
    if at >= 0:
        return data, at
    if len(data) % 2:
        data += b"\0"
    sw = bytearray(len(data))
    sw[0::2] = data[1::2]
    sw[1::2] = data[0::2]
    sw = bytes(sw)
    at = sw.find(MAGIC)
    if at >= 0:
        print("(the dump's 16-bit words were swapped; read swapped back)")
        return sw, at
    sys.exit("no SHLG log in this file: not a PROFILE=1 build's SRAM?")


def read(path):
    data, at = find_log(open(path, "rb").read())
    (_, version, rec, cap, boot_cap, mark_cap, tick_us, nboots, nmarks,
     count, _) = struct.unpack_from(HDR, data, at)
    if version != 1:
        sys.exit("log version %d: this reader knows 1" % version)
    if rec != struct.calcsize(REC):
        sys.exit("record size %d, expected %d" % (rec, struct.calcsize(REC)))
    if tick_us != 2000:
        sys.exit("a tick of %d us: this reader knows 2000" % tick_us)
    boot_off = at + struct.calcsize(HDR)
    mark_off = boot_off + boot_cap * struct.calcsize(BOOT)
    rec_off = mark_off + mark_cap * struct.calcsize(MARK)
    if rec_off + cap * rec > len(data):
        sys.exit("the dump ends inside the log")

    boots = []
    for b in range(max(0, nboots - boot_cap), nboots):
        build, first, now, num, flags, _ = struct.unpack_from(
            BOOT, data, boot_off + (b % boot_cap) * 16)
        if num != b & 0xFFFF:
            continue                    # overwritten as it was being written
        boots.append(dict(n=b, build=build, first=first, now=now, flags=flags,
                          wins=[], marks=[]))
    by_num = {b["n"]: b for b in boots}

    marks = []
    for m in range(max(0, nmarks - mark_cap), nmarks):
        tick, boot, what, arg = struct.unpack_from(MARK, data, mark_off + (m % mark_cap) * 8)
        marks.append((boot, tick, what, arg))

    wins = []
    for w in range(max(0, count - cap), count):
        v = struct.unpack_from(REC, data, rec_off + (w % cap) * rec)
        r = dict(n=w, tick=v[0], fine=v[1], runs=v[2], ticks=v[3], fields=v[4],
                 ph=list(v[5:9]), max=v[9], wph=list(v[10:13]), tics=v[13],
                 bands=v[14], gap=v[15], over=v[16], multi=list(v[17:20]),
                 boot=v[20], state=v[21], level=v[22], room=v[23], speed=v[24],
                 enemies=v[25], lives=v[26], shots=v[27], title=v[28],
                 still=v[29])
        wins.append(r)

    # A window belongs to the boot whose first window it is at or past.
    order = sorted(boots, key=lambda b: b["n"])
    for r in wins:
        owner = None
        for b in order:
            if b["first"] <= r["n"]:
                owner = b
        if owner is not None and owner["n"] & 0xFF == r["boot"]:
            owner["wins"].append(r)
    for boot, tick, what, arg in marks:
        for b in order:
            if b["n"] & 0xFFFF == boot:
                b["marks"].append((tick, what, arg))
    return dict(count=count, cap=cap, nboots=nboots, boots=order, nmarks=nmarks,
                mark_cap=mark_cap, by_num=by_num)


def clock(ticks):
    s = ticks * 2 / 1000.0
    return "%d:%05.2f" % (s // 60, s % 60)


def flags_text(f):
    out = ["PROFFINE" if f & F_FINE else "PROFILE"]
    if f & F_AUTOPILOT:
        out.append("AUTOPILOT")
    out.append("clock on the free-running counter" if f & F_COUNTER
               else "clock counting interrupts")
    out.append("cartridge at one wait state" if f & F_ONEWAIT
               else "cartridge at the BIOS's two wait states")
    return ", ".join(out)


def situation(r):
    """What most of the window's frames were: the title, a death or a
    fanfare, or play, by level and speed."""
    st = r["state"]
    if r["title"] * 2 > WINDOW:
        return "title, %s" % SPEED[r["speed"] & 3]
    lvl = LEVEL[r["level"]] if r["level"] < 3 else "level %d" % r["level"]
    if r["still"] * 2 > WINDOW:
        return "%s, %s" % (lvl, "fanfare" if st & ST_FANFARE else "dying")
    return "%s, %s" % (lvl, SPEED[r["speed"] & 3])


def secs(r):
    return r["fine"] / FINE_PER_MS / 1000.0


def stats(rs):
    k = len(rs)
    mean = lambda f: sum(f(r) for r in rs) / k
    fields = sum(r["fields"] for r in rs)
    ticks = sum(r["ticks"] for r in rs)
    t = sum(secs(r) for r in rs)
    return dict(
        n=k,
        ph=[mean(lambda r, i=i: r["ph"][i]) / 10.0 for i in range(4)],
        max=mean(lambda r: r["max"]) / 10.0,
        maxmax=max(r["max"] for r in rs) / 10.0,
        over=100.0 * sum(r["over"] for r in rs) / (WINDOW * k),
        prs=100.0 * WINDOW * k / fields if fields else 0.0,
        tic=100.0 * sum(r["fine"] for r in rs) / TICK_FINE / fields if fields else 0.0,
        lost=100.0 * (ticks - sum(r["runs"] for r in rs)) / ticks if ticks else 0.0,
        tps=sum(r["tics"] for r in rs) / t if t else 0.0,
        bands=sum(r["bands"] for r in rs) / (WINDOW * k),
        gap=max(r["gap"] for r in rs) * 2,
        multi=[sum(r["multi"][i] for r in rs) for i in range(3)],
        enemies=mean(lambda r: r["enemies"]),
        secs=t)


HEAD = ("%-26s %4s %5s %5s %5s %5s %5s %5s %5s %4s %5s %5s %5s %4s %5s %4s"
        % ("situation", "win", "UPD", "CMP", "BLT", "WAI", "MAX", "maxM",
           "over%", "PRS", "TIC", "lost%", "tic/s", "bnd", "gapms", "en"))


def row(label, s):
    return ("%-26s %4d %5.1f %5.1f %5.1f %5.1f %5.1f %5.1f %5.1f %4.0f %5.0f %5.1f %5.2f %4.1f %5d %4.1f"
            % (label, s["n"], s["ph"][0], s["ph"][1], s["ph"][2], s["ph"][3],
               s["max"], s["maxmax"], s["over"], s["prs"], s["tic"], s["lost"],
               s["tps"], s["bands"], s["gap"], s["enemies"]))


def groups(rs):
    g = {}
    for r in rs:
        g.setdefault(situation(r), []).append(r)
    return g


def report_boot(b, show_all, stopwatch):
    rs = b["wins"]
    print("boot %d: build %08X, %s" % (b["n"], b["build"], flags_text(b["flags"])))
    print("  ran %s by its clock; %d windows kept (%.0f s)"
          % (clock(b["now"]), len(rs), sum(secs(r) for r in rs)))
    if b["marks"]:
        print("  marks:")
        for tick, what, arg in b["marks"]:
            extra = ""
            if what == 2:
                extra = " (%s)" % SPEED[arg & 3]
            elif what in (3, 5):
                extra = " (%s)" % (LEVEL[arg] if arg < 3 else "level %d" % arg)
            elif what == 4:
                extra = " (room %d)" % arg
            print("    %s  %s%s" % (clock(tick), MARKS.get(what, "mark %d" % what), extra))
    presses = [tick for tick, what, _ in b["marks"] if what == 1]
    if len(presses) >= 2:
        span = (presses[-1] - presses[0]) * 2 / 1000.0
        print("  first to last START: %.2f s by the console's clock" % span)
        if stopwatch:
            err = (span - stopwatch) / stopwatch * 100.0
            print("  the stopwatch said %.2f s: the console's clock is %+.2f%% off"
                  " (a thumb on a stopwatch is good to about 0.2 s)" % (stopwatch, err))
    elif stopwatch:
        print("  --stopwatch needs two presses of START in this boot; it has %d"
              % len(presses))
    if not rs:
        return
    whole = stats(rs)
    print("  over the boot: TIC %.0f per 100 fields (834 keeps time), %.1f%% of ticks"
          " lost by the interrupt alone, the counter %s"
          % (whole["tic"], whole["lost"],
             "keeping them" if b["flags"] & F_COUNTER else "not in use"))
    # Each flip interval is rounded to whole fields, so a counter running
    # fast or slow by up to ~10% moves TIC by the same proportion: the
    # display's field rate checks the clock with no stopwatch. LoopyMSE
    # runs its fields at 60 Hz flat and reads about -0.2% here.
    print("  the clock against the display's field rate (NTSC, 16.683 ms):"
          " %+.2f%%" % ((whole["tic"] / TIC_NTSC - 1.0) * 100.0))
    print("  loop passes that ran 2, 3, 4 tics: %d, %d, %d (4 is the cap; past it time is dropped)"
          % tuple(whole["multi"]))
    if show_all:
        print()
        print("     n   clock  UPD  CMP  BLT  WAI  MAX  (worst U/C/B)  ov PRS  TIC lost tics bnd gap  st lv rm sp en lf sh")
        for r in rs:
            s = stats([r])
            print("%6d %s %4d %4d %4d %4d %4d  (%4d %4d %4d) %3d %3.0f %4.0f %4.1f %4d %3d %3d %3x %2d %2d %2d %2d %2d %2d"
                  % (r["n"], clock(r["tick"]), r["ph"][0], r["ph"][1], r["ph"][2],
                     r["ph"][3], r["max"], r["wph"][0], r["wph"][1], r["wph"][2],
                     r["over"], s["prs"], s["tic"], s["lost"], r["tics"], r["bands"],
                     r["gap"] * 2, r["state"], r["level"], r["room"], r["speed"],
                     r["enemies"], r["lives"], r["shots"]))
        print("  (times in tenths of a ms; gap in ms; st bits: 1 title, 2 play, 4 dying,"
              " 8 fanfare, 16 a Shadow)")
    print()
    print("  ms a presented frame; over% = frames whose UPD+CMP+BLT passed a field,"
          " bnd = bands blitted a frame, gapms = the longest pass, en = enemies alive")
    print("  " + HEAD)
    g = groups(rs)
    for label in sorted(g):
        print("  " + row(label, stats(g[label])))
    print("  " + row("ALL", whole))


def compare(con, other):
    print()
    print("against the other log (this one first; ms a frame, tics a second):")
    print("  %-26s %9s %11s %11s %11s %11s %11s %11s"
          % ("situation", "windows", "UPD", "CMP", "BLT", "MAX", "PRS", "tic/s"))
    a, b = groups(con), groups(other)
    for label in sorted(set(a) & set(b)):
        x, y = stats(a[label]), stats(b[label])
        print("  %-26s %4d/%-4d %5.1f/%-5.1f %5.1f/%-5.1f %5.1f/%-5.1f %5.1f/%-5.1f %5.0f/%-5.0f %5.2f/%-5.2f"
              % (label, x["n"], y["n"], x["ph"][0], y["ph"][0], x["ph"][1], y["ph"][1],
                 x["ph"][2], y["ph"][2], x["max"], y["max"], x["prs"], y["prs"],
                 x["tps"], y["tps"]))
    only = sorted(set(a) ^ set(b))
    if only:
        print("  in one log only: " + ", ".join(only))


def pick(log, boot):
    if boot is not None:
        b = log["by_num"].get(boot)
        if not b:
            sys.exit("no boot %d kept; the log has %s" % (
                boot, ", ".join(str(x["n"]) for x in log["boots"]) or "none"))
        return [b]
    with_wins = [b for b in log["boots"] if b["wins"]]
    return with_wins[-1:] or log["boots"][-1:]


def main():
    args = sys.argv[1:]
    boot = stopwatch = vs = None
    every = show_all = False
    paths = []
    i = 0
    while i < len(args):
        a = args[i]
        if a in ("--boot", "--stopwatch", "--vs") and i + 1 < len(args):
            if a == "--boot":
                boot = int(args[i + 1])
            elif a == "--stopwatch":
                stopwatch = float(args[i + 1])
            else:
                vs = args[i + 1]
            i += 2
            continue
        if a == "--every-boot":
            every = True
        elif a == "--all":
            show_all = True
        elif a.startswith("--"):
            sys.exit(__doc__)
        else:
            paths.append(a)
        i += 1
    if len(paths) != 1:
        sys.exit(__doc__)

    log = read(paths[0])
    print("%d boots logged (%d kept), %d windows (%d kept, a ring of %d), %d marks"
          % (log["nboots"], len(log["boots"]), log["count"],
             min(log["count"], log["cap"]), log["cap"], log["nmarks"]))
    chosen = log["boots"] if every else pick(log, boot)
    for b in chosen:
        print()
        report_boot(b, show_all, stopwatch)
    if vs:
        other = read(vs)
        theirs = [r for b in pick(other, None) for r in b["wins"]]
        mine = [r for b in chosen for r in b["wins"]]
        if mine and theirs:
            compare(mine, theirs)


if __name__ == "__main__":
    main()
