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
// gl_bouncemap.c -- what light bounces among on Quake II's and III's maps
//
// Light bouncing from what moves (gl_bounce.c) asks what a ray strikes, and
// lights samples that know how far they see each way.  On Quake's maps the
// bake has both (gl_enhance.c).  These maps aren't, or not there, so both are made
// here, from what's drawn of them: every triangle that stops light, in a
// tree of boxes for each of the map's models, and a sample for every other
// texel of a face's lightmap, each way, or for each corner of one of Quake
// III's that has none.
//
// That's a second or so of work, done in the background once a map's shown
// with the light on: till it's done, nothing bounces.  The threads read the
// map, so they're stopped before it goes (R_BounceStop).

#include "quakedef.h"
#include "map_quake3.h"
#include <SDL.h>

#undef	min
#undef	max
#define	min(a,b)	((a) < (b) ? (a) : (b))
#define	max(a,b)	((a) > (b) ? (a) : (b))

#define	bound(a,b,c)	((b) < (a) ? (a) : (b) > (c) ? (c) : (b))
#define	VectorNegate(a,b)	((b)[0]=-(a)[0],(b)[1]=-(a)[1],(b)[2]=-(a)[2])

#define	FACE_LIFT		2.0f		// how far off a face its samples look out from
#define	FACE_INSET		0.02f		// ...and how much of the way in from its triangle's edge, to its middle
#define	SEEN_FARTHEST	2048.0f		// as far as a sample looks: well past what a place lit reaches
#define	TREE_LEAF		4
#define	TREE_DEEP		64
#define	MAX_THREADS		6
#define	MAX_MOVERS		256

typedef struct
{
	vec3_t	a, ab, ac, normal;		// its normal the way it faces: a ray from behind strikes it too
	int		color;					// in colors: -1 for sky, that stops a ray and gives nothing back
	int		twosided;
	int		surface, corner;		// which of a Quake III map's, and where its indexes start in that
} tri_t;

typedef struct
{
	vec3_t	mins, maxs;
	int		first, count;			// its triangles; or count 0, and first the second of its halves, the other right after it
} treenode_t;

typedef struct
{
	brushpose_t	pose;
	int			model;
	vec3_t		mins, maxs;
} mapmover_t;

static struct
{
	model_t			*map;
	bounceface_t	*faces;
	int				numfaces;
	tri_t			*tris;
	int				numtris;
	vec3_t			*colors;
	int				numcolors;
	int				(*models)[2];		// each one's first triangle and how many
	int				nummodels;
	treenode_t		*nodes;
	int				*roots, numnodes;	// each model's, -1 for one with nothing in it
	SDL_Thread		*thread;
	SDL_atomic_t	cancel, done, next;
	qboolean		ready, failed;
	double			took;
} made;

static mapmover_t	movers[MAX_MOVERS];
static int			nummovers, moverof[MAX_MOVERS], nearby[MAX_MOVERS], numnearby;

/*
==============================================================================

THE TREE

==============================================================================
*/

static void TriBounds (const tri_t *t, vec3_t mins, vec3_t maxs)
{
	int		i;
	float	b, c;

	for (i=0 ; i<3 ; i++)
	{
		b = t->a[i] + t->ab[i];
		c = t->a[i] + t->ac[i];
		mins[i] = min (mins[i], min (t->a[i], min (b, c)));
		maxs[i] = max (maxs[i], max (t->a[i], max (b, c)));
	}
}

static float TriMiddle (const tri_t *t, int axis)
{
	return t->a[axis] + (t->ab[axis] + t->ac[axis]) / 3;
}

