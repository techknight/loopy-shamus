//
// Shamus for the Casio Loopy
//
// Room painting: the port of $A086.
//
// Rooms are stored, four bytes each. Each byte is walked bit by bit against
// the mask table, and where a bit is set the paired offset table gives a
// screen-RAM position for a four-cell wall. Vertical walls step down by a
// row (sub_A0E6, ADC #$16); horizontal walls step right by a cell
// (sub_A109, INX). See docs/ROOMS.md.
//

#include "shamus.h"
#include "shamus_rooms.h"

// The four record bytes do not pair with the offset tables in order -- byte 0
// goes with $A059 and byte 1 with $A051. Getting that backwards produces rooms
// that look plausible and are wrong, so the pairing is spelled out here rather
// than implied by array order.
typedef struct {
	const uint8_t *offsets;
	uint8_t count;
	uint8_t vertical;
} seg_set_t;

static const seg_set_t seg_sets[SHAMUS_ROOM_BYTES] = {
	{ shamus_seg_A059, sizeof shamus_seg_A059, 1 },  // record byte 0
	{ shamus_seg_A051, sizeof shamus_seg_A051, 1 },  // record byte 1
	{ shamus_seg_A067, sizeof shamus_seg_A067, 0 },  // record byte 2
	{ shamus_seg_A05F, sizeof shamus_seg_A05F, 0 },  // record byte 3
};

// $A059 holds six entries and $A05F begins immediately after it, so
// `LDA $A059,Y` with Y of 6 or 7 reads on into the next table. That is what
// the hardware does and what the rooms look like, so the offsets are treated
// as one flat run rather than four bounded arrays. Reading only within each
// table's nominal length would drop ten wall segments across the 42 rooms.
static uint8_t segment_offset(const seg_set_t *set, int index)
{
	return set->offsets[index];
}

void shamus_install_walls(shamus_vic_t *vic)
{
	int i;

	// loc_B99A: copy the two wall glyphs into the shared end of the
	// character generator. Walls are screen codes, so without this they
	// are painted but invisible.
	for (i = 0; i < SHAMUS_WALL_GLYPH_BYTES; ++i) {
		vic->chargen[SHAMUS_VERT_CHAR * SHAMUS_CELL_BYTES + i] =
		    shamus_wall_vert[i];
		vic->chargen[SHAMUS_HORZ_CHAR * SHAMUS_CELL_BYTES + i] =
		    shamus_wall_horz[i];
	}
}

void shamus_animate_walls(shamus_vic_t *vic)
{
	uint8_t *vert = &vic->chargen[SHAMUS_VERT_CHAR * SHAMUS_CELL_BYTES];
	uint8_t *horz = &vic->chargen[SHAMUS_HORZ_CHAR * SHAMUS_CELL_BYTES];
	uint8_t carry;
	int i;

	// sub_A02D. The horizontal glyph has every byte rotated right, so its
	// chevrons crawl sideways; the vertical glyph is rolled up one byte
	// with wraparound, so its pattern climbs.
	//
	// This is not an effect layered over the walls -- it *is* the walls,
	// rewritten each frame. Two cells of character data animate every wall
	// on screen at once, which is how an 8 KB cartridge affords it.
	for (i = 0; i < SHAMUS_WALL_GLYPH_BYTES; ++i) {
		uint8_t v = horz[i];

		horz[i] = (uint8_t) ((v >> 1) | ((v & 1) ? 0x80 : 0));
	}

	carry = vert[0];
	for (i = 0; i < SHAMUS_WALL_GLYPH_BYTES - 1; ++i)
		vert[i] = vert[i + 1];
	vert[SHAMUS_WALL_GLYPH_BYTES - 1] = carry;

	// Two glyphs changed, but every cell showing them changed with them --
	// that is the trick's whole economy, and the dirty map has to pay it.
	//
	// Row by row with a walking bit, not shamus_mark_cell: that divides the
	// cell index by 22, twice, and on the SH-1 a divide is a subroutine --
	// 242 cells of it every tic.
	{
		const uint8_t *s = vic->screen;
		int row, col;

		for (row = 0; row < SHAMUS_ROWS; ++row) {
			uint32_t mark = 0, bit = 1;

			for (col = 0; col < SHAMUS_COLS; ++col, ++s, bit <<= 1)
				if (*s == SHAMUS_VERT_CHAR || *s == SHAMUS_HORZ_CHAR)
					mark |= bit;
			vic->dirty[row] |= mark;
		}
	}
}

