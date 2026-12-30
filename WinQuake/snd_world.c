/*
Copyright (C) 1996-1997 Id Software, Inc.
Copyright (C) 2026 the upQuake developers
Modified 2026-12-17 and 2026-12-20 for underwater sound filtering,
2026-12-30 for the walls of Quake III's maps.

This program is free software; you can redistribute it and/or
modify it under the terms of the GNU General Public License
as published by the Free Software Foundation; either version 2
of the License, or (at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.

See the GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program; if not, write to the Free Software
Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA  02111-1307, USA.

*/
// snd_world.c -- sound through the world: what the map does to a sound on
// its way to the listener.
//
// A sound moves with the thing that made it (snd_follow), as long as the
// thing is seen to go on: it stays where it was left once the thing is
// gone, or has jumped further than it could go in a frame.  A sound that
// belongs to its thing, as a rocket's motor does, goes with it whatever
// snd_follow says, and through a teleporter too.
//
// The walls between a sound and the listener muffle it (snd_occlusion).
// Each sound looks along the line to the listener through the world's own
// BSP every tenth of a second; where that's shut it looks round the edges,
// a doorway's width to either side of each end, since sound bends round
// them: two ways round let half of what the walls hold back through, one
// way a quarter, none nothing.  What's held back is the highs above 1200 Hz
// and 45% of the level.
//
// Liquids dull it (snd_underwater): with the listener in one, or the sound,
// only what's below 1000 Hz comes through water, 700 slime, 450 lava, and
// half the level is lost through the surface between them.
//
// The room rings (snd_reverb): the listener looks out along 26 directions,
// four times a second, for how far its walls are, how much of it opens on
// the sky, and what the walls are made of (by the textures' names, as the
// relief has them).  A room rings for about as long as its walls are far,
// the sky takes most of that away, metal rings bright and wood and earth
// soak up the highs; under a liquid it's close and dull whatever the room.
// Every sound sends some of itself to it: the farther, and the more it's
// muffled, the more of it comes from the room.  The reverb's delays hold
// still, as a delay that moved with the room would bend the pitch of what
// runs through it: every room's echoes come back alike, and its size is in
// how long and how much it rings.
//
// A sound's pitch shifts with the speed of what made it, and the
// listener's along the line between them (snd_doppler, which scales both
// speeds).  Only what moves fast is heard to shift, from 150 units a
// second (a monster's stepping walk stays its own) to all of it at 300.
// A sound can be started at a pitch of its own too, which this shifts.
//
// With any of these on, the sounds are mixed here, in floating point, and
// each static sound apart from the others of its kind, as each has walls
// of its own; with all of them off (and in classic Quake), id's mixer mixes
// them as it always did.

#include "quakedef.h"

extern sfx_t *cl_sfx_r_exp3;

cvar_t	snd_follow = {"snd_follow", "1", true};			// sounds move with what made them
cvar_t	snd_occlusion = {"snd_occlusion", "1", true};	// how much walls muffle (0 to 1)
cvar_t	snd_underwater = {"snd_underwater", "1", true};	// how much liquids dull (0 to 1)
cvar_t	snd_reverb = {"snd_reverb", "1", true};			// how much the room rings (0 to 2)
cvar_t	snd_doppler = {"snd_doppler", "1", true};		// how much speed shifts pitch (0 to 4)

// a metre is about 32 units, as the player stands 56 high
#define	SPEED_OF_SOUND	(343.0f * 32)
#define	LOWEST_PITCH	0.75f
#define	HIGHEST_PITCH	1.33f
#define	SLOWEST_SHIFT	150.0f		// speeds that shift a sound's pitch, from none to all
#define	FASTEST_SHIFT	300.0f

#define	OPEN_CUTOFF		20000.0f	// Hz: everything through
#define	OCCLUDED_CUTOFF	1200.0f		// what a wall lets through
#define	OCCLUDED_GAIN	0.55f
#define	SURFACE_GAIN	0.5f		// through a liquid's surface, from either side

#define	DETOUR			48			// how far round the end of a hidden line a way is looked for
#define	ROOM_REACH		4096		// how far the listener looks for walls
#define	FARTHEST_STEP	192			// a thing that moves further in a frame was put there
#define	TELEPORT		160			// the same, for the listener
#define	FASTEST_EAR		2000		// and a listener moving faster than this was put there

// seconds
#define	LOOK_INTERVAL	0.1			// each sound's look at the walls between
#define	ROOM_INTERVAL	0.25		// the listener's at the room
#define	VELOCITY_SPAN	0.2			// game time a sound's speed is measured over
#define	PITCH_EASE		0.05		// how long what's heard takes to move most of the way
#define	OCCLUSION_EASE	0.12
#define	ROOM_EASE		0.5
#define	EAR_EASE		0.08

typedef struct
{
	qboolean	shaped;			// shaped since it started
	qboolean	dry;			// the menu's or the console's, not the world's

	qboolean	follow;			// moving with its thing
	qboolean	always;			// whatever snd_follow says, and wherever it jumps
	qboolean	measured;		// its speed has been
	struct model_s	*model;		// which was this
	vec3_t		offset;			// from the thing's origin
	vec3_t		velfrom;		// where it was at veltime
	double		veltime;
	vec3_t		velocity;		// over the last VELOCITY_SPAN

	double		nextlook;
	float		occtarget, occlusion;	// how hidden: 0 to 1
	int			contents;		// where the sound is

	float		base;			// its own pitch, as started
	float		pitch;			// that, shifted by the speeds
	float		gain;			// what the walls and liquids leave of it
	float		cutoff;			// Hz
	float		send;			// to the room, of its own level

	float		frac;			// between samples, as its pitch steps it
	float		blastlp;		// low echoes of an underwater explosion
	float		lp1, lp2;		// the low pass's two stages
	qboolean	painted;		// paintl etc. are what it was last mixed at
	float		paintl, paintr, paints;
} chanfx_t;

