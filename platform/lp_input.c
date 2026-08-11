//
// Shamus for the Casio Loopy
//
// Gamepad backend.
//
// Sampled from the ITU1 interrupt rather than the main loop. A room change in
// Shamus redraws the whole 22x11 grid, and a press that begins and ends inside
// one would simply never be seen by a main-loop poll. The interrupt keeps
// running through the redraw.
//
// The raw VDP register is read directly, not biosvar_gamepad: the BIOS
// refreshes its copy only inside bios_vsync(), which has the same staleness
// problem in a different place.
//

#include "loopy.h"

#include "lp_platform.h"
#include "lp_platform_shamus.h"

// Note the layout READ_GAMEPAD1_RAW unpacks: detect/Start/L/R arrive in bits
// 0-3 of IO_GAMEPAD[0], but A/D/C/B are in bits 8-11 of the same register and
// the d-pad is in IO_GAMEPAD[1]. Masking the register with 0xFF and calling it
// "the buttons" silently drops all four face buttons.
static volatile uint16_t pad_held;
static volatile uint16_t pad_edges;

void LP_InputInit(void)
{
	pad_held  = 0;
	pad_edges = 0;
}

// Called from LP_ClockISR every fifth 2ms tick, i.e. at 100Hz.
void LP_PadSample(void)
{
	uint16_t now = (uint16_t) READ_GAMEPAD1_RAW;

	pad_edges |= (uint16_t) (now & ~pad_held);
	pad_held   = now;
}

// Block interrupts around a read-modify-write of the shared edge set. The
// sampler runs at 100Hz and would otherwise be free to fire between the read
// and the clear, dropping a press.
static inline uint32_t IrqBlock(void)
{
	uint32_t sr, masked;

	__asm__ __volatile__ ("stc sr,%0" : "=r" (sr));
	masked = sr | 0x000000F0;
	__asm__ __volatile__ ("ldc %0,sr" : : "r" (masked));

	return sr;
}

static inline void IrqRestore(uint32_t sr)
{
	__asm__ __volatile__ ("ldc %0,sr" : : "r" (sr));
}

uint16_t LP_PadHeld(void)
{
	return pad_held;
}

uint16_t LP_PadEdges(void)
{
	uint32_t sr = IrqBlock();
	uint16_t e  = pad_edges;

	pad_edges = 0;
	IrqRestore(sr);

	return e;
}
