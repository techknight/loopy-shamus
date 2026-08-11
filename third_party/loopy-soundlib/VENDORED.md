# Vendored: loopy-soundlib

Copied from `G:\LoopySoundlib\loopy-soundlib` on 2026-08-10. Only `lps/` is
vendored -- the library's own host harness, tools, docs and example ROM are not
needed to build against it and are left upstream.

## Why a copy rather than a reference

The library's own README says, in as many words:

> in development. Nothing here is stable yet.

Building against a moving pre-stable dependency would mean this port's audio
could change or break without anything in this repository changing. A pinned
copy makes the version explicit and the build reproducible.

The source is not a git repository, so there is no revision to record beyond
the date above. If it becomes one, pin a revision here.

## Licence

GPL-3.0-or-later. `LICENSE` and `NOTICE.md` are copied alongside the sources.

`NOTICE.md` upstream carries a "Before any public release" section requiring a
GPL compliance pass and outreach to kasami, whose research the Loopy homebrew
work descends from and who have publicly objected to AI use of that research.
**That obligation travels with this copy.** It is not discharged by vendoring,
and it applies to this port before any public release, not only to the library.

## What is used

Only the transmit path: `LPS_Init`, `LPS_Tick`, `LPS_Program`, `LPS_NoteOn`,
`LPS_NoteOff`, and the SFX layer. The sequencer is linked but unused so far --
Shamus's music is a 44-note table that this port has extracted but not yet
scored for the Loopy's synth.

## Integration

`LPS_PORT_NO_TEMPLATE` is not used: the port's headers are the same
`loopy-homebrew-template` lineage the library expects.

The library can drive its own clock from ITU1 compare-match A, but this port
already runs ITU1 at 500 Hz for input and timing, so `use_internal_clock` is 0
and `LPS_Tick()` is called from `platform/lp_sound.c` instead. Upstream
documents that as a first-class path, not a fallback.
