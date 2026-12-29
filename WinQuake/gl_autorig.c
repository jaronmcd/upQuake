/*
Copyright (C) 1996-1997 Id Software, Inc.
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
// gl_autorig.c -- ragdoll rigs worked out from a model's own animation
//
// Every animated model gets its rig from its frames, once, the first time
// one is asked for.  Vertices that keep their
// places on each other through every frame are one rigid part: parts grow
// from single vertices, joining whichever neighbour they stay most rigid
// with, until no join stays rigid.  Neighbouring parts are joined at the
// point that stays put on both; where the animation only ever bends them one
// way the joint is a hinge on that axis, otherwise a ball joint centred on
// their mean pose, each with the range the animation uses and some to spare.
//
// A loose piece of mesh carried rigidly at the end of a limb is a held
// weapon, and drops when its owner dies; one folded away in nearly every
// frame is a muzzle flash, which a body never shows.  The head is the
// highest end of the body on its middle line.  ragdoll.txt in the game directory
// can say otherwise for any model, one line each:
//
//   progs/foo.mdl drop 120-145     these vertices are a weapon
//   progs/foo.mdl keep 80-91       these are never one
//
// Quake II's models are .md2s made into .mdls, which have a vertex for every
// place on the skin.  Those that lie together in every frame are welded first,
// or each piece of the skin would be a loose piece of mesh.  Its players are
// two of them in one (gameplay.c): which vertices are the gun's is known, and
// takes no working out.  Quake III's player is made into one from its three
// models (gl_q3model.c), with no gun.

#include "quakedef.h"
#include "gameplay.h"
#include "gl_ragdoll.h"

#define	SEAMED(name)	(Q2_NAME (name) || IS_QUAKE3 (name))	// made from another game's, with its skin cut along seams

#define	AR_MAXPOSES		32			// poses sampled from the animation
#define	AR_MAXVERTS		512			// once welded
#define	AR_MAXSOURCE	1280		// as the model has them
#define	AR_MAXTRIS		1024
#define	AR_MAXEDGES		(AR_MAXTRIS * 3 + 64)
#define	AR_MAXATTACH	32
#define	AR_MINPART		4			// vertices a part needs for its box
#define	AR_MINWEAPON	8			// vertices a loose piece needs to be a weapon
#define	AR_MAXWEAPONS	4
#define	AR_TOLERANCE	0.012		// of the model's size: how far a rigid part may stray

#define	DEG2RAD(a)		((a) * (M_PI / 180.0))
#define	RAD2DEG(a)		((a) * (180.0 / M_PI))

#undef	min
#undef	max
#define	min(a,b)			((a) < (b) ? (a) : (b))
#define	max(a,b)			((a) > (b) ? (a) : (b))
#define	VectorClear(v)		((v)[0]=(v)[1]=(v)[2]=0)
#define	VectorSet(v,x,y,z)	((v)[0]=(x),(v)[1]=(y),(v)[2]=(z))

typedef struct
{
	char			name[MAX_QPATH];
	int				numverts, numtris;
	rprofile_t		profile;
	short			groupdata[AR_MAXSOURCE + RAG_MAXPARTS];
	short			weld[AR_MAXSOURCE];
	rjoint_t		joints[RAG_MAXJOINTS];
	rautojoint_t	autoj[RAG_MAXJOINTS];
	rattach_t		attach[AR_MAXATTACH];
} autorig_t;

// every model asked about, for as long as the game runs: a whole campaign's
// models, and the expansions', each once
typedef struct
{
	char			name[MAX_QPATH];
	int				numverts, numtris;
	autorig_t		*rig;			// NULL: it can't have one
} arentry_t;

static arentry_t	*arentries;
static int			numentries, maxentries;

/*
=============================================================================

SMALL MATHS

=============================================================================
*/

// eigenvalues and vectors (columns) of a symmetric n x n matrix, n <= 4,
// by cyclic Jacobi rotations; a is destroyed
static void SymEigen (int n, double a[4][4], double vals[4], double vecs[4][4])
{
	double	theta, t, c, s, x, y, off;
	int		i, j, k, p, q, sweep;

	for (i=0 ; i<n ; i++)
		for (j=0 ; j<n ; j++)
			vecs[i][j] = i == j;
	for (sweep=0 ; sweep<32 ; sweep++)
	{
		off = 0;
		for (p=0 ; p<n ; p++)
			for (q=p+1 ; q<n ; q++)
				off += a[p][q] * a[p][q];
		if (off < 1e-24)
			break;
		for (p=0 ; p<n-1 ; p++)
			for (q=p+1 ; q<n ; q++)
			{
				if (fabs (a[p][q]) < 1e-300)
					continue;
				theta = (a[q][q] - a[p][p]) / (2 * a[p][q]);
				t = (theta >= 0 ? 1 : -1) / (fabs (theta) + sqrt (theta * theta + 1));
				c = 1 / sqrt (t * t + 1);
				s = t * c;
				for (k=0 ; k<n ; k++)
				{
					x = a[k][p];
					y = a[k][q];
					a[k][p] = c * x - s * y;
					a[k][q] = s * x + c * y;
				}
				for (k=0 ; k<n ; k++)
				{
					x = a[p][k];
					y = a[q][k];
					a[p][k] = c * x - s * y;
					a[q][k] = s * x + c * y;
				}
				for (k=0 ; k<n ; k++)
				{
					x = vecs[k][p];
					y = vecs[k][q];
					vecs[k][p] = c * x - s * y;
					vecs[k][q] = s * x + c * y;
				}
			}
	}
	for (i=0 ; i<n ; i++)
		vals[i] = a[i][i];
}

/*
================
HornFit

The rotation best carrying centred points x onto centred points y, given
S = sum of x y' (Horn's quaternion method).  Returns the largest
eigenvalue, from which the fit's residual follows; q is (x y z w).
================
*/
static double HornFit (double S[3][3], double q[4])
{
	double	N[4][4], vals[4], vecs[4][4];
	int		i, best;

	N[0][0] = S[0][0] + S[1][1] + S[2][2];
	N[0][1] = N[1][0] = S[1][2] - S[2][1];
	N[0][2] = N[2][0] = S[2][0] - S[0][2];
	N[0][3] = N[3][0] = S[0][1] - S[1][0];
	N[1][1] = S[0][0] - S[1][1] - S[2][2];
	N[1][2] = N[2][1] = S[0][1] + S[1][0];
	N[1][3] = N[3][1] = S[2][0] + S[0][2];
	N[2][2] = -S[0][0] + S[1][1] - S[2][2];
	N[2][3] = N[3][2] = S[1][2] + S[2][1];
	N[3][3] = -S[0][0] - S[1][1] + S[2][2];
	SymEigen (4, N, vals, vecs);
	best = 0;
	for (i=1 ; i<4 ; i++)
		if (vals[i] > vals[best])
			best = i;
	if (q)
	{
		q[0] = vecs[1][best];
		q[1] = vecs[2][best];
		q[2] = vecs[3][best];
		q[3] = vecs[0][best];
		if (q[3] < 0)
			for (i=0 ; i<4 ; i++)
				q[i] = -q[i];
	}
	return vals[best];
}

static void QuatMatrix (double q[4], float m[3][3])
{
	double	x = q[0], y = q[1], z = q[2], w = q[3];

	m[0][0] = 1 - 2*(y*y + z*z);	m[0][1] = 2*(x*y - z*w);		m[0][2] = 2*(x*z + y*w);
	m[1][0] = 2*(x*y + z*w);		m[1][1] = 1 - 2*(x*x + z*z);	m[1][2] = 2*(y*z - x*w);
	m[2][0] = 2*(x*z - y*w);		m[2][1] = 2*(y*z + x*w);		m[2][2] = 1 - 2*(x*x + y*y);
}

