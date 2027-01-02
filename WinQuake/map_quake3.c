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

You should have received a copy of the GNU General Public License
along with this program; if not, write to the Free Software
Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA  02111-1307, USA.

*/
// map_quake3.c -- a Quake III map as one of Quake's, and what's in it

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "map_quake3.h"
#include "map_convert.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

// Quake III's lumps, in its order
enum {L_ENTITIES, L_SHADERS, L_PLANES, L_NODES, L_LEAFS, L_LEAFSURFACES, L_LEAFBRUSHES, L_MODELS, L_BRUSHES,
	L_BRUSHSIDES, L_VERTS, L_INDEXES, L_FOGS, L_SURFACES, L_LIGHTMAPS, L_LIGHTGRID, L_VISIBILITY, NUM_LUMPS};
static const int records[NUM_LUMPS] = {1, 72, 16, 36, 48, 4, 4, 40, 12, 8, 44, 4, 72, 104, Q3_LIGHTMAP*Q3_LIGHTMAP*3, 8, 1};

#define	SURF_SKY		0x4
#define	SURF_NODRAW		0x80

#define	C_SOLID			1
#define	C_LAVA			8
#define	C_SLIME			16
#define	C_WATER			32

#define	Q1_EMPTY		-1
#define	Q1_SOLID		-2
#define	Q1_WATER		-3
#define	Q1_SLIME		-4
#define	Q1_LAVA			-5
#define	Q1_SKY			-6

enum {MST_BAD, MST_PLANAR, MST_PATCH, MST_MESH, MST_FLARE};

#define	MAX_LEAFS		65535
#define	MAX_DRAWN		0x1000000	// vertexes or indexes: far more than any map has
#define	MAX_PATCH_SIDE	129
#define	PATCH_CUTS		8			// pieces each curve is drawn as
#define	STRAIGHT		0.1f		// units a curve's middle may be off for it to be drawn as one line
#define	LIGHT_SHIFT		2			// how much brighter its light is than it's written

typedef struct
{
	const byte	*lump[NUM_LUMPS];
	int			count[NUM_LUMPS];
	const q3files_t	*files;
	q3map_t		*out;
	q3scene_t	*scene;
	models_t	models;
	int			*newleaf;		// each leaf's: 0 for solid ones, as Quake has it
	int			*leafcluster;	// by its new number, from 1
	int			numleafs;
	int			numfaces;
	buf_t		verts, indexes, leafsurfaces, lamps, flares, portals;
	buf_t		lumps[NUM_OUTPUT];
	char		*error;
	size_t		errorsize;
} convert_t;

static int Fail (convert_t *c, const char *why)
{
	snprintf (c->error, c->errorsize, "%s", why);
	return 0;
}

static const byte *Record (const convert_t *c, int lump, int i)
{
	return c->lump[lump] + (size_t)i * records[lump];
}

static int Finite (const byte *p, int num)
{
	int		i;

	for (i=0 ; i<num ; i++)
		if (!(fabsf (Float (p + i*4)) < 1e6f))
			return 0;
	return 1;
}

/*
==============================================================================

TREE

==============================================================================
*/

static int LeafAt (const convert_t *c, const float p[3])
{
	const byte	*in, *plane;
	float		d;
	int			node = 0;

	while (node >= 0)
	{
		in = Record (c, L_NODES, node);
		plane = Record (c, L_PLANES, Int (in));
		d = p[0]*Float (plane) + p[1]*Float (plane + 4) + p[2]*Float (plane + 8) - Float (plane + 12);
		node = Int (in + (d >= 0 ? 4 : 8));
	}
	return -1 - node;
}

static int InBrush (const convert_t *c, const byte *brush, const float p[3])
{
	const byte	*plane;
	int			i, first = Int (brush), num = Int (brush + 4);

	for (i=0 ; i<num ; i++)
	{
		plane = Record (c, L_PLANES, Int (Record (c, L_BRUSHSIDES, first + i)));
		if (p[0]*Float (plane) + p[1]*Float (plane + 4) + p[2]*Float (plane + 8) > Float (plane + 12))
			return 0;
	}
	return num > 0;
}

/*
What Quake would say of a leaf.  Quake III's only say whether they're closed
off: one's a liquid, or sky, if most of it is in a brush that is.  Quake keeps
sky as a kind of space, that light and what's thrown go into.
*/
static int LeafContents (const convert_t *c, int leaf)
{
	const byte	*in = Record (c, L_LEAFS, leaf), *brush, *shader;
	int			solid = Int (in) < 0, first = Int (in + 40), num = Int (in + 44);
	int			i, j, k, axis, flags, kind, points = 0, inside[8] = {0};
	float		lo[3], hi[3], p[3];
	byte		interesting = 0;

	for (i=0 ; i<num && !interesting ; i++)
	{
		brush = Record (c, L_BRUSHES, Int (Record (c, L_LEAFBRUSHES, first + i)));
		shader = Record (c, L_SHADERS, Int (brush + 8));
		interesting = solid ? (Int (shader + 64) & SURF_SKY) != 0 : (Int (shader + 68) & (C_LAVA|C_SLIME|C_WATER)) != 0;
	}
	if (!interesting)
		return solid ? Q1_SOLID : Q1_EMPTY;
	for (axis=0 ; axis<3 ; axis++)
	{
		lo[axis] = Int (in + 8 + axis*4);
		hi[axis] = Int (in + 20 + axis*4);
	}
	for (i=0 ; i<125 ; i++)
	{
		p[0] = lo[0] + (hi[0] - lo[0]) * (i%5 + 0.5f) / 5;
		p[1] = lo[1] + (hi[1] - lo[1]) * (i/5%5 + 0.5f) / 5;
		p[2] = lo[2] + (hi[2] - lo[2]) * (i/25 + 0.5f) / 5;
		if (LeafAt (c, p) != leaf)
			continue;
		points++;
		kind = 0;
		for (j=0 ; j<num && !kind ; j++)
		{
			brush = Record (c, L_BRUSHES, Int (Record (c, L_LEAFBRUSHES, first + j)));
			shader = Record (c, L_SHADERS, Int (brush + 8));
			flags = Int (shader + 68);
			if (solid)
				k = Int (shader + 64) & SURF_SKY ? -Q1_SKY : 0;
			else
				k = flags & C_LAVA ? -Q1_LAVA : flags & C_SLIME ? -Q1_SLIME : flags & C_WATER ? -Q1_WATER : 0;
			if (k && InBrush (c, brush, p))
				kind = k;
		}
		inside[kind]++;
	}
	for (k=1 ; k<8 ; k++)
		if (inside[k] * 2 > points)
			return -k;
	return solid ? Q1_SOLID : Q1_EMPTY;
}

static int Drawn (const convert_t *c, int surface)
{
	return c->scene->surfaces[surface].numindexes > 0;
}

/*
The leafs that aren't solid, in the file's order, and one more for all that's
round a mover's box.
*/
static int PutLeafs (convert_t *c)
{
	buf_t		*leafs = &c->lumps[O_LEAFS];
	q3scene_t	*scene = c->scene;
	const byte	*in;
	int			i, j, k, first, num, contents;

	c->newleaf = calloc ((size_t)c->count[L_LEAFS] + 1, sizeof(int));
	c->leafcluster = calloc ((size_t)c->count[L_LEAFS] + 2, sizeof(int));
	scene->leafs = calloc ((size_t)c->count[L_LEAFS] + 2, sizeof(*scene->leafs));
	if (!c->newleaf || !c->leafcluster || !scene->leafs)
		return Fail (c, "not enough memory");
	PutInt (leafs, Q1_SOLID);
	PutInt (leafs, -1);
	Put (leafs, NULL, 24 + 12);
	for (i=0 ; i<c->count[L_LEAFS] ; i++)
	{
		in = Record (c, L_LEAFS, i);
		contents = LeafContents (c, i);
		if (contents == Q1_SOLID)
			continue;
		if (++c->numleafs >= MAX_LEAFS - 1)
			return Fail (c, "too many leafs");
		c->newleaf[i] = c->numleafs;
		c->leafcluster[c->numleafs] = Int (in) < c->out->report.clusters ? Int (in) : -1;
		PutInt (leafs, contents);
		PutInt (leafs, -1);			// its visibility: filled in by PutVisibility
		for (j=0 ; j<6 ; j++)
			PutFloat (leafs, Int (in + 8 + j*4));
		Put (leafs, NULL, 12);
		scene->leafs[c->numleafs][0] = (int)(c->leafsurfaces.size / sizeof(int));
		first = Int (in + 32);
		num = Int (in + 36);
		for (j=0 ; j<num && scene->surfaces ; j++)
		{
			k = Int (Record (c, L_LEAFSURFACES, first + j));
			if (!Drawn (c, k))
				continue;
			Put (&c->leafsurfaces, &k, sizeof(k));
			scene->leafs[c->numleafs][1]++;
		}
	}
	PutInt (leafs, Q1_EMPTY);
	PutInt (leafs, -1);
	Put (leafs, NULL, 24 + 12);
	scene->numleafs = c->numleafs + 1;
	return 1;
}

// A mover has no tree in Quake III.  Its box does for what asks only Quake's: solid in, open out.
static void PutTree (convert_t *c)
{
	buf_t		*nodes = &c->lumps[O_NODES], *planes = &c->lumps[O_PLANES];
	const byte	*in;
	int			i, j, k, side, node = c->count[L_NODES], type;
	float		normal, most;

	for (i=0 ; i<c->count[L_PLANES] ; i++)
	{
		in = Record (c, L_PLANES, i);
		Put (planes, in, 16);
		for (j=0, type=0, most=-1 ; j<3 ; j++)
		{
			normal = fabsf (Float (in + j*4));
			if (normal > most)
			{
				most = normal;
				type = 3 + j;
			}
		}
		for (j=0 ; j<3 ; j++)
			if (Float (in + j*4) == 1)
				type = j;
		PutInt (planes, type);
	}
	for (i=0 ; i<c->count[L_NODES] ; i++)
	{
		in = Record (c, L_NODES, i);
		PutInt (nodes, Int (in));
		for (j=0 ; j<2 ; j++)
		{
			k = Int (in + 4 + j*4);
			PutInt (nodes, k < 0 ? -1 - c->newleaf[-1 - k] : k);
		}
		for (j=0 ; j<6 ; j++)
			PutFloat (nodes, Int (in + 12 + j*4));
		PutInt (nodes, 0);
		PutInt (nodes, 0);
	}
	for (i=1 ; i<c->models.count ; i++)
	{
		in = ModelRecord (&c->models, i);
		for (j=0 ; j<6 ; j++)
		{
			side = j & 1;			// 0: past its most, 1: short of its least
			PutInt (nodes, c->count[L_PLANES] + (i-1)*6 + j);
			PutInt (nodes, side ? (j < 5 ? node + 1 : -1) : -1 - (c->numleafs + 1));
			PutInt (nodes, side ? -1 - (c->numleafs + 1) : node + 1);
			Put (nodes, in, 24);
			PutInt (nodes, 0);
			PutInt (nodes, 0);
			node++;
			for (k=0 ; k<3 ; k++)
				PutFloat (planes, k == j/2);
			PutFloat (planes, Float (in + (side ? 0 : 12) + j/2*4));
			PutInt (planes, j/2);
		}
	}
}

