// One generated room as a map of each game: no game data.  For collide.c.
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../collide.h"

#define	SOLID		1
#define	WINDOW		2
#define	GRATE		4
#define	LAVA		8
#define	SLIME		16
#define	WATER		32
#define	PLAYERCLIP	0x10000
#define	MONSTERCLIP	0x20000
#define	DETAIL		0x8000000
#define	LADDER		0x20000000		// Quake II's bit
#ifndef LADDER_BRUSH
#define	LADDER_BRUSH	(LADDER|DETAIL)
#endif
#define	Q3GLASS		0x20000001		// Quake III's translucent, and solid as its glass is
#define	SURF_SLICK	2
#define	SURF_Q3LADDER	8

typedef struct
{
	int		contents, flags;
	float	mins[3], maxs[3];
	int		slope;			// rises from its low x to its high x, up to maxs[2]
} block_t;

/*
The room is 1024 by 512 by 256 inside, with the floor at 0.  The far side of
x 960 is an area of its own, behind portal 1.
*/
static const block_t room[] = {
	{SOLID, 0, {-16, -16, -16}, {1040, 528, 0}},
	{SOLID, 0, {-16, -16, 256}, {1040, 528, 272}},
	{SOLID, 0, {-16, -16, 0}, {0, 528, 256}},
	{SOLID, 0, {1024, -16, 0}, {1040, 528, 256}},
	{SOLID, 0, {0, -16, 0}, {1024, 0, 256}},
	{SOLID, 0, {0, 512, 0}, {1024, 528, 256}},
	// stairs
	{SOLID, 0, {128, 32, 0}, {160, 96, 16}},
	{SOLID, 0, {160, 32, 0}, {192, 96, 32}},
	{SOLID, SURF_SLICK, {192, 32, 0}, {256, 96, 48}},
	// a pillar against the wall, for a corner
	{SOLID, 0, {400, 0, 0}, {464, 64, 256}},
	// a ramp
	{SOLID, 0, {800, 0, 0}, {928, 128, 64}, 1},
	// three liquids side by side, 96 deep
	{WATER, 0, {512, 128, 0}, {640, 384, 96}},
	{SLIME, 0, {640, 128, 0}, {704, 384, 96}},
	{LAVA, 0, {704, 128, 0}, {768, 384, 96}},
	// what stops some things and not others
	{WINDOW, 0, {300, 256, 0}, {308, 320, 128}},
	{GRATE, 0, {300, 320, 0}, {308, 384, 128}},
	{PLAYERCLIP, 0, {300, 384, 0}, {308, 448, 128}},
	{MONSTERCLIP, 0, {300, 448, 0}, {308, 512, 128}},
	// one ladder past Quake's jump, and one within it
	{LADDER_BRUSH, 0, {1000, 200, 0}, {1008, 232, 200}},
	{LADDER_BRUSH, 0, {1000, 300, 0}, {1008, 332, 40}}
};
// a door around its hinge's height, and a lift's plate
static const block_t door[] = {{SOLID, 0, {-8, -32, 0}, {8, 32, 96}}};
static const block_t plate[] = {{SOLID, 0, {-32, -32, 0}, {32, 32, 8}}};

typedef struct { const block_t *blocks; int count; } model_t;
static const model_t models[3] = {{room, sizeof(room)/sizeof(room[0])}, {door, 1}, {plate, 1}};

#define	MAX_BUILD	32768
#define	MAX_SIDES	8

typedef struct
{
	int		contents, flags, whole, first;
	int		numsides, planes[MAX_SIDES];	// numbers of planes that face out
	int		numcorners;
	float	corners[64][3];
} brush_t;

typedef struct { int contents, area, first, count; } leaf_t;

static mplane_t		planes[512];
static mclipnode_t	nodes[MAX_BUILD];
static brush_t		brushes[64];
static leaf_t		leafs[MAX_BUILD];
static int			leafbrushes[MAX_BUILD*4];
static int			numplanes, numnodes, numbrushes, numleafs, numleafbrushes, numsides;

