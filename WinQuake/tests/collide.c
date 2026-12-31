/*
Moves through a generated room, as a map of each game: no game data, no
renderer.  Run with "make check" from WinQuake, or with maps' files to check
those instead.

Each answer is known beforehand, from the room's own measures.  The three
games then answer the same questions from many threads at once, and from
workers whose map has gone, exactly as they do one at a time.
*/
#include <pthread.h>
#include <sched.h>
#include "collide_room.h"

static const char	*names[3] = {"Quake", "Quake II", "Quake III"};
static const float	stops[3] = {0.03125f, 0.03125f, 0.125f};	// how far short of a surface each stops
static int			failures;

static void Check (int ok, const char *game, const char *what)
{
	if (ok)
		return;
	printf ("FAIL %s: %s\n", game, what);
	failures++;
}

static int Near (float a, float b, float slack)
{
	return fabsf (a - b) <= slack;
}

static cquery_t Query (const float start[3], const float end[3], int player, int mask)
{
	static const float	lo[3] = {-16, -16, -24}, hi[3] = {16, 16, 32};
	cquery_t	q;

	memset (&q, 0, sizeof(q));
	memcpy (q.start, start, 12);
	memcpy (q.end, end, 12);
	if (player)
	{
		memcpy (q.mins, lo, 12);
		memcpy (q.maxs, hi, 12);
	}
	q.mask = mask;
	return q;
}

/*
==============================================================================

KNOWN ANSWERS

==============================================================================
*/

typedef struct
{
	const char	*name;
	float		start[3], end[3];
	int			player;
	float		at;			// the fraction it's stopped at by a surface with no stopping short; 1 for never
	float		normal[3];
	int			flags;		// the surface's
} move_t;

#define	SLOPE_X		-0.4472136f
#define	SLOPE_Z		0.8944272f

static const move_t	moves[] = {
	{"floor under a player", {64, 200, 124}, {64, 200, -76}, 1, 0.5f, {0, 0, 1}, 0},
	{"floor under a point", {64, 200, 100}, {64, 200, -100}, 0, 0.5f, {0, 0, 1}, 0},
	{"across the open", {20, 200, 200}, {900, 480, 180}, 1, 1, {0}, 0},
	{"the first stair", {62, 64, 24.5f}, {162, 64, 24.5f}, 1, 0.5f, {-1, 0, 0}, 0},
	{"the second stair", {94, 64, 40.5f}, {194, 64, 40.5f}, 1, 0.5f, {-1, 0, 0}, 0},
	{"down onto the second stair", {160, 64, 106}, {160, 64, 6}, 1, 0.5f, {0, 0, 1}, 0},
	{"down onto the slick stair", {224, 64, 122}, {224, 64, 22}, 1, 0.5f, {0, 0, 1}, SURF_SLICK},
	{"over the stairs", {60, 64, 73}, {300, 64, 73}, 1, 1, {0}, 0},
	{"along a wall to the pillar", {334, 20, 30}, {434, 20, 30}, 1, 0.5f, {-1, 0, 0}, 0},
	{"into the corner, wall first", {350, 60, 30}, {410, -28, 30}, 1, 0.5f, {0, 1, 0}, 0},
	{"into the corner, pillar first", {334, 70, 30}, {434, -10, 30}, 1, 0.5f, {-1, 0, 0}, 0},
	{"up to the pillar's far edge", {500, 40, 30}, {460, 40, 30}, 1, 0.5f, {1, 0, 0}, 0},
	{"past the pillar's face, not touching", {300, 81, 30}, {600, 81, 30}, 1, 1, {0}, 0},
	{"a point onto the ramp", {864, 64, 132}, {864, 64, -68}, 0, 0.5f, {SLOPE_X, 0, SLOPE_Z}, 0},
	// the box's low, far edge meets it: 16 further along is 8 higher
	{"a player onto the ramp", {864, 64, 164}, {864, 64, -36}, 1, 0.5f, {SLOPE_X, 0, SLOPE_Z}, 0},
	{"liquids stop nobody", {490, 256, 50}, {790, 256, 50}, 1, 1, {0}, 0}
};

static void CheckMove (const char *game, const char *name, const cquery_t *q, const ctrace_t *t,
	float at, const float normal[3], float stop)
{
	char	what[160];
	float	length = 0, facing = 0, want = at;
	int		i, ok;

	for (i=0 ; i<3 ; i++)
	{
		length += (q->end[i] - q->start[i]) * (q->end[i] - q->start[i]);
		facing -= (q->end[i] - q->start[i]) * normal[i];
	}
	if (at < 1)
		want = at - stop / facing;		// stops short of the surface, however slantwise it comes
	ok = Near (t->fraction, want, 0.0005f) && !t->allsolid && !t->startsolid;
	for (i=0 ; i<3 ; i++)
	{
		ok &= Near (t->endpos[i], q->start[i] + want * (q->end[i] - q->start[i]), 0.0005f * sqrtf (length) + 0.001f);
		if (at < 1)
			ok &= Near (t->normal[i], normal[i], 0.0001f);
	}
	snprintf (what, sizeof(what), "%s: went %g to (%g %g %g) normal (%g %g %g) solid %d%d, not %g", name, t->fraction,
		t->endpos[0], t->endpos[1], t->endpos[2], t->normal[0], t->normal[1], t->normal[2], t->startsolid, t->allsolid, want);
	Check (ok, game, what);
}