static chanfx_t	chanfx[MAX_CHANNELS];

// the listener
static struct
{
	qboolean	has;			// in a map, with a place
	vec3_t		origin, velocity;
	double		cltime, realtime;
	int			contents;
	float		dt;				// real seconds since the last frame
	float		immersion;
} ear;

// the room, as the listener finds it
typedef struct
{
	float	distance;		// how far the walls are on average, leaving out the sky
	float	open;			// the share of directions reaching the sky or nothing
	float	hard;			// what the walls are mostly: 0 wood and earth, 1 metal
} room_t;

// how the room rings
typedef struct
{
	float	wet;			// how much of each sound is sent to it
	float	decay;			// seconds to fall 60 dB
	float	gainhf;			// the highs it lets in
	float	decayhf;		// how long the highs ring, against the rest
	float	reflections;	// the first echoes off the walls
} ring_t;

static room_t	room;
static ring_t	ring, roomring;
static qboolean	hasroom;
static int		roomcontents;
static double	nextroom;

static float	mixl[PAINTBUFFER_SIZE], mixr[PAINTBUFFER_SIZE], mixsend[PAINTBUFFER_SIZE];

/*
===============================================================================

THE WORLD

===============================================================================
*/

static float Ease (float dt, float seconds)
{
	if (dt <= 0)
		return 0;
	return 1 - exp (-dt / seconds);
}

static float Clamp (float v, float lo, float hi)
{
	return v < lo ? lo : v > hi ? hi : v;
}

static float Lerp (float a, float b, float t)
{
	return a + (b - a) * t;
}

// filters are heard by octaves, so they're moved in them
static float LerpCutoff (float a, float b, float t)
{
	return exp (Lerp (log (a), log (b), t));
}

static int PointContents (model_t *world, vec3_t p)
{
	int		c;

	if (!world)
		return CONTENTS_EMPTY;
	c = Mod_PointInLeaf (p, world)->contents;
	if (c <= CONTENTS_CURRENT_0 && c >= CONTENTS_CURRENT_DOWN)
		c = CONTENTS_WATER;
	return c;
}

// Impact coordinates can round into a wall. Probe the listener's side
// of that wall, stopping at the first non-solid leaf. Keep the actual
// source in place for distance, panning and occlusion.
static int SourceContents (model_t *world, vec3_t eye, vec3_t source)
{
	int contents = PointContents (world, source);
	vec3_t toward, probe;
	float distance;
	int step;

	if (contents != CONTENTS_SOLID)
		return contents;
	VectorSubtract (eye, source, toward);
	distance = VectorNormalize (toward);
	for (step = 1; step <= 4 && step <= distance; step++)
	{
		VectorMA (source, step, toward, probe);
		contents = PointContents (world, probe);
		if (contents != CONTENTS_SOLID)
			break;
	}
	return contents;
}

// the highest frequency through a liquid: air lets all through
static float LiquidCutoff (int contents)
{
	switch (contents)
	{
	case CONTENTS_WATER:	return 1000;
	case CONTENTS_SLIME:	return 700;
	case CONTENTS_LAVA:		return 450;
	}
	return OPEN_CUTOFF;
}

/*
=================
RayHit

The first solid or sky along a line through the world's BSP: its contents
(0 for none), where, and the node whose plane that's on (NULL if the line
starts in it).
=================
*/
static int RayHit (mnode_t *node, vec3_t start, vec3_t end, mnode_t *crossed, vec3_t hit, mnode_t **hitnode)
{
	mplane_t	*plane;
	float		front, back, frac;
	vec3_t		mid;
	int			side, r;

	if (node->contents < 0)
	{
		if (node->contents != CONTENTS_SOLID && node->contents != CONTENTS_SKY)
			return 0;
		VectorCopy (start, hit);
		*hitnode = crossed;
		return node->contents;
	}

	plane = node->plane;
	if (plane->type < 3)
	{
		front = start[plane->type] - plane->dist;
		back = end[plane->type] - plane->dist;
	}
	else
	{
		front = DotProduct (start, plane->normal) - plane->dist;
		back = DotProduct (end, plane->normal) - plane->dist;
	}
	side = front < 0;
	if ((back < 0) == side)
		return RayHit (node->children[side], start, end, crossed, hit, hitnode);

	frac = front / (front - back);
	mid[0] = start[0] + (end[0] - start[0]) * frac;
	mid[1] = start[1] + (end[1] - start[1]) * frac;
	mid[2] = start[2] + (end[2] - start[2]) * frac;
	r = RayHit (node->children[side], start, mid, crossed, hit, hitnode);
	if (r)
		return r;
	return RayHit (node->children[!side], mid, end, node, hit, hitnode);
}

static qboolean LineOpen (model_t *world, vec3_t a, vec3_t b)
{
	vec3_t	hit;
	mnode_t	*node;
	trace_t	trace;

	if (world->brushes && Collide_Format (world->brushes) == COLLIDE_QUAKE3)
	{	// much of what's in its way isn't in the nodes
		memset (&trace, 0, sizeof(trace));
		trace.fraction = 1;
		CL_TraceWorld (a, b, &trace);
		return trace.fraction == 1 && !trace.startsolid;
	}
	return !RayHit (world->nodes, a, b, NULL, hit, &node);
}

// the world's face at a point on a node's plane
static msurface_t *SurfaceAt (mnode_t *node, vec3_t p)
{
	msurface_t	*surf;
	mtexinfo_t	*tex;
	float		s, t;
	int			i;

	if (!node)
		return NULL;
	surf = cl.worldmodel->surfaces + node->firstsurface;
	for (i=0 ; i<node->numsurfaces ; i++, surf++)
	{
		tex = surf->texinfo;
		s = DotProduct (p, tex->vecs[0]) + tex->vecs[0][3] - surf->texturemins[0];
		t = DotProduct (p, tex->vecs[1]) + tex->vecs[1][3] - surf->texturemins[1];
		if (s >= -1 && t >= -1 && s <= surf->extents[0] + 1 && t <= surf->extents[1] + 1)
			return surf;
	}
	return NULL;
}

