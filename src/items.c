//
// Shamus for the Casio Loopy
//
// Keys, keyholes and the doors they open -- the port of loc_A528, sub_A32C and
// the $88-driven half of loc_A1AC.
//
// This is the game's objective, and it is smaller than it looks: one byte of
// state, six sites, and a wall that stops being drawn. Everything else Shamus
// does -- the maze, the enemies, the Shadow -- is in service of getting to six
// rectangles in the right order.
//
// It is also collected by *standing*, not by pressing anything. There is no
// pickup button and no contact test against an object: loc_A528 runs at the end
// of a frame that did not change room, and asks whether the player's own
// coordinates fall inside a rectangle. Walking over the spot is the whole
// interaction.
//

#include "shamus.h"
#include "shamus_rooms.h"

// shamus.h has to stand alone, so it carries its own copy of this. If the
// cartridge ever says otherwise, fail here rather than silently indexing off
// the end of one of the two tables.
typedef char shamus_collect_rooms_agree[
    (SHAMUS_COLLECT_ROOMS == SHAMUS_COLLECT_ROOMS_GEN) ? 1 : -1];

// The two rectangles, from $A528-$A560. They share a y range and differ only
// in x: the keys sit in the left one, the keyholes in the right.
//
// The room is checked *after* the rectangle, which is why the same two
// rectangles serve all six sites -- every key and every keyhole is at one of
// two positions, in six different rooms.
static int inside(int x, int y, int x0, int x1)
{
	return y >= SHAMUS_KEY_RECT_Y0 && y < SHAMUS_KEY_RECT_Y1 &&
	       x >= x0 && x < x1;
}

int shamus_key_site_at(int room, int x, int y)
{
	int i;

	if (inside(x, y, SHAMUS_KEY_RECT_X0, SHAMUS_KEY_RECT_X1)) {
		for (i = 0; i < SHAMUS_KEYS; ++i) {
			if (shamus_key_sites[i].room == room)
				return i;
		}
		return -1;
	}

	if (inside(x, y, SHAMUS_HOLE_RECT_X0, SHAMUS_HOLE_RECT_X1)) {
		for (i = SHAMUS_KEYS; i < SHAMUS_KEY_SITES; ++i) {
			if (shamus_key_sites[i].room == room)
				return i;
		}
	}
	return -1;
}

// loc_A565 and friends. A key sets its bit outright; a keyhole tests two bits
// in one go -- `LDA $88 : AND #$88 : CMP #$80` is "carrying key A, and keyhole
// A not yet opened" -- before setting its own.
//
// Returns non-zero if `items` changed, which is the caller's cue to repaint:
// the original jumps to loc_B945 on exactly this condition.
int shamus_take_item(int room, int x, int y, uint8_t *items)
{
	int site = shamus_key_site_at(room, x, y);
	const shamus_key_site_t *s;

	if (site < 0)
		return 0;

	s = &shamus_key_sites[site];
	if (*items & s->bit)
		return 0;                       /* already have it */
	if (s->requires && !(*items & s->requires))
		return 0;                       /* no key for this hole */

	*items |= s->bit;
	return 1;
}

// sub_A32C, and the only thing any of this changes about the maze.
//
// While a keyhole's bit is clear, its room is painted with an extra four-cell
// vertical wall at screen offset $57 -- `LDA #$57 : JMP sub_A0E6`, the same
// primitive every ordinary wall segment goes through. Open the keyhole and the
// call is skipped, so the wall simply is not there.
//
// Walls kill in this game. That wall is a locked door in the only sense the
// game has one.
void shamus_paint_doors(shamus_vic_t *vic, int room, uint8_t items,
                        uint8_t colour)
{
	int i;

	for (i = SHAMUS_KEYS; i < SHAMUS_KEY_SITES; ++i) {
		if (shamus_key_sites[i].room != room)
			continue;
		if (items & shamus_key_sites[i].bit)
			return;                 /* opened; no wall */
		shamus_draw_wall_run(vic, SHAMUS_LOCKED_DOOR_OFFSET, 1,
		                     colour);
		return;
	}
}

