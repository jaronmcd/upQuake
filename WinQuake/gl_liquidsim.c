/*
Copyright (C) 1996-1997 Id Software, Inc.
Copyright (C) 2026 the upQuake developers
Modified 2026-12-30 for where Quake III's pictures lie.
Modified 2026-12-20 for buoyancy on impact waves and selectable update rates.
Modified 2026-12-16 for water current support.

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
// gl_liquidsim.c -- each body of liquid moving as a whole
//
// Each body of water, slime or lava (gl_liquid.c's FindBodies) is a grid of
// columns over its surface, each as deep as the liquid goes there.  What
// disturbs it (gl_liquidfx.c: a splash, a blast, something wading or
// swimming, a bubble breaking) raises or presses down the columns there,
// and the liquid flows from the higher columns to the lower, so it runs out
// across the body as waves, comes back off the walls and runs up them,
// until the liquid's own thickness, the floor's drag and breaking have
// worn it down.  A blast under a small pool heaves the whole of it; one in
// a channel runs along it as a surge.  Liquid hanging over air is one body
// with the liquid over it: its underside moves with its top, both as one,
// and what's out of the liquid there is down.
//
// Liquid goes on under a bridge's deck, a ledge or a low arch, and bodies
// of a liquid at one height whose liquid meets under one are one body.  A
// wave reaching it goes on under with a share of its power, the long
// swell more than the short ripples and the less the wider it is, and
// comes out the other side; the rest comes back off it.
//
// Waves on deep liquid go faster the longer they are, so a disturbance
// sorts itself out as it spreads: long swells run ahead, short ripples
// follow.  Each body carries three bands of wavelength, each on its own
// grid and moving at its own speed (slower in the shallows, where every
// wave slows), and a disturbance is shared between them by its size;
// what's drawn is their sum.  The short band's columns are 4 units across,
// the others' coarser.
//
// Each column's level and the flow across each of its sides go forward a
// fixed step at a time, on the GPU (gl_shader.c): the flow across a side
// gathers as the level falls away across it, and the level changes by
// what flows in and out (linear shallow water, its speed from each band's
// wavelength and the depth).  What slows the flow:
// - the liquid's thickness, as its Carreau-Yasuda law gives it at the
//   rate the waves shear it, which is the faster the higher they stand
//   (struck hard, slime thins and rings out further);
// - the floor's drag, where the waves' flow reaches down to it, through
//   the layer the liquid shears over above the floor: worked out for each
//   liquid's law by summing the shear rates up from the floor, where the
//   liquid doesn't move, through a stress falling to none at the layer's
//   top, after Muller et al., "Flow and hydrodynamic shear stress inside a
//   printing needle during biofabrication", PLOS ONE 15(7), 2020;
// - breaking, where a wave stands too steep, or too high for the depth;
// - and a little more for all that isn't worked out here.
// A body that has settled sleeps until it's disturbed again.
//
// What's drawn from it, once a frame it moved: the level and its slope,
// and the highest the level's been lately, for the liquid shader, the
// caustics under it and the wet stone beside it.

#include <SDL.h>
#include "quakedef.h"

#undef	min
#define	min(a,b)	((a) < (b) ? (a) : (b))
#undef	max
#define	max(a,b)	((a) > (b) ? (a) : (b))

#define	SIM_BANDS		3
#define	SIM_GRAVITY		800			// Quake's, units a second squared
#define	SIM_METRES		LIQUID_METRES
#define	SIM_DEEPEST		256			// as deep as a column's taken to be
#define	SIM_CELL		4			// the short band's columns, across
#define	SIM_QUIET		0.02		// how high a body's waves stand, as far as is known, when it's taken to have settled
#define	SIM_SETTLE		1.5			// seconds it's then brought to rest over
#define	SIM_SPREAD		0.25		// how fast waves thin as they spread, a second, as far as that's known
#define	SIM_DRY			2.0			// how fast the highest mark falls, units a second
#define	SIM_LEVEL		0.02		// how fast the level settles back of its own, a second (what's added near a wall needn't stay)
#define	MAX_SIM_BODIES	64
#define	MAX_SIM_PENDING	64
#define	NO_HANG			-1e9f		// a column with no underside

static const float	bandlength[SIM_BANDS] = {24, 64, 256};	// the wavelength each band carries
static const int	bandscale[SIM_BANDS] = {1, 2, 4};		// its columns, as many short ones across
static const float	bandleast[SIM_BANDS] = {0.3, 0.16, 0.1};	// how much its flow slows a second, for all that isn't worked out

// How each liquid answers being disturbed.  How thick it is follows the
// Carreau-Yasuda law, in Pa s at a shear rate a second:
//
//   viscosity = thin + (rest - thin) * (1 + (corner * shear) ^ a) ^ ((n - 1) / a)
//
// Still, it's as thick as it gets; sheared hard, it thins towards a floor.
// Water doesn't thin at all.  Slime is a gel that breaks down when it's
// struck, so a hard hit rings out further than a soft one.  Lava is a
// thousand times thicker again and thins a little: its short waves are
// smoothed away as they're made, and it only heaves.
#define	SIM_KINDS	LIQUID_KINDS		// the liquids' laws, liquid.c

typedef struct
{
	int			kind;			// in flows
	int			number;			// its number in gl_liquid.c's bodies
	float		z;				// its surface's height (its underside's, where it has only that)
	qboolean	top;			// it has one, open to the air above it (not only an underside)
	float		origin[2];		// its grids' corner in the world
	int			size[2];		// the short band's grid, in columns; the others' as many over their scale
	byte		*open;			// the short band's columns the liquid's in: 1 open, 2 under a lid
	float		*hang;			// and the height of its underside over each, where it hangs over air (else NO_HANG)
	GLuint		state[SIM_BANDS][2];	// each band's level, flow and how near the liquid (gl_shader.c); the latest and the next
	GLuint		ground[SIM_BANDS];		// what doesn't change: how fast the flow goes, the floor's drag, the depth
	GLuint		shown[2];		// slope, level, the highest mark; the latest and the next
	int			now, shownnow;	// which of each pair is the latest
	float		place[4];		// from the world's x and y to where in shown
	float		amp[SIM_BANDS];	// how high its waves stand, as far as is known
	double		settle;			// being brought to rest, until this cl.time (0: not)
	qboolean	awake;
	GLuint		press[1];		// what lies on it, in its finest band (0: not made yet)
	qboolean	pressed;		// anything lies on it this frame
	double		stirred;		// when what lies on it last moved
} simbody_t;

static simbody_t	simbodies[MAX_SIM_BODIES];
static int			numsimbodies;
static int			*bodysim;		// each of gl_liquid.c's bodies' here, -1 for none
static int			numbodysim;

// What raises or presses down a body's columns: a hat (a rise ringed by a
// trough, adding no liquid; pressed down, below 0) or a push (a rise
// ahead and a trough behind), shared out over a time
typedef struct
{
	int		body;
	float	x, y;			// in the world
	float	height;			// all told: how high the middle stands (a push, ahead)
	float	share[SIM_BANDS];	// of it in each band
	float	way[2];			// a push's way; 0, 0: a hat
	double	start, end;		// cl.time
} simsource_t;

// Keep the strongest nearby effects cheap to sample on the CPU. Body
// pressure is excluded so a floating limb cannot amplify its own wave.
#define MAX_IMPACTS 32
typedef struct {
	int body;
	float x, y, height, width, speed;
	float wall[4];	// distance to each bank, zero if out of reach
	double start;
} impact_t;
static impact_t impacts[MAX_IMPACTS];
static int nextimpact;

static simsource_t	pending[MAX_SIM_PENDING];
static int			numpending;

// What presses on a body's surface, a frame at a time: where, the liquid
// it pushes down and aside (cubic units) and its breadth on the surface;
// key: who it is, to tell it from one frame to the next
typedef struct
{
	int		key, body;
	float	x, y, volume, size;
} simpress_t;

#define	MAX_SIM_LYING	256
static simpress_t	lying[2][MAX_SIM_LYING];	// this frame's, gathering, and the last's
static int			numlying[2], lyingnow;
static GLuint		nopress;		// a texel of nothing, for a body nothing lies on

// While a body moves, its surface is drawn as a mesh of squares
// SIM_MESH units across, raised and lowered with its level: by all of it
// where it's deep, and less over the shallows, so where it meets a bank
// its edge stays on the bank
#define	SIM_MESH		8
#define	SIM_MESH_DEPTH	12		// as deep as the level moves the surface wholly
#define	MAX_SIM_POLY	32
static float		*meshverts;		// x, y, z, how much the level moves it, s, t
static int			nummeshverts, maxmeshverts;
static int			*surfmesh;		// each world surface's first vertex and how many, three to a triangle
static int			numsurfmesh;

static double		simtime;	// cl.time the bodies have reached
static qboolean		sim_ok;		// framebuffers and float textures, and a texture unit to draw from

// GLQuake names its textures by counting; these are reused from one map
// to the next
static GLuint		*simnames;
static int			numsimnames, usedsimnames;
static GLuint		simfbo;

static PFNGLGENFRAMEBUFFERSPROC			qglGenFramebuffers;
static PFNGLBINDFRAMEBUFFERPROC			qglBindFramebuffer;
static PFNGLFRAMEBUFFERTEXTURE2DPROC	qglFramebufferTexture2D;
static PFNGLCHECKFRAMEBUFFERSTATUSPROC	qglCheckFramebufferStatus;
static PFNGLACTIVETEXTUREPROC			qglActiveTexture;

/*
=============================================================================

WHAT SLOWS IT

=============================================================================
*/

// the shear rate a second at which a liquid's viscosity times that rate
// is a stress
static double ShearRate (const liquidflow_t *f, double stress)
{
	double	lo, hi, mid, rate;
	int		i;

	lo = -12;		// powers of ten
	hi = 9;
	for (i=0 ; i<44 ; i++)
	{
		mid = (lo + hi) / 2;
		rate = pow (10, mid);
		if (LiquidViscosity (f, rate) * rate < stress)
			lo = mid;
		else
			hi = mid;
	}
	return pow (10, (lo + hi) / 2);
}

// A layer of liquid sheared by the floor under it: the stress is the
// floor's at the floor and falls evenly to none at the layer's top.  At
// each height the liquid shears at the rate at which its viscosity times
// that rate is the stress there, and moves as fast as those rates summed
// up from the floor, where it doesn't move.  How fast it moves on the
// whole, over how thick the layer is, for each stress at the floor (a
// sixth of a decade apart, from a millionth of a pascal)
#define	SIM_STRESSES	64
#define	SIM_LAYER_STEPS	48
static double	layerflow[SIM_KINDS][SIM_STRESSES];

