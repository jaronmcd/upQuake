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
// gl_quake3bake.c -- enhanced lighting for Quake III's maps
//
// Quake III's materials multiply their pictures by the map's light, stage by
// stage, so the new light is laid out as the map's own is: a texel for each
// of its pages', and a color for each corner of what has none.  It's worked
// out from the same lamps, glowing surfaces and sun, with soft edges to the
// shadows and one bounce, brought to the brightness the map's own has, and
// mixed with that (r_bakedquake3).  What draws the map needn't know which it
// has (R_Quake3SetLight).
//
// It takes some seconds, in the background, among the triangles light
// bounces off (gl_bouncemap.c).  The map's own light shows until it's done.

#include "quakedef.h"
#include "map_quake3.h"
#include "collide.h"
#include <SDL.h>

#undef	min
#undef	max
#define	min(a,b)	((a) < (b) ? (a) : (b))
#define	max(a,b)	((a) > (b) ? (a) : (b))
#define	bound(a,b,c)	((b) < (a) ? (a) : (b) > (c) ? (c) : (b))

#define	PAGE_TEXELS		(Q3_LIGHTMAP * Q3_LIGHTMAP)
#define	MAX_THREADS		6
#define	LAMP_LEAST		0.2f		// what light, of 255, isn't worth asking after
#define	LAMP_STRONG		6.0f		// ...and what gets a soft edge to its shadow
#define	SOFT_POINTS		4
#define	SUN_FAR			16384.0f
#define	SUN_WIDE		0.02f
#define	BOUNCE_FAR		4096.0f
#define	LIGHT_POWER		1.6f		// how light as the map's compiler added it up goes to light as it is
#define	GAIN_LEAST		0.25f
#define	GAIN_MOST		4.0f
#define	MAX_GROUPS		96			// kinds of lamp: a glowing material's, the rest's, the sun and what's all round
#define	FIT_PLACES		8000		// how many are asked what lights them
#define	MAX_ASKED		(FIT_PLACES * 2)
#define	FIT_HOLD		0.03f		// how firmly a kind keeps to what its makers wrote, next to what the map's light says
#define	FIT_TURNS		20
#define	FIT_NEAR		0.1f		// doublings
#define	ALL_ROUND		8
#define	FIT_LEAST		0.03f
#define	FIT_MOST		4.0f
#define	FADE_TIME		0.6			// seconds for it to come in over the map's own

#define	BESIDE			0x80		// a texel next to a surface, only for what's in it to blend with

enum {KIND_FLAT, KIND_CURVE, KIND_CORNERS, KINDS};
static const char	*kindnames[KINDS] = {"flat walls", "curves", "lit by their corners"};

typedef struct
{
	int			lamp;
	qboolean	faint;		// all over the surface: worked out at every other texel
	const void	*by;		// what stopped its light last
} near_t;

static struct
{
	model_t			*map;
	const q3scene_t	*scene;
	bounceface_t	*faces;
	int				numfaces;
	byte			*lit;				// surfaces with their own space in the lightmap
	float			*direct, *bounced;	// [numlightmaps*PAGE_TEXELS + numverts][3], 255 for all of a surface's own color
	byte			*covered;			// for each of those: 1 + its KIND_, 0 where the map's own stays
	byte			*shown;				// ...and mixed, as it's drawn
	int				count;
	float			mix, gain;
	int				*groups;			// each lamp's, and then the sun's
	int				numgroups, step, places;
	vec3_t			fit[MAX_GROUPS];	// what brings each to the map's own light
	float			*asked;				// a place's: what each group gives it, then what the map says it has
	SDL_atomic_t	numasked;
	SDL_Thread		*thread;
	SDL_atomic_t	cancel, done, next;
	qboolean		ready, failed;
	double			took, came;
	float			fade;				// how much of it's drawn: 0 for the map's own
} bake;

extern cvar_t	r_enhancedlighting;
cvar_t	r_bakedquake3 = {"r_bakedquake3", "0.4", true};		// how much of the map's own light stays in the mix

/*
==============================================================================

LIGHT ON A SURFACE

==============================================================================
*/

static float Most (const float *c)
{
	return max (c[0], max (c[1], c[2]));
}

static float Grey (const float *c)
{
	return c[0] * 0.299f + c[1] * 0.587f + c[2] * 0.114f;
}

static const float	softs[SOFT_POINTS][2] = {{-0.25f, -0.1f}, {0.1f, -0.25f}, {0.25f, 0.1f}, {-0.1f, 0.25f}};

static qboolean Stopped (vec3_t from, const maplamp_t *lamp, int owner, const void **by)
{
	vec3_t	to;

	VectorCopy (lamp->origin, to);
	return R_BounceMapStopped (from, to, owner, by);
}

