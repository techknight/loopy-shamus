//
// Shamus for the Casio Loopy -- host harness
//
// The FULLRUN solver: plays the whole game -- level one, level two and the
// Shadow's Lair -- and writes the input it used as the cartridge's script
// (src/fullrun_script.h). See src/fullrun.h for why a script recorded here
// plays the same on a console.
//
//   ./shamushost fullrun [OUT.h]    solve, and write the script
//   ./shamushost fullrun-verify     replay the script as the cartridge does
//
// How it plays. The maze is static, so a table is worked out first: for
// every room, position and set of keys and keyholes, the fewest steps to the
// level's exit, by the game's own walls (painted with its own functions and
// tested at its own four probe points), doors, edges and item rectangles.
// Levels one and two are the same maze. Then the game is played tic by tic
// on the real core: every four tics each of 17 actions -- eight walks, eight
// two-shot bursts, standing still -- is played out ahead on a copy of the
// game, the action and then 24 tics of walking down the table, and the one
// that survives and ends nearest the exit is taken. A death in the real game
// rewinds a few decisions and bans the choice that led to it. In the Lair
// the table gives way to keeping clear of the Shadow and shooting it.
//
// The core is untouched: the solver only calls shamus_game_update and reads
// the state, as the cartridge's main loop does.
//

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "shamus.h"
#include "shamus_rooms.h"
#include "fullrun.h"
#include "fullrun_script.h"

// ---------------------------------------------------------------------------
// The maze, as a table
// ---------------------------------------------------------------------------

#define NX 84                   /* x = 0..166, two pixels a step */
#define NY 77                   /* y = 0..152 */
#define ROOMS SHAMUS_ROOM_COUNT
#define NODES (ROOMS * NX * NY)
#define LAYERS (1 << SHAMUS_KEY_SITES)
#define INF 0xFFFFu

#define NODE(room, xi, yi) (((room) * NX + (xi)) * NY + (yi))

static uint8_t pass_map[ROOMS][2][NX][NY];   /* [room][door open][x][y] */
static uint8_t pass_lair[NX][NY];

// Where the player may come into room $1B: a spot from which one shot
// straight at the gate's corridor freezes it, without the bars catching the
// player first. Leaving the room resets the gate, so it is shot on every
// visit -- as soon as the player is in, from the right height (the owner's
// own way with it: come in at the right y and fire at once).
static uint8_t gate_good[NX][NY];
static uint16_t *dist;                      /* [layer][node] */

static const int dir_dx[8] = { 0, 2, 2, 2, 0, -2, -2, -2 };
static const int dir_dy[8] = { -2, -2, 0, 2, 2, 2, 0, -2 };
static const unsigned dir_in[8] = {
	SHAMUS_IN_UP, SHAMUS_IN_UP | SHAMUS_IN_RIGHT, SHAMUS_IN_RIGHT,
	SHAMUS_IN_DOWN | SHAMUS_IN_RIGHT, SHAMUS_IN_DOWN,
	SHAMUS_IN_DOWN | SHAMUS_IN_LEFT, SHAMUS_IN_LEFT,
	SHAMUS_IN_UP | SHAMUS_IN_LEFT,
};

// $88's six bits, packed in site order, and back.
static int layer_of(uint8_t items)
{
	int i, l = 0;

	for (i = 0; i < SHAMUS_KEY_SITES; ++i)
		if (items & shamus_key_sites[i].bit)
			l |= 1 << i;
	return l;
}

static uint8_t items_of(int layer)
{
	int i;
	uint8_t items = 0;

	for (i = 0; i < SHAMUS_KEY_SITES; ++i)
		if (layer & (1 << i))
			items |= shamus_key_sites[i].bit;
	return items;
}

static int door_open(int room, uint8_t items)
{
	int i;

	for (i = SHAMUS_KEYS; i < SHAMUS_KEY_SITES; ++i)
		if (shamus_key_sites[i].room == room)
			return (items & shamus_key_sites[i].bit) != 0;
	return 1;
}

// game.c's touches_wall: the eight-pixel square one pixel left of and two
// below the player's origin, at its four corners.
static int probe_free(const shamus_vic_t *vic, int x, int y)
{
	return shamus_point_free(vic, x - 1, y + 2) &&
	       shamus_point_free(vic, x + 7, y + 2) &&
	       shamus_point_free(vic, x - 1, y + 10) &&
	       shamus_point_free(vic, x + 7, y + 10);
}

static void fill_pass(uint8_t map[NX][NY], int record, uint8_t items)
{
	static shamus_vic_t vic;
	int xi, yi;

	shamus_vic_reset(&vic, 1);
	shamus_install_walls(&vic);
	shamus_room_paint(&vic, record, SHAMUS_WALL_HORZ_COLOUR(record),
	                  SHAMUS_WALL_VERT_COLOUR(record));
	shamus_paint_doors(&vic, record, items,
	                   SHAMUS_WALL_VERT_COLOUR(record));
	// Room $1B's gate is left out: the route goes through it, and the
	// player shoots it away first (gate_update freezes it for good).
	(void) 0;
	for (xi = 0; xi < NX; ++xi)
		for (yi = 0; yi < NY; ++yi)
			map[xi][yi] = (uint8_t) probe_free(&vic, xi * 2, yi * 2);
}

static int interior(int x, int y)
{
	return x >= 4 && x <= 164 && y >= 2 && y <= 150;
}

static int pass_at(int room, uint8_t items, int x, int y)
{
	if (x < 0 || x > 166 || y < 0 || y > 152)
		return 0;
	return pass_map[room][door_open(room, items)][x / 2][y / 2];
}

enum { T_BLOCKED, T_MOVE, T_EXIT };

