//
// Shamus for the Casio Loopy
//
// The game loop, assembled from the recovered pieces in the other src/ files.
//
// This lives here rather than in platform/lp_main.c so that the host harness
// can drive it: everything below is testable without a Loopy, an emulator, or
// a gamepad. The platform layer's job is now only to map buttons onto
// SHAMUS_IN_*, hand over an entropy byte, and present the framebuffer.
//
// Drawing is XOR throughout, exactly as the original does it, so every frame is
// erase-everything, move-everything, draw-everything. Splitting that ordering
// is the single easiest way to leave fragments on the screen, and it is why
// this is one function rather than several the caller sequences itself.
//

#include "shamus.h"
#include "shamus_rooms.h"
#include "shamus_gfx.h"
#include "shamus_text.h"

// Sprites and text are white; the field is not coloured at all -- $B5A8 fills
// colour RAM with white and the walls override it.
//
// The walls' own two colours are per room and come from shamus_rooms.h. They
// were fixed at yellow and cyan here, measured off a capture of room 0, and
// that happened to be exactly right for room 0 and wrong for most of the rest:
// sub_A358 and sub_A369 pick a pair per room out of the four at $A365.
#define ROOM_COLOUR 1   /* white  */

#define SPRITE_ROWS 8

// sub_ADAF fires every eighth frame, and then only about one time in eight.
#define ENEMY_FIRE_DIV 8


// The two long passes, measured with tracepoints at $BA52 / $B985 / $B994
// across repeated deaths in VICE: sub_A4BC's death animation runs 905k
// cycles regardless of setting, and painting a room on entry ($B985-$B994)
// costs 87.5k.
//
// The room paint is instant here, so its duration is charged to the governor
// as pause debt (cycles*1000 units, like the accumulator). The death
// animation is *run* rather than charged: `dying` counts SHAMUS_DEATH_TICS
// tics (src/shamus.h), each priced at a field's worth of cycles so the
// strobe lands once a field -- 53 * 17075 = 904,975, the measured total.
#define SHAMUS_DEATH_TIC_COST 17075u
#define SHAMUS_ENTRY_PAUSE (87500u * 1000u)

// sub_A760, the level-complete fanfare: 256 iterations of add-5-and-redraw
// with the oscillators sweeping, measured at 3,317,376 cycles -- 3.24
// seconds in which the room stands frozen exactly as drawn (a VICE capture
// mid-fanfare shows the enemies still on screen) and only the score churns.
// Run as SHAMUS_FANFARE_STEPS tics of 10 points; 128 * 25917 is the
// measured total exactly.
#define SHAMUS_FANFARE_TIC_COST 25917u

// ---------------------------------------------------------------------------
// Drawing
// ---------------------------------------------------------------------------

static void draw_player(shamus_game_t *g)
{
	shamus_draw_player(&g->vic, g->player_x, g->player_y, g->frames,
	                   g->player_facing);
}

// One sprite per kind, and each is drawn by its own routine:
//
//   loc_B36A   Spiral Drone   frame table $B358, ($0C >> 1) & 3
//   sub_AB38   Robo-Droid     frame table $AB26, (~$0C >> 1) & 3 -- the EOR
//                             before the shift runs its cycle backwards
//   sub_AC91   Snap Jumper    one fixed glyph, $B791
//
// All three ask loc_B5CB for **seven** rows, not eight. The port drew eight,
// which borrowed a row from whatever follows each glyph in the ROM.
static const uint8_t *enemy_rows(const shamus_game_t *g, int kind)
{
	switch (kind) {
	case SHAMUS_ENEMY_DROID:
		return shamus_frames_AB26[((~g->frames) >> 1) & 3];
	case SHAMUS_ENEMY_JUMPER:
		return shamus_icons[SHAMUS_ICON_SNAP][0];
	default:
		return shamus_frames_B358[(g->frames >> 1) & 3];
	}
}

static void draw_enemies(shamus_game_t *g)
{
	int kind, i;

	for (kind = 0; kind < SHAMUS_ENEMY_KINDS; ++kind) {
		const uint8_t *rows = enemy_rows(g, kind);

		for (i = 0; i < g->enemy_count[kind]; ++i) {
			if (!g->enemies[kind][i].alive)
				continue;
			shamus_xor_sprite(&g->vic, g->enemies[kind][i].x,
			                  g->enemies[kind][i].y, rows,
			                  SHAMUS_ENEMY_ROWS);
		}
	}
}

static void draw_pool(shamus_game_t *g, const shamus_bullets_t *pool)
{
	int i;

	for (i = 0; i < pool->slots; ++i) {
		if (!pool->b[i].alive)
			continue;
		shamus_xor_sprite(&g->vic, pool->b[i].x, pool->b[i].y,
		                  shamus_frames_B29B[pool->b[i].dir],
		                  SPRITE_ROWS);
	}
}

// The enemies' shots are not the player's: sub_AE1B draws three thin rows,
// picking $B83E for the vertical directions and $B83B for the rest. The port
// drew both pools with the player's eight-row glyphs, which read on hardware
// as enemies firing player bullets.
static void draw_enemy_shots(shamus_game_t *g)
{
	int i;

	for (i = 0; i < g->enemy_shots.slots; ++i) {
		const shamus_bullet_t *b = &g->enemy_shots.b[i];

		if (!b->alive)
			continue;
		shamus_xor_sprite(&g->vic, b->x, b->y,
		                  shamus_enemy_shot[
		                      (b->dir == 0 || b->dir == 4)
		                          ? SHAMUS_ENEMY_SHOT_VERT
		                          : SHAMUS_ENEMY_SHOT_SIDE],
		                  SHAMUS_ENEMY_SHOT_ROWS);
	}
}

// State 1..4 selects one of the four frames the game reads from $AC64 with
// Y = state; shamus_frames_AC65 is that run minus the unused entry 0.
static void draw_booms(shamus_game_t *g)
{
	int i;

	for (i = 0; i < SHAMUS_MAX_EXPLOSIONS; ++i) {
		int st = g->booms.e[i].state;

		if (!st)
			continue;
		shamus_xor_sprite(&g->vic, g->booms.e[i].x, g->booms.e[i].y,
		                  shamus_frames_AC65[(st - 1) & 3],
		                  SPRITE_ROWS);
	}
}

static void draw_all(shamus_game_t *g)
{
	if (g->player_drawn)
		draw_player(g);
	draw_enemies(g);
	draw_pool(g, &g->player_shots);
	draw_enemy_shots(g);
	draw_booms(g);

	// The Shadow is erased and redrawn by its own update (sub_AF3A calls
	// sub_AF15 either side of moving it), so it is deliberately not here.
	// Drawing it in both places would leave it permanently erased.

	// The two collectables animate, so they belong in the per-frame pass
	// rather than being painted once with the room. sub_B46A and sub_B4C0
	// do their own erase with `DEC $0C` so that the erase uses the frame
	// the draw used; here draw_all is called twice around the tic and
	// g->frames does not move between them, which comes to the same thing.
	{
		int kind;

		for (kind = 0; kind < SHAMUS_COLLECT_KINDS; ++kind) {
			int slot = shamus_collectable_at(
			    shamus_room_record(g->level, g->room), kind);

			if (slot >= 0 && !g->taken[kind][slot])
				shamus_draw_collectable(&g->vic, kind,
				                        g->frames);
		}
	}
}

// ---------------------------------------------------------------------------
// Room setup
// ---------------------------------------------------------------------------

// The status line, from sub_A154 and loc_A389.
//
//   "Room" ($A150) at (0, 160), and the number at (8, 168) on the row below.
//   The number is hand-rolled decimal: a tens digit only above 10, then the
//   remainder -- $A185/$A192/$A19F subtract 30, 20 or 10 and print two digits,
//   otherwise sub_A17C prints one. sub_A17C is ADC #$30 to make an ASCII digit,
//   draw, advance 8.
//
//   "LEVEL" at ($32, $A0) and the level's name at ($3A, $A8), from the four
//   fragments packed end to end at $A37A: LEVEL, ONE, TWO, LAIR. loc_A389
//   skips the word "LEVEL" entirely in the Lair, so that screen reads just
//   "LAIR" rather than "LEVEL LAIR".
//
// Those two x positions used to be 72 and 80, measured off a screenshot. The
// routine says 50 and 58.
#define STATUS_Y0 160
#define STATUS_Y1 168
#define STATUS_LEVEL_X 0x32
#define STATUS_NAME_X 0x3A

static const char *const level_names[3] = { "ONE", "TWO", "LAIR" };

// The lives display, sub_A449: one life icon per remaining life, laid out from
// the paired tables at $A437 (x) and $A440 (y) -- nine positions, three
// columns of three, tucked into the top right corner of the playfield. The
// count is clamped to nine at $A44D, so a tenth life is held but not shown.
//
// Those eighteen bytes were among the ones tools/dis6502.py reported as never
// reached as code; sub_A449 is what reaches them.
#define LIVES_MAX_SHOWN 9

