//
// Shamus for the Casio Loopy -- host harness
//
// Builds the same src/ natively, so the game core can be exercised without a
// Loopy or an emulator in the way. This is where regression tests live: it is
// several orders of magnitude faster than driving LoopyMSE, and it runs under
// ASan and UBSan, which hardware does not.
//
// Output is PPM because it needs no libraries. tools/ converts to PNG.
//
// Usage:
//   ./shamushost rooms <dir>   render every room
//   ./shamushost hash          state hash per room, for golden comparison
//   ./shamushost plot          exercise the XOR plotter's carry across cells
//

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "shamus.h"
#include "shamus_rooms.h"
#include "shamus_text.h"
#include "vic_palette.h"

// What shamus_vic_reset fills colour RAM with, matching what the game does:
// $B5A8 fills it white and the walls then override their own cells.
//
// This was green for a long time -- a leftover from before the wall colours
// were understood, when a contrasting fill made the shapes easier to see. It
// meant every render out of this harness, and every golden fingerprint, used a
// background the game never uses. Comparing colour RAM against a dump of the
// original's is what surfaced it.
#define ROOM_COLOUR 1   /* white */

static uint8_t surface[SHAMUS_W * SHAMUS_H];

static int write_ppm(const char *path)
{
	FILE *f = fopen(path, "wb");
	int i;

	if (!f)
		return -1;

	fprintf(f, "P6\n%d %d\n255\n", SHAMUS_W, SHAMUS_H);
	for (i = 0; i < SHAMUS_W * SHAMUS_H; ++i) {
		const vic_rgb_t *c = &vic_palette[surface[i] & 0x0F];
		fputc(c->r, f);
		fputc(c->g, f);
		fputc(c->b, f);
	}
	fclose(f);
	return 0;
}

// FNV-1a. The point is a stable fingerprint of the composed frame, not
// cryptography -- a golden file that changes when rendering changes.
static uint32_t hash_surface(void)
{
	uint32_t h = 2166136261u;
	int i;

	for (i = 0; i < SHAMUS_W * SHAMUS_H; ++i) {
		h ^= surface[i];
		h *= 16777619u;
	}
	return h;
}

// Walls only. The golden fingerprints come through here, so it deliberately
// does not paint doors or items -- those depend on $88, and a baseline that
// depends on game state is not a baseline.
static void render_room(shamus_vic_t *vic, int room)
{
	shamus_vic_reset(vic, ROOM_COLOUR);
	shamus_install_walls(vic);
	shamus_room_paint(vic, room, SHAMUS_WALL_HORZ_COLOUR(room),
	                  SHAMUS_WALL_VERT_COLOUR(room));
	shamus_compose(vic, surface, SHAMUS_W);
}

// The same, plus whatever $88 puts on screen: the locked doors, the items
// still lying in the room, and the right-hand columns. For looking at, not for
// fingerprinting.
static void render_room_items(shamus_vic_t *vic, int room, uint8_t items)
{
	shamus_vic_reset(vic, ROOM_COLOUR);
	shamus_install_walls(vic);
	shamus_room_paint(vic, room, SHAMUS_WALL_HORZ_COLOUR(room),
	                  SHAMUS_WALL_VERT_COLOUR(room));
	shamus_paint_doors(vic, room, items, SHAMUS_WALL_VERT_COLOUR(room));
	shamus_draw_items(vic, room, items);
	shamus_compose(vic, surface, SHAMUS_W);
}

static int cmd_rooms(const char *dir, uint8_t items)
{
	shamus_vic_t vic;
	char path[512];
	int room;

	for (room = 0; room < SHAMUS_ROOM_COUNT; ++room) {
		render_room_items(&vic, room, items);
		snprintf(path, sizeof path, "%s/room_%02d.ppm", dir, room);
		if (write_ppm(path) != 0) {
			fprintf(stderr, "cannot write %s\n", path);
			return 1;
		}
	}
	printf("wrote %d rooms to %s\n", SHAMUS_ROOM_COUNT, dir);
	return 0;
}

// Screen and colour RAM for one room, as hex, for diffing against a dump of
// the original's (tools/dump_rooms.py, then tools/compare_cells.py).
//
// This is the same state the original holds at $B994: walls painted, locked
// doors and items drawn, nothing yet in the framebuffer. Sprites live in the
// character generator and disturb neither array, which is what makes the
// comparison stable without having to freeze anything.
static int cmd_cells(int room, uint8_t items)
{
	shamus_vic_t vic;
	int i;

	shamus_vic_reset(&vic, ROOM_COLOUR);
	shamus_install_walls(&vic);
	shamus_room_paint(&vic, room, SHAMUS_WALL_HORZ_COLOUR(room),
	                  SHAMUS_WALL_VERT_COLOUR(room));
	shamus_paint_doors(&vic, room, items, SHAMUS_WALL_VERT_COLOUR(room));
	shamus_draw_items(&vic, room, items);

	// Deliberately no gate. loc_A5C8 draws it at the *end* of a frame, and
	// the dump this is compared against is taken at $B994, before any of
	// that -- so painting one here would report a difference that is only
	// a difference in when the two were sampled. The gate has its own
	// check; see cmd_gate.

	printf("screen");
	for (i = 0; i < SHAMUS_CELLS; ++i)
		printf(" %02X", vic.screen[i]);
	printf("\ncolour");
	for (i = 0; i < SHAMUS_CELLS; ++i)
		printf(" %02X", vic.colour[i]);
	printf("\n");
	return 0;
}

static int cmd_hash(void)
{
	shamus_vic_t vic;
	int room;

	for (room = 0; room < SHAMUS_ROOM_COUNT; ++room) {
		render_room(&vic, room);
		printf("room %02d %08X\n", room, hash_surface());
	}
	return 0;
}

// The plotter's defining behaviour is that a sprite drawn at a sub-cell offset
// spills into the next column, and that drawing it twice erases it exactly.
// Both are easy to get subtly wrong and neither is visible in a screenshot.
static int cmd_plot(void)
{
	static const uint8_t sprite[4] = { 0xFF, 0x81, 0x81, 0xFF };
	shamus_vic_t vic;
	int shift, failures = 0;

	for (shift = 0; shift < 8; ++shift) {
		int x = 8 + shift;   /* column 1, offset by `shift` pixels */
		int touched_next, i;

		shamus_vic_reset(&vic, ROOM_COLOUR);
		shamus_xor_sprite(&vic, x, 0, sprite, 4);

		touched_next = 0;
		for (i = 0; i < 4; ++i) {
			if (vic.chargen[2 * SHAMUS_COL_BYTES + i])
				touched_next = 1;
		}

		/* Drawing the same sprite again must restore a clear field. */
		shamus_xor_sprite(&vic, x, 0, sprite, 4);
		for (i = 0; i < SHAMUS_CHARGEN_BYTES; ++i) {
			if (vic.chargen[i]) {
				printf("FAIL shift %d: XOR did not erase "
				       "(byte %d = %02X)\n",
				       shift, i, vic.chargen[i]);
				++failures;
				break;
			}
		}

		printf("shift %d: carry into next column %s\n",
		       shift, touched_next ? "yes" : "no");
		if ((shift != 0) != (touched_next != 0)) {
			printf("FAIL shift %d: carry expected %s\n",
			       shift, shift ? "yes" : "no");
			++failures;
		}
	}

	printf("%s\n", failures ? "FAILURES" : "all plotter checks passed");
	return failures ? 1 : 0;
}

// Collision is worth a test because it is a pure function of screen RAM and
// therefore cheap to check exhaustively -- and because getting the threshold
// wrong ($FE instead of sub_B408's $FD) produces a sprite that walks through
// exactly one kind of obstacle, which is easy to miss by eye.
static int cmd_collide(void)
{
	shamus_vic_t vic;
	int room, failures = 0;

	for (room = 0; room < SHAMUS_ROOM_COUNT; ++room) {
		int blocked = 0, x, y;

		shamus_vic_reset(&vic, ROOM_COLOUR);
		shamus_install_walls(&vic);
		shamus_room_paint(&vic, room, SHAMUS_WALL_HORZ_COLOUR(room),
		                  SHAMUS_WALL_VERT_COLOUR(room));

		for (y = 0; y < SHAMUS_H; ++y) {
			for (x = 0; x < SHAMUS_W; ++x) {
				int cell = (y >> 4) * SHAMUS_COLS + (x >> 3);
				int solid =
				    vic.screen[cell] >= SHAMUS_SOLID_FIRST;

				if (shamus_point_free(&vic, x, y) == solid) {
					printf("FAIL room %d (%d,%d)\n",
					       room, x, y);
					++failures;
					goto next_room;
				}
				blocked += solid;
			}
		}
next_room:
		/* Every room must have both walls and space to walk in. */
		if (blocked == 0 || blocked == SHAMUS_W * SHAMUS_H) {
			printf("FAIL room %d: %d blocked pixels of %d\n",
			       room, blocked, SHAMUS_W * SHAMUS_H);
			++failures;
		}
	}

	/* Off the playfield must read as blocked, not as free. */
	shamus_vic_reset(&vic, ROOM_COLOUR);
	if (shamus_point_free(&vic, -1, 0) ||
	    shamus_point_free(&vic, 0, -1) ||
	    shamus_point_free(&vic, SHAMUS_W, 0) ||
	    shamus_point_free(&vic, 0, SHAMUS_H)) {
		printf("FAIL: off-playfield reads as free\n");
		++failures;
	}

	printf("%s\n", failures ? "FAILURES"
	                        : "all collision checks passed");
	return failures ? 1 : 0;
}

// Spawn placement is data-driven, so it can be checked against the data: every
// point must land inside the playfield, and inside a zone the room permits.
static shamus_game_t game;

static int cmd_spawn(void)
{
	shamus_rng_t rng = { 0, 0 };
	int room, failures = 0;

	for (room = 0; room < SHAMUS_ROOM_COUNT; ++room) {
		int n, got = 0;

		if (shamus_spawn_mask[room] == 0) {
			printf("FAIL room %d: no zones permitted\n", room);
			++failures;
			continue;
		}

		for (n = 0; n < 200; ++n) {
			int x = 0, y = 0, zone, ok = 0;

			if (!shamus_spawn_point(room, &rng, (uint8_t) n, &x, &y)) {
				printf("FAIL room %d: no spawn point\n", room);
				++failures;
				break;
			}
			++got;

			if (x < 0 || x >= SHAMUS_W || y < 0 || y >= SHAMUS_H) {
				printf("FAIL room %d: (%d,%d) off playfield\n",
				       room, x, y);
				++failures;
				break;
			}

			/* The point must belong to a permitted zone. */
			for (zone = 0; zone < SHAMUS_SPAWN_ZONES; ++zone) {
				if (!(shamus_spawn_mask[room] & (0x80 >> zone)))
					continue;
				if (x >= shamus_spawn_x[zone] &&
				    x <= shamus_spawn_x[zone] + 15 &&
				    y >= shamus_spawn_y[zone] &&
				    y <= shamus_spawn_y[zone] + 15)
					ok = 1;
			}
			if (!ok) {
				printf("FAIL room %d: (%d,%d) outside every "
				       "permitted zone\n", room, x, y);
				++failures;
				break;
			}
		}
		if (got == 0) {
			printf("FAIL room %d: produced nothing\n", room);
			++failures;
		}
	}

	// The very first spawn after power-on. The RNG accumulator starts at
	// zero, so if the game-start path ever feeds it a literal zero
	// entropy again, every roll returns zero and the whole spawn stacks
	// on one point in room 0's first zone -- which is exactly what real
	// hardware showed. Start a cold game with a live entropy byte and
	// require at least two distinct positions.
	{
		int k, j, n = 0, distinct = 0;
		int fx = -1, fy = -1;

		shamus_game_init(&game, 0);
		shamus_game_update(&game, SHAMUS_IN_FIRE, 0x5A);
		for (k = 0; k < SHAMUS_ENEMY_KINDS; ++k)
			for (j = 0; j < game.enemy_count[k]; ++j) {
				const shamus_enemy_t *e = &game.enemies[k][j];

				if (!e->alive)
					continue;
				++n;
				if (fx < 0) {
					fx = e->x;
					fy = e->y;
				} else if (e->x != fx || e->y != fy) {
					++distinct;
				}
			}
		if (n >= 2 && distinct == 0) {
			printf("FAIL: the power-on spawn stacked %d enemies "
			       "on (%d,%d)\n", n, fx, fy);
			++failures;
		} else {
			printf("power-on spawn: %d enemies, spread out\n", n);
		}
	}

	printf("%s\n", failures ? "FAILURES" : "all spawn checks passed");
	return failures ? 1 : 0;
}