// how bright a wall rings: 1 metal, down to wood
static float Hardness (msurface_t *surf)
{
	char	*name;

	if (!surf || !surf->texinfo->texture)
		return 0.6f;
	name = surf->texinfo->texture->name;
	if (!Q_strncasecmp (name, "ground", 6) || !Q_strncasecmp (name, "grass", 5) || !Q_strncasecmp (name, "dirt", 4))
		return 0.2f;
	switch (COM_TextureFamily (name))
	{
	case FAMILY_METAL:	return 1;
	case FAMILY_WOOD:	return 0.1f;
	default:			return 0.6f;
	}
}

static void MeasureRoom (vec3_t eye, room_t *out)
{
	int		x, y, z, c, walls, open, directions, kind;
	qboolean	brushes = cl.worldmodel->brushes && Collide_Format (cl.worldmodel->brushes) == COLLIDE_QUAKE3;
	trace_t	trace;
	float	distance, hard;
	vec3_t	dir, end, hit, d;
	mnode_t	*node;
	msurface_t	*surf;

	walls = open = directions = 0;
	distance = hard = 0;
	for (x=-1 ; x<=1 ; x++)
		for (y=-1 ; y<=1 ; y++)
			for (z=-1 ; z<=1 ; z++)
			{
				if (!x && !y && !z)
					continue;
				directions++;
				dir[0] = x; dir[1] = y; dir[2] = z;
				VectorNormalize (dir);
				VectorMA (eye, ROOM_REACH, dir, end);
				node = NULL;
				kind = 0;
				if (brushes)
				{
					memset (&trace, 0, sizeof(trace));
					trace.fraction = 1;
					CL_TraceWorld (eye, end, &trace);
					c = trace.fraction < 1 && !trace.startsolid ? CONTENTS_SOLID : 0;
					VectorCopy (trace.endpos, hit);
					kind = c ? CL_WallKind (eye, end) : 0;
				}
				else
					c = RayHit (cl.worldmodel->nodes, eye, end, NULL, hit, &node);
				surf = c ? SurfaceAt (node, hit) : NULL;
				// id's compiler made the sky solid: it's known by its faces
				if (!c || c == CONTENTS_SKY || (surf && (surf->flags & SURF_DRAWSKY)) || kind == WALL_SKY)
				{
					open++;
					continue;
				}
				walls++;
				VectorSubtract (hit, eye, d);
				distance += Length (d);
				hard += kind == WALL_METAL ? 1 : Hardness (surf);
			}
	out->open = (float)open / directions;
	out->distance = walls ? distance / walls : ROOM_REACH;
	out->hard = walls ? hard / walls : 0.5f;
}

static void RingFor (room_t *r, int contents, ring_t *out)
{
	float	enclosed;

	if (LiquidCutoff (contents) < OPEN_CUTOFF)
	{	// under a liquid it's close and dull, whatever the room above it is like
		out->wet = 0.45f;
		out->decay = 0.9f;
		out->gainhf = 0.2f;
		out->decayhf = 0.3f;
		out->reflections = 0.6f;
		return;
	}
	enclosed = 1 - r->open;
	// a room rings for about as long as its walls are far, and an open sky takes most of that away
	out->decay = Clamp (0.3f + r->distance / 400, 0.3f, 3.5f) * Lerp (0.4f, 1, enclosed);
	out->wet = 0.35f * Lerp (0.25f, 1, enclosed);
	// metal rings bright, and wood and earth soak up the highs
	out->gainhf = Lerp (0.5f, 0.95f, r->hard);
	out->decayhf = Lerp (0.5f, 1.1f, r->hard);
	out->reflections = Lerp (0.1f, 0.6f, enclosed);
}

static void LerpRing (ring_t *r, ring_t *to, float t)
{
	r->wet = Lerp (r->wet, to->wet, t);
	r->decay = Lerp (r->decay, to->decay, t);
	r->gainhf = Lerp (r->gainhf, to->gainhf, t);
	r->decayhf = Lerp (r->decayhf, to->decayhf, t);
	r->reflections = Lerp (r->reflections, to->reflections, t);
}

/*
=================
Occlusion

How much of a sound the walls hold back, from nothing to all of it.  A
sound can start on a wall, as an explosion does, so its line ends just
short of it.
=================
*/
static float Occlusion (model_t *world, vec3_t eye, vec3_t source)
{
	vec3_t	line, along, nearer, side, up, past, *end, *ends[2];
	float	length;
	int		i, j, ways;

	VectorSubtract (source, eye, line);
	length = Length (line);
	if (length < 8)
		return 0;
	VectorScale (line, 1 / length, along);
	VectorMA (source, -4, along, nearer);
	if (LineOpen (world, eye, nearer))
		return 0;

	PerpendicularVector (side, along);
	CrossProduct (along, side, up);
	ends[0] = (vec3_t *)eye;
	ends[1] = &nearer;
	ways = 0;
	for (i=0 ; i<2 ; i++)
	{
		end = ends[i];
		for (j=0 ; j<4 ; j++)
		{
			VectorMA (*end, (j & 1) ? -DETOUR : DETOUR, (j & 2) ? up : side, past);
			ways += LineOpen (world, eye, past) && LineOpen (world, past, nearer);
		}
	}
	// one way round the edge of a wall lets a little through, and two as much as bends round
	return ways >= 2 ? 0.5f : ways == 1 ? 0.75f : 1;
}