static void Split (int node, int first, int count, int deep)
{
	treenode_t	*n = &made.nodes[node];
	tri_t		*t = made.tris + first, swap;
	vec3_t		mins, maxs;
	float		m;
	int			i, k, axis, half;

	for (k=0 ; k<3 ; k++)
	{
		n->mins[k] = mins[k] = 1e30f;
		n->maxs[k] = maxs[k] = -1e30f;
	}
	for (i=0 ; i<count ; i++)
	{
		TriBounds (&t[i], n->mins, n->maxs);
		for (k=0 ; k<3 ; k++)
		{
			m = TriMiddle (&t[i], k);
			mins[k] = min (mins[k], m);
			maxs[k] = max (maxs[k], m);
		}
	}
	n->first = first;
	n->count = count;
	axis = maxs[1] - mins[1] > maxs[0] - mins[0];
	if (maxs[2] - mins[2] > maxs[axis] - mins[axis])
		axis = 2;
	if (count <= TREE_LEAF || deep >= TREE_DEEP - 2 || maxs[axis] - mins[axis] < 0.01f)
		return;
	m = (mins[axis] + maxs[axis]) / 2;
	for (i=half=0 ; i<count ; i++)
		if (TriMiddle (&t[i], axis) < m)
		{
			swap = t[i];
			t[i] = t[half];
			t[half++] = swap;
		}
	if (!half || half == count)
		return;
	k = made.numnodes;
	made.numnodes += 2;
	n->first = k;
	n->count = 0;
	Split (k, first, half, deep + 1);
	Split (k + 1, first + half, count - half, deep + 1);
}

static qboolean MeetsBox (const treenode_t *n, const vec3_t start, const vec3_t over, float most)
{
	float	from = 0, to = most, a, b;
	int		i;

	for (i=0 ; i<3 ; i++)
	{
		a = (n->mins[i] - 0.1f - start[i]) * over[i];
		b = (n->maxs[i] + 0.1f - start[i]) * over[i];
		from = max (from, min (a, b));
		to = min (to, max (a, b));
	}
	return from <= to;
}

// whether a triangle's in a ray's way, nearer than most: how much of the way it is, then
static inline qboolean Meets (const tri_t *t, const vec3_t start, const vec3_t d, float *most)
{
	vec3_t	p, q, s;
	float	det, u, v, w;

	CrossProduct ((float *)d, (float *)t->ac, p);
	det = DotProduct (t->ab, p);
	if (fabsf (det) < 1e-7f)
		return false;
	VectorSubtract (start, t->a, s);
	u = DotProduct (s, p) / det;
	if (u < -1e-4f || u > 1 + 1e-4f)
		return false;
	CrossProduct (s, (float *)t->ab, q);
	v = DotProduct (d, q) / det;
	if (v < -1e-4f || u + v > 1 + 1e-4f)
		return false;
	w = DotProduct (t->ac, q) / det;
	if (w < 0 || w >= *most)
		return false;
	*most = w;
	return true;
}

// how much of the way it gets, 1 for all of it, and what it struck.  With
// any, whatever's in the way will do
static const tri_t *TraceTree (int root, const vec3_t start, const vec3_t end, float *part, qboolean any)
{
	const treenode_t	*n;
	tri_t	*t, *best = NULL;
	vec3_t	d, over;
	float	most = *part;
	int		stack[TREE_DEEP * 2], num = 0, i;

	if (root < 0)
		return NULL;
	VectorSubtract (end, start, d);
	for (i=0 ; i<3 ; i++)
		over[i] = fabsf (d[i]) > 1e-8f ? 1 / d[i] : d[i] < 0 ? -1e8f : 1e8f;
	stack[num++] = root;
	while (num)
	{
		n = &made.nodes[stack[--num]];
		if (!MeetsBox (n, start, over, most))
			continue;
		if (!n->count)
		{
			stack[num++] = n->first;
			stack[num++] = n->first + 1;
			continue;
		}
		for (i=0, t=made.tris+n->first ; i<n->count ; i++, t++)
		{
			if (!Meets (t, start, d, &most))
				continue;
			best = t;
			if (any)
				goto done;
		}
	}
done:
	*part = most;
	return best;
}

/*
==============================================================================

WHERE EACH FACE'S SAMPLES ARE

==============================================================================
*/

static void AddTri (const float *a, const float *b, const float *c, int color, int twosided, const float *facing, int surface, int corner)
{
	tri_t	*t = &made.tris[made.numtris];
	int		i;

	for (i=0 ; i<3 ; i++)
	{
		t->a[i] = a[i];
		t->ab[i] = b[i] - a[i];
		t->ac[i] = c[i] - a[i];
	}
	CrossProduct (t->ab, t->ac, t->normal);
	if (VectorNormalize (t->normal) < 1e-4f)
		return;
	if (DotProduct (t->normal, facing) < 0)
		VectorNegate (t->normal, t->normal);
	t->color = color;
	t->twosided = twosided;
	t->surface = surface;
	t->corner = corner;
	made.numtris++;
}

