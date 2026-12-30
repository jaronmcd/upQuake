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
// gl_mist.c -- mist lying over Quake's pools
//
// Quake III's maps bound a fog by a brush.  Quake's have only the pool, so
// at map load the air over each body of water or slime is cut into cells
// (MIST_CELL), MIST_LAYERS deep: a cell has mist where the pool's surface is
// under it with nothing but air between.  It thins upwards, and toward a
// shore or a doorway, which are air with no pool under them, but not toward
// a wall; so it ends at the pool, and the rooms beside it stay clear.  Each
// cell keeps Quake's light on the ground there too, as mist only shows by
// the light in it.
//
// After the liquids, before the sun's shafts and the gun, each pool's box in
// sight is drawn over the scene, a few steps through its cells for each
// pixel, as far as what's drawn there.  It never hides more than MIST_MOST
// of anything, and is clear near the eye, so whoever's across a pool can
// still be made out.  The shader is in gl_shader.c.

#include <SDL.h>

#include "quakedef.h"

#undef	min
#undef	max
#define	min(a,b)	((a) < (b) ? (a) : (b))
#define	max(a,b)	((a) > (b) ? (a) : (b))
#define	VectorSet(v,x,y,z)	((v)[0] = (x), (v)[1] = (y), (v)[2] = (z))

cvar_t	r_poolmist = {"r_poolmist", "1", true};		// how thick the mist over pools is (0: none, to 2)

#define	MIST_CELL	16		// larger over a large pool
#define	MIST_ACROSS	128		// cells along a side at most
#define	MIST_LAYERS	5
#define	MIST_LAYER	12		// how deep each is
#define	MIST_AREA	(96*96)	// the least pool that has any
#define	MIST_POOLS	32
#define	MIST_LEAFS	64
#define	MIST_FAR	2048

typedef struct
{
	GLuint	tex;			// how thick, and how light
	vec3_t	mins, maxs;
	vec3_t	color;
	int		numleafs;		// those its mist is in, to tell whether it's in sight
	mleaf_t	*leafs[MIST_LEAFS];
} pool_t;

static pool_t	pools[MIST_POOLS];
static int		numpools;
static GLuint	depthtex;
static int		depthwidth, depthheight;
static PFNGLTEXIMAGE3DPROC	qglTexImage3D;

void R_MistInit (void)
{
	Cvar_RegisterVariable (&r_poolmist);
	qglTexImage3D = SDL_GL_GetProcAddress ("glTexImage3D");
}

/*
=============================================================================

WHERE IT LIES

=============================================================================
*/

enum {CELL_SOLID, CELL_AIR, CELL_MIST};

// marks the columns whose middles are over a face of the pool
static void MarkFace (msurface_t *s, byte *over, int *size, vec3_t mins, float cell)
{
	glpoly_t	*p;
	float		*a, *b, x, y, side;
	int			i, j, k, n, signs;

	for (p=s->polys ; p ; p=p->next)
		for (j=0 ; j<size[1] ; j++)
			for (i=0 ; i<size[0] ; i++)
			{
				if (over[j*size[0] + i])
					continue;
				x = mins[0] + (i + 0.5f) * cell;
				y = mins[1] + (j + 0.5f) * cell;
				for (k=0, n=p->numverts, signs=0 ; k<n && signs!=3 ; k++)
				{
					a = p->verts[k];
					b = p->verts[(k+1) % n];
					side = (b[0] - a[0]) * (y - a[1]) - (b[1] - a[1]) * (x - a[0]);
					signs |= side > 0 ? 1 : side < 0 ? 2 : 0;
				}
				if (signs != 3)
					over[j*size[0] + i] = 1;
			}
}

// the same for a brush of Quake III's
static void MarkBrush (const q3liquid_t *q, byte *over, int *size, vec3_t mins, float cell)
{
	vec3_t	p;
	int		i, j, k;

	p[2] = q->maxs[2] - 0.5f;
	for (j=0 ; j<size[1] ; j++)
		for (i=0 ; i<size[0] ; i++)
		{
			p[0] = mins[0] + (i + 0.5f) * cell;
			p[1] = mins[1] + (j + 0.5f) * cell;
			for (k=0 ; k<q->numplanes && DotProduct (p, q->planes[k]) <= q->planes[k][3] ; k++)
				;
			if (k == q->numplanes)
				over[j*size[0] + i] = 1;
		}
}