/*
=================
S_World_Reach

How much of a sound made at source reaches an ear at eye, by these rules
at their fullest: what the walls between hold back, and a liquid's
surface between them.  *walls is how hidden the line is, as Occlusion
has it.  The server's bots hear by this, so what a player hears and what
a bot hears go through the same walls, whatever the player's own sound
settings are.
=================
*/
float S_World_Reach (model_t *world, vec3_t eye, vec3_t source, float *walls)
{
	float	gain;

	*walls = 0;
	if (!world)
		return 1;
	*walls = Occlusion (world, eye, source);
	gain = Lerp (1, OCCLUDED_GAIN, *walls);
	if ((LiquidCutoff (PointContents (world, eye)) < OPEN_CUTOFF) != (LiquidCutoff (SourceContents (world, eye, source)) < OPEN_CUTOFF))
		gain *= SURFACE_GAIN;
	return gain;
}

/*
=================
DopplerPitch

The pitch a sound is heard at, for a thing and a listener moving so.  Only
what moves fast shifts: a listener's own speed alone would give each of a
map's torches its own pitch, and those of one sound would beat against
each other as the listener went by.
=================
*/
static float DopplerPitch (vec3_t source, vec3_t velocity, float scale)
{
	vec3_t	toward;
	float	weight, closing, leaving, pitch;

	weight = Clamp ((Length (velocity) - SLOWEST_SHIFT) / (FASTEST_SHIFT - SLOWEST_SHIFT), 0, 1);
	if (weight <= 0 || scale <= 0)
		return 1;
	VectorSubtract (source, ear.origin, toward);
	if (VectorNormalize (toward) == 0)
		return 1;
	// how fast the listener closes on it, and how fast it draws away
	closing = Clamp (DotProduct (ear.velocity, toward) * scale, -0.5f * SPEED_OF_SOUND, 0.5f * SPEED_OF_SOUND);
	leaving = Clamp (DotProduct (velocity, toward) * scale, -0.5f * SPEED_OF_SOUND, 0.5f * SPEED_OF_SOUND);
	pitch = Clamp ((SPEED_OF_SOUND + closing) / (SPEED_OF_SOUND + leaving), LOWEST_PITCH, HIGHEST_PITCH);
	return 1 + (pitch - 1) * weight;
}

static qboolean Enhanced (void)
{
	return ENHANCED (snd_occlusion) || ENHANCED (snd_underwater) || ENHANCED (snd_reverb) || ENHANCED (snd_doppler);
}

qboolean S_World_Mixing (void)
{
	return Enhanced () && shm;
}

qboolean S_World_Separate (void)
{
	return S_World_Mixing ();
}

static void ResetFx (chanfx_t *fx)
{
	memset (fx, 0, sizeof(*fx));
	fx->base = 1;
	fx->pitch = 1;
	fx->gain = 1;
	fx->cutoff = OPEN_CUTOFF;
	fx->contents = CONTENTS_EMPTY;
}

/*
=================
S_World_Start
=================
*/
void S_World_Start (channel_t *ch, qboolean dry, qboolean placed, float pitch, qboolean always)
{
	chanfx_t	*fx = &chanfx[ch - channels];
	entity_t	*ent;
	int			i = ch - channels;

	ResetFx (fx);
	fx->dry = dry;
	fx->base = pitch > 0 ? pitch : 1;
	VectorCopy (ch->origin, fx->velfrom);
	fx->veltime = cl.time;

	// a thing's sound goes with it, from where it was sent from
	if (dry || placed || (!always && !ENHANCED (snd_follow)) || i < NUM_AMBIENTS || i >= NUM_AMBIENTS + MAX_DYNAMIC_CHANNELS)
		return;
	if (ch->entnum <= 0 || ch->entnum >= MAX_EDICTS || ch->entnum == CL_ViewBody ())
		return;
	ent = &cl_entities[ch->entnum];
	if (ent->msgtime != cl.mtime[0] || !ent->model)
		return;
	fx->follow = true;
	fx->always = always;
	fx->model = ent->model;
	VectorSubtract (ch->origin, ent->msg_origins[0], fx->offset);
}

void S_World_Clear (void)
{
	int		i;

	for (i=0 ; i<MAX_CHANNELS ; i++)
		ResetFx (&chanfx[i]);
	hasroom = false;
}

/*
=================
Follow

Moves a sound with its thing, until the thing's gone, become another, or
jumped further than it can go in a frame (respawned or teleported): then
the sound stays where it was, unless it's one that always goes with its
thing, which jumps with it.  Its speed is measured over a fifth of a
second of game time, long enough for a monster's steps to even out; one
that always goes with its thing (a rocket's motor, which has no steps) is
measured first after a twentieth, so its pitch shifts from the start.
=================
*/
static void Follow (channel_t *ch, chanfx_t *fx)
{
	entity_t	*ent;
	vec3_t		to, d;
	float		dt, span;

	if (fx->follow)
	{
		ent = &cl_entities[ch->entnum];
		if ((!fx->always && !ENHANCED (snd_follow)) || ent->msgtime != cl.mtime[0] || ent->model != fx->model)
			fx->follow = false;
		else
		{
			VectorAdd (ent->origin, fx->offset, to);
			VectorSubtract (to, ch->origin, d);
			if (Length (d) <= FARTHEST_STEP)
			{
				VectorCopy (to, ch->origin);
			}
			else if (!fx->always)
				fx->follow = false;
			else
			{	// through a teleporter: its speed is measured again from there
				VectorCopy (to, ch->origin);
				VectorCopy (to, fx->velfrom);
				fx->veltime = cl.time;
			}
		}
	}

	dt = cl.time - fx->veltime;
	span = fx->always && !fx->measured ? VELOCITY_SPAN / 4 : VELOCITY_SPAN;
	if (!fx->follow || dt < 0 || dt > 1)
	{
		VectorCopy (vec3_origin, fx->velocity);
		VectorCopy (ch->origin, fx->velfrom);
		fx->veltime = cl.time;
	}
	else if (dt >= span)
	{
		VectorSubtract (ch->origin, fx->velfrom, d);
		VectorScale (d, 1 / dt, fx->velocity);
		VectorCopy (ch->origin, fx->velfrom);
		fx->veltime = cl.time;
		fx->measured = true;
	}
}