// whether a place just off a surface is within a wall: one's against it there
static qboolean Walled (const float *point, const float *normal)
{
	const cworld_t	*world = bake.map->brushes;
	cquery_t	query;
	ctrace_t	tr;

	if (!world)
		return false;
	memset (&query, 0, sizeof(query));
	query.mask = Collide_Mask (Collide_Format (world), CLIP_SIGHT);
	VectorCopy (point, query.start);
	VectorMA ((float *)point, 0.1f, (float *)normal, query.end);
	return Collide_TraceWorld (world, &query, &tr) && tr.startsolid;
}

// the lamps that could show on a surface.  How many
static int LampsNear (const bounceface_t *f, near_t *list)
{
	const q3scene_t	*scene = bake.scene;
	const maplamp_t	*lamp;
	vec3_t			d;
	float			dist, most;
	int				i, num = 0;

	for (i=0, lamp=scene->lamps ; i<scene->numlamps ; i++, lamp++)
	{
		VectorSubtract (lamp->origin, f->mid, d);
		dist = max (Length (d) - f->rad - 16, 0);
		most = Most (lamp->color) * Most (bake.fit[bake.groups[i]]);
		if (lamp->area > 0)
			most *= lamp->area / max (dist * dist, lamp->area);
		else
			most -= dist;
		if (most < LAMP_LEAST || (!f->list && !f->normals && DotProduct (d, f->normal) <= 0) || DotProduct (d, lamp->dir) > f->rad + 16)
			continue;			// or it's behind the surface, or the surface behind it
		list[num].lamp = i;
		list[num].faint = most < LAMP_STRONG && !f->list;
		list[num++].by = NULL;
	}
	return num;
}

/*
What the lamps and the sun give a place, straight.  It's looked at from a few
points close by, points[] and normals[], for the edge of a shadow to be soft:
a faint lamp from just one of them, each its own.  Those faint all over the
surface are asked after by themselves.  It's added to what's there.
*/
static void Straight (near_t *list, int num, qboolean faint, int owner, float (*points)[3], float (*normals)[3], int numpoints, float *out)
{
	const q3scene_t	*scene = bake.scene;
	const maplamp_t	*lamp;
	mapstrike_t		hit;
	vec3_t			way, color, end, side, up;
	float			amount;
	const float		*fit;
	int				i, j, k, first, looks, clear;

	for (i=0 ; i<num ; i++)
	{
		if (list[i].faint != faint)
			continue;
		lamp = scene->lamps + list[i].lamp;
		first = list[i].lamp % numpoints;
		fit = bake.fit[bake.groups[list[i].lamp]];
		MapLight_Lamp (lamp, points[first], normals[first], way, color);
		amount = Most (color);
		looks = numpoints;
		if (amount < LAMP_STRONG)
		{
			if (amount < LAMP_LEAST)
				continue;
			looks = 1;
		}
		for (j=0 ; j<looks ; j++)
		{
			k = (first + j) % numpoints;
			if (j)
				MapLight_Lamp (lamp, points[k], normals[k], way, color);
			if (Most (color) <= 0)
				continue;
			if (Stopped (points[k], lamp, owner, &list[i].by))
				continue;
			for (k=0 ; k<3 ; k++)
				out[k] += color[k] * fit[k] / looks;
		}
	}
	if (faint || Most (scene->sun) <= 0)
		return;
	fit = bake.fit[bake.groups[scene->numlamps]];
	E_NormalFrame ((float *)scene->sundir, side, up);
	for (j=0, clear=0, amount=0 ; j<numpoints ; j++)
	{
		if (DotProduct (scene->sundir, normals[j]) <= 0)
			continue;
		for (k=0 ; k<3 ; k++)
			end[k] = points[j][k] + SUN_FAR * (scene->sundir[k] + SUN_WIDE * 4 * (softs[j % SOFT_POINTS][0] * side[k] + softs[j % SOFT_POINTS][1] * up[k]));
		if (!R_BounceMapStrikes (points[j], end, owner, &hit) || !hit.sky)
			continue;
		amount += DotProduct (scene->sundir, normals[j]);
		clear++;
	}
	if (clear)
		for (k=0 ; k<3 ; k++)
			out[k] += scene->sun[k] * fit[k] * amount / numpoints;
}

/*
==============================================================================

WHAT THE LAMPS REALLY GAVE

A material says how strongly it glows, but its color's that of a picture the
map's makers had, and often didn't give out: fog and skies most of all.  The
light they saved tells.  A few thousand places are asked what each kind of
lamp gives them, and what of each comes nearest the light they have is how
much of it there is, in red, green and blue.  Where the map's is as bright as
can be shown there may have been more, so more than that isn't wrong.

==============================================================================
*/

