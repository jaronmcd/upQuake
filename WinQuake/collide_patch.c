/*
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
collide_patch.c -- Quake III's curves

From id's cm_patch.c and cm_polylib.c.  A curve is cut until it's within 16
units of true, and each flat piece becomes a facet: its own plane, and planes
around its edges that bound it.  A facet has no thickness, so a line and a
box are traced through it differently.  Theirs built each curve in globals;
here a curve being built has its own.
*/

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "collide_local.h"

#define	MAX_FACETS			1024
#define	MAX_PATCH_PLANES	2048
#define	MAX_GRID_SIZE		129
#define	MAX_BORDERS			(4+6+16+1)
#define	SUBDIVIDE_DISTANCE	16		// never more than this units away from curve
#define	PLANE_TRI_EPSILON	0.1
#define	WRAP_POINT_EPSILON	0.1
#define	POINT_EPSILON		0.1
#define	NORMAL_EPSILON		0.0001
#define	PLANE_DIST_EPSILON	0.02
#define	MAX_MAP_BOUNDS		65535
#define	MAX_POINTS_ON_WINDING	64

#define	MA(a,s,b,c)		((c)[0]=(a)[0]+(b)[0]*(s),(c)[1]=(a)[1]+(b)[1]*(s),(c)[2]=(a)[2]+(b)[2]*(s))

typedef struct
{
	float	plane[4];
	int		signbits;			// signx + (signy<<1) + (signz<<2), used as lookup during collision
} patchplane_t;

typedef struct
{
	int		surface;			// its plane
	int		numborders;
	int		borders[MAX_BORDERS];
	int		inward[MAX_BORDERS];
} facet_t;

struct patchcollide_s
{
	int		numplanes, numfacets;
	patchplane_t	*planes;
	facet_t	*facets;
};

typedef struct
{
	int		width, height, wrapwidth, wrapheight;
	float	points[MAX_GRID_SIZE][MAX_GRID_SIZE][3];	// [width][height]
} grid_t;

// a curve being built
typedef struct
{
	grid_t	grid;
	int		gridplanes[MAX_GRID_SIZE][MAX_GRID_SIZE][2];
	int		numplanes, numfacets, full;
	patchplane_t	planes[MAX_PATCH_PLANES];
	facet_t	facets[MAX_FACETS];
} build_t;

typedef struct
{
	int		numpoints;
	float	p[MAX_POINTS_ON_WINDING][3];
} winding_t;

static void Cross (const float a[3], const float b[3], float out[3])
{
	out[0] = a[1]*b[2] - a[2]*b[1];
	out[1] = a[2]*b[0] - a[0]*b[2];
	out[2] = a[0]*b[1] - a[1]*b[0];
}

static float Normalize (float v[3])
{
	float	length, ilength;

	length = Dot (v, v);
	length = sqrt (length);
	if (length)
	{
		ilength = 1/length;
		v[0] *= ilength;
		v[1] *= ilength;
		v[2] *= ilength;
	}
	return length;
}

static void Flip (const float in[4], float out[4])
{
	int		i;

	for (i=0 ; i<4 ; i++)
		out[i] = -in[i];
}

/*
==============================================================================

WINDINGS

==============================================================================
*/

static void BaseWinding (const float plane[4], winding_t *w)
{
	float	org[3], right[3], up[3], max, v;
	int		i, x;

// find the major axis
	max = -MAX_MAP_BOUNDS;
	x = 0;
	for (i=0 ; i<3 ; i++)
	{
		v = fabs(plane[i]);
		if (v > max)
		{
			x = i;
			max = v;
		}
	}
	up[0] = up[1] = up[2] = 0;
	up[x == 2 ? 0 : 2] = 1;

	v = Dot (up, plane);
	MA (up, -v, plane, up);
	Normalize (up);
	Cross (up, plane, right);
	for (i=0 ; i<3 ; i++)
	{
		org[i] = plane[i] * plane[3];
		up[i] *= MAX_MAP_BOUNDS;
		right[i] *= MAX_MAP_BOUNDS;
	}

// project a really big	axis aligned box onto the plane
	for (i=0 ; i<3 ; i++)
	{
		w->p[0][i] = org[i] - right[i];
		w->p[0][i] += up[i];
		w->p[1][i] = org[i] + right[i];
		w->p[1][i] += up[i];
		w->p[2][i] = org[i] + right[i];
		w->p[2][i] -= up[i];
		w->p[3][i] = org[i] - right[i];
		w->p[3][i] -= up[i];
	}
	w->numpoints = 4;
}

