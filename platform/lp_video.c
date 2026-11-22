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
#include "shamus_font.h"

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

// Page 0 is on show from the start, so page 1 is the first drawn to.
static int back_page = 1;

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
// interrupts cannot land; a whole-frame burst here is ~6ms, which is three
// missed ticks of the 500Hz ITU1 handler -- the gamepad sampler, the MIDI
// byte clock, and the clock the game is paced on. 16 rows at the 256-byte
// stride is 2048 words, about 0.55ms at the console's measured 0.27us a word
// (loopy-pbob, docs/perf.md), well inside one 2ms tick, and 176 divides by 16
// evenly so there is no short final burst.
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

#ifdef LP_PROFILE
// Bands sent since boot, for the profiler's SRAM log.
static uint32_t blit_bands;

uint32_t LP_VideoBlitBands(void)
{
	return blit_bands;
}
#endif

static void BlitBandsToPage(int page, unsigned bands)
{
	int band;

	for (band = 0; bands; ++band, bands >>= 1) {
		const uint8_t *src;
		uint32_t dst, spin = 0;

		if (!(bands & 1))
			continue;
#ifdef LP_PROFILE
		++blit_bands;
#endif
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

#ifdef LP_PROFILE
// Text in the picture's border, for the profiler's readout (lp_profile.c).
// (shamus_font.h is indexed by VIC screen code, which is ASCII for capitals,
// digits and punctuation; lower case is $01-$1A, see TitleHintDraw.)
// Opaque: each glyph replaces what was there, so a value can be redrawn in
// place. x and y are framebuffer coordinates, and x must stay out of the
// playfield (PLAYFIELD_X to PLAYFIELD_X + 175), which the composer owns.
void LP_VideoBorderText(int x, int y, const char *s)
{
	unsigned bands;

	if (x < 0 || y < 0 || y + SHAMUS_FONT_ROWS > FB_H)
		return;

	for (; *s && x + 8 <= FB_W; ++s, x += 8) {
		const uint8_t *glyph = shamus_font[(uint8_t) *s & 0x7F];
		int row, bit;

		for (row = 0; row < SHAMUS_FONT_ROWS; ++row) {
			uint8_t *p = &framebuffer[(y + row) * FB_W + x];

			for (bit = 0; bit < 8; ++bit)
				p[bit] = (glyph[row] & (0x80 >> bit)) ? 1 : 0;
		}
	}

	// Eight rows can straddle two bands; both pages must pick them up.
	bands = (1u << (y / BLIT_ROWS_PER_BURST))
	      | (1u << ((y + SHAMUS_FONT_ROWS - 1) / BLIT_ROWS_PER_BURST));
	pend[0] |= (uint16_t) bands;
	pend[1] |= (uint16_t) bands;
}
#endif

// --------------------------------------------------------------------------
// Setup and present
// --------------------------------------------------------------------------

// The title's control hint, "A:Start      D:Difficulty", under the
// playfield on the title only. The original has nothing there -- its title
// is driven from the VIC-20's own keys -- and a Loopy owner has no way to
// know which of the pad's buttons start the game or step the difficulty.
//
// It is a second bitmap window, BM1, over VRAM rows below the two pages: the
// 8bpp shared mode is one 256 x 512 canvas and the pages take 352 rows of
// it. Drawn once at boot, so it costs no compose and no blit, and the
// playfield stays the original's to the pixel. Its row of the screen, 204,
// is four rows under the playfield and sixteen above the bottom, clear of a
// CRT's overscan.
#define HINT_TEXT "A:Start      D:Difficulty"
#define HINT_VRAM_ROW (2 * FB_H)
#define HINT_SCREEN_Y 204
#define HINT_ROWS SHAMUS_FONT_ROWS
#define HINT_COLOUR 3           /* cyan */

static uint8_t hint_want, hint_on;

static void TitleHintDraw(void)
{
	static const char text[] = HINT_TEXT;
	uint8_t row[FB_W];
	int x0 = (FB_W - (int) (sizeof text - 1) * 8) / 2;
	int y, x, b;
	unsigned i;

	for (y = 0; y < HINT_ROWS; ++y) {
		memset(row, 0, sizeof row);
		for (i = 0; i < sizeof text - 1; ++i) {
			uint8_t c = (uint8_t) text[i];
			uint8_t bits;

			// The VIC bank's lower case is screen codes $01-$1A.
			if (c >= 'a' && c <= 'z')
				c = (uint8_t) (c - 0x60);
			bits = shamus_font[c & 0x7F][y];
			for (b = 0; b < 8; ++b)
				if (bits & (0x80 >> b))
					row[x0 + (int) i * 8 + b] = HINT_COLOUR;
		}
		// Words, high byte the left pixel, as the blit lays them.
		for (x = 0; x < FB_W; x += 2)
			VDP.BITMAP_VRAM[((HINT_VRAM_ROW + y) * FB_W + x) / 2] =
			    (uint16_t) ((row[x] << 8) | row[x + 1]);
	}
}

void LP_VideoTitleHint(int on)
{
	hint_want = (uint8_t) (on != 0);
}

// The layer setup. Every one of these is written explicitly rather than
// inherited from whatever the BIOS left behind: inheriting them renders
// correctly on one machine and not on another.
//
// Called twice, either side of the bios_vdpMode() that turns scanning on.
// That call reprograms the VDP and may trample what was written before it --
// loopy-pbob had BG_CTRL come back changed -- and although nothing this port
// uses has been seen to move across it on a console, writing the same values
// again afterwards costs nothing and removes the question.
static void ProgramLayers(void)
{
	VDP.BG_CTRL = 0;
	VDP.BG_SUBPAL[0] = 0;
	VDP.BG_SUBPAL[1] = 0;
	VDP.OBJ_CTRL = 0;
	VDP.OBJ_SUBPAL[0] = 0;
	VDP.OBJ_SUBPAL[1] = 0;
	VDP.CHARBASE = 0;

	VDP.BM_SCROLLX[0] = 0;
	// The page on show: the one that is not the back page. (Page 0 on
	// both calls from LP_VideoInit.)
	VDP.BM_SCROLLY[0] = PAGE_SCROLLY(back_page ^ 1);
	// The surface is full-width and already carries the playfield inset at
	// PLAYFIELD_X, so it is presented at the screen origin. Only the
	// vertical centring is done by the VDP. The black border either side is
	// framebuffer content, matching the VIC's $900F = $08.
	VDP.BM_SCREENX[0] = 0;
	VDP.BM_SCREENY[0] = PLAYFIELD_Y;
	VDP.BM_WIDTH[0]  = FB_W - 1;
	VDP.BM_HEIGHT[0] = FB_H - 1;
	// The title's hint, BM1: its rows of VRAM, its row of the screen.
	VDP.BM_SCROLLX[1] = 0;
	VDP.BM_SCROLLY[1] = HINT_VRAM_ROW;
	VDP.BM_SCREENX[1] = 0;
	VDP.BM_SCREENY[1] = HINT_SCREEN_Y;
	VDP.BM_WIDTH[1]  = FB_W - 1;
	VDP.BM_HEIGHT[1] = HINT_ROWS - 1;
	VDP.BM_CTRL   = BM_MODE_8BPP_SHARED;
	// Bit 0 of the bitmap memory control register: the VDP holds the CPU's
	// wait a cycle shorter on every bitmap access. Measured on a console
	// by loopy-attorney's bench: DMA into the bitmap 4.5 -> 3.5 cycles a
	// word, data right and picture clean both ways. The blit is the one
	// cost here LoopyMSE cannot show at all, and this takes a fifth off it.
	VDP.UNK_5E000 = 1u;
	VDP.BM_SUBPAL = BM_SUBPAL(0, 0, 0, 0);

	VDP.BLEND      = BLEND_MATH;
	VDP.SCREENPRIO = BLEND_MATH_ADD | SCREEN_A_ENABLE
	               | PRIORITY_BM_A | PRIORITY_BG0_A | PRIORITY_OBJ0_A;
	VDP.LAYER_CTRL = LAYER_SCREEN(LAYER_SCREEN_A, LAYER_SCREEN_A,
	                              LAYER_SCREEN_A, LAYER_SCREEN_A)
	               | LAYER_ENABLE_BM0
	               | (hint_on ? LAYER_ENABLE_BM1 : 0);
}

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

	ProgramLayers();

	LP_TRACE(0x12);

	sys_setDmaEnabled(true);
	back_page = 1;

	bios_vdpMode(CONTROL_MODE_GAMEPAD, VIDEO_HEIGHT_224P);

	ProgramLayers();
	TitleHintDraw();

	LP_TRACE(0x13);
}

// The present is in two halves so the profiler can time the blit apart from
// the wait for vblank: LoopyMSE completes a DMA transfer in zero cycles, and
// only a reading taken on a console says what it costs.
void LP_VideoBlit(void)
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
}

