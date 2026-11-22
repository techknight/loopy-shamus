//
// Shamus for the Casio Loopy
//
// Declarations shared between the Loopy backend files, layered on top of the
// lifted lp_platform.h from loopy-sopwith.
//

#ifndef __LP_PLATFORM_SHAMUS_H__
#define __LP_PLATFORM_SHAMUS_H__

#include <stdint.h>

#include "shamus.h"

// ---------------------------------------------------------------------------
// Video
// ---------------------------------------------------------------------------

// The VIC-I configuration Shamus programs at $B55C: 22 columns x 11 rows of
// 8x16 character cells. See docs/HARDWARE.md.
#define VIC_COLS      22
#define VIC_ROWS      11
#define VIC_CELL_W     8
#define VIC_CELL_H    16

#define VIC_SCREEN_W  (VIC_COLS * VIC_CELL_W)  // 176
#define VIC_SCREEN_H  (VIC_ROWS * VIC_CELL_H)  // 176

// Colour stays cell-granular even though pixels do not: the VIC gives each
// 8x16 cell one foreground from the eight hires colours. The original's
// colour RAM is 22x11 and this port keeps that shape.
#define VIC_COLOUR_CELLS (VIC_COLS * VIC_ROWS)  // 242

// Loopy display, and where the 176x176 playfield sits inside it.
#define LOOPY_SCR_W  256
#define LOOPY_SCR_H  224
#define PLAYFIELD_X  ((LOOPY_SCR_W - VIC_SCREEN_W) / 2)  // 40
#define PLAYFIELD_Y  ((LOOPY_SCR_H - VIC_SCREEN_H) / 2)  // 24

void LP_VideoInit(void);
void LP_VideoClear(void);

// Presenting a frame, in two halves: the pending bands to the back page, then
// the wait for vblank and the page flip.
void LP_VideoBlit(void);
void LP_VideoFlip(void);

// For the splash, which draws straight into the framebuffer in colours of its
// own. Stage `n` palette entries to be written in the next LP_VideoFlip's
// blank: pal[0] is the backdrop, pal[1..n-1] entries 1 up (eight at most).
// A null `pal` stages the game's own palette back.
void LP_VideoStagePalette(const uint16_t *pal, unsigned n);

// Mark the whole framebuffer as needing to reach both pages.
void LP_VideoTouchAll(void);

// The title's control hint under the playfield ("A:Start  D:Difficulty"),
// shown or hidden at the next LP_VideoFlip. See lp_video.c.
void LP_VideoTitleHint(int on);

// PROFILE=1 builds only: opaque text in the picture's border, for the
// profiler's readout. Framebuffer coordinates; keep x out of the playfield.
void LP_VideoBorderText(int x, int y, const char *s);

// PROFILE=1 builds only: 16-row bands blitted since boot, both pages.
uint32_t LP_VideoBlitBands(void);

// XOR eight pixels into the framebuffer, MSB leftmost -- the same operation
// the original performs on its character definitions, so drawing the same
// span twice erases it. See lp_video.c.
void LP_VideoXorSpan(int x, int y, uint8_t bits, uint8_t colour);

// The raw 8bpp surface. Full display width, since that is the VRAM stride.
uint8_t *LP_VideoFramebuffer(void);

// Resolve VIC state into the inset playfield. Non-const because the dirty
// marks are consumed: only cells changed since the last call are composed.
//
// shamus.h is included rather than forward-declared: shamus_vic_t is a typedef
// of an anonymous struct, so there is no tag to declare. Including it here is
// harmless -- the dependency runs platform -> src, which is the direction that
// keeps src/ hardware-free.
void LP_VideoCompose(shamus_vic_t *vic);

// Machine entropy for shamus_rand(): the raster position and gamepad lines,
// which are what the original summed on the VIC-20. See src/shamus.h.
uint8_t LP_Entropy(void);

// ---------------------------------------------------------------------------
// Sound
// ---------------------------------------------------------------------------

void LP_SoundInit(void);

// The original's two triggers, E and B. See platform/lp_sound.c.
void LP_SoundShot(void);
void LP_SoundBoom(void);
void LP_SoundPickup(void);

// Step the shot, explosion and pickup by `tics` game tics. The original
// steps them once a pass of its game loop (sub_A6B9 from $BA49), so they
// are timed in tics, not milliseconds. Call before raising new ones.
void LP_SoundTics(unsigned tics);

// sub_A4BC's death sound: a noise burst under a rising sweep, as long as the
// animation itself (~0.9 s).
void LP_SoundDeath(void);

// sub_A760's level-complete fanfare, as long as the bonus count-up (~3.2 s).
void LP_SoundFanfare(void);

// The title theme. Started and stopped by the main loop on the game's state.
// `speed` is $86, Beginner to Expert: the tempo follows it, because in the
// original the music player's own delay is what paces the title loop.
void LP_MusicStart(int speed);
void LP_MusicStop(void);

// ---------------------------------------------------------------------------
// Input
// ---------------------------------------------------------------------------

void LP_InputInit(void);

// Buttons currently held, as GAMEPAD_BTN_* masks.
uint16_t LP_PadHeld(void);

// Buttons that went down since the last call. Consumed by reading.
uint16_t LP_PadEdges(void);

#endif
