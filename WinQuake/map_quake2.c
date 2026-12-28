/*
Copyright (C) 1997-2001 Id Software, Inc.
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
// map_quake2.c -- a Quake II map as one of Quake's, and what's in it

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "map_quake2.h"

typedef unsigned char byte;

// Quake II's lumps, in its order
enum {L_ENTITIES, L_PLANES, L_VERTEXES, L_VISIBILITY, L_NODES, L_TEXINFO, L_FACES, L_LIGHTING, L_LEAFS,
	L_LEAFFACES, L_LEAFBRUSHES, L_EDGES, L_SURFEDGES, L_MODELS, L_BRUSHES, L_BRUSHSIDES, L_POP, L_AREAS,
	L_AREAPORTALS, NUM_LUMPS};
static const int records[NUM_LUMPS] = {1, 20, 12, 1, 28, 76, 20, 1, 28, 2, 2, 4, 4, 48, 12, 4, 1, 8, 8};

// BSP2's, in Quake's
enum {O_ENTITIES, O_PLANES, O_TEXTURES, O_VERTEXES, O_VISIBILITY, O_NODES, O_TEXINFO, O_FACES, O_LIGHTING,
	O_CLIPNODES, O_LEAFS, O_MARKSURFACES, O_EDGES, O_SURFEDGES, O_MODELS, NUM_OUTPUT};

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
	byte	*data;
	size_t	size, room;
	int		failed;
} buf_t;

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
	texture_t	*textures;
	int			*texof;			// each texinfo's
	int			*newface;		// each face's number once those not drawn are gone, and the total last
	int			*newleaf;		// each leaf's: 0 for solid ones, as Quake has it
	byte		*skyleaf;
	int			*leafcluster;	// by its new number, from 1
	int			numleafs, visleafs;
	int			*visofs;		// each cluster's row
	buf_t		lumps[NUM_OUTPUT];
	buf_t		rgb;
	char		*error;
	size_t		errorsize;
} convert_t;

/*
==============================================================================

BYTES

==============================================================================
*/

static int Int (const byte *p)
{
	return (int)(p[0] | (unsigned)p[1]<<8 | (unsigned)p[2]<<16 | (unsigned)p[3]<<24);
}

static int UShort (const byte *p)
{
	return p[0] | p[1]<<8;
}

static int Short (const byte *p)
{
	return (short)UShort (p);
}

static float Float (const byte *p)
{
	int		i = Int (p);
	float	f;

	memcpy (&f, &i, 4);
	return f;
}

static void Put (buf_t *b, const void *data, size_t size)
{
	size_t	room;
	byte	*grown;

	if (b->failed || !size)
		return;
	if (size > b->room - b->size)
	{
		room = b->room * 2 + size + 1024;
		grown = realloc (b->data, room);
		if (!grown)
		{
			b->failed = 1;
			return;
		}
		b->data = grown;
		b->room = room;
	}
	if (data)
		memcpy (b->data + b->size, data, size);
	else
		memset (b->data + b->size, 0, size);
	b->size += size;
}

static void PutInt (buf_t *b, int v)
{
	byte	out[4] = {v & 255, (v >> 8) & 255, (v >> 16) & 255, (v >> 24) & 255};

	Put (b, out, 4);
}

static void PutFloat (buf_t *b, float f)
{
	int		i;

	memcpy (&i, &f, 4);
	PutInt (b, i);
}

static void PutText (buf_t *b, const char *text)
{
	Put (b, text, strlen (text));
}

static int Fail (convert_t *c, const char *why)
{
	snprintf (c->error, c->errorsize, "%s", why);
	return 0;
}

static int Within (int first, int count, int total)
{
	return first >= 0 && count >= 0 && first <= total && count <= total - first;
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
	if (c->newleaf[leaf] || (LeafContents (c, leaf) == Q1_SOLID && !c->skyleaf[leaf]))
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
			| (flags & SURF_TRANS33 ? TEX_THIRD : flags & SURF_TRANS66 ? TEX_TWOTHIRDS : 0));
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

#define	MAX_VALUE		256
#define	MAX_ENTITIES	8192
#define	SKILLS			0xf00		// the flags for who sees it are the same in both