static float Along (const float a[3], const float b[3])
{
	return a[0]*b[0] + a[1]*b[1] + a[2]*b[2];
}

// a plane and its opposite are always x and x^1, the one facing up its axis first
static int Plane (float x, float y, float z, float dist)
{
	float	n[3] = {x, y, z}, sign;
	int		i, j, flip;

	flip = (x < 0 && !y && !z) || (y < 0 && !x && !z) || (z < 0 && !x && !y);
	sign = flip ? -1 : 1;
	for (i=0 ; i<numplanes ; i++)
		if (fabsf (Along (planes[i].normal, n) - 1) < 1e-6f && fabsf (planes[i].dist - dist) < 1e-3f)
			return i;
	assert (numplanes < 510);
	for (i=0 ; i<2 ; i++, sign=-sign)
	{
		mplane_t	*p = &planes[numplanes + i];

		memset (p, 0, sizeof(*p));
		p->type = 3;
		p->dist = dist * sign;
		for (j=0 ; j<3 ; j++)
		{
			p->normal[j] = n[j] ? n[j] * sign : 0;
			if (p->normal[j] == 1)
				p->type = j;
			if (p->normal[j] < 0)
				p->signbits |= 1<<j;
		}
	}
	numplanes += 2;
	return numplanes - 2 + flip;
}

// A block as a brush, grown for a Quake hull's box.  whole: its sides split no leafs.
static void AddBrush (const block_t *b, int contents, const float lo[3], const float hi[3], int whole)
{
	brush_t		*out = &brushes[numbrushes++];
	float		n[3], det, dist;
	int			i, j, k, s;

	memset (out, 0, sizeof(*out));
	out->contents = contents;
	out->flags = b->flags;
	out->whole = whole;
	for (i=0 ; i<3 ; i++)
	{	// as Quake III has them: each axis's low side, then its high
		n[0] = n[1] = n[2] = 0;
		n[i] = 1;
		out->planes[out->numsides++] = Plane (-n[0], -n[1], -n[2], -b->mins[i] + hi[i]);
		out->planes[out->numsides++] = Plane (n[0], n[1], n[2], b->maxs[i] - lo[i]);
	}
	if (b->slope)
	{
		float	run = b->maxs[0] - b->mins[0], rise = b->maxs[2] - b->mins[2], length = sqrtf (run*run + rise*rise);

		n[0] = -rise / length;
		n[1] = 0;
		n[2] = run / length;
		dist = n[0]*b->mins[0] + n[2]*b->mins[2];
		out->planes[out->numsides++] = Plane (n[0], n[1], n[2], dist - n[0]*hi[0] - n[2]*lo[2]);
	}
	// its corners: wherever three sides meet, inside all the others
	for (i=0 ; i<out->numsides ; i++)
		for (j=i+1 ; j<out->numsides ; j++)
			for (k=j+1 ; k<out->numsides ; k++)
			{
				const mplane_t	*a = &planes[out->planes[i]], *c = &planes[out->planes[j]], *d = &planes[out->planes[k]];
				double	x[3][3], p[3];
				int		m;

#define	CROSS(u,v,w)	((w)[0]=(double)(u)[1]*(v)[2]-(double)(u)[2]*(v)[1], (w)[1]=(double)(u)[2]*(v)[0]-(double)(u)[0]*(v)[2], (w)[2]=(double)(u)[0]*(v)[1]-(double)(u)[1]*(v)[0])
				CROSS (c->normal, d->normal, x[0]);
				CROSS (d->normal, a->normal, x[1]);
				CROSS (a->normal, c->normal, x[2]);
				det = a->normal[0]*x[0][0] + a->normal[1]*x[0][1] + a->normal[2]*x[0][2];
				if (fabsf (det) < 1e-4f)
					continue;
				for (m=0 ; m<3 ; m++)
					p[m] = (a->dist*x[0][m] + c->dist*x[1][m] + d->dist*x[2][m]) / det;
				for (s=0 ; s<out->numsides ; s++)
				{
					const mplane_t	*q = &planes[out->planes[s]];
					if (p[0]*q->normal[0] + p[1]*q->normal[1] + p[2]*q->normal[2] > q->dist + 0.01)
						break;
				}
				if (s < out->numsides)
					continue;
				assert (out->numcorners < 64);
				for (m=0 ; m<3 ; m++)
					out->corners[out->numcorners][m] = p[m];
				out->numcorners++;
			}
	assert (out->numcorners >= 6);
}

