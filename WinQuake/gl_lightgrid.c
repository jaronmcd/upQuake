/*
Copyright (C) 2026 the upQuake developers

This program is free software; you can redistribute it and/or
modify it under the terms of the GNU General Public License
as published by the Free Software Foundation; either version 2
of the License, or (at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.

See the GNU General Public License for more details.

*/
/*
gl_lightgrid.c -- models lit from the way a Quake II or III map's light comes.

A Quake III map keeps its light in a grid: so much from all round and so much
from one way, at places 64 units apart and 128 up.

Its own models are lit as id's renderer lights them (tr_light.c).  With
enhanced lighting (r_modellight) those of any game are, places a wall hides
from the model are left out, and what that changes comes in over a moment
(r_modelblend).  The grid is then the one worked out with the walls' new light
(gl_quake3bake.c).  The bots see by the map's own (sv_botglue.c).

A Quake II map has only its faces' light, and its models take the floor's.
With enhanced lighting the lamps that lit it (maplight.h) say which way that
comes from: of what the floor under a model has, the part that the lamps in
sight give it is theirs, and the rest comes from all round.  So a model's
light is still the map's own, never the lamps' on top of it.
*/

#include "quakedef.h"
#include "map_quake3.h"

#define	GRID_SLOTS		1024
#define	GRID_MOVE		8			// what's hidden is looked for again this far on
#define	GRID_JUMP		64			// moved this far at once, or unseen this long, it's lit afresh
#define	GRID_UNSEEN		0.25f
#define	GRID_BLEND		0.06f		// seconds for most of a change to come in
#define	GRID_NUDGE		32			// q3map lights a place in a wall from the open this near it
#define	GRID_AMBIENT	0.6f		// id's r_ambientScale
#define	GRID_LEAST		(32 / 255.0f)
#define	DLIGHT_FULL		200			// a dynamic light this far inside its reach is all of a model's own color
#define	DLIGHT_NEAR		64			// nearer than this it's more and more all round

#define	LAMPS_MOST		24			// how many can light a model,
#define	LAMPS_TRIED		48			// ...and how many are looked for
#define	LAMP_LEAST		0.5f		// of 255: weaker than this it's left to the rest
#define	LAMP_FULL		160.0f		// a map's light, of 255, that shows all of a model's own color
#define	LAMP_AMBIENT	0.25f		// how much of the floor's comes from all round at least
#define	LAMP_DARK		0.04f
#define	LAMP_DARKGUN	0.12f

typedef struct
{
	const maplamp_t	*lamp;
	vec3_t		way, here, floor;	// the way to it, and what it gives the model and the floor there
} nearlamp_t;

typedef struct
{
	msurface_t	*floor;				// the one under it, NULL for none
	int			ds, dt, num;
	nearlamp_t	lamps[LAMPS_MOST];
} nearlamps_t;

typedef struct
{
	uintptr_t	key;
	unsigned	map, changes;		// changes: of the walls' light, by R_Quake3BakeChanges
	double		time;
	vec3_t		at, looked;			// where it was last lit, and last looked for walls
	int			cell, hidden;
	gridlight_t	light;
	nearlamps_t	*near;				// a Quake II map's
} gridmodel_t;

extern cvar_t	r_enhancedlighting, r_modellight, r_modelblend, r_lit;

static gridmodel_t	*models;

qboolean R_GridEnhanced (void)
{
	return cl.worldmodel && (cl.worldmodel->quake3 || (cl.worldmodel->light.numlamps && cl.worldmodel->brushes && !E_Bakes ())) && ENHANCED (r_enhancedlighting) && r_modellight.value;
}

// which of the places round p, a bit each, have a wall between them and it
static int Hidden (vec3_t p, int lit, float (*corners)[3])
{
	const cworld_t	*world = cl.worldmodel->brushes;
	cquery_t	query;
	ctrace_t	tr;
	vec3_t		left;
	int			i, contents, hidden = 0;

	if (!world)
		return 0;
	memset (&query, 0, sizeof(query));
	query.mask = Collide_Mask (Collide_Format (world), CLIP_SIGHT);
	VectorCopy (p, query.start);
	for (i=0 ; i<8 ; i++)
	{
		if (!(lit & 1<<i))
			continue;
		VectorCopy (corners[i], query.end);
		if (!Collide_TraceWorld (world, &query, &tr) || tr.startsolid)
			return 0;
		if (tr.fraction == 1)
			continue;
		VectorSubtract (corners[i], tr.endpos, left);
		if (Length (left) > GRID_NUDGE || !Collide_WorldContents (world, corners[i], &contents)
			|| Collide_QuakeContents (Collide_Format (world), contents) != CONTENTS_SOLID)
			hidden |= 1<<i;
	}
	return hidden;
}

