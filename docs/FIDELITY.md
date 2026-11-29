# Where the port does not match the original

## Where this stands

Nothing system-level is outstanding: every enemy, item, scoring event, room
mechanic and control in the cartridge has been read and ported. What follows is
the record of what was got wrong along the way, which is the part of this file
still worth reading.

## What the first run on real hardware found

Everything in this port had been checked against VICE, the host harness and
LoopyMSE. The first session on a Loopy turned up five things, and the pattern
in them is worth more than the individual fixes: **three were caused by the
port second-guessing the original's design, and two by trusting the emulator
about timing.**

1. **The title music ran at one tempo.** It is supposed to follow the speed
   setting, and in the original it cannot do otherwise: `sub_AAA5` calls
   `sub_AB08` on a note frame and jumps to `sub_B183` on a decay frame, and
   both spin `($86 EOR 3) * 8` iterations. The music player *is* the title
   loop's clock. The port had deliberately decoupled the tempo from the speed
   setting as "the safer choice", which is precisely the kind of improvement
   this document exists to warn against.

2. **The difficulty could not be cycled on the title.** The platform read the
   pad every field and cleared the edge set; the speed governor then ran zero
   game ticks on most of those fields and threw the input away. On Beginner
   that is more than half of all presses. Edges are now held until a tick
   actually consumes them.

3. **The game ran at about half speed on Beginner.** The governor counted
   iterations of the main loop and assumed one per field. That is true on
   LoopyMSE, which does not model the cartridge fetch penalty, and false on
   hardware, where composing and blitting the framebuffer costs real time. It
   is now paced on the clock, and the rates are ticks per second measured off
   a recording of the original rather than derived from an estimate.

4. **Holding fire still let the player walk.** The core had the rule right --
   `$B215` skips the whole movement block while fire is down, so the stick aims
   instead of walking -- but `ReadInput` edge-triggered the A button, so the
   game saw it for one frame out of a press and the rule never engaged. The
   edge-trigger had been a workaround for holding fire emptying the bullet
   pool; the core now has the original's own answer to that, the `$1A` latch,
   so the workaround was both unnecessary and actively harmful.

5. **The player animated while standing still.** `sub_B1A6` falls out at
   `loc_B1C6` when no direction is pressed, *before* `loc_B1E5` adds `$0B` for
   the second frame -- so idle is frozen on frame 0 while up and down, which
   share the same glyph, do animate. Standing still is therefore its own
   facing, not the front facing with a flag.

A sixth arrived as soon as the fix for the fourth reached hardware:

6. **Only one shot per press.** "When I hold A and press a direction to fire
   (while still holding A), I cannot fire a second shot until I let go of A and
   hold it again." The `$1A` latch had been ported as "remember the direction we
   last fired in", which is half of it. `$B201 STA $1A` is **unconditional** --
   it stores whatever `sub_B2AB` returned, `$80` for "stick centred" included --
   and it is `loc_B267`, separately, that declines to file a bullet when the
   value is `$80`. So centring the stick under a held button re-arms the latch,
   and tapping directions against a held fire button shoots each time. Storing
   the latch only when a bullet actually went out left it stuck on the first
   direction and swallowed every repeat.

   The existing test would never have found it: it held one direction for twelve
   tics and asserted one shot, which the broken version also passed. `player`
   now taps a direction, centres, and taps again, expecting two.

None of these could have been caught by any comparison in this repository. The
cell and pixel diffs check what is drawn, not when; the host harness has no
clock; and LoopyMSE's timing is not the Loopy's. **Hardware is the only oracle
for timing and input.**

The sixth is also the clearest case of the pattern the other five share. Every
one of them is a place where the port kept the original's *outcome* and dropped
its *mechanism* -- an unconditional store, a loop that doubles as a clock, a
fall-through that skips a frame advance. The mechanism is usually the part that
looks redundant.

## The player sprite is directional -- answered

This file carried "is the player sprite directional?" from the beginning, and
the answer is **yes, for left and right**. `sub_B196`, reached from the input
handler `sub_B209`, draws him; `sub_B1A6` picks the figure from the live
joystick byte. Right is `$B7AF`, left is `$B7C5`, and up, down and standing
still all share the front-facing `$B799`. Each has a second frame `$0B` bytes
on.

The port had `$B799` plus `$B7AF`/`$B7BA` as an idle and a two-frame walk. That
is really the front figure's first frame and the entire right-facing pair, with
left and both second frames missing -- so three of the six figures in the game
had never been drawn.

Two gameplay rules came with it, and both matter more than the artwork: the
player moves **two** pixels an axis per tic, not one, and **holding fire stops
him moving** so the stick can aim. See `docs/GAMEPLAY.md`.

## Every animated sprite was drawn from the wrong address