static void CheckMoves (const cworld_t *world)
{
	cformat_t	format = Collide_Format (world);
	const char	*game = names[format];
	const float	up[3] = {0, 0, 1}, slope[3] = {SLOPE_X, 0, SLOPE_Z};
	unsigned	i;
	cquery_t	q;
	ctrace_t	t;

	for (i=0 ; i<sizeof(moves)/sizeof(moves[0]) ; i++)
	{
		const move_t	*m = &moves[i];

		q = Query (m->start, m->end, m->player, Collide_Mask (format, CLIP_PLAYER));
		assert (Collide_TraceWorld (world, &q, &t));
		CheckMove (game, m->name, &q, &t, m->at, m->normal, stops[format]);
		Check (t.contents == (format == COLLIDE_QUAKE ? (m->at < 1 ? -2 : -1) : (m->at < 1 ? SOLID : 0)), game, "what a move met");
		Check (format == COLLIDE_QUAKE || t.surfaceflags == m->flags, game, "the surface's flags");
	}

	// inside the pillar all the way, out of it, and not moving at all
	q = Query ((float[3]){430, 30, 100}, (float[3]){434, 34, 100}, 1, Collide_Mask (format, CLIP_PLAYER));
	assert (Collide_TraceWorld (world, &q, &t));
	Check (t.allsolid && t.startsolid, game, "a move all inside a pillar");
	q = Query ((float[3]){430, 30, 100}, (float[3]){430, 200, 100}, 1, Collide_Mask (format, CLIP_PLAYER));
	assert (Collide_TraceWorld (world, &q, &t));
	Check (!t.allsolid && t.startsolid && t.fraction == 1, game, "a move out of a pillar");
	q = Query ((float[3]){430, 30, 100}, (float[3]){430, 30, 100}, 1, Collide_Mask (format, CLIP_PLAYER));
	assert (Collide_TraceWorld (world, &q, &t));
	Check (t.allsolid && t.startsolid, game, "standing in a pillar");
	q = Query ((float[3]){64, 200, 24.25f}, (float[3]){64, 200, 24.25f}, 1, Collide_Mask (format, CLIP_PLAYER));
	assert (Collide_TraceWorld (world, &q, &t));
	Check (!t.allsolid && !t.startsolid && t.fraction == 1, game, "standing on the floor");

	if (format == COLLIDE_QUAKE2)
	{
		// A long fall moving less than half the stopping distance into a wall.
		q = Query ((float[3]){64, 16.005f, 180}, (float[3]){64, 15.995f, 120}, 1, Collide_Mask (format, CLIP_PLAYER));
		assert (Collide_TraceWorld (world, &q, &t));
		Check (!t.startsolid && t.fraction == 0 && t.normal[1] == 1, game, "fall grazing a wall");
		memcpy (q.start, t.endpos, sizeof(q.start));
		q.end[1] = q.start[1];
		assert (Collide_TraceWorld (world, &q, &t));
		Check (!t.startsolid && t.fraction == 1, game, "room to keep falling along the wall");
	}

	if (format != COLLIDE_QUAKE3)
		return;

	// the arch: from above, from inside it, through it, and into its foot
	q = Query ((float[3]){848, 320, 156}, (float[3]){848, 320, -44}, 0, SOLID);
	assert (Collide_TraceWorld (world, &q, &t));
	CheckMove (game, "a point onto a curve", &q, &t, 0.5f, slope, stops[format]);
	Check (t.contents == SOLID && t.surfaceflags == SURF_SLICK, game, "what a curve is");
	q = Query ((float[3]){864, 320, 188}, (float[3]){864, 320, -12}, 1, SOLID);
	assert (Collide_TraceWorld (world, &q, &t));
	Check (Near (t.fraction, 0.5f, 0.002f) && t.normal[2] > 0.8f && t.contents == SOLID, game, "a player onto a curve");
	q = Query ((float[3]){864, 200, 28}, (float[3]){864, 440, 28}, 0, SOLID);
	assert (Collide_TraceWorld (world, &q, &t));
	Check (t.fraction == 1, game, "a point under a curve");
	q = Query ((float[3]){864, 320, 60}, (float[3]){864, 320, 60}, 1, SOLID);
	assert (Collide_TraceWorld (world, &q, &t));
	Check (t.allsolid && t.contents == SOLID, game, "a player standing in a curve");
	q = Query ((float[3]){864, 320, 164}, (float[3]){864, 320, -36}, 0, WATER);
	assert (Collide_TraceWorld (world, &q, &t));
	Check (t.fraction == 1, game, "a curve that isn't asked for");
	q = Query ((float[3]){864, 440, 124}, (float[3]){864, 440, -76}, 1, SOLID);
	assert (Collide_TraceWorld (world, &q, &t));
	CheckMove (game, "beside a curve", &q, &t, 0.5f, up, stops[format]);
}

/*
==============================================================================

WHAT STOPS WHAT

==============================================================================
*/

static void CheckMasks (const cworld_t *world)
{
	static const char	*things[4] = {"a window", "a grate", "player clip", "monster clip"};
	static const char	*kinds[6] = {"a player", "a monster", "a camera", "a projectile", "sight", "sound"};
	// which of the kinds above each thing stops, in each game.  Quake has a
	// hull for walkers, clips and all, and one for everything else.
	static const char	*stopped[3][4] = {
		{"xxxxxx", "......", "xx....", "......"},
		{"xxxx.x", "......", "x.....", ".x...."},
		{"xxxxxx", "......", "x.....", ".x...."}
	};
	cformat_t	format = Collide_Format (world);
	int			thing, kind, walker;
	float		start[3] = {200, 0, 60}, end[3] = {400, 0, 60};
	char		what[80];
	cquery_t	q;
	ctrace_t	t;

	for (thing=0 ; thing<4 ; thing++)
		for (kind=0 ; kind<6 ; kind++)
		{
			walker = kind == CLIP_PLAYER || kind == CLIP_MONSTER;
			start[1] = end[1] = 288 + thing*64;
			q = Query (start, end, walker, Collide_Mask (format, kind));
			assert (Collide_TraceWorld (world, &q, &t));
			snprintf (what, sizeof(what), "%s and %s", things[thing], kinds[kind]);
			Check ((t.fraction < 1) == (stopped[format][thing][kind] == 'x'), names[format], what);
			if (t.fraction < 1)
				Check (Near (t.endpos[0], walker ? 284 : 300, 0.2f), names[format], what);
		}

	// a player is stopped by the monster clip only by asking as a monster: a bot's a player
	Check (!(Collide_Mask (COLLIDE_QUAKE2, CLIP_PLAYER) & MONSTERCLIP), "Quake II", "a bot's mask");
	Check (!(Collide_Mask (COLLIDE_QUAKE3, CLIP_PLAYER) & MONSTERCLIP), "Quake III", "a bot's mask");
}