/*
=================
S_World_Frame

The listener's place, speed and room, and every thing's sound moved with
it.  Once a frame, before the channels are spatialized.
=================
*/
void S_World_Frame (void)
{
	static double	lastreal;
	vec3_t	d;
	float	gdt;
	int		i, eyecontents;
	qboolean	under, dived;

	ear.dt = Clamp (realtime - lastreal, 0, 0.25f);
	lastreal = realtime;

	if (!cl.worldmodel || cls.signon != SIGNONS)
	{
		ear.has = false;
		hasroom = false;
		ear.contents = CONTENTS_EMPTY;
		return;
	}

	// the listener's speed, as the view goes, but not when it's put somewhere
	VectorSubtract (listener_origin, ear.origin, d);
	gdt = cl.time - ear.cltime;
	if (!ear.has || Length (d) > TELEPORT || gdt < 0 || gdt > 1 || Length (d) > FASTEST_EAR * gdt)
	{
		VectorCopy (vec3_origin, ear.velocity);
	}
	else if (gdt > 0)
	{
		VectorScale (d, 1 / gdt, d);
		VectorSubtract (d, ear.velocity, d);
		VectorMA (ear.velocity, Ease (gdt, EAR_EASE), d, ear.velocity);
	}
	VectorCopy (listener_origin, ear.origin);
	ear.cltime = cl.time;
	ear.contents = PointContents (cl.worldmodel, ear.origin);
	// Probe once per listener update, shared by all voices. Solid overhead
	// counts as submerged too, so a bridge doesn't open up the filter.
	if (ear.contents == CONTENTS_WATER && ENHANCED (snd_underwater))
	{
		float depth = 0;
		VectorCopy (ear.origin, d);
		for (i=0 ; i<4 ; i++)
		{
			d[2] = ear.origin[2] + (8 << i);
			if (PointContents (cl.worldmodel, d) == CONTENTS_EMPTY)
				break;
			depth += 0.25f;
		}
		ear.immersion = Lerp (ear.immersion, depth, Ease (ear.dt, 0.12f));
	}
	else
		ear.immersion = 0;
	ear.has = true;

	for (i=NUM_AMBIENTS ; i<NUM_AMBIENTS + MAX_DYNAMIC_CHANNELS ; i++)
		if (channels[i].sfx)
			Follow (&channels[i], &chanfx[i]);

	// the room, a few times a second; going under is sudden, so that's at once
	if (!ENHANCED (snd_reverb))
	{
		hasroom = false;
		return;
	}
	eyecontents = ear.contents;
	if (eyecontents == CONTENTS_SOLID)
		return;		// in a wall: the room it was in
	under = LiquidCutoff (eyecontents) < OPEN_CUTOFF;
	dived = hasroom && under != (LiquidCutoff (roomcontents) < OPEN_CUTOFF);
	if (!hasroom || dived || realtime >= nextroom || realtime + ROOM_INTERVAL * 2 < nextroom)
	{
		nextroom = realtime + ROOM_INTERVAL;
		roomcontents = eyecontents;
		if (!under)
			MeasureRoom (ear.origin, &room);
		RingFor (&room, eyecontents, &roomring);
	}
	if (!hasroom || dived)
		ring = roomring;
	else
		LerpRing (&ring, &roomring, Ease (ear.dt, ROOM_EASE));
	hasroom = true;
}

/*
=================
S_World_Shape

What the walls, liquids and the room do to a channel, and its pitch.  After
its SND_Spatialize, which leaves how loud it is and where.
=================
*/
void S_World_Shape (channel_t *ch)
{
	int			i = ch - channels;
	chanfx_t	*fx = &chanfx[i];
	qboolean	ambient, local, first;
	float		reach, distance, far, eyecut, srccut, liquid, liquidgain, walls, pitch, under;
	vec3_t		d;

	ambient = i < NUM_AMBIENTS;
	local = ambient || fx->dry || ch->entnum == CL_ViewBody ();
	if (!S_World_Mixing () || !ear.has || fx->dry)
	{
		fx->shaped = false;
		fx->pitch = 1;
		fx->gain = 1;
		fx->cutoff = OPEN_CUTOFF;
		fx->send = 0;
		return;
	}
	first = !fx->shaped;

	VectorSubtract (ch->origin, ear.origin, d);
	distance = Length (d);
	// Quake's sounds fall silent this far away, and one with no attenuation is heard everywhere
	reach = ch->dist_mult > 0 ? 1 / ch->dist_mult : 0;

	if (first || realtime >= fx->nextlook)
	{
		// each sound's looks are spread so they don't come together
		fx->nextlook = realtime + LOOK_INTERVAL * (0.8 + 0.4 * ((i * 37) % 11) / 10.0);
		if (local)
		{
			fx->contents = ear.contents;
			fx->occtarget = 0;
		}
		else if (reach <= 0 || distance < reach)
		{
			fx->contents = SourceContents (cl.worldmodel, ear.origin, ch->origin);
			if (ENHANCED (snd_occlusion) && ear.contents != CONTENTS_SOLID)
				fx->occtarget = Occlusion (cl.worldmodel, ear.origin, ch->origin);
			else
				fx->occtarget = 0;
		}
	}

	pitch = fx->base;
	if (!local && fx->follow)
		pitch *= DopplerPitch (ch->origin, fx->velocity, Clamp (ENHANCED (snd_doppler), 0, 4));
	if (first)
	{
		fx->pitch = pitch;
		fx->occlusion = fx->occtarget;
	}
	else
	{
		fx->pitch = Lerp (fx->pitch, pitch, Ease (ear.dt, PITCH_EASE));
		fx->occlusion = Lerp (fx->occlusion, fx->occtarget, Ease (ear.dt, OCCLUSION_EASE));
	}

	// under a liquid everything's dull, and what comes through its surface from either side is quieter too
	eyecut = LiquidCutoff (ear.contents);
	srccut = LiquidCutoff (fx->contents);
	liquid = OPEN_CUTOFF;
	liquidgain = 1;
	if (eyecut < OPEN_CUTOFF || srccut < OPEN_CUTOFF)
	{
		under = Clamp (ENHANCED (snd_underwater), 0, 1);
		liquid = eyecut < srccut ? eyecut : srccut;
		if (ear.contents == CONTENTS_WATER && liquid == eyecut)
			liquid *= Lerp (1.5f, 0.78f, ear.immersion);
		if ((eyecut < OPEN_CUTOFF) != (srccut < OPEN_CUTOFF))
			liquidgain = SURFACE_GAIN;
		liquid = LerpCutoff (OPEN_CUTOFF, liquid, under);
		liquidgain = Lerp (1, liquidgain, under);
	}
	walls = fx->occlusion * Clamp (ENHANCED (snd_occlusion), 0, 1);
	fx->cutoff = LerpCutoff (OPEN_CUTOFF, OCCLUDED_CUTOFF, walls);
	if (liquid < fx->cutoff)
		fx->cutoff = liquid;
	fx->gain = liquidgain * Lerp (1, OCCLUDED_GAIN, walls);

	// farther sounds come more from the room than from themselves, as do those through a wall
	if (ambient || !hasroom)
		fx->send = 0;
	else
	{
		far = reach > 0 ? Clamp (distance / reach, 0, 1) : 0.5f;
		fx->send = ring.wet * Clamp (ENHANCED (snd_reverb), 0, 2) * (local ? 0.6f : Lerp (0.6f, 1, far)) * (1 + 0.5f * walls);
		if (fx->send > 1)
			fx->send = 1;
	}
	fx->shaped = true;
}

