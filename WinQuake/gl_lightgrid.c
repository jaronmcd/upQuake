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
gl_lightgrid.c -- models lit by the grid a Quake III map keeps its light in:
so much from all round and so much from one way, at places 64 units apart
and 128 up.

Its own models are lit as id's renderer lights them (tr_light.c).  With
enhanced lighting (r_modellight) those of any game are, places a wall hides
from the model are left out, and what that changes comes in over a moment
(r_modelblend).  The bots see by the grid as it is (sv_botglue.c).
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

typedef struct
{
	uintptr_t	key;
	unsigned	map;
	double		time;
	vec3_t		at, looked;			// where it was last lit, and last looked for walls
	int			cell, hidden;
	gridlight_t	light;
} gridmodel_t;

extern cvar_t	r_enhancedlighting, r_modellight, r_modelblend;

static gridmodel_t	*models;

qboolean R_GridEnhanced (void)
{
	return cl.worldmodel && cl.worldmodel->quake3 && ENHANCED (r_enhancedlighting) && r_modellight.value;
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

	Quake3_LightPast (cl.worldmodel->quake3, p, hidden, out->ambient, out->directed, out->towards);
	for (i=0 ; i<3 ; i++)
	{
		out->ambient[i] /= 255;
		out->directed[i] /= 255;
	}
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
	int			i, cell, lit;
	qboolean	afresh;

	lit = Quake3_LightCorners (scene, p, corners, &cell);
	if (!models)
		models = calloc (GRID_SLOTS, sizeof(*models));
	if (!key || !models)
	{
		Sample (p, Hidden (p, lit, corners), out);
		return;
	}
	m = &models[(unsigned)((key >> 4) * 2654435761u) % GRID_SLOTS];
	passed = cl.time - m->time;
	VectorSubtract (p, m->at, d);
	afresh = m->key != key || m->map != map || passed < 0 || passed > GRID_UNSEEN || DotProduct (d, d) > GRID_JUMP * GRID_JUMP;
	VectorSubtract (p, m->looked, d);
	if (afresh || m->cell != cell || DotProduct (d, d) > GRID_MOVE * GRID_MOVE)
	{
		m->hidden = Hidden (p, lit, corners);
		m->cell = cell;
		VectorCopy (p, m->looked);
	}
	Sample (p, m->hidden, &now);
	part = afresh || !r_modelblend.value ? 1 : 1 - expf (-passed / GRID_BLEND);
	for (i=0 ; i<3 ; i++)
	{
		m->light.ambient[i] += (now.ambient[i] - m->light.ambient[i]) * part;
		m->light.directed[i] += (now.directed[i] - m->light.directed[i]) * part;
		m->light.towards[i] += (now.towards[i] - m->light.towards[i]) * part;
	}
	if (part == 1)
		m->light = now;
	m->key = key;
	m->map = map;
	m->time = cl.time;
	VectorCopy (p, m->at);
	*out = m->light;
}

/*
================
R_GridLight

The light on a model at p, 1 being all of its own color: false where the
map isn't Quake III's.  Dynamic lights are in it, turning the way it comes
from toward them as id's do; but not with a key of 0, for what keeps the
light it's given long after they've gone
================
*/
qboolean R_GridLight (uintptr_t key, vec3_t p, gridlight_t *out)
{
	dlight_t	*dl;
	vec3_t		way, off;
	float		dist, more, near, color;
	int			i, k;

	if (!cl.worldmodel->quake3)
		return false;
	if (R_GridEnhanced ())
		Enhanced (key, p, out);
	else
		Sample (p, 0, out);
	for (i=0 ; i<3 ; i++)
		out->ambient[i] = out->ambient[i] * GRID_AMBIENT + GRID_LEAST;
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
		near = dist < DLIGHT_NEAR ? 1 - dist / DLIGHT_NEAR : 0;
		for (k=0 ; k<3 ; k++)
		{
			color = more * (dl->color[0] || dl->color[1] || dl->color[2] ? dl->color[k] : 1);
			out->ambient[k] += color * near;
			out->directed[k] += color * (1 - near);
		}
		VectorMA (way, more * (1 - near), off, way);
	}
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
