//
// Shamus for the Casio Loopy
//
// The game core. Nothing in src/ may include a hardware header: these sources
// are compiled unchanged for the Loopy and natively for the host harness, and
// that is what makes desktop regression testing possible. Platform code is
// reached only through the small surface at the bottom of this file.
//
// The model here is the VIC-20's, kept deliberately literal. Shamus programs
// the VIC for 22x11 cells of 8x16 and then uses the character generator as a
// framebuffer -- every cell gets its own character, so screen codes 0-241 are
// really pixel storage, while 242-255 are shared glyphs (the wall pieces).
// Reproducing that arrangement rather than flattening it to a bitmap keeps the
// port's behaviour identical to the original's, including the parts that look
// like quirks. See docs/VIDEO.md and docs/ROOMS.md.
//

#ifndef __SHAMUS_H__
#define __SHAMUS_H__

#include <stdint.h>

// Where the per-tic pixel loops live on the console.
//
// The cartridge is slow to fetch from (the BIOS leaves it at two wait states,
// three bus cycles an opcode), and work RAM is no better for a loop that also
// reads and writes work RAM: every fetch closes the DRAM row its data had
// open. The SH7021's own 1 KB of RAM is off the bus altogether, so the
// plotter and the dirty composer -- which between them are nearly all of a
// tic's drawing -- run from there, with their lookup tables beside them.
// tools/loopy.ld places the sections and boot/crt0.c copies them up.
//
// noinline, or the compiler folds a routine back into a caller in ROM.
// Empty on the host, where this is ordinary code.
#ifdef CASIO_LOOPY
#define SHAMUS_HOT      __attribute__((section(".onchip.text"), noinline))
#define SHAMUS_HOT_DATA __attribute__((section(".onchip.rodata")))
#else
#define SHAMUS_HOT
#define SHAMUS_HOT_DATA
#endif

#define SHAMUS_COLS 22
#define SHAMUS_ROWS 11
#define SHAMUS_CELLS (SHAMUS_COLS * SHAMUS_ROWS)   // 242

#define SHAMUS_CELL_W 8
#define SHAMUS_CELL_H 16

#define SHAMUS_W (SHAMUS_COLS * SHAMUS_CELL_W)     // 176
#define SHAMUS_H (SHAMUS_ROWS * SHAMUS_CELL_H)     // 176

// The character generator: 256 cells of 16 bytes at $1000 on the original.
#define SHAMUS_CELL_BYTES 16
#define SHAMUS_CHARGEN_CELLS 256
#define SHAMUS_CHARGEN_BYTES (SHAMUS_CHARGEN_CELLS * SHAMUS_CELL_BYTES)

// Cells 0-241 are the framebuffer; the shared glyphs begin here.
#define SHAMUS_SHARED_FIRST SHAMUS_CELLS           // 242

// One column of the framebuffer is 11 cells of 16 bytes, laid out so that a
// pixel row indexes it directly -- which is exactly what sub_B6B3 relies on.
#define SHAMUS_COL_BYTES (SHAMUS_ROWS * SHAMUS_CELL_BYTES)  // 176

// The VIC's machine state, as far as this game uses it.
//
// `dirty` is the port's own bookkeeping, not VIC state: one bit per cell,
// a 22-bit column mask per row, set by everything that changes what a cell
// would compose to and consumed by shamus_compose_dirty. The VIC needed
// nothing like it because the VIC scanned everything every field; the Loopy
// pays per cell composed, and almost every cell is unchanged almost always.
typedef struct {
	uint8_t screen[SHAMUS_CELLS];   // screen codes, row-major
	uint8_t colour[SHAMUS_CELLS];   // one hires foreground per cell
	uint8_t chargen[SHAMUS_CHARGEN_BYTES];
	uint32_t dirty[SHAMUS_ROWS];
	uint8_t all_dirty;
} shamus_vic_t;

// Mark one cell (a screen[] index) as needing recomposition.
static inline void shamus_mark_cell(shamus_vic_t *vic, int cell)
{
	vic->dirty[cell / SHAMUS_COLS] |= 1u << (cell % SHAMUS_COLS);
}

// Reset to the state $B55C-$B5CA leaves behind: character generator cleared,
// and every cell pointed at its own character so the screen is a framebuffer.
//
//     screen[row * 22 + col] = col * 11 + row
//
void shamus_vic_reset(shamus_vic_t *vic, uint8_t colour);

// Screen code for a cell, in the column-major numbering the original uses.
static inline uint8_t shamus_cell_code(int col, int row)
{
	return (uint8_t) (col * SHAMUS_ROWS + row);
}

// --------------------------------------------------------------------------
// Drawing
// --------------------------------------------------------------------------

// XOR eight pixels into the framebuffer at pixel (x, y), MSB leftmost.
//
// This is the port of the plotter at $B5CB. Bits that fall off the right of a
// cell are carried into the cell one column over -- the original's ADC #$B0 --
// which is what gives Shamus pixel-accurate horizontal movement on a
// character display. XOR means drawing the same span twice erases it, so the
// game never has to remember what was underneath.
void shamus_xor_span(shamus_vic_t *vic, int x, int y, uint8_t bits);

// XOR an 8-wide, n-tall bitmap in at (x, y).
void shamus_xor_sprite(shamus_vic_t *vic, int x, int y,
                       const uint8_t *rows, int height);

// --------------------------------------------------------------------------
// Rooms
// --------------------------------------------------------------------------