typedef struct { int brush, done; } part_t;		// done: a bit for each side the tree is already behind

static int AddLeaf (const part_t *parts, int count, int area)
{
	leaf_t	*leaf;
	int		i;

	assert (numleafs < MAX_BUILD && numleafbrushes + count < MAX_BUILD*4);
	leaf = &leafs[numleafs++];
	leaf->contents = 0;
	leaf->area = area;
	leaf->first = numleafbrushes;
	leaf->count = count;
	for (i=0 ; i<count ; i++)
	{
		leaf->contents |= brushes[parts[i].brush].contents;
		leafbrushes[numleafbrushes++] = parts[i].brush;
	}
	return -numleafs;
}

static int Split (const part_t *parts, int count, int areaplane)
{
	part_t			front[64], back[64];
	const brush_t	*b;
	const mplane_t	*p;
	int				i, s, num, plane, numfront, numback, child, area;
	float			d, lo, hi;

	plane = areaplane > 0 ? areaplane : -1;
	area = areaplane > 0 ? 0 : -areaplane;
	for (i=0 ; i<count && plane<0 ; i++)
		for (s=0, b=&brushes[parts[i].brush] ; s<b->numsides && plane<0 && !b->whole ; s++)
			if (!(parts[i].done & (1<<s)))
				plane = b->planes[s];
	if (plane < 0)
		return AddLeaf (parts, count, area);
	if (planes[plane^1].type < 3)
		plane ^= 1;
	p = &planes[plane];
	numfront = numback = 0;
	for (i=0 ; i<count ; i++)
	{
		int		infront = parts[i].done, behind = parts[i].done;

		b = &brushes[parts[i].brush];
		for (s=0, lo=1e9, hi=-1e9 ; s<b->numcorners ; s++)
		{
			d = Along (b->corners[s], p->normal) - p->dist;
			lo = fminf (lo, d);
			hi = fmaxf (hi, d);
		}
		for (s=0 ; s<b->numsides ; s++)
		{
			infront |= (b->planes[s] == (plane^1)) << s;
			behind |= (b->planes[s] == plane) << s;
		}
		if (hi > 0.01f)
			front[numfront++] = (part_t){parts[i].brush, infront};
		if (lo < -0.01f)
			back[numback++] = (part_t){parts[i].brush, behind};
	}
	assert (numnodes < MAX_BUILD);
	num = numnodes++;
	nodes[num].planenum = plane;
	child = Split (front, numfront, areaplane > 0 ? -2 : areaplane);
	nodes[num].children[0] = child;
	child = Split (back, numback, areaplane > 0 ? -1 : areaplane);
	nodes[num].children[1] = child;
	return num;
}

static int BuildModel (int first, int areaplane)
{
	part_t	parts[64];
	int		i;

	for (i=first ; i<numbrushes ; i++)
		parts[i-first] = (part_t){i, 0};
	return Split (parts, numbrushes - first, areaplane);
}

static void Clear (void)
{
	numplanes = numnodes = numbrushes = numleafs = numleafbrushes = numsides = 0;
}

static const float	nothing[3];

/*
==============================================================================

QUAKE

==============================================================================
*/

