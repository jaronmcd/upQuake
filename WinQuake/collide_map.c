/*
Copyright (C) 1997-2001 Id Software, Inc.
Copyright (C) 1999-2005 Id Software, Inc.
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
/*
collide_map.c -- Quake II and III maps, and moves through their brushes

From id's cmodel.c, cm_load.c, cm_test.c and cm_trace.c.  Theirs marked each
brush as a trace met it, and kept the trace itself in globals.  Here all that
is on the caller's stack, and every index in the file is checked once, when
it's read, so that nothing has to be while tracing.
*/

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "collide_local.h"

#define	C_SOLID		1
#define	C_WINDOW	2
#define	C_LIQUID	(8|16|32)

/*
==============================================================================

READING

==============================================================================
*/

typedef struct
{
	const unsigned char	*data;
	int			count;
} lump_t;

static int Int (const unsigned char *p)
{
	return (int)(p[0] | (unsigned)p[1]<<8 | (unsigned)p[2]<<16 | (unsigned)p[3]<<24);
}

static int Short (const unsigned char *p)
{
	return (short)(p[0] | p[1]<<8);
}

static int UShort (const unsigned char *p)
{
	return p[0] | p[1]<<8;
}

static float Float (const unsigned char *p)
{
	int		i = Int (p);
	float	f;

	memcpy (&f, &i, 4);
	return f;
}

// whether a run of records is all there
static int Within (int first, int count, int total)
{
	return first >= 0 && count >= 0 && first <= total && count <= total - first;
}

static int ReadLump (const unsigned char *data, size_t size, int lump, int record, lump_t *out)
{
	unsigned	offset = Int (data + 8 + lump*8), length = Int (data + 12 + lump*8);

	if (offset > size || length > size - offset || length % record)
		return 0;
	out->data = data + offset;
	out->count = length / record;
	return 1;
}

static int LoadPlanes (cworld_t *world, const lump_t *lump, int record)
{
	const unsigned char	*in = lump->data;
	mplane_t	*out;
	int			i, j;

	world->numplanes = lump->count;
	out = world->planes = calloc ((size_t)lump->count + 1, sizeof(*out));
	if (!out)
		return 0;
	for (i=0 ; i<lump->count ; i++, in+=record, out++)
	{
		out->type = 3;
		out->dist = Float (in + 12);
		if (!isfinite (out->dist))
			return 0;
		for (j=0 ; j<3 ; j++)
		{
			out->normal[j] = Float (in + j*4);
			if (!isfinite (out->normal[j]) || fabsf (out->normal[j]) > 1.01f)
				return 0;
			if (out->normal[j] < 0)
				out->signbits |= 1<<j;
		}
		for (j=2 ; j>=0 ; j--)
			if (out->normal[j] == 1 && !out->normal[(j+1)%3] && !out->normal[(j+2)%3])
				out->type = j;
	}
	return 1;
}

static int LoadNodes (cworld_t *world, const lump_t *lump, int record)
{
	const unsigned char	*in = lump->data;
	int			i;

	world->numnodes = lump->count;
	world->nodes = calloc ((size_t)lump->count + 1, sizeof(*world->nodes));
	if (!world->nodes)
		return 0;
	for (i=0 ; i<lump->count ; i++, in+=record)
	{
		world->nodes[i].planenum = Int (in);
		world->nodes[i].children[0] = Int (in + 4);
		world->nodes[i].children[1] = Int (in + 8);
	}
	return 1;
}

// A brush's box, from the sides that face along an axis: both games' compilers give it all six
static void BoundBrush (const cworld_t *world, cbrush_t *brush)
{
	const mplane_t	*plane;
	int				i, j;

	Copy (world->models[0].mins, brush->mins);
	Copy (world->models[0].maxs, brush->maxs);
	for (i=0 ; i<brush->numsides ; i++)
	{
		plane = world->planes + world->sides[brush->firstside + i].planenum;
		for (j=0 ; j<3 ; j++)
		{
			if (plane->normal[j] == 1)
				brush->maxs[j] = plane->dist;
			else if (plane->normal[j] == -1)
				brush->mins[j] = -plane->dist;
		}
	}
}

static int LoadBounds (cmodeldata_t *model, const unsigned char *in, float spread)
{
	int		i;

	for (i=0 ; i<3 ; i++)
	{
		model->mins[i] = Float (in + i*4) - spread;
		model->maxs[i] = Float (in + 12 + i*4) + spread;
		if (!isfinite (model->mins[i]) || !isfinite (model->maxs[i]))
			return 0;
	}
	return 1;
}

/*
Quake II's tree as a Quake hull: the same nodes, with each leaf's contents
where the leaf was.
*/
static int MakeHullZero (cworld_t *world, const ctree_t *tree)
{
	cmodeldata_t	*model;
	hull_t			*hull;
	int				i, j, child;

	world->numclipnodes = world->numnodes;
	world->clipnodes = calloc ((size_t)world->numnodes + 1, sizeof(*world->clipnodes));
	if (!world->clipnodes)
		return 0;
	for (i=0 ; i<world->numnodes ; i++)
	{
		world->clipnodes[i] = world->nodes[i];
		for (j=0 ; j<2 ; j++)
		{
			child = world->nodes[i].children[j];
			if (child < 0 && -1 - child < world->numleafs)
				world->clipnodes[i].children[j] =
					Collide_QuakeContents (world->format, world->leafs[-1 - child].contents);
		}
	}
	for (i=0, model=world->models ; i<world->nummodels ; i++, model++)
	{
		if (model->root < 0 || tree->low[model->root] < model->root)
			continue;		// a hull's nodes all follow its first
		hull = &model->hulls[0];
		hull->clipnodes = world->clipnodes;
		hull->planes = world->planes;
		hull->firstclipnode = model->root;
		hull->lastclipnode = world->numnodes - 1;
		model->numhulls = 1;
	}
	return 1;
}

