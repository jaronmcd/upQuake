/*
Copyright (C) 1996-1997 Id Software, Inc.
Copyright (C) 2026 the upQuake developers
Modified by the upQuake developers on 2026-12-09, 2026-12-13, 2026-12-27, 2026-12-28, 2026-12-30.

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
// world.c -- world query functions

#include "quakedef.h"
#include "gameplay.h"

/*

entities never clip against themselves, or their owner

line of sight checks trace->crosscontent, but bullets don't

*/


typedef struct
{
	vec3_t		boxmins, boxmaxs;// enclose the test object along entire move
	float		*mins, *maxs;	// size of the moving object
	vec3_t		mins2, maxs2;	// size when clipping against mosnters
	float		*start, *end;
	trace_t		trace;
	int			type;
	edict_t		*passedict;
} moveclip_t;


/*
===============================================================================

HULL BOXES

===============================================================================
*/


// The map's collision, which the bots' workers hold too: see collide.h.
// NULL for a map whose hulls are broken somewhere, which plays on as far as
// they hold.
static	cworld_t	*sv_collision;

/*
===================
SV_FreeCollision

The workers still tracing the map keep it until they're done.
===================
*/
void SV_FreeCollision (void)
{
	Collide_Release (sv_collision);
	sv_collision = NULL;
}

/*
===================
SV_ShareCollision
===================
*/
static void SV_ShareCollision (void)
{
	model_t			*m = sv.worldmodel;
	cquakemodel_t	*models;
	char			error[80];
	int				i, j;

	SV_FreeCollision ();
	if (m->brushes)
	{	// another game's map: its own
		sv_collision = Collide_Retain (m->brushes);
		return;
	}
	models = calloc (m->numsubmodels + 1, sizeof(*models));
	if (!models)
		Sys_Error ("SV_ShareCollision: not enough memory");
	for (i=0 ; i<m->numsubmodels ; i++)
	{
		VectorCopy (m->submodels[i].mins, models[i].mins);
		VectorCopy (m->submodels[i].maxs, models[i].maxs);
		for (j=0 ; j<3 ; j++)
			models[i].root[j] = m->submodels[i].headnode[j];
	}
	// hull 0 is built from the nodes, and hulls 1 and 2 share the map's clipnodes
	sv_collision = Collide_FromHulls (m->planes, m->numplanes, m->hulls[0].clipnodes, m->hulls[0].lastclipnode + 1,
		m->clipnodes, m->numclipnodes, models, m->numsubmodels, error, sizeof(error));
	free (models);
	if (!sv_collision)
		Con_Printf ("%s: %s. Bots can't play it.\n", sv.name, error);
}

const cworld_t *SV_Collision (void)
{
	return sv_collision;
}

/*
===================
SV_ModelHull

One of a model's hulls: the shared ones for the map itself and its own brushes.
Another game's map has the first alone, and the loader's has its sky marked.
===================
*/
static const hull_t *SV_ModelHull (int index, model_t *model, int num)
{
	const hull_t	*hull = NULL;

	if (sv_collision && !sv.worldmodel->brushes && index >= 1)
		hull = Collide_Hull (sv_collision, index - 1, num);
	return hull ? hull : &model->hulls[num];
}