static void PutModels (convert_t *c)
{
	buf_t		*out = &c->lumps[O_MODELS];
	const byte	*in;
	int			i;

	for (i=0 ; i<c->models.count ; i++)
	{
		in = ModelRecord (&c->models, i);
		Put (out, in, 24);
		Put (out, NULL, 12);
		PutInt (out, i ? c->count[L_NODES] + (i-1)*6 : 0);
		PutInt (out, -1);			// Quake's other hulls: the brushes stand in for them
		PutInt (out, -1);
		PutInt (out, -1);
		PutInt (out, i ? 0 : c->numleafs);
		PutInt (out, 0);
		PutInt (out, i ? 0 : c->numfaces);
		if (!c->scene->models)
			continue;
		c->scene->models[i][0] = Int (in + 24);
		c->scene->models[i][1] = Int (in + 28);
	}
}

// Quake III's visibility is between clusters of leafs, a bit for each: a row for each, that its leafs share
static int PutVisibility (convert_t *c)
{
	buf_t		*out = &c->lumps[O_VISIBILITY];
	const byte	*sees;
	int			clusters = c->out->report.clusters, inrow, outrow = (c->numleafs + 7) / 8;
	int			i, j, k, n, *offsets;
	byte		*row, *at, pair[2] = {0, 0};

	if (!clusters)
		return 1;
	inrow = Int (c->lump[L_VISIBILITY] + 4);
	row = malloc (outrow + 1);
	offsets = malloc (clusters * sizeof(int));
	if (!row || !offsets)
	{
		free (row);
		free (offsets);
		return Fail (c, "not enough memory");
	}
	for (i=0 ; i<clusters ; i++)
	{
		sees = c->lump[L_VISIBILITY] + 8 + (size_t)i * inrow;
		memset (row, 0, outrow);
		for (j=1 ; j<=c->numleafs ; j++)
		{
			k = c->leafcluster[j];
			if (k >= 0 && (sees[k>>3] & (1<<(k&7))))
				row[(j-1)>>3] |= 1<<((j-1)&7);
		}
		offsets[i] = (int)out->size;
		for (j=0 ; j<outrow ; )
		{
			if (row[j])
			{
				Put (out, &row[j++], 1);
				continue;
			}
			for (n=0 ; j<outrow && !row[j] && n<255 ; j++)
				n++;
			pair[1] = n;
			Put (out, pair, 2);
		}
	}
	for (i=1 ; i<=c->numleafs && !c->lumps[O_LEAFS].failed ; i++)
	{
		k = c->leafcluster[i];
		if (k < 0)
			continue;
		at = c->lumps[O_LEAFS].data + i*44 + 4;
		for (j=0 ; j<4 ; j++)
			at[j] = (offsets[k] >> (j*8)) & 255;
	}
	free (row);
	free (offsets);
	return 1;
}

/*
==============================================================================

WHAT'S DRAWN

==============================================================================
*/

/*
Quake III writes light at a quarter of what it's shown at, for its brightest
to go past a wall's own color: as far as twice that, on the walls.  Color that
would go past what out can hold keeps its hue.  shift: 255 in out is a wall's
own color with LIGHT_SHIFT, twice that with one less
*/
static void Brighten (const byte in[3], byte out[3], int shift)
{
	int		i, rgb[3], most = 0;

	for (i=0 ; i<3 ; i++)
	{
		rgb[i] = in[i] << shift;
		if (rgb[i] > most)
			most = rgb[i];
	}
	for (i=0 ; i<3 ; i++)
		out[i] = most > 255 ? rgb[i] * 255 / most : rgb[i];
}

static int ReadVert (const convert_t *c, int i, q3vert_t *v)
{
	const byte	*in = Record (c, L_VERTS, i);
	int			j;

	if (!Finite (in, 3))
		return 0;
	memset (v, 0, sizeof(*v));
	memcpy (v->xyz, (float[3]){Float (in), Float (in + 4), Float (in + 8)}, sizeof(v->xyz));
	for (j=0 ; j<3 ; j++)			// what isn't a number, as in q3dm10, only shows wrong
		if (Finite (in + 28 + j*4, 1))
			v->normal[j] = Float (in + 28 + j*4);
	for (j=0 ; j<2 ; j++)
	{
		if (Finite (in + 12 + j*4, 1))
			v->st[j] = Float (in + 12 + j*4);
		if (Finite (in + 20 + j*4, 1))
			v->light[j] = Float (in + 20 + j*4);
	}
	Brighten (in + 40, v->color, LIGHT_SHIFT);
	v->color[3] = in[43];
	return 1;
}

static void PutVert (convert_t *c, const q3vert_t *v)
{
	Put (&c->verts, v, sizeof(*v));
}

// Whether a run of curves is lines, its picture spread evenly along each
static int Straight (const q3vert_t *a, const q3vert_t *mid, const q3vert_t *b)
{
	int		i;

	for (i=0 ; i<3 ; i++)
		if (fabsf (mid->xyz[i] - (a->xyz[i] + b->xyz[i]) / 2) > STRAIGHT)
			return 0;
	for (i=0 ; i<2 ; i++)
		if (fabsf (mid->st[i] - (a->st[i] + b->st[i]) / 2) > 0.01f || fabsf (mid->light[i] - (a->light[i] + b->light[i]) / 2) > 0.002f)
			return 0;
	return 1;
}

static void Normalize (float v[3])
{
	float	length = sqrtf (v[0]*v[0] + v[1]*v[1] + v[2]*v[2]);
	int		i;

	for (i=0 ; i<3 && length > 0 ; i++)
		v[i] /= length;
}

// The point t of the way along a, b, d's curve
static void Along (const q3vert_t *a, const q3vert_t *b, const q3vert_t *d, float t, q3vert_t *out)
{
	const float	*in[3] = {a->xyz, b->xyz, d->xyz};
	float		w[3] = {(1-t)*(1-t), 2*t*(1-t), t*t}, *to = out->xyz;
	int			i, k;

	memset (out, 0, sizeof(*out));
	for (i=0 ; i<10 ; i++)			// place, normal, st, light: floats all
		for (k=0 ; k<3 ; k++)
			to[i] += in[k][i] * w[k];
	for (i=0 ; i<4 ; i++)
		out->color[i] = (byte)(a->color[i]*w[0] + b->color[i]*w[1] + d->color[i]*w[2] + 0.5f);
}

/*
A curve is cut the same all along each way it bends, and not at all along
those it doesn't: two that share an edge then share its cuts, so there's
nothing to see between them.
*/
static int PutPatch (convert_t *c, q3surface_t *s, int first, int width, int height)
{
	q3vert_t	*in, *rows, v;
	int			across, down, cuts[2] = {1, 1}, i, j, k, a, b, corner, *index;

	in = malloc ((size_t)width * height * sizeof(*in));
	if (!in)
		return Fail (c, "not enough memory");
	for (i=0 ; i<width*height ; i++)
		if (!ReadVert (c, first + i, &in[i]))
		{
			free (in);
			return Fail (c, "a broken curve");
		}
	for (j=0 ; j<height ; j++)
		for (i=0 ; i+2<width ; i+=2)
			if (!Straight (&in[j*width + i], &in[j*width + i+1], &in[j*width + i+2]))
				cuts[0] = PATCH_CUTS;
	for (i=0 ; i<width ; i++)
		for (j=0 ; j+2<height ; j+=2)
			if (!Straight (&in[j*width + i], &in[(j+1)*width + i], &in[(j+2)*width + i]))
				cuts[1] = PATCH_CUTS;
	across = (width - 1) / 2 * cuts[0] + 1;
	down = (height - 1) / 2 * cuts[1] + 1;
	rows = malloc ((size_t)across * height * sizeof(*rows));
	if (!rows)
	{
		free (in);
		return Fail (c, "not enough memory");
	}
	for (j=0 ; j<height ; j++)
		for (i=0 ; i<across ; i++)
		{
			a = i / cuts[0];
			a = a * 2 > width - 3 ? (width - 3) / 2 : a;
			Along (&in[j*width + a*2], &in[j*width + a*2+1], &in[j*width + a*2+2], (float)(i - a*cuts[0]) / cuts[0], &rows[j*across + i]);
		}
	for (j=0 ; j<down ; j++)
		for (i=0 ; i<across ; i++)
		{
			b = j / cuts[1];
			b = b * 2 > height - 3 ? (height - 3) / 2 : b;
			Along (&rows[b*2*across + i], &rows[(b*2+1)*across + i], &rows[(b*2+2)*across + i], (float)(j - b*cuts[1]) / cuts[1], &v);
			Normalize (v.normal);
			PutVert (c, &v);
		}
	free (in);
	free (rows);
	s->numverts = across * down;
	for (j=0 ; j<down-1 ; j++)
		for (i=0 ; i<across-1 ; i++)
		{
			corner = j*across + i;
			index = (int[6]){corner, corner + across, corner + 1, corner + 1, corner + across, corner + across + 1};
			for (k=0 ; k<6 ; k++)
				PutInt (&c->indexes, index[k]);
			s->numindexes += 6;
		}
	return 1;
}

