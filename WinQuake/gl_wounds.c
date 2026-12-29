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
// gl_wounds.c -- wounds on skins: where a hit lands on a body, its skin is
// marked (a pellet's or a nail's hole, a blow's cut, a burn, a blast's
// scorch), on the living, and the body keeps them through death and
// gibbing.  A player shows how hurt they are as the status bar's face
// does: cuts below 80 health, then bruises, then blood, a step at each 20,
// and heals back through them: a step healed takes some of the hits' marks
// with it, and all are gone once the face is well again.
//
// Each body marked has a layer of its own over its skin, the skin's size,
// which the model shader reads on unit 1 (the lightmap's, which models
// never use): a colour from Quake's palette and how much it covers.  The
// marks are painted on the skin's own texels, found where the hit lands on
// the posed mesh, so they keep Quake's texel grid and move with the body.
// They're kept off what the body carries (the soldier's gun, the player's)
// and off texels its skin uses in two places on the body, where a mark
// would show twice.
//
// Only a game run here knows its hits: QuakeC's own functions report them
// (gl_ragdoll.c's hooks pass them on).
//
// Blood starts from the wounds too.  QuakeC puts it where its trace met
// the box of what it hit; each pellet's, nail's or blow's place on the
// skin is kept a moment, and the blood that follows comes out of those
// places on the body as it's drawn.  In a game only watched, nothing says
// where the hits landed, and blood starts from the nearest body's skin.

#include "quakedef.h"
#include "gameplay.h"

#ifndef GL_GENERATE_MIPMAP
#define	GL_GENERATE_MIPMAP	0x8191
#endif

#undef	min
#undef	max
#define	min(a,b)	((a) < (b) ? (a) : (b))
#define	max(a,b)	((a) > (b) ? (a) : (b))

extern int	gl_filter_min, gl_filter_max;

cvar_t	r_wounds = {"r_wounds", "1", true};	// hits marked on bodies' skins

#define	MAX_WOUNDED		32			// bodies marked at once; the one hit longest ago goes
#define	MAX_WOUNDMODELS	64
#define	HURT_STEPS		4			// a player's, as the status bar's face: below 80, 60, 40, 20
#define	FIND_REACH		28.0f		// how far from where a shot ends its skin is looked for
#define	FACING			0.15f		// how far round from the hit's own face a mark goes
#define	MAX_BLEEDS		32
#define	BLEED_TIME		0.25		// seconds a hit's place waits for its blood
#define	BLEED_REACH		128.0f		// how far from where QuakeC puts blood its hits may be
#define	SKIN_REACH		32.0f		// and how far from it the skin it's moved to, when watched

// what a model's skin takes: a mark on texels of its body's, used once
typedef struct
{
	model_t		*model;
	char		name[MAX_QPATH];
	int			numverts, numtris, width, height;
	byte		*keepoff;			// a byte a texel: 1 something carried uses it, 2 it's in two places
	byte		*carried;			// a byte a triangle: 1 not the body's own
	int			covered, shared;	// texels its mesh covers, and those of them in two places
} woundmodel_t;

static woundmodel_t	woundmodels[MAX_WOUNDMODELS];
static int			numwoundmodels;

typedef struct
{
	int			handle;			// 0: free
	model_t		*model;
	woundmodel_t	*wm;
	int			owner;			// the entity it's on (or was, once held)
	qboolean	held;			// a body (gl_ragdoll.c) has it
	qboolean	player;			// shows how hurt it is
	qboolean	marked;			// hits have left something
	byte		*hits;			// two bytes a texel: palette index, how much it covers
	byte		*hurt;			// a player's: the same for each step of hurt
	int			step;			// the steps of hurt shown
	float		health;			// as last seen, 0 not yet
	unsigned	seed;
	double		time;			// when last hit
	int			dirty[4];		// texels to send again: x0 y0 x1 y1, x0 > x1 none
	byte		*pixels;		// as sent: colour times cover, cover
} wounded_t;

static wounded_t	wounded[MAX_WOUNDED];
static struct
{
	GLuint	texnum;
	int		width, height;		// as made, 0 not yet
	int		filter;				// gl_filter_min it's drawn with
} woundtex[MAX_WOUNDED];
static int			serial;
static int			lives[MAX_SCOREBOARD + 1];	// each player's, for where their hurt shows
static int			shadesent;
static unsigned		dice = 1;

static vec3_t		posed[MAXALIASVERTS];
static vec3_t		drawn[MAXALIASVERTS];

// where a hit landed, for the blood that follows it
typedef struct
{
	double		time;			// when (realtime); 0 bled already
	int			entnum;
	model_t		*model;
	int			tri;
	float		weight[3];		// the place, by the triangle's corners
} bleed_t;

static bleed_t		bleeds[MAX_BLEEDS];
static int			nextbleed;

#define	VectorSet(v,x,y,z)	((v)[0]=(x),(v)[1]=(y),(v)[2]=(z))

static unsigned Hash (unsigned x)
{
	x ^= x >> 16;
	x *= 0x7feb352d;
	x ^= x >> 15;
	x *= 0x846ca68b;
	x ^= x >> 16;
	return x;
}

// 0 to 1, from a sequence of the wounds' own: QuakeC's random () shares
// C's rand () with the client, which mustn't change what the game does
static float Random (void)
{
	dice = dice * 1664525 + 1013904223;
	return (Hash (dice) & 0xffff) / 65535.0f;
}

static qboolean Shown (void)
{
	return ENHANCED (r_wounds) && r_blood.value > 0;
}

// blood's shade, as the world's (gl_marks.c): how many of Quake's reds to
// step its colour along
static int BloodShade (void)
{
	int		shade = (int)floor (r_bloodshade.value + 0.5f);

	return shade < -6 ? -6 : shade > 6 ? 6 : shade;
}

// the steps of hurt a player shows at this health, as the status bar's face
static int StepFor (float health)
{
	if (health <= 0)
		return HURT_STEPS;
	if (health >= 100)
		return 0;
	return HURT_STEPS - (int)health / 20;
}

/*
=============================================================================

THE MESH

=============================================================================
*/

// a pose of the model, in its own space as it's drawn (its scale and origin)
static void PoseVerts (aliashdr_t *hdr, int pose, vec3_t *out)
{
	trivertx_t	*v = (trivertx_t *)((byte *)hdr + hdr->srcverts) + pose * hdr->numverts;
	int			i, j;

	for (i=0 ; i<hdr->numverts ; i++)
		for (j=0 ; j<3 ; j++)
			out[i][j] = v[i].v[j] * hdr->scale[j] + hdr->scale_origin[j];
}

// the pose a frame shows now, on the server
static int PoseFor (aliashdr_t *hdr, int frame)
{
	maliasframedesc_t	*f;
	int			pose;

	if (frame < 0 || frame >= hdr->numframes)
		frame = 0;
	f = &hdr->frames[frame];
	pose = f->firstpose;
	if (f->numposes > 1 && f->interval > 0)
		pose += (int)(sv.time / f->interval) % f->numposes;
	return pose;
}