static void Group (void)
{
	const q3scene_t	*scene = bake.scene;
	int		*of = malloc ((scene->numshaders + 2) * sizeof(*of));
	int		i, k, kind;

	for (i=0 ; i<MAX_GROUPS ; i++)
		for (k=0 ; k<3 ; k++)
			bake.fit[i][k] = 1;
	for (i=0 ; i<scene->numshaders+2 && of ; i++)
		of[i] = -1;
	bake.numgroups = 1;							// what's all round, that needs no lamp
	for (i=0 ; i<=scene->numlamps ; i++)
	{
		kind = i == scene->numlamps ? scene->numshaders + 1 : scene->lamps[i].texture < 0 ? scene->numshaders : scene->lamps[i].texture;
		if (of && of[kind] < 0)
			of[kind] = min (bake.numgroups, MAX_GROUPS - 1);
		if (of && of[kind] == bake.numgroups)
			bake.numgroups++;
		bake.groups[i] = of ? of[kind] : 0;
	}
	free (of);
	for (i=0 ; i<bake.numfaces ; i++)
		bake.places += bake.faces[i].width * bake.faces[i].height;
	bake.step = max (bake.places / FIT_PLACES, 1);
	bake.asked = calloc (MAX_ASKED * (bake.numgroups + 1), sizeof(vec3_t));
}

// what each kind gives a place, against what the map says it has
static void AskPlace (near_t *list, int num, int owner, vec3_t point, vec3_t normal, const byte *own)
{
	const q3scene_t	*scene = bake.scene;
	float		*gives;
	vec3_t		way, color, end;
	mapstrike_t	hit;
	int			i, k, at = SDL_AtomicAdd (&bake.numasked, 1);

	if (at >= MAX_ASKED)
		return;
	gives = bake.asked + (size_t)at * (bake.numgroups + 1) * 3;
	gives[0] = gives[1] = gives[2] = ALL_ROUND;
	for (i=0 ; i<num ; i++)
	{
		MapLight_Lamp (scene->lamps + list[i].lamp, point, normal, way, color);
		if (Most (color) < LAMP_LEAST || Stopped (point, &scene->lamps[list[i].lamp], owner, &list[i].by))
			continue;
		for (k=0 ; k<3 ; k++)
			gives[bake.groups[list[i].lamp]*3 + k] += color[k];
	}
	if (Most (scene->sun) > 0 && DotProduct (scene->sundir, normal) > 0)
	{
		VectorMA (point, SUN_FAR, (float *)scene->sundir, end);
		if (R_BounceMapStrikes (point, end, owner, &hit) && hit.sky)
			for (k=0 ; k<3 ; k++)
				gives[bake.groups[scene->numlamps]*3 + k] += DotProduct (scene->sundir, normal) * scene->sun[k];
	}
	for (k=0 ; k<3 ; k++)
		gives[bake.numgroups*3 + k] = own[k];
}

static const byte *Own (int at);

// Some maps reuse the same lightmap region on different surfaces. Keep the
// original light there so two workers never write the same texel. Vertex
// colors are already private to each surface (PutSurface in map_quake3.c).
static void FindSurfaces (void)
{
	const bounceface_t	*f;
	const q3surface_t	*q;
	byte	*row;
	int		i, s, t, pass;

	for (pass=0 ; pass<2 ; pass++)
		for (i=0 ; i<bake.numfaces && !SDL_AtomicGet (&bake.cancel) ; i++)
		{
			f = &bake.faces[i];
			q = &bake.scene->surfaces[i];
			if (!f->width)
				continue;
			if (pass)
				bake.lit[i] = bake.scene->shaders[q->shader].light <= 0;
			if (f->list)
				continue;
			for (t=0 ; t<f->height ; t++)
			{
				row = bake.covered + q->lightmap * PAGE_TEXELS + (f->t + t) * Q3_LIGHTMAP + f->s;
				if (!pass)
				{
					for (s=0 ; s<f->width ; s++)
						row[s] = row[s] ? 2 : 1;
				}
				else if (memchr (row, 2, f->width))
				{
					bake.lit[i] = 0;
					break;
				}
			}
		}
	memset (bake.covered, 0, bake.scene->numlightmaps * PAGE_TEXELS);
}

