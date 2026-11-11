//
// Shamus for the Casio Loopy
//
// The Sticker Shock splash before the game (platform/lp_splash.c).
//

#ifndef __LP_SPLASH_H__
#define __LP_SPLASH_H__

// Fades the splash in, holds it two seconds and fades it out, then leaves
// the picture blank (every pixel 0, both pages) with the game's palette
// back in place. Needs the video and the clock up. Returns when done.
void LP_Splash(void);

#endif