// an entity's axes in the world, as R_RotateForEntity turns it (an alias
// model's pitch the other way): the columns are its x, y and z
static void EntityAxes (vec3_t angles, float m[3][3])
{
	float	y = angles[1] * (M_PI / 180), p = -angles[0] * (M_PI / 180), r = angles[2] * (M_PI / 180);
	float	rz[3][3], ry[3][3], rx[3][3], t[3][3];
	int		i, j, k;

	memset (rz, 0, sizeof(rz));
	memset (ry, 0, sizeof(ry));
	memset (rx, 0, sizeof(rx));
	rz[0][0] = cos (y); rz[0][1] = -sin (y); rz[1][0] = sin (y); rz[1][1] = cos (y); rz[2][2] = 1;
	ry[0][0] = cos (p); ry[0][2] = sin (p); ry[2][0] = -sin (p); ry[2][2] = cos (p); ry[1][1] = 1;
	rx[1][1] = cos (r); rx[1][2] = -sin (r); rx[2][1] = sin (r); rx[2][2] = cos (r); rx[0][0] = 1;
	for (i=0 ; i<3 ; i++)
		for (j=0 ; j<3 ; j++)
			for (t[i][j]=0, k=0 ; k<3 ; k++)
				t[i][j] += rz[i][k] * ry[k][j];
	for (i=0 ; i<3 ; i++)
		for (j=0 ; j<3 ; j++)
			for (m[i][j]=0, k=0 ; k<3 ; k++)
				m[i][j] += t[i][k] * rx[k][j];
}

// a direction in the world, in the entity's own space
static void IntoModel (float m[3][3], vec3_t in, vec3_t out)
{
	int		i;

	for (i=0 ; i<3 ; i++)
		out[i] = m[0][i] * in[0] + m[1][i] * in[1] + m[2][i] * in[2];
}

// a body's triangles where they are: a pose's vertices, or each triangle's
// own corners (a ragdoll's, its pieces apart), with those that are there
typedef struct
{
	aliashdr_t	*hdr;
	vec3_t		*verts;
	vec3_t		(*corners)[3];
	byte		*shown;
} woundmesh_t;

static void PoseMesh (woundmesh_t *mesh, aliashdr_t *hdr, vec3_t *verts)
{
	mesh->hdr = hdr;
	mesh->verts = verts;
	mesh->corners = NULL;
	mesh->shown = NULL;
}

// a triangle's corners, false if it isn't there
static qboolean TriCorners (woundmesh_t *mesh, int tri, float **a, float **b, float **c)
{
	mtriangle_t	*t = (mtriangle_t *)((byte *)mesh->hdr + mesh->hdr->srctris) + tri;

	if (mesh->corners)
	{
		if (mesh->shown && !mesh->shown[tri])
			return false;
		*a = mesh->corners[tri][0];
		*b = mesh->corners[tri][1];
		*c = mesh->corners[tri][2];
		return true;
	}
	*a = mesh->verts[t->vertindex[0]];
	*b = mesh->verts[t->vertindex[1]];
	*c = mesh->verts[t->vertindex[2]];
	return true;
}

// a triangle's normal, by its winding, which faces the same way on all of
// a model's triangles
static void TriNormal (float *a, float *b, float *c, vec3_t n)
{
	vec3_t	e1, e2;

	VectorSubtract (b, a, e1);
	VectorSubtract (c, a, e2);
	CrossProduct (e1, e2, n);
	VectorNormalize (n);
}

// the point of a triangle nearest p
static void ClosestOnTriangle (vec3_t p, float *a, float *b, float *c, vec3_t out)
{
	vec3_t	ab, ac, ap, bp, cp;
	float	d1, d2, d3, d4, d5, d6, va, vb, vc, v, w, n;
	int		i;

	VectorSubtract (b, a, ab);
	VectorSubtract (c, a, ac);
	VectorSubtract (p, a, ap);
	d1 = DotProduct (ab, ap);
	d2 = DotProduct (ac, ap);
	if (d1 <= 0 && d2 <= 0)
	{
		VectorCopy (a, out);
		return;
	}
	VectorSubtract (p, b, bp);
	d3 = DotProduct (ab, bp);
	d4 = DotProduct (ac, bp);
	if (d3 >= 0 && d4 <= d3)
	{
		VectorCopy (b, out);
		return;
	}
	vc = d1 * d4 - d3 * d2;
	if (vc <= 0 && d1 >= 0 && d3 <= 0)
	{
		v = d1 / (d1 - d3);
		VectorMA (a, v, ab, out);
		return;
	}
	VectorSubtract (p, c, cp);
	d5 = DotProduct (ab, cp);
	d6 = DotProduct (ac, cp);
	if (d6 >= 0 && d5 <= d6)
	{
		VectorCopy (c, out);
		return;
	}
	vb = d5 * d2 - d1 * d6;
	if (vb <= 0 && d2 >= 0 && d6 <= 0)
	{
		w = d2 / (d2 - d6);
		VectorMA (a, w, ac, out);
		return;
	}
	va = d3 * d6 - d5 * d4;
	if (va <= 0 && d4 - d3 >= 0 && d5 - d6 >= 0)
	{
		w = (d4 - d3) / ((d4 - d3) + (d5 - d6));
		for (i=0 ; i<3 ; i++)
			out[i] = b[i] + w * (c[i] - b[i]);
		return;
	}
	n = 1 / (va + vb + vc);
	v = vb * n;
	w = vc * n;
	for (i=0 ; i<3 ; i++)
		out[i] = a[i] + ab[i] * v + ac[i] * w;
}

/*
=============================================================================

THE SKIN

A triangle's corners on the skin are counted in texels, a texel's centre at
whole numbers, as GL_MakeAliasModelDisplayLists has them.  A triangle
touches every texel any part of which it covers, so its marks reach the
texels drawn along its edges.

=============================================================================
*/

typedef struct
{
	float	o[2];				// its first corner
	float	gs[2], gt[2];		// how far toward its second and third corners a texel across and down goes
	float	slack[3];			// how far short of the triangle each weight may be across a texel
	int		x0, y0, x1, y1;		// the texels it might touch
} skintri_t;

static qboolean SkinTriangle (aliashdr_t *hdr, int tri, skintri_t *k)
{
	mtriangle_t	*t = (mtriangle_t *)((byte *)hdr + hdr->srctris) + tri;
	stvert_t	*st = (stvert_t *)((byte *)hdr + hdr->srcstverts);
	float		uv[3][2], e1[2], e2[2], area, lo[2], hi[2];
	int			i, j;

	for (i=0 ; i<3 ; i++)
	{
		uv[i][0] = st[t->vertindex[i]].s;
		if (!t->facesfront && st[t->vertindex[i]].onseam)
			uv[i][0] += hdr->skinwidth / 2;
		uv[i][1] = st[t->vertindex[i]].t;
	}
	for (j=0 ; j<2 ; j++)
	{
		e1[j] = uv[1][j] - uv[0][j];
		e2[j] = uv[2][j] - uv[0][j];
	}
	area = e1[0] * e2[1] - e1[1] * e2[0];
	if (fabs (area) < 0.01f)
		return false;
	k->o[0] = uv[0][0];
	k->o[1] = uv[0][1];
	k->gs[0] = e2[1] / area;
	k->gs[1] = -e2[0] / area;
	k->gt[0] = -e1[1] / area;
	k->gt[1] = e1[0] / area;
	k->slack[0] = 0.5f * (fabs (k->gs[0] + k->gt[0]) + fabs (k->gs[1] + k->gt[1]));
	k->slack[1] = 0.5f * (fabs (k->gs[0]) + fabs (k->gs[1]));
	k->slack[2] = 0.5f * (fabs (k->gt[0]) + fabs (k->gt[1]));
	for (j=0 ; j<2 ; j++)
	{
		lo[j] = min (uv[0][j], min (uv[1][j], uv[2][j]));
		hi[j] = max (uv[0][j], max (uv[1][j], uv[2][j]));
	}
	k->x0 = max (0, (int)ceil (lo[0] - 0.5f));
	k->y0 = max (0, (int)ceil (lo[1] - 0.5f));
	k->x1 = min (hdr->skinwidth - 1, (int)floor (hi[0] + 0.5f));
	k->y1 = min (hdr->skinheight - 1, (int)floor (hi[1] + 0.5f));
	return true;
}