// Paint a room's walls into screen RAM, as $A086 does: four bytes of bitmask
// select up to 32 four-cell wall segments, written as the shared codes
// SHAMUS_VERT_CHAR and SHAMUS_HORZ_CHAR.
void shamus_room_paint(shamus_vic_t *vic, int room,
                       uint8_t horz_colour, uint8_t vert_colour);

// --------------------------------------------------------------------------
// The map
// --------------------------------------------------------------------------

// The rooms form a **6-wide grid**, which loc_A3D6 states outright: walking off
// the right edge does INC $59 and off the bottom does ADC #$06. Nothing about
// the room records themselves says this -- the geometry lives only in the
// movement code, which is why it stayed hidden while the rooms were being
// decoded.
#define SHAMUS_MAP_W 6

// The four edge tests, and where the player re-enters on the far side.
// $A3ED-$A401 compares, $A406-$A431 transitions.
#define SHAMUS_EDGE_RIGHT   0xA6   /* CMP #$A6 : BCS  -> room + 1 */
#define SHAMUS_EDGE_LEFT    0x03   /* CMP #$03 : BCC  -> room - 1 */
#define SHAMUS_EDGE_BOTTOM  0x98   /* CMP #$98 : BCS  -> room + 6 */
#define SHAMUS_EDGE_TOP     0x02   /* CMP #$02 : BCC  -> room - 6 */

#define SHAMUS_ENTER_X_LEFT   0x06
#define SHAMUS_ENTER_X_RIGHT  0xA2
#define SHAMUS_ENTER_Y_TOP    0x06
#define SHAMUS_ENTER_Y_BOTTOM 0x92

// Walking into room $20 does not enter a room: loc_B985 compares the new room
// number against #$20 and branches to loc_B93D, which increments the level and
// drops back through loc_B96A to room 0. So room $20 is the level's exit --
// one off the end of the 32 rooms the level actually has.
#define SHAMUS_ROOM_EXIT 0x20

// The level, $9C. The status line's name comes from the fragments at $A37A and
// the Lair changes the game: the Shadow is spawned ($B9D6) and hunts you, and
// $BA20 stops the routine at $AD1E from running.
#define SHAMUS_LEVEL_ONE 0
#define SHAMUS_LEVEL_TWO 1
#define SHAMUS_LEVEL_LAIR 2

// Where the player starts, and where a death puts them back. loc_B96A begins a
// life at (10, $42); loc_A466 respawns in the room where the death happened,
// at a position that depends on which room that is.
#define SHAMUS_START_X 0x0A
#define SHAMUS_START_Y 0x42

// Where the player is put back after dying in `room`. Three positions, chosen
// by the run of comparisons at $A471-$A49D.
void shamus_respawn_point(int room, int *out_x, int *out_y);

// Which record to paint for a level and room. Ordinarily the room's own, but
// sub_A07E overrides it in the Lair:
//
//     LDA $9C : CMP #$02 : BEQ  -> LDA #$21 : STA $59
//
// so the Lair is one room and walking cannot change which. That also means the
// room number on the status line reads 33 throughout it.
int shamus_room_record(int level, int room);

// One four-cell wall segment at a screen-RAM offset, stepping down a row per
// cell when vertical and across a column when horizontal -- sub_A0E6 and
// sub_A109. Exposed because the locked doors draw one directly (sub_A32C)
// rather than going through a room record.
void shamus_draw_wall_run(shamus_vic_t *vic, int pos, int vertical,
                          uint8_t colour);

// --------------------------------------------------------------------------
// Keys and keyholes -- src/items.c
// --------------------------------------------------------------------------

// Indices into shamus_icons. The extractor emits them in this order.
#define SHAMUS_ICON_KEYHOLE 0
#define SHAMUS_ICON_KEY 1
#define SHAMUS_ICON_EXTRA 2
#define SHAMUS_ICON_MYSTERY 3

// Four rooms carry each of the two sets, from the four-byte runs at $89 and
// $8D. Spelled out here rather than taken from shamus_rooms.h because this
// header must stand alone; src/items.c asserts the two agree.
#define SHAMUS_COLLECT_ROOMS 4

// The two collectables that are not keys.
typedef enum {
	SHAMUS_COLLECT_EXTRA = 0,   /* $89-$8C, sub_B46A */
	SHAMUS_COLLECT_MYSTERY,     /* $8D-$90, sub_B4C0 */
	SHAMUS_COLLECT_KINDS
} shamus_collect_kind_t;

// Which slot of `kind` this room carries, or -1. One position per set, so the
// slot index is only ever used to find the room's flag byte.
int shamus_collectable_at(int room, int kind);
void shamus_collectable_pos(int kind, int *out_x, int *out_y);
void shamus_draw_collectable(shamus_vic_t *vic, int kind, unsigned frame);

// What a Mystery did, so the caller can apply it and the tests can count the
// outcomes. sub_B502 rolls until it lands in this range.
typedef enum {
	SHAMUS_MYSTERY_SHADOW = 0,  /* loc_B520: $6B = 5, the Shadow arrives */
	SHAMUS_MYSTERY_LIFE,        /* loc_B525: INC $87 */
	SHAMUS_MYSTERY_SLOW,        /* loc_B52D: $2A = 0 */
	SHAMUS_MYSTERY_FASTEST,     /* loc_B532: $2A = 5, a mask of zero */
	SHAMUS_MYSTERY_BONUS        /* loc_B537: ten scores, so fifty points */
} shamus_mystery_t;