static qboolean Counts (const bounceface_t *f, int s, int t)
{
	return f->list || ((!(s & 1) || s == f->width - 1) && (!(t & 1) || t == f->height - 1));
}

// where a triangle has a texel, or is nearest it: how far out of it that is
static float InTri (const q3vert_t *const v[3], float s, float t, float part[3])
{
	float	ax = v[1]->light[0] - v[0]->light[0], ay = v[1]->light[1] - v[0]->light[1];
	float	bx = v[2]->light[0] - v[0]->light[0], by = v[2]->light[1] - v[0]->light[1];
	float	px = s - v[0]->light[0], py = t - v[0]->light[1], det = ax * by - ay * bx;
	float	ex, ey, x, d, best = 1e30f;
	int		i, j;

	if (fabsf (det) > 1e-12f)
	{
		part[1] = (px * by - py * bx) / det;
		part[2] = (ax * py - ay * px) / det;
		part[0] = 1 - part[1] - part[2];
		if (part[0] >= 0 && part[1] >= 0 && part[2] >= 0)
			return 0;
	}
	for (i=0 ; i<3 ; i++)
	{
		j = (i + 1) % 3;
		ex = v[j]->light[0] - v[i]->light[0];
		ey = v[j]->light[1] - v[i]->light[1];
		px = s - v[i]->light[0];
		py = t - v[i]->light[1];
		x = ex * ex + ey * ey;
		x = x > 0 ? bound (0, (px * ex + py * ey) / x, 1) : 0;
		d = (px - ex * x) * (px - ex * x) + (py - ey * x) * (py - ey * x);
		if (d < best)
		{
			best = d;
			part[i] = 1 - x;
			part[j] = x;
			part[(i + 2) % 3] = 0;
		}
	}
	return best;
}

static void Place (const q3vert_t *const v[3], const float part[3], float *point, float *normal)
{
	vec3_t	n = {0, 0, 0};
	int		i, k;
	float	p;

	VectorCopy (n, point);
	for (i=0 ; i<3 ; i++)
	{
		p = part[i] * (1 - FACE_INSET) + FACE_INSET / 3;
		for (k=0 ; k<3 ; k++)
		{
			point[k] += v[i]->xyz[k] * p;
			n[k] += v[i]->normal[k] * p;
		}
	}
	if (VectorNormalize (n) < 0.01f)
		n[2] = 1;
	for (k=0 ; k<3 ; k++)
	{
		point[k] += n[k] * FACE_LIFT;
		normal[k] = n[k];
	}
}

// where a surface of Quake III's has a place in its page, in texels, or the place in it nearest that, for which it's false
qboolean R_BounceMapPlace (int index, float s, float t, vec3_t point, vec3_t normal)
{
	const q3scene_t		*scene = made.map->quake3;
	const q3surface_t	*q = &scene->surfaces[index];
	const unsigned		*in = scene->indexes + q->firstindex;
	const q3vert_t		*v[3];
	float	part[3], best[3] = {1, 0, 0}, d, least = 1e30f;
	int		i, k, nearest = 0;

	for (i=0 ; i+2<q->numindexes && least > 0 ; i+=3)
	{
		for (k=0 ; k<3 ; k++)
			v[k] = scene->verts + q->firstvert + in[i+k];
		d = InTri (v, s / Q3_LIGHTMAP, t / Q3_LIGHTMAP, part);
		if (d < least)
		{
			least = d;
			nearest = i;
			VectorCopy (part, best);
		}
	}
	for (k=0 ; k<3 ; k++)
		v[k] = scene->verts + q->firstvert + in[nearest+k];
	Place (v, best, point, normal);
	return least <= 0;
}