// A wall segment. Vertical is four cells stepping down a row; horizontal is
// **five** stepping across one -- with four exceptions.
//
// sub_A0E6 is four literal JSRs and there is nothing more to it. sub_A109
// writes four cells and then checks where the fourth landed:
//
//     TXA : CMP #$45 : BEQ .done   ; row 3, col 3
//           CMP #$87 : BEQ .done    ; row 6, col 3
//           CMP #$57 : BEQ .done    ; row 3, col 21
//           CMP #$99 : BEQ .done    ; row 6, col 21
//     INX : STA $0200,X             ; otherwise a fifth
//
// Those four offsets are the ends of the middle band's side openings, where a
// fifth cell would seal a doorway.
//
// The port drew four cells for both orientations, which left a one-cell hole in
// the middle of every horizontal wall in every room. It went unnoticed for a
// long time: a single gap in a fifteen-cell run reads as part of the chevron
// pattern, and every screenshot comparison had been of shape rather than of
// cells. Diffing the port's screen RAM against a dump of the original's is
// what found it.
void shamus_draw_wall_run(shamus_vic_t *vic, int pos, int vertical,
                          uint8_t colour)
{
	int step = vertical ? SHAMUS_COLS : 1;
	uint8_t code = vertical ? SHAMUS_VERT_CHAR : SHAMUS_HORZ_CHAR;
	int len = SHAMUS_WALL_LEN;
	int i;

	if (!vertical) {
		int last = pos + SHAMUS_WALL_LEN - 1;

		len = SHAMUS_HORZ_WALL_LEN;
		for (i = 0; i < SHAMUS_HORZ_SHORT_ENDS; ++i) {
			if (shamus_horz_short_end[i] == last) {
				len = SHAMUS_WALL_LEN;
				break;
			}
		}
	}

	for (i = 0; i < len; ++i, pos += step) {
		if (pos < 0 || pos >= SHAMUS_CELLS)
			continue;
		vic->screen[pos] = code;
		vic->colour[pos] = colour;
		shamus_mark_cell(vic, pos);
	}
}

int shamus_spawn_point(int room, shamus_rng_t *rng, uint8_t entropy,
                       int *out_x, int *out_y)
{
	int tries;

	// $B004. A zone is drawn at random and retried until it is one the
	// room permits, then two more randoms offset from the zone's base.
	//
	// The original loops until it succeeds, which is safe there because
	// every room's mask has at least one bit set. Here the loop is bounded
	// anyway: a mask of zero -- from a bad extraction, or a room index out
	// of range -- would otherwise hang the console, and there is no reason
	// to trust data that far.
	//
	// The bound is the record count rather than the map's room count: the
	// Lair is record $21, and $B004 reads $B91D,X with whatever $59 holds,
	// which there is $21.
	if (room < 0 || room >= SHAMUS_ROOM_RECORDS)
		return 0;

	for (tries = 0; tries < 64; ++tries) {
		int zone = shamus_rand(rng, entropy, (uint8_t) tries, 0) & 0x07;

		if (!(shamus_spawn_mask[room] & (0x80 >> zone)))
			continue;

		*out_x = shamus_spawn_x[zone] + (shamus_rand(rng, entropy, 0, 0) & 0x0F);
		*out_y = shamus_spawn_y[zone] + (shamus_rand(rng, entropy, 0, 0) & 0x0F);
		return 1;
	}
	return 0;
}