// Which of the six sites the player is standing on, or -1. loc_A528.
int shamus_key_site_at(int room, int x, int y);

// Try to take it. Returns non-zero if `items` changed, which is when the
// original repaints the room (loc_B945).
int shamus_take_item(int room, int x, int y, uint8_t *items);

// The locked door: a wall that is there until its keyhole is opened.
void shamus_paint_doors(shamus_vic_t *vic, int room, uint8_t items,
                        uint8_t colour);

// Items still lying in this room, and the ones the player is carrying.
void shamus_draw_items(shamus_vic_t *vic, int room, uint8_t items);

// Room $1B's two sliding bars, written straight into screen RAM. `pos` is
// 0-7; anything else draws the bars solid, which is what a frozen gate would
// do if it were still being drawn at all -- it is not, see the caller.
void shamus_gate_paint(shamus_vic_t *vic, int pos);

// Copy the two wall glyphs into the shared end of the character generator
// (loc_B99A). Walls are screen codes, so without this they are painted but
// invisible.
void shamus_install_walls(shamus_vic_t *vic);

// Advance the wall animation one frame (sub_A02D): the horizontal glyph's
// bytes rotate right and the vertical glyph rolls up. Shamus's walls shimmer
// because the glyph data itself is rewritten, not because anything is drawn
// over them.
void shamus_animate_walls(shamus_vic_t *vic);

// --------------------------------------------------------------------------
// Enemy spawning
// --------------------------------------------------------------------------

// The original's randomness, sub_B678 -- which is not a pseudo-random
// generator at all. It is an entropy accumulator:
//
//     ADC $08 / $09        ; the current object's x and y
//     ADC VIC_RASTER       ; $9004, the raster line
//     ADC ($00,X)          ; whatever the zero-page pointer points at
//     ADC $07              ; the previous result
//     ADC VIA1_PCR         ; $911F, joystick and keyboard state
//     ADC $00 / $96 / $06 / $0C
//     STA $07
//
// with the carry left to propagate from one ADC to the next.
//
// **Its sequence cannot be reproduced.** Two of its inputs are live hardware
// on a machine this port does not have: the VIC's raster counter, which
// depends on video timing, and the VIA holding the joystick lines. A Loopy has
// neither, so no amount of transcription would make the numbers match -- the
// same cartridge on the same VIC-20 does not repeat its own sequence either.
//
// What is portable is the *structure*: accumulate object coordinates, a frame
// counter, the previous result, and whatever entropy the machine can offer.
// The platform supplies that last part -- the VDP's raster position and the
// gamepad register are the honest Loopy equivalents of what the original read.
//
// So spawn placement is faithful (the zones, masks and offsets are the
// cartridge's) and the character of the randomness is faithful, but the exact
// stream is not, and cannot be.
typedef struct {
	uint8_t acc;       // $07, the running accumulator
	uint8_t carry;     // the 6502 carry, which sub_B678 lets propagate
} shamus_rng_t;

// `entropy` is the platform's stand-in for VIC_RASTER and VIA1_PCR. Callers
// with nothing better to offer may pass a frame counter; the accumulator still
// stirs, it is just more predictable.
uint8_t shamus_rand(shamus_rng_t *rng, uint8_t entropy, uint8_t x, uint8_t y);

// Choose a spawn point for `room`, as $B004 does: pick a random zone, retry
// until the room's mask permits it, then offset 0-15 from the zone base.
//
// Returns non-zero on success. Fails only if the room index is out of range or
// its mask permits nothing, neither of which happens with the cartridge's own
// data.
int shamus_spawn_point(int room, shamus_rng_t *rng, uint8_t entropy,
                       int *out_x, int *out_y);

// --------------------------------------------------------------------------
// Enemies
// --------------------------------------------------------------------------

// Three kinds, in three parallel pools of seven. sub_A62D tests the player
// against all three; sub_AFA3 fills all three on room entry; and the title
// screen names all three.
typedef enum {
	SHAMUS_ENEMY_DRONE = 0,   /* $1B,X / $22,X   -- Spiral Drones */
	SHAMUS_ENEMY_DROID,       /* $2B,X / $32,X / $39,X -- Robo-Droid */
	SHAMUS_ENEMY_JUMPER,      /* $5A,X / $61,X   -- Snap Jumpers */
	SHAMUS_ENEMY_KINDS
} shamus_enemy_kind_t;

// Seven slots each, from the `LDX #$06` that opens every loop over them.
#define SHAMUS_POOL_SIZE 7

// How far a Snap Jumper goes when it jumps ($AD17: LDA #$08).
#define SHAMUS_JUMPER_LEAP 8

// The body size the collision box uses, from sub_B434's two `+8` steps.
#define SHAMUS_ENEMY_SIZE 8

// Every enemy draw ends in `LDA #$07 : JMP loc_B5CB`, and loc_B5CB plots
// A + 1 rows -- `LDY $0D` then `DEY : BPL`, so Y runs to zero inclusive. Eight
// rows, which is what the block layout suggested all along.
//
// This was briefly changed to seven, on the reading that the argument *was*
// the count. It is not, and measuring the reference title capture is what
// settled it. See tools/extract_rooms.py.
#define SHAMUS_ENEMY_ROWS 8

