//
// Shamus for the Casio Loopy
//
// Explosions: the port of sub_AC1A, sub_AC33 and sub_AC3C.
//
// Seven slots, spawned wherever a shot connects. sub_AC3C is the per-slot
// update and reads almost as a state machine already:
//
//     LDA $50,X : BEQ done          ; state 0 is a free slot
//     CMP #$01 : BNE .noSound
//       LDA $9B : BNE .noSound
//       LDA #$03 : STA $9B          ; first frame triggers the sound
//     .noSound
//     LDA $0C : AND #$03 : BNE done ; advance every fourth frame
//     JSR loc_AC6D                  ; erase at the current state
//     INC $50,X
//     LDA $50,X : CMP #$05 : BEQ .free
//     JMP loc_AC6D                  ; draw at the new state
//     .free: LDA #$00 : STA $50,X
//
// Note the sound is triggered only while the slot is in state 1, and only if
// $9B is not already set -- so simultaneous explosions make one noise, not
// seven. Drawing is XOR, like everything else, so the erase-advance-draw order
// above matters: doing it in any other order leaves fragments behind.
//

#include "shamus.h"

void shamus_explosions_clear(shamus_explosions_t *pool)
{
	int i;

	for (i = 0; i < SHAMUS_MAX_EXPLOSIONS; ++i)
		pool->e[i].state = 0;
}

void shamus_explosion_start(shamus_explosions_t *pool, int x, int y)
{
	int i;

	// sub_AC1A scans $50,X from 6 down for a zero and returns quietly if
	// there is none. No eviction, so a busy screen simply drops the
	// eighth explosion.
	for (i = 0; i < SHAMUS_MAX_EXPLOSIONS; ++i) {
		if (pool->e[i].state)
			continue;
		pool->e[i].x = x;
		pool->e[i].y = y;
		pool->e[i].state = 1;
		return;
	}
}

void shamus_explosions_update(shamus_explosions_t *pool, unsigned frame)
{
	int i;

	if (frame % SHAMUS_EXPLOSION_DIV)
		return;

	for (i = 0; i < SHAMUS_MAX_EXPLOSIONS; ++i) {
		if (!pool->e[i].state)
			continue;
		if (++pool->e[i].state >= SHAMUS_EXPLOSION_STATES)
			pool->e[i].state = 0;
	}
}
