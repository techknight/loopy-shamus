//
// Shamus for the Casio Loopy
//
// Sound backend, over the sound driver in platform/lps.
//
// The Loopy's only sound hardware is an NEC uPD937 wavetable synth, driven
// exclusively by MIDI bytes clocked out SH-1 SCI1 at 31250 baud, transmit
// only. There is no CPU-programmable PCM path, so the VIC's three pulse voices
// and its noise channel cannot be reproduced as waveforms -- only approximated
// with the fixed presets baked into Casio's ROM. See docs/AUDIO.md.
//
// The original's triggers are two zero-page bytes, both already identified:
//
//     $9E = 5   set when the player fires (loc_B267)
//     $9B = 3   set by an explosion entering state 1 (sub_AC3C)
//
// and both are *counters* rather than flags: $A6E0 walks $9E down, writing a
// descending pitch to OSC1 and OSC2 as it goes, which is what makes the shot a
// falling zap rather than a beep. The port keeps that shape.
//

#include "loopy.h"

#include "lp_platform.h"
#include "lp_platform_shamus.h"
#include "lp_clock.h"

#include "lps.h"

#include "shamus_music.h"

// Retail census finding, from decoding the MIDI of seven
// commercial Loopy titles: effects go to MIDI channel 2 and music does not.
// Following that convention costs nothing and keeps the two from fighting over
// voice allocation.
#define SFX_CHANNEL 2

// Music goes somewhere else, following the same census: in all seven retail
// titles surveyed, effects are on channel 2 and music is not. Two channels so
// the melody and the bass do not fight over voice allocation.
#define MUSIC_MELODY_CHANNEL 0
#define MUSIC_BASS_CHANNEL 1

// Instrument choices are guesses. The uPD937's preset list is undocumented
// beyond what lps_romscan.py recovered from the wavetable ROM, and nothing in
// it is labelled -- so these are starting points to be tuned by ear, not
// recovered values.
#ifndef LPSND_SHOT_PROG
#define LPSND_SHOT_PROG 80
#endif
#ifndef LPSND_BOOM_PROG
#define LPSND_BOOM_PROG 39   /* the drum kit; the only 16-zone program */
#endif
// The pickup is the bass voice in the original (OSC1), so it borrows the
// music's bass program; the fanfare keeps the brighter one it had.
#ifndef LPSND_PICKUP_PROG
#define LPSND_PICKUP_PROG 33
#endif
#ifndef LPSND_FANFARE_PROG
#define LPSND_FANFARE_PROG 11
#endif
#ifndef LPSND_MELODY_PROG
#define LPSND_MELODY_PROG 1
#endif
#ifndef LPSND_BASS_PROG
#define LPSND_BASS_PROG 33
#endif

// The synth folds anything below MIDI note 36 up by octaves rather than
// clamping, so the descending sweep has to stay inside 36..96 or it wraps
// audibly instead of falling.
#define SWEEP_TOP 72
#define SWEEP_BOTTOM 40

static int sound_ready;

// Mirrors of the original's counters, in game tics. sub_A6B9, which plays
// and steps all three, is called once a pass of the game loop ($BA49), so
// each effect lasts five tics -- about a third of a second on Beginner.
// They were stepped by the 2 ms clock until 2026-11-21, which cut each to
// 6-10 ms; the owner heard the pickup as wrong on the console. The main
// loop steps them now (LP_SoundTics) and the 2 ms tick only plays them, so
// the main loop is their one writer.
#define EFFECT_TICS 5
static volatile uint8_t shot_ticks;   /* $9E, 5 down to 1 */
static volatile uint8_t boom_ticks;   /* $9B, 3 up to 9: five tics left */
static volatile uint8_t pickup_ticks; /* $A1, 5 down to 1 */

// The pitches, from the cartridge's oscillator values by
// tools/extract_music.py's conversion at its recorded tuning (the one the
// title theme uses), an octave up: both lie below MIDI 36, where this synth
// folds a note up an octave itself. Indexed by the counter.
//
//   pickup: OSC1 = $B6 + $A1, $BB..$B7 = MIDI 34 34 34 34 33, a low buzz
//           whose whole slide is under a semitone, so the ear takes it
//           for one note; rounded, its last step became a second note
//           struck, which the owner heard on the console (2026-11-22).
//           One note, held for the five tics.
//   shot:   OSC1 = $96 + 8 * $9E, $BE..$9E = MIDI 35 33 31 30 28, the
//           falling zap (OSC2 doubles it higher, falling only two
//           semitones; one channel plays the voice that carries the fall)
static const uint8_t pickup_note[EFFECT_TICS + 1] = { 0, 46, 46, 46, 46, 46 };
static const uint8_t shot_note[EFFECT_TICS + 1] = { 0, 40, 42, 43, 45, 47 };

