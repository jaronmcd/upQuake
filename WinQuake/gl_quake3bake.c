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
// Models get theirs from a grid of places (gl_lightgrid.c), so that's worked
// out again too, from the same lamps and bounce, by the sum the map's compiler
// made it with, and mixed the same.  A model is then lit as the room it's in is.
//
// Some lamps blink, flicker or fade in and out (R_Quake3Pulse), and what the
// map's compiler saved is what they give over time.  How much of the new light
// comes from each kind of those is kept too, where there's enough to see, and
// goes up and down with them: a surface's as it's about to be drawn, a model's
// as it's asked for.  The map's own part of the mix stays as it is.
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
#define	GRID_RAYS		48			// that look round a place for what bounces to it
#define	GRID_LOST		0.125f		// a place with less than this much of the map's own light is somewhere else than it was
#define	GRID_ROW		64			// places a thread takes at a time
#define	FADE_TIME		0.6			// seconds for it to come in over the map's own

#define	PULSE_FAINT		1.5f		// of 255 as shown: a kind of lamp that gives a surface no more than this may as well be still there
#define	PULSE_CHANGE	1.0f		// ...and how far off what's shown may be
#define	PULSE_TIME		1.0			// seconds for it to begin, once the new light's come in
#define	PULSE_TEXELS	24000		// how many are worked out again a frame, at most
#define	LIGHT_MOST		4.5948f		// twice a wall's own color (Q3_LIGHTMAP_SHOWS), which its light can go to, as light is
#define	TONE_STEPS		2048		// of how bright light's shown, for bringing it to what the map has
#define	TONE_LEAST		0.1f		// how far any may be brought down, and up
#define	TONE_MOST		2.5f
#define	DARK_HOLD		0.02f		// how little of the new light gets into the map's own black: less is less
#define	CURVE_STEPS		4096
#define	CURVE_FINE		4			// steps for each of 255

#define	BESIDE			0x80		// a texel next to a surface, only for what's in it to blend with

enum {KIND_FLAT, KIND_CURVE, KIND_CORNERS, KINDS};
static const char	*kindnames[KINDS] = {"flat walls", "curves", "lit by their corners"};

// what of a surface's light pulses
typedef struct
{
	int			num, kinds[MAX_PULSES];
	size_t		first;					// in bake.pulsing: three for each of its texels, or corners, of the first kind, then of the next
	float		much[MAX_PULSES];		// how far, of 255 as shown, the most lit of them goes with that kind out
	float		levels[MAX_PULSES];		// what they're shown at
} pulsed_t;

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
	float			tone[TONE_STEPS], gridtone[TONE_STEPS];	// how bright light that bright, mixed, is shown
	float			(*gridall)[3], (*gridone)[3], (*gridway)[3];	// each place's of the grid: from all round, from one way, and that way
	byte			*gridlit;			// whether it has any
	int				numgrid;
	float			gridgain;
	vec3_t			gridleast;			// what every place has: the map's makers can give it all some
	q3scene_t		relit;				// the map's, but for its grid: the new, mixed
	int				numpulses;			// kinds of lamp that pulse, and of the light above what's from each
	float			*pulsedirect[MAX_PULSES], *pulsebounced[MAX_PULSES];	// only till it's gathered into pulsing
	float			(*pulseall[MAX_PULSES])[3], (*pulseone[MAX_PULSES])[3];
	byte			*gridkinds;			// a bit for each that a place has any of
	struct { unsigned mixed, sent; } *gridshown;	// sampling a cell need not upload it to Arena
	pulsed_t		*pulsed;			// each surface's
	float			*pulsing;
	size_t			numpulsing, maxpulsing;
	int				numpulsed, texels, worked;
	float			levels[MAX_PULSES];	// now
	float			swing;				// how far they're followed
	unsigned		pulseframe;
	byte			*patch;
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
static unsigned	changes;		// of the light that's drawn, on any map

extern cvar_t	r_enhancedlighting;
cvar_t	r_lamppulse = {"r_lamppulse", "1", true};			// how far the light of lamps that blink or flicker goes with them, 0 to 1
cvar_t	r_bakedquake3 = {"r_bakedquake3", "0.4", true};		// how much of the map's own light stays in the mix

/*
==============================================================================

LIGHT ON A SURFACE

==============================================================================
*/

static qboolean Cancelled (void)
{
	return SDL_AtomicGet (&bake.cancel) || R_RelightStopping ();
}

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

// which kind of lamp that pulses one is, -1 for none
static int Pulse (const maplamp_t *lamp)
{
	return lamp->style >= STYLE_PULSE && lamp->style < STYLE_PULSE + bake.numpulses ? lamp->style - STYLE_PULSE : -1;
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
surface are asked after by themselves.  It's added to what's there, at.
*/
static void Straight (near_t *list, int num, qboolean faint, int owner, float (*points)[3], float (*normals)[3], int numpoints, int at)
{
	const q3scene_t	*scene = bake.scene;
	const maplamp_t	*lamp;
	mapstrike_t		hit;
	vec3_t			way, color, end, side, up;
	float			amount, *out = bake.direct + (size_t)at*3, *pulse;
	const float		*fit;
	int				i, j, k, first, looks, clear;

	for (i=0 ; i<num ; i++)
	{
		if (list[i].faint != faint)
			continue;
		lamp = scene->lamps + list[i].lamp;
		first = list[i].lamp % numpoints;
		fit = bake.fit[bake.groups[list[i].lamp]];
		pulse = Pulse (lamp) >= 0 ? bake.pulsedirect[Pulse (lamp)] + (size_t)at*3 : NULL;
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
			{
				out[k] += color[k] * fit[k] / looks;
				if (pulse)
					pulse[k] += color[k] * fit[k] / looks;
			}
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
		gives[bake.numgroups*3 + k] = own[k] * Q3_LIGHTMAP_SHOWS;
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
		for (i=0 ; i<bake.numfaces && !Cancelled () ; i++)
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
	while (list && bake.asked && (index = SDL_AtomicAdd (&bake.next, 1)) < bake.numfaces && !Cancelled ())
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
	if (Most (own) < 250 * Q3_LIGHTMAP_SHOWS)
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
	for (turn=0 ; turn<FIT_TURNS && s && bake.asked && !Cancelled () ; turn++)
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
	int			pulses = 0;
	qboolean	faint = false;

	num = LampsNear (f, list);
	for (i=0 ; i<num ; i++)
	{
		faint |= list[i].faint;
		if (list[i].faint && Pulse (bake.scene->lamps + list[i].lamp) >= 0)
			pulses |= 1 << Pulse (bake.scene->lamps + list[i].lamp);
	}
	if (faint)
	{
		for (t=0 ; t<f->height && !Cancelled () ; t++)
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
					Straight (list, num, true, f->owner, points, normals, 1, at);
			}
		FillBetween (f, q, bake.direct);
		for (i=0 ; i<bake.numpulses ; i++)
			if (pulses & 1<<i)
				FillBetween (f, q, bake.pulsedirect[i]);
	}
	for (t=0 ; t<f->height && !Cancelled () ; t++)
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
				Straight (list, num, false, f->owner, points, normals, looks, at);
		}
}