static cworld_t *QuakeRoom (void)
{
	static const float	lo[3][3] = {{0, 0, 0}, {-16, -16, -24}, {-32, -32, -24}};
	static const float	hi[3][3] = {{0, 0, 0}, {16, 16, 32}, {32, 32, 64}};
	static mclipnode_t	points[MAX_BUILD];
	cquakemodel_t		out[3];
	cworld_t			*world;
	char				error[80] = "";
	int					h, m, i, j, c, numpoints = 0;

	Clear ();
	memset (out, 0, sizeof(out));
	for (h=0 ; h<3 ; h++)
	{
		if (h == 1)
		{
			numpoints = numnodes;
			memcpy (points, nodes, sizeof(nodes));
			numnodes = 0;
		}
		for (m=0 ; m<3 ; m++)
		{
			numbrushes = 0;
			for (i=0 ; i<models[m].count ; i++)
			{
				const block_t	*b = &models[m].blocks[i];

				// Quake's clip brushes are in the hulls that have a size, and its windows are solid
				c = b->contents & (SOLID|WINDOW) ? SOLID : b->contents;
				if (h ? c & (SOLID|PLAYERCLIP) : c & (SOLID|WATER|SLIME|LAVA))
					AddBrush (b, h ? SOLID : c, lo[h], hi[h], 0);
				for (j=0 ; j<3 ; j++)
				{
					out[m].mins[j] = i ? fminf (out[m].mins[j], b->mins[j]) : b->mins[j];
					out[m].maxs[j] = i ? fmaxf (out[m].maxs[j], b->maxs[j]) : b->maxs[j];
				}
			}
			out[m].root[h] = BuildModel (0, 0);
		}
	}
	for (h=0 ; h<2 ; h++)
	{
		mclipnode_t	*n = h ? nodes : points;

		for (i=0 ; i<(h ? numnodes : numpoints) ; i++)
			for (j=0 ; j<2 ; j++)
				if (n[i].children[j] < 0)
					n[i].children[j] = Collide_QuakeContents (COLLIDE_QUAKE2, leafs[-1 - n[i].children[j]].contents);
	}
	world = Collide_FromHulls (planes, numplanes, points, numpoints, nodes, numnodes, out, 3, error, sizeof(error));
	if (!world)
		printf ("%s\n", error);
	assert (world);
	return world;
}

/*
==============================================================================

QUAKE II AND III

==============================================================================
*/

typedef struct { unsigned char *data; size_t size, room; int lump; } file_t;

static void Bytes (file_t *f, const void *data, size_t size)
{
	if (f->size + size > f->room)
	{
		f->room = (f->size + size) * 2;
		f->data = realloc (f->data, f->room);
		assert (f->data);
	}
	memcpy (f->data + f->size, data, size);
	f->size += size;
}

// The machine's own order: every one upQuake runs on is little-endian.
static void PutInt (file_t *f, int v) { Bytes (f, &v, 4); }
static void PutShort (file_t *f, int v) { short s = v; Bytes (f, &s, 2); }
static void PutFloat (file_t *f, float v) { Bytes (f, &v, 4); }
static void PutZeros (file_t *f, int count) { while (count--) Bytes (f, "", 1); }

static void Begin (file_t *f, int version, int lumps)
{
	memset (f, 0, sizeof(*f));
	Bytes (f, "IBSP", 4);
	PutInt (f, version);
	PutZeros (f, lumps * 8);
}

static void Lump (file_t *f, int lump)
{
	int		end = f->size, start;

	if (f->lump)
	{	// the one before is done
		memcpy (&start, f->data + 8 + (f->lump-1)*8, 4);
		start = end - start;
		memcpy (f->data + 12 + (f->lump-1)*8, &start, 4);
	}
	f->lump = lump + 1;
	if (lump >= 0)
		memcpy (f->data + 8 + lump*8, &end, 4);
}

typedef struct { int root, firstbrush, numbrushes; float mins[3], maxs[3]; } built_t;