/*
===============================================================================

THE ROOM'S REVERB

Eight combs feeding four allpasses for each ear, the right's a little
longer than the left's so the two don't match, after the first echoes off
the walls.  Each comb's feedback is set so all fall 60 dB in the room's
decay time, and a low pass in each loop lets the highs die sooner.

===============================================================================
*/

#define	COMBS			8
#define	ALLPASSES		4
#define	SPREAD			23				// the right's longer, at 44.1 kHz
#define	LATE_DELAY		0.02f			// seconds before the late reverb
#define	COMB_GAIN		0.054f			// the late reverb's level: as much energy as went in, at a 1.5 s decay
#define	ECHOES			4

static const int	combtuning[COMBS] = {1116, 1188, 1277, 1356, 1422, 1491, 1557, 1617};		// at 44.1 kHz
static const int	allpasstuning[ALLPASSES] = {556, 441, 341, 225};
// the first echoes: seconds and level, left and right apart
static const float	echotime[2][ECHOES] = {{0.0043f, 0.0107f, 0.0179f, 0.0251f}, {0.0061f, 0.0133f, 0.0215f, 0.0289f}};
static const float	echogain[2][ECHOES] = {{0.84f, 0.52f, 0.38f, 0.29f}, {0.77f, 0.46f, 0.33f, 0.24f}};

typedef struct
{
	float	*buf;
	int		size, idx;
	float	store;			// the loop's low pass
} comb_t;

typedef struct
{
	float	*buf;
	int		size, idx;
} allpass_t;

static struct
{
	int			speed;			// what they're sized for
	comb_t		comb[2][COMBS];
	allpass_t	allpass[2][ALLPASSES];
	float		*pre;			// the input's last moments
	int			presize, preidx;
	int			echo[2][ECHOES];	// samples back
	int			late;
	float		inlp;			// the input's high cut
	qboolean	clear;			// holds no sound
} rv;

static void Reverb_Alloc (int speed)
{
	int		e, i, size;
	float	scale = speed / 44100.0f;

	for (e=0 ; e<2 ; e++)
	{
		for (i=0 ; i<COMBS ; i++)
		{
			free (rv.comb[e][i].buf);
			size = (combtuning[i] + e * SPREAD) * scale;
			rv.comb[e][i].size = size < 1 ? 1 : size;
			rv.comb[e][i].buf = calloc (rv.comb[e][i].size, sizeof(float));
		}
		for (i=0 ; i<ALLPASSES ; i++)
		{
			free (rv.allpass[e][i].buf);
			size = (allpasstuning[i] + e * SPREAD) * scale;
			rv.allpass[e][i].size = size < 1 ? 1 : size;
			rv.allpass[e][i].buf = calloc (rv.allpass[e][i].size, sizeof(float));
		}
		for (i=0 ; i<ECHOES ; i++)
			rv.echo[e][i] = echotime[e][i] * speed;
	}
	rv.late = LATE_DELAY * speed;
	free (rv.pre);
	rv.presize = speed / 16;		// more than the furthest echo or the late delay
	rv.pre = calloc (rv.presize, sizeof(float));
	rv.preidx = 0;
	rv.speed = speed;
	rv.clear = true;
}

static void Reverb_Clear (void)
{
	int		e, i;

	if (rv.clear || !rv.speed)
		return;
	for (e=0 ; e<2 ; e++)
	{
		for (i=0 ; i<COMBS ; i++)
		{
			memset (rv.comb[e][i].buf, 0, rv.comb[e][i].size * sizeof(float));
			rv.comb[e][i].store = 0;
		}
		for (i=0 ; i<ALLPASSES ; i++)
			memset (rv.allpass[e][i].buf, 0, rv.allpass[e][i].size * sizeof(float));
	}
	memset (rv.pre, 0, rv.presize * sizeof(float));
	rv.inlp = 0;
	rv.clear = true;
}

