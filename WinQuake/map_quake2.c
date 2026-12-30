/*
Copyright (C) 1997-2001 Id Software, Inc.
Copyright (C) 2026 the upQuake developers
Modified by the upQuake developers on 2026-12-29.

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
// map_quake2.c -- a Quake II map as one of Quake's, and what's in it

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "map_quake2.h"
#include "map_convert.h"

// Quake II's lumps, in its order
enum {L_ENTITIES, L_PLANES, L_VERTEXES, L_VISIBILITY, L_NODES, L_TEXINFO, L_FACES, L_LIGHTING, L_LEAFS,
	L_LEAFFACES, L_LEAFBRUSHES, L_EDGES, L_SURFEDGES, L_MODELS, L_BRUSHES, L_BRUSHSIDES, L_POP, L_AREAS,
	L_AREAPORTALS, NUM_LUMPS};
static const int records[NUM_LUMPS] = {1, 20, 12, 1, 28, 76, 20, 1, 28, 2, 2, 4, 4, 48, 12, 4, 1, 8, 8};

#define	SURF_LIGHT		1
#define	SURF_SKY		4
#define	SURF_WARP		8
#define	SURF_TRANS33	16
#define	SURF_TRANS66	32
#define	SURF_FLOWING	64
#define	SURF_NODRAW		128
#define	SURF_HINT		256
#define	SURF_SKIP		512

#define	C_LAVA			8
#define	C_SLIME			16
#define	C_WATER			32

#define	Q2_SOLID		1
#define	Q2_WINDOW		2

#define	Q1_SOLID		-2
#define	Q1_SKY			-6
#define	TEX_SPECIAL		1

#define	MAX_FACE_EDGES	60			// what the engine's cutting up of liquids takes
#define	MAX_EXTENT		496			// one sample short of its widest lightmap
#define	MAX_LEAFS		65535
#define	MAX_TEXTURE		1024
#define	SKY_WIDTH		256			// Quake's two layers of cloud, which the skybox stands in for
#define	SKY_HEIGHT		128

typedef struct
{
	char	path[33];			// "" for the sky
	int		kind;				// KIND_
	int		next;				// texinfo its animation goes on with, or 0
	int		liquid[4];			// faces against each liquid, and none
} texture_t;

enum {KIND_WALL, KIND_LIQUID, KIND_SKY};

typedef struct
{
	const byte	*lump[NUM_LUMPS];
	int			count[NUM_LUMPS];
	q2load_t	load;
	void		*context;
	q2map_t		*out;
	models_t	models;
	texture_t	*textures;
	int			*texof;			// each texinfo's
	int			*newface;		// each face's number once those not drawn are gone, and the total last
	int			*newleaf;		// each leaf's: 0 for solid ones, as Quake has it, but not glass
	byte		*skyleaf;
	int			*leafcluster;	// by its new number, from 1
	int			numleafs, visleafs;
	int			*visofs;		// each cluster's row
	buf_t		lumps[NUM_OUTPUT];
	buf_t		rgb;
	buf_t		lamps;
	char		*error;
	size_t		errorsize;
} convert_t;

/*
==============================================================================

BYTES

==============================================================================
*/

static int Fail (convert_t *c, const char *why)
{
	snprintf (c->error, c->errorsize, "%s", why);
	return 0;
}

static const byte *Record (const convert_t *c, int lump, int i)
{
	return c->lump[lump] + (size_t)i * records[lump];
}

/*
==============================================================================

GEOMETRY

==============================================================================
*/

typedef struct
{
	const byte	*plane, *texinfo;
	int			back, firstedge, numedges, texnum, flags, lightofs;
	const byte	*styles;
} face_t;

static void GetFace (const convert_t *c, int i, face_t *f)
{
	const byte	*in = Record (c, L_FACES, i);

	f->plane = Record (c, L_PLANES, UShort (in));
	f->back = Short (in + 2) != 0;
	f->firstedge = Int (in + 4);
	f->numedges = Short (in + 8);
	f->texnum = Short (in + 10);
	f->texinfo = Record (c, L_TEXINFO, f->texnum);
	f->flags = Int (f->texinfo + 32);
	f->styles = in + 12;
	f->lightofs = Int (in + 16);
}

static void FacePoint (const convert_t *c, const face_t *f, int i, float out[3])
{
	int			edge = Int (Record (c, L_SURFEDGES, f->firstedge + i)), j;
	const byte	*v = Record (c, L_VERTEXES, UShort (Record (c, L_EDGES, abs (edge)) + (edge < 0 ? 2 : 0)));

	for (j=0 ; j<3 ; j++)
		out[j] = Float (v + j*4);
}

// Sky has Quake II's "don't draw" too: its box is drawn instead
static int Hidden (int flags)
{
	return !(flags & SURF_SKY) && (flags & (SURF_NODRAW|SURF_HINT|SURF_SKIP));
}

static int CheckGeometry (convert_t *c)
{
	const byte	*in;
	int			i, j, k, n, flags;

	for (i=0 ; i<c->count[L_VERTEXES]*3 ; i++)
		if (!(fabsf (Float (c->lump[L_VERTEXES] + i*4)) < 1e6f))
			return Fail (c, "a broken point");
	for (i=0 ; i<c->count[L_EDGES]*2 ; i++)
		if (UShort (c->lump[L_EDGES] + i*2) >= c->count[L_VERTEXES])
			return Fail (c, "a broken edge");
	for (i=0 ; i<c->count[L_SURFEDGES] ; i++)
	{
		n = Int (Record (c, L_SURFEDGES, i));
		if (n <= -c->count[L_EDGES] || n >= c->count[L_EDGES])
			return Fail (c, "a broken edge");
	}
	for (i=0 ; i<c->count[L_TEXINFO] ; i++)
	{
		in = Record (c, L_TEXINFO, i);
		for (j=0 ; j<8 ; j++)
			if (!(fabsf (Float (in + j*4)) < 1e6f))
				return Fail (c, "a broken texture placing");
		if (Int (in + 72) >= c->count[L_TEXINFO])
			return Fail (c, "a broken animation");
	}

	c->newface = malloc (((size_t)c->count[L_FACES] + 1) * sizeof(int));
	if (!c->newface)
		return Fail (c, "not enough memory");
	for (i=n=0 ; i<c->count[L_FACES] ; i++)
	{
		in = Record (c, L_FACES, i);
		c->newface[i] = n;
		if (UShort (in) >= c->count[L_PLANES] || Short (in + 10) < 0 || Short (in + 10) >= c->count[L_TEXINFO]
			|| !Within (Int (in + 4), Short (in + 8), c->count[L_SURFEDGES])
			|| Short (in + 8) < 3 || Short (in + 8) > MAX_FACE_EDGES)
			return Fail (c, "a broken face");
		flags = Int (Record (c, L_TEXINFO, Short (in + 10)) + 32);
		if (Hidden (flags))
		{
			c->out->report.hidden++;
			continue;
		}
		n++;
		c->out->report.faces++;
		if (flags & SURF_SKY)
			c->out->report.sky++;
		else if (flags & SURF_WARP)
			c->out->report.liquid++;
		else if (flags & (SURF_TRANS33|SURF_TRANS66))
			c->out->report.glass++;
		else
			c->out->report.lit++;
		if (flags & SURF_FLOWING)
			c->out->report.flowing++;
		if (!(flags & (SURF_SKY|SURF_WARP)))
			for (j=0 ; j<4 && in[12+j] != 255 ; j++)
				if (in[12+j] >= 32 && in[12+j] < 63)
				{
					c->out->report.switched++;
					break;
				}
	}
	c->newface[i] = n;

	for (i=0 ; i<c->count[L_LEAFFACES] ; i++)
		if (UShort (Record (c, L_LEAFFACES, i)) >= c->count[L_FACES])
			return Fail (c, "a leaf with a broken face");
	for (i=0 ; i<c->count[L_LEAFS] ; i++)
	{
		in = Record (c, L_LEAFS, i);
		if (!Within (UShort (in + 20), UShort (in + 22), c->count[L_LEAFFACES]))
			return Fail (c, "a broken leaf");
	}
	for (i=0 ; i<c->count[L_NODES] ; i++)
		if (!Within (UShort (Record (c, L_NODES, i) + 24), UShort (Record (c, L_NODES, i) + 26), c->count[L_FACES]))
			return Fail (c, "a broken node");
	for (i=0 ; i<c->count[L_MODELS] ; i++)
	{
		in = Record (c, L_MODELS, i);
		k = Int (in + 36);
		if (k < -c->count[L_LEAFS] || k >= c->count[L_NODES] || (k < 0 && !i) || !Within (Int (in + 40), Int (in + 44), c->count[L_FACES]))
			return Fail (c, "a broken model");
	}
	return 1;
}