// each points to "" where there's none
typedef struct
{
	const char	*classname, *model, *origin, *angle, *angles, *message, *sky, *nextmap, *noise, *target, *targetname, *killtarget,
				*team, *height, *lip, *speed, *wait, *delay, *dmg, *health, *count, *sounds, *spawnflags;
	int			flags;
	int			linked;				// a door's group, or the next corner on a train's way: -1 for none
} entity_t;

#define	KEY(name)	{#name, offsetof (entity_t, name)}
static const struct {const char *key; size_t at;} keys[] = {
	KEY(classname), KEY(model), KEY(origin), KEY(angle), KEY(angles), KEY(message), KEY(sky), KEY(nextmap), KEY(noise), KEY(target),
	KEY(targetname), KEY(killtarget), KEY(team), KEY(height), KEY(lip), KEY(speed), KEY(wait), KEY(delay),
	KEY(dmg), KEY(health), KEY(count), KEY(sounds), KEY(spawnflags),
};
#define	NUM_KEYS	(sizeof(keys) / sizeof(keys[0]))

typedef struct
{
	entity_t	*e;
	int			num;
	char		*text;				// what they point to
} entities_t;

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

// The next word or quoted value: 0 at the end, or where one's never closed
static int Token (const char **at, const char *end, char out[MAX_VALUE])
{
	const char	*p = *at;
	int			n = 0, quoted;

	while (p < end && *p && (byte)*p <= ' ')
		p++;
	if (p == end || !*p)
		return 0;
	quoted = *p == '"';
	if (quoted)
		p++;
	while (p < end && *p && (quoted ? *p != '"' : (byte)*p > ' '))
	{
		if (n < MAX_VALUE - 1)
			out[n++] = *p;
		p++;
		if (!quoted && (out[0] == '{' || out[0] == '}'))
			break;
	}
	out[n] = 0;
	if (quoted)
	{
		if (p == end || !*p)
			return 0;
		p++;
	}
	*at = p;
	return 1;
}

static const char **Field (entity_t *e, int key)
{
	return (const char **)((char *)e + keys[key].at);
}

// 1 for an entity, 0 at the end, -1 for what isn't one.  Values go to text, which moves on.
static int NextEntity (const char **at, const char *end, entity_t *e, char **text)
{
	char	key[MAX_VALUE], value[MAX_VALUE];
	size_t	i;

	memset (e, 0, sizeof(*e));
	for (i=0 ; i<NUM_KEYS ; i++)
		*Field (e, i) = "";
	e->linked = -1;
	if (!Token (at, end, key))
	{
		while (*at < end && **at && (byte)**at <= ' ')
			(*at)++;
		return *at == end || !**at ? 0 : -1;
	}
	if (strcmp (key, "{"))
		return -1;
	for ( ; ; )
	{
		if (!Token (at, end, key))
			return -1;
		if (!strcmp (key, "}"))
		{
			e->flags = (int)strtol (e->spawnflags, NULL, 10);
			return 1;
		}
		if (!Token (at, end, value))
			return -1;
		for (i=0 ; i<NUM_KEYS ; i++)
			if (!strcmp (key, keys[i].key))
			{
				*Field (e, i) = strcpy (*text, value);
				*text += strlen (value) + 1;
			}
	}
}

static int ReadEntities (convert_t *c, entities_t *list)
{
	const char	*at = (const char *)c->lump[L_ENTITIES], *end = at + c->count[L_ENTITIES];
	char		*text;
	int			status;

	list->e = malloc (MAX_ENTITIES * sizeof(entity_t));
	text = list->text = malloc ((size_t)c->count[L_ENTITIES] + 2);	// a value's end takes no more room than its quotes did
	if (!list->e || !text)
		return Fail (c, "not enough memory");
	while ((status = NextEntity (&at, end, &list->e[list->num], &text)) > 0)
		if (++list->num == MAX_ENTITIES)
			return Fail (c, "too many entities");
	if (status < 0)
		return Fail (c, "broken entities");
	if (!list->num || strcmp (list->e[0].classname, "worldspawn"))
		return Fail (c, "no worldspawn");
	return 1;
}