static int PutSurface (convert_t *c, int i)
{
	q3report_t		*report = &c->out->report;
	q3surface_t		*s = &c->scene->surfaces[i];
	const byte		*in = Record (c, L_SURFACES, i);
	const q3shader_t	*shader;
	const q3vert_t	*v;
	q3vert_t		vert;
	q3flare_t		flare;
	int				type = Int (in + 8), first = Int (in + 12), num = Int (in + 16);
	int				firstindex = Int (in + 20), numindexes = Int (in + 24), j, k, width, height;

	s->shader = Int (in);
	s->lightmap = Int (in + 28);
	s->face = -1;
	s->fog = Int (in + 4) >= 0 && Int (in + 4) < c->count[L_FOGS] ? Int (in + 4) : -1;
	s->firstvert = (int)(c->verts.size / sizeof(q3vert_t));
	s->firstindex = (int)(c->indexes.size / 4);
	if (s->shader < 0 || s->shader >= c->count[L_SHADERS])
		return Fail (c, "a broken surface");
	if (s->lightmap < 0 || s->lightmap >= c->count[L_LIGHTMAPS])
		s->lightmap = -1;
	if (type == MST_FLARE)
	{
		report->flares++;
		if (!Finite (in + 48, 6) || !Finite (in + 84, 3))
			return 1;
		memset (&flare, 0, sizeof(flare));
		for (j=0 ; j<3 ; j++)
		{
			flare.origin[j] = Float (in + 48 + j*4);
			flare.color[j] = Float (in + 60 + j*4);
			flare.dir[j] = Float (in + 84 + j*4);
		}
		Put (&c->flares, &flare, sizeof(flare));
		return 1;
	}
	if (type != MST_PLANAR && type != MST_PATCH && type != MST_MESH)
		return 1;
	if (!Within (first, num, c->count[L_VERTS]) || (type != MST_PATCH && !Within (firstindex, numindexes, c->count[L_INDEXES])))
		return Fail (c, "a broken surface");
	shader = &c->scene->shaders[s->shader];
	report->surfaces++;
	report->patches += type == MST_PATCH;
	report->meshes += type == MST_MESH;
	if (shader->nodraw || (Int (Record (c, L_SHADERS, s->shader) + 64) & SURF_NODRAW))
		return 1;
	report->sky += shader->sky;
	if (type == MST_PATCH)
	{
		width = Int (in + 96);
		height = Int (in + 100);
		if (width < 3 || height < 3 || !(width & 1) || !(height & 1) || width > MAX_PATCH_SIDE || height > MAX_PATCH_SIDE
			|| width * height > num)
			return Fail (c, "a broken curve");
		if (!PutPatch (c, s, first, width, height))
			return 0;
	}
	else
	{
		for (j=0 ; j<num ; j++)
		{
			if (!ReadVert (c, first + j, &vert))
				return Fail (c, "a broken surface");
			PutVert (c, &vert);
		}
		for (j=0 ; j<numindexes ; j++)
		{
			k = Int (Record (c, L_INDEXES, firstindex + j));
			if (k < 0 || k >= num)
				return Fail (c, "a broken surface");
			PutInt (&c->indexes, k);
		}
		s->numverts = num;
		s->numindexes = numindexes - numindexes % 3;
	}
	if (c->verts.failed || c->indexes.failed)
		return Fail (c, "not enough memory");
	if (c->verts.size / sizeof(q3vert_t) > MAX_DRAWN || c->indexes.size / 4 > MAX_DRAWN)
		return Fail (c, "too much to draw");
	for (j=0, v=(q3vert_t *)c->verts.data + s->firstvert ; j<s->numverts ; j++, v++)
		for (k=0 ; k<3 ; k++)
		{
			if (!j || v->xyz[k] < s->mins[k])
				s->mins[k] = v->xyz[k];
			if (!j || v->xyz[k] > s->maxs[k])
				s->maxs[k] = v->xyz[k];
		}
	return 1;
}

// The planes of a body of fog's brush; Collide_FromMap has checked the brushes
static void PutFog (convert_t *c, q3fog_t *fog, const q3shader_t *shader, int brush, int side)
{
	const byte	*in, *plane;
	float		dist;
	int			i, k, axis, first, num;

	fog->surface = -1;
	if (!(shader->fogopaque > 0) || brush < 0 || brush >= c->count[L_BRUSHES])
		return;
	in = Record (c, L_BRUSHES, brush);
	first = Int (in);
	num = Int (in + 4);
	if (num < 6)
		return;
	// its first six sides are a box round it, as Quake III takes them
	for (i=0 ; i<num ; i++)
	{
		plane = Record (c, L_PLANES, Int (Record (c, L_BRUSHSIDES, first + i)));
		dist = Float (plane + 12);
		axis = i / 2;
		if (i < 6 && !(fabsf (Float (plane + axis*4)) > 0.999f))
			return;
		if (i < 6 && i & 1)
			fog->maxs[axis] = dist;
		else if (i < 6)
			fog->mins[axis] = -dist;
		if (i >= Q3FOG_PLANES && i != side)
			continue;
		k = i < Q3FOG_PLANES ? i : Q3FOG_PLANES - 1;	// its surface matters most
		memcpy (fog->planes[k], (float[4]){Float (plane), Float (plane + 4), Float (plane + 8), dist}, sizeof(fog->planes[k]));
		if (i == side)
			fog->surface = k;
	}
	fog->numplanes = num < Q3FOG_PLANES ? num : Q3FOG_PLANES;
	for (k=0 ; k<3 ; k++)
	{
		if (!(fog->mins[k] < fog->maxs[k]))
			return;
		fog->color[k] = shader->fogcolor[k] < 0 ? 0 : shader->fogcolor[k] > 1 ? 1 : shader->fogcolor[k];
	}
	fog->opaque = shader->fogopaque;
}

// The world's brushes of liquid, their planes all in one piece
static int PutLiquids (convert_t *c)
{
	q3scene_t	*scene = c->scene;
	q3liquid_t	*q;
	const byte	*model = Record (c, L_MODELS, 0), *in, *plane;
	int			first = Int (model + 32), num = Int (model + 36), i, j, k, pass, contents, sides, axis;
	int			found = 0, numplanes = 0;
	float		(*planes)[4] = NULL;

	for (pass=0 ; pass<2 ; pass++)
	{
		if (pass)
		{
			if (!found)
				return 1;
			scene->liquids = calloc (found, sizeof(*scene->liquids));
			planes = malloc (numplanes * sizeof(*planes));
			if (!scene->liquids || !planes)
			{
				free (planes);
				return Fail (c, "out of memory");
			}
			scene->liquids[0].planes = planes;
		}
		for (i=0 ; i<num ; i++)
		{
			if (first + i < 0 || first + i >= c->count[L_BRUSHES])
				continue;
			in = Record (c, L_BRUSHES, first + i);
			contents = Int (Record (c, L_SHADERS, Int (in + 8)) + 68);
			sides = Int (in + 4);
			if (!(contents & (C_LAVA|C_SLIME|C_WATER)) || sides < 6)
				continue;
			if (!pass)
			{
				// Brushes may share sides in the file. Count each copy we allocate.
				if (sides > MAX_DRAWN - numplanes)
					return Fail (c, "too many liquid planes");
				found++;
				numplanes += sides;
				continue;
			}
			q = &scene->liquids[scene->numliquids++];
			q->contents = contents & C_LAVA ? Q1_LAVA : contents & C_SLIME ? Q1_SLIME : Q1_WATER;
			q->shader = Int (in + 8);
			q->planes = planes;
			q->numplanes = sides;
			for (j=0 ; j<3 ; j++)
			{
				q->mins[j] = -65536;
				q->maxs[j] = 65536;
			}
			for (j=0 ; j<sides ; j++, planes++)
			{
				plane = Record (c, L_PLANES, Int (Record (c, L_BRUSHSIDES, Int (in) + j)));
				for (k=0 ; k<4 ; k++)
					(*planes)[k] = Float (plane + k*4);
				for (axis=0 ; axis<3 ; axis++)		// only axial planes bound the whole brush
					if ((*planes)[axis] == 1)
						q->maxs[axis] = fminf (q->maxs[axis], (*planes)[3]);
					else if ((*planes)[axis] == -1)
						q->mins[axis] = fmaxf (q->mins[axis], -(*planes)[3]);
			}
		}
	}
	return 1;
}

/*
The tops of the world's water and slime as faces of Quake's, all it has:
what's worked out from a liquid's faces (its bodies, their waves, what's seen
through it) then goes for these.  Each shader's is a texture of no more than a
name, that tells the kind and which shader it is.  The sides of what has a top
are too.  A mover's, a curve, one that isn't one flat convex piece, or one in
fog, which only its own shader draws, isn't.
*/
#define	FACE_CORNERS	60			// no more than gl_liquid.c takes
#define	FACE_LEVEL		0.99f
#define	TEXTURE_SIDE	16
#define	FACE_TILE		64			// how many units of Quake's texture go across the picture once

// id made a pool of water that burns by calling it lava: that isn't to look like it
static int LiquidContents (const convert_t *c, int shader)
{
	int		contents = Int (Record (c, L_SHADERS, shader) + 68);

	return contents & C_LAVA ? (strstr (c->scene->shaders[shader].name, "lava") ? Q1_LAVA : 0) : contents & C_SLIME ? Q1_SLIME : contents & C_WATER ? Q1_WATER : 0;
}

// Twice the area of a flat piece's corners a, b and d, as they go round n
static float Turn (const float n[3], const float a[3], const float b[3], const float d[3])
{
	float	u[3], v[3];
	int		k;

	for (k=0 ; k<3 ; k++)
	{
		u[k] = b[k] - a[k];
		v[k] = d[k] - a[k];
	}
	return n[0]*(u[1]*v[2] - u[2]*v[1]) + n[1]*(u[2]*v[0] - u[0]*v[2]) + n[2]*(u[0]*v[1] - u[1]*v[0]);
}

// Whether a surface's corners go once round all it covers, and which way: 1 or -1, 0 if they don't
static int Polygon (const convert_t *c, int i, float n[3])
{
	const q3surface_t	*s = &c->scene->surfaces[i];
	const q3vert_t		*v = (q3vert_t *)c->verts.data + s->firstvert;
	const int			*index = (int *)c->indexes.data + s->firstindex;
	float				area = 0, covered = 0, turn;
	int					j, k, way;

	if (Int (Record (c, L_SURFACES, i) + 8) != MST_PLANAR || s->numverts < 3 || s->numverts > FACE_CORNERS || !s->numindexes)
		return 0;
	memcpy (n, v->normal, 3 * sizeof(float));
	if (fabsf (n[2]) > 0.9999f)
	{
		n[0] = n[1] = 0;
		n[2] = n[2] < 0 ? -1 : 1;
	}
	Normalize (n);
	for (j=1 ; j<s->numverts ; j++)
		if (fabsf (n[0]*(v[j].xyz[0] - v->xyz[0]) + n[1]*(v[j].xyz[1] - v->xyz[1]) + n[2]*(v[j].xyz[2] - v->xyz[2])) > 0.25f)
			return 0;
	for (j=1 ; j+1<s->numverts ; j++)
		area += Turn (n, v->xyz, v[j].xyz, v[j+1].xyz);
	for (j=0 ; j<s->numindexes ; j+=3)
		covered += fabsf (Turn (n, v[index[j]].xyz, v[index[j+1]].xyz, v[index[j+2]].xyz));
	if (!(fabsf (area) > 1) || fabsf (fabsf (area) - covered) > 1 + covered * 0.001f)
		return 0;
	way = area > 0 ? 1 : -1;
	for (j=0 ; j<s->numverts ; j++)
	{
		k = s->numverts;
		turn = Turn (n, v[j].xyz, v[(j+1)%k].xyz, v[(j+2)%k].xyz);
		if (turn * way < -1)
			return 0;
	}
	return way;
}

