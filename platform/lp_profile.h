//
// Shamus for the Casio Loopy
//
// Frame-time profile of the shipping loop, PROFILE=1 builds only. See
// lp_profile.c for what is measured and how to read it.
//

#ifndef __LP_PROFILE_H__
#define __LP_PROFILE_H__

#include <stdint.h>

#include "shamus.h"

enum {
	LP_PROF_UPDATE,   // the game's tics, and the sound triggers after them
	LP_PROF_COMPOSE,  // dirty cells into the framebuffer
	LP_PROF_BLIT,     // pending bands to the back page, by DMA
	LP_PROF_WAIT,     // bios_vsync and the flip
	LP_PROF_PHASES
};

#ifdef LP_PROFILE

void LP_ProfileInit(void);

// The time now, in LP_CLOCK_FINE_PER_MS units whichever clock is behind it.
uint32_t LP_ProfileNow(void);

// Charge a span to a phase of the frame being built up.
void LP_ProfileAdd(int phase, uint32_t dt);

// A frame has been presented; `now` is the time bios_vsync returned.
void LP_ProfileFrame(uint32_t now);

// Once a pass of the main loop, after the game's update: `ran` tics. For
// the SRAM log (lp_proflog.c): what the game is doing, and its moments.
void LP_ProfilePass(const shamus_game_t *g, int ran);

#else

#define LP_ProfileInit()        ((void) 0)
#define LP_ProfileNow()         0u
#define LP_ProfileAdd(p, dt)    ((void) (dt))
#define LP_ProfileFrame(now)    ((void) (now))
#define LP_ProfilePass(g, ran)  ((void) (ran))

#endif

#endif
