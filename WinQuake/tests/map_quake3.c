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
// map_quake3.c -- checks Quake III maps made into Quake's, with a generated one: no game data.
// Given maps' files, compares what's drawn of their curves with what's solid of them.
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../map_quake3.h"

/*
A room 512 by 256 by 256, parted down its middle into two leafs that see each
other.  A curve goes from its floor up one wall.  It has a pad, a teleporter
and a drop that kills, and the sky over it.
*/
#define	LUMPS	17
#define	HEADER	(8 + LUMPS*8)
#define	SOLID	1
#define	TRIGGER	0x40000000
#define	SKY		4

enum {ENTITIES, SHADERS, PLANES, NODES, LEAFS, LEAFSURFACES, LEAFBRUSHES, MODELS, BRUSHES, SIDES, VERTS, INDEXES, FOGS, SURFACES, LIGHTMAPS, GRID, VIS};

typedef struct
{
	unsigned char	data[LUMPS][60000];
	int				size[LUMPS];
} room_t;

static room_t	r;

static void Bytes (int lump, const void *data, int size)
{
	assert (r.size[lump] + size <= (int)sizeof(r.data[lump]));
	memcpy (r.data[lump] + r.size[lump], data, size);
	r.size[lump] += size;
}
static void L (int lump, int v) { Bytes (lump, &v, 4); }
static void F (int lump, float v) { Bytes (lump, &v, 4); }
static int Int (const unsigned char *p) { int v; memcpy (&v, p, 4); return v; }
static float Float (const unsigned char *p) { float v; memcpy (&v, p, 4); return v; }

#define	START	"{\n\"classname\" \"worldspawn\"\n\"message\" \"A room\"\n}\n{ \"classname\" \"info_player_deathmatch\" \"origin\" \"400 128 64\" \"angle\" \"90\" }\n"
static const char	*entities = START;
static int			pool = 32;			// what the liquid is: water, or 8 for lava

static const char	script[] =
	"textures/test/wall\n{\n\t{\n\t\tmap $lightmap\n\t}\n\t{\n\t\tmap textures/test/wall.tga\n\t\tblendFunc filter\n\t}\n}\n"
	"textures/test/sky\n{\n\tsurfaceparm sky\n\tq3map_sun 3 0 4 100 90 30\n\tskyparms - 512 -\n\t{\n\t\tmap textures/test/cloud.tga\n\t\ttcMod scroll 0.1 0\n\t}\n}\n"
	"textures/test/glow\n{\n\tcull none\n\tq3map_lightimage textures/test/warm.tga\n\tq3map_surfacelight 1000\n\t{\n\t\tclampmap textures/test/glow.tga\n\t\tblendFunc add\n\t\trgbGen wave sin 0.5 0.5 0 1\n\t}\n}\n"
	"textures/test/mirror\n{\n\tportal\n\tdeformVertexes text0\n\t{\n\t\tmap textures/test/m.tga\n\t\tblendFunc blend\n\t\talphaGen portal 100\n\t}\n}\n"
	"textures/test/fog\n{\n\tsurfaceparm nodraw\n\tfogparms ( .5 0.25 2 ) 300\n}\n";

static void Shader (const char *name, int flags, int contents)
{
	char	path[64] = "";

	strcpy (path, name);
	Bytes (SHADERS, path, 64);
	L (SHADERS, flags); L (SHADERS, contents);
}

static void Plane (int axis, float sign, float dist)
{
	int		i;

	for (i=0 ; i<3 ; i++)
		F (PLANES, i == axis ? sign : 0);
	F (PLANES, dist);
}

static void Box (float x, float y, float z, float x2, float y2, float z2, int shader)
{
	float	at[6] = {x, x2, y, y2, z, z2};
	int		i;

	L (BRUSHES, r.size[SIDES] / 8); L (BRUSHES, 6); L (BRUSHES, shader);
	for (i=0 ; i<6 ; i++)
	{
		L (SIDES, r.size[PLANES] / 16); L (SIDES, shader);
		Plane (i / 2, i & 1 ? 1 : -1, i & 1 ? at[i] : -at[i]);
	}
}

static void Vert (float x, float y, float z, float nx, float nz)
{
	F (VERTS, x); F (VERTS, y); F (VERTS, z);
	F (VERTS, x / 64); F (VERTS, y / 64); F (VERTS, 0.5f); F (VERTS, 0.5f);
	F (VERTS, nx); F (VERTS, 0); F (VERTS, nz);
	Bytes (VERTS, (unsigned char[4]){40, 20, 10, 255}, 4);
}

static void Surface (int shader, int type, int numverts, int numindexes, int lightmap, int width, int height)
{
	int		i;

	L (SURFACES, shader); L (SURFACES, -1); L (SURFACES, type);
	L (SURFACES, r.size[VERTS] / 44); L (SURFACES, numverts);
	L (SURFACES, r.size[INDEXES] / 4); L (SURFACES, numindexes);
	L (SURFACES, lightmap);
	for (i=0 ; i<16 ; i++)
		L (SURFACES, 0);
	L (SURFACES, width); L (SURFACES, height);
}