// Keeps what's in front of a plane.  0 if that's nothing.
static int Chop (winding_t *w, const float plane[4], float epsilon)
{
	float	dists[MAX_POINTS_ON_WINDING+1], dot, mid[3];
	int		sides[MAX_POINTS_ON_WINDING+1], counts[3] = {0, 0, 0};		// front, back, on
	winding_t	in;
	const float	*p1, *p2;
	int		i, j;

	in = *w;
	for (i=0 ; i<in.numpoints ; i++)
	{
		dot = Dot (in.p[i], plane);
		dot -= plane[3];
		dists[i] = dot;
		sides[i] = dot > epsilon ? 0 : dot < -epsilon ? 1 : 2;
		counts[sides[i]]++;
	}
	sides[i] = sides[0];
	dists[i] = dists[0];

	if (!counts[0])
		return 0;
	if (!counts[1])
		return 1;

	w->numpoints = 0;
	for (i=0 ; i<in.numpoints ; i++)
	{
		if (w->numpoints > MAX_POINTS_ON_WINDING - 2)
			return 0;		// more corners than a facet has edges to give it
		p1 = in.p[i];
		if (sides[i] != 1)
		{
			Copy (p1, w->p[w->numpoints]);
			w->numpoints++;
		}
		if (sides[i] == 2 || sides[i+1] == 2 || sides[i+1] == sides[i])
			continue;

	// generate a split point
		p2 = in.p[(i+1)%in.numpoints];
		dot = dists[i] / (dists[i]-dists[i+1]);
		for (j=0 ; j<3 ; j++)
		{	// avoid round off error when possible
			if (plane[j] == 1)
				mid[j] = plane[3];
			else if (plane[j] == -1)
				mid[j] = -plane[3];
			else
				mid[j] = p1[j] + dot*(p2[j]-p1[j]);
		}
		Copy (mid, w->p[w->numpoints]);
		w->numpoints++;
	}
	return 1;
}

static void WindingBounds (const winding_t *w, float mins[3], float maxs[3])
{
	int		i, j;

	Copy (w->p[0], mins);
	Copy (w->p[0], maxs);
	for (i=1 ; i<w->numpoints ; i++)
		for (j=0 ; j<3 ; j++)
		{
			if (w->p[i][j] < mins[j])
				mins[j] = w->p[i][j];
			if (w->p[i][j] > maxs[j])
				maxs[j] = w->p[i][j];
		}
}

/*
==============================================================================

THE GRID

==============================================================================
*/

// whether a quadratic curve is too far from flat for collision
static int NeedsSubdivision (const float a[3], const float b[3], const float c[3])
{
	float	cmid, lmid, delta[3];
	int		i;

	for (i=0 ; i<3 ; i++)
	{
		lmid = 0.5*(a[i] + c[i]);
		cmid = 0.5 * (0.5*(a[i] + b[i]) + 0.5*(b[i] + c[i]));
		delta[i] = cmid - lmid;
	}
	return (float)sqrt (Dot (delta, delta)) >= SUBDIVIDE_DISTANCE;
}

static void Transpose (grid_t *grid)
{
	float	temp[3];
	int		i, j, most, swap;

	most = grid->width > grid->height ? grid->width : grid->height;
	for (i=0 ; i<most ; i++)
		for (j=i+1 ; j<most ; j++)
		{
			Copy (grid->points[i][j], temp);
			Copy (grid->points[j][i], grid->points[i][j]);
			Copy (temp, grid->points[j][i]);
		}
	swap = grid->width;
	grid->width = grid->height;
	grid->height = swap;
	swap = grid->wrapwidth;
	grid->wrapwidth = grid->wrapheight;
	grid->wrapheight = swap;
}

static int SamePoint (const float a[3], const float b[3], double epsilon)
{
	float	d;
	int		i;

	for (i=0 ; i<3 ; i++)
	{
		d = a[i] - b[i];
		if (d < -epsilon || d > epsilon)
			return 0;
	}
	return 1;
}

static int SameColumn (const grid_t *grid, int a, int b, double epsilon)
{
	int		j;

	for (j=0 ; j<grid->height ; j++)
		if (!SamePoint (grid->points[a][j], grid->points[b][j], epsilon))
			return 0;
	return 1;
}

static void RemoveColumn (grid_t *grid, int column)
{
	int		j, k;

	for (j=0 ; j<grid->height ; j++)
		for (k=column+1 ; k<grid->width ; k++)
			Copy (grid->points[k][j], grid->points[k-1][j]);
	grid->width--;
}

