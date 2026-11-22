# Audio

## The hardware constrains this more than anything else in the port

The Loopy has one sound chip: an NEC uPD937 (CDT109) wavetable synth with a
512 KB sample ROM, driven **exclusively by MIDI bytes clocked out SH-1 SCI1 at
31250 baud, transmit only**. There is no CPU-programmable PCM path and no
built-in effect bank.

So the VIC's three pulse voices and its noise channel cannot be reproduced as
waveforms. They can only be *approximated* with the 110 fixed presets baked
into Casio's ROM. This is the one area where "faithful" has a hard ceiling that
no amount of care removes.

Other constraints that shape the code:

- 4 MIDI channels; polyphony 6/4/2/4, **halved** for 12 layered presets
- Notes 36-96. Outside that range is **octave-folded, not clamped** -- which is
  why the shot sweep is bounded at 40..72 rather than allowed to run low
- **Velocity is binary.** Loudness is gate length and note doubling
- **Only CC 0x40 (sustain) works.** Everything else is ignored
- A program change is **destructive**: it silences the channel for ~6 ms and
  resets voice allocation, so `SetProgram` skips no-op changes
- Duplicate note-on **strands a voice permanently**, so a note-off always
  precedes a note-on

## What the original does

Two triggers, both zero-page counters rather than flags:

    $9E = 5   set when the player fires        (loc_B267)
    $9B = 3   set by an explosion reaching state 1 (sub_AC3C)

`$A6E0` walks `$9E` down, writing a descending pitch to `VIC_OSC1` and
`VIC_OSC2` as it goes -- that is what makes a shot a falling zap rather than a
beep, and the port keeps that shape even though the pitch values themselves are
VIC oscillator registers that mean nothing to this synth.

`sub_AC3C` sets `$9B` **only if it is already clear**, so seven simultaneous
explosions make one noise rather than seven. Reproduced.

## How it is wired

