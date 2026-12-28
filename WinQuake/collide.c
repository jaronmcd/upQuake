/*
Copyright (C) 1996-1997 Id Software, Inc.
Copyright (C) 1997-2001 Id Software, Inc.
Copyright (C) 1999-2005 Id Software, Inc.
Copyright (C) 2026 the upQuake developers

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
// collide.c -- hulls, worlds, snapshots, and what stops what.  See collide.h.

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "collide_local.h"

#ifndef M_PI
#define	M_PI	3.14159265358979323846
#endif

// Quake's contents
#define	Q1_EMPTY	-1
#define	Q1_SOLID	-2
#define	Q1_WATER	-3
#define	Q1_SLIME	-4
#define	Q1_LAVA		-5

// Quake II's, and Quake III's where the bit is the same
#define	C_SOLID			1
#define	C_WINDOW		2			// Quake II's
#define	C_LAVA			8
#define	C_SLIME			16
#define	C_WATER			32
#define	C_PLAYERCLIP	0x10000
#define	C_MONSTERCLIP	0x20000
#define	C_LADDER		0x20000000	// Quake II's
#define	SURF_LADDER		8			// Quake III's

/*
==============================================================================

HULLS

==============================================================================
*/

int Collide_HullContents (const hull_t *hull, int num, const float p[3])
{
	const mclipnode_t	*node;
	const mplane_t		*plane;
	float				d;

	while (num >= 0)
	{
		if (num < hull->firstclipnode || num > hull->lastclipnode)
			return COLLIDE_BADNODE;

		node = hull->clipnodes + num;
		plane = hull->planes + node->planenum;

		if (plane->type < 3)
			d = p[plane->type] - plane->dist;
		else
			d = Dot (plane->normal, p) - plane->dist;
		num = node->children[d < 0];
	}

	return num;
}

/*
Every map's moves have been through this arithmetic since 1996: a change to
any of it changes where players and bots end up.
*/
hullcheck_t Collide_HullCheck (const hull_t *hull, int num, float p1f, float p2f,
	const float p1[3], const float p2[3], ctrace_t *trace)
{
	const mclipnode_t	*node;
	const mplane_t		*plane;
	float				t1, t2, frac, midf, mid[3];
	int					i, side, contents;
	hullcheck_t			check;

// check for empty
	if (num < 0)
	{
		if (num != Q1_SOLID)
		{
			trace->allsolid = 0;
			if (num == Q1_EMPTY)
				trace->inopen = 1;
			else
				trace->inwater = 1;
		}
		else
			trace->startsolid = 1;
		return HULL_THROUGH;
	}

	if (num < hull->firstclipnode || num > hull->lastclipnode)
		return HULL_BAD;

//
// find the point distances
//
	node = hull->clipnodes + num;
	plane = hull->planes + node->planenum;

	if (plane->type < 3)
	{
		t1 = p1[plane->type] - plane->dist;
		t2 = p2[plane->type] - plane->dist;
	}
	else
	{
		t1 = Dot (plane->normal, p1) - plane->dist;
		t2 = Dot (plane->normal, p2) - plane->dist;
	}

	if (t1 >= 0 && t2 >= 0)
		return Collide_HullCheck (hull, node->children[0], p1f, p2f, p1, p2, trace);
	if (t1 < 0 && t2 < 0)
		return Collide_HullCheck (hull, node->children[1], p1f, p2f, p1, p2, trace);

// put the crosspoint DIST_EPSILON pixels on the near side
	if (t1 < 0)
		frac = (t1 + DIST_EPSILON)/(t1-t2);
	else
		frac = (t1 - DIST_EPSILON)/(t1-t2);
	if (frac < 0)
		frac = 0;
	if (frac > 1)
		frac = 1;

	midf = p1f + (p2f - p1f)*frac;
	for (i=0 ; i<3 ; i++)
		mid[i] = p1[i] + frac*(p2[i] - p1[i]);

	side = (t1 < 0);

// move up to the node
	check = Collide_HullCheck (hull, node->children[side], p1f, midf, p1, mid, trace);
	if (check != HULL_THROUGH)
		return check;

	contents = Collide_HullContents (hull, node->children[side^1], mid);
	if (contents == COLLIDE_BADNODE)
		return HULL_BAD;
	if (contents != Q1_SOLID)
// go past the node
		return Collide_HullCheck (hull, node->children[side^1], midf, p2f, mid, p2, trace);

	if (trace->allsolid)
		return HULL_STOPPED;	// never got out of the solid area

//==================
// the other side of the node is solid, this is the impact point
//==================
	for (i=0 ; i<3 ; i++)
		trace->normal[i] = side ? 0 - plane->normal[i] : plane->normal[i];
	trace->dist = side ? -plane->dist : plane->dist;

	while ((contents = Collide_HullContents (hull, hull->firstclipnode, mid)) == Q1_SOLID)
	{ // shouldn't really happen, but does occasionally
		frac -= 0.1;
		if (frac < 0)
		{
			trace->fraction = midf;
			Copy (mid, trace->endpos);
			return HULL_BACKUP;
		}
		midf = p1f + (p2f - p1f)*frac;
		for (i=0 ; i<3 ; i++)
			mid[i] = p1[i] + frac*(p2[i] - p1[i]);
	}
	if (contents == COLLIDE_BADNODE)
		return HULL_BAD;

	trace->fraction = midf;
	Copy (mid, trace->endpos);

	return HULL_STOPPED;
}