/*
Adds columns until all the approximating points are within
SUBDIVIDE_DISTANCE from the true curve.  0 if there's no room for them.
*/
static int SubdivideColumns (grid_t *grid)
{
	float	prev[3], mid[3], next[3], (*column)[3];
	int		i, j, k, n;

	for (i=0 ; i<grid->width-2 ; )
	{
		// column i and i+2 are on the curve, and i+1 pulls it
		for (j=0 ; j<grid->height ; j++)
			if (NeedsSubdivision (grid->points[i][j], grid->points[i+1][j], grid->points[i+2][j]))
				break;
		if (j == grid->height)
		{
			// flat enough to go straight from one to the other
			RemoveColumn (grid, i+1);
			i++;
			continue;
		}
		if (grid->width + 2 > MAX_GRID_SIZE)
			return 0;
		for (j=0 ; j<grid->height ; j++)
		{
			Copy (grid->points[i][j], prev);
			Copy (grid->points[i+1][j], mid);
			Copy (grid->points[i+2][j], next);

			// columns i+1 will be replaced, column i+2 will become i+4
			for (k=grid->width-1 ; k>i+1 ; k--)
				Copy (grid->points[k][j], grid->points[k+2][j]);
			for (n=0 ; n<3 ; n++)
			{
				column = &grid->points[i+1][j];
				(*column)[n] = 0.5 * (prev[n] + mid[n]);
				grid->points[i+3][j][n] = 0.5 * (mid[n] + next[n]);
				grid->points[i+2][j][n] = 0.5 * ((*column)[n] + grid->points[i+3][j][n]);
			}
		}
		grid->width += 2;
		// the new point at i+1 may need more, so don't advance i
	}
	return 1;
}

static int RefineColumns (grid_t *grid)
{
	int		i;

	grid->wrapwidth = SameColumn (grid, 0, grid->width-1, WRAP_POINT_EPSILON);
	if (!SubdivideColumns (grid))
		return 0;
	for (i=0 ; i<grid->width-1 ; )
	{
		if (SameColumn (grid, i, i+1, POINT_EPSILON))
			RemoveColumn (grid, i+1);
		else
			i++;
	}
	return 1;
}

/*
==============================================================================

PLANES

==============================================================================
*/

static int AddPlane (build_t *b, const float plane[4])
{
	patchplane_t	*out;
	int				i;

	if (b->numplanes == MAX_PATCH_PLANES)
	{
		b->full = 1;
		return -1;
	}
	out = &b->planes[b->numplanes];
	memcpy (out->plane, plane, sizeof(out->plane));
	for (i=out->signbits=0 ; i<3 ; i++)
		if (plane[i] < 0)
			out->signbits |= 1<<i;
	return b->numplanes++;
}

static int PlaneEqual (const patchplane_t *p, const float plane[4], int *flipped)
{
	float	inverse[4];
	int		i;

	Flip (plane, inverse);
	for (i=0 ; i<2 ; i++)
	{
		const float	*other = i ? inverse : plane;

		if (fabs(p->plane[0] - other[0]) < NORMAL_EPSILON
			&& fabs(p->plane[1] - other[1]) < NORMAL_EPSILON
			&& fabs(p->plane[2] - other[2]) < NORMAL_EPSILON
			&& fabs(p->plane[3] - other[3]) < PLANE_DIST_EPSILON)
		{
			*flipped = i;
			return 1;
		}
	}
	return 0;
}

static int FindEqualPlane (build_t *b, const float plane[4], int *flipped)
{
	int		i;

	for (i=0 ; i<b->numplanes ; i++)
		if (PlaneEqual (&b->planes[i], plane, flipped))
			return i;
	*flipped = 0;
	return AddPlane (b, plane);
}

// how far off a plane a point is
static float PointOff (const build_t *b, const float p[3], int num)
{
	return Dot (p, b->planes[num].plane) - b->planes[num].plane[3];
}

static int PointOn (const build_t *b, const float p[3], int num)
{
	float	d = PointOff (b, p, num);

	return !(d < -PLANE_TRI_EPSILON || d > PLANE_TRI_EPSILON);
}

// -1 if the three don't make a triangle
static int FindPlane (build_t *b, const float p1[3], const float p2[3], const float p3[3])
{
	float	plane[4], d1[3], d2[3];
	int		i;

	Subtract (p2, p1, d1);
	Subtract (p3, p1, d2);
	Cross (d2, d1, plane);
	if (Normalize (plane) == 0)
		return -1;
	plane[3] = Dot (p1, plane);

	// see if the points are close enough to an existing plane
	for (i=0 ; i<b->numplanes ; i++)
		if (Dot (plane, b->planes[i].plane) >= 0
			&& PointOn (b, p1, i) && PointOn (b, p2, i) && PointOn (b, p3, i))
			return i;
	return AddPlane (b, plane);
}