// The AI's defining property is that it closes on the player. That is worth
// asserting rather than eyeballing: a sign error in the CMP would still
// produce plausible-looking movement, just away from the player instead of
// towards, and at four pixels a second that is not obvious on screen.
static int cmd_ai(void)
{
	shamus_vic_t vic;
	shamus_rng_t rng = { 0, 0 };
	int failures = 0, difficulty;

	for (difficulty = 0; difficulty < 4; ++difficulty) {
		shamus_enemy_t e;
		int px = 88, py = 88, start, end, step, moved = 0;

		/* An empty room, so only the AI is under test. */
		shamus_vic_reset(&vic, ROOM_COLOUR);

		e.x = 20;
		e.y = 20;
		e.dir = 0;
		e.alive = 1;
		start = (px - e.x) + (py - e.y);

		for (step = 0; step < 4000; ++step) {
			int before = e.x + e.y;

			shamus_enemy_update(&vic, SHAMUS_ENEMY_DRONE, &e,
			                    px, py, difficulty, &rng,
			                    (uint8_t) step, (unsigned) step);
			if (e.x + e.y != before)
				++moved;
		}

		end = (px - e.x) + (py - e.y);

		if (end >= start) {
			printf("FAIL difficulty %d: distance %d -> %d\n",
			       difficulty, start, end);
			++failures;
		}
		if (moved == 0) {
			printf("FAIL difficulty %d: never moved\n", difficulty);
			++failures;
		}
		printf("difficulty %d (mask %02X): distance %d -> %d in "
		       "%d moves\n", difficulty,
		       shamus_speed_mask[difficulty], start, end, moved);
	}

	/* A harder difficulty must not step less often than an easier one. */
	if (shamus_speed_mask[0] < shamus_speed_mask[3]) {
		printf("FAIL: speed masks are not ordered easiest-first\n");
		++failures;
	}

	printf("%s\n", failures ? "FAILURES" : "all AI checks passed");
	return failures ? 1 : 0;
}

// The overlap window is asymmetric on purpose (see shamus.h). Pin it down, so
// that anyone later "fixing" it to a symmetric +/-6 gets a failing test rather
// than a subtly different game.
static int cmd_overlap(void)
{
	int failures = 0, d;
	int lo = 0, hi = 0, first = 1;

	for (d = -32; d <= 32; ++d) {
		int hit = shamus_objects_overlap(100 + d, 100, 100, 100);

		if (hit) {
			if (first) {
				lo = d;
				first = 0;
			}
			hi = d;
		}
	}

	printf("x overlap window: %d..%d\n", lo, hi);
	if (lo != -6 || hi != 5) {
		printf("FAIL: expected -6..5 from sub_ABE1\n");
		++failures;
	}

	/* Both axes must overlap, not either. */
	if (shamus_objects_overlap(100, 200, 100, 100)) {
		printf("FAIL: matched on x alone\n");
		++failures;
	}
	if (shamus_objects_overlap(200, 100, 100, 100)) {
		printf("FAIL: matched on y alone\n");
		++failures;
	}
	if (!shamus_objects_overlap(100, 100, 100, 100)) {
		printf("FAIL: identical positions did not overlap\n");
		++failures;
	}

	printf("%s\n", failures ? "FAILURES" : "all overlap checks passed");
	return failures ? 1 : 0;
}

// The game instance every suite drives is declared above cmd_spawn, the
// first to need it. Driving the whole loop headlessly is what the refactor
// bought: none of it was reachable from here while the loop lived in
// platform/lp_main.c.

// The title screen's character generator, for diffing against a dump of the
// original's ($1000-$1FFF).
//
// This is the one part of the port that can be compared to the cartridge
// *pixel for pixel*: the title is drawn entirely from fixed data, so unlike a
// game screen it does not depend on the RNG or on where anything has walked.
// It exercises the XOR plotter, the character-ROM text path, the legend icons
// and both walking figures at once.
//
// `steps` title updates are run first, so the animated parts can be put at a
// chosen phase.
static int cmd_title(int steps)
{
	int i;

	shamus_game_init(&game, 0);
	for (i = 0; i < steps; ++i)
		shamus_game_update(&game, 0, (uint8_t) i);

	printf("frames %u walk %d\n", game.frames, game.title_walk);
	printf("chargen");
	for (i = 0; i < SHAMUS_CHARGEN_BYTES; ++i)
		printf(" %02X", game.vic.chargen[i]);
	printf("\n");
	return 0;
}


static int cmd_play(void)
{
	unsigned f;
	int failures = 0, deaths = 0, prev_lives, ever_fired = 0;
	int rooms_entered = 0, prev_room, max_level = 0;
	int dbg_max_live = 0, dbg_shot_frames = 0, dbg_enemy_frames = 0;

	shamus_game_init(&game, 2);
	/* The title now gates play; fire to start. */
	shamus_game_update(&game, SHAMUS_IN_FIRE, 0);
	prev_lives = game.lives;
	prev_room = game.room;

	// Walk right and fire, long enough to die many times over and to be
	// thrown around the map by the respawns. ASan and UBSan are watching;
	// the point is as much that nothing trips them as that the counters
	// behave.
	for (f = 0; f < 40000; ++f) {
		unsigned in = SHAMUS_IN_RIGHT;

		if ((f & 15) == 0)
			in |= SHAMUS_IN_FIRE;
		if ((f & 0x7FF) == 0x7FF)
			in |= SHAMUS_IN_NEXT;

		shamus_game_update(&game, in, (uint8_t) f);

		if (game.lives < prev_lives)
			++deaths;
		prev_lives = game.lives;

		if (game.room != prev_room)
			++rooms_entered;
		prev_room = game.room;

		if (game.level > max_level)
			max_level = game.level;

		if (game.hits > SHAMUS_MAX_HITS) {
			printf("FAIL: hits ran past the limit (%d)\n",
			       game.hits);
			++failures;
			break;
		}
		if (game.room < 0 || game.room >= SHAMUS_ROOM_COUNT) {
			printf("FAIL: room out of range (%d)\n", game.room);
			++failures;
			break;
		}
		if (game.player_x < 0 || game.player_x >= SHAMUS_W ||
		    game.player_y < 0 || game.player_y >= SHAMUS_H) {
			printf("FAIL: player off playfield (%d,%d)\n",
			       game.player_x, game.player_y);
			++failures;
			break;
		}
		if (game.player_shots.b[0].alive)
			ever_fired = 1;
		{
			int k, kd, live = 0, alive_enemies = 0;

			for (k = 0; k < game.enemy_shots.slots; ++k)
				live += game.enemy_shots.b[k].alive;
			for (kd = 0; kd < SHAMUS_ENEMY_KINDS; ++kd) {
					for (k = 0; k < game.enemy_count[kd];
					     ++k)
						alive_enemies +=
						    game.enemies[kd][k].alive;
				}
			if (live > dbg_max_live)
				dbg_max_live = live;
			dbg_shot_frames += (live > 0);
			dbg_enemy_frames += (alive_enemies > 0);
		}
	}

	printf("40000 frames: %d deaths, %d room changes, level reached %d, "
	       "room %d, score %d (best %d)\n", deaths, rooms_entered,
	       max_level, game.room, game.score, game.high);

	if (game.high < game.score) {
		printf("FAIL: the high score fell behind the score\n");
		++failures;
	}

	printf("  enemy shots: max %d live, %d frames with any; "
	       "%d frames with a live enemy\n",
	       dbg_max_live, dbg_shot_frames, dbg_enemy_frames);

	if (!ever_fired) {
		printf("FAIL: never managed to fire\n");
		++failures;
	}
	if (deaths == 0) {
		printf("FAIL: never died -- the maze and its enemies are "
		       "harmless\n");
		++failures;
	}
	if (rooms_entered == 0) {
		printf("FAIL: never changed room\n");
		++failures;
	}

	printf("%s\n", failures ? "FAILURES" : "all play checks passed");
	return failures ? 1 : 0;
}

// The map. Walking off an edge is what makes this a game rather than a room
// viewer, and every constant in it was invented until loc_A3D6 was read -- so
// each of the four exits is pinned here against the routine.
// Can the player stand here? The lethal box is the 8x8 square one pixel left
// and two below where they are drawn, so this is the same four probes
// touches_wall makes.
static int standable(int x, int y)
{
	return shamus_point_free(&game.vic, x - 1, y + 2) &&
	       shamus_point_free(&game.vic, x + 7, y + 2) &&
	       shamus_point_free(&game.vic, x - 1, y + 10) &&
	       shamus_point_free(&game.vic, x + 7, y + 10);
}

// Put the player one step from `room`'s edge and take that step.
//
// The room is painted directly rather than walked to, and the enemies are
// emptied out, because this is testing the map and nothing else: an enemy in
// the way or a wall on the approach would kill the player first, which is
// correct behaviour and useless as a signal here.
static void place_in_room(int room)
{
	shamus_game_init(&game, 0);
	shamus_game_update(&game, SHAMUS_IN_FIRE, 0);

	game.room = room;
	shamus_vic_reset(&game.vic, 1);
	shamus_install_walls(&game.vic);
	shamus_room_paint(&game.vic, room, SHAMUS_WALL_HORZ_COLOUR(room),
	                  SHAMUS_WALL_VERT_COLOUR(room));
	{
		int kd;

		for (kd = 0; kd < SHAMUS_ENEMY_KINDS; ++kd)
			game.enemy_count[kd] = 0;
	}
	game.player_drawn = 0;
	shamus_bullets_clear(&game.enemy_shots, SHAMUS_MAX_ENEMY_SHOTS);
}

static int try_exit(const char *what, int room, unsigned in,
                    int want_room, int want_x, int want_y)
{
	int along, i, placed = 0;

	place_in_room(room);

	// Along the edge, find a spot the player can stand on -- most of an
	// outer edge is wall, and standing in one is a death rather than a
	// transition.
	for (i = 8; i < 150 && !placed; ++i) {
		switch (in) {
		case SHAMUS_IN_RIGHT:
			along = SHAMUS_EDGE_RIGHT - 1;
			placed = standable(along, i);
			game.player_x = along;
			game.player_y = i;
			break;
		case SHAMUS_IN_LEFT:
			along = SHAMUS_EDGE_LEFT;
			placed = standable(along, i);
			game.player_x = along;
			game.player_y = i;
			break;
		case SHAMUS_IN_DOWN:
			along = SHAMUS_EDGE_BOTTOM - 1;
			placed = standable(i, along);
			game.player_x = i;
			game.player_y = along;
			break;
		default:
			along = SHAMUS_EDGE_TOP;
			placed = standable(i, along);
			game.player_x = i;
			game.player_y = along;
			break;
		}
	}
	if (!placed) {
		printf("FAIL: no standable spot on the %s edge of room %d\n",
		       what, room);
		return 1;
	}

	shamus_game_update(&game, in, 2);

	if (game.room == want_room &&
	    (want_x < 0 || game.player_x == want_x) &&
	    (want_y < 0 || game.player_y == want_y)) {
		printf("  %-6s room %2d -> %2d at (%3d,%3d)\n", what, room,
		       game.room, game.player_x, game.player_y);
		return 0;
	}
	printf("FAIL: %s from room %d gave room %d at (%d,%d), wanted room %d "
	       "at (%d,%d)\n", what, room, game.room, game.player_x,
	       game.player_y, want_room, want_x, want_y);
	return 1;
}

