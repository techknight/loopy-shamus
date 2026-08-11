#!/usr/bin/env python3
"""Extract Shamus's rooms from the cartridge.

Rooms are stored, not generated -- four bytes each, at $B895. Each bit selects
one wall segment; the renderer at $A086 walks each byte against the mask table
at $A06F and, where a bit is set, looks up a screen-RAM offset in the paired
table and draws a short wall there -- four cells if vertical, five if
horizontal. See WALL_LEN below; the two really are different lengths.

    $B895,X  ->  vertical   segments, offsets from $A059
    $B896,X  ->  vertical   segments, offsets from $A051
    $B897,X  ->  horizontal segments, offsets from $A067
    $B898,X  ->  horizontal segments, offsets from $A05F

A vertical wall is four cells stepping down by 22 (sub_A0E6, `ADC #$16`); a
horizontal wall is five stepping right by 1 (sub_A109, `INX`). Walls are
shared character codes -- $FE and $FF -- written into screen RAM, not pixels
drawn into the framebuffer. See docs/ROOMS.md.

Usage:
    python3 tools/extract_rooms.py --report
    python3 tools/extract_rooms.py --ascii 0 --ascii 1
    python3 tools/extract_rooms.py --png build/rooms/
    python3 tools/extract_rooms.py --c > src/shamus_rooms.h
"""

import argparse
import os
import sys

import vicrom

ROOM_BASE = 0xB895
ROOM_BYTES = 4
# 32 rooms, from the game loop rather than from guesswork:
#
#     $B985  LDA $59        ; room number
#     $B987  CMP #$20
#     $B989  BEQ loc_B93D   ; done at 32
#
# An earlier pass here said 42, inferred from where the unreached region ends
# ($B895-$B93C, 168 bytes). That was a bound on the region, not a count of the
# rooms: 32 records is 128 bytes, so the remaining 40 bytes at $B915-$B93C are
# something else and were being decoded as ten rooms that do not exist.
ROOM_COUNT = 32

# The Lair is a thirty-fourth record, and it is not on the map.
#
#     sub_A07E  LDY #$00 : LDA $9C : CMP #$02 : BEQ loc_A077
#     loc_A077  LDA #$21 : STA $59
#
# So whenever the level is 2, the room painter overwrites the room number with
# $21 and draws that record -- the Lair is one room, entered by finishing level
# two, and no amount of walking changes which room you are in. Its record sits
# at $B895 + $21 * 4 = $B919, inside the 40 bytes at $B915-$B93C that the
# comment above correctly says are not ten more ordinary rooms.
#
# Records are emitted up to and including it so that index $21 is addressable.
# Everything between 32 and the Lair is emitted too, because leaving a hole
# would mean two indexing schemes; room 32 is the level exit and is never
# painted, so what its four bytes decode to does not matter.
LAIR_ROOM = 0x21
ROOM_RECORDS = LAIR_ROOM + 1

MASK_TABLE = 0xA06F  # 80 40 20 10 08 04 02 01

COLS = 22
ROWS = 11

VERT_CHAR = 0xFE
HORZ_CHAR = 0xFF

# The wall glyph definitions, copied into the character generator at $1FE0 and
# $1FF0 by loc_B99A:
#
#     $B99C  LDA $B6E3,X : STA $1FF0,X    ; horizontal
#     $B9A2  LDA $B6D3,X : STA $1FE0,X    ; vertical
#
# They are plain static ROM data, sitting at the very start of what had been
# labelled the graphics band. Earlier attempts to recover them by dumping live
# RAM from VICE all stopped at or before $B997 -- eight bytes short of the copy.
WALL_VERT_ADDR = 0xB6D3
WALL_HORZ_ADDR = 0xB6E3
WALL_GLYPH_BYTES = 16

# Enemy spawn placement, from $B004:
#
#     sub_B678          ; RNG
#     AND #$07          ; a zone, 0-7
#     LDX $59           ; room number
#     LDA $B91D,X       ; that room's mask of permitted zones
#     AND $A06F,Y       ; test the zone's bit -- retry if clear
#     ... two more randoms, ANDed to $0F and added to the zone bases
#
# So a spawn is a random point within a randomly chosen zone that the room
# allows. The eight zones form a 3x3 grid minus one across the playfield.
SPAWN_MASK_ADDR = 0xB91D    # one byte per room
SPAWN_X_ADDR = 0xB02D       # eight zone base coordinates
SPAWN_Y_ADDR = 0xB035
SPAWN_ZONES = 8

# Title icon glyphs, and which routine draws each.
#
# **The number a draw routine passes to loc_B5CB is one less than the number of
# rows it draws.** loc_B5CB does
#
#     STA $0D ... LDY $0D
#     loc_B5D8  ... plot row Y ...
#               DEY : BPL loc_B5D8
#
# so Y counts from the argument down to zero inclusive: `LDA #$0F` is sixteen
# rows, not fifteen.
#
#     sub_AE8E   keyhole      $B6F3         A = $0F  ->  16 rows
#     sub_AE9B   key          $B703         A = $0B  ->  12
#     loc_AEA8   extra life   $B723/$B72E   A = $0A  ->  11
#     loc_AEC4   mystery      $B70F/$B719   A = $09  ->  10
#     sub_AC91   snap jumper  $B791         A = $07  ->   8
#
# That was got wrong here once, in the other direction: the argument was read
# as the row count and every icon shortened by one. What caught it was the icon
# column of the reference title capture -- x 80-111 of build/orig_title.png,
# one eight-pixel glyph at 4x horizontal scale -- which gives runs of lit rows
# of 16, 12, 11, 5+2, 5+5, 8, 8, 8. The port produces the same sequence. The
# two short ones are glyphs with a blank last row.
#
# So of the five, four were right to begin with. Only Mystery was wrong, and it
# was wrong by one in each direction in turn: 11, then 9, and it is 10.
#
# Its second frame address was genuinely wrong, though, and that correction
# stands: loc_AED7 loads $19, so the frame is $B719 and not $B71A.
TITLE_ICONS = [
    ("keyhole", 0xB6F3, 16, None),
    ("key",     0xB703, 12, None),
    ("extra",   0xB723, 11, 0xB72E),
    ("mystery", 0xB70F, 10, 0xB719),
    ("snap",    0xB791,  8, None),
]