static int Vector (const char *text, float out[3])
{
	int		i;

	out[0] = out[1] = out[2] = 0;
	if (sscanf (text, "%f %f %f", &out[0], &out[1], &out[2]) != 3)
		return 0;
	for (i=0 ; i<3 ; i++)
		if (!(fabsf (out[i]) < 65536))
			return 0;
	return 1;
}

// Quake II reads 0 as none given, as Quake does
static float Number (const char *text, float none)
{
	float	f = atof (text);

	return f && fabsf (f) < 1e6 ? f : none;
}

// Whoever Quake's find would come to first, or -1
static int Named (const entities_t *list, const char *name)
{
	int		i;

	if (name[0])
		for (i=0 ; i<list->num ; i++)
			if (!strcmp (list->e[i].targetname, name))
				return i;
	return -1;
}

static int Killed (const entities_t *list, const entity_t *e)
{
	int		i;

	if (e->targetname[0])
		for (i=0 ; i<list->num ; i++)
			if (!strcmp (list->e[i].killtarget, e->targetname))
				return 1;
	return 0;
}

static int BrushModel (const convert_t *c, const entity_t *e)
{
	char	*end;
	long	model;

	// Quake looks up the exact precached name, including the '*'.
	if (e->model[0] != '*' || e->model[1] < '1' || e->model[1] > '9')
		return 0;
	model = strtol (e->model + 1, &end, 10);
	if (*end)
		return 0;

	return model > 0 && model < c->count[L_MODELS] ? model : 0;
}

static int IsCorner (const entity_t *e)
{
	float	origin[3];

	return !strcmp (e->classname, "path_corner") && e->targetname[0] && Vector (e->origin, origin);
}

/*
Which corner each corner goes on to.  Quake's trains can't jump from one to
the next, nor stop for good where there's none.
*/
static void LinkCorners (entities_t *list)
{
	int		i, next;

	for (i=0 ; i<list->num ; i++)
	{
		if (!IsCorner (&list->e[i]) || Killed (list, &list->e[i]))
			continue;
		next = Named (list, list->e[i].target);
		if (next >= 0 && IsCorner (&list->e[next]) && !(list->e[next].flags & 1))
			list->e[i].linked = next;
	}
}

static int TrainRuns (const entities_t *list, const entity_t *e)
{
	int		i, at = Named (list, e->target);

	for (i=0 ; i<=list->num && at >= 0 ; i++)
		at = list->e[at].linked;
	return at >= 0;			// round and round
}

/*
Quake's doors that touch open as one, and it ends the game over a group whose
doors don't each touch all the others.  A group that's all worked from
elsewhere needn't be one: each has the name that's called.  -2 for doors that
can't be Quake's.
*/
static void LinkDoors (const convert_t *c, entities_t *list)
{
	const byte	*a, *b;
	int			*doors, *group;
	int			i, j, axis, num = 0, first, size, named, touches;

	doors = malloc (list->num * 2 * sizeof(int));
	if (!doors)
		return;				// and they all stand still
	group = doors + list->num;
	for (i=0 ; i<list->num ; i++)
		if (!strcmp (list->e[i].classname, "func_door") && BrushModel (c, &list->e[i]))
		{
			list->e[i].linked = -2;
			doors[num++] = i;
		}
	for (first=0 ; first<num ; first++)
	{
		if (list->e[doors[first]].linked != -2)
			continue;
		size = 1;
		group[0] = doors[first];
		list->e[group[0]].linked = first;
		named = touches = 0;
		for (i=0 ; i<size ; i++)
		{
			named += list->e[group[i]].targetname[0] != 0;
			a = Record (c, L_MODELS, BrushModel (c, &list->e[group[i]]));
			for (j=0 ; j<num ; j++)
			{
				if (doors[j] == group[i])
					continue;
				b = Record (c, L_MODELS, BrushModel (c, &list->e[doors[j]]));
				for (axis=0 ; axis<3 ; axis++)		// each a unit wider all round than the file says
					if (Float (a + axis*4) - 1 > Float (b + 12 + axis*4) + 1 || Float (b + axis*4) - 1 > Float (a + 12 + axis*4) + 1)
						break;
				if (axis < 3)
					continue;
				touches++;
				if (list->e[doors[j]].linked == -2)
				{
					list->e[doors[j]].linked = first;
					group[size++] = doors[j];
				}
			}
		}
		if (named != size && (named || touches != size * (size - 1)))
			for (i=0 ; i<size ; i++)
				list->e[group[i]].linked = -1;
	}
	free (doors);
}