static int LeafAt (const convert_t *c, int node, const float p[3])
{
	const byte	*in, *plane;
	float		d;

	while (node >= 0)
	{
		in = Record (c, L_NODES, node);
		plane = Record (c, L_PLANES, Int (in));
		d = p[0]*Float (plane) + p[1]*Float (plane + 4) + p[2]*Float (plane + 8) - Float (plane + 12);
		node = Int (in + (d >= 0 ? 4 : 8));
	}
	return -1 - node;
}

static int LeafContents (const convert_t *c, int leaf)
{
	return Collide_QuakeContents (COLLIDE_QUAKE2, Int (Record (c, L_LEAFS, leaf)));
}

/*
Points on a face: its middle, then most of the way out to each corner.  Pushed
off it that far, to its front.
*/
static void FaceSample (const convert_t *c, const face_t *f, int i, float push, float out[3])
{
	float	middle[3] = {0, 0, 0}, p[3];
	int		j, k;

	for (j=0 ; j<f->numedges ; j++)
	{
		FacePoint (c, f, j, p);
		for (k=0 ; k<3 ; k++)
			middle[k] += p[k] / f->numedges;
	}
	if (i)
		FacePoint (c, f, i - 1, p);
	for (k=0 ; k<3 ; k++)
		out[k] = middle[k] + (i ? (p[k] - middle[k]) * 0.75f : 0) + Float (f->plane + k*4) * (f->back ? -push : push);
}

/*
What each liquid texture is of, and which solid leafs are sky.  Quake keeps
sky as a kind of space, that light and what's thrown go into; Quake II marks
only the faces.  So the space just behind them, unless there's more wall on it.
*/
static int LookAround (convert_t *c)
{
	float	*share, p[3];
	face_t	f;
	int		i, j, k, m, leaf, contents, root;

	c->skyleaf = calloc ((size_t)c->count[L_LEAFS] + 1, 1);
	share = calloc ((size_t)c->count[L_LEAFS] + 1, sizeof(*share));
	if (!c->skyleaf || !share)
	{
		free (share);
		return Fail (c, "not enough memory");
	}
	for (m=0 ; m<c->count[L_MODELS] ; m++)
	{
		root = Int (Record (c, L_MODELS, m) + 36);
		for (i=Int (Record (c, L_MODELS, m) + 40), j=i+Int (Record (c, L_MODELS, m) + 44) ; i<j ; i++)
		{
			GetFace (c, i, &f);
			if (Hidden (f.flags))
				continue;
			if ((f.flags & (SURF_WARP|SURF_SKY)) == SURF_WARP)
			{
				contents = 0;
				for (k=-1 ; k<=1 ; k+=2)
				{
					FaceSample (c, &f, 0, k*2, p);
					contents |= Int (Record (c, L_LEAFS, LeafAt (c, root, p)));
				}
				k = contents & C_LAVA ? 0 : contents & C_SLIME ? 1 : contents & C_WATER ? 2 : 3;
				c->textures[c->texof[f.texnum]].liquid[k]++;
				continue;
			}
			if (m)
				continue;
			for (k=0 ; k<=f.numedges ; k++)
			{
				float	a[3], b[3], n[3], area = 0;
				int		e;

				FaceSample (c, &f, 0, 0, p);
				for (e=0 ; e<f.numedges ; e++)
				{
					FacePoint (c, &f, e, a);
					FacePoint (c, &f, (e + 1) % f.numedges, b);
					n[0] = (a[1]-p[1])*(b[2]-p[2]) - (a[2]-p[2])*(b[1]-p[1]);
					n[1] = (a[2]-p[2])*(b[0]-p[0]) - (a[0]-p[0])*(b[2]-p[2]);
					n[2] = (a[0]-p[0])*(b[1]-p[1]) - (a[1]-p[1])*(b[0]-p[0]);
					area += sqrtf (n[0]*n[0] + n[1]*n[1] + n[2]*n[2]);
				}
				FaceSample (c, &f, k, -1, p);
				leaf = LeafAt (c, root, p);
				if (LeafContents (c, leaf) == Q1_SOLID)
					share[leaf] += (f.flags & SURF_SKY ? area : -area) / (f.numedges + 1);
			}
		}
	}
	for (i=1 ; i<c->count[L_LEAFS] ; i++)
		c->skyleaf[i] = share[i] > 0;
	free (share);
	return 1;
}

// solid, but light goes through it: a leaf of its own, so it can be told from a wall
static int Glass (const convert_t *c, int leaf)
{
	return (Int (Record (c, L_LEAFS, leaf)) & (Q2_SOLID | Q2_WINDOW)) == Q2_WINDOW;
}

static void NumberLeafs (convert_t *c, int node)
{
	int		leaf;

	if (node >= 0)
	{
		NumberLeafs (c, Int (Record (c, L_NODES, node) + 4));
		NumberLeafs (c, Int (Record (c, L_NODES, node) + 8));
		return;
	}
	leaf = -1 - node;
	if (c->newleaf[leaf] || (LeafContents (c, leaf) == Q1_SOLID && !c->skyleaf[leaf] && !Glass (c, leaf)))
		return;
	c->newleaf[leaf] = ++c->numleafs;
	c->leafcluster[c->numleafs] = Short (Record (c, L_LEAFS, leaf) + 4);
}

/*
Quake's models start at a node.  One of Quake II's can be a single leaf: it's
given a node with that leaf on both sides, after the map's own.  This is
where model's is, or its own start.
*/
static int ModelNode (const convert_t *c, int model)
{
	int		i, extra = c->count[L_NODES], root = Int (Record (c, L_MODELS, model) + 36);

	if (root >= 0)
		return root;
	for (i=0 ; i<model ; i++)
		extra += Int (Record (c, L_MODELS, i) + 36) < 0;
	return extra;
}