static void PlaceSamples (bounceface_t *f, int index)
{
	const q3scene_t		*scene = made.map->quake3;
	const q3surface_t	*q;
	const q3vert_t		*v[3];
	const unsigned		*in;
	float	part[3];
	int		s, t, i, k, at;

	if (!scene)
	{
		E_FacePoints (made.map->surfaces + index, f->points);
		return;
	}
	q = &scene->surfaces[index];
	in = scene->indexes + q->firstindex;
	if (f->list)
	{	// a corner looks out from a little way into the first triangle that has it
		for (i=0 ; i<q->numindexes ; i++)
			if (!f->normals[in[i]*3] && !f->normals[in[i]*3+1] && !f->normals[in[i]*3+2])
			{
				for (k=0 ; k<3 ; k++)
				{
					v[k] = scene->verts + q->firstvert + in[i - i%3 + k];
					part[k] = k == i % 3;
				}
				Place (v, part, f->points + in[i]*3, f->normals + in[i]*3);
			}
		return;
	}
	for (t=0 ; t<f->height ; t++)
		for (s=0 ; s<f->width ; s++)
		{
			if (!Counts (f, s, t))
				continue;
			at = (t * f->width + s) * 3;
			R_BounceMapPlace (index, f->s + s + 0.5f, f->t + t + 0.5f, f->points + at, f->normals + at);
		}
}

// most of Quake III's are flat too, and quicker to light known to be
static void FindFlat (bounceface_t *f)
{
	float	*n = f->normals;
	int		s, t, k;

	if (!n)
		return;
	for (k=0 ; k<3 ; k++)
		f->normal[k] = n[k];		// the first of them always counts
	for (t=0 ; t<f->height ; t++)
		for (s=0 ; s<f->width ; s++)
		{
			n = f->normals + (t * f->width + s) * 3;
			if (Counts (f, s, t) && DotProduct (n, f->normal) < 0.99999f)
				return;
		}
	free (f->normals);
	f->normals = NULL;
}

// how far each of a sample's rays gets, through the map alone, or for a
// door's face its own model too
static void LookOut (bounceface_t *f)
{
	float	(*dirs)[3], part, *n, *p;
	vec3_t	mins, maxs, tangent, bitangent, end, d;
	int		s, t, i, j, k, own = f->owner && f->owner < made.nummodels ? made.roots[f->owner] : -1;

	E_BounceRays (&dirs);
	for (k=0 ; k<3 ; k++)
	{
		mins[k] = 1e30f;
		maxs[k] = -1e30f;
	}
	for (t=0 ; t<f->height ; t++)
		for (s=0 ; s<f->width ; s++)
		{
			if (!Counts (f, s, t))
				continue;
			i = t * f->width + s;
			for (k=0 ; k<3 ; k++)
			{
				mins[k] = min (mins[k], f->points[i*3+k]);
				maxs[k] = max (maxs[k], f->points[i*3+k]);
			}
			n = f->normals ? f->normals + i*3 : f->normal;
			if (f->aside)
				continue;
			E_NormalFrame (n, tangent, bitangent);
			for (j=0 ; j<ENH_RAYS ; j++)
			{
				for (k=0 ; k<3 ; k++)
					end[k] = f->points[i*3+k] + SEEN_FARTHEST *
						(tangent[k] * dirs[j][0] + bitangent[k] * dirs[j][1] + n[k] * dirs[j][2]);
				part = 1;
				TraceTree (made.roots[0], f->points + i*3, end, &part, false);
				TraceTree (own, f->points + i*3, end, &part, false);
				f->seen[i*ENH_RAYS+j] = part >= 1 ? 65535 : (unsigned short)(part * SEEN_FARTHEST);
			}
		}
	VectorAdd (mins, maxs, f->mid);
	VectorScale (f->mid, 0.5f, f->mid);
	f->rad = 0;
	for (t=0 ; t<f->height ; t++)
		for (s=0 ; s<f->width ; s++)
			if (Counts (f, s, t))
			{
				p = f->points + (t * f->width + s) * 3;
				VectorSubtract (p, f->mid, d);
				f->rad = max (f->rad, Length (d));
			}
}

/*
==============================================================================

MAKING IT, IN THE BACKGROUND

==============================================================================
*/

