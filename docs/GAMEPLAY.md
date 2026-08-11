# Gameplay systems

What has been recovered from the disassembly, and what in the port is a stand-in
rather than the cartridge's own behaviour. Addresses are the original's.

## Zero page

The variables that turned up while reading the routines below.

| Address | Meaning |
|---|---|
| `$0A`, `$0B` | player x, y |
| `$0C` | global frame counter |
| `$08`, `$09` | scratch x, y — the plotter's and collision's argument pair |
| `$40`, `$41` | scratch x, y for the object currently being updated |
| `$11,X` `$14,X` `$17,X` | bullets: x, y, direction (3 slots, x of 0 = free) |
| `$1B,X` `$22,X` | enemies: x, y (7 slots, x of 0 = free) |
| `$2A` | difficulty index |
| `$42,X` `$49,X` `$50,X` | explosions: x, y, state (7 slots) |
| `$6D,X` `$74,X` `$7B,X` | enemy fire: x, y, direction (7 slots) |
| `$59` | room number |
| `$88` | keys carried and keyholes opened — see *Keys and keyholes* |
| `$89`-`$8C`, `$8D`-`$90` | two four-item collectable sets, one byte each |
| `$9A` | room $1B's gate position, or `$FF` once shot |
| `$9C` | level: 0 ONE, 1 TWO, 2 the Lair |
| `$A0` | shots landed **in** the Shadow, 0-20; twenty kills it |
| `$A2`, `$A3` | the Shadow's x, y |
| `$86` | the game speed, 0-3, chosen on the title — see *The game speed* |
| `$87` | lives |
| `$85` | debounce latch for the title's difficulty key |
| `$06` | the joystick byte, active-low; the player's facing comes from it |
| `$1A` | last direction `sub_B2AB` returned — including `$80` for centred — or `$FF` once fire is released |
| `$93` | mode byte for the generic overlap test |
| `$9B`, `$9E`, `$A1` | sound triggers: explosion, shot, pickup |
| `$6B` | 256-frame intervals in this room; 3 fetches the Shadow |
| `$6C` | frames left of the roaming Shadow's stun |

## The player — `sub_B209` and `sub_B196`

The routine that draws the player was the last thing in the cartridge nobody
had found, and it was hiding in plain sight: `sub_B209`, called from `$B9F8`,
is the input handler, and it erases and redraws the player either side of
moving him.

### The sprite is directional

`sub_B1A6` picks the figure from the **live joystick byte**, not from a stored
heading (bits are active-low in `$06`):

| Bit clear | Glyph | Shows |
|---|---|---|
| `$80` | `$B7AF` | right |
| `$10` | `$B7C5` | left |
| `$04` | `$B799` | up |
| `$08` | `$B799` | down |
| none | `$B799` | idle |

So left and right have their own figures, and up, down and standing still share
one front-facing one -- but **standing still does not animate**. The tests fall
through in order and the last one, with nothing pressed, sets `$B799` and
returns at `loc_B1C6`, *before* `loc_B1E5` can add `$0B` for the second frame.
Up and down reach `loc_B1E5` and do animate. So idle is a facing of its own,
not the front facing with a flag on it. `loc_B1E5` then adds `$0B` to the pointer when
`($0C >> 1) & 1` is set, giving each facing a second frame. Eleven rows.

The tests fall through in that order, so a diagonal takes the horizontal
figure and pressing both left and right shows right.

This answers `docs/FIDELITY.md`'s oldest open question. The port had `$B799`
plus `$B7AF`/`$B7BA` as "idle and a two-frame walk", which is really the front
figure's frame 0 and the whole right-facing pair — with the left pair and both
second frames missing.

`sub_AA0E` also *falls into* `sub_AA33` to draw the title walker's second
frame, which is why the life icon is `$B7BA`: the lives display is a row of
little players facing right.

### Two pixels a tic, and fire stops you dead

    JSR sub_B662 : AND #$20 : BEQ fire   ; fire held -> skip all movement
    LDA $06 : AND #$04 : BEQ -> DEC $0B twice    ; up
               AND #$08 : BEQ -> INC $0B twice   ; down
               AND #$80 : BEQ -> INC $0A twice   ; right
               AND #$10 : BEQ -> DEC $0A twice   ; left

Two things the port had wrong, and both change how the game plays. The player
moves **two** pixels an axis per tic, which makes him twice as fast as a Spiral
Drone rather than the same speed. And **holding fire stops him dead** — the
whole movement block is skipped, so the stick aims the shot instead of walking.
Being able to walk and shoot at once makes it a different game.

### Firing is latched on direction

    loc_B1FA  JSR sub_B2AB : CMP $1A : BEQ skip   ; same direction as last
              STA $1A : ... : JMP loc_B25D        ; otherwise fire
    $B251     LDA $06 : AND #$20 : BNE -> $1A = $FF   ; released
    loc_B267  JSR sub_B2AB : CMP #$80 : BEQ done  ; centred -> no bullet

`sub_B2AB` returns the direction the stick is pointing, or `$80` for nothing —
so a shot goes where the stick points and firing with it centred does nothing.
`$1A` latches that direction: while fire is held a new shot only leaves when
the direction *changes*, and releasing resets the latch.

Holding fire and sweeping the stick sprays shots; holding it one way gives
exactly one. The port fired every frame a slot was free, which is a far higher
rate of fire than the game allows.

**The store at `$B201` is unconditional, and that is the whole trick.** It is
easy to read this as "latch the direction we fired in" and store `$1A` only on
the path that actually files a bullet — but `$80` is a latch value like any
other, and `loc_B267` is a *separate* test further down. Centring the stick
with fire still held therefore writes `$80` into `$1A` and re-arms it, so the
next push of the same direction differs from what is latched and fires. Tapping
directions against a held button is how the game is meant to be played.