static double StressAt (double i)
{
	return pow (10, -6 + i / 6);
}

static void LayerFlows (void)
{
	double	stress, u, du, mean;
	int		k, i, m;

	for (k=0 ; k<SIM_KINDS ; k++)
		for (i=0 ; i<SIM_STRESSES ; i++)
		{
			stress = StressAt (i);
			u = mean = 0;
			for (m=0 ; m<SIM_LAYER_STEPS ; m++)
			{
				du = ShearRate (&liquidflows[k], stress * (1 - (m + 0.5) / SIM_LAYER_STEPS)) / SIM_LAYER_STEPS;
				mean += (u + du / 2) / SIM_LAYER_STEPS;
				u += du;
			}
			layerflow[k][i] = mean;
		}
}

// the stress at the floor that moves a layer of a liquid thick metres
// thick at speed metres a second on the whole
static double FloorStress (int kind, double speed, double thick)
{
	double	want, t;
	int		i;

	want = speed / thick;
	if (want <= layerflow[kind][0])
		return StressAt (0) * want / layerflow[kind][0];		// as thick as it gets, so in step
	for (i=1 ; i<SIM_STRESSES ; i++)
		if (layerflow[kind][i] >= want)
			break;
	if (i == SIM_STRESSES)
		return StressAt (SIM_STRESSES - 1) * want / layerflow[kind][SIM_STRESSES - 1];
	t = log (want / layerflow[kind][i-1]) / log (layerflow[kind][i] / layerflow[kind][i-1]);
	return StressAt (i - 1 + t);
}

// a band's wavenumber (a metre) and how fast it turns (a second), at a
// depth in units
static void BandWave (int band, float depth, double *k, double *w)
{
	*k = 2 * M_PI / (bandlength[band] * SIM_METRES);
	*w = sqrt (SIM_GRAVITY * SIM_METRES * *k * tanh (*k * depth * SIM_METRES));
}

// How much the floor's drag slows a band's flow, a second, at a depth in
// units, under a wave a unit high.  The floor shears the liquid over a
// layer as thick as its own thickness lets a wave's to-and-fro reach up
// in the wave's time (all the way up, in the shallows or in lava); the
// flow at the floor under a wave is less than the column's on the whole
// the deeper it is, and the drag on that slows the whole column.
static float FloorDrag (int kind, int band, float depth)
{
	const liquidflow_t	*f = &liquidflows[kind];
	double			k, w, h, floor, whole, nu, layer, stress;
	int				i;

	if (depth < 1)
		depth = 1;
	BandWave (band, depth, &k, &w);
	h = depth * SIM_METRES;
	floor = SIM_METRES * w / sinh (k * h < 20 ? k * h : 20);
	whole = SIM_METRES * w / (k * h);
	nu = f->rest / f->density;
	stress = 0;
	for (i=0 ; i<4 ; i++)
	{
		layer = sqrt (2 * nu / w);
		if (layer > h)
			layer = h;
		stress = FloorStress (kind, floor, layer);
		nu = stress / (f->density * ShearRate (f, stress));		// as thick as it is at the floor
	}
	return stress / (f->density * h * whole);
}

// How much a liquid's own thickness slows a band's flow, a second, with
// its waves a height high: a wave dies by twice the viscosity (over the
// density) times its wavenumber squared, its flow twice that; the shear
// rate is about twice the wavenumber times how fast it turns times its
// height
#define	SIM_HEIGHTS		28		// a unit's hundredth, doubling each two
static float	thickness[SIM_KINDS][SIM_BANDS][SIM_HEIGHTS];

static void Thicknesses (void)
{
	double	k, w, shear, nu;
	int		kind, band, i;

	for (kind=0 ; kind<SIM_KINDS ; kind++)
		for (band=0 ; band<SIM_BANDS ; band++)
		{
			BandWave (band, SIM_DEEPEST * 4, &k, &w);
			for (i=0 ; i<SIM_HEIGHTS ; i++)
			{
				shear = 2 * k * w * 0.01 * pow (2, i / 2.0) * SIM_METRES;
				nu = LiquidViscosity (&liquidflows[kind], shear) / liquidflows[kind].density;
				thickness[kind][band][i] = fmin (4 * nu * k * k, 400);
			}
		}
}

static float Thickness (int kind, int band, float height)
{
	float	x;
	int		i;

	x = height > 0.01 ? 2 * log2 (height / 0.01) : 0;
	i = (int)x;
	if (i >= SIM_HEIGHTS - 1)
		return thickness[kind][band][SIM_HEIGHTS - 1];
	x -= i;
	return thickness[kind][band][i] * (1 - x) + thickness[kind][band][i+1] * x;
}

/*
=============================================================================

THE BODIES

=============================================================================
*/

static GLuint SimName (void)
{
	if (usedsimnames == numsimnames)
	{
		simnames = realloc (simnames, (numsimnames + 16) * sizeof(*simnames));
		if (!simnames)
			Sys_Error ("SimName: out of memory");
		while (numsimnames < usedsimnames + 16)
			simnames[numsimnames++] = texture_extension_number++;
	}
	return simnames[usedsimnames++];
}

static void SimTexture (GLuint name, GLint format, int width, int height, float *data, GLint filter)
{
	glBindTexture (GL_TEXTURE_2D, name);
	glTexImage2D (GL_TEXTURE_2D, 0, format, width, height, 0, GL_RGBA, GL_FLOAT, data);
	glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
	glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
	glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
}

// whether (x, y) is inside a face's corners, which go round it either way
static qboolean InFace (float *xy, int n, float x, float y)
{
	int		i, j;
	qboolean	in;

	in = false;
	for (i=0, j=n-1 ; i<n ; j=i++)
		if ((xy[i*2+1] > y) != (xy[j*2+1] > y)
		&& x < xy[j*2] + (xy[i*2] - xy[j*2]) * (y - xy[j*2+1]) / (xy[i*2+1] - xy[j*2+1]))
			in = !in;
	return in;
}

#define	MAX_SIM_CORNERS	64

static int SimFaceCorners (model_t *m, msurface_t *s, float *xy)
{
	int		i, e, n;
	float	*v;

	n = s->numedges < MAX_SIM_CORNERS ? s->numedges : MAX_SIM_CORNERS;
	for (i=0 ; i<n ; i++)
	{
		e = m->surfedges[s->firstedge + i];
		v = m->vertexes[e >= 0 ? m->edges[e].v[0] : m->edges[-e].v[1]].position;
		xy[i*2] = v[0];
		xy[i*2+1] = v[1];
	}
	return n;
}

// how deep the liquid is under (x, y) from its surface at z, as far as
// SIM_DEEPEST; 0 where it's not there
static float ColumnDepth (float x, float y, float z)
{
	trace_t	trace;
	vec3_t	start, end;

	start[0] = end[0] = x;
	start[1] = end[1] = y;
	start[2] = z - 0.5;
	end[2] = z - SIM_DEEPEST;
	memset (&trace, 0, sizeof(trace));
	trace.fraction = 1;
	trace.allsolid = true;
	VectorCopy (end, trace.endpos);
	SV_RecursiveHullCheck (cl.worldmodel->hulls, 0, 0, 1, start, end, &trace);
	if (trace.startsolid || trace.allsolid)
		return 0;
	return 0.5 + trace.fraction * (SIM_DEEPEST - 0.5);
}

// how thick liquid hanging over air is over (x, y), from its underside at
// z up to its top at most (or a ceiling under that), as far as SIM_DEEPEST
static float HangingDepth (float x, float y, float z, float top)
{
	trace_t	trace;
	vec3_t	start, end;

	top = fminf (top, z + SIM_DEEPEST);
	if (top <= z + 0.5)
		return 0;
	start[0] = end[0] = x;
	start[1] = end[1] = y;
	start[2] = z + 0.5;
	end[2] = top;
	memset (&trace, 0, sizeof(trace));
	trace.fraction = 1;
	trace.allsolid = true;
	VectorCopy (end, trace.endpos);
	SV_RecursiveHullCheck (cl.worldmodel->hulls, 0, 0, 1, start, end, &trace);
	if (trace.startsolid || trace.allsolid)
		return 0;
	return 0.5 + trace.fraction * (top - z - 0.5);
}

// a convex polygon's part (n corners, x y z each) on one side of where
// its axis is at, the side keep (1 above, -1 below)
static int ClipPoly (float *in, int n, float *out, int axis, float at, int keep)
{
	float	*a, *b, da, db, t;
	int		i, k, count;

	count = 0;
	for (i=0 ; i<n && count<MAX_SIM_POLY-1 ; i++)
	{
		a = in + i*3;
		b = in + ((i + 1) % n)*3;
		da = (a[axis] - at) * keep;
		db = (b[axis] - at) * keep;
		if (da >= 0)
		{
			VectorCopy (a, (out + count*3));
			count++;
		}
		if ((da >= 0) != (db >= 0))
		{
			t = da / (da - db);
			for (k=0 ; k<3 ; k++)
				out[count*3 + k] = a[k] + (b[k] - a[k]) * t;
			count++;
		}
	}
	return count;
}

// how deep a body is at (x, y), between its columns' middles
static float DepthAt (simbody_t *b, float *depth, float x, float y)
{
	float	fx, fy, d[4];
	int		ix, iy, k, cx, cy;

	fx = (x - b->origin[0]) / SIM_CELL - 0.5;
	fy = (y - b->origin[1]) / SIM_CELL - 0.5;
	ix = (int)floor (fx);
	iy = (int)floor (fy);
	fx -= ix;
	fy -= iy;
	for (k=0 ; k<4 ; k++)
	{
		cx = ix + (k & 1);
		cy = iy + (k >> 1);
		d[k] = cx >= 0 && cy >= 0 && cx < b->size[0] && cy < b->size[1] ? depth[cy*b->size[0] + cx] : 0;
	}
	return (d[0] * (1 - fx) + d[1] * fx) * (1 - fy) + (d[2] * (1 - fx) + d[3] * fx) * fy;
}

static void MeshVertex (simbody_t *b, float *depth, msurface_t *s, float *p)
{
	float	*v;

	if (nummeshverts == maxmeshverts)
	{
		maxmeshverts = maxmeshverts ? maxmeshverts * 2 : 65536;
		meshverts = realloc (meshverts, maxmeshverts * 6 * sizeof(float));
		if (!meshverts)
			Sys_Error ("MeshVertex: out of memory");
	}
	v = meshverts + nummeshverts*6;
	VectorCopy (p, v);
	v[3] = fminf (DepthAt (b, depth, p[0], p[1]) / SIM_MESH_DEPTH, 1);
	v[4] = DotProduct (p, s->texinfo->vecs[0]);		// as Quake's own (gl_warp.c)
	v[5] = DotProduct (p, s->texinfo->vecs[1]);
	if (cl.worldmodel->quake3)
	{	// which leaves out how far it's shifted: Quake III's isn't without it
		v[4] += s->texinfo->vecs[0][3];
		v[5] += s->texinfo->vecs[1][3];
	}
	nummeshverts++;
}