// sub_A4BC, the death. Its loop runs X from 0 to 255, and each pass writes
// the RNG (sub_B678) to VIC_NOISE and X to OSC2 and OSC3, then redraws the
// player three times, which is what paces it: 905k cycles in all, 0.885 s,
// 442 ticks of the 2 ms clock. So:
//
// - All the way through, noise: a random byte each pass, whose bit 7 turns
//   the noise voice on or off and whose rest is its pitch -- a crackle that
//   stutters. Here a random value every DEATH_NOISE_EVERY ticks strikes the
//   explosion's drum (the same noise voice in the original) at a random
//   pitch within its zone, or silences it.
// - For the first half nothing else: X below $80 leaves OSC2 and OSC3 off.
// - From $80 a tone, OSC2 = X: its divisor falls by one a pass, so the pitch
//   creeps up an octave over the first quarter-second and then races up
//   four more in the last tenth. death_sweep[] is that pitch, by
//   tools/extract_music.py's conversion at its recorded tuning, cut off
//   above MIDI 96 where the synth stops. It is struck only when the
//   semitone changes (the pickup's lesson: a re-strike reads as a new note),
//   on the theme's program on channel 3, which nothing else uses, so the
//   noise keeps channel 2. OSC3's octave above it is left out: the MIDI
//   wire's byte a 2 ms cannot carry both voices and the noise.
//
// It was a linear climb on the drum kit for the whole 0.9 s until
// 2026-11-22.
#define DEATH_TICKS 442
#define DEATH_NOISE_EVERY 12     /* 24 ms between noise steps */
#define DEATH_TONE_EVERY 5       /* the tone changes at most every 10 ms */
#define DEATH_CHANNEL 3
#ifndef LPSND_DEATH_PROG
#define LPSND_DEATH_PROG LPSND_MELODY_PROG
#endif
static volatile uint16_t death_ticks;
static uint8_t death_tone;       /* sounding on DEATH_CHANNEL, 0 for none */
static uint8_t death_rng = 0x5A;

// OSC2 = $80 + k, as a MIDI note; 0 above the synth's range.
static const uint8_t death_sweep[128] = {
	36, 36, 36, 36, 36, 36, 36, 37, 37, 37, 37, 37, 37, 37, 38, 38,
	38, 38, 38, 38, 39, 39, 39, 39, 39, 39, 40, 40, 40, 40, 40, 40,
	41, 41, 41, 41, 41, 42, 42, 42, 42, 42, 42, 43, 43, 43, 43, 44,
	44, 44, 44, 44, 45, 45, 45, 45, 46, 46, 46, 46, 47, 47, 47, 47,
	48, 48, 48, 48, 49, 49, 49, 50, 50, 50, 51, 51, 51, 52, 52, 52,
	53, 53, 53, 54, 54, 54, 55, 55, 56, 56, 57, 57, 58, 58, 59, 59,
	60, 60, 61, 61, 62, 63, 63, 64, 65, 65, 66, 67, 68, 69, 70, 71,
	72, 73, 74, 75, 77, 78, 80, 82, 84, 86, 89, 92, 96,  0,  0,  0,
};

// sub_A760's fanfare sweeps three oscillators in contrary motion for its
// measured 3.24 s. One MIDI channel cannot do contrary motion; a rising
// two-note trill across the span is the approximation, and it reads as the
// tally it is. 1620 ticks of the 2 ms clock.
#define FANFARE_TICKS 1620
static volatile uint16_t fanfare_ticks;

static uint8_t cur_note;
static uint8_t cur_prog;