/*
The plane that stands on an edge of a grid square: its top, right, bottom or
left, or its diagonal, out of either triangle.
*/
static int EdgePlane (build_t *b, int i, int j, int edge)
{
	// the ends, in the order that faces it outwards, and the triangle it's on
	static const struct { int i1, j1, i2, j2, up2, tri; } edges[6] = {
		{0, 0, 1, 0, 0, 0},
		{1, 0, 1, 1, 0, 0},
		{0, 1, 1, 1, 1, 1},
		{0, 0, 0, 1, 1, 1},
		{1, 1, 0, 0, 0, 0},
		{0, 0, 1, 1, 0, 1}
	};
	const float	*p1, *p2;
	float		up[3];
	int			p;

	p1 = b->grid.points[i + edges[edge].i1][j + edges[edge].j1];
	p2 = b->grid.points[i + edges[edge].i2][j + edges[edge].j2];
	p = b->gridplanes[i][j][edges[edge].tri];
	if (p == -1)
		p = b->gridplanes[i][j][!edges[edge].tri];
	if (p == -1)
		return -1;
	MA (p1, 4, b->planes[p].plane, up);
	return edges[edge].up2 ? FindPlane (b, p2, p1, up) : FindPlane (b, p1, p2, up);
}

/*
==============================================================================

FACETS

==============================================================================
*/

// which side of each border the facet's own corners are on
static void SetBorderInward (build_t *b, facet_t *facet, const float *points[4], int numpoints)
{
	int		k, l, front, back;
	float	d;

	for (k=0 ; k<facet->numborders ; k++)
	{
		if (facet->borders[k] == -1)
			continue;
		front = back = 0;
		for (l=0 ; l<numpoints ; l++)
		{
			d = PointOff (b, points[l], facet->borders[k]);
			front += d > PLANE_TRI_EPSILON;
			back += d < -PLANE_TRI_EPSILON;
		}
		if (!front && !back)
			facet->borders[k] = -1;		// flat side border
		else
			facet->inward[k] = front && !back;
	}
}

static void BorderPlane (const build_t *b, const facet_t *facet, int border, float plane[4])
{
	const float	*in = b->planes[facet->borders[border]].plane;

	if (facet->inward[border])
		memcpy (plane, in, 4 * sizeof(float));
	else
		Flip (in, plane);
}

// The facet as a polygon.  0 if its borders leave nothing of it.
static int FacetWinding (const build_t *b, const facet_t *facet, winding_t *w)
{
	float	plane[4];
	int		j;

	BaseWinding (b->planes[facet->surface].plane, w);
	for (j=0 ; j<facet->numborders ; j++)
	{
		if (facet->borders[j] == facet->surface)
			continue;
		BorderPlane (b, facet, j, plane);
		if (!Chop (w, plane, 0.1f))
			return 0;
	}
	return 1;
}

static int ValidFacet (const build_t *b, const facet_t *facet)
{
	winding_t	w;
	float		mins[3], maxs[3], plane[4];
	int			j;

	if (facet->surface == -1)
		return 0;
	BaseWinding (b->planes[facet->surface].plane, &w);
	for (j=0 ; j<facet->numborders ; j++)
	{
		if (facet->borders[j] == -1)
			return 0;
		BorderPlane (b, facet, j, plane);
		if (!Chop (&w, plane, 0.1f))
			return 0;		// winding was completely chopped away
	}

	// see if the facet is unreasonably large
	WindingBounds (&w, mins, maxs);
	for (j=0 ; j<3 ; j++)
		if (maxs[j] - mins[j] > MAX_MAP_BOUNDS || mins[j] >= MAX_MAP_BOUNDS || maxs[j] <= -MAX_MAP_BOUNDS)
			return 0;		// we must be missing a plane
	return 1;
}

// 1 if it's a border already, or the facet's own plane; else its number and
// which way round are filled in as the next border, for the caller to count
static int HasBorder (build_t *b, facet_t *facet, const float plane[4])
{
	int		i, flipped;

	if (PlaneEqual (&b->planes[facet->surface], plane, &flipped))
		return 1;
	for (i=0 ; i<facet->numborders ; i++)
		if (PlaneEqual (&b->planes[facet->borders[i]], plane, &flipped))
			return 1;
	if (facet->numborders >= MAX_BORDERS - 1)
		return 1;		// one is kept for the back
	facet->borders[facet->numborders] = FindEqualPlane (b, plane, &flipped);
	facet->inward[facet->numborders] = flipped;
	return b->full;
}

