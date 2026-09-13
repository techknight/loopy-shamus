# Notices

loopy-soundlib is licensed under the GNU General Public License, version 2 or
later (GPL-2.0-or-later). The full text is in `LICENSE`.

The library is original work by its author, except as noted below.

## LoopyDOOM

Parts of the music path are adapted from
[LoopyDOOM](https://github.com/ThroatyMumbo/LoopyDOOM) by ThroatyMumbo, which is
licensed under the GNU General Public License, version 2 or later:

- `lps/lps_seq.h` and `lps/lps_seq.c`: the event-stream sequencer design and
  its volatile-gate discipline, from `platform/i_music_loopy.c`;
- `lps/lps_midi.h` and `lps/lps_midi.c`: the sounding-note bitmaps, from the
  same file.

## Kasami's homebrew template

The SCI1 register setup in `lps/lps_port.h` follows Kasami's
loopy-homebrew-template, which is under the zlib licence (see
`../../LICENSE-loopy-template.txt`).

## Hardware research

What the library knows about the synth was learned from testing on hardware,
from capturing retail games' MIDI output, and from reading LoopyMSE's source.
No LoopyMSE code is included.

## The sample ROM is never distributed

The Loopy's wavetable ROM is Casio/NEC firmware. The tables derived from it
(`lps/lps_inst.h`) are facts about the hardware; the ROM itself is never
distributed.