// One step of the player from (room, x, y) carrying `items`, as
// shamus_game_update would take it: the wall test at the new position, then
// the edges (x first, as cross_edge has it), then the item rectangles.
static int transit(int room, int x, int y, uint8_t items, int d,
                   int *orom, int *ox, int *oy, uint8_t *oitems)
{
	int qx = x + dir_dx[d], qy = y + dir_dy[d];
	int n = room, lx = qx, ly = qy;

	if (!pass_at(room, items, qx, qy))
		return T_BLOCKED;
	*oitems = items;
	if (qx >= SHAMUS_EDGE_RIGHT) {
		n = room + 1;
		lx = SHAMUS_ENTER_X_LEFT;
	} else if (qx < SHAMUS_EDGE_LEFT) {
		n = room - 1;
		lx = SHAMUS_ENTER_X_RIGHT;
	} else if (qy >= SHAMUS_EDGE_BOTTOM) {
		n = room + SHAMUS_MAP_W;
		ly = SHAMUS_ENTER_Y_TOP;
	} else if (qy < SHAMUS_EDGE_TOP) {
		n = room - SHAMUS_MAP_W;
		ly = SHAMUS_ENTER_Y_BOTTOM;
	} else {
		*orom = room;
		*ox = qx;
		*oy = qy;
		shamus_take_item(room, qx, qy, oitems);
		return T_MOVE;
	}
	if (n == SHAMUS_ROOM_EXIT)
		return T_EXIT;
	if (n < 0 || n >= ROOMS || !interior(lx, ly) ||
	    !pass_at(n, items, lx, ly))
		return T_BLOCKED;
	if (n == SHAMUS_GATE_ROOM && !gate_good[lx / 2][ly / 2])
		return T_BLOCKED;
	*orom = n;
	*ox = lx;
	*oy = ly;
	return T_MOVE;
}

// Try every spot the player can land on in room $1B: stand there, fire once
// at the corridor (right from the left edge, left from the right, down from
// the top), and watch for the gate to freeze -- at each of the eight phases
// its bars can be in, since the frame counter's low bits set them moving.
static void build_gate_entries(void)
{
	static shamus_game_t g0, g;
	int xi, yi, phase, t, n = 0;

	shamus_game_init(&g0, 0);
	shamus_game_update(&g0, SHAMUS_IN_FIRE, 0);
	g0.level = SHAMUS_LEVEL_ONE;
	g0.room = SHAMUS_GATE_ROOM - 1;
	shamus_game_update(&g0, SHAMUS_IN_NEXT, 0);   /* the tour: into $1B */

	memset(gate_good, 0, sizeof gate_good);
	for (xi = 0; xi < NX; ++xi)
	for (yi = 0; yi < NY; ++yi) {
		int x = xi * 2, y = yi * 2, d, ok;

		if (x == SHAMUS_ENTER_X_LEFT && interior(x, y))
			d = 2;
		else if (x == SHAMUS_ENTER_X_RIGHT && interior(x, y))
			d = 6;
		else if (y == SHAMUS_ENTER_Y_TOP && interior(x, y))
			d = 4;
		else if (y == SHAMUS_ENTER_Y_BOTTOM && interior(x, y))
			d = 0;
		else
			continue;
		if (!pass_map[SHAMUS_GATE_ROOM][0][xi][yi])
			continue;

		// Coming in from either side, y 62-72 gets a shot through at
		// five of the eight phases and y 74-84 at the other three: the
		// bars stand in one band or the other. So a spot counts if it
		// works at any phase, and the decisions that follow (a shot
		// is worth a great deal in room $1B, see play_out) fire when
		// the band is open, or step into the one that is.
		ok = 0;
		for (phase = 0; phase < 8 && !ok; ++phase) {
			int frozen = 0;

			memcpy(&g, &g0, sizeof g);
			g.frames = (g0.frames & ~7u) + (unsigned) phase;
			g.gate = SHAMUS_GATE_IDLE;
			g.enemy_count[0] = g.enemy_count[1] =
			    g.enemy_count[2] = 0;
			shamus_bullets_clear(&g.enemy_shots,
			                     SHAMUS_MAX_ENEMY_SHOTS);
			shamus_bullets_clear(&g.player_shots,
			                     SHAMUS_MAX_BULLETS);
			g.player_x = x;
			g.player_y = y;
			shamus_game_update(&g, SHAMUS_IN_FIRE | dir_in[d], 0);
			{
				int far = 0, k;

				for (t = 0; t < 40 && !frozen && !g.dying; ++t) {
					for (k = 0; k < g.player_shots.slots; ++k)
						if (g.player_shots.b[k].alive &&
						    g.player_shots.b[k].x > far)
							far = g.player_shots.b[k].x;
					if (g.gate == SHAMUS_GATE_FROZEN)
						frozen = 1;
					else
						shamus_game_update(&g, 0, 0);
				}
				if (g.gate == SHAMUS_GATE_FROZEN && !g.dying)
					frozen = 1;
				if (getenv("FULLRUN_GATEDEBUG") && frozen)
					fprintf(stderr, "  gate: from (%d,%d) "
					        "phase %d: frozen (shot to x %d)\n",
					        x, y, phase, far);
			}
			ok = frozen;
		}
		gate_good[xi][yi] = (uint8_t) ok;
		n += ok;
	}
	fprintf(stderr, "fullrun: %d spots to come into room $1B from and "
	        "shoot the gate at once:", n);
	for (yi = 0; yi < NY; ++yi)
		if (gate_good[SHAMUS_ENTER_X_LEFT / 2][yi])
			fprintf(stderr, " L%d", yi * 2);
	for (yi = 0; yi < NY; ++yi)
		if (gate_good[SHAMUS_ENTER_X_RIGHT / 2][yi])
			fprintf(stderr, " R%d", yi * 2);
	for (xi = 0; xi < NX; ++xi)
		if (gate_good[xi][SHAMUS_ENTER_Y_TOP / 2])
			fprintf(stderr, " T%d", xi * 2);
	for (xi = 0; xi < NX; ++xi)
		if (gate_good[xi][SHAMUS_ENTER_Y_BOTTOM / 2])
			fprintf(stderr, " B%d", xi * 2);
	fprintf(stderr, "\n");
}

static unsigned dist_at(int room, int x, int y, uint8_t items)
{
	if (room < 0 || room >= ROOMS || !interior(x, y))
		return INF;
	return dist[(size_t) layer_of(items) * NODES +
	            NODE(room, x / 2, y / 2)];
}