static float *SurfCorner (model_t *m, msurface_t *s, int i)
{
	int		e;

	e = m->surfedges[s->firstedge + (i + s->numedges) % s->numedges];
	return m->vertexes[e >= 0 ? m->edges[e].v[0] : m->edges[-e].v[1]].position;
}

// A surface's corners for its mesh, into face: those on a straight line
// between the corners either side of them left out, as the map's compiler
// adds one wherever another face's corner meets an edge, and a long edge
// can gather many.  Each cut into rows and squares adds a corner at most,
// so there must be room for four more; 0 where there isn't even so (and
// it's drawn flat, as the map has it: all of it, never part)
static int MeshCorners (model_t *m, msurface_t *s, float *face)
{
	float	*p, *v, *q;
	vec3_t	pq, pv, c;
	float	len;
	int		i, n;

	n = 0;
	for (i=0 ; i<s->numedges ; i++)
	{
		p = SurfCorner (m, s, i - 1);
		v = SurfCorner (m, s, i);
		q = SurfCorner (m, s, i + 1);
		VectorSubtract (q, p, pq);
		VectorSubtract (v, p, pv);
		CrossProduct (pq, pv, c);
		len = Length (pq);
		if (len > 0 && Length (c) < 0.1f * len)
			continue;		// within a tenth of a unit of the line from p to q
		if (n == MAX_SIM_POLY - 4 - 1)
			return 0;
		VectorCopy (v, (face + n*3));
		n++;
	}
	return n;
}

// a surface of a body cut into its squares, each a fan of triangles
static void BuildMesh (simbody_t *b, float *depth, model_t *m, msurface_t *s)
{
	float	face[MAX_SIM_POLY*3], row[MAX_SIM_POLY*3], cut[MAX_SIM_POLY*3], cell[MAX_SIM_POLY*3], x, y, lo[2], hi[2];
	int		i, n, nr, nc, k, first;

	first = nummeshverts;
	i = s - m->surfaces;
	n = MeshCorners (m, s, face);
	if (n < 3)
	{
		surfmesh[i*2] = first;
		surfmesh[i*2+1] = 0;
		return;
	}
	lo[0] = lo[1] = 999999;
	hi[0] = hi[1] = -999999;
	for (i=0 ; i<n ; i++)
		for (k=0 ; k<2 ; k++)
		{
			lo[k] = fminf (lo[k], face[i*3+k]);
			hi[k] = fmaxf (hi[k], face[i*3+k]);
		}
	for (y=floor (lo[1] / SIM_MESH) * SIM_MESH ; y<hi[1] ; y+=SIM_MESH)
	{
		nr = ClipPoly (face, n, cut, 1, y, 1);
		nr = ClipPoly (cut, nr, row, 1, y + SIM_MESH, -1);
		if (nr < 3)
			continue;
		for (x=floor (lo[0] / SIM_MESH) * SIM_MESH ; x<hi[0] ; x+=SIM_MESH)
		{
			nc = ClipPoly (row, nr, cut, 0, x, 1);
			nc = ClipPoly (cut, nc, cell, 0, x + SIM_MESH, -1);
			for (k=2 ; k<nc ; k++)
			{
				MeshVertex (b, depth, s, cell);
				MeshVertex (b, depth, s, cell + (k-1)*3);
				MeshVertex (b, depth, s, cell + k*3);
			}
		}
	}
	i = s - m->surfaces;
	surfmesh[i*2] = first;
	surfmesh[i*2+1] = nummeshverts - first;
}

/*
=============================================================================

UNDER A LID

Liquid goes on under what lies in it, a bridge's deck, a ledge, a low
arch (a lid).  It can't rise there, but a wave's to-and-fro reaches down
into it, the less the deeper, so the share of a wave's power moving below
the lid's underside goes on under it and the rest comes back off it, as
off a wall that stops short of the floor (Wiegel's): the long swell
mostly passes, the short ripples hardly.  A body's columns go on under a
lid within LID_REACH of its open surface, and bodies of a liquid at one
height whose columns meet there are one body, moving as one.

A column under a lid isn't drawn; its level stands for the pressure
there, as high as the liquid would stand for it.  It takes in a share of
what an open column would for the same rise, and the flow across its
sides gathers by that share as fast, so a wave goes on under it as fast
as it came; and a wave meeting columns that take in r times as much,
pushed r times as fast, goes on into them with 4r / (1 + r)^2 of its
power, the rest coming back.  It meets that where the lid begins and
again where it ends, and r is had for each band from the share that
should get through both.

And under the lid the liquid's top can't rise and fall, so a wave's
to-and-fro is held down there and dies away as it goes on: about as
e^(-0.18 k tanh (k h) x), x under the lid, for a wave of wavenumber k in
liquid h deep, which is near what gets past a box lying in the liquid x
wide (Macagno's).  The short ripples die within about their own length,
the long swell over many, so a deck lying on the liquid lets some of the
swell by and stills the ripples, the more the wider it is.  As a drag
on the flow, a wave dying away so fast going as fast as it goes: twice
that over its speed, LID_DIES of how fast it rises and falls.

=============================================================================
*/

#define	LID_REACH		256			// how far under a lid a body's columns go from its open surface
#define	LID_DEEPEST		64			// how far down into the liquid a lid can reach, the liquid going on under it
#define	LID_MOST_CELLS	(1 << 20)	// columns looked over at once for them, at most
#define	LID_LEAST		0.01		// the least r
#define	LID_DIES		0.36		// the drag under a lid on a band's flow, for how fast its waves rise and fall (times tanh kh)

enum {LID_UNTRIED, LID_NONE, LID_FREE, LID_UNDER, LID_OPEN};

// a stretch of the world round bodies of a liquid at one height: over each
// column, which of them is open over it, or which reached it under a lid
typedef struct
{
	int		contents;		// the liquid's
	float	z;
	float	origin[2];
	int		size[2];		// 0: none looked for
	byte	*state;			// LID_
	int		*body;			// gl_liquid.c's, open over it or reaching it; -1 none
	float	*draft;			// a lid's: how far down into the liquid it reaches
	float	*gap;			// and the liquid under it
	float	*floor;			// open: its floor's height, once needed (NO_HANG till then)
	int		*reach;			// in columns, from the open surface
} lidmap_t;

static int Root (int *up, int i)
{
	while (up[i] != i)
		i = up[i] = up[up[i]];
	return i;
}

static int ContentsAt (float x, float y, float z)
{
	vec3_t	p;

	p[0] = x;
	p[1] = y;
	p[2] = z;
	return R_LiquidMedium (Mod_PointInLeaf (p, cl.worldmodel)->contents);
}

// whether a lid lies on the liquid at (x, y), z its level: solid there,
// and under it, within LID_DEEPEST, the liquid; how far down it reaches,
// and how deep the liquid is under it
static qboolean LidAt (int contents, float x, float y, float z, float *draft, float *gap)
{
	float	lo, hi, mid;
	int		c, k;

	if (ContentsAt (x, y, z + 1) != CONTENTS_SOLID)
		return false;
	for (lo=0, hi=0.5 ; hi<=LID_DEEPEST ; lo=hi, hi+=8)
	{
		c = ContentsAt (x, y, z - hi);
		if (c == contents)
			break;
		if (c != CONTENTS_SOLID)
			return false;		// air under it: open liquid, or none
	}
	if (hi > LID_DEEPEST)
		return false;
	for (k=0 ; k<5 ; k++)
	{
		mid = (lo + hi) / 2;
		if (ContentsAt (x, y, z - mid) == contents)
			hi = mid;
		else
			lo = mid;
	}
	*draft = hi;
	*gap = ColumnDepth (x, y, z - hi);
	return *gap >= 2;
}

// the liquid's top and floor over a column of the map
static void LidSpan (lidmap_t *lm, int i, float *top, float *floor)
{
	float	x, y;

	if (lm->state[i] == LID_OPEN)
	{
		if (lm->floor[i] == NO_HANG)
		{
			x = lm->origin[0] + (i % lm->size[0] + 0.5) * SIM_CELL;
			y = lm->origin[1] + (i / lm->size[0] + 0.5) * SIM_CELL;
			lm->floor[i] = lm->z - ColumnDepth (x, y, lm->z);
		}
		*top = lm->z;
		*floor = lm->floor[i];
		return;
	}
	*top = lm->z - lm->draft[i];
	*floor = *top - lm->gap[i];
}

// whether the liquid over two columns side by side is one: their spans
// overlap, and the liquid's there between them
static qboolean LidMeets (lidmap_t *lm, int a, int b)
{
	float	ta, fa, tb, fb, top, floor;

	LidSpan (lm, a, &ta, &fa);
	LidSpan (lm, b, &tb, &fb);
	top = fminf (ta, tb);
	floor = fmaxf (fa, fb);
	if (top - floor < 1)
		return false;
	return ContentsAt (lm->origin[0] + ((a % lm->size[0]) + (b % lm->size[0]) + 1) * 0.5f * SIM_CELL,
		lm->origin[1] + ((a / lm->size[0]) + (b / lm->size[0]) + 1) * 0.5f * SIM_CELL, (top + floor) / 2) == lm->contents;
}