// loc_A273, loc_A31B, $A281 and $A2B5 -- everything $88 puts on screen.
//
// Two things at once, and they are easy to conflate: an item still lying in
// its room is drawn where it lies, and an item the player has is drawn in a
// column down the right-hand side. A key you have picked up therefore vanishes
// from the floor and appears in the margin.
//
// Each in-room sprite also writes exactly one cell of colour RAM ($9662 for a
// key, $9669 for a keyhole), which are the cells those pixel positions fall
// in -- so the three keys are red, white and blue rather than all one colour.
void shamus_draw_items(shamus_vic_t *vic, int room, uint8_t items)
{
	int i;

	for (i = 0; i < SHAMUS_KEY_SITES; ++i) {
		const shamus_key_site_t *s = &shamus_key_sites[i];
		int key = (i < SHAMUS_KEYS);
		int x = key ? SHAMUS_KEY_DRAW_X : SHAMUS_HOLE_DRAW_X;
		int y = key ? SHAMUS_KEY_DRAW_Y : SHAMUS_HOLE_DRAW_Y;
		int glyph = key ? SHAMUS_ICON_KEY : SHAMUS_ICON_KEYHOLE;

		// Still where it started, if it has not been taken.
		if (s->room == room && !(items & s->bit)) {
			shamus_xor_sprite(vic, x, y, shamus_icons[glyph][0],
			                  shamus_icon_rows[glyph]);
			shamus_colour_run(vic, x, y, 1, s->colour);
		}

		// And in the margin, if it has.
		if (items & s->bit) {
			int hx = key ? SHAMUS_KEY_HELD_X : SHAMUS_HOLE_OPEN_X;

			shamus_xor_sprite(vic, hx, s->held_y,
			                  shamus_icons[glyph][0],
			                  shamus_icon_rows[glyph]);
		}
	}

	// loc_A229. The two margin columns are tinted per row, in the same
	// red / white / blue the keys themselves use, by writing six cells of
	// colour RAM directly. Unconditional -- the colour is laid down whether
	// or not anything is drawn in the cell.
	for (i = 0; i < SHAMUS_INVENTORY_CELLS; ++i) {
		vic->colour[shamus_inventory_cells[i]] =
		    shamus_inventory_colours[i];
		shamus_mark_cell(vic, shamus_inventory_cells[i]);
	}
}

// --------------------------------------------------------------------------
// Extra Life and Mystery
// --------------------------------------------------------------------------

// The other two collectables, and they are a different mechanism from the
// keys in three ways: a byte of state each rather than a bit, one fixed
// position per *set* rather than per room, and they are taken by walking into
// them (sub_B540, the proximity test every enemy uses) rather than by standing
// inside a rectangle.
//
// Which set a room carries is a plain lookup; -1 for the rooms that carry
// neither, which is most of them.
int shamus_collectable_at(int room, int kind)
{
	const uint8_t *rooms = (kind == SHAMUS_COLLECT_EXTRA)
	                     ? shamus_extra_rooms : shamus_mystery_rooms;
	int i;

	for (i = 0; i < SHAMUS_COLLECT_ROOMS; ++i) {
		if (rooms[i] == room)
			return i;
	}
	return -1;
}

void shamus_collectable_pos(int kind, int *out_x, int *out_y)
{
	if (kind == SHAMUS_COLLECT_EXTRA) {
		*out_x = SHAMUS_EXTRA_X;
		*out_y = SHAMUS_EXTRA_Y;
	} else {
		*out_x = SHAMUS_MYSTERY_X;
		*out_y = SHAMUS_MYSTERY_Y;
	}
}

// --------------------------------------------------------------------------
// Room $1B's gate
// --------------------------------------------------------------------------

// loc_A5C8, and the only piece of furniture any room has to itself.
//
// Two vertical bars are written *straight into screen RAM* rather than
// XOR-drawn -- the same $FE the room's own walls use, plus colour 7 -- so they
// need no erase and are simply laid down again every frame. Then one cell of
// each is cleared, making a gap that slides down as `pos` cycles 0-7.
//
// The stride is the thing worth reading twice. Stepping a screen-RAM index by
// 11 through a 22-cell row alternates between two columns and drops a row
// every second step, so the sixteen writes land on columns 5 and 16 of rows
// 1-8. The gap is `$26 + $16 * pos`, which is column 16 of row 1 + pos, and
// `$01F5,Y` reaches the same cell eleven back -- column 5 of the same row. Both
// bars open on the same row at the same time.
//
// Confirmed against live screen RAM from the original rather than from
// pixels: with $9A = 3, columns 5 and 16 hold $FE on rows 1-8 except row 4,
// which holds 0 in both.
void shamus_gate_paint(shamus_vic_t *vic, int pos)
{
	int cell, gap;

	for (cell = SHAMUS_GATE_FIRST; cell < SHAMUS_GATE_LIMIT;
	     cell += SHAMUS_GATE_STEP) {
		vic->screen[cell] = SHAMUS_VERT_CHAR;
		vic->colour[cell] = SHAMUS_GATE_COLOUR;
		shamus_mark_cell(vic, cell);
	}

	if (pos < 0 || pos >= SHAMUS_GATE_POSITIONS)
		return;

	gap = SHAMUS_GATE_GAP_BASE + SHAMUS_GATE_GAP_STEP * pos;
	vic->screen[gap] = 0;
	vic->screen[gap - SHAMUS_GATE_GAP_BACK] = 0;
	shamus_mark_cell(vic, gap);
	shamus_mark_cell(vic, gap - SHAMUS_GATE_GAP_BACK);
}

void shamus_draw_collectable(shamus_vic_t *vic, int kind, unsigned frame)
{
	int glyph = (kind == SHAMUS_COLLECT_EXTRA) ? SHAMUS_ICON_EXTRA
	                                           : SHAMUS_ICON_MYSTERY;
	int x, y;

	shamus_collectable_pos(kind, &x, &y);

	// loc_AEA8 and loc_AEC4 both pick their frame with ($0C >> 1) & 1.
	shamus_xor_sprite(vic, x, y, shamus_icons[glyph][(frame >> 1) & 1],
	                  shamus_icon_rows[glyph]);
}