static const uint8_t lives_x[LIVES_MAX_SHOWN] = {
	0x98, 0xA0, 0xA8, 0x98, 0xA0, 0xA8, 0x98, 0xA0, 0xA8
};
static const uint8_t lives_y[LIVES_MAX_SHOWN] = {
	0x00, 0x00, 0x00, 0x10, 0x10, 0x10, 0x20, 0x20, 0x20
};

// The score, and the best so far, at ($70, $A0) and ($70, $A8) -- the two
// counters to the right of the level name. They were placed from the reference
// capture at x = 144 and drawn as a pair of zeroes; sub_B10E puts them at $70
// and says what they are.
#define SCORE_X 0x70

static void draw_digit(shamus_game_t *g, int x, int y, int v)
{
	shamus_draw_char(&g->vic, x, y, (char) ('0' + (v % 10)));
}

// sub_B0BF walks three BCD bytes, skips the leading zero ones, prints the
// first non-zero byte as one digit if it is below $10 and two otherwise, and
// then two digits for each byte after it. That is ordinary leading-zero
// suppression -- with the one exception that a number which is zero all the
// way through falls out at loc_B0D9 and prints a single "0".
static void draw_number(shamus_game_t *g, int x, int y, int v)
{
	int digits[6], n = 0, i;

	if (v <= 0) {
		draw_digit(g, x, y, 0);
		return;
	}
	while (v > 0 && n < 6) {
		digits[n++] = v % 10;
		v /= 10;
	}
	for (i = n - 1; i >= 0; --i, x += SHAMUS_CELL_W)
		draw_digit(g, x, y, digits[i]);
}

static void draw_score(shamus_game_t *g)
{
	draw_number(g, SCORE_X, STATUS_Y0, g->score);
	draw_number(g, SCORE_X, STATUS_Y1, g->high);
}

// sub_B134: draw (which XORs the old value away), add, take the high score if
// it has been beaten, draw again. The erase-then-draw is the reason the
// routine bothers to render before it adds anything.
static void add_score(shamus_game_t *g, int points)
{
	draw_score(g);
	g->score = (g->score + points) % SHAMUS_SCORE_WRAP;
	if (g->score > g->high)
		g->high = g->score;
	draw_score(g);
}

static void draw_lives(shamus_game_t *g)
{
	int n = g->lives, i;

	if (n <= 0)
		return;
	if (n > LIVES_MAX_SHOWN)
		n = LIVES_MAX_SHOWN;

	for (i = 0; i < n; ++i)
		shamus_draw_life(&g->vic, lives_x[i], lives_y[i]);
}

static void draw_status(shamus_game_t *g)
{
	// sub_A154 reads $59, and in the Lair sub_A07E has already overwritten
	// it with $21 -- so that level's status line reads "Room 33" the whole
	// way through, which is what the reference capture shows.
	int room = shamus_room_record(g->level, g->room);
	int level = g->level;

	shamus_draw_text(&g->vic, 0, STATUS_Y0, "Room");

	if (room >= 10) {
		draw_digit(g, 8, STATUS_Y1, room / 10);
		draw_digit(g, 16, STATUS_Y1, room % 10);
	} else {
		draw_digit(g, 8, STATUS_Y1, room);
	}

	// loc_A389 tests $9C against 2 exactly, and loc_A3AD against 0 and 1
	// with everything else falling through to "LAIR". So a level past the
	// Lair -- which walking out of its left edge produces -- reads
	// "LEVEL LAIR", and that is reproduced rather than tidied.
	if (level != SHAMUS_LEVEL_LAIR)
		shamus_draw_text(&g->vic, STATUS_LEVEL_X, STATUS_Y0, "LEVEL");
	if (level > SHAMUS_LEVEL_LAIR)
		level = SHAMUS_LEVEL_LAIR;
	shamus_draw_text(&g->vic, STATUS_NAME_X, STATUS_Y1, level_names[level]);

	draw_score(g);
	draw_lives(g);
}

// sub_B17A. Seven of each while the previous room's $9D timer is still
// running, otherwise one to eight -- capped to the seven slots that exist.
static int spawn_count(shamus_game_t *g, uint8_t entropy)
{
	int n;

	if (g->rush > 0)
		return SHAMUS_SPAWN_RUSH_SLOTS;

	n = (shamus_rand(&g->rng, entropy, 0, 0) & 0x07) + 1;
	return (n > SHAMUS_POOL_SIZE) ? SHAMUS_POOL_SIZE : n;
}

// The paint half of a room entry: what $B985-$B98E and the take path's
// sub_B57F/sub_A07E/sub_B03D produce -- a fresh framebuffer with the walls,
// doors and items of the current room.
static void paint_room(shamus_game_t *g)
{
	int record = shamus_room_record(g->level, g->room);

	// The original spends ~87.5k cycles painting a room ($B985-$B994,
	// measured); this function is instant, so the duration is charged to
	// the governor instead. Every entry beat -- walking through a door,
	// respawning, taking a key -- comes from here.
	g->pause_acc += SHAMUS_ENTRY_PAUSE;

	shamus_vic_reset(&g->vic, ROOM_COLOUR);
	shamus_install_walls(&g->vic);
	shamus_room_paint(&g->vic, record,
	                  SHAMUS_WALL_HORZ_COLOUR(record),
	                  SHAMUS_WALL_VERT_COLOUR(record));

	// sub_A32C, then loc_A1AC -- the locked doors and then the items, both
	// after the room's own walls and in that order.
	shamus_paint_doors(&g->vic, record, g->items,
	                   SHAMUS_WALL_VERT_COLOUR(record));
	shamus_draw_items(&g->vic, record, g->items);
}

// The fall-through from loc_B99A: the state both paths reset after painting.
static void room_state_tail(shamus_game_t *g)
{
	// $B9D0-$B9E3. The Shadow exists only in the Lair, and it is placed
	// afresh at (88, 88) on every room entry -- which in a one-room level
	// means every death. $B9BE clears $A0 in the same run.
	g->hits = 0;
	g->shadow_live = (g->level >= SHAMUS_LEVEL_LAIR);
	g->shadow_x = SHAMUS_LAIR_SHADOW_X;
	g->shadow_y = SHAMUS_LAIR_SHADOW_Y;

	// $B9E3: JSR sub_AF15 -- the entry draws the Shadow once, so that
	// shadow_update's opening XOR call has something to erase. Without
	// this, that "erase" paints a second Shadow at the spawn point and it
	// stands there for the rest of the fight. Found on real hardware.
	if (g->shadow_live)
		shamus_draw_lair_shadow(&g->vic, g->shadow_x, g->shadow_y);

	// $B9C2-$B9C6 clears the roaming Shadow's three bytes, so its wait
	// restarts in every room and it never follows the player through a
	// door. Walking on is a way out of it; standing still is not.
	g->roam_live = 0;
	g->roam_wait = 0;
	g->roam_stun = 0;

	// $B9EE: the enemies' speed is three shifts of the room number, so it
	// steps up every eight rooms. Not a setting, and not the difficulty the
	// title screen offers -- the maze itself sets the pace.
	g->difficulty = g->room >> 3;

	draw_status(g);

	// $B9E8, and only now -- a spawn that just ran deliberately read the
	// value this overwrites, which is the previous room's remainder.
	g->rush = SHAMUS_RUSH_FRAMES;

	g->player_drawn = 0;
}

// loc_B945, reached from every key and keyhole take: repaint and reset, but
// the jump lands at loc_B99A -- one call past sub_AFA3, the spawn. The
// pools keep whatever is alive in them. The port ran the full entry here
// for a long time, and real hardware read it immediately: every key
// collected respawned the room's enemies.
static void repaint_room(shamus_game_t *g)
{
	paint_room(g);
	room_state_tail(g);
}