static void MatrixQuat (float m[3][3], double q[4])
{
	double	t, s;

	t = m[0][0] + m[1][1] + m[2][2];
	if (t > 0)
	{
		s = sqrt (t + 1) * 2;
		q[3] = 0.25 * s;
		q[0] = (m[2][1] - m[1][2]) / s;
		q[1] = (m[0][2] - m[2][0]) / s;
		q[2] = (m[1][0] - m[0][1]) / s;
	}
	else if (m[0][0] > m[1][1] && m[0][0] > m[2][2])
	{
		s = sqrt (1 + m[0][0] - m[1][1] - m[2][2]) * 2;
		q[3] = (m[2][1] - m[1][2]) / s;
		q[0] = 0.25 * s;
		q[1] = (m[0][1] + m[1][0]) / s;
		q[2] = (m[0][2] + m[2][0]) / s;
	}
	else if (m[1][1] > m[2][2])
	{
		s = sqrt (1 + m[1][1] - m[0][0] - m[2][2]) * 2;
		q[3] = (m[0][2] - m[2][0]) / s;
		q[0] = (m[0][1] + m[1][0]) / s;
		q[1] = 0.25 * s;
		q[2] = (m[1][2] + m[2][1]) / s;
	}
	else
	{
		s = sqrt (1 + m[2][2] - m[0][0] - m[1][1]) * 2;
		q[3] = (m[1][0] - m[0][1]) / s;
		q[0] = (m[0][2] + m[2][0]) / s;
		q[1] = (m[1][2] + m[2][1]) / s;
		q[2] = 0.25 * s;
	}
	if (q[3] < 0)
	{
		q[0] = -q[0];
		q[1] = -q[1];
		q[2] = -q[2];
		q[3] = -q[3];
	}
}

// out = transpose(a) * b
static void MatTMul (float a[3][3], float b[3][3], float out[3][3])
{
	int		i, j;

	for (i=0 ; i<3 ; i++)
		for (j=0 ; j<3 ; j++)
			out[i][j] = a[0][i]*b[0][j] + a[1][i]*b[1][j] + a[2][i]*b[2][j];
}

static void MatVecD (float m[3][3], const float *v, float *out)
{
	float	x = v[0], y = v[1], z = v[2];

	out[0] = m[0][0]*x + m[0][1]*y + m[0][2]*z;
	out[1] = m[1][0]*x + m[1][1]*y + m[1][2]*z;
	out[2] = m[2][0]*x + m[2][1]*y + m[2][2]*z;
}

// a rotation as its axis times its angle
static void RotationVector (float m[3][3], double r[3])
{
	double	q[4], s, a;

	MatrixQuat (m, q);
	s = sqrt (q[0]*q[0] + q[1]*q[1] + q[2]*q[2]);
	if (s < 1e-9)
	{
		r[0] = 2 * q[0];
		r[1] = 2 * q[1];
		r[2] = 2 * q[2];
		return;
	}
	a = 2 * atan2 (s, q[3]);
	r[0] = q[0] / s * a;
	r[1] = q[1] / s * a;
	r[2] = q[2] / s * a;
}

static void Perpendicular (const float *u, float *out)
{
	float	up[3] = {0, 0, 1}, side[3] = {1, 0, 0}, *ref = fabs (u[2]) < 0.9f ? up : side;

	CrossProduct (ref, (float *)u, out);
	VectorNormalize (out);
}

/*
================
Rag_FitRigid

The rotation and centres best carrying the listed points of "from" onto
the same points of "to"
================
*/
void Rag_FitRigid (vec3_t *from, vec3_t *to, const int *list, int n, float rot[3][3], vec3_t cfrom, vec3_t cto)
{
	double	S[3][3], q[4], x[3], y[3];
	int		i, j, k;

	VectorClear (cfrom);
	VectorClear (cto);
	for (i=0 ; i<n ; i++)
	{
		VectorAdd (cfrom, from[list[i]], cfrom);
		VectorAdd (cto, to[list[i]], cto);
	}
	if (n)
	{
		VectorScale (cfrom, 1.0f / n, cfrom);
		VectorScale (cto, 1.0f / n, cto);
	}
	memset (S, 0, sizeof(S));
	for (i=0 ; i<n ; i++)
	{
		for (k=0 ; k<3 ; k++)
		{
			x[k] = from[list[i]][k] - cfrom[k];
			y[k] = to[list[i]][k] - cto[k];
		}
		for (j=0 ; j<3 ; j++)
			for (k=0 ; k<3 ; k++)
				S[j][k] += x[j] * y[k];
	}
	if (n < 2)
	{
		q[0] = q[1] = q[2] = 0;
		q[3] = 1;
	}
	else
		HornFit (S, q);
	QuatMatrix (q, rot);
}

/*
=============================================================================

THE MODEL'S FRAMES

=============================================================================
*/

static int		nv, nt, np;
static vec3_t	pos[AR_MAXPOSES][AR_MAXVERTS];		// sampled poses; 0 is the model's first
static float	modelsize;

// the model's own vertices, and those worked with: the same ones, unless welded
static int		numsource;
static short	weldof[AR_MAXSOURCE], sourceof[AR_MAXVERTS];
static qboolean	gunv[AR_MAXVERTS];					// a gun of its own: no part
static int		numgun;

static int		numedges, nummeshedges;				// mesh edges first, then joins between pieces
static int		edges[AR_MAXEDGES][2];
static int		island[AR_MAXVERTS], numislands, islandsize[AR_MAXVERTS];

/*
================
WeldVertices

False if there are too many
================
*/
static qboolean WeldVertices (model_t *model, aliashdr_t *hdr)
{
	trivertx_t	*src = (trivertx_t *)((byte *)hdr + hdr->srcverts);
	qboolean	seams = SEAMED (model->name);
	int			i, v, pose, gun = !strncmp (model->name, Q2_BODIES, sizeof(Q2_BODIES)-1) ? Quake2_BodyVerts (model->name) : 0;

	numgun = 0;
	memset (gunv, 0, sizeof(gunv));
	numsource = hdr->numverts;
	if (numsource > (seams ? AR_MAXSOURCE : AR_MAXVERTS))
		return false;
	if (gun <= 0)
		gun = numsource;
	for (nv=0, v=0 ; v<numsource ; v++)
	{
		for (i=0 ; seams && i<nv ; i++)
		{
			if (gunv[i] != (v >= gun))
				continue;
			for (pose=0 ; pose<hdr->numposes ; pose++)
				if (memcmp (src[pose*numsource + v].v, src[pose*numsource + sourceof[i]].v, 3))
					break;
			if (pose == hdr->numposes)
				break;
		}
		if (!seams || i == nv)
		{
			if (nv == AR_MAXVERTS)
				return false;
			i = nv++;
			sourceof[i] = v;
			gunv[i] = v >= gun;
			numgun += gunv[i];
		}
		weldof[v] = i;
	}
	return true;
}

static void SamplePoses (aliashdr_t *hdr)
{
	trivertx_t	*src;
	vec3_t		mins, maxs;
	int			i, v, k, pose;

	nt = hdr->numtris;
	np = min (hdr->numposes, AR_MAXPOSES);
	for (i=0 ; i<np ; i++)
	{
		pose = np > 1 ? (int)((double)i * (hdr->numposes - 1) / (np - 1) + 0.5) : 0;
		src = (trivertx_t *)((byte *)hdr + hdr->srcverts) + pose * numsource;
		for (v=0 ; v<nv ; v++)
			for (k=0 ; k<3 ; k++)
				pos[i][v][k] = src[sourceof[v]].v[k] * hdr->scale[k] + hdr->scale_origin[k];
	}

	VectorCopy (pos[0][0], mins);
	VectorCopy (pos[0][0], maxs);
	for (v=1 ; v<nv && !gunv[v] ; v++)
		for (k=0 ; k<3 ; k++)
		{
			mins[k] = min (mins[k], pos[0][v][k]);
			maxs[k] = max (maxs[k], pos[0][v][k]);
		}
	VectorSubtract (maxs, mins, mins);
	modelsize = Length (mins);
}

static int EdgeCompare (const void *a, const void *b)
{
	const int	*x = a, *y = b;

	return x[0] != y[0] ? x[0] - y[0] : x[1] - y[1];
}

static int	uf[AR_MAXVERTS];

static int Find (int v)
{
	while (uf[v] != v)
	{
		uf[v] = uf[uf[v]];
		v = uf[v];
	}
	return v;
}

// muzzle flashes (FindFlashes)
static qboolean	flashv[AR_MAXVERTS];
static qboolean	flashisland[AR_MAXVERTS];
static int		numflash;

