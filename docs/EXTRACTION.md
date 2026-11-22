# What the cartridge contains

Findings from analysing `Shamus (Japan, USA) (En).a0`. Everything here was
read out of the ROM by the tools in `tools/`, not taken on trust from
secondary sources.

The cartridge is not in this repository and never may be. Supply it at build
time; `tools/vicrom.py` verifies it by MD5 and SHA-1 before reading a byte, so
a wrong or truncated dump fails loudly rather than producing subtly wrong
assets.

    md5   bb60cc27b5cabb90b41cf3827b295291
    sha1  e8ac7374bd5292edec15848660c64dcc3c748642
    size  8192 bytes, mapped $A000-$BFFF

## Boot

An autostart cartridge: the `A0CBM` signature sits at $A004, the cold-start
vector at $A000 points to **$A009**, and the NMI vector is the KERNAL's $FF56.

The entry stub disables RESTORE, calls KERNAL `$FDF9` for VIA/IO init, sets a
custom stack top, then `JSR $B55C` (video setup) and `JMP $B951` (main). The
KERNAL is touched exactly once. Everything else is bare metal, with zero page
$00-$AA as game state.

## Screen geometry

Decoded from the VIC register writes at $B55C:

| Register | Value | Meaning |
|---|---|---|
| `$9005` | `$8C` | character generator at **$1000, in RAM** |
| `$9002` | `$96` | **22 columns**; bit 7 set, so colour RAM at $9600 |
| `$9003` | `$17` | **11 rows**; bit 0 set, so **8x16 character cells** |
| `$9000` | `$05` | horizontal origin |
| `$9001` | `$19` | vertical origin |
| `$900E` | `$0F` | auxiliary colour / volume |
| `$900F` | `$08` | border black, background black |

So the playfield is **22 x 11 cells of 8x16 pixels = 176 x 176**, not the
VIC-20's default 22x23 grid of 8x8 cells. Shamus reprograms the chip for tall
cells, which also caps the character set at **128 glyphs**.

All four sound registers are in use -- $900A/$900B/$900C (three tone voices)
and $900D (noise) -- plus $900E for volume. Input is read from $911F-$9122.

## Text encoding: the lowercase bank

Text is stored in the character set's own indices, so displaying it is a copy
into screen RAM rather than a conversion.

The glyphs are **not in the cartridge** -- there is nowhere near enough room
for 128 tall characters. They come from the machine's own character generator
ROM (901460-03), and specifically from its **lowercase/uppercase bank at
$8800**, not the default uppercase/graphics bank at $8000. That bank is mixed
case:

    $01-$1A   lowercase a-z
    $41-$5A   uppercase A-Z

which is verified directly against the character ROM by `tools/vicchar.py`:
bank 2 code `$01` renders `a`, `$41` renders `A`, `$13` renders `s` and `$53`
renders `S`.

This is worth stating plainly because getting it wrong is easy and quiet. The
title is stored as `53 08 01 0D 15 13`. Read as one all-caps alphabet that is
`SHAMUS`; read correctly it is **`Shamus`** -- an uppercase S followed by
lowercase "hamus". The game's text is mixed case throughout, and an earlier
pass through this ROM that assumed a single alphabet produced capitals
everywhere and looked entirely plausible.

Recovered text:

| Where | Content |
|---|---|
| $A7D3 | `Shamus by Tom Griner     (c)1983 H.E.S.` |
| $A800 | `under license from   Synapse Software Inc.` |
| $A82B | `Keyhole` `Key` `Extra Life` `Mystery` `Shadow` `Robo-Droid` `Spiral Drones` `Snap Jumpers` |
| $AA40 | `Beginner` `Novice` `Advanced` `Expert` (four 8-byte records) |
| $A37A | `LEVEL` `ONE` `TWO` `LAIR` (plain ASCII, not screen codes) |

**Still open:** how the 8x8 glyphs fill 8x16 cells. The lowercase bank is 128
glyphs of 8 bytes; the character set at $1000 is 128 cells of 16. Whether the
glyph sits in the top half with the bottom blank, is stretched, or is paired
with something else is a question for the disassembly of the setup code around
$B55C-$B6BF. The port has to reproduce whatever that mapping is.

The character ROM, like the cartridge, is not in this repository and is
supplied at build time. `tools/vicchar.py` finds it by hash in `vic20/`,
whatever it is named.

## Graphics

Glyph data is stored as **8-byte blocks**: 8x8 hires bitmaps, one bit per
pixel, MSB leftmost. The VIC's 8x16 cells are formed from two stacked.

Animation sets are addressed by **split pointer tables** -- the 6502 has no
16-bit load, so an address array is kept as a run of high bytes followed by a
run of low bytes, indexed by the same register.

