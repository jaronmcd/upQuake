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
// map_quake2.c -- checks Quake II maps made into Quake's, with a generated one: no game data
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../map_quake2.h"

/*
A room 256 on a side, water to 64, sky over it.  One wall animates, one has no
light, and one is the tools' own.  A lift is a single leaf.
*/
#define	LIGHT	1
#define	SKY		4
#define	WARP	8
#define	TRANS33	16
#define	NODRAW	128
#define	LUMPS	19
#define	HEADER	(8 + LUMPS*8)

typedef struct
{
	unsigned char	data[LUMPS][60000];
	int				size[LUMPS];
} room_t;

static room_t	r;
static int		glass, notexture, damaged, comb;

static void Bytes (int lump, const void *data, int size) { memcpy (r.data[lump] + r.size[lump], data, size); r.size[lump] += size; }
static void L (int lump, int v) { Bytes (lump, &v, 4); }
static void W (int lump, int v) { short s = v; Bytes (lump, &s, 2); }
static void F (int lump, float v) { Bytes (lump, &v, 4); }

static const char	*entities =
	"{\n\"classname\" \"worldspawn\"\n\"message\" \"A room\"\n\"sky\" \"unit9_\"\n}\n"
	"{ \"classname\" \"info_player_deathmatch\" \"origin\" \"128 128 100\" \"angle\" \"90\" \"spawnflags\" \"1792\" }\n"
	"{ \"classname\" \"func_plat\" \"model\" \"*1\" }\n"
	"{ \"classname\" \"light\" \"origin\" \"1 2 3\" \"light\" \"200\" \"_color\" \".25 .5 0\" \"style\" \"3\" \"target\" \"none\" \"angle\" \"-1\" }\n"
	"{ \"classname\" \"item_quad\" \"origin\" \"1 2 3\" }\n";

static void Face (int plane, int back, const float points[4][3], int texinfo, int lightofs, int style)
{
	int		i, v = r.size[2] / 12, e = r.size[11] / 4;

	W (6, plane); W (6, back); L (6, r.size[12] / 4); W (6, 4); W (6, texinfo);
	Bytes (6, (unsigned char[4]){style, 255, 255, 255}, 4); L (6, lightofs);
	for (i=0 ; i<4 ; i++)
	{
		Bytes (2, points[i], 12);
		W (11, v + i); W (11, v + (i + 1) % 4);
		L (12, e + i);
	}
}

// the floor as a comb of sharp teeth, nearly all its sides crossing its middle
#define	COMB	60
static void Comb (float points[COMB][3])
{
	int		i;

	memset (points, 0, COMB * sizeof(*points));
	points[1][1] = 256;
	for (i=0 ; i<COMB-2 ; i++)
	{
		points[i+2][0] = i & 1 ? 8 : 256;
		points[i+2][1] = 252 - i*4;
	}
}

static void CombFace (int plane, int texinfo)
{
	float	points[COMB][3];
	int		i, v = r.size[2] / 12, e = r.size[11] / 4;

	Comb (points);
	W (6, plane); W (6, 0); L (6, r.size[12] / 4); W (6, COMB); W (6, texinfo);
	Bytes (6, (unsigned char[4]){0, 255, 255, 255}, 4); L (6, 0);
	for (i=0 ; i<COMB ; i++)
	{
		Bytes (2, points[i], 12);
		W (11, v + i); W (11, v + (i + 1) % COMB);
		L (12, e + i);
	}
}

static void Texinfo (int up, int flags, const char *name, int next)
{
	char	path[32] = "";

	F (5, up == 0 ? 0 : 1); F (5, up == 0 ? 1 : 0); F (5, 0); F (5, 0);
	F (5, 0); F (5, up == 2 ? 1 : 0); F (5, up == 2 ? 0 : 1); F (5, 0);
	L (5, flags); L (5, flags & LIGHT ? 1000 : 0);
	strcpy (path, name);
	Bytes (5, path, 32);
	L (5, next);
}

