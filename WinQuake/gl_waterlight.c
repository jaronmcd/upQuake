/*
Copyright (C) 1996-1997 Id Software, Inc.
Copyright (C) 2026 the upQuake developers
Modified by the upQuake developers on 2026-12-29, 2026-12-30 and 2027-01-01.
Modified 2026-12-16, 2026-12-17 and 2026-12-20 for water lighting and currents.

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
// gl_waterlight.c -- light in the water
//
// The lights light the water itself, not only what lies in it: a lamp over
// a pool glows in the water under it, and a rocket under water lights the
// water round it as it goes.  At map load the water is cut into cells,
// WATERLIGHT_CELL units on a side, and each cell that holds water is lit on
// the CPU from every light that reaches it: the bake's lights (gl_enhance.c:
// lamps, glowing walls, lava and slime), each scaled by its light style as
// the walls are, and the nearest few of Quake's dynamic lights (weapons,
// rockets, explosions), falling off as the world shader has them.  A light
// reaches a cell where the bake's own trace from the light to it is clear,
// so walls shadow it, and it's dimmed by the water it passes through on the
// way.  The bake's lights are traced once after each bake, a dynamic light
// again when it moves; each frame only adds them up, and only where
// something changed.
//
// Quake II's and III's maps aren't baked: what lights their water is the
// lamps their own compilers lit them with, as it did, traced against their
// brushes in the background once the map's loaded.  That's light as it's shown, not as it adds
// up, so it's turned into the bake's measure once it's all in.
//
// The cells go to the GPU as a 3D texture: the light in RGB and how much of
// the cell is water in alpha (1 or 0, so blended between cells it says how
// much of the light read there belongs to the water).  The liquid shader and
// the view from under the surface step through it along each view ray
// (LIQUID_LIGHT, gl_shader.c), adding the light the water scatters toward
// the eye.  Water only: slime and lava have murk of their own and no light
// in them.

#include <SDL.h>

#include "quakedef.h"

#undef	min
#undef	max
#define	min(a,b)	((a) < (b) ? (a) : (b))
#define	max(a,b)	((a) > (b) ? (a) : (b))

extern cvar_t	r_murk;

cvar_t	r_waterlight = {"r_waterlight", "1", true};		// how much of the light in it the water scatters (0: none)

#define	WATERLIGHT_CELL		32
#define	WATERLIGHT_MOST		(1 << 20)	// cells in the field, doubling their size past it
#define	WATERLIGHT_FLASHES	8			// dynamic lights at once
#define	WATERLIGHT_SCATTER	0.00003f		// how much of its light the water turns toward the eye, per unit, at r_waterlight 1
// A cell shows little of a light until it's well lit (the light times its
// brightness over its brightness and this), so a lamp or a blast glows in
// the water about it and the rest of the pool stays as clear as it was,
// rather than going milky
#define	WATERLIGHT_KNEE		3.0f
// A lamp's light lies over the whole of a pool and stays, and the murk
// already stands for the light all round; a flash is brief and its own, so
// it counts this many times as much, to show against the lamps
#define	WATERLIGHT_FLASH	2.0f

static PFNGLTEXIMAGE3DPROC		qglTexImage3D;
static PFNGLTEXSUBIMAGE3DPROC	qglTexSubImage3D;
static qboolean		wl_ok;			// the GL can hold it

// the field: its least corner, its cells' size, and how many along x, y, z
static vec3_t	wl_origin;
static float	wl_cell;
static int		wl_size[3];
static GLuint	wl_tex;

// the cells that hold water: where in each the water is (its middle, or a
// point in it that is water), its index in the field; and each field cell's
// water cell, -1 for none
static int		wl_numcells;
static vec3_t	*wl_pos;
static int		*wl_grid;
static int		*wl_cellat;

static float	*wl_static;		// RGB per water cell: the bake's lights, as scaled now
static float	*wl_light;		// RGB per water cell: all of it, as sent
static float	*wl_upload;		// RGBA, the part of the field being sent

// each of the bake's lights that reaches the water: its samples, and the
// colour (times its style's scale) they were last added up with
typedef struct
{
	int		cell;
	float	share;		// falloff, cone and the water on the way
} wlsample_t;

typedef struct
{
	int		light;		// E_LightInfo's
	int		first, count;
	int		style;
	vec3_t	color;
	float	scale;
} wlstatic_t;

static wlstatic_t	*wl_lights;
static int			wl_numlights;

// Quake II's and III's lamps instead: what those of each style give each
// cell, RGB, 255 being all of a surface's color
typedef struct
{
	int		style;
	float	scale;				// as last added up, below 0 for not yet
	float	*lit;
} wllayer_t;

static wllayer_t	*wl_layers;
static int			wl_numlayers;
static float		wl_mapscale;	// r_maplights then
static model_t		*wl_map;		// whose water it is
static wlsample_t	*wl_samples;
static int			wl_numsamples;
static int			wl_bakecount = -1;
static float		wl_murk = -1;		// r_murk the samples were found with

// a dynamic light's samples: the cells it sees from where it was traced,
// with how far each is and the water on the way
typedef struct
{
	int		cell;
	float	dist, keep;
} wlflashsample_t;

typedef struct
{
	int				index, key;		// cl_dlights', -1: none
	vec3_t			origin;			// where its samples were found
	float			radius;			// out to how far
	float			murk;			// attenuation when the samples were found
	wlflashsample_t	*samples;
	int				count, room;
} wlflash_t;

static wlflash_t	wl_flashes[WATERLIGHT_FLASHES];

// Reuse the field's visibility samples. No extra scene lights or shadow maps.
#define WATER_BOLTS 4
static wlflash_t bolts[WATER_BOLTS];
static double boltstart[WATER_BOLTS];
static unsigned nextbolt;

// the water cells the dynamic lights lit last frame, to put back
static int		*wl_touched;
static int		wl_numtouched;
static byte		*wl_istouched;

static qboolean	wl_haslight;		// anything lit: the shaders step through it
static qboolean	wl_fresh;			// the bake's lights found again, to be sent

static int		wl_dirty[2][3];		// the field cells to send: least and most

// what lights the water: Quake's bake, or another game's own lamps
static qboolean Lighting (void)
{
	return E_Active () || R_ForeignLit ();
}

static qboolean Between (const vec3_t from, const vec3_t to)
{
	const cworld_t	*world = wl_map->brushes;
	cquery_t	query;
	ctrace_t	tr;
	vec3_t		left;

	memset (&query, 0, sizeof(query));
	query.mask = Collide_Mask (Collide_Format (world), CLIP_SIGHT);
	VectorCopy (from, query.start);
	VectorCopy (to, query.end);
	if (!Collide_TraceWorld (world, &query, &tr) || tr.startsolid)
		return true;
	if (tr.fraction == 1)
		return false;
	VectorSubtract (to, tr.endpos, left);
	return DotProduct (left, left) > 2 * 2;		// lights lie against walls
}

// whether light at a point reaches a cell
static qboolean Reaches (vec3_t light, vec3_t cell)
{
	return E_Active () ? E_Visible (light, cell) : !Between (cell, light);
}

static float MurkNow (void)
{
	return ENHANCED (r_murk) < 0.05 ? 0.05 : ENHANCED (r_murk);
}

static int WaterAt (vec3_t p)
{
	return R_LiquidMedium (World_PointContents (wl_map, p)) == CONTENTS_WATER;
}

static void Dirty (int g)
{
	int		c[3], i;

	c[0] = g % wl_size[0];
	c[1] = (g / wl_size[0]) % wl_size[1];
	c[2] = g / (wl_size[0] * wl_size[1]);
	for (i=0 ; i<3 ; i++)
	{
		if (c[i] < wl_dirty[0][i])
			wl_dirty[0][i] = c[i];
		if (c[i] > wl_dirty[1][i])
			wl_dirty[1][i] = c[i];
	}
}

static void DirtyAll (void)
{
	int		i;

	for (i=0 ; i<3 ; i++)
	{
		wl_dirty[0][i] = 0;
		wl_dirty[1][i] = wl_size[i] - 1;
	}
}

static void Clean (void)
{
	int		i;

	for (i=0 ; i<3 ; i++)
	{
		wl_dirty[0][i] = wl_size[i];
		wl_dirty[1][i] = -1;
	}
}

static void FreeLayers (wllayer_t *layers, int num);

/*
===============
FreeField
===============
*/
static void FreeField (void)
{
	int		i;

	R_WaterLightStop ();		// the lamp workers read wl_pos
	for (i=0 ; i<WATER_BOLTS ; i++)
		free (bolts[i].samples);
	memset (bolts, 0, sizeof(bolts));
	nextbolt = 0;
	free (wl_pos);
	free (wl_grid);
	free (wl_cellat);
	free (wl_static);
	free (wl_light);
	free (wl_upload);
	free (wl_lights);
	free (wl_samples);
	FreeLayers (wl_layers, wl_numlayers);
	wl_layers = NULL;
	wl_numlayers = 0;
	wl_murk = -1;
	free (wl_touched);
	free (wl_istouched);
	wl_pos = NULL;
	wl_grid = wl_cellat = NULL;
	wl_static = wl_light = wl_upload = NULL;
	wl_lights = NULL;
	wl_samples = NULL;
	wl_touched = NULL;
	wl_istouched = NULL;
	wl_numcells = wl_numlights = wl_numsamples = wl_numtouched = 0;
	wl_size[0] = wl_size[1] = wl_size[2] = 0;
	wl_bakecount = -1;
	wl_haslight = false;
	for (i=0 ; i<WATERLIGHT_FLASHES ; i++)
	{
		free (wl_flashes[i].samples);
		memset (&wl_flashes[i], 0, sizeof(wl_flashes[i]));
		wl_flashes[i].index = -1;
	}
}