static void PutPair (buf_t *b, const char *key, const char *value)
{
	if (!value[0])
		return;
	PutText (b, "\"");
	PutText (b, key);
	PutText (b, "\" \"");
	PutText (b, value);
	PutText (b, "\"\n");
}

static void PutNumber (buf_t *b, const char *key, float f)
{
	char	text[32];

	snprintf (text, sizeof(text), "%g", f);
	PutPair (b, key, text);
}

static void PutVector (buf_t *b, const char *key, const float v[3])
{
	char	text[96];

	snprintf (text, sizeof(text), "%g %g %g", v[0], v[1], v[2]);
	PutPair (b, key, text);
}

// Opens one: whoever does closes it
static void PutClass (buf_t *b, const char *name, int flags)
{
	PutText (b, "{\n");
	PutPair (b, "classname", name);
	if (flags)
		PutNumber (b, "spawnflags", flags);
}

// What it's worked by and what it works, and which way it faces
static void PutLinks (buf_t *b, const entity_t *e)
{
	float	angles[3];

	PutPair (b, "target", e->target);
	PutPair (b, "targetname", e->targetname);
	PutPair (b, "killtarget", e->killtarget);
	PutPair (b, "message", e->message);
	if (Number (e->delay, 0) > 0)
		PutNumber (b, "delay", Number (e->delay, 0));
	if (Vector (e->angles, angles))
		PutVector (b, "angles", angles);
	else if (Number (e->angle, 0))
		PutNumber (b, "angle", Number (e->angle, 0));
}

static void Count (q2report_t *report, const char *name, q2use_t use)
{
	q2class_t	*k;
	int			i;

	for (i=0, k=report->classes ; i<report->numclasses ; i++, k++)
		if (k->use == use && !strncmp (k->name, name, sizeof(k->name) - 1))
			break;
	if (i == report->numclasses)
	{
		if (i == Q2_CLASSES)
			return;
		snprintf (k->name, sizeof(k->name), "%.31s", name);
		k->use = use;
		report->numclasses++;
	}
	k->count++;
}