/*
================
BuildEdges

The mesh's edges and its separate pieces
================
*/
static void BuildEdges (mtriangle_t *tris)
{
	int		i, j, n, a, b, v;

	n = 0;
	for (i=0 ; i<nt ; i++)
		for (j=0 ; j<3 ; j++)
		{
			a = tris[i].vertindex[j];
			b = tris[i].vertindex[(j+1) % 3];
			if (a < 0 || b < 0 || a >= numsource || b >= numsource)
				continue;
			a = weldof[a];
			b = weldof[b];
			if (a == b)
				continue;
			edges[n][0] = min (a, b);
			edges[n][1] = max (a, b);
			n++;
		}
	qsort (edges, n, sizeof(edges[0]), EdgeCompare);
	numedges = 0;
	for (i=0 ; i<n ; i++)
		if (!numedges || edges[i][0] != edges[numedges-1][0] || edges[i][1] != edges[numedges-1][1])
		{
			edges[numedges][0] = edges[i][0];
			edges[numedges][1] = edges[i][1];
			numedges++;
		}
	nummeshedges = numedges;

	// pieces
	for (v=0 ; v<nv ; v++)
		uf[v] = v;
	for (i=0 ; i<numedges ; i++)
		uf[Find (edges[i][0])] = Find (edges[i][1]);
	numislands = 0;
	for (v=0 ; v<nv ; v++)
		island[v] = -1;
	for (v=0 ; v<nv ; v++)
	{
		a = Find (v);
		if (island[a] < 0)
		{
			island[a] = numislands;
			islandsize[numislands++] = 0;
		}
		island[v] = island[a];
		islandsize[island[v]]++;
	}

}

/*
================
JoinPieces

Every piece is joined to the one holding most of the model, piece by
piece, where the two stay closest through the animation; never through a
gun known to be one, nor a
muzzle flash (FindFlashes), which is no part and whose edges the parts
don't follow, and a flash is left loose itself
================
*/
static void JoinPieces (void)
{
	int		i, a, b, u, v, f, best[2], main;
	float	d, worst, bestd;
	vec3_t	delta;

	main = 0;
	for (i=1 ; i<numislands ; i++)
		if (islandsize[i] > islandsize[main])
			main = i;
	for (;;)
	{
		// the group joined to the main piece so far
		a = -1;
		for (v=0 ; v<nv ; v++)
			if (island[v] == main)
			{
				a = Find (v);
				break;
			}
		for (v=0 ; v<nv ; v++)
			if (Find (v) != a && !flashv[v] && !gunv[v])
				break;
		if (v == nv || numedges == AR_MAXEDGES)
			break;

		// the piece left out joins the vertex outside it that keeps the
		// steadiest distance to it through the animation, among those that
		// stay near; failing any near, the one that strays least far
		b = Find (v);
		bestd = 1e30f;
		best[0] = best[1] = -1;
		for (u=0 ; u<nv ; u++)
		{
			if (Find (u) != b)
				continue;
			for (v=0 ; v<nv ; v++)
			{
				float	lo = 1e30f, hi = 0, sum = 0;

				if (Find (v) == b || flashv[v] || gunv[v])
					continue;
				for (f=0 ; f<np ; f++)
				{
					VectorSubtract (pos[f][u], pos[f][v], delta);
					d = Length (delta);
					lo = min (lo, d);
					hi = max (hi, d);
					sum += d;
				}
				worst = hi > 0.3f * modelsize ? 1e6f + hi : (hi - lo) + 0.05f * sum / np;
				if (worst < bestd)
				{
					bestd = worst;
					best[0] = u;
					best[1] = v;
				}
			}
		}
		if (best[0] < 0)
			break;
		edges[numedges][0] = min (best[0], best[1]);
		edges[numedges][1] = max (best[0], best[1]);
		numedges++;
		uf[Find (best[0])] = Find (best[1]);
	}
}

/*
================
FindFlashes

A muzzle flash is a loose piece folded small into the body in nearly every
frame and opened out in a few, those its owner fires in: out (more than
half its widest) in no more than a tenth of the poses, and its usual size
under two fifths of that.  An axe the player puts away in the gun frames
is out in far more of them.  It takes no part in shaping the rig, and a
body never shows it.
================
*/

static int FloatCompare (const void *a, const void *b)
{
	float	x = *(const float *)a, y = *(const float *)b;

	return x < y ? -1 : x > y;
}

static void FindFlashes (aliashdr_t *hdr)
{
	trivertx_t	*src = (trivertx_t *)((byte *)hdr + hdr->srcverts);
	float		*extent, widest, usual, d, e;
	int			i, v, k, p, out, main;
	vec3_t		c, at;

	numflash = 0;
	memset (flashv, 0, sizeof(flashv));
	memset (flashisland, 0, sizeof(flashisland));
	main = 0;
	for (i=1 ; i<numislands ; i++)
		if (islandsize[i] > islandsize[main])
			main = i;
	extent = malloc (hdr->numposes * sizeof(float));
	if (!extent)
		return;
	for (i=0 ; i<numislands ; i++)
	{
		if (i == main || islandsize[i] < 3)
			continue;
		for (v=0 ; v<nv && !(island[v] == i && gunv[v]) ; v++)
			;
		if (v < nv)
			continue;			// a gun
		widest = 0;
		for (p=0 ; p<hdr->numposes ; p++)
		{
			VectorClear (c);
			for (v=0 ; v<nv ; v++)
				if (island[v] == i)
					for (k=0 ; k<3 ; k++)
						c[k] += src[p * numsource + sourceof[v]].v[k] * hdr->scale[k] + hdr->scale_origin[k];
			VectorScale (c, 1.0f / islandsize[i], c);
			e = 0;
			for (v=0 ; v<nv ; v++)
				if (island[v] == i)
				{
					for (k=0 ; k<3 ; k++)
						at[k] = src[p * numsource + sourceof[v]].v[k] * hdr->scale[k] + hdr->scale_origin[k] - c[k];
					d = Length (at);
					e = max (e, d);
				}
			extent[p] = e;
			widest = max (widest, e);
		}
		if (widest <= 0)
			continue;
		// out in how many, and the usual size: the middle one
		out = 0;
		for (p=0 ; p<hdr->numposes ; p++)
			out += extent[p] > 0.5f * widest;
		qsort (extent, hdr->numposes, sizeof(float), FloatCompare);
		usual = extent[hdr->numposes / 2];
		if (out > max (1, hdr->numposes / 10) || usual >= 0.4f * widest)
			continue;
		flashisland[i] = true;
		for (v=0 ; v<nv ; v++)
			if (island[v] == i)
			{
				flashv[v] = true;
				numflash++;
			}
	}
	free (extent);
}

/*
=============================================================================

PARTS

Each cluster keeps sums over its vertices, enough to fit one rigid motion
from the first pose to every other and know how far its vertices stray
from it.

=============================================================================
*/

static double	cn[AR_MAXVERTS], csx[AR_MAXVERTS][3], csxx[AR_MAXVERTS];
static double	csy[AR_MAXVERTS][AR_MAXPOSES][3], csyy[AR_MAXVERTS][AR_MAXPOSES];
static double	csxy[AR_MAXVERTS][AR_MAXPOSES][9];
static double	cres[AR_MAXVERTS][AR_MAXPOSES];		// each cluster's own residual in each pose
static float	cost[AR_MAXVERTS][AR_MAXVERTS];		// a < b; below 0 not known yet

static void StatsVertex (int v)
{
	int		f, j, k;

	cn[v] = 1;
	for (j=0 ; j<3 ; j++)
		csx[v][j] = pos[0][v][j];
	csxx[v] = DotProduct (pos[0][v], pos[0][v]);
	for (f=0 ; f<np ; f++)
	{
		for (j=0 ; j<3 ; j++)
			csy[v][f][j] = pos[f][v][j];
		csyy[v][f] = DotProduct (pos[f][v], pos[f][v]);
		for (j=0 ; j<3 ; j++)
			for (k=0 ; k<3 ; k++)
				csxy[v][f][j*3+k] = pos[0][v][j] * pos[f][v][k];
	}
}

static void StatsAdd (int to, int from)
{
	int		f, j;

	cn[to] += cn[from];
	for (j=0 ; j<3 ; j++)
		csx[to][j] += csx[from][j];
	csxx[to] += csxx[from];
	for (f=0 ; f<np ; f++)
	{
		for (j=0 ; j<3 ; j++)
			csy[to][f][j] += csy[from][f][j];
		csyy[to][f] += csyy[from][f];
		for (j=0 ; j<9 ; j++)
			csxy[to][f][j] += csxy[from][f][j];
	}
}