// How a face's picture lies on it, from its corners' places in the picture; its stages' own scales are gl_quake3.c's to add
void Quake3_FaceAxes (const q3vert_t *v, int count, const float n[3], int lightmap, float vecs[2][4])
{
	const q3vert_t		*b = v, *d = v;
	const float			*origin = lightmap ? v->light : v->st;
	float				scale = lightmap ? 1 : FACE_TILE;
	float				most = 0, turn, u[2], w[2], ds, dt;
	int					i, j, k, x = fabsf (n[2]) > 0.7f || fabsf (n[1]) > fabsf (n[0]) ? 0 : 1, y = fabsf (n[2]) > 0.7f ? 1 : 2;

	memset (vecs, 0, 8 * sizeof(float));
	for (i=1 ; i+1<count ; i++)
		for (j=i+1 ; j<count ; j++)
		{
			turn = fabsf (Turn (n, v->xyz, v[i].xyz, v[j].xyz));
			if (turn > most)
			{
				most = turn;
				b = v + i;
				d = v + j;
			}
		}
	u[0] = b->xyz[x] - v->xyz[x];
	u[1] = b->xyz[y] - v->xyz[y];
	w[0] = d->xyz[x] - v->xyz[x];
	w[1] = d->xyz[y] - v->xyz[y];
	turn = u[0]*w[1] - u[1]*w[0];
	for (i=0 ; i<2 && turn ; i++)
	{
		ds = (lightmap ? b->light : b->st)[i] - origin[i];
		dt = (lightmap ? d->light : d->st)[i] - origin[i];
		vecs[i][x] = (ds*w[1] - dt*u[1]) / turn * scale;
		vecs[i][y] = (dt*u[0] - ds*w[0]) / turn * scale;
		vecs[i][3] = origin[i] * scale - vecs[i][x] * v->xyz[x] - vecs[i][y] * v->xyz[y];
	}
	for (i=0 ; i<2 ; i++)
		for (k=0 ; k<4 ; k++)
			if (!(fabsf (vecs[i][k]) < 1e6f))
				vecs[i][k] = 0;
}

static int PutTexinfo (convert_t *c, const q3surface_t *s, const float n[3], int miptex)
{
	buf_t	*out = &c->lumps[O_TEXINFO];
	float	vecs[2][4];
	int		i, k;

	Quake3_FaceAxes ((q3vert_t *)c->verts.data + s->firstvert, s->numverts, n, 0, vecs);
	for (i=0 ; i<2 ; i++)
		for (k=0 ; k<4 ; k++)
			PutFloat (out, vecs[i][k]);
	PutInt (out, miptex);
	PutInt (out, 1);			// no lightmap
	return (int)(out->size / 40) - 1;
}

static int PutFaces (convert_t *c)
{
	const byte		*world = ModelRecord (&c->models, 0);
	buf_t			*planes = &c->lumps[O_PLANES], *faces = &c->lumps[O_FACES], *edges = &c->lumps[O_EDGES],
					*textures = &c->lumps[O_TEXTURES];
	const q3vert_t	*v;
	q3surface_t		*s;
	int				first = Int (world + 24), num = Int (world + 28), i, j, k, way, side, numtextures = 0, edge, vertex, plane;
	int				*picture;
	float			n[3], dist;
	char			name[32];

	if (!c->scene->surfaces)
		return 1;
	picture = calloc ((size_t)c->count[L_SHADERS] + 1, sizeof(*picture));
	if (!picture)
		return Fail (c, "not enough memory");
	for (i=first ; i<first+num ; i++)
	{
		s = &c->scene->surfaces[i];
		if (s->fog < 0 && LiquidContents (c, s->shader) && c->scene->shaders[s->shader].numstages && Polygon (c, i, n) && fabsf (n[2]) > FACE_LEVEL
			&& !picture[s->shader])
			picture[s->shader] = ++numtextures;
	}
	if (!numtextures)
	{
		free (picture);
		return 1;
	}
	PutInt (textures, numtextures);
	for (i=0 ; i<numtextures ; i++)
		PutInt (textures, 4 + numtextures*4 + i * (40 + TEXTURE_SIDE*TEXTURE_SIDE/64*85));
	for (j=1 ; j<=numtextures ; j++)
	{
		for (i=0 ; picture[i] != j ; i++)
			;
		memset (name, 0, sizeof(name));
		snprintf (name, sizeof(name), "*%s%i", LiquidContents (c, i) == Q1_LAVA ? "lava" : LiquidContents (c, i) == Q1_SLIME ? "slime" : "water", i);
		Put (textures, name, 16);
		PutInt (textures, TEXTURE_SIDE);
		PutInt (textures, TEXTURE_SIDE);
		for (k=0, side=40 ; k<4 ; side+=(TEXTURE_SIDE >> k) * (TEXTURE_SIDE >> k), k++)
			PutInt (textures, side);
		Put (textures, NULL, TEXTURE_SIDE*TEXTURE_SIDE/64*85);
	}

	Put (edges, NULL, 8);			// Quake's first is never used
	for (i=first ; i<first+num ; i++)
	{
		s = &c->scene->surfaces[i];
		if (!picture[s->shader] || s->fog >= 0 || !(way = Polygon (c, i, n)))
			continue;
		v = (q3vert_t *)c->verts.data + s->firstvert;
		// Quake's planes face up their axis, and a face down it is on their back
		side = n[0] + n[1] + n[2] < 0;
		for (k=0 ; k<3 ; k++)
			n[k] = side ? -n[k] : n[k];
		dist = n[0]*v->xyz[0] + n[1]*v->xyz[1] + n[2]*v->xyz[2];
		plane = (int)(planes->size / 20);
		for (k=0 ; k<3 ; k++)
			PutFloat (planes, n[k]);
		PutFloat (planes, dist);
		for (j=0, k=0 ; j<3 ; j++)
			if (fabsf (n[j]) > fabsf (n[k]))
				k = j;
		PutInt (planes, n[k] == 1 ? k : 3 + k);

		vertex = (int)(c->lumps[O_VERTEXES].size / 12);
		edge = (int)(edges->size / 8);
		s->face = c->numfaces++;
		PutInt (faces, plane);
		PutInt (faces, side);
		PutInt (faces, (int)(c->lumps[O_SURFEDGES].size / 4));
		PutInt (faces, s->numverts);
		PutInt (faces, PutTexinfo (c, s, n, picture[s->shader] - 1));
		PutInt (faces, -1);			// no styles,
		PutInt (faces, -1);			// and no light
		for (j=0 ; j<s->numverts ; j++)
		{	// clockwise, seen from in front
			Put (&c->lumps[O_VERTEXES], v[way < 0 ? j : s->numverts - 1 - j].xyz, 12);
			PutInt (edges, vertex + j);
			PutInt (edges, vertex + (j + 1) % s->numverts);
			PutInt (&c->lumps[O_SURFEDGES], edge + j);
		}
	}
	free (picture);
	return 1;
}

static int PutLight (convert_t *c)
{
	q3scene_t	*scene = c->scene;
	const byte	*in, *world = ModelRecord (&c->models, 0);
	size_t		i, texels = (size_t)c->count[L_LIGHTMAPS] * Q3_LIGHTMAP * Q3_LIGHTMAP;
	int			j;

	scene->numlightmaps = c->out->report.lightmaps = c->count[L_LIGHTMAPS];
	scene->lightmaps = malloc (texels * 3 + 1);
	scene->grid = malloc ((size_t)c->count[L_LIGHTGRID] * 8 + 1);
	if (!scene->lightmaps || !scene->grid)
		return Fail (c, "not enough memory");
	for (i=0 ; i<texels ; i++)
		Brighten (c->lump[L_LIGHTMAPS] + i*3, scene->lightmaps + i*3, LIGHT_SHIFT - 1);
	for (j=0 ; j<c->count[L_LIGHTGRID] ; j++)
	{
		in = Record (c, L_LIGHTGRID, j);
		Brighten (in, scene->grid + j*8, LIGHT_SHIFT);
		Brighten (in + 3, scene->grid + j*8 + 3, LIGHT_SHIFT);
		memcpy (scene->grid + j*8 + 6, in + 6, 2);
	}
	// PutEntities has said how far apart
	for (j=0, i=1 ; j<3 ; j++)
	{
		scene->gridorigin[j] = scene->gridstep[j] * ceilf (Float (world + j*4) / scene->gridstep[j]);
		scene->gridsize[j] = (int)((scene->gridstep[j] * floorf (Float (world + 12 + j*4) / scene->gridstep[j]) - scene->gridorigin[j])
			/ scene->gridstep[j]) + 1;
		i = scene->gridsize[j] > 0 && i <= (size_t)c->count[L_LIGHTGRID] ? i * scene->gridsize[j] : 0;
	}
	if (!i || i != (size_t)c->count[L_LIGHTGRID])
	{
		c->out->report.badlight = 1;
		scene->gridsize[0] = 0;
	}
	return 1;
}

// Where p is in the grid: the place before it each way, and how far on from there
/*
==============================================================================

LAMPS

What q3map lit the map with, by its measures: not to light it again, but to
tell which way its light comes.

==============================================================================
*/

#define	LAMP_SHOWN		(1 << LIGHT_SHIFT)
#define	LAMP_NEAREST	256			// a light's no stronger nearer than 16 units, squared here
#define	LAMP_POINT		(7500.0f / LAMP_NEAREST)
#define	LAMP_FACE		(3 / (float)(M_PI * M_PI))	// comes to the light id's maps have
#define	LAMP_SPACE		128			// how far apart a surface's are,
#define	LAMP_SKYSPACE	512			// ...and a sky's
#define	LAMP_PIECES		512			// of one surface
#define	LAMP_LEVEL		0.8f		// how near a way two pieces of one face

typedef struct
{
	int		cell[3];
	float	middle[3], normal[3], area;
} piece_t;

typedef struct
{
	piece_t	*pieces;
	int		num;
	float	space;
} pieces_t;