static int FitThread (void *data)
{
	const q3scene_t	*scene = bake.scene;
	const bounceface_t	*f;
	near_t	*list = malloc ((scene->numlamps + 1) * sizeof(*list));
	vec3_t	point, normal;
	int		i, at, num, index;

	(void)data;
	SDL_SetThreadPriority (SDL_THREAD_PRIORITY_LOW);
	while (list && bake.asked && (index = SDL_AtomicAdd (&bake.next, 1)) < bake.numfaces && !SDL_AtomicGet (&bake.cancel))
	{
		f = &bake.faces[index];
		if (!bake.lit[index] || scene->surfaces[index].lightmap < 0)
			continue;
		num = LampsNear (f, list);
		for (i=index*7%bake.step ; i<f->width*f->height ; i+=bake.step)
		{
			if (!R_BounceMapPlace (index, f->s + i % f->width + 0.5f, f->t + i / f->width + 0.5f, point, normal))
				continue;
			if (Walled (point, normal))
				continue;
			at = (scene->surfaces[index].lightmap * Q3_LIGHTMAP + f->t + i / f->width) * Q3_LIGHTMAP + f->s + i % f->width;
			AskPlace (list, num, f->owner, point, normal, Own (at));
		}
	}
	free (list);
	return 0;
}

// what a place has by the lamps as they're thought to be, against what the map says
static void Wanted (const float *gives, float *want)
{
	const float	*own = gives + bake.numgroups * 3;
	vec3_t		light = {0, 0, 0};
	int			i, k;

	memcpy (want, own, sizeof(vec3_t));
	if (Most (own) < 250)
		return;
	for (i=0 ; i<bake.numgroups ; i++)
		for (k=0 ; k<3 ; k++)
			light[k] += gives[i*3+k] * bake.fit[i][k];
	if (Most (light) > Most (own))
		VectorScale (want, Most (light) / Most (own), want);
}

// the least far off, one kind at a time, over and over
static void Fit (void)
{
	int			num = min (SDL_AtomicGet (&bake.numasked), MAX_ASKED), n = bake.numgroups, i, j, k, at, turn, pass;
	double		(*s)[MAX_GROUPS+1] = malloc (3 * MAX_GROUPS * sizeof(*s)), (*c)[MAX_GROUPS+1], left, hold, all;
	const float	*gives;
	vec3_t		want, light;
	float		weight, off;

	bake.fit[0][0] = bake.fit[0][1] = bake.fit[0][2] = 0;
	for (turn=0 ; turn<FIT_TURNS && s && bake.asked && !SDL_AtomicGet (&bake.cancel) ; turn++)
	{
		memset (s, 0, 3 * MAX_GROUPS * sizeof(*s));
		for (at=0, gives=bake.asked ; at<num ; at++, gives+=(n+1)*3)
		{
			Wanted (gives, want);
			weight = 1 / (Grey (want) + 30);		// it's by how much of it is wrong
			weight *= weight;
			memset (light, 0, sizeof(light));
			for (i=0 ; i<n ; i++)
				for (k=0 ; k<3 ; k++)
					light[k] += gives[i*3+k] * bake.fit[i][k];
			// what's far off has something in the way that wasn't, or the other way about: it counts for less
			off = fabsf (log2f ((Grey (light) + 5) / (Grey (want) + 5)));
			weight /= off + FIT_NEAR;
			for (i=0 ; i<n ; i++)
				for (k=0 ; k<3 ; k++)
					if (gives[i*3+k])
					{
						c = s + k * MAX_GROUPS;
						for (j=0 ; j<n ; j++)
							c[i][j] += gives[i*3+k] * gives[j*3+k] * weight;
						c[i][MAX_GROUPS] += gives[i*3+k] * want[k] * weight;
					}
		}
		for (k=0 ; k<3 ; k++)
		{
			c = s + k * MAX_GROUPS;
			for (i=1, all=0 ; i<n ; i++)
				all += c[i][i];
			for (pass=0 ; pass<100 ; pass++)
				for (i=0 ; i<n ; i++)
				{
					if (c[i][i] <= 0)
						continue;
					hold = i ? FIT_HOLD * c[i][i] + 0.0005 * all : 0;
					for (j=0, left=c[i][MAX_GROUPS] + hold ; j<n ; j++)
						if (j != i)
							left -= c[i][j] * bake.fit[j][k];
					bake.fit[i][k] = bound (i ? FIT_LEAST : 0, left / (c[i][i] + hold), FIT_MOST);
				}
		}
	}
	free (s);
	free (bake.asked);
	bake.asked = NULL;
}

static float *Texel (float *light, const q3surface_t *q, int s, int t)
{
	return light + (((size_t)q->lightmap * Q3_LIGHTMAP + t) * Q3_LIGHTMAP + s) * 3;
}

static float *Corners (float *light, const q3surface_t *q)
{
	return light + ((size_t)bake.scene->numlightmaps * PAGE_TEXELS + q->firstvert) * 3;
}

