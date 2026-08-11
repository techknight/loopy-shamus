//
// Shamus for the Casio Loopy
//
// Bullets, and the direction encoding they share with everything else that
// aims.
//
// This lives in src/ rather than in the demo's main loop because the player is
// not the only thing that shoots: sub_ADAF has enemies firing at the player
// too, choosing a direction with sub_AF85. Both need the same pool handling.
//

#include "shamus.h"

// Eight directions, 0 = up, running clockwise.
//
// Recovered rather than assumed. sub_AF85 returns 1, 3, 5 and 7 for the player
// being right-above, right-below, left-below and left-above of an object, and
// those are exactly the diagonals below. The cardinals follow from the same
// ordering, and sub_B27F indexes the eight glyphs at $B29B with the same value.
const signed char shamus_dir_dx[8] = {  0,  1,  1,  1,  0, -1, -1, -1 };
const signed char shamus_dir_dy[8] = { -1, -1,  0,  1,  1,  1,  0, -1 };

// And how far a shot actually moves, from the ten bytes at $B2EE:
//
//     FE FF 00 01 02 01 00 FF FE FF
//
// read as `$B2EE,Y` for y and `$B2F0,Y` for x -- the same run, two apart. The
// two rows below are those two windows written out.
//
// Cardinals move two pixels a frame, diagonals one on each axis. Nothing is
// normalised, so a diagonal shot covers less ground per frame than a straight
// one; that is the table, not an oversight to correct.
const signed char shamus_shot_dy[8] = { -2, -1,  0,  1,  2,  1,  0, -1 };
const signed char shamus_shot_dx[8] = {  0,  1,  2,  1,  0, -1, -2, -1 };

// The two contact tests sub_A62D runs, kept as 8-bit arithmetic because both
// of them lean on the wrap. See the declarations in shamus.h.
int shamus_shot_hits_player(int sx, int sy, int px, int py)
{
	// $A633: LDA $6D,X : SEC : SBC $0A : CMP #$06 : BCS miss
	if (((sx - px) & 0xFF) >= 0x06)
		return 0;

	// $A63A: LDA $74,X : SEC : SBC #$02 : SEC : SBC $0B : CMP #$07
	return ((sy - 2 - py) & 0xFF) < 0x07;
}

int shamus_object_hits_player(int ox, int oy, int px, int py)
{
	int a, carry;

	// $B540: LDA $0A : CLC : ADC #$08 : SBC $08 : CMP #$10 : BCS miss
	//
	// The SBC has no SEC in front of it, so it borrows unless the ADC
	// carried -- which for player coordinates inside the playfield it never
	// does. Reproduced with the carry rather than folded into a constant,
	// so that a coordinate near 255 behaves the way the 6502 would.
	a = px + 0x08;
	carry = (a > 0xFF);
	if ((((a & 0xFF) - ox - (1 - carry)) & 0xFF) >= 0x10)
		return 0;

	a = py + 0x08;
	carry = (a > 0xFF);
	return (((a & 0xFF) - oy - (1 - carry)) & 0xFF) < 0x10;
}

// sub_B2AB: the direction the stick is pointing, as one of the eight codes.
//
//     LDA $06 : EOR #$FF : AND #$9C : BEQ none
//     ... a ladder of CMPs against the sixteen bit patterns ...
//
// $9C is the four direction bits, so this is just "which way is it pushed",
// and $80 comes back when the answer is "nowhere". The player's shots go this
// way rather than along a remembered heading, which is why firing with the
// stick centred does nothing at all.
int shamus_aim_from_input(unsigned input)
{
	int up = (input & SHAMUS_IN_UP) != 0;
	int down = (input & SHAMUS_IN_DOWN) != 0;
	int left = (input & SHAMUS_IN_LEFT) != 0;
	int right = (input & SHAMUS_IN_RIGHT) != 0;

	if (up && right)
		return 1;
	if (down && right)
		return 3;
	if (down && left)
		return 5;
	if (up && left)
		return 7;
	if (up)
		return 0;
	if (right)
		return 2;
	if (down)
		return 4;
	if (left)
		return 6;
	return SHAMUS_AIM_NONE;
}

