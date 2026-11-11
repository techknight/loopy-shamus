//
// Shamus for the Casio Loopy
//
// The VIC framebuffer model: reset, the XOR plotter, and composition.
// Hardware-free -- see src/shamus.h.
//

#include <string.h>
#include <stdint.h>

#include "shamus.h"

void shamus_vic_reset(shamus_vic_t *vic, uint8_t colour)
{
	int col, row;

	// $B5B1-$B5CA clears the whole 4 KB, not just the 3872 bytes the
	// framebuffer occupies. The tail is where the shared glyphs live.
	memset(vic->chargen, 0, sizeof vic->chargen);

	for (row = 0; row < SHAMUS_ROWS; ++row) {
		for (col = 0; col < SHAMUS_COLS; ++col) {
			int cell = row * SHAMUS_COLS + col;

			// Column-major numbering: every cell gets its own
			// character, which is what turns the character
			// generator into a framebuffer.
			vic->screen[cell] = shamus_cell_code(col, row);
			vic->colour[cell] = colour;
		}
	}

	// A reset invalidates everything; per-cell precision buys nothing on
	// a room entry that repaints the whole screen anyway.
	vic->all_dirty = 1;
}

SHAMUS_HOT
void shamus_xor_span(shamus_vic_t *vic, int x, int y, uint8_t bits)
{
	int col, shift, addr;

	if (y < 0 || y >= SHAMUS_H)
		return;

	col = x >> 3;
	shift = x & 7;

	// Within a column the 11 cells are contiguous and a pixel row indexes
	// them directly, so the address is col * 176 + y. That is sub_B6B3.
	addr = col * SHAMUS_COL_BYTES + y;

	if (col >= 0 && col < SHAMUS_COLS) {
		vic->chargen[addr] ^= (uint8_t) (bits >> shift);
		vic->dirty[y >> 4] |= 1u << col;
	}

	// The bits that fall off the right of this cell land in the next
	// column at the same pixel row -- the original's ADC #$B0.
	//
	// Guarded on shift: an unshifted span has no carry, and `bits << 8`
	// would be undefined for the promoted value anyway.
	if (shift != 0 && col + 1 >= 0 && col + 1 < SHAMUS_COLS) {
		vic->chargen[addr + SHAMUS_COL_BYTES] ^=
		    (uint8_t) (bits << (8 - shift));
		vic->dirty[y >> 4] |= 1u << (col + 1);
	}
}

SHAMUS_HOT
void shamus_xor_sprite(shamus_vic_t *vic, int x, int y,
                       const uint8_t *rows, int height)
{
	// shamus_xor_span for each row, with everything that depends only on x
	// worked out once. On the SH-1 a shift by a variable amount is a call
	// into libgcc, and the span makes three; a sprite is up to sixteen
	// spans, drawn twice a tic (erase, redraw) for everything that moves.
	// Here the two column masks are shifted once, and each row's bits are
	// walked into place a place at a time, which the CPU does natively.
	int col = x >> 3;
	int shift = x & 7;
	int left = col >= 0 && col < SHAMUS_COLS;
	int right = shift != 0 && col + 1 >= 0 && col + 1 < SHAMUS_COLS;
	uint32_t lmask = left ? 1u << col : 0;
	uint32_t rmask = right ? 1u << (col + 1) : 0;
	// An index, not a pointer: a column off the left edge puts it before
	// the array, where only the carry's `+ SHAMUS_COL_BYTES` is in range.
	int addr = col * SHAMUS_COL_BYTES + y;
	int i;

	for (i = 0; i < height; ++i, ++y, ++addr) {
		// The row's eight bits in the high byte of a 16-bit window: after
		// the shift the high byte is this column's share and the low byte
		// is what carried into the next -- the original's ADC #$B0.
		unsigned w;
		int s;

		if (y < 0 || y >= SHAMUS_H)
			continue;
		w = (unsigned) rows[i] << 8;
		for (s = shift; s; --s)
			w >>= 1;
		if (left)
			vic->chargen[addr] ^= (uint8_t) (w >> 8);
		if (right)
			vic->chargen[addr + SHAMUS_COL_BYTES] ^= (uint8_t) w;
		vic->dirty[y >> 4] |= lmask | rmask;
	}
}