/*
==============================================================================

LIQUIDS

==============================================================================
*/

static int QuakeAt (const cworld_t *world, float x, float y, float z)
{
	int		contents;

	assert (Collide_WorldContents (world, (float[3]){x, y, z}, &contents));
	return Collide_QuakeContents (Collide_Format (world), contents);
}

// SV_CheckWater's: how deep a player at a height stands, and in what
static int Depth (const cworld_t *world, float x, float z, int *type)
{
	*type = QuakeAt (world, x, 256, z - 24 + 1);
	if (*type > -3)
		return 0;
	if (QuakeAt (world, x, 256, z + 4) > -3)
		return 1;
	return QuakeAt (world, x, 256, z + 22) > -3 ? 2 : 3;
}

static void CheckLiquids (const cworld_t *world)
{
	// Quake's damage, screen tint and muffling all go by these three numbers
	static const struct { const char *name; float x; int contents, bit; } kinds[3] = {
		{"water", 576, -3, WATER}, {"slime", 672, -4, SLIME}, {"lava", 736, -5, LAVA}
	};
	static const struct { const char *name; float start[3], end[3]; int open, water; } lines[] = {
		{"a line in air", {490, 256, 150}, {790, 256, 150}, 1, 0},
		{"a line into water", {576, 256, 150}, {576, 256, 50}, 1, 1},
		{"a line out of water", {576, 256, 50}, {480, 256, 50}, 1, 1},
		{"a line in water", {520, 256, 50}, {630, 256, 50}, 0, 1},
		{"a line through water", {490, 150, 50}, {490, 150, 50.5f}, 1, 0},
		{"a line over water", {490, 256, 97}, {630, 256, 97}, 1, 0},
		{"a line to the floor", {576, 256, 50}, {576, 256, -50}, 0, 1}
	};
	cformat_t	format = Collide_Format (world);
	const char	*game = names[format];
	char		what[80];
	cquery_t	q;
	ctrace_t	t;
	unsigned	i;
	int			contents, type;

	for (i=0 ; i<3 ; i++)
	{
		Check (QuakeAt (world, kinds[i].x, 256, 95.9f) == kinds[i].contents, game, kinds[i].name);
		Check (QuakeAt (world, kinds[i].x, 256, 96.1f) == -1, game, "just over a liquid");
		Check (QuakeAt (world, kinds[i].x, 256, -1) == -2, game, "just under a liquid's floor");
		assert (Collide_WorldContents (world, (float[3]){kinds[i].x, 256, 50}, &contents));
		Check (contents == (format == COLLIDE_QUAKE ? kinds[i].contents : kinds[i].bit), game, "a liquid's own bits");
		Check (Depth (world, kinds[i].x, 24.03f, &type) == 3 && type == kinds[i].contents, game, "over the head");
		Check (Depth (world, kinds[i].x, 80, &type) == 2 && type == kinds[i].contents, game, "to the waist");
		Check (Depth (world, kinds[i].x, 100, &type) == 1 && type == kinds[i].contents, game, "to the feet");
		Check (Depth (world, kinds[i].x, 120, &type) == 0, game, "over the surface");
	}
	Check (QuakeAt (world, 639.9f, 256, 50) == -3 && QuakeAt (world, 640.1f, 256, 50) == -4, game, "water beside slime");
	Check (QuakeAt (world, 511.9f, 256, 50) == -1 && QuakeAt (world, 512.1f, 256, 50) == -3, game, "water's side");

	for (i=0 ; i<sizeof(lines)/sizeof(lines[0]) ; i++)
	{
		q = Query (lines[i].start, lines[i].end, 0, Collide_Mask (format, CLIP_CAMERA));
		assert (Collide_TraceWorld (world, &q, &t));
		snprintf (what, sizeof(what), "%s: open %d water %d", lines[i].name, t.inopen, t.inwater);
		Check (t.inopen == lines[i].open && t.inwater == lines[i].water, game, what);
	}

	// slime and lava hide what's past them in the later games, and water doesn't
	for (i=0 ; i<3 ; i++)
	{
		q = Query ((float[3]){kinds[i].x, 100, 50}, (float[3]){kinds[i].x, 420, 50}, 0, Collide_Mask (format, CLIP_SIGHT));
		assert (Collide_TraceWorld (world, &q, &t));
		Check ((t.fraction < 1) == (format != COLLIDE_QUAKE && i > 0), game, "sight through a liquid");
	}
}

/*
==============================================================================

WHAT MOVES

==============================================================================
*/

#define	DOOR		7		// their edicts' numbers
#define	PLATE		9

static csnapshot_t *Snapshot (const cworld_t *world, float yaw, float height, int open)
{
	cmover_t	movers[2] = {{1, DOOR, {200, 440, 0}, {0, 0, 0}}, {2, PLATE, {700, 60, 0}, {0, 0, 0}}};
	const int	portal[2][2] = {{1, 0}, {1, 2}};
	csnapshot_t	*s;

	movers[0].angles[1] = yaw;
	movers[1].origin[2] = height;
	open = open && Collide_Format (world) != COLLIDE_QUAKE;
	s = Collide_Snapshot (world, movers, 2, portal + (Collide_Format (world) == COLLIDE_QUAKE3), open);
	assert (s);
	return s;
}