static unsigned char *Build (size_t *size)
{
	static const float	dists[7] = {0, 256, 0, 256, 0, 256, 64};
	static const int	axes[7] = {0, 0, 1, 1, 2, 2, 2};
	unsigned char		*out, *at;
	int					i, j, k, sample = 17*17*3;
	size_t				total = HEADER;

	memset (&r, 0, sizeof(r));
	Bytes (0, entities, strlen (entities) + 1);
	for (i=0 ; i<14 ; i++)
	{
		for (j=0 ; j<3 ; j++)
			F (1, j == axes[i/2] ? (i & 1 ? -1 : 1) : 0);
		F (1, i & 1 ? -dists[i/2] : dists[i/2]);
		L (1, axes[i/2]);				// as Quake II has it, the same for one that faces down
	}
	Bytes (2, (float[3]){0, 0, 0}, 12);	// edge 0 is never used
	W (11, 0); W (11, 0);

	Texinfo (0, 0, "e1u1/wall", 0);						// 0
	Texinfo (1, 0, "E1U1/Blink1", 2);					// 1, 2
	Texinfo (1, 0, "e1u1/blink2", 1);
	Texinfo (2, LIGHT, "e1u1/sky_floor", 0);				// 3: a floor, whatever it's called
	Texinfo (2, SKY|NODRAW, "e1u1/sky1", 0);			// 4
	Texinfo (2, WARP|TRANS33, "e1u1/drink", 0);			// 5
	Texinfo (0, NODRAW, "e1u1/trigger", 0);				// 6
	Texinfo (0, glass ? TRANS33 : 0, "e1u1/wall", 0);	// 7

	Face (0, 0, (float[4][3]){{0,0,0}, {0,0,256}, {0,256,256}, {0,256,0}}, 0, 0, 0);
	Face (0, 0, (float[4][3]){{0,0,0}, {0,0,9}, {0,9,9}, {0,9,0}}, 6, -1, 0);
	Face (2, 1, (float[4][3]){{256,0,0}, {256,256,0}, {256,256,256}, {256,0,256}}, 7, -1, 0);
	Face (4, 0, (float[4][3]){{0,0,0}, {256,0,0}, {256,0,256}, {0,0,256}}, 1, sample, 33);
	Face (6, 1, (float[4][3]){{0,256,0}, {0,256,256}, {256,256,256}, {256,256,0}}, 1, sample, 0);
	if (comb)
		CombFace (8, 3);
	else
		Face (8, 0, (float[4][3]){{0,0,0}, {0,256,0}, {256,256,0}, {256,0,0}}, 3, 0, 0);
	Face (10, 1, (float[4][3]){{0,0,256}, {256,0,256}, {256,256,256}, {0,256,256}}, 4, 0, 0);
	Face (12, 0, (float[4][3]){{0,0,64}, {0,256,64}, {256,256,64}, {256,0,64}}, 5, 0, 0);
	Face (12, 1, (float[4][3]){{0,0,64}, {256,0,64}, {256,256,64}, {0,256,64}}, 5, 0, 0);
	Face (0, 0, (float[4][3]){{0,0,0}, {0,0,128}, {0,64,128}, {0,64,0}}, 0, 0, 0);		// the lift's
	for (i=0 ; i<17*17 ; i++)
		Bytes (7, (unsigned char[3]){200, 100, 50}, 3);
	for (i=0 ; i<17*17 ; i++)
		Bytes (7, (unsigned char[3]){i & 255, 0, 255}, 3);

	// each plane parts one wall from the rest, then the last the air from the water
	for (i=0 ; i<7 ; i++)
	{
		static const int	first[7] = {0, 2, 3, 4, 5, 6, 7}, num[7] = {2, 1, 1, 1, 1, 1, 2};
		int		solid = -1 - (i + 1), rest = i == 5 ? 6 : i + 1;

		L (4, i * 2);
		if (i == 6)
		{
			L (4, -1 - 7); L (4, -1 - 8);
		}
		else
		{
			L (4, i & 1 ? solid : rest); L (4, i & 1 ? rest : solid);
		}
		for (j=0 ; j<6 ; j++)
			W (4, j < 3 ? 0 : 256);
		W (4, first[i]); W (4, num[i]);
	}
	for (i=0 ; i<10 ; i++)		// 0 to 6 solid, air, water, the lift's
	{
		L (8, i == 7 ? 0 : i == 8 ? 32 : glass && i == 2 ? 2 : 1);
		W (8, i == 7 ? 0 : i == 8 ? 1 : -1); W (8, 0);
		for (j=0 ; j<6 ; j++)
			W (8, j < 3 ? 0 : 256);
		W (8, i == 8 ? 4 : 0); W (8, i == 7 ? 8 : i == 8 ? 3 : 0);
		W (8, i == 1 ? 1 : i == 5 ? 2 : 0); W (8, i == 8 || i == 1 || i == 5);
	}
	for (i=0 ; i<8 ; i++)
		W (9, i);					// the air's, with the one that isn't drawn; the water's from 4
	W (10, 0); W (10, 1); W (10, 2);
	for (i=0 ; i<2 ; i++)
	{
		for (j=0 ; j<6 ; j++)
			F (13, j < 3 ? 0 : i ? 128 : 256);
		F (13, 0); F (13, 0); F (13, 0);
		L (13, i ? -1 - 9 : 0); L (13, i ? 9 : 0); L (13, i ? 1 : 9);
	}
	L (14, 0); L (14, 6); L (14, 32);
	L (14, 6); L (14, 1); L (14, 1);		// one wall's, and the floor
	L (14, 7); L (14, 1); L (14, 1);
	for (i=0 ; i<6 ; i++)
	{
		static const int	sides[6] = {2, 1, 6, 5, 12, 9};

		W (15, sides[i]); W (15, 5);
	}
	W (15, 0); W (15, 0);
	W (15, 8); W (15, 3);
	L (17, 0); L (17, 0);
	L (18, 0); L (18, 0);
	L (3, 9);					// two used, but nine make a row two bytes
	for (i=0 ; i<18 ; i++)
		L (3, i < 2 ? 76 : 79);
	Bytes (3, (unsigned char[6]){3, 0, 1, 2, 0, 1}, 6);	// the air sees the water, which sees only itself

	for (i=0 ; i<LUMPS ; i++)
		total += i == 3 ? r.size[i] : (r.size[i] + 3) & ~3;
	out = at = calloc (1, total);
	memcpy (out, "IBSP", 4);
	out[4] = 38;
	at += HEADER;
	for (k=0 ; k<LUMPS ; k++)
	{
		i = (k + 4) % LUMPS;		// visibility last, for a sanitizer to see a row that runs on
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
	unsigned char	*wal;
	int				i, header[6] = {16, 32, 100, 100 + 512, 100 + 640, 100 + 672};

	assert (context == &r);
	assert (damaged || (!strncmp (name, "textures/e1u1/", 14) && !strstr (name, "sky1") && !strstr (name, "trigger")));
	if (notexture && strstr (name, "blink2"))
		return NULL;
	*length = 100 + 680;
	wal = calloc (1, *length);
	memcpy (wal + 32, header, 24);
	for (i=100 ; i<*length ; i++)
		wal[i] = i < 612 ? 7 : 9;
	return wal;
}

static int Int (const unsigned char *p)
{
	int		v;

	memcpy (&v, p, 4);
	return v;
}

static const unsigned char *Out (const q2map_t *m, int lump, int *size)
{
	const unsigned char	*b = m->bsp;

	*size = Int (b + 8 + lump*8);
	assert (Int (b + 4 + lump*8) >= 124 && Int (b + 4 + lump*8) + *size <= m->bsplen);
	return b + Int (b + 4 + lump*8);
}

static void CheckRoom (void)
{
	const unsigned char	*faces, *leafs, *nodes, *tex, *vis, *models, *marks, *light, *planes;
	const char			*ents;
	unsigned char		*data;
	q2map_t				m;
	char				why[160];
	float				p[3] = {128, 128, 100};
	size_t				size;
	int					i, n, k, contents, air = 0, water = 0, sky = 0;

	data = Build (&size);
	if (!Quake2_Convert (data, size, Load, &r, &m, why, sizeof(why)))
	{
		printf ("%s\n", why);
		assert (0);
	}
	free (data);			// nothing of it is kept
	assert (!memcmp (m.bsp, "BSP2", 4));
	assert (m.report.faces == 9 && m.report.hidden == 1 && m.report.lit == 6 && m.report.sky == 1 && m.report.liquid == 2);
	assert (m.report.switched == 1 && m.report.animated == 2 && !m.report.glass && !m.report.missing);
	assert (!strcmp (m.report.skybox, "unit9_") && m.report.models == 2 && m.report.entities.num == 5);
	assert (Collide_WorldContents (m.world, p, &contents) && !contents);

	// the solid is all leaf 0 but the sky's, and the world's come first
	leafs = Out (&m, 10, &n);
	assert (n == 4 * 44 && Int (leafs) == -2);
	for (i=1 ; i<n/44 ; i++)
	{
		k = Int (leafs + i*44);
		if (k == -1) air = i;
		if (k == -3) water = i;
		if (k == -6) sky = i;
	}
	assert (air && water && sky);
	marks = Out (&m, 11, &n);
	assert (Int (leafs + air*44 + 36) == 7);		// one of its eight isn't drawn
	for (i=0 ; i<n/4 ; i++)
		assert (Int (marks + i*4) < 9);

	vis = Out (&m, 4, &n);
	i = Int (leafs + air*44 + 4);
	assert (i >= 0 && vis[i] == ((1 << (air-1)) | (1 << (water-1))));
	i = Int (leafs + water*44 + 4);
	assert (i >= 0 && vis[i] == 1 << (water-1));
	assert (Int (leafs + sky*44 + 4) == -1);

	nodes = Out (&m, 5, &n);
	assert (n == 8 * 44);
	assert (Int (nodes + 36) == 0 && Int (nodes + 40) == 1 && Int (nodes + 44 + 36) == 1);
	assert (Int (nodes + 4) == 1 && Int (nodes + 8) == -1);
	assert (Int (nodes + 5*44 + 4) == -1 - sky);
	models = Out (&m, 14, &n);
	assert (n == 128 && Int (models + 52) == 3 && Int (models + 60) == 8);
	assert (Int (models + 64 + 36) == 7 && Int (models + 64 + 56) == 8 && Int (models + 64 + 60) == 1);
	assert (Int (nodes + 7*44 + 4) == -1 && Int (nodes + 7*44 + 8) == -1);

	planes = Out (&m, 1, &n);
	for (i=0 ; i<14 ; i++)
		assert (Int (planes + i*20 + 16) == Int (r.data[1] + i*20 + 16) + (i & 1 ? 3 : 0));

	// its light: grey beside the same in color; white where there was none
	faces = Out (&m, 7, &n);
	light = Out (&m, 8, &k);
	assert (n == 9 * 28 && m.rgblen == k * 3);
	i = Int (faces + 24);
	assert (m.rgb[i*3] == 200 && m.rgb[i*3+1] == 100 && m.rgb[i*3+2] == 50 && light[i] > 100 && light[i] < 140);
	i = Int (faces + 28 + 24);
	assert (light[i] == 255 && light[i + 17*17 - 1] == 255 && m.rgb[i*3+1] == 255 && faces[28 + 20] == 0);
	i = Int (faces + 2*28 + 24);
	assert (m.rgb[(i+5)*3] == 5 && m.rgb[(i+5)*3+2] == 255 && faces[2*28 + 20] == 33);
	assert (Int (faces + 5*28 + 24) == -1 && Int (faces + 6*28 + 24) == -1);

	// what lit it: its glowing floor in four, and a lamp that shines up
	assert (m.numlamps == 5 && m.numlamptextures == 1 && !strcmp (m.lamptextures[0], "e1u1/sky_floor"));
	for (i=k=n=0 ; i<5 ; i++)
	{
		const maplamp_t	*l = &m.lamps[i];

		assert (l->kind == LAMP_PLAIN);
		assert (l->dir[2] == 1 && !l->dir[0] && !l->dir[1]);
		if (l->texture < 0)
		{
			assert (l->color[0] == 100 && l->color[1] == 200 && !l->color[2] && l->style == 3 && !l->area);
			assert (l->origin[0] == 1 && l->origin[2] == 3 && l->cone > 0.98f && l->cone < 0.99f);
			n++;
			continue;
		}
		assert (l->texture == 0 && l->area == 128*128 && l->origin[2] == 2 && l->cone == -1 && l->color[0] == 400);
		k |= 1 << ((l->origin[0] == 192) + 2 * (l->origin[1] == 192));
	}
	assert (n == 1 && k == 15);

	// textures: once each, named as Quake would, frames linked
	tex = Out (&m, 2, &n);
	assert (Int (tex) == m.numtextures);
	for (i=k=0 ; i<m.numtextures ; i++)
	{
		const char	*name = (const char *)tex + Int (tex + 4 + i*4);

		if (Int (tex + 4 + i*4) < 0)
			continue;				// the tools' own
		k++;
		if (!strcmp (name, "blink1"))
			assert (!strcmp ((const char *)tex + Int (tex + 4 + m.next[i]*4), "blink2") && m.next[m.next[i]] == i);
		else if (!strcmp (name, "blink2"))
			assert (m.next[i] >= 0);
		else if (!strcmp (name, "sky"))
			assert (Int ((unsigned char *)name + 16) == 256);
		else
			assert ((!strcmp (name, "wall") || !strcmp (name, "_sky_floor") || !strcmp (name, "*water_drink")) && m.next[i] < 0);
		if (strcmp (name, "sky"))
			assert (Int ((unsigned char *)name + 16) == 16 && name[40] == 7 && name[40 + 512] == 9);
	}
	assert (k == 6);

	ents = (const char *)Out (&m, 0, &n);
	assert (!ents[n-1] && strstr (ents, "\"_sky\" \"q2:unit9_\"") && strstr (ents, "\"message\" \"A room\""));
	assert (strstr (ents, "\"spawnflags\" \"1792\"\n\"origin\" \"128 128 100\"\n\"angle\" \"90\""));
	// down in its shaft: 128 high and a unit wider all round, less a lip of 8
	assert (strstr (ents, "\"func_plat\"\n\"height\" \"122\"\n\"model\" \"*1\"\n\"speed\" \"200\""));
	assert (strstr (ents, "super_damage") && !strstr (ents, "light"));		// moved in from the corner
	Quake2_Free (&m);
	assert (!m.bsp && !m.world);
}

// The room with other entities, and what becomes of them
static q2map_t	made;

static const char *Entities (const char *text)
{
	static char		all[4096];
	unsigned char	*data;
	char			why[160];
	size_t			size;
	int				n;

	Quake2_Free (&made);
	snprintf (all, sizeof(all), "{classname worldspawn }\n{classname info_player_start origin \"128 128 100\" }\n%s", text);
	entities = all;
	data = Build (&size);
	if (!Quake2_Convert (data, size, Load, &r, &made, why, sizeof(why)))
	{
		printf ("%s\n", why);
		assert (0);
	}
	free (data);
	return (const char *)Out (&made, 0, &n);
}

static int Used (const char *name, mapuse_t use)
{
	int		i;

	for (i=0 ; i<made.report.entities.num ; i++)
		if (made.report.entities.kinds[i].use == use && !strcmp (made.report.entities.kinds[i].name, name))
			return made.report.entities.kinds[i].count;
	return 0;
}

#define	TRAIN	"{classname func_train model *1 target a }\n"
#define	A		"{classname path_corner targetname a target b origin \"10 20 30\" wait 2 }\n"
#define	B		"{classname path_corner targetname b target a origin \"50 20 30\" }\n"

static void CheckEntities (void)
{
	const char	*was = entities, *e;
	char		text[400];
	int			i;
	static const char	*stuck[] = {
		TRAIN,																// no corner at all
		TRAIN A,															// one that leads nowhere
		TRAIN A "{classname path_corner targetname b origin \"1 2 3\" }",	// a last one
		TRAIN A "{classname path_corner targetname b target a }",			// one that's nowhere
		TRAIN A "{classname path_corner targetname b target a origin \"1 2 3\" spawnflags 1 }",	// a jump
		TRAIN A "{classname trigger_relay targetname b target a }" B,		// something else by its name
		TRAIN A B "{classname trigger_relay killtarget b }",				// one that may go
	};

	// a train goes round, from corners every skill has
	e = Entities (TRAIN A "{classname path_corner targetname b target a origin \"1 2 3\" spawnflags 2048 }");
	assert (Used ("func_train", MAPENT_USED) == 1 && Used ("path_corner", MAPENT_USED) == 2);
	assert (strstr (e, "\"func_train\"\n\"model\" \"*1\"\n\"speed\" \"100\"\n\"target\" \"a\""));
	assert (strstr (e, "\"wait\" \"2\"") && !strstr (e, "spawnflags"));
	for (i=0 ; i<(int)(sizeof(stuck)/sizeof(stuck[0])) ; i++)
	{
		e = Entities (stuck[i]);
		assert (Used ("func_train", MAPENT_STILL) == 1 && strstr (e, "func_wall") && !strstr (e, "func_train"));
		assert (!i || strstr (e, "\"origin\" \"11 21 31\""));		// at its first, all the same
	}
	// named, it waits, unless it's to have started
	assert (strstr (Entities ("{classname func_train model *1 target a targetname go }" A B), "\"go\""));
	assert (!strstr (Entities ("{classname func_train model *1 target a targetname go spawnflags 1 }" A B), "\"go\""));

	// sounds Quake has one like, if they're looped and nothing starts them
	e = Entities ("{classname target_speaker noise world/drip_amb.wav spawnflags 1 origin \"1 2 3\" }"
		"{classname target_speaker noise world/wind2.wav spawnflags 1 origin \"4 5 6\" }");
	assert (Used ("target_speaker", MAPENT_USED) == 2 && strstr (e, "\"ambient_drip\"\n\"origin\" \"1 2 3\"") && strstr (e, "ambient_suck_wind"));
	e = Entities ("{classname target_speaker noise world/drip_amb.wav origin \"1 2 3\" }"
		"{classname target_speaker noise world/wind2.wav spawnflags 1 targetname x origin \"1 2 3\" }"
		"{classname target_speaker noise world/amb7.wav spawnflags 1 origin \"1 2 3\" }");
	assert (Used ("target_speaker", MAPENT_LEFT) == 3 && !strstr (e, "ambient_"));

	// Only exact inline model names are precached.
	e = Entities ("{classname func_button model *1junk }{classname trigger_push model *01 }");
	assert (Used ("func_button", MAPENT_LEFT) && Used ("trigger_push", MAPENT_LEFT));

	// a door's flags: Quake's 8 and 16 are keys
	e = Entities ("{classname func_door model *1 angle -1 spawnflags 2361 }");
	assert (Used ("func_door", MAPENT_USED) == 1 && strstr (e, "\"spawnflags\" \"2337\"") && strstr (e, "\"angle\" \"-1\""));
	// two in one place are one.  With one of them called from elsewhere, they can't be.
	assert (Entities ("{classname func_door model *1 }{classname func_door model *1 }") && Used ("func_door", MAPENT_USED) == 2);
	assert (Entities ("{classname func_door model *1 }{classname func_door model *1 targetname x }")
		&& Used ("func_door", MAPENT_STILL) == 2);
	e = Entities ("{classname func_door model *1 targetname x }{classname func_door model *1 targetname x }");
	assert (Used ("func_door", MAPENT_USED) == 2 && strstr (e, "\"spawnflags\" \"4\""));
	assert (strstr (Entities ("{classname func_button model *1 target x }"), "\"wait\" \"3\""));

	// triggers, but not those that start off
	e = Entities ("{classname trigger_multiple model *1 target x }{classname trigger_multiple model *1 spawnflags 4 }"
		"{classname trigger_hurt model *1 dmg 7 }{classname trigger_hurt model *1 spawnflags 16 dmg 9 }{classname trigger_hurt model *1 spawnflags 1 }"
		"{classname trigger_push model *1 angles \"-90 0 0\" speed 80 }{classname trigger_push }{classname trigger_relay target x delay 2 }");
	assert (Used ("trigger_multiple", MAPENT_USED) == 1 && Used ("trigger_multiple", MAPENT_LEFT) == 1);
	assert (Used ("trigger_hurt", MAPENT_USED) == 2 && Used ("trigger_hurt", MAPENT_LEFT) == 1);
	assert (Used ("trigger_push", MAPENT_USED) == 1 && Used ("trigger_push", MAPENT_LEFT) == 1);
	assert (strstr (e, "\"dmg\" \"70\"") && strstr (e, "\"dmg\" \"9\"") && strstr (e, "\"angles\" \"-90 0 0\"") && strstr (e, "\"delay\" \"2\""));

	// a teleporter with somewhere to go, and one without
	e = Entities ("{classname misc_teleporter target t origin \"100 100 90\" }{classname misc_teleporter target u origin \"1 2 3\" }"
		"{classname misc_teleporter_dest targetname t origin \"50 60 90\" angle 45 angles \"nan 3 4\" }");
	assert (Used ("misc_teleporter", MAPENT_USED) == 1 && Used ("misc_teleporter", MAPENT_LEFT) == 1);
	assert (strstr (e, "\"trigger_teleport\"\n\"target\" \"t\"\n\"origin\" \"100 100 106\""));
	assert (strstr (e, "\"angles\" \"0 45 0\"\n\"origin\" \"50 60 73\""));

	// pickups: by corner or middle, in from a wall, one of those that take turns, and what only Quake II has
	e = Entities ("{classname ammo_bullets origin \"100 100 90\" }{classname weapon_railgun origin \"100 100 90\" team x }"
		"{classname weapon_bfg origin \"100 100 90\" team x }{classname item_health origin \"100 100 90\" spawnflags 2048 }"
		"{classname item_armor_shard origin \"100 100 90\" }{classname weapon_chaingun origin \"8 100 90\" }");
	assert (strstr (e, "\"item_spikes\"\n\"origin\" \"84 84 75\""));
	assert (strstr (e, "\"weapon_lightning\"\n\"origin\" \"100 100 75\"") && Used ("weapon_bfg", MAPENT_LEFT) == 1);
	assert (strstr (e, "\"item_health\"\n\"spawnflags\" \"2049\"") && Used ("item_armor_shard", MAPENT_USED) == 1);
	assert (strstr (e, "\"q2_pickup\"\n\"origin\" \"100 100 ") && strstr (e, "\"_q2\" \"item_armor_shard\"") && strstr (e, "\"_q2\" \"weapon_railgun\""));
	assert (strstr (e, "\"weapon_supernailgun\"\n\"origin\" \"16 "));
	// a turn that only one game could take goes to what both have
	e = Entities ("{classname item_adrenaline origin \"100 100 90\" team y }{classname weapon_bfg origin \"100 100 90\" team y }");
	assert (!strstr (e, "q2_pickup") && Used ("item_adrenaline", MAPENT_LEFT) == 1 && strstr (e, "\"_q2\" \"weapon_bfg\"") && strstr (e, "weapon_lightning"));
	e = Entities ("{classname item_power_shield origin \"100 100 90\" }{classname item_breather origin \"100 100 90\" }");
	assert (strstr (e, "\"_q2\" \"item_power_shield\"") && Used ("item_breather", MAPENT_USED) == 1);
	// further down than Quake looks for a floor
	assert (strstr (Entities ("{classname ammo_shells origin \"100 100 250\" }"), "\"84 84 1.0"));
	e = Entities ("{classname item_quad origin \"100 100 -60\" }{classname item_health_mega origin \"nan 1 2\" }");
	assert (Used ("item_quad", MAPENT_LEFT) == 1 && Used ("item_health_mega", MAPENT_LEFT) == 1);

	e = Entities ("{classname info_player_intermission origin \"1 2 3\" angles \"25 72 0\" }");
	assert (strstr (e, "\"info_intermission\"\n\"origin\" \"1 2 3\"\n\"mangle\" \"25 72 0\""));
	// whatever else has one of Quake's names isn't Quake's
	snprintf (text, sizeof(text), "{classname item_key1 origin \"100 100 90\" }{classname monster_ogre }{classname func_illusionary model *1 }");
	e = Entities (text);
	assert (!strstr (e, "key1") && !strstr (e, "ogre") && !strstr (e, "illusionary"));
	Quake2_Free (&made);
	entities = was;
}

// A see-through wall stays a face, marked as Quake II marks it
static void CheckGlass (void)
{
	unsigned char		*data;
	const unsigned char	*info, *nodes, *leafs;
	size_t				size;
	q2map_t				m;
	char				why[160];
	int					n, window;

	glass = 1;
	data = Build (&size);
	assert (Quake2_Convert (data, size, Load, &r, &m, why, sizeof(why)));
	info = Out (&m, 6, &n);
	assert (m.report.glass == 1 && m.report.lit == 5 && n >= 8 * 40);
	assert (Int (info + 7*40 + 36) == TEX_THIRD && !Int (info + 36));
	assert (Int (info + 3*40 + 36) == TEX_GLOWS);
	// A window stays solid but has its own leaf for lighting traces.
	nodes = Out (&m, 5, &n);
	window = -1 - Int (nodes + 44 + 4);
	leafs = Out (&m, 10, &n);
	assert (window > 0 && window < n / 44 && Int (leafs + window*44) == -2);
	assert (Int (nodes + 8) == -1);
	Quake2_Free (&m);
	free (data);
	glass = 0;
}

static void Refused (const char *says, const char *from, const char *to)
{
	unsigned char	*data;
	size_t			size;
	q2map_t			m;
	char			why[160], *at;

	data = Build (&size);
	if (from)
	{
		at = strstr ((char *)data + Int (data + 8), from);
		assert (at && strlen (from) == strlen (to));
		memcpy (at, to, strlen (to));
	}
	assert (!Quake2_Convert (data, size, Load, &r, &m, why, sizeof(why)));
	if (!strstr (why, says))
	{
		printf ("said \"%s\", not \"%s\"\n", why, says);
		assert (0);
	}
	Quake2_Free (&m);
	free (data);
}

// Damaged everywhere in turn: refused or made into something, but never past the end of anything
static void *LoadSmall (void *context, const char *name, int *length)
{
	(void)context;
	(void)name;
	*length = 100 + 85;
	return calloc (1, *length);
}

static void CheckDamage (void)
{
	static const unsigned char	values[] = {0, 1, 81, 0x7f, 0x80, 0xff};	// 81: the last byte of visibility
	unsigned char	*data, *copy;
	size_t			size, i, j;
	q2map_t			m;
	char			why[160];
	int				made = 0, refused = 0;

	data = Build (&size);
	copy = malloc (size);
	damaged = 1;
	for (i=0 ; i<size ; i+=1 + (i > HEADER && i >= (size_t)Int (data + 8 + 7*8) && i < (size_t)Int (data + 8 + 8*8)) * 97)
		for (j=0 ; j<sizeof(values) ; j++)
		{
			memcpy (copy, data, size);
			copy[i] = values[j];
			why[0] = 0;
			if (Quake2_Convert (copy, size, i & 1 ? Load : LoadSmall, &r, &m, why, sizeof(why)))
				made++;
			else
			{
				assert (why[0]);
				refused++;
			}
			Quake2_Free (&m);
		}
	for (i=0 ; i<size ; i+=211)
	{
		unsigned char	*cut = malloc (i + 1);		// exactly as long as it says, for a sanitizer

		memcpy (cut, data, i);
		if (Quake2_Convert (cut, i, Load, &r, &m, why, sizeof(why)))
			assert (0);
		Quake2_Free (&m);
		free (cut);
	}
	assert (made && refused);
	free (copy);
	free (data);
}

// a glowing face that isn't convex: cut up, its pieces have more corners than it, and come to its area
static void CheckComb (void)
{
	unsigned char	*data;
	float			points[COMB][3], whole = 0, pieces = 0;
	q2map_t			m;
	char			why[160];
	size_t			size;
	int				i, j;

	comb = 1;
	data = Build (&size);
	comb = 0;
	if (!Quake2_Convert (data, size, Load, &r, &m, why, sizeof(why)))
	{
		printf ("%s\n", why);
		assert (0);
	}
	free (data);
	Comb (points);
	for (i=0 ; i<COMB ; i++)
	{
		j = (i + 1) % COMB;
		whole += (points[j][0] * points[i][1] - points[i][0] * points[j][1]) / 2;
	}
	for (i=j=0 ; i<m.numlamps ; i++)
		if (m.lamps[i].texture >= 0)
		{
			pieces += m.lamps[i].area;
			assert (m.lamps[i].origin[0] > 0 && m.lamps[i].origin[0] < 256 && m.lamps[i].origin[1] > 0 && m.lamps[i].origin[1] < 256);
			j++;
		}
	assert (j > 1 && whole > 30000 && pieces > whole * 0.99f && pieces < whole * 1.01f);
	Quake2_Free (&m);
}

int main (void)
{
	CheckRoom ();
	CheckEntities ();
	Refused ("nowhere for a player to start", "info_player_deathmatch", "info_player_something_");
	Refused ("no worldspawn", "worldspawn", "worldspoon");
	Refused ("broken entities", "{\n\"classname\"", "x\n\"classname\"");
	assert (Quake2_ArenaName ("q2dm1.bsp", 5));
	assert (!Quake2_ArenaName ("a;b", 3));
	assert (!Quake2_ArenaName ("a b", 3));
	assert (!Quake2_ArenaName ("a/b", 3));
	assert (!Quake2_ArenaName ("a:b", 3));
	assert (!Quake2_ArenaName ("abcdefghijklmnopqrstuvwxyzabcdefghijklmnopqrstuvwxyz", 52));
	CheckGlass ();
	CheckComb ();
	notexture = 1;
	Refused ("1 of its textures can't be found, the first e1u1/blink2", NULL, NULL);
	notexture = 0;
	CheckDamage ();
	printf ("Quake II maps: passed\n");
	return 0;
}
