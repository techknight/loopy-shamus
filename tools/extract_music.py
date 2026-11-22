#!/usr/bin/env python3
"""Extract Shamus's music from the cartridge.

The note table at $A706 was the obvious candidate for maze data -- it is the
one sizeable data block in the low half of the ROM -- but it is not. It is
music, and the disassembly says so unambiguously: sub_AAA5 reads it as 2-byte
records and writes them straight to the VIC's oscillators.

The player, reconstructed from $AAA5-$AB05:

    $9F  song position, indexes the table as (position * 2)
    $82  tick counter within the current note

    byte 0  ->  VIC_OSC3 and VIC_OSC2   (both get the same value)
    byte 1  ->  VIC_OSC1

    volume is slammed to $0F when a note starts and decremented on every
    tick after, giving a decay envelope rather than a flat gate

    $FF in byte 0 ends the song; the player resets $9F to 0, so it loops

    note length is normally 3 ticks, and 7 at positions $1A, $1F and $24 --
    three deliberately longer notes. The test is $82 & 3 (& 7 for those), but
    the note frame sets $82 to 1, not 0, so the mask comes round after three
    passes, not four. Read as 4 and 8 until 2026-11-21, which played the theme
    at three quarters of its speed; a VICE trace of sub_AAA5 ($AAA5 once a
    tick, $AAC2 once a note) counts 230 notes of 3 ticks and 15 of 7, 144
    ticks to the loop, at every speed setting

    which notes are held: the code compares $9F with $1B, $20 and $25, but
    $9F was incremented when the sounding note started, so it names the note
    after it -- the held ones are $1A, $1F and $24. Taken for $1B, $20 and
    $25 until 2026-11-22, when the owner heard the second part's rhythm as
    wrong; a trace of $AAC7 (A = $9F on each note frame) against the ticks
    between note frames shows exactly those three at 7 ticks

Pitch: the VIC's oscillators divide a fixed clock, so frequency goes as
1/(256-value) and the four voices sit an octave apart:

    f = phi2 / (subdivider * (128 - (value & 127)))

with subdivider 256, 128, 64, 32 for OSC1 to OSC4 and phi2 = 1022727 Hz on
NTSC. Note that `128 - (value & 127)` and `256 - value` are the same number
whenever the enable bit is set, which it is for every note in this song.

That constant used to be left unasserted here, on the grounds that pinning it
down wanted a capture rather than arithmetic. It has since been pinned. Ten
seconds of the title theme were recorded out of VICE

    xvic -model vic20ntsc -ntsc -cartA shamus.a0          -sounddev wav -soundarg music.wav -soundrate 44100          -limitcycles 10000000

(without `-warp`, which suppresses sound), the fundamentals measured by
autocorrelation, and the OSC1 base fitted by least squares over the three
voices at their octave spacing. The fit came out at 4093 Hz against the
arithmetic's 3995 -- 2.4% sharp, about 0.42 of a semitone.

That difference was first put down to the method's accuracy, and the
arithmetic used. It matters more than that: the VIC's register steps are
coarse up here (adjacent values sit about 0.6 of a semitone apart) and several
of the song's values land within a few hundredths of a half semitone, so the
constant decides which semitone they round to. On the arithmetic's constant
the rounding came out wrong in ways the owner heard on a console as discord
(2026-11-21): a whole-tone step played as a semitone, and a melody note an
augmented fifth over its bass where the recording has a sixth. The best single
shift for the song's 19 distinct pitches, the one that puts them nearest the
semitone grid, is +0.47 of a semitone, and it rounds every note exactly as
the recording's +0.42 does -- each distinct register value to a semitone of
its own, in order. Two independent readings agreeing, the recording's
constant is the one used (RECORDED_TUNING below).

Usage:
    python3 tools/extract_music.py                # transcription
    python3 tools/extract_music.py --c > music.h  # C table
"""

import argparse
import math
import sys

import vicrom

