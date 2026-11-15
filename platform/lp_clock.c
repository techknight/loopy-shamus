//
// Copyright(C) 2026 Derek Quenneville
//
// You can redistribute and/or modify this program under the terms of the
// GNU General Public License version 2 as published by the Free Software
// Foundation, or any later version. This program is distributed WITHOUT
// ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or
// FITNESS FOR A PARTICULAR PURPOSE.
//
//
// Free-running millisecond clock, from an SH7021 ITU channel.
//
// Why this exists: the obvious way to keep time on this machine is to count
// vblanks, and that is what this port did originally. It is wrong in a way
// that is easy to miss -- such a clock only advances when something calls
// bios_vsync(), so all the CPU time spent actually drawing a frame is
// invisible to it. The game paces its 10Hz tic against that clock, so every
// tic cost 100ms of waiting *plus* however long the frame took to render,
// and the game ran measurably slower than intended without anything looking
// wrong from the inside. Counting frames against a frame-derived clock always
// reports the expected number.
//
// A hardware counter does not care what the CPU is doing, so it measures the
// render time too.
//
// Channel choice: ITU0 belongs to the BIOS, which drives BGM playback from it
// (bios_isrAutoUpdateBgm sits on its compare-match vector, and sys_bgmRunning()
// tests its start bit), so it is off limits. Channel 1 is used instead.
//
// Channel 1 rather than one of 2-4 because of the interrupt controller: the
// ITU0 and ITU1 priorities share IPRC, while 2-4 live in IPRD. LoopyMSE only
// implements IPRC, so a higher channel cannot be set up under emulation at
// all. Channel 1 works on both.
//
// Why an interrupt rather than polling: at F_CPU/8 = 2MHz the 16-bit counter
// wraps every 32.768ms, and a single frame takes longer than that to draw, so
// a polling loop would sail straight past wraps and lose time -- reintroducing
// the original bug in a subtler form. The counter is instead cleared on
// compare match, and the handler counts those.
//

#include "loopy.h"

#include "lp_clock.h"
#include "lp_platform.h"
#include "serial.h"

// Counter input is F_CPU/8, and the counter is cleared every TICK_COUNTS,
// giving an interrupt every TICK_MS.
//
// The tick was 10ms until sound was added; two things about the sound backend
// forced it down to 2ms.
//
// Sopwith's engine and hit sounds are 19-42Hz square waves. The synth cannot
// play those as notes -- it folds anything below 65Hz up by octaves -- so they
// are reproduced as a retriggered pulse train instead, and the tick is what
// times the retriggers. At 10ms the rates for plane speeds 5, 6 and 7 all
// quantise to the same value and the engine stops responding to the throttle;
// at 2ms every speed is distinct to within 3%. See lp_sound.c.
//
// The tick is also the MIDI transmit clock. At 2ms it is comfortably longer
// than the 320us it takes SCI1 to shift a byte out, so the handler can emit
// one byte per tick without ever waiting on TDRE -- which matters because a
// TDRE poll cannot work under emulation (LoopyMSE's SCI reads return 0) and
// has no business inside an interrupt handler anyway.
//
// 500 interrupts a second is around 0.3% of the CPU. The gamepad is
// deliberately left at the 100Hz it was validated at -- see PAD_DIV.
#define CLOCK_HZ     (F_CPU / 8)
#define TICK_MS      LP_CLOCK_TICK_MS
#define TICK_COUNTS  (CLOCK_HZ / (1000 / TICK_MS))

#if TICK_COUNTS > 65535
#error "TICK_COUNTS does not fit in GRA1"
#endif

// Sample the pad on every fifth tick. 10 divides by 2 exactly, so this is the
// same 100Hz the title screen input fix in lp_video.c was tested against, and
// it keeps a VDP register read out of the fast path.
#define PAD_DIV      5

#define ITU1_START   0x02 // TSTR bit 1
#define ITU2_START   0x04 // TSTR bit 2

#define TCR_CLEAR_ON_GRA 0x20 // CCLR = 01
#define TCR_CLOCK_DIV8   0x03 // CKS  = 11
#define TIER_IMIEA       0x01
#define TSR_IMFA         0x01

