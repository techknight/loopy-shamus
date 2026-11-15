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
// Free-running millisecond clock (first written for loopy-sopwith).
//

#ifndef __LP_CLOCK_H__
#define __LP_CLOCK_H__

#include <stdint.h>

// Start the hardware clock. Safe to call more than once.
void LP_ClockInit(void);

// After LP_ClockInit: on a console, move the clock onto a free-running
// counter so that interrupts the BIOS holds off cost no time. Does nothing
// under emulation, where counting interrupts is exact. See lp_clock.c.
void LP_ClockCalibrate(void);

// Whether LP_ClockCalibrate found a console and the clock runs on the
// counter.
int LP_ClockOnCounter(void);

// How many times the tick handler has run. Without loss this keeps pace
// with LP_ClockTicks(); on a console, the difference is what counting
// interrupts would have lost (the profiler's IRQ line).
uint32_t LP_ClockIsrRuns(void);

// Milliseconds since LP_ClockInit(). Counts real elapsed time whatever the
// CPU is doing, which is the whole point -- see lp_clock.c.
uint32_t LP_ClockMS(void);

// Raw compare-match ticks since LP_ClockInit(), in LP_CLOCK_TICK_MS units.
// LP_ClockMS() is this scaled; the unscaled count exists for the profiler,
// which accumulates deltas across many frames and only divides at the end.
uint32_t LP_ClockTicks(void);

// Duration of one tick. Deliberately exposed rather than assumed: this is the
// resolution of every measurement taken through LP_ClockTicks().
#define LP_CLOCK_TICK_MS 2

// PROFFINE=1 builds only: time in counts of the timer's own input, F_CPU / 8
// -- LP_CLOCK_FINE_PER_MS of them to the millisecond -- for the profiler,
// whose phases are mostly shorter than one tick. The console only: LoopyMSE
// asserts on the counter read this takes.
uint32_t LP_ClockFine(void);
#define LP_CLOCK_FINE_PER_MS 2000u

// ITU1 compare-match handler. Referenced by the vector table in boot/.
void LP_ClockISR(void);

#endif