static void enter_room(shamus_game_t *g, uint8_t entropy)
{
	int record = shamus_room_record(g->level, g->room);
	int i, kind;

	paint_room(g);

	shamus_bullets_clear(&g->player_shots, SHAMUS_MAX_BULLETS);
	shamus_bullets_clear(&g->enemy_shots, SHAMUS_MAX_ENEMY_SHOTS);
	shamus_explosions_clear(&g->booms);

	// Spawn, then reject any point that landed in a wall. The original's
	// zones are generous rectangles that take no account of the room's
	// geometry, so some draws do land on masonry; whether it re-rolls or
	// lets them sit there has not been read.
	// sub_AFA3: all three pools, cleared and refilled, one count each.
	//
	// Nothing spawns in the Lair -- $AFBA returns before any of it, which
	// is why that level is the Shadow and nothing else.
	//
	// This runs before room_state_tail so spawn_count still sees the
	// previous room's rush remainder, as $B991 runs before $B9E8.
	for (kind = 0; kind < SHAMUS_ENEMY_KINDS; ++kind)
		g->enemy_count[kind] = 0;

	if (g->level < SHAMUS_LEVEL_LAIR) {
		for (kind = 0; kind < SHAMUS_ENEMY_KINDS; ++kind) {
			int want = spawn_count(g, entropy);

			for (i = 0; i < want; ++i) {
				int x, y;

				if (!shamus_spawn_point(record, &g->rng,
				                        entropy, &x, &y))
					break;
				// The original does not check this; it is
				// kept because a spawn inside masonry is
				// invisible and immediately stuck.
				if (!shamus_box_free(&g->vic, x, y))
					continue;

				g->enemies[kind][g->enemy_count[kind]].x = x;
				g->enemies[kind][g->enemy_count[kind]].y = y;
				// $AFE5: a droid gets a random heading.
				g->enemies[kind][g->enemy_count[kind]].dir =
				    shamus_rand(&g->rng, entropy,
				                (uint8_t) x, (uint8_t) y) & 7;
				g->enemies[kind][g->enemy_count[kind]].alive = 1;
				++g->enemy_count[kind];
			}
		}
	}

	room_state_tail(g);
}

// ---------------------------------------------------------------------------
// Movement
// ---------------------------------------------------------------------------


// Walls are lethal, not solid.
//
// This was wrong for most of the port's life: shamus_point_free was used to
// *prevent* the player entering a wall, with per-axis sliding so it cornered
// smoothly. The original kills you for touching one. That is not a variant of
// the same rule -- it is the opposite, and it is what makes the maze dangerous
// and threading gaps the whole skill of the game.
//
// sub_B408 returns free/blocked and each caller decides what that means:
// enemies ($B434) do not move, shots ($AE81) expire, and the player dies.
//
// The sliding is gone with it. Sliding along a wall is not something the
// original lets you do, and keeping it made the port materially easier.
//
// The test point is not the player's own coordinate. $A3D6 sets $40 to
// `$0A - 1` and $41 to `$0B + 2` before calling sub_B434, and sub_B434 then
// probes four points -- ($40, $41) and the same offset by 8 on each axis and
// both. So the lethal box is the eight-pixel square one pixel left and two
// pixels below where the player is drawn. The port used to probe the four
// corners of a square at the player's own origin, which is a pixel and a bit
// off in each direction, and a pixel matters in a maze this tight.
#define WALL_PROBE_DX (-1)
#define WALL_PROBE_DY 2

static int touches_wall(const shamus_game_t *g, int x, int y)
{
	int px = x + WALL_PROBE_DX;
	int py = y + WALL_PROBE_DY;

	return !shamus_point_free(&g->vic, px, py)
	    || !shamus_point_free(&g->vic, px + SPRITE_ROWS, py)
	    || !shamus_point_free(&g->vic, px, py + SPRITE_ROWS)
	    || !shamus_point_free(&g->vic, px + SPRITE_ROWS,
	                          py + SPRITE_ROWS);
}

// And everything else that kills on contact, sub_A62D. Every enemy shot and
// every live object is tested against the player, and any overlap is fatal --
// there is no damage, no counter and no invulnerability. What made this hard
// to see is that a *different* twenty-hit counter does exist ($A0), and it
// belongs to the Shadow in the Lair; see SHAMUS_MAX_HITS.
//
// The original walks four object pools and a singleton here. This port has one
// pool of enemies so far, so it walks that; the shape is the same.
static int touches_death(const shamus_game_t *g)
{
	int i, kind;

	for (i = 0; i < g->enemy_shots.slots; ++i) {
		const shamus_bullet_t *b = &g->enemy_shots.b[i];

		if (b->alive && shamus_shot_hits_player(b->x, b->y,
		                                        g->player_x,
		                                        g->player_y))
			return 1;
	}

	// $A64B, $A65F and $A673 -- all three pools, same test.
	for (kind = 0; kind < SHAMUS_ENEMY_KINDS; ++kind) {
		for (i = 0; i < g->enemy_count[kind]; ++i) {
			if (g->enemies[kind][i].alive &&
			    shamus_object_hits_player(g->enemies[kind][i].x,
			                              g->enemies[kind][i].y,
			                              g->player_x,
			                              g->player_y))
				return 1;
		}
	}

	// $A685: the roaming Shadow, tested like any other object.
	if (g->roam_live &&
	    shamus_object_hits_player(g->roam_x, g->roam_y,
	                              g->player_x, g->player_y))
		return 1;

	// $A694: the Lair's Shadow is in that list too, but only while $9C
	// is 2.
	if (g->shadow_live &&
	    shamus_object_hits_player(g->shadow_x, g->shadow_y,
	                              g->player_x, g->player_y))
		return 1;

	return 0;
}

// Only ever used to hold the player inside a room whose neighbour does not
// exist -- see the note where it is called.
static int clamp_edge(int v, int lo, int hi)
{
	if (v < lo)
		return lo;
	if (v > hi)
		return hi;
	return v;
}

static int dir_from_delta(int dx, int dy)
{
	if (dx == 0)
		return dy < 0 ? 0 : 4;
	if (dx > 0)
		return dy < 0 ? 1 : (dy > 0 ? 3 : 2);
	return dy < 0 ? 7 : (dy > 0 ? 5 : 6);
}

// sub_B209, the input handler, and there is more in it than movement.
//
//     JSR sub_B662 : AND #$20 : BEQ fire   ; fire held -> do not move at all
//     LDA $06 : AND #$04 : BEQ -> DEC $0B twice     ; up,    two pixels
//                AND #$08 : BEQ -> INC $0B twice    ; down
//                AND #$80 : BEQ -> INC $0A twice    ; right
//                AND #$10 : BEQ -> DEC $0A twice    ; left
//
// Two things the port had wrong. The player moves **two** pixels an axis per
// tic, not one -- which makes it twice as fast as a Spiral Drone rather than
// the same speed. And **holding fire stops the player dead**: the whole
// movement block is skipped, so the stick aims the shot instead of walking.
// That is the control scheme, not an implementation detail; being able to
// walk and shoot at once makes this a different game.
//
// Both axes move together and there is no per-axis fallback, so a diagonal
// into a corner kills rather than sliding.
//
// Nothing clamps the coordinates. They used to be held inside 6..165, which is
// the bound sub_B34A puts on *enemies*; the player is meant to walk off the
// edge, and clamping was what made a 32-room game feel like one room.
static void move_player(shamus_game_t *g, unsigned input)
{
	int dx = 0, dy = 0;

	g->player_facing = shamus_player_facing(input);

	if (input & SHAMUS_IN_FIRE)
		return;                 /* $B215: aiming, not walking */

	if (input & SHAMUS_IN_LEFT)
		dx = -SHAMUS_PLAYER_STEP;
	if (input & SHAMUS_IN_RIGHT)
		dx = SHAMUS_PLAYER_STEP;
	if (input & SHAMUS_IN_UP)
		dy = -SHAMUS_PLAYER_STEP;
	if (input & SHAMUS_IN_DOWN)
		dy = SHAMUS_PLAYER_STEP;

	if (!dx && !dy)
		return;

	g->player_x += dx;
	g->player_y += dy;
	g->last_dir = dir_from_delta(dx, dy);
}

// ---------------------------------------------------------------------------
// The map
// ---------------------------------------------------------------------------

// Walking off an edge, $A3ED-$A431. The rooms are a 6-wide grid, so left and
// right step the room number by one and up and down step it by six; the player
// re-enters at the opposite edge with the other coordinate untouched.
//
// The x tests come first, so leaving through a corner takes the horizontal
// exit -- worth preserving, since it decides which room a diagonal run into a
// corner lands in.
//
// Returns non-zero if an edge was crossed, with the destination room and the
// coordinates to enter it at. The player's own state is left alone: a room
// number of -1 is a perfectly ordinary result here (room 0, walking left), so
// there is no room value free to mean "did not cross".
// The room the step is measured from is the *record*, not this port's room
// index. They are the same everywhere except the Lair, where sub_A07E has
// already overwritten $59 with $21 -- so the original's neighbours there are
// $20, $22, $1B and $27, none of which are map rooms. That matters: $20 is the
// level exit, so the Lair does have one edge that leads out of it.
static int cross_edge(const shamus_game_t *g, int *out_room,
                      int *out_x, int *out_y)
{
	int from = shamus_room_record(g->level, g->room);

	*out_room = from;
	*out_x = g->player_x;
	*out_y = g->player_y;

	if (g->player_x >= SHAMUS_EDGE_RIGHT) {
		*out_room = from + 1;
		*out_x = SHAMUS_ENTER_X_LEFT;
	} else if (g->player_x < SHAMUS_EDGE_LEFT) {
		*out_room = from - 1;
		*out_x = SHAMUS_ENTER_X_RIGHT;
	} else if (g->player_y >= SHAMUS_EDGE_BOTTOM) {
		*out_room = from + SHAMUS_MAP_W;
		*out_y = SHAMUS_ENTER_Y_TOP;
	} else if (g->player_y < SHAMUS_EDGE_TOP) {
		*out_room = from - SHAMUS_MAP_W;
		*out_y = SHAMUS_ENTER_Y_BOTTOM;
	} else {
		return 0;
	}
	return 1;
}