`tools/extract_gfx.py` finds these by scanning for that shape rather than
hand-transcribing offsets, which is how an extractor silently goes wrong six
months later. The test is a run of plausible high bytes, an equal-length low
run immediately after, all targets inside the graphics band, and a constant
stride. Four tables are found:

| Table | Entries | Targets | Contents |
|---|---|---|---|
| hi $AB26 / lo $AB2A | 4 | $B739-$B751 | a legged creature, 4 frames |
| hi $AC65 / lo $AC69 | 4 | $B81B-$B833 | dense to sparse -- reads as a death or explosion sequence |
| hi $B29B / lo $B2A3 | 8 | $B7DB-$B813 | **shots**: vertical, both diagonals, horizontal, x2 phases |
| hi $B358 / lo $B35C | 4 | $B771-$B789 | a blocky figure, 4 frames |

Note that blocks are **not** on a global 8-byte grid: $B771 and $B7DB are both
frame targets and are not congruent mod 8. Any tooling that assumes a single
aligned tile array will find nothing.

Which set is the player and which are enemies is deliberately not asserted
here. The names come from the disassembly, not from squinting at pixels.

### Band bounds are provisional

`GFX_START`/`GFX_END` in `extract_gfx.py` are generous guesses from the ROM
map. They are certainly too wide at the low end: the block at $B6C0 is
`B6 18 65 09 85 00 A5 01`, which reads perfectly well as 6502 and not at all
as a picture.

The span actually confirmed as graphics is what the frame tables reach:
**$B739-$B83B**. The band is left wide so the scanner can still find tables
pointing outside it; tightening it is a job for the disassembly, which will
say where code ends instead of guessing.

## ROM map

```
$A000-$A008  Cartridge header
$A009-$A02C  Cold-start entry stub
$A040-$A07F  Small lookup tables
$A080-$A6FF  MAIN GAME CODE (tables interleaved)
$A37A-$A388  Level-name fragments (ASCII)
$A700-$A77F  DATA - room/maze descriptor table (token stream, heavy $00 padding)
$A780-$A7CF  Code (title screen / keyboard poll)
$A7D3-$A877  TEXT: title, credits, item names
$A878-$AA3F  Code (text render + menu)
$AA40-$AA5F  TEXT: difficulty names
$AA60-$B1BF  Code (movement, collision, AI)
$B1C0-$B3FF  Code + frame pointer tables
$B400-$B55B  Code
$B55C-$B58F  VIC video init
$B590-$B6BF  Code
$B739-$B83B  GRAPHICS (confirmed via frame tables)
$B951        MAIN LOOP ENTRY
$BA5D-$BC9C  Anti-piracy ASCII text - dead padding, never displayed
$BC9D-$BFFF  $AA filler (867 bytes, verified uniform)
```

The tail is author padding -- Tom Griner's anti-piracy note, which the game
never reads -- followed by 867 bytes of `$AA`. That bounds the real code to
roughly **5.5 KB**, which is the amount that has to be disassembled.

## Music

`$A706-$A75F` is **music**, not the maze data it was assumed to be. The
disassembly is unambiguous: `sub_AAA5` reads it as 2-byte records and writes
them straight to the VIC's oscillators.

    $9F  song position, indexes the table as (position * 2)
    $82  tick counter within the current note

    byte 0  ->  VIC_OSC3 and VIC_OSC2   (both get the same value)
    byte 1  ->  VIC_OSC1
    $FF in byte 0 ends the song; the player resets $9F, so it loops

Volume is slammed to `$0F` when a note starts and decremented on every tick
after, giving a decay envelope rather than a flat gate. Notes are 3 ticks,
except positions `$1A`, `$1F` and `$24`, which are held for 7. (The code reads
as 4 and 8 at `$1B`, `$20` and `$25`; it sets `$82` to 1 on a note frame and
tests `$9F` after it has moved on, and VICE traces of the player confirm the
3, the 7 and the positions. See docs/AUDIO.md.)

44 notes, 144 ticks per loop, two voices. `tools/extract_music.py` transcribes
it; the recovered intervals land within ±0.36 semitones of equal temperament,
which is a good independent check on the pitch model (VIC frequency goes as
1/(256-value)). The absolute tuning is taken from a VICE recording of the
theme, 2.4% sharp of the arithmetic; docs/AUDIO.md says why it matters.

## Rooms are generated, not stored

The single biggest question about this cartridge, and it is now settled: there
is no room table. Recursive-descent disassembly reaches 68.9% of the ROM as
code and every unreached byte is accounted for as text, graphics, music or a
small lookup table -- leaving **140 bytes** unidentified in the whole
cartridge, in fragments of 4 to 44 bytes. Shamus has on the order of 128
rooms. They do not fit.

See `docs/ROOMS.md` for the full accounting and what it means for the port.