SONG_ADDR = 0xA706
SONG_MAX = 0xA760   # exclusive; the terminator is inside this
END_MARKER = 0xFF

# Positions the player holds for 7 ticks instead of 3. $AAA5-$AAB1 compares
# $9F with $1B, $20 and $25 -- one past the sounding note, so these.
LONG_NOTES = {0x1A, 0x1F, 0x24}

TICKS_SHORT = 3
TICKS_LONG = 7

NOTE_NAMES = ["C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"]


def read_song(rom):
    """Return a list of (position, osc23_value, osc1_value)."""
    notes = []
    pos = 0
    addr = SONG_ADDR
    while addr + 1 < SONG_MAX:
        b0 = rom.byte(addr)
        if b0 == END_MARKER:
            break
        notes.append((pos, b0, rom.byte(addr + 1)))
        pos += 1
        addr += 2
    return notes


PHI2 = 1022727.0            # NTSC VIC-20 phi2
SUBDIV = {1: 256, 2: 128, 3: 64, 4: 32}

# The VICE recording's OSC1 base over the arithmetic's: the real voices sound
# this much sharp of phi2 / (subdivider * divisor). See the docstring.
RECORDED_TUNING = 4093.0 / 3995.0


def voice_hz(value, osc):
    """Absolute frequency of an oscillator register value, in Hz.

    See the module docstring for where the constant comes from and how it was
    checked. Value 0 is the oscillator switched off, not a very low note.
    """
    if value == 0:
        return None
    divisor = 128 - (value & 0x7F)
    if divisor <= 0:
        return None
    return PHI2 / (SUBDIV[osc] * divisor)


def midi_note(value, osc):
    """Nearest MIDI note, or 0 for a rest, at the recorded tuning.

    Rounded to the semitone: the VIC's divider is coarse down here and most of
    these notes sit a fifth of a semitone or so off equal temperament, which is
    the original's tuning and not something to preserve on a synth that can
    only play semitones anyway. Which semitone is the question the tuning
    constant answers; see the docstring.
    """
    f = voice_hz(value, osc)
    if f is None:
        return 0
    return int(round(69 + 12 * math.log2(f * RECORDED_TUNING / 440.0)))


def pitch_ratio(value):
    """Relative frequency of an oscillator register value.

    The VIC divides its clock by (256 - value), so a larger value is a higher
    pitch. Value 0 is silence -- the oscillator is off, not playing a very low
    note -- and is reported as a rest.
    """
    if value == 0:
        return None
    divisor = 256 - value
    if divisor <= 0:
        return None
    return 1.0 / divisor


def semitones(ratio, base):
    return 12.0 * math.log2(ratio / base)


def transcribe(notes):
    """Annotate each note with its interval above the song's lowest pitch."""
    ratios = [r for r in (pitch_ratio(v) for _, v, _ in notes) if r]
    ratios += [r for r in (pitch_ratio(v) for _, _, v in notes) if r]
    if not ratios:
        return []
    base = min(ratios)

    out = []
    for pos, v23, v1 in notes:
        entry = {"pos": pos, "osc23": v23, "osc1": v1,
                 "ticks": TICKS_LONG if pos in LONG_NOTES else TICKS_SHORT}
        for key, value in (("s23", v23), ("s1", v1)):
            r = pitch_ratio(value)
            entry[key] = None if r is None else semitones(r, base)
        out.append(entry)
    return out


