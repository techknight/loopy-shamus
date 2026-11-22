//
// Shamus for the Casio Loopy
//
// FULLRUN=1: the whole game played by itself -- level one, level two and
// the Shadow's Lair -- from a script compiled into the cartridge, for
// filming on a console. When the script ends (a few seconds after the
// Shadow falls) the game goes back to its title and the run starts again.
//
// The script is the host solver's (host/fullrun.c), and src/fullrun.h says
// why it plays the same here as there: lp_main.c feeds the core 2 ms at a
// time, so never more than one tic a call, and each tic gets the script's
// input and entropy for its number. The frames decide only what is shown.
//

#ifdef LP_FULLRUN

#include <stdint.h>

#include "fullrun.h"
#include "fullrun_script.h"
#include "lp_fullrun.h"

#ifndef SHAMUS_FULLRUN_HAVE_SCRIPT
#error "no FULLRUN script: run make -f Makefile.host fullrun first"
#endif

static uint32_t tic_no;         // tics run since the game's init
static uint16_t step;           // the script's current run
static uint16_t left;           // tics left in it

void LP_FullrunReset(void)
{
	tic_no = 0;
	step = 0;
	left = (uint16_t) SHAMUS_FULLRUN_TICS(shamus_fullrun_script[0]);
}

unsigned LP_FullrunInput(void)
{
	return SHAMUS_FULLRUN_INPUT(shamus_fullrun_script[step]);
}

uint8_t LP_FullrunEntropy(void)
{
	return shamus_fullrun_entropy(tic_no);
}

int LP_FullrunTic(void)
{
	++tic_no;
	if (--left)
		return 0;
	if (++step >= SHAMUS_FULLRUN_STEPS)
		return 1;
	left = (uint16_t) SHAMUS_FULLRUN_TICS(shamus_fullrun_script[step]);
	return 0;
}

#endif