// whether the triangle touches texel (x, y), and the point of it nearest
// the texel's centre: how far toward its second and third corners
static qboolean SkinTexel (skintri_t *k, int x, int y, float *s, float *t)
{
	float	px = x - k->o[0], py = y - k->o[1];
	float	a = px * k->gs[0] + py * k->gs[1];
	float	b = px * k->gt[0] + py * k->gt[1];

	if (a < -k->slack[1] || b < -k->slack[2] || 1 - a - b < -k->slack[0])
		return false;
	if (a < 0)
		a = 0;
	if (b < 0)
		b = 0;
	if (a + b > 1)
	{
		px = a + b;
		a /= px;
		b /= px;
	}
	*s = a;
	*t = b;
	return true;
}

static void SkinPoint (float *a, float *b, float *c, float s, float t, vec3_t out)
{
	int		i;

	for (i=0 ; i<3 ; i++)
		out[i] = a[i] + s * (b[i] - a[i]) + t * (c[i] - a[i]);
}

static void FreeModel (woundmodel_t *wm)
{
	free (wm->keepoff);
	free (wm->carried);
	wm->keepoff = wm->carried = NULL;
}

/*
================
WoundModel

What a model's skin takes, worked out once: the triangles of what it
carries (Rag_Carried), and the texels it uses in two places, which the
mesh in its first pose puts further apart than a texel's size allows
================
*/
static woundmodel_t *WoundModel (model_t *m)
{
	woundmodel_t	*wm = NULL;
	aliashdr_t		*hdr = (aliashdr_t *)Mod_Extradata (m);
	mtriangle_t		*tris = (mtriangle_t *)((byte *)hdr + hdr->srctris);
	skintri_t		k;
	woundmesh_t		mesh;
	vec3_t			*first, p, e1, e2, d;
	float			*size, *a, *b, *c, s, t, units, uvarea;
	byte			*vcarried;
	int				i, j, x, y, n;

	for (i=0 ; i<numwoundmodels ; i++)
		if (woundmodels[i].model == m && !strcmp (woundmodels[i].name, m->name))
		{
			wm = &woundmodels[i];
			if (wm->numverts == hdr->numverts && wm->numtris == hdr->numtris
				&& wm->width == hdr->skinwidth && wm->height == hdr->skinheight)
				return wm;
			FreeModel (wm);		// another game's model of the same name
			break;
		}
	if (!wm)
	{
		if (numwoundmodels == MAX_WOUNDMODELS)
			return NULL;
		wm = &woundmodels[numwoundmodels++];
	}
	if (hdr->numverts > MAXALIASVERTS || hdr->skinwidth <= 0 || hdr->skinheight <= 0)
	{
		wm->model = NULL;
		return NULL;
	}

	memset (wm, 0, sizeof(*wm));
	wm->model = m;
	Q_strncpy (wm->name, m->name, sizeof(wm->name) - 1);
	wm->numverts = hdr->numverts;
	wm->numtris = hdr->numtris;
	wm->width = hdr->skinwidth;
	wm->height = hdr->skinheight;
	n = wm->width * wm->height;
	wm->keepoff = calloc (n, 1);
	wm->carried = calloc (hdr->numtris, 1);
	first = malloc (n * sizeof(vec3_t));
	size = calloc (n, sizeof(float));
	vcarried = calloc (hdr->numverts, 1);
	if (!wm->keepoff || !wm->carried || !first || !size || !vcarried)
		Sys_Error ("WoundModel: out of memory");

	Rag_Carried (m, vcarried);
	PoseVerts (hdr, 0, posed);
	PoseMesh (&mesh, hdr, posed);
	for (i=0 ; i<hdr->numtris ; i++)
	{
		for (j=0 ; j<3 ; j++)
			if (vcarried[tris[i].vertindex[j]])
				wm->carried[i] = 1;
		if (!SkinTriangle (hdr, i, &k))
			continue;
		TriCorners (&mesh, i, &a, &b, &c);
		// the size of a texel on it, in the model's units
		VectorSubtract (b, a, e1);
		VectorSubtract (c, a, e2);
		CrossProduct (e1, e2, d);
		uvarea = fabs (1 / (k.gs[0] * k.gt[1] - k.gs[1] * k.gt[0]));
		units = sqrt (Length (d) / uvarea);
		for (y=k.y0 ; y<=k.y1 ; y++)
			for (x=k.x0 ; x<=k.x1 ; x++)
			{
				if (!SkinTexel (&k, x, y, &s, &t))
					continue;
				j = y * wm->width + x;
				if (wm->carried[i])
					wm->keepoff[j] |= 1;
				SkinPoint (a, b, c, s, t, p);
				if (!size[j])
				{
					VectorCopy (p, first[j]);
					size[j] = units + 0.001f;
					continue;
				}
				VectorSubtract (p, first[j], d);
				if (Length (d) > 2.5f * max (size[j], units) + 0.5f)
					wm->keepoff[j] |= 2;
			}
	}

	for (j=0 ; j<n ; j++)
		if (size[j])
		{
			wm->covered++;
			if (wm->keepoff[j] & 2)
				wm->shared++;
		}
	free (first);
	free (size);
	free (vcarried);
	return wm;
}

/*
=============================================================================

PAINTING

=============================================================================
*/

/*
================
FindContact

Where a shot from start to end first meets the body's own skin (either
side of it), or failing that the skin nearest hint, within reach: the
point, and its triangle (-1 none)
================
*/
static int FindContact (woundmesh_t *mesh, woundmodel_t *wm, vec3_t start, vec3_t end, vec3_t hint, vec3_t point)
{
	aliashdr_t	*hdr = mesh->hdr;
	vec3_t	dir, e1, e2, pv, tv, qv, near, at;
	float	*a, *b, *c, det, u, v, t, best = 2, bestd = FIND_REACH * FIND_REACH;
	int		i, hit = -1, nearest = -1;

	VectorSubtract (end, start, dir);
	for (i=0 ; i<hdr->numtris ; i++)
	{
		if (wm->carried[i] || !TriCorners (mesh, i, &a, &b, &c))
			continue;
		VectorSubtract (b, a, e1);
		VectorSubtract (c, a, e2);
		CrossProduct (dir, e2, pv);
		det = DotProduct (e1, pv);
		if (fabs (det) > 1e-6f)
		{
			VectorSubtract (start, a, tv);
			u = DotProduct (tv, pv) / det;
			if (u >= 0 && u <= 1)
			{
				CrossProduct (tv, e1, qv);
				v = DotProduct (dir, qv) / det;
				t = DotProduct (e2, qv) / det;
				if (v >= 0 && u + v <= 1 && t >= 0 && t < best)
				{
					best = t;
					hit = i;
				}
			}
		}
		if (hit < 0)
		{
			ClosestOnTriangle (hint, a, b, c, at);
			VectorSubtract (at, hint, tv);
			t = DotProduct (tv, tv);
			if (t < bestd)
			{
				bestd = t;
				nearest = i;
				VectorCopy (at, near);
			}
		}
	}
	if (hit >= 0)
	{
		VectorMA (start, best, dir, point);
		return hit;
	}
	if (nearest >= 0)
		VectorCopy (near, point);
	return nearest;
}

// how hard a hit is, 0 to 1, for its wound's size
static float Strength (woundkind_t kind, float damage)
{
	return damage / (kind == WOUND_SCORCH ? 120.0f : 24.0f);
}