static void Quad (int shader, int type, int lightmap, float z, float nz)
{
	static const int	corners[6] = {0, 1, 2, 0, 2, 3};
	int		i;

	Surface (shader, type, 4, 6, lightmap, 0, 0);
	Vert (0, 0, z, 0, nz); Vert (0, 256, z, 0, nz); Vert (512, 256, z, 0, nz); Vert (512, 0, z, 0, nz);
	for (i=0 ; i<6 ; i++)
		L (INDEXES, corners[i]);
}

static unsigned char *Build (size_t *size)
{
	static const float	dists[7] = {0, -512, 0, -256, 0, -256, 256};
	unsigned char		*out, *at;
	int					i, j;
	size_t				total = HEADER;

	memset (&r, 0, sizeof(r));
	Bytes (ENTITIES, entities, strlen (entities) + 1);
	Shader ("textures/test/wall", 0, SOLID);			// 0
	Shader ("textures/test/sky", SKY, SOLID);			// 1
	Shader ("textures/test/glow", 0, 0);				// 2
	Shader ("textures/common/trigger", 0x80, TRIGGER);	// 3
	Shader ("textures/test/mirror", 0, 0);				// 4
	Shader ("textures/test/plain", 0, SOLID);			// 5
	Shader ("textures/test/fog", 0, 64);				// 6
	Shader (pool == 8 ? "textures/test/lava" : "textures/test/water", 0, pool);		// 7

	for (i=0 ; i<7 ; i++)			// each wall parts what's behind it from the rest, then the middle
	{
		int		rest = i < 5 ? i + 1 : 6, solid = -1 - i;

		Plane (i / 2 % 3, i & 1 ? -1 : 1, dists[i]);
		L (NODES, i);
		L (NODES, i == 6 ? -1 - 6 : rest);
		L (NODES, i == 6 ? -1 - 7 : solid);
		for (j=0 ; j<6 ; j++)
			L (NODES, j < 3 ? -16 : j == 3 ? 528 : 272);
	}
	Box (-16, 0, 0, 0, 256, 256, 0);
	Box (512, 0, 0, 528, 256, 256, 0);
	Box (-16, -16, 0, 528, 0, 256, 0);
	Box (-16, 256, 0, 528, 272, 256, 0);
	Box (-16, -16, -16, 528, 272, 0, 0);
	Box (-16, -16, 256, 528, 272, 272, 1);
	Box (300, 100, 0, 364, 164, 8, 3);			// the pad's
	Box (450, 0, 0, 512, 64, 64, 3);			// the teleporter's
	Box (200, 200, 0, 264, 256, 16, 3);			// the drop's
	Box (0, 0, 0, 512, 256, 40, 6);				// fog, 9: seen from over it
	Box (100, 0, 0, 200, 50, 20, 7);			// water, 10, and what isn't the world's
	// The near edge slopes down. The far edge still reaches the top of the box.
	memcpy (r.data[BRUSHES] + r.size[BRUSHES] - 8, &(int){7}, 4);
	L (SIDES, r.size[PLANES] / 16); L (SIDES, 7);
	F (PLANES, 0); F (PLANES, -0.02f); F (PLANES, sqrtf (1 - 0.02f * 0.02f)); F (PLANES, 19.5f);
	Box (0, 0, 0, 9, 9, 9, 7);
	for (i=0 ; i<3 ; i++)						// and some that isn't there, or is of nothing
	{
		char	name[64] = "";

		strcpy (name, i == 2 ? "textures/test/none" : "textures/test/fog");
		Bytes (FOGS, name, 64);
		L (FOGS, i == 1 ? 500 : 9); L (FOGS, i ? -1 : 5);
	}

	Quad (0, 1, 0, 0, 1);						// 0: the floor
	Surface (0, 2, 9, 0, 0, 3, 3);				// 1: the curve, a quarter of a turn from the floor to the wall
	for (i=0 ; i<3 ; i++)
	{
		Vert (0, 64 + i*64, 128, 1, 0); Vert (0, 64 + i*64, 0, 0.7f, 0.7f); Vert (128, 64 + i*64, 0, 0, 1);
	}
	Quad (1, 1, -1, 256, -1);					// 2: the sky
	Quad (2, 3, -1, 100, 1);					// 3: one that glows, a model's
	Surface (2, 4, 0, 0, -1, 0, 0);				// 4: a flare
	for (i=0 ; i<12 ; i++)						// where, its color, what isn't a number as in some of id's, and the way it faces
		((float *)(r.data[SURFACES] + r.size[SURFACES] - 56))[i] = i < 3 ? 10 + i : i < 6 ? 1.0f / (i - 1) : i < 9 ? NAN : i == 11;
	Quad (4, 1, -1, 50, 1);						// 5: a mirror
	Quad (5, 1, 0, 30, 1);						// 6: one with no script
	Quad (7, 1, -1, 20, 1);						// 7: water's top
	Quad (7, 1, -1, 24, 1);						// 8: and one that's only half of what its corners go round
	memset (r.data[INDEXES] + r.size[INDEXES] - 12, 0, 12);

	for (i=0 ; i<8 ; i++)
	{
		L (LEAFS, i < 6 ? -1 : i - 6); L (LEAFS, 0);
		for (j=0 ; j<6 ; j++)
			L (LEAFS, j == 0 && i == 6 ? 256 : j < 3 ? 0 : j == 3 && i != 7 ? 512 : 256);
		L (LEAFS, 0); L (LEAFS, i < 6 ? 0 : 7);
		L (LEAFS, i < 6 ? i : 0); L (LEAFS, i < 6 ? 1 : 6);
	}
	for (i=0 ; i<7 ; i++)
		L (LEAFSURFACES, i);
	for (i=0 ; i<6 ; i++)
		L (LEAFBRUSHES, i);
	for (i=0 ; i<4 ; i++)
	{
		static const float	boxes[4][6] = {{0,0,0,512,256,256}, {300,100,0,364,164,8}, {450,0,0,512,64,64}, {200,200,0,264,256,16}};

		for (j=0 ; j<6 ; j++)
			F (MODELS, boxes[i][j]);
		L (MODELS, 0); L (MODELS, i ? 0 : 9);
		L (MODELS, i ? 5 + i : 0); L (MODELS, i ? 1 : 11);
	}
	for (i=0 ; i<128*128 ; i++)
		Bytes (LIGHTMAPS, (unsigned char[3]){100, 50, 10}, 3);
	for (i=0 ; i<9*5*3 ; i++)					// one each 64, 64 and 128
		Bytes (GRID, (unsigned char[8]){i % 9, 10, 10, 20, 20, 20, 0, 0}, 8);
	L (VIS, 2); L (VIS, 1);
	Bytes (VIS, (unsigned char[2]){3, 3}, 2);

	for (i=0 ; i<LUMPS ; i++)
		total += (r.size[i] + 3) & ~3;
	out = at = calloc (1, total);
	memcpy (out, "IBSP", 4);
	out[4] = 46;
	at += HEADER;
	for (i=0 ; i<LUMPS ; i++)
	{
		j = at - out;
		memcpy (out + 8 + i*8, &j, 4);
		memcpy (out + 12 + i*8, &r.size[i], 4);
		memcpy (at, r.data[i], r.size[i]);
		at += (r.size[i] + 3) & ~3;
	}
	*size = total;
	return out;
}