/*
To keep everything totally uniform, bounding boxes are turned into small
BSP trees instead of being compared directly.
*/
void Collide_BoxHull (boxhull_t *box, const float mins[3], const float maxs[3])
{
	int		i, side;

	memset (box, 0, sizeof(*box));
	box->hull.clipnodes = box->clipnodes;
	box->hull.planes = box->planes;
	box->hull.lastclipnode = 5;

	for (i=0 ; i<6 ; i++)
	{
		side = i&1;
		box->clipnodes[i].planenum = i;
		box->clipnodes[i].children[side] = Q1_EMPTY;
		box->clipnodes[i].children[side^1] = i != 5 ? i + 1 : Q1_SOLID;
		box->planes[i].type = i>>1;
		box->planes[i].normal[i>>1] = 1;
		box->planes[i].dist = side ? mins[i>>1] : maxs[i>>1];
	}
}

/*
==============================================================================

TREES

==============================================================================
*/

// A trace goes down a level at a time, on a stack that a thread may have
// only half a megabyte of.  No real map comes near this.
#define	MAX_TREE_DEPTH	2048

int Tree_Begin (ctree_t *tree, const mclipnode_t *nodes, int numnodes, int numplanes, int numleafs)
{
	tree->nodes = nodes;
	tree->numnodes = numnodes;
	tree->numplanes = numplanes;
	tree->numleafs = numleafs;
	tree->height = calloc ((size_t)numnodes + 1, sizeof(int));
	tree->low = calloc ((size_t)numnodes + 1, sizeof(int));
	tree->stack = calloc ((size_t)numnodes * 2 + 1, sizeof(int));
	return tree->height && tree->low && tree->stack;
}

void Tree_End (ctree_t *tree)
{
	free (tree->height);
	free (tree->low);
	free (tree->stack);
}

int Tree_Check (ctree_t *tree, int root)
{
	const mclipnode_t	*node;
	int		*height = tree->height, *low = tree->low;
	int		count, num, child, i;

	if (root < 0)
		return tree->numleafs < 0 || -1 - root < tree->numleafs;
	if (root >= tree->numnodes)
		return 0;

	count = 0;
	tree->stack[count++] = root;
	while (count)
	{
		num = tree->stack[count-1];
		node = tree->nodes + num;
		if (height[num] > 0)
		{	// two ways lead to it, and it's done
			count--;
			continue;
		}
		if (!height[num])
		{
			if (node->planenum < 0 || node->planenum >= tree->numplanes)
				return 0;
			height[num] = -1;		// above whatever's looked at until it's done
			for (i=0 ; i<2 ; i++)
			{
				child = node->children[i];
				if (child < 0)
				{
					if (tree->numleafs >= 0 && -1 - child >= tree->numleafs)
						return 0;
				}
				else if (child >= tree->numnodes || height[child] < 0)
					return 0;
				else if (!height[child])
					tree->stack[count++] = child;
			}
			continue;
		}

		count--;
		height[num] = 1;
		low[num] = num;
		for (i=0 ; i<2 ; i++)
		{
			child = node->children[i];
			if (child < 0)
				continue;
			if (height[num] <= height[child])
				height[num] = height[child] + 1;
			if (low[num] > low[child])
				low[num] = low[child];
		}
		if (height[num] > MAX_TREE_DEPTH)
			return 0;
	}
	return 1;
}

