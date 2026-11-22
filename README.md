# Loopy Shamus

[![Part of Sticker Shock](docs/badge-event.svg)](https://loopystickershock.com/)

A port of *Shamus* to the Casio Loopy: the VIC-20 cartridge release
(Synapse Software / HES, 1983, by Tom Griner), all 32 rooms of both levels
and the Shadow's Lair.

There is no source code for the original, so this is not a recompile. The
game is reimplemented from a disassembly of the cartridge, routine by
routine, across a complete change of machine: 6502 to SH-1, and the VIC's
character-cell video to the Loopy's bitmap. The ROM this builds boots to
the title with its theme, and plays from there as the cartridge does:
walls that kill, three kinds of enemy in pools of seven, keys and
keyholes, the Mystery's gamble, both Shadows, and the level-complete
fanfare.

![The title screen](docs/title.png) ![Room 0 of level one](docs/gameplay.png)

Nothing from the game is in this repository but those two screenshots: no
code, graphics, text, music or room data. Everything is extracted at build
time from a cartridge image you supply.

## What the port adds and changes

The game is the cartridge's. What differs:

- **The Sticker Shock screen.** Before the title, the screen fades in to
  the Sticker Shock event's mark, name and address, with the build's
  version (the newest `vX.Y` tag) at the lower right, holds two seconds and
  fades out. `SPLASH=0` builds without it.

  <img src="docs/splash.png" width="280" alt="The Sticker Shock screen: the event's mark, name and address on navy">

- **The difficulty is on the D button.** On the title, D steps through
  Beginner to Expert.
- **The title remembers your difficulty.** Killing the Shadow forces the
  game to Expert, and the cartridge leaves the title there afterwards. The
  port puts back the setting the game was started on.
- **The sound is the Loopy's.** Its only sound hardware is a MIDI-driven
  wavetable synth with fixed presets, so the VIC's pulse and noise voices
  are scored for it, not reproduced: the title theme at the cartridge's own
  pitches and tempo, the effects as close gestures. (`docs/AUDIO.md`.)
- **The random numbers differ.** The routine is the cartridge's, but it
  stirs in the VIC's raster position, which the Loopy does not have; the
  Loopy's own raster and pad lines stand in.

`docs/FIDELITY.md` is the long version: what was checked against the
cartridge and how, and everything that was got wrong along the way.

## What you need

- Your own dump of the **Shamus** cartridge for the VIC-20, the Japan/USA
  release, as an 8 KB image of the `$A000` block. The build checks it by
  hash and reads nothing else of the game's:

  | Image | SHA-1 |
  |---|---|
  | Shamus (Japan, USA) (En).a0 | `e8ac7374bd5292edec15848660c64dcc3c748642` |

  Put it in `../vic20` (beside this repository) under any name, since it
  is found by hash, or point `SHAMUS_ROM` at it. A `.prg` copy (the same
  8 KB behind its two-byte load address) is taken as it is. If the build
  cannot find it, it says what it looked at and what it wanted.
- The **VIC-20 character ROM** (901460-03, MD5
  `d390e340e94e1bef0f2fdfe9fa850993`), which is where the cartridge gets
  its lettering. Any file name in `../vic20` will do, since it is found by
  hash; `VIC_CHAR_ROM` names one elsewhere.
- Linux, macOS or WSL2 with GNU make, python3, git, rsync and dd, and a
  native C compiler for the host tests. On Windows, clone and build from a
  WSL2 shell.
- The [Wonderful Toolchain](https://wonderful.asie.pl/)'s `sh-elf-gcc`;
  `scripts/setup-toolchain.sh` installs it. The build finds it in
  `/opt/wonderful` or `~/wonderful`.

## Building

    scripts/build.sh

produces

- `LoopyShamus.bin`: native byte order, for LoopyMSE and the Floopy Drive
- `LoopyShamus-little-endian.bin`: little endian, for MAME
- `obj/LoopyShamus.elf`: the same with DWARF, for debugging

and files the same ROM under `release/`, named by the
[No-Intro](https://wiki.no-intro.org/index.php?title=Naming_Convention)
convention with the version from the newest `v*` tag:
`Shamus (Japan, USA) (En) (v1.0) (Aftermarket) (Unl).bin`, with the
little-endian copy of the same name in `release/LittleEndian-for-MAME/`.
A build given any argument is a test build and leaves `release/` alone.
The version comes from git, or, in a copy downloaded as a zip from GitHub,
from `tools/version_archive.txt`, which GitHub fills in.

Arguments go on to make. The switches, any of which rebuilds everything
when it changes (they are stamped into `obj/.flags`):

| Switch | What it builds |
|---|---|
| `SPLASH=0` | no Sticker Shock screen |
| `CHEAT=1` | L and R tour the rooms, both levels and the Lair |
| `AUTOPILOT=1` | a replay script in place of the pad (`platform/lp_autopilot.c`) |
| `FULLRUN=1` | the whole game played by itself, level one to the Shadow's fall, then round again (`platform/lp_fullrun.c`) |
| `PROFILE=1` | frame times drawn in the border (`platform/lp_profile.c`) and logged into the cart's SRAM, read with `tools/proflog.py` |
| `PROFFINE=1` | the same at microsecond grain; console only |
| `TRACE=1` | boot checkpoints on a VDP scratch register, which LoopyMSE logs |
| `CARTWAIT=2` | the cartridge at the BIOS's two wait states instead of one (`platform/lp_cartwait.c`) |

A tree on a Windows drive (`/mnt/...`) is built from a copy in
`~/.cache/loopy-shamus-build`, because compiling on the Windows drive is
slow; the ROMs are copied back.

## Playing

Write the ROM from `release/` (or `LoopyShamus.bin`) to a Floopy Drive,
or open it in LoopyMSE (`scripts/run-emu.sh LoopyShamus.bin`; LoopyMSE
and the Loopy BIOS images it needs are not part of this repository). MAME
takes the copy in `release/LittleEndian-for-MAME/`.

The ROM runs the cartridge at one wait state instead of the BIOS's two,
which makes every instruction fetched from it a third quicker. Floopy
Drives from two manufacturing batches handle it. A cartridge that could not
keep up would misread the ROM; build for it with `scripts/build.sh
CARTWAIT=2`.

| Loopy | What it does |
|---|---|
| D-pad | walk, two pixels a step; aim, while A is held |
| A | fire. Holding it stops you walking, so the pad aims; each new direction is a shot |
| D | on the title, the next difficulty |
| A, on the title | start |

The high score is kept in the cartridge's save memory, so it is still there
the next time the console is switched on. (The original never saved it.)

Walls kill, and so does everything that moves. Keys and keyholes are taken
by standing on them, and an unopened keyhole leaves a wall across its room.
Beyond level two is the Shadow's Lair, where twenty shots finish it.

## The rules of this port

- **The port is driven by the original's code.** Every rule, table and
  timing is traced to the routine it came from in the cartridge and cited
  where it is implemented (`sub_XXXX` and `$XXXX` addresses in the image).
  `docs/GAMEPLAY.md` transcribes each routine.
- **Check against the cartridge, not against the port.** A capture of the
  original under VICE settles what reasoning from the listing does not:
  every room's screen and colour RAM is diffed cell for cell
  (`tools/compare_cells.py`, all 32 match), the title pixel for pixel
  (`tools/compare_title.py`), and the game's speed is measured in cycles
  (`tools/vice_ticrate.py`). VICE must run as an NTSC machine for any of
  it.
- **The video is the original's trick, kept.** Shamus gives every one of
  its 22 x 11 character cells its own character and uses the 4 KB
  character generator as a framebuffer, XOR-ing shifted bitmaps into it.
  The port keeps that model whole, colour per cell included, and composes
  it to a Loopy bitmap. (`docs/VIDEO.md`.)
- **The speed is the original's, and it varies.** The cartridge free-runs
  on a delay loop plus its own work, so it quickens as a room empties:
  12.7 tics a second in a full room to about 18 in a clear one on Beginner.
  The port charges each tic the measured cost of the original's pass.
- **The emulator is not the console.** LoopyMSE charges only for
  instructions fetched from the cartridge: data accesses and the DMA blit
  are free there. So the per-tic pixel loops run from the CPU's on-chip
  RAM, `tools/ramcheck.py` fails the link if they stop doing so, and frame
  times are measured on the console itself with `PROFILE=1`, which logs
  them into the cartridge's SRAM for `tools/proflog.py`.

## Testing

    scripts/check.sh               # everything below, a ROM build and the tree guard
    make -f Makefile.host check    # twenty suites over the game core
    make -f Makefile.host golden   # all 32 rooms, fingerprinted

`scripts/check.sh` is what must pass before a commit.
`scripts/setup-hooks.sh` installs the pre-commit guard that keeps
anything from the cartridge (the generated headers, images, ROM builds,
screenshots but the three in `docs/`) out of the repository.

The host harness builds the same `src/` natively under the address and
undefined-behaviour sanitisers. Behaviour over time is tested from inside
the ROM (`AUTOPILOT=1`), since keys synthesised from outside land on a
minority of frames.

`FULLRUN=1` plays the whole game for filming. Its script,
`src/fullrun_script.h`, is written by a solver in the host harness
(`host/fullrun.c`, `make -f Makefile.host fullrun`): a route table over
every room, position and key worked out from the game's own walls, then
the real core played with look-ahead and rewinds until the Shadow falls
without a life lost. The cartridge feeds the core one tic at a time with
the script's input and entropy for that tic (`src/fullrun.h`), so the run
plays the same on the host, in LoopyMSE and on a console.
`shamushost fullrun-verify`, part of the checks, replays it the
cartridge's way and fails if a change to the core has made it stop
playing the game through; regenerate it then.

`scripts/capture.ps1` takes screenshots of LoopyMSE and
`scripts/record-emu.ps1` records it at 60 fps, for
`tools/motion_metrics.py` to read a tic rate from. Neither needs the
emulator's window in front or takes the focus: pictures are the window
drawing itself and keys are messages posted to it. `capture.ps1 -Native`
shoots the raw 280 x 240 raster for anything that is to be measured.

## Layout

    boot/       SH-1 startup and vector table (loopy-homebrew-template)
    include/    Loopy hardware and BIOS headers
    platform/   the Loopy backend: video, input, clock, sound glue, splash
    platform/lps/   the sound library: MIDI driver, sequencer, effects
    src/        the game core, free of hardware dependencies
    host/       native harness for the core (sanitisers, tests)
    tools/      linker scripts, ROM checksum, extractors, VICE comparisons
    test/       goldens: hashes only
    scripts/    build, checks, toolchain, emulator capture and recording
    scripts/hooks/  the pre-commit guard
    release/    release builds, No-Intro named (made by the build, not committed)
    docs/       what the cartridge contains, and how the port answers it

The headers `src/shamus_*.h` are generated from your cartridge at build
time and are never committed.

## Licence

GPL-2.0-or-later; see [COPYING](COPYING) and [NOTICE.md](NOTICE.md) for the
third-party parts: the start-up code and hardware headers are Kasami's
loopy-homebrew-template (zlib), and the music sequencer is adapted from
LoopyDOOM (GPL). *Shamus* was written by Tom Griner and published by HES
under licence from Synapse Software; this project is not affiliated with
or endorsed by them, Commodore or Casio.