# The player, at last -- sub_B196, reached from $B20B and $B22F inside
# sub_B209, which is the input handler.
#
# It is **directional**, and the glyph is chosen from the live joystick byte
# rather than from a stored heading (sub_B1A6, active-low bits in $06):
#
#     $06 & $80 clear -> $B7AF   right
#     $06 & $10 clear -> $B7C5   left
#     $06 & $04 clear -> $B799   up
#     $06 & $08 clear -> $B799   down
#     nothing pressed -> $B799   idle
#
# So up, down and standing still all share one front-facing figure, and only
# left and right get their own. Then loc_B1E5 adds $0B to the pointer when
# ($0C >> 1) & 1 is set, giving each facing a second frame eleven bytes on.
# sub_B196 asks loc_B5CB for $0A, which is eleven rows.
#
# This was the oldest open question in docs/FIDELITY.md -- "is the player
# sprite directional?" -- and the answer is yes for left and right only. The
# port had $B799 and $B7AF/$B7BA as an idle plus a two-frame walk, which is
# really the front frame 0 and the right-facing pair, with the left pair and
# both second frames missing entirely.
PLAYER_FRONT = 0xB799
PLAYER_RIGHT = 0xB7AF
PLAYER_LEFT = 0xB7C5
PLAYER_FRAME_STRIDE = 0x0B
PLAYER_ROWS = 11
SHAMUS_PLAYER_FRAMES_N = 2

# The title's walking figure, sub_AA33.
WALKER_GLYPH_A = 0xB7AF
WALKER_GLYPH_B = 0xB7BA
WALKER_ROWS = 11

# The Shadow, from sub_AD36: two glyphs of 12 rows, picked by ((x + y) & 7) < 4
# so it animates from its own position. On the title it walks 9 pixels behind
# the player -- the chase the attract screen is demonstrating.
SHADOW_GLYPH_A = 0xB759
SHADOW_GLYPH_B = 0xB765
# Twelve rows: sub_AD36 ends `loc_AD49  LDA #$0B : JMP loc_B5CB` whichever
# glyph it picked, and loc_B5CB draws A + 1 rows. See the note on TITLE_ICONS
# for why that "+ 1" is worth stating -- it was briefly read as A here and
# every sprite lost a row.
#
# The reference title capture measures this one at 11 lit rows, not 12, because
# the glyph's last row is blank.
SHADOW_ROWS = 12
CHASE_DX = 9
CHASE_DY = 1

# The Shadow as it appears in the Lair, sub_AF15 -- a far larger figure than
# the icon above, and a different pair of glyphs:
#
#     $02/$03 = $B865 : A = $17 : JSR loc_B5CB      ; 24 rows, A + 1
#     JSR sub_A891                                  ; x + 8
#     $02/$03 = $B87D : A = $17 : JMP loc_B5CB      ; 24 more
#
# So 16 wide by 24 tall, drawn as two eight-pixel columns side by side with no
# vertical offset -- unlike the title pair, which is staggered by one row.
#
# Neither address is on the eight-byte grid tools/extract_gfx.py walks, which
# is why the block scanner never surfaced them.
#
# Verified against the original: forcing $9C to 2 through the VICE monitor
# (tools/vice_lair.mon) puts this figure on screen, and its white bounding box
# measures 24 capture rows tall.
#
# That measurement was taken when this said 23, and was explained away as a
# rounding artefact rather than followed. It was not an artefact -- it was the
# A + 1 in loc_B5CB, and the capture had it right.
LAIR_SHADOW_A = 0xB865
LAIR_SHADOW_B = 0xB87D
LAIR_SHADOW_ROWS = 24
LAIR_SHADOW_DX = 8

# The death balloon, sub_A4BC: three glyphs of 12 rows drawn side by side at
# (player_x + 8, player_y - 5) -- "OUCH!" in a speech bubble, confirmed
# against a VICE capture taken mid-animation. Skipped when the player is at
# x >= $90 ($A4CA: CMP #$90 : BCS), where the balloon would run off the
# playfield. Like the Lair Shadow's, none of these sit on the eight-byte grid
# tools/extract_gfx.py walks.
OUCH_A = 0xB841
OUCH_B = 0xB84D
OUCH_C = 0xB859
OUCH_ROWS = 12
OUCH_DX = 8
OUCH_DY = -5
OUCH_LIMIT = 0x90

# Enemy shots, sub_AE1B: three rows, two glyphs -- $B83E when the direction
# is 0 or 4 (straight up or down), $B83B for everything else. Small and thin,
# nothing like the player's 8-row shots at $B29B's targets.
ENEMY_SHOT_SIDE_ADDR = 0xB83B
ENEMY_SHOT_VERT_ADDR = 0xB83E
ENEMY_SHOT_ROWS = 3

# Where it starts, and how hard it is to kill.
#
#     $B9D6  LDA #$58 : STA $A2 : STA $A3      ; (88, 88), on every room entry
#     $AF67  LDA $A0 : CMP #$14                ; twenty player shots
#
# Measured as well as read: breaking at $AF59 after 40, 80 and 120 passes puts
# it at (48, 66), (79, 79) and (39, 65), which is 88 less one pixel per pass on
# each axis, with a reset in the middle where it caught the player.
LAIR_SHADOW_X = 0x58
LAIR_SHADOW_Y = 0x58
LAIR_SHADOW_HITS = 0x14

# The *other* Shadow, sub_AD1E -- the one that turns up in ordinary rooms.
#
#     LDA $69 : BNE .alive           ; already here?
#     LDA $6B : CMP #$03 : BCC rts   ; not yet
#     LDA #$05 : STA $69 : STA $6A   ; arrive at (5, 5)
#
# $6B is incremented at $B396, and only when $0C wraps to zero, so it counts
# 256-frame intervals. Three of them and it walks in at the top-left corner.
# $B9C2 clears $6B, $6C and $69 on every room entry, so the count restarts each
# room and the Shadow does not follow the player through a door.
#
# It homes *two* pixels a frame on each axis -- twice the Lair Shadow's speed --
# and a player shot does not kill it: loc_AD9C sets $6C to $2D and loc_ADA3
# counts that down, skipping the homing while it runs. Forty-five frames of
# stun is all a hit buys.
#
# It is drawn by sub_AD36, the same eleven-row pair the title legend uses for
# its `Shadow` row -- so no new artwork, unlike the Lair's much larger figure.
ROAM_SHADOW_ARRIVES = 3
ROAM_SHADOW_X = 0x05
ROAM_SHADOW_Y = 0x05
ROAM_SHADOW_STEP = 2
ROAM_SHADOW_STUN = 0x2D
ROAM_SHADOW_AIM_DY = 2

# Wall colours, $A365: yellow, green, cyan, purple.
WALL_COLOUR_ADDR = 0xA365
WALL_COLOURS = 4

