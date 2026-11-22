//
// Shamus for the Casio Loopy
//
// The profiler's log in the cartridge's SRAM, PROFILE=1 builds only. From
// loopy-pbob's PROFLOG and loopy-prince's, which ended photographing the
// border one window at a time: the console session is simply played, then
// the SRAM dumped and read with tools/proflog.py.
//
// The game keeps only its high score in SRAM, in the last 16 bytes
// (lp_save.h), so the log has the rest:
//
//   0x0000  header, 32 bytes
//   0x0020  the last 16 power-ons, 16 bytes each: the ROM's checksum (which
//           build), its flags, the first window it wrote and how long it
//           ran
//   0x0120  the last 64 marks, 8 bytes each: START pressed, a game begun,
//           a life lost, a new level, back to the title
//   0x0320  windows, a ring of 52-byte records (lp_proflog.h) up to the
//           high score: 141 of them, about ten minutes of play
//
// Nothing is cleared at power-on: each one is logged as a new boot after
// the last, so turning the console off and on before the dump loses
// nothing, and the reader takes the boots apart. A log of another layout
// (another version of this file, or a fresh cart's garbage) is wiped.
//
// Every write puts its record down first and the counts that make it
// visible after, so a power cut loses at most the record being written.
// A window's write is about 90 bytes, once every four seconds or so, after
// the flip and outside every phase the readout times.
//

#ifdef LP_PROFILE

#include <string.h>

#include "loopy.h"

#include "lp_clock.h"
#include "lp_proflog.h"
#include "lp_save.h"

#define SRAM_BASE   ((volatile uint8_t *) 0x02000000)
#define LOG_END     LP_SAVE_LOG_END     // the high score is above it
#define LOG_VERSION 1

// The checksum tools/fixrom.py writes into the cartridge header: which
// build a boot was.
#define ROM_CHECKSUM (*(const volatile uint32_t *) 0x0E000008)

#define BOOT_CAP 16
#define MARK_CAP 64

typedef struct {
	char magic[4];          // "SHLG"
	uint16_t version;
	uint16_t rec;           // sizeof(lp_plog_rec_t)
	uint16_t cap;           // windows the ring holds
	uint16_t boot_cap, mark_cap;
	uint16_t tick_us;       // the clock's tick: 2000
	uint32_t boots;         // power-ons logged, ever
	uint32_t marks;         // marks logged, ever
	uint32_t count;         // windows logged, ever
	uint32_t spare;
} hdr_t;

typedef struct {
	uint32_t build;         // ROM_CHECKSUM
	uint32_t first;         // the header's count when it began
	uint32_t now;           // the clock at its last write, ticks
	uint16_t boot;          // its number, low 16 bits
	uint8_t flags;          // LP_PLOG_F_*
	uint8_t pad;
} boot_t;

typedef struct {
	uint32_t tick;
	uint16_t boot;
	uint8_t what, arg;
} mark_t;

_Static_assert(sizeof(hdr_t) == 32, "hdr_t");
_Static_assert(sizeof(boot_t) == 16, "boot_t");
_Static_assert(sizeof(mark_t) == 8, "mark_t");
_Static_assert(sizeof(lp_plog_rec_t) == 52, "lp_plog_rec_t");

#define BOOT_OFF 0x0020u
#define MARK_OFF (BOOT_OFF + BOOT_CAP * sizeof(boot_t))
#define REC_OFF  (MARK_OFF + MARK_CAP * sizeof(mark_t))
#define REC_CAP  ((LOG_END - REC_OFF) / sizeof(lp_plog_rec_t))

_Static_assert(REC_OFF == 0x0320, "layout");

static hdr_t hdr;
static boot_t me;
static int on;

static void Put(uint32_t off, const void *src, unsigned n)
{
	const uint8_t *p = (const uint8_t *) src;

	while (n--)
		SRAM_BASE[off++] = *p++;
}

static void PutBoot(void)
{
	me.now = LP_ClockTicks();
	Put(BOOT_OFF + (me.boot % BOOT_CAP) * sizeof me, &me, sizeof me);
}

void LP_PlogInit(unsigned flags)
{
	hdr_t old;
	uint8_t *p = (uint8_t *) &old;
	unsigned i;

	for (i = 0; i < sizeof old; ++i)
		p[i] = SRAM_BASE[i];

	memset(&hdr, 0, sizeof hdr);
	memcpy(hdr.magic, "SHLG", 4);
	hdr.version = LOG_VERSION;
	hdr.rec = sizeof(lp_plog_rec_t);
	hdr.cap = (uint16_t) REC_CAP;
	hdr.boot_cap = BOOT_CAP;
	hdr.mark_cap = MARK_CAP;
	hdr.tick_us = LP_CLOCK_TICK_MS * 1000;

	if (memcmp(old.magic, hdr.magic, 4) == 0
	    && old.version == hdr.version && old.rec == hdr.rec
	    && old.cap == hdr.cap && old.boot_cap == hdr.boot_cap
	    && old.mark_cap == hdr.mark_cap && old.tick_us == hdr.tick_us) {
		hdr.boots = old.boots;
		hdr.marks = old.marks;
		hdr.count = old.count;
	} else {
		for (i = 0; i < LOG_END; ++i)
			SRAM_BASE[i] = 0;
	}

	me.build = ROM_CHECKSUM;
	me.first = hdr.count;
	me.boot = (uint16_t) hdr.boots;
	me.flags = (uint8_t) flags;
	PutBoot();
	++hdr.boots;
	Put(0, &hdr, sizeof hdr);
	on = 1;
}

void LP_PlogWindow(lp_plog_rec_t *r)
{
	if (!on)
		return;
	r->boot = (uint8_t) me.boot;
	Put(REC_OFF + (hdr.count % REC_CAP) * sizeof *r, r, sizeof *r);
	++hdr.count;
	PutBoot();
	Put(0, &hdr, sizeof hdr);
}

void LP_PlogMark(int what, int arg)
{
	mark_t m;

	if (!on)
		return;
	m.tick = LP_ClockTicks();
	m.boot = me.boot;
	m.what = (uint8_t) what;
	m.arg = (uint8_t) arg;
	Put(MARK_OFF + (hdr.marks % MARK_CAP) * sizeof m, &m, sizeof m);
	++hdr.marks;
	Put(0, &hdr, sizeof hdr);
}

#endif