uint8_t shamus_rand(shamus_rng_t *rng, uint8_t entropy, uint8_t x, uint8_t y)
{
	// sub_B678, term for term, with the carry propagating between adds as
	// it does on the 6502. See shamus.h for why the sequence cannot match
	// the original's.
	unsigned a = rng->acc + rng->carry;

	a += x;
	a += y;
	a += entropy;      // stands in for VIC_RASTER and VIA1_PCR
	a += rng->acc;     // ADC $07, the previous result

	rng->carry = (uint8_t) ((a >> 8) & 1);
	rng->acc = (uint8_t) a;

	return rng->acc;
}

static int axis_overlaps(int a, int b)
{
	// (a - b + 6) as an 8-bit value, tested unsigned against 12. Masking to
	// 8 bits is not incidental -- it is what the 6502 does, and it is what
	// makes the window wrap rather than clamp for distant objects.
	return (uint8_t) (a - b + 6) < 12;
}

int shamus_objects_overlap(int ax, int ay, int bx, int by)
{
	return axis_overlaps(ax, bx) && axis_overlaps(ay, by);
}

int shamus_point_free(const shamus_vic_t *vic, int x, int y)
{
	int col = x >> 3;
	int row = y >> 4;

	// The original computes the screen offset by adding 22 row times over
	// rather than multiplying, because the 6502 has no multiply. The
	// result is the same and this is clearer; nothing here is hot enough
	// for the difference to matter.
	if (col < 0 || col >= SHAMUS_COLS || row < 0 || row >= SHAMUS_ROWS)
		return 0;

	return vic->screen[row * SHAMUS_COLS + col] < SHAMUS_SOLID_FIRST;
}

// Bit-to-byte expansion for the composer.
//
// nib[n] holds four bytes, each $FF where the corresponding bit of the nibble
// is set. AND-ing it with the cell's colour repeated in every byte gives four
// output pixels in one 32-bit value.
//
// It was bytes of 1 multiplied by the colour until the multiply was noticed
// to be a subroutine: the SH-1 multiplies 16 bits by 16, so a 32-bit product
// is a call into libgcc -- two per cell row, 32 per dirty cell, 7744 for a
// full screen, each one fetched from the cartridge. The AND is one
// instruction, and the colour is spread across its word once per cell.
//
// This is what turns eight byte stores per cell-row into two word stores. The
// same change took loopy-maniac from 10 fps to nearly 40, and profiling here
// said composition was 78% of the frame -- 51.6ms of a 66ms frame -- against
// 0.25ms for the whole of the game logic.
// The table is endian-dependent, because which byte of the word lands first in
// memory decides which pixel it is. The target is big-endian SH-1 and the host
// harness is little-endian x86, so both are needed -- and the golden test
// caught this immediately when only the big-endian form existed, which is
// precisely the sort of bug that would otherwise have shipped looking fine on
// hardware and wrong in every reference render.
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
/* Leftmost pixel goes in the lowest byte. */
static const uint32_t nib[16] SHAMUS_HOT_DATA = {
	0x00000000, 0xFF000000, 0x00FF0000, 0xFFFF0000,
	0x0000FF00, 0xFF00FF00, 0x00FFFF00, 0xFFFFFF00,
	0x000000FF, 0xFF0000FF, 0x00FF00FF, 0xFFFF00FF,
	0x0000FFFF, 0xFF00FFFF, 0x00FFFFFF, 0xFFFFFFFF,
};
#else
/* Big-endian: leftmost pixel goes in the highest byte. */
static const uint32_t nib[16] SHAMUS_HOT_DATA = {
	0x00000000, 0x000000FF, 0x0000FF00, 0x0000FFFF,
	0x00FF0000, 0x00FF00FF, 0x00FFFF00, 0x00FFFFFF,
	0xFF000000, 0xFF0000FF, 0xFF00FF00, 0xFF00FFFF,
	0xFFFF0000, 0xFFFF00FF, 0xFFFFFF00, 0xFFFFFFFF,
};
#endif

// The colour in all four bytes of a word. Shifts by 8 and 16 are single
// instructions on the SH-1; a multiply by 0x01010101 would be a call.
static inline uint32_t colour_word(uint8_t colour)
{
	uint32_t c = colour;

	c |= c << 8;
	return c | (c << 16);
}