// a wound's size: across, and along its length
static void WoundSize (woundkind_t kind, float strength, float *across, float *along)
{
	float	s = strength < 0 ? 0 : strength > 1 ? 1 : strength;

	switch (kind)
	{
	case WOUND_PELLET:	*across = *along = 0.85f + 0.7f * s; break;
	case WOUND_NAIL:	*across = *along = 0.65f + 0.6f * s; break;
	case WOUND_CUT:		*across = 0.58f + 0.3f * s; *along = 2 + 2.25f * s; break;
	case WOUND_BURN:	*across = *along = 1.05f + 1.4f * s; break;
	case WOUND_SCORCH:	*across = *along = 2 + 3 * s; break;
	case WOUND_BRUISE:	*across = 2.5f + 1.2f * s; *along = 1.3f * *across; break;
	default:		*across = 1 + 0.6f * s; *along = 4 + 5 * s; break;	// WOUND_BLOOD
	}
}

// a wound's look at a texel: c how far out from its middle (1 its edge,
// past that its fringe), grain the texel's own roughness (0 to 1); the
// palette colour and how much it covers, false where it doesn't reach
static qboolean WoundInk (woundkind_t kind, float c, float grain, int *index, float *cover)
{
	switch (kind)
	{
	case WOUND_PELLET:
	case WOUND_NAIL:		// a hole, fresh blood round it, darker at its rim
		*index = c < 0.35f ? 66 : c < 0.67f ? 72 : 69;
		*cover = c < 0.67f ? 1 : 0.85f;
		return c <= 1;
	case WOUND_CUT:
		*index = c < 0.67f ? 72 : 69;
		*cover = c < 0.67f ? 1 : 0.85f;
		return c <= 1;
	case WOUND_BURN:		// charred, browned round it, sooty past that
		c *= 0.85f + 0.3f * grain;
		*index = c < 0.67f ? 0 : c <= 1 ? 18 : 0;
		*cover = c < 0.67f ? 1 : c <= 1 ? 0.95f : 0.3f;
		return c <= 1.35f;
	case WOUND_SCORCH:		// a blast's, blotchier and wider
		c *= 0.75f + 0.5f * grain;
		*index = c < 0.5f ? 0 : c < 0.8f ? 17 : 0;
		*cover = c < 0.5f ? 0.95f : c < 0.8f ? 0.85f : c <= 1 ? 0.55f : 0.25f;
		return c <= 1.3f;
	case WOUND_BRUISE:		// dark in the middle, fading out
		c *= 0.8f + 0.4f * grain;
		*index = c < 0.45f ? 139 : c < 0.75f ? 138 : 137;
		*cover = c < 0.45f ? 0.72f : c < 0.75f ? 0.55f : 0.35f;
		return c <= 1;
	default:			// WOUND_BLOOD
		c *= 0.9f + 0.2f * grain;
		*index = c < 0.6f ? 72 : 70;
		*cover = c < 0.6f ? 0.92f : 0.8f;
		return c <= 1;
	}
}

static void Dirty (wounded_t *w, int x, int y)
{
	if (w->dirty[0] > w->dirty[2])
	{
		w->dirty[0] = w->dirty[2] = x;
		w->dirty[1] = w->dirty[3] = y;
		return;
	}
	w->dirty[0] = min (w->dirty[0], x);
	w->dirty[1] = min (w->dirty[1], y);
	w->dirty[2] = max (w->dirty[2], x);
	w->dirty[3] = max (w->dirty[3], y);
}

static void DirtyAll (wounded_t *w)
{
	w->dirty[0] = w->dirty[1] = 0;
	w->dirty[2] = w->wm->width - 1;
	w->dirty[3] = w->wm->height - 1;
}

// a mark over what a texel has: in place of it, unless much fainter
static void Stamp (wounded_t *w, byte *layer, int x, int y, int index, float cover)
{
	byte	*p = layer + (y * w->wm->width + x) * 2;
	int		c = cover * 255 + 0.5f;

	if (c >= p[1] * 3 / 4)
		p[0] = index;
	if (c > p[1])
		p[1] = c;
	Dirty (w, x, y);
}

/*
================
Paint

A wound on the posed mesh at point, on triangle tri, its length along
"along" (any way, if that's straight into the skin): on the texels of
every triangle near enough and facing much the same way, but those kept
off.  One too small to cover a texel's centre marks the nearest.
================
*/
static qboolean Paint (wounded_t *w, byte *layer, woundmesh_t *mesh, int tri,
	vec3_t point, vec3_t along, woundkind_t kind, float strength)
{
	aliashdr_t	*hdr = mesh->hdr;
	woundmodel_t	*wm = w->wm;
	skintri_t	k;
	vec3_t		facing, dir, n, at, off;
	float		*a, *b, *c, across, length, reach, s, t, lng, side, d, nearestd = 1.1f * 1.1f;
	int			i, x, y, texel, index, nearest = -1;
	float		cover;
	qboolean	painted = false;

	TriCorners (mesh, tri, &a, &b, &c);
	TriNormal (a, b, c, facing);
	VectorMA (along, -DotProduct (along, facing), facing, dir);
	if (DotProduct (dir, dir) < 0.04f * DotProduct (along, along) || !DotProduct (dir, dir))
	{
		VectorSet (n, 0, 0, 1);
		if (fabs (facing[2]) > 0.9f)
			VectorSet (n, 1, 0, 0);
		VectorMA (n, -DotProduct (n, facing), facing, dir);
	}
	VectorNormalize (dir);
	WoundSize (kind, strength, &across, &length);
	reach = 1.8f * max (across, length);

	for (i=0 ; i<hdr->numtris ; i++)
	{
		if (wm->carried[i] || !TriCorners (mesh, i, &a, &b, &c))
			continue;
		TriNormal (a, b, c, n);
		if (DotProduct (n, facing) < FACING)
			continue;
		ClosestOnTriangle (point, a, b, c, at);
		VectorSubtract (at, point, off);
		if (DotProduct (off, off) > reach * reach || !SkinTriangle (hdr, i, &k))
			continue;
		for (y=k.y0 ; y<=k.y1 ; y++)
			for (x=k.x0 ; x<=k.x1 ; x++)
			{
				texel = y * wm->width + x;
				if (wm->keepoff[texel] || !SkinTexel (&k, x, y, &s, &t))
					continue;
				SkinPoint (a, b, c, s, t, at);
				VectorSubtract (at, point, off);
				lng = DotProduct (off, dir);
				side = DotProduct (off, off) - lng * lng;
				d = sqrt (side / (across * across) + lng * lng / (length * length));
				if (WoundInk (kind, d, (Hash (texel ^ w->seed) & 255) / 255.0f, &index, &cover))
				{
					Stamp (w, layer, x, y, index, cover);
					painted = true;
				}
				else if (!painted && DotProduct (off, off) < nearestd)
				{
					nearestd = DotProduct (off, off);
					nearest = texel;
				}
			}
	}
	if (!painted && nearest >= 0 && !layer[nearest * 2 + 1])
	{
		WoundInk (kind, 0.9f, 0.5f, &index, &cover);
		Stamp (w, layer, nearest % wm->width, nearest / wm->width, index, cover);
		painted = true;
	}
	return painted;
}

/*
=============================================================================

THE BODIES MARKED

=============================================================================
*/

static wounded_t *Find (int handle)
{
	int		i = (handle & 255) - 1;

	if (handle <= 0 || i < 0 || i >= MAX_WOUNDED || wounded[i].handle != handle)
		return NULL;
	return &wounded[i];
}

static wounded_t *OwnedBy (int entnum, model_t *model)
{
	int		i;

	for (i=0 ; i<MAX_WOUNDED ; i++)
		if (wounded[i].handle && !wounded[i].held && wounded[i].owner == entnum
			&& (!model || wounded[i].model == model))
			return &wounded[i];
	return NULL;
}

static void Free (wounded_t *w)
{
	free (w->hits);
	free (w->hurt);
	free (w->pixels);
	memset (w, 0, sizeof(*w));
}