// Index of the Snap Jumper's glyph in shamus_icons; sub_AC91 draws the same
// $B791 the title's legend uses.
#define SHAMUS_ICON_SNAP 4

// The original keeps parallel arrays -- $1B,X for x and $22,X for y, with a
// zero x meaning the slot is empty ($B401). One struct per enemy says the same
// thing and does not need the sentinel. `dir` is $39,X and only the Robo-Droid
// uses it.
typedef struct {
	int x, y;
	int dir;
	int alive;
} shamus_enemy_t;

// sub_B434: the four corners of an eight-pixel box, not a single point.
int shamus_box_free(const shamus_vic_t *vic, int x, int y);

// Step one enemy. `kind` selects between three genuinely different routines --
// see src/enemy.c, which transcribes all three.
void shamus_enemy_update(const shamus_vic_t *vic, int kind, shamus_enemy_t *e,
                         int player_x, int player_y, int difficulty,
                         shamus_rng_t *rng, uint8_t entropy, unsigned frame);

// Drones and droids end their update in sub_ADAF; jumpers do not.
int shamus_enemy_shoots(int kind);

// --------------------------------------------------------------------------
// Object overlap
// --------------------------------------------------------------------------

// The original carries three bullets, in the parallel arrays $11,X, $14,X and
// $17,X, with a zero x marking a free slot.
#define SHAMUS_MAX_BULLETS 3

typedef struct {
	int x, y, dir, alive;
} shamus_bullet_t;

// Enemy fire is a *separate* pool of seven, at $6D,X (x), $74,X (y) and
// $7B,X (direction) -- loc_ADF5 scans $6D,X for a free slot exactly as
// loc_B267 scans $11,X. The two pools do not share slots, which an earlier
// guess here had wrong in size though right in structure.
#define SHAMUS_MAX_ENEMY_SHOTS 7

#define SHAMUS_POOL_SLOTS SHAMUS_MAX_ENEMY_SHOTS

typedef struct {
	shamus_bullet_t b[SHAMUS_POOL_SLOTS];
	int slots;      // 3 for the player, 7 for enemies
} shamus_bullets_t;

// The player's step, two pixels an axis per tic ($B235 onwards does DEC/INC
// twice on each). The port moved one for most of its life, which made the
// player exactly as fast as a Spiral Drone instead of twice as fast.
#define SHAMUS_PLAYER_STEP 2

// sub_B2AB: the eight-direction code the joystick is pointing, or
// SHAMUS_AIM_NONE for nothing. This is what a shot is fired along -- there is
// no stored heading.
//
// The original returns $80 for "nothing pressed", and that value matters: it
// is stored into the fire latch like any other, which is what lets a second
// shot go without releasing the button.
#define SHAMUS_AIM_NONE (-1)

// $FF, what $B258 puts in the latch when fire is released. Distinct from
// SHAMUS_AIM_NONE so the two states cannot be confused, exactly as $FF and
// $80 are distinct in the original.
#define SHAMUS_FIRE_RELEASED (-2)

int shamus_aim_from_input(unsigned input);

// Eight directions, 0 = up, clockwise. Recovered from sub_AF85; see
// src/bullet.c.
extern const signed char shamus_dir_dx[8];
extern const signed char shamus_dir_dy[8];

// How far a shot travels each frame, which is **not** one step of the unit
// vector above. sub_AE4D adds `$B2F0,Y` to x and `$B2EE,Y` to y with Y the
// direction, and those are two windows onto one ten-byte run:
//
//     $B2EE  FE FF 00 01 02 01 00 FF FE FF
//            \__ y, directions 0-7 __/
//                  \__ x, directions 0-7 __/
//
// So the table is a quarter-period sine sampled twice, two apart -- the
// standard trick for getting sin and cos out of one table. Cardinals move two
// pixels a frame and diagonals one on each axis, which means diagonal shots are
// slower, not faster: no normalisation, just the raw table.
//
// This was a stand-in (a uniform speed of 3) until $B2EE was read.
extern const signed char shamus_shot_dx[8];
extern const signed char shamus_shot_dy[8];

// Which of the eight directions points from (from) towards (to)? This is
// sub_AF85, which returns only the four diagonals -- sub_ADAF handles the
// roughly-aligned cases separately.
int shamus_aim_dir(int from_x, int from_y, int to_x, int to_y);

// An enemy shot dies once either coordinate leaves this range ($AE63-$AE73).
// Tighter than the playfield: the original stops them short of the edge.
#define SHAMUS_SHOT_MIN 5
#define SHAMUS_SHOT_MAX 0xAA   /* 170 */

// The player's shots use a different check, sub_B34A, run per axis as the
// axis lands: alive while 6 <= v < 166.
#define SHAMUS_PLAYER_SHOT_MIN 6
#define SHAMUS_PLAYER_SHOT_MAX 0xA6   /* 166 */

// Twenty shots **into** the Shadow, counted in $A0.
//
// Two readings of this counter have now been wrong, in opposite directions. It
// is not the player's tolerance for enemy fire, and it is not the Shadow
// wearing the player down either. `sub_ABE1` -- the routine $AF6D calls to
// decide whether to increment it -- scans `$11,X`, and `$11,X` is the
// **player's own three bullets**. It is called with the Shadow's position in
// $40/$41, so it is asking "has one of my shots hit the Shadow", and on a hit
// it consumes the bullet and starts an explosion exactly as shooting anything
// else does.
//
// So the Lair is a boss fight: twenty hits kill the Shadow. $AF7A is the
// reward, not a penalty -- it clears $9C back to level one, sets $86 to 3, and
// re-enters at room 0. Since $86 is the game speed, finishing the game starts
// it again at the fastest setting.
//
// $B9BE clears $A0 on every room entry, but the Lair is a single room, so in
// practice the count only resets when the player dies.
#define SHAMUS_MAX_HITS 0x14   /* 20 */