// ---------------------------------------------------------------------------
// Combat
// ---------------------------------------------------------------------------

// sub_ADAF, reached from the tail of sub_B39F and sub_AB62 but not sub_ACB1 --
// so drones and droids shoot and Snap Jumpers never do.
static void enemy_fire(shamus_game_t *g, uint8_t entropy)
{
	int kind, i;

	if (g->frames % ENEMY_FIRE_DIV)
		return;

	for (kind = 0; kind < SHAMUS_ENEMY_KINDS; ++kind) {
		if (!shamus_enemy_shoots(kind))
			continue;

		for (i = 0; i < g->enemy_count[kind]; ++i) {
			shamus_enemy_t *e = &g->enemies[kind][i];

			if (!e->alive)
				continue;
			if (shamus_rand(&g->rng, entropy, (uint8_t) e->x,
			                (uint8_t) e->y) & 0x07)
				continue;
			shamus_bullet_fire(&g->enemy_shots, e->x, e->y,
			                   shamus_aim_dir(e->x, e->y,
			                                  g->player_x,
			                                  g->player_y));
		}
	}
}

// $B3F9, $ABC1 and $AD07 all call sub_ABDF, and all three clear the slot and
// score on a hit. Every kind dies the same way and is worth the same.
static void resolve_hits(shamus_game_t *g)
{
	int i, j, kind;

	for (i = 0; i < g->player_shots.slots; ++i) {
		shamus_bullet_t *b = &g->player_shots.b[i];

		if (!b->alive)
			continue;

		for (kind = 0; kind < SHAMUS_ENEMY_KINDS && b->alive; ++kind) {
			for (j = 0; j < g->enemy_count[kind]; ++j) {
				shamus_enemy_t *e = &g->enemies[kind][j];

				if (!e->alive)
					continue;
				if (!shamus_objects_overlap(b->x, b->y,
				                            e->x, e->y))
					continue;
				e->alive = 0;
				shamus_explosion_start(&g->booms, e->x, e->y);
				g->sfx |= SHAMUS_SFX_BOOM;
				b->alive = 0;   /* $AC04: STA $11,X with 0 */
				add_score(g, SHAMUS_SCORE_STEP);
				break;
			}
		}
	}

	// Enemy fire used to be resolved here too, taking a hit off a
	// twenty-hit allowance. It is not a damage system: sub_A62D tests every
	// enemy shot against the player and a touch is simply fatal, which is
	// what touches_death does. The twenty-hit counter is the Shadow's
	// health, counted up by the player's shots -- see shadow_update.
}

// ---------------------------------------------------------------------------
// Collectables
// ---------------------------------------------------------------------------

// $B482-$B487, and $B525-$B52A: the lives display is erased, the life added,
// and the display redrawn. It is not deferred to the next room entry, so a
// life gained mid-room appears at once -- and since the icons are XOR-drawn,
// the erase has to happen at the *old* count.
static void gain_life(shamus_game_t *g)
{
	draw_lives(g);
	++g->lives;
	draw_lives(g);
}

// sub_B502, and the reason the thing is called a Mystery: five outcomes, two
// of which are bad, chosen by rolling `sub_B678 & 7` and rejecting 5, 6 and 7.
//
// The rejection loop matters. A naive `& 7` then `% 5` would bias the first
// three outcomes; the original retries instead, so all five are equally
// likely, and that is reproduced rather than simplified.
static void apply_mystery(shamus_game_t *g, uint8_t entropy)
{
	int roll, tries;

	for (tries = 0; tries < 64; ++tries) {
		roll = shamus_rand(&g->rng, entropy, (uint8_t) g->player_x,
		                   (uint8_t) g->player_y) & 0x07;
		if (roll < SHAMUS_MYSTERY_OUTCOMES)
			break;
		roll = -1;
	}
	if (roll < 0)
		roll = SHAMUS_MYSTERY_BONUS;    /* the loop cannot hang here */

	g->mystery_roll = roll;

	switch (roll) {
	case SHAMUS_MYSTERY_SHADOW:
		// $6B only has to reach 3, so setting it to 5 fetches the
		// roaming Shadow immediately. Strictly worse than nothing.
		g->roam_wait = SHAMUS_MYSTERY_SHADOW_WAIT;
		break;
	case SHAMUS_MYSTERY_LIFE:
		gain_life(g);
		break;
	case SHAMUS_MYSTERY_SLOW:
		g->difficulty = 0;
		break;
	case SHAMUS_MYSTERY_FASTEST:
		// $2A = 5 reaches the last entry of the $B399 table, which is
		// a mask of zero -- every enemy steps every single frame.
		g->difficulty = SHAMUS_MYSTERY_FAST;
		break;
	default:
		add_score(g, SHAMUS_SCORE_STEP * SHAMUS_MYSTERY_BONUS_CALLS);
		break;
	}
}

// sub_B46A and sub_B4C0. Both walk the same shape: if the room has one and it
// is still there, test the player against it with sub_B540, and on contact
// take it, mark the room's byte, and raise $A1.
static void collect_update(shamus_game_t *g, uint8_t entropy)
{
	int record = shamus_room_record(g->level, g->room);
	int kind;

	for (kind = 0; kind < SHAMUS_COLLECT_KINDS; ++kind) {
		int slot = shamus_collectable_at(record, kind);
		int x, y;

		if (slot < 0 || g->taken[kind][slot])
			continue;

		shamus_collectable_pos(kind, &x, &y);
		if (!shamus_object_hits_player(x, y, g->player_x, g->player_y))
			continue;

		g->taken[kind][slot] = 1;
		g->sfx |= SHAMUS_SFX_PICKUP;    /* $A1 = 5 */

		// Nothing needs erasing here. draw_all() at the top of the
		// tic already XORed it away while `taken` was still clear, and
		// the draw_all() at the bottom will skip it now that it is
		// set -- so the pair balances by itself. Erasing again here
		// would put it back on the screen for good.

		if (kind == SHAMUS_COLLECT_EXTRA)
			gain_life(g);           /* $B482-$B487 */
		else
			apply_mystery(g, entropy);
	}
}

// loc_A5C8. Room $1B's gate, and the only room-specific mechanic in the game.
//
// Three things happen here, in this order: the bars advance one step every
// eighth tic, they are painted, and the player's bullets are checked. A shot
// anywhere in the corridor between the two bars -- x from $50 to $6D -- sets
// the state to $FF and re-enters the room.
//
// $FF is not "stopped". `LDA $9A : CMP #$FF : BEQ` returns *before* the paint,
// so a frozen gate is not drawn at all, and the re-entry at $A623 repaints the
// room without it. Shooting the gate does not stop the bars; it removes them.
//
// Returns non-zero if the room needs re-entering.
static int gate_update(shamus_game_t *g)
{
	int i;

	if (shamus_room_record(g->level, g->room) != SHAMUS_GATE_ROOM) {
		g->gate = SHAMUS_GATE_IDLE;     /* $BA19 */
		return 0;
	}
	if (g->gate == SHAMUS_GATE_FROZEN)
		return 0;

	if ((g->frames & 0x07) == 0)
		g->gate = (g->gate + 1) & (SHAMUS_GATE_POSITIONS - 1);

	shamus_gate_paint(&g->vic, g->gate);

	for (i = 0; i < g->player_shots.slots; ++i) {
		if (!g->player_shots.b[i].alive)
			continue;
		if (g->player_shots.b[i].x < SHAMUS_GATE_SHOT_X0 ||
		    g->player_shots.b[i].x >= SHAMUS_GATE_SHOT_X1)
			continue;
		g->gate = SHAMUS_GATE_FROZEN;
		return 1;
	}
	return 0;
}

// ---------------------------------------------------------------------------
// The Shadow
// ---------------------------------------------------------------------------