static int cmd_map(void)
{
	int failures = 0, i;

	printf("edges (the rooms are a 6-wide grid):\n");

	/* Right: x reaches $A6, room + 1, re-enter at x = 6. */
	failures += try_exit("right", 3, SHAMUS_IN_RIGHT, 4,
	                     SHAMUS_ENTER_X_LEFT, -1);

	/* Left: x below 3, room - 1, re-enter at x = $A2. */
	failures += try_exit("left", 3, SHAMUS_IN_LEFT, 2,
	                     SHAMUS_ENTER_X_RIGHT, -1);

	/* Down: y reaches $98, room + 6, re-enter at y = 6. */
	failures += try_exit("down", 3, SHAMUS_IN_DOWN, 9,
	                     -1, SHAMUS_ENTER_Y_TOP);

	/* Up: y below 2, room - 6, re-enter at y = $92. */
	failures += try_exit("up", 9, SHAMUS_IN_UP, 3,
	                     -1, SHAMUS_ENTER_Y_BOTTOM);

	/* Down from room 26 lands on room 32, which is the level's exit. */
	place_in_room(SHAMUS_ROOM_EXIT - SHAMUS_MAP_W);
	for (i = 8; i < 150; ++i) {
		if (standable(i, SHAMUS_EDGE_BOTTOM - 1))
			break;
	}
	game.player_x = i;
	game.player_y = SHAMUS_EDGE_BOTTOM - 1;
	shamus_game_update(&game, SHAMUS_IN_DOWN, 2);

	// Crossing starts sub_A760's fanfare; the level does not begin until
	// the bonus has counted up. Its timing is pinned by `shamushost
	// speed`; here just run it out.
	for (i = 0; i < SHAMUS_FANFARE_STEPS && game.fanfare > 0; ++i)
		shamus_game_update(&game, 0, 2);

	if (game.level == SHAMUS_LEVEL_TWO && game.room == 0 &&
	    game.player_x == SHAMUS_START_X &&
	    game.player_y == SHAMUS_START_Y) {
		printf("  exit   room 26 -> room $20 -> level %d, room 0 at "
		       "(%d,%d), score %d\n", game.level, game.player_x,
		       game.player_y, game.score);

		// sub_A760 calls sub_B134 once per frame-counter value.
		if (game.score != SHAMUS_LEVEL_BONUS ||
		    game.high != game.score) {
			printf("FAIL: level bonus gave score %d / high %d, "
			       "wanted %d\n", game.score, game.high,
			       SHAMUS_LEVEL_BONUS);
			++failures;
		}
	} else {
		printf("FAIL: walking into room $20 gave level %d room %d at "
		       "(%d,%d)\n", game.level, game.room, game.player_x,
		       game.player_y);
		++failures;
	}

	// The respawn table, $A471-$A49D. Three positions, and which one you
	// get depends on the room you died in.
	printf("respawn points:\n");
	{
		static const struct { int room, x, y; } want[] = {
			{ 0x00, 0x0A, 0x42 }, { 0x06, 0xA2, 0x42 },
			{ 0x0B, 0x54, 0x06 }, { 0x0C, 0xA2, 0x42 },
			{ 0x11, 0x54, 0x06 }, { 0x1B, 0xA2, 0x42 },
			{ 0x1F, 0x0A, 0x42 }
		};

		for (i = 0; i < (int) (sizeof want / sizeof want[0]); ++i) {
			int x = 0, y = 0;

			shamus_respawn_point(want[i].room, &x, &y);
			if (x == want[i].x && y == want[i].y)
				continue;
			printf("FAIL: room %d respawns at (%d,%d), wanted "
			       "(%d,%d)\n", want[i].room, x, y,
			       want[i].x, want[i].y);
			++failures;
		}
		printf("  %d rooms checked against the ladder at $A471\n", i);
	}

	// Shot velocity, $B2EE read at two offsets: cardinals two pixels a
	// frame, diagonals one on each axis.
	printf("shot steps:");
	for (i = 0; i < 8; ++i)
		printf(" %d:(%d,%d)", i, shamus_shot_dx[i], shamus_shot_dy[i]);
	printf("\n");
	for (i = 0; i < 8; ++i) {
		int cardinal = ((i & 1) == 0);
		int len = (shamus_shot_dx[i] < 0 ? -shamus_shot_dx[i]
		                                 : shamus_shot_dx[i])
		        + (shamus_shot_dy[i] < 0 ? -shamus_shot_dy[i]
		                                 : shamus_shot_dy[i]);

		if (len != 2) {
			printf("FAIL: direction %d steps %d, not 2\n", i, len);
			++failures;
		}
		if (cardinal && shamus_shot_dx[i] && shamus_shot_dy[i]) {
			printf("FAIL: direction %d is not cardinal\n", i);
			++failures;
		}
	}

	printf("%s\n", failures ? "FAILURES" : "all map checks passed");
	return failures ? 1 : 0;
}

// Walls kill. This is the rule the port had backwards for most of its life --
// it blocked movement instead -- so it is worth pinning rather than trusting.
static int cmd_walls(void)
{
	int failures = 0, lives0, died = 0, f;

	shamus_game_init(&game, 2);
	shamus_game_update(&game, SHAMUS_IN_FIRE, 0);   /* leave the title */
	lives0 = game.lives;

	/* Walk left from the start; the original kills within a second or two. */
	for (f = 0; f < 600; ++f) {
		shamus_game_update(&game, SHAMUS_IN_LEFT, (uint8_t) f);
		if (game.lives < lives0) {
			died = 1;
			break;
		}
	}
	printf("walking into a wall: %s after %d frames (lives %d -> %d)\n",
	       died ? "died" : "survived", f, lives0, game.lives);
	if (!died) {
		printf("FAIL: a wall did not kill -- it is blocking again\n");
		++failures;
	}

	/* Running the lives out must return to the title. */
	for (f = 0; f < 20000 && game.state != SHAMUS_STATE_TITLE; ++f)
		shamus_game_update(&game, SHAMUS_IN_LEFT, (uint8_t) f);
	if (game.state != SHAMUS_STATE_TITLE) {
		printf("FAIL: lives ran out without returning to title\n");
		++failures;
	} else {
		printf("lives exhausted -> title after %d more frames\n", f);
	}

	printf("%s\n", failures ? "FAILURES" : "all wall checks passed");
	return failures ? 1 : 0;
}

// The Lair, and the Shadow in it.
//
// Everything here is checked against measurements taken from the original
// under VICE with $9C forced to 2 (tools/vice_lair.mon): the Shadow's start,
// its one-pixel-per-tic homing, and the fact that catching the player resets
// it. See docs/GAMEPLAY.md.
// Where to stand so the player's shot overlaps the Shadow's own aim point,
// ($A2 + 4, $A3 + 2). Firing from there is the closest the harness can get to
// a player who is hitting it every time.
#define SHADOW_TEST_DX 4
#define SHADOW_TEST_DY 2

static int cmd_lair(void)
{
	int failures = 0, i, sx0, sy0, hits_at_death = 0;

	shamus_game_init(&game, 0);
	shamus_game_update(&game, SHAMUS_IN_FIRE, 0);

	/* Drop into the Lair off the end of level two -- the debug tour's
	 * last step, which is also what finishing level two amounts to. */
	game.level = SHAMUS_LEVEL_TWO;
	game.room = SHAMUS_ROOM_COUNT - 1;
	shamus_game_update(&game, SHAMUS_IN_NEXT, 1);

	if (shamus_room_record(game.level, game.room) != SHAMUS_LAIR_ROOM) {
		printf("FAIL: the Lair does not paint record $%02X\n",
		       SHAMUS_LAIR_ROOM);
		++failures;
	}
	if (!game.shadow_live) {
		printf("FAIL: no Shadow in the Lair\n");
		++failures;
	}
	// One pixel off its start, because the same tic that entered the room
	// also ran the Shadow once. The exact start is checked below, where a
	// death re-enters the room and the update returns before moving it.
	if (game.shadow_x < SHAMUS_LAIR_SHADOW_X - 1 ||
	    game.shadow_x > SHAMUS_LAIR_SHADOW_X ||
	    game.shadow_y < SHAMUS_LAIR_SHADOW_Y - 1 ||
	    game.shadow_y > SHAMUS_LAIR_SHADOW_Y) {
		printf("FAIL: Shadow starts at (%d,%d), wanted (%d,%d)\n",
		       game.shadow_x, game.shadow_y,
		       SHAMUS_LAIR_SHADOW_X, SHAMUS_LAIR_SHADOW_Y);
		++failures;
	}
	printf("  Shadow starts at (%d,%d), room record %d\n",
	       game.shadow_x, game.shadow_y,
	       shamus_room_record(game.level, game.room));

	// One pixel a tic on each axis, towards the player. Measured on the
	// original as 88 -> 48 over 40 passes with the player at (10, 66).
	game.player_x = 10;
	game.player_y = 66;
	sx0 = game.shadow_x;
	sy0 = game.shadow_y;
	for (i = 0; i < 20; ++i)
		shamus_game_update(&game, 0, (uint8_t) i);

	if (game.shadow_x != sx0 - 20) {
		printf("FAIL: Shadow moved %d on x in 20 tics, wanted 20\n",
		       sx0 - game.shadow_x);
		++failures;
	}
	if (game.shadow_y != sy0 - 20) {
		printf("FAIL: Shadow moved %d on y in 20 tics, wanted 20\n",
		       sy0 - game.shadow_y);
		++failures;
	}
	printf("  after 20 tics: (%d,%d), one pixel a tic on each axis\n",
	       game.shadow_x, game.shadow_y);

	// It catches the player and that kills, which resets it to its start.
	{
		int lives0 = game.lives;

		for (i = 0; i < 200 && game.lives == lives0; ++i)
			shamus_game_update(&game, 0, (uint8_t) i);
		if (game.lives == lives0) {
			printf("FAIL: the Shadow never caught a standing "
			       "player\n");
			++failures;
		} else {
			printf("  caught the player after %d more tics; "
			       "Shadow back at (%d,%d)\n", i,
			       game.shadow_x, game.shadow_y);
			if (game.shadow_x != SHAMUS_LAIR_SHADOW_X ||
			    game.shadow_y != SHAMUS_LAIR_SHADOW_Y) {
				printf("FAIL: a death did not reset the "
				       "Shadow\n");
				++failures;
			}
		}
	}

	// Twenty shots kill it, and killing it wins: level back to one, room 0,
	// and the speed forced to Expert.
	//
	// The player is left standing where they started and the shots are put
	// on the Shadow directly, one a tic. Trying to drive a real fight here
	// does not work, and the reason is itself worth recording: a room entry
	// clears $A0, and in the Lair *every* death and every edge crossing is
	// a room entry -- so the twenty hits have to land in one life without
	// touching a wall. That is the fight.
	shamus_game_init(&game, 0);
	shamus_game_update(&game, SHAMUS_IN_FIRE, 0);
	game.level = SHAMUS_LEVEL_TWO;
	game.room = SHAMUS_ROOM_COUNT - 1;
	shamus_game_update(&game, SHAMUS_IN_NEXT, 1);   /* tour into the Lair */
	game.player_x = 10;
	game.player_y = 66;

	for (i = 0; i < 4000; ++i) {
		// A leftward player shot now covers 8 px a tic (sub_B301 adds
		// the table four times), so seed it 8 px right of where it
		// must land after its first move.
		shamus_bullet_fire(&game.player_shots,
		                   game.shadow_x + SHADOW_TEST_DX + 8,
		                   game.shadow_y + SHADOW_TEST_DY - 3, 6);
		hits_at_death = game.hits;
		shamus_game_update(&game, 0, (uint8_t) i);
		if (game.level == SHAMUS_LEVEL_ONE)
			break;
		if (game.hits == 0 && hits_at_death > 0) {
			printf("FAIL: the hit count reset mid-fight at %d\n",
			       hits_at_death);
			++failures;
			break;
		}
	}

	if (game.level != SHAMUS_LEVEL_ONE || game.room != 0) {
		printf("FAIL: twenty hits left level %d room %d\n",
		       game.level, game.room);
		++failures;
	} else if (game.selected != 3) {
		printf("FAIL: killing the Shadow left the speed at %d, "
		       "wanted 3\n", game.selected);
		++failures;
	} else {
		printf("  killed by shot %d of %d -> level %d, room %d, "
		       "speed %d (Expert)\n", hits_at_death + 1,
		       SHAMUS_MAX_HITS, game.level, game.room, game.selected);
	}

	// Running the lives out from here returns to the title, and the title
	// must offer the difficulty the game was *started* on, not the Expert
	// the Shadow's death forced -- a deliberate deviation from the
	// original, which leaves $86 wherever play left it. This game began
	// on 0.
	{
		unsigned f;

		for (f = 0; f < 60000 && game.state != SHAMUS_STATE_TITLE; ++f)
			shamus_game_update(&game, 0, (uint8_t) f);
		if (game.state != SHAMUS_STATE_TITLE) {
			printf("FAIL: lives never ran out\n");
			++failures;
		} else if (game.selected != 0) {
			printf("FAIL: the title offers difficulty %d, wanted "
			       "the 0 the game started on\n", game.selected);
			++failures;
		} else {
			printf("  game over -> title back at difficulty 0\n");
		}
	}

	printf("%s\n", failures ? "FAILURES" : "all Lair checks passed");
	return failures ? 1 : 0;
}