The sound driver in `platform/lps/` (the author's own loopy-soundlib): the
MIDI queue, the sequencer and the effect engine. The two parts adapted from
LoopyDOOM are credited in `NOTICE.md`.

The driver can drive its own clock from ITU1 compare-match A, but this port
already runs ITU1 at 500 Hz for input and timing, so `use_internal_clock` is 0
and `LPS_Tick()` is called from `LP_SoundTick()`. That is a first-class path,
not a fallback.

Effects go to **MIDI channel 2**, following a census of
seven retail Loopy titles: in every one, effects use channel 2 and music does
not.

The game core raises `SHAMUS_SFX_SHOT` / `SHAMUS_SFX_BOOM` bits and the
platform drives the synth. `src/` has no idea a synth exists, which is what
keeps it buildable by the host harness.

## Verified

`AUTOPILOT=1` produces real MIDI on the wire -- 83 bytes over a ten-second run:

    C2 50      ; program change, channel 2, program 80
    92 48      ; note on, channel 2, note 72
    ...

LoopyMSE logs every byte on serial port 1, so this is checked rather than
assumed.

## Not done

**Instrument choice.** `LPSND_SHOT_PROG` (80), `LPSND_BOOM_PROG` (39, the drum
kit), `LPSND_PICKUP_PROG` (33, the music's bass, since 2026-11-21),
`LPSND_FANFARE_PROG` (11), `LPSND_MELODY_PROG` (1) and `LPSND_BASS_PROG` (33)
are guesses. The uPD937's preset list is undocumented beyond what
`lps_romscan.py` recovered from the wavetable ROM, and nothing in it is
labelled. They need tuning by ear on a console, and all six are
`#ifndef`-guarded so they can be overridden from the make line without editing
source.

That is the one thing here that cannot be settled by reading or measuring.

## The tuning constant, pinned

Converting the song needed the absolute relation between an oscillator register
value and a frequency, which this document and `tools/extract_music.py` both
declined to assert for a long time:

    f = phi2 / (subdivider * (128 - (value & 127)))

with subdividers 256, 128, 64 and 32 for OSC1 to OSC4, and phi2 = 1022727 Hz on
NTSC. (`128 - (value & 127)` and `256 - value` are the same number whenever the
enable bit is set, which it is for every note in the song.)

It is now checked rather than assumed. Ten seconds of the title theme were
recorded straight out of VICE --

    xvic -model vic20ntsc -ntsc -cartA shamus.a0          -sounddev wav -soundarg music.wav -soundrate 44100          -limitcycles 10000000

**without** `-warp`, which suppresses sound entirely and leaves a 44-byte WAV
header and nothing else -- the fundamentals measured by autocorrelation, and
the OSC1 base fitted by least squares across the three voices at their octave
spacing. The fit came out at 4093 Hz against the arithmetic's 3995: 2.4%, about
a third of a semitone, which is as much as that method deserves on a two-voice
square-wave mix.

So the arithmetic is what the port uses and the recording is corroboration.

The real check is that the result is *music*. The melody comes out
D4 D4 C#4 B3 C#4 D4 D#4 over a D2 F2 G2 G2 A2 D2 bass, and it repeats. A wrong
constant does not give a scale.

## Music

`src/shamus_music.h` now carries a MIDI note beside each raw oscillator value,
derived by the relation above. The raw values stay, because they are the source
data.

`platform/lp_sound.c` plays it: melody on MIDI channel 0, bass on channel 1,
effects still on 2 as the retail census recommends. The player follows
`sub_AAA5` -- four ticks a note, eight at positions `$1B`, `$20` and `$25`, 188
ticks to the loop.

**Its tempo follows the speed setting**, because in the original it cannot do
anything else: `sub_AAA5` calls `sub_AB08` on a note frame and jumps to
`sub_B183` on a decay frame, and both spin `($86 EOR 3) * 8` iterations. The
music player *is* the title loop's clock, which is why the walking figure and
the tune slow down together.

This was fixed at one rate for a while, on the reasoning that keeping the tempo
off the speed setting was safer. The first run on real hardware reported it
immediately: Beginner sounded like Expert.

The tempo's actual values were then measured rather than derived
(2026-08-11): the title loop waits on the raster and its body includes the
music delay, so a title pass -- one song tick -- quantizes to a whole number
of NTSC fields per setting: 3/2/2/1, i.e. 20.2/29.8/30.2/59.5 ticks a
second (`tools/vice_ticrate.py --title-only`, and the same figures read off
the reference playthrough's title segment by `tools/motion_metrics.py`). The
tempo jumping stepwise as the difficulty is toggled is the original's
behaviour, not an artifact. An earlier reading of the title WAV -- one note
per 0.1447 s, taken as 27.6 ticks/s -- does not sit on that grid and was a
misreading; it is also what the *game* speed table was wrongly built from,
for which see docs/FIDELITY.md.

`lp_main.c` starts it on `SHAMUS_STATE_TITLE` and stops it otherwise, which is
where the original plays it: `sub_AAA5` is called from the title loop at `$A970`
and nowhere else.

## The two long effects

Both are approximations on one MIDI effects channel of things the VIC did
with three oscillators and a noise register, and both run exactly as long as
the sequences they accompany:

- **Death** (`sub_A4BC`): the original feeds the RNG to `VIC_NOISE` and a
  rising index to two oscillators for ~0.9 s. The port plays a rising sweep
  on the boom program for the same span (`LP_SoundDeath`).
- **Level fanfare** (`sub_A760`): three oscillators in contrary motion for
  3.24 s while the bonus counts up. One channel cannot do contrary motion;
  a rising two-note trill on its own program stands in
  (`LP_SoundFanfare`), and it reads as the tally it is.

## The three short effects

`sub_A6B9`, called once a pass of the game loop from `$BA49`, plays and
steps all three, so they are timed in **game tics**, five each, about a third
of a second on Beginner:

- **Shot** (`$9E` = 5 at `$B27B`, counted down): `OSC1 = $96 + 8 * $9E` and
  `OSC2 = $96 + 4 * $9E`, a low falling zap. The port plays OSC1's fall, MIDI
  35 33 31 29 28, an octave up (below 36 this synth folds the note up itself).
- **Explosion** (`$9B` = 3 at `$AC4A` if clear, counted up to 9): rising noise
  with a tone on OSC3. The port holds one hit of the drum kit for the five
  tics.
- **Pickup**, an Extra Life or a Mystery (`$A1` = 5, counted down):
  `OSC1 = $B6 + $A1`, the bass voice, MIDI 34 34 33 33 33: a low buzz sagging
  a semitone. The port plays it an octave up on the music's bass program. A
  key makes no sound: `loc_A528` sets its bit and jumps to the repaint,
  touching no sound register and no trigger.

Until 2026-11-21 the port stepped these by the 2 ms clock, which cut each to
6-10 ms, and played the pickup three octaves high; on the console the owner
heard the pickup as wrong. The pitches now come from the cartridge's values
by `tools/extract_music.py`'s conversion, and the main loop steps them by
the tics it runs (`LP_SoundTics`).

**Not reproduced: the decay.** The original ramps the VIC's volume register down
across each note's four ticks. (It also restarts the ramp on every note, so
a pitch repeated is heard twice: the player strikes every note of the table,
a repeat included, since the owner heard the opening phrase's repeated
`$E4` merge into one on the console.) This synth has no volume control worth the name
-- CC 7 is ignored and velocity is binary -- so a note here is a flat gate for
its length. That is the honest approximation rather than a pretend one.

### Verified on the wire

Twelve seconds on the title screen, with LoopyMSE logging every byte of SCI1:

    C0 01      ; program change, channel 0, program 1   (melody)
    C1 21      ; program change, channel 1, program 33  (bass)
    91 26 40   ; note on,  channel 1, note 38
    90 3E 40   ; note on,  channel 0, note 62
    91 26 00   ; note off (a note-on at velocity 0)
    ...

419 MIDI bytes, 45 note-ons on channel 0 and 46 on channel 1, pitches 61-75 for
the melody and 38-52 for the bass -- which are the ranges the note table holds.
Checked rather than assumed.

Note the emulator caveat throughout: LoopyMSE's synth is a reverse engineering
rather than a copy, and its timbres differ audibly from real hardware. Anything
about how this *sounds* still has to be judged on a console.