// sub_AF3A, called from $BA46 and only while the level is the Lair.
//
//     JSR sub_AF15                        ; erase
//     LDA $A2 : ADC #$08 : CMP $0A        ; step x one pixel towards the player
//     BCC .inc : DEC $A2 : ... : INC $A2
//     LDA $A3 : CMP $0B : ...             ; and y, the same way
//     $40 = $A2 + 4 : $41 = $A3 + 2
//     LDA $A0 : CMP #$14 : BEQ .dead
//     LDA #$01 : JSR sub_ABE1 : BEQ -> INC $A0
//     JMP sub_AF15                        ; redraw
//
// One pixel a frame on each axis, no gating and no randomness: it is slow and
// it never stops. Note the `ADC #$08` on the x comparison and not on the y --
// the figure is 16 wide and 23 tall, and only the x test is corrected for
// that, so it settles half a sprite to one side.
//
// The comparison is `>=`, so when it draws level with the player on an axis it
// alternates between stepping towards and away by one. Measured in the
// original: three breakpoint runs put it at (48, 66), (79, 79) and (39, 65),
// against a player standing at (10, 66).
//
// Returns non-zero if the twentieth shot has just landed.
#define SHADOW_AIM_DX 4
#define SHADOW_AIM_DY 2
#define SHADOW_WIDTH 8

static int shadow_update(shamus_game_t *g)
{
	int i;

	if (!g->shadow_live)
		return 0;

	shamus_draw_lair_shadow(&g->vic, g->shadow_x, g->shadow_y);

	if (g->shadow_x + SHADOW_WIDTH >= g->player_x)
		--g->shadow_x;
	else
		++g->shadow_x;

	if (g->shadow_y >= g->player_y)
		--g->shadow_y;
	else
		++g->shadow_y;

	// sub_ABE1 with the Shadow in $40/$41: the player's own bullets,
	// against the same asymmetric window everything else uses. A hit is
	// consumed and explodes exactly as a hit on an enemy does.
	if (g->hits < SHAMUS_MAX_HITS) {
		for (i = 0; i < g->player_shots.slots; ++i) {
			shamus_bullet_t *b = &g->player_shots.b[i];

			if (!b->alive)
				continue;
			if (!shamus_objects_overlap(b->x, b->y,
			                            g->shadow_x + SHADOW_AIM_DX,
			                            g->shadow_y + SHADOW_AIM_DY))
				continue;
			b->alive = 0;
			shamus_explosion_start(&g->booms,
			                       g->shadow_x + SHADOW_AIM_DX,
			                       g->shadow_y + SHADOW_AIM_DY);
			g->sfx |= SHAMUS_SFX_BOOM;
			++g->hits;              /* $AF75: INC $A0 */
			break;                  /* sub_ABE1 returns on its first hit */
		}
	}

	if (g->hits >= SHAMUS_MAX_HITS)
		return 1;

	shamus_draw_lair_shadow(&g->vic, g->shadow_x, g->shadow_y);
	return 0;
}

// sub_AD1E, the Shadow that turns up in ordinary rooms. $BA20 calls it only
// while the level is *not* the Lair, so this and shadow_update() are two
// versions of the same character and never run together.
//
//     LDA $69 : BNE .alive           ; already here?
//     LDA $6B : CMP #$03 : BCC rts   ; not yet
//     LDA #$05 : STA $69 : STA $6A   ; arrive at (5, 5)
//   .alive
//     JSR sub_AD2E                   ; erase
//     LDA $6C : BNE .skip            ; stunned: do not move
//     ... two pixels towards the player on each axis ...
//   .skip
//     $40 = $69 : $41 = $6A + 2
//     LDA #$01 : JSR sub_ABE1        ; the player's own bullets
//     ... $6C nonzero -> DEC $6C, else a hit -> $6C = $2D ...
//     JMP sub_AD2E                   ; redraw
//
// It cannot be killed. A hit costs it forty-five frames and nothing else, and
// scores nothing -- sub_ABE1's hit path does not reach sub_B134. What a shot
// buys is time.
//
// Note the bullet test runs before the stun is examined, so shooting an
// already-stunned Shadow still consumes the shot and still explodes. Only the
// stun itself is gated.
static void roamer_update(shamus_game_t *g)
{
	int i;

	int hit = 0;

	if (!g->roam_live) {
		// $6B counts wraps of the global frame counter, so this is
		// three 256-frame intervals -- and since $0C is free-running
		// rather than reset per room, the first one lands at an
		// arbitrary point. The Shadow arrives somewhere between about
		// 512 and 768 frames after the player does.
		if (g->roam_wait < SHAMUS_ROAM_ARRIVES)
			return;

		// The arrival frame *only* draws. $AD2A stores the position
		// and falls straight into sub_AD2E, so the routine returns
		// before any of the moving or shooting below -- the Shadow
		// stands still for one frame as it appears.
		g->roam_live = 1;
		g->roam_x = SHAMUS_ROAM_X;
		g->roam_y = SHAMUS_ROAM_Y;
		shamus_draw_shadow(&g->vic, g->roam_x, g->roam_y, ROOM_COLOUR);
		return;
	}

	shamus_draw_shadow(&g->vic, g->roam_x, g->roam_y, ROOM_COLOUR);

	if (!g->roam_stun) {
		g->roam_x += (g->roam_x >= g->player_x) ? -SHAMUS_ROAM_STEP
		                                        : SHAMUS_ROAM_STEP;
		g->roam_y += (g->roam_y >= g->player_y) ? -SHAMUS_ROAM_STEP
		                                        : SHAMUS_ROAM_STEP;
	}

	for (i = 0; i < g->player_shots.slots; ++i) {
		shamus_bullet_t *b = &g->player_shots.b[i];

		if (!b->alive)
			continue;
		if (!shamus_objects_overlap(b->x, b->y, g->roam_x,
		                            g->roam_y + SHAMUS_ROAM_AIM_DY))
			continue;
		b->alive = 0;
		shamus_explosion_start(&g->booms, g->roam_x,
		                       g->roam_y + SHAMUS_ROAM_AIM_DY);
		g->sfx |= SHAMUS_SFX_BOOM;
		hit = 1;
		break;                  /* sub_ABE1 returns on its first hit */
	}

	// $AD92-$ADA6, and the order is the whole of it: a running stun is
	// counted down and the hit discarded, so a second shot while stunned
	// does not extend it. Only a hit that lands on an *unstunned* Shadow
	// starts the clock -- and it does not tick that same frame.
	if (g->roam_stun)
		--g->roam_stun;
	else if (hit)
		g->roam_stun = SHAMUS_ROAM_STUN;

	shamus_draw_shadow(&g->vic, g->roam_x, g->roam_y, ROOM_COLOUR);
}

// ---------------------------------------------------------------------------
// Entry points
// ---------------------------------------------------------------------------

// The title screen, laid out from sub_A8A1 rather than invented.
//
//   credits  drawn from $A7D3 at (0,0), 88 characters, wrapping every 22 --
//            four rows of 8 pixels. Green; the only green on any screen.
//   legend   eight names at $A82B.., each on its own pixel row, x = 15, with
//            an animated icon in the 15 pixels to its left.
//   player   two glyphs walking left to right along y = 162, driven by $0A and
//            wrapping at 159 ($A989-$A993).
//
// The icons are the enemies' and items' own sprites. Only the Spiral Drone is
// identified so far (loc_B36A, the $B358 set), so every icon is drawn from it
// as a placeholder -- flagged, because pairing each icon to its name needs the
// four routines sub_A9EE calls that have not been read.
#define TITLE_TEXT_X 15
#define TITLE_CREDIT_COLOUR 5   /* green */
#define TITLE_LIST_COLOUR 1     /* white */
#define TITLE_SHADOW_Y 162
#define TITLE_SHADOW_WRAP 159

static const uint8_t title_rows[8] = {
	0x30, 0x3E, 0x4A, 0x56, 0x64, 0x70, 0x7A, 0x84
};

// Icons are not drawn on their text's row. The four static ones are placed by
// sub_A8A1 at $28, $3C, $62 and $84 -- up to 8 pixels above the name beside
// them, because they are taller than the 8-row glyphs the text uses. The four
// animated ones are placed by sub_A9EE at $4A, $56, $70 and $7A, which do
// coincide with their text rows.
//
// Reproducing the offsets rather than aligning everything to the text row is
// what stops the taller icons sitting low against their names.
static const uint8_t title_icon_rows[8] = {
	0x28,  /* Keyhole,       16 rows, 8 above its text */
	0x3C,  /* Key,           12 rows, 2 above */
	0x4A,  /* Extra Life,    on its text row */
	0x56,  /* Mystery,       on its text row */
	0x62,  /* Shadow,        the player pair, 2 above */
	0x70,  /* Robo-Droid,    on its text row */
	0x7A,  /* Spiral Drones, on its text row */
	0x84   /* Snap Jumpers,  on its text row */
};

// The legend's eight names come from the cartridge, not from here. They used
// to be a hand-typed copy, and it drifted: "Robo-Droids" had lost its s, which
// is exactly the kind of error a transcribed literal makes and an extracted
// table cannot.