// Wall colours, sub_A358 and sub_A369.
//
// Two rooms are pinned against captures of the original rather than against
// the code that produced them: room 0 from build/orig_game.png and the Lair
// from tools/vice_lair.mon. Those are the only two rooms anybody has actually
// looked at, and they are the two that matter -- they were what showed the
// port was painting every room in room 0's colours.
static int cmd_colours(void)
{
	static const struct {
		int room;
		uint8_t horz, vert;
		const char *what;
	} want[] = {
		{ 0x00, 0x07, 0x03, "room 0, from build/orig_game.png" },
		{ SHAMUS_LAIR_ROOM, 0x05, 0x07, "the Lair, from vice_lair.mon" }
	};
	static const char *const names[8] = {
		"black", "white", "red", "cyan",
		"purple", "green", "blue", "yellow"
	};
	int failures = 0, i, seen[8];

	printf("captured rooms:\n");
	for (i = 0; i < (int) (sizeof want / sizeof want[0]); ++i) {
		uint8_t h = SHAMUS_WALL_HORZ_COLOUR(want[i].room);
		uint8_t v = SHAMUS_WALL_VERT_COLOUR(want[i].room);

		printf("  %-32s %s over %s\n", want[i].what,
		       names[h & 7], names[v & 7]);
		if (h != want[i].horz || v != want[i].vert) {
			printf("FAIL: wanted %s over %s\n",
			       names[want[i].horz & 7], names[want[i].vert & 7]);
			++failures;
		}
	}

	// Every colour a wall is ever painted must be one the VIC can show as a
	// hires foreground, and every room must distinguish its two
	// orientations or not, exactly as its data says.
	for (i = 0; i < 8; ++i)
		seen[i] = 0;
	for (i = 0; i < SHAMUS_ROOM_COUNT; ++i) {
		uint8_t h = SHAMUS_WALL_HORZ_COLOUR(i);
		uint8_t v = SHAMUS_WALL_VERT_COLOUR(i);

		if (h >= VIC_NFOREGROUNDS || v >= VIC_NFOREGROUNDS) {
			printf("FAIL: room %d uses a colour outside hires\n", i);
			++failures;
		}
		++seen[h & 7];
		++seen[v & 7];
	}

	printf("across the %d map rooms:", SHAMUS_ROOM_COUNT);
	for (i = 0; i < 8; ++i) {
		if (seen[i])
			printf(" %s x%d", names[i], seen[i]);
	}
	printf("\n");

	// The four-colour table would be pointless if only one ever came up.
	{
		int distinct = 0;

		for (i = 0; i < 8; ++i)
			distinct += (seen[i] != 0);
		if (distinct < 4) {
			printf("FAIL: only %d colours in use, expected the "
			       "table's four\n", distinct);
			++failures;
		}
	}

	printf("%s\n", failures ? "FAILURES" : "all colour checks passed");
	return failures ? 1 : 0;
}

// The three kinds of enemy. The point of this one is that they must behave
// *differently*: the port ran a single homing pool for a long time, and a
// three-pool version that homes three times over would look busier and still
// be wrong.
static int cmd_enemies(void)
{
	shamus_vic_t vic;
	shamus_rng_t rng = { 0, 0 };
	int failures = 0, kind;
	int closed[SHAMUS_ENEMY_KINDS], leapt[SHAMUS_ENEMY_KINDS];
	int px = 88, py = 88;

	printf("2000 tics in an empty room, player at (%d,%d):\n", px, py);
	for (kind = 0; kind < SHAMUS_ENEMY_KINDS; ++kind) {
		shamus_enemy_t e;
		int step, start, biggest = 0;

		shamus_vic_reset(&vic, ROOM_COLOUR);
		e.x = 20;
		e.y = 20;
		e.dir = 2;              /* rightwards, for the droid */
		e.alive = 1;
		start = (px - e.x) + (py - e.y);

		for (step = 0; step < 2000; ++step) {
			int ox = e.x, oy = e.y, d;

			shamus_enemy_update(&vic, kind, &e, px, py, 0, &rng,
			                    (uint8_t) step, (unsigned) step);
			d = (e.x - ox) * (e.x - ox) + (e.y - oy) * (e.y - oy);
			if (d > biggest)
				biggest = d;
		}

		closed[kind] = start - ((px - e.x) + (py - e.y));
		leapt[kind] = biggest;
		printf("  kind %d: closed %4d on the player, biggest single "
		       "step^2 %3d, shoots %d\n", kind, closed[kind],
		       leapt[kind], shamus_enemy_shoots(kind));
	}

	// A drone and a jumper hunt; a droid does not.
	if (closed[SHAMUS_ENEMY_DRONE] <= 0) {
		printf("FAIL: the Spiral Drone did not close on the player\n");
		++failures;
	}
	if (closed[SHAMUS_ENEMY_JUMPER] <= 0) {
		printf("FAIL: the Snap Jumper did not close on the player\n");
		++failures;
	}
	// The droid is told apart by its *step*, not by where it ends up --
	// where it ends up is wherever veering took it, and comparing that
	// against a homing enemy would be reading tea leaves. It moves on the
	// shot velocity table, so a cardinal heading covers two pixels on one
	// axis in one tic: a squared step of 4, which neither homing kind can
	// produce, since both move at most one pixel per axis.
	if (leapt[SHAMUS_ENEMY_DROID] != 4) {
		printf("FAIL: the Robo-Droid's biggest step^2 was %d, wanted "
		       "4 -- it should travel on the shot table\n",
		       leapt[SHAMUS_ENEMY_DROID]);
		++failures;
	}
	if (leapt[SHAMUS_ENEMY_DRONE] != 2) {
		printf("FAIL: the Spiral Drone stepped more than one pixel "
		       "per axis (step^2 %d)\n", leapt[SHAMUS_ENEMY_DRONE]);
		++failures;
	}

	// And only the jumper ever covers eight at once.
	if (leapt[SHAMUS_ENEMY_JUMPER] !=
	    2 * SHAMUS_JUMPER_LEAP * SHAMUS_JUMPER_LEAP) {
		printf("FAIL: the Snap Jumper's biggest step^2 was %d, "
		       "wanted %d\n", leapt[SHAMUS_ENEMY_JUMPER],
		       2 * SHAMUS_JUMPER_LEAP * SHAMUS_JUMPER_LEAP);
		++failures;
	}

	// And only two of the three shoot.
	if (!shamus_enemy_shoots(SHAMUS_ENEMY_DRONE) ||
	    !shamus_enemy_shoots(SHAMUS_ENEMY_DROID) ||
	    shamus_enemy_shoots(SHAMUS_ENEMY_JUMPER)) {
		printf("FAIL: the wrong kinds shoot\n");
		++failures;
	}

	// Spawning: three pools, and leaving a room in a hurry fills the next
	// one to capacity.
	{
		int total = 0;

		shamus_game_init(&game, 0);
		shamus_game_update(&game, SHAMUS_IN_FIRE, 0);
		for (kind = 0; kind < SHAMUS_ENEMY_KINDS; ++kind)
			total += game.enemy_count[kind];
		printf("room 0 on entry: %d + %d + %d enemies\n",
		       game.enemy_count[0], game.enemy_count[1],
		       game.enemy_count[2]);
		if (total == 0) {
			printf("FAIL: nothing spawned at all\n");
			++failures;
		}

		/* Step room immediately, so $9D is still running. */
		game.rush = SHAMUS_RUSH_FRAMES;
		shamus_game_update(&game, SHAMUS_IN_NEXT, 3);
		printf("after a rushed exit: %d + %d + %d\n",
		       game.enemy_count[0], game.enemy_count[1],
		       game.enemy_count[2]);
		for (kind = 0; kind < SHAMUS_ENEMY_KINDS; ++kind) {
			if (game.enemy_count[kind] > SHAMUS_POOL_SIZE) {
				printf("FAIL: pool %d overflowed (%d)\n",
				       kind, game.enemy_count[kind]);
				++failures;
			}
		}
	}

	printf("%s\n", failures ? "FAILURES" : "all enemy checks passed");
	return failures ? 1 : 0;
}