// the straight light where a ray came to, and what of it's from each kind of lamp that pulses
static void LightAt (const mapstrike_t *hit, float *out, float (*pulses)[3])
{
	const q3scene_t		*scene = bake.scene;
	const q3surface_t	*q = &scene->surfaces[hit->surface];
	const unsigned		*in = scene->indexes + q->firstindex + hit->corner;
	const float			*from;
	float				at[2] = {0, 0};
	int					i, j, k, s, t;

	VectorCopy (vec3_origin, out);
	memset (pulses, 0, bake.numpulses * sizeof(*pulses));
	if (q->lightmap < 0)
	{
		from = Corners (bake.direct, q);
		for (i=0 ; i<3 ; i++)
			for (k=0 ; k<3 ; k++)
				out[k] += hit->part[i] * from[in[i]*3 + k];
		for (j=0 ; j<bake.numpulses ; j++)
			for (i=0, from=Corners (bake.pulsedirect[j], q) ; i<3 ; i++)
				for (k=0 ; k<3 ; k++)
					pulses[j][k] += hit->part[i] * from[in[i]*3 + k];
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

		for (k=0 ; k<3 ; k++)
			out[k] = own[k] * Q3_LIGHTMAP_SHOWS;
		return;
	}
	for (j=0 ; j<bake.numpulses ; j++)
		memcpy (pulses[j], bake.pulsedirect[j] + (from - bake.direct), sizeof(pulses[j]));
}

static void BounceTo (const bounceface_t *f, int at, int place)
{
	const float	*n = f->normals ? f->normals + at*3 : f->normal, *p = f->points + at*3;
	float		(*dirs)[3];
	mapstrike_t	hit;
	vec3_t		tangent, bitangent, end, light;
	float		pulses[MAX_PULSES][3], *out = bake.bounced + (size_t)place*3;
	int			i, j, k;

	E_BounceRays (&dirs);
	E_NormalFrame ((float *)n, tangent, bitangent);
	VectorCopy (vec3_origin, out);
	for (i=0 ; i<ENH_RAYS ; i++)
	{
		for (k=0 ; k<3 ; k++)
			end[k] = p[k] + BOUNCE_FAR * (tangent[k] * dirs[i][0] + bitangent[k] * dirs[i][1] + n[k] * dirs[i][2]);
		if (!R_BounceMapStrikes ((float *)p, end, f->owner, &hit) || hit.sky || hit.behind)
			continue;
		LightAt (&hit, light, pulses);
		for (k=0 ; k<3 ; k++)
			out[k] += light[k] * hit.color[k] / ENH_RAYS;
		for (j=0 ; j<bake.numpulses ; j++)
			if (pulses[j][0] || pulses[j][1] || pulses[j][2])
				for (k=0 ; k<3 ; k++)
					bake.pulsebounced[j][(size_t)place*3 + k] += pulses[j][k] * hit.color[k] / ENH_RAYS;
	}
}

static void BounceSurface (int index)
{
	const bounceface_t	*f = &bake.faces[index];
	const q3surface_t	*q = &bake.scene->surfaces[index];
	float		*out;
	int			s, t, i;

	for (t=0 ; t<f->height && !Cancelled () ; t++)
		for (s=0 ; s<f->width ; s++)
			if (f->list || Counts (f, s, t))
			{
				out = f->list ? Corners (bake.bounced, q) + s*3 : Texel (bake.bounced, q, f->s + s, f->t + t);
				if (bake.covered[(out - bake.bounced) / 3])
					BounceTo (f, t * f->width + s, (out - bake.bounced) / 3);
			}
	if (f->list)
		return;
	FillBetween (f, q, bake.bounced);
	for (i=0 ; i<bake.numpulses ; i++)
		FillBetween (f, q, bake.pulsebounced[i]);
}

/*
==============================================================================

THE GRID MODELS ARE LIT BY

==============================================================================
*/

typedef struct
{
	vec3_t	way, light;
	int		pulse;				// which kind of lamp that pulses it's from, or -1
} given_t;

// in a wall, or out of the map altogether
static qboolean Outside (vec3_t p)
{
	static const vec3_t	up = {0, 0, 1};

	if (bake.map->nodes ? Mod_PointInLeaf (p, bake.map)->contents == CONTENTS_SOLID : Collide_PointArea (bake.map->brushes, p) < 0)
		return true;		// a map that's only lit has no nodes here (gl_q3relight.c)
	return Walled (p, up);
}

// A place in a wall is lit from the open near it, if there's any, as the map's compiler has it
static qboolean GridPlace (int index, vec3_t p)
{
	const q3scene_t	*scene = bake.scene;
	const int		*size = scene->gridsize;
	int				at[3] = {index % size[0], index / size[0] % size[1], index / size[0] / size[1]}, i, k, step;
	vec3_t			middle;

	for (k=0 ; k<3 ; k++)
		middle[k] = p[k] = scene->gridorigin[k] + at[k] * scene->gridstep[k];
	if (!Outside (p))
		return true;
	for (step=9 ; step<=18 ; step+=9)
		for (i=0 ; i<8 ; i++)
		{
			for (k=0 ; k<3 ; k++)
				p[k] = middle[k] + (i & (1 << k) ? step : -step);
			if (!Outside (p))
				return true;
		}
	return false;
}