static int CheckLeafs (const cworld_t *world)
{
	const cleaf_t	*leaf;
	int				i;

	for (i=0, leaf=world->leafs ; i<world->numleafs ; i++, leaf++)
		if (!Within (leaf->firstbrush, leaf->numbrushes, world->numleafbrushes)
			|| !Within (leaf->firstpatch, leaf->numpatches, world->numleafpatches))
			return 0;
	for (i=0 ; i<world->numleafbrushes ; i++)
		if (world->leafbrushes[i] < 0 || world->leafbrushes[i] >= world->numbrushes)
			return 0;
	return 1;
}

#define	Q2_PLANES		1
#define	Q2_NODES		4
#define	Q2_TEXINFO		5
#define	Q2_LEAFS		8
#define	Q2_LEAFBRUSHES	10
#define	Q2_MODELS		13
#define	Q2_BRUSHES		14
#define	Q2_BRUSHSIDES	15
#define	Q2_AREAS		17
#define	Q2_AREAPORTALS	18
#define	MAX_PORTALS		1024		// the most Quake II has room for

static const char *LoadQuake2 (cworld_t *world, const unsigned char *data, size_t size)
{
	lump_t		planes, nodes, texinfo, leafs, leafbrushes, models, brushes, sides, areas, portals;
	const unsigned char	*in;
	ctree_t		tree;
	int			i, j, first, count, ok, texture;

	if (size < 8 + 19*8
		|| !ReadLump (data, size, Q2_PLANES, 20, &planes) || !ReadLump (data, size, Q2_NODES, 28, &nodes)
		|| !ReadLump (data, size, Q2_TEXINFO, 76, &texinfo) || !ReadLump (data, size, Q2_LEAFS, 28, &leafs)
		|| !ReadLump (data, size, Q2_LEAFBRUSHES, 2, &leafbrushes) || !ReadLump (data, size, Q2_MODELS, 48, &models)
		|| !ReadLump (data, size, Q2_BRUSHES, 12, &brushes) || !ReadLump (data, size, Q2_BRUSHSIDES, 4, &sides)
		|| !ReadLump (data, size, Q2_AREAS, 8, &areas) || !ReadLump (data, size, Q2_AREAPORTALS, 8, &portals))
		return "a section is cut short";
	if (!planes.count || !nodes.count || !leafs.count || !models.count || brushes.count > MAX_MARKED)
		return "the map has no geometry, or too much";

	world->models = calloc (models.count, sizeof(*world->models));
	world->leafs = calloc (leafs.count, sizeof(*world->leafs));
	world->leafbrushes = calloc ((size_t)leafbrushes.count + 1, sizeof(int));
	world->brushes = calloc ((size_t)brushes.count + 1, sizeof(*world->brushes));
	world->sides = calloc ((size_t)sides.count + 1, sizeof(*world->sides));
	world->portals = calloc ((size_t)portals.count + 1, sizeof(*world->portals));
	if (!world->models || !world->leafs || !world->leafbrushes || !world->brushes || !world->sides || !world->portals)
		return "not enough memory";
	if (!LoadPlanes (world, &planes, 20))
		return "a broken plane";
	if (!LoadNodes (world, &nodes, 28))
		return "not enough memory";

	world->nummodels = models.count;
	for (i=0, in=models.data ; i<models.count ; i++, in+=48)
	{
		// spread by a unit, as Quake II does
		if (!LoadBounds (&world->models[i], in, 1))
			return "a broken model";
		world->models[i].root = Int (in + 36);
	}

	world->numareas = areas.count;
	world->numleafs = leafs.count;
	for (i=0, in=leafs.data ; i<leafs.count ; i++, in+=28)
	{
		world->leafs[i].contents = Int (in);
		world->leafs[i].area = Short (in + 6);
		world->leafs[i].firstbrush = UShort (in + 24);
		world->leafs[i].numbrushes = UShort (in + 26);
		if (areas.count && (world->leafs[i].area < 0 || world->leafs[i].area >= areas.count))
			return "a leaf in no area";
	}
	world->numleafbrushes = leafbrushes.count;
	for (i=0, in=leafbrushes.data ; i<leafbrushes.count ; i++, in+=2)
		world->leafbrushes[i] = UShort (in);

	world->numsides = sides.count;
	for (i=0, in=sides.data ; i<sides.count ; i++, in+=4)
	{
		world->sides[i].planenum = UShort (in);
		texture = Short (in + 2);
		if (world->sides[i].planenum >= planes.count || texture >= texinfo.count)
			return "a broken brush side";
		if (texture >= 0)		// a side added to square a brush off may have none
			world->sides[i].surfaceflags = Int (texinfo.data + texture*76 + 32);
	}
	world->numbrushes = brushes.count;
	for (i=0, in=brushes.data ; i<brushes.count ; i++, in+=12)
	{
		world->brushes[i].firstside = Int (in);
		world->brushes[i].numsides = Int (in + 4);
		world->brushes[i].contents = Int (in + 8);
		if (!Within (world->brushes[i].firstside, world->brushes[i].numsides, sides.count))
			return "a broken brush";
		BoundBrush (world, &world->brushes[i]);
	}
	if (!CheckLeafs (world))
		return "a broken leaf";

	for (i=0, in=areas.data ; i<areas.count ; i++, in+=8)
	{
		count = Int (in);
		first = Int (in + 4);
		if (!Within (first, count, portals.count) || !Within (world->numportals, count, portals.count))
			return "a broken area";
		for (j=0 ; j<count ; j++)
		{
			cportal_t	*portal = &world->portals[world->numportals++];

			portal->area = i;
			portal->number = Int (portals.data + (first + j)*8);
			portal->other = Int (portals.data + (first + j)*8 + 4);
			if (portal->number < 0 || portal->number >= MAX_PORTALS || portal->other < 0 || portal->other >= areas.count)
				return "a broken area portal";
			if (world->numportalnumbers <= portal->number)
				world->numportalnumbers = portal->number + 1;
		}
	}

	ok = Tree_Begin (&tree, world->nodes, world->numnodes, world->numplanes, world->numleafs);
	for (i=0 ; i<world->nummodels && ok ; i++)
		ok = Tree_Check (&tree, world->models[i].root);
	ok = ok && MakeHullZero (world, &tree);
	Tree_End (&tree);
	return ok ? NULL : "a broken node";
}