// Quake III's pools: its brushes of water, and of slime, that touch and are
// as high.  Which each is in, -1 for none, and how many there are.
static int BrushPools (const q3scene_t *scene, int *in)
{
	const q3liquid_t	*a, *b;
	int			i, j, from, to, num = 0;
	qboolean	more;

	for (i=0, a=scene->liquids ; i<scene->numliquids ; i++, a++)
		in[i] = a->contents == CONTENTS_LAVA || a->maxs[2] >= 65536 ? -1 : num++;
	do
	{
		more = false;
		for (i=0, a=scene->liquids ; i<scene->numliquids ; i++, a++)
			for (j=0, b=scene->liquids ; j<i ; j++, b++)
				if (in[i] >= 0 && in[j] >= 0 && in[i] != in[j] && a->contents == b->contents && fabsf (a->maxs[2] - b->maxs[2]) < 1
					&& a->mins[0] <= b->maxs[0] + 1 && b->mins[0] <= a->maxs[0] + 1 && a->mins[1] <= b->maxs[1] + 1 && b->mins[1] <= a->maxs[1] + 1)
				{
					from = max (in[i], in[j]);
					to = min (in[i], in[j]);
					in[i] = in[j] = to;
					more = more || from != to;
				}
	} while (more);
	return num;
}

static void AddLeaf (pool_t *pool, mleaf_t *leaf)
{
	int		i;

	for (i=0 ; i<pool->numleafs ; i++)
		if (pool->leafs[i] == leaf)
			return;
	if (pool->numleafs < MIST_LEAFS)
		pool->leafs[pool->numleafs++] = leaf;
}