Reading the store as conditional gives one shot per press of the button, which
is what reached hardware and came back as a bug report. Note also that `$FF`
(released) and `$80` (centred) are deliberately different values; the port
keeps them apart as `SHAMUS_FIRE_RELEASED` and `SHAMUS_AIM_NONE`.

**All ported**, tested by `shamushost player`.

## There are three kinds of enemy, in three pools of seven

The port ran a single homing pool of four for most of its life, because
`sub_B39F` was the first enemy update anybody read and nothing pointed at the
others. `sub_A62D` points at them: it tests the player against `$1B,X`, `$2B,X`
and `$5A,X` in turn. `sub_AFA3` fills all three on every room entry, the main
loop gives each its own pass (`$B9FE`, `$BA01`, `$BA0A`), and the title screen
names all three.

| Pool | Update | Name | Behaviour |
|---|---|---|---|
| `$1B,X` `$22,X` | `sub_B39F` | Spiral Drones | homes one pixel, refuses one time in four per axis |
| `$2B,X` `$32,X` `$39,X` | `sub_AB62` | Robo-Droid | travels on a heading and veers; shoots |
| `$5A,X` `$61,X` | `sub_ACB1` | Snap Jumpers | homes one pixel — or eight, in one tic |

They share only the difficulty gate at `$B399` and the all-or-nothing collision
commit. Everything else is different, and the differences are what the three
names describe.

All three draws end `LDA #$07 : JMP loc_B5CB`, which is **eight** rows -- see
*Sprite heights* below for why the argument is one less than the count.

### The Robo-Droid — `sub_AB62`

    LDA $39,X : TAY                     ; its own heading, 0-7
    LDA $2B,X : ADC $B2F0,Y             ; step by the *shot* velocity table
    LDA $32,X : ADC $B2EE,Y
    JSR sub_B678 : AND #$07 : BNE .     ; one time in eight...
      AND #$01 : DEC $39,X / INC $39,X  ; ...veer 45 degrees either way

It does not home at all. It travels in a straight line at the same two pixels a
tic that a cardinal shot moves — the same table — and occasionally turns. Its
coordinates are clamped to 8..`$A2` by `sub_ABD0`, with a second, lower ceiling
of `$98` on y so it never walks over the status line. A droid is dangerous
because it shoots, not because it follows you.

### The Snap Jumper — `sub_ACB1`

    LDA #$01 : STA $68                  ; normally one step
    JSR sub_B678 : AND #$07 : BEQ .jump
    ...
    .jump  LDA #$08 : STA $68           ; one time in eight, eight steps

The homing inside the loop is the drone's, minus the one-in-four refusal. What
makes it a *jump* rather than a sprint is that **the collision test sits outside
the loop**: all eight pixels are travelled and only the final position is
checked, so a jumper crosses walls it could never walk through. The difficulty
gate is inside the loop, so a jump rolled on a slow frame is eight refusals
rather than one leap.

Snap Jumpers never call `sub_ADAF`, so they do not shoot. They are only ever a
body to run into — and one that can arrive through a wall.

**All three ported** in `src/enemy.c`, told apart by `shamushost enemies`.

## Enemy movement — `sub_B39F`

A homing walk, gated by difficulty:

    LDY $2A : LDA $0C : AND $B399,Y : BNE skip   ; step only when masked to 0
    JSR sub_B678 : AND #$03 : BEQ skip_x         ; 1-in-4 chance of not moving
    LDA $40 : CMP $0A : BCC inc / DEC $40        ; else step towards the player
    ... the same for y against $0B ...
    JSR sub_B434 : BEQ blocked                   ; collision on the new position
    STA $1B,X / $22,X                            ; commit both axes, or neither

`$B399` is `0F 07 03 01 00 00` — step every 16th, 8th, 4th or 2nd frame, which
lines up exactly with the four difficulty names at `$AA40`.

Two details preserved: the collision test is all-or-nothing across both axes, so
an enemy blocked diagonally stops rather than sliding along the wall; and the
one-in-four refusal is rolled separately per axis, which is what makes the
pursuit wander rather than track in a straight line.

`$2A` is not a setting. `$B9EE` derives it from the room number:

    LDA $59 : LSR A : LSR A : LSR A : STA $2A

so the enemies step up a gear every eight rooms, and the maze itself is the
difficulty curve.

What the title screen offers -- Beginner through Expert, `$86` -- is a different
byte and a different mechanism: it sets how fast the whole game runs, not how
often an enemy steps. See *The game speed* below. The two compound, which is why
the deepest rooms on Expert are as hard as this game gets.

Ported in `src/enemy.c` and `src/game.c`, tested by `shamushost ai`.

## Enemies shooting back — `sub_ADAF` and `sub_AF85`

`sub_ADAF` runs every eighth frame (`$0C & 7`) and measures the enemy's
distance from the player on each axis. Within four pixels on x or on y it
branches into separate handling; otherwise it takes a one-in-eight chance of
calling `sub_AF85`.

`sub_AF85` is a direction chooser:

    LDA $0A : CMP $40 : BCC left        ; is the player right of the object?
      LDA $0B : CMP $41 : BCC .above
        LDA #$03 : RTS                  ; player right and below
    .above
        LDA #$01 : RTS                  ; player right and above
    left:
      LDA $0B : CMP $41 : BCC .above2
        LDA #$05 : RTS                  ; player left and below
    .above2
        LDA #$07 : RTS                  ; player left and above

It returns 1, 3, 5 and 7 -- the **odd** values of the eight-direction encoding.
The roughly-aligned paths return the even ones: `loc_ADD2` compares y and
yields 0 or 4, `loc_ADDB` compares x and yields 6 or 2. So this is an enemy
aiming at the player: a cardinal direction when roughly aligned, a diagonal
otherwise, fired at roughly one chance in eight every eighth frame.