// Steps to the exit for every state, one layer of keys at a time. Items are
// only ever gained, so a layer's step into another lands in one with more
// bits -- a higher index -- and the layers are done from the top down. In a
// layer: a breadth-first search backwards from the states that leave it (the
// exit, or an item that moves to a finished layer), seeded with their cost.
static void build_table(void)
{
	static int32_t from[NODES * 8], to[NODES * 8];
	static int32_t start[NODES + 1], pred[NODES * 8];
	static int32_t queue[NODES];
	static uint8_t done[NODES];
	static struct seed { int32_t node; uint16_t d; } seeds[NODES];
	int layer, room, xi, yi, d, i;

	dist = malloc((size_t) LAYERS * NODES * sizeof *dist);
	if (!dist) {
		fprintf(stderr, "fullrun: out of memory\n");
		exit(1);
	}

	for (room = 0; room < ROOMS; ++room) {
		fill_pass(pass_map[room][0], room, 0);
		fill_pass(pass_map[room][1], room, 0xFF);
	}
	fill_pass(pass_lair, SHAMUS_LAIR_ROOM, 0);
	build_gate_entries();

	for (layer = LAYERS - 1; layer >= 0; --layer) {
		uint8_t items = items_of(layer);
		uint16_t *dl = dist + (size_t) layer * NODES;
		int nedges = 0, nseeds = 0, head = 0, tail = 0, si = 0;

		for (i = 0; i < NODES; ++i)
			dl[i] = INF;

		for (room = 0; room < ROOMS; ++room)
		for (xi = 2; xi <= 82; ++xi)
		for (yi = 1; yi <= 75; ++yi) {
			int p = NODE(room, xi, yi);
			unsigned best = INF;

			if (!pass_at(room, items, xi * 2, yi * 2))
				continue;
			for (d = 0; d < 8; ++d) {
				int nr, nx, ny;
				uint8_t ni;
				int t = transit(room, xi * 2, yi * 2, items, d,
				                &nr, &nx, &ny, &ni);

				if (t == T_EXIT) {
					best = 1;
				} else if (t == T_MOVE && ni != items) {
					unsigned v = dist[(size_t) layer_of(ni)
					                  * NODES +
					                  NODE(nr, nx / 2, ny / 2)];

					if (v != INF && v + 1 < best)
						best = v + 1;
				} else if (t == T_MOVE) {
					from[nedges] = p;
					to[nedges] = NODE(nr, nx / 2, ny / 2);
					++nedges;
				}
			}
			if (best != INF) {
				dl[p] = (uint16_t) best;
				seeds[nseeds].node = p;
				seeds[nseeds].d = (uint16_t) best;
				++nseeds;
			}
		}

		// Predecessors, by counting sort on the edge's far end.
		memset(start, 0, sizeof start);
		for (i = 0; i < nedges; ++i)
			++start[to[i] + 1];
		for (i = 0; i < NODES; ++i)
			start[i + 1] += start[i];
		{
			static int32_t fill[NODES];

			memcpy(fill, start, sizeof fill);
			for (i = 0; i < nedges; ++i)
				pred[fill[to[i]]++] = from[i];
		}

		// Seeds in order of cost, merged into the breadth-first queue.
		{
			int a, b, c;
			struct seed tmp;

			/* counting sort by d would do; a shell sort is enough */
			for (c = nseeds / 2; c > 0; c /= 2)
				for (a = c; a < nseeds; ++a)
					for (b = a - c; b >= 0 &&
					     seeds[b].d > seeds[b + c].d; b -= c) {
						tmp = seeds[b];
						seeds[b] = seeds[b + c];
						seeds[b + c] = tmp;
					}
		}
		memset(done, 0, sizeof done);
		while (head < tail || si < nseeds) {
			int u;

			if (head < tail &&
			    (si >= nseeds || dl[queue[head]] <= seeds[si].d))
				u = queue[head++];
			else
				u = seeds[si++].node;
			if (done[u])
				continue;
			done[u] = 1;
			for (i = start[u]; i < start[u + 1]; ++i) {
				int p = pred[i];

				if (dl[p] > dl[u] + 1u) {
					dl[p] = (uint16_t) (dl[u] + 1);
					queue[tail++] = p;
				}
			}
		}
	}
}

// ---------------------------------------------------------------------------
// Playing
// ---------------------------------------------------------------------------

#define MACRO 4                 /* tics an action lasts */

// Tics played out after an action, and how far away an enemy may be and
// still be shot at in the play-outs. Settable from the environment
// (FULLRUN_ROLLOUT, FULLRUN_RANGE) for trying others; the defaults are what
// the committed script was made with.
static int rollout = 24, range = 100;
#define ROLLOUT rollout
#define ACTIONS 17              /* 8 walks, stand, 8 bursts */
#define STAND 8
#define TITLE_WAIT 48           /* title passes before the start */
#define WIN_TAIL 64             /* tics recorded after the Shadow falls */

static uint8_t *inputs;         /* one per tic, from the game's init */
static uint32_t ninputs, capinputs;

static void record(unsigned in)
{
	if (ninputs == capinputs) {
		capinputs = capinputs ? capinputs * 2 : 65536;
		inputs = realloc(inputs, capinputs);
		if (!inputs) {
			fprintf(stderr, "fullrun: out of memory\n");
			exit(1);
		}
	}
	inputs[ninputs++] = (uint8_t) in;
}

// One tic, numbered as the cartridge numbers it.
static void tic(shamus_game_t *g, uint32_t *n, unsigned in)
{
	shamus_game_update(g, in, shamus_fullrun_entropy(*n));
	++*n;
}

static unsigned macro_input(int a, int t)
{
	if (a < 8)
		return dir_in[a];
	if (a == STAND)
		return 0;
	switch (t) {
	case 0:
	case 2:
		return SHAMUS_IN_FIRE | dir_in[a - 9];
	case 1:
		return SHAMUS_IN_FIRE;          /* centred: re-arms the latch */
	default:
		return 0;
	}
}

// The route within the room the player is in, worked out afresh at every
// decision with the enemies in it: a cell near a live enemy, or the roaming
// Shadow, costs LOCAL_PENALTY more to step into. The table alone sends the
// player down the shortest line even when enemies have parked on it -- in
// room $11 two drones and a jumper wedged on the red key's spot held the
// first solver at the top of the room for half a minute, firing at nothing,
// where a player walks round. The ways out of the room (an edge, an item)
// are seeded with the table's own figures, so the two agree.
#define LOCAL_PENALTY 40
#define LOCAL_NEAR 14

