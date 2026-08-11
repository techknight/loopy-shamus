//
// Shamus for the Casio Loopy
//
// Autopilot: a replay script compiled into the cartridge.
//
// Driving LoopyMSE from outside is unreliable. It reads SDL's low-level input
// queue, synthesised keys land on only a fraction of frames, and the pad is
// sampled once per field -- loopy-sopwith's notes put the hit rate at 27-53%.
// That is fine for eyeballing a screenshot and useless for answering "does
// firing make a sound", which is exactly the question that stalled Phase 7:
// six synthesised fire presses never started the game, and the silence that
// looked like an audio bug was a title screen that had never been left.
//
// So the input comes from here instead. The script is data in ROM, the pad is
// bypassed entirely, and a run is reproducible.
//
// Build with AUTOPILOT=1. The ROM is then not playable by hand, which is the
// point -- it is a test fixture, not a build to ship.
//

#include "loopy.h"

#include "lp_platform.h"
#include "lp_platform_shamus.h"

#include "shamus.h"

#ifdef LP_AUTOPILOT

typedef struct {
	uint16_t frames;   // how long to hold this input
	uint16_t input;    // SHAMUS_IN_* bits
} ap_step_t;

// `frames` counts *game tics*, not loop iterations: the script advances by
// what shamus_game_field reports, so a run is deterministic in game time
// however the platform paces or skips its frames. A one-tic FIRE step is one
// shot -- the $1A latch re-arms when the button lifts.
// A playthrough of the opening rooms: start, then explore and shoot in each,
// stepping on deliberately rather than waiting for the demo's room timer, so a
// capture lands on known rooms in a known order.
static const ap_step_t script[] = {
	{ 90, 0 },                                  /* watch the title */
	{  1, SHAMUS_IN_FIRE },                     /* start */

	/* room 0 */
	{ 25, 0 },
	{ 30, SHAMUS_IN_RIGHT },
	{  1, SHAMUS_IN_FIRE | SHAMUS_IN_RIGHT },
	{ 25, SHAMUS_IN_DOWN },
	{  1, SHAMUS_IN_FIRE },
	{ 30, SHAMUS_IN_RIGHT },
	{  1, SHAMUS_IN_FIRE | SHAMUS_IN_RIGHT },
	{ 40, 0 },
	{  1, SHAMUS_IN_NEXT },

	/* room 1 */
	{ 30, SHAMUS_IN_DOWN },
	{  1, SHAMUS_IN_FIRE | SHAMUS_IN_DOWN },
	{ 35, SHAMUS_IN_LEFT },
	{  1, SHAMUS_IN_FIRE },
	{ 40, 0 },
	{  1, SHAMUS_IN_NEXT },

	/* room 2 */
	{ 30, SHAMUS_IN_UP },
	{  1, SHAMUS_IN_FIRE | SHAMUS_IN_UP },
	{ 35, SHAMUS_IN_RIGHT },
	{  1, SHAMUS_IN_FIRE },
	{ 40, 0 },
	{  1, SHAMUS_IN_NEXT },

	/* room 3 */
	{ 30, SHAMUS_IN_LEFT },
	{  1, SHAMUS_IN_FIRE | SHAMUS_IN_LEFT },
	{ 35, SHAMUS_IN_DOWN },
	{  1, SHAMUS_IN_FIRE },
	{ 50, 0 },
	{  1, SHAMUS_IN_NEXT },

	/* room 4 */
	{ 40, SHAMUS_IN_RIGHT },
	{  1, SHAMUS_IN_FIRE },
	{ 60, 0 },
};

#define SCRIPT_STEPS ((int) (sizeof script / sizeof script[0]))

static int step;
static uint16_t held;

unsigned LP_AutopilotInput(void)
{
	return script[step].input;
}

// Called with shamus_game_field's tic count, so idle loop iterations do not
// consume the script. Loops at the end, so a long capture keeps exercising
// the same sequence rather than going quiet.
void LP_AutopilotAdvance(unsigned tics)
{
	while (tics--) {
		if (++held >= script[step].frames) {
			held = 0;
			if (++step >= SCRIPT_STEPS)
				step = 0;
		}
	}
}

#endif
