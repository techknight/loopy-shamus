#!/usr/bin/env python3
"""Measure motion cadence from a 60 fps gameplay capture.

Works on any 60 fps recording -- the reference VICE playthrough, a LoopyMSE
window capture, or filmed hardware -- so the same numbers can be read off the
original and the port and compared directly.

The signal: Shamus XOR-erases and redraws every moving object once per game
tic, and the wall chevrons crawl one step per tic too ($BA04 calls sub_A02D
unconditionally), so the per-frame pixel-difference energy spikes on frames
where a tic landed and is near zero between them.  The fundamental of that
signal is the tic rate.  (The subharmonic-comb handling below existed
because the port itself briefly animated walls every 4th tic; a correct
capture has no comb, but filmed or emulated captures of older builds do,
and the handling is harmless when the teeth are absent.)

Subcommands:
    segments <video>            detect edit cuts and fades, list clean spans
    ticrate  <video> [--start S --end S] [--rect x,y,w,h]
                                tic rate per clean span (autocorrelation +
                                spectrum peaks of the diff-energy signal)

Frames are streamed out of ffmpeg as grayscale rawvideo, downscaled in
ffmpeg; nothing is written to disk.
"""

import argparse
import json
import subprocess
import sys

import numpy as np

ANALYSIS_W = 480  # downscale target; cadence survives any reasonable scale


def probe(video):
    out = subprocess.run(
        ["ffprobe", "-v", "error", "-select_streams", "v:0",
         "-show_entries", "stream=width,height,r_frame_rate",
         "-show_entries", "format=duration", "-of", "json", video],
        capture_output=True, text=True, check=True).stdout
    j = json.loads(out)
    st = j["streams"][0]
    num, den = st["r_frame_rate"].split("/")
    fps = float(num) / float(den)
    return int(st["width"]), int(st["height"]), fps, float(j["format"]["duration"])


def diff_signal(video, start=None, end=None, rect=None):
    """Stream the video, return (per-frame mean |diff|, per-frame mean luma)."""
    w, h, fps, dur = probe(video)
    vf = []
    if rect:
        x, y, rw, rh = rect
        vf.append(f"crop={rw}:{rh}:{x}:{y}")
        w, h = rw, rh
    scale = min(1.0, ANALYSIS_W / w)
    aw, ah = max(2, int(w * scale) & ~1), max(2, int(h * scale) & ~1)
    vf.append(f"scale={aw}:{ah}")
    cmd = ["ffmpeg", "-v", "error"]
    if start:
        cmd += ["-ss", str(start)]
    cmd += ["-i", video]
    if end:
        cmd += ["-t", str(end - (start or 0))]
    cmd += ["-vf", ",".join(vf), "-f", "rawvideo", "-pix_fmt", "gray", "-"]
    proc = subprocess.Popen(cmd, stdout=subprocess.PIPE)
    frame_bytes = aw * ah
    diffs, lumas = [], []
    prev = None
    while True:
        buf = proc.stdout.read(frame_bytes)
        if len(buf) < frame_bytes:
            break
        f = np.frombuffer(buf, dtype=np.uint8).astype(np.int16)
        lumas.append(float(f.mean()))
        if prev is not None:
            diffs.append(float(np.abs(f - prev).mean()))
        prev = f
    proc.stdout.close()
    proc.wait()
    return np.array(diffs), np.array(lumas), fps


def find_segments(diffs, lumas, fps):
    """Clean spans between edit cuts and fades.

    A cut is a diff spike far above even the busiest ordinary frames -- the
    threshold hangs off the upper tail (p99), not the median, because the
    signal is bimodal: idle frames are near zero and wall-animation tics are
    routinely 10-20, and a median-relative or absolute floor reads every wall
    tic as a cut on a clean emulator capture.  A fade is luma sagging toward
    black, which is what the reference video's edits do.
    """
    n = len(diffs)
    p99 = np.percentile(diffs, 99) if n else 0.0
    cut = diffs > max(8.0, 4.0 * p99)
    dark = lumas[1:] < max(2.0, 0.15 * np.median(lumas))
    bad = cut | dark
    guard = int(fps / 2)
    bad_dil = np.zeros(n, dtype=bool)
    for i in np.flatnonzero(bad):
        bad_dil[max(0, i - guard):i + guard] = True
    segs, s = [], None
    for i in range(n):
        if not bad_dil[i] and s is None:
            s = i
        elif bad_dil[i] and s is not None:
            segs.append((s, i)); s = None
    if s is not None:
        segs.append((s, n))
    return [(a, b) for a, b in segs if (b - a) >= fps * 5]


