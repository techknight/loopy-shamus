//
// Shamus for the Casio Loopy
//
// Text, drawn as pixels.
//
// The original does not put letters on screen as shared character codes. It
// draws them through the same XOR plotter everything else uses: sub_B6AB takes
// a character code, sub_B691 turns it into a source pointer of
// `code * 8 + $8800` -- the VIC's own character ROM, lowercase/uppercase bank
// -- and loc_B5CB plots eight rows from it.
//
// So text lands in the framebuffer, is erased the same way as a sprite, and
// costs nothing in screen codes. See docs/EXTRACTION.md for how the mixed-case
// encoding was established.
//

#include "shamus.h"
#include "shamus_font.h"

// ASCII to the character ROM's own indices, which is the inverse of the
// decoding in tools/vicrom.py: lowercase sits at $01-$1A and uppercase at its
// ASCII position. Anything unrecognised becomes a space, so a stray character
// leaves a gap rather than a random glyph.
static uint8_t code_for(char ch)
{
	if (ch >= 'a' && ch <= 'z')
		return (uint8_t) (ch - 'a' + 1);
	if (ch >= 'A' && ch <= 'Z')
		return (uint8_t) ch;
	if (ch >= 0x20 && ch <= 0x3F)
		return (uint8_t) ch;
	return 0x20;
}

void shamus_draw_char(shamus_vic_t *vic, int x, int y, char ch)
{
	uint8_t code = code_for(ch) & 0x7F;

	shamus_xor_sprite(vic, x, y, shamus_font[code], SHAMUS_FONT_ROWS);
}

// Colour is per 8x16 cell, so tinting a run of text means writing colour RAM
// for every cell it touches -- glyphs themselves carry no colour.
void shamus_colour_run(shamus_vic_t *vic, int x, int y, int width_px,
                       uint8_t colour)
{
	int row = y >> 4;
	int px;

	if (row < 0 || row >= SHAMUS_ROWS)
		return;
	for (px = x; px < x + width_px; px += SHAMUS_CELL_W) {
		int col = px >> 3;

		if (col >= 0 && col < SHAMUS_COLS) {
			vic->colour[row * SHAMUS_COLS + col] = colour;
			shamus_mark_cell(vic, row * SHAMUS_COLS + col);
		}
	}
}

void shamus_draw_text(shamus_vic_t *vic, int x, int y, const char *s)
{
	for (; *s; ++s, x += SHAMUS_CELL_W)
		shamus_draw_char(vic, x, y, *s);
}

// sub_A870: a character advances $08 by 8; at 176 it wraps to 0 and $09
// advances by 8 as well. Both steps are 8 pixels, which is what packs two text
// rows into every 16-pixel cell -- the original's text is twice as dense as a
// naive one-glyph-per-cell layout would give.
void shamus_draw_text_wrapped(shamus_vic_t *vic, int x, int y, const char *s)
{
	for (; *s; ++s) {
		shamus_draw_char(vic, x, y, *s);
		x += SHAMUS_CELL_W;
		if (x >= SHAMUS_W) {
			x = 0;
			y += SHAMUS_FONT_ROWS;   /* 8, not 16 */
		}
	}
}

int shamus_text_width(const char *s)
{
	int n = 0;

	while (*s++)
		++n;
	return n * SHAMUS_CELL_W;
}

void shamus_draw_text_centred(shamus_vic_t *vic, int y, const char *s)
{
	shamus_draw_text(vic, (SHAMUS_W - shamus_text_width(s)) / 2, y, s);
}
