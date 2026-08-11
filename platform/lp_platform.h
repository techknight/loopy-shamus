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
// Shared declarations internal to the Casio Loopy platform backend.
//

#ifndef __LP_PLATFORM_H__
#define __LP_PLATFORM_H__

// Called by whichever backend code actually waited on vblank, so that the
// timer's field counter keeps advancing. See lp_timer.c.
void Timer_CountFrame(void);

// Write a string to the debug serial port (no-op on real hardware with
// nothing attached). Used by the printf shims in lp_sys.c.
void LP_DebugPrint(const char *s);

// Sample the gamepad. Called from the timer interrupt so that presses are
// still seen while the main loop is busy drawing; see lp_video.c.
void LP_PadSample(void);

// Drive the MIDI transmitter. Called from the timer interrupt every 2ms,
// which is both the time base for the engine pulse train and the byte clock
// for SCI1; see lp_sound.c.
void LP_SoundTick(void);

// Boot-time checkpoint trace.
//
// The serial port is not a reliable early-boot channel (nothing may be
// listening, and emulators need not model the SCI at all). BM0's buffer
// control register is a harmless scratch register that emulators log on
// write, so writing marker values to it gives a trace that survives even a
// hard hang. Compiled out unless LP_TRACE_BOOT is defined.
#ifdef LP_TRACE_BOOT
#include "loopy.h"
#define LP_TRACE(n) (VDP.BM_COL_LATCH[0] = 0x100 + (n))
// Emit an arbitrary 16-bit value on the same channel.
#define LP_TRACE_RAW(v) (VDP.BM_COL_LATCH[0] = (uint16_t) (v))
#else
#define LP_TRACE(n) ((void) 0)
#define LP_TRACE_RAW(v) ((void) 0)
#endif

#endif