static void *Load (void *context, const char *name, int *length)
{
	char	*text;

	(void)context;
	if (strcmp (name, "scripts/test.shader"))
		return NULL;
	*length = sizeof(script) - 1;
	text = malloc (sizeof(script));
	memcpy (text, script, sizeof(script));
	return text;
}

static void List (void *context, const char *prefix, const char *suffix, void (*found) (const char *name, void *to), void *to)
{
	(void)context;
	if (!strcmp (prefix, "scripts/") && !strcmp (suffix, ".shader"))
		found ("scripts/test.shader", to);
}

static const q3files_t	files = {Load, List, NULL};
static q3map_t			made;
static char				text[8192];

static const char *Convert (const char *more)
{
	unsigned char	*data;
	size_t			size;
	char			why[160], *made_entities;

	Quake3_Free (&made);
	snprintf (text, sizeof(text), "%s%s", START, more);
	entities = text;
	data = Build (&size);
	if (!Quake3_Convert (data, size, &files, &made, why, sizeof(why)))
	{
		printf ("%s\n", why);
		assert (0);
	}
	free (data);
	made_entities = Quake3_Entities (&made);
	snprintf (text, sizeof(text), "%s", made_entities);
	free (made_entities);
	return text;
}

static int Used (const char *name, mapuse_t use)
{
	int		i;

	for (i=0 ; i<made.report.entities.num ; i++)
		if (made.report.entities.kinds[i].use == use && !strcmp (made.report.entities.kinds[i].name, name))
			return made.report.entities.kinds[i].count;
	return 0;
}

// Whether a real map can be seen from a place: what's under its ground can't
static const unsigned char	*whole;
static int Seen (const float p[3])
{
	const unsigned char	*node, *plane;
	int		num = 0;

	if (!whole)
		return 1;
	while (num >= 0)
	{
		node = whole + Int (whole + 8 + NODES*8) + num*36;
		plane = whole + Int (whole + 8 + PLANES*8) + Int (node)*16;
		num = Int (node + (Float (plane)*p[0] + Float (plane+4)*p[1] + Float (plane+8)*p[2] - Float (plane+12) >= 0 ? 4 : 8));
	}
	return Int (whole + Int (whole + 8 + LEAFS*8) + (-1 - num)*48) != -1;
}