def name_for(st):
    if st is None:
        return "-"
    rounded = int(round(st))
    return "%-3s%+5.2f" % (NOTE_NAMES[rounded % 12] + str(rounded // 12), st - rounded)


def report(rom):
    notes = read_song(rom)
    entries = transcribe(notes)

    print("Shamus music, $%04X" % SONG_ADDR)
    print("  %d notes, 2 bytes each, terminated by $%02X"
          % (len(notes), END_MARKER))
    print("  player: sub_AAA5; loops on the terminator")
    print("  three held notes at positions %s"
          % ", ".join("$%02X" % p for p in sorted(LONG_NOTES)))
    print()
    print("  pos  raw    ticks  OSC2/3 interval   OSC1 interval")
    print("  " + "-" * 60)
    for e in entries:
        print("  $%02X  %02X %02X  %5d  %-16s %s"
              % (e["pos"], e["osc23"], e["osc1"], e["ticks"],
                 name_for(e["s23"]), name_for(e["s1"])))

    rests = sum(1 for e in entries if e["s23"] is None and e["s1"] is None)
    total_ticks = sum(e["ticks"] for e in entries)
    print("\n  %d rests, %d ticks per loop" % (rests, total_ticks))
    print("\n  Intervals are semitones above the song's lowest pitch. The")
    print("  absolute tuning constant is not asserted -- see the module")
    print("  docstring; it wants a capture from VICE, not arithmetic.")


def emit_c(rom):
    notes = read_song(rom)
    print("// Generated by tools/extract_music.py -- do not edit.")
    print("//")
    print("// Shamus's music, as the original stores it: raw VIC oscillator")
    print("// register values, two per note. Byte 0 drives OSC3 and OSC2,")
    print("// byte 1 drives OSC1. Value 0 is silence.")
    print("//")
    print("// The raw values are kept because they are the source data. The")
    print("// MIDI notes beside them are derived, not a substitute:")
    print("//")
    print("//     f = phi2 / (subdivider * (128 - (value & 127)))")
    print("//")
    print("// with phi2 = %d and subdividers %d and %d for OSC1 and OSC2,"
          % (int(PHI2), SUBDIV[1], SUBDIV[2]))
    print("// taken %.1f%% sharp as a VICE recording of the theme measured."
          % ((RECORDED_TUNING - 1) * 100))
    print("// See tools/extract_music.py for how that constant was pinned.")
    print("//")
    print("// Byte 0 drives OSC2 *and* OSC3, an octave apart, so the melody")
    print("// sounds doubled on the VIC. Only the OSC2 note is emitted; the")
    print("// player adds the one an octave up.")
    print()
    print("#ifndef __SHAMUS_MUSIC_H__")
    print("#define __SHAMUS_MUSIC_H__")
    print()
    print("#include <stdint.h>")
    print()
    print("#define SHAMUS_MUSIC_NOTES %d" % len(notes))
    print("#define SHAMUS_MUSIC_TICKS_SHORT %d" % TICKS_SHORT)
    print("#define SHAMUS_MUSIC_TICKS_LONG %d" % TICKS_LONG)
    print()
    print("// `melody` and `bass` are MIDI note numbers, 0 for a rest.")
    print("typedef struct {")
    print("	uint8_t osc23, osc1;      /* the cartridge's own values */")
    print("	uint8_t melody, bass;     /* the same, as MIDI notes */")
    print("} shamus_note_t;")
    print()
    print("static const shamus_note_t shamus_music[SHAMUS_MUSIC_NOTES] = {")
    for pos, v23, v1 in notes:
        held = " // held" if pos in LONG_NOTES else ""
        print("\t{ 0x%02X, 0x%02X, %3d, %3d },%s"
              % (v23, v1, midi_note(v23, 2), midi_note(v1, 1), held))
    print("};")
    print()
    print("// Song positions the original holds for twice as long.")
    print("static const uint8_t shamus_music_held[] = { %s };"
          % ", ".join("0x%02X" % p for p in sorted(LONG_NOTES)))
    print()
    print("#endif")


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--rom")
    ap.add_argument("--c", action="store_true")
    args = ap.parse_args()

    try:
        rom = vicrom.load(args.rom)
    except vicrom.RomError as e:
        print("error: %s" % e, file=sys.stderr)
        return 1

    if args.c:
        emit_c(rom)
    else:
        report(rom)
    return 0


if __name__ == "__main__":
    sys.exit(main())