// $87, the lives counter. main sets it to 3 ($B957) and loc_A466 decrements it
// on every death, ending the game when it wraps past zero to $FF -- so three
// is the number *in reserve* and the player gets four deaths, not three. The
// port had `<= 0` here, which quietly cost a life.
#define SHAMUS_LIVES 3

// Scoring, sub_B134. Every one of its five callers is worth the same five
// points -- $B405 and $ABCD are two of the enemy pools dying, $AD13 the third,
// and the other two are loops that call it repeatedly for a bonus. It is BCD
// arithmetic (SED around the ADC), six digits, and it wraps rather than
// saturating.
#define SHAMUS_SCORE_STEP 5
#define SHAMUS_SCORE_WRAP 1000000

// Finishing a level runs sub_A760, which calls sub_B134 once per value of the
// frame counter -- 256 times -- while sweeping the VIC's three oscillators.
// So the level bonus is 1280 points, awarded as a counting-up fanfare.
#define SHAMUS_LEVEL_BONUS (256 * SHAMUS_SCORE_STEP)

void shamus_bullets_clear(shamus_bullets_t *pool, int slots);

// Fire from (x, y) in `dir`. The y is nudged down three pixels, as loc_B267
// does. Returns zero if every slot is busy -- there is no eviction.
int shamus_bullet_fire(shamus_bullets_t *pool, int x, int y, int dir);

// Advance every live bullet, killing any that leaves its box or meets a
// wall. Two movers because the original has two, and they agree on nothing:
// the player's (sub_B301) adds the velocity table four times per axis, the
// enemies' (sub_AE4D) once -- see src/bullet.c for the rest of the
// differences, wall-test quirk included.
void shamus_player_shots_update(shamus_bullets_t *pool,
                                const shamus_vic_t *vic);
void shamus_enemy_shots_update(shamus_bullets_t *pool,
                               const shamus_vic_t *vic);

// Does a shot at (sx, sy) have the player at (px, py)?
//
// $A62F, and deliberately not the generic sub_ABE1: the windows are different
// sizes (6 on x, 7 on y), the y is biased by two, and both compares are
// unsigned on an 8-bit difference, so the box is one-sided. Written out rather
// than tidied, because the asymmetry is the behaviour.
int shamus_shot_hits_player(int sx, int sy, int px, int py);

// Does an object at (ox, oy) have the player at (px, py)? sub_B540, the test
// every enemy pool in sub_A62D uses:
//
//     LDA $0A : CLC : ADC #$08 : SBC $08 : CMP #$10 : BCS miss
//
// Note the SBC runs on whatever carry the ADC left rather than a SEC, so it
// subtracts one more than it looks like it does.
int shamus_object_hits_player(int ox, int oy, int px, int py);

// Do two objects overlap? The test from sub_ABE1:
//
//     LDA $11,X : SEC : SBC $40 : ADC #$06 : CMP #$0C : BCS miss
//     LDA $14,X : SEC : SBC $41 : ADC #$06 : CMP #$0C : BCS miss
//
// Both axes must overlap. The window is *not* symmetric: adding 6 and testing
// against 12 unsigned accepts a difference of -6 through +5, so an object is
// hit slightly more readily from one side than the other. That is an artefact
// of doing signed arithmetic with an unsigned compare, and it is reproduced
// rather than tidied to a symmetric +/-6 -- an enemy that dies half a pixel
// later than it used to is exactly the sort of drift a 1:1 port exists to
// avoid.
//
// Note also the ADC feeds on whatever the SEC/SBC left in the carry, which is
// what makes the constant 6 rather than 7.
int shamus_objects_overlap(int ax, int ay, int bx, int by);

// --------------------------------------------------------------------------
// Explosions
// --------------------------------------------------------------------------

// Seven slots at $42,X / $49,X / $50,X. State 0 means free; a hit sets it to 1
// ($AC2C) and sub_AC3C advances it every fourth frame, freeing the slot when it
// reaches 5. So four frames are drawn, indexed by state.
//
// The frame table is at $AC64 (high bytes) / $AC68 (low), read with Y = state.
// Entry 0 is never used, because a slot in state 0 is free -- which is why the
// frame scanner in extract_gfx.py reports the table as four entries starting at
// $AC65: that is exactly the part the game reads.
#define SHAMUS_MAX_EXPLOSIONS 7
#define SHAMUS_EXPLOSION_STATES 5   /* 1..4 drawn, 5 frees the slot */
#define SHAMUS_EXPLOSION_DIV 4      /* $AC4E: LDA $0C : AND #$03 */

typedef struct {
	int x, y;
	int state;   /* 0 = free */
} shamus_explosion_t;

typedef struct {
	shamus_explosion_t e[SHAMUS_MAX_EXPLOSIONS];
} shamus_explosions_t;

void shamus_explosions_clear(shamus_explosions_t *pool);

// Start one at (x, y). Silently does nothing if every slot is busy, as
// sub_AC1A does -- it scans for a free slot and simply returns if there is none.
void shamus_explosion_start(shamus_explosions_t *pool, int x, int y);