static uint32_t local_d[NX][NY];
static int local_room = -1, local_level = -1;
static uint8_t local_items;

// Only the ways out that go forward are seeded: those whose steps from the
// player, plus the table's figure beyond them, come within LOCAL_SLACK of
// the player's own figure. With every edge seeded, the enemy penalties made
// the room behind look cheaper than the way past them, and the solver went
// back and forth through a doorway re-rolling the enemies (234 times in a
// run). Measured from the player, not from the room's best exit: in room
// $1B the best one lies in a part of the room the player cannot reach.
// 28 from a sweep of 16-32 (2026-11-22): below it the solver stood for up
// to 660 tics at a time where the table's best way was blocked, above it the
// run grew long. At 28 nothing stands still longer than the game's own
// pauses (the fanfare, the title).
static unsigned local_slack = 28;      /* FULLRUN_SLACK to try others */
#define LOCAL_SLACK local_slack
static uint16_t from_player[NX][NY];   /* steps from the decision's spot */
static unsigned local_t0;               /* the table at that spot */

static int forward_exit(int x, int y, unsigned table_dist)
{
	unsigned s;

	if (table_dist == INF || !interior(x, y))
		return 0;
	s = from_player[x / 2][y / 2];
	return s != INF && s + 1u + table_dist <= local_t0 + LOCAL_SLACK;
}

static int near_enemy(const shamus_game_t *g, int x, int y)
{
	int k, i;

	for (k = 0; k < SHAMUS_ENEMY_KINDS; ++k)
		for (i = 0; i < g->enemy_count[k]; ++i) {
			const shamus_enemy_t *e = &g->enemies[k][i];

			if (e->alive && abs(e->x - x) < LOCAL_NEAR &&
			    abs(e->y - y) < LOCAL_NEAR)
				return 1;
		}
	return g->roam_live && abs(g->roam_x - x) < LOCAL_NEAR &&
	       abs(g->roam_y - y) < LOCAL_NEAR;
}

static void build_local(const shamus_game_t *g)
{
	static uint32_t heap[NX * NY * 8];
	static uint8_t cost[NX][NY], done[NX][NY];
	int nheap = 0, xi, yi, d;
	int room = g->room;
	uint8_t items = g->items;

	local_room = room;
	local_level = g->level;
	local_items = items;
	for (xi = 0; xi < NX; ++xi)
		for (yi = 0; yi < NY; ++yi) {
			local_d[xi][yi] = 0xFFFFFFFFu;
			done[xi][yi] = 0;
			cost[xi][yi] = (uint8_t) (1 + (near_enemy(g, xi * 2,
			                yi * 2) ? LOCAL_PENALTY : 0));
		}

	// The heap holds (distance << 13 | cell); a cell is xi * NY + yi.
#define PUSH(v) do { uint32_t v_ = (v); int c_ = nheap++;               \
		while (c_ && heap[(c_ - 1) / 2] > v_) {                    \
			heap[c_] = heap[(c_ - 1) / 2]; c_ = (c_ - 1) / 2; }  \
		heap[c_] = v_; } while (0)

	// Steps from the player to every cell of the room, walls only.
	{
		static int32_t q[NX * NY];
		int head = 0, tail = 0;

		for (xi = 0; xi < NX; ++xi)
			for (yi = 0; yi < NY; ++yi)
				from_player[xi][yi] = INF;
		local_t0 = dist_at(room, g->player_x, g->player_y, items);
		if (interior(g->player_x, g->player_y)) {
			from_player[g->player_x / 2][g->player_y / 2] = 0;
			q[tail++] = (g->player_x / 2) * NY + g->player_y / 2;
		}
		while (head < tail) {
			int u = q[head++], ux = u / NY, uy = u % NY;

			for (d = 0; d < 8; ++d) {
				int px = ux * 2 + dir_dx[d];
				int py = uy * 2 + dir_dy[d];

				if (!interior(px, py) ||
				    !pass_at(room, items, px, py) ||
				    from_player[px / 2][py / 2] != INF)
					continue;
				from_player[px / 2][py / 2] =
				    (uint16_t) (from_player[ux][uy] + 1);
				q[tail++] = (px / 2) * NY + py / 2;
			}
		}
	}

	for (xi = 2; xi <= 82; ++xi)
	for (yi = 1; yi <= 75; ++yi) {
		uint32_t best = 0xFFFFFFFFu;

		if (!pass_at(room, items, xi * 2, yi * 2))
			continue;
		for (d = 0; d < 8; ++d) {
			int nr, nx, ny;
			uint8_t ni;
			int t = transit(room, xi * 2, yi * 2, items, d,
			                &nr, &nx, &ny, &ni);
			unsigned v;

			if (t == T_EXIT) {
				best = 1;
				continue;
			}
			if (t != T_MOVE || (nr == room && ni == items))
				continue;
			v = dist_at(nr, nx, ny, ni);
			if (forward_exit(xi * 2, yi * 2, v) && v + 1u < best)
				best = v + 1u;
		}
		if (best != 0xFFFFFFFFu && best < (1u << 18)) {
			local_d[xi][yi] = best;
			PUSH((best << 13) | (uint32_t) (xi * NY + yi));
		}
	}

	while (nheap) {
		uint32_t top = heap[0], last = heap[--nheap], u, du;
		int c = 0;

		// Pop: sift the last entry down from the root.
		for (;;) {
			int l = 2 * c + 1, r = l + 1, m = c;
			uint32_t mv = last;

			if (l < nheap && heap[l] < mv) {
				m = l;
				mv = heap[l];
			}
			if (r < nheap && heap[r] < mv)
				m = r;
			if (m == c)
				break;
			heap[c] = heap[m];
			c = m;
		}
		if (nheap)
			heap[c] = last;

		u = top & 0x1FFF;
		du = top >> 13;
		xi = (int) (u / NY);
		yi = (int) (u % NY);
		if (done[xi][yi] || du != local_d[xi][yi])
			continue;
		done[xi][yi] = 1;
		// Predecessors: the moves are their own reverse inside a room.
		for (d = 0; d < 8; ++d) {
			int px = xi * 2 - dir_dx[d], py = yi * 2 - dir_dy[d];
			uint32_t nd = du + cost[xi][yi];

			if (!interior(px, py) || !pass_at(room, items, px, py))
				continue;
			if (nd < local_d[px / 2][py / 2] && nd < (1u << 18)) {
				local_d[px / 2][py / 2] = nd;
				PUSH((nd << 13) | (uint32_t) ((px / 2) * NY + py / 2));
			}
		}
	}
