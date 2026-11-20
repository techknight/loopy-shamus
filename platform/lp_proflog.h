//
// Shamus for the Casio Loopy
//
// The profiler's log in the cartridge's SRAM, PROFILE=1 builds only: every
// window of the border readout, and the moments around it, kept across
// power-ons for a console session with no serial cable. Play, dump the SRAM,
// read it with tools/proflog.py. See lp_proflog.c.
//

#ifndef __LP_PROFLOG_H__
#define __LP_PROFLOG_H__

#include <stdint.h>

// One window of 64 presented frames. Raw counts where a ratio would lose
// something, so the reader can work out TIC, PRS and IRQ itself; big-endian
// in SRAM, as the SH-1 lays it out.
typedef struct {
	uint32_t tick;        // the clock at the window's end, ticks since boot
	uint32_t fine;        // the window's length, fine counts (2000 a ms)
	uint32_t runs;        // times the tick handler ran in it
	uint16_t ticks;       // clock ticks in it
	uint16_t fields;      // display fields in it (flip intervals rounded)
	uint16_t ph[4];       // UPD CMP BLT WAI: tenths of a ms, a frame's mean
	uint16_t max;         // MAX: the worst frame's UPD + CMP + BLT, tenths
	uint16_t wph[3];      // and that frame's own UPD, CMP, BLT
	uint16_t tics;        // game tics run
	uint16_t bands;       // 16-row bands blitted
	uint16_t gap;         // the longest time between two loop passes, ticks
	uint8_t over;         // frames whose UPD + CMP + BLT passed one field
	uint8_t multi[3];     // loop passes that ran 2, 3 and 4 (the cap) tics
	uint8_t boot;         // the power-on, low byte
	uint8_t state;        // LP_PLOG_ST_*, everything seen in the window
	uint8_t level, room;  // at the window's end
	uint8_t speed;        // Beginner 0 to Expert 3
	uint8_t enemies;      // alive at the window's end, of 21
	int8_t lives;         // in reserve; -1 once the last is gone
	uint8_t shots;        // live shots at the window's end, both sides'
	uint8_t title_frames; // frames presented on the title, of 64
	uint8_t still_frames; // and in the death animation or the fanfare
} lp_plog_rec_t;

#define LP_PLOG_ST_TITLE   0x01
#define LP_PLOG_ST_PLAY    0x02
#define LP_PLOG_ST_DYING   0x04   // the death animation
#define LP_PLOG_ST_FANFARE 0x08   // the level's bonus count-up
#define LP_PLOG_ST_SHADOW  0x10   // the roaming Shadow, or the Lair's

// The boot's flags.
#define LP_PLOG_F_FINE      0x01  // PROFFINE=1
#define LP_PLOG_F_AUTOPILOT 0x02  // AUTOPILOT=1
#define LP_PLOG_F_COUNTER   0x04  // the clock is on the free-running counter
#define LP_PLOG_F_ONEWAIT   0x08  // the cartridge at one wait state (WCR3)

// Marks: the clock at a moment worth knowing.
#define LP_PLOG_MARK_START 1      // START pressed (the stopwatch's marks)
#define LP_PLOG_MARK_GAME  2      // a game begun; arg the speed
#define LP_PLOG_MARK_TITLE 3      // back to the title; arg the level
#define LP_PLOG_MARK_DEATH 4      // a life lost; arg the room
#define LP_PLOG_MARK_LEVEL 5      // a new level (2 the Lair); arg the level

void LP_PlogInit(unsigned flags);
void LP_PlogWindow(lp_plog_rec_t *r);
void LP_PlogMark(int what, int arg);

#endif