/*
Every other texel of a surface's is worked out (gl_bouncemap.c has where those
are), and the rest are between them: those that have light of their own, that
is, and aren't in a wall
*/
static qboolean Counts (const bounceface_t *f, int s, int t)
{
	return (!(s & 1) || s == f->width - 1) && (!(t & 1) || t == f->height - 1);
}

static void FillBetween (const bounceface_t *f, const q3surface_t *q, float *light)
{
	float	*out;
	int		s, t, i, k, at, num, down;

	for (down=0 ; down<2 ; down++)
		for (t=0 ; t<f->height ; t++)
		{
			if (((t & 1) && t != f->height - 1) != down)
				continue;
			for (s=0 ; s<f->width ; s++)
			{
				if (!down && Counts (f, s, t))
					continue;
				out = Texel (light, q, f->s + s, f->t + t);
				VectorCopy (vec3_origin, out);
				for (i=-1, num=0 ; i<=1 ; i+=2)
				{
					at = i * (down ? Q3_LIGHTMAP : 1);
					if (!bake.covered[(out - light) / 3 + at])
						continue;
					for (k=0 ; k<3 ; k++)
						out[k] += out[at*3 + k];
					num++;
				}
				if (num)
				{
					VectorScale (out, 1.0f / num, out);
				}
			}
		}
}

static void LightSurface (int index, near_t *list)
{
	const bounceface_t	*f = &bake.faces[index];
	const q3surface_t	*q = &bake.scene->surfaces[index];
	float		points[SOFT_POINTS][3], normals[SOFT_POINTS][3], *out;
	int			num, s, t, i, at, within, looks, kind = f->list ? KIND_CORNERS : f->normals ? KIND_CURVE : KIND_FLAT;
	qboolean	faint = false;

	num = LampsNear (f, list);
	for (i=0 ; i<num ; i++)
		faint |= list[i].faint;
	if (faint)
	{
		for (t=0 ; t<f->height && !SDL_AtomicGet (&bake.cancel) ; t++)
			for (s=0 ; s<f->width ; s++)
			{
				out = Texel (bake.direct, q, f->s + s, f->t + t);
				at = (out - bake.direct) / 3;
				bake.covered[at] = 1;		// till it's known to be
				if (!Counts (f, s, t))
					continue;
				R_BounceMapPlace (index, f->s + s + 0.5f, f->t + t + 0.5f, points[0], normals[0]);
				if (Walled (points[0], normals[0]))
					bake.covered[at] = 0;
				else
					Straight (list, num, true, f->owner, points, normals, 1, out);
			}
		FillBetween (f, q, bake.direct);
	}
	for (t=0 ; t<f->height && !SDL_AtomicGet (&bake.cancel) ; t++)
		for (s=0 ; s<f->width ; s++)
		{
			within = f->list;
			if (f->list)
			{
				memcpy (points[0], f->points + s*3, sizeof(points[0]));
				memcpy (normals[0], f->normals ? f->normals + s*3 : f->normal, sizeof(normals[0]));
				out = Corners (bake.direct, q) + s*3;
			}
			else
			{
				for (i=0 ; i<SOFT_POINTS ; i++)
					within += R_BounceMapPlace (index, f->s + s + 0.5f + softs[i][0], f->t + t + 0.5f + softs[i][1], points[i], normals[i]);
				out = Texel (bake.direct, q, f->s + s, f->t + t);
			}
			looks = 0;
			for (i=0 ; i<(f->list ? 1 : SOFT_POINTS) && !(looks && !within) ; i++)
				if (!Walled (points[i], normals[i]))
				{
					memmove (points[looks], points[i], sizeof(points[0]));
					memmove (normals[looks++], normals[i], sizeof(normals[0]));
				}
			at = (out - bake.direct) / 3;
			bake.covered[at] = looks ? (kind + 1) | (within ? 0 : BESIDE) : 0;		// or it keeps the map's own
			if (looks)
				Straight (list, num, false, f->owner, points, normals, looks, out);
		}
}

// the straight light where a ray came to
static void LightAt (const mapstrike_t *hit, float *out)
{
	const q3scene_t		*scene = bake.scene;
	const q3surface_t	*q = &scene->surfaces[hit->surface];
	const unsigned		*in = scene->indexes + q->firstindex + hit->corner;
	const float			*from;
	float				at[2] = {0, 0};
	int					i, k, s, t;

	VectorCopy (vec3_origin, out);
	if (q->lightmap < 0)
	{
		from = Corners (bake.direct, q);
		for (i=0 ; i<3 ; i++)
			for (k=0 ; k<3 ; k++)
				out[k] += hit->part[i] * from[in[i]*3 + k];
		return;
	}
	for (i=0 ; i<3 ; i++)
		for (k=0 ; k<2 ; k++)
			at[k] += hit->part[i] * scene->verts[q->firstvert + in[i]].light[k] * Q3_LIGHTMAP;
	s = bound (0, (int)at[0], Q3_LIGHTMAP - 1);
	t = bound (0, (int)at[1], Q3_LIGHTMAP - 1);
	from = Texel (bake.direct, q, s, t);
	VectorCopy (from, out);
	if (!bake.covered[(from - bake.direct) / 3])
	{	// it keeps the map's own
		const byte	*own = Own ((from - bake.direct) / 3);

		VectorCopy (own, out);
	}
}