// The Shadow, from sub_AD36. Two glyphs rather than one, 12 rows rather than
// 8, and the glyph is picked by position rather than by a frame counter --
// which is why moving animates it and standing still does not.
void shamus_draw_shadow(shamus_vic_t *vic, int x, int y, uint8_t colour)
{
	const uint8_t *g = shamus_shadow[(((x + y) & 7) < 4) ? 1 : 0];
	int i;

	for (i = 0; i < SHAMUS_SHADOW_ROWS; ++i)
		shamus_xor_span(vic, x, y + i, g[i]);
	(void) colour;
}

// The player, sub_B196 -- and this is the routine the port spent its whole
// life looking for.
//
// It is directional, and the facing comes from the *live joystick byte* rather
// than from a stored heading (sub_B1A6, active-low):
//
//     $06 & $80 clear -> $B7AF   right
//     $06 & $10 clear -> $B7C5   left
//     $06 & $04 clear -> $B799   up
//     $06 & $08 clear -> $B799   down
//     nothing         -> $B799   idle
//
// So left and right have their own figures and up, down and standing still all
// share one front-facing one. loc_B1E5 then adds $0B to the pointer when
// ($0C >> 1) & 1 is set, which is the second frame of the walk.
//
// The tests are in that order and each falls through to the next, so a
// diagonal takes the horizontal figure -- right beats left beats up beats
// down.
void shamus_draw_player(shamus_vic_t *vic, int x, int y, unsigned frame,
                        int facing)
{
	const uint8_t *g;
	int i;

	// Standing still is drawn as the front figure's *first* frame and
	// nothing else: sub_B1A6 falls out at loc_B1C6 with no direction
	// pressed, before loc_B1E5 can add $0B for the second frame. Up and
	// down use the same glyph and do animate, which is why this is a
	// separate facing rather than a flag on the front one.
	if (facing == SHAMUS_FACE_IDLE)
		g = shamus_player[SHAMUS_FACE_FRONT][0];
	else if (facing < 0 || facing >= SHAMUS_PLAYER_FACINGS)
		g = shamus_player[SHAMUS_FACE_FRONT][(frame >> 1) & 1];
	else
		g = shamus_player[facing][(frame >> 1) & 1];
	for (i = 0; i < SHAMUS_PLAYER_ROWS; ++i)
		shamus_xor_span(vic, x, y + i, g[i]);
}

// Which of the three figures a direction shows, in sub_B1A6's own order.
int shamus_player_facing(unsigned input)
{
	if (input & SHAMUS_IN_RIGHT)
		return SHAMUS_FACE_RIGHT;
	if (input & SHAMUS_IN_LEFT)
		return SHAMUS_FACE_LEFT;
	if (input & (SHAMUS_IN_UP | SHAMUS_IN_DOWN))
		return SHAMUS_FACE_FRONT;
	return SHAMUS_FACE_IDLE;
}

// One life icon, sub_AA33.
//
// Worth being precise about what this is, because it was recorded here for a
// long time as the player's own draw. sub_AA33 sets the source pointer to
// $B7BA, asks loc_B5CB for eleven rows (`LDA #$0A`, and the plotter draws
// A + 1), and returns -- no facing, no counter.
//
// $B7BA is the player's right-facing second frame, which is exactly what the
// lives display shows: a row of little figures facing right. sub_AA0E also
// *falls into* sub_AA33 to draw the title's walking figure's second frame, so
// this label has two jobs and only one of them is a JSR target.
void shamus_draw_life(shamus_vic_t *vic, int x, int y)
{
	int i;

	for (i = 0; i < SHAMUS_LIFE_ROWS; ++i)
		shamus_xor_span(vic, x, y + i,
		                shamus_player[SHAMUS_FACE_RIGHT][1][i]);
}