static void Reverb_Paint (int count)
{
	float		fb[2][COMBS], damp, hf, x, late, out, y, b, echoes, gain;
	comb_t		*c;
	allpass_t	*a;
	int			i, e, k, p;

	if (!ENHANCED (snd_reverb) || !hasroom)
	{
		Reverb_Clear ();
		return;
	}
	if (rv.speed != shm->speed)
		Reverb_Alloc (shm->speed);
	rv.clear = false;

	for (e=0 ; e<2 ; e++)
		for (k=0 ; k<COMBS ; k++)
			fb[e][k] = pow (10, -3 * rv.comb[e][k].size / (ring.decay * rv.speed));
	damp = Clamp (0.75f - 0.55f * ring.decayhf, 0.05f, 0.7f);
	hf = 1 - exp (-2 * M_PI * (500 + 19500 * ring.gainhf * ring.gainhf) / rv.speed);

	for (i=0 ; i<count ; i++)
	{
		// a whisper under hearing keeps the loops out of denormals
		x = mixsend[i] + 1e-18f;
		rv.inlp += hf * (x - rv.inlp);
		rv.pre[rv.preidx] = rv.inlp;
		p = rv.preidx - rv.late;
		late = rv.pre[p < 0 ? p + rv.presize : p] * COMB_GAIN;

		for (e=0 ; e<2 ; e++)
		{
			echoes = 0;
			for (k=0 ; k<ECHOES ; k++)
			{
				p = rv.preidx - rv.echo[e][k];
				echoes += rv.pre[p < 0 ? p + rv.presize : p] * echogain[e][k];
			}

			out = 0;
			for (k=0, c=rv.comb[e] ; k<COMBS ; k++, c++)
			{
				y = c->buf[c->idx];
				c->store = y + (c->store - y) * damp;
				c->buf[c->idx] = late + c->store * fb[e][k];
				if (++c->idx >= c->size)
					c->idx = 0;
				out += y;
			}
			for (k=0, a=rv.allpass[e] ; k<ALLPASSES ; k++, a++)
			{
				b = a->buf[a->idx];
				a->buf[a->idx] = out + b * 0.5f;
				out = b - out;
				if (++a->idx >= a->size)
					a->idx = 0;
			}

			gain = echoes * ring.reflections + out;
			if (e)
				mixr[i] += gain;
			else
				mixl[i] += gain;
		}
		if (++rv.preidx >= rv.presize)
			rv.preidx = 0;
	}
}

/*
===============================================================================

THE MIXER

Each sound is stepped through at its pitch, read between its samples where
that lands between them, low-passed, and mixed into each ear and the room
at the levels id's mixer would have it at, times what the world leaves of
it.  Levels move across each paint from where the last one left them.

===============================================================================
*/

static float Sample (sfxcache_t *sc, int pos)
{
	if (sc->width == 1)
		return ((signed char *)sc->data)[pos] * 256.0f;
	return ((short *)sc->data)[pos];
}

// where the channel's sound ends, in paintedtime, for SND_PickChannel and id's mixer
static void SetEnd (channel_t *ch, chanfx_t *fx, sfxcache_t *sc, int now)
{
	float	left = (sc->length - ch->pos - fx->frac) / fx->pitch;

	ch->end = now + (left > 0 ? (int)ceil (left) : 0);
}

// a channel too far to hear: its sound goes on without it
static void Advance (channel_t *ch, chanfx_t *fx, sfxcache_t *sc, int count)
{
	double	at = ch->pos + fx->frac + count * (double)fx->pitch;
	int		span;

	if (at >= sc->length)
	{
		if (sc->loopstart < 0)
		{
			ch->sfx = NULL;
			return;
		}
		span = sc->length - sc->loopstart;
		at = sc->loopstart + (span > 0 ? fmod (at - sc->loopstart, span) : 0);
	}
	ch->pos = (int)at;
	fx->frac = at - ch->pos;
	fx->painted = false;
	SetEnd (ch, fx, sc, paintedtime + count);
}