// Advance every live explosion. Call once per frame; the divider is applied
// internally so the caller does not have to know it.
void shamus_explosions_update(shamus_explosions_t *pool, unsigned frame);

// --------------------------------------------------------------------------
// Collision
// --------------------------------------------------------------------------

// A cell blocks movement if its screen code is at least this.
//
// From sub_B408, which is the original's collision test in full:
//
//     col = $08 >> 3          ; pixel x -> column
//     row = $09 >> 4          ; pixel y -> row (16-pixel cells)
//     A = SCREEN_RAM[row * 22 + col]
//     CMP #$FD : BCS blocked
//
// Note the threshold is $FD, not $FE -- but nothing in the cartridge ever
// writes screen code $FD. `#$FD` appears exactly once in the whole ROM, in
// this comparison. So in practice only the two wall pieces are solid, and the
// author simply left a code spare below them.
//
// The threshold is kept at $FD rather than tightened to $FE because that is
// what the original tests, and a port that quietly narrows a comparison is a
// port that behaves differently the moment anything writes $FD.
#define SHAMUS_SOLID_FIRST 0xFD

// Is the cell containing pixel (x, y) free to move through?
//
// Returns non-zero for free, zero for blocked -- the same sense as sub_B408,
// which returns 1 and 0 respectively. Off-playfield counts as blocked.
int shamus_point_free(const shamus_vic_t *vic, int x, int y);

// --------------------------------------------------------------------------
// Text
// --------------------------------------------------------------------------

// Drawn as pixels through the XOR plotter, exactly as sub_B6AB does -- glyphs
// come from the VIC character ROM's lowercase/uppercase bank, so text erases
// like a sprite and costs no screen codes. See src/text.c.
// The **Shadow**: two glyphs 9 pixels apart, the second one row lower, 12 rows
// tall, with the glyph chosen by ((x + y) & 7) < 4 -- so it animates from
// position alone.
//
// sub_AD36 draws this, and it is reached from exactly two places: $A8DD, the
// Shadow row of the title legend, and $AA16, the figure that walks across the
// bottom of the title. Both are title-screen paths -- it is never called while
// the game is running, which is what rules it out as the player.
//
// The player's in-game sprite has NOT been identified. See docs/FIDELITY.md.
void shamus_draw_shadow(shamus_vic_t *vic, int x, int y, uint8_t colour);

// The player, sub_B196 -- found at last, and it is **directional**.
//
// sub_B1A6 picks the figure from the live joystick byte, not from a stored
// heading: right and left have their own, and up, down and standing still
// share a front-facing one. A second frame sits $0B bytes past each, selected
// by ($0C >> 1) & 1. Eleven rows.
//
// `facing` is one of SHAMUS_FACE_*, including SHAMUS_FACE_IDLE for "no
// direction pressed", which is *not* the same as facing front:
//
//     $B1B8  LDA $06 : AND #$08 : BEQ loc_B1DD   ; down -> $B799, falls into
//                                                ; loc_B1E5 and animates
//     $B1BE  $02/$03 = $B799                     ; nothing pressed
//     loc_B1C6  RTS                              ; <- returns *before* it
//
// so up and down animate the front figure and standing still does not. The
// port animated it always, which made the player jog on the spot.
#define SHAMUS_FACE_IDLE 3
void shamus_draw_player(shamus_vic_t *vic, int x, int y, unsigned frame,
                        int facing);
int shamus_player_facing(unsigned input);

// The death balloon, sub_A4BC's "OUCH!" -- see src/room.c. `x`, `y` are the
// player's; the offsets are applied inside.
void shamus_draw_ouch(shamus_vic_t *vic, int x, int y);

// One life icon: sub_AA33, glyph $B7BA, no animation. `LDA #$0A` into
// loc_B5CB is eleven rows, not ten -- see SHAMUS_ENEMY_ROWS.
#define SHAMUS_LIFE_ROWS 11
void shamus_draw_life(shamus_vic_t *vic, int x, int y);

// The Shadow as the Lair has it, sub_AF15: two eight-pixel columns side by
// side, 24 rows, no stagger and no animation. A far larger figure than the
// twelve-row icon shamus_draw_shadow puts beside its name on the title.
void shamus_draw_lair_shadow(shamus_vic_t *vic, int x, int y);

void shamus_draw_char(shamus_vic_t *vic, int x, int y, char ch);
void shamus_draw_text(shamus_vic_t *vic, int x, int y, const char *s);

// Wraps at the right edge onto the next 8-pixel row, as sub_A870 does.
void shamus_draw_text_wrapped(shamus_vic_t *vic, int x, int y, const char *s);

// Tint the cells a run of text occupies. Colour is per 8x16 cell.
void shamus_colour_run(shamus_vic_t *vic, int x, int y, int width_px,
                       uint8_t colour);
void shamus_draw_text_centred(shamus_vic_t *vic, int y, const char *s);
int shamus_text_width(const char *s);

// --------------------------------------------------------------------------
// The game
// --------------------------------------------------------------------------

// Input, as the game sees it. Deliberately not the Loopy's GAMEPAD_BTN_*
// values: src/ must not know what a gamepad is, and the host harness has no
// pad at all. platform/lp_main.c does the mapping.
#define SHAMUS_IN_UP     0x01
#define SHAMUS_IN_DOWN   0x02
#define SHAMUS_IN_LEFT   0x04
#define SHAMUS_IN_RIGHT  0x08
#define SHAMUS_IN_FIRE   0x10
/* Step through the whole map -- level one, level two, then the Lair -- and
 * back. A debug affordance, not the original's. */
