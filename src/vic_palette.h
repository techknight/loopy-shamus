//
// Shamus for the Casio Loopy
//
// The VIC-20 palette, as RGB888 triples.
//
// Shamus runs the VIC in hires (not multicolour) mode, so a cell's foreground
// comes from the low three bits of colour RAM -- entries 0-7 only. Entries
// 8-15 are the "light" half, reachable only as border/auxiliary colours, and
// are kept here for completeness.
//
// Values are VICE's `mike-ntsc` palette, measured from real NTSC VIC-20
// hardware. NTSC is the right choice here: this is the Japan/USA cartridge
// release, and the machine it was written for used the 901486-06 NTSC KERNAL.
//
// The VIC generates colour on the composite carrier, so there is no single
// correct RGB answer and every palette is an interpretation. The values are
// isolated here so a different reference (VICE also ships `colodore_vic`,
// `vice.vpl` and `mike-pal`) can be swapped in wholesale without touching any
// rendering code.
//
// This header is hardware-free on purpose: both the Loopy backend and the host
// harness convert from it, to their own formats.
//

#ifndef __VIC_PALETTE_H__
#define __VIC_PALETTE_H__

#include <stdint.h>

#define VIC_NCOLOURS      16
// Colours reachable as a character foreground in hires mode.
#define VIC_NFOREGROUNDS   8

typedef struct {
	uint8_t r, g, b;
} vic_rgb_t;

static const vic_rgb_t vic_palette[VIC_NCOLOURS] = {
	{ 0x00, 0x00, 0x00 }, //  0 black
	{ 0xFF, 0xFF, 0xFF }, //  1 white
	{ 0xF9, 0x11, 0x37 }, //  2 red
	{ 0x35, 0xF9, 0xF6 }, //  3 cyan
	{ 0xFF, 0x3C, 0xC6 }, //  4 purple
	{ 0x3C, 0xED, 0xA9 }, //  5 green
	{ 0x0F, 0x57, 0xF7 }, //  6 blue
	{ 0xFE, 0xE9, 0x63 }, //  7 yellow
	{ 0xFB, 0x62, 0x44 }, //  8 orange
	{ 0xFB, 0xBF, 0xDE }, //  9 light orange
	{ 0xF3, 0xAC, 0xE5 }, // 10 light red
	{ 0xA8, 0xEA, 0xDD }, // 11 light cyan
	{ 0xE6, 0xB8, 0xF7 }, // 12 light purple
	{ 0xAB, 0xDD, 0xA4 }, // 13 light green
	{ 0x6A, 0xB3, 0xE7 }, // 14 light blue
	{ 0xF7, 0xDA, 0xA5 }, // 15 light yellow
};

#endif