static void Sample (vec3_t p, int hidden, gridlight_t *out)
{
	int		i;

	R_Quake3BakeLight (p, hidden, out->ambient, out->directed, out->towards);
	for (i=0 ; i<3 ; i++)
	{
		out->ambient[i] /= 255;
		out->directed[i] /= 255;
	}
	out->lamp = 1 / 255.0f;
}

static qboolean InSight (const vec3_t from, const vec3_t to)
{
	const cworld_t	*world = cl.worldmodel->brushes;
	cquery_t	query;
	ctrace_t	tr;

	memset (&query, 0, sizeof(query));
	query.mask = Collide_Mask (Collide_Format (world), CLIP_SIGHT);
	VectorCopy (from, query.start);
	VectorCopy (to, query.end);
	return Collide_TraceWorld (world, &query, &tr) && !tr.startsolid && tr.fraction == 1;
}

// each lamp's leaf, for what can be seen from where: NULL for one in a wall
static mleaf_t **LampLeafs (unsigned map)
{
	static mleaf_t	**leafs;
	static unsigned	of;
	const maplight_t	*light = &cl.worldmodel->light;
	vec3_t		p;
	int			i;

	if (leafs && of == map)
		return leafs;
	free (leafs);
	leafs = malloc (light->numlamps * sizeof(*leafs));
	for (i=0 ; leafs && i<light->numlamps ; i++)
	{
		VectorCopy (light->lamps[i].origin, p);
		leafs[i] = Mod_PointInLeaf (p, cl.worldmodel);
		if (leafs[i]->contents == CONTENTS_SOLID)
			leafs[i] = NULL;
	}
	of = map;
	return leafs;
}

// the floor under p, and the strongest lamps in sight of it
static void FindLamps (vec3_t p, unsigned map, nearlamps_t *out)
{
	extern mplane_t		*lightplane;
	extern vec3_t		lightspot;
	extern msurface_t	*lightsurf;
	extern int			lightds, lightdt;
	mplane_t	*plane = lightplane;
	msurface_t	*surf = lightsurf;
	int			ds = lightds, dt = lightdt;
	const maplight_t	*light = &cl.worldmodel->light;
	struct {float much; int lamp; vec3_t way, color;} best[LAMPS_TRIED];
	mleaf_t		**leafs = LampLeafs (map);
	byte		*pvs = Mod_LeafPVS (Mod_PointInLeaf (p, cl.worldmodel), cl.worldmodel);
	nearlamp_t	*l;
	vec3_t		spot, way, color, normal, onfloor;
	float		much;
	int			i, k, num = 0;

	// what's asked for the floor last is wanted by others (R_AliasLighting)
	VectorCopy (lightspot, spot);
	R_LightPoint (p);
	out->floor = lightsurf;
	out->ds = lightds;
	out->dt = lightdt;
	out->num = 0;
	if (lightsurf)
	{
		VectorScale (lightplane->normal, lightplane->normal[2] < 0 ? -1 : 1, normal);
		VectorAdd (lightspot, normal, onfloor);
	}
	VectorCopy (spot, lightspot);
	lightplane = plane;
	lightsurf = surf;
	lightds = ds;
	lightdt = dt;

	for (i=0 ; leafs && i<light->numlamps ; i++)
	{
		if (!leafs[i])
			continue;
		k = leafs[i] - cl.worldmodel->leafs - 1;
		if (k < 0 || !(pvs[k>>3] & 1<<(k&7)))
			continue;
		MapLight_Lamp (&light->lamps[i], p, NULL, way, color);
		much = (color[0] + color[1] + color[2]) / 3;
		if (much < LAMP_LEAST || (num == LAMPS_TRIED && much <= best[num-1].much))
			continue;
		k = num < LAMPS_TRIED ? num++ : num - 1;
		for ( ; k && best[k-1].much < much ; k--)
			best[k] = best[k-1];
		best[k].much = much;
		best[k].lamp = i;
		VectorCopy (way, best[k].way);
		VectorCopy (color, best[k].color);
	}
	for (i=0 ; i<num && out->num<LAMPS_MOST ; i++)
	{
		l = &out->lamps[out->num];
		l->lamp = &light->lamps[best[i].lamp];
		if (!InSight (p, l->lamp->origin))
			continue;
		VectorCopy (best[i].way, l->way);
		VectorCopy (best[i].color, l->here);
		VectorCopy (vec3_origin, l->floor);
		if (out->floor)
		{
			MapLight_Lamp (l->lamp, onfloor, normal, way, l->floor);
			if ((l->floor[0] || l->floor[1] || l->floor[2]) && !InSight (onfloor, l->lamp->origin))
			{
				VectorCopy (vec3_origin, l->floor);
			}
		}
		out->num++;
	}
}