void shamus_compose(const shamus_vic_t *vic, uint8_t *out, int stride)
{
	int y;

	// The word stores below require 4-byte alignment. On the target that
	// holds: the framebuffer is aligned, the stride is 256, and the
	// playfield inset is 40 -- all multiples of 4. Fall back to the byte
	// path if a caller ever violates that, rather than trapping: the SH-1
	// raises an address error on an unaligned 32-bit access.
	if ((((uintptr_t) out) & 3) == 0 && (stride & 3) == 0) {
		for (y = 0; y < SHAMUS_H; ++y) {
			int row = y >> 4;
			int sub = y & 15;
			uint32_t *dst = (uint32_t *) (out + (size_t) y * stride);
			int col;

			for (col = 0; col < SHAMUS_COLS; ++col) {
				int cell = row * SHAMUS_COLS + col;
				uint8_t code = vic->screen[cell];
				uint32_t colour = colour_word(vic->colour[cell]);
				uint8_t bits =
				    vic->chargen[code * SHAMUS_CELL_BYTES + sub];

				*dst++ = nib[bits >> 4] & colour;
				*dst++ = nib[bits & 0x0F] & colour;
			}
		}
		return;
	}

	for (y = 0; y < SHAMUS_H; ++y) {
		int row = y >> 4;               // 16-pixel cells
		int sub = y & 15;
		uint8_t *dst = out + (size_t) y * stride;
		int col;

		for (col = 0; col < SHAMUS_COLS; ++col) {
			int cell = row * SHAMUS_COLS + col;
			uint8_t code = vic->screen[cell];
			uint8_t colour = vic->colour[cell];
			uint8_t bits =
			    vic->chargen[code * SHAMUS_CELL_BYTES + sub];
			int bit;

			// One expression covers both kinds of cell. A
			// framebuffer cell's code is its own storage offset, so
			// this reduces to col * 176 + y; a wall cell's code
			// points at a shared glyph instead. The VIC does not
			// distinguish between them and neither does this.
			for (bit = 0; bit < 8; ++bit) {
				*dst++ = (bits & (0x80 >> bit)) ? colour : 0;
			}
		}
	}
}

SHAMUS_HOT
unsigned shamus_compose_dirty(shamus_vic_t *vic, uint8_t *out, int stride)
{
	unsigned bands = 0, band_bit = 1;
	int row;

	// The word path needs the same alignment shamus_compose does; a caller
	// that violates it gets the reference compose, which is never wrong,
	// only slow.
	if (vic->all_dirty ||
	    (((uintptr_t) out) & 3) != 0 || (stride & 3) != 0) {
		shamus_compose(vic, out, stride);
		vic->all_dirty = 0;
		memset(vic->dirty, 0, sizeof vic->dirty);
		return (1u << SHAMUS_ROWS) - 1;
	}

	// Everything below steps by addition. `row * 22`, `(row * 16 + sub) *
	// stride` and `1u << row` are each a libgcc call on the SH-1 (no 32-bit
	// multiply, no shift by a variable), and this is the loop a tic spends
	// its drawing in: every wall cell on screen is dirty every tic, because
	// the walls animate.
	{
		const uint8_t *screen = vic->screen;
		const uint8_t *colours = vic->colour;
		uint8_t *band = out;

		for (row = 0; row < SHAMUS_ROWS;
		     ++row, band_bit <<= 1,
		     screen += SHAMUS_COLS, colours += SHAMUS_COLS,
		     band += (size_t) stride * SHAMUS_CELL_H) {
			uint32_t m = vic->dirty[row] & ((1u << SHAMUS_COLS) - 1);
			int col;

			if (!m)
				continue;
			bands |= band_bit;
			vic->dirty[row] = 0;

			for (col = 0; m; ++col, m >>= 1) {
				const uint8_t *src;
				uint8_t *dst;
				uint32_t colour;
				int sub;

				if (!(m & 1))
					continue;
				src = &vic->chargen[screen[col] * SHAMUS_CELL_BYTES];
				colour = colour_word(colours[col]);
				dst = band + col * 8;
				for (sub = 0; sub < SHAMUS_CELL_H;
				     ++sub, dst += stride) {
					uint8_t bits = src[sub];

					((uint32_t *) dst)[0] = nib[bits >> 4] & colour;
					((uint32_t *) dst)[1] =
					    nib[bits & 0x0F] & colour;
				}
			}
		}
	}
	return bands;
}