static int PutTree (convert_t *c)
{
	buf_t		*leafs = &c->lumps[O_LEAFS], *marks = &c->lumps[O_MARKSURFACES], *nodes = &c->lumps[O_NODES];
	const byte	*in;
	int			i, j, k, first, num, face, *old, cluster, clusters = c->out->report.clusters;

	// the world's first, as what it can see is listed by number
	c->newleaf = calloc ((size_t)c->count[L_LEAFS] + 1, sizeof(int));
	c->leafcluster = calloc ((size_t)c->count[L_LEAFS] + 1, sizeof(int));
	old = calloc ((size_t)c->count[L_LEAFS] + 1, sizeof(int));
	if (!c->newleaf || !c->leafcluster || !old)
	{
		free (old);
		return Fail (c, "not enough memory");
	}
	for (i=0 ; i<c->count[L_MODELS] ; i++)
	{
		NumberLeafs (c, Int (Record (c, L_MODELS, i) + 36));
		if (!i)
			c->visleafs = c->numleafs;
	}
	if (c->numleafs >= MAX_LEAFS)
	{
		free (old);
		return Fail (c, "too many leafs");
	}
	for (i=0 ; i<c->count[L_LEAFS] ; i++)
		if (c->newleaf[i])
			old[c->newleaf[i]] = i;

	PutInt (leafs, Q1_SOLID);
	PutInt (leafs, -1);
	Put (leafs, NULL, 24 + 8 + 4);
	c->visofs = malloc (((size_t)clusters + 1) * sizeof(int));
	if (!c->visofs)
	{
		free (old);
		return Fail (c, "not enough memory");
	}
	for (i=0 ; i<clusters ; i++)
		c->visofs[i] = -1;			// filled in by PutVisibility
	for (i=1 ; i<=c->numleafs ; i++)
	{
		in = Record (c, L_LEAFS, old[i]);
		cluster = c->leafcluster[i];
		if (cluster >= clusters)
			cluster = c->leafcluster[i] = -1;
		PutInt (leafs, c->skyleaf[old[i]] ? Q1_SKY : LeafContents (c, old[i]));
		PutInt (leafs, -1);
		for (j=0 ; j<6 ; j++)
			PutFloat (leafs, Short (in + 8 + j*2));
		PutInt (leafs, (int)(marks->size / 4));
		first = UShort (in + 20);
		num = UShort (in + 22);
		for (j=k=0 ; j<num ; j++)
		{
			face = UShort (Record (c, L_LEAFFACES, first + j));
			if (c->newface[face] == c->newface[face+1])
				continue;		// not drawn
			PutInt (marks, c->newface[face]);
			k++;
		}
		PutInt (leafs, k);
		PutInt (leafs, 0);			// no sounds of its own
	}
	free (old);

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
			PutFloat (nodes, Short (in + 12 + j*2));
		first = UShort (in + 24);
		num = UShort (in + 26);
		PutInt (nodes, c->newface[first]);
		PutInt (nodes, c->newface[first+num] - c->newface[first]);
	}
	for (i=0 ; i<c->count[L_MODELS] ; i++)
	{
		in = Record (c, L_MODELS, i);
		k = Int (in + 36);
		if (k >= 0)
			continue;
		PutInt (nodes, 0);
		PutInt (nodes, -1 - c->newleaf[-1 - k]);
		PutInt (nodes, -1 - c->newleaf[-1 - k]);
		Put (nodes, in, 24);
		PutInt (nodes, 0);
		PutInt (nodes, 0);
	}
	return 1;
}