/*
==============================================================================

WORLDS

==============================================================================
*/

static unsigned	lastserial;

int Collide_Fail (char *error, size_t errorsize, const char *why)
{
	if (error && errorsize)
		snprintf (error, errorsize, "%s", why);
	return 0;
}

unsigned Collide_NewSerial (void)
{
	return __atomic_add_fetch (&lastserial, 1, __ATOMIC_RELAXED);
}

static void FreeWorld (cworld_t *world)
{
	int		i;

	for (i=0 ; i<world->numpatches && world->patches ; i++)
		Patch_Free (world->patches[i].collide);
	free (world->planes);
	free (world->nodes);
	free (world->clipnodes);
	free (world->models);
	free (world->leafs);
	free (world->leafbrushes);
	free (world->leafpatches);
	free (world->brushes);
	free (world->sides);
	free (world->patches);
	free (world->portals);
	free (world);
}

cworld_t *Collide_Retain (const cworld_t *world)
{
	cworld_t	*held = (cworld_t *)world;

	__atomic_add_fetch (&held->refs, 1, __ATOMIC_RELAXED);
	return held;
}

void Collide_Release (const cworld_t *world)
{
	if (world && !__atomic_sub_fetch (&((cworld_t *)world)->refs, 1, __ATOMIC_ACQ_REL))
		FreeWorld ((cworld_t *)world);
}

cformat_t Collide_Format (const cworld_t *world)
{
	return world->format;
}

unsigned Collide_Serial (const cworld_t *world)
{
	return world->serial;
}

int Collide_NumModels (const cworld_t *world)
{
	return world->nummodels;
}

void Collide_ModelBounds (const cworld_t *world, int model, float mins[3], float maxs[3])
{
	Copy (world->models[model].mins, mins);
	Copy (world->models[model].maxs, maxs);
}

const hull_t *Collide_Hull (const cworld_t *world, int model, int hull)
{
	if (model < 0 || model >= world->nummodels || hull < 0 || hull >= world->models[model].numhulls)
		return NULL;
	return &world->models[model].hulls[hull];
}

static void *CopyOf (const void *from, int count, size_t size)
{
	void	*to = calloc ((size_t)count + 1, size);

	if (to && count)
		memcpy (to, from, count * size);
	return to;
}

static const float	clipmins[3][3] = {{0, 0, 0}, {-16, -16, -24}, {-32, -32, -24}};
static const float	clipmaxs[3][3] = {{0, 0, 0}, {16, 16, 32}, {32, 32, 64}};