/*
Planes on the facet's edges that a box's own faces and edges meet first, as
a brush has for its corners.
*/
static void AddBevels (build_t *b, facet_t *facet)
{
	winding_t	w, w2;
	float		mins[3], maxs[3], plane[4], edge[3], slant[3];
	int			axis, dir, i, j, k, l;

	if (!FacetWinding (b, facet, &w))
		return;
	WindingBounds (&w, mins, maxs);

	// add the axial planes
	for (axis=0 ; axis<3 ; axis++)
		for (dir=-1 ; dir<=1 ; dir+=2)
		{
			plane[0] = plane[1] = plane[2] = 0;
			plane[axis] = dir;
			plane[3] = dir == 1 ? maxs[axis] : -mins[axis];
			if (!HasBorder (b, facet, plane))
				facet->numborders++;
		}

	// add the edge bevels: test the non-axial plane edges
	for (j=0 ; j<w.numpoints ; j++)
	{
		k = (j+1) % w.numpoints;
		Subtract (w.p[j], w.p[k], edge);
		if (Normalize (edge) < 0.5)
			continue;		// a degenerate edge
		for (i=0 ; i<3 ; i++)
			if (fabs(fabs(edge[i]) - 1) < NORMAL_EPSILON)
				break;
		if (i < 3)
			continue;		// axial

		// try the six possible slanted axials from this edge
		for (axis=0 ; axis<3 ; axis++)
			for (dir=-1 ; dir<=1 ; dir+=2)
			{
				slant[0] = slant[1] = slant[2] = 0;
				slant[axis] = dir;
				Cross (edge, slant, plane);
				if (Normalize (plane) < 0.5)
					continue;
				plane[3] = Dot (w.p[j], plane);

				// if all the points of the facet winding are
				// behind this plane, it is a proper edge bevel
				for (l=0 ; l<w.numpoints ; l++)
				{
					float	d = Dot (w.p[l], plane) - plane[3];

					if (d > 0.1)
						break;	// point in front
				}
				if (l < w.numpoints || HasBorder (b, facet, plane))
					continue;
				w2 = w;
				BorderPlane (b, facet, facet->numborders, plane);
				if (Chop (&w2, plane, 0.1f))
					facet->numborders++;
			}
	}

	// add opposite plane
	facet->borders[facet->numborders] = facet->surface;
	facet->inward[facet->numborders] = 1;
	facet->numborders++;
}

static void AddFacet (build_t *b, int surface, const int *borders, int numborders, const float *points[4], int numpoints)
{
	facet_t	*facet;

	if (b->numfacets == MAX_FACETS)
	{
		b->full = 1;
		return;
	}
	facet = &b->facets[b->numfacets];
	memset (facet, 0, sizeof(*facet));
	facet->surface = surface;
	facet->numborders = numborders;
	memcpy (facet->borders, borders, numborders * sizeof(int));
	SetBorderInward (b, facet, points, numpoints);
	if (!ValidFacet (b, facet))
		return;
	AddBevels (b, facet);
	b->numfacets++;
}

enum { EDGE_TOP, EDGE_RIGHT, EDGE_BOTTOM, EDGE_LEFT };

static void AddFacets (build_t *b)
{
	const grid_t	*grid = &b->grid;
	int				(*planes)[MAX_GRID_SIZE][2] = b->gridplanes;
	int				i, j, k, edges[4], borders[4], own;
	const float		*p[4], *q[4];

	// find the planes for each triangle of the grid
	for (i=0 ; i<grid->width-1 ; i++)
		for (j=0 ; j<grid->height-1 ; j++)
		{
			planes[i][j][0] = FindPlane (b, grid->points[i][j], grid->points[i+1][j], grid->points[i+1][j+1]);
			planes[i][j][1] = FindPlane (b, grid->points[i+1][j+1], grid->points[i][j+1], grid->points[i][j]);
		}

	// create the borders for each facet: the plane of what's beyond an edge,
	// or one standing on the edge where that's nothing, or as flat
	for (i=0 ; i<grid->width-1 && !b->full ; i++)
		for (j=0 ; j<grid->height-1 && !b->full ; j++)
		{
			edges[EDGE_TOP] = j > 0 ? planes[i][j-1][1]
				: grid->wrapheight ? planes[i][grid->height-2][1] : -1;
			edges[EDGE_BOTTOM] = j < grid->height-2 ? planes[i][j+1][0]
				: grid->wrapheight ? planes[i][0][0] : -1;
			edges[EDGE_LEFT] = i > 0 ? planes[i-1][j][0]
				: grid->wrapwidth ? planes[grid->width-2][j][0] : -1;
			edges[EDGE_RIGHT] = i < grid->width-2 ? planes[i+1][j][1]
				: grid->wrapwidth ? planes[0][j][1] : -1;
			for (k=0 ; k<4 ; k++)
			{
				// in id's order: which planes there are decides which are found again
				static const int	order[4] = {EDGE_TOP, EDGE_BOTTOM, EDGE_LEFT, EDGE_RIGHT};
				int		edge = order[k];

				own = planes[i][j][edge == EDGE_BOTTOM || edge == EDGE_LEFT];
				if (edges[edge] == -1 || edges[edge] == own)
					edges[edge] = EdgePlane (b, i, j, edge);
			}

			p[0] = grid->points[i][j];
			p[1] = grid->points[i+1][j];
			p[2] = grid->points[i+1][j+1];
			p[3] = grid->points[i][j+1];
			if (planes[i][j][0] == planes[i][j][1])
			{
				if (planes[i][j][0] != -1)
					AddFacet (b, planes[i][j][0], edges, 4, p, 4);
				continue;
			}

			// two seperate triangles
			borders[0] = edges[EDGE_TOP];
			borders[1] = edges[EDGE_RIGHT];
			borders[2] = planes[i][j][1];
			if (borders[2] == -1)
				borders[2] = edges[EDGE_BOTTOM];
			if (borders[2] == -1)
				borders[2] = EdgePlane (b, i, j, 4);
			AddFacet (b, planes[i][j][0], borders, 3, p, 3);

			borders[0] = edges[EDGE_BOTTOM];
			borders[1] = edges[EDGE_LEFT];
			borders[2] = planes[i][j][0];
			if (borders[2] == -1)
				borders[2] = edges[EDGE_TOP];
			if (borders[2] == -1)
				borders[2] = EdgePlane (b, i, j, 5);
			q[0] = p[2];
			q[1] = p[3];
			q[2] = p[0];
			AddFacet (b, planes[i][j][1], borders, 3, q, 3);
		}
}