static const char title_credits[] =
	" Shamus by Tom Griner     (c)1983 H.E.S.     "
	" under license from   Synapse Software Inc.";

// Icon rows 0-3 and 7 come straight from the cartridge; the animated ones pick
// their frame with ($0C >> 1) & 1, as loc_AEA8 and loc_AEC4 do.
//
// Rows 4-6 are not sourced yet: Shadow reuses the player pair (sub_AD36 draws
// both, which is a real detail of the game -- the Shadow looks like you),
// Spiral Drones is the $B358 table, and Robo-Droid needs sub_AB38, unread.
static void draw_icon(shamus_game_t *g, int i, int y)
{
	int frame = (g->frames >> 1) & 1;

	switch (i) {
	case 0: case 1: case 2: case 3:
		shamus_xor_sprite(&g->vic, 0, y, shamus_icons[i][frame],
		                  shamus_icon_rows[i]);
		return;
	case 7:
		shamus_xor_sprite(&g->vic, 0, y, shamus_icons[4][frame],
		                  shamus_icon_rows[4]);
		return;
	case 4:  /* Shadow, sub_AD36 -- the same sprite that walks below */
		shamus_draw_shadow(&g->vic, 0, y, TITLE_LIST_COLOUR);
		return;
	case 5:  /* Robo-Droid, sub_AB38 */
		/* EOR #$FF before the shift, so this cycle runs backwards
		 * relative to the drone's. */
		shamus_xor_sprite(&g->vic, 0, y,
		                  shamus_frames_AB26[
		                      ((~g->frames) >> 1) & 3],
		                  SPRITE_ROWS);
		return;
	default: /* Spiral Drones, loc_B36A */
		shamus_xor_sprite(&g->vic, 0, y,
		                  shamus_frames_B358[
		                      (g->frames >> 1) & 3],
		                  SPRITE_ROWS);
		return;
	}
}

// The difficulty the title offers, sub_AA60. It reads $86, multiplies by eight
// and draws the name from the 32-byte block at $AA40 -- four names of exactly
// eight characters, which is why they are padded in the cartridge. Position is
// ($64, $90), and it is drawn twice each time it changes: once to XOR the old
// name away, once to lay the new one down.
//
// The port had "Beginner" hard-coded at (96, $92), which was right about the
// row and wrong about everything else.
#define TITLE_DIFF_X 0x64
#define TITLE_DIFF_Y 0x90
#define TITLE_DIFF_COUNT 4

static void draw_difficulty(shamus_game_t *g)
{
	shamus_draw_text(&g->vic, TITLE_DIFF_X, TITLE_DIFF_Y,
	                 shamus_difficulty_names[g->selected & 3]);
}

// Everything on the title that never changes. Drawn once, then left alone --
// XOR only has to erase what actually moves.
static void draw_title_static(shamus_game_t *g)
{
	int i;

	shamus_draw_text_wrapped(&g->vic, 0, 0, title_credits);

	for (i = 0; i < 8; ++i)
		shamus_draw_text(&g->vic, TITLE_TEXT_X, title_rows[i],
		                 shamus_item_names[i]);

	draw_difficulty(g);
}

// The parts that animate: the eight icons and the Shadow walking below them.
// This is what gets erased and redrawn each frame, which is ~9 sprites rather
// than ~130 glyphs.
static void draw_title_moving(shamus_game_t *g)
{
	int i;

	for (i = 0; i < 8; ++i)
		draw_icon(g, i, title_icon_rows[i]);

	/* sub_AA0E: the Shadow at $0A, the player 9 pixels on and one row
	 * lower. The attract screen is demonstrating the chase. */
	shamus_draw_shadow(&g->vic, g->title_walk, TITLE_SHADOW_Y,
	                   TITLE_LIST_COLOUR);
	/* Facing right, explicitly: sub_AA0E hard-codes $B7AF and falls into
	 * sub_AA33 for $B7BA, which is the right-facing pair. It is walking
	 * left to right, so nothing else would make sense. */
	shamus_draw_player(&g->vic, g->title_walk + SHAMUS_CHASE_DX,
	                   TITLE_SHADOW_Y + SHAMUS_CHASE_DY, g->frames,
	                   SHAMUS_FACE_RIGHT);
}

static void enter_title(shamus_game_t *g)
{
	int i;

	shamus_vic_reset(&g->vic, TITLE_LIST_COLOUR);
	g->state = SHAMUS_STATE_TITLE;
	g->frames = 0;
	g->title_walk = 0;

	// A deliberate deviation: the original leaves $86 wherever play left
	// it, so killing the Shadow (which forces Expert) hands the *title*
	// Expert too and the next game starts there. Here the title offers
	// the difficulty the last game was started on. Requested from
	// hardware play; the in-game force to Expert is untouched.
	g->selected = g->selected_at_start;

	/* Credits green, everything else white. */
	for (i = 0; i < 4; ++i)
		shamus_colour_run(&g->vic, 0, i * 8, SHAMUS_W,
		                  TITLE_CREDIT_COLOUR);

	draw_title_static(g);
	draw_title_moving(g);
}

void shamus_game_init(shamus_game_t *g, int selected)
{
	g->rng.acc = 0;
	g->rng.carry = 0;

	g->state = SHAMUS_STATE_PLAY;
	g->room = 0;
	g->difficulty = 0;
	g->level = SHAMUS_LEVEL_ONE;
	g->selected = selected & 3;
	g->selected_at_start = g->selected;

	// $B97D-$B983 starts the player at (10, 66).
	g->player_x = SHAMUS_START_X;
	g->player_y = SHAMUS_START_Y;
	g->last_dir = 0;
	g->hits = 0;
	g->frames = 0;
	g->score = 0;
	g->tic_acc = 0;
	g->pause_acc = 0;
	g->select_held = 0;
	g->items = 0;
	g->rush = 0;                /* $B968: STA $9D with 0 */
	g->mystery_roll = -1;
	g->gate = SHAMUS_GATE_IDLE;   /* $B97B: LDA #$03 : STA $9A */
	{
		int k, j;

		for (k = 0; k < SHAMUS_COLLECT_KINDS; ++k) {
			for (j = 0; j < SHAMUS_COLLECT_ROOMS; ++j)
				g->taken[k][j] = 0;
		}
	}
	g->shadow_live = 0;
	g->shadow_x = SHAMUS_LAIR_SHADOW_X;
	g->shadow_y = SHAMUS_LAIR_SHADOW_Y;
	g->roam_live = 0;
	g->roam_wait = 0;
	g->roam_stun = 0;
	g->roam_x = SHAMUS_ROAM_X;
	g->roam_y = SHAMUS_ROAM_Y;

	// $97-$99 are never written by main, so on a real machine the high
	// score is whatever the RAM powered up holding. Zero here.
	g->high = 0;

	enter_title(g);
}

// loc_B96A: the start of a life at room 0. main only sets the lives on its way
// through, which is why this does not.
static void restart_at_room_zero(shamus_game_t *g, uint8_t entropy)
{
	g->state = SHAMUS_STATE_PLAY;
	g->room = 0;
	g->player_x = SHAMUS_START_X;
	g->player_y = SHAMUS_START_Y;
	g->hits = 0;
	g->dying = 0;
	g->fanfare = 0;
	g->items = 0;               /* $B96C: STA $88 with 0 */
	g->mystery_roll = -1;
	g->gate = SHAMUS_GATE_IDLE;   /* $B97B: LDA #$03 : STA $9A */
	/* $B972: the same loop clears $89-$8C and $8D-$90. */
	{
		int k, j;

		for (k = 0; k < SHAMUS_COLLECT_KINDS; ++k) {
			for (j = 0; j < SHAMUS_COLLECT_ROOMS; ++j)
				g->taken[k][j] = 0;
		}
	}
	enter_room(g, entropy);
	g->player_drawn = 1;
	draw_all(g);
}

static void start_play(shamus_game_t *g, uint8_t entropy)
{
	g->lives = SHAMUS_LIVES;    /* $B957, and only here */
	g->level = SHAMUS_LEVEL_ONE;
	g->score = 0;               /* $B95E, and the high score survives */
	g->selected_at_start = g->selected;

	// The entropy must be the caller's live byte, not a literal zero.
	// The RNG is the original's additive accumulator, and at power-on it
	// holds zero -- with zero entropy on top, every roll returns zero and
	// the whole first spawn lands stacked on one point in room 0's first
	// zone. The original cannot get there because its entropy term is a
	// live VIC_RASTER read inside every roll. Found on real hardware:
	// only the very first game after power-on, since afterwards the
	// accumulator carries whatever play left in it.
	restart_at_room_zero(g, entropy);
}

