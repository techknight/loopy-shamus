# How rooms are stored

**Correction.** An earlier version of this document concluded that Shamus
generates its maze procedurally and stores no room data. That was wrong. Rooms
are stored, as **four bytes each**, at `$B895`.

The mistake is worth recording because of how it happened. The reasoning was
sound in form -- disassemble by control flow, account for every unreached byte,
observe that what is left cannot hold the rooms -- but it rested on a
mislabelled region. `$B6D3-$B93C` had been written down as "character
graphics" on the strength of the frame tables pointing into part of it, and the
room table sits in the same span, at the far end. Having been filed as
graphics, it was never counted. The leftover-bytes argument then correctly
proved that nothing *else* could be the rooms.

A region label that came from a guess was treated, one step later, as evidence.
The fix is not to guess less but to mark inferred bounds as inferred, which
`extract_gfx.py` now does for the graphics band.

## The format

Each room is 4 bytes; each bit selects one wall segment. The renderer is at
`$A086`:

    $59         room number
    X = $59 * 4 room record base

    $B895,X  ->  vertical segments,   offsets from $A059
    $B896,X  ->  vertical segments,   offsets from $A051
    $B897,X  ->  horizontal segments, offsets from $A067
    $B898,X  ->  horizontal segments, offsets from $A05F

Each byte is walked bit by bit against the mask table at `$A06F`, which is
exactly `80 40 20 10 08 04 02 01`. Where a bit is set, the corresponding entry
of the paired offset table gives a screen-RAM position and a wall is drawn
there. Four bytes x 8 bits is up to 32 segments per room.

The offset tables, all read with the same Y:

    $A051  03 08 0D 12 42 45 4A 4F
    $A059  54 57 87 8C 91 96
    $A05F  84 42 CA 88 46 04 CF 8D
    $A067  4B 09 D4 92 50 0E 96 54
    $A06F  80 40 20 10 08 04 02 01   <- bit masks

`$A059` holds six entries before `$A05F` begins, so `LDA $A059,Y` with Y of 6
or 7 reads on into the next table. That is ordinary 6502 economy, and ten wall
segments across the 32 rooms depend on it, so the generated C bakes the overrun
in rather than indexing past an array end.

## Drawing a segment

Walls are not drawn into the framebuffer. They are written to screen RAM as
**shared character codes**, which is why they cost four bytes a room instead of
a bitmap.

`sub_A0E6` -- vertical wall, four cells stacked:

    $A0FA  STA SCREEN_RAM,X    ; A = $FE
    $A105  ADC #$16            ; +22 = down one row
                               ; repeated four times, via sub_A0F8

`sub_A109` -- horizontal wall, **five** cells across:

    $A10E  STA SCREEN_RAM,X    ; A = $FF
    $A111  INX                 ; +1 = right one column
                               ; four times, then:
    $A11E  CMP #$45 : BEQ .    ; row 3, col 3
           CMP #$87 : BEQ .    ; row 6, col 3
           CMP #$57 : BEQ .    ; row 3, col 21
           CMP #$99 : BEQ .    ; row 6, col 21
    $A130  INX : STA SCREEN_RAM,X   ; otherwise a fifth cell

The two orientations are **not** the same length, and this document said they
were for a long time. A horizontal segment is five cells unless its fourth
lands on one of those four offsets, which are the ends of the middle band's
side openings -- a fifth cell there would seal a doorway.

Drawing four for both left a one-cell hole in the middle of every horizontal
wall in every room, which nothing caught for a long time: a single gap in a
fifteen-cell run reads as part of the chevron pattern, and the golden baseline
was pinning the port against itself rather than against the cartridge. Diffing
the port's screen RAM against a dump of the original's (`tools/vice_gate.mon`)
is what settled it, and room `$1B` now matches cell for cell.

Colour comes from `sub_A358` for horizontals and `sub_A369` for verticals,
written to colour RAM alongside -- the two are different colours per room; see
`docs/GAMEPLAY.md`.

## How this fits the framebuffer

`docs/VIDEO.md` establishes that screen RAM is initialised so every cell has
its own character, `screen[row*22+col] = col*11+row`, making the character
generator a framebuffer. Walls do not contradict that -- they refine it. The
screen is a hybrid:

| Screen codes | Character data | Role |
|---|---|---|
| 0-241 | `$1000-$1F1F` | one unique cell each: the 176x176 framebuffer |
| 242-255 | `$1F20-$1FFF` | 14 shared glyphs, including `$FE` and `$FF` |

242 cells x 16 bytes is `$1F20`, so the framebuffer stops exactly where the
shared glyphs begin -- and that is why the clear at `$B5B1` runs to `$1FFF`
rather than `$1F1F`.

## Room count: 32

From the game loop, not from guesswork:

    $B985  LDA $59        ; room number
    $B987  CMP #$20
    $B989  BEQ loc_B93D   ; done at 32

So rooms are numbered 0-31: **32 rooms**, 128 bytes at `$B895-$B914`.

An earlier pass said 42, from dividing the unreached region `$B895-$B93C` by 4.
That was a bound on the *region*, not a count of the *rooms*, and ten rooms
that do not exist were being decoded out of the trailing 40 bytes. This file's
own note to confirm the count against whatever bounds `$59` was the right
instinct, and acting on it moved the number.

The other comparisons against `$59` (`$06`, `$09`, `$11`, `$14`, `$1B`) are
special-room tests, presumably for keys, the Shadow and level exits.

## The wall glyphs

Found, and static ROM data all along. `loc_B99A` copies them into the character
generator on entry to the per-room loop:

    $B99C  LDA $B6E3,X : STA $1FF0,X    ; horizontal wall, char $FF
    $B9A2  LDA $B6D3,X : STA $1FE0,X    ; vertical wall,   char $FE

Sixteen bytes each, at **`$B6D3`** and **`$B6E3`** -- the very start of the
region that had been labelled the graphics band.

    vertical $FE                horizontal $FF
    81 81 81 99 A5 DB A5 C3     FF A0 A0 50 50 28 28 14
    81 81 81 99 A5 DB A5 C3     14 28 28 50 50 A0 A0 FF

    #......#                    ########
    #......#                    #.#.....
    #......#                    .#.#....
    #..##..#                    ..#.#...
    #.#..#.#                    ...#.#..
    ##.##.##                    ..#.#...
    #.#..#.#                    .#.#....
    ##....##                    #.#.....
    (repeats)                   ########

A decorative pillar in two identical 8-row halves, and a chevron corridor
between solid rails.

### They animate

`sub_A02D` rewrites both glyphs every frame: each byte of the horizontal glyph
is rotated right, and the vertical glyph is rolled up one byte with wraparound.

That is not an effect drawn over the walls -- it *is* the walls. Two cells of
character data animate every wall on screen at once, which is how an 8 KB
cartridge affords a shimmering maze. `shamus_animate_walls()` is the port.

### How it was missed

Four separate VICE dumps came back with an empty character generator, and the
reason was mundane: every one of them stopped at or before `$B997`. The copy is
at `$B99C-$B9A9`. The dumps were eight bytes short.

The theories that grew around that absence -- that the glyphs were built at
runtime, that 8x16 mode masked screen codes to 7 bits, that the title routine
`sub_A8A1` must be installing them -- were all attempts to explain an artefact
of where the breakpoint sat. What actually found it was a one-line search of
the disassembly for stores into `$1Fxx`, which would have worked at any point
and cost nothing.

When repeated observations of a running system disagree with a static reading
of its code, check the observation apparatus before inventing mechanisms.

## What this means for the port

Everything needed to draw a room is now extracted: 128 bytes of bitmask, four
offset tables, two short drawing primitives and two 16-byte glyphs. No
generator has to be reverse-engineered and no VICE room-dump fallback is
needed.

`tools/extract_rooms.py` decodes and renders all 32; `src/room.c` is the port
of the renderer; the host harness agrees with the Python reference renderer on
every room.

Still unidentified nearby: **`$B915-$B93C`** (40 bytes, freed up when the room
count dropped to 32) and **`$B83C-$B894`** (89 bytes). Both sit between the
graphics and the room table and are the obvious next things to name.