/*
All that comes to a place, and from where: what comes the way most does is
from one way, and a quarter of what doesn't is from all round, as is a
quarter of the first again, for no side to be too dark.  That's the sum the
map's compiler made.  A ray that strikes a lit wall has as much from there
as its share of all round it.
*/
static void LightPlace (int index, near_t *list, given_t *given)
{
	const q3scene_t	*scene = bake.scene;
	bounceface_t	here = {0};
	mapstrike_t		hit;
	vec3_t			p, end, way;
	float			facing, r, turn, *all = bake.gridall[index], *one = bake.gridone[index];
	const float		*fit;
	const byte		*own = scene->grid + (size_t)index*8;
	float			pulses[GRID_RAYS][MAX_PULSES][3];
	int				i, j, k, num, most, rays, first;

	if (!GridPlace (index, p))
		return;
	VectorCopy (p, here.mid);
	here.list = true;			// it faces every way
	most = LampsNear (&here, list);
	for (i=num=0 ; i<most ; i++)
	{
		MapLight_Lamp (scene->lamps + list[i].lamp, p, NULL, given[num].way, given[num].light);
		if (Most (given[num].light) < LAMP_LEAST || Stopped (p, scene->lamps + list[i].lamp, 0, &list[i].by))
			continue;
		fit = bake.fit[bake.groups[list[i].lamp]];
		for (k=0 ; k<3 ; k++)
			given[num].light[k] *= fit[k];
		given[num].pulse = Pulse (scene->lamps + list[i].lamp);
		num++;
	}
	if (Most (scene->sun) > 0)
	{
		VectorMA (p, SUN_FAR, (float *)scene->sundir, end);
		if (R_BounceMapStrikes (p, end, 0, &hit) && hit.sky)
		{
			fit = bake.fit[bake.groups[scene->numlamps]];
			VectorCopy (scene->sundir, given[num].way);
			for (k=0 ; k<3 ; k++)
				given[num].light[k] = scene->sun[k] * fit[k];
			given[num].pulse = -1;
			num++;
		}
	}
	first = num;
	for (i=0 ; i<GRID_RAYS ; i++)
	{	// evenly every way: a spiral down the sphere
		way[2] = 1 - (2 * i + 1) / (float)GRID_RAYS;
		r = sqrtf (1 - way[2] * way[2]);
		turn = i * 2.39996323f;
		way[0] = r * cosf (turn);
		way[1] = r * sinf (turn);
		VectorMA (p, BOUNCE_FAR, way, end);
		if (!R_BounceMapStrikes (p, end, 0, &hit) || hit.sky || hit.behind)
			continue;
		rays = num - first;
		LightAt (&hit, given[num].light, pulses[rays]);
		for (k=0 ; k<3 ; k++)
		{
			given[num].light[k] *= hit.color[k] * 4 / GRID_RAYS;
			for (j=0 ; j<bake.numpulses ; j++)
				pulses[rays][j][k] *= hit.color[k] * 4 / GRID_RAYS;
		}
		given[num].pulse = -1;
		VectorCopy (way, given[num].way);
		num++;
	}
	VectorCopy (vec3_origin, way);
	for (i=0 ; i<num ; i++)
		VectorMA (way, Grey (given[i].light), given[i].way, way);
	VectorNormalize (way);
	for (i=0 ; i<num ; i++)
	{
		facing = bound (0, DotProduct (given[i].way, way), 1);
		VectorMA (all, 0.25f * (1 - facing), given[i].light, all);
		VectorMA (one, facing, given[i].light, one);
		for (j=0 ; j<bake.numpulses ; j++)
		{	// the same sum, of what's from those
			float	*from = i >= first ? pulses[i - first][j] : given[i].pulse == j ? given[i].light : vec3_origin;

			VectorMA (bake.pulseall[j][index], 0.25f * (1 - facing), from, bake.pulseall[j][index]);
			VectorMA (bake.pulseone[j][index], facing, from, bake.pulseone[j][index]);
		}
	}
	VectorMA (all, 0.25f, one, all);
	for (j=0 ; j<bake.numpulses ; j++)
	{
		VectorMA (bake.pulseall[j][index], 0.25f, bake.pulseone[j][index], bake.pulseall[j][index]);
		if (Most (bake.pulseall[j][index]) + Most (bake.pulseone[j][index]) > LAMP_LEAST)
			bake.gridkinds[index] |= 1 << j;
	}
	VectorAdd (all, bake.gridleast, all);
	VectorCopy (way, bake.gridway[index]);
	bake.gridlit[index] = Grey (all) + Grey (one) > GRID_LOST * (Grey ((vec3_t){own[0], own[1], own[2]}) + Grey ((vec3_t){own[3], own[4], own[5]}));
}

static void FindLeast (void)
{
	const byte	*own = bake.scene->grid;
	int			i, k, any = 0;

	for (i=0 ; i<bake.numgrid ; i++, own+=8)
		if (own[0] + own[1] + own[2])
			for (k=0, any++ ; k<3 ; k++)
				bake.gridleast[k] = any == 1 ? own[k] : min (bake.gridleast[k], own[k]);
}