/*
================
Residuals

How far, summed and squared, the vertices of clusters a and b together
stray from the one rigid motion that fits them best, in each pose.  b may
be -1.
================
*/
static void Residuals (int a, int b, double *res)
{
	double	n, sx[3], sxx, sy[3], syy, S[3][3], lmax, sxxc;
	int		f, j, k;

	n = cn[a] + (b >= 0 ? cn[b] : 0);
	res[0] = 0;
	for (f=1 ; f<np ; f++)
		res[f] = 0;
	if (n < 2)
		return;
	for (j=0 ; j<3 ; j++)
		sx[j] = csx[a][j] + (b >= 0 ? csx[b][j] : 0);
	sxx = csxx[a] + (b >= 0 ? csxx[b] : 0);
	sxxc = sxx - (sx[0]*sx[0] + sx[1]*sx[1] + sx[2]*sx[2]) / n;
	for (f=1 ; f<np ; f++)
	{
		for (j=0 ; j<3 ; j++)
			sy[j] = csy[a][f][j] + (b >= 0 ? csy[b][f][j] : 0);
		syy = csyy[a][f] + (b >= 0 ? csyy[b][f] : 0);
		for (j=0 ; j<3 ; j++)
			for (k=0 ; k<3 ; k++)
				S[j][k] = csxy[a][f][j*3+k] + (b >= 0 ? csxy[b][f][j*3+k] : 0) - sx[j] * sy[k] / n;
		lmax = HornFit (S, NULL);
		res[f] = max (0, sxxc + syy - (sy[0]*sy[0] + sy[1]*sy[1] + sy[2]*sy[2]) / n - 2 * lmax);
	}
}

/*
================
JoinCost

How far the smaller of two clusters strays from moving with the larger,
in the worst pose: what joining them adds to their residuals, over the
smaller one's vertices (over all of them, a big part would hide a small
limb's swing)
================
*/
static double JoinCost (int a, int b)
{
	double	res[AR_MAXPOSES], worst = 0, d;
	int		f;

	Residuals (a, b, res);
	for (f=1 ; f<np ; f++)
	{
		d = res[f] - cres[a][f] - cres[b][f];
		worst = max (worst, d);
	}
	return sqrt (worst / min (cn[a], cn[b]));
}

static void Merge (int a, int b)
{
	int		i;

	uf[b] = a;
	StatsAdd (a, b);
	Residuals (a, -1, cres[a]);
	for (i=0 ; i<nv ; i++)
	{
		cost[min (i, a)][max (i, a)] = -1;
		cost[min (i, b)][max (i, b)] = -1;
	}
}

/*
================
Cluster

Single vertices grow into parts, the most rigid join first, while the
joined part stays rigid; then parts too small for a box go to their best
neighbour, and the most rigid joins go on until there are few enough
parts.  Returns the number of parts; label[] says whose each vertex is.
================
*/
static int Cluster (float tolerance, int *label)
{
	int		i, a, b, ba, bb, count, small, stage;
	double	c, best;

	for (i=0 ; i<nv ; i++)
	{
		uf[i] = i;
		StatsVertex (i);
		memset (cres[i], 0, sizeof(cres[i]));
	}
	for (a=0 ; a<nv ; a++)
		for (b=0 ; b<nv ; b++)
			cost[a][b] = -1;
	count = nv - numflash - numgun;		// neither is a part

	// 0: rigid joins; 1: parts too small; 2: too many parts
	for (stage=0 ; stage<3 ; )
	{
		best = 1e30;
		ba = bb = -1;
		for (i=0 ; i<numedges ; i++)
		{
			if (flashv[edges[i][0]] || flashv[edges[i][1]] || gunv[edges[i][0]] || gunv[edges[i][1]])
				continue;
			a = Find (edges[i][0]);
			b = Find (edges[i][1]);
			if (a == b)
				continue;
			if (a > b)
			{
				small = a;
				a = b;
				b = small;
			}
			if (stage == 1 && cn[a] >= AR_MINPART && cn[b] >= AR_MINPART)
				continue;
			c = cost[a][b];
			if (c < 0)
				c = cost[a][b] = JoinCost (a, b);
			if (c < best)
			{
				best = c;
				ba = a;
				bb = b;
			}
		}
		if (ba < 0 || (stage == 0 && best > tolerance) || (stage == 2 && count <= RAG_MAXPARTS))
		{
			stage++;
			continue;
		}
		Merge (ba, bb);
		count--;
	}

	// number them
	for (i=0 ; i<nv ; i++)
		label[i] = -1;
	count = 0;
	for (i=0 ; i<nv ; i++)
	{
		if (flashv[i] || gunv[i])
			continue;
		a = Find (i);
		if (label[a] < 0)
			label[a] = count++;
		label[i] = label[a];
	}
	return count;
}

/*
=============================================================================

THE TREE

=============================================================================
*/

static int		numparts;
static int		label[AR_MAXVERTS];		// part, or -1 for a weapon
static int		follow[AR_MAXVERTS];	// part it moves with
static int		parent[RAG_MAXPARTS], depth[RAG_MAXPARTS], root;
static int		partsize[RAG_MAXPARTS];

/*
================
BuildTree

The parts that share most edges stay joined, as a tree; the root is the
part that splits the rest most evenly.
================
*/
static void BuildTree (void)
{
	int		shared[RAG_MAXPARTS][RAG_MAXPARTS], set[RAG_MAXPARTS], adj[RAG_MAXPARTS][RAG_MAXPARTS];
	int		i, j, a, b, best, ba, bb, worst, bestworst, stack[RAG_MAXPARTS], sp, seen[RAG_MAXPARTS], k, size;
	int		main, u, v;
	float	d, bestd;
	vec3_t	delta;

	memset (shared, 0, sizeof(shared));
	memset (partsize, 0, sizeof(partsize));
	for (i=0 ; i<nv ; i++)
		if (label[i] >= 0)
			partsize[label[i]]++;
	for (i=0 ; i<numedges ; i++)
	{
		a = follow[edges[i][0]];
		b = follow[edges[i][1]];
		if (a != b && a >= 0 && b >= 0)
		{
			shared[a][b]++;
			shared[b][a]++;
		}
	}

	// the strongest joins that don't close a loop
	for (i=0 ; i<numparts ; i++)
		set[i] = i;
	memset (adj, 0, sizeof(adj));
	for (;;)
	{
		best = 0;
		ba = bb = -1;
		for (a=0 ; a<numparts ; a++)
			for (b=a+1 ; b<numparts ; b++)
				if (shared[a][b] > best && set[a] != set[b])
				{
					best = shared[a][b];
					ba = a;
					bb = b;
				}
		if (ba < 0)
			break;
		adj[ba][bb] = adj[bb][ba] = 1;
		k = set[bb];
		for (i=0 ; i<numparts ; i++)
			if (set[i] == k)
				set[i] = set[ba];
	}

	// parts no edge joins to the rest (a piece joined through what's a
	// weapon now) hang from the nearest part in the first pose
	main = 0;
	for (i=1 ; i<numparts ; i++)
		if (partsize[i] > partsize[main])
			main = i;
	for (;;)
	{
		bestd = 1e30f;
		ba = bb = -1;
		for (u=0 ; u<nv ; u++)
		{
			if (label[u] < 0 || set[label[u]] == set[main])
				continue;
			for (v=0 ; v<nv ; v++)
			{
				if (label[v] < 0 || set[label[v]] != set[main])
					continue;
				VectorSubtract (pos[0][u], pos[0][v], delta);
				d = DotProduct (delta, delta);
				if (d < bestd)
				{
					bestd = d;
					ba = label[v];
					bb = label[u];
				}
			}
		}
		if (ba < 0)
			break;
		adj[ba][bb] = adj[bb][ba] = 1;
		k = set[bb];
		for (i=0 ; i<numparts ; i++)
			if (set[i] == k)
				set[i] = set[ba];
	}

	// the root: whose removal leaves the largest remaining branch smallest
	bestworst = 1 << 30;
	root = 0;
	for (i=0 ; i<numparts ; i++)
	{
		worst = 0;
		memset (seen, 0, sizeof(seen));
		seen[i] = 1;
		for (j=0 ; j<numparts ; j++)
		{
			if (!adj[i][j] || seen[j])
				continue;
			size = 0;
			sp = 0;
			stack[sp++] = j;
			seen[j] = 1;
			while (sp)
			{
				a = stack[--sp];
				size += partsize[a];
				for (k=0 ; k<numparts ; k++)
					if (adj[a][k] && !seen[k])
					{
						seen[k] = 1;
						stack[sp++] = k;
					}
			}
			worst = max (worst, size);
		}
		if (worst < bestworst || (worst == bestworst && partsize[i] > partsize[root]))
		{
			bestworst = worst;
			root = i;
		}
	}

	// parents and depths outward from it
	for (i=0 ; i<numparts ; i++)
		parent[i] = depth[i] = -1;
	depth[root] = 0;
	sp = 0;
	stack[sp++] = root;
	while (sp)
	{
		a = stack[--sp];
		for (k=0 ; k<numparts ; k++)
			if (adj[a][k] && depth[k] < 0)
			{
				parent[k] = a;
				depth[k] = depth[a] + 1;
				stack[sp++] = k;
			}
	}
}

