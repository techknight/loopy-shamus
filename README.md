# Shamus for the Casio Loopy

A native port of the VIC-20 cartridge release of *Shamus* (Synapse Software /
HES, 1983, Tom Griner) to the Casio Loopy.

There is no source code for the original, so this is not a recompile or a
source port. It is a reimplementation across a complete change of
architecture: 6502 to SH-1, and VIC-I character-cell video to the Loopy VDP.
The original's behaviour is recovered by disassembling the cartridge, and its
artwork is extracted from it directly.

**Status: playable.** The ROM builds, boots and runs on real Loopy video, and
the maze is now a maze: the d-pad moves the player, A fires, enemies spawn and
hunt using the original's own placement rules and AI, walls kill, and walking
off an edge takes you to the next of the 32 rooms. Reaching the exit ends the
level. Everything is XOR-drawn and erased exactly as the original does it.

D cycles the difficulty on the title. A `CHEAT=1` build also maps L and R to
a room tour, which is a debug affordance rather than the game.

What is recovered and what is a stand-in is documented in `docs/GAMEPLAY.md` --
worth reading before assuming any particular behaviour came from the cartridge.

## What is not here

The cartridge image, the Casio Loopy BIOS, and the emulator are not part of
this repository and none may be added. Supply your own:

    vic20/Shamus (Japan, USA) (En).a0     # or set SHAMUS_ROM

Every tool verifies the cartridge by MD5 and SHA-1 before reading it, so a
wrong dump fails loudly instead of producing subtly wrong assets.

## Building