`loc_ADF5` then files the shot. It scans **seven** slots at `$6D,X` for a free
one, exactly as `loc_B267` scans `$11,X`, and stores direction in `$7B,X`, x in
`$6D,X` (offset by 3) and y in `$74,X`.

So enemy fire has its **own pool of seven**, entirely separate from the
player's three. An earlier note here recorded that as unknown and guessed
separate pools of three; separate was right, three was wrong.

That is what makes an enemy dangerous rather than merely present.

### It also settles the direction encoding

The eight-direction mapping used for bullets was written as a guess -- 0 up,
running clockwise. `sub_AF85` confirms it independently:

| Player relative to object | Returns | Guessed direction |
|---|---|---|
| right and above | 1 | (+1, -1) |
| right and below | 3 | (+1, +1) |
| left and below | 5 | (-1, +1) |
| left and above | 7 | (-1, -1) |

All four agree. The diagonals are recovered rather than assumed; the cardinals
follow from the same ordering.

**Ported.** Bullets now live in `src/bullet.c` with a per-pool slot count, so
the player gets three and enemies seven, as the original has it.

## Wall collision — `sub_B408`

    col = $08 >> 3 ; row = $09 >> 4
    A = SCREEN_RAM[row * 22 + col]
    CMP #$FD : BCS blocked

A cell blocks if its screen code is at least `$FD`. Nothing ever writes `$FD` --
the constant appears exactly once in the ROM, here -- so in practice only the
two wall glyphs are solid. The threshold is kept at `$FD` anyway, because
narrowing a comparison changes behaviour the moment anything writes it.

Ported in `src/vic.c`, tested exhaustively by `shamushost collide`.

## Object overlap — `sub_ABE1`

    LDA $11,X : SEC : SBC $40 : ADC #$06 : CMP #$0C : BCS miss
    LDA $14,X : SEC : SBC $41 : ADC #$06 : CMP #$0C : BCS miss

Both axes must overlap. The window is asymmetric -- adding 6 and comparing
unsigned against 12 accepts **-6 through +5** -- and the 8-bit wrap is what the
6502 does. Reproduced rather than tidied; `shamushost overlap` pins it so nobody
"fixes" it later.

Three bullets are tested against the object; a hit clears the bullet slot,
spawns an explosion, and returns zero, which is what kills the enemy at `$B401`.

## Bullets — `loc_B267` (fire) and `sub_B27F` (draw)

    $17,X = direction     ; 0-7, from sub_B2AB
    $14,X = $0B + 3       ; player y, nudged down three pixels
    $11,X = $0A           ; player x
    $9E   = 5             ; firing sound

`sub_B27F` draws with `Y = $17,X` indexing the eight glyphs at `$B29B`, which
establishes that set as **eight directions** -- not four directions with two
animation phases, as a first look at the rendered sprites suggested.

### Velocity, `$B2EE`

`sub_AE4D` moves a shot with

    LDA $6D,X : CLC : ADC $B2F0,Y : STA $6D,X     ; x
    LDA $74,X : CLC : ADC $B2EE,Y : STA $74,X     ; y

Two tables two bytes apart, which are one ten-byte run:

    $B2EE  FE FF 00 01 02 01 00 FF FE FF

read at `+0` for y and `+2` for x -- a quarter-period sampled twice, the usual
way of getting sine and cosine out of one table. Diagonals land one table
step on each axis against a cardinal's two, so **diagonal shots are slower**.
Nothing is normalised.

The table is shared; the *movers* are not, and they agree on nothing:

- **The player's** (`sub_B2F8`/`sub_B301`, once per pass from `$B9FB`) adds
  the table **four times per axis** -- four literal ADCs -- so a cardinal
  player shot covers 8 pixels a tic against the player's own 2. Each axis is
  bounds-checked as it lands (`sub_B34A`, alive while 6..165), and the wall
  test reads the just-stored draw position (x+4, y+3).
- **The enemies'** (`sub_AE40`/`sub_AE4D`) adds it once per call, but the
  main loop calls it **twice a pass** -- at `$B9F5` and again at
  `$BA29-$BA37` -- except in room 0 and on level one's odd frames, so enemy
  fire quickens after the first room. Lifetime 5..169, and its wall test has
  a genuine quirk: the JSR at `$AE81` reads `$08/$09`, which still hold the
  *pre-move* position from the erase; the (x+1, y+1) stored into `$40/$41`
  feeds nothing. An enemy shot dies one step after entering a wall.

**Ported**, both movers separately, quirk included. The port stepped both
pools once by the table for a long time -- real hardware is what showed a
player jogging alongside their own bullet. Enemy shots also draw with their
own glyphs: `sub_AE1B`'s three thin rows ($B83E vertical, $B83B otherwise),
not the player's eight.

## Shot lifetime — `$AE63`-`$AE8D`

A shot dies once either coordinate leaves **5..169**:

    LDA $74,X : CMP #$05 : BCC kill : CMP #$AA : BCS kill    ; y
    LDA $6D,X : CMP #$05 : BCC kill : CMP #$AA : BCS kill    ; x
    LDA $6D,X : ADC #$01 : STA $40                           ; note the +1
    LDA $74,X : ADC #$01 : STA $41
    JSR sub_B408 : BEQ kill                                  ; and on a wall
    ...
    kill: LDA #$00 : STA $6D,X

That is a tighter box than the playfield -- shots stop a few pixels short of
the edge rather than reaching it. The `+1` matters too: the wall test uses the
point one pixel down and right of the shot, not its own origin.

Both are ported in `src/bullet.c`.