static qboolean IsLeaf (int part)
{
	int		i;

	for (i=0 ; i<numparts ; i++)
		if (parent[i] == part)
			return false;
	return true;
}

/*
=============================================================================

WEAPONS

=============================================================================
*/

typedef struct
{
	char	model[MAX_QPATH];
	int		first, last;
	qboolean	drop;
} arhint_t;

#define	MAX_ARHINTS	128
static arhint_t	hints[MAX_ARHINTS];
static int		numhints;
static qboolean	hintsread;

static void ReadHints (void)
{
	char	*data, model[MAX_QPATH], op[16];
	int		first, last;

	hintsread = true;
	data = (char *)COM_LoadTempFile ("ragdoll.txt");
	if (!data)
		return;
	for (;;)
	{
		data = COM_Parse (data);
		if (!data)
			break;
		Q_strncpy (model, com_token, MAX_QPATH - 1);
		data = COM_Parse (data);
		if (!data)
			break;
		Q_strncpy (op, com_token, sizeof(op) - 1);
		data = COM_Parse (data);
		if (!data)
			break;
		first = last = Q_atoi (com_token);
		if (strchr (com_token, '-'))
			last = Q_atoi (strchr (com_token, '-') + 1);
		if (numhints == MAX_ARHINTS || (strcmp (op, "drop") && strcmp (op, "keep")) || last < first)
		{
			Con_Printf ("ragdoll.txt: can't use \"%s %s %s\"\n", model, op, com_token);
			continue;
		}
		Q_strncpy (hints[numhints].model, model, MAX_QPATH - 1);
		hints[numhints].first = first;
		hints[numhints].last = last;
		hints[numhints].drop = !strcmp (op, "drop");
		numhints++;
	}
}

static int Hinted (char *model, int v)
{
	int		i;

	for (i=0 ; i<numhints ; i++)
		if (!strcmp (hints[i].model, model) && v >= hints[i].first && v <= hints[i].last)
			return hints[i].drop ? 1 : -1;
	return 0;
}

static int		numweapons;
static int		weaponof[AR_MAXVERTS];		// weapon number, or -1
static int		weaponhand[AR_MAXWEAPONS];

static int Majority (int *verts, int n, int *most)
{
	int		count[RAG_MAXPARTS], i, best = 0;

	memset (count, 0, sizeof(count));
	for (i=0 ; i<n ; i++)
		if (label[verts[i]] >= 0)
			count[label[verts[i]]]++;
	for (i=1 ; i<numparts ; i++)
		if (count[i] > count[best])
			best = i;
	if (most)
		*most = count[best];
	return best;
}

/*
================
Mobility

How far a set of vertices strays, at worst, from moving with the root
part: a hand's weapon swings with the arm, a belt or a helmet's crest
barely leaves the body
================
*/
static float	rootrot[AR_MAXPOSES][3][3];
static vec3_t	rootc0, rootc[AR_MAXPOSES];

static void RootMotion (void)
{
	int		list[AR_MAXVERTS], n, v, f;

	for (n=0, v=0 ; v<nv ; v++)
		if (label[v] == root)
			list[n++] = v;
	for (f=0 ; f<np ; f++)
		Rag_FitRigid (pos[0], pos[f], list, n, rootrot[f], rootc0, rootc[f]);
}

static float Mobility (int *verts, int n)
{
	vec3_t	d, p;
	float	sum, worst = 0;
	int		f, i;

	for (f=1 ; f<np ; f++)
	{
		sum = 0;
		for (i=0 ; i<n ; i++)
		{
			VectorSubtract (pos[0][verts[i]], rootc0, d);
			MatVecD (rootrot[f], d, p);
			VectorAdd (p, rootc[f], p);
			VectorSubtract (pos[f][verts[i]], p, d);
			sum += DotProduct (d, d);
		}
		worst = max (worst, sum / n);
	}
	return sqrt (worst);
}

static void PartMotions (void);
static float	prot[RAG_MAXPARTS][AR_MAXPOSES][3][3];	// each part from the first pose
static vec3_t	pcen[RAG_MAXPARTS][AR_MAXPOSES];			// its centre in each pose

/*
================
GunHand

The part a gun known to be one goes with: the limb's it strays least from
over the animation.  -1 for none.
================
*/
static int GunHand (void)
{
	vec3_t	d, p;
	float	sum, least = 1e30f;
	int		part, f, v, hand = -1;

	PartMotions ();
	for (part=0 ; part<numparts ; part++)
	{
		if (depth[part] < 1)
			continue;
		sum = 0;
		for (f=1 ; f<np ; f++)
			for (v=0 ; v<nv ; v++)
			{
				if (!gunv[v])
					continue;
				VectorSubtract (pos[0][v], pcen[part][0], d);
				MatVecD (prot[part][f], d, p);
				VectorAdd (p, pcen[part][f], p);
				VectorSubtract (pos[f][v], p, d);
				sum += DotProduct (d, d);
			}
		if (sum < least)
		{
			least = sum;
			hand = part;
		}
	}
	return hand;
}

/*
================
FindWeapons

A loose piece of at least AR_MINWEAPON vertices is a weapon when it's one
rigid thing (nearly all in one part), carried at the end of a limb, and
swings about as much as the most mobile parts of the body; so are ranges
ragdoll.txt names.  Where a gun is known to be one, no other piece is looked
for, nor on Quake II's monsters but its soldiers: the others' guns and blades
are built into them, and their feet and heads are loose pieces too.  Quake III's
player has none in its model, but a cigar.  A weapon that is all, or nearly all, of a part takes
the part with it and hangs from the part before, so long as that keeps
enough of its own for a box.
================
*/
static void FindWeapons (char *modelname)
{
	int		verts[AR_MAXVERTS], list[AR_MAXVERTS], n, m, i, v, h, part, hand, own, mainisland, count, inpart, left;
	float	mobile, most;
	qboolean	drop, search = !numgun && (!SEAMED (modelname) || strstr (modelname, "/soldier/"));

	numweapons = 0;
	for (v=0 ; v<nv ; v++)
		weaponof[v] = -1;
	if (numgun && (hand = GunHand ()) >= 0)
	{
		for (v=0 ; v<nv ; v++)
			if (gunv[v])
				weaponof[v] = 0;
		weaponhand[numweapons++] = hand;
	}

	mainisland = 0;
	for (i=1 ; i<numislands ; i++)
		if (islandsize[i] > islandsize[mainisland])
			mainisland = i;

	RootMotion ();
	most = 0;
	for (part=0 ; part<numparts ; part++)
	{
		for (m=0, v=0 ; v<nv ; v++)
			if (label[v] == part && island[v] == mainisland)
				list[m++] = v;
		if (m)
			most = max (most, Mobility (list, m));
	}

	// each candidate: a loose piece, or a range ragdoll.txt names
	for (i=-numhints ; i<(search ? numislands : 0) && numweapons < AR_MAXWEAPONS ; i++)
	{
		n = 0;
		mobile = 0;
		if (i < 0)
		{
			h = i + numhints;
			if (strcmp (hints[h].model, modelname) || !hints[h].drop)
				continue;
			for (v=0 ; v<nv ; v++)
				if (weaponof[v] < 0 && sourceof[v] >= hints[h].first && sourceof[v] <= hints[h].last)
					verts[n++] = v;
			drop = n > 0;
		}
		else
		{
			if (i == mainisland || flashisland[i] || islandsize[i] < AR_MINWEAPON || islandsize[i] > 0.35f * nv)
				continue;
			drop = true;
			for (v=0 ; v<nv ; v++)
				if (island[v] == i)
				{
					if (Hinted (modelname, sourceof[v]))
						drop = false;		// named either way: the hints decide
					verts[n++] = v;
				}
			Majority (verts, n, &inpart);
			if (inpart < 0.85f * n)
				drop = false;			// bends: not one rigid thing
			mobile = Mobility (verts, n);
			if (mobile < 0.5f * most)
				drop = false;
		}
		if (!drop || !n)
			continue;

		// what carries it
		part = Majority (verts, n, NULL);
		for (count=0, v=0 ; v<nv ; v++)
			if (label[v] == part)
				count++;
		own = count - n < AR_MINPART;
		hand = own ? parent[part] : part;
		for (left=0, v=0 ; v<nv ; v++)
			if ((label[v] == hand || (own && label[v] == part)) && weaponof[v] < 0)
				left++;
		left -= n;
		if (hand < 0 || !IsLeaf (part) || (i >= 0 && depth[hand] < 1) || left < AR_MINPART)
			continue;

		// what's left of a part it takes goes to the hand
		if (own)
			for (v=0 ; v<nv ; v++)
				if (label[v] == part)
					label[v] = hand;
		for (v=0 ; v<n ; v++)
			weaponof[verts[v]] = numweapons;
		weaponhand[numweapons++] = hand;
	}
}