// The player: the sprite, the step, and the control scheme.
//
// None of this had a test before, because none of it was recovered -- the
// routine that draws the player was the oldest open question in the project.
static int cmd_player(void)
{
	int failures = 0, i, x0, y0;
	static const struct {
		unsigned in;
		int facing;
		const char *what;
	} faces[] = {
		/* Standing still is its own facing: same glyph as up and
		 * down, but frozen on frame 0. sub_B1A6 returns at loc_B1C6
		 * before the frame advance when nothing is pressed. */
		{ 0,                 SHAMUS_FACE_IDLE,  "idle" },
		{ SHAMUS_IN_UP,      SHAMUS_FACE_FRONT, "up" },
		{ SHAMUS_IN_DOWN,    SHAMUS_FACE_FRONT, "down" },
		{ SHAMUS_IN_RIGHT,   SHAMUS_FACE_RIGHT, "right" },
		{ SHAMUS_IN_LEFT,    SHAMUS_FACE_LEFT,  "left" },
		{ SHAMUS_IN_RIGHT | SHAMUS_IN_UP,   SHAMUS_FACE_RIGHT,
		  "up-right" },
		{ SHAMUS_IN_LEFT | SHAMUS_IN_DOWN,  SHAMUS_FACE_LEFT,
		  "down-left" },
		/* sub_B1A6 tests right before left, so both is right. */
		{ SHAMUS_IN_LEFT | SHAMUS_IN_RIGHT, SHAMUS_FACE_RIGHT,
		  "both" }
	};

	printf("facing, from sub_B1A6's order:\n");
	for (i = 0; i < (int) (sizeof faces / sizeof faces[0]); ++i) {
		int got = shamus_player_facing(faces[i].in);

		printf("  %-10s -> %d\n", faces[i].what, got);
		if (got != faces[i].facing) {
			printf("FAIL: %s gave facing %d, wanted %d\n",
			       faces[i].what, got, faces[i].facing);
			++failures;
		}
	}

	// Standing still must not animate. Draw it at two frame counts that
	// would give different frames for any moving facing, and check the
	// pixels are identical -- this is the bug that showed up on hardware
	// as the player jogging on the spot.
	{
		shamus_vic_t a, b;
		int k, differ = 0;

		shamus_vic_reset(&a, 1);
		shamus_vic_reset(&b, 1);
		shamus_draw_player(&a, 40, 40, 0, SHAMUS_FACE_IDLE);
		shamus_draw_player(&b, 40, 40, 2, SHAMUS_FACE_IDLE);
		for (i = 0; i < SHAMUS_CHARGEN_BYTES; ++i)
			differ += (a.chargen[i] != b.chargen[i]);
		printf("idle at two frame counts: %d bytes differ\n", differ);
		if (differ) {
			printf("FAIL: the idle sprite animates\n");
			++failures;
		}

		/* And up, which shares the glyph, must still animate. */
		shamus_vic_reset(&a, 1);
		shamus_vic_reset(&b, 1);
		shamus_draw_player(&a, 40, 40, 0, SHAMUS_FACE_FRONT);
		shamus_draw_player(&b, 40, 40, 2, SHAMUS_FACE_FRONT);
		differ = 0;
		for (k = 0; k < SHAMUS_CHARGEN_BYTES; ++k)
			differ += (a.chargen[k] != b.chargen[k]);
		if (!differ) {
			printf("FAIL: up and down stopped animating too\n");
			++failures;
		}
	}

	// The three figures must actually differ, or "directional" means
	// nothing -- and each must have two distinct frames.
	{
		int f, differ = 0;

		for (f = 0; f < SHAMUS_PLAYER_FACINGS; ++f) {
			if (memcmp(shamus_player[f][0], shamus_player[f][1],
			           SHAMUS_PLAYER_ROWS) != 0)
				++differ;
		}
		printf("facings with two distinct frames: %d of %d\n",
		       differ, SHAMUS_PLAYER_FACINGS);
		if (differ != SHAMUS_PLAYER_FACINGS) {
			printf("FAIL: a facing has identical frames\n");
			++failures;
		}
		if (memcmp(shamus_player[SHAMUS_FACE_LEFT][0],
		           shamus_player[SHAMUS_FACE_RIGHT][0],
		           SHAMUS_PLAYER_ROWS) == 0) {
			printf("FAIL: left and right are the same figure\n");
			++failures;
		}
	}

	// Two pixels an axis, per tic.
	shamus_game_init(&game, 0);
	shamus_game_update(&game, SHAMUS_IN_FIRE, 0);
	game.player_x = 80;
	game.player_y = 80;
	x0 = game.player_x;
	y0 = game.player_y;
	shamus_game_update(&game, SHAMUS_IN_RIGHT | SHAMUS_IN_DOWN, 1);
	printf("one tic down-right: (%d,%d) -> (%d,%d)\n", x0, y0,
	       game.player_x, game.player_y);
	if (game.player_x != x0 + SHAMUS_PLAYER_STEP ||
	    game.player_y != y0 + SHAMUS_PLAYER_STEP) {
		printf("FAIL: moved %d,%d, wanted %d on each axis\n",
		       game.player_x - x0, game.player_y - y0,
		       SHAMUS_PLAYER_STEP);
		++failures;
	}

	// Holding fire stops the player dead.
	x0 = game.player_x;
	y0 = game.player_y;
	shamus_game_update(&game, SHAMUS_IN_RIGHT | SHAMUS_IN_FIRE, 2);
	printf("same input with fire held: (%d,%d)\n",
	       game.player_x, game.player_y);
	if (game.player_x != x0 || game.player_y != y0) {
		printf("FAIL: the player moved while firing\n");
		++failures;
	}

	// And the fire latch: holding fire in one direction gives one shot.
	{
		int shots = 0;

		shamus_bullets_clear(&game.player_shots, SHAMUS_MAX_BULLETS);
		game.fire_latch = SHAMUS_FIRE_RELEASED;
		for (i = 0; i < 12; ++i) {
			shamus_bullets_clear(&game.player_shots,
			                     SHAMUS_MAX_BULLETS);
			shamus_game_update(&game,
			                   SHAMUS_IN_RIGHT | SHAMUS_IN_FIRE,
			                   (uint8_t) i);
			shots += (game.sfx & SHAMUS_SFX_SHOT) ? 1 : 0;
		}
		printf("fire held one way for 12 tics: %d shot%s\n",
		       shots, shots == 1 ? "" : "s");
		if (shots != 1) {
			printf("FAIL: a held fire should give exactly one\n");
			++failures;
		}

		/* Changing direction while held fires again. */
		shamus_bullets_clear(&game.player_shots, SHAMUS_MAX_BULLETS);
		shamus_game_update(&game, SHAMUS_IN_UP | SHAMUS_IN_FIRE, 20);
		if (!(game.sfx & SHAMUS_SFX_SHOT)) {
			printf("FAIL: changing direction did not fire\n");
			++failures;
		} else {
			printf("changing direction while held fired again\n");
		}

		/* Releasing resets the latch. */
		shamus_game_update(&game, 0, 21);
		if (game.fire_latch != SHAMUS_FIRE_RELEASED) {
			printf("FAIL: releasing fire did not reset the "
			       "latch\n");
			++failures;
		}

		/* Firing with the stick centred does nothing. */
		shamus_bullets_clear(&game.player_shots, SHAMUS_MAX_BULLETS);
		shamus_game_update(&game, SHAMUS_IN_FIRE, 22);
		if (game.sfx & SHAMUS_SFX_SHOT) {
			printf("FAIL: fired with no direction pressed\n");
			++failures;
		} else {
			printf("fire with the stick centred: no shot\n");
		}

		/* The hardware report: hold A, tap a direction, centre the
		 * stick, tap the same direction again. Both taps must fire.
		 *
		 * This is what $B201 being unconditional buys. Centring the
		 * stick under a held button stores $80 -- "no direction" is a
		 * latch value like any other -- so the second tap differs from
		 * what is latched and goes. An earlier version only stored the
		 * latch when a bullet was actually filed, which left it stuck
		 * on the first direction and swallowed every repeat. */
		shots = 0;
		game.fire_latch = SHAMUS_FIRE_RELEASED;
		for (i = 0; i < 4; ++i) {
			unsigned in = SHAMUS_IN_FIRE;

			/* Two tics pressed, two centred, twice over. */
			if ((i & 1) == 0)
				in |= SHAMUS_IN_RIGHT;
			shamus_bullets_clear(&game.player_shots,
			                     SHAMUS_MAX_BULLETS);
			shamus_game_update(&game, in, (uint8_t) (30 + i));
			shots += (game.sfx & SHAMUS_SFX_SHOT) ? 1 : 0;
		}
		printf("tap-centre-tap with fire held: %d shot%s\n",
		       shots, shots == 1 ? "" : "s");
		if (shots != 2) {
			printf("FAIL: a repeat tap under a held button must "
			       "fire again\n");
			++failures;
		}
	}

	printf("%s\n", failures ? "FAILURES" : "all player checks passed");
	return failures ? 1 : 0;
}

// Room $1B's sliding gate.
//
// The layout here is checked against a dump of the original's live screen RAM
// (tools/vice_gate.mon, $59 forced to $1B): with $9A = 3, columns 5 and 16
// hold $FE on rows 1-8 except row 4, which holds 0 in both. Pixels were no use
// for this -- the gate advances once every eighth pass of a loop that is
// itself over two fields long, so consecutive screenshots look identical.
static int cmd_gate(void)
{
	shamus_vic_t vic;
	int failures = 0, pos, row, col;

	printf("bars, by gap position:\n");
	for (pos = 0; pos < SHAMUS_GATE_POSITIONS; ++pos) {
		int bars = 0, gaps = 0, wrong = 0;

		shamus_vic_reset(&vic, 1);
		shamus_gate_paint(&vic, pos);

		for (row = 0; row < SHAMUS_ROWS; ++row) {
			for (col = 0; col < SHAMUS_COLS; ++col) {
				uint8_t v = vic.screen[row * SHAMUS_COLS + col];
				int on_bar = (col == 5 || col == 16) &&
				             row >= 1 && row <= 8;
				int is_gap = on_bar && row == 1 + pos;

				if (is_gap) {
					gaps += (v == 0);
					wrong += (v != 0);
				} else if (on_bar) {
					bars += (v == SHAMUS_VERT_CHAR);
					wrong += (v != SHAMUS_VERT_CHAR);
				} else if (v == SHAMUS_VERT_CHAR &&
				           vic.colour[row * SHAMUS_COLS + col]
				           == SHAMUS_GATE_COLOUR) {
					/* a bar cell outside the two columns */
					++wrong;
				}
			}
		}
		printf("  gap row %d: %2d bar cells, %d gap cells, %d wrong\n",
		       1 + pos, bars, gaps, wrong);
		if (bars != 14 || gaps != 2 || wrong != 0) {
			printf("FAIL: wanted 14 bar cells and 2 gaps\n");
			++failures;
		}
	}

	// Room $1B's own walls, against the same dump. Row 0 of the original
	// reads $FE at column 3 and $FF across columns 4-18 -- fifteen
	// horizontal cells, which is three five-cell segments and not three
	// four-cell ones. This is what caught the wall length being wrong.
	{
		int c;

		shamus_vic_reset(&vic, 1);
		shamus_install_walls(&vic);
		shamus_room_paint(&vic, SHAMUS_GATE_ROOM,
		                  SHAMUS_WALL_HORZ_COLOUR(SHAMUS_GATE_ROOM),
		                  SHAMUS_WALL_VERT_COLOUR(SHAMUS_GATE_ROOM));

		printf("room %d row 0:", SHAMUS_GATE_ROOM);
		for (c = 3; c <= 19; ++c)
			printf(" %02X", vic.screen[c]);
		printf("\n");

		if (vic.screen[3] != SHAMUS_VERT_CHAR) {
			printf("FAIL: column 3 of row 0 is not a vertical\n");
			++failures;
		}
		for (c = 4; c <= 18; ++c) {
			if (vic.screen[c] != SHAMUS_HORZ_CHAR) {
				printf("FAIL: row 0 column %d is %02X, the "
				       "original has $FF\n", c, vic.screen[c]);
				++failures;
			}
		}
		if (vic.screen[19] == SHAMUS_HORZ_CHAR) {
			printf("FAIL: row 0 runs past column 18\n");
			++failures;
		}
	}

	// The exact state the original was dumped in.
	{
		shamus_vic_reset(&vic, 1);
		shamus_gate_paint(&vic, 3);
		printf("against the $9A = 3 dump: col5/col16 rows 1-8 =");
		for (row = 1; row <= 8; ++row) {
			printf(" %02X/%02X", vic.screen[row * SHAMUS_COLS + 5],
			       vic.screen[row * SHAMUS_COLS + 16]);
		}
		printf("\n");
		for (row = 1; row <= 8; ++row) {
			uint8_t a = vic.screen[row * SHAMUS_COLS + 5];
			uint8_t b = vic.screen[row * SHAMUS_COLS + 16];
			uint8_t want = (row == 4) ? 0 : SHAMUS_VERT_CHAR;

			if (a != want || b != want) {
				printf("FAIL: row %d is %02X/%02X, wanted "
				       "%02X\n", row, a, b, want);
				++failures;
			}
		}
	}

	// Shooting it removes it, and only a shot in the corridor between the
	// two bars counts.
	{
		int outside, inside;

		shamus_game_init(&game, 0);
		shamus_game_update(&game, SHAMUS_IN_FIRE, 0);
		while (shamus_room_record(game.level, game.room)
		       != SHAMUS_GATE_ROOM)
			shamus_game_update(&game, SHAMUS_IN_NEXT, 1);

		printf("in room %d, gate at %d\n", game.room, game.gate);

		/* A shot short of the corridor does nothing. */
		shamus_bullet_fire(&game.player_shots,
		                   SHAMUS_GATE_SHOT_X0 - 4, 60, 2);
		shamus_game_update(&game, 0, 2);
		outside = (game.gate != SHAMUS_GATE_FROZEN);

		/* One inside it freezes the gate. */
		shamus_bullet_fire(&game.player_shots,
		                   SHAMUS_GATE_SHOT_X0 + 4, 60, 2);
		shamus_game_update(&game, 0, 3);
		inside = (game.gate == SHAMUS_GATE_FROZEN);

		printf("shot outside the corridor left it running: %d; "
		       "inside froze it: %d\n", outside, inside);
		if (!outside || !inside) {
			printf("FAIL: the freeze fires on the wrong shots\n");
			++failures;
		}

		/* And a frozen gate is gone, not stopped. */
		if (inside) {
			int lit = 0;

			for (row = 1; row <= 8; ++row) {
				lit += (game.vic.screen[row * SHAMUS_COLS + 5]
				        == SHAMUS_VERT_CHAR);
			}
			printf("after freezing, %d of 8 bar cells remain\n",
			       lit);
			if (lit != 0) {
				printf("FAIL: freezing left the bars up; it "
				       "should remove them\n");
				++failures;
			}
		}

		/* Leaving the room puts it back. */
		shamus_game_update(&game, SHAMUS_IN_NEXT, 4);
		if (game.gate != SHAMUS_GATE_IDLE) {
			printf("FAIL: the freeze survived leaving the room "
			       "(gate %d)\n", game.gate);
			++failures;
		} else {
			printf("leaving the room reset it to %d, as $BA19 "
			       "does\n", game.gate);
		}
	}

	printf("%s\n", failures ? "FAILURES" : "all gate checks passed");
	return failures ? 1 : 0;
}