static void BuildRoom (built_t out[3], int quake3)
{
	int		m, i, j;

	Clear ();
	numleafs = 1;		// Quake II's first leaf is solid, and nobody's
	leafs[0] = (leaf_t){SOLID, 0, 0, 0};
	for (m=0 ; m<3 ; m++)
	{
		out[m].firstbrush = numbrushes;
		for (i=0 ; i<models[m].count ; i++)
		{
			block_t	b = models[m].blocks[i];

			if (quake3 && b.contents == WINDOW)
				b.contents = Q3GLASS;
			if (quake3 && b.contents & LADDER && b.contents != Q3GLASS)
			{
				b.contents = SOLID|DETAIL;
				b.flags = SURF_Q3LADDER;
			}
			// Quake III's liquids cut no leafs, so a leaf holds some that a point in it is outside
			AddBrush (&b, b.contents, nothing, nothing, quake3 && b.contents & (WATER|SLIME|LAVA));
			for (j=0 ; j<3 ; j++)
			{
				out[m].mins[j] = i ? fminf (out[m].mins[j], b.mins[j]) : b.mins[j];
				out[m].maxs[j] = i ? fmaxf (out[m].maxs[j], b.maxs[j]) : b.maxs[j];
			}
		}
		out[m].numbrushes = numbrushes - out[m].firstbrush;
		out[m].root = m && quake3 ? 0 : BuildModel (out[m].firstbrush, m ? 0 : Plane (1, 0, 0, 960));
	}
	for (i=0 ; i<numbrushes ; i++)
	{
		brushes[i].first = numsides;
		numsides += brushes[i].numsides;
	}
}

static file_t Quake2Room (void)
{
	file_t	f;
	built_t	built[3];
	int		i, j;

	BuildRoom (built, 0);
	Begin (&f, 38, 19);
	Lump (&f, 0);
	Bytes (&f, "{}", 3);
	PutZeros (&f, 1);
	Lump (&f, 1);
	for (i=0 ; i<numplanes ; i++)
	{
		Bytes (&f, planes[i].normal, 12);
		PutFloat (&f, planes[i].dist);
		PutInt (&f, planes[i].type);
	}
	Lump (&f, 4);
	for (i=0 ; i<numnodes ; i++)
	{
		Bytes (&f, &nodes[i], 12);
		PutZeros (&f, 16);
	}
	Lump (&f, 5);		// one texture for each set of flags
	for (i=0 ; i<4 ; i++)
	{
		PutZeros (&f, 32);
		PutInt (&f, i);
		PutZeros (&f, 40);
	}
	Lump (&f, 8);
	for (i=0 ; i<numleafs ; i++)
	{
		PutInt (&f, leafs[i].contents);
		PutShort (&f, 0);
		PutShort (&f, leafs[i].area);
		PutZeros (&f, 16);
		PutShort (&f, leafs[i].first);
		PutShort (&f, leafs[i].count);
	}
	Lump (&f, 10);
	for (i=0 ; i<numleafbrushes ; i++)
		PutShort (&f, leafbrushes[i]);
	Lump (&f, 13);
	for (i=0 ; i<3 ; i++)
	{
		Bytes (&f, built[i].mins, 24);
		PutZeros (&f, 12);
		PutInt (&f, built[i].root);
		PutZeros (&f, 8);
	}
	Lump (&f, 14);
	for (i=0 ; i<numbrushes ; i++)
	{
		PutInt (&f, brushes[i].first);
		PutInt (&f, brushes[i].numsides);
		PutInt (&f, brushes[i].contents);
	}
	Lump (&f, 15);
	for (i=0 ; i<numbrushes ; i++)
		for (j=0 ; j<brushes[i].numsides ; j++)
		{
			PutShort (&f, brushes[i].planes[j]);
			PutShort (&f, brushes[i].flags & 3);
		}
	Lump (&f, 17);
	for (i=0 ; i<3 ; i++)
	{
		PutInt (&f, i ? 1 : 0);
		PutInt (&f, i ? i - 1 : 0);
	}
	Lump (&f, 18);
	for (i=2 ; i>0 ; i--)
	{
		PutInt (&f, 1);
		PutInt (&f, i);
	}
	Lump (&f, -1);
	return f;
}