// How far down a lift goes.  It's built at the top.
static float PlatHeight (const convert_t *c, const entity_t *e)
{
	const byte	*in = Record (c, L_MODELS, BrushModel (c, e));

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
	const byte	*in = Record (c, L_MODELS, BrushModel (c, e));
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
	else if (!BrushModel (c, e))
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
	if (BrushModel (c, e))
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

static void PutFacing (buf_t *b, const char *key, const entity_t *e)
{
	float	angles[3];

	if (!Vector (e->angles, angles))
	{
		angles[0] = angles[2] = 0;
		angles[1] = Number (e->angle, 0);
	}
	PutVector (b, key, angles);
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

/*
Room for one of Quake's pickups, which are larger, as near as can be to where
Quake II's was: its box from mins, 32 wide and 56 high, whose middle is meant
to be over origin.  Comes back as Quake's origin.
*/
static int FitPickup (const convert_t *c, const float mins[3], float origin[3])
{
	cquery_t	line, box;
	ctrace_t	trace;
	int			away, x, y, up, i;

	memset (&line, 0, sizeof(line));
	line.mask = box.mask = Collide_Mask (COLLIDE_QUAKE2, CLIP_PROJECTILE);
	memcpy (line.start, origin, sizeof(line.start));
	memcpy (box.mins, mins, sizeof(box.mins));
	for (i=0 ; i<3 ; i++)
		box.maxs[i] = mins[i] + (i < 2 ? 32 : 56);
	for (away=0 ; away<=24 ; away+=4)
		for (up=0 ; up<=16 ; up+=8)
			for (x=-1 ; x<=1 ; x++)
				for (y=-1 ; y<=1 ; y++)
				{
					if (!away && (x || y))
						continue;
					line.end[0] = line.start[0] + x*away;
					line.end[1] = line.start[1] + y*away;
					line.end[2] = line.start[2];
					box.start[0] = line.end[0] - (mins[0] + 16);
					box.start[1] = line.end[1] - (mins[1] + 16);
					box.start[2] = line.end[2] - 15 - mins[2] + up;		// from as low as Quake II's reached
					memcpy (box.end, box.start, sizeof(box.end));
					box.start[2] += 6;									// Quake lifts it, then lets it fall
					if (!Collide_TraceWorld (c->out->world, &line, &trace) || trace.startsolid || trace.fraction < 1)
						continue;
					if (!Collide_TraceWorld (c->out->world, &box, &trace) || trace.startsolid)
						continue;
					memcpy (origin, box.end, sizeof(box.end));
					// Quake takes away what has no floor within 256.  In Quake II it falls the whole way.
					box.end[2] -= 65536;
					if (Collide_TraceWorld (c->out->world, &box, &trace) && trace.fraction < 1 && origin[2] - trace.endpos[2] > 200)
						origin[2] = trace.endpos[2] + 1;
					return 1;
				}
	return 0;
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
	if (!FitPickup (c, pickups[k].mins, origin))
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
	q2use_t		use;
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
	Count (report, e->classname, Q2ENT_USED);

	LinkCorners (list);
	LinkDoors (c, list);
	for (i=1, e++ ; i<list->num ; i++, e++)
	{
		if (PutPoint (e, out) || PutPickup (c, list, i, placed, out) || PutTrigger (c, e, out) || PutTeleporter (list, e, out)
			|| (BrushModel (c, e) && PutMover (c, list, e, out)))
			use = Q2ENT_USED;
		else
			use = BrushModel (c, e) && PutStill (c, list, e, out) ? Q2ENT_STILL : Q2ENT_LEFT;
		Count (report, e->classname[0] ? e->classname : "(no name)", use);
		starts += !strcmp (e->classname, "info_player_start") || !strcmp (e->classname, "info_player_deathmatch");
	}
	if (!starts)
		return Fail (c, "nowhere for a player to start");
	Put (out, NULL, 1);
	return 1;
}

static int PutEntities (convert_t *c)
{
	entities_t	list = {0};
	byte		*placed = calloc (MAX_ENTITIES, 1);
	int			ok;

	ok = placed ? ReadEntities (c, &list) && PutAll (c, &list, placed) : Fail (c, "not enough memory");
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
	c->out->report.models = c->count[L_MODELS];
	c->out->report.portals = c->count[L_AREAPORTALS] ? c->count[L_AREAPORTALS] - 1 : 0;		// the first's a blank
	return 1;
}

static int Finish (convert_t *c)
{
	buf_t	file = {0};
	size_t	at = 4 + NUM_OUTPUT*8;
	int		i;

	Put (&file, "BSP2", 4);
	for (i=0 ; i<NUM_OUTPUT ; i++)
	{
		if (c->lumps[i].failed || c->lumps[i].size > 0x7fffffff - at - 4)
			file.failed = 1;
		PutInt (&file, (int)at);
		PutInt (&file, (int)c->lumps[i].size);
		at += (c->lumps[i].size + 3) & ~(size_t)3;
	}
	for (i=0 ; i<NUM_OUTPUT ; i++)
	{
		Put (&file, c->lumps[i].data, c->lumps[i].size);
		Put (&file, NULL, (4 - (c->lumps[i].size & 3)) & 3);
	}
	c->out->bsp = file.data;
	c->out->bsplen = (int)file.size;
	c->out->rgb = c->rgb.data;
	c->out->rgblen = (int)c->rgb.size;
	c->rgb.data = NULL;
	if (file.failed || c->rgb.failed)
		return Fail (c, "not enough memory");
	return 1;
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
		&& PutVisibility (&c) && PutFaces (&c) && PutTextures (&c);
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
	const byte	*bsp = map->bsp;
	int			length = Int (bsp + 8 + O_ENTITIES*8);
	char		*text = malloc (length);

	if (text)
		memcpy (text, bsp + Int (bsp + 4 + O_ENTITIES*8), length);		// closed already
	return text;
}

void Quake2_Free (q2map_t *map)
{
	free (map->bsp);
	free (map->rgb);
	free (map->next);
	Collide_Release (map->world);
	memset (map, 0, sizeof(*map));
}
