//
// Shamus for the Casio Loopy
//
// Entry point and the platform boundary.
//
// Execution arrives here from boot/startup.s, which has already set the stack
// pointer, run crt_init() (bss zeroed, .data copied out of ROM, constructors
// run) and pointed VBR at the vector table in cart ROM. The BIOS is a
// subroutine library at address 0, not a bootloader -- there is no splash
// screen to hand control back from.
//
// The game itself is in src/game.c. All this file does is map the gamepad onto
// SHAMUS_IN_*, supply an entropy byte, and present the result -- which is the
// point of keeping src/ hardware-free: the game logic is reachable from the
// host harness, and none of it is reachable only through an emulator.
//

#include "loopy.h"

#include "lp_platform.h"
#include "lp_platform_shamus.h"
#include "lp_cartwait.h"
#include "lp_clock.h"
#include "lp_fullrun.h"
#include "lp_profile.h"
#include "lp_save.h"
#include "lp_splash.h"

#include "shamus.h"

// Which difficulty the title screen offers first, $86. 0 is Beginner, which is
// what the original starts on; the player cycles it there.
//
// This used to feed the enemies' speed directly. It does not: $B9EE takes that
// from the room number, so the maze sets the pace and this only names itself.
#define DIFFICULTY 0

// ~4.6 KB, nearly all of it the VIC state. Static rather than automatic: the
// stack is 8 KB and this would eat more than half of it.
static shamus_game_t game;

#ifdef LP_AUTOPILOT
unsigned LP_AutopilotInput(void);
void LP_AutopilotAdvance(unsigned tics);
#endif

// Button edges seen but not yet handed to a game tic. See ReadInput.
static uint16_t pending_edges;

// The high score, kept in the cartridge's SRAM so it outlives the session.
// The original never saves it (main does not even clear $97-$99, so it is
// whatever RAM powered up holding); the core starts it at zero, and only
// ever shows it, so it is loaded straight after shamus_game_init and
// written the moment it rises -- switching off mid-game keeps it. A check
// word beside it makes a write cut short by a power cut read as no score,
// not a wrong one.
//
// Not in AUTOPILOT or FULLRUN builds: their runs are fixtures, filmed and
// compared, and must neither start from someone's score nor leave theirs
// in place of it.
#if !defined(LP_AUTOPILOT) && !defined(LP_FULLRUN)
#define LP_KEEP_HIGH
#endif

#ifdef LP_KEEP_HIGH
typedef struct {
	uint32_t high;
	uint32_t check;         // high ^ HIGH_CHECK
} high_block_t;

#define HIGH_CHECK 0x5348414Du  /* "SHAM" */

static int saved_high;

static void HighLoad(void)
{
	high_block_t b;

	if (LP_SaveRead(LP_SAVE_OFF_HIGH, &b, sizeof b) &&
	    (b.high ^ HIGH_CHECK) == b.check && b.high < SHAMUS_SCORE_WRAP) {
		game.high = (int) b.high;
		saved_high = game.high;
	}
}

static void HighKeep(void)
{
	high_block_t b;

	if (game.high <= saved_high)
		return;
	saved_high = game.high;
	b.high = (uint32_t) saved_high;
	b.check = b.high ^ HIGH_CHECK;
	LP_SaveWrite(LP_SAVE_OFF_HIGH, &b, sizeof b);
}
#endif