/*
================
ApplyWeapons

Weapon vertices stop shaping parts; parts made only of a weapon go, and
the rest are renumbered.
================
*/
static void ApplyWeapons (void)
{
	int		newnum[RAG_MAXPARTS], count[RAG_MAXPARTS], i, v, n;

	for (v=0 ; v<nv ; v++)
		follow[v] = label[v];
	for (v=0 ; v<nv ; v++)
		if (weaponof[v] >= 0)
		{
			label[v] = -1;
			follow[v] = weaponhand[weaponof[v]];
		}

	memset (count, 0, sizeof(count));
	for (v=0 ; v<nv ; v++)
		if (label[v] >= 0)
			count[label[v]]++;
	n = 0;
	for (i=0 ; i<numparts ; i++)
		newnum[i] = count[i] ? n++ : -1;
	for (v=0 ; v<nv ; v++)
	{
		if (label[v] >= 0)
			label[v] = newnum[label[v]];
		if (follow[v] >= 0)
			follow[v] = newnum[follow[v]];
	}
	for (i=0 ; i<numweapons ; i++)
		weaponhand[i] = newnum[weaponhand[i]];
	numparts = n;
}

/*
=============================================================================

JOINTS

=============================================================================
*/

static void PartMotions (void)
{
	int		list[AR_MAXVERTS], n, p, f, v;
	vec3_t	c0;

	for (p=0 ; p<numparts ; p++)
	{
		n = 0;
		for (v=0 ; v<nv ; v++)
			if (label[v] == p)
				list[n++] = v;
		for (f=0 ; f<np ; f++)
		{
			Rag_FitRigid (pos[0], pos[f], list, n, prot[p][f], c0, pcen[p][f]);
			if (f == 0)
				VectorCopy (c0, pcen[p][0]);
		}
	}
}

static qboolean Solve3 (double A[3][3], double b[3], double x[3])
{
	double	det, m[3][3];
	int		i, j;

	det = A[0][0] * (A[1][1]*A[2][2] - A[1][2]*A[2][1])
		- A[0][1] * (A[1][0]*A[2][2] - A[1][2]*A[2][0])
		+ A[0][2] * (A[1][0]*A[2][1] - A[1][1]*A[2][0]);
	if (fabs (det) < 1e-12)
		return false;
	for (i=0 ; i<3 ; i++)
	{
		memcpy (m, A, sizeof(m));
		for (j=0 ; j<3 ; j++)
			m[j][i] = b[j];
		x[i] = (m[0][0] * (m[1][1]*m[2][2] - m[1][2]*m[2][1])
			- m[0][1] * (m[1][0]*m[2][2] - m[1][2]*m[2][0])
			+ m[0][2] * (m[1][0]*m[2][1] - m[1][1]*m[2][0])) / det;
	}
	return true;
}

/*
================
JointAnchor

The point that stays put on both parts through the animation, least
squares, pulled gently toward their seam where the motion doesn't pin it
(along a hinge's axis, or a joint that barely moves)
================
*/
static void JointAnchor (int a, int b, float *anchor)
{
	double	A[3][3], rhs[3], x[3], d[3], D[3][3], lambda;
	vec3_t	seam, ab;
	float	bestd, dist;
	int		i, j, k, f, n, u, v;

	// the seam: edges between them, else their closest vertices
	VectorClear (seam);
	n = 0;
	for (i=0 ; i<numedges ; i++)
	{
		u = edges[i][0];
		v = edges[i][1];
		if ((follow[u] == a && follow[v] == b) || (follow[u] == b && follow[v] == a))
		{
			VectorAdd (seam, pos[0][u], seam);
			VectorAdd (seam, pos[0][v], seam);
			n += 2;
		}
	}
	if (n)
		VectorScale (seam, 1.0f / n, seam);
	else
	{
		bestd = 1e30f;
		for (u=0 ; u<nv ; u++)
			for (v=0 ; v<nv ; v++)
				if (label[u] == a && label[v] == b)
				{
					VectorSubtract (pos[0][u], pos[0][v], ab);
					dist = DotProduct (ab, ab);
					if (dist < bestd)
					{
						bestd = dist;
						VectorAdd (pos[0][u], pos[0][v], seam);
						VectorScale (seam, 0.5f, seam);
					}
				}
	}

	lambda = 0.05 * np;
	memset (A, 0, sizeof(A));
	for (i=0 ; i<3 ; i++)
	{
		A[i][i] = lambda;
		rhs[i] = lambda * seam[i];
	}
	for (f=1 ; f<np ; f++)
	{
		float	ra[3], rb[3];

		// (Ra - Rb) p = Ra ca0 - ca - Rb cb0 + cb
		MatVecD (prot[a][f], pcen[a][0], ra);
		MatVecD (prot[b][f], pcen[b][0], rb);
		for (i=0 ; i<3 ; i++)
		{
			d[i] = ra[i] - pcen[a][f][i] - rb[i] + pcen[b][f][i];
			for (j=0 ; j<3 ; j++)
				D[i][j] = prot[a][f][i][j] - prot[b][f][i][j];
		}
		for (i=0 ; i<3 ; i++)
		{
			for (j=0 ; j<3 ; j++)
				for (k=0 ; k<3 ; k++)
					A[i][j] += D[k][i] * D[k][j];
			for (k=0 ; k<3 ; k++)
				rhs[i] += D[k][i] * d[k];
		}
	}

	VectorCopy (seam, anchor);
	if (Solve3 (A, rhs, x))
	{
		// a point far from where the parts meet is the fit gone wrong
		VectorSubtract (pcen[a][0], pcen[b][0], ab);
		dist = sqrt ((x[0]-seam[0])*(x[0]-seam[0]) + (x[1]-seam[1])*(x[1]-seam[1]) + (x[2]-seam[2])*(x[2]-seam[2]));
		if (dist < 0.5f * Length (ab) + 2)
			VectorSet (anchor, x[0], x[1], x[2]);
	}
}