/*
================
SV_HullForEntity

Returns a hull that can be used for testing or clipping an object of mins/maxs
size.
Offset is filled in to contain the adjustment that must be added to the
testing object's origin to get a point to use with the returned hull, which
is in box where the entity has none of its own.
================
*/
static const hull_t *SV_HullForEntity (edict_t *ent, vec3_t mins, vec3_t maxs, vec3_t offset, boxhull_t *box)
{
	model_t		*model;
	vec3_t		size;
	vec3_t		hullmins, hullmaxs;
	const hull_t	*hull;
	int			index;

// decide which clipping hull to use, based on the size
	if (ent->v.solid == SOLID_BSP)
	{	// explicit hulls in the BSP model
		if (ent->v.movetype != MOVETYPE_PUSH)
			Sys_Error ("SOLID_BSP without MOVETYPE_PUSH");

		index = (int)ent->v.modelindex;
		model = sv.models[index];

		if (!model || model->type != mod_brush)
			Sys_Error ("MOVETYPE_PUSH with a non bsp model");

		VectorSubtract (maxs, mins, size);
		if (size[0] < 3)
			hull = SV_ModelHull (index, model, 0);
		else if (size[0] <= 32)
			hull = SV_ModelHull (index, model, 1);
		else
			hull = SV_ModelHull (index, model, 2);

// calculate an offset value to center the origin
		VectorSubtract (hull->clip_mins, mins, offset);
		VectorAdd (offset, ent->v.origin, offset);
	}
	else
	{	// create a temp hull from bounding box sizes

		VectorSubtract (ent->v.mins, maxs, hullmins);
		VectorSubtract (ent->v.maxs, mins, hullmaxs);
		Collide_BoxHull (box, hullmins, hullmaxs);
		hull = &box->hull;
		
		VectorCopy (ent->v.origin, offset);
	}


	return hull;
}

/*
===============================================================================

ENTITY AREA CHECKING

===============================================================================
*/

typedef struct areanode_s
{
	int		axis;		// -1 = leaf node
	float	dist;
	struct areanode_s	*children[2];
	link_t	trigger_edicts;
	link_t	solid_edicts;
} areanode_t;

#define	AREA_DEPTH	4
#define	AREA_NODES	32

static	areanode_t	sv_areanodes[AREA_NODES];
static	int			sv_numareanodes;

/*
===============
SV_CreateAreaNode

===============
*/
areanode_t *SV_CreateAreaNode (int depth, vec3_t mins, vec3_t maxs)
{
	areanode_t	*anode;
	vec3_t		size;
	vec3_t		mins1, maxs1, mins2, maxs2;

	anode = &sv_areanodes[sv_numareanodes];
	sv_numareanodes++;

	ClearLink (&anode->trigger_edicts);
	ClearLink (&anode->solid_edicts);
	
	if (depth == AREA_DEPTH)
	{
		anode->axis = -1;
		anode->children[0] = anode->children[1] = NULL;
		return anode;
	}
	
	VectorSubtract (maxs, mins, size);
	if (size[0] > size[1])
		anode->axis = 0;
	else
		anode->axis = 1;
	
	anode->dist = 0.5 * (maxs[anode->axis] + mins[anode->axis]);
	VectorCopy (mins, mins1);	
	VectorCopy (mins, mins2);	
	VectorCopy (maxs, maxs1);	
	VectorCopy (maxs, maxs2);	
	
	maxs1[anode->axis] = mins2[anode->axis] = anode->dist;
	
	anode->children[0] = SV_CreateAreaNode (depth+1, mins2, maxs2);
	anode->children[1] = SV_CreateAreaNode (depth+1, mins1, maxs1);

	return anode;
}

/*
===============
SV_ClearWorld

===============
*/
void SV_ClearWorld (void)
{
	SV_ShareCollision ();

	memset (sv_areanodes, 0, sizeof(sv_areanodes));
	sv_numareanodes = 0;
	SV_CreateAreaNode (0, sv.worldmodel->mins, sv.worldmodel->maxs);
}


/*
===============
SV_UnlinkEdict

===============
*/
void SV_UnlinkEdict (edict_t *ent)
{
	if (!ent->area.prev)
		return;		// not linked in anywhere
	RemoveLink (&ent->area);
	ent->area.prev = ent->area.next = NULL;
}


/*
What follows l in list, where next did before a touch: that may have taken
either of them out, or put it in another node's list
*/
static link_t *StillNext (link_t *list, link_t *l, link_t *next)
{
	link_t	*at, *after = list;

	if (next == list)
		return next;
	for (at = list->next ; at != list ; at = at->next)
	{
		if (at == next)
			return next;
		if (at == l)
			after = l->next;
	}
	return after;		// or the end: what's left is touched when it next moves
}

