# Notices

## Licence

Shamus for the Casio Loopy is licensed under the GNU General Public License,
version 2 or later (GPL-2.0-or-later); see `COPYING`. Everything not listed
below is original to the port's author.

## Third-party components

- `boot/`, `include/`, the linker scripts in `tools/`, `platform/serial.c` and
  the SCI1 register setup in `platform/lps/lps_port.h` are based on Kasami's
  [loopy-homebrew-template](https://github.com/kasamikona/loopy-homebrew-template),
  under the zlib licence (`LICENSE-loopy-template.txt`). Altered files are
  marked as such.
- The sound driver in `platform/lps/` is the author's own loopy-soundlib
  (GPL-2.0-or-later). Its sequencer's event-stream design (`lps_seq.*`) and
  sounding-note bitmaps (`lps_midi.*`) are adapted from
  [LoopyDOOM](https://github.com/ThroatyMumbo/LoopyDOOM)'s
  `platform/i_music_loopy.c` (ThroatyMumbo, GPL-2.0-or-later).

## Game data

*Shamus* was written by Tom Griner and published by HES under licence from
Synapse Software, 1983. No cartridge image, VIC-20 character ROM or Loopy BIOS
is distributed with this port; the tools read your own copies and verify them
by hash.