def cadence(sig, fps):
    """Tic rate from the spectrum of the diff-energy signal.

    The signal is an impulse train at the tic rate, amplitude-modulated every
    4th impulse by the wall animation, so the spectrum carries its strongest
    line at the tic rate itself with a subharmonic comb at rate/4 under it.
    Take the strongest line in the plausible band, then make sure it is the
    fundamental and not a subharmonic: if an integer multiple of it also
    carries a strong line, the multiple wins.
    """
    x = sig - sig.mean()
    if len(x) < int(fps):
        return None
    spec = np.abs(np.fft.rfft(x * np.hanning(len(x))))
    freqs = np.fft.rfftfreq(len(x), 1.0 / fps)
    # Tic rates run ~12/s (Beginner, full room) to ~60/s (Expert title).
    band = (freqs > 2.0) & (freqs < 45.0)
    bidx = np.flatnonzero(band)
    if not len(bidx):
        return None
    peak = bidx[int(np.argmax(spec[bidx]))]

    def line_idx(f):
        i = int(round(f * len(x) / fps))
        if i < 1 or i + 1 >= len(spec):
            return None
        return i - 1 + int(np.argmax(spec[i - 1:i + 2]))

    # An impulse train carries strong lines at every multiple of its rate,
    # so the strongest line can land on a harmonic; the fundamental is the
    # *lowest* strong line, never a higher one. Check the halves, thirds and
    # quarters of the winner and take the smallest that still carries weight.
    for k in (4, 3, 2):
        f = freqs[peak] / k
        i = line_idx(f) if f > 2.0 else None
        if i is not None and spec[i] >= 0.6 * spec[peak]:
            peak = i
            break

    # One exception: when almost nothing moves per tic -- an idle stretch --
    # the diff signal is the *wall animation*, which steps every 4th tic, and
    # its spectrum is a comb at f, 2f, 3f, 4f with near-equal teeth. There
    # the tic rate is the comb's 4th tooth, not its first.
    f = freqs[peak]
    teeth = [line_idx(f * m) for m in (2, 3, 4)]
    if all(i is not None and spec[i] >= 0.55 * spec[peak] for i in teeth):
        peak = teeth[-1]

    # Parabolic refinement on the spectral line.
    a, b, c = spec[peak - 1], spec[peak], spec[peak + 1]
    denom = a - 2 * b + c
    shift = 0.5 * (a - c) / denom if abs(denom) > 1e-12 else 0.0
    f0 = (peak + float(np.clip(shift, -1, 1))) * fps / len(x)

    strength = float(spec[peak] / (np.median(spec[bidx]) + 1e-12))
    top = sorted(zip(spec[bidx], freqs[bidx]), reverse=True)[:6]
    return f0, strength, [(round(f, 2), round(float(m), 1)) for m, f in top]


def parse_rect(s):
    return tuple(int(v) for v in s.split(","))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("cmd", choices=["segments", "ticrate"])
    ap.add_argument("video")
    ap.add_argument("--start", type=float)
    ap.add_argument("--end", type=float)
    ap.add_argument("--rect", type=parse_rect,
                    help="x,y,w,h crop in source pixels")
    args = ap.parse_args()

    diffs, lumas, fps = diff_signal(args.video, args.start, args.end, args.rect)
    if abs(fps - 60.0) > 0.5:
        print(f"warning: {fps:.3f} fps, not 60 -- rates are still correct "
              f"(computed against the real fps) but frame counts differ",
              file=sys.stderr)
    base = args.start or 0.0

    segs = find_segments(diffs, lumas, fps)
    if args.cmd == "segments":
        for a, b in segs:
            print(f"{base + a / fps:8.2f} .. {base + b / fps:8.2f}  "
                  f"({(b - a) / fps:6.1f} s)")
        print(f"{len(segs)} clean segments "
              f"of {len(diffs) / fps:.1f} s analysed")
        return

    print(f"{'span (s)':>20}  {'tics/s':>7}  {'snr':>5}   spectrum peaks Hz(mag)")
    rates = []
    for a, b in segs:
        r = cadence(diffs[a:b], fps)
        if r is None:
            continue
        rate, snr, top = r
        rates.append(rate)
        spans = f"{base + a / fps:8.2f}..{base + b / fps:8.2f}"
        peaks = "  ".join(f"{f}({m})" for f, m in top[:4])
        print(f"{spans:>20}  {rate:7.2f}  {snr:5.0f}   {peaks}")
    if rates:
        print(f"\nmedian tic rate over {len(rates)} segments: "
              f"{np.median(rates):.2f} tics/s")


if __name__ == "__main__":
    main()