/*
====================
SV_ThrownByPad

Whether a player's on one of Quake III's jump pads, and is off the ground for it
====================
*/
static void SV_ThrownByPad (edict_t *pad, edict_t *ent)
{
	if (NUM_FOR_EDICT(ent) > svs.maxclients || !sv.worldmodel->brushes
	|| Collide_Format (sv.worldmodel->brushes) != COLLIDE_QUAKE3
	|| strcmp (pr_strings + pad->v.classname, "trigger_push"))
		return;
	ent->thrown = true;
	ent->v.flags = (int)ent->v.flags & ~FL_ONGROUND;	// or friction would have some of it first
}

/*
====================
SV_KeepVoid

Quake's trigger_hurt goes off for a second once it has hurt someone.  Over the
void of a Quake III arena, the next to fall would go through it and be left
standing underneath.
====================
*/
static void SV_KeepVoid (edict_t *trigger)
{
	eval_t	*damage;

	if (!trigger->free && trigger->v.solid == SOLID_NOT && sv.worldmodel->brushes
	&& Collide_Format (sv.worldmodel->brushes) == COLLIDE_QUAKE3
	&& !strcmp (pr_strings + trigger->v.classname, "trigger_hurt")
	&& (damage = GetEdictFieldValue (trigger, "dmg")) && damage->_float >= 200)
		trigger->v.solid = SOLID_TRIGGER;
}

/*
====================
SV_TouchLinks
====================
*/
void SV_TouchLinks ( edict_t *ent, areanode_t *node )
{
	link_t		*l, *next;
	edict_t		*touch;
	int			old_self, old_other;
	int			receipt;
	unsigned	entgen = 0, touchgen = 0;
	vec3_t		before;

// touch linked edicts
	for (l = node->trigger_edicts.next ; l != &node->trigger_edicts ; l = next)
	{
		next = l->next;
		touch = EDICT_FROM_AREA(l);
		if (touch == ent)
			continue;
		if (!touch->v.touch || touch->v.solid != SOLID_TRIGGER)
			continue;
		if (ent->v.absmin[0] > touch->v.absmax[0]
		|| ent->v.absmin[1] > touch->v.absmax[1]
		|| ent->v.absmin[2] > touch->v.absmax[2]
		|| ent->v.absmax[0] < touch->v.absmin[0]
		|| ent->v.absmax[1] < touch->v.absmin[1]
		|| ent->v.absmax[2] < touch->v.absmin[2] )
			continue;
		if (SV_LootTouch (touch, ent) || SV_Q2Touch (touch, ent) || SV_Q3Touch (touch, ent))
		{
			next = StillNext (&node->trigger_edicts, l, next);
			continue;
		}
		old_self = pr_global_struct->self;
		old_other = pr_global_struct->other;

		// a bot that asked is told where a trigger left it
		receipt = Bot_WantsTriggerReceipts (NUM_FOR_EDICT(ent));
		if (receipt)
		{
			entgen = BotSV_EdictGeneration (NUM_FOR_EDICT(ent));
			touchgen = BotSV_EdictGeneration (NUM_FOR_EDICT(touch));
			VectorCopy (ent->v.origin, before);
		}

		SV_ThrownByPad (touch, ent);
		pr_global_struct->self = EDICT_TO_PROG(touch);
		pr_global_struct->other = EDICT_TO_PROG(ent);
		pr_global_struct->time = sv.time;
		PR_ExecuteProgram (touch->v.touch);

		pr_global_struct->self = old_self;
		pr_global_struct->other = old_other;
		SV_KeepVoid (touch);

		if (receipt)
			SV_BotTouch (ent, touch, entgen, touchgen, before);
		next = StillNext (&node->trigger_edicts, l, next);
	}
	
// recurse down both sides
	if (node->axis == -1)
		return;
	
	if ( ent->v.absmax[node->axis] > node->dist )
		SV_TouchLinks ( ent, node->children[0] );
	if ( ent->v.absmin[node->axis] < node->dist )
		SV_TouchLinks ( ent, node->children[1] );
}