static unsigned ReadInput(void)
{
#ifdef LP_AUTOPILOT
	/* The pad is bypassed entirely; see platform/lp_autopilot.c. */
	return LP_AutopilotInput();
#else
	uint16_t held = LP_PadHeld();
	uint16_t edges = LP_PadEdges();
	unsigned in = 0;

	// Edges that arrive on a field the governor does not run a tic on
	// would otherwise be read, cleared and thrown away. On Beginner that is
	// most fields, which is why the title's difficulty could not be cycled
	// on hardware: the press was seen by the platform and never reached the
	// game. They are held here until a tic actually consumes them.
	pending_edges |= edges;
	edges = pending_edges;

	if (held & GAMEPAD_BTN_UP)
		in |= SHAMUS_IN_UP;
	if (held & GAMEPAD_BTN_DOWN)
		in |= SHAMUS_IN_DOWN;
	if (held & GAMEPAD_BTN_LEFT)
		in |= SHAMUS_IN_LEFT;
	if (held & GAMEPAD_BTN_RIGHT)
		in |= SHAMUS_IN_RIGHT;

	// **A is held, not edged.** It used to be edge-triggered so that holding
	// it would not empty the three-slot bullet pool in three frames -- but
	// the core now implements the original's own answer to that, the $1A
	// latch in sub_B209, which only lets a new shot go when the stick's
	// direction changes.
	//
	// Edging it here broke two things the original does with a *held* fire:
	// the player is meant to stop dead while it is down, and the stick is
	// meant to aim rather than walk. Neither can work if the game sees the
	// button for one frame out of a press.
	if (held & GAMEPAD_BTN_A)
		in |= SHAMUS_IN_FIRE;
	// The title's difficulty key. Held, not edged: the core carries the
	// original's own debounce, the $85 latch.
	if (held & GAMEPAD_BTN_D)
		in |= SHAMUS_IN_SELECT;
#ifdef LP_CHEAT
	// The room tour, CHEAT=1 builds only: a shoulder graze mid-walk looks
	// exactly like a broken room transition, so shipping builds do not
	// map these at all.
	if (edges & GAMEPAD_BTN_RTRIG)
		in |= SHAMUS_IN_NEXT;
	if (edges & GAMEPAD_BTN_LTRIG)
		in |= SHAMUS_IN_PREV;
#endif

	return in;
#endif
}