/*
================
MakeJoint

The child's rotation on its parent in every pose, against their mean:
mostly about one axis makes a hinge; otherwise a ball joint, its twist
about the line from the joint to the child.
================
*/
static void MakeJoint (int a, int b, rjoint_t *j, rautojoint_t *aj)
{
	float	q[AR_MAXPOSES][3][3], mean[3][3], dev[3][3], basis[3][3], dc[3][3], tmp[3][3];
	double	qs[4], qf[4], r[AR_MAXPOSES][3], C[4][4], vals[4], vecs[4][4], tw[4], sw[3], len, x;
	double	lo, hi, sy, sz, tlo, thi, margin;
	float	*u, *v, w[3], e1[3];
	int		f, i, k, best;

	memset (j, 0, sizeof(*j));
	memset (aj, 0, sizeof(*aj));
	j->proximal = a;
	j->distal = b;
	j->autoj = aj;
	JointAnchor (a, b, aj->anchor);

	// mean rotation of the child on the parent
	memset (qs, 0, sizeof(qs));
	for (f=0 ; f<np ; f++)
	{
		MatTMul (prot[a][f], prot[b][f], q[f]);
		MatrixQuat (q[f], qf);
		for (k=0 ; k<4 ; k++)
			qs[k] += qf[k];
	}
	len = sqrt (qs[0]*qs[0] + qs[1]*qs[1] + qs[2]*qs[2] + qs[3]*qs[3]);
	for (k=0 ; k<4 ; k++)
		aj->mean[k] = qs[k] / len;
	for (k=0 ; k<4 ; k++)
		qs[k] = aj->mean[k];
	QuatMatrix (qs, mean);

	// each pose against it, and how those spread
	memset (C, 0, sizeof(C));
	for (f=0 ; f<np ; f++)
	{
		MatTMul (mean, q[f], dev);
		RotationVector (dev, r[f]);
		for (i=0 ; i<3 ; i++)
			for (k=0 ; k<3 ; k++)
				C[i][k] += r[f][i] * r[f][k] / np;
	}
	SymEigen (3, C, vals, vecs);
	best = 0;
	for (i=1 ; i<3 ; i++)
		if (vals[i] > vals[best])
			best = i;
	for (k=0 ; k<3 ; k++)
		e1[k] = vecs[k][best];
	x = 0;
	for (i=0 ; i<3 ; i++)
		if (i != best)
			x = max (x, vals[i]);

	// twist along the child, from the joint
	u = aj->axis;
	VectorSubtract (pcen[b][0], aj->anchor, u);
	if (VectorNormalize (u) < 1e-4f)
		VectorSet (u, 1, 0, 0);

	if (vals[best] > DEG2RAD (6) * DEG2RAD (6) && x < 0.08 * vals[best])
	{
		// a hinge
		j->kind = RJ_HINGE;
		VectorCopy (e1, aj->axis);
		VectorNormalize (aj->axis);
		VectorSubtract (pcen[b][0], aj->anchor, w);
		VectorMA (w, -DotProduct (w, aj->axis), aj->axis, aj->normal);
		if (VectorNormalize (aj->normal) < 1e-4f)
			Perpendicular (aj->axis, aj->normal);
		lo = hi = 0;
		for (f=0 ; f<np ; f++)
		{
			x = r[f][0]*aj->axis[0] + r[f][1]*aj->axis[1] + r[f][2]*aj->axis[2];
			lo = min (lo, x);
			hi = max (hi, x);
		}
		margin = DEG2RAD (12);
		aj->lo = max (lo - margin, -0.95 * M_PI);
		aj->hi = min (hi + margin, 0.95 * M_PI);
		aj->lo = min (aj->lo, -DEG2RAD (5));
		aj->hi = max (aj->hi, DEG2RAD (5));
		return;
	}

	// a ball joint: swing and twist in the frame (axis, normal, axis x normal)
	j->kind = RJ_BALL;
	v = aj->normal;
	VectorMA (e1, -DotProduct (e1, u), u, v);
	if (VectorNormalize (v) < 1e-3f)
		Perpendicular (u, v);
	CrossProduct (u, v, w);
	for (i=0 ; i<3 ; i++)
	{
		basis[i][0] = u[i];
		basis[i][1] = v[i];
		basis[i][2] = w[i];
	}
	sy = sz = 0;
	tlo = thi = 0;
	for (f=0 ; f<np ; f++)
	{
		MatTMul (mean, q[f], dev);
		MatTMul (basis, dev, tmp);
		for (i=0 ; i<3 ; i++)
			for (k=0 ; k<3 ; k++)
				dc[i][k] = tmp[i][0]*basis[0][k] + tmp[i][1]*basis[1][k] + tmp[i][2]*basis[2][k];
		MatrixQuat (dc, qf);

		// twist about x; the swing is what's left: qf = swing * twist
		len = sqrt (qf[0]*qf[0] + qf[3]*qf[3]);
		if (len < 1e-9)
		{
			tw[0] = 1;
			tw[3] = 0;
		}
		else
		{
			tw[0] = qf[0] / len;
			tw[3] = qf[3] / len;
		}
		x = 2 * atan2 (tw[0], tw[3]);
		if (x > M_PI)
			x -= 2 * M_PI;
		else if (x < -M_PI)
			x += 2 * M_PI;
		tlo = min (tlo, x);
		thi = max (thi, x);
		// swing = qf * conjugate (twist), whose y and z are all it has
		sw[1] = qf[1]*tw[3] - qf[2]*tw[0];
		sw[2] = qf[2]*tw[3] + qf[1]*tw[0];
		sy = max (sy, fabs (2 * asin (max (-1.0, min (1.0, sw[1])))));
		sz = max (sz, fabs (2 * asin (max (-1.0, min (1.0, sw[2])))));
	}
	margin = DEG2RAD (15);
	aj->planecone = min (max (sy + margin, DEG2RAD (25)), 0.9 * M_PI);
	aj->normalcone = min (max (sz + margin, DEG2RAD (25)), 0.9 * M_PI);
	aj->twistlo = max (min (tlo - margin, -DEG2RAD (15)), -0.95 * M_PI);
	aj->twisthi = min (max (thi + margin, DEG2RAD (15)), 0.95 * M_PI);
}

/*
=============================================================================

A RIG

=============================================================================
*/

/*
================
EndPart

The head: models are made mirrored about their middle line, so a head is
an end of the body on it, the highest of them.  -1 where none lies on it:
the shambler's head never moves apart from its chest, so it's no part.
Quake II's stand turned, some of them, so theirs may be further from that line
("turned"), but no lower than the middle of the body.
================
*/
static float MiddleLine (void)
{
	int		v;
	float	lo, hi;

	lo = hi = pos[0][0][1];
	for (v=1 ; v<nv ; v++)
	{
		lo = min (lo, pos[0][v][1]);
		hi = max (hi, pos[0][v][1]);
	}
	return max (3, 0.1f * (hi - lo));
}

static int ChooseHead (qboolean turned)
{
	int		i, v, n, best = -1;
	float	line, score, bestscore = -1e30f;
	vec3_t	mid;

	line = MiddleLine () * (turned ? 2.5f : 1);
	if (turned)
	{	// none of it's lower than the middle of the body
		for (n=0, v=0, bestscore=0 ; v<nv ; v++)
			if (label[v] == root)
			{
				bestscore += pos[0][v][2];
				n++;
			}
		bestscore /= max (n, 1);
	}
	for (i=0 ; i<numparts ; i++)
	{
		if (i == root || !IsLeaf (i))
			continue;
		VectorClear (mid);
		for (n=0, v=0 ; v<nv ; v++)
			if (label[v] == i)
			{
				VectorAdd (mid, pos[0][v], mid);
				n++;
			}
		if (!n)
			continue;
		VectorScale (mid, 1.0f / n, mid);
		if (fabs (mid[1]) > line)
			continue;
		score = mid[2];
		if (score > bestscore)
		{
			bestscore = score;
			best = i;
		}
	}
	return best;
}

/*
================
HeadTop

A head that never moves apart from the body has no part of its own, but is
still there to be cut away when the body is gibbed (Rag_Gib): this is the
root's vertex on the middle line farthest up and forward, at its top
================
*/
static int HeadTop (void)
{
	int		v, best = -1;
	float	line, score, bestscore = -1e30f;

	line = MiddleLine ();
	for (v=0 ; v<nv ; v++)
	{
		if (label[v] != root || fabs (pos[0][v][1]) > line)
			continue;
		score = pos[0][v][0] + pos[0][v][2];
		if (score > bestscore)
		{
			bestscore = score;
			best = v;
		}
	}
	return best;
}