// The map over the faces of bodies (gl_liquid.c's) at one height, those
// with their top in a list; the columns under lids reached from each
// body's open surface (the nearest), and the bodies whose columns meet
// joined in up
static void LidMap (lidmap_t *lm, model_t *m, const int *list, int count, const int *surfbody, int numsurf,
	int kind, float z, float *mins, float *maxs, int *up)
{
	msurface_t	*s;
	float		xy[MAX_SIM_CORNERS*2];
	int			*queue, head, tail, cells, i, j, k, n, x, y, x0, x1, y0, y1, c, nb;
	static const int	way[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};

	memset (lm, 0, sizeof(*lm));
	lm->contents = CONTENTS_WATER - kind;		// water, slime, lava as the liquids' kinds go
	lm->z = z;
	for (k=0 ; k<2 ; k++)
	{
		lm->origin[k] = floor ((mins[k] - LID_REACH) / SIM_CELL - 1) * SIM_CELL;
		lm->size[k] = (int)ceil ((maxs[k] + LID_REACH - lm->origin[k]) / SIM_CELL) + 1;
	}
	cells = lm->size[0] * lm->size[1];
	if (cells > LID_MOST_CELLS)
	{
		lm->size[0] = lm->size[1] = 0;
		return;
	}
	lm->state = calloc (cells, 1);
	lm->body = malloc (cells * sizeof(int));
	lm->draft = calloc (cells, sizeof(float));
	lm->gap = calloc (cells, sizeof(float));
	lm->floor = malloc (cells * sizeof(float));
	lm->reach = calloc (cells, sizeof(int));
	queue = malloc (cells * sizeof(int));
	if (!lm->state || !lm->body || !lm->draft || !lm->gap || !lm->floor || !lm->reach || !queue)
		Sys_Error ("LidMap: out of memory");
	for (i=0 ; i<cells ; i++)
	{
		lm->body[i] = -1;
		lm->floor[i] = NO_HANG;
	}

	// open over each column under a face, as BuildBody has them: under a
	// top face, or over an underside (no lid there, the liquid's surface
	// being its own underside)
	for (i=0, s=m->surfaces ; i<numsurf ; i++, s++)
	{
		if (surfbody[i] < 0)
			continue;
		for (k=0 ; k<count && list[k] != surfbody[i] ; k++)
			;
		if (k == count)
			continue;
		n = SimFaceCorners (m, s, xy);
		x0 = y0 = 999999;
		x1 = y1 = -999999;
		for (j=0 ; j<n ; j++)
		{
			x0 = min (x0, (int)floor ((xy[j*2] - lm->origin[0]) / SIM_CELL));
			x1 = max (x1, (int)floor ((xy[j*2] - lm->origin[0]) / SIM_CELL));
			y0 = min (y0, (int)floor ((xy[j*2+1] - lm->origin[1]) / SIM_CELL));
			y1 = max (y1, (int)floor ((xy[j*2+1] - lm->origin[1]) / SIM_CELL));
		}
		for (y=max (y0, 0) ; y<=min (y1, lm->size[1] - 1) ; y++)
			for (x=max (x0, 0) ; x<=min (x1, lm->size[0] - 1) ; x++)
				if (InFace (xy, n, lm->origin[0] + (x + 0.5) * SIM_CELL, lm->origin[1] + (y + 0.5) * SIM_CELL))
				{
					lm->state[y*lm->size[0] + x] = LID_OPEN;
					lm->body[y*lm->size[0] + x] = surfbody[i];
				}
	}

	// out from the open surface's edge under the lids round it, the
	// nearest body first to each column
	head = tail = 0;
	for (i=0 ; i<cells ; i++)
		if (lm->state[i] == LID_OPEN)
		{
			x = i % lm->size[0];
			y = i / lm->size[0];
			for (k=0 ; k<4 ; k++)
				if (x + way[k][0] >= 0 && x + way[k][0] < lm->size[0] && y + way[k][1] >= 0 && y + way[k][1] < lm->size[1]
					&& lm->state[i + way[k][1]*lm->size[0] + way[k][0]] != LID_OPEN)
				{
					queue[tail++] = i;
					break;
				}
		}
	while (head < tail)
	{
		c = queue[head++];
		x = c % lm->size[0];
		y = c / lm->size[0];
		for (k=0 ; k<4 ; k++)
		{
			if (x + way[k][0] < 0 || x + way[k][0] >= lm->size[0] || y + way[k][1] < 0 || y + way[k][1] >= lm->size[1])
				continue;
			nb = c + way[k][1]*lm->size[0] + way[k][0];
			if (lm->state[nb] == LID_UNTRIED)
				lm->state[nb] = LidAt (lm->contents, lm->origin[0] + (x + way[k][0] + 0.5) * SIM_CELL,
					lm->origin[1] + (y + way[k][1] + 0.5) * SIM_CELL, z, &lm->draft[nb], &lm->gap[nb]) ? LID_FREE : LID_NONE;
			if (lm->state[nb] == LID_FREE)
			{
				if (lm->reach[c] + 1 > LID_REACH / SIM_CELL || !LidMeets (lm, c, nb))
					continue;
				lm->state[nb] = LID_UNDER;
				lm->body[nb] = lm->body[c];
				lm->reach[nb] = lm->reach[c] + 1;
				queue[tail++] = nb;
			}
			else if (lm->state[nb] == LID_UNDER && Root (up, lm->body[nb]) != Root (up, lm->body[c]) && LidMeets (lm, c, nb))
				up[Root (up, lm->body[nb])] = Root (up, lm->body[c]);
		}
	}
	free (queue);
}

static void FreeLidMap (lidmap_t *lm)
{
	free (lm->state);
	free (lm->body);
	free (lm->draft);
	free (lm->gap);
	free (lm->floor);
	free (lm->reach);
	memset (lm, 0, sizeof(*lm));
}

// The share of a band's waves' power that goes on under a lid (Wiegel's):
// that carried below its underside, gap over the floor of liquid depth
// deep, as a wave's to-and-fro dies away downward.  And from that, r for
// the columns under it, so that through both ends that share gets by.
static float LidShare (int band, float depth, float gap)
{
	double	k, f, t, r;

	if (depth <= 0 || gap >= depth)
		return 1;
	k = 2 * M_PI / bandlength[band];
	f = (2*k*gap + sinh (2*k*gap)) / (2*k*depth + sinh (2*k*depth));
	t = sqrt (f);		// at each end
	r = t < 1e-6 ? t / 4 : ((2 - t) - 2 * sqrt (1 - t)) / t;
	return (float)fmax (r, LID_LEAST);
}

