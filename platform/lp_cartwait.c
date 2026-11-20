//
// Shamus for the Casio Loopy
//
// The cartridge at one wait state instead of the BIOS's two. From
// loopy-umihara (platform/lp_wcr3.c), whose test showed it safe: the
// owner's two Floopy Drives, from different manufacturing batches, both
// read the whole ROM correctly at this setting, as data and as code, and
// ran that game on it for six minutes without a fault (2026-11-15).
//
// Every instruction not in on-chip or work RAM is fetched from the
// cartridge, and at the BIOS's setting each fetch costs three bus cycles;
// at one wait state, two. loopy-umihara measured a pass of code running
// from the cartridge go from 1.84 s to 1.21 s.
//
// The BIOS writes WCR3 (0x05FFFFA6) once at reset, 0xA800: bits 12-11
// (A6LW, area 6, the cartridge ROM) are 01, two long waits. 0xA000 clears
// them to one, the fewest the SH7021 allows. The other bits (the WAIT pull-up
// and the BIOS ROM and save RAM's waits) are left as the BIOS set them.
//
// Only over the BIOS's own value: anything else is a setting this code
// does not know, and is left alone -- LoopyMSE reads 0 there, so it never
// changes under emulation. CARTWAIT=2 builds keep the BIOS's setting, for
// a cartridge that cannot keep up.
//

#include <stdint.h>

#include "lp_cartwait.h"

#define WCR3          (*(volatile uint16_t *) 0x05FFFFA6ul)
#define WCR3_BIOS     0xA800u
#define WCR3_ONE_WAIT 0xA000u

// Run from work RAM, so no cartridge fetch is in flight across the change.
__attribute__((section(".ramfunc"), noinline))
static void SetWcr3(uint16_t v)
{
	WCR3 = v;
	(void) WCR3;
}

void LP_CartWaitInit(void)
{
#ifndef LP_CARTWAIT_BIOS
	if (WCR3 == WCR3_BIOS)
		SetWcr3(WCR3_ONE_WAIT);
#endif
}

int LP_CartWaitOne(void)
{
	return WCR3 == WCR3_ONE_WAIT;
}