void LP_SoundInit(void)
{
	lps_config_t cfg;

	// Field by field rather than an initialiser macro: at -Os the macro can
	// compile to a memcpy, and this ROM links without a full libc.
	cfg.mode = LPS_MODE_4CH;
	cfg.plan = LPS_PLAN_SFX_ONLY;
	cfg.music_chmask = (uint8_t) ((1u << MUSIC_MELODY_CHANNEL) |
	                              (1u << MUSIC_BASS_CHANNEL));
	cfg.sfx_chmask = (uint8_t) (1u << SFX_CHANNEL);
	cfg.use_internal_clock = 0;   /* ITU1 is already running; see below */
	cfg.vol_group0 = LPS_VOL_100;
	cfg.vol_group1 = LPS_VOL_100;

	sound_ready = (LPS_Init(&cfg) == LPS_OK);
	cur_prog = 0xFF;

	// The music channels get their program once and keep it: a program
	// change silences a channel for about 6 ms and resets its voice
	// allocation, which is not something to do mid-tune.
	if (sound_ready) {
		LPS_Program(MUSIC_MELODY_CHANNEL, LPSND_MELODY_PROG);
		LPS_Program(MUSIC_BASS_CHANNEL, LPSND_BASS_PROG);
		LPS_Program(DEATH_CHANNEL, LPSND_DEATH_PROG);
	}
}

void LP_SoundShot(void)
{
	shot_ticks = EFFECT_TICS;    /* $B27B: $9E = 5 */
}

// $A1 = 5, raised by sub_B46A and sub_B502 -- both collectables use the same
// trigger. Like the others this is a counter, not a call into the synth:
// LP_SoundTick owns the MIDI channel. A key raises nothing: loc_A528 sets
// its bit and jumps to the repaint, and the original is silent there too.
void LP_SoundPickup(void)
{
	if (!pickup_ticks)
		pickup_ticks = EFFECT_TICS;
}

void LP_SoundBoom(void)
{
	// sub_AC3C sets $9B only if it is already clear, so simultaneous
	// explosions make one noise rather than seven. Same here. ($9B = 3,
	// counted up to 9 at a step a tic: five tics of noise.)
	if (!boom_ticks)
		boom_ticks = EFFECT_TICS;
}

void LP_SoundTics(unsigned tics)
{
	// sub_A6B9 plays the value a trigger set before stepping it, at the
	// end of the same pass; here a value plays across the tic that follows
	// and is stepped as the next one runs, which sounds each for the same
	// one tic.
	uint8_t n = (uint8_t) (tics > EFFECT_TICS ? EFFECT_TICS : tics);

	shot_ticks = (uint8_t) (shot_ticks > n ? shot_ticks - n : 0);
	boom_ticks = (uint8_t) (boom_ticks > n ? boom_ticks - n : 0);
	pickup_ticks = (uint8_t) (pickup_ticks > n ? pickup_ticks - n : 0);
}

void LP_SoundDeath(void)
{
	death_ticks = DEATH_TICKS;
}

void LP_SoundFanfare(void)
{
	fanfare_ticks = FANFARE_TICKS;
}

static void SetProgram(uint8_t prog)
{
	// A program change is destructive -- it silences the whole channel for
	// around 6ms and resets voice allocation -- so it is worth avoiding
	// when the sound has not actually changed.
	if (prog == cur_prog)
		return;
	LPS_Program(SFX_CHANNEL, prog);
	cur_prog = prog;
}

static void NoteOff(void)
{
	if (cur_note) {
		LPS_NoteOff(SFX_CHANNEL, cur_note);
		cur_note = 0;
	}
}

static void NoteOn(uint8_t note)
{
	NoteOff();
	LPS_NoteOn(SFX_CHANNEL, note);
	cur_note = note;
}

// ---------------------------------------------------------------------------
// The title theme
// ---------------------------------------------------------------------------
//
// sub_AAA5 is the original's player, called once a frame from the title loop
// at $A970. It walks the 44-note table at $A706 with $9F as the position,
// holding each note three ticks -- seven at positions $1A, $1F and $24 -- and
// starting over at the end, 144 ticks to the loop. (Four and eight, 188,
// until 2026-11-21: the note frame sets $82 to 1, so its & 3 test comes round
// after three passes. And the held notes were taken as $1B, $20 and $25, the
// values the code compares $9F with, until 2026-11-22: $9F already points
// past the sounding note. VICE traces of the player settled both; the owner
// heard each on the console.)
//
// The pitches come from src/shamus_music.h as MIDI notes; see
// tools/extract_music.py for the constant that converts a VIC oscillator value
// into a frequency and how it was pinned against a recording.
//
// Byte 0 goes to OSC3 as well as OSC2, and OSC3 runs at twice OSC2's rate, so
// the melody sounds in octaves on the VIC. The melody channel plays both
// (program 1 has six notes of polyphony on channel 0).
//
// What is *not* reproduced is the original's decay: it ramps the VIC's volume
// register down across a note's ticks, and this synth has no volume
// control worth the name -- CC 7 is ignored, velocity is binary. A note here
// is a flat gate for the note's length, which is the honest approximation
// rather than a pretend one.