// The Shadow in the Lair, sub_AF15.
//
// Two glyphs drawn 8 pixels apart with no vertical offset and 24 rows each
// (`LDA #$17`, and loc_B5CB draws A + 1), so 16 by 24 -- much the largest
// sprite in the game. There is no frame table and no counter: the same shape
// every frame, only the position moves.
//
// Both glyph addresses sit off the eight-byte grid tools/extract_gfx.py walks,
// which is why the block scanner never found them.
void shamus_draw_lair_shadow(shamus_vic_t *vic, int x, int y)
{
	int i;

	for (i = 0; i < SHAMUS_LAIR_SHADOW_ROWS; ++i) {
		shamus_xor_span(vic, x, y + i, shamus_lair_shadow[0][i]);
		shamus_xor_span(vic, x + SHAMUS_LAIR_SHADOW_DX, y + i,
		                shamus_lair_shadow[1][i]);
	}
}

// The death balloon, sub_A4BC: "OUCH!" in a speech bubble, three glyphs of
// twelve rows side by side starting one cell right of the corpse and five
// pixels up. The caller skips it when the player is at x >= $90 -- the
// original's CMP #$90 : BCS, where three more columns would run off the
// playfield. XOR-drawn like everything else; the room repaint on respawn is
// what removes it, as sub_A6AA's chargen rebuild did.
void shamus_draw_ouch(shamus_vic_t *vic, int x, int y)
{
	int i, col;

	for (col = 0; col < 3; ++col)
		for (i = 0; i < SHAMUS_OUCH_ROWS; ++i)
			shamus_xor_span(vic,
			                x + SHAMUS_OUCH_DX * (col + 1),
			                y + SHAMUS_OUCH_DY + i,
			                shamus_ouch[col][i]);
}

// sub_A07E. In the Lair the room number is not consulted: the painter
// overwrites $59 with $21 and draws that record, so the whole level is one
// room and every exit leads back into it.
int shamus_room_record(int level, int room)
{
	if (level >= SHAMUS_LEVEL_LAIR)
		return SHAMUS_LAIR_ROOM;
	return room;
}

// Where a death puts the player back, from the comparison ladder at
// $A471-$A49D. Three outcomes, and the room decides which:
//
//   most rooms          (10, $42)   -- the same place a new life starts
//   6 C 12 19 1B 1E     ($A2, $42)  -- the right-hand edge
//   B 10 11 14 18       ($54, 6)    -- the top, mid-width
//
// There is no pattern in those room numbers beyond the maze's own shape: they
// are the rooms whose default spawn would drop the player onto a wall, and
// walls kill. Transcribed rather than derived, because the derivation is the
// level design.
void shamus_respawn_point(int room, int *out_x, int *out_y)
{
	switch (room) {
	case 0x06: case 0x0C: case 0x12: case 0x19: case 0x1B: case 0x1E:
		*out_x = 0xA2;              /* loc_A4AA */
		*out_y = SHAMUS_START_Y;
		return;
	case 0x0B: case 0x10: case 0x11: case 0x14: case 0x18:
		*out_x = 0x54;              /* loc_A4B1 */
		*out_y = 0x06;
		return;
	default:
		*out_x = SHAMUS_START_X;    /* $A49F, falling into loc_A4A3 */
		*out_y = SHAMUS_START_Y;
		return;
	}
}

void shamus_room_paint(shamus_vic_t *vic, int room,
                       uint8_t horz_colour, uint8_t vert_colour)
{
	int byte_index;

	/* Records, not map rooms -- shamus_room_record may hand us the Lair. */
	if (room < 0 || room >= SHAMUS_ROOM_RECORDS)
		return;

	for (byte_index = 0; byte_index < SHAMUS_ROOM_BYTES; ++byte_index) {
		const seg_set_t *set = &seg_sets[byte_index];
		uint8_t value = shamus_rooms[room][byte_index];
		int bit;

		for (bit = 0; bit < 8; ++bit) {
			// The mask table at $A06F is 80 40 20 10 08 04 02 01,
			// i.e. plain MSB-first.
			if (!(value & (0x80 >> bit)))
				continue;
			shamus_draw_wall_run(vic, segment_offset(set, bit),
			                     set->vertical,
			                     set->vertical ? vert_colour
			                                   : horz_colour);
		}
	}
}