// a corner of a glowing surface's, cut until it's no larger than one lamp is for, and added to the lamp for where it is
static void AddPiece (pieces_t *to, const float a[3], const float b[3], const float d[3], const float facing[3], int depth)
{
	const float	*p[3] = {a, b, d};
	float		side[2][3], n[3], middle[3], half[3], length, most = 0, area;
	int			i, k, longest = 0, cell[3];
	piece_t		*piece;

	for (i=0 ; i<3 ; i++)
	{
		for (k=0, length=0 ; k<3 ; k++)
			length += (p[(i+1)%3][k] - p[i][k]) * (p[(i+1)%3][k] - p[i][k]);
		if (length > most)
		{
			most = length;
			longest = i;
		}
	}
	if (most > to->space * to->space && depth < 16)
	{
		const float	*from = p[longest], *next = p[(longest+1)%3], *across = p[(longest+2)%3];

		for (k=0 ; k<3 ; k++)
			half[k] = (from[k] + next[k]) / 2;
		AddPiece (to, from, half, across, facing, depth + 1);
		AddPiece (to, half, next, across, facing, depth + 1);
		return;
	}
	for (k=0 ; k<3 ; k++)
	{
		side[0][k] = b[k] - a[k];
		side[1][k] = d[k] - a[k];
		middle[k] = (a[k] + b[k] + d[k]) / 3;
		cell[k] = (int)floorf (middle[k] / to->space);
	}
	n[0] = side[0][1]*side[1][2] - side[0][2]*side[1][1];
	n[1] = side[0][2]*side[1][0] - side[0][0]*side[1][2];
	n[2] = side[0][0]*side[1][1] - side[0][1]*side[1][0];
	area = sqrtf (n[0]*n[0] + n[1]*n[1] + n[2]*n[2]);
	if (!(area > 0.001f) || !isfinite (area))
		return;
	length = (n[0]*facing[0] + n[1]*facing[1] + n[2]*facing[2] < 0 ? -1 : 1) / area;
	area /= 2;
	for (k=0 ; k<3 ; k++)
		n[k] *= length;
	for (i=0, piece=to->pieces ; i<to->num ; i++, piece++)
		if (!memcmp (piece->cell, cell, sizeof(cell))
			&& n[0]*piece->normal[0] + n[1]*piece->normal[1] + n[2]*piece->normal[2] > LAMP_LEVEL * piece->area)
			break;
	if (i == to->num)
	{
		if (to->num == LAMP_PIECES)
			return;
		to->num++;
		memset (piece, 0, sizeof(*piece));
		memcpy (piece->cell, cell, sizeof(cell));
	}
	for (k=0 ; k<3 ; k++)
	{
		piece->middle[k] += middle[k] * area;
		piece->normal[k] += n[k] * area;
	}
	piece->area += area;
}

static void PutGlow (convert_t *c, const q3surface_t *s, pieces_t *pieces)
{
	const q3shader_t	*shader = &c->scene->shaders[s->shader];
	const q3vert_t		*v = (q3vert_t *)c->verts.data + s->firstvert;
	const int			*index = (int *)c->indexes.data + s->firstindex;
	const piece_t		*piece;
	maplamp_t			lamp;
	float				length;
	int					i, k;

	pieces->num = 0;
	pieces->space = shader->sky ? LAMP_SKYSPACE : LAMP_SPACE;
	for (i=0 ; i+2<s->numindexes ; i+=3)
		AddPiece (pieces, v[index[i]].xyz, v[index[i+1]].xyz, v[index[i+2]].xyz, v[index[i]].normal, 0);
	for (i=0, piece=pieces->pieces ; i<pieces->num ; i++, piece++)
	{
		length = sqrtf (piece->normal[0]*piece->normal[0] + piece->normal[1]*piece->normal[1] + piece->normal[2]*piece->normal[2]);
		if (piece->area < 4 || !(length > 0))
			continue;
		memset (&lamp, 0, sizeof(lamp));
		for (k=0 ; k<3 ; k++)
		{
			lamp.dir[k] = piece->normal[k] / length;
			lamp.origin[k] = piece->middle[k] / piece->area + lamp.dir[k] * 2;
			lamp.color[k] = shader->light * LAMP_FACE * LAMP_SHOWN;
		}
		lamp.area = piece->area;
		lamp.cone = -1;
		lamp.texture = s->shader;
		Put (&c->lamps, &lamp, sizeof(lamp));
	}
}

static void PutLamp (convert_t *c, const entities_t *list, const entity_t *e)
{
	const entity_t	*at;
	maplamp_t		lamp;
	float			color[3], target[3], strength, most = 0, length = 0;
	int				i, k;

	memset (&lamp, 0, sizeof(lamp));
	if (strncmp (e->classname, "light", 5) || !Vector (e->origin, lamp.origin))
		return;
	strength = Number (e->light, 0);
	if (!strength)
		strength = Number (e->_light, 0);
	if (!strength)
		strength = 300;
	if (Vector (e->_color, color))
		for (k=0 ; k<3 ; k++)
			most = color[k] > most ? color[k] : most;
	if (!(strength > 0) || !(strength < 1e6f) || !(most < 1e6f))
		return;
	strength *= LAMP_POINT * LAMP_SHOWN;		// even one said to fade evenly: id's maps have it as the rest
	for (k=0 ; k<3 ; k++)
		lamp.color[k] = most > 0 ? (color[k] > 0 ? color[k] / most * strength : 0) : strength;
	lamp.area = LAMP_NEAREST;
	lamp.cone = lamp.texture = -1;
	k = Number (e->style, 0);
	lamp.style = k > 0 && k < MAPLIGHT_PLAYED ? k : 0;		// those past them are the engine's (STYLE_PULSE)
	for (i=0, at=list->e ; i<list->num && *e->target ; i++, at++)
		if (!strcmp (at->targetname, e->target) && Vector (at->origin, target))
		{	// a spotlight, as wide at what it's aimed at as it says
			for (k=0 ; k<3 ; k++)
			{
				lamp.dir[k] = target[k] - lamp.origin[k];
				length += lamp.dir[k] * lamp.dir[k];
			}
			length = sqrtf (length);
			if (!(length > 0))
				return;
			for (k=0 ; k<3 ; k++)
				lamp.dir[k] /= length;
			lamp.cone = length / sqrtf (length * length + powf (Number (e->radius, 64) + 8, 2));
			break;
		}
	Put (&c->lamps, &lamp, sizeof(lamp));
}

static int PutLamps (convert_t *c)
{
	entities_t		list = {0};
	const char		*why = ReadEntities ((const char *)c->lump[L_ENTITIES], c->count[L_ENTITIES], &list);
	const q3scene_t	*scene = c->scene;
	pieces_t		pieces = {malloc (LAMP_PIECES * sizeof(piece_t)), 0, 0};
	const q3shader_t	*shader;
	int				i, k;

	for (i=0 ; i<list.num && !why ; i++)
		PutLamp (c, &list, &list.e[i]);
	free (list.e);
	free (list.text);
	for (i=0 ; i<scene->numsurfaces && pieces.pieces ; i++)
	{
		if (!scene->surfaces[i].numindexes)
			continue;
		shader = &scene->shaders[scene->surfaces[i].shader];
		if (shader->light > 0)
			PutGlow (c, &scene->surfaces[i], &pieces);
		if (shader->sky && (shader->sundir[0] || shader->sundir[1] || shader->sundir[2]))
			for (k=0 ; k<3 ; k++)
			{
				c->scene->sun[k] = shader->sun[k] * LAMP_SHOWN;
				c->scene->sundir[k] = shader->sundir[k];
			}
	}
	i = pieces.pieces && !c->lamps.failed;
	free (pieces.pieces);
	return i ? 1 : Fail (c, "not enough memory");
}

static void GridCell (const q3scene_t *scene, const float p[3], int cell[3], float frac[3])
{
	float	at;
	int		i;

	for (i=0 ; i<3 ; i++)
	{
		at = (p[i] - scene->gridorigin[i]) / scene->gridstep[i];
		at = !(at > 0) ? 0 : at > scene->gridsize[i] - 1 ? scene->gridsize[i] - 1 : at;
		cell[i] = (int)at;
		frac[i] = at - cell[i];
	}
}

// One of the eight places round p, by a bit for each way; NULL if it's off the edge or in a wall
static const byte *GridPlace (const q3scene_t *scene, const int cell[3], int corner)
{
	const byte	*g;
	int			i, n[3];

	for (i=0 ; i<3 ; i++)
	{
		n[i] = cell[i] + ((corner >> i) & 1);
		if (n[i] >= scene->gridsize[i])
			return NULL;
	}
	g = scene->grid + 8 * ((size_t)(n[2] * scene->gridsize[1] + n[1]) * scene->gridsize[0] + n[0]);
	return g[0] + g[1] + g[2] ? g : NULL;
}

int Quake3_LightCorners (const q3scene_t *scene, const float p[3], float corners[8][3], int *number)
{
	float	frac[3];
	int		i, j, cell[3], lit = 0;

	*number = -1;
	if (!scene->gridsize[0])
		return 0;
	GridCell (scene, p, cell, frac);
	*number = (cell[2] * scene->gridsize[1] + cell[1]) * scene->gridsize[0] + cell[0];
	for (j=0 ; j<8 ; j++)
	{
		for (i=0 ; i<3 ; i++)
			corners[j][i] = scene->gridorigin[i] + (cell[i] + ((j >> i) & 1)) * scene->gridstep[i];
		if (GridPlace (scene, cell, j))
			lit |= 1<<j;
	}
	return lit;
}

void Quake3_LightPast (const q3scene_t *scene, const float p[3], int hidden, float ambient[3], float directed[3], float dir[3])
{
	const byte	*g;
	float		frac[3], w, total = 0, pitch, yaw;
	int			i, j, cell[3];

	for (i=0 ; i<3 ; i++)
	{
		ambient[i] = directed[i] = scene->gridsize[0] ? 0 : 127;
		dir[i] = i == 2 && !scene->gridsize[0];
	}
	if (!scene->gridsize[0])
		return;
	GridCell (scene, p, cell, frac);
	for (j=0 ; j<8 ; j++)
	{
		w = 1;
		for (i=0 ; i<3 ; i++)
			w *= (j >> i) & 1 ? frac[i] : 1 - frac[i];
		if (w <= 0 || (hidden & 1<<j) || !(g = GridPlace (scene, cell, j)))
			continue;
		total += w;
		for (i=0 ; i<3 ; i++)
		{
			ambient[i] += g[i] * w;
			directed[i] += g[3+i] * w;
		}
		pitch = g[6] * 2 * (float)M_PI / 255;
		yaw = g[7] * 2 * (float)M_PI / 255;
		dir[0] += w * cosf (yaw) * sinf (pitch);
		dir[1] += w * sinf (yaw) * sinf (pitch);
		dir[2] += w * cosf (pitch);
	}
	if (total <= 0 && hidden)
	{	// nothing's left but what is
		Quake3_LightPast (scene, p, 0, ambient, directed, dir);
		return;
	}
	for (i=0 ; i<3 && total > 0 ; i++)
	{
		ambient[i] /= total;
		directed[i] /= total;
	}
	Normalize (dir);
}

void Quake3_Light (const q3scene_t *scene, const float p[3], float ambient[3], float directed[3], float dir[3])
{
	Quake3_LightPast (scene, p, 0, ambient, directed, dir);
}

/*
==============================================================================

SHADERS

==============================================================================
*/

typedef struct
{
	const q3files_t	*files;
	buf_t		text;
	char		names[256][Q3_NAME];
	int			num;
} scripts_t;

static void FoundScript (const char *name, void *to)
{
	scripts_t	*s = to;

	if (s->num < 256 && strlen (name) < Q3_NAME)
		strcpy (s->names[s->num++], name);
}

static int ByName (const void *a, const void *b)
{
	return strcmp (a, b);
}