#undef PUSH
}

// How far the player is from the level's exit: the room's own route if the
// state is in it, the table otherwise.
static unsigned goal_dist(int level, int room, int x, int y, uint8_t items)
{
	if (room == local_room && level == local_level &&
	    items == local_items && interior(x, y)) {
		uint32_t v = local_d[x / 2][y / 2];

		return v > 60000u ? INF : (unsigned) v;
	}
	return dist_at(room, x, y, items);
}

// The rollouts' walker on the levels: the step down the room's route, or
// stand.
// It will not cross into the next room while the rush timer runs -- $9D
// fills that room to capacity -- and waits at the edge instead.
static unsigned walk_policy(const shamus_game_t *g)
{
	unsigned best = goal_dist(g->level, g->room, g->player_x, g->player_y,
	                          g->items);
	unsigned in = 0;
	int d;

	for (d = 0; d < 8; ++d) {
		int nr, nx, ny;
		uint8_t ni;
		unsigned v;
		int t = transit(g->room, g->player_x, g->player_y, g->items, d,
		                &nr, &nx, &ny, &ni);

		if (t == T_BLOCKED)
			continue;
		if (t == T_EXIT) {
			if (g->rush > 0)
				continue;
			return dir_in[d];
		}
		if (nr != g->room && g->rush > 0)
			continue;
		if ((nr != g->room || ni != g->items) &&
		    g->room == local_room &&
		    !forward_exit(g->player_x, g->player_y,
		                  dist_at(nr, nx, ny, ni)))
			continue;
		v = goal_dist(g->level, nr, nx, ny, ni);
		if (v < best) {
			best = v;
			in = dir_in[d];
		}
	}
	return in;
}

// In the Lair: the step that ends furthest from the Shadow, never over an
// edge (an edge re-enters the Lair, which puts the Shadow's count back to
// nothing, and the left one leaves the level).
static int shadow_gap(int px, int py, int sx, int sy)
{
	int dx = px - (sx + 4), dy = py - (sy + 6);

	if (dx < 0)
		dx = -dx;
	if (dy < 0)
		dy = -dy;
	return dx > dy ? dx : dy;
}

static unsigned flee_policy(const shamus_game_t *g)
{
	int best = shadow_gap(g->player_x, g->player_y, g->shadow_x,
	                      g->shadow_y);
	unsigned in = 0;
	int d;

	for (d = 0; d < 8; ++d) {
		int qx = g->player_x + dir_dx[d], qy = g->player_y + dir_dy[d];
		int gap;

		if (!interior(qx, qy) || !pass_lair[qx / 2][qy / 2])
			continue;
		gap = shadow_gap(qx, qy, g->shadow_x, g->shadow_y);
		if (gap > best) {
			best = gap;
			in = dir_in[d];
		}
	}
	return in;
}

// A target lined up with one of the eight firing directions within `range`
// pixels -- a live enemy, or the roaming Shadow (a hit stuns it) -- as the
// direction to fire in, or -1. The window is sub_ABE1's, -6..+5 on the
// line's cross axis, from where loc_B267 starts a shot (three pixels down).
static int lined_up(int px, int py, int ex, int ey, int reach)
{
	int dx = ex - px, dy = ey - (py + 3), ax, ay;

	ax = dx < 0 ? -dx : dx;
	ay = dy < 0 ? -dy : dy;
	if ((ax > ay ? ax : ay) > reach)
		return -1;
	if (dx >= -6 && dx <= 5)
		return dy < 0 ? 0 : 4;
	if (dy >= -6 && dy <= 5)
		return dx > 0 ? 2 : 6;
	if (ax - ay >= -6 && ax - ay <= 6) {
		if (dx > 0)
			return dy < 0 ? 1 : 3;
		return dy < 0 ? 7 : 5;
	}
	return -1;
}

static int aim(const shamus_game_t *g, int reach)
{
	int k, i, best = -1, bestr = reach + 1;

	for (k = 0; k < SHAMUS_ENEMY_KINDS; ++k)
		for (i = 0; i < g->enemy_count[k]; ++i) {
			const shamus_enemy_t *e = &g->enemies[k][i];
			int d, r;

			if (!e->alive)
				continue;
			d = lined_up(g->player_x, g->player_y, e->x, e->y,
			             reach);
			r = abs(e->x - g->player_x) + abs(e->y - g->player_y);
			if (d >= 0 && r < bestr) {
				best = d;
				bestr = r;
			}
		}
	if (g->roam_live && !g->roam_stun) {
		int d = lined_up(g->player_x, g->player_y, g->roam_x,
		                 g->roam_y, reach);

		if (d >= 0)
			best = d;
	}
	return best;
}

// Fire along `d`: the direction if the latch is not already on it, else
// fire with the stick centred, which re-arms the latch for the next shot.
static unsigned fire_input(const shamus_game_t *g, int d)
{
	if (g->fire_latch == d)
		return SHAMUS_IN_FIRE;
	return SHAMUS_IN_FIRE | dir_in[d];
}

enum { P_WALK, P_SHOOT_WALK, P_SHOOT_STAND, POLICIES };

static unsigned policy(const shamus_game_t *g, int p)
{
	int d;

	if (p == P_WALK)
		return walk_policy(g);
	d = aim(g, range);
	if (d >= 0)
		return fire_input(g, d);
	return p == P_SHOOT_WALK ? walk_policy(g) : 0;
}

typedef struct {
	double value;
	int died;               /* tic of death in the play-out, or -1 */
} outcome_t;