static void CheckMovers (const cworld_t *world)
{
	static const struct { float yaw, at, normal[3]; } doors[] = {
		{0, 192, {-1, 0, 0}}, {90, 168, {-1, 0, 0}}, {180, 192, {-1, 0, 0}}, {45, 200 - 11.313708f, {-0.70710678f, -0.70710678f, 0}}
	};
	cformat_t	format = Collide_Format (world);
	const char	*game = names[format];
	const float	up[3] = {0, 0, 1}, back[3] = {-1, 0, 0};
	const cmover_t	turned = {1, DOOR, {200, 440, 80}, {30, 45, 60}};
	csnapshot_t	*s, *moved;
	cquery_t	q;
	ctrace_t	t, after;
	float		lo[3], hi[3], p[3], span;
	int			i, k, contents, here, there;

	for (i=0 ; i<4 ; i++)
	{
		s = Snapshot (world, doors[i].yaw, 0, 0);
		q = Query ((float[3]){100, 440, 50}, (float[3]){300, 440, 50}, 0, Collide_Mask (format, CLIP_PROJECTILE));
		assert (Collide_Trace (s, &q, &t));
		CheckMove (game, "a turned door", &q, &t, (doors[i].at - 100) / 200, doors[i].normal, stops[format]);
		Check (t.ent == DOOR, game, "which door was hit");
		Collide_MoverBounds (s, 0, lo, hi);
		span = fabsf (cosf (doors[i].yaw * 0.01745329f)) * 8 + fabsf (sinf (doors[i].yaw * 0.01745329f)) * 32;
		Check (lo[0] <= 200 - span && lo[0] >= 200 - span - 3 && hi[0] >= 200 + span && hi[0] <= 200 + span + 3, game, "a turned door's bounds");
		Collide_ReleaseSnapshot (s);
	}

	// about all three axes at once, through its middle: it stops on the face it
	// meets, and the face looks back at it
	s = Collide_Snapshot (world, &turned, 1, NULL, 0);
	assert (s);
	Collide_MoverBounds (s, 0, lo, hi);
	for (k=0 ; k<3 ; k++)
		p[k] = (lo[k] + hi[k]) * 0.5f;
	q = Query ((float[3]){p[0] - 100, p[1], p[2]}, (float[3]){p[0] + 100, p[1], p[2]}, 0, Collide_Mask (format, CLIP_PROJECTILE));
	assert (Collide_Trace (s, &q, &t));
	Check (t.ent == DOOR && t.fraction < 0.5f && t.normal[0] < 0 && Near (Along (t.normal, t.normal), 1, 0.001f),
		game, "a door turned about three axes");
	for (i=-1 ; i<=1 ; i+=2)
	{
		for (k=0 ; k<3 ; k++)
			p[k] = t.endpos[k] + t.normal[k] * 0.5f * i;
		assert (Collide_ModelContents (world, 1, turned.origin, turned.angles, p, &contents));
		Check (Collide_QuakeContents (format, contents) == (i < 0 ? -2 : -1), game, "either side of the turned face");
	}
	Collide_ReleaseSnapshot (s);

	// a player against a door, and onto a lift that has moved since another looked
	s = Snapshot (world, 0, 0, 0);
	moved = Snapshot (world, 0, 40, 1);
	q = Query ((float[3]){76, 440, 50}, (float[3]){276, 440, 50}, 1, Collide_Mask (format, CLIP_PLAYER));
	assert (Collide_Trace (s, &q, &t));
	CheckMove (game, "a player into a door", &q, &t, 0.5f, back, stops[format]);
	q = Query ((float[3]){700, 60, 132}, (float[3]){700, 60, -68}, 1, Collide_Mask (format, CLIP_PLAYER));
	assert (Collide_Trace (s, &q, &t));
	CheckMove (game, "a player onto a lift", &q, &t, 0.5f, up, stops[format]);
	assert (Collide_Trace (moved, &q, &after));
	CheckMove (game, "onto the same lift, raised", &q, &after, 0.3f, up, stops[format]);
	Check (t.ent == PLATE && after.ent == PLATE, game, "which lift was hit");
	q = Query ((float[3]){700, 60, 60}, (float[3]){700, 60, 60}, 1, Collide_Mask (format, CLIP_PLAYER));
	assert (Collide_Trace (moved, &q, &t));
	Check (t.startsolid && t.allsolid && t.ent == PLATE, game, "a player a lift has risen into");
	q = Query ((float[3]){600, 60, 100}, (float[3]){600, 60, -100}, 0, Collide_Mask (format, CLIP_PLAYER));
	assert (Collide_Trace (moved, &q, &t));
	Check (t.ent == 0 && Near (t.fraction, 0.5f, 0.001f), game, "the floor beside a lift");
	assert (Collide_Contents (moved, (float[3]){700, 60, 44}, &contents));
	Check (Collide_QuakeContents (format, contents) == (format == COLLIDE_QUAKE ? -1 : -2), game, "a point in a lift");

	// what a closed portal parts
	here = Collide_PointArea (world, (float[3]){500, 256, 200});
	there = Collide_PointArea (world, (float[3]){990, 256, 100});
	if (format == COLLIDE_QUAKE)
		Check (here == -1 && !Collide_AreasConnected (s, 0, 0), game, "it has no areas");
	else
	{
		Check (here == 1 && there == 2, game, "the two areas");
		Check (Collide_AreasConnected (s, here, here) && !Collide_AreasConnected (s, here, there), game, "a closed portal");
		Check (Collide_AreasConnected (moved, here, there) && Collide_AreasConnected (moved, there, here), game, "an open portal");
		Check (!Collide_AreasConnected (moved, 0, there) && !Collide_AreasConnected (moved, here, 99), game, "areas there aren't");
	}

	// what's no part of the map is refused
	Check (!Collide_Snapshot (world, &(cmover_t){3, 1, {0}, {0}}, 1, NULL, 0), game, "a mover with no model");
	Check (!Collide_Snapshot (world, &(cmover_t){1, 1, {NAN, 0, 0}, {0}}, 1, NULL, 0), game, "a mover that's nowhere");
	Check (!Collide_Snapshot (world, NULL, 0, &(const int[2]){9, 9}, 1), game, "a portal there isn't");
	Check (!Collide_TraceModel (world, 3, nothing, NULL, &q, &t), game, "a trace of no model");
	Collide_ReleaseSnapshot (s);
	Collide_ReleaseSnapshot (moved);
}