/*
How far what's drawn of a surface is from what's solid there, at the worst of
its triangles' middles.  -1 if it isn't solid at any.  Those the map has
something else over say nothing.  Quake III cuts a curve up for its
collision only until that's within 16 units, and draws it finer.
*/
#define	REACH	24
#define	ALLOWED	16
static float Apart (const q3map_t *map, const q3surface_t *s, int *checked, int *open)
{
	const q3vert_t	*v = map->scene->verts + s->firstvert, *corner[3];
	const unsigned	*index = map->scene->indexes + s->firstindex;
	cquery_t		line;
	ctrace_t		hit;
	float			a[3], b[3], n[3], front[3], back[3], middle, length, from, nearest, worst = -1, off;
	int				i, j;

	for (i=0 ; i+2<s->numindexes ; i+=3)
	{
		for (j=0 ; j<3 ; j++)
			corner[j] = v + index[i+j];
		for (j=0 ; j<3 ; j++)
		{
			a[j] = corner[1]->xyz[j] - corner[0]->xyz[j];
			b[j] = corner[2]->xyz[j] - corner[0]->xyz[j];
		}
		n[0] = a[1]*b[2] - a[2]*b[1];
		n[1] = a[2]*b[0] - a[0]*b[2];
		n[2] = a[0]*b[1] - a[1]*b[0];
		length = sqrtf (n[0]*n[0] + n[1]*n[1] + n[2]*n[2]);
		if (length < 1)
			continue;
		if (n[0]*corner[0]->normal[0] + n[1]*corner[0]->normal[1] + n[2]*corner[0]->normal[2] < 0)
			length = -length;
		for (j=0 ; j<3 ; j++)
		{
			middle = (corner[0]->xyz[j] + corner[1]->xyz[j] + corner[2]->xyz[j]) / 3;
			front[j] = middle + n[j] / length;
			back[j] = middle - n[j] / length;
		}
		if (!Seen (front) && !Seen (back))
			continue;
		memset (&line, 0, sizeof(line));
		line.mask = Collide_Mask (COLLIDE_QUAKE3, CLIP_PLAYER);
		nearest = -1;
		for (from=REACH ; from>=1 ; from/=2)
		{	// from closer too, to be past whatever else is there
			for (j=0 ; j<3 ; j++)
			{
				middle = (corner[0]->xyz[j] + corner[1]->xyz[j] + corner[2]->xyz[j]) / 3;
				line.start[j] = middle + n[j] / length * from;
				line.end[j] = middle - n[j] / length * REACH;
			}
			assert (Collide_TraceWorld (map->world, &line, &hit));
			if (hit.startsolid)
				continue;
			off = hit.fraction == 1 ? 2*REACH : fabsf (hit.fraction * (from + REACH) - from);
			if (nearest < 0 || off < nearest)
				nearest = off;
		}
		if (nearest < 0)
			continue;
		(*checked)++;
		if (nearest > ALLOWED)
		{	// the edge of a flat one can be off sideways instead
			for (j=0 ; j<3 ; j++)
			{
				line.start[j] = line.end[j] = (corner[0]->xyz[j] + corner[1]->xyz[j] + corner[2]->xyz[j]) / 3;
				line.mins[j] = -ALLOWED;
				line.maxs[j] = ALLOWED;
			}
			assert (Collide_TraceWorld (map->world, &line, &hit));
			if (hit.startsolid)
				nearest = ALLOWED;
		}
		if (nearest > REACH)
			(*open)++;
		else if (nearest > worst)
			worst = nearest;
	}
	return worst;
}

// Light from the eight places round a point, with some of them behind a wall
static void CheckGrid (void)
{
	unsigned char	grid[2*2*2*8] = {0};
	q3scene_t	scene = {0};
	float		corners[8][3], all[3], one[3], dir[3], was[3], mid[3] = {32, 32, 64};
	int			i, cell, other;

	assert (!Quake3_LightCorners (&scene, mid, corners, &cell) && cell == -1);
	Quake3_LightPast (&scene, mid, 255, all, one, dir);
	assert (all[0] == 127 && one[0] == 127 && dir[2] == 1);

	scene.grid = grid;
	for (i=0 ; i<3 ; i++)
	{
		scene.gridsize[i] = 2;
		scene.gridstep[i] = i == 2 ? 128 : 64;
	}
	for (i=0 ; i<8 ; i++)
	{	// bright past x 64 and lit from the side, dim before it and lit from above
		grid[i*8] = i & 1 ? 200 : 40;
		grid[i*8 + 3] = 100;
		grid[i*8 + 6] = i & 1 ? 64 : 0;
	}
	grid[6*8] = 0;					// in a wall
	assert (Quake3_LightCorners (&scene, mid, corners, &cell) == (255 & ~(1<<6)));
	assert (corners[5][0] == 64 && corners[5][1] == 0 && corners[5][2] == 128);
	Quake3_LightCorners (&scene, (float[3]){70, 32, 64}, corners, &other);
	assert (other != cell);
	Quake3_LightPast (&scene, mid, 0, all, one, dir);
	Quake3_Light (&scene, mid, was, one, dir);
	assert (all[0] == was[0] && fabsf (all[0] - (4*200 + 3*40) / 7.0f) < 0.1f);
	Quake3_LightPast (&scene, mid, 0xaa, all, one, dir);		// without the bright side
	assert (fabsf (all[0] - 40) < 0.1f && fabsf (one[0] - 100) < 0.1f && dir[2] > 0.99f);
	Quake3_LightPast (&scene, mid, 0x55, all, one, dir);
	assert (fabsf (all[0] - 200) < 0.1f && dir[0] > 0.99f);
	Quake3_LightPast (&scene, mid, 255, all, one, dir);			// with nothing left, as if there were no wall
	assert (all[0] == was[0]);
}

static int BspInt (int lump, int at)
{
	const unsigned char	*bsp = made.bsp;
	int		start, v;

	memcpy (&start, bsp + 4 + lump*8, 4);
	memcpy (&v, bsp + start + at, 4);
	return v;
}

static float BspFloat (int lump, int at)
{
	int		i = BspInt (lump, at);
	float	f;

	memcpy (&f, &i, 4);
	return f;
}