cworld_t *Collide_FromHulls (const mplane_t *planes, int numplanes, const mclipnode_t *nodes, int numnodes,
	const mclipnode_t *clipnodes, int numclipnodes, const cquakemodel_t *models, int nummodels,
	char *error, size_t errorsize)
{
	cworld_t	*world;
	ctree_t		points, clips;
	hull_t		*hull;
	int			i, j, k, root, ok;

	if (numplanes < 1 || numnodes < 1 || numclipnodes < 0 || nummodels < 1)
	{
		Collide_Fail (error, errorsize, "the map has no hulls to trace");
		return NULL;
	}
	world = calloc (1, sizeof(*world));
	if (!world)
	{
		Collide_Fail (error, errorsize, "not enough memory");
		return NULL;
	}
	world->refs = 1;
	world->format = COLLIDE_QUAKE;
	world->planes = CopyOf (planes, numplanes, sizeof(*planes));
	world->numplanes = numplanes;
	world->nodes = CopyOf (nodes, numnodes, sizeof(*nodes));
	world->numnodes = numnodes;
	world->clipnodes = CopyOf (clipnodes, numclipnodes, sizeof(*clipnodes));
	world->numclipnodes = numclipnodes;
	world->models = calloc (nummodels, sizeof(*world->models));
	world->nummodels = nummodels;
	ok = Tree_Begin (&points, nodes, numnodes, numplanes, -1);
	ok &= Tree_Begin (&clips, clipnodes, numclipnodes, numplanes, -1);
	if (!ok || !world->planes || !world->nodes || !world->clipnodes || !world->models)
	{
		ok = Collide_Fail (error, errorsize, "not enough memory");
		goto done;
	}

	for (i=0 ; i<nummodels && ok ; i++)
	{
		cmodeldata_t	*model = &world->models[i];
		ctree_t			*tree;

		Copy (models[i].mins, model->mins);
		Copy (models[i].maxs, model->maxs);
		model->numhulls = numclipnodes ? 3 : 1;
		for (j=0 ; j<model->numhulls ; j++)
		{
			tree = j ? &clips : &points;
			root = models[i].root[j];
			hull = &model->hulls[j];
			hull->planes = world->planes;
			hull->clipnodes = j ? world->clipnodes : world->nodes;
			hull->firstclipnode = root;
			hull->lastclipnode = tree->numnodes - 1;
			for (k=0 ; k<3 ; k++)
			{
				hull->clip_mins[k] = clipmins[j][k];
				hull->clip_maxs[k] = clipmaxs[j][k];
			}
			// a model's own nodes follow its first
			if (!Tree_Check (tree, root) || (root >= 0 && tree->low[root] < root))
				ok = Collide_Fail (error, errorsize, "a hull has a broken node");
		}
	}

done:
	Tree_End (&points);
	Tree_End (&clips);
	if (!ok)
	{
		FreeWorld (world);
		return NULL;
	}
	world->serial = Collide_NewSerial ();
	return world;
}

/*
==============================================================================

WHAT STOPS WHAT

==============================================================================
*/

/*
As each game has it.  Quake II's windows stop everything but sight, and its
grates (a bit it calls AUX) nothing, unless they are solid too, as nearly all
are.  Slime and lava hide what's past them, as both games' monsters and bots
have it.  A Quake III bot plays a player, so it's stopped by what stops one.
*/
int Collide_Mask (cformat_t format, cclip_t clip)
{
	int		solid;

	if (format == COLLIDE_QUAKE)
		return Q1_SOLID;
	solid = format == COLLIDE_QUAKE2 ? C_SOLID|C_WINDOW : C_SOLID;
	switch (clip)
	{
	case CLIP_PLAYER:
		return solid|C_PLAYERCLIP;
	case CLIP_MONSTER:
		return solid|C_MONSTERCLIP;
	case CLIP_SIGHT:
		return C_SOLID|C_SLIME|C_LAVA;
	default:
		return solid;
	}
}

int Collide_QuakeContents (cformat_t format, int contents)
{
	if (format == COLLIDE_QUAKE)
		return contents;
	if (contents & (format == COLLIDE_QUAKE2 ? C_SOLID|C_WINDOW : C_SOLID))
		return Q1_SOLID;
	if (contents & C_LAVA)
		return Q1_LAVA;
	if (contents & C_SLIME)
		return Q1_SLIME;
	if (contents & C_WATER)
		return Q1_WATER;
	return Q1_EMPTY;
}

// how high a player jumps: 270 a second, against gravity's 800
#define	JUMP_HEIGHT	45