# Two routines pick from that table, and they pick differently -- which is the
# whole point, because horizontal and vertical walls are different colours.
#
#     sub_A358   ; the horizontal colour, called from $A134 and $A13B, both of
#                ; which have just written $FF (the horizontal glyph)
#         LDA $59 : AND #$03 : TAX : LDA $A365,X
#
#     sub_A369   ; the vertical colour, called from $A0FD, right after $A0F8
#                ; wrote $FE (the vertical glyph)
#         LDA $59 : TAX : LDA $A358,X : AND #$03 : TAX : LDA $A365,X
#
# So horizontals are simply `room & 3`. Verticals take a per-room 2-bit index
# from a table at $A358 -- and $A358 is **sub_A358 itself**. The bytes being
# read as a colour index are that routine's own opcodes, then the colour table,
# then sub_A369's opcodes.
#
# Whether the author meant to point at a table and collided with their own code
# is unknowable and does not matter: those bytes are fixed, the hardware reads
# them, and the screen shows the result. Transcribed as data here.
#
# Verified twice over. Room 0 comes out yellow horizontals over cyan verticals,
# which is build/orig_game.png; the Lair, record $21, comes out green over
# yellow, which is what tools/vice_lair.mon captures.
WALL_INDEX_ADDR = 0xA358

# Keys and keyholes, $88 and loc_A528.
#
# `$88` is a bitmask of what the player is carrying and what they have opened,
# cleared at loc_B96A. Six of its bits are used, and the game's whole objective
# is in them: three keys to find, three keyholes to open with them.
#
# Collection is positional -- no button, no contact test with an object. Every
# frame that ends without an edge crossing, loc_A528 checks whether the player
# is standing inside one of two rectangles, both spanning y $38-$4F:
#
#     rect A, x $48-$57   the keys        rooms $11, $06, $10
#     rect B, x $80-$8F   the keyholes    rooms $09, $14, $1F
#
# A key sets its bit unconditionally. A keyhole tests two bits at once --
# `AND #$88 : CMP #$80` is "carrying key A and keyhole A not yet opened" -- and
# then sets its own. Success jumps to loc_B945, which repaints the room.
#
# What that buys is sub_A32C: while a keyhole's bit is clear, its room gets an
# extra four-cell vertical wall at screen offset $57. Opening the keyhole
# removes the wall. Walls kill, so that wall is a locked door.
#
# (room, bit, requires, colour). `requires` is 0 for a key.
KEY_SITES = [
    ("key",     0x11, 0x80, 0x00, 2),   # loc_A565, red
    ("key",     0x06, 0x40, 0x00, 1),   # loc_A574, white
    ("key",     0x10, 0x20, 0x00, 6),   # loc_A583, blue
    ("keyhole", 0x09, 0x08, 0x80, 2),   # loc_A592
    ("keyhole", 0x14, 0x04, 0x40, 1),   # loc_A5A3
    ("keyhole", 0x1F, 0x02, 0x20, 6),   # loc_A5B4
]

KEY_RECT_Y0, KEY_RECT_Y1 = 0x38, 0x50
KEY_RECT_X0, KEY_RECT_X1 = 0x48, 0x58     # rect A, the keys
HOLE_RECT_X0, HOLE_RECT_X1 = 0x80, 0x90   # rect B, the keyholes

# Where the sprites go. The in-room ones are drawn by loc_A273 and loc_A31B,
# which also write one cell of colour RAM each -- $9662 and $9669, which are
# exactly the cells those pixel positions fall in.
KEY_DRAW_X, KEY_DRAW_Y = 0x50, 0x42
HOLE_DRAW_X, HOLE_DRAW_Y = 0x88, 0x40

# And the two columns down the right-hand side: what you are carrying at
# x $98 ($A281), what you have opened at x $A8 ($A2B5).
KEY_HELD_X = 0x98
KEY_HELD_Y = (0x72, 0x82, 0x92)
HOLE_OPEN_X = 0xA8
HOLE_OPEN_Y = (0x70, 0x80, 0x90)

# The locked door itself: four cells, vertical, at this screen offset.
LOCKED_DOOR_OFFSET = 0x57

# The other two collectables, and unlike the keys these have a byte of state
# each rather than a bit -- $89-$8C and $8D-$90, both cleared by loc_B96A.
#
# They are also taken by walking into them rather than by standing on a spot:
# sub_B46A and sub_B4C0 run the same sub_B540 proximity test every enemy uses,
# against the object's own position.
#
#     loc_A1AC / sub_B46A   Extra Life   ($78, $46)   rooms 1, 2, $0C, $1A
#     loc_A1EC / sub_B4C0   Mystery      ($54, $46)   rooms 0, 8, $0B, $18
#
# Extra Life does what it says: sub_A449 either side of `INC $87`, so the lives
# display is erased, the life added, and the display redrawn.
#
# Mystery is a gamble, which is the point of the name. sub_B502 rolls
# `sub_B678 & 7` and retries until it lands in 0..4:
#
#     0   $6B = 5    the roaming Shadow arrives at once -- $6B only has to
#                    reach 3, so this is strictly worse than doing nothing
#     1   INC $87    an extra life
#     2   $2A = 0    enemies to their slowest, mask $0F
#     3   $2A = 5    enemies to mask $00, which is every single frame
#     4   50 points  ten calls to sub_B134
#
# Two of the five hurt. $2A = 5 is worth noting on its own: it reaches the last
# entry of the $B399 speed table, which this file used to describe as unused.
EXTRA_ROOMS = (0x01, 0x02, 0x0C, 0x1A)
EXTRA_X, EXTRA_Y = 0x78, 0x46
MYSTERY_ROOMS = (0x00, 0x08, 0x0B, 0x18)
MYSTERY_X, MYSTERY_Y = 0x54, 0x46
MYSTERY_OUTCOMES = 5
MYSTERY_FAST_DIFFICULTY = 5
MYSTERY_SHADOW_WAIT = 5
MYSTERY_BONUS_CALLS = 10

# Room $1B's sliding gate, loc_A5C8. The only room with furniture of its own.
#
# Two vertical bars are written straight into screen RAM every frame -- not
# XOR-drawn, so they need no erase -- and one cell of each is then cleared to
# make a gap that slides down as $9A cycles 0-7:
#
#     LDY #$1B
#     .bar   LDA #$FE : STA $0200,Y : LDA #$07 : STA $9600,Y
#            TYA : ADC #$0B : TAY : CPY #$C2 : BCC .bar
#     LDA #$26 : LDX $9A : ... ADC #$16 per step ... : TAY
#     LDA #$00 : STA $0200,Y : STA $01F5,Y
#
# Stepping by 11 through a 22-cell row alternates between two columns and drops
# a row every second step, so the sixteen cells are columns 5 and 16 of rows
# 1-8. The gap is `$26 + $16 * $9A`, which is column 16 of row 1 + $9A, and
# `$01F5,Y` is the same cell eleven back -- column 5 of the same row. Both bars
# open at once.
#
# Verified by dumping live screen RAM with $59 forced to $1B
# (tools/vice_gate.mon): with $9A = 3, columns 5 and 16 hold $FE on rows 1-8
# except row 4, which holds 0 in both. Pixels were no good for this -- the gate
# advances only every eighth pass of a loop that is itself ~2.4 fields long, so
# consecutive screenshots show the same position and look static.
GATE_ROOM = 0x1B
GATE_FIRST = 0x1B
GATE_STEP = 0x0B
GATE_LIMIT = 0xC2
GATE_COLOUR = 7
GATE_GAP_BASE = 0x26
GATE_GAP_STEP = 0x16
GATE_GAP_BACK = 11
GATE_POSITIONS = 8