static void CheckLadders (const cworld_t *world)
{
	cladder_t	ladder = {{0}, {0}};
	cformat_t	format = Collide_Format (world);
	int			count = Collide_Ladders (world, &ladder, 1);

	if (format == COLLIDE_QUAKE)
		Check (!count, names[format], "it has no ladders");
	else
		Check (count == 1 && ladder.mins[0] == 1000 && ladder.maxs[2] == 200, names[format], "the ladder past a jump, and it alone");
}

/*
==============================================================================

RANDOM QUESTIONS

==============================================================================
*/

typedef struct { unsigned long long state; } random_t;

static float Random (random_t *r, float lo, float hi)
{
	r->state ^= r->state << 13;
	r->state ^= r->state >> 7;
	r->state ^= r->state << 17;
	return lo + (hi - lo) * (float)((r->state >> 40) / 16777216.0);
}

static cquery_t RandomQuery (random_t *r, const cworld_t *world)
{
	float		lo[3], hi[3], start[3], end[3];
	int			i, axis, tries, contents, kind = Random (r, 0, 5.99f);
	cquery_t	q;

	Collide_ModelBounds (world, 0, lo, hi);
	axis = Random (r, 0, 5.99f);
	// most of a real map's box is outside its rooms: look for a room
	for (tries=0 ; tries<50 ; tries++)
	{
		for (i=0 ; i<3 ; i++)
			start[i] = Random (r, lo[i], hi[i]);
		if (Collide_WorldContents (world, start, &contents)
			&& Collide_QuakeContents (Collide_Format (world), contents) != -2)
			break;
	}
	for (i=0 ; i<3 ; i++)
	{
		end[i] = axis < 3 && i != axis ? start[i] : start[i] + Random (r, -400, 400);
	}
	if (axis == 5)
		memcpy (end, start, sizeof(end));
	q = Query (start, end, kind <= CLIP_MONSTER, Collide_Mask (Collide_Format (world), kind));
	return q;
}

/*
Code that asks a hull alone, as cameras, particles, marks, litter, ragdolls
and the mixer do, gets Quake II's tree dressed as one.  It has to agree with
the brushes themselves before any of that code is given it.
*/
static int CheckHullZero (const cworld_t *world, const char *game, int count)
{
	const hull_t	*hull = Collide_Hull (world, 0, 0);
	random_t		r = {88172645463325252ull};
	cquery_t		q;
	ctrace_t		native, t;
	hullcheck_t		check;
	int				i, k, contents, points, lines, met;
	float			length;
	char			what[120];

	if (Collide_Format (world) == COLLIDE_QUAKE3)
	{
		Check (!hull, game, "it has no hull 0");
		return 0;
	}
	if (!hull)
	{
		Check (0, game, "a hull 0");
		return 0;
	}
	points = lines = met = 0;
	for (i=0 ; i<count ; i++)
	{
		q = RandomQuery (&r, world);
		memset (q.mins, 0, sizeof(q.mins));
		memset (q.maxs, 0, sizeof(q.maxs));
		q.mask = Collide_Mask (Collide_Format (world), CLIP_CAMERA);
		assert (Collide_WorldContents (world, q.start, &contents));
		points += Collide_QuakeContents (Collide_Format (world), contents)
			!= Collide_HullContents (hull, hull->firstclipnode, q.start);

		assert (Collide_TraceWorld (world, &q, &native));
		memset (&t, 0, sizeof(t));
		t.allsolid = 1;
		t.fraction = 1;
		check = Collide_HullCheck (hull, hull->firstclipnode, 0, 1, q.start, q.end, &t);
		assert (check != HULL_BAD);
		if (t.startsolid)
			continue;		// no room there: Quake II has no brushes outside a map
		for (k=0, length=0 ; k<3 ; k++)
			length += (q.end[k] - q.start[k]) * (q.end[k] - q.start[k]);
		met += native.fraction < 1;
		// each may stop a sliver short of what the other takes for a graze
		lines += fabsf (native.fraction - t.fraction) * sqrtf (length) > 1;
	}
	snprintf (what, sizeof(what), "hull 0 differs at %d points and on %d lines of %d", points, lines, count);
	Check (!points && lines <= count / 500 && met > count / 100, game, what);
	return lines;
}

#define	THREADS		8

typedef struct
{
	const csnapshot_t	*snapshot;
	const cquery_t		*queries;
	const ctrace_t		*traces;
	const int			*contents;
	int					count, first, wrong;
} worker_t;

static void *Work (void *data)
{
	worker_t	*w = data;
	ctrace_t	t;
	int			i, j, contents;

	for (i=0 ; i<w->count ; i++)
	{
		j = (i * 7919 + w->first) % w->count;		// each thread in an order of its own
		if (!Collide_Trace (w->snapshot, &w->queries[j], &t) || memcmp (&t, &w->traces[j], sizeof(t)))
			w->wrong++;
		if (!Collide_Contents (w->snapshot, w->queries[j].start, &contents) || contents != w->contents[j])
			w->wrong++;
	}
	return NULL;
}

static void Answers (const csnapshot_t *s, const cquery_t *queries, ctrace_t *traces, int *contents, int count)
{
	int		i;

	for (i=0 ; i<count ; i++)
	{
		assert (Collide_Trace (s, &queries[i], &traces[i]));
		assert (Collide_Contents (s, queries[i].start, &contents[i]));
	}
}

