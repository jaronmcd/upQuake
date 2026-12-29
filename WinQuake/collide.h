/*
Copyright (C) 1996-1997 Id Software, Inc.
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
/*
collide.h -- what a map's solid parts do to a move, for all three games

A world is a map's collision data.  It never changes once made, and holds
nothing a query writes, so any number of threads can ask of it at once.
What moves (doors, lifts, turning brushes) and which area portals stand open
is a snapshot, which never changes either.  Both count their holders: the
server, a bot's worker and a snapshot each hold the world they read, and the
last to let go frees it.  So a worker can finish on a map that's gone.

Contents and masks are the map's own game's.  Collide_Mask picks a mask for
each kind of question, and Collide_QuakeContents says what Quake would call
a point's contents.  Needs neither quakedef.h nor a renderer.
*/

#ifndef COLLIDE_H
#define COLLIDE_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
==============================================================================

HULLS, as Quake's maps have them

The map loaders, the server and the client's own line tests use these too.

==============================================================================
*/

// !!! if this is changed, it must be changed in asm_i386.h too !!!
typedef struct mplane_s
{
	float	normal[3];
	float	dist;
	unsigned char	type;		// 0-2 where the normal is that axis: fast side tests
	unsigned char	signbits;	// signx + signy<<1 + signz<<1
	unsigned char	pad[2];
} mplane_t;

// a clipping hull's node: BSP2's indices, read into BSP29's too
typedef struct
{
	int			planenum;
	int			children[2];	// negative numbers are contents
} mclipnode_t;

// !!! if this is changed, it must be changed in asm_i386.h too !!!
typedef struct
{
	mclipnode_t	*clipnodes;
	mplane_t	*planes;
	int			firstclipnode;
	int			lastclipnode;
	float		clip_mins[3];
	float		clip_maxs[3];
} hull_t;

typedef struct
{
	int		allsolid;		// the whole move was inside something: the rest says nothing
	int		startsolid;		// it began inside something
	int		inopen, inwater;	// it passed through air, through a liquid.  Quake II and III: lines only
	float	fraction;		// how far it went, 1 for all the way
	float	endpos[3];
	float	normal[3], dist;	// what stopped it, if fraction < 1.  Its dist is in the model's own space
	int		contents;		// what stopped it, in the map's own bits; 0 for nothing (Quake: -1, or -2 for solid)
	int		surfaceflags;	// Quake II and III's, of the side it met
	int		ent;			// the mover's number; 0 the world, and nothing hit
} ctrace_t;

#define	COLLIDE_BADNODE		(-0x7fffffff - 1)

// The contents at a point, or COLLIDE_BADNODE from a broken hull.
int Collide_HullContents (const hull_t *hull, int num, const float p[3]);

typedef enum
{
	HULL_BAD = -1,			// a node outside the hull
	HULL_STOPPED,
	HULL_THROUGH,
	HULL_BACKUP				// stopped, with no clear point found to stop at
} hullcheck_t;

// Quake's own line test.  Adds to a trace the caller has filled in.
hullcheck_t Collide_HullCheck (const hull_t *hull, int num, float p1f, float p2f,
	const float p1[3], const float p2[3], ctrace_t *trace);

// A box as a hull, in the caller's own storage.
typedef struct
{
	hull_t		hull;
	mclipnode_t	clipnodes[6];
	mplane_t	planes[6];
} boxhull_t;

void Collide_BoxHull (boxhull_t *box, const float mins[3], const float maxs[3]);

/*
==============================================================================

WORLDS

==============================================================================
*/

typedef enum { COLLIDE_QUAKE, COLLIDE_QUAKE2, COLLIDE_QUAKE3 } cformat_t;

typedef struct cworld_s cworld_t;

typedef struct
{
	float	mins[3], maxs[3];
	int		root[3];		// hull 0's in the nodes, hulls 1 and 2's in the clipnodes
} cquakemodel_t;

// Copies what it's given.  NULL, and why in error, if a trace could go wrong in it.
cworld_t *Collide_FromHulls (const mplane_t *planes, int numplanes, const mclipnode_t *nodes, int numnodes,
	const mclipnode_t *clipnodes, int numclipnodes, const cquakemodel_t *models, int nummodels,
	char *error, size_t errorsize);

// A whole Quake II or III map file.  Keeps nothing of the data.
cworld_t *Collide_FromMap (const void *data, size_t size, char *error, size_t errorsize);

cworld_t *Collide_Retain (const cworld_t *world);	// returns it, held once more
void Collide_Release (const cworld_t *world);		// NULL is nothing