static void PaintChannel (channel_t *ch, chanfx_t *fx, sfxcache_t *sc, int count)
{
	int		i, n, pos, length, loop, lv, rv;
	float	gl, gr, gs, gl0, gr0, gs0, dl, dr, ds, x, next, a, frac, step, lp1, lp2, inv;
	qboolean	bypass, stopped;
	float echo = 0, low = 0;
	int early = 0, late = 0;

	// Two low, diminishing returns of the original blast, feeding the
	// room reverb with the same distance, occlusion and stereo pan.
	if (ch->sfx == cl_sfx_r_exp3 && fx->contents == CONTENTS_WATER && ear.contents == CONTENTS_WATER)
	{
		echo = Clamp (ENHANCED (snd_reverb), 0, 1) * Clamp (ENHANCED (snd_underwater), 0, 1);
		early = (int)(0.105f * shm->speed);
		late = (int)(0.215f * shm->speed);
		low = 1 - expf (-2 * M_PI * 260 / shm->speed);
	}

	lv = ch->leftvol;
	rv = ch->rightvol;
	if (sc->width == 1)
	{	// as loud as id's mixer has eight-bit sounds: no louder to one side
		if (lv > 255)
			lv = 255;
		if (rv > 255)
			rv = 255;
	}
	gl = lv * fx->gain / 256;
	gr = rv * fx->gain / 256;
	gs = (lv + rv) * 0.5f * fx->gain * fx->send / 256;
	if (fx->painted)
	{
		gl0 = fx->paintl;
		gr0 = fx->paintr;
		gs0 = fx->paints;
	}
	else
	{
		gl0 = gl;
		gr0 = gr;
		gs0 = gs;
	}
	inv = 1.0f / count;
	dl = (gl - gl0) * inv;
	dr = (gr - gr0) * inv;
	ds = (gs - gs0) * inv;

	bypass = fx->cutoff >= OPEN_CUTOFF * 0.95f;
	a = 1 - exp (-2 * M_PI * fx->cutoff / shm->speed);
	lp1 = fx->lp1;
	lp2 = fx->lp2;

	pos = ch->pos;
	frac = fx->frac;
	step = fx->pitch;
	length = sc->length;
	loop = sc->loopstart;
	stopped = false;
	for (i=0 ; i<count ; i++)
	{
		if (pos >= length)
		{
			if (loop < 0)
			{
				stopped = true;
				break;
			}
			pos = loop + (pos - length);
			if (pos >= length)
				pos = loop;
		}
		x = Sample (sc, pos);
		if (frac > 0)
		{
			next = pos + 1 < length ? Sample (sc, pos + 1) : loop >= 0 ? Sample (sc, loop) : 0;
			x += (next - x) * frac;
		}
		if (echo > 0 && pos >= early)
		{
			float back = 0.30f * Sample (sc, pos - early);
			if (pos >= late)
				back += 0.15f * Sample (sc, pos - late);
			fx->blastlp += low * (back - fx->blastlp);
			x += echo * fx->blastlp;
		}
		if (bypass)
			lp1 = lp2 = x;
		else
		{
			lp1 += a * (x - lp1);
			lp2 += a * (lp1 - lp2);
			x = lp2;
		}
		gl0 += dl;
		gr0 += dr;
		gs0 += ds;
		mixl[i] += x * gl0;
		mixr[i] += x * gr0;
		mixsend[i] += x * gs0;

		frac += step;
		n = (int)frac;
		pos += n;
		frac -= n;
	}

	if (fabs (lp1) < 1e-10f)
		lp1 = 0;
	if (fabs (lp2) < 1e-10f)
		lp2 = 0;
	fx->lp1 = lp1;
	fx->lp2 = lp2;
	fx->paintl = gl;
	fx->paintr = gr;
	fx->paints = gs;
	fx->painted = true;
	ch->pos = pos;
	fx->frac = frac;
	if (stopped)
	{
		ch->sfx = NULL;
		return;
	}
	SetEnd (ch, fx, sc, paintedtime + count);
}

/*
=================
S_World_Paint

Fills paintbuffer with count samples from paintedtime, in id's mixer's
scale.
=================
*/
void S_World_Paint (int count)
{
	int			i;
	channel_t	*ch;
	chanfx_t	*fx;
	sfxcache_t	*sc;
	float		v;

	memset (mixl, 0, count * sizeof(float));
	memset (mixr, 0, count * sizeof(float));
	memset (mixsend, 0, count * sizeof(float));

	for (i=0, ch=channels, fx=chanfx ; i<total_channels ; i++, ch++, fx++)
	{
		if (!ch->sfx)
			continue;
		sc = S_LoadSound (ch->sfx);
		if (!sc)
			continue;
		if (!ch->leftvol && !ch->rightvol)
			Advance (ch, fx, sc, count);
		else
			PaintChannel (ch, fx, sc, count);
	}

	Reverb_Paint (count);

	for (i=0 ; i<count ; i++)
	{
		v = Clamp (mixl[i], -1e9f, 1e9f);
		paintbuffer[i].left = (int)v;
		v = Clamp (mixr[i], -1e9f, 1e9f);
		paintbuffer[i].right = (int)v;
	}
}

/*
===============================================================================

snd_worldinfo

===============================================================================
*/

static void S_World_Info_f (void)
{
	int			i, voices, statics, playing;
	channel_t	*ch;
	chanfx_t	*fx;

	voices = statics = 0;
	for (i=NUM_AMBIENTS ; i<total_channels ; i++)
		if (channels[i].sfx)
		{
			if (i < NUM_AMBIENTS + MAX_DYNAMIC_CHANNELS)
				voices++;
			else
				statics++;
		}
	Con_Printf ("voices: %i of %i playing, %i static sounds\n", voices, S_Voices (), statics);
	if (!S_World_Mixing ())
	{
		Con_Printf ("mixed by id's mixer: sound through the world is off\n");
		return;
	}
	if (!ear.has)
	{
		Con_Printf ("not in a map\n");
		return;
	}
	Con_Printf ("listener: at %.0f %.0f %.0f, contents %i, moving %.0f\n", ear.origin[0], ear.origin[1], ear.origin[2], ear.contents, Length (ear.velocity));
	if (hasroom)
	{
		Con_Printf ("room: walls %.0f away, %.0f%% open, hardness %.2f\n", room.distance, room.open * 100, room.hard);
		Con_Printf ("reverb: wet %.2f, decay %.2f s, highs in %.2f, highs ring %.2f, reflections %.2f\n",
			ring.wet, ring.decay, ring.gainhf, ring.decayhf, ring.reflections);
	}
	playing = 0;
	for (i=0, ch=channels, fx=chanfx ; i<total_channels ; i++, ch++, fx++)
	{
		if (!ch->sfx || (!ch->leftvol && !ch->rightvol))
			continue;
		playing++;
		Con_Printf ("%3i %-22s ent %3i%s at %5.0f %5.0f %5.0f vol %3i %3i hidden %.2f cut %5.0f gain %.2f pitch %.3f room %.2f\n",
			i, ch->sfx->name, ch->entnum, fx->follow ? "+" : " ", ch->origin[0], ch->origin[1], ch->origin[2],
			ch->leftvol, ch->rightvol, fx->occlusion, fx->cutoff, fx->gain, fx->pitch, fx->send);
	}
	Con_Printf ("%i heard\n", playing);
}

void S_World_Init (void)
{
	Cvar_RegisterVariable (&snd_follow);
	Cvar_RegisterVariable (&snd_occlusion);
	Cvar_RegisterVariable (&snd_underwater);
	Cvar_RegisterVariable (&snd_reverb);
	Cvar_RegisterVariable (&snd_doppler);
	Cmd_AddCommand ("snd_worldinfo", S_World_Info_f);
}