// Points is packed as concatenated rows
patchcollide_t *Patch_Make (int width, int height, const float (*points)[3])
{
	build_t			*b;
	patchcollide_t	*patch;
	int				i, j;

	if (width < 3 || height < 3 || !(width & 1) || !(height & 1) || width > MAX_GRID_SIZE || height > MAX_GRID_SIZE)
		return NULL;
	b = calloc (1, sizeof(*b));
	patch = calloc (1, sizeof(*patch));
	if (!b || !patch)
		goto fail;

	b->grid.width = width;
	b->grid.height = height;
	for (i=0 ; i<width ; i++)
		for (j=0 ; j<height ; j++)
			Copy (points[j*width + i], b->grid.points[i][j]);

	if (!RefineColumns (&b->grid))
		goto fail;
	Transpose (&b->grid);
	if (!RefineColumns (&b->grid))
		goto fail;

	// we now have a grid of points exactly on the curve
	AddFacets (b);
	if (b->full)
		goto fail;
	patch->numplanes = b->numplanes;
	patch->numfacets = b->numfacets;
	patch->planes = malloc ((b->numplanes + 1) * sizeof(*patch->planes));
	patch->facets = malloc ((b->numfacets + 1) * sizeof(*patch->facets));
	if (!patch->planes || !patch->facets)
		goto fail;
	memcpy (patch->planes, b->planes, b->numplanes * sizeof(*patch->planes));
	memcpy (patch->facets, b->facets, b->numfacets * sizeof(*patch->facets));
	free (b);
	return patch;

fail:
	free (b);
	Patch_Free (patch);
	return NULL;
}

void Patch_Free (patchcollide_t *patch)
{
	if (!patch)
		return;
	free (patch->planes);
	free (patch->facets);
	free (patch);
}

/*
==============================================================================

AS TRIANGLES

==============================================================================
*/

static int AddWinding (cmesh_t *mesh, int *room, const winding_t *w)
{
	float	*verts;
	int		*tris, i, more;

	if (mesh->numverts + w->numpoints > *room)
	{	// never more triangles than vertices
		more = *room ? *room * 2 : 4096;
		verts = realloc (mesh->verts, more * 3 * sizeof(*verts));
		if (verts)
			mesh->verts = verts;
		tris = realloc (mesh->tris, more * 3 * sizeof(*tris));
		if (tris)
			mesh->tris = tris;
		if (!verts || !tris)
			return 0;
		*room = more;
	}
	// a winding runs clockwise from in front of its plane
	for (i=1 ; i<w->numpoints-1 ; i++)
	{
		mesh->tris[mesh->numtris*3] = mesh->numverts;
		mesh->tris[mesh->numtris*3 + 1] = mesh->numverts + i + 1;
		mesh->tris[mesh->numtris*3 + 2] = mesh->numverts + i;
		mesh->numtris++;
	}
	for (i=0 ; i<w->numpoints ; i++, mesh->numverts++)
		Copy (w->p[i], mesh->verts + mesh->numverts*3);
	return 1;
}

static int AddBrush (cmesh_t *mesh, int *room, const cworld_t *world, const cbrush_t *brush)
{
	const cside_t	*sides = world->sides + brush->firstside;
	const mplane_t	*p;
	winding_t	w;
	float		plane[4];
	int			i, j;

	for (i=0 ; i<brush->numsides ; i++)
	{
		p = world->planes + sides[i].planenum;
		Copy (p->normal, plane);
		plane[3] = p->dist;
		BaseWinding (plane, &w);
		for (j=0 ; j<brush->numsides ; j++)
		{
			if (sides[j].planenum == sides[i].planenum)
			{
				if (j < i)
					break;			// the same side again
				continue;
			}
			p = world->planes + sides[j].planenum;
			plane[0] = -p->normal[0];
			plane[1] = -p->normal[1];
			plane[2] = -p->normal[2];
			plane[3] = -p->dist;
			if (!Chop (&w, plane, 0.01f))
				break;				// a bevel: it only touches
		}
		if (j == brush->numsides && w.numpoints >= 3 && !AddWinding (mesh, room, &w))
			return 0;
	}
	return 1;
}