cformat_t Collide_Format (const cworld_t *world);
unsigned Collide_Serial (const cworld_t *world);	// no two worlds share one: a late answer's world can be told from the map's
int Collide_NumModels (const cworld_t *world);
void Collide_ModelBounds (const cworld_t *world, int model, float mins[3], float maxs[3]);

// Quake: a model's hull 0 to 2.  Quake II: hull 0 of any, with Quake's contents
// in it, for code that asks hulls alone; it's solid where a camera is stopped.
// NULL where there's none, as in Quake III, whose leafs don't say what's in them.
const hull_t *Collide_Hull (const cworld_t *world, int model, int hull);

/*
==============================================================================

WHAT STOPS WHAT

==============================================================================
*/

typedef enum
{
	CLIP_PLAYER,			// and a bot that plays one
	CLIP_MONSTER,
	CLIP_CAMERA,
	CLIP_PROJECTILE,
	CLIP_SIGHT,
	CLIP_SOUND
} cclip_t;

// Quake's hulls hold only what's solid to all of these: its mask is never read.
int Collide_Mask (cformat_t format, cclip_t clip);

// Quake's CONTENTS_* for a point's contents in any of the games.  Quake's own come back as they are.
int Collide_QuakeContents (cformat_t format, int contents);

typedef struct
{
	float	mins[3], maxs[3];
} cladder_t;

// The map's ladders too tall for Quake's jump, which has no climbing.  Returns
// how many there are, and fills in as many as fit.  Whether each has another
// way up is for whoever admits the map to know: without one, it can't be played.
int Collide_Ladders (const cworld_t *world, cladder_t *out, int max);

/*
==============================================================================

AS TRIANGLES

==============================================================================
*/

typedef struct
{
	float	*verts;			// three each
	int		*tris;			// three each, counterclockwise from outside
	int		numverts, numtris;
} cmesh_t;

// What of a Quake II or III model stops what the mask says, in its own space:
// brushes, and curves from the side they stop things on.  0 if there's nothing
// of it, or no memory.  Free it with Collide_FreeMesh either way.
int Collide_Mesh (const cworld_t *world, int model, int mask, cmesh_t *out);
void Collide_FreeMesh (cmesh_t *mesh);

/*
==============================================================================

SNAPSHOTS

==============================================================================
*/

typedef struct
{
	int		model;			// 1 and up
	int		ent;			// the caller's number for it, above 0
	float	origin[3], angles[3];
} cmover_t;

typedef struct csnapshot_s csnapshot_t;

// Holds the world.  Quake II's open portals are each {its number, 0}; Quake III's
// {area, area}, once for each open door between them.  NULL if anything given
// isn't in the world.
csnapshot_t *Collide_Snapshot (const cworld_t *world, const cmover_t *movers, int nummovers,
	const int (*open)[2], int numopen);
csnapshot_t *Collide_RetainSnapshot (const csnapshot_t *snapshot);
void Collide_ReleaseSnapshot (const csnapshot_t *snapshot);
const cworld_t *Collide_SnapshotWorld (const csnapshot_t *snapshot);

int Collide_PointArea (const cworld_t *world, const float p[3]);	// -1 for none
int Collide_AreasConnected (const csnapshot_t *snapshot, int area1, int area2);
void Collide_MoverBounds (const csnapshot_t *snapshot, int mover, float mins[3], float maxs[3]);	// its number in the list

/*
==============================================================================

QUERIES

None writes to the world or the snapshot.  Each returns 0 if the map's data
is broken there, or there's no such model or hull, and leaves out unset.

==============================================================================
*/

typedef struct
{
	float	start[3], end[3];
	float	mins[3], maxs[3];	// Quake has hulls for a point, a player and a shambler: the nearest is used
	int		mask;				// from Collide_Mask, or the map's own bits
} cquery_t;

int Collide_TraceWorld (const cworld_t *world, const cquery_t *query, ctrace_t *out);
int Collide_TraceModel (const cworld_t *world, int model, const float origin[3], const float angles[3],
	const cquery_t *query, ctrace_t *out);		// NULL angles for none
int Collide_Trace (const csnapshot_t *snapshot, const cquery_t *query, ctrace_t *out);	// the world and all its movers

// The map's own bits, or Quake's CONTENTS_*.  Quake's ignores movers, as SV_PointContents does.
int Collide_WorldContents (const cworld_t *world, const float p[3], int *contents);
int Collide_ModelContents (const cworld_t *world, int model, const float origin[3], const float angles[3],
	const float p[3], int *contents);
int Collide_Contents (const csnapshot_t *snapshot, const float p[3], int *contents);

#ifdef __cplusplus
}
#endif

#endif