int shamus_aim_dir(int from_x, int from_y, int to_x, int to_y)
{
	int dx = to_x - from_x;
	int dy = to_y - from_y;

	// This is the whole of sub_ADAF's direction choice, not just sub_AF85.
	//
	// An earlier version returned only sub_AF85's diagonals, and the play
	// test caught what that costs: enemies fired constantly and almost
	// never connected, because a homing enemy is usually *roughly aligned*
	// with its target and a diagonal shot sails past. The aligned cases are
	// the majority, not the exception.
	//
	// $ADB5: within four pixels on x, fire straight up or down (loc_ADD2
	// returns 0 or 4).
	if (dx > -4 && dx < 4)
		return (dy >= 0) ? 4 : 0;

	// $ADBD: within four pixels on y, fire left or right (loc_ADDB returns
	// 6 or 2).
	if (dy > -4 && dy < 4)
		return (dx >= 0) ? 2 : 6;

	// Otherwise sub_AF85's diagonals. It compares the target against the
	// source and so reads slightly back to front: `LDA $0A : CMP $40` is
	// player-versus-object, with the carry deciding the branch.
	if (dx >= 0)
		return (dy >= 0) ? 3 : 1;
	return (dy >= 0) ? 5 : 7;
}

void shamus_bullets_clear(shamus_bullets_t *pool, int slots)
{
	int i;

	if (slots < 1 || slots > SHAMUS_POOL_SLOTS)
		slots = SHAMUS_POOL_SLOTS;
	pool->slots = slots;

	for (i = 0; i < SHAMUS_POOL_SLOTS; ++i)
		pool->b[i].alive = 0;
}

int shamus_bullet_fire(shamus_bullets_t *pool, int x, int y, int dir)
{
	int i;

	// loc_B267 scans for a slot whose x is zero and gives up if there is
	// none -- there is no oldest-first eviction, so a player holding fire
	// is limited by how fast their shots leave the screen.
	for (i = 0; i < pool->slots; ++i) {
		if (pool->b[i].alive)
			continue;
		pool->b[i].x = x;
		pool->b[i].y = y + 3;   // $14,X = $0B + 3
		pool->b[i].dir = dir & 7;
		pool->b[i].alive = 1;
		return 1;
	}
	return 0;
}

// The two pools have two different movers, and they differ in everything:
// step length, lifetime bounds, and where the wall test looks.
//
// sub_B2F8 / sub_B301, the player's three: the velocity table is added FOUR
// times per axis -- four literal ADCs -- so a cardinal shot covers 8 pixels a
// tic against the player's 2, and a diagonal 4 on each axis. Each axis is
// bounds-checked as it lands (sub_B34A: alive while 6 <= v < 166), and the
// wall test reads ($08,$09), which the mover has just set to (x+4, y+3).
//
// The port stepped both pools once by the table, which is why a player could
// jog alongside their own bullet all the way across a room. Found on real
// hardware, confirmed in the listing.
void shamus_player_shots_update(shamus_bullets_t *pool,
                                const shamus_vic_t *vic)
{
	int i;

	for (i = 0; i < pool->slots; ++i) {
		shamus_bullet_t *b = &pool->b[i];

		if (!b->alive)
			continue;

		b->x += 4 * shamus_shot_dx[b->dir];
		if (b->x < SHAMUS_PLAYER_SHOT_MIN ||
		    b->x >= SHAMUS_PLAYER_SHOT_MAX) {
			b->alive = 0;
			continue;
		}
		b->y += 4 * shamus_shot_dy[b->dir];
		if (b->y < SHAMUS_PLAYER_SHOT_MIN ||
		    b->y >= SHAMUS_PLAYER_SHOT_MAX) {
			b->alive = 0;
			continue;
		}
		if (!shamus_point_free(vic, b->x + 4, b->y + 3))
			b->alive = 0;
	}
}

// sub_AE40 / sub_AE4D, the enemies' seven: the table once per call (the main
// loop calls it twice a pass except in room 0 and on level one's odd frames
// -- see shamus_game_update), lifetime 5..169 ($AE63-$AE73), and a wall test
// with a genuine quirk: the JSR at $AE81 reads ($08,$09), which still hold
// the *pre-move* position the erase left there -- the (x+1, y+1) stored into
// $40/$41 just above feeds nothing. So an enemy shot dies one step after
// entering a wall, not on arrival, and that is transcribed rather than
// tidied.
void shamus_enemy_shots_update(shamus_bullets_t *pool,
                               const shamus_vic_t *vic)
{
	int i;

	for (i = 0; i < pool->slots; ++i) {
		shamus_bullet_t *b = &pool->b[i];
		int old_x, old_y;

		if (!b->alive)
			continue;

		old_x = b->x;
		old_y = b->y;
		b->x += shamus_shot_dx[b->dir];
		b->y += shamus_shot_dy[b->dir];

		if (b->x < SHAMUS_SHOT_MIN || b->x >= SHAMUS_SHOT_MAX ||
		    b->y < SHAMUS_SHOT_MIN || b->y >= SHAMUS_SHOT_MAX) {
			b->alive = 0;
			continue;
		}
		if (!shamus_point_free(vic, old_x, old_y))
			b->alive = 0;
	}
}