/*
===============
BuildBody

A body's grids: its columns from its faces, each column's depth, and for
each band what doesn't change (gl_shader.c's step): how fast the flow
across its right side and its top side goes for the level's fall across
it (the band's wave speed squared, for the shallower of the two columns;
none where either isn't in the liquid), the floor's drag and the depth.
A coarser band's column is in the liquid where most of the short ones it
covers are, as deep as they are on the whole.

The body is those of gl_liquid.c's whose group is its own (those whose
liquid meets under a lid), and its columns go on under lids as the map of
them (lm, or none) has them reaching from its own.  There, a column has
r for each band (LidShare: what of a band's waves gets by), in place of
the depth, as how much more it rises for what it takes in than an open
one (1 / r, below 0 for under a lid); the flow across a side gathers
by r as fast, as the two columns' rs make it between them; and its drag
is the floor's for the liquid under the lid, as much again for the
lid's underside, and what the lid's holding the waves down takes
(LID_DIES).  It doesn't break: there's no surface there.

Where the liquid hangs over air (surfhang: gl_liquid.c's undersides), a
column is as deep as the liquid is thick there, and has no floor to drag
on.  The top and the underside move as one: what raises the one raises
the other, as the liquid between them doesn't give.
===============
*/
static void BuildBody (simbody_t *b, model_t *m, const int *group, int root, lidmap_t *lm, const int *surfbody,
	int numsurf, const byte *surfhang)
{
	static float	drag[SIM_BANDS][SIM_DEEPEST + 1];
	msurface_t		*s;
	float			xy[MAX_SIM_CORNERS*2], mins[2], maxs[2], *depth, *gap, *data, *g, *cdepth, *cgap, *cshare, h, h2, gp, r2,
					under, cx, cy;
	double			k, w;
	int				i, j, n, x, y, band, scale, w0, h0, x0, x1, y0, y1, count, hung, lidded, sx, sy, lx, ly;
	byte			*floorless, *chung, *clid;

#define	OURS(i)	(surfbody[i] >= 0 && group[surfbody[i]] == root)

	mins[0] = mins[1] = 999999;
	maxs[0] = maxs[1] = -999999;
	for (i=0, s=m->surfaces ; i<numsurf ; i++, s++)
		if (OURS (i))
		{
			n = SimFaceCorners (m, s, xy);
			for (j=0 ; j<n ; j++)
			{
				mins[0] = fminf (mins[0], xy[j*2]);
				mins[1] = fminf (mins[1], xy[j*2+1]);
				maxs[0] = fmaxf (maxs[0], xy[j*2]);
				maxs[1] = fmaxf (maxs[1], xy[j*2+1]);
			}
		}
	for (i=0 ; i<lm->size[0]*lm->size[1] ; i++)
		if (lm->state[i] == LID_UNDER && group[lm->body[i]] == root)
		{
			cx = lm->origin[0] + (i % lm->size[0]) * SIM_CELL;
			cy = lm->origin[1] + (i / lm->size[0]) * SIM_CELL;
			mins[0] = fminf (mins[0], cx);
			mins[1] = fminf (mins[1], cy);
			maxs[0] = fmaxf (maxs[0], cx + SIM_CELL);
			maxs[1] = fmaxf (maxs[1], cy + SIM_CELL);
		}

	// a column of nothing all round, and as many short columns as make
	// the coarsest band's whole; on the world's columns, as the lids' map is
	scale = bandscale[SIM_BANDS - 1];
	for (j=0 ; j<2 ; j++)
	{
		n = (int)ceil ((maxs[j] - mins[j]) / (SIM_CELL * scale)) + 2;
		b->size[j] = n * scale;
		b->origin[j] = floor (((mins[j] + maxs[j]) / 2 - b->size[j] * SIM_CELL / 2) / SIM_CELL) * SIM_CELL;
	}
	w0 = b->size[0];
	h0 = b->size[1];
	b->place[0] = 1.0 / (w0 * SIM_CELL);
	b->place[1] = 1.0 / (h0 * SIM_CELL);
	b->place[2] = -b->origin[0] * b->place[0];
	b->place[3] = -b->origin[1] * b->place[1];

	b->open = calloc (w0 * h0, 1);
	b->hang = malloc (w0 * h0 * sizeof(float));
	depth = calloc (w0 * h0, sizeof(float));
	gap = calloc (w0 * h0, sizeof(float));
	data = malloc (w0 * h0 * 4 * sizeof(float));
	floorless = calloc (w0 * h0, 1);
	cdepth = malloc (w0 * h0 * sizeof(float));
	cgap = malloc (w0 * h0 * sizeof(float));
	cshare = malloc (w0 * h0 * sizeof(float));
	chung = malloc (w0 * h0);
	clid = malloc (w0 * h0);
	if (!b->open || !b->hang || !depth || !gap || !data || !floorless || !cdepth || !cgap || !cshare || !chung || !clid)
		Sys_Error ("BuildBody: out of memory");
	for (i=0 ; i<w0*h0 ; i++)
		b->hang[i] = NO_HANG;

	// the short columns under its faces, and over its undersides
	for (i=0, s=m->surfaces ; i<numsurf ; i++, s++)
	{
		if (!OURS (i))
			continue;
		under = surfhang && surfhang[i] ? s->plane->dist / s->plane->normal[2] : NO_HANG;
		n = SimFaceCorners (m, s, xy);
		x0 = y0 = 999999;
		x1 = y1 = -999999;
		for (j=0 ; j<n ; j++)
		{
			x0 = min (x0, (int)floor ((xy[j*2] - b->origin[0]) / SIM_CELL));
			x1 = max (x1, (int)floor ((xy[j*2] - b->origin[0]) / SIM_CELL));
			y0 = min (y0, (int)floor ((xy[j*2+1] - b->origin[1]) / SIM_CELL));
			y1 = max (y1, (int)floor ((xy[j*2+1] - b->origin[1]) / SIM_CELL));
		}
		x0 = max (x0, 0);
		y0 = max (y0, 0);
		x1 = min (x1, w0 - 1);
		y1 = min (y1, h0 - 1);
		for (y=y0 ; y<=y1 ; y++)
			for (x=x0 ; x<=x1 ; x++)
			{
				j = y*w0 + x;
				if ((b->open[j] && (under == NO_HANG || b->hang[j] != NO_HANG))
					|| !InFace (xy, n, b->origin[0] + (x + 0.5) * SIM_CELL, b->origin[1] + (y + 0.5) * SIM_CELL))
					continue;
				b->open[j] = 1;
				if (under != NO_HANG)
					b->hang[j] = under;
			}
	}
	for (y=0 ; y<h0 ; y++)
		for (x=0 ; x<w0 ; x++)
		{
			j = y*w0 + x;
			cx = b->origin[0] + (x + 0.5) * SIM_CELL;
			cy = b->origin[1] + (y + 0.5) * SIM_CELL;
			if (!b->open[j])
			{	// under a lid, as reached from its own
				lx = (int)floor ((cx - lm->origin[0]) / SIM_CELL);
				ly = (int)floor ((cy - lm->origin[1]) / SIM_CELL);
				if (lx < 0 || ly < 0 || lx >= lm->size[0] || ly >= lm->size[1])
					continue;
				i = ly*lm->size[0] + lx;
				if (lm->state[i] != LID_UNDER || group[lm->body[i]] != root)
					continue;
				b->open[j] = 2;
				depth[j] = lm->draft[i] + lm->gap[i];
				gap[j] = lm->gap[i];
				continue;
			}
			if (b->hang[j] != NO_HANG)
			{
				depth[j] = HangingDepth (cx, cy, b->hang[j], b->top ? b->z : b->hang[j] + SIM_DEEPEST);
				floorless[j] = 1;
			}
			else
				depth[j] = ColumnDepth (cx, cy, b->z);
			gap[j] = depth[j];
			if (depth[j] <= 0)
				b->open[j] = 0;
		}

	for (band=0 ; band<SIM_BANDS ; band++)
	{
		scale = bandscale[band];
		sx = w0 / scale;
		sy = h0 / scale;
		for (i=0 ; i<=SIM_DEEPEST ; i++)
			drag[band][i] = FloorDrag (b->kind, band, i);

		// each column's depth, the liquid's under a lid over it, and r
		for (y=0 ; y<sy ; y++)
			for (x=0 ; x<sx ; x++)
			{
				h = gp = 0;
				count = hung = lidded = 0;
				for (j=0 ; j<scale*scale ; j++)
				{
					i = (y*scale + j/scale)*w0 + x*scale + j%scale;
					if (b->open[i])
					{
						h += depth[i];
						gp += gap[i];
						count++;
						hung += floorless[i];
						lidded += b->open[i] == 2;
					}
				}
				n = y*sx + x;
				cdepth[n] = count * 2 > scale * scale || (scale == 1 && count) ? h / count : 0;
				cgap[n] = count ? gp / count : 0;
				chung[n] = hung * 2 > count;		// no floor under most of it
				clid[n] = lidded * 2 > count;
				cshare[n] = clid[n] ? LidShare (band, cdepth[n], cgap[n]) : 1;
			}
		for (y=0 ; y<sy ; y++)
			for (x=0 ; x<sx ; x++)
			{
				n = y*sx + x;
				g = data + n*4;
				h = cdepth[n];
				g[0] = g[1] = g[2] = g[3] = 0;
				if (h <= 0)
					continue;
				if (clid[n])
				{
					BandWave (band, h, &k, &w);
					g[2] = 2 * drag[band][(int)fminf (cgap[n], SIM_DEEPEST)] + LID_DIES * w * tanh (k * h * SIM_METRES);
					g[3] = -1 / cshare[n];
				}
				else
				{
					g[2] = drag[band][chung[n] ? SIM_DEEPEST : (int)fminf (h, SIM_DEEPEST)];
					g[3] = h;
				}
				if (x + 1 < sx && (h2 = cdepth[n+1]) > 0)
				{
					BandWave (band, fminf (h, h2), &k, &w);
					r2 = 2 * cshare[n] * cshare[n+1] / (cshare[n] + cshare[n+1]);
					g[0] = (w / k) * (w / k) / (SIM_METRES * SIM_METRES) * r2;
				}
				if (y + 1 < sy && (h2 = cdepth[n+sx]) > 0)
				{
					BandWave (band, fminf (h, h2), &k, &w);
					r2 = 2 * cshare[n] * cshare[n+sx] / (cshare[n] + cshare[n+sx]);
					g[1] = (w / k) * (w / k) / (SIM_METRES * SIM_METRES) * r2;
				}
			}
		b->ground[band] = SimName ();
		SimTexture (b->ground[band], GL_RGBA32F, sx, sy, data, GL_NEAREST);

		memset (data, 0, sx * sy * 4 * sizeof(float));
		for (j=0 ; j<2 ; j++)
		{
			b->state[band][j] = SimName ();
			SimTexture (b->state[band][j], GL_RGBA32F, sx, sy, data, GL_LINEAR);
		}
	}
	memset (data, 0, w0 * h0 * 4 * sizeof(float));
	for (j=0 ; j<2 ; j++)
	{
		b->shown[j] = SimName ();
		SimTexture (b->shown[j], GL_RGBA16F, w0, h0, data, GL_LINEAR);
	}
	for (i=0, s=m->surfaces ; i<numsurf ; i++, s++)
		if (OURS (i))
			BuildMesh (b, depth, m, s);
	free (depth);
	free (gap);
	free (data);
	free (floorless);
	free (cdepth);
	free (cgap);
	free (cshare);
	free (chung);
	free (clid);
	b->now = b->shownnow = 0;
	b->awake = false;
	b->settle = 0;
	memset (b->amp, 0, sizeof(b->amp));
#undef	OURS
}

/*
===============
R_LiquidSimNewMap

The world's bodies of liquid (gl_liquid.c's FindBodies): each world
surface's body, -1 for none, and each body's kind (water, slime, lava;
any other isn't moved).  Bodies of a liquid at one height near enough
each other for it to meet under a lid are looked over together (LidMap),
and those whose liquid meets are one here.
===============
*/
void R_LiquidSimNewMap (int numbodies, const int *surfbody, int numsurf, const int *bodykinds, const byte *surfhang)
{
	model_t		*m;
	msurface_t	*s;
	simbody_t	*b;
	lidmap_t	lm;
	float		start, *bz, *box, xy[MAX_SIM_CORNERS*2], gapx, gapy;
	int			i, j, k, n, cells, *last, *up, *near, *group, *list, count;
	byte		*top;

	for (i=0 ; i<numsimbodies ; i++)
	{
		free (simbodies[i].open);
		free (simbodies[i].hang);
	}
	numsimbodies = 0;
	numpending = 0;
	nextimpact = 0;
	memset (impacts, 0, sizeof (impacts));
	numlying[0] = numlying[1] = 0;
	simtime = 0;
	free (bodysim);
	bodysim = NULL;
	numbodysim = 0;
	free (surfmesh);
	surfmesh = NULL;
	numsurfmesh = 0;
	nummeshverts = 0;
	m = cl.worldmodel;
	if (!sim_ok || !m || !surfbody || numbodies <= 0)
		return;
	surfmesh = calloc (numsurf * 2, sizeof(int));
	if (!surfmesh)
		Sys_Error ("R_LiquidSimNewMap: out of memory");
	numsurfmesh = numsurf;
	bodysim = malloc (numbodies * sizeof(int));
	if (!bodysim)
		Sys_Error ("R_LiquidSimNewMap: out of memory");
	numbodysim = numbodies;
	for (i=0 ; i<numbodies ; i++)
		bodysim[i] = -1;

	// the textures are named again from the first, and those the last map
	// had that this doesn't need are emptied
	for (i=0 ; i<usedsimnames ; i++)
	{
		glBindTexture (GL_TEXTURE_2D, simnames[i]);
		glTexImage2D (GL_TEXTURE_2D, 0, GL_RGBA16F, 1, 1, 0, GL_RGBA, GL_FLOAT, NULL);
	}
	usedsimnames = 0;

	start = Sys_FloatTime ();
	bz = malloc (numbodies * sizeof(float));
	box = malloc (numbodies * 4 * sizeof(float));
	last = malloc (numbodies * sizeof(int));
	up = malloc (numbodies * sizeof(int));
	near = malloc (numbodies * sizeof(int));
	group = malloc (numbodies * sizeof(int));
	list = malloc (numbodies * sizeof(int));
	top = calloc (numbodies, 1);
	if (!bz || !box || !last || !up || !near || !group || !list || !top)
		Sys_Error ("R_LiquidSimNewMap: out of memory");

	// each body's height, whether it has a top, and the top's extent
	for (i=0 ; i<numbodies ; i++)
	{
		bz[i] = -999999;
		box[i*4] = box[i*4+1] = 999999;
		box[i*4+2] = box[i*4+3] = -999999;
		last[i] = -1;
		up[i] = near[i] = i;
		group[i] = -1;
	}
	for (j=0, s=m->surfaces ; j<numsurf ; j++, s++)
	{
		i = surfbody[j];
		if (i < 0 || i >= numbodies || bodykinds[i] < 0 || bodykinds[i] >= SIM_KINDS)
			continue;
		last[i] = j;
		if (surfhang && surfhang[j])
			continue;
		bz[i] = fmaxf (bz[i], s->plane->dist / s->plane->normal[2]);
		top[i] = 1;
		n = SimFaceCorners (m, s, xy);
		for (k=0 ; k<n ; k++)
		{
			box[i*4] = fminf (box[i*4], xy[k*2]);
			box[i*4+1] = fminf (box[i*4+1], xy[k*2+1]);
			box[i*4+2] = fmaxf (box[i*4+2], xy[k*2]);
			box[i*4+3] = fmaxf (box[i*4+3], xy[k*2+1]);
		}
	}

	// those of a liquid at one height whose liquid could meet under a lid
	for (i=0 ; i<numbodies ; i++)
		for (j=i+1 ; j<numbodies ; j++)
		{
			if (!top[i] || !top[j] || bodykinds[i] != bodykinds[j] || fabs (bz[i] - bz[j]) > 1)
				continue;
			gapx = fmaxf (box[i*4] - box[j*4+2], box[j*4] - box[i*4+2]);
			gapy = fmaxf (box[i*4+1] - box[j*4+3], box[j*4+1] - box[i*4+3]);
			if (gapx <= 2 * LID_REACH && gapy <= 2 * LID_REACH)
				near[Root (near, j)] = Root (near, i);
		}

	cells = 0;
	for (i=0 ; i<numbodies && numsimbodies<MAX_SIM_BODIES ; i++)
	{
		if (last[i] < 0 || Root (near, i) != i)
			continue;

		// those near each other looked over together, joined where their
		// liquid meets under a lid; one with no top, alone
		memset (&lm, 0, sizeof(lm));
		count = 0;
		for (j=0 ; j<numbodies ; j++)
			if (last[j] >= 0 && Root (near, j) == i)
				list[count++] = j;
		if (top[i])
		{
			float	mins[2] = {999999, 999999}, maxs[2] = {-999999, -999999};

			for (k=0 ; k<count ; k++)
			{
				j = list[k];
				mins[0] = fminf (mins[0], box[j*4]);
				mins[1] = fminf (mins[1], box[j*4+1]);
				maxs[0] = fmaxf (maxs[0], box[j*4+2]);
				maxs[1] = fmaxf (maxs[1], box[j*4+3]);
			}
			LidMap (&lm, m, list, count, surfbody, numsurf, bodykinds[i], bz[i], mins, maxs, up);
		}
		for (k=0 ; k<count ; k++)
			group[list[k]] = Root (up, list[k]);

		for (k=0 ; k<count && numsimbodies<MAX_SIM_BODIES ; k++)
		{
			if (group[list[k]] != list[k])
				continue;
			b = &simbodies[numsimbodies];
			memset (b, 0, sizeof(*b));
			b->kind = bodykinds[list[k]];
			b->z = -999999;
			for (j=0 ; j<count ; j++)
				if (group[list[j]] == list[k] && top[list[j]])
				{
					b->z = fmaxf (b->z, bz[list[j]]);
					b->top = true;
				}
			if (!b->top)
				b->z = m->surfaces[last[list[k]]].plane->dist / m->surfaces[last[list[k]]].plane->normal[2];
			BuildBody (b, m, group, list[k], &lm, surfbody, numsurf, surfhang);
			b->number = list[k];
			for (j=0 ; j<count ; j++)
				if (group[list[j]] == list[k])
					bodysim[list[j]] = numsimbodies;
			cells += b->size[0] * b->size[1];
			numsimbodies++;
		}
		FreeLidMap (&lm);
	}
	free (bz);
	free (box);
	free (last);
	free (up);
	free (near);
	free (group);
	free (list);
	free (top);
	currenttexture = -1;		// bound here behind GL_Bind's back
	Con_DPrintf ("%i bodies of liquid moving, %i columns, %i triangles, %.0f ms\n", numsimbodies, cells, nummeshverts / 3,
		(Sys_FloatTime () - start) * 1000);
}

