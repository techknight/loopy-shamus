//
// Shamus for the Casio Loopy
//
// Video backend: software framebuffer, presented with a DMA blit.
//
// Shamus looks like a character-cell game and is not one. It programs the VIC
// for 22x11 cells of 8x16, then gives *every* cell its own character -- screen
// RAM holds 242 distinct codes, laid out column-major as
// screen[row*22+col] = col*11+row -- and uses the 4 KB character generator at
// $1000 as a framebuffer. Objects are drawn by XOR-ing pixel-shifted bitmaps
// straight into the character definitions, carrying the bits that fall off a
// cell edge into the neighbouring cell ($B5CB, with its ADC #$B0 to step one
// column). That is what gives the game pixel-accurate movement on a character
// display. See docs/VIDEO.md.
//
// So the original is already a framebuffer, and mirroring it with one here is
// both the most faithful arrangement and the cheapest. A hardware tilemap
// would have to re-upload every cell whenever anything moved, which is a blit
// with extra bookkeeping in front of it.
//
// Colour is the one thing that stays cell-granular: the VIC's colour RAM gives
// each 8x16 cell a single foreground from the eight hires colours, against a
// global background. That constraint is reproduced rather than relaxed -- see
// LP_VideoXorSpan.
//

#include <string.h>

#include "loopy.h"
#include "sh7021.h"

#include "lp_platform.h"
#include "lp_platform_shamus.h"
#include "vic_palette.h"
#include "shamus.h"

// The framebuffer is the full 256 pixels wide even though the playfield is
// only 176, because BM_MODE_8BPP_SHARED presents bitmap VRAM as a fixed
// 256-wide canvas and BM_WIDTH does not change that stride -- it bounds the
// visible window. Writing 176-byte rows and expecting the VDP to read them
// back as 176-byte rows produces a picture skewed progressively further right
// on every scanline, which is exactly what the first attempt did.
//
// So the playfield is inset into a full-width surface at PLAYFIELD_X, and the
// VIC's black border is simply the columns either side of it, left at index 0.
#define FB_W LOOPY_SCR_W    // 256, the VRAM stride
#define FB_H VIC_SCREEN_H   // 176

// The framebuffer. One byte per pixel, holding a palette index: 0 is the
// background and 1-7 are the VIC's hires foreground colours.
//
// Index 0 is not a drawable colour on this hardware -- the bitmap layer skips
// zero-valued pixels and BACKDROP_A shows through instead. That is exactly the
// VIC's behaviour, where the background is a global register rather than a
// per-cell attribute, so the two machines agree for free.
static uint8_t framebuffer[FB_W * FB_H];

// Two pages in bitmap VRAM. BM_MODE_8BPP_SHARED presents the whole 128 KB as
// one canvas, and the bitmap layer has no base-address register, so a page
// flip is a scroll: the origin moves by (rows * stride) bytes. At a stride of
// FB_W, one page is FB_H rows down.
#define PAGE_SCROLLY(p) ((uint16_t) ((p) ? FB_H : 0))
#define PAGE_VRAM_OFF(p) ((uint32_t) ((p) ? FB_W * FB_H : 0))

static int back_page;

// --------------------------------------------------------------------------
// Palette
// --------------------------------------------------------------------------

static uint16_t VicColour(uint8_t idx)
{
	const vic_rgb_t *c = &vic_palette[idx & 0x0F];

	// RGB555, red in the high bits. The palette is 8 bits per channel;
	// take the top 5.
	return (uint16_t) RGB555(c->r >> 3, c->g >> 3, c->b >> 3);
}

static void PaletteInit(void)
{
	unsigned i;

	for (i = 0; i < VIC_NCOLOURS; ++i)
		VDP.PALETTE[i] = VicColour((uint8_t) i);

	// Shamus writes $900F = $08: border black, background black.
	VDP.BACKDROP_A = VicColour(0);
	VDP.BACKDROP_B = VicColour(0);
}

static void OamPark(void)
{
	unsigned i;

	// This port uses no sprites -- the original's moving objects are drawn
	// into the framebuffer, so there is nothing for OAM to do. It still has
	// to be parked: real hardware powers up with OAM full of DRAM garbage,
	// and LoopyMSE clears it for you, so skipping this produces a bug that
	// is invisible in the emulator and very visible on a console.
	for (i = 0; i < 0x80; ++i)
		VDP.OAM[i] = 0;
}

// --------------------------------------------------------------------------
// Blit
// --------------------------------------------------------------------------