static void MakePool (pool_t *pool, byte *over, int *size, float cell)
{
	byte	*kind, *data, *out;
	float	*thick, sum, all, light, up;
	int		i, j, k, x, y, o, count, layer = size[0] * size[1];
	vec3_t	p;
	mleaf_t	*leaf;

	count = layer * MIST_LAYERS;
	kind = calloc (count, 1);
	thick = calloc (count, sizeof (float));
	data = calloc (count, 2);
	if (!kind || !thick || !data)
		Sys_Error ("MakePool: out of memory");

	pool->numleafs = 0;
	for (k=0 ; k<MIST_LAYERS ; k++)
		for (j=0 ; j<size[1] ; j++)
			for (i=0 ; i<size[0] ; i++)
			{
				o = (k*size[1] + j)*size[0] + i;
				p[0] = pool->mins[0] + (i + 0.5f) * cell;
				p[1] = pool->mins[1] + (j + 0.5f) * cell;
				p[2] = pool->mins[2] + (k + 0.5f) * MIST_LAYER;
				leaf = Mod_PointInLeaf (p, cl.worldmodel);
				if (!leaf || leaf->contents != CONTENTS_EMPTY)
					continue;
				kind[o] = CELL_AIR;
				if ((k ? kind[o - layer] != CELL_MIST : !over[j*size[0] + i]) || R_FogVolumeRound (p))
					continue;
				kind[o] = CELL_MIST;
				AddLeaf (pool, leaf);
			}

	// thinner toward air that has none, as wide a step as two cells, but
	// not toward a wall
	for (k=0 ; k<MIST_LAYERS ; k++)
	{
		up = 1 - (float)k / (MIST_LAYERS - 1);
		for (j=0 ; j<size[1] ; j++)
			for (i=0 ; i<size[0] ; i++)
			{
				o = (k*size[1] + j)*size[0] + i;
				if (kind[o] != CELL_MIST)
					continue;
				sum = all = 0;
				for (y=j-2 ; y<=j+2 ; y++)
					for (x=i-2 ; x<=i+2 ; x++)
						if (x >= 0 && y >= 0 && x < size[0] && y < size[1] && kind[(k*size[1] + y)*size[0] + x])
						{
							all++;
							sum += kind[(k*size[1] + y)*size[0] + x] == CELL_MIST;
						}
				sum /= all;
				thick[o] = sum * sum * up * up;
			}
	}

	for (k=0 ; k<MIST_LAYERS ; k++)
		for (j=0 ; j<size[1] ; j++)
			for (i=0 ; i<size[0] ; i++)
			{
				o = (k*size[1] + j)*size[0] + i;
				out = data + o*2;
				if (kind[o] == CELL_MIST)
				{
					p[0] = pool->mins[0] + (i + 0.5f) * cell;
					p[1] = pool->mins[1] + (j + 0.5f) * cell;
					p[2] = pool->mins[2] + (k + 0.5f) * MIST_LAYER;
					light = R_LightPoint (p) / 128.0f;
					out[0] = (byte)(255 * thick[o] + 0.5f);
					out[1] = (byte)(255 * (light > 1 ? 1 : light) + 0.5f);
				}
			}
	// a wall's cells take what's beside them, so the mist doesn't thin
	// where the texture blends the two; air's without mist take the light
	for (o=0 ; o<count ; o++)
	{
		float	t = 0, l = 0;
		int		n = 0;

		if (kind[o] == CELL_MIST)
			continue;
		i = o % size[0];
		j = o / size[0] % size[1];
		for (y=-1 ; y<=1 ; y++)
			for (x=-1 ; x<=1 ; x++)
				if (i+x >= 0 && j+y >= 0 && i+x < size[0] && j+y < size[1] && kind[o + y*size[0] + x] == CELL_MIST)
				{
					t += data[(o + y*size[0] + x)*2];
					l += data[(o + y*size[0] + x)*2 + 1];
					n++;
				}
		if (!n)
			continue;
		data[o*2] = kind[o] == CELL_SOLID ? (byte)(t / n) : 0;
		data[o*2+1] = (byte)(l / n);
	}

	if (!pool->tex)
		pool->tex = texture_extension_number++;
	glBindTexture (GL_TEXTURE_3D, pool->tex);
	glPixelStorei (GL_UNPACK_ALIGNMENT, 1);
	qglTexImage3D (GL_TEXTURE_3D, 0, GL_RG8, size[0], size[1], MIST_LAYERS, 0, GL_RG, GL_UNSIGNED_BYTE, data);
	glPixelStorei (GL_UNPACK_ALIGNMENT, 4);
	glTexParameteri (GL_TEXTURE_3D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
	glTexParameteri (GL_TEXTURE_3D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	glTexParameteri (GL_TEXTURE_3D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri (GL_TEXTURE_3D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	glTexParameteri (GL_TEXTURE_3D, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
	glBindTexture (GL_TEXTURE_3D, 0);

	free (kind);
	free (thick);
	free (data);
}

/*
===============
R_MistNewMap

Once the map's liquids are sorted into bodies (R_LiquidsNewMap): the mist
over each pool, the largest first where there are too many.  Quake III's
are its brushes of liquid, and there's none in the fog its makers put there.
===============
*/
void R_MistNewMap (void)
{
	model_t		*m = cl.worldmodel;
	msurface_t	*s;
	glpoly_t	*p;
	pool_t		*pool;
	byte		*over;
	float		(*found)[7], cell, *v, start;
	int			*kinds, *in = NULL, i, j, k, n, body, kind, best, bodies = 0, size[2], area;
	int			faces;
	const q3liquid_t	*q;

	numpools = 0;
	if (!m || !qglTexImage3D)
		return;
	start = Sys_FloatTime ();
	faces = m->quake3 ? 0 : m->nummodelsurfaces;		// Quake III's brushes tell more
	for (i=0, s=m->surfaces+m->firstmodelsurface ; i<faces ; i++, s++)
		if ((body = R_LiquidPool (s, &kind)) >= bodies)
			bodies = body + 1;
	if (m->quake3 && m->quake3->numliquids)
	{
		in = malloc (m->quake3->numliquids * sizeof (*in));
		if (!in)
			Sys_Error ("R_MistNewMap: out of memory");
		bodies = BrushPools (m->quake3, in);
	}
	if (!bodies)
	{
		free (in);
		return;
	}
	found = malloc (bodies * sizeof (*found));		// each one's bounds, and its box's area
	kinds = calloc (bodies, sizeof (int));
	if (!found || !kinds)
		Sys_Error ("R_MistNewMap: out of memory");
	for (i=0 ; i<bodies ; i++)
	{
		found[i][0] = found[i][1] = found[i][2] = 1e6;
		found[i][3] = found[i][4] = found[i][5] = -1e6;
		found[i][6] = 0;
	}
	for (i=0, s=m->surfaces+m->firstmodelsurface ; i<faces ; i++, s++)
	{
		if ((body = R_LiquidPool (s, &kind)) < 0)
			continue;
		kinds[body] = kind;
		for (p=s->polys ; p ; p=p->next)
			for (j=0, v=p->verts[0] ; j<p->numverts ; j++, v+=VERTEXSIZE)
				for (k=0 ; k<3 ; k++)
				{
					found[body][k] = min (found[body][k], v[k]);
					found[body][k+3] = max (found[body][k+3], v[k]);
				}
		found[body][6] = (found[body][3] - found[body][0]) * (found[body][4] - found[body][1]);
	}

	for (i=0 ; in && i<m->quake3->numliquids ; i++)
	{
		if ((body = in[i]) < 0)
			continue;
		q = &m->quake3->liquids[i];
		kinds[body] = q->contents;
		for (k=0 ; k<3 ; k++)
		{
			found[body][k] = min (found[body][k], k == 2 ? q->maxs[2] : q->mins[k]);
			found[body][k+3] = max (found[body][k+3], q->maxs[k]);
		}
		found[body][6] = (found[body][3] - found[body][0]) * (found[body][4] - found[body][1]);
	}

	while (numpools < MIST_POOLS)
	{
		for (i=0, best=-1 ; i<bodies ; i++)
			if (found[i][6] >= MIST_AREA && (best < 0 || found[i][6] > found[best][6]))
				best = i;
		if (best < 0)
			break;
		found[best][6] = 0;
		pool = &pools[numpools];
		cell = max (MIST_CELL, max (found[best][3] - found[best][0], found[best][4] - found[best][1]) / (MIST_ACROSS - 2));
		for (k=0 ; k<2 ; k++)
		{	// a cell to spare round it
			size[k] = (int)ceilf ((found[best][k+3] - found[best][k]) / cell) + 2;
			pool->mins[k] = found[best][k] - cell;
			pool->maxs[k] = pool->mins[k] + size[k] * cell;
		}
		pool->mins[2] = found[best][5];
		pool->maxs[2] = pool->mins[2] + MIST_LAYERS * MIST_LAYER;
		over = calloc (size[0] * size[1], 1);
		if (!over)
			Sys_Error ("R_MistNewMap: out of memory");
		for (i=0, s=m->surfaces+m->firstmodelsurface ; i<faces ; i++, s++)
			if (R_LiquidPool (s, &kind) == best)
				MarkFace (s, over, size, pool->mins, cell);
		for (i=0 ; in && i<m->quake3->numliquids ; i++)
			if (in[i] == best)
				MarkBrush (&m->quake3->liquids[i], over, size, pool->mins, cell);
		for (i=0, area=0, n=size[0]*size[1] ; i<n ; i++)
			area += over[i];
		if (area * cell * cell >= MIST_AREA)
		{
			// pale, with a little of the liquid's own colour
			if (kinds[best] == CONTENTS_SLIME)
				VectorSet (pool->color, 0.50f, 0.62f, 0.38f);
			else
				VectorSet (pool->color, 0.56f, 0.62f, 0.66f);
			MakePool (pool, over, size, cell);
			if (pool->numleafs)
				numpools++;
		}
		free (over);
	}
	free (found);
	free (kinds);
	free (in);
	currenttexture = -1;
	Con_DPrintf ("Mist over %i pools: %.1f ms\n", numpools, (Sys_FloatTime () - start) * 1000);
	for (i=0 ; i<numpools ; i++)
		Con_DPrintf ("  (%.0f %.0f %.0f) to (%.0f %.0f)\n", pools[i].mins[0], pools[i].mins[1], pools[i].mins[2], pools[i].maxs[0], pools[i].maxs[1]);
}

/*
=============================================================================

DRAWING IT

=============================================================================
*/

static qboolean PoolSeen (pool_t *pool)
{
	int		i;
	float	d, away = 0;

	if (R_CullBox (pool->mins, pool->maxs))
		return false;
	for (i=0 ; i<3 ; i++)
	{
		d = r_origin[i] < pool->mins[i] ? pool->mins[i] - r_origin[i] : r_origin[i] > pool->maxs[i] ? r_origin[i] - pool->maxs[i] : 0;
		away += d * d;
	}
	if (away > MIST_FAR * MIST_FAR)
		return false;
	for (i=0 ; i<pool->numleafs ; i++)
		if (pool->leafs[i]->visframe == r_visframecount)
			return true;
	return pool->numleafs == MIST_LEAFS;		// in more than are kept
}

// the sides of a box away from the eye, so it's drawn once a pixel with the
// eye outside it or in it (GLQuake culls what winds anticlockwise)
void R_DrawBoxInside (vec3_t mins, vec3_t maxs)
{
	static const byte	corners[24] = {0,4,6,2, 1,3,7,5, 0,1,5,4, 2,6,7,3, 0,2,3,1, 4,5,7,6};
	int		i, c;

	glBegin (GL_QUADS);
	for (i=0 ; i<24 ; i++)
	{
		c = corners[i];
		glVertex3f (c & 1 ? maxs[0] : mins[0], c & 2 ? maxs[1] : mins[1], c & 4 ? maxs[2] : mins[2]);
	}
	glEnd ();
}

/*
===============
R_DrawMist

Over the scene and its liquids, from out of them
===============
*/
void R_DrawMist (void)
{
	float		viewport[4], depthrange[4], murk[4], surface, amount;
	GLint		vp[4];
	int			i;
	qboolean	any = false, cull;

	amount = ENHANCED (r_poolmist);
	if (amount <= 0 || !numpools || !r_viewleaf || r_viewleaf->contents == CONTENTS_SOLID || R_LiquidEye (murk, &surface))
		return;
	for (i=0 ; i<numpools ; i++)
	{
		if (!PoolSeen (&pools[i]))
			continue;
		if (!any)
		{
			any = true;
			GL_DisableMultitexture ();
			glGetIntegerv (GL_VIEWPORT, vp);
			if (!depthtex)
				depthtex = texture_extension_number++;
			glBindTexture (GL_TEXTURE_2D, depthtex);
			if (vp[2] != depthwidth || vp[3] != depthheight)
			{
				depthwidth = vp[2];
				depthheight = vp[3];
				glTexImage2D (GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, vp[2], vp[3], 0, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, NULL);
				glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
				glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
				glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
				glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
			}
			glCopyTexSubImage2D (GL_TEXTURE_2D, 0, 0, 0, vp[0], vp[1], vp[2], vp[3]);
			GLSL_BindLiquidScene (0, depthtex);
			viewport[0] = vp[0];
			viewport[1] = vp[1];
			viewport[2] = vp[2];
			viewport[3] = vp[3];
			depthrange[0] = gldepthmin;
			depthrange[1] = gldepthmax;
			depthrange[2] = R_NEAR_CLIP;
			depthrange[3] = r_farclip;
			GLSL_UseMist (viewport, depthrange, animtime, r_origin, vpn, amount > 2 ? 2 : amount);
			cull = glIsEnabled (GL_CULL_FACE);
			glEnable (GL_CULL_FACE);
			glDisable (GL_DEPTH_TEST);
			glDepthMask (GL_FALSE);
			glEnable (GL_BLEND);
			glBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
		}
		glBindTexture (GL_TEXTURE_3D, pools[i].tex);
		GLSL_SetMist (pools[i].mins, pools[i].maxs, pools[i].color);
		R_DrawBoxInside (pools[i].mins, pools[i].maxs);
	}
	if (!any)
		return;
	glBindTexture (GL_TEXTURE_3D, 0);
	glDisable (GL_BLEND);
	glDepthMask (GL_TRUE);
	glEnable (GL_DEPTH_TEST);
	if (!cull)
		glDisable (GL_CULL_FACE);
	currenttexture = -1;
	GLSL_Disable ();
}