// A shallow pool may occupy only a small fraction of every leaf it
// touches. Bound the light field by the same volumes WaterAt samples.
static qboolean WaterBounds (model_t *m, int i, vec3_t lo, vec3_t hi)
{
	if (m->quake3)
	{
		const q3liquid_t *q = &m->quake3->liquids[i];
		if (q->contents != CONTENTS_WATER)
			return false;
		VectorCopy (q->mins, lo);
		VectorCopy (q->maxs, hi);
	}
	else
	{
		const mleaf_t *leaf = &m->leafs[i+1];
		if (R_LiquidMedium (leaf->contents) != CONTENTS_WATER)
			return false;
		VectorCopy (leaf->minmaxs, lo);
		VectorCopy ((leaf->minmaxs + 3), hi);
	}
	return true;
}

/*
===============
BuildField

The cells of the field that hold water, over all the map's water: a cell
whose middle isn't water is kept if one of eight points about it is, and
the light is found there
===============
*/
static void BuildField (void)
{
	model_t	*m = cl.worldmodel;
	int		volumes;
	vec3_t	mins, maxs, p, low, high;
	byte	*maybe;
	int		i, j, x, y, z, g, n, lo[3], hi[3];
	float	*texels;

	FreeField ();
	wl_map = m;
	if (!wl_ok || !m)
		return;

	// the water's bounds
	volumes = m->quake3 ? m->quake3->numliquids : m->numleafs;
	mins[0] = mins[1] = mins[2] = 999999;
	maxs[0] = maxs[1] = maxs[2] = -999999;
	n = 0;
	for (i=0 ; i<volumes ; i++)
		if (WaterBounds (m, i, low, high))
		{
			for (j=0 ; j<3 ; j++)
			{
				mins[j] = fminf (mins[j], low[j]);
				maxs[j] = fmaxf (maxs[j], high[j]);
			}
			n++;
		}
	if (!n)
		return;

	// with an empty cell all round, so the light falls to none at its edges
	wl_cell = WATERLIGHT_CELL;
	for ( ; ; )
	{
		for (j=0 ; j<3 ; j++)
		{
			wl_origin[j] = floorf (mins[j] / wl_cell) * wl_cell - wl_cell;
			wl_size[j] = (int)floorf ((maxs[j] - wl_origin[j]) / wl_cell) + 2;
		}
		if ((double)wl_size[0] * wl_size[1] * wl_size[2] <= WATERLIGHT_MOST
			&& wl_size[0] <= 512 && wl_size[1] <= 512 && wl_size[2] <= 512)
			break;
		wl_cell *= 2;
	}
	n = wl_size[0] * wl_size[1] * wl_size[2];

	// only the cells some water volume reaches into need looking at
	maybe = calloc (n, 1);
	wl_cellat = malloc (n * sizeof(int));
	if (!maybe || !wl_cellat)
	{
		free (maybe);
		FreeField ();
		return;
	}
	for (i=0 ; i<volumes ; i++)
		if (WaterBounds (m, i, low, high))
		{
			for (j=0 ; j<3 ; j++)
			{
				lo[j] = max (0, (int)floorf ((low[j] - wl_origin[j]) / wl_cell));
				hi[j] = min (wl_size[j] - 1, (int)floorf ((high[j] - wl_origin[j]) / wl_cell));
			}
			for (z=lo[2] ; z<=hi[2] ; z++)
				for (y=lo[1] ; y<=hi[1] ; y++)
					for (x=lo[0] ; x<=hi[0] ; x++)
						maybe[x + wl_size[0] * (y + wl_size[1] * z)] = 1;
		}

	j = 0;
	for (g=0 ; g<n ; g++)
		j += maybe[g];
	wl_pos = malloc (j * sizeof(vec3_t));
	wl_grid = malloc (j * sizeof(int));
	if (!wl_pos || !wl_grid)
	{
		free (maybe);
		FreeField ();
		return;
	}
	for (g=0 ; g<n ; g++)
	{
		wl_cellat[g] = -1;
		if (!maybe[g])
			continue;
		x = g % wl_size[0];
		y = (g / wl_size[0]) % wl_size[1];
		z = g / (wl_size[0] * wl_size[1]);
		p[0] = wl_origin[0] + (x + 0.5f) * wl_cell;
		p[1] = wl_origin[1] + (y + 0.5f) * wl_cell;
		p[2] = wl_origin[2] + (z + 0.5f) * wl_cell;
		if (!WaterAt (p))
		{
			for (i=0 ; i<8 ; i++)
			{
				vec3_t	q;

				q[0] = p[0] + (i & 1 ? 0.25f : -0.25f) * wl_cell;
				q[1] = p[1] + (i & 2 ? 0.25f : -0.25f) * wl_cell;
				q[2] = p[2] + (i & 4 ? 0.25f : -0.25f) * wl_cell;
				if (WaterAt (q))
				{
					VectorCopy (q, p);
					break;
				}
			}
			if (i == 8)
				continue;
		}
		VectorCopy (p, wl_pos[wl_numcells]);
		wl_grid[wl_numcells] = g;
		wl_cellat[g] = wl_numcells++;
	}
	free (maybe);

	wl_static = calloc (wl_numcells * 3, sizeof(float));
	wl_light = calloc (wl_numcells * 3, sizeof(float));
	wl_upload = malloc (n * 4 * sizeof(float));
	wl_touched = malloc (wl_numcells * sizeof(int));
	wl_istouched = calloc (wl_numcells, 1);
	if (!wl_numcells || !wl_static || !wl_light || !wl_upload || !wl_touched || !wl_istouched)
	{
		FreeField ();
		return;
	}

	// none lit yet: only which cells hold water
	texels = wl_upload;
	for (g=0 ; g<n ; g++, texels+=4)
	{
		texels[0] = texels[1] = texels[2] = 0;
		texels[3] = wl_cellat[g] >= 0;
	}
	if (!wl_tex)
		wl_tex = texture_extension_number++;		// GLQuake names its textures by counting
	glBindTexture (GL_TEXTURE_3D, wl_tex);
	qglTexImage3D (GL_TEXTURE_3D, 0, GL_RGBA16F, wl_size[0], wl_size[1], wl_size[2], 0, GL_RGBA, GL_FLOAT, wl_upload);
	glTexParameteri (GL_TEXTURE_3D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
	glTexParameteri (GL_TEXTURE_3D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	glTexParameteri (GL_TEXTURE_3D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri (GL_TEXTURE_3D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	glTexParameteri (GL_TEXTURE_3D, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
	glBindTexture (GL_TEXTURE_3D, 0);
	Clean ();

	Con_DPrintf ("Light in the water: %i cells of %i units, of %i x %i x %i\n",
		wl_numcells, (int)wl_cell, wl_size[0], wl_size[1], wl_size[2]);
}

/*
===============
WaterOnTheWay

How much of a light gets through the water between it and a point: the
murk soaks it up along the part of the way that is water, as it does what's
seen through the water (the liquid shader), taken at four points along it
===============
*/
static int WetSpots (vec3_t from, vec3_t to)
{
	vec3_t	p;
	float	f;
	int		i, wet = 0;

	for (i=0 ; i<4 ; i++)
	{
		f = (i + 0.5f) / 4;
		p[0] = from[0] + (to[0] - from[0]) * f;
		p[1] = from[1] + (to[1] - from[1]) * f;
		p[2] = from[2] + (to[2] - from[2]) * f;
		wet += WaterAt (p);
	}
	return wet;
}

static float Through (vec3_t from, vec3_t to, float dist, float murk)
{
	return expf (-dist * WetSpots (from, to) / 4.0f * murk / 700.0f);
}

static float WaterOnTheWay (vec3_t from, vec3_t to, float dist)
{
	return Through (from, to, dist, wl_murk);
}

// the field cells about a sphere, clamped to the field
static void CellsAbout (vec3_t centre, float radius, int *lo, int *hi)
{
	int		j;

	for (j=0 ; j<3 ; j++)
	{
		lo[j] = max (0, (int)floorf ((centre[j] - radius - wl_origin[j]) / wl_cell));
		hi[j] = min (wl_size[j] - 1, (int)floorf ((centre[j] + radius - wl_origin[j]) / wl_cell));
	}
}

/*
===============
FindStaticSamples

Each of the bake's lights' samples: the water cells it reaches, as the bake
lights a wall (falloff and cone, no facing), where nothing is between
===============
*/
static void FindStaticSamples (void)
{
	elightinfo_t	info;
	wlstatic_t		*sl;
	wlsample_t		*grown;
	vec3_t			d;
	float			dist, x, share;
	int				i, c, x0, y0, z0, lo[3], hi[3], room, total, start = SDL_GetTicks ();

	free (wl_lights);
	free (wl_samples);
	wl_lights = NULL;
	wl_samples = NULL;
	wl_numlights = wl_numsamples = 0;
	wl_bakecount = E_BakeCount ();
	wl_murk = MurkNow ();
	wl_haslight = false;

	total = E_NumLights ();
	if (!total || !wl_numcells)
		return;
	wl_lights = calloc (total, sizeof(wlstatic_t));
	room = 4096;
	wl_samples = malloc (room * sizeof(wlsample_t));
	if (!wl_lights || !wl_samples)
	{
		free (wl_lights);
		free (wl_samples);
		wl_lights = NULL;
		wl_samples = NULL;
		return;
	}

	for (i=0 ; i<total ; i++)
	{
		E_LightInfo (i, &info);
		sl = &wl_lights[wl_numlights];
		sl->light = i;
		sl->first = wl_numsamples;
		sl->style = info.style;
		sl->scale = -1;		// to be added up
		CellsAbout (info.origin, info.radius, lo, hi);
		for (z0=lo[2] ; z0<=hi[2] ; z0++)
			for (y0=lo[1] ; y0<=hi[1] ; y0++)
				for (x0=lo[0] ; x0<=hi[0] ; x0++)
				{
					c = wl_cellat[x0 + wl_size[0] * (y0 + wl_size[1] * z0)];
					if (c < 0)
						continue;
					VectorSubtract (wl_pos[c], info.origin, d);
					dist = Length (d);
					if (dist >= info.radius)
						continue;
					x = dist / info.radius;
					share = powf (1 - x*x, info.exponent);
					if (info.spot && dist > 0.001f)
					{
						x = DotProduct (d, info.spotdir) / dist;
						if (x <= info.cosouter)
							continue;
						if (x < info.cosinner)
						{
							x = (x - info.cosouter) / (info.cosinner - info.cosouter);
							share *= x * x * (3 - 2 * x);
						}
					}
					if (share < 0.001f || !E_Visible (info.origin, wl_pos[c]))
						continue;
					if (wl_numsamples == room)
					{
						grown = realloc (wl_samples, room * 2 * sizeof(wlsample_t));
						if (!grown)
							break;
						wl_samples = grown;
						room *= 2;
					}
					wl_samples[wl_numsamples].cell = c;
					wl_samples[wl_numsamples].share = share * WaterOnTheWay (info.origin, wl_pos[c], dist);
					wl_numsamples++;
				}
		sl->count = wl_numsamples - sl->first;
		if (sl->count)
			wl_numlights++;
	}
	Con_DPrintf ("Light in the water: %i lights reach it, %i samples, %i ms\n",
		wl_numlights, wl_numsamples, SDL_GetTicks () - start);
}

/*
===============
FindLampLight

What the map's own lamps give each cell, for Quake II's maps and III's: each
thread takes the next cells that are left
===============
*/
#define	LAMP_LEAST		1.0f		// of 255: past where a lamp gives this much, it's left out
#define	LAMP_FARTHEST	2048.0f
#define	LAMP_THREADS	16
#define	LAMP_CELLS		64
#define	LAMP_STYLES		(STYLE_PULSE + MAX_PULSES)	// Quake's, and Quake III's lamps that pulse

typedef struct
{
	const maplamp_t	*lamp;
	float		reach;
	int			layer;
} waterlamp_t;

// being worked out in the background, while what there was still shows
static struct
{
	SDL_Thread		*thread;		// NULL: none is, or there was none to be had
	qboolean		started;
	float			murk;
	wllayer_t		*layers;
	int				numlayers;
	waterlamp_t		*lamps;
	int				num;
	byte			*insight;		// for each leaf with water, whether each lamp's is in sight of it
	int				*row;			// which of those each cell's is
	SDL_atomic_t	next, samples, cancel, done;
	double			took;
} work;

static int LampThread (void *arg)
{
	waterlamp_t	*l;
	vec3_t		at, way, color, d;
	byte		*insight;
	float		*lit, keep, dist;
	int			c, i, k, end, samples = 0;

	(void)arg;
	SDL_SetThreadPriority (SDL_THREAD_PRIORITY_LOW);
	while ((c = SDL_AtomicAdd (&work.next, LAMP_CELLS)) < wl_numcells && !SDL_AtomicGet (&work.cancel))
		for (end = min (c + LAMP_CELLS, wl_numcells) ; c<end ; c++)
			for (i=0, l=work.lamps, insight=work.insight+(size_t)work.row[c]*work.num ; i<work.num ; i++, l++)
			{
				if (!insight[i])
					continue;
				VectorSubtract (l->lamp->origin, wl_pos[c], d);
				dist = DotProduct (d, d);
				if (dist > l->reach * l->reach)
					continue;
				MapLight_Lamp (l->lamp, wl_pos[c], NULL, way, color);
				if (max (color[0], max (color[1], color[2])) < LAMP_LEAST)
					continue;
				VectorCopy (l->lamp->origin, at);
				if (Between (wl_pos[c], at))
					continue;
				keep = Through (at, wl_pos[c], sqrtf (dist), work.murk);
				lit = work.layers[l->layer].lit + c*3;
				for (k=0 ; k<3 ; k++)
					lit[k] += color[k] * keep;
				samples++;
			}
	SDL_AtomicAdd (&work.samples, samples);
	return 0;
}

static int LampsThread (void *arg)
{
	SDL_Thread	*others[LAMP_THREADS];
	int			i, n = max (1, min (SDL_GetCPUCount () / 2, LAMP_THREADS)) - 1;
	double		start = CPU_Now ();

	for (i=0 ; i<n ; i++)
		others[i] = SDL_CreateThread (LampThread, "water light", NULL);
	LampThread (arg);
	for (i=0 ; i<n ; i++)
		if (others[i])
			SDL_WaitThread (others[i], NULL);
	work.took = CPU_Now () - start;
	SDL_AtomicSet (&work.done, 1);
	return 0;
}

static void FreeLayers (wllayer_t *layers, int num)
{
	int		i;

	for (i=0 ; i<num ; i++)
		free (layers[i].lit);
	free (layers);
}

// The map's about to go, or its lamps are to be looked for afresh
void R_WaterLightStop (void)
{
	if (work.thread)
	{
		SDL_AtomicSet (&work.cancel, 1);
		SDL_WaitThread (work.thread, NULL);
	}
	FreeLayers (work.layers, work.numlayers);
	free (work.lamps);
	free (work.insight);
	free (work.row);
	memset (&work, 0, sizeof(work));
}

// which lamps are in sight of each leaf with water, by the map itself
static void LampsInSight (void)
{
	model_t	*m = wl_map;
	int		*rows = calloc (m->numleafs + 2, sizeof(int)), *lampleafs = malloc ((work.num + 1) * sizeof(int));
	byte	*pvs, *out;
	vec3_t	p;
	int		c, i, leaf, num = 0;

	work.row = malloc (wl_numcells * sizeof(int));
	if (!rows || !lampleafs || !work.row)
		Sys_Error ("LampsInSight: out of memory");
	for (c=0 ; c<wl_numcells ; c++)
	{
		leaf = Mod_PointInLeaf (wl_pos[c], m) - m->leafs;
		if (!rows[leaf])
			rows[leaf] = ++num;
		work.row[c] = rows[leaf] - 1;
	}
	for (i=0 ; i<work.num ; i++)
	{
		VectorCopy (work.lamps[i].lamp->origin, p);
		lampleafs[i] = Mod_PointInLeaf (p, m) - m->leafs - 1;
	}
	work.insight = malloc ((size_t)num * work.num + 1);
	if (!work.insight)
		Sys_Error ("LampsInSight: out of memory");
	for (leaf=0 ; leaf<=m->numleafs ; leaf++)
		if (rows[leaf])
		{
			pvs = Mod_LeafPVS (m->leafs + leaf, m);
			out = work.insight + (size_t)(rows[leaf] - 1) * work.num;
			for (i=0 ; i<work.num ; i++)
				out[i] = lampleafs[i] < 0 || (pvs[lampleafs[i] >> 3] & (1 << (lampleafs[i] & 7))) != 0;
		}
	free (rows);
	free (lampleafs);
}

static void FindLampLight (void)
{
	const maplight_t	*light = &wl_map->light;
	const maplamp_t		*lamp;
	waterlamp_t	*l;
	vec3_t		p, box[2];
	float		most, reach;
	int			i, j, k;

	R_WaterLightStop ();
	work.started = true;
	work.murk = MurkNow ();
	work.lamps = malloc ((light->numlamps + 1) * sizeof(*work.lamps));
	work.layers = calloc (LAMP_STYLES, sizeof(*work.layers));
	if (!work.lamps || !work.layers)
		Sys_Error ("FindLampLight: out of memory");
	for (j=0 ; j<3 ; j++)
	{
		box[0][j] = wl_origin[j];
		box[1][j] = wl_origin[j] + wl_size[j] * wl_cell;
	}
	for (i=0, lamp=light->lamps ; i<light->numlamps ; i++, lamp++)
	{
		most = max (lamp->color[0], max (lamp->color[1], lamp->color[2]));
		if (!(most > 0) || lamp->style >= LAMP_STYLES)
			continue;
		reach = min (lamp->area > 0 ? sqrtf (most * lamp->area / LAMP_LEAST) : most, LAMP_FARTHEST);
		for (j=0 ; j<3 && lamp->origin[j] + reach > box[0][j] && lamp->origin[j] - reach < box[1][j] ; j++)
			;
		VectorCopy (lamp->origin, p);
		if (j < 3 || Mod_PointInLeaf (p, wl_map)->contents == CONTENTS_SOLID)
			continue;
		for (k=0 ; k<work.numlayers && work.layers[k].style != lamp->style ; k++)
			;
		if (k == work.numlayers)
		{
			work.layers[k].style = lamp->style;
			work.layers[k].scale = -1;
			work.layers[k].lit = calloc (wl_numcells * 3, sizeof(float));
			if (!work.layers[k].lit)
				Sys_Error ("FindLampLight: out of memory");
			work.numlayers++;
		}
		l = &work.lamps[work.num++];
		l->lamp = lamp;
		l->reach = reach;
		l->layer = k;
	}

	LampsInSight ();
	work.thread = SDL_CreateThread (LampsThread, "water light", NULL);
	if (!work.thread)
		LampsThread (NULL);
}

// what's been worked out takes the place of what there was
static qboolean LampLightDone (qboolean wait)
{
	if (!work.started || (!wait && !SDL_AtomicGet (&work.done)))
		return false;
	if (work.thread)
		SDL_WaitThread (work.thread, NULL);
	work.thread = NULL;
	FreeLayers (wl_layers, wl_numlayers);
	wl_layers = work.layers;
	wl_numlayers = work.numlayers;
	work.layers = NULL;
	work.numlayers = 0;
	wl_murk = work.murk;
	wl_numlights = work.num;
	wl_numsamples = SDL_AtomicGet (&work.samples);
	wl_haslight = false;
	memset (wl_static, 0, wl_numcells * 3 * sizeof(float));
	Con_DPrintf ("Light in the water: %i lamps near it, %i samples, %i styles, %.0f ms in the background\n",
		wl_numlights, wl_numsamples, wl_numlayers, work.took * 1000);
	R_WaterLightStop ();
	return true;
}

// AddStatic for them: only the cells a changed style lights
static qboolean AddLamps (void)
{
	wllayer_t	*l;
	byte		changed[LAMP_STYLES];
	qboolean	any = false, all = wl_mapscale != r_maplights.value;
	float		sum[3], *dst, scale, lum, el;
	int			c, i, k;

	for (i=0, l=wl_layers ; i<wl_numlayers ; i++, l++)
	{
		scale = d_lightstylevalue[l->style] / 256.0f;
		changed[i] = all || scale != l->scale;
		l->scale = scale;
		any = any || changed[i];
	}
	if (!any)
		return false;
	wl_mapscale = r_maplights.value;
	for (c=0, dst=wl_static ; c<wl_numcells ; c++, dst+=3)
	{
		for (i=0, l=wl_layers ; i<wl_numlayers && !(changed[i] && (l->lit[c*3] || l->lit[c*3+1] || l->lit[c*3+2])) ; i++, l++)
			;
		if (i == wl_numlayers)
			continue;
		VectorCopy (vec3_origin, sum);
		for (i=0, l=wl_layers ; i<wl_numlayers ; i++, l++)
			VectorMA (sum, l->scale, l->lit + c*3, sum);
		// no brighter than their own compilers would have it
		lum = max (sum[0], max (sum[1], sum[2]));
		if (lum > 255)
			VectorScale (sum, 255 / lum, sum);
		lum = 0.3f * sum[0] + 0.59f * sum[1] + 0.11f * sum[2];
		// as a flash as bright there is, then through the knee
		el = fmaxf (r_maplights.value, 0) * powf (lum / 128.0f, 2.2f);
		scale = lum > 0 ? el * el / ((el + WATERLIGHT_KNEE) * lum) : 0;
		for (k=0 ; k<3 ; k++)
			dst[k] = sum[k] * scale;
		wl_haslight = wl_haslight || scale > 0;
	}
	return true;
}

/*
===============
AddStatic

The bake's lights added up again where any has changed (a flickering
light's style, r_maplights and the like); true when they did
===============
*/
static qboolean AddStatic (void)
{
	elightinfo_t	info;
	wlstatic_t		*sl;
	wlsample_t		*s;
	qboolean		changed = false;
	float			*dst, scale;
	int				i, j;

	if (!E_Active ())
		return AddLamps ();
	for (i=0, sl=wl_lights ; i<wl_numlights ; i++, sl++)
	{
		E_LightInfo (sl->light, &info);
		scale = enh_stylescale[sl->style];
		if (scale != sl->scale || !VectorCompare (info.color, sl->color))
		{
			changed = true;
			sl->scale = scale;
			VectorCopy (info.color, sl->color);
		}
	}
	if (!changed)
		return false;

	memset (wl_static, 0, wl_numcells * 3 * sizeof(float));
	wl_haslight = false;
	for (i=0, sl=wl_lights ; i<wl_numlights ; i++, sl++)
	{
		if (sl->scale <= 0 || VectorCompare (sl->color, vec3_origin))
			continue;
		wl_haslight = true;
		for (j=0, s=wl_samples+sl->first ; j<sl->count ; j++, s++)
		{
			dst = wl_static + s->cell * 3;
			dst[0] += sl->color[0] * sl->scale * s->share;
			dst[1] += sl->color[1] * sl->scale * s->share;
			dst[2] += sl->color[2] * sl->scale * s->share;
		}
	}
	for (i=0, dst=wl_static ; i<wl_numcells ; i++, dst+=3)
	{
		scale = 0.3f * dst[0] + 0.59f * dst[1] + 0.11f * dst[2];
		scale /= scale + WATERLIGHT_KNEE;
		dst[0] *= scale;
		dst[1] *= scale;
		dst[2] *= scale;
	}
	return true;
}

/*
===============
FindFlashSamples

The water cells a dynamic light sees, from where it is now, out to its
radius
===============
*/
static void FindFlashSamples (wlflash_t *fl, dlight_t *dl, qboolean throughwater)
{
	wlflashsample_t	*grown;
	vec3_t			d;
	float			dist;
	int				c, x0, y0, z0, lo[3], hi[3];

	VectorCopy (dl->origin, fl->origin);
	fl->radius = dl->radius;
	fl->murk = MurkNow ();		// wl_murk belongs to the last completed bake
	fl->count = 0;
	CellsAbout (dl->origin, dl->radius, lo, hi);
	for (z0=lo[2] ; z0<=hi[2] ; z0++)
		for (y0=lo[1] ; y0<=hi[1] ; y0++)
			for (x0=lo[0] ; x0<=hi[0] ; x0++)
			{
				c = wl_cellat[x0 + wl_size[0] * (y0 + wl_size[1] * z0)];
				if (c < 0)
					continue;
				VectorSubtract (wl_pos[c], dl->origin, d);
				dist = Length (d);
				if (dist >= dl->radius - dl->minlight)
					continue;
				if (throughwater)
				{
					if (cl.worldmodel->brushes)
					{
						if (Between (wl_pos[c], dl->origin) || WetSpots (dl->origin, wl_pos[c]) < 4)
							continue;
					}
					else
					{
						trace_t trace = {0};
						trace.fraction = 1;
						CL_TraceWorld (dl->origin, wl_pos[c], &trace);
						if (trace.inopen || trace.fraction < 1)
							continue;
					}
				}
				else if (!Reaches (dl->origin, wl_pos[c]))
					continue;
				if (fl->count == fl->room)
				{
					grown = realloc (fl->samples, (fl->room ? fl->room * 2 : 256) * sizeof(wlflashsample_t));
					if (!grown)
						return;
					fl->samples = grown;
					fl->room = fl->room ? fl->room * 2 : 256;
				}
				fl->samples[fl->count].cell = c;
				fl->samples[fl->count].dist = dist;
				fl->samples[fl->count].keep = Through (dl->origin, wl_pos[c], dist, fl->murk);
				fl->count++;
			}
}

/*
===============
ChooseFlashes

The dynamic lights that reach the water, the nearest few by how far they
reach toward the view (as the shadows of flashes choose theirs), each
traced again only once it's moved
===============
*/
static void ChooseFlashes (void)
{
	wlflash_t	*fl;
	dlight_t	*dl;
	vec3_t		d;
	float		score[WATERLIGHT_FLASHES], s;
	int			chosen[WATERLIGHT_FLASHES], slot[WATERLIGHT_FLASHES], i, j, k, n = 0;
	byte		used[WATERLIGHT_FLASHES];

	for (i=0, dl=cl_dlights ; i<MAX_DLIGHTS ; i++, dl++)
	{
		if (dl->die < cl.time || dl->radius <= dl->minlight)
			continue;
		for (j=0 ; j<3 ; j++)
			if (dl->origin[j] + dl->radius < wl_origin[j] || dl->origin[j] - dl->radius > wl_origin[j] + wl_size[j] * wl_cell)
				break;
		if (j < 3)
			continue;
		VectorSubtract (dl->origin, r_refdef.vieworg, d);
		s = dl->radius / (1 + max (0, Length (d) - dl->radius) / 256);
		if (n < WATERLIGHT_FLASHES || s > score[n-1])
		{
			k = n < WATERLIGHT_FLASHES ? n++ : n - 1;
			while (k > 0 && score[k-1] < s)
			{
				score[k] = score[k-1];
				chosen[k] = chosen[k-1];
				k--;
			}
			score[k] = s;
			chosen[k] = i;
		}
	}

	// each keeps its slot, and its samples, while it's the same light; a
	// new one takes a free slot, and the sample room left in it
	memset (used, 0, sizeof(used));
	for (i=0 ; i<n ; i++)
	{
		slot[i] = -1;
		for (j=0 ; j<WATERLIGHT_FLASHES ; j++)
			if (!used[j] && wl_flashes[j].index == chosen[i] && wl_flashes[j].key == cl_dlights[chosen[i]].key)
			{
				slot[i] = j;
				used[j] = 1;
				break;
			}
	}
	for (i=0 ; i<n ; i++)
		for (j=0 ; j<WATERLIGHT_FLASHES && slot[i] < 0 ; j++)
			if (!used[j])
			{
				slot[i] = j;
				used[j] = 1;
				wl_flashes[j].index = -1;
			}
	for (j=0 ; j<WATERLIGHT_FLASHES ; j++)
		if (!used[j])
			wl_flashes[j].index = -1;

	for (i=0 ; i<n ; i++)
	{
		fl = &wl_flashes[slot[i]];
		dl = &cl_dlights[chosen[i]];
		if (fl->index == chosen[i] && fl->murk == MurkNow ())
		{
			VectorSubtract (dl->origin, fl->origin, d);
			if (DotProduct (d, d) < 4 * 4 && dl->radius <= fl->radius)
				continue;		// as it was traced
		}
		fl->index = chosen[i];
		fl->key = dl->key;
		FindFlashSamples (fl, dl, false);
	}
}

/*
===============
WaterLightBake

After each bake, every frame whether there's water in sight or not, so
the tracing is done before it's seen: the bake's lights found again; true
when they were
===============
*/
static qboolean WaterLightBake (qboolean wait)
{
	int		i;

	if (R_WaterQuality () == WATER_LOW || !wl_numcells || !ENHANCED (r_waterlight) || !Lighting ())
		return false;
	if (!E_Active ())
	{
		if ((work.started ? work.murk : wl_murk) != MurkNow ())
			FindLampLight ();
		if (!LampLightDone (wait))
			return false;
		wl_fresh = true;
		return true;
	}
	if (wl_bakecount == E_BakeCount () && wl_murk == MurkNow ())
		return false;
	FindStaticSamples ();
	for (i=0 ; i<wl_numlights ; i++)
		wl_lights[i].scale = -1;
	memset (wl_static, 0, wl_numcells * 3 * sizeof(float));
	wl_fresh = true;
	return true;
}

qboolean R_WaterLightBake (void)
{
	return WaterLightBake (false);
}

// A lightning gun crossing excites only water reachable through water.
// Cache this small set at impact, then spread the light through it in time.
void R_WaterBolt (vec3_t p)
{
	dlight_t light = {0};
	wlflash_t *fl;
	int slot;

	if (!wl_numcells || !Lighting () || ENHANCED (r_waterlight) <= 0 || ENHANCED (r_beamlight) <= 0 || !R_UpWeapons ())
		return;
	slot = nextbolt++ % WATER_BOLTS;
	fl = &bolts[slot];
	boltstart[slot] = cl.time;
	VectorCopy (p, light.origin);
	light.radius = 128;
	FindFlashSamples (fl, &light, true);
}

static void TouchLight (int c, qboolean all)
{
	if (wl_istouched[c])
		return;
	wl_istouched[c] = 1;
	wl_touched[wl_numtouched++] = c;
	if (!all)
		Dirty (wl_grid[c]);
}

/*
===============
R_WaterLightFrame

The cells' light brought up to date and sent where it changed, and the
field bound for the liquid shaders; false when the water has no light in
it to step through
===============
*/
qboolean R_WaterLightFrame (void)
{
	wlflash_t	*fl;
	dlight_t	*dl;
	float		*src, *dst, lit, el, flscale, bright;
	int			i, j, c, x, y, z, w, h, g;
	qboolean	all;

	if (R_WaterQuality () == WATER_LOW || !wl_numcells || !ENHANCED (r_waterlight) || !Lighting ())
		return false;

	R_WaterLightBake ();
	all = wl_fresh;
	wl_fresh = false;
	if (AddStatic ())
		all = true;

	// the dynamic lights: last frame's cells put back to the bake's
	for (i=0 ; i<wl_numtouched ; i++)
	{
		c = wl_touched[i];
		src = wl_static + c * 3;
		dst = wl_light + c * 3;
		VectorCopy (src, dst);
		wl_istouched[c] = 0;
		if (!all)
			Dirty (wl_grid[c]);
	}
	wl_numtouched = 0;
	if (all)
	{
		memcpy (wl_light, wl_static, wl_numcells * 3 * sizeof(float));
		DirtyAll ();
	}

	// and this frame's added, falling off as the world shader has them
	ChooseFlashes ();
	flscale = r_maplights.value * WATERLIGHT_FLASH;
	for (i=0, fl=wl_flashes ; i<WATERLIGHT_FLASHES ; i++, fl++)
	{
		if (fl->index < 0)
			continue;
		dl = &cl_dlights[fl->index];
		bright = 0.3f * dl->color[0] + 0.59f * dl->color[1] + 0.11f * dl->color[2];
		for (j=0 ; j<fl->count ; j++)
		{
			lit = dl->radius - fl->samples[j].dist;
			if (lit <= dl->minlight)
				continue;
			c = fl->samples[j].cell;
			el = flscale * powf (lit / 128.0f, 2.2f) * fl->samples[j].keep;
			el *= el * bright / (el * bright + WATERLIGHT_KNEE);		// its brightness, in its colour, through the knee
			dst = wl_light + c * 3;
			dst[0] += el * dl->color[0];
			dst[1] += el * dl->color[1];
			dst[2] += el * dl->color[2];
			TouchLight (c, all);
		}
	}

	// A cool front reaches the edge in 0.10 s, fading behind it.
	for (i=0, fl=bolts ; i<WATER_BOLTS ; i++, fl++)
	{
		float age = cl.time - boltstart[i];
		if (!fl->count)
			continue;
		if (age < 0 && age > -0.1f)
			age = 0;		// the clock's drawn back a little to the server's
		if (age < 0 || age >= 0.24f || ENHANCED (r_beamlight) <= 0 || !R_UpWeapons ())
		{
			fl->count = 0;
			continue;
		}
		for (j=0 ; j<fl->count ; j++)
		{
			float radius = fl->samples[j].dist / fl->radius;
			float t = (age - 0.10f * radius) / 0.14f;
			if (t < 0 || t >= 1)
				continue;
			lit = (1 - radius) * (1 - t);
			el = 32 * fminf (2, r_beamlight.value) * lit * lit * fl->samples[j].keep;
			c = fl->samples[j].cell;
			dst = wl_light + 3 * c;
			dst[0] += 0.28f * el;
			dst[1] += 0.62f * el;
			dst[2] += el;
			TouchLight (c, all);
		}
	}

	// send what changed
	if (wl_dirty[1][0] >= 0)
	{
		w = wl_dirty[1][0] - wl_dirty[0][0] + 1;
		h = wl_dirty[1][1] - wl_dirty[0][1] + 1;
		dst = wl_upload;
		for (z=wl_dirty[0][2] ; z<=wl_dirty[1][2] ; z++)
			for (y=wl_dirty[0][1] ; y<=wl_dirty[1][1] ; y++)
				for (x=wl_dirty[0][0] ; x<=wl_dirty[1][0] ; x++, dst+=4)
				{
					g = x + wl_size[0] * (y + wl_size[1] * z);
					c = wl_cellat[g];
					if (c < 0)
					{
						dst[0] = dst[1] = dst[2] = dst[3] = 0;
						continue;
					}
					src = wl_light + c * 3;
					dst[0] = src[0];
					dst[1] = src[1];
					dst[2] = src[2];
					dst[3] = 1;
				}
		glBindTexture (GL_TEXTURE_3D, wl_tex);
		glPixelStorei (GL_UNPACK_ALIGNMENT, 4);
		qglTexSubImage3D (GL_TEXTURE_3D, 0, wl_dirty[0][0], wl_dirty[0][1], wl_dirty[0][2],
			w, h, wl_dirty[1][2] - wl_dirty[0][2] + 1, GL_RGBA, GL_FLOAT, wl_upload);
		glBindTexture (GL_TEXTURE_3D, 0);
		Clean ();
	}

	return wl_haslight || wl_numtouched > 0;
}

/*
===============
R_WaterLightField

Where the field lies, for the shaders: its least corner, one over its
size, how much of its light the water scatters (per unit), and its texture
===============
*/
GLuint R_WaterLightField (float *from, float *per, float *scatter)
{
	int		j;

	for (j=0 ; j<3 ; j++)
	{
		from[j] = wl_origin[j];
		per[j] = wl_size[j] ? 1.0f / (wl_size[j] * wl_cell) : 0;
	}
	*scatter = ENHANCED (r_waterlight) * WATERLIGHT_SCATTER;
	return wl_tex;
}

static int WaterCellAt (const vec3_t p)
{
	int j, cell[3];

	if (!wl_numcells)
		return -1;
	for (j=0 ; j<3 ; j++)
	{
		cell[j] = (int)floorf ((p[j] - wl_origin[j]) / wl_cell);
		if (cell[j] < 0 || cell[j] >= wl_size[j])
			return -1;
	}
	return wl_cellat[cell[0] + wl_size[0] * (cell[1] + wl_size[1] * cell[2])];
}

// The same lamp and flash lighting as the shader, for small suspended
// particles. Read only after R_WaterLightFrame has updated the field.
const float *R_WaterLightAt (const vec3_t p)
{
	int cell;

	if (R_WaterQuality () == WATER_LOW || !ENHANCED (r_waterlight) || !Lighting () || (cell = WaterCellAt (p)) < 0)
		return NULL;
	return wl_light + 3 * cell;
}

/*
===============
R_WaterLightInfo_f

How the field came out, and the light in the cell at the view
===============
*/
static void R_WaterLightInfo_f (void)
{
	int		j, c;

	if (Cmd_Argc () == 2 && !strcmp (Cmd_Argv (1), "wait") && cl.worldmodel == wl_map)
		WaterLightBake (true);
	if (work.started)
		Con_Printf ("Water lamp tracing in progress\n");
	Con_Printf ("%i water cells of %i units, %i x %i x %i; %i lights reach it with %i samples\n",
		wl_numcells, (int)wl_cell, wl_size[0], wl_size[1], wl_size[2], wl_numlights, wl_numsamples);
	if (!wl_numcells)
		return;
	if (AddStatic ())
		wl_fresh = true;		// for the next frame to send
	for (j=0, c=0 ; j<wl_numcells ; j++)
		if (wl_static[j*3] + wl_static[j*3+1] + wl_static[j*3+2] > wl_static[c*3] + wl_static[c*3+1] + wl_static[c*3+2])
			c = j;
	Con_Printf ("the brightest cell, by the bake's lights, at %.0f %.0f %.0f: light %.3f %.3f %.3f\n", wl_pos[c][0], wl_pos[c][1], wl_pos[c][2],
		wl_static[c*3], wl_static[c*3+1], wl_static[c*3+2]);
	c = WaterCellAt (r_refdef.vieworg);
	if (c < 0)
		Con_Printf ("the view's cell holds no water\n");
	else
		Con_Printf ("the view's cell: light %.3f %.3f %.3f, of it the bake's lights %.3f %.3f %.3f\n", wl_light[c*3], wl_light[c*3+1], wl_light[c*3+2],
			wl_static[c*3], wl_static[c*3+1], wl_static[c*3+2]);
}

void R_WaterLightNewMap (void)
{
	BuildField ();
	if (!E_Bakes ())
		R_WaterLightBake ();		// with no bake to wait for
}

void R_WaterLightInit (void)
{
	Cvar_RegisterVariable (&r_waterlight);
	Cmd_AddCommand ("r_waterlightinfo", R_WaterLightInfo_f);
	R_WaterLightGL ();
}

void R_WaterLightGL (void)
{
	int		i;
	const char *version = (const char *)glGetString (GL_VERSION);
	const char *extensions = (const char *)glGetString (GL_EXTENSIONS);

	for (i=0 ; i<WATERLIGHT_FLASHES ; i++)
		wl_flashes[i].index = -1;

	qglTexImage3D = SDL_GL_GetProcAddress ("glTexImage3D");
	qglTexSubImage3D = SDL_GL_GetProcAddress ("glTexSubImage3D");
	// float textures are core from OpenGL 3.0 (see R_ShadowInit)
	wl_ok = qglTexImage3D && qglTexSubImage3D
		&& (atoi (version) >= 3 || (extensions && strstr (extensions, "GL_ARB_texture_float")));
	if (!wl_ok)
		Con_Printf ("No light in the water: no 3D float textures\n");
}