#define	Q3_SHADERS		1
#define	Q3_PLANES		2
#define	Q3_NODES		3
#define	Q3_LEAFS		4
#define	Q3_LEAFSURFACES	5
#define	Q3_LEAFBRUSHES	6
#define	Q3_MODELS		7
#define	Q3_BRUSHES		8
#define	Q3_BRUSHSIDES	9
#define	Q3_DRAWVERTS	10
#define	Q3_SURFACES		13
#define	MST_PATCH		2
#define	MAX_PATCH_VERTS	1024
#define	MAX_AREAS		256			// the most Quake III has room for

static const char *LoadPatch (cworld_t *world, const unsigned char *in, const lump_t *verts, const lump_t *shaders)
{
	float		points[MAX_PATCH_VERTS][3];
	cpatch_t	*patch = &world->patches[world->numpatches];
	int			shader = Int (in), first = Int (in + 12), width = Int (in + 96), height = Int (in + 100);
	int			i, j;

	if (shader < 0 || shader >= shaders->count || width < 3 || height < 3
		|| width > MAX_PATCH_VERTS / 3 || height > MAX_PATCH_VERTS / width
		|| !Within (first, width * height, verts->count))
		return "a broken curve";
	for (i=0 ; i<width*height ; i++)
		for (j=0 ; j<3 ; j++)
		{
			points[i][j] = Float (verts->data + (first + i)*44 + j*4);
			if (!isfinite (points[i][j]))
				return "a broken curve";
		}
	patch->surfaceflags = Int (shaders->data + shader*72 + 64);
	patch->contents = Int (shaders->data + shader*72 + 68);
	patch->collide = Patch_Make (width, height, (const float (*)[3])points);
	if (!patch->collide)
		return "a curve too fine to trace";
	world->numpatches++;
	return NULL;
}