static void CheckThreads (const csnapshot_t *s, const char *game, int count)
{
	random_t	r = {1181783497276652981ull};
	cquery_t	*queries = calloc (count, sizeof(*queries));
	ctrace_t	*traces = calloc (count, sizeof(*traces));
	int			*contents = calloc (count, sizeof(int));
	worker_t	workers[THREADS];
	pthread_t	threads[THREADS];
	int			i, met, wrong;

	assert (queries && traces && contents);
	for (i=0 ; i<count ; i++)
		queries[i] = RandomQuery (&r, Collide_SnapshotWorld (s));
	Answers (s, queries, traces, contents, count);
	for (i=met=0 ; i<count ; i++)
		met += traces[i].fraction < 1 && !traces[i].startsolid;
	Check (met > count / 100, game, "enough of the questions meet something");
	for (i=0 ; i<THREADS ; i++)
	{
		workers[i] = (worker_t){s, queries, traces, contents, count, i * count / THREADS, 0};
		assert (!pthread_create (&threads[i], NULL, Work, &workers[i]));
	}
	for (i=wrong=0 ; i<THREADS ; i++)
	{
		pthread_join (threads[i], NULL);
		wrong += workers[i].wrong;
	}
	Check (!wrong, game, "threads together answer as one alone");
	free (queries);
	free (traces);
	free (contents);
}

/*
==============================================================================

A MAP CHANGE, WITH WORKERS STILL ON THE LAST

==============================================================================
*/

#define	QUESTIONS	400
#define	CHANGES		60

typedef struct { cformat_t format; unsigned serial; int wrong; } report_t;

static struct
{
	pthread_mutex_t	lock;
	csnapshot_t		*snapshot;		// the map now
	int				done;
	report_t		reports[1024];
	int				numreports;
} game = {PTHREAD_MUTEX_INITIALIZER, NULL, 0, {{0}}, 0};

static cquery_t	questions[QUESTIONS];
static ctrace_t	answers[3][QUESTIONS];
static int		answercontents[3][QUESTIONS];

static void *Follow (void *unused)
{
	csnapshot_t	*s;
	worker_t	w;
	report_t	report;
	int			done;

	(void)unused;
	for (;;)
	{
		pthread_mutex_lock (&game.lock);
		s = Collide_RetainSnapshot (game.snapshot);
		done = game.done;
		pthread_mutex_unlock (&game.lock);
		if (!done)
		{
			report.format = Collide_Format (Collide_SnapshotWorld (s));
			report.serial = Collide_Serial (Collide_SnapshotWorld (s));
			w = (worker_t){s, questions, answers[report.format], answercontents[report.format], QUESTIONS, 0, 0};
			Work (&w);
			report.wrong = w.wrong;
			pthread_mutex_lock (&game.lock);
			if (game.numreports < 1024)
				game.reports[game.numreports++] = report;
			pthread_mutex_unlock (&game.lock);
		}
		Collide_ReleaseSnapshot (s);
		if (done)
			return NULL;
	}
}

static void CheckMapChange (cworld_t *(*load) (cformat_t))
{
	random_t	r = {2685821657736338717ull};
	pthread_t	threads[THREADS];
	csnapshot_t	*s, *old;
	cworld_t	*world;
	report_t	reports[1024];
	unsigned	serial;
	int			i, j, count, fresh, stale, wrong, change;

	for (i=0 ; i<3 ; i++)
	{
		world = load (i);
		for (j=0 ; !i && j<QUESTIONS ; j++)
			questions[j] = RandomQuery (&r, world);
		for (j=0 ; j<QUESTIONS ; j++)
			questions[j].mask = SOLID;
		s = Snapshot (world, 30, 20, 0);
		Collide_Release (world);			// the snapshot holds it now
		Answers (s, questions, answers[i], answercontents[i], QUESTIONS);
		if (i)
			Collide_ReleaseSnapshot (s);
		else
			game.snapshot = s;
	}
	for (i=0 ; i<THREADS ; i++)
		assert (!pthread_create (&threads[i], NULL, Follow, NULL));

	fresh = stale = wrong = 0;
	for (change=0 ; change<CHANGES ; change++)
	{
		world = load (change % 3);
		s = Snapshot (world, 30, 20, 0);
		Collide_Release (world);

		// wait for one worker's answers, then pull the map from under the rest
		for (j=0 ; !j ; sched_yield ())
		{
			pthread_mutex_lock (&game.lock);
			serial = Collide_Serial (Collide_SnapshotWorld (game.snapshot));
			for (i=0 ; i<game.numreports ; i++)
				j |= game.reports[i].serial == serial;
			pthread_mutex_unlock (&game.lock);
		}

		pthread_mutex_lock (&game.lock);
		serial = Collide_Serial (Collide_SnapshotWorld (game.snapshot));
		count = game.numreports;
		memcpy (reports, game.reports, count * sizeof(*reports));
		game.numreports = 0;
		old = game.snapshot;
		game.snapshot = s;
		pthread_mutex_unlock (&game.lock);
		for (i=0 ; i<count ; i++)
		{
			wrong += reports[i].wrong;
			if (reports[i].serial == serial)
			{
				fresh++;
				wrong += reports[i].format != Collide_Format (Collide_SnapshotWorld (old));
			}
			else
				stale++;			// an answer about a map that's gone
		}
		Collide_ReleaseSnapshot (old);
	}
	pthread_mutex_lock (&game.lock);
	game.done = 1;
	pthread_mutex_unlock (&game.lock);
	for (i=0 ; i<THREADS ; i++)
		pthread_join (threads[i], NULL);
	Collide_ReleaseSnapshot (game.snapshot);
	Check (!wrong, "map change", "every worker's answers are its own map's");
	Check (fresh > 0, "map change", "answers in time are taken");
	Check (stale > 0, "map change", "late answers are told by their world");
	printf ("map change: %d changes, %d late answers told apart, %d in time\n", CHANGES, stale, fresh);
}

/*
==============================================================================

BROKEN MAPS

==============================================================================
*/