//
// Why counting interrupts is not enough on a console (from loopy-maniac,
// which timed it with a stopwatch).
//
// The compare-match flag is one bit. When the handler is held off past the
// next match, two ticks merge into one and the time is simply gone -- and
// the BIOS holds interrupts off for long stretches, inside bios_vsync()
// worst of all. Maniac measured over half the ticks lost while its game sat
// in the vblank wait, and almost none while it was busy drawing, so the
// loss changes with what is on the screen and no constant corrects it.
// This port's governor paces the game's tics on this clock and its present
// waits in bios_vsync(), so a lost tick here is the game running slow.
//
// So on a console the handler reads the delta of a second, free-running
// counter (ITU2 at the same F_CPU/8: no compare, no clear, no interrupt of
// its own) and turns it into ticks. A late or merged run reads a bigger
// delta and nothing is lost, unless a run is held off past a whole 16-bit
// wrap (32 ms), far beyond any blocking seen.
//
// Under LoopyMSE the interrupt count is exact (its interrupts queue, they
// do not merge) and its ITU counters do not count, so it keeps counting
// interrupts. LP_ClockCalibrate decides which.
//
// The pad sampler stays on the interrupt's own cadence, as on maniac: the
// play-tests that approved it ran at whatever cadence the console gives.
//
static volatile uint32_t clock_ticks; // TICK_MS units of time since init
static volatile uint32_t isr_runs;    // handler runs; clock_ticks if exact

// 0: counting interrupts. 1: ITU2 is counting and the next handler run
// takes its origin from it. 2: time comes from ITU2's deltas.
static volatile uint8_t hw_mode;
static uint16_t tcnt_prev;            // ITU2 at the last handler run
static uint16_t hw_rem;               // ITU2 counts short of a whole tick
#ifdef LP_PROFILE_FINE
static volatile uint32_t hw_counts;   // ITU2 counts, for LP_ClockFine
#endif

__attribute__((interrupt_handler))
void LP_ClockISR(void)
{
	static uint8_t pad_div;
	unsigned n = 1;

	// The flag must be read as 1 before it can be written back as 0.
	(void) ITU_TSR1;
	ITU_TSR1 = (uint8_t) ~TSR_IMFA;

	++isr_runs;

	if (hw_mode) {
		uint16_t t = ITU_TCNT2;

		if (hw_mode == 1) {
			// The first run takes the origin, half a tick into the
			// remainder: the handler then lands mid-tick, and the
			// jitter of its own latency cannot flip a run between
			// zero ticks and two.
			hw_rem = TICK_COUNTS / 2;
			hw_mode = 2;
		} else {
			uint16_t d = (uint16_t) (t - tcnt_prev);
			uint32_t r = (uint32_t) hw_rem + d;

#ifdef LP_PROFILE_FINE
			hw_counts += d;
#endif
			// Usually once; a merged run goes round again. No
			// divide: that would be a libgcc call in the handler.
			n = 0;
			while (r >= TICK_COUNTS) {
				r -= TICK_COUNTS;
				++n;
			}
			hw_rem = (uint16_t) r;
		}
		tcnt_prev = t;
	}

	clock_ticks += n;

	// Feed the MIDI transmitter. Deliberately O(1) with no polling: this
	// handler runs 500 times a second and must never approach TICK_MS.
	// See lp_sound.c.
	LP_SoundTick(n);

	// Sample the gamepad here too, every fifth tick. This is the only
	// place that keeps running while the main loop is busy redrawing,
	// which is what stops presses being missed during a slow redraw --
	// see lp_video.c.
	if (++pad_div >= PAD_DIV) {
		pad_div = 0;
		LP_PadSample();
	}
}

void LP_ClockInit(void)
{
	// Hold the channel stopped while it is reprogrammed.
	ITU_TSTR &= (uint8_t) ~ITU1_START;

	ITU_TCR1 = TCR_CLEAR_ON_GRA | TCR_CLOCK_DIV8;
	ITU_GRA1 = (uint16_t) (TICK_COUNTS - 1);

	// TCNT is deliberately not written. The channel is stopped and clears
	// itself on the first compare match, so at worst the very first tick
	// is short. It is also the one register LoopyMSE cannot emulate --
	// it asserts on any 16-bit access -- so touching it would make the
	// emulator unusable for no real benefit.

	(void) ITU_TSR1;
	ITU_TSR1 = (uint8_t) ~TSR_IMFA;
	ITU_TIER1 = TIER_IMIEA;

	clock_ticks = 0;

	// Priority 15, and unmask everything below it, matching what the
	// homebrew template does for the BIOS sound interrupt.
	sys_setInterruptPriority(INT_PRIO_ITU1, 0xF);
	sys_setInterruptMask(0xE);

	ITU_TSTR |= ITU1_START;
}