/*
===============
SV_FindTouchedLeafs

===============
*/
void SV_FindTouchedLeafs (edict_t *ent, mnode_t *node)
{
	mplane_t	*splitplane;
	mleaf_t		*leaf;
	int			sides;
	int			leafnum;

	if (node->contents == CONTENTS_SOLID)
		return;
	
// add an efrag if the node is a leaf

	if ( node->contents < 0)
	{
		if (ent->num_leafs >= MAX_ENT_LEAFS)
		{
			// too many to list (a big brush entity across a BSP2 map's
			// small leafs): sent wherever it's looked for, so it's never
			// left out of view
			ent->num_leafs = MAX_ENT_LEAFS + 1;
			return;
		}

		leaf = (mleaf_t *)node;
		leafnum = leaf - sv.worldmodel->leafs - 1;

		ent->leafnums[ent->num_leafs] = leafnum;
		ent->num_leafs++;			
		return;
	}
	
// NODE_MIXED

	splitplane = node->plane;
	sides = BOX_ON_PLANE_SIDE(ent->v.absmin, ent->v.absmax, splitplane);
	
// recurse down the contacted sides
	if (sides & 1)
		SV_FindTouchedLeafs (ent, node->children[0]);
		
	if (sides & 2)
		SV_FindTouchedLeafs (ent, node->children[1]);
}

/*
===============
SV_LinkEdict

===============
*/
void SV_LinkEdict (edict_t *ent, qboolean touch_triggers)
{
	areanode_t	*node;

	if (ent->area.prev)
		SV_UnlinkEdict (ent);	// unlink from old position
		
	if (ent == sv.edicts)
		return;		// don't add the world

	if (ent->free)
		return;

// set the abs box

#ifdef QUAKE2
	if (ent->v.solid == SOLID_BSP && 
	(ent->v.angles[0] || ent->v.angles[1] || ent->v.angles[2]) )
	{	// expand for rotation
		float		max, v;
		int			i;

		max = 0;
		for (i=0 ; i<3 ; i++)
		{
			v =fabs( ent->v.mins[i]);
			if (v > max)
				max = v;
			v =fabs( ent->v.maxs[i]);
			if (v > max)
				max = v;
		}
		for (i=0 ; i<3 ; i++)
		{
			ent->v.absmin[i] = ent->v.origin[i] - max;
			ent->v.absmax[i] = ent->v.origin[i] + max;
		}
	}
	else
#endif
	{
		VectorAdd (ent->v.origin, ent->v.mins, ent->v.absmin);	
		VectorAdd (ent->v.origin, ent->v.maxs, ent->v.absmax);
	}

//
// to make items easier to pick up and allow them to be grabbed off
// of shelves, the abs sizes are expanded
//
	if ((int)ent->v.flags & FL_ITEM)
	{
		ent->v.absmin[0] -= 15;
		ent->v.absmin[1] -= 15;
		ent->v.absmax[0] += 15;
		ent->v.absmax[1] += 15;
	}
	else
	{	// because movement is clipped an epsilon away from an actual edge,
		// we must fully check even when bounding boxes don't quite touch
		ent->v.absmin[0] -= 1;
		ent->v.absmin[1] -= 1;
		ent->v.absmin[2] -= 1;
		ent->v.absmax[0] += 1;
		ent->v.absmax[1] += 1;
		ent->v.absmax[2] += 1;
	}
	
// link to PVS leafs
	ent->num_leafs = 0;
	if (ent->v.modelindex)
		SV_FindTouchedLeafs (ent, sv.worldmodel->nodes);

	if (ent->v.solid == SOLID_NOT)
		return;

// find the first node that the ent's box crosses
	node = sv_areanodes;
	while (1)
	{
		if (node->axis == -1)
			break;
		if (ent->v.absmin[node->axis] > node->dist)
			node = node->children[0];
		else if (ent->v.absmax[node->axis] < node->dist)
			node = node->children[1];
		else
			break;		// crosses the node
	}
	
// link it in	

	if (ent->v.solid == SOLID_TRIGGER)
		InsertLinkBefore (&ent->area, &node->trigger_edicts);
	else
		InsertLinkBefore (&ent->area, &node->solid_edicts);
	
// if touch_triggers, touch all entities at this node and decend for more
	if (touch_triggers)
		SV_TouchLinks ( ent, sv_areanodes );
}



