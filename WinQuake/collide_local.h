/*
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
// collide_local.h -- a world's insides, for collide.c, collide_map.c and collide_patch.c

#ifndef COLLIDE_LOCAL_H
#define COLLIDE_LOCAL_H

#include "collide.h"

#define	Dot(a,b)		((a)[0]*(b)[0]+(a)[1]*(b)[1]+(a)[2]*(b)[2])
#define	Copy(a,b)		((b)[0]=(a)[0],(b)[1]=(a)[1],(b)[2]=(a)[2])
#define	Subtract(a,b,c)	((c)[0]=(a)[0]-(b)[0],(c)[1]=(a)[1]-(b)[1],(c)[2]=(a)[2]-(b)[2])
#define	Add(a,b,c)		((c)[0]=(a)[0]+(b)[0],(c)[1]=(a)[1]+(b)[1],(c)[2]=(a)[2]+(b)[2])

// A trace marks the brushes and patches it has met in bits on its own stack.
#define	MAX_MARKED		65536

typedef struct patchcollide_s patchcollide_t;

typedef struct
{
	int		contents, area;
	int		firstbrush, numbrushes;		// in the leafbrushes
	int		firstpatch, numpatches;		// in the leafpatches
} cleaf_t;

typedef struct
{
	int		contents, firstside, numsides;
	float	mins[3], maxs[3];
} cbrush_t;

typedef struct
{
	int		planenum, surfaceflags;
} cside_t;

typedef struct
{
	int		contents, surfaceflags;
	patchcollide_t	*collide;
} cpatch_t;

typedef struct
{
	int		area, number, other;
} cportal_t;

typedef struct
{
	float	mins[3], maxs[3];
	hull_t	hulls[3];		// Quake's three; Quake II's hull 0
	int		numhulls;
	int		root;			// Quake II's tree, and Quake III's world
	cleaf_t	leaf;			// a Quake III model has no tree: all it holds
} cmodeldata_t;

struct cworld_s
{
	int			refs;		// only this changes, and only atomically
	unsigned	serial;
	cformat_t	format;

	mplane_t	*planes;
	int			numplanes;
	mclipnode_t	*nodes;		// Quake's hull 0; the others' children are nodes, or -1 - a leaf
	int			numnodes;
	mclipnode_t	*clipnodes;	// Quake's hulls 1 and 2; Quake II's nodes with Quake's contents
	int			numclipnodes;
	cmodeldata_t	*models;
	int			nummodels;

	cleaf_t		*leafs;
	int			numleafs;
	int			*leafbrushes, *leafpatches;
	int			numleafbrushes, numleafpatches;
	cbrush_t	*brushes;
	int			numbrushes;
	cside_t		*sides;
	int			numsides;
	cpatch_t	*patches;
	int			numpatches;

	int			numareas;
	cportal_t	*portals;	// Quake II's
	int			numportals, numportalnumbers;
};

// a trace through brushes, all of it on the caller's stack
typedef struct
{
	const cworld_t	*world;
	ctrace_t	*trace;
	int			mask, ispoint;
	float		start[3], end[3];
	float		size[2][3];
	float		extents[3];
	float		offsets[8][3];		// Quake III: the box's corner for each signbits
	float		bounds[2][3];		// all the box passes through
	unsigned char	*brushes, *patches;	// met already, in bits
} ctracework_t;

// what stops short of a surface, to keep floating point happy
#define	DIST_EPSILON			(0.03125)	// Quake and Quake II
#define	SURFACE_CLIP_EPSILON	(0.125)		// Quake III

int Collide_Fail (char *error, size_t errorsize, const char *why);	// returns 0
unsigned Collide_NewSerial (void);

// Whether every way down a tree ends, at a leaf there is: marks what it has
// seen, so each root costs only what no other reached.
typedef struct
{
	const mclipnode_t	*nodes;
	int			numnodes, numplanes, numleafs;	// numleafs -1: a negative child is contents
	int			*height, *low, *stack;
} ctree_t;

int Tree_Begin (ctree_t *tree, const mclipnode_t *nodes, int numnodes, int numplanes, int numleafs);
int Tree_Check (ctree_t *tree, int root);
void Tree_End (ctree_t *tree);

// collide_map.c: a model's own space, already turned and moved into
int Brush_Trace (const cworld_t *world, int model, const cquery_t *query, ctrace_t *out);
int Brush_Contents (const cworld_t *world, int model, const float p[3]);
int Brush_PointLeaf (const cworld_t *world, int num, const float p[3]);
void Brush_LineLiquids (const cworld_t *world, int mask, const float start[3], const float end[3], int *inopen, int *inwater);

// collide_patch.c
patchcollide_t *Patch_Make (int width, int height, const float (*points)[3]);	// NULL if there's no making one
void Patch_Free (patchcollide_t *patch);
void Patch_Trace (ctracework_t *work, const patchcollide_t *patch);
int Patch_Test (const ctracework_t *work, const patchcollide_t *patch);

#endif