static const char *LoadQuake3 (cworld_t *world, const unsigned char *data, size_t size)
{
	lump_t		shaders, planes, nodes, leafs, leafsurfaces, leafbrushes, models, brushes, sides, verts, surfaces;
	const unsigned char	*in;
	const char	*error;
	ctree_t		tree;
	int			*patches;		// each surface's patch, or -1
	int			i, j, k, first, count, surface, ok, shader;
	size_t		mostbrushes, mostpatches;

	if (size < 8 + 17*8
		|| !ReadLump (data, size, Q3_SHADERS, 72, &shaders) || !ReadLump (data, size, Q3_PLANES, 16, &planes)
		|| !ReadLump (data, size, Q3_NODES, 36, &nodes) || !ReadLump (data, size, Q3_LEAFS, 48, &leafs)
		|| !ReadLump (data, size, Q3_LEAFSURFACES, 4, &leafsurfaces) || !ReadLump (data, size, Q3_LEAFBRUSHES, 4, &leafbrushes)
		|| !ReadLump (data, size, Q3_MODELS, 40, &models) || !ReadLump (data, size, Q3_BRUSHES, 12, &brushes)
		|| !ReadLump (data, size, Q3_BRUSHSIDES, 8, &sides) || !ReadLump (data, size, Q3_DRAWVERTS, 44, &verts)
		|| !ReadLump (data, size, Q3_SURFACES, 104, &surfaces))
		return "a section is cut short";
	if (!planes.count || !nodes.count || !leafs.count || !models.count || brushes.count > MAX_MARKED)
		return "the map has no geometry, or too much";

	// a model with no tree lists what it holds after the leafs' own lists
	mostbrushes = leafbrushes.count;
	mostpatches = leafsurfaces.count;
	for (i=0, in=models.data ; i<models.count ; i++, in+=40)
	{
		if (!Within (Int (in + 24), Int (in + 28), surfaces.count) || !Within (Int (in + 32), Int (in + 36), brushes.count))
			return "a broken model";
		if (i)
		{
			mostpatches += Int (in + 28);
			mostbrushes += Int (in + 36);
		}
		if (mostpatches > 0x1000000 || mostbrushes > 0x1000000)
			return "the map has no geometry, or too much";
	}

	world->models = calloc (models.count, sizeof(*world->models));
	world->leafs = calloc (leafs.count, sizeof(*world->leafs));
	world->leafbrushes = calloc (mostbrushes + 1, sizeof(int));
	world->leafpatches = calloc (mostpatches + 1, sizeof(int));
	world->brushes = calloc ((size_t)brushes.count + 1, sizeof(*world->brushes));
	world->sides = calloc ((size_t)sides.count + 1, sizeof(*world->sides));
	if (!world->models || !world->leafs || !world->leafbrushes || !world->leafpatches || !world->brushes || !world->sides)
		return "not enough memory";
	if (!LoadPlanes (world, &planes, 16))
		return "a broken plane";
	if (!LoadNodes (world, &nodes, 36))
		return "not enough memory";

	world->nummodels = models.count;
	for (i=0, in=models.data ; i<models.count ; i++, in+=40)
		if (!LoadBounds (&world->models[i], in, 1))
			return "a broken model";

	world->numsides = sides.count;
	for (i=0, in=sides.data ; i<sides.count ; i++, in+=8)
	{
		world->sides[i].planenum = Int (in);
		shader = Int (in + 4);
		if (world->sides[i].planenum < 0 || world->sides[i].planenum >= planes.count || shader < 0 || shader >= shaders.count)
			return "a broken brush side";
		world->sides[i].surfaceflags = Int (shaders.data + shader*72 + 64);
	}
	world->numbrushes = brushes.count;
	for (i=0, in=brushes.data ; i<brushes.count ; i++, in+=12)
	{
		cbrush_t	*brush = &world->brushes[i];

		brush->firstside = Int (in);
		brush->numsides = Int (in + 4);
		shader = Int (in + 8);
		if (!Within (brush->firstside, brush->numsides, sides.count) || shader < 0 || shader >= shaders.count)
			return "a broken brush";
		brush->contents = Int (shaders.data + shader*72 + 68);
		if (!brush->numsides)
			continue;
		if (brush->numsides < 6)
			return "a broken brush";
		for (j=0 ; j<3 ; j++)	// its first six sides are its box
		{
			brush->mins[j] = -world->planes[world->sides[brush->firstside + j*2].planenum].dist;
			brush->maxs[j] = world->planes[world->sides[brush->firstside + j*2 + 1].planenum].dist;
		}
	}

	count = 0;
	for (i=0, in=surfaces.data ; i<surfaces.count ; i++, in+=104)
		count += Int (in + 8) == MST_PATCH;
	if (count > MAX_MARKED)
		return "the map has no geometry, or too much";
	world->patches = calloc ((size_t)count + 1, sizeof(*world->patches));
	patches = calloc ((size_t)surfaces.count + 1, sizeof(int));
	if (!world->patches || !patches)
	{
		free (patches);
		return "not enough memory";
	}
	error = NULL;
	for (i=0, in=surfaces.data ; i<surfaces.count && !error ; i++, in+=104)
	{
		patches[i] = -1;
		if (Int (in + 8) != MST_PATCH)
			continue;
		patches[i] = world->numpatches;
		error = LoadPatch (world, in, &verts, &shaders);
	}

	world->numleafbrushes = leafbrushes.count;
	for (i=0, in=leafbrushes.data ; i<leafbrushes.count ; i++, in+=4)
		world->leafbrushes[i] = Int (in);

	world->numleafs = leafs.count;
	for (i=0, in=leafs.data ; i<leafs.count && !error ; i++, in+=48)
	{
		cleaf_t	*leaf = &world->leafs[i];

		leaf->area = Int (in + 4);
		if (leaf->area >= MAX_AREAS)
			error = "a leaf in no area";
		else if (world->numareas <= leaf->area)
			world->numareas = leaf->area + 1;
		leaf->firstbrush = Int (in + 40);
		leaf->numbrushes = Int (in + 44);
		leaf->firstpatch = world->numleafpatches;
		first = Int (in + 32);
		count = Int (in + 36);
		if (!Within (first, count, leafsurfaces.count))
			error = "a broken leaf";
		for (j=0 ; j<count && !error ; j++)
		{
			surface = Int (leafsurfaces.data + (first + j)*4);
			if (surface < 0 || surface >= surfaces.count)
				error = "a broken leaf";
			else if (patches[surface] >= 0)
			{
				if ((size_t)world->numleafpatches >= mostpatches)
					error = "a broken leaf";	// leafs that share a list: no compiler's
				else
					world->leafpatches[world->numleafpatches++] = patches[surface];
			}
		}
		leaf->numpatches = world->numleafpatches - leaf->firstpatch;
	}

	for (i=1, in=models.data+40 ; i<models.count && !error ; i++, in+=40)
	{
		cleaf_t	*leaf = &world->models[i].leaf;

		leaf->firstpatch = world->numleafpatches;
		for (j=Int (in + 24), k=Int (in + 28) ; k>0 ; j++, k--)
			if (patches[j] >= 0)
			{
				if ((size_t)world->numleafpatches >= mostpatches)
				{
					error = "a broken leaf";
					break;
				}
				world->leafpatches[world->numleafpatches++] = patches[j];
			}
		leaf->numpatches = world->numleafpatches - leaf->firstpatch;
		leaf->firstbrush = world->numleafbrushes;
		leaf->numbrushes = Int (in + 36);
		for (j=0 ; j<leaf->numbrushes ; j++)
			world->leafbrushes[world->numleafbrushes++] = Int (in + 32) + j;
	}
	free (patches);
	if (error)
		return error;
	if (!CheckLeafs (world))
		return "a broken leaf";

	ok = Tree_Begin (&tree, world->nodes, world->numnodes, world->numplanes, world->numleafs) && Tree_Check (&tree, 0);
	Tree_End (&tree);
	return ok ? NULL : "a broken node";
}

