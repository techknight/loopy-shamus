//
// Shamus for the Casio Loopy
//
// FULLRUN=1: the whole game played from a script. See lp_fullrun.c.
//

#ifndef __LP_FULLRUN_H__
#define __LP_FULLRUN_H__

#include <stdint.h>

// Back to the script's start, with the game's init.
void LP_FullrunReset(void);

// The next tic's input and entropy byte.
unsigned LP_FullrunInput(void);
uint8_t LP_FullrunEntropy(void);

// A tic has run. Non-zero when that was the script's last.
int LP_FullrunTic(void);

#endif