static int LookThread (void *data)
{
	bounceface_t	*f;
	int		i, n;

	(void)data;
	SDL_SetThreadPriority (SDL_THREAD_PRIORITY_LOW);
	while ((i = SDL_AtomicAdd (&made.next, 1)) < made.numfaces && !SDL_AtomicGet (&made.cancel) && !R_RelightStopping ())
	{
		f = &made.faces[i];
		if (!f->width)
			continue;
		n = f->width * f->height;
		f->points = calloc (n * 3, sizeof(float));
		f->normals = made.map->quake3 ? calloc (n * 3, sizeof(float)) : NULL;
		f->seen = calloc (f->aside ? 1 : n * ENH_RAYS, sizeof(*f->seen));
		if (!f->points || !f->seen || (made.map->quake3 && !f->normals))
		{
			f->width = 0;		// nothing bounces onto it
			continue;
		}
		PlaceSamples (f, i);
		FindFlat (f);
		LookOut (f);
	}
	return 0;
}

static int MakeThread (void *data)
{
	SDL_Thread	*others[MAX_THREADS];
	int			i, n = bound (1, SDL_GetCPUCount () / 2, MAX_THREADS);
	double		start = CPU_Now ();

	SDL_SetThreadPriority (SDL_THREAD_PRIORITY_LOW);
	for (i=0 ; i<made.nummodels ; i++)
	{
		made.roots[i] = -1;
		if (!made.models[i][1])
			continue;
		made.roots[i] = made.numnodes++;
		Split (made.roots[i], made.models[i][0], made.models[i][1], 0);
	}
	for (i=0 ; i<n-1 ; i++)
		others[i] = SDL_CreateThread (LookThread, "bounce map", NULL);
	LookThread (data);
	for (i=0 ; i<n-1 ; i++)
		if (others[i])
			SDL_WaitThread (others[i], NULL);
	made.took = CPU_Now () - start;
	SDL_AtomicSet (&made.done, 1);
	return 0;
}

// A surface is of the first model that names it.  In a sound map there's only
// the one; in a damaged one more could, and there's room for each just once
static qboolean Claim (bounceface_t *f, int model)
{
	if (f->owner >= 0)
		return false;
	f->owner = model;
	return true;
}

static void TextureMean (texture_t *tx, vec3_t out)
{
	const byte	*palette = Mod_TexturePalette (tx), *pix = (byte *)tx + tx->offsets[0];
	int			i, k, n = tx->width * tx->height, counts[256];

	memset (counts, 0, sizeof(counts));
	for (i=0 ; i<n ; i++)
		counts[pix[i]]++;
	VectorCopy (vec3_origin, out);
	for (i=0 ; i<256 ; i++)
		for (k=0 ; k<3 && counts[i] ; k++)
			out[k] += powf (palette[i*3+k] / 255.0f, 2.2f) * counts[i] / n;
}

// Quake II's faces, model by model
static void Quake2Faces (void)
{
	model_t			*m = made.map;
	msurface_t		*surf;
	bounceface_t	*f;
	vec3_t			verts[64];
	int				i, j, k, n, color;

	for (i=0 ; i<m->numtextures ; i++)
		if (m->textures[i])
			TextureMean (m->textures[i], made.colors[i]);
	for (i=0 ; i<made.nummodels ; i++)
	{
		made.models[i][0] = made.numtris;
		for (j=0 ; j<m->submodels[i].numfaces ; j++)
		{
			k = m->submodels[i].firstface + j;
			surf = m->surfaces + k;
			f = &made.faces[k];
			if (!Claim (f, i))
				continue;
			VectorCopy (surf->plane->normal, f->normal);
			if (surf->flags & SURF_PLANEBACK)
				VectorNegate (f->normal, f->normal);
			if (surf->flags & (SURF_DRAWTURB | SURF_DRAWGLASS))
				continue;
			color = -1;
			if (!(surf->flags & SURF_DRAWSKY))
				for (color=m->numtextures-1 ; color>=0 && m->textures[color] != surf->texinfo->texture ; color--)
					;
			n = min (E_FacePolygon (surf, verts), 64);
			for (k=2 ; k<n ; k++)
				AddTri (verts[0], verts[k-1], verts[k], color, false, f->normal, 0, 0);
			if (surf->flags & SURF_DRAWSKY || !surf->light.grey)
				continue;
			f->width = (surf->extents[0] >> 4) + 1;
			f->height = (surf->extents[1] >> 4) + 1;
		}
		made.models[i][1] = made.numtris - made.models[i][0];
	}
}