## Explosions — `sub_AC1A`, `sub_AC33`

Seven slots. On a hit, `sub_AC1A` scans `$50,X` for a free one and records the
position in `$42,X` / `$49,X` with state 1. `sub_AC33` walks all seven each
frame, and `sub_AC3C` is the per-slot update:

    LDA $50,X : BEQ done            ; state 0 is a free slot
    CMP #$01 : BNE .noSound
      LDA $9B : BNE .noSound
      LDA #$03 : STA $9B            ; first frame triggers the sound
    .noSound
    LDA $0C : AND #$03 : BNE done   ; advance every fourth frame
    JSR loc_AC6D                    ; erase at the current state
    INC $50,X
    LDA $50,X : CMP #$05 : BEQ .free
    JMP loc_AC6D                    ; draw at the new state
    .free: LDA #$00 : STA $50,X

So four frames, advancing every fourth frame, and the slot frees itself at 5.
The sound fires only while a slot is in state 1 *and* `$9B` is clear, so
simultaneous explosions make one noise rather than seven.

`loc_AC6D` reads the frame table at `$AC64` (high) / `$AC68` (low) with
`Y = state`. Entry 0 is never used, because state 0 means the slot is free --
which is why `extract_gfx.py` reports that table as four entries starting at
`$AC65`. The scanner found exactly the part the game reads.

The erase-advance-draw order matters: XOR drawing leaves fragments behind if
the erase does not happen at the state that was last drawn.

**Ported** in `src/explosion.c`.

## Enemy spawning — `$B004`

    sub_B678 : AND #$07        ; a zone, 0-7
    LDX $59 : LDA $B91D,X      ; the room's permitted-zone mask
    AND $A06F,Y : BEQ retry
    ... two more randoms & $0F, added to the zone bases at $B02D / $B035

The eight zones form a 3x3 grid minus one across the playfield. Ported in
`src/room.c`, tested by `shamushost spawn`.

### How many, and the anti-rush rule — `sub_AFA3` and `sub_B17A`

`sub_AFA3` clears all three pools and then fills each one, asking `sub_B17A`
for a count each time:

    sub_B17A  JSR sub_B678 : AND #$07 : TAX
    loc_B173  LDA $9D : BEQ rts : LDX #$06

followed by a `do { spawn slot X } while (--X >= 0)` loop, so the count is
X + 1 — random 1 to 8 normally, and a fixed 7 whenever `$9D` is non-zero.

`$9D` is a forty-frame timer, set on entering a room (`$B9E8`) and counted down
each frame (`$BA58`). The ordering is the point: `sub_AFA3` runs at `$B991`,
*before* `$B9E8` reloads it, so what it reads is the leftover from the room the
player just left. **Leave a room inside forty frames and the next one is filled
to capacity.** Shamus punishes running through.

Two more things fall out of `sub_AFA3`. It returns immediately when `$9C` is 2,
which is why the Lair contains the Shadow and nothing else; and `$AFE5` gives
each Robo-Droid a random heading as it is placed.

The count can be 8, one more than the seven slots there are — `STA $1B,X` with
X of 7 lands on `$22`, the first slot's y. That is a genuine overflow in the
original, and it is the one thing here not reproduced: an out-of-bounds write
is not a behaviour worth having, and in C it would be undefined rather than
merely odd. The port caps at seven and says so.

## Randomness — `sub_B678`

Not a PRNG: an entropy accumulator summing object coordinates, the frame
counter, the previous result, and two *live hardware registers* -- the VIC's
raster counter and the VIA's joystick lines.

Its sequence therefore cannot be reproduced on a Loopy, and could not be
reproduced on a second VIC-20 either. The port keeps the structure and
substitutes the Loopy's raster position and gamepad register, which are the
honest equivalents of what the original read. See `src/shamus.h`.

## The map — `loc_A3D6` and `$A406`-`$A431`

The rooms are a **6-wide grid**, and nothing in the room records says so. The
geometry lives entirely in the movement code:

    LDA $0A : CMP #$A6 : BCS  -> INC $59       : $0A = $06   ; off the right
              CMP #$03 : BCC  -> DEC $59       : $0A = $A2   ; off the left
    LDA $0B : CMP #$98 : BCS  -> $59 += 6      : $0B = $06   ; off the bottom
              CMP #$02 : BCC  -> $59 -= 6      : $0B = $92   ; off the top

The x tests come first, so leaving through a corner takes the horizontal exit.
The other coordinate is carried through unchanged, which is what makes a
corridor feel continuous across a room boundary.

`loc_B985` is where every one of those four lands, and it opens with

    LDA $59 : CMP #$20 : BEQ loc_B93D

so **room $20 is not a room**: it is one past the 32 the level has, and walking
into it runs `INC $9C` and drops through `loc_B96A` back to room 0. That is
level progression, and it is the whole of it.

`$9C` also changes the game rather than just the label: at 2, the Lair, `$B9D6`
places the Shadow at (88, 88) and `$BA46` starts calling `sub_AF3A` every frame.

Ported in `src/game.c`, tested by `shamushost map`.

## Death — `loc_A3D6` and `loc_A466`

Every frame, before the edge tests, the player is checked against two things:

    $40 = $0A - 1 : $41 = $0B + 2
    JSR sub_B434 : BEQ die           ; a wall
    JSR sub_A62D : BEQ die           ; anything solid

The wall probe is **not** at the player's own coordinate. `sub_B434` tests four
points -- ($40, $41) and that offset by 8 on each axis and both -- so the lethal
box is the 8x8 square one pixel left and two pixels below where the figure is
drawn.

`sub_A62D` walks the enemy shot pool and four object pools, and a touch from
any of them is fatal:

| Pool | Test | Window |
|---|---|---|
| `$6D,X` `$74,X` | inline, $A62F | 6 on x, 7 on y, y biased by 2 |
| `$1B,X` `$22,X` | `sub_B540` | 16 on each axis |
| `$2B,X` `$32,X` | `sub_B540` | " |
| `$5A,X` `$61,X` | `sub_B540` | " |
| `$69` `$6A` | `sub_B540` | " |
| `$A2` `$A3` | `sub_B540`, only when `$9C` is 2 | " |

**There is no damage model.** An enemy shot kills outright; so does walking into
an enemy. That matters because the port had enemy fire feeding a twenty-hit
allowance, which made it a far gentler game than the original.

Three pools of seven plus a singleton also says there are more kinds of enemy
than this port has -- it carries one pool.

`loc_A466` is the consequence:

    JSR sub_A4BC                     ; the death animation
    DEC $87                          ; one life
    LDA $87 : CMP #$FF : BEQ -> main ; wrapped past zero: back to the title
    ... a ladder on $59 choosing where to reappear ...
    JMP loc_B985                     ; and re-enter the same room

So `$87` is the lives counter, `main` sets it to 3, and the game ends when it
wraps to `$FF` -- **three lives means four deaths**. The player reappears in the
room they died in, at one of three positions:

| Rooms | Position |
|---|---|
| most | (10, $42) |
| 6 C 12 19 1B 1E | ($A2, $42) |
| B 10 11 14 18 | ($54, 6) |

Ported; `shamushost walls` pins the death and `shamushost map` the table.

`sub_A4BC` runs 905k cycles (measured; the same on every setting) before the
life comes off, and re-entering the room costs another 87.5k of painting.
The animation is an "OUCH!" balloon -- three 12-row glyphs at
`$B841/$B84D/$B859`, drawn at (x+8, y-5) unless the player is past `$90` --
over a loop that strobes the player figure while feeding the RNG to the
noise register and a rising index to two oscillators. The port draws the
balloon, strobes the corpse for `SHAMUS_DEATH_TICS` tics priced to the
measured total, raises `SHAMUS_SFX_DEATH` for the sound, and charges the
room paint as a governor pause on the respawn. Pinned by `shamushost speed`;
the balloon confirmed against a VICE capture mid-animation.

## Wall colours — `sub_A358` and `sub_A369`

Two routines, one per wall orientation, called immediately after the glyph is
written so that the colour lands in the matching cell of colour RAM:

    $A0F8  LDA #$FE : STA SCREEN_RAM,X   ; a vertical piece
    $A0FD  JSR sub_A369 : STA COLOUR_RAM,X

    $A12E  LDA #$FF : STA SCREEN_RAM,X   ; a horizontal one
    $A134  JSR sub_A358 : STA COLOUR_RAM,X

and they choose differently:

    sub_A358   LDA $59 : AND #$03 : TAX : LDA $A365,X
    sub_A369   LDA $59 : TAX : LDA $A358,X : AND #$03 : TAX : LDA $A365,X

`$A365` is `07 05 03 04` — yellow, green, cyan, purple. Horizontals are
`room & 3`, so they cycle through all four every four rooms. Verticals take a
per-room two-bit index from a table at `$A358`.

**There is no table at `$A358`. `$A358` is `sub_A358`.** The bytes read as a
colour index are that routine's own opcodes, followed by the colour table,
followed by `sub_A369`'s opcodes. Room 0 reads `$86` (`STX $84`) and takes
index 2; room 33 reads `$60` (the `RTS` ending `sub_A369`) and takes index 0.

This is the same overlap the segment offset tables have, where `$A059,Y` runs
on into `$A05F` — except that here it is code being read rather than a
neighbouring table, so it is much less likely to have been deliberate. It makes
no difference to the port: those bytes are fixed, the hardware reads them, and
the screen shows the result.

| Room | Horizontal | Vertical |
|---|---|---|
| 0 | yellow | cyan |
| 1 | green | yellow |
| 2 | cyan | green |
| 3 | purple | green |
| 33, the Lair | green | yellow |

Confirmed against captures rather than against the code: room 0 is what
`build/orig_game.png` shows and the Lair is what `tools/vice_lair.mon`
captures. **Ported**, and pinned by `shamushost colours`.

## The Lair — `sub_A07E`

The third level is one room, and the room number stops meaning anything in it:

    sub_A07E  LDY #$00 : LDA $9C : CMP #$02 : BEQ loc_A077
    loc_A077  LDA #$21 : STA $59

`sub_A07E` runs on every room entry, so whenever the level is 2 the painter
overwrites `$59` with `$21` and draws that record. Walking off an edge still
increments or decrements `$59`, and the next entry overwrites it again -- so
every exit leads straight back in. The status line reads `Room 33` throughout,
which is what the reference capture shows.

Record `$21` sits at `$B895 + $21 * 4 = $B919`, inside the forty bytes at
`$B915`-`$B93C` that `docs/ROOMS.md` correctly says are not ten more ordinary
rooms. One of them is the Lair.

There is one exception to "every exit leads back in": `$21 - 1` is `$20`, the
level exit, so the Lair's **left** edge advances the level to 3. Level 3 has no
Shadow, paints ordinary rooms again, and shows `LEVEL LAIR` on the status line,
because `loc_A3AD` tests `$9C` against 0 and 1 and lets everything else fall
through to the fourth name. That is what the code does at the edge of its range
rather than anything designed, and it is reproduced.

## The Shadow — `sub_AF3A`

The Lair is a boss fight, and `$A0` is the boss's health.

    JSR sub_AF15                     ; erase
    ... step $A2 and $A3 one pixel each towards $0A and $0B ...
    $40 = $A2 + 4 : $41 = $A3 + 2
    LDA $A0 : CMP #$14 : BEQ .dead
    LDA #$01 : JSR sub_ABE1 : BEQ -> INC $A0
    JMP sub_AF15                     ; and redraw
    .dead: $9C = 0 : $86 = 3 : JMP loc_B96A

