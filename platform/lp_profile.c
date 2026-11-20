//
// Shamus for the Casio Loopy
//
// Frame-time profile of the shipping loop, PROFILE=1 builds only.
//
// LoopyMSE charges for instructions fetched from the cartridge and for nothing
// else: data accesses are free and a DMA transfer takes no time at all. So
// its frame times compare two builds and say nothing about a console, and the
// questions that matter here -- what a tic's drawing costs, whether the blit
// fits, whether the clock the governor paces on keeps time -- can only be
// read off the machine itself. This draws the answers where a console shows
// them: in the picture's black border, beside the playfield.
//
// Eight lines, labelled in the left border with the value in the right. The
// first five are in tenths of a millisecond:
//
//   UPD  average game update per presented frame (every tic run since the
//        last present, and the loop's idle iterations between them)
//   CMP  average compose (dirty cells into the framebuffer)
//   BLT  average blit (pending bands to the back page; zero in LoopyMSE)
//   WAI  average wait in bios_vsync for the flip
//   MAX  the worst UPD + CMP + BLT of the window: the frame that has to fit
//   TIC  clock ticks per 100 fields. A tick is 2 ms and a field is 16.68 ms,
//        so this reads 834 when the governor's clock keeps time; low means
//        the game runs slow by the same proportion. (Fields are counted by
//        rounding each interval between two flips to a whole number of them,
//        so a long frame does not disturb it.)
//   PRS  frames presented per 100 fields, which is the game's tic rate where
//        every tic is drawn: 21-30 in play on Beginner, 100 at most
//   IRQ  times the 2 ms interrupt ran per 100 fields. On a console the BIOS
//        holds it off (inside bios_vsync above all) and two ticks can merge
//        into one run, so this can read under 834; the clock no longer
//        counts runs there (lp_clock.c), and the shortfall is what it would
//        have lost. Its first digit is 1 when the clock is on the console's
//        free-running counter (1834 = no loss), 0 when counting interrupts,
//        as under LoopyMSE.
//
// A window is 64 presented frames. The numbers are drawn once at the end of
// each window, not every frame: drawing them is work the next frame's compose
// and blit would be charged for, and a readout that moves what it measures is
// worse than none. The one window in which they are redrawn pays for two
// bands of blit per page, about a millisecond on a console.
//
// The same values go to the trace register as each window closes, for
// LoopyMSE's log: 0x1nnn UPD, 0x2nnn CMP, 0x3nnn BLT, 0x4nnn WAI, 0x5nnn MAX,
// 0x6nnn TIC, 0x7nnn PRS, 0x8nnn IRQ.
//
// PROFILE=1 times with the 2 ms tick, which runs anywhere; over a window the
// averages come out to about 0.03 ms, but MAX is only good to a tick.
// PROFFINE=1 reads the timer's counter instead and is exact, and is for the
// console only: LoopyMSE asserts on that read.
//
// Every window also goes into the cartridge's SRAM with what the game was
// doing over it (lp_proflog.c), and so do a few moments: START pressed, a
// game begun, a life lost, a new level, back to the title. A console
// session is played, its SRAM dumped and read with tools/proflog.py.
//

#ifdef LP_PROFILE

#include <string.h>

#include "loopy.h"

#include "lp_platform.h"
#include "lp_platform_shamus.h"
#include "lp_cartwait.h"
#include "lp_clock.h"
#include "lp_profile.h"
#include "lp_proflog.h"

#define WINDOW_FRAMES 64

// One NTSC field in fine counts: 16.683 ms.
#define FIELD_FINE 33367u

// Where the readout sits. The left border is 40 pixels and a CRT may hide the
// first eight, so the labels start at 12; the values are right of the
// playfield with a few pixels spare at the screen's edge.
#define LABEL_X 12
#define VALUE_X 218
#define LINE_Y(n) (24 + (n) * 16)

static uint32_t acc[LP_PROF_PHASES];   // the frame being built up
static uint32_t sum[LP_PROF_PHASES];   // the window
static uint32_t worst;
static uint32_t frames;
static uint32_t last_flip;
static uint32_t span_fine, span_fields;
static uint32_t isr_mark;

// For the SRAM log: the window's worst frame taken apart, what the loop
// did between presents, and what the game was doing.
static uint32_t worst_ph[3];
static uint32_t over, title_frames, still_frames;
static uint32_t tick_mark, band_mark;
static uint32_t tics, multi[3];
static uint32_t last_pass, gap;
static uint8_t state_seen;
static const shamus_game_t *game;
static int prev_state = -1, prev_lives, prev_level;
static uint16_t start_was;