// the light there now, as their styles have it
static void LampLight (nearlamps_t *near, gridlight_t *out)
{
	nearlamp_t	*l;
	vec3_t		here = {0, 0, 0}, onfloor = {0, 0, 0}, way = {0, 0, 0}, floor;
	int			scales[MAPLIGHT_STYLES], sums[3], i, k, grey;
	float		style, much, total = 0, given, has, part = 1, oneway;

	for (i=0, l=near->lamps ; i<near->num ; i++, l++)
	{
		style = d_lightstylevalue[l->lamp->style] / 256.0f;
		much = (l->here[0] + l->here[1] + l->here[2]) / 3 * style;
		total += much;
		VectorMA (way, much, l->way, way);
		VectorMA (here, style, l->here, here);
		VectorMA (onfloor, style, l->floor, onfloor);
	}
	if (near->floor)
	{
		MapLight_Scales (&near->floor->light, d_lightstylevalue, scales);
		grey = MapLight_At (&near->floor->light, scales, near->ds, near->dt, sums);
		for (k=0 ; k<3 ; k++)
			floor[k] = near->floor->light.color ? sums[k] / 256.0f : grey;
		given = onfloor[0] + onfloor[1] + onfloor[2];
		has = floor[0] + floor[1] + floor[2];
		if (given > has)			// there's less of it than they'd give
			part = has / given;
	}
	else
	{
		VectorScale (here, LAMP_AMBIENT, floor);
	}
	// what comes from opposite ways is as good as from all round
	oneway = VectorNormalize (way);
	oneway = total > 0 ? fminf (oneway / total, 1) : 0;
	for (k=0 ; k<3 ; k++)
	{
		out->ambient[k] = fmaxf (floor[k] - onfloor[k] * part, floor[k] * LAMP_AMBIENT) + here[k] * part * (1 - oneway) / 4;
		out->directed[k] = here[k] * part * oneway;
	}
	if (!r_lit.value)
	{
		out->ambient[0] = out->ambient[1] = out->ambient[2] = (out->ambient[0] + out->ambient[1] + out->ambient[2]) / 3;
		out->directed[0] = out->directed[1] = out->directed[2] = (out->directed[0] + out->directed[1] + out->directed[2]) / 3;
	}
	// one too bright to show keeps its color, as the map's own light does
	for (k=0, much=LAMP_FULL ; k<3 ; k++)
		much = fmaxf (much, out->ambient[k]);
	VectorScale (out->ambient, 1 / much, out->ambient);
	VectorScale (out->directed, 1 / LAMP_FULL, out->directed);
	for (k=0, much=1 ; k<3 ; k++)
		if (out->ambient[k] + out->directed[k] > 1)
			much = fminf (much, (1 - out->ambient[k]) / out->directed[k]);
	VectorScale (out->directed, much, out->directed);
	out->lamp = part * much / LAMP_FULL;
	VectorCopy (way, out->towards);
}

// key tells one model's from another's, by 16 or more; 0 for what's lit once
static void Enhanced (uintptr_t key, vec3_t p, gridlight_t *out)
{
	const q3scene_t	*scene = cl.worldmodel->quake3;
	unsigned	map = cl.worldmodel->brushes ? Collide_Serial (cl.worldmodel->brushes) : 0;
	float		corners[8][3], part, passed;
	gridmodel_t	*m;
	gridlight_t	now;
	vec3_t		d;
	int			i, cell = 0, lit = 0;
	qboolean	afresh;
	static nearlamps_t	once;

	if (scene)
		lit = Quake3_LightCorners (scene, p, corners, &cell);
	if (!models)
		models = calloc (GRID_SLOTS, sizeof(*models));
	m = key && models ? &models[(unsigned)((key >> 4) * 2654435761u) % GRID_SLOTS] : NULL;
	if (m && !scene && !m->near)
		m->near = malloc (sizeof(*m->near));
	if (!m || (!scene && !m->near))
	{
		if (scene)
			Sample (p, Hidden (p, lit, corners), out);
		else
		{
			FindLamps (p, map, &once);
			LampLight (&once, out);
		}
		return;
	}
	passed = cl.time - m->time;
	VectorSubtract (p, m->at, d);
	afresh = m->key != key || m->map != map || passed < 0 || passed > GRID_UNSEEN || DotProduct (d, d) > GRID_JUMP * GRID_JUMP;
	VectorSubtract (p, m->looked, d);
	if (afresh || m->cell != cell || DotProduct (d, d) > GRID_MOVE * GRID_MOVE)
	{
		if (scene)
			m->hidden = Hidden (p, lit, corners);
		else
			FindLamps (p, map, m->near);
		m->cell = cell;
		VectorCopy (p, m->looked);
	}
	if (scene)
		Sample (p, m->hidden, &now);
	else
		LampLight (m->near, &now);
	// new light on the walls is on the models at once, paused or not: it has its own fade
	part = afresh || !r_modelblend.value || m->changes != R_Quake3BakeChanges () ? 1 : 1 - expf (-passed / GRID_BLEND);
	for (i=0 ; i<3 ; i++)
	{
		m->light.ambient[i] += (now.ambient[i] - m->light.ambient[i]) * part;
		m->light.directed[i] += (now.directed[i] - m->light.directed[i]) * part;
		m->light.towards[i] += (now.towards[i] - m->light.towards[i]) * part;
	}
	m->light.lamp += (now.lamp - m->light.lamp) * part;
	if (part == 1)
		m->light = now;
	m->key = key;
	m->map = map;
	m->changes = R_Quake3BakeChanges ();
	m->time = cl.time;
	VectorCopy (p, m->at);
	*out = m->light;
}

