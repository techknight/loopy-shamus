//
// Shamus for the Casio Loopy
//
// The three kinds of enemy, and they are three genuinely different routines
// rather than one with a parameter.
//
// The port carried a single pool of four for a long time, because sub_B39F was
// the first enemy update anybody read and nothing pointed at the others.
// sub_A62D does: it tests the player against $1B,X, $2B,X and $5A,X in turn,
// three parallel arrays of seven, and sub_AFA3 fills all three on every room
// entry. The title screen names them, too -- Robo-Droid, Spiral Drones and
// Snap Jumpers are three of its eight legend entries.
//
//   $1B,X  Spiral Drone   sub_B39F   homes, one pixel, refuses one time in four
//   $2B,X  Robo-Droid     sub_AB62   travels in a direction and veers; shoots
//   $5A,X  Snap Jumper    sub_ACB1   homes one pixel, or eight in a single tic
//
// All three share the difficulty gate at $B399 and the all-or-nothing
// collision commit. Everything else about how they move is different, and the
// difference is what the three names are describing.
//

#include "shamus.h"
#include "shamus_rooms.h"

// sub_B434, which is what every enemy actually tests against -- not a single
// point. It probes ($40, $41) and that offset by eight on each axis and both,
// so an enemy is blocked by anything its eight-pixel body would touch.
//
// The port used a single point here, which let enemies sit half inside a wall.
int shamus_box_free(const shamus_vic_t *vic, int x, int y)
{
	return shamus_point_free(vic, x, y) &&
	       shamus_point_free(vic, x + SHAMUS_ENEMY_SIZE, y) &&
	       shamus_point_free(vic, x, y + SHAMUS_ENEMY_SIZE) &&
	       shamus_point_free(vic, x + SHAMUS_ENEMY_SIZE,
	                         y + SHAMUS_ENEMY_SIZE);
}

// $ABD0. The Robo-Droid's coordinates are clamped rather than wrapped, and to
// a tighter box than the playfield: 8 to $A2. A droid that reaches the edge
// stops there and keeps veering until it turns away.
static int clamp_droid(int v)
{
	if (v >= 0xA2)
		return 0xA2;
	if (v < 0x08)
		return 0x08;
	return v;
}

// Is this a frame the enemy moves on? $B399 indexed by $2A -- and $2A comes
// from the room number, so this tightens as the maze goes deeper.
static int steps_now(int difficulty, unsigned frame)
{
	if (difficulty < 0 || difficulty >= SHAMUS_SPEED_LEVELS)
		difficulty = 0;
	return (frame & shamus_speed_mask[difficulty]) == 0;
}

// --------------------------------------------------------------------------

// sub_B39F, the Spiral Drone: one pixel towards the player on each axis, with
// a one-in-four chance per axis of staying put.
//
// Both details matter. The collision test is made once on the combined new
// position and both axes commit or neither, so a drone blocked diagonally
// stops rather than sliding. And the refusal is rolled separately per axis,
// which is what makes the pursuit wander instead of tracking straight.
static void update_drone(const shamus_vic_t *vic, shamus_enemy_t *e,
                         int player_x, int player_y, int difficulty,
                         shamus_rng_t *rng, uint8_t entropy, unsigned frame)
{
	int nx = e->x, ny = e->y;

	if (!steps_now(difficulty, frame))
		return;

	if (shamus_rand(rng, entropy, (uint8_t) e->x, (uint8_t) e->y) & 0x03)
		nx += (nx >= player_x) ? -1 : 1;
	if (shamus_rand(rng, entropy, (uint8_t) e->x, (uint8_t) e->y) & 0x03)
		ny += (ny >= player_y) ? -1 : 1;

	if (shamus_box_free(vic, nx, ny)) {
		e->x = nx;
		e->y = ny;
	}
}