static void Quake3Faces (void)
{
	const q3scene_t		*scene = made.map->quake3;
	const q3surface_t	*q;
	const q3vert_t		*v[3];
	bounceface_t		*f;
	vec3_t				facing;
	float				mins[2], maxs[2];
	int					i, j, k, n, stops;

	for (i=0 ; i<made.nummodels ; i++)
	{
		made.models[i][0] = made.numtris;
		for (n=0 ; n<scene->models[i][1] ; n++)
		{
			k = scene->models[i][0] + n;
			q = &scene->surfaces[k];
			f = &made.faces[k];
			if (!Claim (f, i))
				continue;
			if (q->numindexes < 3)
				continue;
			stops = R_Quake3Stops (q->shader, made.colors[q->shader]);
			if (stops)
				for (j=0 ; j+2<q->numindexes ; j+=3)
				{
					int		a;

					for (a=0 ; a<3 ; a++)
						v[a] = scene->verts + q->firstvert + scene->indexes[q->firstindex + j + a];
					for (a=0 ; a<3 ; a++)
						facing[a] = v[0]->normal[a] + v[1]->normal[a] + v[2]->normal[a];
					AddTri (v[0]->xyz, v[1]->xyz, v[2]->xyz, stops < 0 ? -1 : q->shader,
						scene->shaders[q->shader].cull == Q3CULL_NONE, facing, k, j);
				}
			f->aside = !R_Quake3Painted (q->shader);
			if (scene->shaders[q->shader].sky || scene->shaders[q->shader].nodraw || (f->aside && q->lightmap < 0))
				continue;
			if (q->lightmap < 0)
			{
				f->list = true;
				f->width = q->numverts;
				f->height = 1;
				continue;
			}
			mins[0] = mins[1] = 1e30f;
			maxs[0] = maxs[1] = -1e30f;
			for (j=0 ; j<q->numverts ; j++)
				for (stops=0 ; stops<2 ; stops++)
				{
					mins[stops] = min (mins[stops], scene->verts[q->firstvert+j].light[stops] * Q3_LIGHTMAP - 0.5f);
					maxs[stops] = max (maxs[stops], scene->verts[q->firstvert+j].light[stops] * Q3_LIGHTMAP - 0.5f);
				}
			// the texels it's drawn from
			f->s = bound (0, (int)floorf (mins[0] + 0.01f), Q3_LIGHTMAP - 1);
			f->t = bound (0, (int)floorf (mins[1] + 0.01f), Q3_LIGHTMAP - 1);
			f->width = bound (f->s, (int)ceilf (maxs[0] - 0.01f), Q3_LIGHTMAP - 1) + 1 - f->s;
			f->height = bound (f->t, (int)ceilf (maxs[1] - 0.01f), Q3_LIGHTMAP - 1) + 1 - f->t;
		}
		made.models[i][1] = made.numtris - made.models[i][0];
	}
}

static void Forget (void)
{
	int		i;

	for (i=0 ; i<made.numfaces && made.faces ; i++)
	{
		free (made.faces[i].points);
		free (made.faces[i].normals);
		free (made.faces[i].seen);
	}
	free (made.faces);
	free (made.tris);
	free (made.colors);
	free (made.models);
	free (made.nodes);
	free (made.roots);
	memset (&made, 0, sizeof(made));
}

// The map's about to go
void R_BounceStop (void)
{
	R_Quake3BakeStop ();		// among these
	if (made.thread)
	{
		SDL_AtomicSet (&made.cancel, 1);
		SDL_WaitThread (made.thread, NULL);
	}
	Forget ();
	nummovers = numnearby = 0;
}