/*
================
R_GridLight

The light on a model at p, 1 being all of its own color: false where the
map isn't Quake III's, nor Quake II's with enhanced lighting.  Dynamic lights are in it, turning the way it comes
from toward them as id's do; but not with a key of 0, for what keeps the
light it's given long after they've gone
================
*/
qboolean R_GridLight (uintptr_t key, vec3_t p, gridlight_t *out)
{
	dlight_t	*dl;
	vec3_t		way, off;
	float		dist, more, near, color, dark;
	int			i, k;
	qboolean	lamps;

	// on a Quake II map that's baked, only Quake III's models ask: the rest have the bake's
	lamps = R_GridEnhanced () || (cl.worldmodel->brushes && cl.worldmodel->light.numlamps && E_Active () && r_modellight.value);
	if (!cl.worldmodel->quake3 && !lamps)
		return false;
	if (lamps)
		Enhanced (key, p, out);
	else
		Sample (p, 0, out);
	if (key == (uintptr_t)&cl.viewent)
		out->lamp = 0;		// the gun in hand would be in its own player's shadow
	dark = key == (uintptr_t)&cl.viewent ? LAMP_DARKGUN : LAMP_DARK;
	dark = fmaxf (dark - fmaxf (out->ambient[0], fmaxf (out->ambient[1], out->ambient[2])), 0);
	for (i=0 ; i<3 ; i++)
		if (cl.worldmodel->quake3)
			out->ambient[i] = out->ambient[i] * GRID_AMBIENT + GRID_LEAST;
		else
			out->ambient[i] += dark;
	VectorNormalize (out->towards);
	VectorScale (out->towards, Length (out->directed), way);
	for (i=0, dl=cl_dlights ; i<MAX_DLIGHTS && key ; i++, dl++)
	{
		if (dl->die < cl.time || !dl->radius)
			continue;
		VectorSubtract (dl->origin, p, off);
		dist = VectorNormalize (off);
		more = (dl->radius - dist) / DLIGHT_FULL;
		if (more <= 0)
			continue;
		more *= R_ModelFlash (key, dl, p) * R_ForeignScale ();
		near = dist < DLIGHT_NEAR ? 1 - dist / DLIGHT_NEAR : 0;
		for (k=0 ; k<3 ; k++)
		{
			color = more * (dl->color[0] || dl->color[1] || dl->color[2] ? dl->color[k] : 1);
			out->ambient[k] += color * near;
			out->directed[k] += color * (1 - near);
		}
		VectorMA (way, more * (1 - near), off, way);
	}
	if (key && R_BounceAt (key, p, off))
		for (i=0 ; i<3 ; i++)
			out->ambient[i] = powf (powf (out->ambient[i], 2.2f) + off[i], 1 / 2.2f);
	for (i=0 ; i<3 ; i++)
		out->ambient[i] = fminf (out->ambient[i], 1);
	if (VectorNormalize (way))
	{
		VectorCopy (way, out->towards);
	}
	else if (!DotProduct (out->towards, out->towards))
		out->towards[2] = 1;
	return true;
}

// on a face turned n
void R_GridShade (const gridlight_t *light, const vec3_t n, vec3_t out, qboolean most)
{
	float	facing = DotProduct (n, light->towards);
	int		i;

	for (i=0 ; i<3 ; i++)
	{
		out[i] = light->ambient[i] + (facing > 0 ? light->directed[i] * facing : 0);
		if (most && out[i] > 1)
			out[i] = 1;
	}
}