cworld_t *Collide_FromMap (const void *data, size_t size, char *error, size_t errorsize)
{
	const unsigned char	*in = data;
	const char	*why;
	cworld_t	*world;

	if (size < 8 || memcmp (in, "IBSP", 4) || (Int (in + 4) != 38 && Int (in + 4) != 46))
	{
		Collide_Fail (error, errorsize, "not a Quake II or III map");
		return NULL;
	}
	world = calloc (1, sizeof(*world));
	if (!world)
	{
		Collide_Fail (error, errorsize, "not enough memory");
		return NULL;
	}
	world->refs = 1;
	world->format = Int (in + 4) == 38 ? COLLIDE_QUAKE2 : COLLIDE_QUAKE3;
	why = world->format == COLLIDE_QUAKE2 ? LoadQuake2 (world, in, size) : LoadQuake3 (world, in, size);
	if (why)
	{
		Collide_Fail (error, errorsize, why);
		Collide_Release (world);
		return NULL;
	}
	world->serial = Collide_NewSerial ();
	return world;
}

/*
==============================================================================

POINTS

==============================================================================
*/

int Brush_PointLeaf (const cworld_t *world, int num, const float p[3])
{
	const mclipnode_t	*node;
	const mplane_t		*plane;
	float				d;

	while (num >= 0)
	{
		node = world->nodes + num;
		plane = world->planes + node->planenum;
		if (plane->type < 3)
			d = p[plane->type] - plane->dist;
		else
			d = Dot (plane->normal, p) - plane->dist;
		num = node->children[d < 0];
	}
	return -1 - num;
}

// Quake II's leafs say what's in them.  Quake III's don't: its brushes there have to be asked.
int Brush_Contents (const cworld_t *world, int model, const float p[3])
{
	const cleaf_t	*leaf;
	const cbrush_t	*brush;
	const mplane_t	*plane;
	int				i, k, contents;

	if (world->format == COLLIDE_QUAKE2)
		return world->leafs[Brush_PointLeaf (world, world->models[model].root, p)].contents;

	leaf = model ? &world->models[model].leaf : &world->leafs[Brush_PointLeaf (world, 0, p)];
	contents = 0;
	for (k=0 ; k<leaf->numbrushes ; k++)
	{
		brush = &world->brushes[world->leafbrushes[leaf->firstbrush + k]];
		for (i=0 ; i<brush->numsides ; i++)
		{
			plane = world->planes + world->sides[brush->firstside + i].planenum;
			if (Dot (p, plane->normal) > plane->dist)
				break;
		}
		if (i == brush->numsides && i)
			contents |= brush->contents;
	}
	return contents;
}

/*
==============================================================================

MOVES

==============================================================================
*/

static int Marked (unsigned char *bits, int num)
{
	if (bits[num>>3] & (1<<(num&7)))
		return 1;
	bits[num>>3] |= 1<<(num&7);
	return 0;
}

// how far out from a plane the box's corner nearest it holds its middle
static float PlaneDist (const ctracework_t *work, const mplane_t *plane)
{
	float	ofs[3], dist;
	int		j;

	if (work->world->format == COLLIDE_QUAKE3)
		return plane->dist - Dot (work->offsets[plane->signbits], plane->normal);
	if (work->ispoint)
		return plane->dist;
	for (j=0 ; j<3 ; j++)
		ofs[j] = plane->normal[j] < 0 ? work->size[1][j] : work->size[0][j];
	dist = Dot (ofs, plane->normal);
	return plane->dist - dist;
}