// the top of its water is a face of Quake's, and nothing else is
static void CheckFaces (const q3scene_t *s)
{
	enum {B_PLANES = 1, B_TEXTURES, B_VERTEXES, B_TEXINFO = 6, B_FACES, B_EDGES = 12, B_SURFEDGES, B_MODELS};
	const unsigned char	*bsp = made.bsp;
	float	area = 0, x[4], y[4];
	int		i, j, start, length, plane = BspInt (B_FACES, 0) * 20;

	for (i=0 ; i<s->numsurfaces ; i++)
		assert (s->surfaces[i].face == (i == 7 ? 0 : -1));
	memcpy (&length, bsp + 8 + B_FACES*8, 4);
	assert (length == 28 && BspInt (B_MODELS, 56) == 0 && BspInt (B_MODELS, 60) == 1 && BspInt (B_MODELS, 64 + 60) == 0);
	assert (BspFloat (B_PLANES, plane + 8) == 1 && BspFloat (B_PLANES, plane + 12) == 20 && BspInt (B_PLANES, plane + 16) == 2);
	assert (BspInt (B_FACES, 4) == 0 && BspInt (B_FACES, 12) == 4 && BspInt (B_FACES, 24) == -1);
	memcpy (&start, bsp + 4 + B_TEXTURES*8, 4);
	assert (BspInt (B_TEXTURES, 0) == 1 && !strcmp ((const char *)bsp + start + BspInt (B_TEXTURES, 4), pool == 8 ? "*lava7" : "*water7"));
	assert (fabsf (BspFloat (B_TEXINFO, 0) - 1) < 0.001f && fabsf (BspFloat (B_TEXINFO, 20) - 1) < 0.001f);	// 64 units a picture
	for (i=0 ; i<4 ; i++)
	{
		j = BspInt (B_EDGES, BspInt (B_SURFEDGES, i*4) * 8) * 12;
		x[i] = BspFloat (B_VERTEXES, j);
		y[i] = BspFloat (B_VERTEXES, j + 4);
	}
	for (i=0 ; i<4 ; i++)
		area += x[i] * y[(i+1)&3] - x[(i+1)&3] * y[i];
	assert (area == -2 * 512 * 256);			// clockwise, from over it
}

static void CheckRoom (void)
{
	const q3scene_t	*s;
	float			all[3], one[3], dir[3], worst;
	int				i, checked = 0, open = 0;

	Convert ("");
	s = made.scene;
	assert (!memcmp (made.bsp, "BSP2", 4) && made.world && Collide_Format (made.world) == COLLIDE_QUAKE3);
	assert (made.report.leafs == 2 && made.report.clusters == 2 && made.report.models == 4 && made.report.lightmaps == 1);
	assert (made.report.surfaces == 8 && made.report.patches == 1 && made.report.meshes == 1 && made.report.flares == 1 && made.report.sky == 1);
	assert (made.report.undone == 1 && strstr (made.report.firstundone, "mirror"));
	assert (made.report.missing == 6 && !made.report.badlight);
	assert (s->numsurfaces == 9 && s->numshaders == 8 && s->numlightmaps == 1);
	assert (s->shaders[1].sky && s->shaders[1].cloudheight == 512 && s->shaders[2].cull == Q3CULL_NONE && s->shaders[5].numstages);
	assert (s->numfogs == 3 && made.report.fogs == 3 && !s->fogs[1].opaque && !s->fogs[2].opaque && s->surfaces[0].fog == -1);
	assert (s->fogs[0].opaque == 300 && s->fogs[0].color[0] == 0.5f && s->fogs[0].color[1] == 0.25f && s->fogs[0].color[2] == 1);
	assert (s->fogs[0].numplanes == 6 && s->fogs[0].surface == 5 && s->fogs[0].planes[5][2] == 1 && s->fogs[0].planes[5][3] == 40);
	assert (s->fogs[0].mins[2] == 0 && s->fogs[0].maxs[0] == 512 && s->fogs[0].maxs[2] == 40);
	assert (s->numflares == 1 && s->flares[0].origin[0] == 10 && s->flares[0].origin[2] == 12);
	assert (s->flares[0].color[0] == 0.5f && s->flares[0].color[2] == 0.25f && !s->flares[0].dir[0] && s->flares[0].dir[2] == 1);
	CheckFaces (s);
	assert (s->numliquids == 1 && s->liquids[0].contents == -3 && s->liquids[0].shader == 7 && s->liquids[0].numplanes == 7);
	assert (s->liquids[0].maxs[2] == 20 && s->liquids[0].planes[6][3] == 19.5f);
	assert (s->liquids[0].mins[0] == 100 && s->liquids[0].maxs[0] == 200 && s->liquids[0].maxs[1] == 50 && s->liquids[0].maxs[2] == 20 && s->liquids[0].planes[5][3] == 20);
	assert (s->leafs[1][1] == 6 && s->leafs[2][1] == 6);		// all but the flare, in both
	assert (s->lightmaps[0] == 200 && s->lightmaps[1] == 100 && s->lightmaps[2] == 20);		// four times what's written, 255 being twice a wall's own color

	// the curve: cut the way it bends and left whole along it, within its box
	assert (s->surfaces[1].numverts == 9 * 2 || s->surfaces[1].numverts == 9 * 3);
	assert (s->surfaces[1].mins[0] == 0 && s->surfaces[1].maxs[0] == 128 && s->surfaces[1].maxs[2] == 128 && s->surfaces[1].mins[1] == 64);
	for (i=0 ; i<s->surfaces[1].numverts ; i++)
	{	// a parabola: sqrt(x) + sqrt(z) is the same all along
		const float	*p = s->verts[s->surfaces[1].firstvert + i].xyz;

		assert (fabsf (sqrtf (p[0]) + sqrtf (p[2]) - sqrtf (128)) < 0.01f);
	}
	worst = Apart (&made, &s->surfaces[1], &checked, &open);
	if (!checked || open || worst < 0 || worst > ALLOWED)
	{
		printf ("the curve is %g from what's solid, %d of %d open\n", worst, open, checked);
		assert (0);
	}

	Quake3_Light (s, (float[3]){256, 128, 128}, all, one, dir);
	assert (fabsf (all[0] - 16) < 1 && fabsf (one[0] - 80) < 1 && dir[2] > 0.99f);
	CheckGrid ();
}

