# Notices

## Licence

Shamus for the Casio Loopy is licensed under the GNU General Public License,
version 2 or later (GPL-2.0-or-later); see `COPYING`. Everything not listed
below is original to the port's author.

## Third-party components

- `boot/`, `include/`, the linker scripts in `tools/` and `platform/serial.c`
  are based on Kasami's
  [loopy-homebrew-template](https://github.com/kasamikona/loopy-homebrew-template),
  under the zlib licence (`LICENSE-loopy-template.txt`). Altered files are
  marked as such.
- `third_party/loopy-soundlib/` is our own MIDI library (GPL-2.0-or-later).
  Its sequencer's event-stream design and sounding-note bitmaps follow
  [LoopyDOOM](https://github.com/ThroatyMumbo/LoopyDOOM) (ThroatyMumbo,
  GPL-2.0-or-later); see its `NOTICE.md`.

## Game data

*Shamus* was written by Tom Griner and published by HES under licence from
Synapse Software, 1983. No cartridge image, VIC-20 character ROM or Loopy BIOS
is distributed with this port; the tools read your own copies and verify them
by hash.