# $9A doubles as the state. $FF means shot, and the routine returns on it
# before drawing anything -- so freezing the gate does not stop it, it removes
# it. $A623 re-enters the room straight after, which is what repaints without
# the bars.
#
# What freezes it is any of the player's three bullets being between $50 and
# $6D on x: the corridor between the two bars. $BA19 puts $9A back to 3 on
# every frame spent in any other room, so the freeze does not survive leaving.
GATE_FROZEN = 0xFF
GATE_IDLE = 3
GATE_SHOT_X0 = 0x50
GATE_SHOT_X1 = 0x6E

# loc_A229 colours the six cells of the right-hand key and keyhole columns,
# rows 7-9 of columns 19 and 21, red / white / blue -- the same three colours
# the keys themselves use.
INVENTORY_COLOUR_CELLS = (0xAD, 0xAF, 0xC3, 0xC5, 0xD9, 0xDB)
INVENTORY_COLOURS = (2, 2, 1, 1, 6, 6)

# Per-difficulty enemy speed masks, $B399, read at $B3B2 as
#     LDA $0C : AND $B399,Y : BNE skip
# so an enemy steps only on frames where (frame & mask) is zero. 0F/07/03/01
# is every 16th, 8th, 4th and 2nd frame.
#
# The last two entries are zero, and this file used to call them unused. Entry
# 5 is not: loc_B532 sets $2A to 5 outright, as one of the five things a
# Mystery can do. A mask of zero means the enemy steps on *every* frame, so
# that outcome is the worst thing in the game.
SPEED_MASK_ADDR = 0xB399
SPEED_LEVELS = 6

# A vertical wall is four cells; sub_A0E6 is literally four JSRs.
#
# A horizontal wall is **five**, and that took a screen-RAM comparison to
# notice. sub_A109 writes four and then, unless the fourth landed on one of
# four specific offsets, writes a fifth:
#
#     STA $0200,X : INX ... four times ...
#     TXA : CMP #$45 : BEQ .colour   ; row 3, col 3
#           CMP #$87 : BEQ .colour   ; row 6, col 3
#           CMP #$57 : BEQ .colour   ; row 3, col 21
#           CMP #$99 : BEQ .colour   ; row 6, col 21
#     INX : STA $0200,X              ; the fifth
#
# The four exceptions are the ends of the middle band's side openings, where a
# fifth cell would seal a doorway or run off the row.
#
# This port drew four everywhere, which left a one-cell hole in the middle of
# every horizontal wall in every room. Nothing looked broken -- a single gap in
# a fifteen-cell run reads as part of the pattern -- and it survived until the
# port's screen RAM was diffed against a dump of the original's
# (tools/vice_gate.mon).
WALL_LEN = 4
HORZ_WALL_LEN = 5
HORZ_SHORT_END = (0x45, 0x57, 0x87, 0x99)

# (record byte offset, offset table address, table length, orientation).
# Byte 0 of the record pairs with $A059, byte 1 with $A051, and so on -- the
# tables are not in record order, which is exactly the sort of thing that is
# cheap to get backwards and expensive to notice.
SEGMENT_SETS = [
    (0, 0xA059, 6, "vertical"),
    (1, 0xA051, 8, "vertical"),
    (2, 0xA067, 8, "horizontal"),
    (3, 0xA05F, 8, "horizontal"),
]


def masks(rom):
    return list(rom.slice(MASK_TABLE, 8))


def room_segments(rom, room):
    """Decode one room into a list of (orientation, screen_offset)."""
    base = ROOM_BASE + room * ROOM_BYTES
    bits = masks(rom)
    out = []

    for byte_index, table, length, orientation in SEGMENT_SETS:
        value = rom.byte(base + byte_index)
        for i in range(8):
            if not (value & bits[i]):
                continue
            # Read through unconditionally, including past the nominal end of
            # the table. $A059 is six entries and $A05F begins immediately
            # after it, so `LDA $A059,Y` with Y of 6 or 7 reads $A05F/$A060 --
            # and that is what the hardware does, so it is what the room looks
            # like. Refusing to follow it would produce a room the original
            # never draws.
            out.append((orientation, rom.byte(table + i), i, i >= length))
    return out


def paint(rom, room):
    """Build the 22x11 screen-code grid for a room, as the ROM's renderer would."""
    grid = [[None] * COLS for _ in range(ROWS)]
    overruns = []

    for orientation, offset, bit, overrun in room_segments(rom, room):
        if overrun:
            overruns.append((orientation, bit))
        if orientation == "vertical":
            length = WALL_LEN
        else:
            length = (WALL_LEN if (offset + WALL_LEN - 1) in HORZ_SHORT_END
                      else HORZ_WALL_LEN)
        for step in range(length):
            if orientation == "vertical":
                pos = offset + step * COLS
                char = VERT_CHAR
            else:
                pos = offset + step
                char = HORZ_CHAR
            row, col = divmod(pos, COLS)
            if 0 <= row < ROWS and 0 <= col < COLS:
                grid[row][col] = char
    return grid, overruns


def ascii_room(grid):
    lines = []
    for row in grid:
        line = ""
        for cell in row:
            if cell == VERT_CHAR:
                line += "|"
            elif cell == HORZ_CHAR:
                line += "-"
            else:
                line += "."
        lines.append(line)
    return lines


def cmd_report(rom):
    print("Rooms at $%04X, %d bytes each, %d rooms (inferred -- see docs/ROOMS.md)"
          % (ROOM_BASE, ROOM_BYTES, ROOM_COUNT))
    print("Masks at $%04X: %s"
          % (MASK_TABLE, " ".join("%02X" % b for b in masks(rom))))
    print()
    for byte_index, table, length, orientation in SEGMENT_SETS:
        data = rom.slice(table, length)
        print("  record byte %d -> $%04X (%d entries, %s): %s"
              % (byte_index, table, length, orientation,
                 " ".join("%02X" % b for b in data)))

    print()
    total_overruns = 0
    counts = []
    for room in range(ROOM_COUNT):
        grid, overruns = paint(rom, room)
        walls = sum(1 for r in grid for c in r if c is not None)
        counts.append(walls)
        total_overruns += len(overruns)

    print("Wall cells per room: min %d, max %d, mean %.1f"
          % (min(counts), max(counts), sum(counts) / float(len(counts))))
    print("Bits indexing past the table end: %d across all rooms" % total_overruns)
    if total_overruns:
        print("  (expected: $A059 has 6 entries but is indexed 0-7)")