// lava's top is a face too, of its own name
static void CheckLava (void)
{
	pool = 8;
	Convert ("");
	assert (made.scene->numliquids == 1 && made.scene->liquids[0].contents == -5);
	CheckFaces (made.scene);
	pool = 32;
}

// what lit it: its light entities, what glows, and its sky's sun
static void CheckLamps (void)
{
	const q3scene_t	*s;
	const maplamp_t	*l;
	float			way[3], color[3], area = 0;
	int				i, glows = 0;

	Convert (
		"{ classname light origin \"256 128 200\" light 200 style 63 _color \"0.5 1 0\" }"
		"{ classname light origin \"100 128 200\" target spot radius 56 style 64 }"
		"{ classname info_notnull targetname spot origin \"100 128 72\" }"
		"{ classname light light 5 }");		// nowhere
	s = made.scene;
	assert (s->numlamps > 2 && !strcmp (s->shaders[2].lightimage, "textures/test/warm") && s->shaders[2].light == 1000);
	assert (s->lamps[0].style == 63 && !s->lamps[1].style);		// one the game has, and one it hasn't
	l = &s->lamps[0];
	assert (l->texture == -1 && l->cone == -1 && l->origin[0] == 256 && fabsf (l->color[0] * 2 - l->color[1]) < 0.01f && !l->color[2]);
	// 200 of light, 100 units above a floor: 7500 * 200 / 100 / 100 of 255, shown four times as bright
	MapLight_Lamp (l, (float[3]){256, 128, 100}, (float[3]){0, 0, 1}, way, color);
	assert (fabsf (color[1] - 600) < 1 && fabsf (color[0] - 300) < 1 && way[2] > 0.999f);
	l = &s->lamps[1];
	assert (l->dir[2] < -0.999f && fabsf (l->cone - 2 / sqrtf (5)) < 0.001f);		// 64 wide by 128 away
	MapLight_Lamp (l, (float[3]){100, 128, 72}, NULL, way, color);
	assert (color[0] > 0);
	MapLight_Lamp (l, (float[3]){190, 128, 72}, NULL, way, color);
	assert (!color[0]);
	for (i=2 ; i<s->numlamps ; i++)
	{
		l = &s->lamps[i];
		assert (l->texture == 2 && fabsf (l->dir[2] - 1) < 0.001f && fabsf (l->origin[2] - 102) < 0.01f && l->cone == -1);
		assert (l->origin[0] > 0 && l->origin[0] < 512 && l->origin[1] > 0 && l->origin[1] < 256);
		area += l->area;
		glows++;
	}
	assert (glows >= 8 && fabsf (area - 512 * 256) < 1);		// in pieces, and all of it
	assert (fabsf (s->sun[0] - 240) < 0.1f && !s->sun[1] && fabsf (s->sun[2] - 320) < 0.1f);
	assert (fabsf (s->sundir[0]) < 0.001f && fabsf (s->sundir[1] - sqrtf (0.75f)) < 0.001f && fabsf (s->sundir[2] - 0.5f) < 0.001f);
}

// what a mirror and a camera's portal show, by the entity nearest: the surface's at 50, facing up
static void CheckPortals (void)
{
	const q3portal_t	*p;

	Convert ("");
	assert (made.scene->shaders[4].portal && made.scene->shaders[4].sort == Q3SORT_PORTAL && !made.scene->numportals);	// nothing says what
	Convert ("{ classname misc_portal_surface origin \"100 100 200\" }");
	assert (!made.scene->numportals);		// too far from it
	Convert ("{ classname misc_portal_surface origin \"100 100 60\" }");
	p = made.scene->portals;
	assert (made.scene->numportals == 1 && p->surface == 5 && p->mirror && p->origin[2] == 50 && p->normal[2] == 1 && p->camera[0] == 100 && p->camera[2] == 50 && !p->range);
	Convert ("{ classname misc_portal_surface origin \"100 100 40\" target eye }{ classname misc_portal_camera targetname eye origin \"10 20 30\" target aim roll 90 spawnflags 1 }"
		"{ classname target_position targetname aim origin \"10 -20 30\" }");
	p = made.scene->portals;
	assert (made.scene->numportals == 1 && !p->mirror && p->camera[1] == 20 && p->dir[1] == -1 && !p->dir[0] && p->roll == 90 && p->turns > 0 && p->sways && p->range == 100);
	Convert ("{ classname misc_portal_surface origin \"100 100 40\" target eye }{ classname misc_portal_camera targetname eye origin \"10 20 30\" angle 180 spawnflags 4 }");
	p = made.scene->portals;
	assert (made.scene->numportals == 1 && fabsf (p->dir[0] + 1) < 0.001f && fabsf (p->dir[1]) < 0.001f && !p->roll && !p->turns && !p->sways);
	Convert ("{ classname misc_portal_surface origin \"100 100 40\" target nowhere }");
	assert (!made.scene->numportals);
}