int main(void)
{
	LP_TRACE(1);

	// The cartridge at one wait state instead of the BIOS's two: every
	// fetch from it a third quicker (lp_cartwait.c).
	LP_CartWaitInit();

	LP_VideoInit();

	LP_TRACE(2);

	LP_InputInit();
	LP_SoundInit();
	LP_ClockInit();
	// On a console the 2 ms interrupt can be held off by the BIOS and
	// ticks lost with it, which would run the game slow; this moves the
	// clock onto a counter that cannot lose them (lp_clock.c).
	LP_ClockCalibrate();

	LP_TRACE(3);

	// The Sticker Shock splash, the port's own, before anything of the
	// game's (platform/lp_splash.c). SPLASH=0 leaves it out.
#ifndef LP_NO_SPLASH
	LP_Splash();
#endif

	shamus_game_init(&game, DIFFICULTY);
#ifdef LP_FULLRUN
	LP_FullrunReset();
#endif
#ifdef LP_KEEP_HIGH
	HighLoad();
#endif

	LP_TRACE(4);

	// PROFILE=1 times this loop as it ships -- governor, skipped presents
	// and all -- and draws the result in the border; see lp_profile.c. In
	// any other build the LP_Profile calls below compile to nothing.
	LP_ProfileInit();

	{
		uint32_t last = LP_ClockTicks();
		int need_present = 1;

	for (;;) {
		uint32_t now, t0, t1;
		unsigned elapsed, in;
		int tics;

		// Idle at the clock's 2 ms grain rather than the frame's. On a
		// field where no tic is due there is nothing to draw either, so
		// the old shape -- compose, blit, vsync, every iteration --
		// quantized every tic to a frame boundary and threw away the
		// idle time. Waiting on the tick instead lands tics within 2 ms
		// of their due time whatever a frame costs to draw.
		while ((now = LP_ClockTicks()) == last)
			;
		t0 = LP_ProfileNow();
		elapsed = (unsigned) ((now - last) * LP_CLOCK_TICK_MS);
		in = ReadInput();
		last = now;

		// Paced on the clock, not on iterations of this loop. The
		// original free-runs and paces itself with a busy-wait plus its
		// pass's real work, so its rate is a real-time rate; counting
		// this loop's iterations assumed one per field, which composing
		// and blitting the framebuffer makes false on hardware.
#ifdef LP_FULLRUN
		// The whole game from the script (lp_fullrun.c): the elapsed
		// time 2 ms a call, so at most one tic a call, each with its
		// own input and entropy -- the run then cannot depend on what
		// a frame costs. The sound triggers of every tic are kept.
		(void) in;
		{
			unsigned ms = elapsed, sfx = 0;

			tics = 0;
			while (ms) {
				unsigned part = ms > LP_CLOCK_TICK_MS
				              ? LP_CLOCK_TICK_MS : ms;
				int t;

				ms -= part;
				t = shamus_game_field(&game, LP_FullrunInput(),
				                      LP_FullrunEntropy(), part);
				if (t <= 0)
					continue;
				tics += t;
				sfx |= game.sfx;
				if (LP_FullrunTic()) {
					// Over: the title, and the run again.
					shamus_game_init(&game, DIFFICULTY);
					LP_FullrunReset();
					sfx = 0;
					need_present = 1;
					break;
				}
			}
			if (tics > 0)
				game.sfx = sfx;
		}
#else
		tics = shamus_game_field(&game, in, LP_Entropy(), elapsed);
#endif
		if (tics > 0) {
			pending_edges = 0;
			need_present = 1;
		}
#ifdef LP_AUTOPILOT
		LP_AutopilotAdvance((unsigned) tics);
#endif

		// The original plays the theme on the title and nowhere else
		// -- sub_AAA5 is called from the title loop at $A970. Its
		// tempo follows the speed setting, because the music player
		// calls sub_AB08 and that is the same delay sub_B183 uses.
		if (game.state == SHAMUS_STATE_TITLE)
			LP_MusicStart(game.selected);
		else
			LP_MusicStop();
		// And the port's own line under it, naming the pad's buttons.
		LP_VideoTitleHint(game.state == SHAMUS_STATE_TITLE);

		// sfx accumulates what the field's tics raised and holds its
		// value across idle iterations -- read it only when a tic ran,
		// or a shot would retrigger every 2 ms until the next tic.
#ifdef LP_KEEP_HIGH
		// The score moves only in a tic.
		if (tics > 0)
			HighKeep();
#endif
		if (tics > 0) {
			// The short effects are timed in tics, as the
			// original's are: step them before this field's new
			// ones are raised.
			LP_SoundTics((unsigned) tics);
			if (game.sfx & SHAMUS_SFX_FANFARE)
				LP_SoundFanfare();
			else if (game.sfx & SHAMUS_SFX_DEATH)
				LP_SoundDeath();
			else if (game.sfx & SHAMUS_SFX_PICKUP)
				LP_SoundPickup();
			else if (game.sfx & SHAMUS_SFX_BOOM)
				LP_SoundBoom();
			else if (game.sfx & SHAMUS_SFX_SHOT)
				LP_SoundShot();
		}

		// Everything visible changes inside a game tic -- the title's
		// walker included -- so a field that ran none has nothing new
		// to show, and skipping the present also skips its vsync wait.
		// The front page already holds the newest image; the next full
		// blit overwrites the stale back page.
		t1 = LP_ProfileNow();
		LP_ProfileAdd(LP_PROF_UPDATE, t1 - t0);
		LP_ProfilePass(&game, tics);

		if (need_present) {
			LP_VideoCompose(&game.vic);
			t0 = LP_ProfileNow();
			LP_ProfileAdd(LP_PROF_COMPOSE, t0 - t1);

			LP_VideoBlit();
			t1 = LP_ProfileNow();
			LP_ProfileAdd(LP_PROF_BLIT, t1 - t0);

			LP_VideoFlip();
			t0 = LP_ProfileNow();
			LP_ProfileAdd(LP_PROF_WAIT, t0 - t1);
			LP_ProfileFrame(t0);

			need_present = 0;
		}
	}
	}

	return 0;
}