// Sprite heights, against the argument each drawing routine passes loc_B5CB.
//
// This exists because the port got the rule backwards once. loc_B5CB is
//
//     STA $0D ... LDY $0D
//     loc_B5D8  ... plot row Y ... DEY : BPL loc_B5D8
//
// so Y runs from the argument down to zero *inclusive* and it draws A + 1
// rows. Reading it as A shortened every sprite in the game by one row, which
// looks like nothing on a screenshot and is wrong everywhere.
static int cmd_rows(void)
{
	static const struct {
		const char *what;
		int arg;        /* the LDA #$nn the routine passes */
		int rows;       /* what the port uses */
	} want[] = {
		{ "keyhole, sub_AE8E",     0x0F, 0 },
		{ "key, sub_AE9B",         0x0B, 0 },
		{ "extra life, loc_AEA8",  0x0A, 0 },
		{ "mystery, loc_AEC4",     0x09, 0 },
		{ "snap jumper, sub_AC91", 0x07, 0 },
		{ "shadow, sub_AD36",      0x0B, 0 },
		{ "lair shadow, sub_AF15", 0x17, 0 },
		{ "life icon, sub_AA33",   0x0A, 0 },
		{ "enemies, various",      0x07, 0 }
	};
	int rows[9];
	int failures = 0, i, n;

	rows[0] = shamus_icon_rows[SHAMUS_ICON_KEYHOLE];
	rows[1] = shamus_icon_rows[SHAMUS_ICON_KEY];
	rows[2] = shamus_icon_rows[SHAMUS_ICON_EXTRA];
	rows[3] = shamus_icon_rows[SHAMUS_ICON_MYSTERY];
	rows[4] = shamus_icon_rows[SHAMUS_ICON_SNAP];
	rows[5] = SHAMUS_SHADOW_ROWS;
	rows[6] = SHAMUS_LAIR_SHADOW_ROWS;
	rows[7] = SHAMUS_LIFE_ROWS;
	rows[8] = SHAMUS_ENEMY_ROWS;

	n = (int) (sizeof want / sizeof want[0]);
	printf("loc_B5CB draws A + 1 rows:\n");
	for (i = 0; i < n; ++i) {
		printf("  %-24s A=$%02X -> %2d rows, port has %2d\n",
		       want[i].what, want[i].arg, want[i].arg + 1, rows[i]);
		if (rows[i] != want[i].arg + 1) {
			printf("FAIL: %s is %d rows, wanted %d\n",
			       want[i].what, rows[i], want[i].arg + 1);
			++failures;
		}
	}

	printf("%s\n", failures ? "FAILURES" : "all row-count checks passed");
	return failures ? 1 : 0;
}

// Extra Life and Mystery -- the two collectables that are not keys.
//
// Walk the player onto each in turn and check what it does. The Mystery is a
// gamble with five outcomes, so it is driven repeatedly until all five have
// been seen; if any is unreachable the roll is biased and the test says so.
static void put_player_on(int kind)
{
	int x, y;

	shamus_collectable_pos(kind, &x, &y);
	game.player_x = x;
	game.player_y = y;
}

static int cmd_collect(void)
{
	int failures = 0, i, seen[SHAMUS_MYSTERY_OUTCOMES], tries;

	// Which rooms carry what, and nowhere else.
	printf("rooms carrying each:\n");
	for (i = 0; i < SHAMUS_COLLECT_KINDS; ++i) {
		int room, found = 0;

		printf("  kind %d:", i);
		for (room = 0; room < SHAMUS_ROOM_COUNT; ++room) {
			if (shamus_collectable_at(room, i) >= 0) {
				printf(" %d", room);
				++found;
			}
		}
		printf("\n");
		if (found != SHAMUS_COLLECT_ROOMS) {
			printf("FAIL: kind %d is in %d rooms, wanted %d\n",
			       i, found, SHAMUS_COLLECT_ROOMS);
			++failures;
		}
	}

	// An Extra Life is exactly that, and the lives display must follow it
	// rather than waiting for the next room.
	{
		int lives0;

		shamus_game_init(&game, 0);
		shamus_game_update(&game, SHAMUS_IN_FIRE, 0);
		while (shamus_collectable_at(game.room,
		                             SHAMUS_COLLECT_EXTRA) < 0)
			shamus_game_update(&game, SHAMUS_IN_NEXT, 1);

		lives0 = game.lives;
		put_player_on(SHAMUS_COLLECT_EXTRA);
		shamus_game_update(&game, 0, 2);

		printf("extra life in room %d: lives %d -> %d, sfx %x\n",
		       game.room, lives0, game.lives, game.sfx);
		if (game.lives != lives0 + 1) {
			printf("FAIL: it did not give a life\n");
			++failures;
		}
		if (!(game.sfx & SHAMUS_SFX_PICKUP)) {
			printf("FAIL: no pickup sound was raised\n");
			++failures;
		}

		// And it is gone -- walking over the spot again does nothing.
		lives0 = game.lives;
		put_player_on(SHAMUS_COLLECT_EXTRA);
		shamus_game_update(&game, 0, 3);
		if (game.lives != lives0) {
			printf("FAIL: it was taken twice\n");
			++failures;
		}
	}

	// The Mystery, and all five of its outcomes.
	for (i = 0; i < SHAMUS_MYSTERY_OUTCOMES; ++i)
		seen[i] = 0;

	for (tries = 0; tries < 4000; ++tries) {
		shamus_game_init(&game, 0);
		shamus_game_update(&game, SHAMUS_IN_FIRE, 0);
		while (shamus_collectable_at(game.room,
		                             SHAMUS_COLLECT_MYSTERY) < 0)
			shamus_game_update(&game, SHAMUS_IN_NEXT,
			                   (uint8_t) tries);

		put_player_on(SHAMUS_COLLECT_MYSTERY);
		shamus_game_update(&game, 0, (uint8_t) (tries * 7 + 1));

		if (game.mystery_roll >= 0 &&
		    game.mystery_roll < SHAMUS_MYSTERY_OUTCOMES)
			++seen[game.mystery_roll];
	}

	printf("mystery over %d takes:", tries);
	for (i = 0; i < SHAMUS_MYSTERY_OUTCOMES; ++i)
		printf(" %d:%d", i, seen[i]);
	printf("\n");
	for (i = 0; i < SHAMUS_MYSTERY_OUTCOMES; ++i) {
		if (seen[i] == 0) {
			printf("FAIL: outcome %d never came up -- the roll is "
			       "biased or an outcome is unreachable\n", i);
			++failures;
		}
	}

	// Each outcome does what it says. Driving them through the game would
	// mean waiting for the right roll, so they are checked directly.
	{
		shamus_game_init(&game, 0);
		shamus_game_update(&game, SHAMUS_IN_FIRE, 0);

		if (shamus_speed_mask[SHAMUS_MYSTERY_FAST] != 0) {
			printf("FAIL: the fastest outcome does not reach a "
			       "mask of zero (got %02X)\n",
			       shamus_speed_mask[SHAMUS_MYSTERY_FAST]);
			++failures;
		} else {
			printf("the worst outcome sets $2A = %d, mask %02X -- "
			       "every enemy steps every frame\n",
			       SHAMUS_MYSTERY_FAST,
			       shamus_speed_mask[SHAMUS_MYSTERY_FAST]);
		}
		if (SHAMUS_MYSTERY_SHADOW_WAIT < SHAMUS_ROAM_ARRIVES) {
			printf("FAIL: the Shadow outcome would not summon "
			       "it\n");
			++failures;
		}
	}

	printf("%s\n", failures ? "FAILURES" : "all collectable checks passed");
	return failures ? 1 : 0;
}

// The Shadow that roams ordinary rooms. Not the Lair's -- see cmd_lair for
// that one; these are two versions of the same character and the game runs
// exactly one of them depending on the level.
static int cmd_roamer(void)
{
	int failures = 0, i, x0, y0;

	shamus_game_init(&game, 0);
	shamus_game_update(&game, SHAMUS_IN_FIRE, 0);

	if (game.roam_live) {
		printf("FAIL: the Shadow was already there on arrival\n");
		++failures;
	}

	// It waits. Three wraps of the frame counter, and the counter is
	// free-running rather than reset per room, so the first wrap lands
	// wherever it lands -- this only asserts that it is not immediate.
	for (i = 0; i < 400 && !game.roam_live; ++i)
		shamus_game_update(&game, 0, (uint8_t) i);
	if (game.roam_live) {
		printf("FAIL: the Shadow arrived after only %d tics\n", i);
		++failures;
	}

	for (; i < 4000 && !game.roam_live; ++i)
		shamus_game_update(&game, 0, (uint8_t) i);
	if (!game.roam_live) {
		printf("FAIL: the Shadow never arrived\n");
		++failures;
		printf("%s\n", "FAILURES");
		return 1;
	}
	printf("arrived after %d tics at (%d,%d), wait counter %d\n",
	       i, game.roam_x, game.roam_y, game.roam_wait);

	if (game.roam_x != SHAMUS_ROAM_X || game.roam_y != SHAMUS_ROAM_Y) {
		printf("FAIL: arrived at (%d,%d), wanted (%d,%d)\n",
		       game.roam_x, game.roam_y, SHAMUS_ROAM_X, SHAMUS_ROAM_Y);
		++failures;
	}

	// It has to be visible, not merely present. Being XOR-drawn, an
	// erase/draw pair that does not balance leaves it invisible while
	// every state check still passes -- so count what is actually on
	// screen where it stands.
	{
		int px, py, lit = 0;

		shamus_compose(&game.vic, surface, SHAMUS_W);
		for (py = game.roam_y;
		     py < game.roam_y + SHAMUS_SHADOW_ROWS; ++py) {
			for (px = game.roam_x; px < game.roam_x + 8; ++px) {
				if (px < SHAMUS_W && py < SHAMUS_H &&
				    surface[py * SHAMUS_W + px])
					++lit;
			}
		}
		printf("%d pixels lit where it stands\n", lit);
		if (lit == 0) {
			printf("FAIL: it is present in state but not drawn\n");
			++failures;
		}
	}

	// Two pixels an axis, every tic. Park the player somewhere it has to
	// travel towards and watch one step.
	game.player_x = 120;
	game.player_y = 120;
	x0 = game.roam_x;
	y0 = game.roam_y;
	shamus_game_update(&game, 0, 1);
	printf("one tic towards (120,120): (%d,%d) -> (%d,%d)\n",
	       x0, y0, game.roam_x, game.roam_y);
	if (game.roam_x != x0 + SHAMUS_ROAM_STEP ||
	    game.roam_y != y0 + SHAMUS_ROAM_STEP) {
		printf("FAIL: it moved %d,%d, wanted %d on each axis\n",
		       game.roam_x - x0, game.roam_y - y0, SHAMUS_ROAM_STEP);
		++failures;
	}

	// A shot stuns rather than kills, and does not score.
	{
		int score0 = game.score;

		x0 = game.roam_x;
		y0 = game.roam_y;
		// The shot covers 8 px a tic leftward; seed it so its first
		// move lands it on the roamer.
		shamus_bullet_fire(&game.player_shots, game.roam_x + 8,
		                   game.roam_y + SHAMUS_ROAM_AIM_DY - 3, 6);
		shamus_game_update(&game, 0, 2);

		if (!game.roam_stun) {
			printf("FAIL: a hit did not stun it\n");
			++failures;
		}
		if (!game.roam_live) {
			printf("FAIL: a hit killed it; it should survive\n");
			++failures;
		}
		if (game.score != score0) {
			printf("FAIL: hitting it scored %d\n",
			       game.score - score0);
			++failures;
		}
		printf("shot it: stun %d frames, still alive %d, score "
		       "unchanged\n", game.roam_stun, game.roam_live);

		// Stunned means still. It must not move while the clock runs.
		x0 = game.roam_x;
		y0 = game.roam_y;
		shamus_game_update(&game, 0, 3);
		if (game.roam_x != x0 || game.roam_y != y0) {
			printf("FAIL: it moved while stunned\n");
			++failures;
		}

		// And it starts again when the clock runs out.
		for (i = 0; i < SHAMUS_ROAM_STUN + 4 && game.roam_stun; ++i)
			shamus_game_update(&game, 0, (uint8_t) i);
		printf("stun ran out after %d more tics\n", i);
		x0 = game.roam_x;
		shamus_game_update(&game, 0, 4);
		if (game.roam_x == x0) {
			printf("FAIL: it stayed still after the stun ended\n");
			++failures;
		}
	}

	// Walking into another room leaves it behind.
	shamus_game_update(&game, SHAMUS_IN_NEXT, 5);
	if (game.roam_live) {
		printf("FAIL: it followed the player into the next room\n");
		++failures;
	} else {
		printf("changing room cleared it, as $B9C6 does\n");
	}

	printf("%s\n", failures ? "FAILURES" : "all roamer checks passed");
	return failures ? 1 : 0;
}