/*
=============================================================================

WHAT DISTURBS IT

=============================================================================
*/

// the body whose surface p is on (or just beside), as an index here; -1
// for none.  under: whether it's the underside of liquid hanging over air
// there, where what's out of the liquid is down, not up
static int BodyAt (vec3_t p, qboolean *under)
{
	simbody_t	*b;
	float		d, best;
	int			i, k, x, y, dx, dy, found;

	found = -1;
	best = 6;
	*under = false;
	for (i=0, b=simbodies ; i<numsimbodies ; i++, b++)
	{
		x = (int)floor ((p[0] - b->origin[0]) / SIM_CELL);
		y = (int)floor ((p[1] - b->origin[1]) / SIM_CELL);
		for (dy=-1 ; dy<=1 ; dy++)
			for (dx=-1 ; dx<=1 ; dx++)
			{
				if (x + dx < 0 || x + dx >= b->size[0] || y + dy < 0 || y + dy >= b->size[1])
					continue;
				k = (y + dy)*b->size[0] + x + dx;
				if (b->open[k] != 1)
					continue;		// not open, or under a lid
				if (b->top && (d = fabs (p[2] - b->z)) <= best)
				{
					found = i;
					best = d;
					*under = false;
				}
				if (b->hang[k] != NO_HANG && (d = fabs (p[2] - b->hang[k])) < best)
				{
					found = i;
					best = d;
					*under = true;
				}
			}
	}
	return found;
}

static qboolean WetCell (simbody_t *b, int x, int y)
{
	return x >= 0 && x < b->size[0] && y >= 0 && y < b->size[1]
		&& b->open[y * b->size[0] + x] != 0;
}

// Find the nearest bank in each grid direction once, at impact time.
// Columns under a bridge are continuous water, not reflecting banks.
static void ImpactBanks (impact_t *w)
{
	simbody_t *b = &simbodies[w->body];
	float xy[2] = {w->x - b->origin[0], w->y - b->origin[1]};
	int i, axis, step, cell[2];

	for (i = 0; i < 4; i++)
	{
		axis = i / 2;
		step = (i & 1) ? 1 : -1;
		cell[0] = floorf (xy[0] / SIM_CELL);
		cell[1] = floorf (xy[1] / SIM_CELL);
		w->wall[i] = 0;
		while (WetCell (b, cell[0], cell[1]))
		{
			float edge = (cell[axis] + (step > 0)) * SIM_CELL;
			float distance = (edge - xy[axis]) * step;
			if (distance > 2 * w->speed + 3 * w->width)
				break;
			cell[axis] += step;
			if (!WetCell (b, cell[0], cell[1]))
				w->wall[i] = distance;
		}
	}
}

// Mirror the sample across a bank, then fold the path back at the bounce.
// Reject paths crossing dry columns or hitting a gap in the bank.
static float ImpactPulse (impact_t *w, float x, float y, float radius, int bank)
{
	simbody_t *b = &simbodies[w->body];
	float d[2] = {x - w->x, y - w->y};
	float distance, phase, wall = 0;
	int axis = 0, step = 0, i, n;

	if (bank >= 0)
	{
		step = (bank & 1) ? 1 : -1;
		axis = bank / 2;
		wall = step * w->wall[bank];
		if (!wall || step * (wall - d[axis]) <= 0)
			return 0;
		d[axis] = 2 * wall - d[axis];
	}
	distance = sqrtf (d[0]*d[0] + d[1]*d[1]);
	phase = (distance - radius) / w->width;
	if (fabsf (phase) >= 3)
		return 0;
	if (bank >= 0)
	{
		float t = wall / d[axis];
		int cx = floorf ((w->x + t*d[0] - b->origin[0]) / SIM_CELL);
		int cy = floorf ((w->y + t*d[1] - b->origin[1]) / SIM_CELL);
		int edge = (int)roundf (((axis ? w->y : w->x) + wall - b->origin[axis]) / SIM_CELL);
		if (axis)
			cy = edge - (step < 0);
		else
			cx = edge - (step < 0);
		if (WetCell (b, cx, cy))
			return 0;
	}
	n = (int)ceilf (2 * distance / SIM_CELL);
	for (i = 0; i < n; i++)
	{
		float t = (i + 0.5f) / n;
		float p[2] = {t*d[0], t*d[1]};
		// A midpoint exactly on the bank belongs to its wet side.
		if (bank >= 0)
			p[axis] = wall - step * fmaxf (0.01f, fabsf (p[axis] - wall));
		if (!WetCell (b, floorf ((w->x + p[0] - b->origin[0]) / SIM_CELL),
			floorf ((w->y + p[1] - b->origin[1]) / SIM_CELL)))
			return 0;
	}
	return (bank < 0 ? 1 : 0.45f) * (1 - 2 * phase * phase) * expf (-phase * phase);
}

float R_LiquidWaveOffset (vec3_t surface)
{
	int i, bank, body = -1;
	float offset = 0;
	qboolean under;

	if (!ENHANCED (r_liquids))
		return 0;
	for (i = 0; i < MAX_IMPACTS; i++)
	{
		impact_t *w = &impacts[i];
		float age = cl.time - w->start;
		float radius, pulse, reach;
		if (!w->height || age < 0 || age >= 2)
			continue;
		radius = age * w->speed;
		reach = radius + 3 * w->width;
		if (fabsf (surface[0] - w->x) > reach || fabsf (surface[1] - w->y) > reach)
			continue;
		if (body < 0)
		{
			body = BodyAt (surface, &under);
			if (body < 0 || under)
				return 0;
		}
		if (w->body != body)
			continue;
		pulse = ImpactPulse (w, surface[0], surface[1], radius, -1);
		for (bank = 0; bank < 4; bank++)
			if (w->wall[bank] > 0 && w->wall[bank] <= reach)
				pulse += ImpactPulse (w, surface[0], surface[1], radius, bank);
		offset += w->height * (1 - age * 0.5f) * pulse / sqrtf (1 + radius / w->width);
	}
	return fmaxf (-4, fminf (4, offset));
}

// how a disturbance size units wide is shared out between the bands:
// most to the band whose waves it would raise most, those about 4.4 times
// as long as it is wide
static void Shares (float size, float *share)
{
	float	sum, x;
	int		band;

	sum = 0;
	for (band=0 ; band<SIM_BANDS ; band++)
	{
		x = log (size * 4.44 / bandlength[band]);
		share[band] = exp (-x * x / (2 * 0.6 * 0.6));
		sum += share[band];
	}
	for (band=0 ; band<SIM_BANDS ; band++)
		share[band] /= sum;
}

// as Shares, for a disturbance depth units under the surface: each band's
// waves reach it as much as exp(-k depth) for their k, so from deeper down
// the longer ones carry more of it.  How much of it reaches it at all
static float Reaches (float size, float depth, float *share)
{
	float	sum;
	int		band;

	Shares (size, share);
	if (depth <= 0)
		return 1;
	sum = 0;
	for (band=0 ; band<SIM_BANDS ; band++)
	{
		share[band] *= exp (-2 * M_PI * depth / bandlength[band]);
		sum += share[band];
	}
	for (band=0 ; band<SIM_BANDS ; band++)
		share[band] /= sum;
	return sum;
}