/*
===============================================================================

POINT TESTING IN HULLS

===============================================================================
*/

/*
==================
SV_HullPointContents

==================
*/
int SV_HullPointContents (const hull_t *hull, int num, vec3_t p)
{
	int		contents = Collide_HullContents (hull, num, p);

	if (contents == COLLIDE_BADNODE)
		Sys_Error ("SV_HullPointContents: bad node number");
	return contents;
}


// A Quake III leaf can straddle a liquid surface. Its converted contents
// are an estimate for visibility. Use the original brushes for point tests,
// keeping the hull's sky tag and solid exterior where they exist.
int World_PointContents (model_t *world, vec3_t p)
{
	int bits, contents, leaf;

	if (!world->brushes || Collide_Format (world->brushes) != COLLIDE_QUAKE3)
		return Mod_PointInLeaf (p, world)->contents;

	if (!Collide_WorldContents (world->brushes, p, &bits))
		return CONTENTS_EMPTY;
	contents = Collide_QuakeContents (COLLIDE_QUAKE3, bits);
	if (!world->nodes || contents <= CONTENTS_WATER)
		return contents;
	leaf = Mod_PointInLeaf (p, world)->contents;
	return leaf == CONTENTS_SKY || leaf == CONTENTS_SOLID ? leaf : contents;
}

/*
==================
SV_PointContents

==================
*/
int SV_PointContents (vec3_t p)
{
	int		cont;

	cont = SV_TruePointContents (p);
	if (cont <= CONTENTS_CURRENT_0 && cont >= CONTENTS_CURRENT_DOWN)
		cont = CONTENTS_WATER;
	return cont;
}

int SV_TruePointContents (vec3_t p)
{
	if (sv.worldmodel->brushes && Collide_Format (sv.worldmodel->brushes) == COLLIDE_QUAKE3)
		return World_PointContents (sv.worldmodel, p);
	return SV_HullPointContents (SV_ModelHull (1, sv.worldmodel, 0), 0, p);
}

//===========================================================================

/*
============
SV_TestEntityPosition

This could be a lot more efficient...
============
*/
edict_t	*SV_TestEntityPosition (edict_t *ent)
{
	trace_t	trace;

	trace = SV_Move (ent->v.origin, ent->v.mins, ent->v.maxs, ent->v.origin, 0, ent);
	
	if (trace.startsolid)
		return sv.edicts;
		
	return NULL;
}


/*
===============================================================================

LINE TESTING IN HULLS

===============================================================================
*/

/*
==================
SV_RecursiveHullCheck

Adds to a trace the caller has filled in: Collide_HullCheck's, as the rest of
the engine has it.
==================
*/
qboolean SV_RecursiveHullCheck (const hull_t *hull, int num, float p1f, float p2f, vec3_t p1, vec3_t p2, trace_t *trace)
{
	ctrace_t	c;
	hullcheck_t	check;

	c.allsolid = trace->allsolid;
	c.startsolid = trace->startsolid;
	c.inopen = trace->inopen;
	c.inwater = trace->inwater;
	c.fraction = trace->fraction;
	VectorCopy (trace->endpos, c.endpos);
	VectorCopy (trace->plane.normal, c.normal);
	c.dist = trace->plane.dist;

	check = Collide_HullCheck (hull, num, p1f, p2f, p1, p2, &c);
	if (check == HULL_BAD)
		Sys_Error ("SV_RecursiveHullCheck: bad node number");
	if (check == HULL_BACKUP)
		Con_DPrintf ("backup past 0\n");

	trace->allsolid = c.allsolid;
	trace->startsolid = c.startsolid;
	trace->inopen = c.inopen;
	trace->inwater = c.inwater;
	trace->fraction = c.fraction;
	VectorCopy (c.endpos, trace->endpos);
	VectorCopy (c.normal, trace->plane.normal);
	trace->plane.dist = c.dist;
	return check == HULL_THROUGH;
}