static void CheckBroken (const file_t *f, const char *game, int first, int count)
{
	static const int	values[] = {-1, 0x7fffffff, -0x7fffffff-1, 0, 1, 255, 65535, 0x7fc00000, 0x7f800000, 100000};
	random_t	r = {(first + 1) * 88172645463325252ull};
	cquery_t	q;
	ctrace_t	t;
	cworld_t	*world;
	unsigned char	*data = malloc (f->size);
	char		error[80];
	int			i, j, k, at, value, taken = 0, contents;
	size_t		lump, offset, length;

	assert (data);
	for (i=0 ; i<count ; i++)
	{
		memcpy (data, f->data, f->size);
		for (k=0 ; k<1 + i%3 ; k++)
		{
			// a header's word, or one from any section, however short beside the rest
			lump = (size_t)Random (&r, 0, game[7] == 'I' && game[8] == 'I' ? 16.99f : 18.99f);
			memcpy (&at, f->data + 8 + lump*8, 4);
			offset = at;
			memcpy (&at, f->data + 12 + lump*8, 4);
			length = at;
			if (length < 4 || i%8 == 0)
				offset = 8, length = 17*8;
			offset += (size_t)Random (&r, 0, (float)(length/4) - 0.01f) * 4;
			value = i%2 ? values[(int)Random (&r, 0, 9.99f)] : (int)Random (&r, -300, 70000);
			memcpy (data + offset, &value, 4);
		}
		error[0] = 0;
		world = Collide_FromMap (data, f->size, error, sizeof(error));
		if (!world)
		{
			Check (error[0], game, "a broken map's reason");
			continue;
		}
		taken++;
		for (j=0 ; j<20 ; j++)
		{
			q = Query ((float[3]){Random (&r, 0, 1024), Random (&r, 0, 512), Random (&r, 0, 256)},
				(float[3]){Random (&r, 0, 1024), Random (&r, 0, 512), Random (&r, 0, 256)}, j&1, -1);
			Check (Collide_TraceWorld (world, &q, &t), game, "a move in a map that was let in");
			Collide_WorldContents (world, q.start, &contents);
			if (Collide_NumModels (world) > 1)
				Collide_TraceModel (world, 1, q.start, q.end, &q, &t);
		}
		Collide_Release (world);
	}
	for (length=0 ; length<f->size ; length+=1 + f->size/97)
		Check (!Collide_FromMap (f->data, length, error, sizeof(error)), game, "a map cut short");
	Check (taken && taken < count, game, "some broken maps are refused");
	free (data);
}

static void CheckBrokenHulls (void)
{
	mplane_t		plane = {{1, 0, 0}, 0, 0, 0, {0, 0}};
	mclipnode_t		good[2] = {{0, {1, -1}}, {0, {-1, -2}}}, loop[2] = {{0, {1, -1}}, {0, {0, -2}}};
	mclipnode_t		noplane[1] = {{1, {-1, -2}}}, nochild[1] = {{0, {5, -2}}};
	cquakemodel_t	model = {{-9, -9, -9}, {9, 9, 9}, {0, 0, 0}}, second = {{0}, {0}, {1, 1, 1}}, both[2];
	mclipnode_t		*deep;
	cworld_t		*world;
	char			error[80];
	int				i;

	world = Collide_FromHulls (&plane, 1, good, 2, good, 2, &model, 1, error, sizeof(error));
	Check (world != NULL, "Quake", "a plain hull");
	Collide_Release (world);
	Check (!Collide_FromHulls (&plane, 1, loop, 2, good, 2, &model, 1, error, sizeof(error)), "Quake", "a hull that comes back to itself");
	Check (!Collide_FromHulls (&plane, 1, good, 2, loop, 2, &model, 1, error, sizeof(error)), "Quake", "a clipping hull that does");
	Check (!Collide_FromHulls (&plane, 1, noplane, 1, good, 2, &model, 1, error, sizeof(error)), "Quake", "a node with no plane");
	Check (!Collide_FromHulls (&plane, 1, nochild, 1, good, 2, &model, 1, error, sizeof(error)), "Quake", "a node with no child");
	both[0] = model;
	both[1] = second;
	both[1].root[1] = 7;
	Check (!Collide_FromHulls (&plane, 1, good, 2, good, 2, both, 2, error, sizeof(error)), "Quake", "a model with no hull");

	// as deep as a chain can get
	deep = malloc (100000 * sizeof(*deep));
	assert (deep);
	for (i=0 ; i<100000 ; i++)
		deep[i] = (mclipnode_t){0, {i < 99999 ? i+1 : -1, -2}};
	Check (!Collide_FromHulls (&plane, 1, deep, 100000, good, 2, &model, 1, error, sizeof(error)), "Quake", "a hull too deep for a stack");
	free (deep);
}

//============================================================================

/*
Its triangles against its traces: where a line is stopped, it crosses one from
in front, and where it isn't it crosses none.
*/
static float MeshHit (const cmesh_t *mesh, const cquery_t *q)
{
	float	best = 1;
	int		i, j, k;

	for (i=0 ; i<mesh->numtris ; i++)
	{
		const float	*v[3];
		float		a[3], b[3], n[3], d1 = 0, d2 = 0, p[3], f;

		for (j=0 ; j<3 ; j++)
			v[j] = mesh->verts + mesh->tris[i*3 + j]*3;
		for (k=0 ; k<3 ; k++)
		{
			a[k] = v[1][k] - v[0][k];
			b[k] = v[2][k] - v[0][k];
		}
		n[0] = a[1]*b[2] - a[2]*b[1];
		n[1] = a[2]*b[0] - a[0]*b[2];
		n[2] = a[0]*b[1] - a[1]*b[0];
		for (k=0 ; k<3 ; k++)
		{
			d1 += (q->start[k] - v[0][k]) * n[k];
			d2 += (q->end[k] - v[0][k]) * n[k];
		}
		if (d1 <= 0 || d2 >= 0 || (f = d1 / (d1 - d2)) >= best)
			continue;
		for (k=0 ; k<3 ; k++)
			p[k] = q->start[k] + f * (q->end[k] - q->start[k]);
		for (j=0 ; j<3 ; j++)
		{
			const float	*e = v[j], *g = v[(j+1) % 3];
			float		c[3], h[3];

			for (k=0 ; k<3 ; k++)
			{
				c[k] = g[k] - e[k];
				h[k] = p[k] - e[k];
			}
			if ((c[1]*h[2] - c[2]*h[1])*n[0] + (c[2]*h[0] - c[0]*h[2])*n[1] + (c[0]*h[1] - c[1]*h[0])*n[2] < 0)
				break;
		}
		if (j == 3)
			best = f;
	}
	return best;
}