static void FreeOwnedBy (int entnum)
{
	wounded_t	*w;

	while ((w = OwnedBy (entnum, NULL)) != NULL)
		Free (w);
}

static wounded_t *New (int entnum, model_t *model, woundmodel_t *wm)
{
	wounded_t	*w = NULL;
	int			i, n = wm->width * wm->height;

	for (i=0 ; i<MAX_WOUNDED ; i++)
		if (!wounded[i].handle)
		{
			w = &wounded[i];
			break;
		}
		else if (!w || wounded[i].time < w->time)
			w = &wounded[i];
	Free (w);
	w->hits = calloc (n, 2);
	w->pixels = calloc (n, 4);
	if (!w->hits || !w->pixels)
		Sys_Error ("Wounds: out of memory");
	serial = (serial + 1) & 0x7fffff;
	w->handle = (serial << 8) | (w - wounded + 1);
	w->model = model;
	w->wm = wm;
	w->owner = entnum;
	w->player = entnum >= 1 && entnum <= svs.maxclients;
	w->seed = Hash (entnum * 7919 + (entnum >= 0 && entnum <= MAX_SCOREBOARD ? lives[entnum] : 0) * 104729 + serial);
	w->time = realtime;
	DirtyAll (w);
	return w;
}

/*
================
BuildHurt

Where a player's hurt shows, a layer for each step, on their first pose:
a few cuts, then bruises, then blood running down from where it's lost,
at places of their body's own, new each life
================
*/
static const struct
{
	int			step;
	woundkind_t	kind;
	int			count;
} hurtplan[] =
{
	{1, WOUND_CUT, 5},
	{2, WOUND_BRUISE, 4},
	{2, WOUND_CUT, 2},
	{3, WOUND_BLOOD, 4},
	{3, WOUND_CUT, 2},
	{4, WOUND_BLOOD, 5},
	{4, WOUND_BRUISE, 2},
};

static void BuildHurt (wounded_t *w)
{
	aliashdr_t	*hdr = (aliashdr_t *)Mod_Extradata (w->model);
	woundmodel_t	*wm = w->wm;
	vec3_t		e1, e2, n, point, along;
	float		*a, *b, *c, *area, total, pick, s, t, len;
	unsigned	keep = dice;
	woundmesh_t	mesh;
	int			i, j, tri, n2 = wm->width * wm->height * 2;

	w->hurt = calloc (HURT_STEPS, n2);
	area = malloc (hdr->numtris * sizeof(float));
	if (!w->hurt || !area)
		Sys_Error ("BuildHurt: out of memory");
	PoseVerts (hdr, 0, posed);
	PoseMesh (&mesh, hdr, posed);
	total = 0;
	for (i=0 ; i<hdr->numtris ; i++)
	{
		area[i] = 0;
		if (wm->carried[i])
			continue;
		TriCorners (&mesh, i, &a, &b, &c);
		VectorSubtract (b, a, e1);
		VectorSubtract (c, a, e2);
		CrossProduct (e1, e2, n);
		area[i] = Length (n);
		total += area[i];
	}
	if (total <= 0)
	{
		free (area);
		return;
	}

	dice = w->seed;
	for (i=0 ; i<sizeof(hurtplan)/sizeof(hurtplan[0]) ; i++)
		for (j=0 ; j<hurtplan[i].count ; j++)
		{
			pick = Random () * total;
			for (tri=0 ; tri<hdr->numtris - 1 && pick >= area[tri] ; tri++)
				pick -= area[tri];
			if (!area[tri])
				continue;
			s = Random ();
			t = Random ();
			if (s + t > 1)
			{
				s = 1 - s;
				t = 1 - t;
			}
			TriCorners (&mesh, tri, &a, &b, &c);
			SkinPoint (a, b, c, s, t, point);
			if (hurtplan[i].kind == WOUND_BLOOD)
			{
				// running down from it
				VectorSet (along, 0, 0, -1);
				WoundSize (WOUND_BLOOD, 0.75f, &s, &len);
				VectorMA (point, 0.6f * len, along, point);
			}
			else
				VectorSet (along, Random () - 0.5f, Random () - 0.5f, Random () - 0.5f);
			Paint (w, w->hurt + (hurtplan[i].step - 1) * n2, &mesh, tri, point, along,
				hurtplan[i].kind, 0.5f + 0.5f * Random ());
		}
	free (area);
	dice = keep;
}

// healing: a step of hurt healed takes some of the hits' marks (a stable
// share, so what's left keeps its colour and new hits can't undo it),
// and once the face is well again, all of them
static void Heal (wounded_t *w, float health)
{
	float	before = w->health;
	int		step, i, n = w->wm->width * w->wm->height;

	w->health = health;
	if (before <= 0 || health <= before || !w->marked)
		return;
	step = StepFor (health);
	if (step == 0)
	{
		memset (w->hits, 0, n * 2);
		w->marked = false;
		DirtyAll (w);
		return;
	}
	if (step >= StepFor (before))
		return;
	for (i=0 ; i<n ; i++)
		if (w->hits[i*2 + 1] && Hash (i ^ w->seed) % HURT_STEPS >= step)
			w->hits[i*2] = w->hits[i*2 + 1] = 0;
	DirtyAll (w);
}

/*
=============================================================================

WHAT QUAKEC SAYS

=============================================================================
*/

// whether a hit on targ by attacker hurts it, as T_Damage has it
static qboolean Hurts (edict_t *targ, edict_t *attacker)
{
	eval_t	*v;

	if (!targ || targ == sv.edicts || targ->free || targ->v.health <= 0 || !targ->v.takedamage)
		return false;
	if (!((int)targ->v.flags & (FL_MONSTER | FL_CLIENT)) || ((int)targ->v.flags & FL_GODMODE))
		return false;
	v = GetEdictFieldValue (targ, "invincible_finished");
	if (v && v->_float >= sv.time)
		return false;
	if (teamplay.value == 1 && targ->v.team > 0 && attacker && targ->v.team == attacker->v.team)
		return false;
	return true;
}

/*
================
Bleed

Where a hit that bleeds landed: QuakeC's blood for it follows
================
*/
static qboolean Bleeds (void)
{
	return ENHANCED (r_blood) > 0;
}

static void Bleed (int entnum, model_t *model, woundmesh_t *mesh, int tri, vec3_t point)
{
	bleed_t	*bl;
	vec3_t	e1, e2, ep;
	float	*a, *b, *c, d00, d01, d11, d20, d21, den, v, w;

	if (!Bleeds () || !TriCorners (mesh, tri, &a, &b, &c))
		return;
	VectorSubtract (b, a, e1);
	VectorSubtract (c, a, e2);
	VectorSubtract (point, a, ep);
	d00 = DotProduct (e1, e1);
	d01 = DotProduct (e1, e2);
	d11 = DotProduct (e2, e2);
	d20 = DotProduct (ep, e1);
	d21 = DotProduct (ep, e2);
	den = d00 * d11 - d01 * d01;
	if (fabs (den) < 1e-9f)
		v = w = 1.0f / 3;
	else
	{
		v = (d11 * d20 - d01 * d21) / den;
		w = (d00 * d21 - d01 * d20) / den;
	}
	bl = &bleeds[nextbleed];
	nextbleed = (nextbleed + 1) % MAX_BLEEDS;
	bl->time = realtime;
	bl->entnum = entnum;
	bl->model = model;
	bl->tri = tri;
	bl->weight[0] = 1 - v - w;
	bl->weight[1] = v;
	bl->weight[2] = w;
}