#define	Q3_SKY			0x4			// Quake III's marks on a brush's side
#define	Q3_METALSTEPS	0x1000

// a line against the brushes of the client's map, if it's one of Quake III's
static qboolean TraceBrushes (vec3_t a, vec3_t b, ctrace_t *out)
{
	const cworld_t	*world = cl.worldmodel ? cl.worldmodel->brushes : NULL;
	cquery_t		query;

	if (!world || Collide_Format (world) != COLLIDE_QUAKE3)
		return false;
	memset (&query, 0, sizeof(query));
	VectorCopy (a, query.start);
	VectorCopy (b, query.end);
	query.mask = Collide_Mask (COLLIDE_QUAKE3, CLIP_PROJECTILE);
	return Collide_TraceWorld (world, &query, out);
}

qboolean CL_TraceWorld (vec3_t a, vec3_t b, trace_t *trace)
{
	ctrace_t	c;

	if (!TraceBrushes (a, b, &c))
		return SV_RecursiveHullCheck (cl.worldmodel->hulls, 0, 0, 1, a, b, trace);
	trace->allsolid = c.allsolid;
	trace->startsolid = c.startsolid;
	trace->inopen = c.inopen;
	trace->inwater = c.inwater;
	trace->fraction = c.fraction;
	VectorCopy (c.endpos, trace->endpos);
	VectorCopy (c.normal, trace->plane.normal);
	trace->plane.dist = c.dist;
	return c.fraction == 1 && !c.startsolid;
}

int CL_WallKind (vec3_t a, vec3_t b)
{
	ctrace_t	c;

	if (!TraceBrushes (a, b, &c) || c.startsolid || c.fraction == 1)
		return 0;
	return c.surfaceflags & Q3_SKY ? WALL_SKY : c.surfaceflags & Q3_METALSTEPS ? WALL_METAL : 0;
}


/*
==================
SV_ClipMoveToBrushes

A move against another game's map or one of its own models, by its brushes:
false if the entity isn't one of them.  What stops the move goes by what's
moving, as the map's own game has it.
==================
*/
static qboolean SV_ClipMoveToBrushes (edict_t *ent, vec3_t start, vec3_t mins, vec3_t maxs, vec3_t end, edict_t *mover, trace_t *trace)
{
	cquery_t	query;
	ctrace_t	c;
	cclip_t		clip = CLIP_PROJECTILE;
	int			model = (int)ent->v.modelindex - 1;

	if (!sv_collision || !sv.worldmodel->brushes || ent->v.solid != SOLID_BSP
		|| model < 0 || model >= Collide_NumModels (sv_collision))
		return false;
	if (mover && maxs[0] > mins[0])
	{
		if ((int)mover->v.flags & FL_CLIENT)
			clip = CLIP_PLAYER;
		else if ((int)mover->v.flags & FL_MONSTER)
			clip = CLIP_MONSTER;
	}
	VectorCopy (start, query.start);
	VectorCopy (end, query.end);
	VectorCopy (mins, query.mins);
	VectorCopy (maxs, query.maxs);
	query.mask = Collide_Mask (Collide_Format (sv_collision), clip);
	if (!Collide_TraceModel (sv_collision, model, ent->v.origin, NULL, &query, &c))
		return false;

	trace->allsolid = c.allsolid;
	trace->startsolid = c.startsolid;
	trace->inopen = c.inopen;
	trace->inwater = c.inwater;
	trace->fraction = c.fraction;
	VectorCopy (c.endpos, trace->endpos);
	VectorCopy (c.normal, trace->plane.normal);
	trace->plane.dist = c.dist;
	if (c.fraction < 1 || c.startsolid)
		trace->ent = ent;
	return true;
}