static void Begin (model_t *m)
{
	const q3scene_t	*scene = m->quake3;
	float	(*dirs)[3];
	int		i, most;

	R_BounceStop ();
	made.map = m;
	made.numfaces = scene ? scene->numsurfaces : m->numsurfaces;
	made.nummodels = scene ? scene->nummodels : m->numsubmodels;
	made.numcolors = scene ? scene->numshaders : m->numtextures;
	for (i=0, most=0 ; i<made.numfaces ; i++)		// room for each surface's once (Claim)
		most += scene ? scene->surfaces[i].numindexes / 3 : max (m->surfaces[i].numedges - 2, 0);
	made.faces = calloc (made.numfaces + 1, sizeof(*made.faces));
	made.tris = malloc ((most + 1) * sizeof(*made.tris));
	made.colors = calloc (made.numcolors + 1, sizeof(*made.colors));
	made.models = calloc (made.nummodels + 1, sizeof(*made.models));
	made.nodes = malloc ((most + 1) * 2 * sizeof(*made.nodes));
	made.roots = calloc (made.nummodels + 1, sizeof(*made.roots));
	if (!made.faces || !made.tris || !made.colors || !made.models || !made.nodes || !made.roots)
	{
		Forget ();
		made.map = m;
		made.failed = true;
		return;
	}
	for (i=0 ; i<made.numfaces ; i++)
		made.faces[i].owner = -1;
	if (scene)
		Quake3Faces ();
	else
		Quake2Faces ();
	E_BounceRays (&dirs);		// made once, before the threads read them
	made.thread = SDL_CreateThread (MakeThread, "bounce map", NULL);
	if (!made.thread)
		MakeThread (NULL);
}

/*
================
R_BounceMap

The faces of a map that isn't baked, by their number in it; NULL till
they're ready, unless told to finish them
================
*/
bounceface_t *R_BounceMap (int *num, qboolean finish)
{
	if (made.map != cl.worldmodel)
		Begin (cl.worldmodel);
	if (made.failed)
		return NULL;
	if (!made.ready)
	{
		if (!finish && !SDL_AtomicGet (&made.done))
			return NULL;
		if (made.thread)
			SDL_WaitThread (made.thread, NULL);
		made.thread = NULL;
		made.ready = true;
		Con_DPrintf ("bounced light: %i faces, %i triangles, %.0f ms in the background\n", made.numfaces, made.numtris, made.took * 1000);
	}
	if (R_RelightStopping ())
		return NULL;		// only some faces may have their samples
	*num = made.numfaces;
	return made.faces;
}

// Whether the map itself, or a model of it that's named, is in the way.  What it was the last time likely is
// what it will be the next, from close by: by keeps it, NULL at first
qboolean R_BounceMapStopped (vec3_t start, vec3_t end, int owner, const void **by)
{
	const tri_t	*t = *by;
	vec3_t		d;
	float		part = 1;

	VectorSubtract (end, start, d);
	if (t && Meets (t, start, d, &part))
		return true;
	t = TraceTree (made.roots[0], start, end, &part, true);
	if (!t && owner > 0 && owner < made.nummodels)
		t = TraceTree (made.roots[owner], start, end, &part, true);
	if (t)
		*by = t;
	return t != NULL;
}

/*
================
R_BounceMapStrikes

What a ray strikes first of the map itself, and of one of its models if it's
on that, where they started.  Once they're ready, for any thread
================
*/
qboolean R_BounceMapStrikes (vec3_t start, vec3_t end, int owner, mapstrike_t *hit)
{
	const tri_t	*t, *own;
	vec3_t		d, p, q, s, ab, ac;
	float		part = 1, det;

	t = TraceTree (made.roots[0], start, end, &part, false);
	if (owner > 0 && owner < made.nummodels && (own = TraceTree (made.roots[owner], start, end, &part, false)))
		t = own;
	if (!t)
		return false;
	hit->sky = t->color < 0;
	hit->surface = t->surface;
	hit->corner = t->corner;
	VectorSubtract (end, start, d);
	hit->behind = !t->twosided && DotProduct (t->normal, d) > 0;
	VectorCopy (vec3_origin, hit->color);
	if (!hit->sky)
	{
		VectorCopy (made.colors[t->color], hit->color);
	}
	VectorCopy (t->ab, ab);
	VectorCopy (t->ac, ac);
	CrossProduct (d, ac, p);
	det = DotProduct (ab, p);
	VectorSubtract (start, t->a, s);
	CrossProduct (s, ab, q);
	hit->part[1] = bound (0, DotProduct (s, p) / det, 1);
	hit->part[2] = bound (0, DotProduct (d, q) / det, 1 - hit->part[1]);
	hit->part[0] = 1 - hit->part[1] - hit->part[2];
	return true;
}

/*
==============================================================================

WHAT A RAY STRIKES NOW

==============================================================================
*/