//
// Decide whether this is a console, and if so move the clock onto ITU2.
// Two stages, because one emulator generation defeats each single test
// (loopy-maniac's, which has run on the console since 2026-08):
//
// 1. Does the debug SCI's transmit-empty flag rise after a write? On the
//    console it does within a character time; LoopyMSE up to 0.3 reads its
//    SCI as 0 forever. (The probe sends one 0x55 out of the debug port,
//    which nothing is listening to.)
// 2. LoopyMSE 0.5 raises TDRE too, so then start ITU2 and watch it count.
//    The console's moves within a few iterations; LoopyMSE's ITU counters
//    read 0, and a clock read from a counter that never moves would stand
//    the game still, so a counter that does not count means an emulator.
//
void LP_ClockCalibrate(void)
{
	unsigned long spin;
	uint16_t t0;
	uint32_t sr;
	int moved;

	serial_begin_tx(38400);
	SCI_TDR0 = 0x55;
	SCI_SSR0 &= 0x7F;
	for (spin = 0; spin < 50000UL; spin++) {
		if (SCI_SSR0 & 0x80)
			break;
	}
	if (spin >= 50000UL)
		return;

	ITU_TSTR &= (uint8_t) ~ITU2_START;
	ITU_TCR2 = TCR_CLOCK_DIV8;
	ITU_TSTR |= ITU2_START;

	t0 = ITU_TCNT2;
	moved = 0;
	for (spin = 0; spin < 4096UL; spin++) {
		if ((uint16_t) (ITU_TCNT2 - t0) != 0) {
			moved = 1;
			break;
		}
	}
	if (!moved) {
		ITU_TSTR &= (uint8_t) ~ITU2_START;
		return;
	}

	// The next handler run takes its origin; clock_ticks carries on from
	// the interrupt count, so the clock is continuous across the switch.
	sr = LP_IrqBlock();
	hw_mode = 1;
	LP_IrqRestore(sr);
}

int LP_ClockOnCounter(void)
{
	return hw_mode != 0;
}

uint32_t LP_ClockIsrRuns(void)
{
	return isr_runs;
}

uint32_t LP_ClockMS(void)
{
	// Resolution is TICK_MS, not 1ms. That is deliberate: reading TCNT for
	// the sub-tick remainder would be more precise, but the game paces
	// itself in 100ms steps, so 2ms is already two orders of magnitude
	// finer than anything that reads this. A single volatile read also
	// avoids having to guard against the handler firing mid-read.
	return clock_ticks * TICK_MS;
}

uint32_t LP_ClockTicks(void)
{
	return clock_ticks;
}

#ifdef LP_PROFILE_FINE
uint32_t LP_ClockFine(void)
{
	uint32_t t;
	uint16_t c;
	uint8_t pending;

	// A consistent pair, and the compare-match flag: when it is up the
	// counter has wrapped and the handler has not yet counted it. The
	// flag is read on both sides of the counter and the read retried if
	// it came up in between -- read only after, a wrap between the
	// counter and the flag puts the reading a whole tick ahead, and the
	// next one comes out earlier than this one. (From loopy-pbob, which
	// found that on the console.)
	//
	// Console builds only: LoopyMSE asserts on a 16-bit access to TCNT.
	//
	// On the free-running counter (LP_ClockCalibrate), the counts the
	// handler has taken plus what ITU2 has counted since; the ticks are
	// not used, since they need not line up with ITU1's counter.
	if (hw_mode == 2) {
		uint32_t sr = LP_IrqBlock();

		t = hw_counts + (uint16_t) (ITU_TCNT2 - tcnt_prev);
		LP_IrqRestore(sr);
		return t;
	}
	do {
		t = clock_ticks;
		pending = (uint8_t) (ITU_TSR1 & TSR_IMFA);
		c = ITU_TCNT1;
	} while (t != clock_ticks
	         || pending != (uint8_t) (ITU_TSR1 & TSR_IMFA));
	if (pending)
		++t;
	return t * (uint32_t) TICK_COUNTS + c;
}
#endif