static void CheckEntities (void)
{
	const char	*e = Convert (
		"{ classname target_position targetname up origin \"332 132 200\" }"
		"{ classname trigger_push model *1 target up }"
		"{ classname trigger_push model *1 target nowhere }"
		"{ classname misc_teleporter_dest targetname out origin \"60 60 100\" angle 45 }"
		"{ classname trigger_teleport model *2 target out }"
		"{ classname trigger_hurt model *3 dmg 1000 }"
		"{ classname item_quad origin \"400 200 120\" spawnflags 1 }"
		"{ classname weapon_railgun origin \"400 60 30\" }"
		"{ classname item_armor_body origin \"200 60 30\" notfree 1 }"
		"{ classname item_haste origin \"300 60 60\" }"
		"{ classname team_CTF_redflag origin \"200 60 30\" }");
	const char	*pad = strstr (e, "trigger_push"), *quad = strstr (e, "item_artifact_super_damage");
	float		v[3], speed, angles[3];

	assert (made.report.pads == 1 && Used ("trigger_push", MAPENT_USED) == 1 && Used ("trigger_push", MAPENT_LEFT) == 1);
	// 196 up under 800 is 560 a second, a tenth of it here, and straight up
	assert (pad && sscanf (strstr (pad, "\"speed\""), "\"speed\" \"%f\"", &speed) == 1 && fabsf (speed - 56) < 0.1f);
	assert (sscanf (strstr (pad, "\"angles\""), "\"angles\" \"%f %f %f\"", &angles[0], &angles[1], &angles[2]) == 3 && fabsf (angles[0] + 90) < 0.1f);
	assert (strstr (e, "\"info_teleport_destination\"\n\"targetname\" \"out\"") && strstr (e, "\"origin\" \"60 60 74\""));
	assert (strstr (e, "\"trigger_hurt\"\n\"dmg\" \"10000\""));
	assert (quad && strstr (quad, "\"_floats\" \"1\""));
	assert (strstr (e, "weapon_") == NULL || Used ("weapon_railgun", MAPENT_USED) == 1);
	assert (strstr (e, "\"_q3\" \"weapon_railgun\"") && strstr (e, "\"_q3\" \"item_quad\""));		// what each is in its own game
	assert (strstr (e, "\"q3_pickup\"") && strstr (e, "\"_q3\" \"item_haste\""));				// and one Quake has nothing like
	assert (Used ("item_armor_body", MAPENT_LEFT) == 1 && Used ("team_CTF_redflag", MAPENT_LEFT) == 1);
	assert (strstr (e, "\"info_player_start\""));			// Quake can't do without one

	assert (Quake3_Launch ((float[3]){0, 0, 0}, (float[3]){100, -50, 100}, 800, v));
	assert (fabsf (v[0] - 200) < 0.01f && fabsf (v[1] + 100) < 0.01f && fabsf (v[2] - 400) < 0.01f);
	assert (!Quake3_Launch ((float[3]){0, 0, 100}, (float[3]){100, 0, 100}, 800, v));
	assert (!Quake3_Launch ((float[3]){0, 0, 0}, (float[3]){0, 0, 100}, 0, v));
}

static void CheckShaders (void)
{
	q3shader_t	s;
	float		st[2] = {0.25f, 0.5f};
	q3wave_t	saw = {Q3F_SAWTOOTH, 1, 2, 0, 1};

	assert (Q3Shader_Find (script, "TEXTURES/test/WALL", &s) && s.numstages == 2 && s.stages[0].numtcmods == 0 && !s.undone[0]);
	assert (Q3Shader_Find (script, "textures/test/sky", &s) && s.sky && s.stages[0].numtcmods == 1);
	Q3Shader_Move (&s.stages[0], 5, (float[3]){0, 0, 0}, st);
	assert (fabsf (st[0] - floorf (st[0]) - 0.75f) < 0.001f && st[1] == 0.5f);
	assert (!Q3Shader_Find (script, "textures/test", &s) && !Q3Shader_Find ("", "x", &s));
	assert (fabsf (Q3Shader_Wave (&saw, 0.25f) - 1.5f) < 0.01f);
	// cut off anywhere, or nothing but noise, it still ends
	{
		char	cut[sizeof(script)];
		size_t	i;

		for (i=0 ; i<sizeof(script) ; i++)
		{
			memcpy (cut, script, i);
			cut[i] = 0;
			Q3Shader_Find (cut, "textures/test/mirror", &s);
			Q3Shader_Find (cut, "textures/test/glow", &s);
		}
	}
}