uint32_t LP_ProfileNow(void)
{
#ifdef LP_PROFILE_FINE
	return LP_ClockFine();
#else
	return LP_ClockTicks() * (LP_CLOCK_TICK_MS * LP_CLOCK_FINE_PER_MS);
#endif
}

void LP_ProfileAdd(int phase, uint32_t dt)
{
	acc[phase] += dt;
}

static void Show(int line, uint32_t value)
{
	char s[5];
	int i;

	if (value > 9999)
		value = 9999;
	// Twelve bits beside the line's tag, so the log's copy tops out at
	// 4095 where the screen's goes to 9999.
	LP_TRACE_RAW(((unsigned) (line + 1) << 12)
	             | (value > 0xFFF ? 0xFFF : value));
	for (i = 3; i >= 0; --i) {
		s[i] = (char) ('0' + value % 10);
		value /= 10;
	}
	s[4] = 0;
	LP_VideoBorderText(VALUE_X, LINE_Y(line), s);
}

// Fine counts to tenths of a millisecond, rounded.
static uint32_t Tenths(uint32_t fine)
{
	return (fine + LP_CLOCK_FINE_PER_MS / 20) / (LP_CLOCK_FINE_PER_MS / 10);
}

void LP_ProfileInit(void)
{
	static const char *const label[] = {
		"UPD", "CMP", "BLT", "WAI", "MAX", "TIC", "PRS", "IRQ",
	};
	unsigned i;

	for (i = 0; i < sizeof label / sizeof label[0]; ++i)
		LP_VideoBorderText(LABEL_X, LINE_Y(i), label[i]);
	last_flip = LP_ProfileNow();
	isr_mark = LP_ClockIsrRuns();
	tick_mark = last_pass = LP_ClockTicks();
	band_mark = LP_VideoBlitBands();
	start_was = LP_PadHeld() & GAMEPAD_BTN_START;

	LP_PlogInit(
#ifdef LP_PROFILE_FINE
	            LP_PLOG_F_FINE |
#endif
#ifdef LP_AUTOPILOT
	            LP_PLOG_F_AUTOPILOT |
#endif
	            (LP_ClockOnCounter() ? LP_PLOG_F_COUNTER : 0) |
	            (LP_CartWaitOne() ? LP_PLOG_F_ONEWAIT : 0));
}

void LP_ProfilePass(const shamus_game_t *g, int ran)
{
	uint32_t now = LP_ClockTicks();
	uint16_t start = LP_PadHeld() & GAMEPAD_BTN_START;
	uint8_t st;

	if (now - last_pass > gap)
		gap = now - last_pass;
	last_pass = now;
	if (ran > 0) {
		tics += (uint32_t) ran;
		if (ran >= 2)
			++multi[(ran > 4 ? 4 : ran) - 2];
	}

	// START does nothing in the game, so it marks the clock for a
	// stopwatch check, if one is ever wanted: pressed as the stopwatch
	// starts and again as it stops. (The display's fields already check
	// the clock; see tools/proflog.py.)
	if (start && !start_was)
		LP_PlogMark(LP_PLOG_MARK_START, 0);
	start_was = start;

	st = g->state == SHAMUS_STATE_TITLE ? LP_PLOG_ST_TITLE : LP_PLOG_ST_PLAY;
	if (g->dying)
		st |= LP_PLOG_ST_DYING;
	if (g->fanfare)
		st |= LP_PLOG_ST_FANFARE;
	if (g->roam_live || g->shadow_live)
		st |= LP_PLOG_ST_SHADOW;
	state_seen |= st;

	if (prev_state >= 0) {
		if (g->state != prev_state)
			LP_PlogMark(g->state == SHAMUS_STATE_PLAY
			            ? LP_PLOG_MARK_GAME : LP_PLOG_MARK_TITLE,
			            g->state == SHAMUS_STATE_PLAY
			            ? g->selected : prev_level);
		else if (g->state == SHAMUS_STATE_PLAY) {
			if (g->lives < prev_lives)
				LP_PlogMark(LP_PLOG_MARK_DEATH, g->room);
			if (g->level != prev_level)
				LP_PlogMark(LP_PLOG_MARK_LEVEL, g->level);
		}
	}
	prev_state = g->state;
	prev_lives = g->lives;
	prev_level = g->level;
	game = g;
}