def cmd_ascii(rom, rooms):
    for room in rooms:
        base = ROOM_BASE + room * ROOM_BYTES
        raw = " ".join("%02X" % b for b in rom.slice(base, ROOM_BYTES))
        grid, overruns = paint(rom, room)
        print("\nRoom %d  $%04X  %s" % (room, base, raw))
        if overruns:
            print("  table overruns: %s"
                  % ", ".join("%s bit %d" % u for u in overruns))
        for line in ascii_room(grid):
            print("  " + line)


def cmd_png(rom, outdir):
    from PIL import Image

    os.makedirs(outdir, exist_ok=True)
    # One cell is 8x16 pixels, matching the VIC.
    cw, ch = 8, 16

    # src/vic_palette.h, entries 0-7 -- the only ones a hires foreground can
    # be. Duplicated here rather than parsed because this renderer exists to be
    # an *independent* check on the C one, and sharing its inputs would defeat
    # that. The two must agree; they must not agree by construction.
    palette = {
        0x03: (0x35, 0xF9, 0xF6),   # cyan
        0x04: (0xFF, 0x3C, 0xC6),   # purple
        0x05: (0x3C, 0xED, 0xA9),   # green
        0x07: (0xFE, 0xE9, 0x63),   # yellow
    }

    for room in range(ROOM_COUNT):
        grid, _ = paint(rom, room)
        table = rom.slice(WALL_COLOUR_ADDR, WALL_COLOURS)
        horz = palette[table[room & 3]]
        vert = palette[table[rom.byte(WALL_INDEX_ADDR + room) & 3]]

        img = Image.new("RGB", (COLS * cw, ROWS * ch), (0, 0, 0))
        px = img.load()
        for r in range(ROWS):
            for c in range(COLS):
                if grid[r][c] is None:
                    continue
                colour = horz if grid[r][c] == HORZ_CHAR else vert
                for y in range(ch):
                    for x in range(cw):
                        px[c * cw + x, r * ch + y] = colour
        img.save(os.path.join(outdir, "room_%02d.png" % room))
    print("wrote %d rooms to %s" % (ROOM_COUNT, outdir))