int Collide_Ladders (const cworld_t *world, cladder_t *out, int max)
{
	const cbrush_t	*brush;
	int				i, j, ladder, count;

	count = 0;
	for (i=0, brush=world->brushes ; i<world->numbrushes ; i++, brush++)
	{
		ladder = world->format == COLLIDE_QUAKE2 && (brush->contents & C_LADDER);
		if (world->format == COLLIDE_QUAKE3)
			for (j=0 ; j<brush->numsides ; j++)
				ladder |= world->sides[brush->firstside + j].surfaceflags & SURF_LADDER;
		if (!ladder || brush->maxs[2] - brush->mins[2] <= JUMP_HEIGHT)
			continue;
		if (count < max)
		{
			Copy (brush->mins, out[count].mins);
			Copy (brush->maxs, out[count].maxs);
		}
		count++;
	}
	return count;
}

/*
==============================================================================

TURNING

A moving brush is traced by moving the line into its space instead.

==============================================================================
*/

typedef struct
{
	int		turned;
	float	origin[3];
	float	axis[3][3];		// forward, left and up
} cplace_t;

static void PlaceAt (cplace_t *place, const float origin[3], const float angles[3])
{
	float	angle, sr, sp, sy, cr, cp, cy;

	Copy (origin, place->origin);
	place->turned = angles && (angles[0] || angles[1] || angles[2]);
	if (!place->turned)
		return;

	angle = angles[1] * (M_PI*2 / 360);
	sy = sin(angle);
	cy = cos(angle);
	angle = angles[0] * (M_PI*2 / 360);
	sp = sin(angle);
	cp = cos(angle);
	angle = angles[2] * (M_PI*2 / 360);
	sr = sin(angle);
	cr = cos(angle);

	place->axis[0][0] = cp*cy;
	place->axis[0][1] = cp*sy;
	place->axis[0][2] = -sp;
	place->axis[1][0] = sr*sp*cy-cr*sy;
	place->axis[1][1] = sr*sp*sy+cr*cy;
	place->axis[1][2] = sr*cp;
	place->axis[2][0] = cr*sp*cy+sr*sy;
	place->axis[2][1] = cr*sp*sy-sr*cy;
	place->axis[2][2] = cr*cp;
}

static void TurnIn (const cplace_t *place, float v[3])
{
	float	old[3];

	Copy (v, old);
	v[0] = Dot (old, place->axis[0]);
	v[1] = Dot (old, place->axis[1]);
	v[2] = Dot (old, place->axis[2]);
}

// The way back exactly, where id turned by the angles negated: that's right
// only about one axis at a time.
static void TurnOut (const cplace_t *place, float v[3])
{
	float	old[3];
	int		i;

	Copy (v, old);
	for (i=0 ; i<3 ; i++)
		v[i] = old[0]*place->axis[0][i] + old[1]*place->axis[1][i] + old[2]*place->axis[2][i];
}

/*
==============================================================================

SNAPSHOTS

==============================================================================
*/

typedef struct
{
	int			model, ent;
	cplace_t	place;
	float		mins[3], maxs[3];	// where it stands, with a unit to spare
} csnapmover_t;

struct csnapshot_s
{
	int				refs;		// as the world's
	cworld_t		*world;
	csnapmover_t	*movers;
	int				nummovers;
	int				*areas;		// each area's lowest that open portals join it to
};

static int LowestArea (const int *areas, int area)
{
	while (areas[area] != area)
		area = areas[area];
	return area;
}

static void JoinAreas (int *areas, int a, int b)
{
	a = LowestArea (areas, a);
	b = LowestArea (areas, b);
	if (a < b)
		areas[b] = a;
	else
		areas[a] = b;
}