// The window's record for the SRAM log, from the game as it stands.
static void LogWindow(lp_plog_rec_t *r)
{
	const shamus_game_t *g = game;
	unsigned k, i, n;

	r->tics = (uint16_t) (tics > 0xFFFF ? 0xFFFF : tics);
	r->gap = (uint16_t) (gap > 0xFFFF ? 0xFFFF : gap);
	r->over = (uint8_t) over;
	r->title_frames = (uint8_t) title_frames;
	r->still_frames = (uint8_t) still_frames;
	for (i = 0; i < 3; ++i) {
		r->wph[i] = (uint16_t) Tenths(worst_ph[i]);
		r->multi[i] = (uint8_t) (multi[i] > 255 ? 255 : multi[i]);
	}
	r->state = state_seen;
	if (g) {
		r->level = (uint8_t) g->level;
		r->room = (uint8_t) g->room;
		r->speed = (uint8_t) g->selected;
		r->lives = (int8_t) g->lives;
		for (n = 0, k = 0; k < SHAMUS_ENEMY_KINDS; ++k)
			for (i = 0; i < SHAMUS_POOL_SIZE; ++i)
				n += g->enemies[k][i].alive != 0;
		r->enemies = (uint8_t) n;
		for (n = 0, i = 0; i < SHAMUS_POOL_SLOTS; ++i)
			n += (g->player_shots.b[i].alive != 0)
			   + (g->enemy_shots.b[i].alive != 0);
		r->shots = (uint8_t) n;
	}
	LP_PlogWindow(r);

	tics = gap = over = title_frames = still_frames = 0;
	multi[0] = multi[1] = multi[2] = 0;
	state_seen = 0;
}

void LP_ProfileFrame(uint32_t now)
{
	uint32_t work = acc[LP_PROF_UPDATE] + acc[LP_PROF_COMPOSE]
	              + acc[LP_PROF_BLIT];
	uint32_t dt = now - last_flip;
	lp_plog_rec_t r;
	int i;

	if (work > worst) {
		worst = work;
		for (i = 0; i < 3; ++i)
			worst_ph[i] = acc[i];
	}
	if (work > FIELD_FINE)
		++over;
	if (game) {
		if (game->state == SHAMUS_STATE_TITLE)
			++title_frames;
		else if (game->dying || game->fanfare)
			++still_frames;
	}
	for (i = 0; i < LP_PROF_PHASES; ++i) {
		sum[i] += acc[i];
		acc[i] = 0;
	}

	// Two flips are a whole number of fields apart by construction, so the
	// interval rounds to its field count however many ticks went missing
	// inside it -- up to half a field's worth, which is far more than a
	// vsync could hide.
	span_fine += dt;
	span_fields += (dt + FIELD_FINE / 2) / FIELD_FINE;
	last_flip = now;

	if (++frames < WINDOW_FRAMES)
		return;

	memset(&r, 0, sizeof r);
	{
		uint32_t ticks = LP_ClockTicks(), runs = LP_ClockIsrRuns();
		uint32_t bands = LP_VideoBlitBands();

		r.tick = ticks;
		r.fine = span_fine;
		r.runs = runs - isr_mark;
		r.ticks = (uint16_t) (ticks - tick_mark);
		r.fields = (uint16_t) span_fields;
		r.bands = (uint16_t) (bands - band_mark);
		tick_mark = ticks;
		isr_mark = runs;
		band_mark = bands;
	}

	for (i = 0; i < LP_PROF_PHASES; ++i) {
		r.ph[i] = (uint16_t) Tenths(sum[i] / WINDOW_FRAMES);
		Show(i, r.ph[i]);
		sum[i] = 0;
	}
	r.max = (uint16_t) Tenths(worst);
	Show(4, r.max);
	if (span_fields) {
		// Ticks per 100 fields: fine counts per field, over fine
		// counts per tick, times 100. Divided in two steps so the
		// product stays inside 32 bits over a long window.
		uint32_t per_field = span_fine / span_fields;

		Show(5, (per_field * 100u + LP_CLOCK_TICK_MS * LP_CLOCK_FINE_PER_MS / 2)
		        / (LP_CLOCK_TICK_MS * LP_CLOCK_FINE_PER_MS));
		Show(6, (frames * 100u + span_fields / 2) / span_fields);
		Show(7, (LP_ClockOnCounter() ? 1000u : 0u)
		        + (r.runs * 100u + span_fields / 2) / span_fields);
	}
	LogWindow(&r);
	worst = 0;
	frames = 0;
	span_fine = span_fields = 0;
}

#endif