The toolchain is SH-1, big-endian, from the [Wonderful
Toolchain](https://wonderful.asie.pl/). Linux or WSL2 only.

    scripts/setup-toolchain.sh      # once
    scripts/build.sh                # -> LoopyShamus.bin

`scripts/build.sh` finds the toolchain in `/opt/wonderful` or `~/wonderful`.
When the tree lives on a Windows drive it builds against a WSL-native copy
first, because drvfs is slower than the compile.

Two images are produced: `LoopyShamus.bin`, native big-endian, for LoopyMSE
and the Floopy Drive; and `LoopyShamus-byteswapped.bin` for tooling that wants
word-swapped images.

`-mrenesas` is not optional. Without it `__attribute__((interrupt_handler))`
generates the wrong prologue and the calling convention stops matching the
BIOS. A Dreamcast SH-4 toolchain will not work: it is little-endian and
rejects `-m1`.

## Running

    scripts/run-emu.sh LoopyShamus.bin

The emulator is the LoopyMSE-mouse build expected in `../LoopyMSE-mouse`
(beside this tree): `LoopyMSE.exe` with `loopymse.ini` and the two BIOS
images `hd6437021.lsi302` and `hn62434fa.lsi352` next to it. Set
`LOOPYMSE_PATH` to use a copy elsewhere. For screenshots and scripted input,
`scripts/capture.ps1` drives the emulator from Windows; `scripts/record-emu.ps1`
records it at 60 fps. Neither needs the emulator's window in front or takes
the focus: pictures are the window drawing itself (`PrintWindow`) and keys
are messages posted to it, so the screen is never grabbed. Output goes to
`../screenshots/`. Both pass `--verbose`, which is what turns on the serial
and trace-register logging below, and `capture.ps1 -Native` shoots the raw
280x240 raster for anything that is to be measured.

Building with `TRACE=1` emits boot checkpoints to a scratch VDP register,
which LoopyMSE logs as `BM0_BUFFER_CTRL` writes. That channel survives a hard
hang, which the serial port does not:

    scripts/build.sh TRACE=1

Build switches (`TRACE`, `AUTOPILOT`, `PROFILE`, `PROFFINE`, `CHEAT`) are
stamped into `obj/.flags`, so changing one rebuilds everything; no `clean`
is needed between them.

## Layout

    boot/       SH-1 startup and vector table
    platform/   the Casio Loopy backend
    src/        the game core -- no hardware dependencies
    host/       desktop harness, builds src/ natively
    tools/      extraction and asset pipeline (Python)
    scripts/    build, toolchain, emulator wrappers
    docs/       what the cartridge contains, and how this machine works

`src/` is kept free of any hardware dependency so `host/` can build the same
sources natively. That is what makes desktop regression testing and a
pixel-exact reference renderer possible, and it is the convention this project
inherits from its siblings.

## Approach

**Video.** Shamus looks like a character-cell game and is not one. It programs
the VIC for 22x11 cells of 8x16, then gives *every* cell its own character and
uses the 4 KB character generator as a framebuffer, XOR-ing pixel-shifted
bitmaps into the character definitions and carrying bits across cell edges.
That is what gives it pixel-accurate movement on a character display. See
`docs/VIDEO.md` for the evidence.

So the port uses a software framebuffer presented with a DMA blit, which is
what the original is doing anyway:

    framebuffer[256 * 176]   8bpp, ~45 KB work RAM
      |  DMAC ch0, 16-row bursts
      v
    BITMAP_VRAM, BM_MODE_8BPP_SHARED
      |
    page flip = one 16-bit store to BM_SCROLLY[0]

The surface is full-width because `BM_MODE_8BPP_SHARED` fixes the VRAM stride
at 256; `BM_WIDTH` bounds the visible window and does not change it. The
176x176 playfield is inset at x=40, and the VIC's black border is just the
columns either side.

Colour stays cell-granular, because the VIC's colour RAM gives each 8x16 cell
one foreground from eight hires colours. That constraint is reproduced, not
relaxed. Palette index 0 is never drawn -- the bitmap layer skips it and
`BACKDROP_A` shows through -- which is exactly the VIC's global background.

Which colours a room's walls take is per room and per orientation, from
`sub_A358` and `sub_A369`. The second of those indexes a table that turns out
to be the first one's own machine code; see `docs/GAMEPLAY.md`.

**Sprites are not used**; the original draws into its framebuffer. OAM is
parked at init regardless: real hardware powers up with it full of DRAM
garbage and LoopyMSE clears it for you, so skipping that produces a bug the
emulator cannot show you.

**Audio.** The Loopy's only sound hardware is an NEC uPD937 wavetable synth
driven by MIDI over SCI1, transmit-only. There is no CPU-programmable PCM
path, so the VIC's pulse and noise voices cannot be reproduced as waveforms --
only approximated with the fixed presets in Casio's ROM, through the sound
driver in `platform/lps/`.

## Tools

    tools/vicrom.py         cartridge access, hash-verified
    tools/vicchar.py        VIC-20 character ROM, found by hash
    tools/extract_text.py   screen-code text
    tools/extract_gfx.py    glyph blocks and frame tables
    tools/extract_rooms.py  rooms (--report, --ascii N, --png, --c)
    tools/extract_music.py  the note table and its player
    tools/dis6502.py        recursive-descent disassembler (--report, --listing, --xref)
    tools/gen_charset.py    VIC 1bpp -> Loopy 4bpp tiles
    tools/vice_dump.mon     VICE monitor script, dumps live RAM
    tools/vice_lair.mon     forces $9C to 2, so the Lair can be captured
    tools/vice_gate.mon     forces $59 to $1B, for room $1B's gate
    tools/dump_rooms.py     dumps the original's screen and colour RAM per room
    tools/compare_cells.py  diffs that against the port, cell by cell
    tools/dump_title.mon    dumps the original's title framebuffer
    tools/compare_title.py  diffs that against the port, pixel by pixel
    tools/vice_ticrate.py   the original's tic rate, by cycle count in VICE
    tools/motion_metrics.py tic rate off any 60 fps recording
    tools/ramcheck.py       link-time check that the hot code is out of ROM

Frame tables are *found* rather than hand-transcribed, and the disassembler
follows control flow rather than sweeping linearly -- see `docs/EXTRACTION.md`
for why both matter and what turned up.

## Testing

    make -f Makefile.host check    # plotter, collision, spawn, AI, overlap,
                                   # play, walls, map, lair, speed, colours,
                                   # items, enemies, roamer, collect, rows,
                                   # gate, player
    make -f Makefile.host golden   # all 32 rooms, fingerprinted

`shamushost rooms <dir> [items]` renders every room to PPM; the optional second
argument is a `$88` mask, so `0x88` shows a keyhole opened and its door gone.

Behaviour over time is tested from inside the ROM rather than by driving the
emulator:

    scripts/build.sh AUTOPILOT=1   # compiles a replay script into the cart
    scripts/build.sh PROFILE=1     # frame-time breakdown, drawn in the border
    scripts/build.sh PROFFINE=1    # the same at microsecond grain; console only

The profile times the loop as it ships and draws seven numbers beside the
playfield, where a console shows them (`platform/lp_profile.c` says what each
is). That matters because LoopyMSE charges only for instructions fetched from
the cartridge: data accesses and the DMA blit are free there, so its timings
compare two builds and are not a console's. For the same reason the per-tic
pixel loops run from the CPU's on-chip RAM and libgcc's shift and multiply
helpers from work RAM, and `tools/ramcheck.py` fails the link if they stop
doing so; see `docs/FIDELITY.md`.

`scripts/capture.ps1 -HoldKey RIGHT` keeps a key down *across* the screenshots
and releases it after. `-Keys` runs to completion before any shot is taken, so
without it nothing that only exists while a button is held can be captured --
the player's directional sprite, for instance. `WAIT:ms` in `-Keys` pauses
without pressing anything.

Two traps when driving it. The game is running the whole time, so every idle
second before the shot is a chance to die; a capture that "did not register the
input" is usually a title screen the player fell back to. And several rooms
have **green** walls, the same green as the title's credits, so "is there green
on screen" does not tell a game screen from the title.

LoopyMSE reads SDL's low-level input queue and samples the pad once per field,
so synthesised keypresses land on a minority of frames. That is fine for a
screenshot and useless for "does firing make a sound" — a question that stalled
Phase 7 until the autopilot build answered it in one run. See
`platform/lp_autopilot.c`.

The host harness builds the same `src/` natively under ASan and UBSan. The
target has no MMU and no meaningful fault handler, so an out-of-bounds write
there is a mystery days later; here it is a stack trace immediately.

Rendering is cross-checked three ways. The strongest is against the cartridge
itself:

    python3 tools/dump_rooms.py --rom shamus.a0 --out build/orig_cells             --rooms $(seq -s, 0 31)
    python3 tools/compare_cells.py --orig build/orig_cells

That dumps the original's live screen and colour RAM out of VICE for each room
and diffs it against the port's, cell by cell. **All 32 rooms currently match
exactly**, which covers the wall layout, both per-room wall colours, the locked
doors, the keys and the collectables in one pass.

The title screen goes further, and is compared *pixel* for pixel:

    python3 tools/compare_title.py --chargen title_chargen.bin --zp title_zp.bin

Screen RAM only holds wall codes; everything drawn as pixels -- all the text,
the legend, the animated icons -- lives in the character generator, and the
title is the one screen fixed enough to diff there. Its static content and its
icons currently match the cartridge exactly.

Both comparisons are worth more than the golden baseline, because a fingerprint
pins the renderer against *itself*. Between them they have found: a one-cell
hole in every horizontal wall, a green background the game never uses, a legend
name missing a letter, and every animated sprite in the game being drawn from
an address one to three rows out.

`tools/extract_rooms.py --png` is a Python reference renderer written before
the C one, and the two must agree on **which cells are walls and what colour
each is**, for every room. They are not
pixel-identical and never were -- the Python one fills a wall cell solid, where
the C one composes it through the animated wall glyph, so the chevrons are
present in one and not the other. The two derive their colours independently
from the cartridge, which is what makes the agreement worth anything.

## Progress

- [x] **Phase 0** — skeleton, toolchain, boot verified in LoopyMSE
- [x] **Phase 1** — extraction tooling (text, graphics, music, rooms, disassembler)
- [x] **Phase 4** — video backend: framebuffer, DMA blit, page flip, palette,
      verified on screen with cartridge assets *(brought forward, since the
      disassembly settled the architecture)*
- [x] **Phase 2** — room format recovered. Rooms are **stored**, four bytes
      each at `$B895`, one bit per wall segment; all 42 decode and render.
      See `docs/ROOMS.md`
- [x] **Phase 3** — hardware-free core (`src/vic.c`, `src/room.c`) plus host
      harness: same sources build for SH-1 and natively, with ASan/UBSan,
      plotter checks and a 32-room golden baseline
- [x] **Rooms on hardware** — all 32 rooms compose through the core and blit to
      Loopy video, with the wall animation (`sub_A02D`) running, and an
      XOR-drawn animated sprite moving over them
- [ ] **Phase 5** — gameplay. Done: movement, lethal walls, enemy spawning,
      enemy AI at the difficulty the room sets, object overlap, both bullet
      pools with the cartridge's own velocities, enemy aiming and fire, shot
      lifetime, explosions, contact death, lives and respawn, the 6-wide room
      map, level progression, scoring, the Lair and the Shadow fight, the
      game-speed setting, the three keys and keyholes that unlock the maze's
      doors, and all three kinds of enemy in their own pools of seven.
      Every enemy, item and scoring event in the cartridge is in: three enemy
      pools of seven, both Shadows, keys and keyholes, Extra Life and the
      five-way Mystery gamble, room $1B's sliding gate, and the player's own
      directional sprite and control scheme. Nothing system-level is
      outstanding. See `docs/GAMEPLAY.md`
- [x] **Phase 6** — title screen; text drawn as pixels from the VIC character
      ROM, exactly as `sub_B6AB` does
- [x] **Phase 7** — audio over the sound driver in `platform/lps/`. Shot, explosion and
      pickup triggers plus the title theme, all verified as real MIDI on the
      wire. The VIC tuning constant is pinned against a VICE recording, so the
      song is scored rather than guessed. Instrument choice is the one thing
      left, and it can only be settled by ear on a console — see
      `docs/AUDIO.md`
- [ ] **Phase 8** — polish and hardware verification

## Credits

*Shamus* was written by Tom Griner, published by HES under licence from
Synapse Software, 1983.

`boot/`, `include/` and the linker scripts are based on Kasami's
`loopy-homebrew-template` (zlib). The port is licensed under the GNU General
Public License, version 2 or later; see `COPYING` and `NOTICE.md`.