// Keys, keyholes and the doors they open -- the game's objective.
static int solid_cells(shamus_vic_t *vic, int room, uint8_t items)
{
	int i, n = 0;

	shamus_vic_reset(vic, ROOM_COLOUR);
	shamus_install_walls(vic);
	shamus_room_paint(vic, room, SHAMUS_WALL_HORZ_COLOUR(room),
	                  SHAMUS_WALL_VERT_COLOUR(room));
	shamus_paint_doors(vic, room, items, SHAMUS_WALL_VERT_COLOUR(room));

	for (i = 0; i < SHAMUS_CELLS; ++i)
		n += (vic->screen[i] >= SHAMUS_SOLID_FIRST);
	return n;
}

static int cmd_items(void)
{
	shamus_vic_t vic;
	int failures = 0, i;

	// Standing on a key takes it; standing anywhere else does not.
	printf("keys:\n");
	for (i = 0; i < SHAMUS_KEYS; ++i) {
		const shamus_key_site_t *s = &shamus_key_sites[i];
		uint8_t items = 0;

		if (!shamus_take_item(s->room, SHAMUS_KEY_DRAW_X,
		                      SHAMUS_KEY_RECT_Y0, &items) ||
		    items != s->bit) {
			printf("FAIL: room %d did not give key %02X\n",
			       s->room, s->bit);
			++failures;
			continue;
		}

		/* Taking it twice must not fire the repaint a second time. */
		if (shamus_take_item(s->room, SHAMUS_KEY_DRAW_X,
		                     SHAMUS_KEY_RECT_Y0, &items)) {
			printf("FAIL: key %02X was taken twice\n", s->bit);
			++failures;
		}

		/* The same spot in a room with no key gives nothing. */
		items = 0;
		if (shamus_take_item(SHAMUS_ROOM_COUNT - 1, SHAMUS_KEY_DRAW_X,
		                     SHAMUS_KEY_RECT_Y0, &items)) {
			printf("FAIL: a key turned up in the wrong room\n");
			++failures;
		}

		printf("  room %2d, bit %02X, colour %d\n", s->room, s->bit,
		       s->colour);
	}

	// A keyhole needs its own key, and opening it removes a wall.
	printf("keyholes:\n");
	for (i = SHAMUS_KEYS; i < SHAMUS_KEY_SITES; ++i) {
		const shamus_key_site_t *s = &shamus_key_sites[i];
		uint8_t items = 0;
		int shut, open;

		if (shamus_take_item(s->room, SHAMUS_HOLE_DRAW_X,
		                     SHAMUS_KEY_RECT_Y0, &items)) {
			printf("FAIL: keyhole %02X opened with no key\n",
			       s->bit);
			++failures;
		}

		/* The wrong key is no better than none. */
		items = (uint8_t) (0xE0 & ~s->requires);
		if (shamus_take_item(s->room, SHAMUS_HOLE_DRAW_X,
		                     SHAMUS_KEY_RECT_Y0, &items)) {
			printf("FAIL: keyhole %02X opened with the wrong "
			       "key\n", s->bit);
			++failures;
		}

		items = s->requires;
		if (!shamus_take_item(s->room, SHAMUS_HOLE_DRAW_X,
		                      SHAMUS_KEY_RECT_Y0, &items) ||
		    !(items & s->bit)) {
			printf("FAIL: keyhole %02X did not open with its "
			       "key\n", s->bit);
			++failures;
			continue;
		}

		// The door is four cells at a fixed offset. It is *not* four
		// new cells: it overlaps whatever the room's own record puts
		// there, so counting solid cells before and after does not
		// give four. Check the four cells themselves.
		shut = solid_cells(&vic, s->room, 0);
		{
			int k, all_solid = 1;

			for (k = 0; k < SHAMUS_WALL_LEN; ++k) {
				int cell = SHAMUS_LOCKED_DOOR_OFFSET
				         + k * SHAMUS_COLS;

				if (vic.screen[cell] < SHAMUS_SOLID_FIRST)
					all_solid = 0;
			}
			if (!all_solid) {
				printf("FAIL: keyhole %02X shut but its door "
				       "is not solid\n", s->bit);
				++failures;
			}
		}

		open = solid_cells(&vic, s->room, s->bit);
		printf("  room %2d, needs %02X, sets %02X; %d wall cells "
		       "shut, %d open\n", s->room, s->requires, s->bit,
		       shut, open);

		// Opening it must remove some wall and must leave the rest of
		// the room alone. Comparing against a paint with no door at
		// all is what says "only the door changed".
		if (open >= shut) {
			printf("FAIL: opening keyhole %02X removed nothing\n",
			       s->bit);
			++failures;
		}
		{
			shamus_vic_t plain;
			int k, differs = 0;

			shamus_vic_reset(&plain, ROOM_COLOUR);
			shamus_install_walls(&plain);
			shamus_room_paint(&plain, s->room,
			                  SHAMUS_WALL_HORZ_COLOUR(s->room),
			                  SHAMUS_WALL_VERT_COLOUR(s->room));
			for (k = 0; k < SHAMUS_CELLS; ++k) {
				if (plain.screen[k] != vic.screen[k])
					++differs;
			}
			if (differs) {
				printf("FAIL: an opened keyhole left %d cells "
				       "changed; it should leave none\n",
				       differs);
				++failures;
			}
		}
	}

	// A room with no keyhole must not grow a door whatever $88 holds.
	{
		int a = solid_cells(&vic, 0, 0x00);
		int b = solid_cells(&vic, 0, 0xFF);

		if (a != b) {
			printf("FAIL: room 0 changed with $88 (%d -> %d)\n",
			       a, b);
			++failures;
		}
	}

	// Taking a key repaints the room but must NOT respawn the enemies:
	// loc_B945 jumps into the entry sequence one call past sub_AFA3, so
	// the pools keep what is alive in them. Keyholes go through the same
	// take path. Found on real hardware as a full respawn on every key.
	{
		const shamus_key_site_t *s = &shamus_key_sites[0];
		int k, j, alive_before = 0, alive_after = 0, drifted = 0;
		int px[SHAMUS_ENEMY_KINDS][SHAMUS_POOL_SIZE];
		int py[SHAMUS_ENEMY_KINDS][SHAMUS_POOL_SIZE];

		shamus_game_init(&game, 0);
		shamus_game_update(&game, SHAMUS_IN_FIRE, 0);
		// Enter the key's room properly, via the debug tour.
		if (s->room < SHAMUS_ROOM_COUNT - 1) {
			game.room = s->room + 1;
			shamus_game_update(&game, SHAMUS_IN_PREV, 1);
		} else {
			game.room = s->room - 1;
			shamus_game_update(&game, SHAMUS_IN_NEXT, 1);
		}

		// A known pool: one of each kind, parked in a top corner well
		// away from the key, everything else dead.
		for (k = 0; k < SHAMUS_ENEMY_KINDS; ++k)
			for (j = 0; j < SHAMUS_POOL_SIZE; ++j) {
				shamus_enemy_t *e = &game.enemies[k][j];

				e->alive = (j == 0);
				e->x = 150 + 8 * k;
				e->y = 20;
				px[k][j] = e->x;
				py[k][j] = e->y;
				alive_before += e->alive;
			}

		game.player_x = SHAMUS_KEY_DRAW_X;
		game.player_y = (SHAMUS_KEY_RECT_Y0 + SHAMUS_KEY_RECT_Y1) / 2;
		shamus_game_update(&game, 0, 3);

		if (!(game.items & s->bit)) {
			printf("FAIL: standing on the key did not take it "
			       "(dying=%d lives=%d room=%d)\n",
			       game.dying, game.lives, game.room);
			++failures;
		}
		for (k = 0; k < SHAMUS_ENEMY_KINDS; ++k)
			for (j = 0; j < SHAMUS_POOL_SIZE; ++j) {
				const shamus_enemy_t *e = &game.enemies[k][j];

				alive_after += e->alive;
				if (e->alive &&
				    (e->x - px[k][j] > 8 ||
				     px[k][j] - e->x > 8 ||
				     e->y - py[k][j] > 8 ||
				     py[k][j] - e->y > 8))
					++drifted;
			}
		if (alive_after != alive_before || drifted) {
			printf("FAIL: taking the key changed the pools "
			       "(%d -> %d alive, %d relocated)\n",
			       alive_before, alive_after, drifted);
			++failures;
		} else {
			printf("key taken in room %d: %d enemies before, %d "
			       "after, none relocated\n",
			       s->room, alive_before, alive_after);
		}
	}

	printf("%s\n", failures ? "FAILURES" : "all item checks passed");
	return failures ? 1 : 0;
}

// The game speed, $86 -- a busy-wait plus the pass's real work in the
// original, a cycle budget here.
//
// Every expected value below is pinned against a measurement of the
// cartridge running in NTSC VICE (tools/vice_ticrate.py, 2026-08-11): the
// busy-wait costs exactly 31256/22456/13656/4856 cycles by setting, in-game
// passes idle in room 0 with every pool full measured 12.65/15.0/16.2/20.0
// tics/s (the spread across settings there is gameplay RNG in the work
// term), and the title loop quantizes to 3/2/2/1 fields a pass.
static int run_field_ms(int setting, int total_ms, int step_ms, int stay_title)
{
	int ms, ticks = 0;
	unsigned before;

	shamus_game_init(&game, setting);
	if (!stay_title)
		shamus_game_update(&game, SHAMUS_IN_FIRE, 0);
	game.selected = setting;
	game.tic_acc = 0;
	game.pause_acc = 0;   /* starting the game charges the entry pause */

	for (ms = 0; ms < total_ms; ms += step_ms) {
		before = game.frames;
		shamus_game_field(&game, 0, (uint8_t) ms, (unsigned) step_ms);
		ticks += (int) (game.frames - before);
	}
	return ticks;
}

// Set up mid-play with a known live-enemy count, parked far from the player
// so a tic or two cannot change anything.
static void setup_play_with_enemies(int setting, int live)
{
	int k, i, n = 0;

	shamus_game_init(&game, setting);
	shamus_game_update(&game, SHAMUS_IN_FIRE, 0);
	game.selected = setting;
	game.tic_acc = 0;
	game.pause_acc = 0;
	for (k = 0; k < SHAMUS_ENEMY_KINDS; k++)
		for (i = 0; i < SHAMUS_POOL_SIZE; i++) {
			shamus_enemy_t *e = &game.enemies[k][i];

			e->alive = (n++ < live);
			e->x = 24 + 8 * i;
			e->y = 24;
		}
}