static void TraceBrush (ctracework_t *work, const cbrush_t *brush)
{
	const cworld_t	*world = work->world;
	const mplane_t	*plane, *clipplane;
	const cside_t	*side, *leadside;
	ctrace_t		*trace = work->trace;
	int				i, quake3, getout, startout;
	float			dist, d1, d2, f, enterfrac, leavefrac;

	if (!brush->numsides)
		return;

	quake3 = world->format == COLLIDE_QUAKE3;
	enterfrac = -1;
	leavefrac = 1;
	clipplane = NULL;
	leadside = NULL;
	getout = startout = 0;

	// find the last time the move crosses a plane inwards, and the first it
	// crosses one outwards
	for (i=0, side=world->sides+brush->firstside ; i<brush->numsides ; i++, side++)
	{
		plane = world->planes + side->planenum;
		dist = PlaneDist (work, plane);
		d1 = Dot (work->start, plane->normal) - dist;
		d2 = Dot (work->end, plane->normal) - dist;

		if (d2 > 0)
			getout = 1;		// endpoint is not in solid
		if (d1 > 0)
			startout = 1;

		// if completely in front of face, no intersection
		if (d1 > 0 && (d2 >= d1 || (quake3 && d2 >= SURFACE_CLIP_EPSILON)))
			return;

		if (d1 <= 0 && d2 <= 0)
			continue;

		// crosses face
		if (d1 > d2)
		{	// enter
			f = quake3 ? (d1-SURFACE_CLIP_EPSILON) / (d1-d2) : (d1-DIST_EPSILON) / (d1-d2);
			if (quake3 && f < 0)
				f = 0;
			// A fall grazing a Quake II wall can cross the face by so
			// little that backing off DIST_EPSILON puts f below -1.
			// Keep the plane even then. Otherwise the player can end
			// inside the wall and repeat the same fall every frame.
			if (!clipplane || f > enterfrac)
			{
				enterfrac = f;
				clipplane = plane;
				leadside = side;
			}
		}
		else
		{	// leave
			f = quake3 ? (d1+SURFACE_CLIP_EPSILON) / (d1-d2) : (d1+DIST_EPSILON) / (d1-d2);
			if (quake3 && f > 1)
				f = 1;
			if (f < leavefrac)
				leavefrac = f;
		}
	}

	if (!startout)
	{	// original point was inside brush
		trace->startsolid = 1;
		if (!getout)
		{
			trace->allsolid = 1;
			trace->contents = brush->contents;
			if (quake3)
				trace->fraction = 0;
		}
		return;
	}
	// Keep Quake II's cutoff for near misses, but never discard an
	// entry when the endpoint is inside every face of the brush.
	if (clipplane && enterfrac < leavefrac && (enterfrac > -1 || !getout) && enterfrac < trace->fraction)
	{
		if (enterfrac < 0)
			enterfrac = 0;
		trace->fraction = enterfrac;
		Copy (clipplane->normal, trace->normal);
		trace->dist = clipplane->dist;
		trace->surfaceflags = leadside->surfaceflags;
		trace->contents = brush->contents;
	}
}

// a move that goes nowhere: only whether the box is in the brush
static void TestBrush (ctracework_t *work, const cbrush_t *brush)
{
	const cworld_t	*world = work->world;
	const mplane_t	*plane;
	int				i;

	if (!brush->numsides)
		return;
	i = 0;
	if (world->format == COLLIDE_QUAKE3)
	{
		for (i=0 ; i<3 ; i++)
			if (work->bounds[0][i] > brush->maxs[i] || work->bounds[1][i] < brush->mins[i])
				return;
		i = 6;		// that was its first six sides
	}
	for ( ; i<brush->numsides ; i++)
	{
		plane = world->planes + world->sides[brush->firstside + i].planenum;
		if (Dot (work->start, plane->normal) - PlaneDist (work, plane) > 0)
			return;
	}
	work->trace->startsolid = work->trace->allsolid = 1;
	work->trace->fraction = 0;
	work->trace->contents = brush->contents;
}

static void TraceLeaf (ctracework_t *work, const cleaf_t *leaf, int moving)
{
	const cworld_t	*world = work->world;
	const cpatch_t	*patch;
	ctrace_t		*trace = work->trace;
	float			old;
	int				k, num;

	if (world->format == COLLIDE_QUAKE2 && !(leaf->contents & work->mask))
		return;
	for (k=0 ; k<leaf->numbrushes ; k++)
	{
		num = world->leafbrushes[leaf->firstbrush + k];
		if (Marked (work->brushes, num) || !(world->brushes[num].contents & work->mask))
			continue;
		if (moving)
			TraceBrush (work, &world->brushes[num]);
		else
			TestBrush (work, &world->brushes[num]);
		if (!trace->fraction)
			return;
	}
	for (k=0 ; k<leaf->numpatches ; k++)
	{
		num = world->leafpatches[leaf->firstpatch + k];
		patch = &world->patches[num];
		if (Marked (work->patches, num) || !(patch->contents & work->mask))
			continue;
		if (moving)
		{
			old = trace->fraction;
			Patch_Trace (work, patch->collide);
			if (trace->fraction < old)
			{
				trace->surfaceflags = patch->surfaceflags;
				trace->contents = patch->contents;
			}
		}
		else if (Patch_Test (work, patch->collide))
		{
			trace->startsolid = trace->allsolid = 1;
			trace->fraction = 0;
			trace->contents = patch->contents;
		}
		if (!trace->fraction)
			return;
	}
}