#define DMAC_CHCR_BLIT 0x5C19  // DE, 16-bit, burst, auto-request, both incrementing
#define DMAC_CHCR_TE   0x0002  // transfer-end flag
#define DMA_SPIN_MAX   100000u

// Rows per burst.
//
// One burst for the whole frame would be simpler and would break the sound.
// Burst mode holds the bus until the count expires, so the CPU stalls and
// interrupts cannot land; a whole-frame burst here is ~4ms, which is two
// missed ticks of the 500Hz ITU1 handler -- the gamepad sampler and, later,
// the MIDI byte clock. 16 rows is 1408 words, well inside one 2ms tick, and
// 176 divides by 16 evenly so there is no short final burst.
#define BLIT_ROWS_PER_BURST 16

// A 16-row band is exactly one cell row of the VIC model, so the dirty mask
// shamus_compose_dirty returns is already in blit units: bit r covers
// framebuffer rows [r*16, r*16+16).
//
// Bands still pending per page. The framebuffer always holds the complete
// newest image; a band composed once must reach *both* VRAM pages before its
// bit clears, which is what keeps double buffering honest -- a page that sat
// on the shelf for a frame picks up everything it missed the next time it is
// the back page. All-ones at boot: the pages start as DRAM garbage.
static uint16_t pend[2] = {
	(1u << (FB_H / BLIT_ROWS_PER_BURST)) - 1,
	(1u << (FB_H / BLIT_ROWS_PER_BURST)) - 1,
};

static void BlitBandsToPage(int page, unsigned bands)
{
	int band;

	for (band = 0; bands; ++band, bands >>= 1) {
		const uint8_t *src;
		uint32_t dst, spin = 0;

		if (!(bands & 1))
			continue;
		src = framebuffer + band * BLIT_ROWS_PER_BURST * FB_W;
		dst = (uint32_t) &VDP.BITMAP_VRAM_8BIT[PAGE_VRAM_OFF(page)
		          + (uint32_t) (band * BLIT_ROWS_PER_BURST * FB_W)];

		DMAC_SAR0 = (uint32_t) src;
		DMAC_DAR0 = dst;
		DMAC_TCR0 = (uint16_t) (BLIT_ROWS_PER_BURST * (FB_W / 2));
		DMAC_CHCR0 = DMAC_CHCR_BLIT; // writing DE=1 kicks the burst

		// Bounded. A DMAC that never raises TE would otherwise hang the
		// console outright, and a torn frame is a better failure than a
		// dead one.
		//
		// Bit 2 of CHCR (interrupt enable) stays clear: LoopyMSE asserts
		// on a transfer with it set, and its asserts are live in the
		// shipped build.
		while (!(DMAC_CHCR0 & DMAC_CHCR_TE) && spin < DMA_SPIN_MAX)
			++spin;
	}
}

// --------------------------------------------------------------------------
// Drawing
// --------------------------------------------------------------------------

void LP_VideoClear(void)
{
	memset(framebuffer, 0, sizeof framebuffer);
}

void LP_VideoXorSpan(int x, int y, uint8_t bits, uint8_t colour)
{
	uint8_t *p;
	int i;

	// Eight pixels, MSB leftmost, XOR-ed in -- the same operation the
	// original performs on its character definitions.
	//
	// XOR-ing the colour index reproduces the original's bit XOR exactly.
	// Drawing over background gives 0 ^ c = c; drawing the same span again
	// gives c ^ c = 0, which erases. Two objects overlapping in one cell
	// cancel, just as two set bits did on the VIC. This holds because
	// colour is constant across a cell, which is precisely the constraint
	// the VIC imposed and this port keeps.
	//
	// Coordinates are the VIC's: (0,0) is the top left of the 176x176
	// playfield, not of the Loopy screen. The inset is applied here so
	// nothing above this layer has to know about it.
	if (y < 0 || y >= VIC_SCREEN_H)
		return;

	p = &framebuffer[y * FB_W + PLAYFIELD_X + x];
	for (i = 0; i < 8; ++i, ++x, ++p) {
		if (x < 0 || x >= VIC_SCREEN_W)
			continue;
		if (bits & (0x80 >> i))
			*p ^= colour;
	}
}

uint8_t *LP_VideoFramebuffer(void)
{
	return framebuffer;
}

