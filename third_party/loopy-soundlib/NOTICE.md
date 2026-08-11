# Notices and attribution

loopy-soundlib is licensed **GPL-3.0-or-later**; the full text is in `LICENSE`.

That choice is forced rather than preferred. The library adapts code from
LoopyDOOM, whose repository-level `NOTICE` places it under the GNU General Public
License **"version 2 or later"** — the "or later" is what makes GPL-3.0 reachable.
Everything else this project draws on (zlib, MIT) is GPL-compatible and can be
combined in, provided the original notices survive verbatim. They do, in
`LICENSE-zlib-template.txt` and `LICENSE-MIT-glider.txt`.

## Provenance matrix

Every file below was read before anything was taken from it. "Code" means
expression was adapted; "facts" means only behaviour was learned and the
implementation here is independent.

| Source | Licence | Holder | Taken |
|---|---|---|---|
| `loopy-glider/platform/lp_sound.c`, `lp_clock.c` | zlib | Derek Quenneville, from Kasami's loopy-homebrew-template | **code** — ring queue, running status, drop policy, ITU1 setup |
| `loopy-glider/src/g_sound.c`, `tools/check_sfx.py` | MIT | Derek Quenneville / John Calhoun (softdorothy) | **code** — gesture engine, all-or-nothing channel acquisition, log invariants |
| `loopy-glider/Makefile.host`, `host/hp_sound.c`, `scripts/replay.sh` | zlib / MIT | Derek Quenneville | **code** — host-harness and golden-test architecture |
| `loopy-sopwith/platform/lp_sound.c` | zlib | Derek Quenneville | **code** — freq→note table, gate-length loudness, auditioned instrument lists |
| `LoopyDOOM/platform/i_music_loopy.c`, `tools/bake_music.py`, `tools/mus.py` | **GPL-2.0-or-later** (per its repo `NOTICE`; the files carry no per-file header) | LoopyDOOM authors, in the id Software → PrBoom → GBADoom lineage | **code** — sequencer, sounding bitmaps, baker knob set |
| `loopy-homebrew-template` (`boot/`, `include/`, `tools/*.ld`) | zlib | Kasami (kasamikona) | **code** — build skeleton, register and BIOS symbol declarations |
| `LoopyMSE/src/sound/loopysound.cpp`, `.h` | repo is **GPL-3.0**; the file header carries authorship and status only | kasami | **facts only** — the synth's observable behaviour and the sample-ROM pointer arithmetic. No expression was copied. |
| `hn62434fa.lsi352`, `hd6437021.lsi302` | proprietary | Casio / NEC | **nothing.** Never vendored, never redistributed. |

### On the LoopyMSE dependency

`tools/lps_romscan.py` reproduces pointer arithmetic that was *learned by reading*
kasami's reverse-engineered synth core. Offsets and table strides are facts about
a hardware ROM and are not themselves copyrightable, and the Python here shares no
expression with the C++ there. It is recorded in this table anyway, because the
debt is real and a future release decision should be made with it visible rather
than rediscovered.

The header of `loopysound.cpp` says, of its own synth core:

> The code is messy and will probably stay that way until a more complete
> implementation (standalone uPD937 library?) replaces it in the future.

## The sample ROM is never distributed

`hn62434fa.lsi352` is the Loopy's 512 KB wavetable ROM — Casio/NEC firmware.
`tools/lps_romscan.py` takes a path to a copy you already own and emits derived
tables; those tables (`tools/programs.json`, `lps/lps_inst.h`) are checked in so
the library builds without the ROM present. `.gitignore` excludes `*.lsi*`,
`*.bin` and `Rupi.exe` so a dump cannot be committed by accident.

Retail game ROMs used for the instrument census (`G:/LoopySoundlib/Games/`) are
likewise outside this repository and are never redistributed.

## Before any public release

This is a private project. If that ever changes, two things must happen first:

1. **A full GPL compliance pass** — corresponding source for everything adapted,
   original notices preserved, per-file attribution headers verified against this
   table.
2. **Outreach to kasami.** They have publicly objected to AI use of their
   research, and this library rests on it — the BIOS map, the synth core, the
   template. That objection deserves to be answered directly by a person before
   anything derived from their work is published, regardless of what the licences
   permit.
