# loopy-soundlib

A reusable sound library for Casio Loopy homebrew: MIDI music playback and a
curated bank of sound effects, both built on the console's own synth.

Status: **in development.** Nothing here is stable yet. See `docs/` for what is
known about the hardware and `NOTICE.md` for where the code came from.

## What the Loopy actually has

One sound chip — an NEC uPD937 (CDT109) wavetable synth with a 512 KB sample ROM —
driven **exclusively by MIDI bytes clocked out SH-1 SCI1** at 31250 baud,
transmit-only. There is no CPU-programmable PCM path and no built-in sound-effect
bank. Games that appear to have sound effects are playing short developer-authored
MIDI snippets on the ROM's 110 built-in timbres.

So a sound library for this console is a MIDI driver, a sequencer, and a body of
authored content. This one is all three.

The constraints are severe and they shape every design decision:

- **4 MIDI channels** (0–3), with polyphony 6/4/2/4 — and **halved** for the 12
  presets the ROM flags as layered, which makes channel 2 monophonic on those.
- **Notes 36–96.** Anything outside is octave-folded by the synth, never clamped.
- **Velocity is binary.** A note is on or off; there is no dynamics.
- **One controller works** — CC 0x40, sustain. No volume, no pan, no expression,
  no all-notes-off. You track what is sounding or you get drones.
- **Program change is destructive**: it silences the whole channel over ~6 ms and
  resets voice allocation. It is not "the next note uses the new patch".
- **Loudness is faked** with gate length and instrument choice. The two hardware
  volume sliders cover about 4 dB and do not touch channel 0 at all.
- **Roughly 500 bytes/second** of wire budget at the default tick rate.

`docs/hardware.md` has the full picture with citations.

## Layout

| Path | What |
|---|---|
| `lps/` | The library. Flat, vendorable, all files `lps_*`, all symbols `LPS_`. |
| `host/` | Desktop harness — runs the real driver against a virtual clock. |
| `tools/` | Python: ROM scanner, music baker, SFX compiler, log checkers. |
| `example/` | A complete demo ROM. |
| `test/` | Input scripts, golden wire logs, the test runner. |
| `docs/` | Hardware notes, API, authoring guide, instrument catalogue, and what retail games do for sound effects. |
| `spike/` | Throwaway de-risk experiments. Nothing here ships. |

## Using it in a game

```make
SRCS_C += $(wildcard loopy-soundlib/lps/*.c)
CFLAGS += -I loopy-soundlib/lps
```

`lps_port.h` binds to the standard `loopy-homebrew-template` register and BIOS
symbols, so a template-based game needs nothing else. A game that is not
template-based defines `LPS_PORT_NO_TEMPLATE` and supplies five macros; see
`docs/api.md`.

## Testing

The library is tested at three levels, because each catches what the others cannot:

1. **Host** — the same `LPS_Tick` the ROM calls, driven by a virtual clock, with
   ASan and UBSan on. Emits a byte-exact wire log.
2. **Model** — the music baker's bandwidth simulator must produce a wire log
   `cmp`-identical to the host's. A drift is a build failure, because a baker that
   disagrees with the driver will approve content the device cannot play.
3. **Emulator** — LoopyMSE prints every MIDI byte it receives, so a ROM run
   yields a wire log too. This is what catches cross-compiler, ISR and timer bugs
   the host build is blind to.

`test/run_tests.sh` runs 1 and 2 on every commit.

## Licence

GPL-3.0-or-later. See `LICENSE` and `NOTICE.md` — the provenance matrix there
explains why it is GPL and what was adapted from whom.

**No console firmware or game data is in this repository, and none may be added.**