/*
================
Shot

A hit on a living body: the shot from start to end (in the world) finds
its skin, failing that the skin nearest hint.  A blow's mark runs across
it, along swing (in the world); any other's along the shot.  The skin is
the body as it was just drawn, blended between its frames and bending
from a hit, where the shot was seen to land; one not in sight is posed
as the server has it.
================
*/
static void Shot (edict_t *targ, vec3_t start, vec3_t end, vec3_t hint, vec3_t swing, woundkind_t kind, float damage)
{
	model_t		*model;
	aliashdr_t	*hdr;
	woundmodel_t	*wm;
	woundmesh_t	mesh;
	wounded_t	*w;
	float		m[3][3], a;
	vec3_t		s, e, h, sw, along, point, d;
	int			i, tri, entnum;

	if (!Shown () && kind != WOUND_PELLET && kind != WOUND_NAIL && kind != WOUND_CUT)
		return;
	i = (int)targ->v.modelindex;
	if (i <= 0 || i >= MAX_MODELS || !(model = sv.models[i]) || model->type != mod_alias)
		return;
	hdr = (aliashdr_t *)Mod_Extradata (model);
	if (!(wm = WoundModel (model)))
		return;

	entnum = NUM_FOR_EDICT (targ);
	if (Rag_DrawnVerts (entnum, model, drawn))
	{	// as seen, in the world
		PoseMesh (&mesh, hdr, drawn);
		VectorCopy (start, s);
		VectorCopy (end, e);
		VectorCopy (hint, h);
		if (swing)
			VectorCopy (swing, sw);
	}
	else
	{	// as the server has it, in the model's own space
		EntityAxes (targ->v.angles, m);
		VectorSubtract (start, targ->v.origin, d);
		IntoModel (m, d, s);
		VectorSubtract (end, targ->v.origin, d);
		IntoModel (m, d, e);
		VectorSubtract (hint, targ->v.origin, d);
		IntoModel (m, d, h);
		if (swing)
			IntoModel (m, swing, sw);
		PoseVerts (hdr, PoseFor (hdr, targ->v.frame), posed);
		PoseMesh (&mesh, hdr, posed);
	}
	tri = FindContact (&mesh, wm, s, e, h, point);
	if (tri < 0)
		return;
	if (kind == WOUND_PELLET || kind == WOUND_NAIL || kind == WOUND_CUT)
		Bleed (entnum, model, &mesh, tri, point);
	if (!Shown ())
		return;
	if (swing)
	{
		// tilted a little either way
		VectorCopy (sw, along);
		a = (Random () - 0.5f) * 1.2f;
		along[2] += tan (a);
	}
	else
		VectorSubtract (e, s, along);

	w = OwnedBy (entnum, model);
	if (!w)
		w = New (entnum, model, wm);
	if (Paint (w, w->hits, &mesh, tri, point, along, kind, Strength (kind, damage)))
		w->marked = true;
	w->time = realtime;
}

/*
================
R_WoundsBody

A hit on a dead body (gl_ragdoll.c): its triangles as they lie, each one's
corners in the world, and those there (shown).  The shot from start to end
finds its skin, failing that the skin nearest hint.  The handle of the
body's wounds, made if it had none; owner says whose it was.
================
*/
int R_WoundsBody (int handle, model_t *model, int owner, vec3_t (*corners)[3], byte *shown,
	vec3_t start, vec3_t end, vec3_t hint, woundkind_t kind, float damage)
{
	woundmodel_t	*wm;
	woundmesh_t	mesh;
	wounded_t	*w;
	vec3_t		point, along;
	int			tri;

	if (!Shown () || model->type != mod_alias || IS_QUAKE3 (model->name) || !(wm = WoundModel (model)))
		return handle;			// (Quake III's are drawn with shaders, not a skin to paint)
	mesh.hdr = (aliashdr_t *)Mod_Extradata (model);
	mesh.verts = NULL;
	mesh.corners = corners;
	mesh.shown = shown;
	tri = FindContact (&mesh, wm, start, end, hint, point);
	if (tri < 0)
		return handle;
	w = Find (handle);
	if (!w || w->model != model)
	{
		w = New (owner, model, wm);
		w->held = true;
		w->player = false;
	}
	VectorSubtract (end, start, along);
	if (Paint (w, w->hits, &mesh, tri, point, along, kind, Strength (kind, damage)))
		w->marked = true;
	w->time = realtime;
	return w->handle;
}

static void EdictCenter (edict_t *e, vec3_t out)
{
	int		i;

	for (i=0 ; i<3 ; i++)
		out[i] = 0.5f * (e->v.absmin[i] + e->v.absmax[i]);
}

/*
================
Damage

T_Damage (targ, inflictor, attacker, damage), as it begins.  The caller
says what kind of hit: a blast (T_RadiusDamage) scorches the side toward
it; a projectile marks where its flight meets the body (a nail's hole, a
burn from anything else, a thrown gib's blow); a blow (the axe, a
monster's claws or teeth) cuts across.  Pellets and the lightning are
marked as they're traced.
================
*/
static void Damage (edict_t *targ, edict_t *inflictor, edict_t *attacker, float damage)
{
	char		*caller = pr_xfunction ? PR_GetString (pr_xfunction->s_name) : "", *model;
	vec3_t		center, from, hint, dir, start, end, f, right, u;
	woundkind_t	kind;

	if (!Hurts (targ, attacker) || inflictor == sv.edicts || damage <= 0)
		return;
	if (!strcmp (caller, "ApplyMultiDamage") || !strcmp (caller, "LightningDamage"))
		return;
	EdictCenter (targ, center);

	if (!strcmp (caller, "T_RadiusDamage"))
	{
		Shot (targ, inflictor->v.origin, center, center, NULL, WOUND_SCORCH, damage);
		return;
	}

	if (inflictor != attacker)
	{
		model = PR_GetString (inflictor->v.model);
		if (!strcmp (model, "progs/spike.mdl") || !strcmp (model, "progs/s_spike.mdl"))
			kind = WOUND_NAIL;
		else if (!strcmp (model, "progs/zom_gib.mdl"))
			kind = WOUND_PELLET;
		else
			kind = WOUND_BURN;
		VectorCopy (inflictor->v.velocity, dir);
		if (VectorNormalize (dir) == 0)
		{
			VectorSubtract (center, inflictor->v.origin, dir);
			if (VectorNormalize (dir) == 0)
				VectorSet (dir, 0, 0, -1);
		}
		// through the box it touched to the body inside
		VectorMA (inflictor->v.origin, -24, dir, start);
		VectorMA (inflictor->v.origin, 96, dir, end);
		Shot (targ, start, end, inflictor->v.origin, NULL, kind, damage);
		return;
	}

	if (!((int)attacker->v.flags & (FL_MONSTER | FL_CLIENT)))
		return;		// a trap's, a door's
	VectorAdd (attacker->v.origin, attacker->v.view_ofs, from);
	if (!strcmp (caller, "W_FireAxe") && PROG_TO_EDICT (pr_global_struct->trace_ent) == targ)
	{
		VectorCopy (pr_global_struct->trace_endpos, hint);
	}
	else
	{
		VectorCopy (center, hint);
	}
	VectorSubtract (hint, from, dir);
	if (VectorNormalize (dir) == 0)
		VectorSet (dir, 0, 0, -1);
	VectorMA (hint, 48, dir, end);
	AngleVectors ((int)attacker->v.flags & FL_CLIENT ? attacker->v.v_angle : attacker->v.angles, f, right, u);
	Shot (targ, from, end, hint, right, WOUND_CUT, damage);
}