**`sub_ABE1` scans `$11,X`, and `$11,X` is the player's own three bullets.** So
`$AF6D` is asking whether one of the player's shots has hit the Shadow, and on a
hit it consumes the bullet and starts an explosion exactly as shooting an enemy
does. `$A0` counts hits *landed*, twenty kills the Shadow, and `$AF7A` is the
reward: back to level one at room 0, with the game speed forced to Expert.

This entry said the opposite twice -- first that `$A0` was the player's
tolerance for enemy fire, then that it was the Shadow wearing the player down.
Both readings came from the counter and its consequence without reading the
routine that increments it. The lesson is the one already in this document about
`sub_B408`: a routine's meaning is in its caller, and `sub_ABE1`'s meaning is in
which array it scans.

`$B9BE` clears `$A0` on every room entry, and in a one-room level every death
and every edge crossing is a room entry -- so the twenty hits must land in a
single life without touching a wall.

It homes one pixel a tic on both axes with no gating and no randomness: slow,
and it never stops. Contact kills the player, through `sub_A62D`'s last test
(`$A694`, which only runs while `$9C` is 2).

Measured as well as read. Forcing `$9C` to 2 through the monitor
(`tools/vice_lair.mon`) and breaking at `$AF59` after 40, 80 and 120 passes puts
it at (48, 66), (79, 79) and (39, 65) against a player standing at (10, 66) --
that is 88 less one pixel per pass on each axis, with a reset in the middle
where it caught the player and the death re-entered the room.

`sub_AF15` draws it as two glyphs, `$B865` and `$B87D`, **24 rows** each and 8
pixels apart with no vertical stagger -- 16 by 24, the largest sprite in the
game, and nothing like the 12-row pair at `$B759` that `sub_AD36` puts beside
its name on the title.

**Ported**, and tested by `shamushost lair`.

## The game speed — `$86` and `sub_B183`

The title's Beginner / Novice / Advanced / Expert is not a label on anything
else. It *is* the speed, and the mechanism is a busy-wait:

    sub_B183  LDA $59 : LDX #$DC          ; 220 times
    loc_B187  LDA $86 : EOR #$03
              ASL A : ASL A : ASL A : TAY ; ($86 EOR 3) * 8
    loc_B18F  DEY : BPL loc_B18F
              DEX : BNE loc_B187

called last thing every pass from `$BA4C`. The `EOR #$03` is what makes
Beginner the slowest: it spins 24 iterations where Expert spins none.

    220 * (18 + 5 * (n + 1)) cycles, n = ($86 EOR 3) * 8

Measured in VICE with a tracepoint pair around the `JSR` (the formula above
undercounts slightly), the delay is exactly:

| Setting | n | cycles (measured) |
|---|---|---|
| Beginner | 24 | 31256 |
| Novice | 16 | 22456 |
| Advanced | 8 | 13656 |
| Expert | 0 | 4856 |

So the game loop is **not locked to the raster** -- it free-runs and paces
itself with that delay *plus the pass's real work*, which is ~46-62k cycles
and varies with how much is alive. On Beginner that comes to ~12.65 tics/s in
a full room rising toward ~18.3 as it empties; the game genuinely quickens as
a room is cleared. `sub_AB08` uses the same expression to pace a sound.

The title loop is the opposite: it *does* wait on the raster, its body
includes the music delay, and so a title pass quantizes to 3/2/2/1 whole
fields by setting.

The port transcribes the mechanism as a cycle budget: each tic is charged
`shamus_delay_cycles[$86]` plus a fitted per-live-enemy work term (the one
fitted, rather than measured, element -- see `src/game.c` and
docs/FIDELITY.md), and elapsed real time buys tics at NTSC cycle speed.
`shamushost speed` pins the costs; `tools/vice_ticrate.py` reproduces the
measurements; `tools/motion_metrics.py` reads the resulting rates off any
60 fps capture of either machine.

`$86` is also what `$AF80` sets to 3 when the Shadow dies -- so finishing the
game restarts it at the fastest speed.

## Keys and keyholes — `loc_A528` and `sub_A32C`

This is the game's objective, and it fits in one byte.

`$88` is a bitmask, cleared by `loc_B96A`. Six bits are used: three keys to
carry and three keyholes to open with them.

### Collecting, `loc_A528`

There is no pickup button and no contact test against an object. `loc_A528` is
reached from `$A403` — the end of a frame in which the player did not cross a
room edge — and it asks only where the player is standing:

    LDA $0B : CMP #$38 : BCC skip : CMP #$50 : BCS skip   ; y $38-$4F
    LDA $0A : CMP #$48 : BCC .rectB : CMP #$58 : BCS .rectB
      ... the room decides which key ...
    .rectB
    LDA $0A : CMP #$80 : BCC skip : CMP #$90 : BCS skip
      ... the room decides which keyhole ...

Two rectangles, sharing a y range. The **rectangle is checked before the
room**, which is why six sites need only two of them — every key sits at the
same place in its room, and so does every keyhole.

| Room | Rectangle | Sets | Requires | Colour |
|---|---|---|---|---|
| $11 | A, x $48-$57 | bit 7 | — | red |
| $06 | A | bit 6 | — | white |
| $10 | A | bit 5 | — | blue |
| $09 | B, x $80-$8F | bit 3 | bit 7 | red |
| $14 | B | bit 2 | bit 6 | white |
| $1F | B | bit 1 | bit 5 | blue |