uint8_t LP_Entropy(void)
{
	// The Loopy's answer to what sub_B678 read on the VIC-20: the raster
	// position, which depends on where the beam happens to be when the
	// game asks, plus the gamepad lines. The original summed VIC_RASTER
	// and VIA1_PCR for exactly the same reason.
	//
	// VCOUNT and HCOUNT are read separately and combined so the value
	// changes within a frame as well as between frames -- VCOUNT alone
	// would be near-constant for anything sampled at a fixed point in the
	// loop.
	return (uint8_t) (VDP.VCOUNT ^ (VDP.HCOUNT >> 3)
	                  ^ (uint8_t) VDP.IO_GAMEPAD[0]);
}

void LP_VideoCompose(shamus_vic_t *vic)
{
	// Resolve what changed into the inset playfield -- the framebuffer
	// persists between calls, so only dirty cells need composing. The
	// surface is 256 wide because that is the VRAM stride; composing at
	// PLAYFIELD_X with that stride drops the 176-wide picture into the
	// middle and leaves the border columns untouched at index 0, which is
	// the VIC's black border.
	unsigned bands = shamus_compose_dirty(vic, framebuffer + PLAYFIELD_X,
	                                      FB_W);

	// Whatever changed must reach both pages, each when it is next drawn
	// to.
	pend[0] |= (uint16_t) bands;
	pend[1] |= (uint16_t) bands;
}

// --------------------------------------------------------------------------
// Setup and present
// --------------------------------------------------------------------------

void LP_VideoInit(void)
{
	LP_TRACE(0x10);

	VDP.SCREENPRIO = 0;
	VDP.BACKDROP_A = 0;
	VDP.BACKDROP_B = 0;

	// The BIOS wants a few fields with scanning off to detect the device.
	bios_vdpMode(CONTROL_MODE_NONE, 0);

	OamPark();
	PaletteInit();
	LP_VideoClear();

	LP_TRACE(0x11);

	// Every one of these is written explicitly rather than inherited from
	// whatever the BIOS left behind. Inheriting them renders correctly on
	// one machine and not on another.
	VDP.BG_CTRL = 0;
	VDP.BG_SUBPAL[0] = 0;
	VDP.BG_SUBPAL[1] = 0;
	VDP.OBJ_CTRL = 0;
	VDP.OBJ_SUBPAL[0] = 0;
	VDP.OBJ_SUBPAL[1] = 0;
	VDP.CHARBASE = 0;

	VDP.BM_SCROLLX[0] = 0;
	VDP.BM_SCROLLY[0] = PAGE_SCROLLY(0);
	// The surface is full-width and already carries the playfield inset at
	// PLAYFIELD_X, so it is presented at the screen origin. Only the
	// vertical centring is done by the VDP. The black border either side is
	// framebuffer content, matching the VIC's $900F = $08.
	VDP.BM_SCREENX[0] = 0;
	VDP.BM_SCREENY[0] = PLAYFIELD_Y;
	VDP.BM_WIDTH[0]  = FB_W - 1;
	VDP.BM_HEIGHT[0] = FB_H - 1;
	VDP.BM_CTRL   = BM_MODE_8BPP_SHARED;
	VDP.BM_SUBPAL = BM_SUBPAL(0, 0, 0, 0);

	VDP.BLEND      = BLEND_MATH;
	VDP.SCREENPRIO = BLEND_MATH_ADD | SCREEN_A_ENABLE
	               | PRIORITY_BM_A | PRIORITY_BG0_A | PRIORITY_OBJ0_A;
	VDP.LAYER_CTRL = LAYER_SCREEN(LAYER_SCREEN_A, LAYER_SCREEN_A,
	                              LAYER_SCREEN_A, LAYER_SCREEN_A)
	               | LAYER_ENABLE_BM0;

	LP_TRACE(0x12);

	sys_setDmaEnabled(true);
	back_page = 1;

	bios_vdpMode(CONTROL_MODE_GAMEPAD, VIDEO_HEIGHT_224P);

	LP_TRACE(0x13);
}

void LP_VideoPresent(void)
{
	// Composite into the page that is not being scanned out, during active
	// display; then flip inside blanking. Blitting into the live page after
	// waiting for vblank cannot work -- 45 KB does not fit in the blanking
	// window, so it would overwrite the picture as it is being read.
	//
	// Only the bands this page has not yet caught up on; on a typical tic
	// that is the two or three the sprites and walls touched, not eleven.
	BlitBandsToPage(back_page, pend[back_page]);
	pend[back_page] = 0;

	bios_vsync();

	// The flip: one 16-bit store. The VDP re-reads BM_SCROLLY every
	// scanline and nothing latches it, so a mid-frame write is a raster
	// split rather than a page flip.
	VDP.BM_SCROLLY[0] = PAGE_SCROLLY(back_page);
	back_page ^= 1;
}