csnapshot_t *Collide_Snapshot (const cworld_t *world, const cmover_t *movers, int nummovers,
	const int (*open)[2], int numopen)
{
	csnapshot_t		*snapshot;
	csnapmover_t	*mover;
	int				i, j, k;

	if (nummovers < 0 || numopen < 0)
		return NULL;
	for (i=0 ; i<nummovers ; i++)
	{
		if (movers[i].model < 1 || movers[i].model >= world->nummodels || movers[i].ent < 1)
			return NULL;
		for (j=0 ; j<3 ; j++)
			if (!isfinite (movers[i].origin[j]) || !isfinite (movers[i].angles[j]))
				return NULL;
	}
	for (i=0 ; i<numopen ; i++)
		if (world->format == COLLIDE_QUAKE2 ? open[i][0] < 0 || open[i][0] >= world->numportalnumbers
			: open[i][0] < 0 || open[i][0] >= world->numareas || open[i][1] < 0 || open[i][1] >= world->numareas)
			return NULL;

	snapshot = calloc (1, sizeof(*snapshot));
	if (!snapshot)
		return NULL;
	snapshot->refs = 1;
	snapshot->movers = calloc ((size_t)nummovers + 1, sizeof(*snapshot->movers));
	snapshot->areas = calloc ((size_t)world->numareas + 1, sizeof(*snapshot->areas));
	if (!snapshot->movers || !snapshot->areas)
	{
		free (snapshot->movers);
		free (snapshot->areas);
		free (snapshot);
		return NULL;
	}
	snapshot->world = Collide_Retain (world);
	snapshot->nummovers = nummovers;

	for (i=0, mover=snapshot->movers ; i<nummovers ; i++, mover++)
	{
		const cmodeldata_t	*model = &world->models[movers[i].model];
		float				center[3], extent[3];

		mover->model = movers[i].model;
		mover->ent = movers[i].ent;
		PlaceAt (&mover->place, movers[i].origin, movers[i].angles);
		for (j=0 ; j<3 ; j++)
		{
			center[j] = (model->mins[j] + model->maxs[j]) * 0.5f;
			extent[j] = (model->maxs[j] - model->mins[j]) * 0.5f;
		}
		if (mover->place.turned)
		{
			float	box[3];

			Copy (extent, box);
			TurnOut (&mover->place, center);
			for (j=0 ; j<3 ; j++)
				for (k=0, extent[j]=0 ; k<3 ; k++)
					extent[j] += fabsf (mover->place.axis[k][j]) * box[k];
		}
		for (j=0 ; j<3 ; j++)
		{
			mover->mins[j] = mover->place.origin[j] + center[j] - extent[j] - 1;
			mover->maxs[j] = mover->place.origin[j] + center[j] + extent[j] + 1;
		}
	}

	for (i=0 ; i<world->numareas ; i++)
		snapshot->areas[i] = i;
	for (i=0 ; i<numopen ; i++)
	{
		if (world->format != COLLIDE_QUAKE2)
		{
			JoinAreas (snapshot->areas, open[i][0], open[i][1]);
			continue;
		}
		for (j=0 ; j<world->numportals ; j++)
			if (world->portals[j].number == open[i][0])
				JoinAreas (snapshot->areas, world->portals[j].area, world->portals[j].other);
	}
	for (i=0 ; i<world->numareas ; i++)
		snapshot->areas[i] = LowestArea (snapshot->areas, i);
	return snapshot;
}

csnapshot_t *Collide_RetainSnapshot (const csnapshot_t *snapshot)
{
	csnapshot_t	*held = (csnapshot_t *)snapshot;

	__atomic_add_fetch (&held->refs, 1, __ATOMIC_RELAXED);
	return held;
}

void Collide_ReleaseSnapshot (const csnapshot_t *snapshot)
{
	csnapshot_t	*held = (csnapshot_t *)snapshot;

	if (!held || __atomic_sub_fetch (&held->refs, 1, __ATOMIC_ACQ_REL))
		return;
	Collide_Release (held->world);
	free (held->movers);
	free (held->areas);
	free (held);
}

const cworld_t *Collide_SnapshotWorld (const csnapshot_t *snapshot)
{
	return snapshot->world;
}

int Collide_PointArea (const cworld_t *world, const float p[3])
{
	if (world->format == COLLIDE_QUAKE)
		return -1;
	return world->leafs[Brush_PointLeaf (world, world->models[0].root, p)].area;
}

int Collide_AreasConnected (const csnapshot_t *snapshot, int area1, int area2)
{
	if (area1 < 0 || area2 < 0 || area1 >= snapshot->world->numareas || area2 >= snapshot->world->numareas)
		return 0;
	return snapshot->areas[area1] == snapshot->areas[area2];
}