/*
================
R_WoundsHook

QuakeC's functions as they're called (gl_ragdoll.c's Rag_FunctionHook):
hits, a player's body left behind (it goes to the body queue, which takes
its wounds) and a player's new life
================
*/
void R_WoundsHook (prhook_t hook)
{
	ddef_t		*def;
	edict_t		*q;
	wounded_t	*w;
	int			n;

	if (!sv.active)
		return;
	switch (hook)
	{
	case PRHOOK_T_DAMAGE:
		if (Shown () || Bleeds ())
			Damage (G_EDICT (OFS_PARM0), G_EDICT (OFS_PARM1), G_EDICT (OFS_PARM2), G_FLOAT (OFS_PARM3));
		break;

	case PRHOOK_COPYTOBODYQUE:
		def = ED_FindGlobal ("bodyque_head");
		if (!def)
			break;
		q = PROG_TO_EDICT (((int *)pr_globals)[def->ofs]);
		n = NUM_FOR_EDICT (q);
		FreeOwnedBy (n);
		while ((w = OwnedBy (NUM_FOR_EDICT (G_EDICT (OFS_PARM0)), NULL)) != NULL)
		{
			w->owner = n;
			w->player = false;		// lying still, as hurt as it was at the end
		}
		break;

	case PRHOOK_PUTCLIENTINSERVER:
		n = NUM_FOR_EDICT (PROG_TO_EDICT (pr_global_struct->self));
		FreeOwnedBy (n);
		if (n <= MAX_SCOREBOARD)
			lives[n]++;
		break;

	default:
		break;
	}
}

/*
================
R_WoundsTrace

Every QuakeC traceline, with what it hit (gl_ragdoll.c's Rag_TraceHook):
the shotgun's pellets, each where it ends, and the lightning's burns
================
*/
void R_WoundsTrace (float *start, float *end, edict_t *hit)
{
	char		*name;
	edict_t		*attacker;
	vec3_t		dir, s, e;
	woundkind_t	kind;
	float		damage;

	if (!sv.active || !pr_xfunction || !hit || hit == sv.edicts || !(Shown () || Bleeds ()))
		return;
	name = PR_GetString (pr_xfunction->s_name);
	if (!strcmp (name, "FireBullets"))
	{
		kind = WOUND_PELLET;
		damage = 4;
		attacker = PROG_TO_EDICT (pr_global_struct->self);
	}
	else if (!strcmp (name, "LightningDamage"))
	{
		// (p1, p2, from, damage)
		kind = WOUND_BURN;
		damage = pr_globals[pr_xfunction->parm_start + 7];
		attacker = PROG_TO_EDICT (((int *)pr_globals)[pr_xfunction->parm_start + 6]);
	}
	else
		return;
	if (!Hurts (hit, attacker))
		return;
	VectorSubtract (end, start, dir);
	if (VectorNormalize (dir) == 0)
		return;
	VectorMA (end, -12, dir, s);
	VectorMA (end, 48, dir, e);
	Shot (hit, s, e, end, NULL, kind, damage);
}

/*
=============================================================================

BLOOD

=============================================================================
*/

// which way the skin through a, b and c faces: out, toward org (where
// QuakeC put the blood, before the body); 0 if it's not a triangle
static void SkinFacing (float *a, float *b, float *c, vec3_t org, vec3_t out)
{
	vec3_t	ab, ac, d;

	VectorSubtract (b, a, ab);
	VectorSubtract (c, a, ac);
	CrossProduct (ab, ac, out);
	VectorSubtract (org, a, d);
	if (DotProduct (out, d) < 0)
		VectorInverse (out);
	VectorNormalize (out);
}

// a kept place on the body as it's drawn, and the skin's facing there
static void BleedPoint (bleed_t *bl, vec3_t *verts, vec3_t org, vec3_t out, vec3_t facing)
{
	aliashdr_t	*hdr = (aliashdr_t *)Mod_Extradata (bl->model);
	mtriangle_t	*t = (mtriangle_t *)((byte *)hdr + hdr->srctris) + bl->tri;
	int			k;

	VectorSet (out, 0, 0, 0);
	for (k=0 ; k<3 ; k++)
		VectorMA (out, bl->weight[k], verts[t->vertindex[k]], out);
	SkinFacing (verts[t->vertindex[0]], verts[t->vertindex[1]], verts[t->vertindex[2]], org, facing);
}

/*
================
NearestSkin

Where nothing says where the hits landed: the skin of the drawn body
nearest org, within reach, and its facing
================
*/
static qboolean NearestSkin (vec3_t org, vec3_t out, vec3_t facing)
{
	entity_t	*ent;
	aliashdr_t	*hdr;
	woundmodel_t	*wm;
	woundmesh_t	mesh;
	vec3_t		d, at;
	float		*a, *b, *c, dist, best = SKIN_REACH * SKIN_REACH;
	int			i, t;
	qboolean	found = false;

	for (i=1 ; i<cl.num_entities ; i++)
	{
		ent = &cl_entities[i];
		if (!ent->model || ent->model->type != mod_alias || ent->msgtime != cl.mtime[0])
			continue;
		hdr = (aliashdr_t *)Mod_Extradata (ent->model);
		VectorSubtract (org, ent->origin, d);
		if (Length (d) > hdr->boundingradius + SKIN_REACH)
			continue;
		if (!(wm = WoundModel (ent->model)) || !Rag_DrawnVerts (i, ent->model, drawn))
			continue;
		PoseMesh (&mesh, hdr, drawn);
		for (t=0 ; t<hdr->numtris ; t++)
		{
			if (wm->carried[t] || !TriCorners (&mesh, t, &a, &b, &c))
				continue;
			ClosestOnTriangle (org, a, b, c, at);
			VectorSubtract (at, org, d);
			dist = DotProduct (d, d);
			if (dist < best)
			{
				best = dist;
				VectorCopy (at, out);
				SkinFacing (a, b, c, org, facing);
				found = true;
			}
		}
	}
	return found;
}

/*
================
R_WoundsBlood

QuakeC's blood (SpawnBlood), of count particles: from the places the hits
it follows landed, shared among them, or from the nearest skin.  False if
it's to start where QuakeC put it.
================
*/
qboolean R_WoundsBlood (vec3_t org, vec3_t dir, int count)
{
	bleed_t		*bl, *found[MAX_BLEEDS];
	vec3_t		at[MAX_BLEEDS], facing[MAX_BLEEDS], d;
	model_t		*model = NULL;
	qboolean	isdrawn = false;
	int			i, n = 0, entnum = -1, share;

	if (!Bleeds () || count <= 0)
		return false;

	for (i=0 ; i<MAX_BLEEDS ; i++)
	{
		bl = &bleeds[i];
		if (!bl->time || realtime - bl->time > BLEED_TIME)
			continue;
		if (bl->entnum != entnum || bl->model != model)
		{
			entnum = bl->entnum;
			model = bl->model;
			isdrawn = Rag_DrawnVerts (entnum, model, drawn);
		}
		if (!isdrawn)
			continue;
		BleedPoint (bl, drawn, org, at[n], facing[n]);
		VectorSubtract (at[n], org, d);
		if (Length (d) > BLEED_REACH)
			continue;
		found[n++] = bl;
	}

	if (n)
	{
		share = max ((count + n - 1) / n, 2);
		for (i=0 ; i<n ; i++)
		{
			R_SkinBlood (at[i], facing[i], dir, share);
			found[i]->time = 0;
		}
		return true;
	}

	if (!NearestSkin (org, at[0], facing[0]))
		return false;
	R_SkinBlood (at[0], facing[0], dir, count);
	return true;
}

/*
=============================================================================

TO THE BODIES (gl_ragdoll.c)

=============================================================================
*/

// a body takes the living one's wounds as it dies: their handle, 0 none
int R_WoundsTake (int entnum, model_t *model)
{
	wounded_t	*w = OwnedBy (entnum, model);

	if (!w)
		return 0;
	w->held = true;		// its owner kept, for r_woundinfo
	if (w->player)
	{
		// as hurt as can be
		if (!w->hurt)
			BuildHurt (w);
		w->step = HURT_STEPS;
		w->player = false;
		DirtyAll (w);
	}
	return w->handle;
}