// the doors, lifts and platforms there are this frame, where they are
void R_BounceMoversNow (void)
{
	mapmover_t	*b;
	entity_t	*e;
	vec3_t		corner, p;
	const treenode_t	*n;
	int			i, j, k, sub;

	nummovers = numnearby = 0;
	for (i=0 ; i<cl_numvisedicts && nummovers<MAX_MOVERS ; i++)
	{
		e = cl_visedicts[i];
		if (!e->model || e->model->type != mod_brush || e->model->name[0] != '*')
			continue;
		sub = atoi (e->model->name + 1);
		if (sub <= 0 || sub >= made.nummodels || made.roots[sub] < 0)
			continue;
		b = &movers[nummovers];
		moverof[nummovers++] = sub;
		b->model = sub;
		E_BrushPose (&b->pose, e->origin, e->angles);
		n = &made.nodes[made.roots[sub]];
		for (k=0 ; k<3 ; k++)
		{
			b->mins[k] = 1e30f;
			b->maxs[k] = -1e30f;
		}
		for (j=0 ; j<8 ; j++)
		{
			for (k=0 ; k<3 ; k++)
				corner[k] = j & (1 << k) ? n->maxs[k] : n->mins[k];
			E_BrushPoint (&b->pose, corner, p);
			for (k=0 ; k<3 ; k++)
			{
				b->mins[k] = min (b->mins[k], p[k]);
				b->maxs[k] = max (b->maxs[k], p[k]);
			}
		}
	}
}

brushpose_t *R_BounceMoverAt (int model)
{
	int		i;

	for (i=0 ; i<nummovers ; i++)
		if (moverof[i] == model)
			return &movers[i].pose;
	return NULL;
}

int R_BounceMoversNear (vec3_t mins, vec3_t maxs)
{
	mapmover_t	*b;
	int			i;

	numnearby = 0;
	for (i=0, b=movers ; i<nummovers ; i++, b++)
		if (b->mins[0] <= maxs[0] && b->maxs[0] >= mins[0] && b->mins[1] <= maxs[1] && b->maxs[1] >= mins[1]
			&& b->mins[2] <= maxs[2] && b->maxs[2] >= mins[2])
			nearby[numnearby++] = i;
	return numnearby;
}

static const tri_t *TraceMover (mapmover_t *b, vec3_t start, vec3_t end, float *part, qboolean any)
{
	vec3_t	s, e;

	E_BrushLocal (&b->pose, start, s);
	E_BrushLocal (&b->pose, end, e);
	return TraceTree (made.roots[b->model], s, e, part, any);
}

qboolean R_BounceBlockedNow (vec3_t start, vec3_t end)
{
	float	part;
	int		i;

	for (i=0 ; i<numnearby ; i++)
	{
		part = 1;
		if (TraceMover (&movers[nearby[i]], start, end, &part, true))
			return true;
	}
	return false;
}

// whether anything at all is between
qboolean R_BounceBlocked (vec3_t start, vec3_t end)
{
	float	part = 1;
	int		i;

	if (TraceTree (made.roots[0], start, end, &part, true))
		return true;
	for (i=0 ; i<nummovers ; i++)
		if (TraceMover (&movers[i], start, end, &part, true))
			return true;
	return false;
}

// the face struck first, of the map or of what moves.  False for none that gives light back
qboolean R_BounceTrace (vec3_t start, vec3_t end, ehit_t *hit)
{
	const tri_t	*t, *best;
	mapmover_t	*by = NULL;
	vec3_t		d;
	float		part = 1;
	int			i;

	best = TraceTree (made.roots[0], start, end, &part, false);
	for (i=0 ; i<nummovers ; i++)
		if ((t = TraceMover (&movers[i], start, end, &part, false)))
		{
			best = t;
			by = &movers[i];
		}
	if (!best || best->color < 0)
		return false;
	VectorSubtract (end, start, d);
	VectorMA (start, part, d, hit->point);
	VectorCopy (best->normal, hit->normal);
	if (by)
		E_BrushRotate (&by->pose, hit->normal);
	if (DotProduct (hit->normal, d) > 0)
	{
		if (!best->twosided)
			return false;		// from behind
		VectorNegate (hit->normal, hit->normal);
	}
	VectorCopy (made.colors[best->color], hit->color);
	return true;
}