static void BounceTo (const bounceface_t *f, int at, float *out)
{
	const float	*n = f->normals ? f->normals + at*3 : f->normal, *p = f->points + at*3;
	float		(*dirs)[3];
	mapstrike_t	hit;
	vec3_t		tangent, bitangent, end, light;
	int			i, k;

	E_BounceRays (&dirs);
	E_NormalFrame ((float *)n, tangent, bitangent);
	VectorCopy (vec3_origin, out);
	for (i=0 ; i<ENH_RAYS ; i++)
	{
		for (k=0 ; k<3 ; k++)
			end[k] = p[k] + BOUNCE_FAR * (tangent[k] * dirs[i][0] + bitangent[k] * dirs[i][1] + n[k] * dirs[i][2]);
		if (!R_BounceMapStrikes ((float *)p, end, f->owner, &hit) || hit.sky || hit.behind)
			continue;
		LightAt (&hit, light);
		for (k=0 ; k<3 ; k++)
			out[k] += light[k] * hit.color[k] / ENH_RAYS;
	}
}

static void BounceSurface (int index)
{
	const bounceface_t	*f = &bake.faces[index];
	const q3surface_t	*q = &bake.scene->surfaces[index];
	float		*out;
	int			s, t;

	for (t=0 ; t<f->height && !SDL_AtomicGet (&bake.cancel) ; t++)
		for (s=0 ; s<f->width ; s++)
			if (f->list || Counts (f, s, t))
			{
				out = f->list ? Corners (bake.bounced, q) + s*3 : Texel (bake.bounced, q, f->s + s, f->t + t);
				if (bake.covered[(out - bake.bounced) / 3])
					BounceTo (f, t * f->width + s, out);
			}
	if (!f->list)
		FillBetween (f, q, bake.bounced);
}

/*
==============================================================================

MIXED WITH THE MAP'S OWN

==============================================================================
*/

static const byte *Own (int at)
{
	const q3scene_t	*scene = bake.scene;
	int		texels = scene->numlightmaps * PAGE_TEXELS;

	return at < texels ? scene->lightmaps + (size_t)at*3 : scene->verts[at - texels].color;
}

// a place's new light, 1 for all of a surface's own color, and near that only ever closer to it, in the same hue
static void NewLight (int at, float gain, float *out)
{
	float	most, less;
	int		k;

	for (k=0 ; k<3 ; k++)
		out[k] = gain * powf ((bake.direct[at*3+k] + bake.bounced[at*3+k]) / 255, LIGHT_POWER);
	most = Most (out);
	if (most <= 0.7f)
		return;
	less = (0.7f + 0.3f * (1 - expf ((0.7f - most) / 0.3f))) / most;
	VectorScale (out, less, out);
}

// The map's lamps, as its makers wrote them, can come to more light than they
// saw or less: the light they saved says how much there should be
static void MatchLight (const float *own)
{
	double	saved = 0, ours;
	vec3_t	light;
	int		i, k, pass;

	bake.gain = 1;
	for (i=0 ; i<bake.count ; i++)
		if (bake.covered[i] && !(bake.covered[i] & BESIDE))
		{
			for (k=0 ; k<3 ; k++)
				light[k] = own[Own (i)[k]];
			saved += Grey (light);
		}
	for (pass=0 ; pass<4 ; pass++)		// what's bright gives way, so it takes a few
	{
		for (i=0, ours=0 ; i<bake.count ; i++)
			if (bake.covered[i] && !(bake.covered[i] & BESIDE))
			{
				NewLight (i, bake.gain, light);
				ours += Grey (light);
			}
		if (ours <= 0)
		{	// nothing lights it that it says of
			memset (bake.covered, 0, bake.count);
			return;
		}
		bake.gain = bound (GAIN_LEAST, bake.gain * saved / ours, GAIN_MOST);
	}
}

static void OwnLight (float *own)
{
	int		i;

	for (i=0 ; i<256 ; i++)
		own[i] = powf (i / 255.0f, 2.2f);
}