static void AddSource (int n, vec3_t org, float height, const float *share, float *way, double start, double end)
{
	simsource_t	*src;
	int			i, weakest;

	if (numpending == MAX_SIM_PENDING)
	{	// the weakest makes way
		weakest = 0;
		for (i=1 ; i<numpending ; i++)
			if (fabs (pending[i].height) < fabs (pending[weakest].height))
				weakest = i;
		if (fabs (pending[weakest].height) > fabs (height))
			return;
		pending[weakest] = pending[--numpending];
	}
	src = &pending[numpending++];
	src->body = n;
	src->x = org[0];
	src->y = org[1];
	src->height = height;
	memcpy (src->share, share, sizeof(src->share));
	src->way[0] = way ? way[0] : 0;
	src->way[1] = way ? way[1] : 0;
	// none of it before where the bodies have got to
	if (start < simtime)
	{
		end += simtime - start;
		start = simtime;
	}
	src->start = start;
	src->end = end;
}

static void Wake (simbody_t *b, float height, float *share)
{
	int		band;

	for (band=0 ; band<SIM_BANDS ; band++)
		b->amp[band] = fmaxf (b->amp[band], fabs (height) * share[band]);
	b->awake = true;
	b->settle = 0;
}

/*
===============
R_LiquidDisturb

Something raises a liquid's surface at org (on it) height units in the
middle, size units across, ringed by a trough (below 0, presses it down,
ringed by a rise), over time seconds from now
===============
*/
void R_LiquidDisturb (vec3_t org, float height, float size, float time)
{
	float		share[SIM_BANDS];
	int			n;
	qboolean	under;

	if (!ENHANCED (r_liquids) || (n = BodyAt (org, &under)) < 0)
		return;
	if (under)
		height = -height;		// out of it is down
	Shares (size, share);
	if (!under && fabsf (height) >= 1 && size >= 6)
	{
		impact_t *w = &impacts[nextimpact];
		nextimpact = (nextimpact + 1) % MAX_IMPACTS;
		w->body = n;
		w->x = org[0];
		w->y = org[1];
		w->start = cl.time;
		w->height = fmaxf (-8, fminf (8, height));
		w->width = fmaxf (4, fminf (24, size * 0.5f));
		w->speed = sqrtf (SIM_GRAVITY * (share[0] * bandlength[0]
			+ share[1] * bandlength[1] + share[2] * bandlength[2]) / (2 * M_PI));
		ImpactBanks (w);
	}
	AddSource (n, org, height, share, NULL, cl.time, cl.time + fmaxf (time, 0));
	Wake (&simbodies[n], height, share);
}

/*
===============
R_LiquidPush

Something size units across moving through a liquid at vel, over the last
frametime seconds, in its surface at org, or depth units under it there:
it pushes the liquid up ahead of it and leaves a trough behind, a wave
that stands the higher the faster it goes, and is left behind it as it
goes.  Ahead of it the liquid is driven up by the head its speed gives
it, v*v/2g, most of which flows away round its sides: a quarter of it
stands, as it looked wading and swimming e1m1's water.  Quake moves a
player through water at 112 to 224 units a second, which raises 2 units
walking and the most, 4, running; the third of a unit that walking
raised before (two units at 320 a second) didn't show.  From under the
surface, less of it reaches it the deeper it is, the short waves first
(Reaches)
===============
*/
#define	PUSH_SHARE	0.25	// of the head its speed gives the liquid, standing ahead of it
#define	PUSH_MOST	4.0		// as high as that stands, however fast it goes

void R_LiquidPush (vec3_t org, vec3_t vel, float size, float depth, float frametime)
{
	float		share[SIM_BANDS], way[2], speed, height, rate;
	int			n;
	qboolean	under;

	speed = sqrt (vel[0]*vel[0] + vel[1]*vel[1]);
	if (speed < 1 || frametime <= 0 || !ENHANCED (r_liquids) || (n = BodyAt (org, &under)) < 0)
		return;
	way[0] = vel[0] / speed;
	way[1] = vel[1] / speed;
	height = fminf (PUSH_SHARE * speed * speed / (2 * SIM_GRAVITY), PUSH_MOST);
	height *= Reaches (size, depth, share);
	// it's over a place for as long as it takes to go its width, and
	// raises the wave over that while it's there
	rate = height * speed / size * (under ? -1 : 1);
	AddSource (n, org, rate * frametime, share, way, cl.time - frametime, cl.time);
	Wake (&simbodies[n], height, share);
}

/*
===============
R_LiquidPress

Something in a liquid's surface at org (on it) pushes volume cubic units
of liquid down and aside (below 0, drawing it up), size units across
there; key tells it from one frame to the next.  Each frame it's there
the liquid moves out from under it, and back as it lets up, as its
thickness lets it.  What lies still lies in a level surface, so a caller
presses only what the liquid hasn't yet flowed back round
===============
*/
void R_LiquidPress (vec3_t org, float volume, float size, int key)
{
	simpress_t	*p;
	int			n;
	qboolean	under;

	if (!sim_ok || !volume || size <= 0 || numlying[lyingnow] == MAX_SIM_LYING
		|| !ENHANCED (r_liquids) || (n = BodyAt (org, &under)) < 0)
		return;
	p = &lying[lyingnow][numlying[lyingnow]++];
	p->key = key;
	p->body = n;
	p->x = org[0];
	p->y = org[1];
	p->volume = under ? -volume : volume;
	p->size = size;
}

// how deep what lies on the surface presses it in its middle (in units),
// spread across a band of a body's columns (in units) as it is
static float PressHeight (simpress_t *p, float spread)
{
	return p->volume / (2 * M_PI * spread * spread);
}

// how far what lies on each body has moved since the last frame, as the
// height of liquid it's moved: what's come and gone all of it, what's
// moved across the surface as much of it as it's moved out of its own
// place.  A body something's moved on is woken, and kept from settling.
static void Stirred (void)
{
	simpress_t	*p, *q;
	float		moved[MAX_SIM_BODIES], most[MAX_SIM_BODIES], h, d;
	int			i, j, last = !lyingnow, n;

	memset (moved, 0, sizeof(moved));
	memset (most, 0, sizeof(most));
	for (i=0, p=lying[lyingnow] ; i<numlying[lyingnow] ; i++, p++)
	{
		h = fabs (p->volume) / (M_PI * 0.25 * p->size * p->size);
		for (j=0, q=lying[last] ; j<numlying[last] ; j++, q++)
			if (q->key == p->key && q->body == p->body)
				break;
		if (j == numlying[last])
			d = h;		// come
		else
		{
			d = sqrt ((p->x - q->x) * (p->x - q->x) + (p->y - q->y) * (p->y - q->y));
			d = fabs (p->volume - q->volume) / (M_PI * 0.25 * p->size * p->size) + h * fminf (d / p->size, 1);
		}
		moved[p->body] += d;
		if (p->size > most[p->body])
			most[p->body] = p->size;
	}
	for (j=0, q=lying[last] ; j<numlying[last] ; j++, q++)
	{
		for (i=0, p=lying[lyingnow] ; i<numlying[lyingnow] ; i++, p++)
			if (q->key == p->key && q->body == p->body)
				break;
		if (i == numlying[lyingnow])
		{	// gone
			moved[q->body] += fabs (q->volume) / (M_PI * 0.25 * q->size * q->size);
			if (q->size > most[q->body])
				most[q->body] = q->size;
		}
	}
	for (n=0 ; n<numsimbodies ; n++)
		if (moved[n] > 0.05)
		{
			float	share[SIM_BANDS];

			Shares (most[n], share);
			Wake (&simbodies[n], moved[n], share);
			simbodies[n].stirred = cl.time;
		}
}

/*
=============================================================================

STEPPING IT

=============================================================================
*/

// how much a band's flow slows a second on the whole in a body, for its
// thickness at how high its waves stand, and as it's brought to rest
static float BandSlows (simbody_t *b, int band)
{
	return bandleast[band] + Thickness (b->kind, band, b->amp[band]) + (b->settle ? 3.0 : 0);
}

static void Quad (void)
{
	glBegin (GL_QUADS);
	glVertex2f (-1, -1);
	glVertex2f (1, -1);
	glVertex2f (1, 1);
	glVertex2f (-1, 1);
	glEnd ();
}

