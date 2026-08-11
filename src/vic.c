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

void shamus_xor_sprite(shamus_vic_t *vic, int x, int y,
                       const uint8_t *rows, int height)
{
	int i;

	for (i = 0; i < height; ++i)
		shamus_xor_span(vic, x, y + i, rows[i]);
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
// nib[n] holds four bytes, each 1 where the corresponding bit of the nibble is
// set. Multiplying it by the cell's colour gives four output pixels in one
// 32-bit value: each byte is 0 or 1, so 0*c and 1*c stay inside their byte and
// nothing carries between them.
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
static const uint32_t nib[16] = {
	0x00000000, 0x01000000, 0x00010000, 0x01010000,
	0x00000100, 0x01000100, 0x00010100, 0x01010100,
	0x00000001, 0x01000001, 0x00010001, 0x01010001,
	0x00000101, 0x01000101, 0x00010101, 0x01010101,
};
#else
/* Big-endian: leftmost pixel goes in the highest byte. */
static const uint32_t nib[16] = {
	0x00000000, 0x00000001, 0x00000100, 0x00000101,
	0x00010000, 0x00010001, 0x00010100, 0x00010101,
	0x01000000, 0x01000001, 0x01000100, 0x01000101,
	0x01010000, 0x01010001, 0x01010100, 0x01010101,
};
#endif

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
				uint32_t colour = vic->colour[cell];
				uint8_t bits =
				    vic->chargen[code * SHAMUS_CELL_BYTES + sub];

				*dst++ = nib[bits >> 4] * colour;
				*dst++ = nib[bits & 0x0F] * colour;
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

unsigned shamus_compose_dirty(shamus_vic_t *vic, uint8_t *out, int stride)
{
	unsigned bands = 0;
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

	for (row = 0; row < SHAMUS_ROWS; ++row) {
		uint32_t m = vic->dirty[row] & ((1u << SHAMUS_COLS) - 1);
		int col;

		if (!m)
			continue;
		bands |= 1u << row;
		vic->dirty[row] = 0;

		for (col = 0; m; ++col, m >>= 1) {
			int cell, sub;
			uint8_t code, colour;

			if (!(m & 1))
				continue;
			cell = row * SHAMUS_COLS + col;
			code = vic->screen[cell];
			colour = vic->colour[cell];
			for (sub = 0; sub < SHAMUS_CELL_H; ++sub) {
				uint8_t bits =
				    vic->chargen[code * SHAMUS_CELL_BYTES + sub];
				uint32_t *dst = (uint32_t *)
				    (out + (size_t) (row * SHAMUS_CELL_H + sub)
				               * stride + col * 8);

				dst[0] = nib[bits >> 4] * colour;
				dst[1] = nib[bits & 0x0F] * colour;
			}
		}
	}
	return bands;
}