static void Mix (float mix)
{
	float		own[256];
	vec3_t		light;
	const byte	*from;
	int			i, k;

	OwnLight (own);
	bake.mix = mix;
	for (i=0 ; i<bake.count ; i++)
	{
		from = Own (i);
		if (!bake.covered[i] || mix >= 1)
		{
			memcpy (bake.shown + i*3, from, 3);
			continue;
		}
		NewLight (i, bake.gain, light);
		for (k=0 ; k<3 ; k++)
			bake.shown[i*3+k] = powf (own[from[k]] * mix + light[k] * (1 - mix), 1 / 2.2f) * 255 + 0.5f;
	}
}

/*
==============================================================================

IN THE BACKGROUND

==============================================================================
*/

static int LightThread (void *data)
{
	near_t	*list = malloc ((bake.scene->numlamps + 1) * sizeof(*list));
	int		i;

	(void)data;
	SDL_SetThreadPriority (SDL_THREAD_PRIORITY_LOW);
	while (list && (i = SDL_AtomicAdd (&bake.next, 1)) < bake.numfaces && !SDL_AtomicGet (&bake.cancel))
		if (bake.lit[i])
			LightSurface (i, list);
	free (list);
	return 0;
}

static int BounceThread (void *data)
{
	int		i;

	(void)data;
	SDL_SetThreadPriority (SDL_THREAD_PRIORITY_LOW);
	while ((i = SDL_AtomicAdd (&bake.next, 1)) < bake.numfaces && !SDL_AtomicGet (&bake.cancel))
		if (bake.lit[i])
			BounceSurface (i);
	return 0;
}

static void Together (int (*work) (void *))
{
	SDL_Thread	*others[MAX_THREADS];
	int			i, n = bound (1, SDL_GetCPUCount () / 2, MAX_THREADS);

	SDL_AtomicSet (&bake.next, 0);
	for (i=0 ; i<n-1 ; i++)
		others[i] = SDL_CreateThread (work, "quake3 light", NULL);
	work (NULL);
	for (i=0 ; i<n-1 ; i++)
		if (others[i])
			SDL_WaitThread (others[i], NULL);
}

static int BakeThread (void *data)
{
	float	own[256];
	double	start = CPU_Now ();

	(void)data;
	FindSurfaces ();
	Group ();
	Together (FitThread);
	Fit ();
	Together (LightThread);
	Together (BounceThread);
	if (!SDL_AtomicGet (&bake.cancel))
	{
		OwnLight (own);
		MatchLight (own);
		Mix (bake.mix);
	}
	bake.took = CPU_Now () - start;
	SDL_AtomicSet (&bake.done, 1);
	return 0;
}

// The map's about to go, or the triangles it's worked out among
void R_Quake3BakeStop (void)
{
	if (bake.thread)
	{
		SDL_AtomicSet (&bake.cancel, 1);
		SDL_WaitThread (bake.thread, NULL);
	}
	free (bake.lit);
	free (bake.direct);
	free (bake.bounced);
	free (bake.covered);
	free (bake.shown);
	free (bake.groups);
	free (bake.asked);
	memset (&bake, 0, sizeof(bake));
}

static float WantedMix (void)
{
	return bound (0, r_bakedquake3.value, 1);
}

static void Begin (bounceface_t *faces, int num)
{
	R_Quake3BakeStop ();
	bake.map = cl.worldmodel;
	bake.scene = bake.map->quake3;
	bake.faces = faces;
	bake.numfaces = num;
	bake.mix = WantedMix ();
	bake.count = bake.scene->numlightmaps * PAGE_TEXELS + bake.scene->numverts;
	if (!bake.scene->numlamps && Most (bake.scene->sun) <= 0)
	{
		bake.failed = true;			// it doesn't say what lit it
		return;
	}
	bake.lit = calloc (num + 1, 1);
	bake.direct = calloc (bake.count + 1, 3 * sizeof(float));
	bake.bounced = calloc (bake.count + 1, 3 * sizeof(float));
	bake.covered = calloc (bake.count + 1, 1);
	bake.shown = malloc ((bake.count + 1) * 3);
	bake.groups = malloc ((bake.scene->numlamps + 1) * sizeof(*bake.groups));
	if (!bake.lit || !bake.groups || !bake.direct || !bake.bounced || !bake.covered || !bake.shown)
	{
		R_Quake3BakeStop ();
		bake.map = cl.worldmodel;
		bake.failed = true;
		return;
	}
	bake.thread = SDL_CreateThread (BakeThread, "quake3 light", NULL);
	if (!bake.thread)
		BakeThread (NULL);
}