// An arch along y: 128 wide, 64 high at the middle, over open floor.
static const float	arch[3][2] = {{800, 0}, {864, 128}, {928, 0}};

static file_t Quake3Room (void)
{
	file_t	f;
	built_t	built[3];
	int		shaders[64][2], numshaders, i, j;

	BuildRoom (built, 1);
	Begin (&f, 46, 17);
	Lump (&f, 0);
	Bytes (&f, "{}", 3);
	PutZeros (&f, 1);
	Lump (&f, 1);		// one for each brush, and the arch's last
	numshaders = numbrushes + 1;
	for (i=0 ; i<numbrushes ; i++)
	{
		shaders[i][0] = brushes[i].flags;
		shaders[i][1] = brushes[i].contents;
	}
	shaders[i][0] = SURF_SLICK;
	shaders[i][1] = SOLID;
	for (i=0 ; i<numshaders ; i++)
	{
		PutZeros (&f, 64);
		Bytes (&f, shaders[i], 8);
	}
	Lump (&f, 2);
	for (i=0 ; i<numplanes ; i++)
		Bytes (&f, &planes[i], 16);
	Lump (&f, 3);
	for (i=0 ; i<numnodes ; i++)
	{
		Bytes (&f, &nodes[i], 12);
		PutZeros (&f, 24);
	}
	Lump (&f, 4);
	for (i=0 ; i<numleafs ; i++)
	{
		PutInt (&f, 0);
		PutInt (&f, leafs[i].area);
		PutZeros (&f, 24);
		PutInt (&f, 0);		// the arch, in them all
		PutInt (&f, 1);
		PutInt (&f, leafs[i].first);
		PutInt (&f, leafs[i].count);
	}
	Lump (&f, 5);
	for (i=0 ; i<numleafs ; i++)
		PutInt (&f, 1);
	Lump (&f, 6);
	Bytes (&f, leafbrushes, numleafbrushes * 4);
	Lump (&f, 7);
	for (i=0 ; i<3 ; i++)
	{
		Bytes (&f, built[i].mins, 24);
		PutInt (&f, i ? 2 : 0);
		PutInt (&f, i ? 0 : 2);
		PutInt (&f, built[i].firstbrush);
		PutInt (&f, built[i].numbrushes);
	}
	Lump (&f, 8);
	for (i=0 ; i<numbrushes ; i++)
	{
		PutInt (&f, brushes[i].first);
		PutInt (&f, brushes[i].numsides);
		PutInt (&f, i);
	}
	Lump (&f, 9);
	for (i=0 ; i<numbrushes ; i++)
		for (j=0 ; j<brushes[i].numsides ; j++)
		{
			PutInt (&f, brushes[i].planes[j]);
			PutInt (&f, i);
		}
	Lump (&f, 10);
	for (i=0 ; i<9 ; i++)
	{
		PutFloat (&f, arch[i%3][0]);
		PutFloat (&f, 256 + i/3*64);
		PutFloat (&f, arch[i%3][1]);
		PutZeros (&f, 32);
	}
	Lump (&f, 13);		// a flat face first, which stops nothing itself
	for (i=0 ; i<2 ; i++)
	{
		PutInt (&f, numshaders - 1);
		PutInt (&f, 0);
		PutInt (&f, i ? 2 : 1);
		PutInt (&f, 0);
		PutInt (&f, 9);
		PutZeros (&f, 76);
		PutInt (&f, i ? 3 : 0);
		PutInt (&f, i ? 3 : 0);
	}
	Lump (&f, -1);
	return f;
}