static int cmd_speed(void)
{
	// The title's field quantization: 60.28 field/s over 3/2/2/1 fields.
	static const int title_want[4] = { 200, 301, 301, 602 };
	int failures = 0, s;

	printf("title loop over ten simulated seconds, by setting:\n");
	for (s = 0; s < 4; ++s) {
		int ticks = run_field_ms(s, 10000, 2, 1);

		printf("  %d %-8s %4d ticks = %5.1f/s\n",
		       s, shamus_difficulty_names[s], ticks, ticks / 10.0);
		if (ticks < title_want[s] - 2 || ticks > title_want[s] + 2) {
			printf("FAIL: title at %d ran %d tics/10s, wanted %d\n",
			       s, ticks, title_want[s]);
			++failures;
		}
	}

	// The same total in coarse steps: the accumulator keeps sub-tic phase
	// across fields, so 40 ms fields must not lose time against 2 ms ones.
	{
		int coarse = run_field_ms(0, 10000, 40, 1);

		printf("title Beginner in 40 ms fields: %d tics/10s\n", coarse);
		if (coarse < title_want[0] - 2 || coarse > title_want[0] + 2) {
			printf("FAIL: coarse fields ran %d tics/10s, "
			       "wanted %d\n", coarse, title_want[0]);
			++failures;
		}
	}

	// Pin the in-game tic cost at a full room: with all 21 alive the model
	// charges 31256 + 24500 + 21*1195 = 80851 cycles, the measured 12.65
	// tics/s. 78 ms is just under one tic; 2 ms more tips it over.
	{
		int t1, t2;

		setup_play_with_enemies(0, 21);
		t1 = shamus_game_field(&game, 0, 0, 78);
		t2 = shamus_game_field(&game, 0, 0, 2);
		printf("Beginner full room: %d tics at 78 ms, "
		       "%d after +2 ms\n", t1, t2);
		if (t1 != 0 || t2 != 1) {
			printf("FAIL: full-room tic cost is off the measured "
			       "80786 cycles\n");
			++failures;
		}
	}

	// An emergent ten seconds from a fresh room: the rate must live
	// between the full-room and cleared-room endpoints wherever the
	// spawn RNG lands.
	{
		int ticks = run_field_ms(0, 10000, 2, 0);

		printf("Beginner, fresh room, ten seconds: %d tics\n", ticks);
		if (ticks < 120 || ticks > 185) {
			printf("FAIL: emergent rate %d tics/10s is outside "
			       "12.0..18.5/s\n", ticks);
			++failures;
		}
	}

	// A cleared room runs faster -- the original's work shrinks with the
	// enemy count, and the cost model must reproduce that.
	{
		int k, i, ms, ticks = 0;
		unsigned before;

		shamus_game_init(&game, 0);
		shamus_game_update(&game, SHAMUS_IN_FIRE, 0);
		game.selected = 0;
		game.tic_acc = 0;
		game.pause_acc = 0;
		for (k = 0; k < SHAMUS_ENEMY_KINDS; k++)
			for (i = 0; i < SHAMUS_POOL_SIZE; i++)
				game.enemies[k][i].alive = 0;
		for (ms = 0; ms < 5000; ms += 2) {
			before = game.frames;
			shamus_game_field(&game, 0, (uint8_t) ms, 2);
			ticks += (int) (game.frames - before);
		}
		printf("Beginner, room cleared: %d tics in 5 s\n", ticks);
		/* 1022727 / (31256 + 24500) = 18.3/s -> 91 in 5 s -- the
		 * reference playthrough's lightest stretches run ~18.2. */
		if (ticks < 89 || ticks > 93) {
			printf("FAIL: cleared room ran %d tics/5s, "
			       "wanted ~91\n", ticks);
			++failures;
		}
	}

	// Two tics in one field must not lose the first tic's sound: the shot
	// fires on the first tic and the fire latch silences the second, so
	// only the accumulated sfx still carries it.
	{
		shamus_game_init(&game, 0);
		shamus_game_update(&game, SHAMUS_IN_FIRE, 0);
		game.selected = 0;
		game.tic_acc = 0;
		game.pause_acc = 0;
		game.sfx = 0;
		if (shamus_game_field(&game, SHAMUS_IN_FIRE | SHAMUS_IN_RIGHT,
		                      0, 200) < 2) {
			printf("FAIL: 200 ms did not run two tics\n");
			++failures;
		} else if (!(game.sfx & SHAMUS_SFX_SHOT)) {
			printf("FAIL: first tic's shot sfx was lost\n");
			++failures;
		}
	}

	// Death runs sub_A4BC as 53 animation tics a field apart -- the
	// measured 905k cycles -- and only then takes the life and respawns
	// (which itself charges the 87.5k room-paint pause). From contact to
	// control is ~0.99 s, and the life must not come off early.
	{
		int t, ms, before;

		setup_play_with_enemies(0, 21);
		game.enemies[0][0].x = game.player_x;
		game.enemies[0][0].y = game.player_y;
		before = game.lives;
		t = shamus_game_field(&game, 0, 0, 80);
		if (t < 1 || !(game.sfx & SHAMUS_SFX_DEATH) ||
		    game.dying != SHAMUS_DEATH_TICS) {
			printf("FAIL: contact did not start the death "
			       "animation (tics=%d dying=%d)\n",
			       t, game.dying);
			++failures;
		}
		for (ms = 0; ms < 800; ms += 2)
			shamus_game_field(&game, 0, 0, 2);
		if (game.lives != before || game.dying == 0) {
			printf("FAIL: the death resolved early "
			       "(lives %d, dying %d)\n",
			       game.lives, game.dying);
			++failures;
		}
		for (ms = 0; ms < 400; ms += 2)
			shamus_game_field(&game, 0, 0, 2);
		if (game.lives != before - 1 || game.dying != 0) {
			printf("FAIL: the death never resolved "
			       "(lives %d, dying %d)\n",
			       game.lives, game.dying);
			++failures;
		}
		printf("death animation held %d tics, then the respawn\n",
		       SHAMUS_DEATH_TICS);
	}

	// The level-complete fanfare: crossing into room $20 freezes play for
	// sub_A760's measured 3.24 s while the 1280-point bonus counts up,
	// and only then does level two begin at room 0.
	{
		int ms, before_score, before_level;

		setup_play_with_enemies(0, 0);
		game.room = SHAMUS_ROOM_COUNT - 1;      /* right edge -> $20 */
		game.player_x = SHAMUS_EDGE_RIGHT;      /* already past it */
		game.player_y = 0x42;                   /* the door corridor */
		before_score = game.score;
		before_level = game.level;
		shamus_game_update(&game, 0, 2);
		if (game.fanfare != SHAMUS_FANFARE_STEPS ||
		    !(game.sfx & SHAMUS_SFX_FANFARE)) {
			printf("FAIL: the exit did not start the fanfare "
			       "(fanfare=%d)\n", game.fanfare);
			++failures;
		}
		for (ms = 0; ms < 3000; ms += 2)
			shamus_game_field(&game, 0, 0, 2);
		if (game.fanfare == 0) {
			printf("FAIL: the fanfare resolved early\n");
			++failures;
		}
		for (ms = 0; ms < 500; ms += 2)
			shamus_game_field(&game, 0, 0, 2);
		if (game.fanfare != 0 || game.level != before_level + 1 ||
		    game.room != 0 ||
		    game.score != before_score + SHAMUS_LEVEL_BONUS) {
			printf("FAIL: after the fanfare: level %d room %d "
			       "score +%d (wanted level %d room 0 +%d)\n",
			       game.level, game.room,
			       game.score - before_score,
			       before_level + 1, SHAMUS_LEVEL_BONUS);
			++failures;
		}
		printf("fanfare held %d steps for +%d, then level %d room 0\n",
		       SHAMUS_FANFARE_STEPS, SHAMUS_LEVEL_BONUS, game.level);
	}

	printf("%s\n", failures ? "FAILURES" : "all speed checks passed");
	return failures ? 1 : 0;
}

// The dirty-cell composer against the from-scratch one, over a long random
// session. shamus_compose_dirty only touches marked cells, so any writer
// that forgets to mark shows up here as a stale cell -- the exact class of
// bug a screenshot cannot catch and the golden hashes (which use the full
// composer) cannot either.
static int cmd_dirty(void)
{
	static uint8_t inc[SHAMUS_H * SHAMUS_W];
	static uint8_t ref[SHAMUS_H * SHAMUS_W];
	unsigned t;
	int compares = 0;

	shamus_game_init(&game, 0);

	for (t = 0; t < 12000; ++t) {
		unsigned in = 0;

		// The first stretch stays on the title cycling the difficulty
		// -- that exercises the legend, the icons and the walker; then
		// fire starts the game, and the rest walks, shoots, and hops
		// rooms often enough to cross room $1B's gate and a level.
		if (t < 100) {
			if ((t & 7) == 0)
				in = SHAMUS_IN_SELECT;
		} else if (t == 100) {
			in = SHAMUS_IN_FIRE;
		} else {
			in = (t & 1) ? SHAMUS_IN_RIGHT : SHAMUS_IN_DOWN;
			if ((t & 15) == 0)
				in |= SHAMUS_IN_FIRE;
			// Often enough that the debug tour crosses level two,
			// the Lair, and wraps back to level one within the run.
			if ((t & 0x7F) == 0x7F)
				in |= SHAMUS_IN_NEXT;
		}

		shamus_game_update(&game, in, (uint8_t) (t * 13));

		// Composing on most tics but not all exercises mark
		// accumulation across a skipped frame, which is exactly what
		// the platform's skip-on-idle loop does.
		if ((t & 3) == 3)
			continue;

		shamus_compose_dirty(&game.vic, inc, SHAMUS_W);
		shamus_compose(&game.vic, ref, SHAMUS_W);
		++compares;

		if (memcmp(inc, ref, sizeof ref) != 0) {
			unsigned i;

			for (i = 0; i < sizeof ref; ++i)
				if (inc[i] != ref[i])
					break;
			printf("FAIL: tic %u, room %d: pixel (%u,%u) is "
			       "%02x, reference %02x\n",
			       t, game.room, i % SHAMUS_W, i / SHAMUS_W,
			       inc[i], ref[i]);
			return 1;
		}
	}

	printf("%d incremental frames matched the reference composer\n",
	       compares);
	printf("all dirty checks passed\n");
	return 0;
}

// The FULLRUN solver and its check, host/fullrun.c.
int cmd_fullrun(const char *out);
int cmd_fullrun_verify(void);

// Keys, keyholes and the doors they open -- the game's objective.
int main(int argc, char **argv)
{
	if (argc >= 2 && strcmp(argv[1], "fullrun") == 0)
		return cmd_fullrun(argc >= 3 ? argv[2] : NULL);
	if (argc >= 2 && strcmp(argv[1], "fullrun-verify") == 0)
		return cmd_fullrun_verify();
	if (argc >= 2 && strcmp(argv[1], "rooms") == 0 && argc >= 3) {
		/* Optional third argument: the $88 mask to render with. */
		unsigned long items = (argc >= 4)
		                    ? strtoul(argv[3], NULL, 0) : 0;

		return cmd_rooms(argv[2], (uint8_t) items);
	}
	if (argc >= 2 && strcmp(argv[1], "hash") == 0)
		return cmd_hash();
	if (argc >= 2 && strcmp(argv[1], "plot") == 0)
		return cmd_plot();
	if (argc >= 2 && strcmp(argv[1], "collide") == 0)
		return cmd_collide();
	if (argc >= 2 && strcmp(argv[1], "spawn") == 0)
		return cmd_spawn();
	if (argc >= 2 && strcmp(argv[1], "ai") == 0)
		return cmd_ai();
	if (argc >= 2 && strcmp(argv[1], "overlap") == 0)
		return cmd_overlap();
	if (argc >= 2 && strcmp(argv[1], "play") == 0)
		return cmd_play();
	if (argc >= 2 && strcmp(argv[1], "walls") == 0)
		return cmd_walls();
	if (argc >= 2 && strcmp(argv[1], "map") == 0)
		return cmd_map();
	if (argc >= 2 && strcmp(argv[1], "lair") == 0)
		return cmd_lair();
	if (argc >= 2 && strcmp(argv[1], "dirty") == 0)
		return cmd_dirty();
	if (argc >= 2 && strcmp(argv[1], "speed") == 0)
		return cmd_speed();
	if (argc >= 2 && strcmp(argv[1], "colours") == 0)
		return cmd_colours();
	if (argc >= 2 && strcmp(argv[1], "items") == 0)
		return cmd_items();
	if (argc >= 2 && strcmp(argv[1], "enemies") == 0)
		return cmd_enemies();
	if (argc >= 2 && strcmp(argv[1], "roamer") == 0)
		return cmd_roamer();
	if (argc >= 2 && strcmp(argv[1], "collect") == 0)
		return cmd_collect();
	if (argc >= 2 && strcmp(argv[1], "rows") == 0)
		return cmd_rows();
	if (argc >= 2 && strcmp(argv[1], "gate") == 0)
		return cmd_gate();
	if (argc >= 2 && strcmp(argv[1], "player") == 0)
		return cmd_player();
	if (argc >= 2 && strcmp(argv[1], "title") == 0)
		return cmd_title(argc >= 3 ? (int) strtol(argv[2], NULL, 0) : 0);
	if (argc >= 2 && strcmp(argv[1], "cells") == 0 && argc >= 3) {
		unsigned long it = (argc >= 4)
		                 ? strtoul(argv[3], NULL, 0) : 0;

		return cmd_cells((int) strtol(argv[2], NULL, 0), (uint8_t) it);
	}

	fprintf(stderr,
	        "usage: %s <command>\n"
	        "\n"
	        "self-checking:\n"
	        "  plot collide spawn ai overlap play walls map lair speed\n"
	        "  colours items enemies roamer collect rows gate player\n"
	        "  (all of them at once: tools/run_host_tests.sh)\n"
	        "\n"
	        "emit data for something else to judge:\n"
	        "  rooms <dir> [items]   PNGs of every room\n"
	        "  hash                  golden fingerprints, test/golden/\n"
	        "  title                 title chargen, for tools/compare_title.py\n"
	        "  cells <room> [item]   screen+colour RAM, for tools/compare_cells.py\n"
	        "\n"
	        "the FULLRUN=1 cartridge's script (host/fullrun.c):\n"
	        "  fullrun [out.h]       solve the whole game, write the script\n"
	        "  fullrun-verify        replay it as the cartridge does\n",
	        argv[0]);
	return 2;
}