void Collide_MoverBounds (const csnapshot_t *snapshot, int mover, float mins[3], float maxs[3])
{
	Copy (snapshot->movers[mover].mins, mins);
	Copy (snapshot->movers[mover].maxs, maxs);
}

/*
==============================================================================

QUERIES

==============================================================================
*/

// SV_ClipMoveToEntity, for one of the map's own models
static int HullTrace (const cworld_t *world, int model, const cplace_t *place, const cquery_t *query, ctrace_t *out)
{
	const hull_t	*hull;
	float			width, offset[3], start[3], end[3];
	int				i;

	width = query->maxs[0] - query->mins[0];
	hull = Collide_Hull (world, model, width < 3 ? 0 : width <= 32 ? 1 : 2);
	if (!hull)
		return 0;

	memset (out, 0, sizeof(*out));
	out->fraction = 1;
	out->allsolid = 1;
	Copy (query->end, out->endpos);

// calculate an offset value to center the origin
	Subtract (hull->clip_mins, query->mins, offset);
	if (!place->turned)
		Add (offset, place->origin, offset);
	Subtract (query->start, offset, start);
	Subtract (query->end, offset, end);
	if (place->turned)
	{
		Subtract (start, place->origin, start);
		Subtract (end, place->origin, end);
		TurnIn (place, start);
		TurnIn (place, end);
	}

	if (Collide_HullCheck (hull, hull->firstclipnode, 0, 1, start, end, out) == HULL_BAD)
		return 0;

	if (out->fraction != 1 && !place->turned)
		Add (out->endpos, offset, out->endpos);
	else if (out->fraction != 1)
	{
		TurnOut (place, out->normal);
		for (i=0 ; i<3 ; i++)
			out->endpos[i] = query->start[i] + out->fraction * (query->end[i] - query->start[i]);
	}
	out->contents = out->fraction < 1 || out->startsolid ? Q1_SOLID : Q1_EMPTY;
	return 1;
}

static int PlacedTrace (const cworld_t *world, int model, const cplace_t *place, const cquery_t *query, ctrace_t *out)
{
	cquery_t	local;
	int			i;

	if (world->format == COLLIDE_QUAKE)
		return HullTrace (world, model, place, query, out);

	local = *query;
	if (world->format == COLLIDE_QUAKE3)
		for (i=0 ; i<3 ; i++)
		{	// about the box's middle, as a turned model has it turned around
			float	middle = (query->mins[i] + query->maxs[i]) * 0.5;

			local.mins[i] = query->mins[i] - middle;
			local.maxs[i] = query->maxs[i] - middle;
			local.start[i] = query->start[i] + middle;
			local.end[i] = query->end[i] + middle;
		}
	Subtract (local.start, place->origin, local.start);
	Subtract (local.end, place->origin, local.end);
	if (place->turned)
	{
		TurnIn (place, local.start);
		TurnIn (place, local.end);
	}
	if (!Brush_Trace (world, model, &local, out))
		return 0;
	if (place->turned && out->fraction != 1)
		TurnOut (place, out->normal);
	for (i=0 ; i<3 ; i++)
		out->endpos[i] = out->fraction == 1 ? query->end[i]
			: query->start[i] + out->fraction * (query->end[i] - query->start[i]);
	return 1;
}

static void Liquids (const cworld_t *world, const cquery_t *query, ctrace_t *out)
{
	int		i;

	out->inopen = out->inwater = 0;
	if (world->format == COLLIDE_QUAKE || out->allsolid)
		return;
	for (i=0 ; i<3 ; i++)
		if (query->mins[i] || query->maxs[i])
			return;
	Brush_LineLiquids (world, query->mask, query->start, out->endpos, &out->inopen, &out->inwater);
}

static const cplace_t	unmoved;

int Collide_TraceWorld (const cworld_t *world, const cquery_t *query, ctrace_t *out)
{
	ctrace_t	trace;

	if (!PlacedTrace (world, 0, &unmoved, query, &trace))
		return 0;
	if (world->format != COLLIDE_QUAKE)
		Liquids (world, query, &trace);
	*out = trace;
	return 1;
}