static volatile int music_on;
static uint16_t music_pos;      /* $9F */
static uint16_t music_ticks;    /* ticks left on the current note */
static uint8_t music_melody;    /* sounding notes, 0 for none: OSC2 */
static uint8_t music_octave;    /* OSC3, the melody an octave up */
static uint8_t music_bass;      /* OSC1 */

// The tempo follows the speed setting, because in the original it cannot do
// anything else: sub_AAA5 calls sub_AB08 on a note frame and jumps to
// sub_B183 on a decay frame, and both spin ($86 EOR 3) * 8 iterations. The
// music *is* the title loop's clock.
//
// This was fixed at one rate on the assumption that keeping the tempo off the
// speed setting was the safer choice. On hardware it meant Beginner sounded
// like Expert.
//
// LP_SoundTick runs every 2 ms. The song advances once per title-loop pass,
// and a title pass is a per-setting whole number of NTSC fields
// (shamus_title_fields, measured) -- so the div is that period in 2 ms
// ticks: 25/17/17/8 for the four settings. The tempo jumping when the
// difficulty is toggled is the original's behaviour, not a bug.
static uint8_t music_div = 25;

// Every note of the table is struck, a repeat of the one sounding included.
// The original restarts its volume ramp on each note frame, so two equal
// pitches in a row are heard as two notes; holding the first through the
// second merged positions 1 and 2 (both $E4) and the opening phrase played
// six notes for seven, which the owner heard on the console (2026-11-21).
static void MusicNote(uint8_t chan, uint8_t *cur, uint8_t want)
{
	if (*cur) {
		LPS_NoteOff(chan, *cur);
		*cur = 0;
	}
	if (want) {
		LPS_NoteOn(chan, want);
		*cur = want;
	}
}

void LP_MusicStart(int speed)
{
	// Title pass period in ms is fields * 16.965 (261 NTSC lines of 65
	// cycles at 1.022727 MHz); +half divisor rounds to nearest 2 ms tick.
	unsigned fields = shamus_title_fields[speed & 3];
	unsigned period_us = fields * 16965u * 1000u / 1023u;
	unsigned div = (period_us + LP_CLOCK_TICK_MS * 500u) /
	               (LP_CLOCK_TICK_MS * 1000u);

	if (div < 1)
		div = 1;
	music_div = (uint8_t) div;

	if (music_on)
		return;
	music_pos = 0;
	music_ticks = 0;
	music_on = 1;
}

void LP_MusicStop(void)
{
	uint32_t sr;

	// Called every iteration of the main loop outside the title, so the
	// common case must cost nothing.
	if (!music_on && !music_melody && !music_octave && !music_bass)
		return;

	// The one place the main line calls into the sound driver; everything
	// else runs inside the 500 Hz tick. The driver's MIDI queue has no
	// lock of its own, so a tick landing inside these note-offs would
	// interleave its bytes with theirs and leave a note droning.
	sr = LP_IrqBlock();
	music_on = 0;
	MusicNote(MUSIC_MELODY_CHANNEL, &music_melody, 0);
	MusicNote(MUSIC_MELODY_CHANNEL, &music_octave, 0);
	MusicNote(MUSIC_BASS_CHANNEL, &music_bass, 0);
	LP_IrqRestore(sr);
}

static void MusicTick(void)
{
	static uint8_t sub;
	const shamus_note_t *n;

	if (!music_on)
		return;

	if (++sub < music_div)
		return;
	sub = 0;

	if (music_ticks) {
		--music_ticks;
		return;
	}

	if (music_pos >= SHAMUS_MUSIC_NOTES)
		music_pos = 0;          /* $FF ends the song; $9F resets */

	n = &shamus_music[music_pos];
	MusicNote(MUSIC_MELODY_CHANNEL, &music_melody, n->melody);
	MusicNote(MUSIC_MELODY_CHANNEL, &music_octave,
	          (uint8_t) (n->melody ? n->melody + 12 : 0));
	MusicNote(MUSIC_BASS_CHANNEL, &music_bass, n->bass);

	music_ticks = SHAMUS_MUSIC_TICKS_SHORT - 1;
	{
		unsigned i;

		for (i = 0; i < sizeof shamus_music_held; ++i) {
			if (shamus_music_held[i] == music_pos) {
				music_ticks = SHAMUS_MUSIC_TICKS_LONG - 1;
				break;
			}
		}
	}
	++music_pos;
}