static void TraceTree (ctracework_t *work, int num, float p1f, float p2f, const float p1[3], const float p2[3])
{
	const mclipnode_t	*node;
	const mplane_t		*plane;
	float				t1, t2, offset, frac, frac2, idist, midf, mid[3], slack;
	double				epsilon;
	int					i, side, quake3;

	if (work->trace->fraction <= p1f)
		return;		// already hit something nearer

	// if < 0, we are in a leaf node
	if (num < 0)
	{
		TraceLeaf (work, &work->world->leafs[-1 - num], 1);
		return;
	}

	//
	// find the point distances to the seperating plane
	// and the offset for the size of the box
	//
	quake3 = work->world->format == COLLIDE_QUAKE3;
	node = work->world->nodes + num;
	plane = work->world->planes + node->planenum;
	if (plane->type < 3)
	{
		t1 = p1[plane->type] - plane->dist;
		t2 = p2[plane->type] - plane->dist;
		offset = work->extents[plane->type];
	}
	else
	{
		t1 = Dot (plane->normal, p1) - plane->dist;
		t2 = Dot (plane->normal, p2) - plane->dist;
		if (work->ispoint)
			offset = 0;
		else if (quake3)
			offset = 2048;		// id's: a brush just behind a slanted plane pokes through when expanded
		else
			offset = fabs(work->extents[0]*plane->normal[0]) +
				fabs(work->extents[1]*plane->normal[1]) +
				fabs(work->extents[2]*plane->normal[2]);
	}
	slack = quake3 ? 1 : 0;
	epsilon = quake3 ? SURFACE_CLIP_EPSILON : DIST_EPSILON;

	// see which sides we need to consider
	if (t1 >= offset + slack && t2 >= offset + slack)
	{
		TraceTree (work, node->children[0], p1f, p2f, p1, p2);
		return;
	}
	if (t1 < -offset - slack && t2 < -offset - slack)
	{
		TraceTree (work, node->children[1], p1f, p2f, p1, p2);
		return;
	}

	// put the crosspoint an epsilon on the near side
	if (t1 < t2)
	{
		idist = 1.0/(t1-t2);
		side = 1;
		frac2 = (t1 + offset + epsilon)*idist;
		frac = (t1 - offset + epsilon)*idist;
	}
	else if (t1 > t2)
	{
		idist = 1.0/(t1-t2);
		side = 0;
		frac2 = (t1 - offset - epsilon)*idist;
		frac = (t1 + offset + epsilon)*idist;
	}
	else
	{
		side = 0;
		frac = 1;
		frac2 = 0;
	}

	// move up to the node
	if (frac < 0)
		frac = 0;
	if (frac > 1)
		frac = 1;

	midf = p1f + (p2f - p1f)*frac;
	for (i=0 ; i<3 ; i++)
		mid[i] = p1[i] + frac*(p2[i] - p1[i]);

	TraceTree (work, node->children[side], p1f, midf, p1, mid);

	// go past the node
	if (frac2 < 0)
		frac2 = 0;
	if (frac2 > 1)
		frac2 = 1;

	midf = p1f + (p2f - p1f)*frac2;
	for (i=0 ; i<3 ; i++)
		mid[i] = p1[i] + frac2*(p2[i] - p1[i]);

	TraceTree (work, node->children[side^1], midf, p2f, mid, p2);
}

// every leaf a box touches, until one has it inside something
static void TestTree (ctracework_t *work, int num, const float mins[3], const float maxs[3])
{
	const mclipnode_t	*node;
	const mplane_t		*plane;
	float				high, low;
	int					i;

	while (num >= 0 && !work->trace->allsolid)
	{
		node = work->world->nodes + num;
		plane = work->world->planes + node->planenum;
		if (plane->type < 3)
		{
			high = maxs[plane->type];
			low = mins[plane->type];
			if (plane->dist <= low)
				num = node->children[0];
			else if (plane->dist >= high)
				num = node->children[1];
			else
			{
				TestTree (work, node->children[0], mins, maxs);
				num = node->children[1];
			}
			continue;
		}
		for (i=0, high=low=0 ; i<3 ; i++)
		{
			high += plane->normal[i] * (plane->normal[i] < 0 ? mins[i] : maxs[i]);
			low += plane->normal[i] * (plane->normal[i] < 0 ? maxs[i] : mins[i]);
		}
		if (low >= plane->dist)
			num = node->children[0];
		else if (high < plane->dist)
			num = node->children[1];
		else
		{
			TestTree (work, node->children[0], mins, maxs);
			num = node->children[1];
		}
	}
	if (num < 0 && !work->trace->allsolid)
		TraceLeaf (work, &work->world->leafs[-1 - num], 0);
}