/*
================
BuildRig

Works the rig out into ar; false if the model doesn't move enough to have
parts
================
*/
static qboolean BuildRig (model_t *model, aliashdr_t *hdr, autorig_t *ar)
{
	rprofile_t	*p = &ar->profile;
	int			i, k, v, n, order[RAG_MAXPARTS], sp, part;
	short		*g;

	if (!hintsread)
		ReadHints ();
	if (!WeldVertices (model, hdr))
		return false;
	SamplePoses (hdr);
	BuildEdges ((mtriangle_t *)((byte *)hdr + hdr->srctris));
	FindFlashes (hdr);
	JoinPieces ();
	numparts = Cluster (max (0.4f, AR_TOLERANCE * modelsize), label);
	if (numparts < 2)
		return false;
	for (v=0 ; v<nv ; v++)
		follow[v] = label[v];
	BuildTree ();
	FindWeapons (model->name);
	ApplyWeapons ();
	if (numparts < 2)
		return false;
	BuildTree ();
	PartMotions ();

	memset (p, 0, sizeof(*p));
	p->model = ar->name;
	p->numverts = numsource;
	p->numtris = nt;
	p->numparts = numparts;
	p->trunk = root;
	p->gibcore = root;
	p->head = ChooseHead (SEAMED (model->name));
	p->headtop = p->head < 0 ? HeadTop () : -1;
	if (p->headtop >= 0)
		p->headtop = sourceof[p->headtop];
	if (nv < numsource)
	{
		for (v=0 ; v<numsource ; v++)
			ar->weld[v] = sourceof[weldof[v]];
		p->weld = ar->weld;
	}

	g = ar->groupdata;
	for (i=0 ; i<numparts ; i++)
	{
		p->groups[i] = g;
		for (v=0 ; v<numsource ; v++)
			if (label[weldof[v]] == i)
				*g++ = v;
		*g++ = -1;
	}

	// joints outward from the root, so the parent is always proximal
	sp = 0;
	order[sp++] = root;
	for (k=0 ; k<sp ; k++)
		for (i=0 ; i<numparts ; i++)
			if (parent[i] == order[k])
				order[sp++] = i;
	n = 0;
	for (k=1 ; k<sp ; k++)
	{
		part = order[k];
		MakeJoint (parent[part], part, &ar->joints[n], &ar->autoj[n]);
		n++;
	}
	p->joints = ar->joints;
	p->numjoints = n;

	// a flash follows the part it folds into: the one nearest its middle
	for (i=0 ; i<numislands ; i++)
	{
		float	d, bestd = 1e30f;
		vec3_t	mid, delta;

		if (!flashisland[i])
			continue;
		VectorClear (mid);
		for (v=0 ; v<nv ; v++)
			if (island[v] == i)
				VectorAdd (mid, pos[0][v], mid);
		VectorScale (mid, 1.0f / islandsize[i], mid);
		part = -1;
		for (k=0 ; k<nv ; k++)
			if (label[k] >= 0)
			{
				VectorSubtract (mid, pos[0][k], delta);
				d = DotProduct (delta, delta);
				if (d < bestd)
				{
					bestd = d;
					part = label[k];
				}
			}
		for (v=0 ; v<nv ; v++)
			if (island[v] == i)
				follow[v] = part;
	}

	// weapons: runs of consecutive vertices, each weapon's together
	n = 0;
	for (i=0 ; i<numweapons ; i++)
		for (v=0 ; v<numsource && n<AR_MAXATTACH ; v++)
		{
			if (weaponof[weldof[v]] != i)
				continue;
			ar->attach[n].part = weaponhand[i];
			ar->attach[n].first = v;
			ar->attach[n].drops = true;
			for (k=v ; k<numsource && weaponof[weldof[k]] == i ; k++)
				;
			ar->attach[n].count = k - v;
			v = k - 1;
			n++;
		}
	// and the flashes, runs of them each
	for (v=0 ; v<numsource && n<AR_MAXATTACH ; v++)
	{
		if (!flashv[weldof[v]] || follow[weldof[v]] < 0)
			continue;
		ar->attach[n].part = follow[weldof[v]];
		ar->attach[n].first = v;
		ar->attach[n].flash = true;
		for (k=v ; k<numsource && flashv[weldof[k]] && follow[weldof[k]] == follow[weldof[v]] ; k++)
			;
		ar->attach[n].count = k - v;
		v = k - 1;
		n++;
	}
	p->attachments = ar->attach;
	p->numattachments = n;
	return true;
}

/*
================
AR_Profile

A model's automatic rig, worked out the first time it's asked for
================
*/
const rprofile_t *AR_Profile (model_t *model, aliashdr_t *hdr)
{
	arentry_t	*e;
	autorig_t	*ar;
	double		start;
	int			i, hinges;

	for (i=0 ; i<numentries ; i++)
	{
		e = &arentries[i];
		if (!strcmp (e->name, model->name) && e->numverts == hdr->numverts && e->numtris == hdr->numtris)
			return e->rig ? &e->rig->profile : NULL;
	}
	if (numentries == maxentries)
	{
		i = maxentries ? maxentries * 2 : 64;
		e = realloc (arentries, i * sizeof(*e));
		if (!e)
			return NULL;
		arentries = e;
		maxentries = i;
	}
	e = &arentries[numentries++];
	memset (e, 0, sizeof(*e));
	Q_strncpy (e->name, model->name, MAX_QPATH - 1);
	e->numverts = hdr->numverts;
	e->numtris = hdr->numtris;

	// what can't have one: too big, never moves, a view weapon, an item
	if (hdr->numverts > AR_MAXSOURCE || hdr->numverts < AR_MINPART * 2 || hdr->numtris > AR_MAXTRIS
		|| hdr->numposes < 2 || !strncmp (model->name, "progs/v_", 8) || (model->flags & EF_ROTATE))
		return NULL;

	ar = calloc (1, sizeof(*ar));
	if (!ar)
		return NULL;
	Q_strncpy (ar->name, model->name, MAX_QPATH - 1);
	ar->numverts = hdr->numverts;
	ar->numtris = hdr->numtris;
	start = Sys_FloatTime ();
	if (!BuildRig (model, hdr, ar))
	{
		free (ar);
		return NULL;
	}
	e->rig = ar;
	for (i=0, hinges=0 ; i<ar->profile.numjoints ; i++)
		hinges += ar->joints[i].kind == RJ_HINGE;
	Con_DPrintf ("automatic rig: %s, %i parts, %i hinges, %i weapon pieces, %.0f ms\n", model->name,
		ar->profile.numparts, hinges, ar->profile.numattachments, (Sys_FloatTime () - start) * 1000);
	return &ar->profile;
}

/*
================
AR_Print_f

"cl_autorig progs/soldier.mdl": works the model's rig out afresh and says
what it is: its parts, where each lies and what it hangs from, its joints,
weapons and flashes
================
*/
static void AR_Print_f (void)
{
	model_t		*model;
	aliashdr_t	*hdr;
	autorig_t	*ar;
	int			i, k, v;
	double		start;

	if (Cmd_Argc () != 2)
	{
		Con_Printf ("cl_autorig <model>: work out a model's rig from its animation\n");
		return;
	}
	model = Mod_ForName (Cmd_Argv (1), false);
	if (!model || model->type != mod_alias)
	{
		Con_Printf ("cl_autorig: %s isn't a model\n", Cmd_Argv (1));
		return;
	}
	hdr = (aliashdr_t *)Mod_Extradata (model);
	if (hdr->numverts > AR_MAXSOURCE || hdr->numtris > AR_MAXTRIS || hdr->numposes < 2)
	{
		Con_Printf ("cl_autorig: %s can't have one\n", model->name);
		return;
	}
	ar = calloc (1, sizeof(*ar));
	if (!ar)
		return;
	Q_strncpy (ar->name, model->name, MAX_QPATH - 1);
	start = Sys_FloatTime ();
	if (!BuildRig (model, hdr, ar))
	{
		Con_Printf ("cl_autorig: %s has too many vertices, or doesn't move enough for parts\n", model->name);
		free (ar);
		return;
	}
	Con_Printf ("%s: %i poses sampled, %i pieces, %i parts, root %i, head %i", model->name, np, numislands,
		numparts, root, ar->profile.head);
	if (ar->profile.headtop >= 0)
		Con_Printf (" (at vertex %i)", ar->profile.headtop);
	if (nv < numsource)
		Con_Printf (", %i vertices welded to %i", numsource, nv);
	Con_Printf (", %.0f ms\n", (Sys_FloatTime () - start) * 1000);
	for (i=0 ; i<numparts ; i++)
	{
		vec3_t	mid;

		VectorClear (mid);
		for (k=0, v=0 ; v<nv ; v++)
			if (label[v] == i)
			{
				VectorAdd (mid, pos[0][v], mid);
				k++;
			}
		if (k)
			VectorScale (mid, 1.0f / k, mid);
		Con_Printf ("  part %2i: %3i vertices, middle %4.0f %4.0f %4.0f, on %2i, depth %i%s\n", i, k,
			mid[0], mid[1], mid[2], parent[i], depth[i], IsLeaf (i) ? ", leaf" : "");
	}
	for (i=0 ; i<ar->profile.numjoints ; i++)
	{
		const rjoint_t		*j = &ar->joints[i];
		const rautojoint_t	*a = &ar->autoj[i];

		if (j->kind == RJ_HINGE)
			Con_Printf ("  %2i on %2i: hinge %.0f to %.0f\n", j->distal, j->proximal, RAD2DEG (a->lo), RAD2DEG (a->hi));
		else
			Con_Printf ("  %2i on %2i: ball swing %.0f x %.0f, twist %.0f to %.0f\n", j->distal, j->proximal,
				RAD2DEG (a->planecone), RAD2DEG (a->normalcone), RAD2DEG (a->twistlo), RAD2DEG (a->twisthi));
	}
	for (i=0 ; i<ar->profile.numattachments ; i++)
		Con_Printf ("  %s on %i: vertices %i-%i\n", ar->attach[i].flash ? "flash" : "weapon", ar->attach[i].part,
			ar->attach[i].first, ar->attach[i].first + ar->attach[i].count - 1);

	free (ar);
}

void AR_Init (void)
{
	Cmd_AddCommand ("cl_autorig", AR_Print_f);
}