// Palette entries waiting for the blank. A palette write during the picture
// leaves snow on a console (LoopyMSE shows none), so the splash's fade hands
// its colours over here and LP_VideoFlip writes them after the vsync. The
// game itself never changes a colour after init.
#define STAGE_MAX 8
static uint16_t stage_pal[STAGE_MAX];
static uint8_t stage_n;         // entries waiting, 0 for none
static uint8_t stage_restore;   // the game's own palette is to go back

void LP_VideoStagePalette(const uint16_t *pal, unsigned n)
{
	unsigned i;

	if (!pal) {
		stage_n = 0;
		stage_restore = 1;
		return;
	}
	if (n > STAGE_MAX)
		n = STAGE_MAX;
	for (i = 0; i < n; ++i)
		stage_pal[i] = pal[i];
	stage_n = (uint8_t) n;
}

void LP_VideoTouchAll(void)
{
	pend[0] = pend[1] = (1u << (FB_H / BLIT_ROWS_PER_BURST)) - 1;
}

void LP_VideoFlip(void)
{
	bios_vsync();

	if (stage_n) {
		unsigned i;

		VDP.BACKDROP_A = stage_pal[0];
		VDP.BACKDROP_B = stage_pal[0];
		for (i = 1; i < stage_n; ++i)
			VDP.PALETTE[i] = stage_pal[i];
		stage_n = 0;
	}
	if (stage_restore) {
		PaletteInit();
		stage_restore = 0;
	}

	// The title's hint window, on or off in the blank.
	if (hint_want != hint_on) {
		hint_on = hint_want;
		VDP.LAYER_CTRL = (uint16_t) (hint_on
		    ? (VDP.LAYER_CTRL | LAYER_ENABLE_BM1)
		    : (VDP.LAYER_CTRL & ~LAYER_ENABLE_BM1));
	}

	// The flip: one 16-bit store. The VDP re-reads BM_SCROLLY every
	// scanline and nothing latches it, so a mid-frame write is a raster
	// split rather than a page flip.
	VDP.BM_SCROLLY[0] = PAGE_SCROLLY(back_page);
	back_page ^= 1;
}