void *Quake3_LoadImage (const q3files_t *files, const char *name, int *length)
{
	char	file[Q3_NAME + 8];
	void	*data;

	snprintf (file, sizeof(file), "%s.tga", name);
	data = files->load (files->context, file, length);
	if (!data)
	{
		snprintf (file, sizeof(file), "%s.jpg", name);
		data = files->load (files->context, file, length);
	}
	return data;
}

static void LookFor (convert_t *c, const char *name)
{
	q3report_t	*report = &c->out->report;
	int			length;
	void		*data = Quake3_LoadImage (c->files, name, &length);

	if (!data && !report->missing++)
		snprintf (report->firstmissing, sizeof(report->firstmissing), "%s", name);
	free (data);
}

/*
Each of the map's shaders, from the scripts or for want of one.  Which have a
lightmap is the surfaces' to say.
*/
static int FindShaders (convert_t *c)
{
	q3report_t	*report = &c->out->report;
	q3scene_t	*scene = c->scene;
	q3shader_t	*s;
	scripts_t	*scripts = calloc (1, sizeof(*scripts));
	const byte	*in;
	byte		*used = calloc ((size_t)c->count[L_SHADERS] + 1, 1);
	char		*text, name[Q3_NAME + 1];
	int			i, j, k, length, type;

	scene->shaders = calloc ((size_t)c->count[L_SHADERS] + 1, sizeof(*scene->shaders));
	if (!scripts || !scene->shaders || !used)
	{
		free (scripts);
		free (used);
		return Fail (c, "not enough memory");
	}
	c->files->list (c->files->context, "scripts/", ".shader", FoundScript, scripts);
	qsort (scripts->names, scripts->num, sizeof(scripts->names[0]), ByName);
	for (i=scripts->num-1 ; i>=0 ; i--)		// of two with one name, the later file's
	{
		text = c->files->load (c->files->context, scripts->names[i], &length);
		if (text)
			PutText (&scripts->text, text);
		PutText (&scripts->text, "\n");
		free (text);
	}
	Put (&scripts->text, NULL, 1);
	// 1: something's drawn with it.  2: and lit by a lightmap
	for (i=0 ; i<c->count[L_SURFACES] ; i++)
	{
		in = Record (c, L_SURFACES, i);
		k = Int (in);
		type = Int (in + 8);
		if (k >= 0 && k < c->count[L_SHADERS] && type >= MST_PLANAR && type <= MST_MESH)
			used[k] |= Int (in + 28) >= 0 && Int (in + 28) < c->count[L_LIGHTMAPS] ? 3 : 1;
	}
	scene->numshaders = c->count[L_SHADERS];
	for (i=0, s=scene->shaders ; i<scene->numshaders && !scripts->text.failed ; i++, s++)
	{
		in = Record (c, L_SHADERS, i);
		memcpy (name, in, Q3_NAME);
		name[Q3_NAME] = 0;
		if (!Q3Shader_Find ((char *)scripts->text.data, name, s))
			Q3Shader_Plain (name, used[i] & 2, s);
		if (!used[i] || s->nodraw || (Int (in + 64) & SURF_NODRAW))
			continue;
		report->shaders++;
		if (s->undone[0] && !report->undone++)
			snprintf (report->firstundone, sizeof(report->firstundone), "%s: %s", s->name, s->undone);
		for (j=0 ; j<s->numstages ; j++)
			for (k=0 ; k<s->stages[j].numframes ; k++)
				LookFor (c, s->stages[j].frames[k]);
		if (s->farbox[0])
		{
			snprintf (name, sizeof(name), "%.60s_rt", s->farbox);
			LookFor (c, name);
		}
	}
	i = !scripts->text.failed;
	scene->fogs = calloc ((size_t)c->count[L_FOGS] + 1, sizeof(*scene->fogs));
	s = malloc (sizeof(*s));
	if (!scene->fogs || !s)
		i = 0;
	else
		scene->numfogs = c->count[L_FOGS];
	for (j=0 ; j<scene->numfogs && i ; j++)
	{
		in = Record (c, L_FOGS, j);
		memcpy (name, in, Q3_NAME);
		name[Q3_NAME] = 0;
		if (!Q3Shader_Find ((char *)scripts->text.data, name, s))
			memset (s, 0, sizeof(*s));
		PutFog (c, &scene->fogs[j], s, Int (in + 64), Int (in + 68));
	}
	free (s);
	free (scripts->text.data);
	free (scripts);
	free (used);
	return i ? 1 : Fail (c, "not enough memory");
}

/*
==============================================================================

ENTITIES

As in map_quake2.c, only what's listed here goes to Quake's code.

==============================================================================
*/

// Quake's nearest to each pickup, by what it does and the ammo it takes
static const struct {const char *name, *quake; int flags; float mins[3];} pickups[] = {
	{"weapon_shotgun", "weapon_supershotgun", 0, {-16, -16, 0}},		// everyone has the other
	{"weapon_machinegun", "weapon_nailgun", 0, {-16, -16, 0}},
	{"weapon_plasmagun", "weapon_supernailgun", 0, {-16, -16, 0}},
	{"weapon_grenadelauncher", "weapon_grenadelauncher", 0, {-16, -16, 0}},
	{"weapon_rocketlauncher", "weapon_rocketlauncher", 0, {-16, -16, 0}},
	{"weapon_lightning", "weapon_lightning", 0, {-16, -16, 0}},
	{"weapon_railgun", "weapon_lightning", 0, {-16, -16, 0}},
	{"weapon_bfg", "weapon_lightning", 0, {-16, -16, 0}},
	{"ammo_shells", "item_shells", 0, {0, 0, 0}},
	{"ammo_bullets", "item_spikes", 0, {0, 0, 0}},
	{"ammo_cells", "item_spikes", 0, {0, 0, 0}},						// the plasma gun's
	{"ammo_grenades", "item_rockets", 0, {0, 0, 0}},
	{"ammo_rockets", "item_rockets", 0, {0, 0, 0}},
	{"ammo_lightning", "item_cells", 0, {0, 0, 0}},
	{"ammo_slugs", "item_cells", 0, {0, 0, 0}},
	{"ammo_bfg", "item_cells", 0, {0, 0, 0}},
	{"item_health", "item_health", 0, {0, 0, 0}},						// 25
	{"item_health_large", "item_health", 0, {0, 0, 0}},					// 50
	{"item_health_mega", "item_health", 2, {0, 0, 0}},
	{"item_armor_combat", "item_armor2", 0, {-16, -16, 0}},
	{"item_armor_body", "item_armorInv", 0, {-16, -16, 0}},
	{"item_quad", "item_artifact_super_damage", 0, {-16, -16, -24}},
	{"item_enviro", "item_artifact_envirosuit", 0, {-16, -16, -24}},
	{"item_invis", "item_artifact_invisibility", 0, {-16, -16, -24}},
};
#define	NUM_PICKUPS		(sizeof(pickups) / sizeof(pickups[0]))
// what there's nothing like, for a player of Quake III's alone (gameplay.h)
static const char	*const others[] = {"item_health_small", "item_armor_shard", "item_haste", "item_regen", "item_flight",
	"holdable_teleporter", "holdable_medkit"};
#define	NUM_OTHERS		(sizeof(others) / sizeof(others[0]))
static const float	other[3] = {-16, -16, 0};
#define	ITEM_SUSPENDED	1

int Quake3_Launch (const float from[3], const float target[3], float gravity, float velocity[3])
{
	float	height = target[2] - from[2], time;
	int		i;

	if (!(height > 0) || !(gravity > 0))
		return 0;
	time = sqrtf (2 * height / gravity);
	for (i=0 ; i<2 ; i++)
		velocity[i] = (target[i] - from[i]) / time;
	velocity[2] = time * gravity;
	return isfinite (velocity[0]) && isfinite (velocity[1]) && isfinite (velocity[2]);
}

// Whether it's there when everyone fights everyone
static int Present (const entity_t *e)
{
	return !atoi (e->notfree) && !atoi (e->notq3a) && (!e->gametype[0] || strstr (e->gametype, "ffa"));
}

static int IsArrival (const entity_t *e)
{
	float	origin[3];

	return (!strcmp (e->classname, "misc_teleporter_dest") || !strcmp (e->classname, "target_position")
		|| !strcmp (e->classname, "info_notnull")) && e->targetname[0] && Vector (e->origin, origin);
}

// 0 for one that has no room
static int PutPickup (const convert_t *c, const entity_t *e, buf_t *out)
{
	float	origin[3];
	size_t	k;
	int		i, floats = e->flags & ITEM_SUSPENDED, quakes = 0;
	cquery_t	fall;
	ctrace_t	trace;

	for (k=0 ; k<NUM_PICKUPS && strcmp (e->classname, pickups[k].name) ; k++)
		;
	if (k == NUM_PICKUPS)
		for (k=0 ; k<NUM_OTHERS && strcmp (e->classname, others[k]) ; k++)
			;
	else
		quakes = 1;
	if ((!quakes && k == NUM_OTHERS) || !Vector (e->origin, origin))
		return 0;
	if (!FitPickup (c->out->world, quakes ? pickups[k].mins : other, origin, floats))
		return 0;
	if (!quakes && !floats)
	{	// QuakeC won't drop it to the floor
		memset (&fall, 0, sizeof(fall));
		fall.mask = Collide_Mask (COLLIDE_QUAKE3, CLIP_PROJECTILE);
		memcpy (fall.mins, other, sizeof(fall.mins));
		for (i=0 ; i<3 ; i++)
			fall.maxs[i] = fall.mins[i] + 32;
		memcpy (fall.start, origin, sizeof(fall.start));
		memcpy (fall.end, origin, sizeof(fall.end));
		fall.end[2] -= 256;
		Collide_TraceWorld (c->out->world, &fall, &trace);
		if (!trace.allsolid && !trace.startsolid)
			memcpy (origin, trace.endpos, sizeof(trace.endpos));
	}
	PutClass (out, quakes ? pickups[k].quake : "q3_pickup", quakes ? pickups[k].flags : 0);
	PutPair (out, "_q3", e->classname);		// what it is in Quake III's game
	PutVector (out, "origin", origin);
	if (floats)
		PutPair (out, "_floats", "1");		// what the engine's droptofloor leaves be
	PutPair (out, "target", e->target);
	PutText (out, "}\n");
	return 1;
}

// Quake looks along pitch and yaw, its pitch the other way up from what a direction says
static void PutToward (buf_t *b, const char *key, const float v[3])
{
	float	angles[3];

	angles[0] = -atan2f (v[2], sqrtf (v[0]*v[0] + v[1]*v[1])) * 180 / (float)M_PI;
	angles[1] = v[0] || v[1] ? atan2f (v[1], v[0]) * 180 / (float)M_PI : 0;
	angles[2] = 0;
	PutVector (b, key, angles);
}