int Brush_Trace (const cworld_t *world, int model, const cquery_t *query, ctrace_t *out)
{
	unsigned char	brushes[MAX_MARKED/8], patches[MAX_MARKED/8];
	ctracework_t	work;
	float			mins[3], maxs[3];
	int				i, j, moving, tree;

	memset (out, 0, sizeof(*out));
	out->fraction = 1;

	memset (brushes, 0, (world->numbrushes + 7) >> 3);
	memset (patches, 0, (world->numpatches + 7) >> 3);
	work.world = world;
	work.trace = out;
	work.mask = query->mask;
	work.brushes = brushes;
	work.patches = patches;
	Copy (query->start, work.start);
	Copy (query->end, work.end);
	Copy (query->mins, work.size[0]);
	Copy (query->maxs, work.size[1]);
	for (i=0 ; i<8 ; i++)
		for (j=0 ; j<3 ; j++)
			work.offsets[i][j] = work.size[(i>>j)&1][j];
	for (i=0 ; i<3 ; i++)
	{
		work.bounds[0][i] = (work.start[i] < work.end[i] ? work.start[i] : work.end[i]) + work.size[0][i];
		work.bounds[1][i] = (work.start[i] < work.end[i] ? work.end[i] : work.start[i]) + work.size[1][i];
		work.extents[i] = -work.size[0][i] > work.size[1][i] ? -work.size[0][i] : work.size[1][i];
	}

	tree = world->format == COLLIDE_QUAKE2 || !model;
	moving = query->start[0] != query->end[0] || query->start[1] != query->end[1] || query->start[2] != query->end[2];
	work.ispoint = 0;
	if (!moving)
	{
		for (i=0 ; i<3 ; i++)
		{
			mins[i] = work.start[i] + work.size[0][i] - 1;
			maxs[i] = work.start[i] + work.size[1][i] + 1;
		}
		if (tree)
			TestTree (&work, world->models[model].root, mins, maxs);
		else
			TraceLeaf (&work, &world->models[model].leaf, 0);
		return 1;
	}

	work.ispoint = !work.extents[0] && !work.extents[1] && !work.extents[2]
		&& !work.size[0][0] && !work.size[0][1] && !work.size[0][2];
	if (tree)
		TraceTree (&work, world->models[model].root, 0, 1, work.start, work.end);
	else
		TraceLeaf (&work, &world->models[model].leaf, 1);
	return 1;
}

/*
==============================================================================

LIQUIDS ALONG A LINE

Quake's traces say whether a line passed through air and through a liquid:
a monster can't see through a surface between them.  Neither of the other
games' does.

==============================================================================
*/

#define	MAX_SPANS	32

typedef struct
{
	const cworld_t	*world;
	int		mask;
	int		*inopen, *inwater;
} linework_t;

// Quake III: how much of a line in a leaf the brushes there leave open
static void LineLeaf (linework_t *line, const cleaf_t *leaf, const float p1[3], const float p2[3])
{
	const cworld_t	*world = line->world;
	const cbrush_t	*brush;
	const mplane_t	*plane;
	float			spans[MAX_SPANS][2], enter, leave, d1, d2, clear;
	int				i, k, num, moved, liquid;

	for (k=num=0 ; k<leaf->numbrushes && num<MAX_SPANS ; k++)
	{
		brush = &world->brushes[world->leafbrushes[leaf->firstbrush + k]];
		liquid = brush->contents & C_LIQUID && !(brush->contents & line->mask);
		if (!brush->numsides || (!liquid && !(brush->contents & line->mask)))
			continue;
		enter = 0;
		leave = 1;
		for (i=0 ; i<brush->numsides && enter<=leave ; i++)
		{
			plane = world->planes + world->sides[brush->firstside + i].planenum;
			d1 = Dot (p1, plane->normal) - plane->dist;
			d2 = Dot (p2, plane->normal) - plane->dist;
			if (d1 > 0 && d2 > 0)
				leave = -1;
			else if (d1 > 0)
				enter = fmaxf (enter, d1 / (d1 - d2));
			else if (d2 > 0)
				leave = fminf (leave, d1 / (d1 - d2));
		}
		if (enter > leave)
			continue;
		if (liquid)
			*line->inwater = 1;
		spans[num][0] = enter;
		spans[num++][1] = leave;
	}
	clear = 0;
	do
	{
		for (i=moved=0 ; i<num ; i++)
			if (spans[i][0] <= clear + 0.0001f && spans[i][1] > clear)
			{
				clear = spans[i][1];
				moved = 1;
			}
	} while (moved);
	if (!num || clear < 0.9999f)
		*line->inopen = 1;
}

static void LineTree (linework_t *line, int num, const float p1[3], const float p2[3])
{
	const mclipnode_t	*node;
	const mplane_t		*plane;
	const cleaf_t		*leaf;
	float				t1, t2, frac, mid[3];
	int					i, side;

	if (*line->inopen && *line->inwater)
		return;
	if (num < 0)
	{
		leaf = &line->world->leafs[-1 - num];
		if (line->world->format == COLLIDE_QUAKE3)
			LineLeaf (line, leaf, p1, p2);
		else if (leaf->contents & (C_SOLID|line->mask))
			;		// a thing the line began in
		else if (leaf->contents & C_LIQUID)
			*line->inwater = 1;
		else
			*line->inopen = 1;
		return;
	}
	node = line->world->nodes + num;
	plane = line->world->planes + node->planenum;
	t1 = Dot (plane->normal, p1) - plane->dist;
	t2 = Dot (plane->normal, p2) - plane->dist;
	side = t1 < 0;
	if (side == (t2 < 0))
	{
		LineTree (line, node->children[side], p1, p2);
		return;
	}
	frac = t1 / (t1 - t2);
	for (i=0 ; i<3 ; i++)
		mid[i] = p1[i] + frac * (p2[i] - p1[i]);
	LineTree (line, node->children[side], p1, mid);
	LineTree (line, node->children[side^1], mid, p2);
}

void Brush_LineLiquids (const cworld_t *world, int mask, const float start[3], const float end[3], int *inopen, int *inwater)
{
	linework_t	line = {world, mask, inopen, inwater};

	LineTree (&line, world->models[0].root, start, end);
}