static void Refused (const char *says, const char *start, int lump, int at, int value)
{
	unsigned char	*data;
	size_t			size;
	q3map_t			m;
	char			why[160];

	entities = start;
	data = Build (&size);
	if (lump >= 0)
		memcpy (data + (lump < LUMPS ? Int (data + 8 + lump*8) : 0) + at, &value, 4);
	assert (!Quake3_Convert (data, size, &files, &m, why, sizeof(why)));
	if (!strstr (why, says))
	{
		printf ("said \"%s\", not \"%s\"\n", why, says);
		assert (0);
	}
	Quake3_Free (&m);
	free (data);
	entities = START;
}

// Damaged everywhere in turn: refused or made into something, but never past the end of anything
static void CheckDamage (void)
{
	static const unsigned char	values[] = {0, 1, 3, 0x7f, 0x80, 0xff};
	unsigned char	*data, *copy;
	size_t			size, i, j, light, vis;
	q3map_t			m;
	char			why[160];
	int				good = 0, refused = 0;

	entities = START "{ classname target_position targetname up origin \"332 132 200\" }{ classname trigger_push model *1 target up }{ classname func_door model *2 }";
	data = Build (&size);
	light = Int (data + 8 + LIGHTMAPS*8);
	vis = Int (data + 8 + VIS*8);
	copy = malloc (size);
	memcpy (copy, data, size);
	for (i=0 ; i<size ; i+=i > light && i < vis ? 997 : 1)
		for (j=0 ; j<sizeof(values) ; j++)
		{
			copy[i] = values[j];
			why[0] = 0;
			if (Quake3_Convert (copy, size, i & 1 ? &files : NULL, &m, why, sizeof(why)))
				good++;
			else
			{
				assert (why[0]);
				refused++;
			}
			Quake3_Free (&m);
			copy[i] = data[i];
		}
	for (i=0 ; i<size ; i+=i < HEADER ? 1 : 211)
	{
		unsigned char	*cut = malloc (i + 1);		// exactly as long as it says, for a sanitizer

		memcpy (cut, data, i);
		if (Quake3_Convert (cut, i, &files, &m, why, sizeof(why)))
			assert (0);
		Quake3_Free (&m);
		free (cut);
	}
	assert (good && refused);
	free (copy);
	free (data);
	entities = START;
}

static int CompareFile (const char *path)
{
	FILE			*f = fopen (path, "rb");
	unsigned char	*data, *in;
	long			size;
	q3map_t			m;
	char			why[160];
	float			worst = 0, off;
	int				i, curves = 0, solid = 0, checked = 0, open = 0, far = 0, nochecked, noopen;

	if (!f || fseek (f, 0, SEEK_END) || (size = ftell (f)) < 1 || fseek (f, 0, SEEK_SET))
	{
		printf ("%s: can't read it\n", path);
		return 1;
	}
	data = malloc (size);
	if (fread (data, 1, size, f) != (size_t)size || !Quake3_Convert (data, size, &files, &m, why, sizeof(why)))
	{
		printf ("%s: refused\n", path);
		return 1;
	}
	fclose (f);
	whole = data;
	for (i=0 ; i<m.scene->numsurfaces ; i++)
	{
		in = data + Int (data + 8 + SURFACES*8) + i*104;
		if (Int (in + 8) != 2 || !m.scene->surfaces[i].numindexes)
			continue;
		curves++;
		if (!(Int (data + Int (data + 8 + SHADERS*8) + Int (in)*72 + 68) & SOLID))
			continue;
		solid++;
		nochecked = noopen = 0;
		off = Apart (&m, &m.scene->surfaces[i], &nochecked, &noopen);
		checked += nochecked;
		open += noopen;
		far += off > ALLOWED;
		if (off > worst)
			worst = off;
	}
	printf ("%s: %d curves drawn, %d solid; %d places compared, %d not solid within %d; %d curves over %d units off, the worst %.2f\n",
		path, curves, solid, checked, open, REACH, far, ALLOWED, worst);
	Quake3_Free (&m);
	whole = NULL;
	free (data);
	return open || far;
}

int main (int argc, char **argv)
{
	int		i, bad = 0;

	setvbuf (stdout, NULL, _IONBF, 0);
	if (argc > 1)
	{
		for (i=1 ; i<argc ; i++)
			bad |= CompareFile (argv[i]);
		return bad;
	}
	CheckRoom ();
	CheckLava ();
	CheckPortals ();
	CheckLamps ();
	CheckEntities ();
	Quake3_Free (&made);
	CheckShaders ();
	Refused ("nowhere for a player to start", "{ classname worldspawn }", -1, 0, 0);
	Refused ("no worldspawn", "{ classname info_player_deathmatch origin \"1 2 3\" }", -1, 0, 0);
	Refused ("not a Quake III map", START, LUMPS, 4, 47);
	Refused ("a broken curve", START, VERTS, 5*44, 0x7fc00000);
	Refused ("a broken surface", START, SURFACES, 12, 1000);
	Refused ("broken visibility", START, VIS, 0, 9);
	CheckDamage ();
	printf ("Quake III maps: passed\n");
	return 0;
}
