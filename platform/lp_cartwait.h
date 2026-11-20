//
// Shamus for the Casio Loopy
//
// The cartridge at one wait state. See lp_cartwait.c.
//

#ifndef __LP_CARTWAIT_H__
#define __LP_CARTWAIT_H__

// At boot, before anything else: WCR3 0xA800 -> 0xA000. Nothing in a
// CARTWAIT=2 build, or where WCR3 does not read the BIOS's value.
void LP_CartWaitInit(void);

// Whether the cartridge is at one wait state now.
int LP_CartWaitOne(void);

#endif