/*
Quake II's visibility is between clusters of leafs, Quake's between leafs: a
row for each cluster, that its leafs share.
*/
static int PutVisibility (convert_t *c)
{
	const byte	*vis = c->lump[L_VISIBILITY], *in, *end = vis + c->count[L_VISIBILITY];
	buf_t		*out = &c->lumps[O_VISIBILITY];
	int			clusters = c->out->report.clusters;
	int			i, j, k, n, offset, inrow = (clusters + 7) / 8, outrow = (c->visleafs + 7) / 8;
	byte		*sees, *row, *at, pair[2] = {0, 0};

	if (!clusters)
		return 1;
	sees = malloc (inrow);
	row = malloc (outrow + 1);
	if (!sees || !row)
	{
		free (sees);
		free (row);
		return Fail (c, "not enough memory");
	}
	for (i=0 ; i<clusters ; i++)
	{
		offset = Int (vis + 4 + i*8);
		if (offset < 0 || offset >= c->count[L_VISIBILITY])
			break;
		for (in=vis+offset, n=0 ; n<inrow && in<end ; in++)
		{
			if (*in)
			{
				sees[n++] = *in;
				continue;
			}
			if (++in == end || !*in)
				break;
			for (k=*in ; k && n<inrow ; k--)
				sees[n++] = 0;
		}
		if (n < inrow)
			break;

		memset (row, 0, outrow);
		for (j=1 ; j<=c->visleafs ; j++)
		{
			k = c->leafcluster[j];
			if (k >= 0 && (sees[k>>3] & (1<<(k&7))))
				row[(j-1)>>3] |= 1<<((j-1)&7);
		}
		c->visofs[i] = (int)out->size;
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
	free (sees);
	free (row);
	if (i < clusters)
		return Fail (c, "broken visibility");

	for (i=1 ; i<=c->numleafs && !c->lumps[O_LEAFS].failed ; i++)
	{
		k = c->leafcluster[i];
		if (k < 0 || i > c->visleafs)
			continue;
		at = c->lumps[O_LEAFS].data + i*44 + 4;
		for (j=0 ; j<4 ; j++)
			at[j] = (c->visofs[k] >> (j*8)) & 255;
	}
	return 1;
}

/*
==============================================================================

FACES, LIGHT AND TEXTURES

==============================================================================
*/

// How many samples a face's light has, as the light compiler and the engine count them; 0 if it's too big
static int LightSize (const convert_t *c, const face_t *f)
{
	float	p[3], val, mins[2] = {999999, 999999}, maxs[2] = {-999999, -999999};
	int		i, j, extent, size = 1;

	for (i=0 ; i<f->numedges ; i++)
	{
		FacePoint (c, f, i, p);
		for (j=0 ; j<2 ; j++)
		{
			val = p[0]*Float (f->texinfo + j*16) + p[1]*Float (f->texinfo + j*16 + 4)
				+ p[2]*Float (f->texinfo + j*16 + 8) + Float (f->texinfo + j*16 + 12);
			if (val < mins[j])
				mins[j] = val;
			if (val > maxs[j])
				maxs[j] = val;
		}
	}
	for (j=0 ; j<2 ; j++)
	{
		if (!(maxs[j] - mins[j] < MAX_EXTENT))
			return 0;
		extent = (int)ceilf (maxs[j]/16) - (int)floorf (mins[j]/16);
		if (extent * 16 > MAX_EXTENT)
			return 0;
		size *= extent + 1;
	}
	return size;
}

static int PutFaces (convert_t *c)
{
	buf_t		*out = &c->lumps[O_FACES], *light = &c->lumps[O_LIGHTING];
	const byte	*in;
	byte		styles[4], grey;
	face_t		f;
	int			i, j, size, numstyles, offset, white = -1;

	for (i=0 ; i<c->count[L_FACES] ; i++)
	{
		GetFace (c, i, &f);
		if (Hidden (f.flags))
			continue;
		memset (styles, 255, 4);
		offset = -1;
		if (!(f.flags & (SURF_SKY|SURF_WARP)))
		{
			size = LightSize (c, &f);
			if (!size)
				return Fail (c, "a face too big to light");
			for (numstyles=0 ; numstyles<4 && f.styles[numstyles] != 255 ; numstyles++)
				styles[numstyles] = f.styles[numstyles];
			if (f.lightofs >= 0 && numstyles && !Within (f.lightofs, size * numstyles * 3, c->count[L_LIGHTING]))
				return Fail (c, "broken light");
			if (f.lightofs < 0)
			{	// Quake II shows one with no light at its full brightness
				if (white < 0)
				{
					white = (int)light->size;
					for (j=0 ; j<(MAX_EXTENT/16+1)*(MAX_EXTENT/16+1) ; j++)
					{
						Put (light, "\377", 1);
						Put (&c->rgb, "\377\377\377", 3);
					}
				}
				offset = white;
				memset (styles, 255, 4);
				styles[0] = 0;
			}
			else if (numstyles)
			{
				offset = (int)light->size;
				in = c->lump[L_LIGHTING] + f.lightofs;
				Put (&c->rgb, in, (size_t)size * numstyles * 3);
				for (j=0 ; j<size*numstyles ; j++, in+=3)
				{
					grey = (in[0]*77 + in[1]*151 + in[2]*28) >> 8;
					Put (light, &grey, 1);
				}
			}
		}
		PutInt (out, (int)((f.plane - c->lump[L_PLANES]) / records[L_PLANES]));
		PutInt (out, f.back);
		PutInt (out, f.firstedge);
		PutInt (out, f.numedges);
		PutInt (out, f.texnum);
		Put (out, styles, 4);
		PutInt (out, offset);
	}
	return 1;
}

// Each texture once, though it may be both a wall and a liquid
static int FindTextures (convert_t *c)
{
	const byte	*in;
	char		path[33];
	int			i, j, k, kind, flags;

	c->textures = calloc ((size_t)c->count[L_TEXINFO] + 1, sizeof(*c->textures));
	c->texof = calloc ((size_t)c->count[L_TEXINFO] + 1, sizeof(int));
	if (!c->textures || !c->texof)
		return Fail (c, "not enough memory");
	for (i=0 ; i<c->count[L_TEXINFO] ; i++)
	{
		in = Record (c, L_TEXINFO, i);
		flags = Int (in + 32);
		kind = flags & SURF_SKY ? KIND_SKY : flags & SURF_WARP ? KIND_LIQUID : KIND_WALL;
		memset (path, 0, sizeof(path));
		if (kind != KIND_SKY)
			memcpy (path, in + 40, 32);
		for (k=0 ; path[k] ; k++)
			path[k] = tolower ((byte)path[k]);
		for (j=0 ; j<c->out->numtextures ; j++)
			if (c->textures[j].kind == kind && !strcmp (c->textures[j].path, path))
				break;
		if (j == c->out->numtextures)
		{
			strcpy (c->textures[j].path, path);
			c->textures[j].kind = kind;
			c->textures[j].next = kind == KIND_SKY ? 0 : Int (in + 72);
			c->out->numtextures++;
		}
		c->texof[i] = j;
	}
	return 1;
}

/*
The name goes by what Quake's say: '*' first for a liquid, with its kind, and
"sky".  A wall's own mustn't seem to be one of those, a fence or an animation.
*/
static void TextureName (const texture_t *t, char out[16])
{
	static const char	*liquids[4] = {"*lava_", "*slime_", "*water_", "*tele_"};
	const char	*base = strrchr (t->path, '/'), *prefix = "";
	char		name[48];
	int			i, most = 2;

	base = base ? base + 1 : t->path;
	if (t->kind == KIND_SKY)
		base = "sky";
	else if (t->kind == KIND_LIQUID)
	{
		for (i=0 ; i<4 ; i++)
			if (t->liquid[i] > t->liquid[most])
				most = i;
		prefix = liquids[most];
	}
	else if (!base[0] || strchr ("*+{", base[0]) || !strncmp (base, "sky", 3) || !strncmp (base, "window02_1", 10))
		prefix = "_";
	snprintf (name, sizeof(name), "%s%s", prefix, base);
	memset (out, 0, 16);
	memcpy (out, name, strlen (name) < 15 ? strlen (name) : 15);
}

static int PutTextures (convert_t *c)
{
	buf_t		*out = &c->lumps[O_TEXTURES], pixels = {0};
	q2report_t	*report = &c->out->report;
	texture_t	*t;
	char		name[16], file[48];
	byte		*wal;
	int			i, j, k, length, width, height, offset, at, bad = 0;

	PutInt (out, c->out->numtextures);
	at = 4 + c->out->numtextures * 4;
	for (i=0, t=c->textures ; i<c->out->numtextures ; i++, t++)
	{
		for (j=0 ; j<c->count[L_FACES] ; j++)
			if (c->texof[Short (Record (c, L_FACES, j) + 10)] == i && c->newface[j] != c->newface[j+1])
				break;
		for (k=0 ; k<c->count[L_TEXINFO] && j == c->count[L_FACES] ; k++)
			if (Int (Record (c, L_TEXINFO, k) + 72) > 0 && c->texof[Int (Record (c, L_TEXINFO, k) + 72)] == i)
				j = -1;		// a later frame of one that's drawn
		if (j == c->count[L_FACES])
		{	// on nothing that's drawn: the tools' own, which not every copy of the game has
			PutInt (out, -1);
			continue;
		}
		report->textures++;
		wal = NULL;
		width = SKY_WIDTH;
		height = SKY_HEIGHT;
		if (t->kind != KIND_SKY)
		{
			snprintf (file, sizeof(file), "textures/%s.wal", t->path);
			wal = c->load (c->context, file, &length);
			if (!wal || length < 100)
			{
				if (!report->missing++)
					snprintf (report->firstmissing, sizeof(report->firstmissing), "%s", t->path);
				free (wal);
				PutInt (out, -1);
				continue;
			}
			width = Int (wal + 32);
			height = Int (wal + 36);
			bad = width < 8 || height < 8 || (width & 7) || (height & 7) || width > MAX_TEXTURE || height > MAX_TEXTURE;
			for (k=0 ; k<4 && !bad ; k++)
				bad = Int (wal + 40 + k*4) < 0 || Int (wal + 40 + k*4) > length
					|| (width >> k) * (height >> k) > length - Int (wal + 40 + k*4);
			if (bad)
			{
				snprintf (c->error, c->errorsize, "a texture of a size Quake can't have, or damaged: %s", t->path);
				free (wal);
				break;
			}
		}
		TextureName (t, name);
		PutInt (out, at + (int)pixels.size);
		Put (&pixels, name, 16);
		PutInt (&pixels, width);
		PutInt (&pixels, height);
		for (k=0, offset=40 ; k<4 ; offset+=(width >> k) * (height >> k), k++)
			PutInt (&pixels, offset);
		for (k=0 ; k<4 ; k++)
			Put (&pixels, wal ? wal + Int (wal + 40 + k*4) : NULL, (size_t)(width >> k) * (height >> k));
		Put (&pixels, NULL, (4 - (pixels.size & 3)) & 3);
		free (wal);
	}
	Put (out, pixels.data, pixels.size);
	out->failed |= pixels.failed;
	free (pixels.data);
	if (bad)
		return 0;

	c->out->next = malloc (((size_t)c->out->numtextures + 1) * sizeof(int));
	if (!c->out->next)
		return Fail (c, "not enough memory");
	for (i=0 ; i<c->out->numtextures ; i++)
	{
		k = c->textures[i].next;
		c->out->next[i] = k > 0 && c->texof[k] != i ? c->texof[k] : -1;
		report->animated += c->out->next[i] >= 0;
	}
	return 1;
}

static void PutRest (convert_t *c)
{
	buf_t		*out;
	const byte	*in;
	float		normal;
	int			i, j, k, flags, type;

	out = &c->lumps[O_PLANES];
	for (i=0 ; i<c->count[L_PLANES] ; i++)
	{
		in = Record (c, L_PLANES, i);
		Put (out, in, 16);
		// Quake II gives an axis's number to a plane that faces down it too
		for (j=0, type=-1, k=3 ; j<3 ; j++)
		{
			normal = Float (in + j*4);
			if (normal == 1)
				type = j;
			if (fabsf (normal) > fabsf (Float (in + (k-3)*4)))
				k = 3 + j;
		}
		PutInt (out, type >= 0 ? type : k);
	}

	Put (&c->lumps[O_VERTEXES], c->lump[L_VERTEXES], (size_t)c->count[L_VERTEXES] * 12);
	Put (&c->lumps[O_SURFEDGES], c->lump[L_SURFEDGES], (size_t)c->count[L_SURFEDGES] * 4);
	for (i=0 ; i<c->count[L_EDGES]*2 ; i++)
		PutInt (&c->lumps[O_EDGES], UShort (c->lump[L_EDGES] + i*2));

	out = &c->lumps[O_TEXINFO];
	for (i=0 ; i<c->count[L_TEXINFO] ; i++)
	{
		in = Record (c, L_TEXINFO, i);
		flags = Int (in + 32);
		Put (out, in, 32);
		PutInt (out, c->texof[i]);
		PutInt (out, (flags & (SURF_SKY|SURF_WARP) ? TEX_SPECIAL : 0)
			| (flags & SURF_TRANS33 ? TEX_THIRD : flags & SURF_TRANS66 ? TEX_TWOTHIRDS : 0)
			| (flags & SURF_LIGHT && !(flags & (SURF_SKY|SURF_WARP)) && Int (in + 36) > 0 ? TEX_GLOWS : 0));
	}

	out = &c->lumps[O_MODELS];
	for (i=0 ; i<c->count[L_MODELS] ; i++)
	{
		in = Record (c, L_MODELS, i);
		Put (out, in, 36);
		PutInt (out, ModelNode (c, i));
		for (j=0 ; j<3 ; j++)
			PutInt (out, -1);		// Quake's other hulls: the brushes stand in for them
		PutInt (out, i ? 0 : c->visleafs);
		k = Int (in + 40);
		PutInt (out, c->newface[k]);
		PutInt (out, c->newface[k + Int (in + 44)] - c->newface[k]);
	}
}

/*
==============================================================================

ENTITIES

Only what's listed here goes to Quake's code, whatever else has a name it
knows: the same name can mean another thing, and the same flag does.  Quake's
code ends the game over a link that leads nowhere, where Quake II's shrugs, so
those are followed first.

==============================================================================
*/

// Quake's nearest to each pickup, by the ammo it takes.  Its box is its own
// too: Quake's has a corner or the middle of its base at the origin.
static const struct {const char *name, *quake; int flags; float mins[3];} pickups[] = {
	{"weapon_shotgun", "weapon_supershotgun", 0, {-16, -16, 0}},		// everyone has the other
	{"weapon_supershotgun", "weapon_supershotgun", 0, {-16, -16, 0}},
	{"weapon_machinegun", "weapon_nailgun", 0, {-16, -16, 0}},
	{"weapon_chaingun", "weapon_supernailgun", 0, {-16, -16, 0}},
	{"weapon_grenadelauncher", "weapon_grenadelauncher", 0, {-16, -16, 0}},
	{"weapon_rocketlauncher", "weapon_rocketlauncher", 0, {-16, -16, 0}},
	{"weapon_hyperblaster", "weapon_lightning", 0, {-16, -16, 0}},
	{"weapon_railgun", "weapon_lightning", 0, {-16, -16, 0}},
	{"weapon_bfg", "weapon_lightning", 0, {-16, -16, 0}},
	{"ammo_shells", "item_shells", 0, {0, 0, 0}},
	{"ammo_bullets", "item_spikes", 0, {0, 0, 0}},
	{"ammo_grenades", "item_rockets", 0, {0, 0, 0}},
	{"ammo_rockets", "item_rockets", 0, {0, 0, 0}},
	{"ammo_cells", "item_cells", 0, {0, 0, 0}},
	{"ammo_slugs", "item_cells", 0, {0, 0, 0}},
	{"item_health", "item_health", 1, {0, 0, 0}},						// 15
	{"item_health_large", "item_health", 0, {0, 0, 0}},					// 25
	{"item_health_mega", "item_health", 2, {0, 0, 0}},
	{"item_armor_jacket", "item_armor1", 0, {-16, -16, 0}},
	{"item_armor_combat", "item_armor2", 0, {-16, -16, 0}},
	{"item_armor_body", "item_armorInv", 0, {-16, -16, 0}},
	{"item_quad", "item_artifact_super_damage", 0, {-16, -16, -24}},
	{"item_invulnerability", "item_artifact_invulnerability", 0, {-16, -16, -24}},
	{"item_enviro", "item_artifact_envirosuit", 0, {-16, -16, -24}},
	// Quake has nothing like these: they're there for who plays Quake II's game
	{"item_health_small", NULL, 0, {-16, -16, 0}},
	{"item_armor_shard", NULL, 0, {-16, -16, 0}},
	{"item_pack", NULL, 0, {-16, -16, 0}},
	{"item_bandolier", NULL, 0, {-16, -16, 0}},
	{"item_adrenaline", NULL, 0, {-16, -16, 0}},
	{"item_silencer", NULL, 0, {-16, -16, 0}},
	{"item_breather", NULL, 0, {-16, -16, 0}},
	{"item_power_screen", NULL, 0, {-16, -16, 0}},
	{"item_power_shield", NULL, 0, {-16, -16, 0}},
};
#define	NUM_PICKUPS	(sizeof(pickups) / sizeof(pickups[0]))

// How far down a lift goes.  It's built at the top.
static float PlatHeight (const convert_t *c, const entity_t *e)
{
	const byte	*in = Record (c, L_MODELS, BrushModel (&c->models, e));

	// its bounds are a unit wider all round than the file says
	return Number (e->height, Float (in + 20) - Float (in + 8) + 2 - Number (e->lip, 8));
}

/*
One of Quake's own movers that does what this one did.  0 for one Quake has
none for, or that would go wrong there.
*/
static int PutMover (const convert_t *c, const entities_t *list, const entity_t *e, buf_t *out)
{
	int		skills = e->flags & SKILLS;
	float	speed, height, origin[3];

	if (!strcmp (e->classname, "func_plat"))
	{
		speed = Number (e->speed, 200);
		height = PlatHeight (c, e);
		if (speed <= 0 || height <= 0)
			return 0;
		PutClass (out, "func_plat", skills | (e->flags & 1));
		PutNumber (out, "height", height);
	}
	else if (!strcmp (e->classname, "func_train"))
	{
		speed = Number (e->speed, 100);
		if (speed <= 0 || !TrainRuns (list, e))
			return 0;
		PutClass (out, "func_train", skills);
	}
	else if (!strcmp (e->classname, "func_door"))
	{
		speed = Number (e->speed, 100);
		if (speed <= 0 || e->linked < 0)
			return 0;
		// opens at once, by turns.  Quake's 4 keeps it from its neighbors.
		PutClass (out, "func_door", skills | (e->flags & (1|32)) | (e->targetname[0] ? 4 : 0));
		PutNumber (out, "wait", Number (e->wait, 3));
		PutNumber (out, "lip", Number (e->lip, 8));
		PutNumber (out, "sounds", atoi (e->sounds) == 1 ? 0 : 2);
	}
	else if (!strcmp (e->classname, "func_button"))
	{
		speed = Number (e->speed, 40);
		if (speed <= 0)
			return 0;
		PutClass (out, "func_button", skills);
		PutNumber (out, "wait", Number (e->wait, 3));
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
	if (!strcmp (e->classname, "func_train"))
	{
		PutPair (out, "target", e->target);
		if (!(e->flags & 1))		// started already, if it's 1, whatever has its name
			PutPair (out, "targetname", e->targetname);
	}
	else if (!strcmp (e->classname, "func_plat"))
		PutPair (out, "targetname", e->targetname);
	else
		PutLinks (out, e);
	PutText (out, "}\n");
	return 1;
}

/*
A mover that can't move, where Quake II has it wait: a lift down in its shaft,
a train at its first corner.  0 for one that isn't there to begin with.
*/
static int PutStill (const convert_t *c, const entities_t *list, const entity_t *e, buf_t *out)
{
	static const char	*movers[] = {"func_plat", "func_train", "func_door", "func_door_rotating", "func_door_secret",
		"func_button", "func_wall", "func_object", "func_explosive", "func_rotating", "func_conveyor", NULL};
	const byte	*in = Record (c, L_MODELS, BrushModel (&c->models, e));
	float		origin[3];
	int			i;

	for (i=0 ; movers[i] && strcmp (e->classname, movers[i]) ; i++)
		;
	if (!movers[i] || (!strcmp (e->classname, "func_wall") && (e->flags & 1) && !(e->flags & 4)))
		return 0;
	Vector (e->origin, origin);
	if (!strcmp (e->classname, "func_plat") && !e->targetname[0])
		origin[2] -= PlatHeight (c, e);
	if (!strcmp (e->classname, "func_train"))
	{
		i = Named (list, e->target);
		if (i >= 0 && IsCorner (&list->e[i]))
		{
			Vector (list->e[i].origin, origin);
			for (i=0 ; i<3 ; i++)
				origin[i] -= Float (in + i*4) - 1;
		}
	}
	for (i=0 ; i<3 ; i++)
		if (!isfinite (origin[i]))
			return 0;
	PutClass (out, "func_wall", e->flags & SKILLS);
	PutPair (out, "model", e->model);
	PutVector (out, "origin", origin);
	PutText (out, "}\n");
	return 1;
}

// 0 for a trigger Quake has none for: those that start off, or aren't for players
static int PutTrigger (const convert_t *c, const entity_t *e, buf_t *out)
{
	int		skills = e->flags & SKILLS;

	if (!strcmp (e->classname, "trigger_relay"))
		PutClass (out, "trigger_relay", skills);
	else if (!strcmp (e->classname, "trigger_counter"))
	{
		PutClass (out, "trigger_counter", skills | (e->flags & 1));
		PutNumber (out, "count", Number (e->count, 2));
	}
	else if (!BrushModel (&c->models, e))
		return 0;
	else if (!strcmp (e->classname, "trigger_multiple") && !(e->flags & (2|4)))
	{
		PutClass (out, "trigger_multiple", skills);
		PutNumber (out, "wait", Number (e->wait, 0.2));
		if (atoi (e->sounds) == 1 || atoi (e->sounds) == 2)
			PutNumber (out, "sounds", atoi (e->sounds));
	}
	else if (!strcmp (e->classname, "trigger_once") && !(e->flags & (1|2|4)))
	{
		PutClass (out, "trigger_once", skills);
		if (atoi (e->sounds) == 1 || atoi (e->sounds) == 2)
			PutNumber (out, "sounds", atoi (e->sounds));
	}
	else if (!strcmp (e->classname, "trigger_push"))
	{
		PutClass (out, "trigger_push", skills | (e->flags & 1));
		PutNumber (out, "speed", Number (e->speed, 1000));
	}
	else if (!strcmp (e->classname, "trigger_hurt") && !(e->flags & (1|2)))
	{	// each tenth of a second, where Quake's is each second
		PutClass (out, "trigger_hurt", skills);
		PutNumber (out, "dmg", Number (e->dmg, 5) * (e->flags & 16 ? 1 : 10));
	}
	else
		return 0;
	if (BrushModel (&c->models, e))
		PutPair (out, "model", e->model);
	PutLinks (out, e);
	PutText (out, "}\n");
	return 1;
}

static int IsArrival (const entity_t *e)
{
	float	origin[3];

	return (!strcmp (e->classname, "misc_teleporter_dest") || !strcmp (e->classname, "info_teleport_destination"))
		&& e->targetname[0] && Vector (e->origin, origin);
}

// Neither game has a model for these in its map: Quake's trigger is a point where Quake II's was a small box
static int PutTeleporter (const entities_t *list, const entity_t *e, buf_t *out)
{
	float	origin[3];
	int		to;

	if (!Vector (e->origin, origin))
		return 0;
	if (IsArrival (e))
	{	// Quake puts who arrives 27 above it, Quake II 10
		origin[2] += 10 - 27;
		PutClass (out, "info_teleport_destination", 0);
		PutPair (out, "targetname", e->targetname);
		PutFacing (out, "angles", e);
	}
	else if (!strcmp (e->classname, "misc_teleporter"))
	{
		to = Named (list, e->target);
		if (to < 0 || !IsArrival (&list->e[to]) || Killed (list, &list->e[to]))
			return 0;
		origin[2] += 16;
		PutClass (out, "trigger_teleport", e->flags & SKILLS);
		PutPair (out, "target", e->target);
	}
	else
		return 0;
	PutVector (out, "origin", origin);
	PutText (out, "}\n");
	return 1;
}

static size_t PickupLike (const entity_t *e)
{
	size_t	k;

	for (k=0 ; k<NUM_PICKUPS && strcmp (e->classname, pickups[k].name) ; k++)
		;
	return k;
}

// 0 for one that takes turns with one that's there already, or has no room
static int PutPickup (const convert_t *c, const entities_t *list, int num, byte *placed, buf_t *out)
{
	const entity_t	*e = &list->e[num];
	cquery_t		fall;
	ctrace_t		trace;
	float			origin[3];
	size_t			k = PickupLike (e), like;
	int				i;

	if (k == NUM_PICKUPS || (e->flags & 3) || !Vector (e->origin, origin))
		return 0;			// 1 and 2 are for one that isn't there yet, or can't be taken
	if (e->team[0])
		for (i=0 ; i<list->num ; i++)
		{
			if (i == num || strcmp (list->e[i].team, e->team))
				continue;
			if (i < num && placed[i])
				return 0;
			like = pickups[k].quake ? NUM_PICKUPS : PickupLike (&list->e[i]);
			if (like < NUM_PICKUPS && pickups[like].quake)
				return 0;	// the turn goes to one that both games have
		}
	if (!FitPickup (c->out->world, pickups[k].mins, origin, 0))
		return 0;
	placed[num] = 1;
	PutClass (out, pickups[k].quake ? pickups[k].quake : "q2_pickup", (e->flags & SKILLS) | pickups[k].flags);
	if (!pickups[k].quake)
	{	// QuakeC won't drop it to the floor
		memset (&fall, 0, sizeof(fall));
		fall.mask = Collide_Mask (COLLIDE_QUAKE2, CLIP_PROJECTILE);
		memcpy (fall.mins, pickups[k].mins, sizeof(fall.mins));
		for (i=0 ; i<3 ; i++)
			fall.maxs[i] = fall.mins[i] + 32;
		memcpy (fall.start, origin, sizeof(fall.start));
		memcpy (fall.end, origin, sizeof(fall.end));
		fall.end[2] -= 256;
		if (Collide_TraceWorld (c->out->world, &fall, &trace) && !trace.startsolid)
			memcpy (origin, trace.endpos, sizeof(origin));
	}
	PutVector (out, "origin", origin);
	PutPair (out, "_q2", e->classname);		// what it is in Quake II's game
	PutPair (out, "target", e->target);
	PutText (out, "}\n");
	return 1;
}

// 0 for what's left out
// Looped sounds Quake has one like, which its own code makes
static const char *ambients[][2] =
{
	{"world/drip_amb.wav", "ambient_drip"},
	{"world/wind2.wav", "ambient_suck_wind"},
	{"world/comp_hum1.wav", "ambient_comp_hum"},
	{"world/comp_hum2.wav", "ambient_comp_hum"}
};
#define	SPEAKER_LOOPED	1

static int PutPoint (const entity_t *e, buf_t *out)
{
	float	origin[3];
	size_t	i;

	if (!strncmp (e->classname, "light", 5)
		&& (!e->classname[5] || !strcmp (e->classname, "light_mine1") || !strcmp (e->classname, "light_mine2")))
		return 1;			// it's in the lightmaps
	if (!strcmp (e->classname, "info_player_start") || !strcmp (e->classname, "info_player_deathmatch"))
	{
		PutClass (out, e->classname, e->flags & SKILLS);
		PutPair (out, "origin", e->origin);
		PutPair (out, "angle", e->angle);
	}
	else if (!strcmp (e->classname, "info_player_intermission") && Vector (e->origin, origin))
	{
		PutClass (out, "info_intermission", 0);
		PutVector (out, "origin", origin);
		PutFacing (out, "mangle", e);
	}
	else if (!strcmp (e->classname, "target_speaker") && (e->flags & SPEAKER_LOOPED)
		&& !*e->targetname && Vector (e->origin, origin))
	{
		for (i=0 ; i<sizeof(ambients)/sizeof(ambients[0]) && strcmp (e->noise, ambients[i][0]) ; i++)
			;
		if (i == sizeof(ambients)/sizeof(ambients[0]))
			return 0;
		PutClass (out, ambients[i][1], e->flags & SKILLS);
		PutVector (out, "origin", origin);
	}
	else if (IsCorner (e))
	{	// for every skill: a train that misses one ends the game
		Vector (e->origin, origin);
		PutClass (out, "path_corner", 0);
		PutVector (out, "origin", origin);
		PutPair (out, "target", e->target);
		PutPair (out, "targetname", e->targetname);
		if (Number (e->wait, 0))
			PutNumber (out, "wait", Number (e->wait, 0));
	}
	else
		return 0;
	PutText (out, "}\n");
	return 1;
}

// One console argument, with space for maps/q2:<name>.bsp in MAX_QPATH.
int Quake2_ArenaName (const char *name, size_t length)
{
	size_t i;

	if (!length || length >= sizeof(((q2report_t *)0)->nextmap))
		return 0;
	for (i=0 ; i<length ; i++)
		if ((unsigned char)name[i] <= ' ' || (unsigned char)name[i] >= 127 || strchr ("/\\\";{}()':*", name[i]))
			return 0;
	return 1;
}

static int PutAll (convert_t *c, entities_t *list, byte *placed)
{
	buf_t		*out = &c->lumps[O_ENTITIES];
	q2report_t	*report = &c->out->report;
	entity_t	*e = list->e;
	mapuse_t		use;
	char		text[40];
	int			i, starts = 0;

	snprintf (report->skybox, sizeof(report->skybox), "%.31s", e->sky[0] ? e->sky : "unit1_");
	if (Quake2_ArenaName (e->nextmap, strlen (e->nextmap)))
		strcpy (report->nextmap, e->nextmap);
	snprintf (text, sizeof(text), "q2:%s", report->skybox);
	PutClass (out, "worldspawn", 0);
	PutPair (out, "message", e->message);
	PutPair (out, "_sky", text);		// which Quake's code passes over
	if (atoi (e->sounds) > 0)
		PutNumber (out, "sounds", atoi (e->sounds));	// its CD's track, in both games
	PutText (out, "}\n");
	Count (&report->entities, e->classname, MAPENT_USED);

	LinkCorners (list);
	LinkDoors (&c->models, list);
	for (i=1, e++ ; i<list->num ; i++, e++)
	{
		if (PutPoint (e, out) || PutPickup (c, list, i, placed, out) || PutTrigger (c, e, out) || PutTeleporter (list, e, out)
			|| (BrushModel (&c->models, e) && PutMover (c, list, e, out)))
			use = MAPENT_USED;
		else
			use = BrushModel (&c->models, e) && PutStill (c, list, e, out) ? MAPENT_STILL : MAPENT_LEFT;
		Count (&report->entities, e->classname[0] ? e->classname : "(no name)", use);
		starts += !strcmp (e->classname, "info_player_start") || !strcmp (e->classname, "info_player_deathmatch");
	}
	if (!starts)
		return Fail (c, "nowhere for a player to start");
	Put (out, NULL, 1);
	return 1;
}

/*
What lit the map, as its light tool took it: a light for each entity whose
name begins with that, and one for each piece of a face that glows.
*/
#define	LAMP_SPACE		128		// how large a piece can be
#define	LAMP_FACE		0.4f	// the tool's share of a face's glow
#define	LAMP_POINTS		64		// a face or piece with more isn't cut

static void PutLampFace (convert_t *c, maplamp_t *lamp, float (*p)[3], int num, int depth)
{
	float	pieces[2][LAMP_POINTS*2][3], mins[3], maxs[3], area = 0, part, middle, a[3], b[3], d, e;
	int		i, j, k, n[2] = {0, 0}, most = 0;

	for (i=0 ; i<num ; i++)
		for (k=0 ; k<3 ; k++)
		{
			mins[k] = !i || p[i][k] < mins[k] ? p[i][k] : mins[k];
			maxs[k] = !i || p[i][k] > maxs[k] ? p[i][k] : maxs[k];
		}
	for (k=1 ; k<3 ; k++)
		if (maxs[k] - mins[k] > maxs[most] - mins[most])
			most = k;
	if (maxs[most] - mins[most] > LAMP_SPACE && depth < 12 && num <= LAMP_POINTS)
	{	// each corner gives a piece one of its own and one where its side is cut, at most
		middle = (mins[most] + maxs[most]) / 2;
		for (i=0 ; i<num ; i++)
		{
			j = (i + 1) % num;
			d = p[i][most] - middle;
			e = p[j][most] - middle;
			if (d <= 0)
				memcpy (pieces[0][n[0]++], p[i], sizeof(p[i]));
			if (d >= 0)
				memcpy (pieces[1][n[1]++], p[i], sizeof(p[i]));
			if ((d < 0 && e > 0) || (d > 0 && e < 0))
			{
				for (k=0 ; k<3 ; k++)
					pieces[0][n[0]][k] = pieces[1][n[1]][k] = p[i][k] + (p[j][k] - p[i][k]) * d / (d - e);
				n[0]++;
				n[1]++;
			}
		}
		for (i=0 ; i<2 ; i++)
			if (n[i] > 2)
				PutLampFace (c, lamp, pieces[i], n[i], depth + 1);
		return;
	}
	memset (lamp->origin, 0, sizeof(lamp->origin));
	for (i=1 ; i<num-1 ; i++)
	{
		for (k=0 ; k<3 ; k++)
		{
			a[k] = p[i][k] - p[0][k];
			b[k] = p[i+1][k] - p[0][k];
		}
		// less than nothing where it turns back, if it isn't convex
		part = ((a[1]*b[2] - a[2]*b[1]) * lamp->dir[0] + (a[2]*b[0] - a[0]*b[2]) * lamp->dir[1] + (a[0]*b[1] - a[1]*b[0]) * lamp->dir[2]) / 2;
		area += part;
		for (k=0 ; k<3 ; k++)
			lamp->origin[k] += (p[0][k] + p[i][k] + p[i+1][k]) / 3 * part;
	}
	if (!(fabsf (area) > 1))
		return;
	for (k=0 ; k<3 ; k++)
		lamp->origin[k] = lamp->origin[k] / area + lamp->dir[k] * 2;
	lamp->area = fabsf (area);
	Put (&c->lamps, lamp, sizeof(*lamp));
}

static int PutGlow (convert_t *c)
{
	maplamp_t	lamp;
	face_t		f;
	float		points[LAMP_POINTS][3];
	char		path[33];
	int			i, j, k, value;

	c->out->lamptextures = calloc ((size_t)c->count[L_TEXINFO] + 1, sizeof(*c->out->lamptextures));
	if (!c->out->lamptextures)
		return Fail (c, "not enough memory");
	for (i=0 ; i<c->count[L_FACES] ; i++)
	{
		GetFace (c, i, &f);
		value = Int (f.texinfo + 36);
		if (!(f.flags & SURF_LIGHT) || value <= 0 || f.numedges < 3 || f.numedges > LAMP_POINTS)
			continue;
		memset (&lamp, 0, sizeof(lamp));
		memset (path, 0, sizeof(path));
		memcpy (path, f.texinfo + 40, 32);
		for (k=0 ; path[k] ; k++)
			path[k] = tolower ((byte)path[k]);
		for (j=0 ; j<c->out->numlamptextures && strcmp (c->out->lamptextures[j], path) ; j++)
			;
		if (j == c->out->numlamptextures)
			strcpy (c->out->lamptextures[c->out->numlamptextures++], path);
		lamp.texture = j;
		lamp.kind = f.flags & SURF_SKY ? LAMP_SKY : f.flags & SURF_WARP ? LAMP_LIQUID : LAMP_PLAIN;
		lamp.cone = -1;
		for (k=0 ; k<3 ; k++)
		{
			lamp.dir[k] = Float (f.plane + k*4) * (f.back ? -1 : 1);
			lamp.color[k] = value * LAMP_FACE;
		}
		for (j=0 ; j<f.numedges ; j++)
			FacePoint (c, &f, j, points[j]);
		PutLampFace (c, &lamp, points, f.numedges, 0);
	}
	return 1;
}

static void PutLamps (convert_t *c, const entities_t *list)
{
	const entity_t	*e, *at;
	maplamp_t	lamp;
	float		color[3], target[3], strength, most, length, angle;
	int			i, j, k;

	for (i=0, e=list->e ; i<list->num ; i++, e++)
	{
		memset (&lamp, 0, sizeof(lamp));
		if (strncmp (e->classname, "light", 5) || !Vector (e->origin, lamp.origin))
			continue;
		strength = Number (e->light, 0);
		if (!strength)
			strength = Number (e->_light, 0);
		if (!strength)
			strength = 300;
		most = 0;
		if (Vector (e->_color, color))
			for (k=0 ; k<3 ; k++)
				most = color[k] > most ? color[k] : most;
		if (!(strength > 0) || !(strength < 1e6f) || !(most < 1e6f))
			continue;
		for (k=0 ; k<3 ; k++)
			lamp.color[k] = most > 0 ? (color[k] > 0 ? color[k] / most * strength : 0) : strength;
		lamp.cone = lamp.texture = -1;
		k = Number (e->style, 0);
		lamp.style = k > 0 && k < MAPLIGHT_NOSTYLE ? k : 0;
		if (!strcmp (e->classname, "light_spot") || *e->target)
		{
			for (j=0, at=list->e ; j<list->num && *e->target ; j++, at++)
				if (!strcmp (at->targetname, e->target) && Vector (at->origin, target))
					break;
			angle = Number (e->angle, 0);
			if (*e->target && j < list->num)
				for (k=0 ; k<3 ; k++)
					lamp.dir[k] = target[k] - lamp.origin[k];
			else if (angle == -1 || angle == -2)
				lamp.dir[2] = angle == -1 ? 1 : -1;
			else
			{
				lamp.dir[0] = cosf (angle * (float)M_PI / 180);
				lamp.dir[1] = sinf (angle * (float)M_PI / 180);
			}
			length = sqrtf (lamp.dir[0]*lamp.dir[0] + lamp.dir[1]*lamp.dir[1] + lamp.dir[2]*lamp.dir[2]);
			for (k=0 ; k<3 && length > 0 ; k++)
				lamp.dir[k] /= length;
			angle = Number (e->_cone, 0);
			lamp.cone = cosf ((angle > 0 && angle < 90 ? angle : 10) * (float)M_PI / 180);
		}
		Put (&c->lamps, &lamp, sizeof(lamp));
	}
}

static int PutEntities (convert_t *c)
{
	entities_t	list = {0};
	byte		*placed = calloc (MAX_ENTITIES, 1);
	const char	*why;
	int			ok;

	why = placed ? ReadEntities ((const char *)c->lump[L_ENTITIES], c->count[L_ENTITIES], &list) : "not enough memory";
	ok = why ? Fail (c, why) : PutAll (c, &list, placed);
	if (ok)
		PutLamps (c, &list);
	free (placed);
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
	int			i;

	if (size < 8 + NUM_LUMPS*8 || memcmp (data, "IBSP", 4) || Int (data + 4) != 38)
		return Fail (c, "not a Quake II map");
	for (i=0 ; i<NUM_LUMPS ; i++)
	{
		offset = Int (data + 8 + i*8);
		length = Int (data + 12 + i*8);
		if (offset > size || length > size - offset || length > 0x7fffffff || length % records[i])
			return Fail (c, "a section is cut short");
		c->lump[i] = data + offset;
		c->count[i] = length / records[i];
	}
	if (!c->count[L_EDGES] || !c->count[L_TEXINFO] || !c->count[L_FACES])
		return Fail (c, "the map has no geometry");
	if (c->count[L_VISIBILITY])
	{
		i = c->count[L_VISIBILITY] >= 4 ? Int (c->lump[L_VISIBILITY]) : -1;
		if (i < 0 || i > (c->count[L_VISIBILITY] - 4) / 8)
			return Fail (c, "broken visibility");
		c->out->report.clusters = i;
	}
	c->models.data = c->lump[L_MODELS];
	c->models.size = records[L_MODELS];
	c->models.count = c->count[L_MODELS];
	c->out->report.models = c->count[L_MODELS];
	c->out->report.portals = c->count[L_AREAPORTALS] ? c->count[L_AREAPORTALS] - 1 : 0;		// the first's a blank
	return 1;
}

static int Finish (convert_t *c)
{
	int		ok = PutFile (c->lumps, &c->out->bsp, &c->out->bsplen);

	c->out->rgb = c->rgb.data;
	c->out->rgblen = (int)c->rgb.size;
	c->rgb.data = NULL;
	c->out->lamps = (maplamp_t *)c->lamps.data;
	c->out->numlamps = (int)(c->lamps.size / sizeof(maplamp_t));
	c->lamps.data = NULL;
	return ok && !c->rgb.failed && !c->lamps.failed ? 1 : Fail (c, "not enough memory");
}

int Quake2_Convert (const void *data, size_t size, q2load_t load, void *context, q2map_t *out, char *error, size_t errorsize)
{
	convert_t	c;
	int			i, ok;

	memset (&c, 0, sizeof(c));
	memset (out, 0, sizeof(*out));
	c.load = load;
	c.context = context;
	c.out = out;
	c.error = error;
	c.errorsize = errorsize;
	error[0] = 0;

	ok = ReadLumps (&c, data, size);
	if (ok)
	{	// its checks of the planes, the tree and the leafs stand for these too
		out->world = Collide_FromMap (data, size, error, errorsize);
		ok = out->world != NULL;
	}
	if (ok)
		out->report.ladders = Collide_Ladders (out->world, NULL, 0);
	ok = ok && CheckGeometry (&c) && PutEntities (&c) && FindTextures (&c) && LookAround (&c) && PutTree (&c)
		&& PutVisibility (&c) && PutFaces (&c) && PutTextures (&c) && PutGlow (&c);
	if (ok)
	{
		out->report.leafs = c.numleafs;
		PutRest (&c);
		ok = Finish (&c);
	}
	if (ok && out->report.missing)
	{
		snprintf (error, errorsize, "%i of its textures can't be found, the first %s", out->report.missing, out->report.firstmissing);
		ok = 0;
	}

	for (i=0 ; i<NUM_OUTPUT ; i++)
		free (c.lumps[i].data);
	free (c.rgb.data);
	free (c.lamps.data);
	free (c.textures);
	free (c.texof);
	free (c.newface);
	free (c.newleaf);
	free (c.skyleaf);
	free (c.leafcluster);
	free (c.visofs);
	return ok;
}

char *Quake2_Entities (const q2map_t *map)
{
	return CopyEntities (map->bsp);
}

void Quake2_Free (q2map_t *map)
{
	free (map->bsp);
	free (map->rgb);
	free (map->next);
	free (map->lamps);
	free (map->lamptextures);
	Collide_Release (map->world);
	memset (map, 0, sizeof(*map));
}
