# How Shamus actually draws

Shamus looks like a character-cell game and is not one. It is a **bitmap**
game, using the VIC's character generator as a framebuffer. This was
established by disassembly plus live memory dumps from VICE, and it changes
what the port's video backend should be.

## The evidence

**1. The character set is 4 KB, not 2 KB.** `$B5B1-$B5CA` zeroes `$1000-$1FFF`
through a zero-page pointer. At 16 bytes per 8x16 cell that is **256
characters**, not the 128 an 8x16 mode is usually assumed to cap at.

**2. Every screen cell has its own character.** The live screen RAM dump,
taken at a breakpoint during play:

    00 0B 16 21 2C 37 42 4D 58 63 6E 79 84 8F 9A A5 B0 BB C6 D1 DC E7
    01 0C 17 22 2D 38 43 4E 59 64 6F 7A 85 90 9B A6 B1 BC C7 D2 DD E8
    ...

which is exactly

    screen[row * 22 + col] == col * 11 + row

242 cells, 242 distinct codes, in column-major numbering. No character is ever
shared between two cells, so nothing is reused and the grid carries no
meaning. It is a flat 176x176 pixel surface addressed awkwardly.

**3. Drawing is XOR into the character definitions.** `$B5CB` is the object
plotter. It reads source bitmap data through `($02),Y`, shifts it right by
`$10` (a sub-cell X offset of 0-7 pixels) with an `LSR`/`ROR` pair so the bits
that fall off the right edge are kept, then:

    $B5EA  LDA ($00),Y     ; current charset byte
    $B5EC  EOR $0E
    $B5EE  STA ($00),Y     ; XOR the sprite in

    $B5F3  ADC #$B0        ; +176 = 11 rows x 16 bytes = the next column
    $B5F6  LDA ($00),Y
    $B5F8  EOR $0F         ; and the bits that carried across the cell edge
    $B5FA  STA ($00),Y

`ADC #$B0` stepping to the adjacent column is the column-major layout falling
straight out of the code, and the carry of `$0F` into it is what gives Shamus
**pixel-accurate horizontal movement on a character display**. XOR draw means
erase is the same operation repeated, which is why the game can move objects
without tracking backgrounds.

**4. Colour is still per-cell.** The colour RAM dump holds two values: `$1`
(white, 198 cells) and `$5` (green, 44 cells), with the top row entirely
green. So pixels are free but **colour is quantised to the 8x16 cell**, and
only the eight hires foreground colours are available. That constraint is
real and has to be reproduced.

At the captured moment, 82 of the 242 cells had any non-blank pixels.

## What this means for the port

The tilemap plan was chosen on the understanding that this is a character-cell
game whose artwork is stored as paired 8x8 blocks -- which is true of the
*storage* and false of the *display*. A hardware tilemap is the wrong fit:

- Every cell is unique, so there is no tile reuse to exploit. The whole point
  of a tilemap is that many cells share few tiles.
- Anything moving rewrites character definitions, so a moving object dirties
  its cells every frame. Reproducing that on a tilemap means re-uploading
  242 unique 8x16 cells -- 484 Loopy 8x8 tiles, ~15.5 KB of VRAM traffic --
  which is a framebuffer blit with extra bookkeeping in front of it.
- The XOR plotter has no tilemap equivalent at all.

**A software framebuffer with a DMA blit is the natural match**, because the
original is itself a framebuffer. It is also the approach every sibling port
converged on, so `platform/lp_video.c` can lift from loopy-sopwith rather than
being new code, and the tilemap entry format -- undocumented in the sibling
headers and flagged as the main new-code risk -- stops mattering.

Sketch:

    framebuffer[176 * 176]        8bpp, ~31 KB in work RAM
      |  DMAC ch0, 8-row bursts
      v
    BITMAP_VRAM, BM_MODE_8BPP_SHARED, centred at (40, 24)
      |
    page flip = one 16-bit store to BM_SCROLLY[0]

Per-cell colour is then just a matter of writing the right palette index per
pixel: the framebuffer byte is the colour, and the 8x16 cell attribute decides
which of the eight VIC foreground colours a pixel in that cell gets. The
palette-index-0-is-not-a-colour behaviour still does the right thing for the
global black background.

31 KB of framebuffer is comfortable against 512 KB of RAM, and it is well
under Sopwith's 51 KB, which ran fine.