/*
A pad: Quake III's throws whoever's on it so that they're at their highest at
its target, whatever way that is.  Quake's trigger_push gives a speed along a
way, ten times what it's told, so it's told that.  Both do so as long as
they're touching it.

The throw is worked out for the pad's middle: what they're off by at its edge
players put right in the air, for which see SV_FlightAccelerate.
*/
static int PutPad (convert_t *c, const entities_t *list, const entity_t *e, buf_t *out)
{
	const byte	*in = ModelRecord (&c->models, BrushModel (&c->models, e));
	float		from[3], target[3], v[3];
	int			i, to = Named (list, e->target);

	if (to < 0 || !Vector (list->e[to].origin, target))
		return 0;
	for (i=0 ; i<3 ; i++)
		from[i] = (Float (in + i*4) + Float (in + 12 + i*4)) / 2;
	if (!Quake3_Launch (from, target, Q3_GRAVITY, v))
		return 0;
	PutClass (out, "trigger_push", 0);
	PutPair (out, "model", e->model);
	PutNumber (out, "speed", sqrtf (v[0]*v[0] + v[1]*v[1] + v[2]*v[2]) / 10);
	PutToward (out, "angles", v);
	PutPair (out, "targetname", e->targetname);
	PutText (out, "}\n");
	c->out->report.pads++;
	return 1;
}

// whether what it works is one of the movers there are
static int Works (const convert_t *c, const entities_t *list, const entity_t *e)
{
	int		i;

	for (i=0 ; i<list->num && e->target[0] ; i++)
		if (!strcmp (list->e[i].targetname, e->target) && BrushModel (&c->models, &list->e[i])
			&& !strncmp (list->e[i].classname, "func_", 5))
			return 1;
	return 0;
}

static int PutTrigger (convert_t *c, const entities_t *list, const entity_t *e, buf_t *out)
{
	int		to;

	if (!BrushModel (&c->models, e))
		return 0;
	if (!strcmp (e->classname, "trigger_push"))
		return PutPad (c, list, e, out);
	if (!strcmp (e->classname, "trigger_teleport") && !(e->flags & 1))
	{	// 1 is for who's only watching
		to = Named (list, e->target);
		if (to < 0 || !IsArrival (&list->e[to]) || !Present (&list->e[to]))
			return 0;
		PutClass (out, "trigger_teleport", 0);
		PutPair (out, "target", e->target);
	}
	else if (!strcmp (e->classname, "trigger_hurt") && !(e->flags & 1))
	{	// each tenth of a second, where Quake's is each second
		PutClass (out, "trigger_hurt", 0);
		PutNumber (out, "dmg", Number (e->dmg, 5) * (e->flags & 16 ? 1 : 10));
	}
	else if (!strcmp (e->classname, "trigger_multiple") && Works (c, list, e))
	{
		PutClass (out, "trigger_multiple", 0);
		PutNumber (out, "wait", Number (e->wait, 0.5));
		PutPair (out, "target", e->target);
	}
	else
		return 0;
	PutPair (out, "model", e->model);
	PutText (out, "}\n");
	return 1;
}

static float PlatHeight (const convert_t *c, const entity_t *e)
{
	const byte	*in = ModelRecord (&c->models, BrushModel (&c->models, e));

	return Number (e->height, Float (in + 20) - Float (in + 8) + 2 - Number (e->lip, 8));	// its bounds are a unit wider all round than the file says
}

static int PutMover (const convert_t *c, const entity_t *e, buf_t *out)
{
	float	speed, origin[3];

	if (!strcmp (e->classname, "func_plat"))
	{
		speed = Number (e->speed, 200);
		if (speed <= 0 || PlatHeight (c, e) <= 0)
			return 0;
		PutClass (out, "func_plat", 0);
		PutNumber (out, "height", PlatHeight (c, e));
	}
	else if (!strcmp (e->classname, "func_door"))
	{
		speed = Number (e->speed, 400);
		if (speed <= 0 || e->linked < 0)
			return 0;
		PutClass (out, "func_door", (e->flags & 1) | (e->targetname[0] ? 4 : 0));		// 4 keeps it from its neighbors
		PutNumber (out, "wait", Number (e->wait, 2));
		PutNumber (out, "lip", Number (e->lip, 8));
		PutNumber (out, "sounds", 2);
	}
	else if (!strcmp (e->classname, "func_button"))
	{
		speed = Number (e->speed, 40);
		if (speed <= 0)
			return 0;
		PutClass (out, "func_button", 0);
		PutNumber (out, "wait", Number (e->wait, 1));
		PutNumber (out, "lip", Number (e->lip, 4));
	}
	else
		return 0;
	PutPair (out, "model", e->model);
	PutNumber (out, "speed", speed);
	if (Number (e->dmg, 0) > 0)
		PutNumber (out, "dmg", Number (e->dmg, 0));
	if (Number (e->health, 0) > 0 && strcmp (e->classname, "func_plat"))
		PutNumber (out, "health", Number (e->health, 0));
	if (Vector (e->origin, origin))
		PutVector (out, "origin", origin);
	if (!strcmp (e->classname, "func_plat"))
		PutPair (out, "targetname", e->targetname);
	else
		PutLinks (out, e);
	PutText (out, "}\n");
	return 1;
}

// A mover that Quake hasn't, solid and drawn where it starts.  func_static never did move.
static int PutStill (const convert_t *c, const entities_t *list, const entity_t *e, buf_t *out)
{
	float	origin[3];
	int		i;

	if (strncmp (e->classname, "func_", 5))
		return 0;
	Vector (e->origin, origin);
	if (!strcmp (e->classname, "func_plat") && !e->targetname[0])
		origin[2] -= PlatHeight (c, e);
	if (!strcmp (e->classname, "func_train"))
	{
		i = Named (list, e->target);
		if (i >= 0)
			Vector (list->e[i].origin, origin);
	}
	if (!isfinite (origin[2]))
		return 0;
	PutClass (out, "func_wall", 0);
	PutPair (out, "model", e->model);
	PutVector (out, "origin", origin);
	PutText (out, "}\n");
	return 1;
}

// What the compiler has already used: the light, the models that are surfaces now, places only it or the bots ask after
static int IsBuiltIn (const entity_t *e)
{
	static const char	*names[] = {"misc_model", "func_group", "info_null", "info_camp", "target_position", "_decal", NULL};
	int		i;

	for (i=0 ; names[i] ; i++)
		if (!strcmp (e->classname, names[i]))
			return 1;
	return !strcmp (e->classname, "light") || !strcmp (e->classname, "lightJunior");
}

static int PutPoint (const entities_t *list, const entity_t *e, buf_t *out)
{
	float	origin[3], target[3];
	int		i, to;

	if (!Vector (e->origin, origin))
		return IsBuiltIn (e);
	if (IsArrival (e))
		for (i=0 ; i<list->num ; i++)
			if (!strcmp (list->e[i].classname, "trigger_teleport") && Named (list, list->e[i].target) == (int)(e - list->e))
			{	// Quake puts who arrives 27 above it, Quake III 1
				origin[2] += 1 - 27;
				PutClass (out, "info_teleport_destination", 0);
				PutPair (out, "targetname", e->targetname);
				PutFacing (out, "angles", e);
				PutVector (out, "origin", origin);
				PutText (out, "}\n");
				return 1;
			}
	if (!strcmp (e->classname, "info_player_start") || !strcmp (e->classname, "info_player_deathmatch"))
	{
		PutClass (out, e->classname, 0);
		PutVector (out, "origin", origin);
		PutPair (out, "angle", e->angle);
	}
	else if (!strcmp (e->classname, "info_player_intermission"))
	{
		PutClass (out, "info_intermission", 0);
		PutVector (out, "origin", origin);
		to = Named (list, e->target);
		if (to >= 0 && Vector (list->e[to].origin, target))
		{
			for (i=0 ; i<3 ; i++)
				target[i] -= origin[i];
			PutToward (out, "mangle", target);
		}
		else
			PutFacing (out, "mangle", e);
	}
	else
		return IsBuiltIn (e);
	PutText (out, "}\n");
	return 1;
}

static int PutAll (convert_t *c, entities_t *list)
{
	buf_t			*out = &c->lumps[O_ENTITIES];
	mapclasses_t	*seen = &c->out->report.entities;
	entity_t		*e = list->e;
	mapuse_t		use;
	int				i, starts = 0, first = -1;
	float			origin[3];

	PutClass (out, "worldspawn", 0);
	PutPair (out, "message", e->message);
	PutText (out, "}\n");
	Count (seen, e->classname, MAPENT_USED);
	if (!Vector (e->gridsize, c->scene->gridstep) || !(c->scene->gridstep[0] >= 1 && c->scene->gridstep[1] >= 1 && c->scene->gridstep[2] >= 1))
		memcpy (c->scene->gridstep, (float[3]){64, 64, 128}, sizeof(c->scene->gridstep));

	LinkDoors (&c->models, list);
	for (i=1, e++ ; i<list->num ; i++, e++)
	{
		if (!Present (e))
			use = MAPENT_LEFT;
		else if (PutPoint (list, e, out) || PutPickup (c, e, out) || PutTrigger (c, list, e, out)
			|| (BrushModel (&c->models, e) && PutMover (c, e, out)))
			use = MAPENT_USED;
		else
			use = BrushModel (&c->models, e) && PutStill (c, list, e, out) ? MAPENT_STILL : MAPENT_LEFT;
		if (use == MAPENT_STILL && !strcmp (e->classname, "func_static"))
			use = MAPENT_USED;
		Count (seen, e->classname[0] ? e->classname : "(no name)", use);
		if (use != MAPENT_USED)
			continue;
		starts += !strcmp (e->classname, "info_player_start");
		if (first < 0 && !strcmp (e->classname, "info_player_deathmatch"))
			first = i;
	}
	if (!starts && first >= 0)
	{	// where Quake puts whoever's there alone: it ends the game without one
		e = &list->e[first];
		Vector (e->origin, origin);
		PutClass (out, "info_player_start", 0);
		PutVector (out, "origin", origin);
		PutPair (out, "angle", e->angle);
		PutText (out, "}\n");
		starts = 1;
	}
	if (!starts)
		return Fail (c, "nowhere for a player to start");
	Put (out, NULL, 1);
	return 1;
}

#define	PORTAL_NEAR		256			// an entity farther than this from a surface isn't about it

// which way an entity looks: -1 and -2 are up and down
static void Facing (const entity_t *e, float dir[3])
{
	float	angles[3], turn, tilt;

	if (!Vector (e->angles, angles))
	{
		angles[0] = angles[2] = 0;
		angles[1] = Number (e->angle, 0);
	}
	memset (dir, 0, 3 * sizeof(float));
	if (!angles[0] && !angles[2] && (angles[1] == -1 || angles[1] == -2))
	{
		dir[2] = angles[1] == -1 ? 1 : -1;
		return;
	}
	tilt = angles[0] * (float)M_PI / 180;
	turn = angles[1] * (float)M_PI / 180;
	dir[0] = cosf (tilt) * cosf (turn);
	dir[1] = cosf (tilt) * sinf (turn);
	dir[2] = -sinf (tilt);
}