def cmd_c(rom):
    print("// Generated by tools/extract_rooms.py -- do not edit.")
    print("//")
    print("// Shamus's rooms, as the original stores them: four bytes each,")
    print("// one bit per wall segment. Decoding is left to the game core so")
    print("// the data stays in the form the ROM uses. See docs/ROOMS.md.")
    print()
    print("#ifndef __SHAMUS_ROOMS_H__")
    print("#define __SHAMUS_ROOMS_H__")
    print()
    print("#include <stdint.h>")
    print()
    print("#define SHAMUS_ROOM_COUNT %d" % ROOM_COUNT)
    print("#define SHAMUS_ROOM_BYTES %d" % ROOM_BYTES)
    print("// The map has SHAMUS_ROOM_COUNT rooms; the table has more, because")
    print("// the Lair is record $%02X and is reached by finishing level two"
          % LAIR_ROOM)
    print("// rather than by walking into it (sub_A07E). Do not use this as a")
    print("// map bound -- rooms 32 and up are not somewhere you can walk.")
    print("#define SHAMUS_ROOM_RECORDS %d" % ROOM_RECORDS)
    print("#define SHAMUS_LAIR_ROOM 0x%02X" % LAIR_ROOM)
    print("#define SHAMUS_WALL_LEN %d" % WALL_LEN)
    print("// Horizontal walls are one cell longer, except where the fourth")
    print("// cell lands on one of four offsets -- see tools/extract_rooms.py.")
    print("#define SHAMUS_HORZ_WALL_LEN %d" % HORZ_WALL_LEN)
    print("#define SHAMUS_HORZ_SHORT_ENDS %d" % len(HORZ_SHORT_END))
    print("static const uint8_t shamus_horz_short_end"
          "[SHAMUS_HORZ_SHORT_ENDS] = { %s };"
          % ", ".join("0x%02X" % v for v in HORZ_SHORT_END))
    print("#define SHAMUS_VERT_CHAR 0x%02X" % VERT_CHAR)
    print("#define SHAMUS_HORZ_CHAR 0x%02X" % HORZ_CHAR)
    print("#define SHAMUS_WALL_GLYPH_BYTES %d" % WALL_GLYPH_BYTES)
    print()
    print("// Wall glyph definitions, $%04X and $%04X. loc_B99A copies these"
          % (WALL_VERT_ADDR, WALL_HORZ_ADDR))
    print("// into the character generator at $1FE0 and $1FF0.")
    print("//")
    print("// sub_A02D then animates them in place: the horizontal glyph has")
    print("// each byte rotated right, and the vertical glyph is rolled up a")
    print("// byte with wraparound. That is what makes Shamus's walls appear")
    print("// to shimmer -- it is not decoration on top of the walls, it is")
    print("// the walls themselves being rewritten every frame.")
    for label, addr in (("vert", WALL_VERT_ADDR), ("horz", WALL_HORZ_ADDR)):
        data = rom.slice(addr, WALL_GLYPH_BYTES)
        print("static const uint8_t shamus_wall_%s[SHAMUS_WALL_GLYPH_BYTES]"
              " = {" % label)
        print("\t%s" % ", ".join("0x%02X" % b for b in data))
        print("};")
    print()
    print("static const uint8_t shamus_rooms[SHAMUS_ROOM_RECORDS]"
          "[SHAMUS_ROOM_BYTES] = {")
    for room in range(ROOM_RECORDS):
        base = ROOM_BASE + room * ROOM_BYTES
        data = rom.slice(base, ROOM_BYTES)
        if room < ROOM_COUNT:
            note = "room %2d" % room
        elif room == LAIR_ROOM:
            note = "the Lair "
        else:
            note = "unwalkable"
        print("\t{ %s }, // %s, $%04X"
              % (", ".join("0x%02X" % b for b in data), note, base))
    print("};")
    print()

    for byte_index, table, length, orientation in SEGMENT_SETS:
        # Always emit eight entries, even where the table is nominally
        # shorter. $A059 has six and $A05F begins immediately after it, so the
        # 6502's `LDA $A059,Y` with Y of 6 or 7 reads on into the next table --
        # and ten wall segments across the 42 rooms depend on it.
        #
        # Baking the overrun in here keeps the C well-defined. Declaring the
        # array with six entries and indexing past the end would reproduce the
        # original's behaviour only by accident, and only until the linker
        # rearranged something.
        data = rom.slice(table, 8)
        note = ""
        if length != 8:
            note = ("\n// Entries %d-7 are read past the end of this table by "
                    "the original,\n// and continue into $%04X. That is "
                    "deliberate; see docs/ROOMS.md."
                    % (length, table + length))
        print("// Record byte %d: %s wall screen offsets, $%04X%s"
              % (byte_index, orientation, table, note))
        print("static const uint8_t shamus_seg_%04X[8] = { %s };"
              % (table, ", ".join("0x%02X" % b for b in data)))
        print()

    print("#define SHAMUS_SPAWN_ZONES %d" % SPAWN_ZONES)
    print()
    print("// Enemy spawn placement. shamus_spawn_mask[room] is a bitmask of")
    print("// which of the eight zones that room permits, tested MSB-first")
    print("// against the same masks the wall segments use. The zone bases")
    print("// form a 3x3 grid minus one across the playfield; the original")
    print("// adds a 0-15 random offset to each.")
    print("//")
    print("// The table is emitted to SHAMUS_ROOM_RECORDS rather than to")
    print("// SHAMUS_ROOM_COUNT because $B004 does `LDX $59 : LDA $B91D,X`")
    print("// with no bound, and in the Lair sub_A07E has already forced $59")
    print("// to $%02X -- so the original reads $%04X, which is past the end of"
          % (LAIR_ROOM, SPAWN_MASK_ADDR + LAIR_ROOM))
    print("// its own table and into whatever follows. That byte is fixed ROM")
    print("// data, so it is transcribed here like any other; what it is not is")
    print("// a mask anybody chose.")
    mask = rom.slice(SPAWN_MASK_ADDR, ROOM_RECORDS)
    print("static const uint8_t shamus_spawn_mask[SHAMUS_ROOM_RECORDS] = {")
    for i in range(0, ROOM_RECORDS, 8):
        print("\t%s" % " ".join("0x%02X," % b for b in mask[i:i + 8]))
    print("};")
    print()
    for label, addr in (("x", SPAWN_X_ADDR), ("y", SPAWN_Y_ADDR)):
        data = rom.slice(addr, SPAWN_ZONES)
        print("static const uint8_t shamus_spawn_%s[SHAMUS_SPAWN_ZONES]"
              " = { %s };" % (label, ", ".join("0x%02X" % b for b in data)))
    print("// Title icons, from the routines sub_A8A1 and sub_A9EE call.")
    print("// Two frames where the original animates one; the second is")
    print("// selected by ($0C >> 1) & 1.")
    print("#define SHAMUS_ICON_MAX_ROWS 16")
    print("static const uint8_t shamus_icon_rows[%d] = { %s };"
          % (len(TITLE_ICONS),
             ", ".join(str(r) for _, _, r, _ in TITLE_ICONS)))
    print("static const uint8_t shamus_icons[%d][2][SHAMUS_ICON_MAX_ROWS] = {"
          % len(TITLE_ICONS))
    for name, a, rows, b in TITLE_ICONS:
        fa = list(rom.slice(a, rows)) + [0] * (16 - rows)
        fb = list(rom.slice(b, rows)) + [0] * (16 - rows) if b else fa
        print("\t{ /* %s */" % name)
        print("\t\t{ %s }," % ", ".join("0x%02X" % v for v in fa))
        print("\t\t{ %s }," % ", ".join("0x%02X" % v for v in fb))
        print("\t},")
    print("};")
    print()
    print("#define SHAMUS_PLAYER_ROWS %d" % PLAYER_ROWS)
    print("#define SHAMUS_SHADOW_ROWS %d" % SHADOW_ROWS)
    print("#define SHAMUS_CHASE_DX %d" % CHASE_DX)
    print("#define SHAMUS_CHASE_DY %d" % CHASE_DY)
    print("// The player, sub_B196. Three facings of two frames each: the")
    print("// facing comes from the live joystick byte (sub_B1A6) and the")
    print("// frame from ($0C >> 1) & 1, which adds $%02X to the pointer."
          % PLAYER_FRAME_STRIDE)
    print("#define SHAMUS_FACE_FRONT 0   /* up, down and standing still */")
    print("#define SHAMUS_FACE_RIGHT 1")
    print("#define SHAMUS_FACE_LEFT 2")
    print("#define SHAMUS_PLAYER_FACINGS 3")
    print("#define SHAMUS_PLAYER_FRAMES 2")
    print("static const uint8_t shamus_player[SHAMUS_PLAYER_FACINGS]"
          "[SHAMUS_PLAYER_FRAMES]")
    print("\t[SHAMUS_PLAYER_ROWS] = {")
    for label, base in (("front: up, down, idle", PLAYER_FRONT),
                        ("right", PLAYER_RIGHT),
                        ("left", PLAYER_LEFT)):
        print("\t{ /* %s */" % label)
        for f in range(SHAMUS_PLAYER_FRAMES_N):
            addr = base + f * PLAYER_FRAME_STRIDE
            print("\t\t{ %s }, // $%04X"
                  % (", ".join("0x%02X" % b
                               for b in rom.slice(addr, PLAYER_ROWS)), addr))
        print("\t},")
    print("};")
    print()
    print("// The Shadow: glyph picked by ((x + y) & 7) < 4, so it animates")
    print("// from position alone -- no frame table, no counter. sub_AD36 is")
    print("// reached only from title paths, which is what separates it from")
    print("// the player.")
    print("static const uint8_t shamus_shadow[2][SHAMUS_SHADOW_ROWS] = {")
    for addr in (SHADOW_GLYPH_A, SHADOW_GLYPH_B):
        print("	{ %s }, // $%04X"
              % (", ".join("0x%02X" % b for b in rom.slice(addr, SHADOW_ROWS)),
                 addr))
    print("};")
    print()

    print("// The Shadow that roams ordinary rooms, sub_AD1E. Same glyphs as")
    print("// the title legend's; see tools/extract_rooms.py.")
    print("#define SHAMUS_ROAM_ARRIVES %d" % ROAM_SHADOW_ARRIVES)
    print("#define SHAMUS_ROAM_X 0x%02X" % ROAM_SHADOW_X)
    print("#define SHAMUS_ROAM_Y 0x%02X" % ROAM_SHADOW_Y)
    print("#define SHAMUS_ROAM_STEP %d" % ROAM_SHADOW_STEP)
    print("#define SHAMUS_ROAM_STUN 0x%02X" % ROAM_SHADOW_STUN)
    print("#define SHAMUS_ROAM_AIM_DY %d" % ROAM_SHADOW_AIM_DY)
    print()
    print("#define SHAMUS_LAIR_SHADOW_ROWS %d" % LAIR_SHADOW_ROWS)
    print("#define SHAMUS_LAIR_SHADOW_DX %d" % LAIR_SHADOW_DX)
    print("#define SHAMUS_LAIR_SHADOW_X 0x%02X" % LAIR_SHADOW_X)
    print("#define SHAMUS_LAIR_SHADOW_Y 0x%02X" % LAIR_SHADOW_Y)
    print("#define SHAMUS_LAIR_SHADOW_HITS 0x%02X" % LAIR_SHADOW_HITS)
    print("// The Shadow in the Lair, sub_AF15: two columns side by side, 23")
    print("// rows, no stagger and no animation -- it is the same shape every")
    print("// frame and only its position changes. A much bigger figure than")
    print("// the title legend's icon, which uses $%04X/$%04X above."
          % (SHADOW_GLYPH_A, SHADOW_GLYPH_B))
    print("static const uint8_t shamus_lair_shadow[2]"
          "[SHAMUS_LAIR_SHADOW_ROWS] = {")
    for addr in (LAIR_SHADOW_A, LAIR_SHADOW_B):
        print("\t{ %s }, // $%04X"
              % (", ".join("0x%02X" % b
                           for b in rom.slice(addr, LAIR_SHADOW_ROWS)),
                 addr))
    print("};")
    print()

    print("// The death balloon, sub_A4BC: three columns of \"OUCH!\" beside")
    print("// the corpse, skipped when the player is too far right for it to")
    print("// fit. See tools/extract_rooms.py.")
    print("#define SHAMUS_OUCH_ROWS %d" % OUCH_ROWS)
    print("#define SHAMUS_OUCH_DX %d" % OUCH_DX)
    print("#define SHAMUS_OUCH_DY (%d)" % OUCH_DY)
    print("#define SHAMUS_OUCH_LIMIT 0x%02X" % OUCH_LIMIT)
    print("static const uint8_t shamus_ouch[3][SHAMUS_OUCH_ROWS] = {")
    for addr in (OUCH_A, OUCH_B, OUCH_C):
        print("\t{ %s }, // $%04X"
              % (", ".join("0x%02X" % b
                           for b in rom.slice(addr, OUCH_ROWS)), addr))
    print("};")
    print()

    print("// Enemy shots, sub_AE1B: thin three-row glyphs, one for the")
    print("// vertical directions (0 and 4) and one for the rest.")
    print("#define SHAMUS_ENEMY_SHOT_ROWS %d" % ENEMY_SHOT_ROWS)
    print("#define SHAMUS_ENEMY_SHOT_SIDE 0")
    print("#define SHAMUS_ENEMY_SHOT_VERT 1")
    print("static const uint8_t shamus_enemy_shot[2]"
          "[SHAMUS_ENEMY_SHOT_ROWS] = {")
    for addr in (ENEMY_SHOT_SIDE_ADDR, ENEMY_SHOT_VERT_ADDR):
        print("\t{ %s }, // $%04X"
              % (", ".join("0x%02X" % b
                           for b in rom.slice(addr, ENEMY_SHOT_ROWS)), addr))
    print("};")
    print()

    print("// Wall colours, $%04X: yellow, green, cyan, purple."
          % WALL_COLOUR_ADDR)
    print("static const uint8_t shamus_wall_colours[%d] = { %s };"
          % (WALL_COLOURS,
             ", ".join("0x%02X" % b
                        for b in rom.slice(WALL_COLOUR_ADDR, WALL_COLOURS))))
    print()
    print("// Which of those a room's walls use. Horizontals are `room & 3`")
    print("// (sub_A358); verticals index this table (sub_A369), which is the")
    print("// two-bit remainder of the bytes at $%04X -- and those bytes are"
          % WALL_INDEX_ADDR)
    print("// sub_A358's own opcodes, the colour table, and sub_A369's own")
    print("// opcodes, read as data. Fixed ROM, so transcribed like any other")
    print("// table; see the note in tools/extract_rooms.py.")
    print("//")
    print("// Checked against two captures: room 0 is yellow over cyan and")
    print("// the Lair is green over yellow, which is what both show.")
    idx = [b & 0x03 for b in rom.slice(WALL_INDEX_ADDR, ROOM_RECORDS)]
    print("static const uint8_t shamus_wall_vert_index[SHAMUS_ROOM_RECORDS]"
          " = {")
    for i in range(0, ROOM_RECORDS, 8):
        print("\t%s" % " ".join("%d," % b for b in idx[i:i + 8]))
    print("};")
    print()
    print("// The pair a room paints with.")
    print("#define SHAMUS_WALL_HORZ_COLOUR(room) \\")
    print("\t(shamus_wall_colours[(room) & 3])")
    print("#define SHAMUS_WALL_VERT_COLOUR(room) \\")
    print("\t(shamus_wall_colours[shamus_wall_vert_index[room]])")
    print()

    print("// Keys and keyholes, $88 and loc_A528. See the note in")
    print("// tools/extract_rooms.py for the whole mechanism.")
    print("#define SHAMUS_KEY_SITES %d" % len(KEY_SITES))
    print("#define SHAMUS_KEY_RECT_Y0 0x%02X" % KEY_RECT_Y0)
    print("#define SHAMUS_KEY_RECT_Y1 0x%02X" % KEY_RECT_Y1)
    print("#define SHAMUS_KEY_RECT_X0 0x%02X" % KEY_RECT_X0)
    print("#define SHAMUS_KEY_RECT_X1 0x%02X" % KEY_RECT_X1)
    print("#define SHAMUS_HOLE_RECT_X0 0x%02X" % HOLE_RECT_X0)
    print("#define SHAMUS_HOLE_RECT_X1 0x%02X" % HOLE_RECT_X1)
    print("#define SHAMUS_KEY_DRAW_X 0x%02X" % KEY_DRAW_X)
    print("#define SHAMUS_KEY_DRAW_Y 0x%02X" % KEY_DRAW_Y)
    print("#define SHAMUS_HOLE_DRAW_X 0x%02X" % HOLE_DRAW_X)
    print("#define SHAMUS_HOLE_DRAW_Y 0x%02X" % HOLE_DRAW_Y)
    print("#define SHAMUS_KEY_HELD_X 0x%02X" % KEY_HELD_X)
    print("#define SHAMUS_HOLE_OPEN_X 0x%02X" % HOLE_OPEN_X)
    print("#define SHAMUS_LOCKED_DOOR_OFFSET 0x%02X" % LOCKED_DOOR_OFFSET)
    print()
    print("typedef struct {")
    print("\tuint8_t room;      /* where it is */")
    print("\tuint8_t bit;       /* the $88 bit it sets */")
    print("\tuint8_t requires;  /* the key bit it needs, 0 for a key */")
    print("\tuint8_t colour;    /* the one cell of colour RAM it writes */")
    print("\tuint8_t held_y;    /* where it shows in the right-hand column */")
    print("} shamus_key_site_t;")
    print()
    print("static const shamus_key_site_t shamus_key_sites[SHAMUS_KEY_SITES]"
          " = {")
    keys = [k for k in KEY_SITES if k[0] == "key"]
    holes = [k for k in KEY_SITES if k[0] == "keyhole"]
    for i, (kind, room, bit, req, col) in enumerate(keys):
        print("\t{ 0x%02X, 0x%02X, 0x%02X, %d, 0x%02X },  /* key    */"
              % (room, bit, req, col, KEY_HELD_Y[i]))
    for i, (kind, room, bit, req, col) in enumerate(holes):
        print("\t{ 0x%02X, 0x%02X, 0x%02X, %d, 0x%02X },  /* keyhole */"
              % (room, bit, req, col, HOLE_OPEN_Y[i]))
    print("};")
    print()
    print("// The first SHAMUS_KEYS entries are keys; the rest are keyholes.")
    print("#define SHAMUS_KEYS %d" % len(keys))
    print()

    print("// Extra Life and Mystery, sub_B46A and sub_B4C0. One byte of")
    print("// state each rather than one bit, and taken by walking into them")
    print("// rather than by standing on a spot. See tools/extract_rooms.py.")
    print("// src/shamus.h defines this too, so that it can stand alone.")
    print("#define SHAMUS_COLLECT_ROOMS_GEN %d" % len(EXTRA_ROOMS))
    print("#define SHAMUS_EXTRA_X 0x%02X" % EXTRA_X)
    print("#define SHAMUS_EXTRA_Y 0x%02X" % EXTRA_Y)
    print("#define SHAMUS_MYSTERY_X 0x%02X" % MYSTERY_X)
    print("#define SHAMUS_MYSTERY_Y 0x%02X" % MYSTERY_Y)
    print("#define SHAMUS_MYSTERY_OUTCOMES %d" % MYSTERY_OUTCOMES)
    print("#define SHAMUS_MYSTERY_FAST %d" % MYSTERY_FAST_DIFFICULTY)
    print("#define SHAMUS_MYSTERY_SHADOW_WAIT %d" % MYSTERY_SHADOW_WAIT)
    print("#define SHAMUS_MYSTERY_BONUS_CALLS %d" % MYSTERY_BONUS_CALLS)
    print("static const uint8_t shamus_extra_rooms[SHAMUS_COLLECT_ROOMS] ="
          " { %s };" % ", ".join("0x%02X" % r for r in EXTRA_ROOMS))
    print("static const uint8_t shamus_mystery_rooms[SHAMUS_COLLECT_ROOMS] ="
          " { %s };" % ", ".join("0x%02X" % r for r in MYSTERY_ROOMS))
    print()
    print("// Room $%02X's sliding gate, loc_A5C8. See tools/extract_rooms.py."
          % GATE_ROOM)
    print("#define SHAMUS_GATE_ROOM 0x%02X" % GATE_ROOM)
    print("#define SHAMUS_GATE_FIRST 0x%02X" % GATE_FIRST)
    print("#define SHAMUS_GATE_STEP 0x%02X" % GATE_STEP)
    print("#define SHAMUS_GATE_LIMIT 0x%02X" % GATE_LIMIT)
    print("#define SHAMUS_GATE_COLOUR %d" % GATE_COLOUR)
    print("#define SHAMUS_GATE_GAP_BASE 0x%02X" % GATE_GAP_BASE)
    print("#define SHAMUS_GATE_GAP_STEP 0x%02X" % GATE_GAP_STEP)
    print("#define SHAMUS_GATE_GAP_BACK %d" % GATE_GAP_BACK)
    print("#define SHAMUS_GATE_POSITIONS %d" % GATE_POSITIONS)
    print("#define SHAMUS_GATE_FROZEN 0x%02X" % GATE_FROZEN)
    print("#define SHAMUS_GATE_IDLE %d" % GATE_IDLE)
    print("#define SHAMUS_GATE_SHOT_X0 0x%02X" % GATE_SHOT_X0)
    print("#define SHAMUS_GATE_SHOT_X1 0x%02X" % GATE_SHOT_X1)
    print()

    print("// loc_A229: the right-hand columns' colour cells.")
    print("#define SHAMUS_INVENTORY_CELLS %d" % len(INVENTORY_COLOUR_CELLS))
    print("static const uint8_t shamus_inventory_cells"
          "[SHAMUS_INVENTORY_CELLS] = { %s };"
          % ", ".join("0x%02X" % c for c in INVENTORY_COLOUR_CELLS))
    print("static const uint8_t shamus_inventory_colours"
          "[SHAMUS_INVENTORY_CELLS] = { %s };"
          % ", ".join("%d" % c for c in INVENTORY_COLOURS))
    print()

    speeds = rom.slice(SPEED_MASK_ADDR, SPEED_LEVELS)
    print("#define SHAMUS_SPEED_LEVELS %d" % SPEED_LEVELS)
    print("// Enemy step gating by difficulty, $%04X. An enemy moves only on"
          % SPEED_MASK_ADDR)
    print("// frames where the masked frame counter is zero.")
    print("static const uint8_t shamus_speed_mask[SHAMUS_SPEED_LEVELS]"
          " = { %s };" % ", ".join("0x%02X" % b for b in speeds))
    print()
    print("#endif")


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--rom")
    ap.add_argument("--report", action="store_true")
    ap.add_argument("--ascii", type=int, action="append", metavar="N")
    ap.add_argument("--png", metavar="DIR")
    ap.add_argument("--c", action="store_true")
    args = ap.parse_args()

    try:
        rom = vicrom.load(args.rom)
    except vicrom.RomError as e:
        print("error: %s" % e, file=sys.stderr)
        return 1

    did = False
    if args.report:
        cmd_report(rom)
        did = True
    if args.ascii:
        cmd_ascii(rom, args.ascii)
        did = True
    if args.png:
        cmd_png(rom, args.png)
        did = True
    if args.c:
        cmd_c(rom)
        did = True
    if not did:
        cmd_report(rom)
    return 0


if __name__ == "__main__":
    sys.exit(main())