static void EffectsTick(void);

// Called from LP_ClockISR every 2ms. Must stay O(1) and must never poll: an
// SCI TDRE poll cannot work under emulation, where register reads return 0.
//
// `ticks` is the time that has passed, in 2 ms ticks. On a console the
// handler can be held off past a tick (inside bios_vsync, worst of all) and
// then this call stands for two; the music and the effects step once for
// each, so their tempo is the clock's and not the interrupt's. The MIDI
// byte clock still moves one byte a call -- two back to back would overrun
// SCI1 -- and the queue takes up the difference.
void LP_SoundTick(unsigned ticks)
{
	if (!sound_ready || !ticks)
		return;

	// Drive the library's byte clock. LPS_Tick moves exactly one MIDI byte
	// per call, which at 2ms is comfortably slower than the 320us SCI1
	// needs to shift one out -- so it never has to wait on TDRE.
	LPS_Tick((uint16_t) (ticks * LP_CLOCK_TICK_MS));

	do {
		MusicTick();
		EffectsTick();
	} while (--ticks);
}

// One 2 ms step of the sound effects.
static void EffectsTick(void)
{

	// The fanfare outranks everything: nothing else is running while
	// sub_A760 counts the bonus.
	if (fanfare_ticks) {
		// A rising trill: the base climbs bottom-to-top across the
		// span, alternating with a note a fifth up every 32 ms.
		unsigned gone = FANFARE_TICKS - fanfare_ticks;
		uint8_t base = (uint8_t)
		    (SWEEP_BOTTOM + gone * (SWEEP_TOP - 7 - SWEEP_BOTTOM)
		                    / FANFARE_TICKS);
		uint8_t note = (uint8_t)
		    (base + (((gone >> 4) & 1) ? 7 : 0));

		SetProgram(LPSND_FANFARE_PROG);
		if (note != cur_note)
			NoteOn(note);
		if (--fanfare_ticks == 0)
			NoteOff();
		return;
	}

	// The death outranks everything else: nothing else is audible while
	// sub_A4BC runs, because nothing else is running.
	if (death_ticks) {
		unsigned gone = DEATH_TICKS - death_ticks;
		unsigned x = gone * 256u / DEATH_TICKS;   /* the original's X */

		if (cur_prog != LPSND_BOOM_PROG) {
			NoteOff();
			SetProgram(LPSND_BOOM_PROG);
		}
		if (gone % DEATH_NOISE_EVERY == 0) {
			// x * 5 + odd: every byte once in 256 steps.
			death_rng = (uint8_t) (death_rng * 5u + 0x3Bu);
			if (death_rng & 0x80)
				NoteOn((uint8_t) (SWEEP_BOTTOM - 1 + (death_rng & 3)));
			else
				NoteOff();
		}
		if (x >= 0x80 && gone % DEATH_TONE_EVERY == 0) {
			uint8_t want = death_sweep[x - 0x80];

			if (want != death_tone) {
				if (death_tone)
					LPS_NoteOff(DEATH_CHANNEL, death_tone);
				if (want)
					LPS_NoteOn(DEATH_CHANNEL, want);
				death_tone = want;
			}
		}
		if (--death_ticks == 0) {
			NoteOff();
			if (death_tone)
				LPS_NoteOff(DEATH_CHANNEL, death_tone);
			death_tone = 0;
		}
		return;
	}

	// The three short effects only sound here; the main loop steps them
	// (LP_SoundTics). A note is struck when the pitch or the program
	// changes, and held while it does not: the original's oscillators
	// hold a tone from one pass to the next.
	{
		uint8_t prog, note;

		// A pickup outranks both: it is the rarest event of the three
		// and the one carrying information the player cannot get any
		// other way. The explosion wins over a shot: it is the rarer
		// event and the one the player most needs to hear.
		if (pickup_ticks) {
			prog = LPSND_PICKUP_PROG;
			note = pickup_note[pickup_ticks];
		} else if (boom_ticks) {
			prog = LPSND_BOOM_PROG;
			note = SWEEP_BOTTOM;    /* one hit of the drum kit */
		} else if (shot_ticks) {
			prog = LPSND_SHOT_PROG;
			note = shot_note[shot_ticks];
		} else {
			NoteOff();
			return;
		}
		if (prog != cur_prog) {
			NoteOff();
			SetProgram(prog);
		}
		if (note != cur_note)
			NoteOn(note);
	}
}