int Collide_TraceModel (const cworld_t *world, int model, const float origin[3], const float angles[3],
	const cquery_t *query, ctrace_t *out)
{
	cplace_t	place;
	ctrace_t	trace;

	if (model < 0 || model >= world->nummodels)
		return 0;
	PlaceAt (&place, origin, angles);
	if (!PlacedTrace (world, model, &place, query, &trace))
		return 0;
	*out = trace;
	return 1;
}

int Collide_Trace (const csnapshot_t *snapshot, const cquery_t *query, ctrace_t *out)
{
	const cworld_t		*world = snapshot->world;
	const csnapmover_t	*mover;
	ctrace_t			best, trace;
	float				lo, hi;
	int					i, j, solid;

	if (!PlacedTrace (world, 0, &unmoved, query, &best))
		return 0;
	if (world->format != COLLIDE_QUAKE && !best.fraction)
	{	// blocked immediately by the world
		Liquids (world, query, &best);
		*out = best;
		return 1;
	}

	for (i=0, mover=snapshot->movers ; i<snapshot->nummovers && !best.allsolid ; i++, mover++)
	{
		for (j=0 ; j<3 ; j++)
		{
			lo = query->start[j] < query->end[j] ? query->start[j] : query->end[j];
			hi = query->start[j] < query->end[j] ? query->end[j] : query->start[j];
			if (lo + query->mins[j] - 1 > mover->maxs[j] || hi + query->maxs[j] + 1 < mover->mins[j])
				break;
		}
		if (j < 3)
			continue;
		if (!PlacedTrace (world, mover->model, &mover->place, query, &trace))
			return 0;

		solid = best.startsolid || trace.startsolid;
		// Quake and Quake II take a mover the move began in over a nearer hit
		if (trace.allsolid || trace.fraction < best.fraction
			|| (trace.startsolid && world->format != COLLIDE_QUAKE3))
		{
			best = trace;
			best.ent = mover->ent;
		}
		best.startsolid = solid;
	}
	if (world->format != COLLIDE_QUAKE)
		Liquids (world, query, &best);
	*out = best;
	return 1;
}

static int PlacedContents (const cworld_t *world, int model, const cplace_t *place, const float p[3], int *contents)
{
	const hull_t	*hull;
	float			local[3];
	int				found;

	Subtract (p, place->origin, local);
	if (place->turned)
		TurnIn (place, local);
	if (world->format == COLLIDE_QUAKE)
	{
		hull = &world->models[model].hulls[0];
		found = Collide_HullContents (hull, hull->firstclipnode, local);
		if (found == COLLIDE_BADNODE)
			return 0;
	}
	else
		found = Brush_Contents (world, model, local);
	*contents = found;
	return 1;
}

int Collide_WorldContents (const cworld_t *world, const float p[3], int *contents)
{
	return PlacedContents (world, 0, &unmoved, p, contents);
}

int Collide_ModelContents (const cworld_t *world, int model, const float origin[3], const float angles[3],
	const float p[3], int *contents)
{
	cplace_t	place;

	if (model < 0 || model >= world->nummodels)
		return 0;
	PlaceAt (&place, origin, angles);
	return PlacedContents (world, model, &place, p, contents);
}

int Collide_Contents (const csnapshot_t *snapshot, const float p[3], int *contents)
{
	const csnapmover_t	*mover;
	int					i, found, more;

	if (!Collide_WorldContents (snapshot->world, p, &found))
		return 0;
	if (snapshot->world->format != COLLIDE_QUAKE)
		for (i=0, mover=snapshot->movers ; i<snapshot->nummovers ; i++, mover++)
		{
			if (p[0] < mover->mins[0] || p[1] < mover->mins[1] || p[2] < mover->mins[2]
				|| p[0] > mover->maxs[0] || p[1] > mover->maxs[1] || p[2] > mover->maxs[2])
				continue;
			if (!PlacedContents (snapshot->world, mover->model, &mover->place, p, &more))
				return 0;
			found |= more;
		}
	*contents = found;
	return 1;
}