void R_WoundsDrop (int handle)
{
	wounded_t	*w = Find (handle);

	if (w)
		Free (w);
}

// a living entity's wounds while it shows this model, 0 none
int R_WoundsOf (int entnum, model_t *model)
{
	wounded_t	*w = OwnedBy (entnum, model);

	return w ? w->handle : 0;
}

/*
=============================================================================

DRAWING

=============================================================================
*/

// a layer's texel over what's under it
static void Over (float *rgb, float *cover, const byte *ink, int shade)
{
	int		index = ink[0], x;
	float	c = ink[1] / 255.0f, now, k;
	byte	*pal;

	if (!ink[1])
		return;
	if (index >= 64 && index < 80)
	{
		index += shade;
		index = index < 64 ? 64 : index > 79 ? 79 : index;
	}
	pal = host_basepal + index * 3;
	now = *cover + c - *cover * c;
	k = c / now;
	for (x=0 ; x<3 ; x++)
		rgb[x] += (pal[x] - rgb[x]) * k;
	*cover = now;
}

// what's changed, put together and sent: the hurt shown, then the hits
static void Send (wounded_t *w)
{
	int		slot = w - wounded, width = w->wm->width, height = w->wm->height;
	int		x, y, i, s, n2 = width * height * 2, shade = BloodShade ();
	float	rgb[3], cover;
	byte	*o;

	if (w->dirty[0] <= w->dirty[2])
		for (y=w->dirty[1] ; y<=w->dirty[3] ; y++)
			for (x=w->dirty[0] ; x<=w->dirty[2] ; x++)
			{
				i = y * width + x;
				rgb[0] = rgb[1] = rgb[2] = cover = 0;
				for (s=0 ; w->hurt && s<w->step ; s++)
					Over (rgb, &cover, w->hurt + s * n2 + i * 2, shade);
				Over (rgb, &cover, w->hits + i * 2, shade);
				o = w->pixels + i * 4;
				o[0] = rgb[0] * cover + 0.5f;
				o[1] = rgb[1] * cover + 0.5f;
				o[2] = rgb[2] * cover + 0.5f;
				o[3] = cover * 255 + 0.5f;
			}

	if (!woundtex[slot].texnum)
		woundtex[slot].texnum = texture_extension_number++;
	if (w->dirty[0] > w->dirty[2] && woundtex[slot].width == width && woundtex[slot].height == height
		&& woundtex[slot].filter == gl_filter_min)
		return;

	GL_SelectTexture (TEXTURE1_SGIS);
	GL_Bind (woundtex[slot].texnum);
	if (woundtex[slot].width != width || woundtex[slot].height != height)
	{
		glTexParameteri (GL_TEXTURE_2D, GL_GENERATE_MIPMAP, GL_TRUE);
		glTexImage2D (GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, w->pixels);
		woundtex[slot].width = width;
		woundtex[slot].height = height;
		woundtex[slot].filter = 0;
	}
	else if (w->dirty[0] <= w->dirty[2])
	{
		glPixelStorei (GL_UNPACK_ROW_LENGTH, width);
		glTexSubImage2D (GL_TEXTURE_2D, 0, w->dirty[0], w->dirty[1], w->dirty[2] - w->dirty[0] + 1,
			w->dirty[3] - w->dirty[1] + 1, GL_RGBA, GL_UNSIGNED_BYTE, w->pixels + (w->dirty[1] * width + w->dirty[0]) * 4);
		glPixelStorei (GL_UNPACK_ROW_LENGTH, 0);
	}
	if (woundtex[slot].filter != gl_filter_min)
	{
		// filtered as the skins are
		glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, gl_filter_min);
		glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, gl_filter_max);
		woundtex[slot].filter = gl_filter_min;
	}
	GL_SelectTexture (TEXTURE0_SGIS);
	w->dirty[0] = 1;
	w->dirty[2] = 0;
}

/*
================
R_WoundsBind

A model about to be drawn with the model shader: its wounds, or none
================
*/
void R_WoundsBind (int handle)
{
	wounded_t	*w = Find (handle);

	if (!w || !Shown () || (!w->marked && !(w->hurt && w->step)))
	{
		GLSL_SetModelWounds (0);
		return;
	}
	Send (w);
	GLSL_SetModelWounds (woundtex[w - wounded].texnum);
}

/*
================
R_WoundsFrame

Before the frame is drawn: wounds whose owner has gone go too, and each
player's hurt follows their health
================
*/
void R_WoundsFrame (void)
{
	wounded_t	*w;
	edict_t		*e;
	model_t		*model;
	int			i, step;

	if (BloodShade () != shadesent)
	{
		shadesent = BloodShade ();
		for (i=0 ; i<MAX_WOUNDED ; i++)
			if (wounded[i].handle)
				DirtyAll (&wounded[i]);
	}
	if (!sv.active)
		return;

	for (i=0 ; i<MAX_WOUNDED ; i++)
	{
		w = &wounded[i];
		if (w->handle && !w->held && (w->owner >= sv.num_edicts || EDICT_NUM (w->owner)->free))
			Free (w);
	}

	for (i=1 ; i<=svs.maxclients ; i++)
	{
		e = EDICT_NUM (i);
		if (!svs.clients[i-1].active || e->free)
			continue;
		step = (int)e->v.modelindex;
		if (step <= 0 || step >= MAX_MODELS || !(model = sv.models[step]) || model->type != mod_alias)
			continue;
		w = OwnedBy (i, model);
		step = StepFor (e->v.health);
		if (!w)
		{
			if (!step || e->v.health <= 0 || !Shown () || !WoundModel (model))
				continue;
			w = New (i, model, WoundModel (model));
		}
		if (!w->player)
			continue;
		Heal (w, e->v.health);
		if (step && !w->hurt)
			BuildHurt (w);
		if (step != w->step)
		{
			w->step = step;
			DirtyAll (w);
		}
	}
}

void R_WoundsNewMap (void)
{
	int		i;

	for (i=0 ; i<MAX_WOUNDED ; i++)
		Free (&wounded[i]);
	memset (lives, 0, sizeof(lives));
}

/*
================
R_WoundInfo_f

The bodies marked, and each model's skin: how much of what its mesh
covers is kept off, for being in two places or carried
================
*/
static void R_WoundInfo_f (void)
{
	woundmodel_t	*wm;
	wounded_t	*w;
	int			i, j, n, hits, carried;

	for (i=0 ; i<numwoundmodels ; i++)
	{
		wm = &woundmodels[i];
		if (!wm->model)
			continue;
		for (j=carried=0 ; j<wm->width * wm->height ; j++)
			if (wm->keepoff[j] & 1)
				carried++;
		Con_Printf ("%s: %ix%i, %i texels covered, %.1f%% in two places, %i carried\n", wm->name,
			wm->width, wm->height, wm->covered, wm->covered ? 100.0f * wm->shared / wm->covered : 0, carried);
	}
	for (i=n=0 ; i<MAX_WOUNDED ; i++)
	{
		w = &wounded[i];
		if (!w->handle)
			continue;
		for (j=hits=0 ; j<w->wm->width * w->wm->height ; j++)
			if (w->hits[j*2 + 1])
				hits++;
		Con_Printf ("%2i: %s, %s %i, %i texels hit, hurt %i of %i\n", i, w->model->name,
			w->held ? "a body's, was" : "on entity", w->owner, hits, w->step, HURT_STEPS);
		n++;
	}
	Con_Printf ("%i bodies marked\n", n);
}

void R_WoundsInit (void)
{
	Cvar_RegisterVariable (&r_wounds);
	Cmd_AddCommand ("r_woundinfo", R_WoundInfo_f);
}