// What an action is worth: play it, then play on by a policy, and score
// where that ends. On the levels three policies play on -- walking, walking
// and shooting what lines up, standing and shooting -- and the action is
// worth the best of them: whether some way on from it survives.
static outcome_t play_out(const shamus_game_t *g0, const shamus_game_t *m,
                          uint32_t n0, int pol, int in_lair, int died_at,
                          int rushed)
{
	static shamus_game_t s;
	outcome_t o;
	uint32_t n = n0;
	int t, start_hits = g0->hits, start_level = g0->level;
	int gap = 1000;

	memcpy(&s, m, sizeof s);
	o.died = died_at;
	for (t = MACRO; t < MACRO + ROLLOUT && o.died < 0; ++t) {
		unsigned in;
		int room = s.room, rush = s.rush, level = s.level;

		if (s.fanfare > 0)
			in = 0;
		else
			in = in_lair ? flee_policy(&s) : policy(&s, pol);
		tic(&s, &n, in);
		if (s.dying > 0) {
			o.died = t;
			break;
		}
		if (!in_lair && s.level == level && s.room != room && rush > 0)
			rushed = 1;
		if (in_lair) {
			int g2;

			if (s.level != SHAMUS_LEVEL_LAIR)
				break;          /* won, or walked out */
			g2 = shadow_gap(s.player_x, s.player_y, s.shadow_x,
			                s.shadow_y);
			if (g2 < gap)
				gap = g2;
		} else if (s.level != start_level) {
			break;                  /* a level finished */
		}
	}

	if (o.died >= 0) {
		o.value = -1e12 + o.died * 1e6;
		return o;
	}
	if (in_lair) {
		if (s.level == SHAMUS_LEVEL_ONE)
			o.value = 1e12;                         /* the win */
		else if (s.level != SHAMUS_LEVEL_LAIR || s.hits < start_hits)
			o.value = -1e11;                        /* reset */
		else
			o.value = s.hits * 1e5 + (gap > 48 ? 48 : gap) * 100.0;
		return o;
	}
	if (s.level != start_level || s.fanfare > 0) {
		o.value = 1e10;                                 /* level done */
		return o;
	}
	{
		unsigned dd = goal_dist(s.level, s.room, s.player_x, s.player_y,
		                        s.items);

		// A kill (five points) is worth two steps: enough to make a
		// burst that clears the way worth firing, not enough to go
		// hunting.
		o.value = -(double) (dd == INF ? 60000 : dd) * 100.0
		        + (double) (s.score - g0->score) * 40.0
		        - (rushed ? 1e6 : 0.0);
		// Backing out into a room that is not on the way: only when
		// everything else dies.
		if (s.room != g0->room && g0->room == local_room &&
		    (dd == INF || dd > local_t0 + LOCAL_SLACK))
			o.value -= 1e8;
		// The table counts room $1B's corridor as open, so the bars
		// have to go: a shot into the corridor freezes the gate.
		if (s.room == SHAMUS_GATE_ROOM && s.gate == SHAMUS_GATE_FROZEN &&
		    g0->gate != SHAMUS_GATE_FROZEN)
			o.value += 1e5;
	}
	return o;
}

static outcome_t evaluate(const shamus_game_t *g0, uint32_t n0, int a,
                          int in_lair)
{
	static shamus_game_t m;
	outcome_t best, o;
	uint32_t n = n0;
	int t, died = -1, rushed = 0, p;

	memcpy(&m, g0, sizeof m);
	for (t = 0; t < MACRO; ++t) {
		int room = m.room, rush = m.rush, level = m.level;

		tic(&m, &n, m.fanfare > 0 ? 0 : macro_input(a, t));
		if (m.dying > 0) {
			died = t;
			break;
		}
		if (!in_lair && m.level == level && m.room != room && rush > 0)
			rushed = 1;
		if (m.level != level || m.fanfare > 0)
			break;
	}
	best = play_out(g0, &m, n, P_WALK, in_lair, died, rushed);
	if (in_lair || died >= 0)
		return best;
	for (p = P_WALK + 1; p < POLICIES; ++p) {
		o = play_out(g0, &m, n, p, in_lair, died, rushed);
		if (o.value > best.value)
			best = o;
	}
	return best;
}

typedef struct {
	shamus_game_t g;
	uint32_t n, nin;
	uint32_t banned;
	int chosen;
} hist_t;

static hist_t *hist;
static int nhist, caphist;