A key sets its bit outright. A keyhole tests two bits in one instruction —
`LDA $88 : AND #$88 : CMP #$80` is "carrying key A, and keyhole A not already
open" — before setting its own. Success jumps to `loc_B945`, which repaints
the room — and *only* repaints it: `loc_B945` runs the repaint and then
jumps into the entry sequence at `loc_B99A`, one call past `sub_AFA3`, so
the enemy pools keep what is alive in them while the roam clock, the rush
timer and the difficulty all reset as an entry's would. The port ran the
full entry here for a while, and real hardware read it immediately: every
key collected respawned the room. Pinned by `shamushost items`.

### What it buys, `sub_A32C`

    LDA $59 : CMP #$09 : BEQ .a : CMP #$14 : BEQ .b : CMP #$1F : BEQ .c
    .a  LDA $88 : AND #$08 : BNE done
        LDA #$57 : JMP sub_A0E6

While a keyhole's bit is clear, its room is painted with an **extra four-cell
vertical wall** at screen offset `$57` — through `sub_A0E6`, the same primitive
every ordinary wall segment uses. Open the keyhole and the call is skipped.

Walls kill. That wall is a locked door in the only sense this game has one, and
the three keys are the only way past.

### What it draws, `loc_A1AC` onward

Three separate things, all keyed off `$88`:

- `loc_A273` — the key still lying in its room, at ($50, $42), with one cell of
  colour RAM (`$9662`) set per key, so they are red, white and blue.
- `loc_A31B` — the keyhole still shut, at ($88, $40), colour cell `$9669`.
- `$A281` and `$A2B5` — two columns down the right-hand side: keys carried at
  x `$98`, keyholes opened at x `$A8`. A key you pick up leaves the floor and
  appears in the margin.

**Ported** in `src/items.c`, tested by `shamushost items`. Rendering it out
puts the door at column 21, rows 3-6; the keyhole at (17, 4); and the two
indicators at (19, 7) and (21, 7) — which is where the addresses say.

### Sprite heights, and a mistake worth keeping

The number a drawing routine hands `loc_B5CB` is **one less than the number of
rows it draws**:

    loc_B5CB  STA $0D ... LDY $0D
    loc_B5D8  ... plot row Y ...
              DEY : BPL loc_B5D8

`Y` counts from the argument down to zero inclusive, so `LDA #$0F` is sixteen
rows. Every sprite height in this port comes from that rule.

It was briefly read the other way round -- argument as count -- and every
sprite in the game lost a row. Nothing looked obviously broken on screen, which
is exactly the problem. What caught it was measuring the reference title
capture's icon column, which is exactly `x` 80-111 in `build/orig_title.png`:
one eight-pixel glyph at 4x horizontal scale.

Measured there, the legend's icons produce these runs of lit rows, top to
bottom: 16, 12, 11, 5 + 2, 5 + 5, 8, 8, 8. The port now produces the same
sequence, run for run -- including the internal gap in the Mystery's question
mark and the one in the Shadow. Two of them are shorter than `A + 1` because
their last row is blank: Mystery is drawn 10 and lights 8, Shadow is drawn 12
and lights 11.

(An earlier pass at this measurement used a band wide enough to include the
legend *text*, which merged each icon with the letters beside it and produced
plausible-looking heights that were nothing of the kind. Getting the band right
mattered more than the arithmetic did.)

Two things fell out of that. `tools/extract_gfx.py`'s block scanner had been
right about four of the five icons all along; only Mystery was wrong, and it is
**10**, rather than the 11 first recorded or the 9 briefly substituted. And the
Mystery's second frame address really was wrong: `loc_AED7` loads `$19`, so it
is `$B719` and not `$B71A`.

`shamushost rows` now pins every sprite against the argument its own routine
passes, so this cannot drift again.

## Scoring — `sub_B134`, and the two counters

The pair of numbers to the right of the level name are the **score and the best
score so far**, not the two unexplained counters they were recorded as.
`sub_B10E` draws them at ($70, $A0) and ($70, $A8) from `$94`-`$96` and
`$97`-`$99`: three bytes of BCD each, most significant first, six digits.

`sub_B134` is the only thing that scores, and it is worth the same five points
every time:

    JSR sub_B10E                     ; draw, which XORs the old value away
    SED : LDA $96 : ADC #$05 : ...   ; +5 in BCD, carrying through $95 and $94
    ... compare $94-$96 against $97-$99 ...
    BCC skip : ... copy score over high score ...
    JSR sub_B10E                     ; draw the new one

Drawing before adding is not redundant: it is the XOR erase.

Its five callers:

| From | Worth |
|---|---|
| `$B405` | an enemy in the `$1B,X` pool dies |
| `$ABCD` | one in the `$2B,X` pool dies |
| `$AD13` | one in the `$5A,X` pool dies |
| `$B539` | a loop of ten — a 50-point bonus, from `$B51B` |
| `$A767` | a loop of 256, sweeping all three oscillators |

That last one is `sub_A760`, called from `loc_B93D` — so **finishing a level is
worth 1280 points**, counted up on screen as a fanfare.

`sub_B0BF` prints one of the numbers with per-byte leading-zero suppression:
skip zero bytes, print the first non-zero one as one digit if it is below `$10`
and two otherwise, then two digits for everything after. A number that is zero
all through falls out at `loc_B0D9` and prints a single `0`, which is why a
fresh game shows `0` and not nothing.

**Ported**, with the enemy-kill and level-complete awards hooked up. The
level bonus counts up as the original's does: `sub_A760` measures 3,317,376
cycles (3.24 s) in VICE, during which the room stands frozen exactly as
drawn -- a capture mid-fanfare shows the enemies still on screen -- and only
the score churns. The port runs it as `SHAMUS_FANFARE_STEPS` governor-priced
tics of `add_score`, whose erase-add-redraw is already `sub_B134`'s shape,
with `SHAMUS_SFX_FANFARE` carrying the three-oscillator sweep. Pinned by
`shamushost speed`.