static int GridThread (void *data)
{
	near_t	*list = malloc ((bake.scene->numlamps + 1) * sizeof(*list));
	given_t	*given = malloc ((bake.scene->numlamps + 1 + GRID_RAYS) * sizeof(*given));
	const byte	*own;
	int		i, at;

	(void)data;
	SDL_SetThreadPriority (SDL_THREAD_PRIORITY_LOW);
	while (list && given && !Cancelled () && (at = SDL_AtomicAdd (&bake.next, 1) * GRID_ROW) < bake.numgrid)
		for (i=at ; i<at+GRID_ROW && i<bake.numgrid && !Cancelled () ; i++)
		{
			own = bake.scene->grid + (size_t)i*8;
			if (own[0] + own[1] + own[2])
				LightPlace (i, list, given);
		}
	free (list);
	free (given);
	return 0;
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

// how many times a surface's own color 255 is there: its corners' light goes no further than that
static int Shows (int at)
{
	return at < bake.scene->numlightmaps * PAGE_TEXELS ? Q3_LIGHTMAP_SHOWS : 1;
}

// ...and that as light is
static float Full (int at)
{
	return Shows (at) > 1 ? LIGHT_MOST : 1;
}

static void OwnLight (float *own)
{
	int		i;

	for (i=0 ; i<256 ; i++)
		own[i] = powf (i / 255.0f, 2.2f);
}

static float	curve[CURVE_STEPS], shown[CURVE_STEPS], owns[256];

static void MakeCurves (void)
{
	int		i;

	for (i=0 ; i<CURVE_STEPS ; i++)
	{
		curve[i] = powf (i / (255.0f * CURVE_FINE), LIGHT_POWER);
		shown[i] = powf ((float)i / (CURVE_STEPS - 1), 2 / 2.2f) * 255 + 0.5f;		// by its square root, for the dark to be as fine
	}
	OwnLight (owns);
}

// light as it adds up: 1 for all of a surface's own color
static void Curve (const float *light, float gain, float *out)
{
	float	at;
	int		k;

	for (k=0 ; k<3 ; k++)
	{
		at = max (light[k], 0) * CURVE_FINE + 0.5f;
		out[k] = gain * (at < CURVE_STEPS ? curve[(int)at] : powf (light[k] / 255, LIGHT_POWER));
	}
}

// what the map's own is, as light is
static void OwnLit (int at, float *out)
{
	const byte	*from = Own (at);
	float		full = Full (at);
	int			k;

	for (k=0 ; k<3 ; k++)
		out[k] = owns[from[k]] * full;
}

// full: what 255 is
static byte Shown (float light, float full)
{
	return shown[(int)(sqrtf (bound (0, light / full, 1)) * (CURVE_STEPS - 1) + 0.5f)];
}

// a place's new light, near as much as it can show only ever closer to it, in the same hue
static void Bend (const float *light, float gain, float full, float *out)
{
	float	most, less;

	Curve (light, gain, out);
	most = Most (out) / full;
	if (most <= 0.7f)
		return;
	less = (0.7f + 0.3f * (1 - expf ((0.7f - most) / 0.3f))) / most;
	VectorScale (out, less, out);
}

static void NewLight (int at, float gain, float *out)
{
	vec3_t	light;

	VectorAdd ((bake.direct + at*3), (bake.bounced + at*3), light);
	Bend (light, gain, Full (at), out);
}

/*
Light that bounces and has soft edges reaches where the map's own didn't, so
at the same brightness over all, the dark places are brighter and there's
less between them and the lit ones: it looks washed out.  The map's makers
chose how dark the dark is.  So the new light says where it's brighter than
elsewhere, and the map's own how bright that is: as much of the map's as dark
as it was, and as bright.
*/
static int ToneStep (float grey)
{	// by its square root, near to how bright it looks
	return sqrtf (bound (0, grey / LIGHT_MOST, 1)) * (TONE_STEPS - 1) + 0.5f;
}

static void MakeTone (const double *ours, const double *own, float *tone)
{
	double	sum = 0, below = 0, want;
	float	to, least;
	int		i, at = 0;

	for (i=0 ; i<TONE_STEPS ; i++)
	{
		least = i / (float)(TONE_STEPS - 1);
		tone[i] = i ? tone[i-1] : 0;
		if (ours[i] <= 0)
			continue;
		want = sum + ours[i] / 2;			// the middle of those
		sum += ours[i];
		while (at < TONE_STEPS - 1 && below + own[at] < want)
			below += own[at++];
		to = (at + (own[at] > 0 ? bound (0, (want - below) / own[at], 1) - 0.5 : 0)) / (TONE_STEPS - 1);
		to = max (to, 0);
		tone[i] = max (to * to, TONE_LEAST * least * least) * LIGHT_MOST;
	}
}

// What light is taken times, and what there's then to be added of no color:
// the map's own has a little where what's worked out has none.  full: as much as can be shown
static float Tone (const float *tone, const float *light, float full, float *more)
{
	float	grey = Grey (light), want = tone[ToneStep (grey)], most = Most (light), by = TONE_MOST;

	if (want < grey * by)
		by = want / grey;
	*more = max (want - grey * by, 0);		// rounding can leave that a hair below none, which has no root
	if (most * by + *more > full)			// no more than can be shown, in the same hue
	{
		*more = 0;
		by = min (by, full / most);
	}
	return by;
}

// What the map's own is, by how bright it's shown.  Each of its 256 levels is all the steps to the next
static void CountOwn (double *own, float grey, float spread)
{
	int		i, first = ToneStep (powf (max (sqrtf (grey) - spread, 0), 2)), last = ToneStep (powf (sqrtf (grey) + spread, 2));

	for (i=first ; i<=last ; i++)
		own[i] += 1.0 / (last - first + 1);
}

/*
One color of the new light with the map's own.  An even mix would leave most of
the new where the map has a black shadow, and grey it.  So the darker the map's
own is next to the new, the less of the new there is, but for a mix of 0, which
is the new alone.  Where the map's own is brighter it's an even mix
*/
static float Blend (float own, float light, float mix)
{
	float	holds = mix * mix, much = 1 - mix;

	if (own < light)
		much *= (holds * own / light + DARK_HOLD) / (holds + DARK_HOLD);
	return own + (light - own) * much;
}

// ...mixed with the map's own
static void Mixed (int at, const float *light, float mix, float *out)
{
	vec3_t	own;
	int		k;

	OwnLit (at, own);
	Bend (light, bake.gain, Full (at), out);
	for (k=0 ; k<3 ; k++)
		out[k] = Blend (own[k], out[k], mix);
}

// steady: what it has over time, which says how it's shown.  By the light of
// the moment, a lamp that dims would have some of that made up for
static void MixLight (int at, const float *light, const float *steady, float mix, byte *out)
{
	vec3_t	both;
	float	by, more, most, full = Full (at);
	int		k;

	Mixed (at, steady, mix, both);
	by = Tone (bake.tone, both, full, &more);
	if (light != steady)
	{
		Mixed (at, light, mix, both);
		most = (Most (both) * by + more) / full;
		if (most > 1)
		{
			by /= most;
			more /= most;
		}
	}
	for (k=0 ; k<3 ; k++)
		out[k] = Shown (both[k] * by + more, full);
}

// The map's lamps, as its makers wrote them, can come to more light than they
// saw or less: the light they saved says how much there should be.  It's by
// light up to a wall's own color: the few places past that would outweigh all
// the rest, and how bright they're shown is for MakeTone to say
static void MatchLight (void)
{
	double	saved = 0, ours;
	vec3_t	light;
	int		i, pass;

	bake.gain = 1;
	for (i=0 ; i<bake.count ; i++)
		if (bake.covered[i] && !(bake.covered[i] & BESIDE))
		{
			OwnLit (i, light);
			if (Most (light) > 1)
				VectorScale (light, 1 / Most (light), light);
			saved += Grey (light);
		}
	for (pass=0 ; pass<4 ; pass++)		// what's bright gives way, so it takes a few
	{
		for (i=0, ours=0 ; i<bake.count ; i++)
			if (bake.covered[i] && !(bake.covered[i] & BESIDE))
			{
				VectorAdd ((bake.direct + i*3), (bake.bounced + i*3), light);
				Bend (light, bake.gain, 1, light);
				ours += Grey (light);
			}
		if (ours <= 0)
		{	// nothing lights it that it says of
			memset (bake.covered, 0, bake.count);
			memset (bake.gridlit, 0, bake.numgrid);
			return;
		}
		bake.gain = bound (GAIN_LEAST, bake.gain * saved / ours, GAIN_MOST);
	}
}

static int CompareFloats (const void *a, const void *b)
{
	return *(const float *)a < *(const float *)b ? -1 : *(const float *)a > *(const float *)b;
}

// The same of the grid: what the middle one of its places needs from all round, of those that show how much that is
static void MatchGrid (const float *own)
{
	const byte	*from;
	float	*needs = malloc ((bake.numgrid + 1) * sizeof(*needs));
	vec3_t	saved, light;
	int		i, k, num = 0;

	bake.gridgain = 1;
	for (i=0, from=bake.scene->grid ; i<bake.numgrid && needs ; i++, from+=8)
	{
		if (!bake.gridlit[i] || max (from[0], max (from[1], from[2])) > 250 || max (from[3], max (from[4], from[5])) < 20)
			continue;
		for (k=0 ; k<3 ; k++)
			saved[k] = own[from[k]];
		Curve (bake.gridall[i], 1, light);
		if (Grey (light) > 0)
			needs[num++] = Grey (saved) / Grey (light);
	}
	if (num)
	{
		qsort (needs, num, sizeof(float), CompareFloats);
		bake.gridgain = bound (GAIN_LEAST, needs[num / 2], GAIN_MOST);
	}
	free (needs);
}

// which way a place of the map's own grid has its light from, as Quake3_LightPast reads it
static void OwnWay (const byte *own, float *way)
{
	float	pitch = own[6] * 2 * (float)M_PI / 255, yaw = own[7] * 2 * (float)M_PI / 255;

	way[0] = cosf (yaw) * sinf (pitch);
	way[1] = sinf (yaw) * sinf (pitch);
	way[2] = cosf (pitch);
}

// A place of the grid's light from all round, and that with what's from one way, each mixed as a wall's is
static void PlaceLight (int i, float mix, const float *all, const float *one, float *round, float *both)
{
	const byte	*own = bake.scene->grid + (size_t)i*8;
	vec3_t		sum;
	int			k;

	VectorAdd (all, one, sum);
	Curve (sum, bake.gridgain, both);
	Curve (all, bake.gridgain, round);
	for (k=0 ; k<3 ; k++)
	{
		round[k] = Blend (owns[own[k]], round[k], mix);
		both[k] = Blend (powf ((own[k] + own[3+k]) / 255.0f, 2.2f), both[k], mix);
	}
}

// ...as it's drawn, the one way having the difference.  levels is how bright
// the lamps that pulse are, NULL for as they are over time
static void MixPlace (int i, float mix, const float *levels)
{
	const byte	*own = bake.scene->grid + (size_t)i*8;
	byte		*to = bake.relit.grid + (size_t)i*8;
	vec3_t		all, one, both, way, round;
	float		a, b, by, more, pitch, yaw;
	int			j, k;

	memcpy (to, own, 8);
	if (!bake.gridlit[i] || mix >= 1)
		return;
	VectorCopy (bake.gridall[i], all);
	VectorCopy (bake.gridone[i], one);
	PlaceLight (i, mix, all, one, round, both);
	by = Tone (bake.gridtone, both, LIGHT_MOST, &more);		// by its steady light, as a wall's.  Both ways' together go that far
	for (j=0 ; levels && j<bake.numpulses ; j++)
		if (bake.gridkinds[i] & 1<<j)
			for (k=0 ; k<3 ; k++)
			{
				all[k] = max (all[k] + bake.pulseall[j][i][k] * (levels[j] - 1), 0);
				one[k] = max (one[k] + bake.pulseone[j][i][k] * (levels[j] - 1), 0);
			}
	if (levels)
		PlaceLight (i, mix, all, one, round, both);
	for (k=0 ; k<3 ; k++)
	{
		a = powf (round[k] * by + more, 1 / 2.2f) * 255;
		b = powf (both[k] * by + more, 1 / 2.2f) * 255;
		to[k] = min (a, 255) + 0.5f;
		to[3+k] = bound (0, b - a, 255) + 0.5f;
	}
	if (!(to[0] + to[1] + to[2]))
		to[0] = to[1] = to[2] = 1;		// without any it would be a place in a wall
	OwnWay (own, way);
	VectorScale (way, Grey ((vec3_t){own[3], own[4], own[5]}) * mix, way);
	VectorMA (way, Grey (one) * (1 - mix), bake.gridway[i], way);
	if (!VectorNormalize (way))
		return;
	pitch = acosf (bound (-1, way[2], 1));
	yaw = atan2f (way[1], way[0]);
	if (yaw < 0)
		yaw += 2 * M_PI;
	to[6] = pitch * 255 / (2 * M_PI) + 0.5f;
	to[7] = yaw * 255 / (2 * M_PI) + 0.5f;
}

static void MakeTones (float mix)
{
	double		ours[TONE_STEPS], own[TONE_STEPS];
	const byte	*from;
	vec3_t		light, all;
	int			i, k;

	memset (ours, 0, sizeof(ours));
	memset (own, 0, sizeof(own));
	for (i=0 ; i<bake.count ; i++)
		if (bake.covered[i] && !(bake.covered[i] & BESIDE))
		{
			VectorAdd ((bake.direct + i*3), (bake.bounced + i*3), light);
			Mixed (i, light, mix, light);
			ours[ToneStep (Grey (light))]++;
			OwnLit (i, light);
			CountOwn (own, Grey (light), 0.002f);
		}
	MakeTone (ours, own, bake.tone);

	memset (ours, 0, sizeof(ours));
	memset (own, 0, sizeof(own));
	for (i=0, from=bake.scene->grid ; i<bake.numgrid ; i++, from+=8)
		if (bake.gridlit[i])
		{
			PlaceLight (i, mix, bake.gridall[i], bake.gridone[i], all, light);
			ours[ToneStep (Grey (light))]++;
			for (k=0 ; k<3 ; k++)
				light[k] = powf ((from[k] + from[3+k]) / 255.0f, 2.2f);
			CountOwn (own, Grey (light), 0.002f);
		}
	MakeTone (ours, own, bake.gridtone);
}

static void Mix (float mix)
{
	vec3_t		light;
	int			i;

	bake.mix = mix;
	if (mix < 1)
		MakeTones (mix);
	for (i=0 ; i<bake.numgrid ; i++)
		MixPlace (i, mix, NULL);
	memset (bake.gridshown, 0, bake.numgrid * sizeof(*bake.gridshown));
	for (i=0 ; i<bake.count ; i++)
		if (!bake.covered[i] || mix >= 1)
			memcpy (bake.shown + i*3, Own (i), 3);
		else
		{
			VectorAdd ((bake.direct + i*3), (bake.bounced + i*3), light);
			MixLight (i, light, light, mix, bake.shown + i*3);
		}
}

/*
==============================================================================

LAMPS THAT PULSE

==============================================================================
*/

// where a surface's texels, or its corners, are among all of them: the first of a row, and how many it has
static int Row (int index, int t, int *width)
{
	const bounceface_t	*f = &bake.faces[index];
	const q3surface_t	*q = &bake.scene->surfaces[index];

	*width = f->width;
	return ((f->list ? Corners (bake.direct, q) : Texel (bake.direct, q, f->s, f->t + t)) - bake.direct) / 3;
}

// What each kind gives a surface, where that's enough to see.  All that was worked out for them can go then
static void GatherPulses (void)
{
	const bounceface_t	*f;
	pulsed_t	*p;
	vec3_t		light, less, all, left;
	float		most, full, *out;
	size_t		need;
	int			i, j, k, s, t, at, width;

	for (i=0 ; i<bake.numfaces && !Cancelled () ; i++)
	{
		f = &bake.faces[i];
		p = &bake.pulsed[i];
		p->first = bake.numpulsing;
		need = (size_t)f->width * f->height * 3;
		for (j=0 ; j<bake.numpulses && bake.lit[i] && need ; j++)
		{
			if (bake.numpulsing + need > bake.maxpulsing)
			{
				bake.maxpulsing = bake.maxpulsing * 2 + need;
				out = realloc (bake.pulsing, bake.maxpulsing * sizeof(*out));
				if (!out)
				{	// the rest stay as they are
					bake.maxpulsing = bake.numpulsing;
					return;
				}
				bake.pulsing = out;
			}
			out = bake.pulsing + bake.numpulsing;
			for (t=0, most=0 ; t<f->height ; t++)
				for (at=Row (i, t, &width), s=0 ; s<width ; s++, at++, out+=3)
				{
					VectorAdd ((bake.pulsedirect[j] + (size_t)at*3), (bake.pulsebounced[j] + (size_t)at*3), out);
					if (!bake.covered[at] || Most (out) <= 0)
						continue;
					VectorAdd ((bake.direct + (size_t)at*3), (bake.bounced + (size_t)at*3), light);
					VectorSubtract (light, out, less);
					full = Full (at);
					Bend (light, bake.gain, full, all);
					Bend (less, bake.gain, full, left);
					for (k=0 ; k<3 ; k++)
						most = max (most, (Shown (all[k], full) - Shown (left[k], full)) * Shows (at));
				}
			if (most < PULSE_FAINT)
				continue;
			p->much[p->num] = most;
			p->levels[p->num] = 1;
			p->kinds[p->num++] = j;
			bake.numpulsing += need;
		}
		if (p->num)
		{
			bake.numpulsed++;
			bake.texels += need / 3;
		}
	}
	for (i=0 ; i<MAX_PULSES ; i++)
	{
		free (bake.pulsedirect[i]);
		free (bake.pulsebounced[i]);
		bake.pulsedirect[i] = bake.pulsebounced[i] = NULL;
	}
}

// Both renderers use the same lamp levels for surfaces, grid and water.
static void ApplyPulses (float swing)
{
	float	level;
	int		i, num = R_Quake3Pulses ();

	if (swing != bake.swing)
	{
		bake.swing = swing;
		changes++;			// models have it at once too, paused or not
	}
	for (i=0 ; i<num ; i++)
	{
		level = swing > 0 ? 1 + (R_Quake3Pulse (i) - 1) * swing : 1;
		if (i < bake.numpulses && level != bake.levels[i])
		{
			bake.levels[i] = level;
			bake.pulseframe = r_framecount;
		}
		// the map's own part stays.  In steps, as water's is worked out afresh at each
		d_lightstylevalue[STYLE_PULSE + i] = (int)((bake.mix + (1 - bake.mix) * level) * 32 + 0.5f) * 8;
	}
}

// How bright they are this frame, for their light here, their shadows and
// what they give water.  Till the new light's ready they're steady, and what
// the bake's thread may still be at isn't looked at
static void PulseLevels (float fade)
{
	float	swing;

	if (bake.map != cl.worldmodel || !bake.ready)
	{
		int i, num = R_Quake3Pulses ();

		for (i=0 ; i<num ; i++)
			d_lightstylevalue[STYLE_PULSE + i] = 256;
		return;
	}
	swing = fade >= 1 && bake.mix < 1 ? bound (0, r_lamppulse.value, 1) * bound (0, (realtime - bake.came - FADE_TIME) / PULSE_TIME, 1) : 0;
	ApplyPulses (swing);
}

/*
================
R_Quake3BakeShow

Surfaces about to be drawn: those whose lamps are brighter or dimmer than
when their light was last sent have it worked out again.  When there are too
many for one frame the rest wait for the next
================
*/
void R_Quake3BakeShow (const int *surfaces, int num)
{
	const bounceface_t	*f;
	const float	*from;
	pulsed_t	*p;
	vec3_t		light, steady;
	float		off, by[MAX_PULSES];
	byte		*out;
	qboolean	still;
	int			i, j, k, n, s, t, at, width;

	if (!bake.ready || bake.map != cl.worldmodel || bake.fade < 1 || !bake.numpulsed)
		return;
	for (n=0 ; n<num && bake.worked<PULSE_TEXELS ; n++)
	{
		i = surfaces[(n + (unsigned)r_framecount * 61) % num];		// not always the same that wait
		p = &bake.pulsed[i];
		if (!p->num)
			continue;
		for (j=0, off=0, still=true ; j<p->num ; j++)
		{
			by[j] = bake.levels[p->kinds[j]];
			still &= by[j] == 1;
			off += fabsf (by[j] - p->levels[j]) * p->much[j];
		}
		if (off * (1 - bake.mix) < PULSE_CHANGE && !(still && off > 0))
			continue;
		f = &bake.faces[i];
		from = bake.pulsing + p->first;
		for (t=0, out=bake.patch ; t<f->height ; t++)
			for (at=Row (i, t, &width), s=0 ; s<width ; s++, at++, out+=3, from+=3)
			{
				if (!bake.covered[at])
				{
					memcpy (out, Own (at), 3);
					continue;
				}
				VectorAdd ((bake.direct + (size_t)at*3), (bake.bounced + (size_t)at*3), light);
				VectorCopy (light, steady);
				for (j=0 ; j<p->num ; j++)
					for (k=0 ; k<3 ; k++)
						light[k] += from[(size_t)j * f->width * f->height * 3 + k] * (by[j] - 1);
				MixLight (at, light, steady, bake.mix, out);
			}
		memcpy (p->levels, by, p->num * sizeof(by[0]));
		R_Quake3PatchLight (i, f->s, f->t, f->width, f->height, bake.patch);
		bake.worked += f->width * f->height;
	}
}

// Only corners that contribute to the new light. An off-grid corner's
// linear index can otherwise fall in the next row or layer.
static int GridCorner (int cell, int lit, int i)
{
	const int	*size = bake.scene->gridsize;
	int			at;

	if (!(lit & (1 << i)))
		return -1;
	at = cell + (i & 1) + ((i >> 1 & 1) + (i >> 2 & 1) * size[1]) * size[0];
	return at < bake.numgrid && bake.gridlit[at] && bake.gridkinds[at] ? at : -1;
}

// the places of the grid round one, as their lamps are now
static void FreshenGrid (vec3_t p, void (*patch) (int place, const byte *light))
{
	float		corners[8][3];
	int			i, j, cell, at, lit;

	if (!bake.pulseframe || bake.mix >= 1)
		return;
	lit = Quake3_LightCorners (bake.scene, p, corners, &cell);
	for (i=0 ; i<8 && cell>=0 ; i++)
	{
		at = GridCorner (cell, lit, i);
		if (at < 0)
			continue;
		if (bake.gridshown[at].mixed != bake.pulseframe)
		{
			for (j=0 ; j<bake.numpulses && bake.levels[j] == 1 ; j++)
				;
			MixPlace (at, bake.mix, j < bake.numpulses ? bake.levels : NULL);
			bake.gridshown[at].mixed = bake.pulseframe;
		}
		if (patch && bake.gridshown[at].sent != bake.pulseframe)
		{
			patch (at, bake.relit.grid + (size_t)at*8);
			bake.gridshown[at].sent = bake.pulseframe;
		}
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
	while (list && (i = SDL_AtomicAdd (&bake.next, 1)) < bake.numfaces && !Cancelled ())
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
	while ((i = SDL_AtomicAdd (&bake.next, 1)) < bake.numfaces && !Cancelled ())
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
	double	start = CPU_Now ();

	(void)data;
	FindSurfaces ();
	Group ();
	Together (FitThread);
	Fit ();
	Together (LightThread);
	Together (BounceThread);
	if (!Cancelled ())
	{
		FindLeast ();
		Together (GridThread);
	}
	if (!Cancelled ())
	{
		MatchLight ();
		MatchGrid (owns);
		Mix (bake.mix);
		GatherPulses ();
	}
	bake.took = CPU_Now () - start;
	SDL_AtomicSet (&bake.done, 1);
	return 0;
}

// The map's about to go, or the triangles it's worked out among
void R_Quake3BakeStop (void)
{
	int		i;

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
	free (bake.gridall);
	free (bake.gridone);
	free (bake.gridway);
	free (bake.gridlit);
	free (bake.relit.grid);
	for (i=0 ; i<MAX_PULSES ; i++)
	{
		free (bake.pulsedirect[i]);
		free (bake.pulsebounced[i]);
		free (bake.pulseall[i]);
		free (bake.pulseone[i]);
	}
	free (bake.gridkinds);
	free (bake.gridshown);
	free (bake.pulsed);
	free (bake.pulsing);
	free (bake.patch);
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
	int			i, most = 0;
	qboolean	room = true;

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
	bake.numgrid = bake.scene->gridsize[0] ? bake.scene->gridsize[0] * bake.scene->gridsize[1] * bake.scene->gridsize[2] : 0;
	bake.gridall = calloc (bake.numgrid + 1, sizeof(*bake.gridall));
	bake.gridone = calloc (bake.numgrid + 1, sizeof(*bake.gridone));
	bake.gridway = calloc (bake.numgrid + 1, sizeof(*bake.gridway));
	bake.gridlit = calloc (bake.numgrid + 1, 1);
	bake.relit = *bake.scene;
	bake.relit.grid = calloc (bake.numgrid + 1, 8);
	bake.gridkinds = calloc (bake.numgrid + 1, 1);
	bake.gridshown = calloc (bake.numgrid + 1, sizeof(*bake.gridshown));
	bake.pulsed = calloc (num + 1, sizeof(*bake.pulsed));
	for (i=0 ; i<num ; i++)
		most = max (most, faces[i].width * faces[i].height);
	bake.patch = malloc ((size_t)most * 3 + 1);
	bake.numpulses = R_Quake3Pulses ();
	for (i=0 ; i<bake.numpulses ; i++)
	{
		bake.levels[i] = 1;
		bake.pulsedirect[i] = calloc (bake.count + 1, 3 * sizeof(float));
		bake.pulsebounced[i] = calloc (bake.count + 1, 3 * sizeof(float));
		bake.pulseall[i] = calloc (bake.numgrid + 1, sizeof(*bake.pulseall[i]));
		bake.pulseone[i] = calloc (bake.numgrid + 1, sizeof(*bake.pulseone[i]));
		room &= bake.pulsedirect[i] && bake.pulsebounced[i] && bake.pulseall[i] && bake.pulseone[i];
	}
	MakeCurves ();
	if (!room || !bake.gridkinds || !bake.gridshown || !bake.pulsed || !bake.patch || !bake.gridall || !bake.gridone || !bake.gridway || !bake.gridlit || !bake.relit.grid || !bake.lit || !bake.groups || !bake.direct || !bake.bounced || !bake.covered || !bake.shown)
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

// All of it at once, for gl_q3relight.c, which waits.  False for a map that doesn't say what lit it
qboolean R_Quake3BakeNow (const byte **light, const byte **covered, const byte **grid)
{
	if (!Ready (true))
		return false;
	*light = bake.shown;
	*covered = bake.covered;
	*grid = bake.relit.grid;
	return true;
}

// As R_Quake3BakeFrame and R_Quake3BakeShow have a map that's drawn here follow
// its lamps, for one that's drawn by Quake III's own renderer (gl_q3relight.c)
void R_Quake3BakeFollow (float swing, const int *surfaces, int num)
{
	if (!bake.ready || bake.map != cl.worldmodel)
		return;
	ApplyPulses (bake.mix < 1 ? bound (0, swing, 1) : 0);
	if (bake.mix >= 1)
		return;
	bake.fade = 1;
	bake.worked = 0;
	R_Quake3BakeShow (surfaces, num);
}

// Arena only follows lamps at full strength. While switching lighting,
// use the same interpolation for the water's grid samples as for the world.
void R_Quake3BakeWater (float fade)
{
	if (!bake.ready || bake.map != cl.worldmodel)
		return;
	if (fade < 1 || bake.fade < 1)
		ApplyPulses (0);
	bake.fade = fade;
}

void R_Quake3BakeGridAt (vec3_t p, void (*patch) (int place, const byte *light))
{
	if (bake.ready && bake.map == cl.worldmodel)
		FreshenGrid (p, patch);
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
	int		i, j;

	if (!cl.worldmodel || !cl.worldmodel->quake3)
		return;
	bake.worked = 0;
	if (!ENHANCED (r_enhancedlighting) || !Ready (false))
		fade = 0;
	else
		fade = bound (0, (realtime - bake.came) / FADE_TIME, 1);
	if (bake.map != cl.worldmodel || !bake.ready)
	{
		PulseLevels (0);
		return;
	}
	if (fade > 0 && bake.mix != WantedMix ())
	{
		Mix (WantedMix ());
		bake.fade = -1;
	}
	PulseLevels (fade);			// by the mix there is now, for models to be lit by both at once
	if (fade == bake.fade)
		return;
	bake.fade = fade;
	changes++;
	R_Quake3SetLight (bake.shown, bake.covered, bake.relit.grid, fade);
	for (i=0 ; i<bake.numfaces ; i++)		// which is as they are over time
		for (j=0 ; j<bake.pulsed[i].num ; j++)
			bake.pulsed[i].levels[j] = 1;
}

// changes whenever the light that's drawn does, so models can keep up with the walls
unsigned R_Quake3BakeChanges (void)
{
	return changes;
}

// changes whenever a lamp that pulses is brighter or dimmer than it was
unsigned R_Quake3BakePulse (void)
{
	return bake.pulseframe;
}

// whether any of those is part of a model's light at a place
qboolean R_Quake3BakePulsesAt (vec3_t p)
{
	float	corners[8][3];
	int		i, cell, lit;

	if (!bake.ready || bake.map != cl.worldmodel)
		return false;
	lit = Quake3_LightCorners (bake.scene, p, corners, &cell);
	for (i=0 ; i<8 && cell>=0 ; i++)
		if (GridCorner (cell, lit, i) >= 0)
			return true;
	return false;
}

/*
================
R_Quake3BakeLight

A model's light at a place, as Quake3_LightPast has it: the new, once it's
drawn on the walls, or the map's own
================
*/
void R_Quake3BakeLight (vec3_t p, int hidden, vec3_t ambient, vec3_t directed, vec3_t dir)
{
	const q3scene_t	*scene = cl.worldmodel->quake3;
	float	fade = bake.ready && bake.map == cl.worldmodel ? bound (0, bake.fade, 1) : 0;
	vec3_t	all, one, way;
	int		i;

	if (fade < 1)
		Quake3_LightPast (scene, p, hidden, ambient, directed, dir);
	if (fade <= 0)
		return;
	FreshenGrid (p, NULL);
	Quake3_LightPast (&bake.relit, p, hidden, all, one, way);
	if (fade >= 1)
	{
		VectorCopy (all, ambient);
		VectorCopy (one, directed);
		VectorCopy (way, dir);
		return;
	}
	for (i=0 ; i<3 ; i++)
	{
		ambient[i] += (all[i] - ambient[i]) * fade;
		directed[i] += (one[i] - directed[i]) * fade;
		dir[i] += (way[i] - dir[i]) * fade;
	}
	VectorNormalize (dir);
}

// The grid's, all the new against all of the map's own: how much a model facing it has, how much of that's from all round, and which way it comes
static void GridInfo (void)
{
	const byte	*own = bake.scene->grid;
	float		*apart = malloc ((bake.numgrid + 1) * sizeof(*apart)), *turned = malloc ((bake.numgrid + 1) * sizeof(*turned));
	double		sums[4] = {0};
	vec3_t		light, all, way;
	int			i, k, num = 0, ways = 0;

	for (i=0 ; i<bake.numgrid && apart && turned ; i++, own+=8)
	{
		if (!bake.gridlit[i])
			continue;
		for (k=0 ; k<3 ; k++)
		{
			all[k] = powf (own[k] / 255.0f, 2.2f);
			light[k] = powf ((own[k] + own[3+k]) / 255.0f, 2.2f);
		}
		sums[0] += min (Grey (light), 1);
		sums[1] += Grey (all);
		apart[num] = min (Grey (light), 1) + 0.02f;
		VectorAdd (bake.gridall[i], bake.gridone[i], all);
		Curve (all, bake.gridgain, light);
		Curve (bake.gridall[i], bake.gridgain, all);
		sums[2] += min (Grey (light), 1);
		sums[3] += min (Grey (all), 1);
		apart[num] = fabsf (log2f ((min (Grey (light), 1) + 0.02f) / apart[num]));
		num++;
		if (Grey ((vec3_t){own[3], own[4], own[5]}) < 20 || Grey (bake.gridone[i]) < 20)
			continue;
		OwnWay (own, way);
		turned[ways++] = acosf (bound (-1, DotProduct (way, bake.gridway[i]), 1)) * 180 / M_PI;
	}
	if (num)
	{
		qsort (apart, num, sizeof(float), CompareFloats);
		qsort (turned, ways, sizeof(float), CompareFloats);
		Con_Printf ("models: the map's own light: mean %.3f, %.3f all round; the new: %.3f, %.3f; %.1f doublings apart, at most %.1f in all but a tenth; %.0f degrees apart; brightness x%.2f, %i places\n",
			sums[0] / num, sums[1] / num, sums[2] / num, sums[3] / num, apart[num / 2], apart[num * 9 / 10], ways ? turned[ways / 2] : 0, bake.gridgain, num);
	}
	free (apart);
	free (turned);
}

#define	INFO_BLACK		16		// of 255

// How dark the dark of it's shown, and how bright the bright, by the map's own light and as it's drawn
static void ToneInfo (void)
{
	int			counts[2][255*Q3_LIGHTMAP_SHOWS+1] = {{0}}, at[2][3] = {{0}}, i, j, k, num = 0, sum, blacks = 0;
	double		black[2] = {0}, grey[2];
	static const float	parts[3] = {0.1f, 0.5f, 0.9f};
	const byte	*from;

	for (i=0 ; i<bake.count ; i++)
		if (bake.covered[i] && !(bake.covered[i] & BESIDE))
		{
			for (j=0 ; j<2 ; j++)
			{
				from = j ? bake.shown + i*3 : Own (i);
				grey[j] = Grey ((vec3_t){from[0], from[1], from[2]}) * Shows (i);
				counts[j][min ((int)grey[j], 255*Q3_LIGHTMAP_SHOWS)]++;
			}
			if (grey[0] < INFO_BLACK)
			{
				black[0] += grey[0];
				black[1] += grey[1];
				blacks++;
			}
			num++;
		}
	for (j=0 ; j<2 ; j++)
		for (k=0 ; k<3 ; k++)
			for (i=sum=0 ; i<=255*Q3_LIGHTMAP_SHOWS && (sum += counts[j][i]) < parts[k] * num ; i++)
				at[j][k] = i + 1;
	Con_Printf ("darkest tenth, middle and brightest tenth, of 255: the map's own %i %i %i; as drawn %i %i %i\n",
		at[0][0], at[0][1], at[0][2], at[1][0], at[1][1], at[1][2]);
	Con_Printf ("where the map's own is under %i: mean %.1f; as drawn %.1f\n", INFO_BLACK, black[0] / max (blacks, 1), black[1] / max (blacks, 1));
}

/*
================
R_Quake3BakeInfo

The new light against the map's own, for r_lightinfo: the mean of each, and
how far apart they are in half of their places and in all but a tenth, in
doublings.  Waits for it first
================
*/
void R_Quake3BakeInfo (void)
{
	const q3scene_t	*scene = cl.worldmodel->quake3;
	double		sums[2][3];
	float		*apart, by, more;
	vec3_t		saved, light;
	int			i, k, kind, num, left = 0;

	if (!ENHANCED (r_enhancedlighting) || !Ready (true) || !(apart = malloc ((bake.count + 1) * sizeof(*apart))))
		return;
	for (i=0 ; i<scene->numsurfaces ; i++)
		if (scene->surfaces[i].numindexes && scene->surfaces[i].lightmap >= 0 && !bake.lit[i])
			left++;
	Con_Printf ("Quake III map's enhanced light: %i lamps, %.1f s, brightness x%.2f, %i surfaces keep the map's own\n",
		scene->numlamps, bake.took, bake.gain, left);
	for (i=k=0 ; i<scene->numlamps ; i++)
		k += Pulse (&scene->lamps[i]) >= 0;
	Con_Printf ("lamps that pulse: %i, of %i kinds, on %i surfaces with %i texels\n", k, bake.numpulses, bake.numpulsed, bake.texels);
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
	MakeTones (0);			// as it's shown with none of the map's own in it
	for (kind=0 ; kind<KINDS ; kind++)
	{
		memset (sums, 0, sizeof(sums));
		for (i=num=0 ; i<bake.count ; i++)
		{
			if (bake.covered[i] != kind + 1)
				continue;
			NewLight (i, bake.gain, light);
			by = Tone (bake.tone, light, Full (i), &more);
			OwnLit (i, saved);
			for (k=0 ; k<3 ; k++)
			{
				light[k] = light[k] * by + more;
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
	MakeTones (bake.mix);
	ToneInfo ();
	GridInfo ();
}