#define SHAMUS_IN_NEXT   0x20
#define SHAMUS_IN_PREV   0x40
/* The title's difficulty key -- the original reads one key straight off the
 * VIA; the Loopy gives it the D button. */
#define SHAMUS_IN_SELECT 0x80

// How many of each kind a room gets, from sub_AFA3 by way of sub_B17A:
//
//     sub_B17A  JSR sub_B678 : AND #$07 : TAX
//     loc_B173  LDA $9D : BEQ rts : LDX #$06
//
// and then a `do { spawn slot X } while (--X >= 0)` loop, so the count is
// X + 1. Random 1-8 normally; a fixed 7 whenever $9D is still running.
//
// $9D is a forty-frame timer set on entering a room and counted down each
// frame -- and sub_AFA3 runs *before* it is reloaded, so what it reads is the
// leftover from the room just left. Leave a room within forty frames and the
// next one is filled to capacity. Shamus punishes running.
//
// The count can be 8, which is one more than the seven slots: `STA $1B,X` with
// X of 7 lands on $22, the first slot's y. That is a real overflow in the
// original and it is not reproduced -- an out-of-bounds write is not a
// behaviour, and here it would be undefined rather than merely odd.
#define SHAMUS_SPAWN_RUSH_SLOTS 7
#define SHAMUS_RUSH_FRAMES 0x28

// There is no game-over state. $AF7A and loc_A466 both jump straight back into
// the game -- to room 0 and to the title respectively -- so the original never
// sits in one, and a third value here only ever had nothing to do.
typedef enum {
	SHAMUS_STATE_TITLE = 0,
	SHAMUS_STATE_PLAY
} shamus_state_t;

// Everything the game is. About 4.6 KB, nearly all of it the VIC state, so it
// wants to be static rather than automatic -- the target's stack is 8 KB.
typedef struct {
	shamus_vic_t vic;

	shamus_enemy_t enemies[SHAMUS_ENEMY_KINDS][SHAMUS_POOL_SIZE];
	int enemy_count[SHAMUS_ENEMY_KINDS];

	// $9D, counted down each tic. Read by the *next* room's spawn.
	int rush;

	shamus_bullets_t player_shots;
	shamus_bullets_t enemy_shots;
	shamus_explosions_t booms;

	shamus_rng_t rng;

	int state;
	int room;

	// $2A, and not a setting. $B9EE derives it from the room number with
	// three LSRs, so the enemies get faster the deeper into the maze you
	// are -- rooms 0-7 at mask $0F, 8-15 at $07, and so on. The port used
	// to take a fixed difficulty from its caller.
	int difficulty;

	// $9C. 0 and 1 are the two ordinary levels, 2 is the Lair.
	int level;

	// $94-$96 and $97-$99, three bytes of BCD each, most significant
	// first. Held as plain integers because sub_B0BF's per-byte
	// leading-zero suppression prints exactly the decimal number anyway --
	// the only case that needs care is zero, which it prints as a single
	// "0" rather than as nothing.
	int score;
	int high;

	// $88, the keys carried and the keyholes opened. Cleared by loc_B96A,
	// so it survives a death but not a new game or a finished level.
	uint8_t items;

	// $89-$8C and $8D-$90: one flag per room that carries an Extra Life or
	// a Mystery. Non-zero once taken, and cleared alongside $88.
	uint8_t taken[SHAMUS_COLLECT_KINDS][SHAMUS_COLLECT_ROOMS];

	// What the last Mystery rolled, for the platform and the tests. -1
	// when none has been taken this room.
	int mystery_roll;

	// $9A, room $1B's gate: 0-7 is the row its gap sits on, $FF means it
	// has been shot and is gone. Held at 3 in every other room.
	int gate;

	// $86, cycled 0-3 on the title by sub_AA7E and shown by sub_AA60.
	//
	// Beginner/Novice/Advanced/Expert, and it is the **game speed** rather
	// than a label: sub_B183 runs every frame from $BA4C and spins
	// ($86 EOR 3) * 8 iterations, 220 times over. See
	// shamus_game_field(). Separate from `difficulty` above, which the room
	// number sets and which gates only how often enemies step.
	int selected;

	// The Shadow in the Lair, $A2/$A3, and the count of player shots that
	// have landed in it, $A0 (`hits` below).
	int shadow_x, shadow_y;
	int shadow_live;

	// And the one that roams ordinary rooms, $69/$6A. The two are mutually
	// exclusive -- $BA20 runs one or the other on the level, never both.
	//
	//   roam_wait   $6B, 256-frame intervals since entering the room
	//   roam_stun   $6C, frames left of a shot's effect
	int roam_x, roam_y;
	int roam_live;
	int roam_wait;
	int roam_stun;

	int player_x, player_y;
	int last_dir;
	int hits;

	// XOR drawing means an erase must undo exactly what the last draw did,
	// so what was actually drawn is recorded rather than recomputed. See
	// src/game.c.
	int player_drawn;

	unsigned frames;
	// Which of the three figures is showing, SHAMUS_FACE_*.
	int player_facing;

	// $1A: the direction the stick was last seen pointing while fire was
	// held. Not "the direction the last shot went" -- it also latches the
	// no-direction case, which is what re-arms it. See the firing block in
	// src/game.c.
	int fire_latch;
	int lives;
	int dying;         /* tics left of sub_A4BC's death animation */
	int fanfare;       /* tics left of sub_A760's level-complete bonus */
	int title_walk;    /* $0A on the title: the walking player x */
	int select_held;   /* $85, sub_AA7E's debounce for the difficulty key */
	int selected_at_start; /* what `selected` was when play began; the
	                        * title restores it, a deliberate deviation --
	                        * see enter_title */
	unsigned tic_acc;  /* the speed accumulator; see shamus_game_field */
	unsigned pause_acc; /* pause debt elapsed time pays before buying tics */
	unsigned sfx;      /* SHAMUS_SFX_* raised this frame */
} shamus_game_t;