/*
==================
SV_ClipMoveToEntity

Handles selection or creation of a clipping hull, and offseting (and
eventually rotation) of the end points
==================
*/
static trace_t SV_ClipMoveToEntity (edict_t *ent, vec3_t start, vec3_t mins, vec3_t maxs, vec3_t end, edict_t *mover)
{
	trace_t		trace;
	vec3_t		offset;
	vec3_t		start_l, end_l;
	const hull_t	*hull;
	boxhull_t	box;

// fill in a default trace
	memset (&trace, 0, sizeof(trace_t));
	trace.fraction = 1;
	trace.allsolid = true;
	VectorCopy (end, trace.endpos);

	if (SV_ClipMoveToBrushes (ent, start, mins, maxs, end, mover, &trace))
		return trace;

// get the clipping hull
	hull = SV_HullForEntity (ent, mins, maxs, offset, &box);

	VectorSubtract (start, offset, start_l);
	VectorSubtract (end, offset, end_l);

#ifdef QUAKE2
	// rotate start and end into the models frame of reference
	if (ent->v.solid == SOLID_BSP && 
	(ent->v.angles[0] || ent->v.angles[1] || ent->v.angles[2]) )
	{
		vec3_t	a;
		vec3_t	forward, right, up;
		vec3_t	temp;

		AngleVectors (ent->v.angles, forward, right, up);

		VectorCopy (start_l, temp);
		start_l[0] = DotProduct (temp, forward);
		start_l[1] = -DotProduct (temp, right);
		start_l[2] = DotProduct (temp, up);

		VectorCopy (end_l, temp);
		end_l[0] = DotProduct (temp, forward);
		end_l[1] = -DotProduct (temp, right);
		end_l[2] = DotProduct (temp, up);
	}
#endif

// trace a line through the apropriate clipping hull
	SV_RecursiveHullCheck (hull, hull->firstclipnode, 0, 1, start_l, end_l, &trace);

#ifdef QUAKE2
	// rotate endpos back to world frame of reference
	if (ent->v.solid == SOLID_BSP && 
	(ent->v.angles[0] || ent->v.angles[1] || ent->v.angles[2]) )
	{
		vec3_t	a;
		vec3_t	forward, right, up;
		vec3_t	temp;

		if (trace.fraction != 1)
		{
			VectorSubtract (vec3_origin, ent->v.angles, a);
			AngleVectors (a, forward, right, up);

			VectorCopy (trace.endpos, temp);
			trace.endpos[0] = DotProduct (temp, forward);
			trace.endpos[1] = -DotProduct (temp, right);
			trace.endpos[2] = DotProduct (temp, up);

			VectorCopy (trace.plane.normal, temp);
			trace.plane.normal[0] = DotProduct (temp, forward);
			trace.plane.normal[1] = -DotProduct (temp, right);
			trace.plane.normal[2] = DotProduct (temp, up);
		}
	}
#endif

// fix trace up by the offset
	if (trace.fraction != 1)
		VectorAdd (trace.endpos, offset, trace.endpos);

// did we clip the move?
	if (trace.fraction < 1 || trace.startsolid  )
		trace.ent = ent;

	return trace;
}

//===========================================================================