// how far a point is from a surface's box
static float Away (const q3surface_t *s, const float p[3])
{
	float	d, all = 0;
	int		k;

	for (k=0 ; k<3 ; k++)
	{
		d = p[k] < s->mins[k] ? s->mins[k] - p[k] : p[k] > s->maxs[k] ? p[k] - s->maxs[k] : 0;
		all += d * d;
	}
	return sqrtf (all);
}

/*
What each surface that shows another place shows.  An entity by it says: with
no target it's a mirror, and one with none by it shows nothing, as in Quake
III.  That takes the first whose place is within 64 of the surface's plane,
here the nearest to the surface itself.
*/
static int PutPortals (convert_t *c)
{
	entities_t		list = {0};
	const char		*why = ReadEntities ((const char *)c->lump[L_ENTITIES], c->count[L_ENTITIES], &list);
	const q3scene_t	*scene = c->scene;
	const q3surface_t	*s;
	const q3stage_t	*g;
	const q3shader_t	*shader;
	const entity_t	*e, *camera;
	const q3vert_t	*v;
	q3portal_t		p;
	float			at[3], best, away, length, plane;
	int				i, j, k, found, to;

	for (i=0, s=scene->surfaces ; i<scene->numsurfaces && !why ; i++, s++)
	{
		shader = &scene->shaders[s->shader];
		if (!shader->portal || !s->numindexes)
			continue;
		memset (&p, 0, sizeof(p));
		p.surface = i;
		v = (const q3vert_t *)c->verts.data + s->firstvert;
		memcpy (p.normal, v->normal, sizeof(p.normal));
		Normalize (p.normal);
		plane = v->xyz[0]*p.normal[0] + v->xyz[1]*p.normal[1] + v->xyz[2]*p.normal[2];
		for (j=0, found=-1, best=PORTAL_NEAR ; j<list.num ; j++)
			if (!strcmp (list.e[j].classname, "misc_portal_surface") && Vector (list.e[j].origin, at) && (away = Away (s, at)) <= best
				&& fabsf (at[0]*p.normal[0] + at[1]*p.normal[1] + at[2]*p.normal[2] - plane) <= 64)
			{
				best = away;
				found = j;
				memcpy (p.origin, at, sizeof(at));
			}
		if (found < 0)
			continue;
		e = &list.e[found];
		length = plane - p.origin[0]*p.normal[0] - p.origin[1]*p.normal[1] - p.origin[2]*p.normal[2];
		for (k=0 ; k<3 ; k++)
			p.origin[k] += p.normal[k] * length;
		p.mirror = !e->target[0];
		if (p.mirror)
			memcpy (p.camera, p.origin, sizeof(p.camera));
		else
		{
			to = Named (&list, e->target);
			if (to < 0 || !Vector (list.e[to].origin, p.camera))
				continue;
			camera = &list.e[to];
			to = camera->target[0] ? Named (&list, camera->target) : -1;
			if (to >= 0 && Vector (list.e[to].origin, at))
				for (k=0 ; k<3 ; k++)
					p.dir[k] = at[k] - p.camera[k];
			for (k=0, length=0 ; k<3 ; k++)
				length += p.dir[k] * p.dir[k];
			if (length > 0)
				for (k=0 ; k<3 ; k++)
					p.dir[k] /= sqrtf (length);
			else
				Facing (camera, p.dir);
			p.roll = Number (camera->roll, 0);
			p.turns = camera->flags & 1 ? 25 / 360.0f : camera->flags & 2 ? 75 / 360.0f : 0;
			p.sways = !(camera->flags & 4);
			p.range = Q3_PORTALRANGE;
			for (j=0, g=shader->stages ; j<shader->numstages ; j++, g++)
				if (g->alphagen == Q3A_PORTAL)
					p.range = g->alpha;
		}
		Put (&c->portals, &p, sizeof(p));
	}
	free (list.e);
	free (list.text);
	return c->portals.failed ? Fail (c, "not enough memory") : 1;
}

static int PutEntities (convert_t *c)
{
	entities_t	list = {0};
	const char	*why = ReadEntities ((const char *)c->lump[L_ENTITIES], c->count[L_ENTITIES], &list);
	int			ok = why ? Fail (c, why) : PutAll (c, &list);

	free (list.e);
	free (list.text);
	return ok;
}

/*
==============================================================================

THE WHOLE MAP

==============================================================================
*/

static int ReadLumps (convert_t *c, const byte *data, size_t size)
{
	unsigned	offset, length;
	int			i, clusters, row;

	if (size < 8 + NUM_LUMPS*8 || memcmp (data, "IBSP", 4) || Int (data + 4) != 46)
		return Fail (c, "not a Quake III map");
	for (i=0 ; i<NUM_LUMPS ; i++)
	{
		offset = Int (data + 8 + i*8);
		length = Int (data + 12 + i*8);
		if (offset > size || length > size - offset || length > 0x7fffffff || length % records[i])
			return Fail (c, "a section is cut short");
		c->lump[i] = data + offset;
		c->count[i] = length / records[i];
	}
	if (!c->count[L_SURFACES] || !c->count[L_VERTS] || !c->count[L_MODELS] || !c->count[L_NODES])
		return Fail (c, "the map has no geometry");
	if (c->count[L_VISIBILITY])
	{
		clusters = c->count[L_VISIBILITY] >= 8 ? Int (c->lump[L_VISIBILITY]) : -1;
		row = clusters >= 0 ? Int (c->lump[L_VISIBILITY] + 4) : 0;
		if (clusters < 0 || row < (clusters + 7) / 8 || (clusters && row > (c->count[L_VISIBILITY] - 8) / clusters))
			return Fail (c, "broken visibility");
		c->out->report.clusters = clusters;
	}
	c->models.data = c->lump[L_MODELS];
	c->models.size = records[L_MODELS];
	c->models.count = c->count[L_MODELS];
	c->out->report.models = c->count[L_MODELS];
	c->out->report.fogs = c->count[L_FOGS];
	return 1;
}

static int PutScene (convert_t *c)
{
	q3scene_t	*scene = c->scene;
	int			i;

	scene->surfaces = calloc ((size_t)c->count[L_SURFACES] + 1, sizeof(*scene->surfaces));
	scene->models = calloc ((size_t)c->models.count, sizeof(*scene->models));
	if (!scene->surfaces || !scene->models)
		return Fail (c, "not enough memory");
	scene->numsurfaces = c->count[L_SURFACES];
	scene->nummodels = c->models.count;
	for (i=0 ; i<c->count[L_SURFACES] ; i++)
		if (!PutSurface (c, i))
			return 0;
	return 1;
}

static int Finish (convert_t *c)
{
	q3scene_t	*scene = c->scene;

	scene->verts = (q3vert_t *)c->verts.data;
	scene->numverts = c->out->report.vertexes = (int)(c->verts.size / sizeof(q3vert_t));
	scene->indexes = (unsigned *)c->indexes.data;
	scene->numindexes = (int)(c->indexes.size / 4);
	c->out->report.triangles = scene->numindexes / 3;
	scene->leafsurfaces = (int *)c->leafsurfaces.data;
	scene->numleafsurfaces = (int)(c->leafsurfaces.size / sizeof(int));
	scene->lamps = (maplamp_t *)c->lamps.data;
	scene->numlamps = (int)(c->lamps.size / sizeof(maplamp_t));
	scene->flares = (q3flare_t *)c->flares.data;
	scene->numflares = c->flares.data ? (int)(c->flares.size / sizeof(q3flare_t)) : 0;
	scene->portals = (q3portal_t *)c->portals.data;
	scene->numportals = c->portals.data ? (int)(c->portals.size / sizeof(q3portal_t)) : 0;
	c->verts.data = c->indexes.data = c->leafsurfaces.data = c->lamps.data = c->flares.data = c->portals.data = NULL;
	if (c->leafsurfaces.failed || !PutFile (c->lumps, &c->out->bsp, &c->out->bsplen))
		return Fail (c, "not enough memory");
	return 1;
}

int Quake3_Convert (const void *data, size_t size, const q3files_t *files, q3map_t *out, char *error, size_t errorsize)
{
	convert_t	c;
	int			i, ok;

	memset (&c, 0, sizeof(c));
	memset (out, 0, sizeof(*out));
	c.files = files;
	c.out = out;
	c.error = error;
	c.errorsize = errorsize;
	error[0] = 0;
	c.scene = out->scene = calloc (1, sizeof(*out->scene));

	ok = c.scene ? ReadLumps (&c, data, size) : Fail (&c, "not enough memory");
	if (ok)
	{	// its checks of the planes, the tree, the brushes and the leafs stand for these too
		out->world = Collide_FromMap (data, size, error, errorsize);
		ok = out->world != NULL;
	}
	ok = ok && PutEntities (&c) && (!files || (FindShaders (&c) && PutScene (&c) && PutLiquids (&c) && PutLight (&c) && PutLamps (&c) && PutPortals (&c))) && PutLeafs (&c);
	if (ok)
	{
		out->report.leafs = c.numleafs;
		PutTree (&c);
		ok = PutFaces (&c);
		PutModels (&c);
		ok = ok && PutVisibility (&c) && Finish (&c);
	}

	if (!files)
	{
		Quake3_FreeScene (out->scene);
		out->scene = NULL;
	}
	for (i=0 ; i<NUM_OUTPUT ; i++)
		free (c.lumps[i].data);
	free (c.verts.data);
	free (c.indexes.data);
	free (c.leafsurfaces.data);
	free (c.lamps.data);
	free (c.flares.data);
	free (c.portals.data);
	free (c.newleaf);
	free (c.leafcluster);
	return ok;
}

char *Quake3_Entities (const q3map_t *map)
{
	return CopyEntities (map->bsp);
}

void Quake3_FreeScene (q3scene_t *scene)
{
	if (!scene)
		return;
	free (scene->verts);
	free (scene->indexes);
	free (scene->surfaces);
	free (scene->models);
	free (scene->leafs);
	free (scene->leafsurfaces);
	free (scene->shaders);
	free (scene->lightmaps);
	free (scene->grid);
	free (scene->lamps);
	free (scene->fogs);
	free (scene->flares);
	free (scene->portals);
	if (scene->liquids)
		free (scene->liquids[0].planes);
	free (scene->liquids);
	free (scene);
}

void Quake3_Free (q3map_t *map)
{
	free (map->bsp);
	Collide_Release (map->world);
	Quake3_FreeScene (map->scene);
	memset (map, 0, sizeof(*map));
}