// sub_AB62, the Robo-Droid. It does not home at all.
//
//     LDA $39,X : TAY                     ; its own direction, 0-7
//     LDA $2B,X : ADC $B2F0,Y             ; step by the *shot* velocity table
//     LDA $32,X : ADC $B2EE,Y
//     JSR sub_B678 : AND #$07 : BNE .     ; one time in eight...
//       AND #$01 : DEC $39,X / INC $39,X  ; ...veer one step either way
//
// So it travels in a straight line at two pixels a tic on a cardinal and one
// on each axis diagonally -- the same table the bullets use -- and occasionally
// turns 45 degrees. A droid is dangerous because it shoots, not because it
// follows you.
static void update_droid(const shamus_vic_t *vic, shamus_enemy_t *e,
                         int difficulty, shamus_rng_t *rng, uint8_t entropy,
                         unsigned frame)
{
	int nx, ny;

	if (!steps_now(difficulty, frame))
		return;

	nx = clamp_droid(e->x + shamus_shot_dx[e->dir & 7]);
	ny = clamp_droid(e->y + shamus_shot_dy[e->dir & 7]);

	// $AB89: y takes a second, lower ceiling on top of the clamp, so a
	// droid never walks down over the status line.
	if (ny >= 0x98)
		ny = 0x98;

	if (!(shamus_rand(rng, entropy, (uint8_t) e->x, (uint8_t) e->y)
	      & 0x07)) {
		if (shamus_rand(rng, entropy, (uint8_t) e->x,
		                (uint8_t) e->y) & 0x01)
			--e->dir;
		else
			++e->dir;
		e->dir &= 7;
	}

	if (shamus_box_free(vic, nx, ny)) {
		e->x = nx;
		e->y = ny;
	}
}

// sub_ACB1, the Snap Jumper, and the name is the specification.
//
//     LDA #$01 : STA $68                  ; normally one step
//     JSR sub_B678 : AND #$07 : BEQ .jump
//     ...
//     .jump  LDA #$08 : STA $68           ; one time in eight, eight steps
//
// The homing inside the loop is the drone's, minus the one-in-four refusal.
// What makes it a jump rather than a fast walk is that **the collision test is
// outside the loop**: all eight pixels are travelled and only the final
// position is checked, so a jumper crosses a wall it could never walk through.
static void update_jumper(const shamus_vic_t *vic, shamus_enemy_t *e,
                          int player_x, int player_y, int difficulty,
                          shamus_rng_t *rng, uint8_t entropy, unsigned frame)
{
	int nx = e->x, ny = e->y;
	int steps, i;

	steps = (shamus_rand(rng, entropy, (uint8_t) e->x, (uint8_t) e->y)
	         & 0x07) ? 1 : SHAMUS_JUMPER_LEAP;

	for (i = 0; i < steps; ++i) {
		// The gate is inside the loop in the original ($ACCD), so a
		// jump on a slow frame travels no distance at all -- it is
		// eight refusals rather than one leap.
		if (!steps_now(difficulty, frame))
			continue;
		nx += (nx >= player_x) ? -1 : 1;
		ny += (ny >= player_y) ? -1 : 1;
	}

	if (shamus_box_free(vic, nx, ny)) {
		e->x = nx;
		e->y = ny;
	}
}

void shamus_enemy_update(const shamus_vic_t *vic, int kind, shamus_enemy_t *e,
                         int player_x, int player_y, int difficulty,
                         shamus_rng_t *rng, uint8_t entropy, unsigned frame)
{
	if (!e->alive)
		return;

	switch (kind) {
	case SHAMUS_ENEMY_DROID:
		update_droid(vic, e, difficulty, rng, entropy, frame);
		return;
	case SHAMUS_ENEMY_JUMPER:
		update_jumper(vic, e, player_x, player_y, difficulty,
		              rng, entropy, frame);
		return;
	default:
		update_drone(vic, e, player_x, player_y, difficulty,
		             rng, entropy, frame);
		return;
	}
}

// Which kinds shoot back. sub_B39F and sub_AB62 both end in sub_ADAF;
// sub_ACB1 does not, so a Snap Jumper is only ever a body to run into.
int shamus_enemy_shoots(int kind)
{
	return kind == SHAMUS_ENEMY_DRONE || kind == SHAMUS_ENEMY_DROID;
}