static void Target (GLuint tex, int width, int height)
{
	qglFramebufferTexture2D (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
	glViewport (0, 0, width, height);
}

static void Input (int k, GLuint tex)
{
	qglActiveTexture (GL_TEXTURE0 + SIM_PASS_UNIT + k);
	glBindTexture (GL_TEXTURE_2D, tex);
}

// a body that's settled: all of it at rest, until something disturbs it
static void SettleBody (simbody_t *b)
{
	int		band, j;

	glClearColor (0, 0, 0, 0);
	for (band=0 ; band<SIM_BANDS ; band++)
		for (j=0 ; j<2 ; j++)
		{
			Target (b->state[band][j], b->size[0] / bandscale[band], b->size[1] / bandscale[band]);
			glClear (GL_COLOR_BUFFER_BIT);
		}
	for (j=0 ; j<2 ; j++)
	{
		Target (b->shown[j], b->size[0], b->size[1]);
		glClear (GL_COLOR_BUFFER_BIT);
	}
	b->awake = false;
	b->settle = 0;
	memset (b->amp, 0, sizeof(b->amp));
}

// what lies on a body this frame (n here), the heaviest of it, drawn
// into the press of its finest band, whose columns can keep it under what
// lies there; the coarser bands' would spread it out round it, and it's
// a weight on the surface, not a wave to be shared by its length.  The
// others' presses are left empty.
static void Lying (simbody_t *b, int n)
{
	simpress_t	*p, *got[SIM_PRESSES];
	float		data[SIM_PRESSES*4], spread;
	int			i, j, count, sx, sy, from = !lyingnow;

	count = 0;
	for (i=0, p=lying[from] ; i<numlying[from] ; i++, p++)
	{
		if (p->body != n)
			continue;
		for (j=count ; j>0 && fabs (got[j-1]->volume) < fabs (p->volume) ; j--)
			if (j < SIM_PRESSES)
				got[j] = got[j-1];
		if (j < SIM_PRESSES)
		{
			got[j] = p;
			if (count < SIM_PRESSES)
				count++;
		}
	}
	b->pressed = count > 0;
	if (!count)
		return;

	sx = b->size[0];
	sy = b->size[1];
	if (!b->press[0])
	{
		b->press[0] = SimName ();
		SimTexture (b->press[0], GL_RGBA16F, sx, sy, NULL, GL_NEAREST);
		currenttexture = -1;
	}
	for (i=0 ; i<count ; i++)
	{
		// within its breadth, or a column or so
		spread = fmaxf (got[i]->size * 0.2f, SIM_CELL * 0.75f);
		data[i*4] = (got[i]->x - b->origin[0]) / SIM_CELL;
		data[i*4+1] = (got[i]->y - b->origin[1]) / SIM_CELL;
		data[i*4+2] = SIM_CELL * SIM_CELL / (2 * spread * spread);
		data[i*4+3] = PressHeight (got[i], spread);
	}
	GLSL_UseSimPress (count, data);
	Target (b->press[0], sx, sy);
	Quad ();
}

/*
===============
Step

One step of a body from cl.time t: what disturbs it now, the strongest
of it, shared into each band, and each band a step on
===============
*/
static void Step (simbody_t *b, int n, double t, double dt)
{
	float		got[SIM_SOURCES][5], source[SIM_SOURCES*4], way[SIM_SOURCES*4], rates[4];
	float		amount, cell, spread;
	simsource_t	*src;
	int			i, j, count, band, sx, sy;

	count = 0;
	for (i=0, src=pending ; i<numpending ; i++, src++)
	{
		if (src->body != n || src->end < t || src->start >= t + dt)
			continue;
		if (src->end - src->start < dt)
		{	// all at once, in the step it starts in
			if (src->start < t)
				continue;
			amount = src->height;
		}
		else
			amount = src->height * (fmin (src->end, t + dt) - fmax (src->start, t)) / (src->end - src->start);
		// kept strongest first
		for (j=count ; j>0 && fabs (got[j-1][2]) < fabs (amount) ; j--)
			if (j < SIM_SOURCES)
				memcpy (got[j], got[j-1], sizeof(got[j]));
		if (j < SIM_SOURCES)
		{
			got[j][0] = src->x;
			got[j][1] = src->y;
			got[j][2] = amount;
			got[j][3] = i;
			if (count < SIM_SOURCES)
				count++;
		}
	}

	for (band=0 ; band<SIM_BANDS ; band++)
	{
		cell = SIM_CELL * bandscale[band];
		spread = bandlength[band] / 4.44 / cell;		// a hat raising the band's waves, in columns
		for (i=0 ; i<count ; i++)
		{
			src = &pending[(int)got[i][3]];
			source[i*4] = (got[i][0] - b->origin[0]) / cell;
			source[i*4+1] = (got[i][1] - b->origin[1]) / cell;
			source[i*4+2] = 1 / (2 * spread * spread);
			source[i*4+3] = got[i][2] * src->share[band];
			way[i*4] = src->way[0];
			way[i*4+1] = src->way[1];
			way[i*4+2] = src->way[0] || src->way[1];
			way[i*4+3] = 0;
		}
		sx = b->size[0] / bandscale[band];
		sy = b->size[1] / bandscale[band];
		rates[0] = dt;
		rates[1] = dt / cell;
		rates[2] = BandSlows (b, band);
		rates[3] = SIM_LEVEL + (b->settle ? 1.5 : 0);
		GLSL_UseSimStep (1.0 / sx, 1.0 / sy, rates, 2 * M_PI / bandlength[band], count, source, way);
		Target (b->state[band][!b->now], sx, sy);
		Input (0, b->state[band][b->now]);
		Input (1, b->ground[band]);
		Input (2, b->pressed && !band ? b->press[0] : nopress);
		Quad ();
	}
	b->now = !b->now;
}

// what's drawn from a body, its highest mark having fallen for time
static void Show (simbody_t *b, float time)
{
	int		band;

	GLSL_UseSimShow (1.0 / b->size[0], 1.0 / b->size[1], SIM_CELL, SIM_DRY * time);
	Target (b->shown[!b->shownnow], b->size[0], b->size[1]);
	for (band=0 ; band<SIM_BANDS ; band++)
		Input (band, b->state[band][b->now]);
	Input (SIM_BANDS, b->shown[b->shownnow]);
	Quad ();
	b->shownnow = !b->shownnow;
}

/*
===============
R_LiquidSimFrame

Once a frame, before the view's drawn: the bodies that are moving go on
to cl.time, a step at a time
===============
*/
void R_LiquidSimFrame (void)
{
	// Keep the same maximum catch-up time (1/15 second) at every rate.
	static const int rates[] = {60, 90, 120, 180};
	int hz = rates[R_WaterQuality ()];
	double dt = 1.0 / hz;
	static double	lastframe;
	simbody_t		*b;
	double			frametime;
	float			most, clear[4];
	GLint			vp[4];
	int				i, j, band, steps;
	qboolean		any, sleeping, cull;

	frametime = cl.time - lastframe;
	lastframe = cl.time;
	if (frametime < 0 || frametime > 0.5)
		frametime = 0;
	if (!sim_ok || !numsimbodies)
		return;
	if (cl.time < simtime - 0.1 || cl.time > simtime + 1 || !ENHANCED (r_liquids))
		simtime = cl.time;		// gone back, or a long way on: from here

	// what lies on the bodies this frame, against the last; it's drawn
	// from as the next is gathered
	Stirred ();
	lyingnow = !lyingnow;
	numlying[lyingnow] = 0;

	// as far as is known, how high each body's waves stand; one that's
	// settled is brought to rest, and then sleeps
	any = sleeping = false;
	for (i=0, b=simbodies ; i<numsimbodies ; i++, b++)
	{
		if (!b->awake)
			continue;
		most = 0;
		for (band=0 ; band<SIM_BANDS ; band++)
		{
			b->amp[band] *= exp (-(BandSlows (b, band) / 2 + SIM_SPREAD) * frametime);
			most = fmaxf (most, b->amp[band]);
		}
		for (j=0 ; j<numpending ; j++)
			if (pending[j].body == i)
				break;
		if (!b->settle && most < SIM_QUIET && j == numpending && cl.time - b->stirred > 0.5 && !b->pressed)
			b->settle = cl.time + SIM_SETTLE;
		if (b->settle && (j < numpending || b->stirred == cl.time))
			b->settle = 0;
		if (b->settle && cl.time >= b->settle)
			sleeping = true;
		else
			any = true;
	}

	for (steps=0 ; simtime + (steps + 1) * dt <= cl.time && steps < hz / 15 ; steps++)
		;
	if (!sleeping && (!any || !steps))
		return;

	glGetIntegerv (GL_VIEWPORT, vp);
	glGetFloatv (GL_COLOR_CLEAR_VALUE, clear);
	cull = glIsEnabled (GL_CULL_FACE);
	glDisable (GL_CULL_FACE);
	glDisable (GL_BLEND);
	glDisable (GL_ALPHA_TEST);
	glDisable (GL_DEPTH_TEST);
	GL_DisableMultitexture ();
	qglBindFramebuffer (GL_FRAMEBUFFER, simfbo);

	for (i=0, b=simbodies ; i<numsimbodies ; i++, b++)
	{
		if (!b->awake)
			continue;
		if (b->settle && cl.time >= b->settle)
		{
			SettleBody (b);
			continue;
		}
		if (steps)
			Lying (b, i);
		for (j=0 ; j<steps ; j++)
			Step (b, i, simtime + j * dt, dt);
		if (steps)
			Show (b, steps * dt);
	}

	simtime += steps * dt;
	if (cl.time - simtime > dt)
		simtime = cl.time;		// too far behind: on from here
	for (i=0 ; i<numpending ; )
		if (pending[i].end < simtime)
			pending[i] = pending[--numpending];
		else
			i++;

	qglBindFramebuffer (GL_FRAMEBUFFER, 0);
	qglActiveTexture (GL_TEXTURE0);
	GLSL_Disable ();
	glViewport (vp[0], vp[1], vp[2], vp[3]);
	glClearColor (clear[0], clear[1], clear[2], clear[3]);
	glEnable (GL_DEPTH_TEST);
	if (cull)
		glEnable (GL_CULL_FACE);
}

/*
===============
R_LiquidSimPlace

What's drawn of a body (gl_liquid.c's number) that's moving: its texture
(slope in the world's x and y, the level, the highest mark lately), and
from the world's x and y to where in it (x and y each times the first two,
and the last two added); NULL for none
===============
*/
const float *R_LiquidSimPlace (int body, GLuint *tex)
{
	simbody_t	*b;

	if (!sim_ok || body < 0 || body >= numbodysim || bodysim[body] < 0 || !ENHANCED (r_liquids))
		return NULL;
	b = &simbodies[bodysim[body]];
	if (!b->awake)
		return NULL;
	*tex = b->shown[b->shownnow];
	return b->place;
}

/*
===============
R_LiquidSimMesh

A world surface (its number) of a body that's moving, drawn as a mesh:
how many points, three to a triangle, and the first of them in verts (x,
y, z, how much the level moves it, s, t, as Quake's own); 0 for none
===============
*/
int R_LiquidSimMesh (int surf, float **verts)
{
	if (!surfmesh || surf < 0 || surf >= numsurfmesh || !surfmesh[surf*2+1])
		return 0;
	*verts = meshverts + surfmesh[surf*2]*6;
	return surfmesh[surf*2+1];
}

/*
===============
R_LiquidSimInit
===============
*/
void R_LiquidSimInit (void)
{
	GLuint	test;
	GLint	units;
	float	zero[4*4*4];

	LayerFlows ();
	Thicknesses ();

	qglGenFramebuffers = SDL_GL_GetProcAddress ("glGenFramebuffers");
	qglBindFramebuffer = SDL_GL_GetProcAddress ("glBindFramebuffer");
	qglFramebufferTexture2D = SDL_GL_GetProcAddress ("glFramebufferTexture2D");
	qglCheckFramebufferStatus = SDL_GL_GetProcAddress ("glCheckFramebufferStatus");
	qglActiveTexture = SDL_GL_GetProcAddress ("glActiveTexture");
	units = 0;
	glGetIntegerv (GL_MAX_TEXTURE_IMAGE_UNITS, &units);
	sim_ok = qglGenFramebuffers && qglBindFramebuffer && qglFramebufferTexture2D && qglCheckFramebufferStatus
		&& qglActiveTexture && units > SIM_UNIT && GLSL_SimReady ();

	// drawn into in floats
	if (sim_ok)
	{
		qglGenFramebuffers (1, &simfbo);
		memset (zero, 0, sizeof(zero));
		test = texture_extension_number++;
		SimTexture (test, GL_RGBA32F, 4, 4, zero, GL_LINEAR);
		qglBindFramebuffer (GL_FRAMEBUFFER, simfbo);
		qglFramebufferTexture2D (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, test, 0);
		sim_ok = qglCheckFramebufferStatus (GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
		qglFramebufferTexture2D (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, 0, 0);
		qglBindFramebuffer (GL_FRAMEBUFFER, 0);
		glTexImage2D (GL_TEXTURE_2D, 0, GL_RGBA16F, 1, 1, 0, GL_RGBA, GL_FLOAT, NULL);
		nopress = texture_extension_number++;
		SimTexture (nopress, GL_RGBA16F, 1, 1, zero, GL_NEAREST);
		currenttexture = -1;
	}
	if (!sim_ok)
		Con_Printf ("The liquids' bodies are drawn still\n");
}