static int solve(void)
{
	static shamus_game_t g;
	uint32_t n = 0;
	int i, last = STAND, failures = 0, won = 0, tail = 0;
	unsigned long decisions = 0, rewinds = 0;
	int was_lair = 0;
	uint32_t room_since = 0;

	shamus_game_init(&g, 0);
	for (i = 0; i < TITLE_WAIT; ++i) {
		record(0);
		tic(&g, &n, 0);
	}
	record(SHAMUS_IN_FIRE);
	tic(&g, &n, SHAMUS_IN_FIRE);

	for (;;) {
		hist_t *h;
		int a, best = -1, in_lair;
		outcome_t bo;

		if (won) {
			if (tail++ >= WIN_TAIL)
				break;
			record(0);
			tic(&g, &n, 0);
			continue;
		}
		if (g.fanfare > 0) {
			record(0);
			tic(&g, &n, 0);
			continue;
		}

		in_lair = (g.level == SHAMUS_LEVEL_LAIR);
		if (in_lair && !was_lair) {
			fprintf(stderr, "fullrun: the Lair at tic %u\n", n);
			was_lair = 1;
		}

		if (nhist == caphist) {
			caphist = caphist ? caphist * 2 : 4096;
			hist = realloc(hist, (size_t) caphist * sizeof *hist);
			if (!hist) {
				fprintf(stderr, "fullrun: out of memory\n");
				return 1;
			}
		}
		h = &hist[nhist];
		memcpy(&h->g, &g, sizeof g);
		h->n = n;
		h->nin = ninputs;
		h->banned = 0;
		++nhist;

	decide:
		best = -1;
		in_lair = (h->g.level == SHAMUS_LEVEL_LAIR);
		if (!in_lair)
			build_local(&h->g);
		bo.value = -1e300;
		bo.died = 0;
		for (a = 0; a < ACTIONS; ++a) {
			outcome_t o;

			if (h->banned & (1u << a))
				continue;
			o = evaluate(&h->g, h->n, a, in_lair);
			if (a == last && a <= STAND)
				o.value += 30.0;        /* keep going the same way */
			// A burst costs a little, so one that hits nothing is
			// not fired: idling is standing, not shooting at a wall.
			if (a > STAND && !in_lair)
				o.value -= 60.0;
			if (getenv("FULLRUN_EXPLAIN") &&
			    h->n >= (uint32_t) atoi(getenv("FULLRUN_EXPLAIN")) &&
			    h->n < (uint32_t) atoi(getenv("FULLRUN_EXPLAIN")) + 8)
				fprintf(stderr, "  explain tic %u at (%d,%d): "
				        "action %2d value %.0f died %d\n", h->n,
				        h->g.player_x, h->g.player_y, a, o.value,
				        o.died);
			if (o.value > bo.value) {
				bo = o;
				best = a;
			}
		}
		++decisions;

		if (best < 0) {
			// Everything here is banned: go back one more.
			if (nhist <= 1) {
				fprintf(stderr, "fullrun: no way on from the "
				        "start\n");
				return 1;
			}
			--nhist;
			h = &hist[nhist - 1];
			h->banned |= 1u << h->chosen;
			memcpy(&g, &h->g, sizeof g);
			n = h->n;
			ninputs = h->nin;
			++rewinds;
			goto decide;
		}

		h->chosen = best;
		for (i = 0; i < MACRO; ++i) {
			unsigned in = macro_input(best, i);

			record(in);
			tic(&g, &n, in);
			if (g.dying > 0 || g.fanfare > 0)
				break;
		}
		last = best;

		if (g.dying > 0) {
			// Rewind: further each time the same stretch fails.
			int back = 1 + failures / 4;

			++failures;
			++rewinds;
			if (back > nhist)
				back = nhist;
			nhist -= back - 1;
			h = &hist[nhist - 1];
			h->banned |= 1u << h->chosen;
			memcpy(&g, &h->g, sizeof g);
			n = h->n;
			ninputs = h->nin;
			if (rewinds > 200000) {
				fprintf(stderr, "fullrun: gave up after %lu "
				        "rewinds\n", rewinds);
				return 1;
			}
			goto decide;
		}
		failures = failures > 0 ? failures - 1 : 0;

		if (getenv("FULLRUN_VERBOSE") &&
		    (g.room != h->g.room || g.level != h->g.level))
			fprintf(stderr, "  tic %6u: level %d room %2d -> %2d, "
			        "%u tics there, %d enemies on entry\n", n,
			        h->g.level, h->g.room, g.room,
			        n - room_since, g.enemy_count[0] +
			        g.enemy_count[1] + g.enemy_count[2]);
		if (g.room != h->g.room || g.level != h->g.level)
			room_since = n;

		// A solve that stops getting anywhere: say what it sees, and
		// give up rather than play on for ever.
		if (n - room_since > 3000 && (n - room_since) % 64 < MACRO)
			fprintf(stderr, "  stalled: tic %u room %d at (%d,%d) "
			        "gate %d rush %d, room route %u, table %u, "
			        "table at the decision %u, last action %d\n", n,
			        g.room, g.player_x, g.player_y, g.gate, g.rush,
			        goal_dist(g.level, g.room, g.player_x,
			                  g.player_y, g.items),
			        dist_at(g.room, g.player_x, g.player_y,
			                g.items), local_t0, best);
		if (n - room_since > 3600) {
			fprintf(stderr, "fullrun: stuck in room %d of level %d "
			        "since tic %u\n", g.room, g.level, room_since);
			return 1;
		}

		if (was_lair && g.level == SHAMUS_LEVEL_ONE) {
			fprintf(stderr, "fullrun: the Shadow falls at tic %u\n",
			        n);
			won = 1;
		}
		if (decisions % 2000 == 0)
			fprintf(stderr, "fullrun: tic %u, level %d room %d "
			        "items %02X, %lu rewinds\n", n, g.level, g.room,
			        g.items, rewinds);
	}
	fprintf(stderr, "fullrun: %u tics, %lu decisions, %lu rewinds\n",
	        ninputs, decisions, rewinds);
	return 0;
}

static int write_script(const char *path)
{
	FILE *f = path ? fopen(path, "w") : stdout;
	uint32_t i = 0, steps = 0;
	int col = 0;

	if (!f) {
		perror(path);
		return 1;
	}
	fprintf(f, "// Generated by host/fullrun.c (shamushost fullrun) -- "
	        "do not edit.\n");
	fprintf(f, "//\n// The FULLRUN=1 cartridge's input: the whole game, "
	        "%u tics. See src/fullrun.h.\n\n", ninputs);
	fprintf(f, "#ifndef __FULLRUN_SCRIPT_H__\n#define "
	        "__FULLRUN_SCRIPT_H__\n\n#include <stdint.h>\n\n");
	fprintf(f, "#define SHAMUS_FULLRUN_HAVE_SCRIPT 1\n");
	fprintf(f, "#define SHAMUS_FULLRUN_TOTAL %uu\n\n", ninputs);
	fprintf(f, "static const uint16_t shamus_fullrun_script[] = {\n");
	while (i < ninputs) {
		uint32_t j = i;

		while (j < ninputs && inputs[j] == inputs[i] &&
		       j - i < SHAMUS_FULLRUN_MAX_RUN)
			++j;
		col += fprintf(f, "%s%u,", col ? "" : "\t",
		               (unsigned) SHAMUS_FULLRUN_STEP(inputs[i], j - i));
		if (col > 68) {
			fprintf(f, "\n");
			col = 0;
		}
		++steps;
		i = j;
	}
	fprintf(f, "%s};\n\n#define SHAMUS_FULLRUN_STEPS %u\n\n#endif\n",
	        col ? "\n" : "", steps);
	if (path)
		fclose(f);
	fprintf(stderr, "fullrun: %u steps written\n", steps);
	return 0;
}