static int AddPatch (cmesh_t *mesh, int *room, const patchcollide_t *patch)
{
	const facet_t	*facet;
	winding_t	w;
	float		plane[4];
	int			i, j;

	for (i=0, facet=patch->facets ; i<patch->numfacets ; i++, facet++)
	{
		BaseWinding (patch->planes[facet->surface].plane, &w);
		for (j=0 ; j<facet->numborders ; j++)
		{
			const float	*in = patch->planes[facet->borders[j]].plane;

			if (facet->borders[j] == facet->surface)
				continue;
			if (facet->inward[j])
				memcpy (plane, in, sizeof(plane));
			else
				Flip (in, plane);
			if (!Chop (&w, plane, 0.01f))
				break;
		}
		if (j == facet->numborders && w.numpoints >= 3 && !AddWinding (mesh, room, &w))
			return 0;
	}
	return 1;
}

static void SeeLeaf (const cworld_t *world, const cleaf_t *leaf, unsigned char *seen)
{
	int		i;

	for (i=0 ; i<leaf->numbrushes ; i++)
		seen[world->leafbrushes[leaf->firstbrush + i]] = 1;
	for (i=0 ; i<leaf->numpatches ; i++)
		seen[world->numbrushes + world->leafpatches[leaf->firstpatch + i]] = 1;
}

// Every leaf below a node.  The loader has checked that each way down ends.
static void SeeTree (const cworld_t *world, int num, unsigned char *seen)
{
	while (num >= 0)
	{
		SeeTree (world, world->nodes[num].children[0], seen);
		num = world->nodes[num].children[1];
	}
	SeeLeaf (world, &world->leafs[-1 - num], seen);
}

int Collide_Mesh (const cworld_t *world, int model, int mask, cmesh_t *out)
{
	unsigned char	*seen;
	int				i, room = 0, ok = 1;

	memset (out, 0, sizeof(*out));
	if (world->format == COLLIDE_QUAKE || model < 0 || model >= world->nummodels)
		return 0;
	seen = calloc (1, world->numbrushes + world->numpatches + 1);
	if (!seen)
		return 0;
	if (world->format == COLLIDE_QUAKE3 && model)
		SeeLeaf (world, &world->models[model].leaf, seen);
	else
		SeeTree (world, world->models[model].root, seen);
	for (i=0 ; ok && i<world->numbrushes ; i++)
		if (seen[i] && world->brushes[i].contents & mask)
			ok = AddBrush (out, &room, world, &world->brushes[i]);
	for (i=0 ; ok && i<world->numpatches ; i++)
		if (seen[world->numbrushes + i] && world->patches[i].contents & mask && world->patches[i].collide)
			ok = AddPatch (out, &room, world->patches[i].collide);
	free (seen);
	return ok && out->numtris;
}

void Collide_FreeMesh (cmesh_t *mesh)
{
	free (mesh->verts);
	free (mesh->tris);
	memset (mesh, 0, sizeof(*mesh));
}

/*
==============================================================================

TRACING

==============================================================================
*/

// special case for point traces because the facets have no volume
static void TracePoint (ctracework_t *work, const patchcollide_t *patch)
{
	int			front[MAX_PATCH_PLANES];
	float		intersection[MAX_PATCH_PLANES];
	float		d1, d2, intersect;
	const float	*plane;
	const facet_t	*facet;
	ctrace_t	*trace = work->trace;
	int			i, j, k;

	// determine the trace's relationship to all planes
	for (i=0 ; i<patch->numplanes ; i++)
	{
		plane = patch->planes[i].plane;
		d1 = Dot (work->start, plane) - plane[3];
		d2 = Dot (work->end, plane) - plane[3];
		front[i] = d1 > 0;
		intersection[i] = d1 == d2 ? 99999 : d1 / (d1 - d2);
		if (intersection[i] <= 0)
			intersection[i] = 99999;
	}

	// see if any of the surface planes are intersected
	for (i=0, facet=patch->facets ; i<patch->numfacets ; i++, facet++)
	{
		if (!front[facet->surface])
			continue;
		intersect = intersection[facet->surface];
		if (intersect > trace->fraction)
			continue;		// already hit something closer
		for (j=0 ; j<facet->numborders ; j++)
		{
			k = facet->borders[j];
			if (front[k] != facet->inward[j] ? intersection[k] > intersect : intersection[k] < intersect)
				break;
		}
		if (j < facet->numborders)
			continue;

		// calculate intersection with a slight pushoff
		plane = patch->planes[facet->surface].plane;
		d1 = Dot (work->start, plane) - plane[3];
		d2 = Dot (work->end, plane) - plane[3];
		trace->fraction = (d1 - SURFACE_CLIP_EPSILON) / (d1 - d2);
		if (trace->fraction < 0)
			trace->fraction = 0;
		Copy (plane, trace->normal);
		trace->dist = plane[3];
	}
}