// Sound events raised by the last update, as SHAMUS_SFX_* bits. The core does
// not make noise itself -- it cannot, src/ has no hardware -- so the platform
// reads this and drives the synth. Cleared at the start of every update.
#define SHAMUS_SFX_SHOT 0x01   /* $9E, loc_B267 */
#define SHAMUS_SFX_BOOM 0x02   /* $9B, sub_AC3C */
#define SHAMUS_SFX_PICKUP 0x04 /* $A1, $B48A and $B502 */
#define SHAMUS_SFX_DEATH 0x08  /* sub_A4BC's noise burst and rising sweep */
#define SHAMUS_SFX_FANFARE 0x10 /* sub_A760's three-oscillator sweep */

// `selected` is the title's difficulty index, $86 -- 0 Beginner through 3
// Expert. The enemies' own speed is not this; it comes from the room number.
void shamus_game_init(shamus_game_t *g, int selected);

// Advance one game tic. `entropy` is the platform's stand-in for the hardware
// registers sub_B678 read; see the note on shamus_rand above.
void shamus_game_update(shamus_game_t *g, unsigned input, uint8_t entropy);

// Advance by elapsed *time*, which is what the original's pace really is.
//
// The game loop is not locked to the raster. It free-runs and paces itself
// with a busy-wait, sub_B183, called last thing every pass from $BA4C, plus
// however long that pass's real work took -- so its rate is a cycle budget,
// not a frequency, and it genuinely varies with how much is alive. The port
// charges each tic the measured cost of the original's pass and lets real
// time buy tics at NTSC speed; the tables and fitted constants live in
// src/game.c above shamus_game_field.
//
// The title loop is different: it *does* wait on the raster, and its pass
// quantizes to a per-setting whole number of fields (shamus_title_fields).
//
// An earlier version of this counted *loop iterations* and assumed one per
// field; the version after that used a tics-per-second table read off the
// title theme's note spacing, which mistook the title loop's rate for the
// game's and ran Beginner better than twice too fast. Both are why every
// number in the current mechanism is measured from the cartridge running in
// VICE (tools/vice_ticrate.py) rather than derived.
//
// `elapsed_ms` is real time since the last call. Returns the number of tics
// run, which the caller needs to know: input read on a call that ran none has
// not been consumed. `sfx` after a call carries the events of every tic the
// call ran.
int shamus_game_field(shamus_game_t *g, unsigned input, uint8_t entropy,
                      unsigned elapsed_ms);

// sub_B183's exact busy-wait cost by setting, Beginner to Expert, and the
// title loop's fields-per-pass. Measured; see src/game.c.
extern const uint16_t shamus_delay_cycles[4];
extern const uint8_t shamus_title_fields[4];

// No more than this many tics are run for one elapsed period, so a long stall
// cannot pile up work the target has no budget for. Worst case wants ~20
// tics/s against fields that can stretch past 60 ms on hardware, so two was
// at the edge; four leaves the cap for genuine stalls only.
#define SHAMUS_MAX_TICS_PER_FIELD 4

// How many tics sub_A4BC's death animation runs -- one strobe toggle per
// field, priced in src/game.c so the total is the measured 905k cycles.
#define SHAMUS_DEATH_TICS 53

// And sub_A760's level fanfare: the 1280-point bonus counted up in this many
// steps, priced in src/game.c to its measured 3.24 seconds.
#define SHAMUS_FANFARE_STEPS 128

// --------------------------------------------------------------------------
// Composition
// --------------------------------------------------------------------------

// Resolve the VIC state into 8bpp pixels: one byte per pixel holding a
// palette index, 0 for background.
//
// This is the whole of the VIC's video path in one line -- a pixel's bits come
// from chargen[screen[cell] * 16 + (y & 15)] -- which works out identically
// for framebuffer cells and shared wall glyphs, because a framebuffer cell's
// code is exactly its own storage offset.
//
// `out` is `stride` bytes per row and at least SHAMUS_H rows.
void shamus_compose(const shamus_vic_t *vic, uint8_t *out, int stride);

// Compose only the cells marked dirty since the last call, into a surface
// that persists between calls, and clear the marks. Returns a bitmask of the
// 16-pixel cell rows touched (bit r = row r), which is what a banded blit
// wants to know. all_dirty falls back to a full compose and returns all
// eleven bits.
//
// shamus_compose above stays: it is the from-scratch reference the golden
// tests and the room comparisons render with, and the equivalence of the two
// is itself pinned by `shamushost dirty`.
unsigned shamus_compose_dirty(shamus_vic_t *vic, uint8_t *out, int stride);

#endif