// whether there's new light for this map now, or, to finish, once there is
static qboolean Ready (qboolean finish)
{
	bounceface_t	*faces;
	int				num;

	if (bake.map != cl.worldmodel)
	{
		faces = R_BounceMap (&num, finish);
		if (!faces)
			return false;
		Begin (faces, num);
	}
	if (bake.failed)
		return false;
	if (!bake.ready)
	{
		if (!finish && !SDL_AtomicGet (&bake.done))
			return false;
		if (bake.thread)
			SDL_WaitThread (bake.thread, NULL);
		bake.thread = NULL;
		bake.ready = true;
		bake.came = realtime;
		Con_DPrintf ("Quake III map's enhanced light: %.0f ms in the background, brightness x%.2f\n", bake.took * 1000, bake.gain);
	}
	if (finish)
		bake.came = realtime - FADE_TIME - 1;	// finish any fade already in progress too
	return true;
}

/*
================
R_Quake3BakeFrame

Before a frame's drawn: the light it should have, if it hasn't already
================
*/
void R_Quake3BakeFrame (void)
{
	float	fade;

	if (!cl.worldmodel || !cl.worldmodel->quake3)
		return;
	if (!ENHANCED (r_enhancedlighting) || !Ready (false))
		fade = 0;
	else
		fade = bound (0, (realtime - bake.came) / FADE_TIME, 1);
	if (bake.map != cl.worldmodel || !bake.ready)
		return;
	if (fade > 0 && bake.mix != WantedMix ())
	{
		Mix (WantedMix ());
		bake.fade = -1;
	}
	if (fade == bake.fade)
		return;
	bake.fade = fade;
	R_Quake3SetLight (bake.shown, bake.covered, fade);
}

/*
================
R_Quake3BakeInfo

The new light against the map's own, for r_lightinfo: the mean of each, and
how far apart they are in half of their places and in all but a tenth, in
doublings.  Waits for it first
================
*/
static int CompareFloats (const void *a, const void *b)
{
	return *(const float *)a < *(const float *)b ? -1 : *(const float *)a > *(const float *)b;
}

void R_Quake3BakeInfo (void)
{
	const q3scene_t	*scene = cl.worldmodel->quake3;
	double		sums[2][3];
	float		*apart, own[256];
	vec3_t		saved, light;
	int			i, k, kind, num, left = 0;

	if (!ENHANCED (r_enhancedlighting) || !Ready (true) || !(apart = malloc ((bake.count + 1) * sizeof(*apart))))
		return;
	OwnLight (own);
	for (i=0 ; i<scene->numsurfaces ; i++)
		if (scene->surfaces[i].numindexes && scene->surfaces[i].lightmap >= 0 && !bake.lit[i])
			left++;
	Con_Printf ("Quake III map's enhanced light: %i lamps, %.1f s, brightness x%.2f, %i surfaces keep the map's own\n",
		scene->numlamps, bake.took, bake.gain, left);
	for (k=0 ; k<=scene->numlamps ; k++)
	{
		for (i=0 ; i<k && bake.groups[i] != bake.groups[k] ; i++)
			;
		if (i == k && (k < scene->numlamps || Most (scene->sun) > 0))
			Con_DPrintf ("lamps of %s: x%.2f %.2f %.2f to come to the map's own light\n", k == scene->numlamps ? "the sun" :
				scene->lamps[k].texture < 0 ? "their own" : scene->shaders[scene->lamps[k].texture].name,
				bake.fit[bake.groups[k]][0], bake.fit[bake.groups[k]][1], bake.fit[bake.groups[k]][2]);
	}
	Con_DPrintf ("all round: %.0f %.0f %.0f\n", bake.fit[0][0] * ALL_ROUND, bake.fit[0][1] * ALL_ROUND, bake.fit[0][2] * ALL_ROUND);
	for (kind=0 ; kind<KINDS ; kind++)
	{
		memset (sums, 0, sizeof(sums));
		for (i=num=0 ; i<bake.count ; i++)
		{
			if (bake.covered[i] != kind + 1)
				continue;
			NewLight (i, bake.gain, light);
			for (k=0 ; k<3 ; k++)
			{
				saved[k] = own[Own (i)[k]];
				sums[0][k] += saved[k];
				sums[1][k] += light[k];
			}
			apart[num++] = fabsf (log2f ((Grey (light) + 0.02f) / (Grey (saved) + 0.02f)));
		}
		if (!num)
			continue;
		qsort (apart, num, sizeof(float), CompareFloats);
		Con_Printf ("%s: the map's own light: mean %.3f %.3f %.3f; the new: %.3f %.3f %.3f; %.1f doublings apart, at most %.1f in all but a tenth\n",
			kindnames[kind], sums[0][0] / num, sums[0][1] / num, sums[0][2] / num, sums[1][0] / num, sums[1][1] / num, sums[1][2] / num,
			apart[num / 2], apart[num * 9 / 10]);
	}
	free (apart);
}