## Extra Life and Mystery -- `sub_B46A` and `sub_B4C0`

The other two collectables, and they differ from the keys in three ways: a
*byte* of state each rather than a bit, one fixed position per set rather than
per room, and they are taken by **walking into** them -- `sub_B540`, the same
proximity test every enemy uses -- rather than by standing inside a rectangle.

| Set | Update | Rooms | Position | Glyph |
|---|---|---|---|---|
| `$89`-`$8C` | `sub_B46A` | 1, 2, $0C, $1A | ($78, $46) | `loc_AEA8` |
| `$8D`-`$90` | `sub_B4C0` | 0, 8, $0B, $18 | ($54, $46) | `loc_AEC4` |

Both arrays are cleared alongside `$88` by `loc_B96A`. Both raise `$A1 = 5`,
which is a third sound trigger beside `$9B` and `$9E`.

**Extra Life** does what its name says, and does it immediately:

    JSR sub_A449 : INC $87 : JSR sub_A449

the lives display erased at the old count, the life added, the display redrawn.
It does not wait for the next room.

**Mystery is a gamble**, which is the point of the name. `sub_B502` rolls
`sub_B678 & 7` and *retries* until the result is under 5 -- a rejection loop,
not a modulo, so all five outcomes are equally likely:

| Roll | Effect |
|---|---|
| 0 | `$6B = 5` — the roaming Shadow arrives at once |
| 1 | `INC $87` — an extra life |
| 2 | `$2A = 0` — enemies to their slowest |
| 3 | `$2A = 5` — enemies to a mask of **zero**: every one steps every frame |
| 4 | ten calls to `sub_B134` — 50 points |

Two of the five hurt, and one of those is the worst thing that can happen to a
player in this game. Outcome 3 also settles something this document had wrong:
the last entry of the `$B399` speed table was described as unused, and it is
not — `loc_B532` reaches it deliberately.

**Both ported**, tested by `shamushost collect`, which takes 4000 Mysteries and
fails if any outcome never comes up.

## Room $1B's sliding gate -- `loc_A5C8`

The only room with furniture of its own, and the only room-specific mechanic in
the game.

Two vertical bars are written **straight into screen RAM** every frame -- the
same `$FE` the walls use, with colour 7 -- so they need no erase. One cell of
each is then cleared, making a gap:

    LDY #$1B
    .bar   LDA #$FE : STA $0200,Y : LDA #$07 : STA $9600,Y
           TYA : ADC #$0B : TAY : CPY #$C2 : BCC .bar
    LDA #$26 : LDX $9A : ... ADC #$16 per step ... : TAY
    LDA #$00 : STA $0200,Y : STA $01F5,Y

The stride repays reading twice. Stepping a screen-RAM index by 11 through a
22-cell row alternates between two columns and drops a row every second step,
so the sixteen writes land on **columns 5 and 16 of rows 1-8**. The gap is
`$26 + $16 * $9A` -- column 16 of row `1 + $9A` -- and `$01F5,Y` reaches the
same cell eleven back, column 5 of the same row. Both bars open on the same row
at once, and the gap slides down as `$9A` cycles 0-7 every eighth pass.

`$9A` doubles as the state, and `$FF` means shot:

    LDA $9A : CMP #$FF : BEQ done     ; before anything is drawn

so a frozen gate is not stopped, it is **gone** -- the routine returns before
painting and `$A623` re-enters the room, which repaints without it. What
freezes it is any of the player's three bullets being between `$50` and `$6D`
on x: the corridor between the two bars. `$BA19` puts `$9A` back to 3 on every
frame spent in any other room, so the freeze does not survive leaving.

**Ported**, tested by `shamushost gate`.

Verified against the original by dumping live screen RAM with `$59` forced to
`$1B` (`tools/vice_gate.mon`): with `$9A = 3`, columns 5 and 16 hold `$FE` on
rows 1-8 except row 4, which holds 0 in both. Pixels were no use here -- the
gate advances once every eighth pass of a loop that is itself over two fields
long, so consecutive screenshots look identical and it reads as static.

That same dump found something else. See *Horizontal walls are five cells*.

## Horizontal walls are five cells, not four

`sub_A0E6` draws a vertical segment as four cells and there is nothing more to
it. `sub_A109` draws a horizontal one as **five**:

    STA $0200,X : INX ... four times ...
    TXA : CMP #$45 : BEQ .colour   ; row 3, col 3
          CMP #$87 : BEQ .colour   ; row 6, col 3
          CMP #$57 : BEQ .colour   ; row 3, col 21
          CMP #$99 : BEQ .colour   ; row 6, col 21
    INX : STA $0200,X              ; otherwise the fifth

The four exceptions are the ends of the middle band's side openings, where a
fifth cell would seal a doorway.

The port drew four for both orientations, leaving a one-cell hole in the middle
of every horizontal wall in every room. It survived a long time, and it is
worth being clear about why: a single missing cell in a fifteen-cell run reads
as part of the chevron pattern; every screenshot comparison so far had been of
*shape*, not of cells; and the golden baseline was pinning the renderer against
itself, so it held the wrong rendering perfectly stable.

What found it was diffing the port's screen RAM against the original's, cell
for cell. Room `$1B` is now zero-difference across all 70 wall and gate cells.

## Nothing is missing

Every enemy, item, scoring event, room mechanic and control in the cartridge is
now read and ported. `tools/dis6502.py --report` still lists a handful of bytes
nothing reaches, but no *system* is outstanding.

What is left is fidelity work rather than recovery: see `docs/FIDELITY.md`.