// The original paces itself in CPU cycles, so the port does too: each tic is
// charged what the original's pass would have cost, and real time buys tics
// at NTSC speed.  All of the delay numbers are measured, not derived -- a
// monitor tracepoint pair around the JSR at $BA4C, over minutes of play per
// setting (tools/vice_ticrate.py):
//
//     sub_B183 delay   Beginner 31256   Novice 22456
//     (exact, cycles)  Advanced 13656   Expert  4856
//
// The work the loop does around that delay is not constant: it varies with
// what is alive, 46k-62k cycles a pass in a full room and visibly less in a
// cleared one, which is why the original speeds up as a room empties.  The
// two work constants below are fitted to the measured endpoints -- 12.65
// tics/s idle in room 0 with every pool full, and the reference
// playthrough's lightest clean stretches at ~18.2 -- not transcribed from
// anything.  The envelope they give, 12.7 to 18.3 tics/s on Beginner, is
// what tools/motion_metrics.py reads off that playthrough segment by
// segment.
//
// An earlier table here ({28,36,53,96} tics/s) came from note spacing in a
// recording of the title theme.  That was a misreading: the title loop is
// raster-locked and quantizes to whole fields (see shamus_title_fields), so
// its tempo was never evidence about the game loop, and the game ran better
// than twice too fast on Beginner.
const uint16_t shamus_delay_cycles[4] = { 31256, 22456, 13656, 4856 };

#define SHAMUS_WORK_BASE  24500  /* pass cost with nothing alive, fitted */
#define SHAMUS_WORK_ENEMY 1195   /* per live enemy, fitted */

// The title loop is the one place the original *does* wait on the raster
// ($A962: LDA VIC_RASTER : BNE *), and its body includes the music delay,
// which tracks $86 -- so a title pass quantizes to a per-setting number of
// fields.  Measured: 3/2/2/1 fields, 20.2/29.8/30.2/59.5 passes a second.
// This is why toggling the difficulty audibly re-times the theme.
const uint8_t shamus_title_fields[4] = { 3, 2, 2, 1 };

// NTSC: 261 lines of 65 cycles.
#define SHAMUS_FIELD_CYCLES 16965u
#define SHAMUS_PHI2_NTSC 1022727u

static unsigned tic_cost_cycles(const shamus_game_t *g)
{
	unsigned live, k, i;

	if (g->state == SHAMUS_STATE_TITLE)
		return shamus_title_fields[g->selected & 3] * SHAMUS_FIELD_CYCLES;

	// A dying tic is a slice of sub_A4BC, priced so the 53 of them come
	// to its measured 905k cycles -- and so the strobe lands once a field.
	if (g->dying > 0)
		return SHAMUS_DEATH_TIC_COST;

	// A fanfare tic likewise: 128 slices of sub_A760's measured 3.24 s.
	if (g->fanfare > 0)
		return SHAMUS_FANFARE_TIC_COST;

	live = 0;
	for (k = 0; k < SHAMUS_ENEMY_KINDS; k++)
		for (i = 0; i < SHAMUS_POOL_SIZE; i++)
			if (g->enemies[k][i].alive)
				live++;
	return shamus_delay_cycles[g->selected & 3] +
	       SHAMUS_WORK_BASE + SHAMUS_WORK_ENEMY * live;
}

int shamus_game_field(shamus_game_t *g, unsigned input, uint8_t entropy,
                      unsigned elapsed_ms)
{
	int tics = 0;
	unsigned sfx = 0;
	unsigned cost;

	// The accumulator holds cycles*1000 so a millisecond stays integer.
	// Clamp a stall so the sum cannot wrap 32 bits; anything past the tic
	// cap is dropped below anyway.
	if (elapsed_ms > 500)
		elapsed_ms = 500;

	{
		// Elapsed time pays down any pause debt -- a death animation or
		// a room paint the original spent real cycles on -- before it
		// buys tics. The screen simply holds, as the original's did.
		unsigned budget = elapsed_ms * SHAMUS_PHI2_NTSC;

		if (g->pause_acc >= budget) {
			g->pause_acc -= budget;
			return 0;
		}
		budget -= g->pause_acc;
		g->pause_acc = 0;
		g->tic_acc += budget;
	}

	cost = tic_cost_cycles(g) * 1000u;
	while (g->tic_acc >= cost && tics < SHAMUS_MAX_TICS_PER_FIELD) {
		g->tic_acc -= cost;
		++tics;
		shamus_game_update(g, input, entropy);
		sfx |= g->sfx;
		// What this tic changed re-prices the next one.
		cost = tic_cost_cycles(g) * 1000u;
	}

	// A stall should cost the time it cost, not be paid back in a burst
	// afterwards: drop whole backlogged tics but keep the sub-tic phase,
	// so a steady cadence loses nothing.
	if (g->tic_acc >= cost)
		g->tic_acc %= cost;

	// Sound events from every tic of this field, not just the last one --
	// two tics in one field used to lose the first tic's shot.
	if (tics > 0)
		g->sfx = sfx;

	return tics;
}