static int CheckMesh (const cworld_t *world, const char *game, int count)
{
	cformat_t	format = Collide_Format (world);
	random_t	r = {77};
	cmesh_t		mesh;
	cquery_t	q;
	ctrace_t	t;
	float		length;
	int			i, k, stopped = 0, off = 0, mask = Collide_Mask (format, CLIP_CAMERA);
	char		what[100];

	if (format == COLLIDE_QUAKE)
	{
		Check (!Collide_Mesh (world, 0, -1, &mesh), game, "hulls have no triangles");
		Collide_FreeMesh (&mesh);
		return 0;
	}
	Check (!Collide_Mesh (world, Collide_NumModels (world), -1, &mesh), game, "triangles of a model there isn't");
	Collide_FreeMesh (&mesh);
	Check (!Collide_Mesh (world, 0, 0, &mesh), game, "triangles of nothing");
	Collide_FreeMesh (&mesh);
	Check (Collide_Mesh (world, 0, mask, &mesh), game, "the world's triangles");
	for (i=0 ; i<count ; i++)
	{
		q = RandomQuery (&r, world);
		q.mask = mask;
		memset (q.mins, 0, sizeof(q.mins));
		memset (q.maxs, 0, sizeof(q.maxs));
		if (!Collide_TraceWorld (world, &q, &t) || t.startsolid)
			continue;
		for (k=0, length=0 ; k<3 ; k++)
			length += (q.end[k] - q.start[k]) * (q.end[k] - q.start[k]);
		stopped += t.fraction < 1;
		// a trace stops short, by more the more it slants
		if (fabsf (MeshHit (&mesh, &q) - t.fraction) * sqrtf (length) > 3)
			off++;
	}
	snprintf (what, sizeof(what), "%d lines, and %d of them stopped, went elsewhere by its %d triangles", off, stopped, mesh.numtris);
	Check (stopped > count / 20 && off * 100 <= stopped, game, what);
	Collide_FreeMesh (&mesh);
	return off;
}

static cworld_t *Load (const file_t *f)
{
	char		error[80] = "";
	cworld_t	*world = Collide_FromMap (f->data, f->size, error, sizeof(error));

	if (!world)
		printf ("%s\n", error);
	assert (world);
	return world;
}

static file_t	files[3];

static cworld_t *LoadRoom (cformat_t format)
{
	return format == COLLIDE_QUAKE ? QuakeRoom () : Load (&files[format]);
}

// a Quake II or III map of the user's own
static int CheckFile (const char *path)
{
	FILE		*in = fopen (path, "rb");
	cladder_t	ladders[64];
	file_t		f;
	cworld_t	*world;
	csnapshot_t	*s;
	char		error[80];
	long		size;
	int			i, count, lines;

	if (!in)
	{
		perror (path);
		return 1;
	}
	fseek (in, 0, SEEK_END);
	size = ftell (in);
	rewind (in);
	f.data = malloc (size > 0 ? size : 1);
	f.size = size > 0 && f.data ? fread (f.data, 1, size, in) : 0;
	fclose (in);
	world = Collide_FromMap (f.data, f.size, error, sizeof(error));
	free (f.data);
	if (!world)
	{
		printf ("%s: %s\n", path, error);
		return 1;
	}
	s = Collide_Snapshot (world, NULL, 0, NULL, 0);
	assert (s);
	CheckThreads (s, path, 20000);
	lines = CheckHullZero (world, path, 20000);
	CheckMesh (world, path, 2000);
	count = Collide_Ladders (world, ladders, 64);
	printf ("%s: %s, %d models, %d ladders past Quake's jump", path, names[Collide_Format (world)], Collide_NumModels (world), count);
	if (Collide_Format (world) == COLLIDE_QUAKE2)
		printf (", hull 0 strays on %d lines of 20000", lines);
	printf ("\n");
	for (i=0 ; i<count && i<64 ; i++)
		printf ("  ladder at %g %g, from %g up to %g\n", (ladders[i].mins[0] + ladders[i].maxs[0]) / 2,
			(ladders[i].mins[1] + ladders[i].maxs[1]) / 2, ladders[i].mins[2], ladders[i].maxs[2]);
	Collide_ReleaseSnapshot (s);
	Collide_Release (world);
	return failures != 0;
}

int main (int argc, char **argv)
{
	cworld_t	*world;
	csnapshot_t	*s;
	int			i, bad;

	if (argc > 1)
	{
		for (i=1, bad=0 ; i<argc ; i++)
			bad |= CheckFile (argv[i]);
		return bad;
	}

	files[COLLIDE_QUAKE2] = Quake2Room ();
	files[COLLIDE_QUAKE3] = Quake3Room ();
	for (i=0 ; i<3 ; i++)
	{
		world = LoadRoom (i);
		CheckMoves (world);
		CheckMasks (world);
		CheckLiquids (world);
		CheckMovers (world);
		CheckLadders (world);
		CheckHullZero (world, names[i], 20000);
		CheckMesh (world, names[i], 20000);
		s = Snapshot (world, 30, 20, 1);
		Collide_Release (world);
		CheckThreads (s, names[i], 4000);
		Collide_ReleaseSnapshot (s);
	}
	CheckMapChange (LoadRoom);
	CheckBrokenHulls ();
	CheckBroken (&files[COLLIDE_QUAKE2], names[COLLIDE_QUAKE2], 0, 3000);
	CheckBroken (&files[COLLIDE_QUAKE3], names[COLLIDE_QUAKE3], 1, 3000);
	free (files[COLLIDE_QUAKE2].data);
	free (files[COLLIDE_QUAKE3].data);
	if (failures)
		printf ("%d failures\n", failures);
	else
		puts ("collision: moves, masks, liquids, movers, triangles, threads, map changes and broken maps passed");
	return failures != 0;
}
