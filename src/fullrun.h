//
// Shamus for the Casio Loopy
//
// FULLRUN: the whole game played by itself -- level one, level two and the
// Shadow's Lair -- for filming on a console. What the host's solver
// (host/fullrun.c) and the cartridge (platform/lp_fullrun.c) must agree on
// to play the same game.
//
// The core is deterministic given, for each tic, its input and its entropy
// byte (src/shamus.h, shamus_rand). The run makes both a function of the
// tic's number alone: the input from the script, the entropy from a hash.
// Fed one tic at a time, the game then plays the same on the host, under
// LoopyMSE and on a console, whatever each one's frames cost -- the frame
// timing decides only when a tic is shown, never what it does.
//

#ifndef __FULLRUN_H__
#define __FULLRUN_H__

#include <stdint.h>

// The entropy byte of tic `n` (counted from the game's init, title included).
static inline uint8_t shamus_fullrun_entropy(uint32_t n)
{
	return (uint8_t) ((n * 2654435761u) >> 24);
}

// The script: runs of one input, each a uint16_t -- the SHAMUS_IN_* bits in
// the low five, the run's length in tics above them (1 to 2047).
#define SHAMUS_FULLRUN_INPUT(step)  ((unsigned) ((step) & 0x1F))
#define SHAMUS_FULLRUN_TICS(step)   ((unsigned) ((step) >> 5))
#define SHAMUS_FULLRUN_STEP(in, n)  ((uint16_t) (((n) << 5) | ((in) & 0x1F)))
#define SHAMUS_FULLRUN_MAX_RUN      2047

#endif