void shamus_game_update(shamus_game_t *g, unsigned input, uint8_t entropy)
{
	int i;

	if (g->state == SHAMUS_STATE_TITLE) {
		/* $A970: erase, advance, redraw -- the game loop in miniature.
		 * Only the moving parts; the text stays put. */
		draw_title_moving(g);
		++g->frames;
		if (++g->title_walk >= TITLE_SHADOW_WRAP)
			g->title_walk = 0;

		/* sub_AA7E cycles $86 on a key, latching $85 so that holding it
		 * does not run through all four. The original's single key is
		 * read straight off the VIA and has no equivalent here; the
		 * D button stands in for it. */
		if (input & SHAMUS_IN_SELECT) {
			if (!g->select_held) {
				g->select_held = 1;
				draw_difficulty(g);        /* erase */
				g->selected = (g->selected + 1)
				            % TITLE_DIFF_COUNT;
				draw_difficulty(g);        /* and redraw */
			}
		} else {
			g->select_held = 0;
		}

		if (input & SHAMUS_IN_FIRE) {
			start_play(g, entropy);
			return;
		}
		draw_title_moving(g);
		return;
	}

	g->sfx = 0;

	// sub_A760: while `fanfare` counts down, the room stands frozen and
	// the level bonus ticks up on the score -- add_score already carries
	// sub_B134's erase-add-redraw, so the count-up renders itself. When
	// it runs out, loc_B96A: room 0 of the next level.
	if (g->fanfare > 0) {
		add_score(g, SHAMUS_LEVEL_BONUS / SHAMUS_FANFARE_STEPS);
		if (--g->fanfare > 0)
			return;
		restart_at_room_zero(g, entropy);
		return;
	}

	// sub_A4BC's strobe loop: while `dying` counts down, the room stands
	// still and only the player is touched -- drawn over and over with
	// the frame counter running, XOR, so the figure flickers beside the
	// balloon. When the count runs out, loc_A466's consequence.
	if (g->dying > 0) {
		if (g->player_drawn) {
			draw_player(g);            /* XOR: erase */
			g->player_drawn = 0;
		} else {
			++g->frames;               /* the INC $0C between draws */
			draw_player(g);
			g->player_drawn = 1;
		}
		if (--g->dying > 0)
			return;

		// One life off, and $87 wrapping past zero to $FF is what
		// ends the game -- so three lives means four deaths.
		g->hits = 0;
		if (--g->lives < 0) {
			enter_title(g);     /* $A434: JMP main */
			return;
		}
		shamus_respawn_point(g->room, &g->player_x, &g->player_y);
		enter_room(g, entropy);
		g->player_drawn = 1;
		draw_all(g);
		return;
	}

	// Erase everything that was drawn last frame.
	draw_all(g);

	if (input & (SHAMUS_IN_NEXT | SHAMUS_IN_PREV)) {
		// The debug tour covers the whole game: level one's 32 rooms,
		// then level two's, then the Lair, and around again. The Lair
		// is one room whatever g->room says (shamus_room_record forces
		// record $21 there), so it takes a single slot at the end.
		int span = 2 * SHAMUS_ROOM_COUNT + 1;
		int pos = (g->level >= SHAMUS_LEVEL_LAIR)
		        ? 2 * SHAMUS_ROOM_COUNT
		        : g->level * SHAMUS_ROOM_COUNT + g->room;

		pos = (input & SHAMUS_IN_NEXT) ? (pos + 1) % span
		                               : (pos + span - 1) % span;
		if (pos == 2 * SHAMUS_ROOM_COUNT) {
			g->level = SHAMUS_LEVEL_LAIR;
			g->room = 0;
		} else {
			g->level = pos / SHAMUS_ROOM_COUNT;
			g->room = pos % SHAMUS_ROOM_COUNT;
		}
		enter_room(g, entropy);
	}

	move_player(g, input);

	// loc_B1FA and loc_B25D: firing, and it is not a plain "shoot while a
	// slot is free".
	//
	//     loc_B1FA  JSR sub_B2AB : CMP $1A : BEQ loc_B22F  ; same as last
	//               STA $1A                                ; <- always
	//               JSR sub_B196 : JMP loc_B25D
	//     loc_B267  JSR sub_B2AB : CMP #$80 : BEQ loc_B25C ; no direction,
	//                                                      ; so no bullet
	//     $B251     LDA $06 : AND #$20 : BNE -> $1A = $FF  ; released
	//
	// $1A latches the direction the stick was last seen pointing, and the
	// two steps are separate: `STA $1A` at $B201 stores **whatever
	// sub_B2AB returned, including $80 for "nothing pressed"**, and only
	// then does loc_B267 decide whether that value is worth a bullet.
	//
	// Which is what re-arms it. Centring the stick with fire still held
	// stores $80, so the next direction differs from the latch and fires
	// again. Tapping directions under a held button works; leaning on one
	// gives a single shot.
	//
	// This port only stored the latch when it actually fired, so the latch
	// stayed on the last direction and pressing that direction again did
	// nothing until the button was released. Reported from hardware, and
	// entirely a mis-transcription: the store is unconditional.
	if (input & SHAMUS_IN_FIRE) {
		int dir = shamus_aim_from_input(input);

		if (dir != g->fire_latch) {
			g->fire_latch = dir;            /* $B201, always */
			if (dir >= 0 &&                 /* loc_B267's #$80 */
			    shamus_bullet_fire(&g->player_shots, g->player_x,
			                       g->player_y, dir))
				g->sfx |= SHAMUS_SFX_SHOT;   /* $9E = 5 */
		}
	} else {
		g->fire_latch = SHAMUS_FIRE_RELEASED;   /* $B258: $1A = $FF */
	}

	// $B9FE, $BA01 and $BA0A: sub_B385, sub_AB55 and sub_ACA4, one pass
	// over each pool, in that order.
	{
		int kind;

		for (kind = 0; kind < SHAMUS_ENEMY_KINDS; ++kind) {
			for (i = 0; i < g->enemy_count[kind]; ++i)
				shamus_enemy_update(&g->vic, kind,
				                    &g->enemies[kind][i],
				                    g->player_x, g->player_y,
				                    g->difficulty, &g->rng,
				                    entropy, g->frames);
		}
	}

	shamus_player_shots_update(&g->player_shots, &g->vic);

	// $B9F5 moves the enemy shots at the top of the pass and $BA29-$BA37
	// again near the bottom -- except in room 0 ($59, which the Lair's
	// painter has overwritten with $21, so the Lair gets both) and on
	// level one's odd frames. Enemy fire is at its slowest in the first
	// room and quickens from there.
	shamus_enemy_shots_update(&g->enemy_shots, &g->vic);
	if (shamus_room_record(g->level, g->room) != 0 &&
	    (g->level != SHAMUS_LEVEL_ONE || (g->frames & 1) == 0))
		shamus_enemy_shots_update(&g->enemy_shots, &g->vic);

	resolve_hits(g);
	enemy_fire(g, entropy);
	shamus_explosions_update(&g->booms, g->frames);

	// $B396: $6B ticks once per wrap of the frame counter, which is what
	// paces the roaming Shadow's arrival.
	if ((g->frames & 0xFF) == 0)
		++g->roam_wait;

	// $A5C8: room $1B's gate, which repaints the room when it is shot.
	if (gate_update(g)) {
		enter_room(g, entropy);
		g->player_drawn = 1;
		draw_all(g);
		return;
	}

	// $BA3A and $BA3D: the two collectables, tested before either Shadow.
	collect_update(g, entropy);

	// $BA20 and $BA40: one Shadow or the other, never both.
	if (g->level < SHAMUS_LEVEL_LAIR)
		roamer_update(g);

	if (shadow_update(g)) {
		// $AF7A. The Shadow is dead and the game is won: back to level
		// one at room 0, with $86 -- the speed -- forced to Expert.
		// Lives and the score both carry over.
		g->level = SHAMUS_LEVEL_ONE;
		g->selected = 3;
		restart_at_room_zero(g, entropy);
		return;
	}

	// loc_A3D6, in its own order: the wall test first, then everything that
	// kills on contact, and only if the player survived both does the edge
	// get looked at. A player who steps into a wall on the very pixel that
	// would have taken them to the next room dies there.
	if (touches_wall(g, g->player_x, g->player_y) || touches_death(g)) {
		// sub_A4BC begins. The screen was erased at the top of this
		// tic, so put the scene back -- the original freezes everything
		// where it stood -- then the balloon, unless the player is too
		// far right for it to fit ($A4CA: CMP #$90 : BCS). The strobe
		// itself runs in the dying branch above, one toggle a tic.
		g->player_drawn = 1;
		draw_all(g);
		if (g->player_x < SHAMUS_OUCH_LIMIT)
			shamus_draw_ouch(&g->vic, g->player_x, g->player_y);
		g->rush = 0;                    /* $A4C6: STA $9D with 0 */
		g->dying = SHAMUS_DEATH_TICS;
		g->sfx |= SHAMUS_SFX_DEATH;
		return;
	}

	// And the edges, $A3ED-$A431. A frame that crosses one never reaches
	// loc_A528, so an item cannot be picked up on the way out of a room.
	{
		int next, nx, ny;

		if (cross_edge(g, &next, &nx, &ny)) {
			if (next == SHAMUS_ROOM_EXIT) {
				// loc_B93D: the level is over. INC $9C, then
				// sub_A760 -- the room freezes as it stands
				// while the bonus counts up (the fanfare
				// branch above), and only then loc_B96A to
				// room 0. The exit is not a room and is never
				// drawn.
				//
				// The scene was erased at the top of this tic;
				// put it back minus the player, who has left
				// through the exit -- the original's capture
				// shows the enemies still on screen the whole
				// fanfare. sub_A760's JSR sub_A6AA refreshes
				// the shared glyphs, which also resets the
				// wall-animation phase; install + all_dirty is
				// that.
				++g->level;
				g->player_drawn = 0;
				draw_all(g);
				shamus_install_walls(&g->vic);
				g->vic.all_dirty = 1;
				g->fanfare = SHAMUS_FANFARE_STEPS;
				g->sfx |= SHAMUS_SFX_FANFARE;
				return;
			}
			if (g->level >= SHAMUS_LEVEL_LAIR) {
				// Any other edge of the Lair leads back into
				// the Lair: $59 becomes $22, $1B or $27, and
				// sub_A07E overwrites all three with $21 on
				// the way in. The player crosses and finds
				// themselves in the same room.
				g->player_x = nx;
				g->player_y = ny;
				enter_room(g, entropy);
				g->player_drawn = 1;
				draw_all(g);
				return;
			}
			if (next >= 0 && next < SHAMUS_ROOM_COUNT) {
				g->room = next;
				g->player_x = nx;
				g->player_y = ny;
				enter_room(g, entropy);
				g->player_drawn = 1;
				draw_all(g);
				return;
			}

			// Off the map. The original does not check: INC $59
			// past the end would paint whatever bytes follow the
			// room records, and it never has to, because the maze
			// closes every outer edge except the exit. Here the
			// index would be a read out of bounds, so the step is
			// refused and the player is held at the edge instead.
			// If this ever fires, a wall is missing.
			g->player_x = clamp_edge(g->player_x,
			                         SHAMUS_EDGE_LEFT,
			                         SHAMUS_EDGE_RIGHT - 1);
			g->player_y = clamp_edge(g->player_y,
			                         SHAMUS_EDGE_TOP,
			                         SHAMUS_EDGE_BOTTOM - 1);
		}
	}

	// loc_A528: no edge was crossed, so see whether the player is standing
	// on a key or a keyhole. Taking one repaints the room, which is what
	// makes the item vanish from the floor and a locked door open -- but
	// it does not respawn the enemies: loc_B945 jumps into the entry
	// sequence one call past the spawn.
	if (shamus_take_item(shamus_room_record(g->level, g->room),
	                     g->player_x, g->player_y, &g->items)) {
		repaint_room(g);                /* loc_B945 */
		g->player_drawn = 1;
		draw_all(g);
		return;
	}

	// $BA54: the rush timer, counted down but never reloaded here. What
	// reads it is the *next* room's spawn.
	if (g->rush > 0)
		--g->rush;

	// $BA04, unconditionally: the chevrons crawl one step every pass.
	// This carried a divider of four for a long time, tuned by eye when
	// the game ran better than twice too fast -- at the measured tic
	// rates, every tic is the original's rate, and sub_A02D's listing has
	// no gate in it.
	shamus_animate_walls(&g->vic);

	++g->frames;

	g->player_drawn = 1;
	draw_all(g);
}