`tools/extract_gfx.py` finds the game's four frame tables by scanning for split
pointer tables, and its own comment says the targets "are not laid out on one
global grid -- `$B771` and `$B7DB` are both frame-table targets and they are
not congruent mod 8". It knew. Then the C emitter did

    idx = [(t - GFX_START) // BLOCK_SIZE for t in targets]

and threw that away: a truncating divide rounds every non-aligned target down
to the block below it. Not one of the four tables is block-aligned --

| Table | Frames | Off by |
|---|---|---|
| `$AB26` Robo-Droid | `$B739 $B741 $B749 $B751` | 1 byte |
| `$B358` Spiral Drone | `$B771 $B779 $B781 $B789` | 1 byte |
| `$AC65` explosions | `$B81B $B823 $B82B $B833` | 3 bytes |
| `$B29B` bullets, all 8 | `$B7DB` onward | 3 bytes |

-- so every enemy, every shot and every explosion in the game was being drawn
from one to three rows out, with a row of whatever preceded the real glyph on
top. The header now emits the bytes at the address the table actually holds,
which removes the assumption instead of correcting it.

Found by diffing the title screen's character generator against the original's,
where the two animated legend icons came out shifted by exactly one row.

## The legend was missing a letter

The same diff found five bytes wrong in the cell just past "Robo-Droid" on the
title. The name is **"Robo-Droids"**, plural, like "Spiral Drones" and "Snap
Jumpers" beside it, and `sub_A8A1` draws it with `CPX #$0B` -- eleven
characters. `tools/extract_text.py` had it as ten.

Nothing downstream looked wrong, because the names run back to back with no
terminators and every *following* name still started in the right place. Only
the last letter of one row was missing, and only from a screen nobody had
compared.

`src/game.c` had a hand-typed copy of the eight names as well, which is how the
error survived a corrected table. It now draws them from `shamus_item_names`.

## Horizontal walls were a cell short, in every room

`sub_A109` draws five cells, not four -- with four exceptions where the fourth
lands on `$45`, `$57`, `$87` or `$99`. The port drew four for both
orientations, so every horizontal wall in every room had a one-cell hole in it.

Three things kept that hidden, and all three are worth naming:

- A single missing cell in a fifteen-cell run reads as part of the animated
  chevron pattern. It does not look like a hole.
- Every comparison against the original so far had been of *shape* -- does the
  maze have walls in the right places -- rather than of cells.
- The golden baseline pins the renderer against **itself**. It had been holding
  the wrong rendering stable since the rooms were first drawn, and would have
  gone on doing so indefinitely.

What found it was dumping the original's live screen RAM in room `$1B` and
diffing it against the port's, cell for cell. That is now zero-difference
across all 70 wall and gate cells, and `shamushost gate` pins the row that
proved it.

The general point: a fingerprint test tells you the renderer has not changed.
Only a comparison against the cartridge tells you it is right.

## Sprite heights were read backwards, and a capture caught it

`loc_B5CB` draws `A + 1` rows, because it does `LDY $0D` and then `DEY : BPL`,
so Y runs to zero inclusive. That was briefly read as `A`, and every sprite in
the game lost a row: the icons, both Shadows, the life icon, all three enemies.

Nothing about that looks wrong on screen, and every host test still passed --
they check state and layout, not glyph extents. What caught it was measuring
the icon column of the reference title capture and comparing it against the
same column of the port's, run for run. They now agree exactly: 16, 12, 11,
5 + 2, 5 + 5, 8, 8, 8.

The first attempt at that measurement was itself wrong -- the band was wide
enough to swallow the legend text, so each icon merged with the letters beside
it. It gave heights that looked reasonable and were not. Narrowing the band to
the icon's own eight pixels is what made the comparison mean anything.

Two lessons, both already in this file in other forms. A capture beats a
plausible reading of a routine -- the Lair Shadow's bounding box had *already*
measured 24 rows against the 23 then recorded, and that was explained away as a
rounding artefact instead of investigated. And a systematic-looking discovery
("every icon is a row too tall") deserves more suspicion than a one-off, not
less: four of those five were right to begin with.

`shamushost rows` now pins every sprite against the argument its own drawing
routine passes.

Unidentified cartridge bytes were 42 of 8192; `sub_A449` accounts for 18 of
them, the paired position tables at `$A437`/`$A440` that lay out the lives
display. `tools/dis6502.py --report` lists what is left.

## Capture the reference in NTSC

**Every reference capture must pass `-model vic20ntsc -ntsc`.** VICE defaults to
PAL, and the PAL captures used through most of this document came out 568x284
with the right of the screen cut off -- which is where the "screen looks wrong"
impression came from. NTSC gives 520x234 and the whole picture.

    xvic -model vic20ntsc -ntsc -cartA shamus.a0 \
         -limitcycles 15000000 -exitscreenshot shot.bmp -warp

The cartridge is the Japan/USA release and the supplied KERNAL is 901486-06,
NTSC -- so PAL was never the right machine to measure against.

That mistake cost real work. The player's at-rest sprite was measured off a PAL
capture as "14x11, horizontally doubled", and the doubling was an artefact of
the capture geometry, not the sprite. The byte search it led to happened to
land on the correct glyph, but the reasoning underneath it was built on a
distorted measurement and could just as easily have landed anywhere.

Reference screenshots captured from the real cartridge under VICE:
`build/orig_title.png` and `build/orig_game.png`. Both were taken with
`-exitscreenshot`; the in-game one needed `-initbreak 0xB951` plus a monitor
script setting `pc = b957` to step over the title's input wait.

Everything below is a gap between the port and that reference. All of it is
something this port *invented* rather than recovered, which is exactly the
category that needed checking against ground truth and had not been.

## Walls kill; they do not block — fixed

*This section is kept because the mistake is instructive. The port now kills.*

`shamus_point_free` was used to *prevent* the player entering a wall cell, with
per-axis sliding so the player corners smoothly along corridors. In the
original, touching a wall **kills you**. The maze is lethal, not solid.

That single difference changes what the game is. Threading gaps carefully is
the whole skill; sliding along a wall is not a thing you can do.

It also explains a run of failed reference captures. The player starts beside
walls, so moving up, down or left kills within a second or two, and after the
lives are gone the game returns to the title. Several capture attempts were
diagnosed as "the fire press did not register" when in fact the input worked
perfectly and the game had simply ended before the screenshot was taken. The
evidence for the wrong diagnosis -- a title screen in the capture -- was equally
consistent with the right one, and it was not checked.

Consequences, all now worked through:

- The player's wall test is a death test, not a movement test. `sub_B408`
  returns free/blocked and the *caller* decides what that means: for enemies
  ($B434) it means do not move, for shots ($AE81) it means expire. For the
  player it means die.
- **Lives exist**, and exhausting them returns to the title. That was
  behavioural evidence at the time; `loc_A466` has since been read and says
  `$87` outright.
- The twenty-hit counter at `$A0` is not a life counter and is not about enemy
  fire at all. It is the Shadow's, in the Lair, and it costs a level rather
  than a life. See `docs/GAMEPLAY.md`.
- Per-axis sliding in `move_player` is gone.

One correction to what this section originally said: the wall probe is not at
the player's coordinate. `$A3D6` offsets it to `($0A - 1, $0B + 2)` before
calling `sub_B434`, which then tests four points 8 apart. The port guessed the
four corners of a box at the origin, which was a pixel out in each direction.

## Colours — fixed, in two stages, and the first stage was a trap

The original distinguishes the two wall orientations by colour, and sprites,
text and the status line are white. The port drew everything white on a green
field, which was wrong twice over: green appears nowhere on a game screen, and
the orientations were not distinguished at all.

That much was measured off a capture of room 0:

| Element | VIC colour | RGB in the reference |
|---|---|---|
| Horizontal walls | yellow | `FF FF 4E` |
| Vertical walls | cyan | `80 FF FF` |
| Sprites, text, status | white | `FF FF FF` |

**And then those two values were hard-coded for every room, which is the
interesting part.** They are right for room 0 and wrong for the other 31. This
document said at the time that reading `sub_A369` was the correct fix rather
than hard-coding what one capture showed, and then the hard-coding shipped
anyway and sat there looking finished, because the one room anybody ever
screenshotted was the one it was right for.

Both routines have since been read:

    sub_A358   ; horizontals -- $A134, $A13B, just after writing $FF
        LDA $59 : AND #$03 : TAX : LDA $A365,X

    sub_A369   ; verticals -- $A0FD, just after $A0F8 wrote $FE
        LDA $59 : TAX : LDA $A358,X : AND #$03 : TAX : LDA $A365,X

`$A365` is `07 05 03 04` -- yellow, green, cyan, purple. Horizontals are simply
`room & 3`. Verticals take a per-room index from `$A358`, and **`$A358` is
`sub_A358` itself**: the bytes being read as a colour index are that routine's
own opcodes, then the colour table, then `sub_A369`'s opcodes. Whether that was
intended is unknowable; the hardware reads those bytes and the screen shows the
result, so they are transcribed as data.

Confirmed twice, against captures rather than against the code that generated
them. Room 0 comes out yellow over cyan, which is `build/orig_game.png`. The
Lair, record `$21`, comes out green over yellow, which is what
`tools/vice_lair.mon` captures. All four colours are used across the 32 rooms.

Pinned by `shamushost colours`. Regenerating the golden baseline for this
changed rooms 01-31 and left room 00 alone, which is exactly the shape the bug
predicts -- see `test/golden/README.md`.

## The title screen is not the original's

The port shows five centred lines of credits. The original shows:

1. Credits at the top, in **green** -- the only green on any screen
2. A **legend of the eight items and enemies**, each with an icon to its left,
   in white: `Keyhole`, `Key`, `Extra Life`, `Mystery`, `Shadow`,
   `Robo-Droid`, `Spiral Drones`, `Snap Jumpers`
3. The current difficulty (`Beginner`)
4. The player sprite, centred below

So the `$A82B` strings are a **legend with icons**, not decoration. The icons
are glyphs the port has already extracted but never identified as such, and
they pair one-to-one with those eight names -- which also finally says what
several of the unlabelled frame tables are for.

`sub_A8A1` draws all of this and only its opening was traced.

## A cell holds two text glyphs, stacked

The status line reads `Room` above `0`, and `LEVEL` above `ONE`, with each pair
inside what is one 8x16 character row. So a cell displays **two stacked 8x8
glyphs**, giving 22 columns x 22 text rows.

This answers the question left open in `docs/EXTRACTION.md` since Phase 1 --
how an 8x8 character ROM fills 8x16 cells. It does not stretch or blank-pad;
it packs two rows per cell.

The port's `shamus_draw_text` places one glyph per 16-pixel row, so its text is
half the original's density and lines land in the wrong places.

## There is a status line — recovered

The bottom of the screen shows `Room <n>` and `LEVEL ONE`, and there is a block
of small figures in the top right.

`sub_A154` draws `"Room"` at (0, $A0) and the number at (8, $A8), and
`loc_A389` draws `"LEVEL"` at ($32, $A0) with the name at ($3A, $A8) -- from
the four fragments packed end to end at `$A37A`: `LEVEL`, `ONE`, `TWO`, `LAIR`.
In the Lair the word `LEVEL` is skipped, so that screen reads just `LAIR`.

The port had those two x positions at 72 and 80, measured off a screenshot;
they are 50 and 58.

The two counters at ($70, $A0) and ($70, $A8) are the score and the best score
so far, drawn by `sub_B10E`. The port had them at x = 144 as a pair of hardcoded
zeroes; they are at $70 and they count.

The small figures in the top right are the lives. `sub_A449` draws one per
remaining life, positioned from the paired tables at `$A437` and `$A440` -- nine
slots, three columns of three -- and the count is clamped to nine, so a tenth
life is held but not shown.

## The title screen is animated

It is an attract screen, not a static page. Six captures at increasing cycle
counts (`build/orig_title_anim.png`) show two things moving:

1. **Every one of the eight legend icons animates in place.** They are not
   static pictures beside the names -- each cycles its own frames, so the
   Robo-Droid, Spiral Drone and Snap Jumper icons visibly change shape. That
   is what the several unlabelled frame tables are for.

2. **The player sprite walks across the bottom of the screen**, left to right,
   animating as it goes. The differing-pixel bounding box grows rightward
   across the captures, from x=172 to x=226, which is that walk.

The port's title is static. Reproducing this means driving both the icon
animations and the walk from `sub_A8A1`.

## sub_A8A1, read

### Text is placed in 8-pixel steps, both ways

`sub_A885(row)` sets `$09 = row`, `$08 = 15`, `X = 0`. `sub_A870(char)` draws
one glyph through `sub_B6AB`, then `sub_A891` adds **8** to `$08`; when `$08`
reaches `$B0` (176) it wraps to 0 and `sub_A899` adds **8** to `$09`.

So characters step 8 pixels across *and* 8 pixels down. That is the two-glyphs
-per-cell layout falling out of the code, and it confirms what the status line
showed: the text grid is 22x22 of 8x8, not 22x11 of 8x16.

X starts at 15, which is what leaves room for the icon to the left of each name.

### The legend, with its rows

Each name is drawn at a fixed pixel row:

| Row (`$09`) | String | Address | Length |
|---|---|---|---|
| $30 (48) | `Keyhole` | $A82B | 7 |
| $3E (62) | `Key` | $A832 | 3 |
| $4A (74) | `Extra Life` | $A835 | 10 |
| $56 (86) | `Mystery` | $A83F | 7 |
| $64 (100) | `Shadow` | $A846 | 6 |
| $70 (112) | `Robo-Droid` | $A84C | 11 |
| $7A (122) | `Spiral Drones` | $A857 | 13 |
| $84 (132) | `Snap Jumpers` | $A864 | 12 |

### The icons, and what draws them

`sub_A9EE` draws icons at `$08 = 0` on the same rows, each by a different
routine:

    $09 = $4A (74)  -> loc_AEA8    ; Extra Life
    $09 = $56 (86)  -> loc_AEC4    ; Mystery
    $09 = $70 (112) -> sub_AB38    ; Robo-Droid
    $09 = $7A (122) -> loc_B36A    ; Spiral Drones

**`loc_B36A` is the Spiral Drone.** That is the four-frame set at `$B358` which
this port has been drawing as the player. It is not the player -- it is a
spinning drone, which is exactly why `loc_B36A` picks its frame from a global
counter rather than from a direction: a spin does not depend on where anything
is facing.

The remaining four icons (Keyhole, Key, Shadow, Snap Jumpers) are drawn by
routines `sub_A9EE` calls before the four above; `$A966`-`$A97D` turned out to
be the animation loop rather than more icon draws.

### The title's animation loop, `$A962`-`$A99B`

    $0A = 0                       ; the player's x, from the left edge
    JSR sub_AA0E                  ; draw the player
    $9F = 0                       ; music position

    loop:
      JSR sub_AAA5                ; play one step of the music
      LDA VIC_RASTER : BNE *      ; wait for the raster -- the frame sync
      JSR sub_A9EE                ; erase the icons (XOR)
      INC $0C                     ; advance the frame counter
      JSR sub_A9EE                ; redraw them one frame on
      DEC $0C
      JSR sub_AA0E                ; erase the player
      INC $0C
      INC $82
      INC $0A                     ; walk one pixel right
      LDA $0A : CMP #$9F : BCC .  ; wrap at 159
        $0A = 0
      JSR sub_AA0E                ; redraw the player
      JSR sub_AA7E
      JSR sub_B662                ; sample the joystick for entropy
      LDA $1A                     ; and for the start press

So the title screen is the game's own loop in miniature: XOR erase, advance,
XOR draw, synced to the raster. The icons animate because `$0C` -- the same
global frame counter the drone spin uses -- is incremented between the erase
and the draw. The player walks because `$0A`, the real player x variable, is
incremented every frame and wrapped at 159.

**It also plays the music.** `sub_AAA5` is the player for the 44-note table at
`$A706` that this port extracted in Phase 1 and never found a use for. That
table is the title theme.

### The player's glyphs, `sub_AD36`

    $02/$03 = $B759           ; default glyph
    LDA $08 : ADC $09 : AND #$07 : CMP #$04
    BCC  -> $02/$03 = $B765   ; the other glyph
    A = $0B                   ; 12 rows, not 8
    JMP loc_B5CB

Two source glyphs at **$B759** and **$B765**, chosen by `(x + y) & 7 < 4` --
so which half is drawn alternates as the figure moves, which is what animates
the walk. Height is `$0B`, **12 rows**, not the 8 every other sprite uses.

## The player sprite is two glyphs wide

`sub_AA0E` draws it, and the shape is explicit:

    LDA $0A : STA $08        ; x = the player's own coordinate
    LDA #$A2 : STA $09       ; y = 162
    JSR sub_AD36             ; first glyph
    LDA $0A : ADC #$09 : STA $08   ; x + 9
    LDA #$A3 : STA $09       ; y = 163, one pixel lower
    ...

So the player is **two glyphs, 9 pixels apart horizontally and offset one pixel
vertically** -- not the single 8x8 block the port draws. The deliberate
one-pixel stagger is what gives the walking figure its shape.

It is drawn from `$0A`, the player's live x coordinate, which is why it walks
across the title: the attract screen is running the real player variable.

That is very likely why it cannot be picked out in the port's screens. The port
has been assuming the four-frame set at `$B358` is the player, on the strength
of it being a four-frame animation, but `loc_B36A` selects its frame from a
**global counter** rather than a direction or a per-object field -- weak
evidence for a player and better evidence for something ambient.

The title's isolated walking figure is the cleanest identification available:
whatever `sub_A8A1` draws there is the player, and it is a two-glyph sprite.

## sub_AA33 is the life icon, not the player

Recorded here and in `src/shamus.h` for a long time as the player's own draw
routine, on the grounds that it is reached from inside the game where
`sub_AD36` never is. Reading it settles it the other way:

    $AA33  $02/$03 = $B7BA        ; one glyph, no table
           A = $0A                ; ten rows
           JMP loc_B5CB

No frame counter, no direction, no second glyph -- and its only caller is
`$A45F`, the loop inside `sub_A449` that stamps out the lives display. So the
routine that draws the player while the game is running has still not been
found, and the sprite the port uses is a match from a capture rather than from
a call graph.

That is the same shape of error as the Spiral Drone: a routine identified by
what looked like corroborating evidence, without reading its callers.

## $A0 was read backwards, twice

Worth recording as a method failure rather than only fixing.

`$A0` counts to twenty and then resets the level. That much was clear early. The
first reading here made it the player's tolerance for enemy fire; the second,
after `sub_AF3A` turned up, made it the Shadow wearing the player down. Both
were inferred from the counter and its consequence. Neither read the routine
that increments it.

`sub_ABE1` scans `$11,X`. `$11,X` is the player's own three bullets. So the
counter is the Shadow's health and twenty of them kill it -- `$AF7A` is the
reward for finishing the game, not a punishment.

The same mistake as the wall test and the Spiral Drone, in a third costume: a
routine's meaning lives in what it touches and who calls it, and a plausible
story about the surrounding state is not evidence. The check that would have
caught it each time takes a minute -- open the routine and see which array it
walks.

## What the second hardware session found

Five in one report, once the pacing was right enough to judge play by feel.
The pattern this time: three were port constants tuned by eye back when the
game ran twice too fast, and the listing had the true numbers all along.

1. **Player shots could not outrun the player.** The port stepped both
   bullet pools once by the `$B2EE` table. The player's mover (`sub_B301`)
   adds the table **four times per axis** -- 8 px a tic on the cardinals.
   The enemies' mover really is 1x, but the loop runs it twice a pass
   outside room 0. Two movers now, transcribed separately, different
   bounds and wall-test quirks included; see docs/GAMEPLAY.md.
2. **Enemies fired player-styled bullets.** `sub_AE1B` draws enemy shots as
   three thin rows ($B83E vertical, $B83B otherwise); the port drew both
   pools with the player's eight-row glyphs.
3. **The walls crawled at a quarter speed.** `WALL_ANIM_DIV 4` was tuned by
   eye in the 28-tics/s era. `$BA04` calls `sub_A02D` unconditionally every
   pass and the routine has no gate: the chevrons step every tic. (This
   also retro-explains the reference video's spectrum, whose strongest line
   sits at the tic rate because the walls dominate it.)
4. **A ghost Shadow stood at the Lair's spawn point.** `shadow_update`'s
   opening XOR call is an *erase* of the previous draw; the port never made
   the initial draw the original does on entry (`$B9E3: JSR sub_AF15`), so
   the first "erase" painted a permanent second Shadow.
5. **The title inherited Expert after a finished game.** Killing the Shadow
   forces `$86` to 3, and the original leaves it there for the title too.
   By request the port now restores the difficulty the game was started on
   when play returns to the title -- a deliberate deviation, recorded in
   `enter_title`. The in-game force to Expert is untouched.

## The speed table mistook the title loop for the game loop

The old priority #1 -- "whether Beginner is now the right speed" -- had the
right suspicion and understated it. Measured directly (2026-08-11), the game
ran **better than twice too fast** on Beginner, and the shape of the mechanism
was wrong too, not just the constant.

The 27.6 tics/s figure came from note spacing in a WAV of the title theme,
divided by four ticks a note, minus `sub_B183`'s delay -- leaving "about 5600
cycles of real work per pass", extrapolated to all four settings. Three
mistakes stacked:

- **The title loop is not the game loop.** The title waits on the raster
  (`$A962: LDA VIC_RASTER : BNE *`) and its body includes the music delay, so
  a title pass quantizes to a whole number of fields per setting -- measured
  3/2/2/1 fields, i.e. 20.2/29.8/30.2/59.5 passes a second. (That
  quantization is also why toggling the difficulty audibly re-times the
  theme.) Note spacing in title audio was never evidence about the game loop.
- **The game loop's real work is ~46-62k cycles a pass, not 5600.** A monitor
  tracepoint pair around `$BA4C` -- VICE prints an absolute cycle counter on
  every trace line -- gives the busy-wait exactly (31256/22456/13656/4856 by
  setting) and the surrounding work directly.
- **The work varies with what is alive**, so the original genuinely speeds up
  as a room empties: ~12.65 tics/s idle in room 0 with every pool full, up to
  ~18.2 in the reference playthrough's lightest stretches. A fixed rate of
  any value would flatten that.

The governor now charges each tic the measured cost of the original's pass --
`shamus_delay_cycles[$86] + fitted work per live enemy` -- and real time buys
tics at NTSC cycle speed. The title runs on its own field-quantized costs.
`tools/vice_ticrate.py` reproduces every measurement; `shamushost speed` pins
the cost model; `tools/motion_metrics.py` reads tic rates off any 60 fps
capture (the reference playthrough, a LoopyMSE recording via
`scripts/record-emu.ps1`, or filmed hardware) so the port and the original
can be compared number for number. Measured this way, the reference's
Beginner-era segments span 12.7-18.2 tics/s and the port's sit inside that
envelope; the late-game 21-26 tics/s segments are the original's own
$86-forced-to-Expert behaviour after the Shadow dies, which the port also
carries.

The long passes are reproduced: the death pass decomposes (tracepoints at
$BA52/$B985/$B994) into sub_A4BC's animation at 905k cycles -- the same on
every setting, so it is not $86-paced -- then 87.5k of room painting and a
normal pass's worth of spawn work. Room entries -- doors included -- charge
the 86 ms painting beat to the governor as pause debt. The death animation
is *run* rather than charged: sub_A4BC turned out to be an "OUCH!" speech
balloon (three 12-row glyphs at $B841/$B84D/$B859, drawn a cell right of
the corpse and five up, skipped when the player is past x $90 -- and
occluded wherever a column lands under a wall cell, which the shared-glyph
screen makes automatic), a strobing player figure, and a noise burst under
a rising sweep. The port draws the balloon on the death tic, strobes the
corpse for SHAMUS_DEATH_TICS field-priced tics totalling the measured 905k
cycles, and only then takes the life -- verified against a VICE capture
taken mid-animation (`until $a525` after the first natural death;
tools/vice_ticrate.py's tracepoint told the cycle to stop at).

One thing this pass deliberately did **not** transcribe, recorded here so it
is not mistaken for an oversight: the fitted work constants
(`SHAMUS_WORK_BASE`/`SHAMUS_WORK_ENEMY` in src/game.c) are a two-point
linear fit to measured endpoints, not a cycle count of the original's
routines. The strobe is also a once-a-field approximation of the original's
~289 Hz XOR churn, which no 60 Hz display can show anyway.

## The renderer now pays per cell, not per frame

The other half of "choppy": every loop iteration composed all 242 cells and
blitted 45 KB, then waited for vsync -- so on Beginner most fields did all of
that work to display an unchanged picture, and every tic was quantized to
however long a frame took to draw. Three changes, in order of effect:

1. **Zero-tic fields skip compose, blit and vsync entirely.** Everything
   visible changes inside a game tic (the title's walker included), so the
   loop now idles at the 2 ms clock grain and tics land within 2 ms of their
   due time whatever a frame costs. This is the direct fix for tics
   quantizing to frame boundaries.
2. **Dirty-cell composition.** Every writer of VIC state marks the cells it
   touches (the XOR plotter's carry included; the wall animation marks every
   cell wearing the two animated glyphs); `shamus_compose_dirty` composes
   only those. The full composer stays as the reference, and `shamushost
   dirty` pins the two equivalent over a 12,000-tic random session covering
   the title, difficulty cycling, room hops, the gate room and deaths.
3. **Banded blits with per-page pending masks.** A 16-row DMA band is exactly
   one cell row, and a dirty band must reach *both* VRAM pages before its bit
   clears -- the framebuffer always holds the complete newest image, so a
   page that sat out a frame catches up the next time it is the back page.

On LoopyMSE with PROFILE=1 the pipeline is now vsync-bound: game update
~1 ms, dirty compose ~0.25-1.25 ms against the historical 51.6 ms full
compose. The blit and cartridge-fetch numbers still cannot be trusted from
the emulator; see the hardware checklist.

## Where the code runs from, and what that is expected to buy

Two sibling ports (loopy-attorney, loopy-pbob) spent the autumn measuring the
console itself, and their numbers changed how this one is laid out. None of
what follows alters what the game does -- the host suites, the golden rooms
and a tic rate read off a recording (12.59 tics/s in a full room 0, against
the original's 12.65) are as before -- and none of it shows in LoopyMSE,
which charges for instructions fetched from the cartridge and for nothing
else. **The gains are predictions from those ports' console benches until a
console says otherwise**; the profiler below is how it gets to say.

What the benches found, in bus cycles: an opcode from the cartridge costs 3
(the BIOS leaves it at two wait states); work RAM costs 1 inside the 1 KB
DRAM row that is open and 3 to change row; the SH7021's own 1 KB of RAM is
off the bus at about 1. The trap is the middle one. A loop in work RAM that
also reads and writes work RAM changes row on nearly every fetch, and
measured *slower* than the same loop left in the cartridge (6.65 cycles an
instruction against 5.18; on-chip, 1.90).

So:

- **The plotter and the dirty composer run from on-chip RAM**
  (`SHAMUS_HOT`, 880 of its 1008 bytes, their lookup table beside them).
  Between them they are a tic's drawing: every moving object is XOR-ed out
  and in again, and every wall cell is recomposed, because the walls
  animate.
- **Their inner loops no longer call libgcc.** The SH-1 shifts by 1, 2, 8 or
  16 and multiplies 16 bits by 16; anything else is a subroutine. The
  composer's `nib[] * colour` was two 32-bit multiplies per cell row (7744
  for a full screen), its `row * stride` another, the plotter's three shifts
  per span three more, and the wall animation divided every cell index by 22
  twice. All now step by addition, AND, or single-place shifts.
- **The shift and multiply helpers that remain are in work RAM**
  (`tools/loopy.ld`). They touch only registers, so the row trap does not
  apply. The sound driver calls them from the 500 Hz interrupt.
- **The VDP's fast bitmap access bit is on** (`0x0C05E000` bit 0): on
  loopy-attorney's console, DMA into the bitmap went from 4.5 to 3.5 cycles
  a word with the picture clean.
- `tools/ramcheck.py` runs at link time and fails the build if any of the
  above drifts back into the cartridge, since nothing else would notice.

Also taken from them: the layer registers are written again after the
`bios_vdpMode()` that turns scanning on (it reprogrammed registers under
loopy-pbob), and stopping the title music -- the one sound-driver call made
outside the interrupt -- now blocks the interrupt while it queues its
note-offs.

### The clock that cannot lose a tick

The governor paces the game's tics on the 2 ms interrupt, and the present
waits in `bios_vsync()`. loopy-maniac timed its console with a stopwatch
against an on-screen counter and found that interrupt losing **over half its
ticks** while the game sat in that wait: the compare flag is one bit, the
BIOS holds interrupts off, and two ticks merge into one handler run. The
loss follows what is on the screen, so no constant corrects it, and here it
would run the game -- and the title theme, which counts the same ticks --
slow by however much time the loop spends in the vblank wait.

So at boot `LP_ClockCalibrate` (`platform/lp_clock.c`, maniac's two-stage
probe) looks for a console: the debug SCI's transmit flag rising, then ITU2
seen to count. On a console the tick handler reads the elapsed time from
ITU2, free-running at the same 2 MHz, and turns it into ticks; a late or
merged run reads a larger delta and loses nothing. The music and effects
step once per tick of time, not per handler run. Under LoopyMSE (0.5.3
checked) the probe finds an emulator, whose interrupts queue rather than
merge, and nothing changes: the profile build reads `TIC 833` and `IRQ 0833`
there, as before.

### The log in SRAM

The game keeps only its high score in SRAM (the last 16 bytes, since
2026-11-22), so a profile build (`PROFILE=1` or
`PROFFINE=1`) logs there, after loopy-pbob's and loopy-prince's PROFLOG:
every window of the border readout as raw counts, with what the game was
doing over it (title, death or fanfare frames, level, room, speed, enemies
and shots alive, tics run, passes that had to catch up, bands blitted, the
worst frame's own phases), and the moments around it -- START pressed, a game
begun, a life lost, a new level, back to the title. Each power-on is a boot
of its own, tagged with the ROM's checksum; nothing is cleared at power-on.
The windows are a ring of 141, about ten minutes. `tools/proflog.py` reads a
dump, word-swapped or not, groups the windows by situation and, with
`--vs`, sets two logs side by side. `platform/lp_proflog.c` has the layout.

LoopyMSE writes its copy beside the ROM as `.sav`. Two autopilot sessions
there (0.5.3) read back as two boots, every mark in place, `TIC 833`, nothing
lost, and eight or nine of the eleven bands blitted each frame in play: on
a console the blit will cost most of what a full screen does.

### The first console logs (2026-11-21)

Two dumps from the owner's console, v1.0 with PROFFINE: 11.5 minutes played
by hand (level 1 through to level 2) and 4.3 minutes of the autopilot.

- **The clock** found the console and ran on the free-running counter, and
  the cartridge ran at one wait state. The interrupt itself lost no ticks
  in this game (runs equal ticks over both sessions), so maniac's loss does
  not happen here and the counter is a safety net. `TIC` read 837 against
  834.2 for NTSC fields: the counter and the display agree to 0.36%,
  presumably the Loopy's own field rate rather than a clock error, since
  maniac stopwatched this counter at exactly 2.000 MHz.
- **The cost of a frame** in play on Beginner: update 4.7 ms, compose 3.2,
  blit 4.1 (about 0.45 ms a band, nine bands a frame), 12 ms of work against
  some 63 ms between presents at 15.8 tics a second, inside the reference's
  12.7-18.2. The worst frame of a window averaged 23 ms and reached 42, a
  room being drawn; 1.7% of frames passed a field. The governor fell behind
  twice in 11 minutes (two passes ran two tics) and never reached its cap.
  Changed-columns blitting would save little of 4 ms and is not worth doing.
- **The owner's notes:** splash, picture, speed, the title's difficulty and
  tempo, and firing all good. Two sound faults, fixed the same day: a
  repeated note of the theme merged into one (see docs/AUDIO.md), and the
  pickup was three octaves high and 10 ms long -- the shot, explosion and
  pickup had been stepped by the 2 ms clock instead of once a game tic.

## Priority

1. **A pass on real hardware** -- still the only oracle for timing. The
   release ROM is `release/Shamus (Japan, USA) (En) (v1.0) (Aftermarket)
   (Unl).bin`; the profile ROMs are built into `../hardware-roms/`. The
   checklist, in order:
   - The v1.0 release ROM: that it boots, shows the Sticker Shock screen
     and draws the game at all. The on-chip
     section, the helpers in work RAM, the fast bitmap bit and one wait
     state on the cartridge have each run on a console in the sibling ports,
     but never in this one. A picture with wrong or missing pixels in the
     playfield points at the fast bitmap bit first (`ProgramLayers`,
     lp_video.c); a crash or a game that behaves oddly from the start, at
     the wait state (try a `CARTWAIT=2` build).
   - Feel, same ROM: Beginner against the reference playthrough, especially
     that the game visibly quickens as a room is cleared, and the title
     tempo jumping with the difficulty toggle.
   - `LoopyShamus-v1.0-profile-fine`: play it and dump the SRAM; no photos
     of the border are needed, since every window goes into the log. Play
     the title, level 1 and a few deaths, and if possible some of each
     speed. Keep a session under ten minutes, or the ring starts over its
     oldest windows. Then `tools/proflog.py DUMP`. What it answers first is
     the clock: whether it found the console and runs on the free-running
     counter, how many ticks the interrupt alone loses, and `TIC` near 834.
     Then `MAX` against 16.7 ms, and `BLT`, which no emulator can show. The
     border still shows the same numbers (`IRQ`'s leading 1 is the counter;
     `platform/lp_profile.c` explains each line).

     No stopwatch is needed. The counter's rate is settled: loopy-maniac
     stopwatched this same counter on its console (ITU2 at F_CPU/8, two
     120 s rounds, exactly 2.000 MHz), and loopy-prince's ten-minute check
     on the same clock agreed. The log checks it again against the
     display's own field rate: each flip interval is rounded to whole
     fields, so `TIC` drifts from 834 by any error in the counter's rate
     (up to the 10% or so where the rounding would slip a field), and the
     reader prints that error. START still marks the clock if a stopwatch
     check is ever wanted (`--stopwatch`).
   - `LoopyShamus-v1.0-profile-fine-autopilot` plays the same script every
     run, for comparing two builds over identical frames, and against
     LoopyMSE's log of the same script (`--vs`). It logs into the same SRAM
     as its own boots; dump after each ROM, or keep the two together under
     ten minutes.
   - `Shamus (Japan, USA) (En) (v1.0) (Aftermarket) (Unl) (Solver
     autoplay).bin` (`FULLRUN=1`), built into `../autoplay/` with its
     little-endian copy in `LittleEndian-for-MAME/`, the way the other
     Loopy ports name theirs, rather than with the profile ROMs, plays the whole game by itself, level one,
     level two and the Lair, about 18 minutes at Beginner without a life
     lost, then goes back to the title and plays it again: the ROM for
     filming. Its script is the host solver's (`host/fullrun.c`); a
     profiled build of it under LoopyMSE (0.5.3) was in the solver's room
     at every one of its windows' ends, so a console plays it the same.
     In room `$1B` it comes in at y 62-84 and shoots the gate at once, the
     owner's own way with it, which a simulation of every entry spot found
     is the one band where a shot gets through.
   - Film the screen at 60 fps and run `tools/motion_metrics.py ticrate` on
     the footage -- the wall-chevron comb survives phone capture (mind
     rolling shutter). Compare against the reference's 12.7-18.2 envelope.
2. Instrument choice -- still wants ears and a console. See `docs/AUDIO.md`.
3. Keep every check running as things change: `scripts/check.sh` runs the
   host suites, the golden rooms, a ROM build and the tree guard in one go;
   `make -f Makefile.host check`
   for the twenty self-checking commands (now including `dirty` and
   `fullrun-verify`),
   `tools/compare_cells.py` over all 32 rooms, `tools/compare_title.py` over
   the title's pixels, and `make -f Makefile.host golden`.

Not done, and why: blitting only the columns that changed (loopy-pbob cut
its blit to a third that way) waits for a `BLT` reading that says the blit
matters at 13-18 tics a second -- and the walls animate in nearly every
band, so a band's span is mostly its whole width here; and the exception
reporter and hang watchdog loopy-attorney grew are only useful with a
serial cable on the console.

Done since: the cartridge runs at one wait state in place of the BIOS's two
(`platform/lp_cartwait.c`, WCR3 0xA800 -> 0xA000 at boot, from work RAM).
loopy-umihara's test settled whether the Floopy Drive keeps up: both of the
owner's, from different manufacturing batches, read the whole ROM correctly
at that setting as data and as code, and ran that game on it without a fault
(2026-11-15). Every fetch from the cartridge is a third quicker; the game's
pace is unchanged, since it is set by the clock, but each frame costs less.
LoopyMSE reads WCR3 as 0 and is left alone. `CARTWAIT=2` keeps the BIOS's
setting for a cartridge that cannot keep up, and the profile log records
which setting each boot ran at.