// Diagnostics: flood forward from the start through every layer and say
// which rooms and which key states it reaches, and whether the exit.
static void reach_report(void)
{
	static uint8_t seen[LAYERS][NODES];
	static int32_t q[LAYERS * NODES / 4];
	int head = 0, tail = 0, exits = 0, layer, room;
	uint32_t rooms[LAYERS] = { 0 };

	memset(seen, 0, sizeof seen);
	seen[0][NODE(0, SHAMUS_START_X / 2, SHAMUS_START_Y / 2)] = 1;
	q[tail++] = NODE(0, SHAMUS_START_X / 2, SHAMUS_START_Y / 2);
	while (head < tail) {
		int v = q[head++], l = v / NODES, p = v % NODES, d;
		int r = p / (NX * NY), xi = (p / NY) % NX, yi = p % NY;

		rooms[l] |= 1u << r;
		for (d = 0; d < 8; ++d) {
			int nr, nx, ny, nl;
			uint8_t ni;
			int t = transit(r, xi * 2, yi * 2, items_of(l), d,
			                &nr, &nx, &ny, &ni);

			if (t == T_EXIT)
				++exits;
			if (t != T_MOVE)
				continue;
			nl = layer_of(ni);
			if (seen[nl][NODE(nr, nx / 2, ny / 2)])
				continue;
			seen[nl][NODE(nr, nx / 2, ny / 2)] = 1;
			if (tail < (int) (sizeof q / sizeof q[0]))
				q[tail++] = nl * NODES + NODE(nr, nx / 2, ny / 2);
		}
	}
	for (layer = 0; layer < LAYERS; ++layer) {
		if (!rooms[layer])
			continue;
		fprintf(stderr, "  items %02X reaches rooms", items_of(layer));
		for (room = 0; room < ROOMS; ++room)
			if (rooms[layer] & (1u << room))
				fprintf(stderr, " %d", room);
		fprintf(stderr, "\n");
	}
	fprintf(stderr, "  %d steps onto the exit\n", exits);
}

int cmd_fullrun(const char *out)
{
	if (getenv("FULLRUN_ROLLOUT"))
		rollout = atoi(getenv("FULLRUN_ROLLOUT"));
	if (getenv("FULLRUN_RANGE"))
		range = atoi(getenv("FULLRUN_RANGE"));
	if (getenv("FULLRUN_SLACK"))
		local_slack = (unsigned) atoi(getenv("FULLRUN_SLACK"));
	build_table();
	if (out && strcmp(out, "reach") == 0) {
		reach_report();
		return 0;
	}
	{
		unsigned d = dist_at(0, SHAMUS_START_X, SHAMUS_START_Y, 0);

		if (d == INF) {
			fprintf(stderr, "fullrun: the table has no way from "
			        "room 0 to the exit\n");
			return 1;
		}
		fprintf(stderr, "fullrun: %u steps from the start to the exit "
		        "by the table\n", d);
	}
	if (solve())
		return 1;
	return write_script(out);
}

// Replay the script exactly as platform/lp_fullrun.c does: through
// shamus_game_field, 2 ms at a time, so never more than one tic a call.
int cmd_fullrun_verify(void)
{
#ifdef SHAMUS_FULLRUN_HAVE_SCRIPT
	static shamus_game_t g;
	uint32_t n = 0, step = 0, left = 0, calls = 0;
	int lair = 0, won = 0, deaths = 0, levels = 0, dying = 0;
	int vroom = -1, vlevel = -1;

	shamus_game_init(&g, 0);
	if (SHAMUS_FULLRUN_STEPS)
		left = SHAMUS_FULLRUN_TICS(shamus_fullrun_script[0]);
	while (step < SHAMUS_FULLRUN_STEPS) {
		unsigned in = SHAMUS_FULLRUN_INPUT(shamus_fullrun_script[step]);
		int level = g.level, t;

		t = shamus_game_field(&g, in, shamus_fullrun_entropy(n), 2);
		++calls;
		if (t > 1) {
			printf("FAIL: one call ran %d tics\n", t);
			return 1;
		}
		if (!t)
			continue;
		++n;
		if (getenv("FULLRUN_VERBOSE") && g.level < SHAMUS_LEVEL_LAIR &&
		    (g.room != vroom || g.level != vlevel))
			printf("  tic %6u: level %d room %d\n", n, g.level, g.room);
		vroom = g.room;
		vlevel = g.level;
		if (getenv("FULLRUN_DEBUGFROM") && n % 16 == 0 &&
		    n >= (uint32_t) atoi(getenv("FULLRUN_DEBUGFROM")) &&
		    n < (uint32_t) atoi(getenv("FULLRUN_DEBUGFROM")) + 480) {
			int k, i;

			printf("  tic %5u in %02X at (%3d,%3d) items %02X "
			       "roam %d:", n, in, g.player_x, g.player_y,
			       g.items, g.roam_live);
			for (k = 0; k < SHAMUS_ENEMY_KINDS; ++k)
				for (i = 0; i < g.enemy_count[k]; ++i)
					if (g.enemies[k][i].alive)
						printf(" %d(%d,%d)", k,
						       g.enemies[k][i].x,
						       g.enemies[k][i].y);
			printf("\n");
		}
		if (g.dying > 0 && !dying)
			++deaths;
		dying = g.dying > 0;
		if (g.level != level)
			++levels;
		if (g.level == SHAMUS_LEVEL_LAIR)
			lair = 1;
		if (lair && g.level == SHAMUS_LEVEL_ONE)
			won = 1;
		if (--left == 0 && ++step < SHAMUS_FULLRUN_STEPS)
			left = SHAMUS_FULLRUN_TICS(shamus_fullrun_script[step]);
	}
	printf("fullrun: %u tics in %u steps, %.1f s of play by the "
	       "governor; %d level changes, %d deaths, score %d, %s\n",
	       n, SHAMUS_FULLRUN_STEPS, calls * 0.002, levels, deaths,
	       g.score, won ? "the Shadow falls" : "NOT WON");
	if (n != SHAMUS_FULLRUN_TOTAL || !won || deaths) {
		printf("FAIL: the script no longer plays the game through -- "
		       "regenerate it (make -f Makefile.host fullrun)\n");
		return 1;
	}
	printf("fullrun: the script plays the whole game, deathless\n");
	return 0;
#else
	printf("fullrun: no script yet (make -f Makefile.host fullrun)\n");
	return 0;
#endif
}