/*
====================
SV_ClipToLinks

Mins and maxs enclose the entire area swept by the move
====================
*/
void SV_ClipToLinks ( areanode_t *node, moveclip_t *clip )
{
	link_t		*l, *next;
	edict_t		*touch;
	trace_t		trace;

// touch linked edicts
	for (l = node->solid_edicts.next ; l != &node->solid_edicts ; l = next)
	{
		next = l->next;
		touch = EDICT_FROM_AREA(l);
		if (touch->v.solid == SOLID_NOT)
			continue;
		if (touch == clip->passedict)
			continue;
		if (touch->v.solid == SOLID_TRIGGER)
			Sys_Error ("Trigger in clipping list");

		if (clip->type == MOVE_NOMONSTERS && touch->v.solid != SOLID_BSP)
			continue;

		if (clip->boxmins[0] > touch->v.absmax[0]
		|| clip->boxmins[1] > touch->v.absmax[1]
		|| clip->boxmins[2] > touch->v.absmax[2]
		|| clip->boxmaxs[0] < touch->v.absmin[0]
		|| clip->boxmaxs[1] < touch->v.absmin[1]
		|| clip->boxmaxs[2] < touch->v.absmin[2] )
			continue;

		if (clip->passedict && clip->passedict->v.size[0] && !touch->v.size[0])
			continue;	// points never interact

	// might intersect, so do an exact clip
		if (clip->trace.allsolid)
			return;
		if (clip->passedict)
		{
		 	if (PROG_TO_EDICT(touch->v.owner) == clip->passedict)
				continue;	// don't clip against own missiles
			if (PROG_TO_EDICT(clip->passedict->v.owner) == touch)
				continue;	// don't clip against owner
		}

		if ((int)touch->v.flags & FL_MONSTER)
			trace = SV_ClipMoveToEntity (touch, clip->start, clip->mins2, clip->maxs2, clip->end, clip->passedict);
		else
			trace = SV_ClipMoveToEntity (touch, clip->start, clip->mins, clip->maxs, clip->end, clip->passedict);
		if (trace.allsolid || trace.startsolid ||
		trace.fraction < clip->trace.fraction)
		{
			trace.ent = touch;
		 	if (clip->trace.startsolid)
			{
				clip->trace = trace;
				clip->trace.startsolid = true;
			}
			else
				clip->trace = trace;
		}
		else if (trace.startsolid)
			clip->trace.startsolid = true;
	}
	
// recurse down both sides
	if (node->axis == -1)
		return;

	if ( clip->boxmaxs[node->axis] > node->dist )
		SV_ClipToLinks ( node->children[0], clip );
	if ( clip->boxmins[node->axis] < node->dist )
		SV_ClipToLinks ( node->children[1], clip );
}


/*
==================
SV_MoveBounds
==================
*/
void SV_MoveBounds (vec3_t start, vec3_t mins, vec3_t maxs, vec3_t end, vec3_t boxmins, vec3_t boxmaxs)
{
#if 0
// debug to test against everything
boxmins[0] = boxmins[1] = boxmins[2] = -9999;
boxmaxs[0] = boxmaxs[1] = boxmaxs[2] = 9999;
#else
	int		i;
	
	for (i=0 ; i<3 ; i++)
	{
		if (end[i] > start[i])
		{
			boxmins[i] = start[i] + mins[i] - 1;
			boxmaxs[i] = end[i] + maxs[i] + 1;
		}
		else
		{
			boxmins[i] = end[i] + mins[i] - 1;
			boxmaxs[i] = start[i] + maxs[i] + 1;
		}
	}
#endif
}

/*
==================
SV_Move
==================
*/
trace_t SV_Move (vec3_t start, vec3_t mins, vec3_t maxs, vec3_t end, int type, edict_t *passedict)
{
	moveclip_t	clip;
	int			i;

	memset ( &clip, 0, sizeof ( moveclip_t ) );

// clip to world
	clip.trace = SV_ClipMoveToEntity ( sv.edicts, start, mins, maxs, end, passedict );

	clip.start = start;
	clip.end = end;
	clip.mins = mins;
	clip.maxs = maxs;
	clip.type = type;
	clip.passedict = passedict;

	if (type == MOVE_MISSILE)
	{
		for (i=0 ; i<3 ; i++)
		{
			clip.mins2[i] = -15;
			clip.maxs2[i] = 15;
		}
	}
	else
	{
		VectorCopy (mins, clip.mins2);
		VectorCopy (maxs, clip.maxs2);
	}
	
// create the bounding box of the entire move
	SV_MoveBounds ( start, clip.mins2, clip.maxs2, end, clip.boxmins, clip.boxmaxs );

// clip to entities
	SV_ClipToLinks ( sv_areanodes, &clip );

	return clip.trace;
}