// 0 if the move is all in front of the plane
static int CheckPlane (const float plane[4], const float start[3], const float end[3], float *enterfrac, float *leavefrac, int *hit)
{
	float	d1, d2, f;

	*hit = 0;
	d1 = Dot (start, plane) - plane[3];
	d2 = Dot (end, plane) - plane[3];

	// if completely in front of face, no intersection with the entire facet
	if (d1 > 0 && (d2 >= SURFACE_CLIP_EPSILON || d2 >= d1))
		return 0;

	// if it doesn't cross the plane, the plane isn't relevent
	if (d1 <= 0 && d2 <= 0)
		return 1;

	// crosses face
	if (d1 > d2)
	{	// enter
		f = (d1-SURFACE_CLIP_EPSILON) / (d1-d2);
		if (f < 0)
			f = 0;
		// always favor previous plane hits and thus also the surface plane hit
		if (f > *enterfrac)
		{
			*enterfrac = f;
			*hit = 1;
		}
	}
	else
	{	// leave
		f = (d1+SURFACE_CLIP_EPSILON) / (d1-d2);
		if (f > 1)
			f = 1;
		if (f < *leavefrac)
			*leavefrac = f;
	}
	return 1;
}

// a facet's plane or border, moved out for the size of the box
static void ExpandSurface (const ctracework_t *work, const patchplane_t *in, float plane[4])
{
	memcpy (plane, in->plane, 4 * sizeof(float));
	plane[3] -= Dot (work->offsets[in->signbits], plane);
}

static void ExpandBorder (const ctracework_t *work, const patchplane_t *in, int inward, float plane[4])
{
	float	offset;

	if (inward)
		Flip (in->plane, plane);
	else
		memcpy (plane, in->plane, 4 * sizeof(float));
	// this works even though the plane might be flipped because the box is centered
	offset = Dot (work->offsets[in->signbits], plane);
	plane[3] += fabs(offset);
}

void Patch_Trace (ctracework_t *work, const patchcollide_t *patch)
{
	const facet_t	*facet;
	ctrace_t		*trace = work->trace;
	float			enterfrac, leavefrac, plane[4], best[4] = {0, 0, 0, 0};
	int				i, j, hit, hitnum;

	if (work->ispoint)
	{
		TracePoint (work, patch);
		return;
	}

	for (i=0, facet=patch->facets ; i<patch->numfacets ; i++, facet++)
	{
		enterfrac = -1;
		leavefrac = 1;
		hitnum = -1;
		ExpandSurface (work, &patch->planes[facet->surface], plane);
		if (!CheckPlane (plane, work->start, work->end, &enterfrac, &leavefrac, &hit))
			continue;
		if (hit)
			memcpy (best, plane, sizeof(best));

		for (j=0 ; j<facet->numborders ; j++)
		{
			ExpandBorder (work, &patch->planes[facet->borders[j]], facet->inward[j], plane);
			if (!CheckPlane (plane, work->start, work->end, &enterfrac, &leavefrac, &hit))
				break;
			if (hit)
			{
				hitnum = j;
				memcpy (best, plane, sizeof(best));
			}
		}
		// never clip against the back side
		if (j < facet->numborders || hitnum == facet->numborders - 1)
			continue;

		if (enterfrac < leavefrac && enterfrac >= 0 && enterfrac < trace->fraction)
		{
			trace->fraction = enterfrac;
			Copy (best, trace->normal);
			trace->dist = best[3];
		}
	}
}

int Patch_Test (const ctracework_t *work, const patchcollide_t *patch)
{
	const facet_t	*facet;
	float			plane[4];
	int				i, j;

	for (i=0, facet=patch->facets ; i<patch->numfacets ; i++, facet++)
	{
		ExpandSurface (work, &patch->planes[facet->surface], plane);
		if (Dot (plane, work->start) - plane[3] > 0)
			continue;
		for (j=0 ; j<facet->numborders ; j++)
		{
			ExpandBorder (work, &patch->planes[facet->borders[j]], facet->inward[j], plane);
			if (Dot (plane, work->start) - plane[3] > 0)
				break;
		}
		if (j == facet->numborders)
			return 1;		// inside this facet
	}
	return 0;
}
