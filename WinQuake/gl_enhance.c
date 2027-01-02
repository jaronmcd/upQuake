/*
Copyright (C) 1996-1997 Id Software, Inc.
Copyright (C) 2026 the upQuake developers
Modified by the upQuake developers on 2026-12-29 and 2026-12-30.
Modified 2026-12-18 for enhanced lighting.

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
// gl_enhance.c -- enhanced lighting baked from the map's own lights
//
// Lights taken from the map's own data are baked at map load into linear
// RGB lightmaps, traced against the BSP for shadows, and the world shader
// lays them over Quake's light:
//
//   colour = mix (albedo * glowing, classic, r_baked) + albedo * light
//
// The lights, and the colour each takes, follow these rules:
//  - light entities, except those the compiler baked from surfaces, sun
//    keys or delay formulas other than linear; a light beside a lamp
//    texture, a glowing wall or a lava pool takes that colour
//  - clusters of fullbright texels (palette 224-255) as glowing-wall lights
//  - lava and slime pools, lava pulsing with its waves
//  - sunlight and skylight in the sky texture's colour
//
// Each kind of light bakes into its own light style, so its cvar can scale
// it every frame through the same machinery as Quake's flickering lights.

#include <SDL.h>
#include <ctype.h>

#include "quakedef.h"

// expression forms, safe in an unbraced if/else (mathlib's are blocks)
#define	VectorClear(v)		((v)[0]=(v)[1]=(v)[2]=0)
#define	VectorSet(v,x,y,z)	((v)[0]=(x),(v)[1]=(y),(v)[2]=(z))
#define	VectorNegate(a,b)	((b)[0]=-(a)[0],(b)[1]=-(a)[1],(b)[2]=-(a)[2])
#undef	VectorCopy
#undef	VectorAdd
#undef	VectorSubtract
#define	VectorCopy(a,b)		((b)[0]=(a)[0],(b)[1]=(a)[1],(b)[2]=(a)[2])
#define	VectorAdd(a,b,c)	((c)[0]=(a)[0]+(b)[0],(c)[1]=(a)[1]+(b)[1],(c)[2]=(a)[2]+(b)[2])
#define	VectorSubtract(a,b,c)	((c)[0]=(a)[0]-(b)[0],(c)[1]=(a)[1]-(b)[1],(c)[2]=(a)[2]-(b)[2])
#undef	min
#undef	max
#define	min(a,b)			((a) < (b) ? (a) : (b))
#define	max(a,b)			((a) > (b) ? (a) : (b))
#define	bound(lo,x,hi)		((x) < (lo) ? (lo) : (x) > (hi) ? (hi) : (x))

cvar_t	r_enhancedlighting = {"r_enhancedlighting", "1", true};	// enhanced lighting on/off
cvar_t	r_maplights = {"r_maplights", "0.5", true};		// map light entities
cvar_t	r_baked = {"r_baked", "0.4", true};		// how much of Quake's own light stays
cvar_t	r_bakedquake2 = {"r_bakedquake2", "0.6", true};	// ...of a Quake II map's
cvar_t	r_contrast = {"r_contrast", "1.2", true};	// deepens the darks
cvar_t	r_fireflicker = {"r_fireflicker", "1", true};
cvar_t	r_lamphue = {"r_lamphue", "0.6", true};	// lights take their lamp's colour (rebakes)
cvar_t	r_walltint = {"r_walltint", "1", true};	// ...and a little of their walls' (rebakes)
cvar_t	r_glowlights = {"r_glowlights", "1", true};			// light thrown by glowing walls
cvar_t	r_lavalight = {"r_lavalight", "1", true};
cvar_t	r_slimelight = {"r_slimelight", "1", true};
cvar_t	r_sun = {"r_sun", "0.8", true};
cvar_t	r_skylight = {"r_skylight", "1", true};
cvar_t	r_bounce = {"r_bounce", "0.5", true};		// light bounced once off the walls
cvar_t	r_bouncemovers = {"r_bouncemovers", "1", true};	// ...and off doors and lifts, where they are (rebakes)
cvar_t	r_pixellight = {"r_pixellight", "1", true};	// each texel shading as one, its centre's (0-1)
cvar_t	r_modellight = {"r_modellight", "1", true};	// models lit by the lights round them, each side its own (0: by the floor's)
cvar_t	r_modelblend = {"r_modelblend", "1", true};	// that light changing smoothly as they move (0: a step every PROBE_MOVE units)

// light styles beyond the map's 64, one per kind of baked light
#define	STYLE_GLOW		64
#define	STYLE_SUN		65
#define	STYLE_SKY		66
#define	STYLE_SLIME		67
#define	STYLE_LAVA		68		// ...STYLE_LAVA + NUM_LAVA_GROUPS - 1
#define	NUM_LAVA_GROUPS	16
#define	STYLE_BOUNCE	84
#define STYLE_PANEL     85      // one multiplier per animated emissive sequence, 255 ends a style list
#define	SKY_GIVES		6.0f	// a whole sky's light, by its colour
#define	SKY_MOST		1.6f	// ...and what one of Quake II's gives at most
#define	SKY_LIGHT_STEPS	64		// relative positions of the two sky layers

float	enh_stylescale[256];	// what each style multiplies its samples by this frame

typedef struct
{
	vec3_t	origin;
	vec3_t	color;			// linear
	float	intensity;
	qboolean fire, tintfire;
	float	phase;
	vec3_t	firecolor;		// current flame colour, before intensity and lightstyle
	float	radius;
	float	exponent;		// falloff (1 - (d/r)^2)^exponent
	int		style;
	qboolean	spot;
	vec3_t	spotdir;
	float	cosouter, cosinner;
	char	*source;		// for r_lightinfo: where the colour came from
	char	lamptex[16];	// ...and the texture that decided it
} elight_t;

#define	MAX_ELIGHTS		4096
static elight_t	elights[MAX_ELIGHTS];
static int		num_elights;
static int		num_maplights, num_glowlights, num_poollights;

// lava pulse phase per group: texture coordinates of its first light
static float	lava_s[NUM_LAVA_GROUPS], lava_t[NUM_LAVA_GROUPS];
static int		num_lava_groups;

typedef enum {TEX_WALL, TEX_LAMP, TEX_LAVA, TEX_SLIME, TEX_LIQUID, TEX_SKY} texkind_t;

typedef struct
{
	texkind_t	kind;
	vec3_t		mean;		// linear mean colour of mip 0
	vec3_t		diffuse;	// material without emissive pixels
	vec3_t		*patches;	// mean diffuse colour per 16x16 texels
	float		emission;	// mean linear luminance of fullbrights over the whole frame
	float		fbshare;	// fraction of texels that are fullbright
} etexture_t;

static etexture_t	*etextures;		// per cl.worldmodel->textures[]
static int			*surf_etex;		// world surface -> etextures index

static vec3_t	palette_linear[256];
static vec3_t	palette_quake2[256];	// ...and Quake II's, for its maps' textures
static vec3_t	map_wall_hue;
static vec3_t	sky_color;			// linear mean of the sky texture or cube
static float	sky_exposure[SKY_LIGHT_STEPS];
static qboolean sky_uses_box;
static vec3_t	box_color;			// ...the cube's, as it was baked
static qboolean	map_has_sky;
static vec3_t	sun_dir;			// toward the sun
static vec3_t	sun_color;
static float	sun_strength;

static float	*sample_pool;		// every surface's enh_samples
static float	*dir_pool;			// and enh_dir
static float	*point_pool;		// and enh_points
static unsigned short	*seen_pool;	// and enh_seen
static GLuint	dirtex[LIGHTMAP_BLOCKS];	// where the bake's light comes from, beside each lightmap block
static float	baked_lamphue = -1, baked_walltint = -1;
static int		baked_bouncemovers = -1;
static float	baked_gain = 1;		// what brings a Quake II map's bake to its own light's brightness (MatchLight)
static qboolean	enhanced_was_on;
static qboolean	bake_pending;		// the map's bake, put off at sign-on (E_Signon)

/*
=============================================================================

HELPERS

=============================================================================
*/

static float SRGBToLinear (float c)
{
	if (c <= 0.04045f)
		return c / 12.92f;
	return powf ((c + 0.055f) / 1.055f, 2.4f);
}

static float Luminance (vec3_t c)
{
	return 0.3f * c[0] + 0.59f * c[1] + 0.11f * c[2];
}

static void VectorHue (vec3_t in, vec3_t out)
{
	float	m;

	m = max (in[0], max (in[1], in[2]));
	if (m <= 0)
	{
		VectorClear (out);
		return;
	}
	VectorScale (in, 1.0f / m, out);
}

static void VectorLerp (vec3_t a, float f, vec3_t b, vec3_t out)
{
	out[0] = a[0] + (b[0] - a[0]) * f;
	out[1] = a[1] + (b[1] - a[1]) * f;
	out[2] = a[2] + (b[2] - a[2]) * f;
}

static void ClearBounds (vec3_t mins, vec3_t maxs)
{
	VectorSet (mins, 1e9, 1e9, 1e9);
	VectorSet (maxs, -1e9, -1e9, -1e9);
}

static void AddPointToBounds (vec3_t p, vec3_t mins, vec3_t maxs)
{
	int		i;

	for (i=0 ; i<3 ; i++)
	{
		mins[i] = min (mins[i], p[i]);
		maxs[i] = max (maxs[i], p[i]);
	}
}

static int PointContents (vec3_t p)
{
	return Mod_PointInLeaf (p, cl.worldmodel)->contents;
}

static byte *TexturePixels (texture_t *tx)
{
	return (byte *)tx + tx->offsets[0];
}

// a texture's colours as light, and which of them glow: Quake II has none
// that do, its lamps are whole faces (TEX_GLOWS)
static vec3_t *PaletteOf (texture_t *tx)
{
	return tx->foreign ? palette_quake2 : palette_linear;
}

static qboolean Glows (texture_t *tx, byte p)
{
	return !tx->foreign && p >= 224;
}

static byte TexelAt (texture_t *tx, int s, int t)
{
	s %= (int)tx->width;
	if (s < 0)
		s += tx->width;
	t %= (int)tx->height;
	if (t < 0)
		t += tx->height;
	return TexturePixels (tx)[t * tx->width + s];
}

/*
=============================================================================

TRACING

A ray stops where it enters a solid leaf, which is exact.  The faces on the
node plane it crossed there say what it hit.  Water, slime and lava let
light through, as does Quake II's glass, whose leafs are solid but not the
first, as its walls all are; sky is reported so the sun and skylight can
look for it.

=============================================================================
*/

#define	TR_EMPTY	0
#define	TR_SOLID	1
#define	TR_SKY		2
#define	TR_LAVA		3		// only when asked to stop there (stoplava)

typedef struct
{
	qboolean	hit;
	vec3_t		point;
	mnode_t		*node;
	int			side;		// 1 if the ray came from the plane's back
	qboolean	stoplava;	// lava ends the ray: what's under it can't be seen
	qboolean	stoppools;	// lamp colour samples lava and slime at the surface
} etrace_t;

static int RecursiveTrace (mnode_t *node, vec3_t start, vec3_t end, etrace_t *tr)
{
	float		front, back, frac;
	int			side, r;
	vec3_t		mid;
	mplane_t	*plane;

	if (node->contents < 0)
	{
		if (node->contents == CONTENTS_SOLID)
			return cl.worldmodel->brushes && (mleaf_t *)node != cl.worldmodel->leafs ? TR_EMPTY : TR_SOLID;
		if (node->contents == CONTENTS_SKY)
			return TR_SKY;
		if (tr->stoppools && (node->contents == CONTENTS_LAVA || node->contents == CONTENTS_SLIME))
			return TR_SOLID;
		if (node->contents == CONTENTS_LAVA && tr->stoplava)
			return TR_LAVA;
		return TR_EMPTY;
	}

	plane = node->plane;
	if (plane->type < 3)
	{
		front = start[plane->type] - plane->dist;
		back = end[plane->type] - plane->dist;
	}
	else
	{
		front = DotProduct (start, plane->normal) - plane->dist;
		back = DotProduct (end, plane->normal) - plane->dist;
	}

	if (front >= 0 && back >= 0)
		return RecursiveTrace (node->children[0], start, end, tr);
	if (front < 0 && back < 0)
		return RecursiveTrace (node->children[1], start, end, tr);

	side = front < 0;
	frac = front / (front - back);
	mid[0] = start[0] + (end[0] - start[0]) * frac;
	mid[1] = start[1] + (end[1] - start[1]) * frac;
	mid[2] = start[2] + (end[2] - start[2]) * frac;

	r = RecursiveTrace (node->children[side], start, mid, tr);
	if (r != TR_EMPTY)
		return r;

	r = RecursiveTrace (node->children[!side], mid, end, tr);
	if (r != TR_EMPTY && !tr->hit)
	{
		// the deepest crossing into the far side is where it entered
		tr->hit = true;
		VectorCopy (mid, tr->point);
		tr->node = node;
		tr->side = side;
	}
	return r;
}

static int Trace (vec3_t start, vec3_t end, etrace_t *tr)
{
	memset (tr, 0, sizeof(*tr));
	return RecursiveTrace (cl.worldmodel->nodes, start, end, tr);
}

// as Trace, but lava stops it as a wall would
static int TraceToLava (vec3_t start, vec3_t end, etrace_t *tr)
{
	memset (tr, 0, sizeof(*tr));
	tr->stoplava = true;
	return RecursiveTrace (cl.worldmodel->nodes, start, end, tr);
}

/*
================
Brush entities where they start

Doors closed, platforms where they wait: from the baselines the server
sends, the bake's rays stop at them as at the world, so a closed trap's
floor covers its lava.  Only the shapes the server draws (triggers send
none), excluding trains, which never rest.  A surface's
own brush entity doesn't block it.
================
*/
typedef struct
{
	mnode_t	*head;			// its own tree among the world's nodes
	brushpose_t pose;
	vec3_t	mins, maxs;
	int		submodel;
	int		entnum;
} blocker_t;

#define	MAX_BLOCKERS	256
static blocker_t	blockers[MAX_BLOCKERS];
static int			numblockers;
static int			*surfowner;		// per world surface: its submodel, 0 the world's

// Match the brush renderer: local Y points opposite Quake's right vector.
// Keep the basis in the snapshot so worker rays never read live entities.
void E_BrushPose (brushpose_t *pose, vec3_t origin, vec3_t angles)
{
	VectorCopy (origin, pose->origin);
	VectorCopy (angles, pose->angles);
	pose->rotated = !VectorCompare (angles, vec3_origin);
	if (pose->rotated)
	{
		AngleVectors (angles, pose->axis[0], pose->axis[1], pose->axis[2]);
		VectorNegate (pose->axis[1], pose->axis[1]);
	}
}

void E_BrushRotate (brushpose_t *pose, vec3_t v)
{
	vec3_t local;
	int i;

	if (!pose->rotated)
		return;
	VectorCopy (v, local);
	for (i=0 ; i<3 ; i++)
		v[i] = local[0]*pose->axis[0][i] + local[1]*pose->axis[1][i] + local[2]*pose->axis[2][i];
}

void E_BrushPoint (brushpose_t *pose, vec3_t local, vec3_t world)
{
	VectorCopy (local, world);
	E_BrushRotate (pose, world);
	VectorAdd (world, pose->origin, world);
}

void E_BrushLocal (brushpose_t *pose, vec3_t world, vec3_t local)
{
	vec3_t d;
	int i;

	if (!pose->rotated)
	{
		VectorSubtract (world, pose->origin, local);
		return;
	}
	VectorSubtract (world, pose->origin, d);
	for (i=0 ; i<3 ; i++)
		local[i] = DotProduct (d, pose->axis[i]);
}

static void SetBlocker (blocker_t *b, model_t *w, int sub, int entnum, vec3_t origin, vec3_t angles)
{
	dmodel_t *m = &w->submodels[sub];
	int i, j;

	b->head = w->nodes + m->headnode[0];
	b->submodel = sub;
	b->entnum = entnum;
	E_BrushPose (&b->pose, origin, angles);
	if (!b->pose.rotated)
	{
		VectorAdd (m->mins, origin, b->mins);
		VectorAdd (m->maxs, origin, b->maxs);
		return;
	}
	// Project each local interval onto the world axes for a tight ray test.
	VectorCopy (origin, b->mins);
	VectorCopy (origin, b->maxs);
	for (i=0 ; i<3 ; i++)
		for (j=0 ; j<3 ; j++)
		{
			float a = b->pose.axis[i][j] * m->mins[i];
			float z = b->pose.axis[i][j] * m->maxs[i];
			b->mins[j] += min (a, z);
			b->maxs[j] += max (a, z);
		}
}

static qboolean SegmentMeetsBox (vec3_t a, vec3_t b, vec3_t mins, vec3_t maxs)
{
	float	t0 = 0, t1 = 1, d, ta, tb, t;
	int		i;

	for (i=0 ; i<3 ; i++)
	{
		d = b[i] - a[i];
		if (fabs (d) < 1e-6f)
		{
			if (a[i] < mins[i] - 1 || a[i] > maxs[i] + 1)
				return false;
			continue;
		}
		ta = (mins[i] - 1 - a[i]) / d;
		tb = (maxs[i] + 1 - a[i]) / d;
		if (ta > tb)
		{
			t = ta;
			ta = tb;
			tb = t;
		}
		t0 = max (t0, ta);
		t1 = min (t1, tb);
		if (t0 > t1)
			return false;
	}
	return true;
}

static qboolean BlockedBy (vec3_t start, vec3_t end, int skip, blocker_t *list, int count)
{
	blocker_t	*b;
	vec3_t		s, e;
	etrace_t	tr;
	int			i;

	for (i=0, b=list ; i<count ; i++, b++)
	{
		if (b->submodel == skip || !SegmentMeetsBox (start, end, b->mins, b->maxs))
			continue;
		E_BrushLocal (&b->pose, start, s);
		E_BrushLocal (&b->pose, end, e);
		memset (&tr, 0, sizeof(tr));
		if (RecursiveTrace (b->head, s, e, &tr) == TR_SOLID)
			return true;
	}
	return false;
}

static qboolean Blocked (vec3_t start, vec3_t end, int skip)
{
	return BlockedBy (start, end, skip, blockers, numblockers);
}

typedef struct brushbounce_s
{
	vec3_t	origin, angles, target, shown;
	float	mix;
	double	updated;
} brushbounce_t;

static void FindMovers (byte *moving, int count);

static void GatherBlockers (void)
{
	model_t		*w = cl.worldmodel, *m;
	entity_state_t	*base;
	blocker_t	*b;
	byte		*moving;
	int			i, j, sub;

	numblockers = 0;
	free (surfowner);
	surfowner = NULL;
	if (!w)
		return;
	surfowner = calloc (w->numsurfaces, sizeof(int));
	if (surfowner)
	{
		brushbounce_t *faces;
		int count = 0;

		for (j=1 ; j<w->numsubmodels ; j++)
			for (i=0 ; i<w->submodels[j].numfaces ; i++)
				if (w->submodels[j].firstface + i < w->numsurfaces)
					surfowner[w->submodels[j].firstface + i] = j;

		// Only inline models need filter history. Keep it across rebakes.
		for (i=0 ; i<w->numsurfaces ; i++)
			if (surfowner[i] && !w->surfaces[i].brushbounce)
				count++;
		if (count)
		{
			faces = Hunk_AllocName (count * sizeof(*faces), "brushlit");
			for (i=0 ; i<w->numsurfaces ; i++)
				if (surfowner[i] && !w->surfaces[i].brushbounce)
					w->surfaces[i].brushbounce = faces++;
		}
	}

	moving = calloc (w->numsubmodels, 1);
	if (moving && w->entities)
		FindMovers (moving, w->numsubmodels);
	for (i=1 ; i<MAX_EDICTS && numblockers<MAX_BLOCKERS ; i++)
	{
		base = &cl_entities[i].baseline;
		if (!base->modelindex || base->modelindex >= MAX_MODELS)
			continue;
		m = cl.model_precache[base->modelindex];
		if (!m || m->type != mod_brush || m->name[0] != '*')
			continue;
		sub = atoi (m->name + 1);
		if (sub <= 0 || sub >= w->numsubmodels || (moving && moving[sub]))
			continue;
		b = &blockers[numblockers++];
		SetBlocker (b, w, sub, i, base->origin, base->angles);
	}
	free (moving);
}

static int OwnerOf (msurface_t *surf)
{
	int		i = surf - cl.worldmodel->surfaces;

	return surfowner && i >= 0 && i < cl.worldmodel->numsurfaces ? surfowner[i] : 0;
}

static qboolean Visible (vec3_t start, vec3_t end, int skip)
{
	etrace_t	tr;

	return Trace (start, end, &tr) == TR_EMPTY && !Blocked (start, end, skip);
}

// whether the bake's light would get from one point to another: for the
// light in the water (gl_waterlight.c)
qboolean E_Visible (vec3_t start, vec3_t end)
{
	return cl.worldmodel && Visible (start, end, -1);
}

/*
================
SurfaceAtHit

The face on the crossed node plane, facing the ray, whose texture extents
hold the point.  Also returns the texture coordinates there.
================
*/
static msurface_t *SurfaceAtHit (etrace_t *tr, float *s_out, float *t_out)
{
	msurface_t	*surf;
	mtexinfo_t	*tex;
	float		s, t;
	int			i;

	if (!tr->hit || !tr->node)
		return NULL;

	surf = cl.worldmodel->surfaces + tr->node->firstsurface;
	for (i=0 ; i<tr->node->numsurfaces ; i++, surf++)
	{
		if (!!(surf->flags & SURF_PLANEBACK) != tr->side)
			continue;
		tex = surf->texinfo;
		s = DotProduct (tr->point, tex->vecs[0]) + tex->vecs[0][3];
		t = DotProduct (tr->point, tex->vecs[1]) + tex->vecs[1][3];
		if (s < surf->texturemins[0] || t < surf->texturemins[1])
			continue;
		if (s > surf->texturemins[0] + surf->extents[0] || t > surf->texturemins[1] + surf->extents[1])
			continue;
		*s_out = s;
		*t_out = t;
		return surf;
	}
	return NULL;
}

// whether a ray reaches the sky: a sky leaf, or a sky face where it
// stops (some compilers make what's behind the sky solid)
static qboolean SeesSky (vec3_t start, vec3_t end, int skip)
{
	etrace_t	tr;
	msurface_t	*surf;
	float		s, t;

	switch (Trace (start, end, &tr))
	{
	case TR_SKY:
		break;
	case TR_SOLID:
		surf = SurfaceAtHit (&tr, &s, &t);
		if (surf && (surf->flags & SURF_DRAWSKY))
			break;
		return false;
	default:
		return false;
	}
	return !Blocked (start, tr.hit ? tr.point : end, skip);
}

/*
=============================================================================

FACES AND TEXTURES

=============================================================================
*/

#define	MAX_POLY_VERTS	64

int E_FacePolygon (msurface_t *surf, vec3_t *verts)
{
	model_t	*m = cl.worldmodel;
	int		i, e, n;

	n = min (surf->numedges, MAX_POLY_VERTS);
	for (i=0 ; i<n ; i++)
	{
		e = m->surfedges[surf->firstedge + i];
		if (e >= 0)
			VectorCopy (m->vertexes[m->edges[e].v[0]].position, verts[i]);
		else
			VectorCopy (m->vertexes[m->edges[-e].v[1]].position, verts[i]);
	}
	return n;
}

static float FaceArea (vec3_t *verts, int n, vec3_t centroid)
{
	vec3_t	a, b, c, tc;
	float	area, total;
	int		i;

	total = 0;
	VectorClear (centroid);
	for (i=1 ; i<n-1 ; i++)
	{
		VectorSubtract (verts[i], verts[0], a);
		VectorSubtract (verts[i+1], verts[0], b);
		CrossProduct (a, b, c);
		area = 0.5f * Length (c);
		total += area;
		VectorAdd (verts[0], verts[i], tc);
		VectorAdd (tc, verts[i+1], tc);
		VectorMA (centroid, area / 3.0f, tc, centroid);
	}
	if (total > 0)
		VectorScale (centroid, 1.0f / total, centroid);
	else if (n)
		VectorCopy (verts[0], centroid);
	return total;
}

static void FaceNormal (msurface_t *surf, vec3_t normal)
{
	if (surf->flags & SURF_PLANEBACK)
		VectorNegate (surf->plane->normal, normal);
	else
		VectorCopy (surf->plane->normal, normal);
}

/*
================
TexturePoint

World point on a face's plane at texture coordinates (s, t)
================
*/
static void TexturePoint (msurface_t *surf, float s, float t, vec3_t out)
{
	float	*S = surf->texinfo->vecs[0], *T = surf->texinfo->vecs[1];
	float	*N = surf->plane->normal;
	float	r0 = s - S[3], r1 = t - T[3], r2 = surf->plane->dist;
	vec3_t	c0, c1, c2;
	float	det;

	// Cramer's rule on the rows S, T, N
	CrossProduct (T, N, c0);
	CrossProduct (N, S, c1);
	CrossProduct (S, T, c2);
	det = DotProduct (S, c0);
	if (fabs (det) < 1e-6f)
	{
		VectorClear (out);
		return;
	}
	out[0] = (r0 * c0[0] + r1 * c1[0] + r2 * c2[0]) / det;
	out[1] = (r0 * c0[1] + r1 * c1[1] + r2 * c2[1]) / det;
	out[2] = (r0 * c0[2] + r1 * c1[2] + r2 * c2[2]) / det;
}

static qboolean PointInTexturePolygon (float (*st)[2], int n, float s, float t)
{
	int		i, j;
	float	cross, sign = 0;

	// faces are convex: the point is inside if it's on the same side of
	// every edge
	for (i=0, j=n-1 ; i<n ; j=i++)
	{
		cross = (st[i][0] - st[j][0]) * (t - st[j][1]) - (st[i][1] - st[j][1]) * (s - st[j][0]);
		if (cross == 0)
			continue;
		if (sign == 0)
			sign = cross;
		else if ((cross > 0) != (sign > 0))
			return false;
	}
	return true;
}

// Keep local material colour for reflected light. A panel's glowing
// pixels already emit light of their own. Fill those and fence holes
// from the rest of the material instead of reflecting their palette hue.
static void AnalyzeDiffuse (texture_t *tx, etexture_t *et)
{
	int x, y, i, n, count = 0, across = tx->width / 16;
	byte *pix = TexturePixels (tx);
	vec3_t sum, *palette = PaletteOf (tx);
	float *patch;

	n = tx->width * tx->height;
	VectorClear (sum);
	for (i=0 ; i<n ; i++)
		if (!Glows (tx, pix[i]))
		{
			VectorAdd (sum, palette[pix[i]], sum);
			count++;
		}
	if (!count)
		return;
	VectorScale (sum, 1.0f / count, et->diffuse);
	et->patches = Hunk_AllocName (across * (tx->height / 16) * sizeof(vec3_t), "reflect");
	for (y=0 ; y<tx->height ; y++)
		for (x=0 ; x<tx->width ; x++)
		{
			byte p = pix[y * tx->width + x];
			patch = et->patches[(y / 16) * across + x / 16];
			VectorMA (patch, 1.0f / 256, Glows (tx, p) ? et->diffuse : palette[p], patch);
		}
}

static void AnalyzeTextures (void)
{
	model_t		*m = cl.worldmodel;
	texture_t	*tx;
	etexture_t	*et;
	char		name[16];
	byte		*pix, p;
	int			i, j, n, nfb;
	vec3_t		sum, *palette;
	const byte	*foreign = MapSource_Palette ();

	for (i=0 ; i<256 && m->brushes && foreign ; i++)
		for (j=0 ; j<3 ; j++)
			palette_quake2[i][j] = SRGBToLinear (foreign[i*3+j] / 255.0f);
	etextures = Hunk_AllocName (m->numtextures * sizeof(*etextures), "enhtex");

	for (i=0 ; i<m->numtextures ; i++)
	{
		tx = m->textures[i];
		et = &etextures[i];
		if (!tx)
			continue;

		// lowercase, without an animation's +N prefix
		Q_strncpy (name, tx->name[0] == '+' && tx->name[1] ? tx->name + 2 : tx->name, sizeof(name) - 1);
		name[sizeof(name) - 1] = 0;
		for (j=0 ; name[j] ; j++)
			name[j] = tolower (name[j]);

		if (!Q_strncmp (name, "sky", 3))
			et->kind = TEX_SKY;
		else if (name[0] == '*')
			et->kind = strstr (name, "lava") ? TEX_LAVA : strstr (name, "slime") ? TEX_SLIME : TEX_LIQUID;
		else if (!Q_strncmp (name, "light", 5) || !Q_strncmp (name, "tlight", 6)
			|| !Q_strncmp (name, "window", 6) || !Q_strncmp (name, "wizwin", 6))
			et->kind = TEX_LAMP;
		else
			et->kind = TEX_WALL;

		n = tx->width * tx->height;
		pix = TexturePixels (tx);
		palette = PaletteOf (tx);
		VectorClear (sum);
		et->emission = 0;
		nfb = 0;
		for (j=0 ; j<n ; j++)
		{
			p = pix[j];
			VectorAdd (sum, palette[p], sum);
			if (Glows (tx, p) && !(tx->fence && p == 255))
			{
				nfb++;
				et->emission += 0.30f * palette_linear[p][0] + 0.59f * palette_linear[p][1] + 0.11f * palette_linear[p][2];
			}
		}
		et->emission /= n;
		VectorScale (sum, 1.0f / n, et->mean);
		if (et->kind == TEX_WALL || et->kind == TEX_LAMP)
			AnalyzeDiffuse (tx, et);
		et->fbshare = (et->kind == TEX_WALL || et->kind == TEX_LAMP) ? (float)nfb / n : 0;

		// slime reads as bright green when it is green at all
		if (et->kind == TEX_SLIME && et->mean[1] > 0 && et->mean[1] >= et->mean[2]
			&& et->mean[1] >= 0.5f * et->mean[0])
			VectorSet (et->mean, 0.2f, 1.0f, 0.1f);
	}

	surf_etex = Hunk_AllocName (m->numsurfaces * sizeof(*surf_etex), "enhtex");
	for (i=0 ; i<m->numsurfaces ; i++)
	{
		tx = m->surfaces[i].texinfo->texture;
		for (j=0 ; j<m->numtextures ; j++)
			if (m->textures[j] == tx)
				break;
		surf_etex[i] = j < m->numtextures ? j : 0;
	}
}

static qboolean SelfLit (msurface_t *surf)
{
	return cl.worldmodel->brushes && surf->texinfo->flags & TEX_GLOWS;
}

static etexture_t *SurfTexture (msurface_t *surf)
{
	return &etextures[surf_etex[surf - cl.worldmodel->surfaces]];
}

// Blend a local sample with the material mean to limit noise between
// adjacent bounce rays. The bake and dynamic flashes use the same colours.
static void ReflectedColour (msurface_t *surf, float s, float t, vec3_t out)
{
	etexture_t *et = SurfTexture (surf);
	texture_t *tx = surf->texinfo->texture;
	int x, y;
	float amount;

	if (!et->patches || baked_lamphue <= 0 || tx == r_notexture_mip)
	{
		VectorCopy (et->mean, out);
		return;
	}
	x = (int)floorf (s) % (int)tx->width;
	y = (int)floorf (t) % (int)tx->height;
	if (x < 0) x += tx->width;
	if (y < 0) y += tx->height;
	amount = fminf (0.6f, 0.5f * baked_lamphue);
	VectorLerp (et->diffuse, amount, et->patches[(y / 16) * (tx->width / 16) + x / 16], out);
	// Increase local colour separation at constant luminance. Limit the
	// shared gain before any channel would leave the reflectance range.
	float grey = 0.30f * out[0] + 0.59f * out[1] + 0.11f * out[2];
	float gain = 1.0f + 0.35f * amount;
	for (int i=0 ; i<3 ; i++)
	{
		float d = out[i] - grey;
		if (d < 0) gain = fminf (gain, grey / -d);
		if (d > 0) gain = fminf (gain, (1 - grey) / d);
	}
	for (int i=0 ; i<3 ; i++)
		out[i] = grey + gain * (out[i] - grey);
}

/*
================
MapWallHue

Area-weighted mean colour of all ordinary walls
================
*/
static void MapWallHue (void)
{
	model_t		*m = cl.worldmodel;
	msurface_t	*surf;
	etexture_t	*et;
	vec3_t		verts[MAX_POLY_VERTS], centroid, sum;
	float		area;
	int			i, n;

	VectorClear (sum);
	for (i=0, surf=m->surfaces ; i<m->nummodelsurfaces ; i++, surf++)
	{
		et = SurfTexture (surf);
		if (et->kind != TEX_WALL && et->kind != TEX_LAMP)
			continue;
		n = E_FacePolygon (surf, verts);
		area = FaceArea (verts, n, centroid);
		VectorMA (sum, area, et->diffuse, sum);
	}
	VectorHue (sum, map_wall_hue);
}

/*
=============================================================================

LIGHT ENTITIES

=============================================================================
*/

#define	MAX_EPAIRS		64

typedef struct
{
	int		numpairs;
	char	keys[MAX_EPAIRS][32];
	char	values[MAX_EPAIRS][128];
} entity_info_t;

static char *ValueForKey (entity_info_t *e, char *key)
{
	int		i;

	for (i=0 ; i<e->numpairs ; i++)
		if (!strcmp (e->keys[i], key))
			return e->values[i];
	return "";
}

static float FloatForKey (entity_info_t *e, char *key)
{
	return Q_atof (ValueForKey (e, key));
}

static char *ParseEntity (char *data, entity_info_t *e)
{
	e->numpairs = 0;
	while (1)
	{
		data = COM_Parse (data);
		if (!data || com_token[0] == '}')
			return data;
		if (e->numpairs < MAX_EPAIRS)
			Q_strncpy (e->keys[e->numpairs], com_token, 31);
		data = COM_Parse (data);
		if (!data)
			return NULL;
		if (e->numpairs < MAX_EPAIRS)
		{
			Q_strncpy (e->values[e->numpairs], com_token, 127);
			e->keys[e->numpairs][31] = e->values[e->numpairs][127] = 0;
			e->numpairs++;
		}
	}
}

// brush models that never rest, by their classname: a train goes round and
// round, so where it starts is no better a guess than anywhere it goes
static void FindMovers (byte *moving, int count)
{
	entity_info_t	e;
	char	*data = cl.worldmodel->entities, *model;
	int		sub;

	while ((data = COM_Parse (data)) != NULL)
	{
		if (com_token[0] != '{')
			break;
		data = ParseEntity (data, &e);
		model = ValueForKey (&e, "model");
		if (model[0] == '*' && !strcmp (ValueForKey (&e, "classname"), "func_train"))
		{
			sub = atoi (model + 1);
			if (sub > 0 && sub < count)
				moving[sub] = 1;
		}
		if (!data)
			break;
	}
}

static elight_t *NewLight (void)
{
	elight_t	*l;

	if (num_elights == MAX_ELIGHTS)
		return NULL;
	l = &elights[num_elights++];
	memset (l, 0, sizeof(*l));
	return l;
}

static qboolean FindTargetOrigin (char *target, vec3_t out)
{
	static entity_info_t	e;
	char		*data;
	vec3_t		o;

	data = cl.worldmodel->entities;
	while ((data = COM_Parse (data)) != NULL)
	{
		if (com_token[0] != '{')
			break;
		data = ParseEntity (data, &e);
		if (!strcmp (ValueForKey (&e, "targetname"), target)
			&& sscanf (ValueForKey (&e, "origin"), "%f %f %f", &o[0], &o[1], &o[2]) == 3)
		{
			VectorCopy (o, out);
			return true;
		}
		if (!data)
			break;
	}
	return false;
}

/*
================
FindLampColour

Look around a light for the lamp it belongs to: 128 rays out to 192 units.
Start with the room tint, then blend in pools and fixtures according to
how much of each the light sees. A small, distant glow should not decide
the colour of the whole room.
================
*/
static char *lamp_source;
static char lamp_texture[16];

static void FindLampColour (vec3_t origin, vec3_t color)
{
	vec3_t		dir, end, glow, lamp, pool, wall, hue, rel;
	float		glow_w, lamp_w, pool_w, wall_w;
	float		z, r, az, d, fixture, near, s, t, share, weight, best = 0;
	float		amount = bound (0, r_lamphue.value, 1.2f);
	float		brightness = Luminance (color);
	etrace_t	tr;
	msurface_t	*surf;
	etexture_t	*et;
	texture_t	*tx;
	int			i, ds, dt, nfb;
	vec3_t		fbsum, allsum;
	byte		p;

	VectorClear (glow); VectorClear (lamp); VectorClear (pool); VectorClear (wall);
	if (amount <= 0)
		return;
	glow_w = lamp_w = pool_w = wall_w = 0;

	for (i=0 ; i<128 ; i++)
	{
		// fibonacci sphere
		z = 1.0f - 2.0f * (i + 0.5f) / 128.0f;
		r = sqrtf (max (0.0f, 1.0f - z*z));
		az = i * 2.39996323f;
		VectorSet (dir, r * cosf (az), r * sinf (az), z);
		VectorMA (origin, 192, dir, end);

		memset (&tr, 0, sizeof(tr));
		tr.stoppools = true;
		if (RecursiveTrace (cl.worldmodel->nodes, origin, end, &tr) != TR_SOLID || !tr.hit
			|| Blocked (origin, tr.point, -1))
			continue;
		surf = SurfaceAtHit (&tr, &s, &t);
		if (!surf)
			continue;
		et = SurfTexture (surf);
		tx = surf->texinfo->texture;
		d = sqrtf ((tr.point[0]-origin[0])*(tr.point[0]-origin[0])
			+ (tr.point[1]-origin[1])*(tr.point[1]-origin[1])
			+ (tr.point[2]-origin[2])*(tr.point[2]-origin[2]));

		fixture = d <= 64 ? 1 : d >= 160 ? 0 : (160 - d) / 96.0f;
		if (fixture > 0 && (et->kind == TEX_LAMP || et->fbshare > 0))
		{
			// a 7x7 texel patch around the hit
			VectorClear (fbsum);
			VectorClear (allsum);
			nfb = 0;
			for (dt=-3 ; dt<=3 ; dt++)
				for (ds=-3 ; ds<=3 ; ds++)
				{
					p = TexelAt (tx, (int)floorf (s) + ds, (int)floorf (t) + dt);
					if (tx->fence && p == 255)
						continue;
					VectorAdd (allsum, palette_linear[p], allsum);
					if (p >= 224)
					{
						VectorAdd (fbsum, palette_linear[p], fbsum);
						nfb++;
					}
				}
			if (nfb >= 0.04f * 49)
			{
				// Named fixtures need fewer hits than decorative trim.
				weight = fixture * fixture * (nfb / 49.0f);
				if (et->kind == TEX_LAMP)
					weight *= 3;
				if (weight > best)
				{
					best = weight;
					Q_strncpy (lamp_texture, tx->name, 15);
				}
				VectorMA (glow, weight / nfb, fbsum, glow);
				glow_w += weight;
				continue;
			}
			if (et->kind == TEX_LAMP && et->fbshare == 0)
			{
				// stained glass
				VectorMA (lamp, fixture / 49.0f, allsum, lamp);
				lamp_w += fixture;
				continue;
			}
		}

		near = 1.0f - d / 192.0f;
		if (et->kind == TEX_LAVA || et->kind == TEX_SLIME)
		{
			VectorMA (pool, near, et->mean, pool);
			pool_w += near;
		}
		else if (et->kind == TEX_WALL || et->kind == TEX_LAMP)
		{
			VectorMA (wall, near * near, et->diffuse, wall);
			wall_w += near * near;
		}
	}

	// Compare local walls with the map's palette. A small neutral
	// component keeps weak channels in dark materials from dominating.
	if (wall_w > 0 && Luminance (wall) > 0 && Luminance (map_wall_hue) > 0 && r_walltint.value > 0)
	{
		VectorHue (wall, hue);
		for (i=0 ; i<3 ; i++)
			rel[i] = (hue[i] + 0.12f) / (map_wall_hue[i] + 0.12f);
		VectorHue (rel, hue);
		share = fminf (1, wall_w / 32) * amount * r_walltint.value;
		VectorLerp (color, fminf (0.65f, 0.5f * share), hue, color);
		lamp_source = "wall tint";
	}
	if (pool_w > 0 && Luminance (pool) > 0)
	{
		VectorHue (pool, hue);
		share = fminf (1, pool_w / 32) * amount;
		VectorLerp (color, fminf (0.95f, share), hue, color);
		if (share > 0.05f)
			lamp_source = "pool";
	}
	if (lamp_w > 0 && Luminance (lamp) > 0)
	{
		VectorHue (lamp, hue);
		share = amount * lamp_w / (lamp_w + 1);
		VectorLerp (color, fminf (0.95f, share), hue, color);
		lamp_source = "lamp texture";
	}
	if (glow_w > 0 && Luminance (glow) > 0)
	{
		VectorHue (glow, hue);
		share = fminf (0.96f, amount * 1.5f * glow_w / (glow_w + 0.7f));
		VectorLerp (color, share, hue, color);
		lamp_source = "glowing texels";
	}

	// Recover perceived brightness in linear light, with a ceiling on
	// gain so saturated reds and blues don't become new hot spots.
	weight = fminf (1.6f, brightness / fmaxf (0.001f, Luminance (color)));
	VectorScale (color, weight, color);
}

#define	FIRE_FLARE		600		// the area of a fire's glow (gl_flare.c)

static void AddLightEntity (entity_info_t *e)
{
	elight_t	*l;
	char		*classname, *v;
	float		strength, wait, angle, soft, yaw, pitch, mx;
	vec3_t		origin, color, target;
	qboolean	fixedcolor, fire;

	classname = ValueForKey (e, "classname");
	if (Q_strncmp (classname, "light", 5))
		return;
	if (sscanf (ValueForKey (e, "origin"), "%f %f %f", &origin[0], &origin[1], &origin[2]) != 3)
		return;

	// left to the baked lightmap: surface and sun templates, and falloff
	// formulas other than Quake's linear one
	if (ValueForKey (e, "_surface")[0] || ValueForKey (e, "_switchableshadow_target")[0])
		return;
	if (FloatForKey (e, "_sun") || FloatForKey (e, "_sunlight2") || FloatForKey (e, "_sunlight3")
		|| FloatForKey (e, "_nostaticlight"))
		return;
	v = ValueForKey (e, "delay");
	if (v[0] && Q_atof (v) != 0)
		return;

	strength = FloatForKey (e, "light");
	if (strength < 0)
		return;
	if (strength == 0)
		strength = 300;

	fire = strstr (classname, "flame") || strstr (classname, "torch");
	if (fire)
		VectorSet (color, 1, 0.6f, 0.28f), fixedcolor = true;
	else if (strstr (classname, "fluoro"))
		VectorSet (color, 0.86f, 0.94f, 1), fixedcolor = true;
	else
		VectorSet (color, 1, 0.92f, 0.8f), fixedcolor = false;

	v = ValueForKey (e, "_color");
	if (v[0])
	{
		vec3_t	c;

		if (sscanf (v, "%f %f %f", &c[0], &c[1], &c[2]) != 3 || c[0] < 0 || c[1] < 0 || c[2] < 0
			|| (c[0] == 0 && c[1] == 0 && c[2] == 0))
			return;
		mx = max (c[0], max (c[1], c[2]));
		if (mx > 1)
			VectorScale (c, 1.0f / 255, c);
		color[0] = min (c[0], 1.0f);
		color[1] = min (c[1], 1.0f);
		color[2] = min (c[2], 1.0f);
		fixedcolor = true;
	}

	lamp_source = fixedcolor ? "fixed" : "default";
	lamp_texture[0] = 0;
	if (!fixedcolor)
		FindLampColour (origin, color);

	l = NewLight ();
	if (!l)
		return;
	l->source = lamp_source;
	Q_strncpy (l->lamptex, lamp_texture, 15);
	VectorCopy (origin, l->origin);
	VectorCopy (color, l->color);
	l->intensity = powf (strength / 128.0f, 2.2f);
	wait = FloatForKey (e, "wait");
	l->radius = wait > 0 ? strength / wait : strength;
	if (FloatForKey (e, "_falloff") > 0)
		l->radius = FloatForKey (e, "_falloff");
	l->exponent = 4;
	if (fire)
	{
		// Broaden the pool within its original reach and trade some peak
		// intensity for the wider falloff. Shared by the bake and shaders.
		l->exponent = 3;
		l->intensity *= 0.82f;
		l->fire = true;
		l->tintfire = !v[0] && !strstr (classname, "white");
		l->phase = origin[0] * 0.073f + origin[1] * 0.119f + origin[2] * 0.157f;
		VectorCopy (color, l->firecolor);
	}
	l->style = bound (0, (int)FloatForKey (e, "style"), 63);
	if (fire)
		R_AddFlare (origin, vec3_origin, color, FIRE_FLARE, l->style);

	// spotlights aim at their target, or along mangle
	v = ValueForKey (e, "target");
	if (v[0] && FindTargetOrigin (v, target))
	{
		VectorSubtract (target, origin, l->spotdir);
		VectorNormalize (l->spotdir);
		l->spot = true;
	}
	else if (ValueForKey (e, "mangle")[0])
	{
		vec3_t	ang;

		if (sscanf (ValueForKey (e, "mangle"), "%f %f %f", &ang[0], &ang[1], &ang[2]) >= 2)
		{
			yaw = ang[0] * M_PI / 180;
			pitch = ang[1] * M_PI / 180;
			VectorSet (l->spotdir, cosf (yaw) * cosf (pitch), sinf (yaw) * cosf (pitch), sinf (pitch));
			l->spot = true;
		}
	}
	if (l->spot)
	{
		angle = FloatForKey (e, "angle");
		if (angle <= 0)
			angle = 40;
		l->cosouter = cosf (angle * 0.5f * M_PI / 180);
		soft = FloatForKey (e, "_softangle");
		if (soft > 0)
			l->cosinner = cosf (min (soft * 0.5f, angle * 0.5f) * M_PI / 180);
		else if (v[0])
			l->cosinner = cosf (angle * 0.25f * M_PI / 180);
		else
			l->cosinner = l->cosouter;
	}
	num_maplights++;
}

static void AddLightEntities (void)
{
	static entity_info_t	e;
	char	*data;

	data = cl.worldmodel->entities;
	while ((data = COM_Parse (data)) != NULL)
	{
		if (com_token[0] != '{')
			break;
		data = ParseEntity (data, &e);
		AddLightEntity (&e);
		if (!data)
			break;
	}
}

/*
=============================================================================

GLOWING WALLS

Fullbright texels are drawn unlit; here they also throw light, in their own
colour, in proportion to how much glowing wall there is.

=============================================================================
*/

typedef struct
{
	int		key[5];
	float	area;
	vec3_t	center, normal, color;
} glowgroup_t;

#define	MAX_GLOW_GROUPS	4096

static int GlowGroupCompare (const void *a, const void *b)
{
	float	d = ((glowgroup_t *)b)->area - ((glowgroup_t *)a)->area;

	return d > 0 ? 1 : d < 0 ? -1 : 0;
}

// Bake visibility once using the brightest frame. Keep the same source
// position and hue as it dims. Only the light style changes at runtime.
typedef struct
{
	texture_t *peak;
	float level[10], mean;
	int count;
} panel_t;

static panel_t panels[255 - STYLE_PANEL];
static int numpanels;

static int PanelStyle (texture_t **texture)
{
	texture_t *tx = *texture;
	model_t *m = cl.worldmodel;
	panel_t panel = {0};
	float peak = 0;
	int i, j, count = tx->anim_total / TEXTURE_ANIM_CYCLE;

	if (count < 2 || count > 10)
		return STYLE_GLOW;
	for (i=0 ; i<count && tx ; i++, tx=tx->anim_next)
	{
		for (j=0 ; j<numpanels ; j++)
			if (panels[j].peak == tx)
			{
				*texture = tx;
				return STYLE_PANEL + j;
			}
		for (j=0 ; j<m->numtextures && m->textures[j] != tx ; j++)
			;
		if (j == m->numtextures)
			return STYLE_GLOW;
		int frame = tx->anim_min / TEXTURE_ANIM_CYCLE;
		if (frame < 0 || frame >= count)
			return STYLE_GLOW;
		panel.level[frame] = etextures[j].emission;
		if (panel.level[frame] > peak)
		{
			peak = panel.level[frame];
			panel.peak = tx;
		}
	}
	if (i != count || tx != *texture || peak <= 0 || numpanels >= 255 - STYLE_PANEL)
		return STYLE_GLOW;
	panel.count = count;
	for (i=0 ; i<count ; i++)
	{
		panel.level[i] /= peak;
		panel.mean += panel.level[i] / count;
	}
	if (panel.mean >= 0.9999f)
		return STYLE_GLOW;
	*texture = panel.peak;
	panels[numpanels] = panel;
	return STYLE_PANEL + numpanels++;
}

static void AnimatePanels (void)
{
	int tick = (int)(cl.time * 10) / TEXTURE_ANIM_CYCLE;

	for (int i=0 ; i<numpanels ; i++)
	{
		int frame = tick % panels[i].count;
		if (frame < 0)
			frame += panels[i].count;
		enh_stylescale[STYLE_PANEL + i] = r_glowlights.value * panels[i].level[frame];
	}
}

static void AddGlowLights (void)
{
	model_t		*m = cl.worldmodel;
	msurface_t	*surf;
	etexture_t	*et;
	texture_t	*tx;
	glowgroup_t	*groups, *g;
	int			numgroups, i, j, n, key[5], ninside, nfb, dom;
	vec3_t		verts[MAX_POLY_VERTS], centroid, normal, fbcolor, pos, out, color;
	float		st[MAX_POLY_VERTS][2], smin, smax, tmin, tmax, step, s, t, area, fbarea;
	float		fbs, fbt, share, intensity;
	byte		p;
	elight_t	*l;

	numpanels = 0;
	groups = malloc (MAX_GLOW_GROUPS * sizeof(*groups));
	if (!groups)
		return;
	numgroups = 0;

	for (i=0, surf=m->surfaces ; i<m->nummodelsurfaces ; i++, surf++)
	{
		et = SurfTexture (surf);
		tx = surf->texinfo->texture;
		key[4] = tx->anim_total && (et->kind == TEX_WALL || et->kind == TEX_LAMP)
			? PanelStyle (&tx) : STYLE_GLOW;
		if (key[4] == STYLE_GLOW && et->fbshare <= 0)
			continue;

		n = E_FacePolygon (surf, verts);
		area = FaceArea (verts, n, centroid);
		if (n < 3 || area <= 0)
			continue;

		// rasterise the face in texture space, at most 64x64 samples
		smin = tmin = 1e9;
		smax = tmax = -1e9;
		for (j=0 ; j<n ; j++)
		{
			st[j][0] = DotProduct (verts[j], surf->texinfo->vecs[0]) + surf->texinfo->vecs[0][3];
			st[j][1] = DotProduct (verts[j], surf->texinfo->vecs[1]) + surf->texinfo->vecs[1][3];
			smin = min (smin, st[j][0]); smax = max (smax, st[j][0]);
			tmin = min (tmin, st[j][1]); tmax = max (tmax, st[j][1]);
		}
		step = max (1.0f, max (smax - smin, tmax - tmin) / 64.0f);
		ninside = nfb = 0;
		fbs = fbt = 0;
		VectorClear (fbcolor);
		for (t = tmin + step*0.5f ; t < tmax ; t += step)
			for (s = smin + step*0.5f ; s < smax ; s += step)
			{
				if (!PointInTexturePolygon (st, n, s, t))
					continue;
				ninside++;
				p = TexelAt (tx, (int)floorf (s), (int)floorf (t));
				if (Glows (tx, p) && !(tx->fence && p == 255))
				{
					nfb++;
					fbs += s;
					fbt += t;
					VectorAdd (fbcolor, palette_linear[p], fbcolor);
				}
			}
		if (!ninside || (float)nfb / ninside < 0.04f)
			continue;

		fbarea = area * nfb / ninside;
		VectorScale (fbcolor, 1.0f / nfb, fbcolor);
		TexturePoint (surf, fbs / nfb, fbt / nfb, pos);

		// the light goes on the open side of the face
		FaceNormal (surf, normal);
		VectorMA (pos, 8, normal, out);
		if (PointContents (out) == CONTENTS_SOLID)
		{
			VectorNegate (normal, normal);
			VectorMA (pos, 8, normal, out);
			if (PointContents (out) == CONTENTS_SOLID)
				continue;
		}

		R_AddFlare (pos, normal, fbcolor, fbarea, key[4] == STYLE_GLOW ? 0 : key[4]);
		dom = 0;
		for (j=1 ; j<3 ; j++)
			if (fabs (normal[j]) > fabs (normal[dom]))
				dom = j;
		key[0] = (int)floorf (pos[0] / 160);
		key[1] = (int)floorf (pos[1] / 160);
		key[2] = (int)floorf (pos[2] / 160);
		key[3] = dom * 2 + (normal[dom] < 0);

		for (j=0, g=groups ; j<numgroups ; j++, g++)
			if (!memcmp (g->key, key, sizeof(key)))
				break;
		if (j == numgroups)
		{
			if (numgroups == MAX_GLOW_GROUPS)
				continue;
			g = &groups[numgroups++];
			memset (g, 0, sizeof(*g));
			memcpy (g->key, key, sizeof(key));
		}
		g->area += fbarea;
		VectorMA (g->center, fbarea, pos, g->center);
		VectorMA (g->normal, fbarea, normal, g->normal);
		VectorMA (g->color, fbarea, fbcolor, g->color);
	}

	// the 96 largest
	qsort (groups, numgroups, sizeof(*groups), GlowGroupCompare);
	for (i=0, g=groups ; i<numgroups && i<96 ; i++, g++)
	{
		share = min (g->area / 2600.0f, 1.0f);
		intensity = 1.6f * share;
		if (intensity < 0.12f)
			continue;
		l = NewLight ();
		if (!l)
			break;
		VectorScale (g->center, 1.0f / g->area, pos);
		VectorNormalize (g->normal);
		VectorMA (pos, 8, g->normal, l->origin);
		VectorHue (g->color, color);
		VectorCopy (color, l->color);
		l->intensity = intensity;
		l->radius = 144 + (352 - 144) * sqrtf (share);
		l->exponent = 3;
		l->style = g->key[4];
		l->source = "glowing wall";
		num_glowlights++;
	}
	free (groups);
}

/*
=============================================================================

QUAKE II'S LAMPS

Its maps come with a list of what lit them (maplight.h), so nothing has to
be guessed from their pictures: a lamp, whose light goes down by 1 each unit
as Quake's do, and glowing faces in pieces, whose goes down by the square of
the distance.  Those in one place and facing one way are put together, in
reach as far as they show and as bright as the map has them a third of the way.
Its sky, lava and slime light it as Quake's do.

=============================================================================
*/

#define	PANEL_FAINT		10		// what light, of 255, a panel's reach ends at
#define	PANEL_NEAREST	72
#define	PANEL_FARTHEST	560
#define	PANEL_LIGHT		0.9f
#define	LAMP_LIGHT		2.5f	// and a lamp, next to one of Quake's
// these three bring the bake nearest id's own light, over twelve maps (r_lightinfo)
#define	PANEL_HUE		1.6f	// how much deeper a face's color is as light than as it's shown
#define	PANEL_SHOWN		0.5f	// the light on a glowing face itself

typedef struct
{
	int		key[7];
	double	power, center[3], color[3];
	vec3_t	dir;
} panelgroup_t;

static int PanelCompare (const void *a, const void *b)
{
	const panelgroup_t	*pa = a, *pb = b;

	return pa->power < pb->power ? 1 : pa->power > pb->power ? -1 : memcmp (pa->key, pb->key, sizeof(pa->key));
}

static void AddQuakeIILamps (void)
{
	const maplight_t	*light = &cl.worldmodel->light;
	const maplamp_t		*lamp;
	panelgroup_t	*groups, *g;
	elight_t	*l;
	float		most, power;
	int			i, j, k, key[7], num = 0;

	groups = malloc ((light->numlamps + 1) * sizeof(*groups));
	if (!groups)
		return;
	for (i=0, lamp=light->lamps ; i<light->numlamps ; i++, lamp++)
	{
		most = max (lamp->color[0], max (lamp->color[1], lamp->color[2]));
		if (most <= 0 || lamp->kind != LAMP_PLAIN)
			continue;
		if (lamp->area > 0)
		{
			R_AddFlare ((float *)lamp->origin, (float *)lamp->dir, (float *)lamp->color, lamp->area, 0);
			for (k=0 ; k<3 ; k++)
			{
				key[k] = (int)floorf (lamp->origin[k] / 160);
				key[3+k] = (int)floorf (lamp->dir[k] * 8 + 0.5f);
			}
			key[6] = lamp->texture;
			for (j=0, g=groups ; j<num ; j++, g++)
				if (!memcmp (g->key, key, sizeof(key)))
					break;
			if (j == num)
			{
				memset (g, 0, sizeof(*g));
				memcpy (g->key, key, sizeof(key));
				VectorCopy (lamp->dir, g->dir);
				num++;
			}
			power = most * lamp->area;
			g->power += power;
			for (k=0 ; k<3 ; k++)
			{
				g->center[k] += lamp->origin[k] * power;
				g->color[k] += lamp->color[k] * lamp->area;
			}
			continue;
		}
		l = NewLight ();
		if (!l)
			break;
		VectorCopy (lamp->origin, l->origin);
		for (k=0 ; k<3 ; k++)
			l->color[k] = powf (lamp->color[k] / most, 2.2f);
		l->intensity = LAMP_LIGHT * powf (min (most, 600) / 128, 2.2f);
		l->radius = most;
		l->exponent = 4;
		l->style = min (lamp->style, 63);
		l->source = "lamp";
		if (lamp->cone > -1)
		{
			l->spot = true;
			VectorCopy (lamp->dir, l->spotdir);
			l->cosouter = lamp->cone;
			l->cosinner = lamp->cone + (1 - lamp->cone) * 0.3f;
		}
		num_maplights++;
	}

	qsort (groups, num, sizeof(*groups), PanelCompare);
	for (i=0, g=groups ; i<num ; i++, g++)
	{
		power = sqrt (g->power / PANEL_FAINT);
		if (power < PANEL_NEAREST)
			break;			// the rest give less
		l = NewLight ();
		if (!l)
			break;
		for (k=0, most=0 ; k<3 ; k++)
		{
			l->origin[k] = g->center[k] / g->power + g->dir[k] * 6;		// and 2 already
			most = max (most, g->color[k]);
		}
		for (k=0 ; k<3 ; k++)
			l->color[k] = powf (g->color[k] / most, PANEL_HUE);
		l->radius = min (power, PANEL_FARTHEST);
		l->intensity = PANEL_LIGHT * min (powf (power / l->radius, 4.4f), 4);
		l->exponent = 3;
		l->style = STYLE_GLOW;
		l->spot = true;			// by how much of it's seen from the side
		VectorCopy (g->dir, l->spotdir);
		l->cosouter = 0;
		l->cosinner = 1;
		l->source = "glowing face";
		num_glowlights++;
	}
	free (groups);
}

/*
=============================================================================

LAVA AND SLIME

=============================================================================
*/

typedef struct
{
	int		key[3];
	int		count;
	vec3_t	sum;
	vec3_t	best;		// sample nearest the centroid, chosen afterwards
	float	s, t;
	int		kind;
	vec3_t	color;
} poolbin_t;

#define	MAX_POOL_BINS	2048

#define	POOL_DEPTH	16		// how far under its surface a pool's light is

static void AddPoolLights (void)
{
	model_t		*m = cl.worldmodel;
	msurface_t	*surf;
	etexture_t	*et;
	poolbin_t	*bins, *b;
	int			numbins, pass, i, j, n, key[3], need;
	vec3_t		verts[MAX_POLY_VERTS], normal, centroid, pt, mean;
	float		xmin, xmax, ymin, ymax, x, y, cell, d, bestd, up, z;
	float		xy[MAX_POLY_VERTS][2];
	elight_t	*l;

	bins = malloc (MAX_POOL_BINS * sizeof(*bins));
	if (!bins)
		return;
	numbins = 0;

	// two passes: count samples per bin, then find each bin's sample nearest
	// its centroid
	for (pass=0 ; pass<2 ; pass++)
	{
		for (i=0, surf=m->surfaces ; i<m->nummodelsurfaces ; i++, surf++)
		{
			et = SurfTexture (surf);
			if (et->kind != TEX_LAVA && et->kind != TEX_SLIME)
				continue;
			FaceNormal (surf, normal);
			if (normal[2] < 0.999f)
				continue;		// pools are lit from their upper surface
			cell = et->kind == TEX_LAVA ? 192 : 256;

			n = E_FacePolygon (surf, verts);
			xmin = ymin = 1e9;
			xmax = ymax = -1e9;
			for (j=0 ; j<n ; j++)
			{
				xy[j][0] = verts[j][0];
				xy[j][1] = verts[j][1];
				xmin = min (xmin, xy[j][0]); xmax = max (xmax, xy[j][0]);
				ymin = min (ymin, xy[j][1]); ymax = max (ymax, xy[j][1]);
			}
			z = verts[0][2];

			for (y = (floorf (ymin / 16) + 0.5f) * 16 ; y < ymax ; y += 16)
				for (x = (floorf (xmin / 16) + 0.5f) * 16 ; x < xmax ; x += 16)
				{
					if (!PointInTexturePolygon (xy, n, x, y))
						continue;
					key[0] = (int)floorf (x / cell);
					key[1] = (int)floorf (y / cell);
					key[2] = (int)floorf (z + 0.5f);
					for (j=0, b=bins ; j<numbins ; j++, b++)
						if (!memcmp (b->key, key, sizeof(key)) && b->kind == et->kind)
							break;
					if (pass == 0)
					{
						if (j == numbins)
						{
							if (numbins == MAX_POOL_BINS)
								continue;
							b = &bins[numbins++];
							memset (b, 0, sizeof(*b));
							memcpy (b->key, key, sizeof(key));
							b->kind = et->kind;
							VectorCopy (et->mean, b->color);
							b->best[0] = 1e9;
						}
						b->count++;
						VectorSet (pt, x, y, z);
						VectorAdd (b->sum, pt, b->sum);
					}
					else if (j < numbins)
					{
						VectorScale (b->sum, 1.0f / b->count, centroid);
						VectorSet (pt, x, y, z);
						d = (pt[0]-centroid[0])*(pt[0]-centroid[0]) + (pt[1]-centroid[1])*(pt[1]-centroid[1]);
						bestd = (b->best[0]-centroid[0])*(b->best[0]-centroid[0]) + (b->best[1]-centroid[1])*(b->best[1]-centroid[1]);
						if (d < bestd)
						{
							VectorCopy (pt, b->best);
							b->s = DotProduct (pt, surf->texinfo->vecs[0]) + surf->texinfo->vecs[0][3];
							b->t = DotProduct (pt, surf->texinfo->vecs[1]) + surf->texinfo->vecs[1][3];
						}
					}
				}
		}
	}

	for (i=0, b=bins ; i<numbins ; i++, b++)
	{
		need = b->kind == TEX_LAVA ? 36 : 64;
		if (b->count < need)
			continue;
		l = NewLight ();
		if (!l)
			break;

		// The glow comes from the whole surface, so the light is put just
		// under it: the pool's opening then shapes what it lights, as a
		// window would, and what moves over the pool (a platform, a door)
		// throws its shadow up the walls (gl_shadow.c), and covers its
		// glow.  Less deep where the pool is shallow; just above it if
		// even that is inside a wall.  It reaches as far above the pool as
		// it did from above the surface.
		up = -POOL_DEPTH;
		VectorCopy (b->best, pt);
		pt[2] += up;
		while (up < -2 && PointContents (pt) == CONTENTS_SOLID)
		{
			up *= 0.5f;
			pt[2] = b->best[2] + up;
		}
		if (PointContents (pt) == CONTENTS_SOLID)
			pt[2] = b->best[2] + 1;
		VectorCopy (pt, l->origin);
		l->source = b->kind == TEX_LAVA ? "lava" : "slime";
		VectorHue (b->color, mean);
		VectorCopy (mean, l->color);
		l->radius = (b->kind == TEX_LAVA ? 352 : 336) + max (0, -up);
		l->exponent = 3;
		if (b->kind == TEX_LAVA)
		{
			l->intensity = 2.1f;
			// each group pulses with the waves at its first light; past
			// the last group, lights share the existing ones in turn
			if (num_lava_groups < NUM_LAVA_GROUPS)
			{
				j = num_lava_groups++;
				lava_s[j] = b->s;
				lava_t[j] = b->t;
			}
			else
				j = num_poollights % NUM_LAVA_GROUPS;
			l->style = STYLE_LAVA + j;
		}
		else
		{
			l->intensity = 1.1f;
			l->style = STYLE_SLIME;
		}
		num_poollights++;
	}
	free (bins);
}

/*
================
Lava's faces

Lava lights what's over it from the whole of its surface, not only from
the pool's lights under it: each face of it a light of its own size, as
bright as its texture's colour times LAVA_GLOW, in its pool's pulse (the
style of the nearest pool light).  LavaLight works out what one gives a
point, exactly over its shape, as much of it as the point can see from
where it's looked for (points).
================
*/
#define	LAVA_GLOW		16.7f		// 12.5 at lava's mean pulse (0.75)
#define	LAVA_REACH		512			// how far from it a point is lit
#define	LAVA_POINTS		8

typedef struct
{
	vec3_t	verts[MAX_POLY_VERTS];
	int		numverts;
	vec3_t	mins, maxs, centre;
	vec3_t	color;			// how bright it is
	int		style;
	vec3_t	points[LAVA_POINTS];
	int		numpoints;
} lavaface_t;

static lavaface_t	*lavafaces;
static int			numlavafaces;

static void AddLavaFaces (void)
{
	model_t		*m = cl.worldmodel;
	msurface_t	*surf;
	etexture_t	*et;
	lavaface_t	*lf;
	elight_t	*l;
	vec3_t		normal, d, inside[256];
	float		xy[MAX_POLY_VERTS][2], x, y, best, dist;
	int			i, j, n, count;

	free (lavafaces);
	lavafaces = NULL;
	numlavafaces = 0;
	for (i=0, count=0, surf=m->surfaces ; i<m->nummodelsurfaces ; i++, surf++)
	{
		et = SurfTexture (surf);
		FaceNormal (surf, normal);
		if (et->kind == TEX_LAVA && normal[2] >= 0.999f)
			count++;
	}
	if (!count || !(lavafaces = malloc (count * sizeof(*lavafaces))))
		return;

	for (i=0, surf=m->surfaces ; i<m->nummodelsurfaces ; i++, surf++)
	{
		et = SurfTexture (surf);
		FaceNormal (surf, normal);
		if (et->kind != TEX_LAVA || normal[2] < 0.999f)
			continue;
		lf = &lavafaces[numlavafaces];
		lf->numverts = E_FacePolygon (surf, lf->verts);
		if (lf->numverts < 3)
			continue;
		numlavafaces++;
		ClearBounds (lf->mins, lf->maxs);
		for (j=0 ; j<lf->numverts ; j++)
		{
			AddPointToBounds (lf->verts[j], lf->mins, lf->maxs);
			xy[j][0] = lf->verts[j][0];
			xy[j][1] = lf->verts[j][1];
		}
		FaceArea (lf->verts, lf->numverts, lf->centre);
		VectorScale (et->mean, LAVA_GLOW, lf->color);

		// in the pulse of the pool light nearest it
		lf->style = STYLE_LAVA;
		best = 1e18f;
		for (j=0, l=elights ; j<num_elights ; j++, l++)
		{
			if (l->style < STYLE_LAVA || l->style >= STYLE_LAVA + NUM_LAVA_GROUPS)
				continue;
			VectorSubtract (l->origin, lf->centre, d);
			dist = DotProduct (d, d);
			if (dist < best)
			{
				best = dist;
				lf->style = l->style;
			}
		}

		// where it's looked for: across it every 32 units, a few of them
		// spread over it when there are more, its middle when there are none
		n = 0;
		for (y = (floorf (lf->mins[1] / 32) + 0.5f) * 32 ; y < lf->maxs[1] && n < 256 ; y += 32)
			for (x = (floorf (lf->mins[0] / 32) + 0.5f) * 32 ; x < lf->maxs[0] && n < 256 ; x += 32)
				if (PointInTexturePolygon (xy, lf->numverts, x, y))
				{
					VectorSet (inside[n], x, y, lf->maxs[2] + 1);
					n++;
				}
		if (!n)
		{
			VectorCopy (lf->centre, inside[0]);
			inside[0][2] = lf->maxs[2] + 1;
			n = 1;
		}
		lf->numpoints = min (n, LAVA_POINTS);
		for (j=0 ; j<lf->numpoints ; j++)
			VectorCopy (inside[j * n / lf->numpoints], lf->points[j]);
	}
}

/*
================
FaceLight

How much of a point's light a polygon of uniform brightness gives, as a
share of what it would get if the polygon filled all it faces (its form
factor): over the part of the polygon in front of it, the sum over its
edges of the angle each takes, by how the edge's plane through the point
faces the point's way
================
*/
static float FaceLight (vec3_t p, vec3_t normal, vec3_t *verts, int n)
{
	vec3_t	in[MAX_POLY_VERTS * 2], a, b, c;
	float	da, db, sum, len, cosang;
	int		i, j, k;

	// the part in front of the point
	k = 0;
	for (i=0 ; i<n && k < MAX_POLY_VERTS * 2 - 1 ; i++)
	{
		j = (i + 1) % n;
		VectorSubtract (verts[i], p, a);
		VectorSubtract (verts[j], p, b);
		da = DotProduct (a, normal);
		db = DotProduct (b, normal);
		if (da >= 0)
		{
			VectorCopy (a, in[k]);
			k++;
		}
		if ((da >= 0) != (db >= 0))
		{
			VectorLerp (a, da / (da - db), b, in[k]);
			k++;
		}
	}
	if (k < 3)
		return 0;
	sum = 0;
	for (i=0 ; i<k ; i++)
	{
		VectorCopy (in[i], a);
		VectorCopy (in[(i + 1) % k], b);
		if (VectorNormalize (a) < 1e-4f || VectorNormalize (b) < 1e-4f)
			continue;
		CrossProduct (a, b, c);
		len = Length (c);
		if (len < 1e-7f)
			continue;
		cosang = DotProduct (a, b);
		cosang = cosang > 1 ? 1 : cosang < -1 ? -1 : cosang;
		sum += acosf (cosang) * DotProduct (c, normal) / len;
	}
	return fabsf (sum) / (2 * M_PI);
}

/*
=============================================================================

SKY AND SUN

=============================================================================
*/

// Mean light as the faster cloud layer uncovers different parts of the sky.
// The relative scroll is eight sky texels a second, wrapping at 128.
static void SetupCloudExposure (const texture_t *tx, const byte *src, int half)
{
	const vec3_t weights = {0.3f, 0.59f, 0.11f};
	float luminance[256], reference, sum;
	int i, x, y, shiftx, shifty, stepx, stepy, count;

	for (i=0 ; i<256 ; i++)
		luminance[i] = DotProduct (palette_linear[i], weights);
	reference = DotProduct (sky_color, weights);
	stepx = max (1, half / 128);
	stepy = max (1, (int)tx->height / 128);
	for (i=0 ; i<SKY_LIGHT_STEPS ; i++)
	{
		sum = 0;
		count = 0;
		shiftx = i * half / SKY_LIGHT_STEPS;
		shifty = i * tx->height / SKY_LIGHT_STEPS;
		for (y=0 ; y<(int)tx->height ; y+=stepy)
		{
			const byte *clouds = src + y * tx->width;
			const byte *back = src + ((y + tx->height - shifty) % tx->height) * tx->width + half;

			for (x=0 ; x<half ; x+=stepx)
			{
				sum += luminance[clouds[x] ? clouds[x] : back[(x + half - shiftx) % half]];
				count++;
			}
		}
		sky_exposure[i] = reference > 0 ? sum / (count * reference) : 1;
	}
}

static float SkyExposure (void)
{
	double cycle, phase;
	int i;

	if (!map_has_sky || sky_uses_box || cl.worldmodel->brushes)
		return 1;
	// Follow the sky clock, with lightmap updates limited to eight a second.
	cycle = floor (animtime * 8) / 128;
	phase = (cycle - floor (cycle)) * SKY_LIGHT_STEPS;
	i = (int)phase;
	return sky_exposure[i] + (phase - i) * (sky_exposure[(i + 1) % SKY_LIGHT_STEPS] - sky_exposure[i]);
}

/*
================
QuakeIISky

A Quake II map says what light its sky gives, by its faces' own, as its
light tool added it up: a whole sky's is pi times that.  One that gives
none has no sun either
================
*/
static void QuakeIISky (void)
{
	const maplight_t	*light = &cl.worldmodel->light;
	const maplamp_t		*lamp;
	double	area = 0, sum[3] = {0, 0, 0};
	float	most, much;
	int		i, k;

	for (i=0, lamp=light->lamps ; i<light->numlamps ; i++, lamp++)
		if (lamp->kind == LAMP_SKY)
		{
			area += lamp->area;
			for (k=0 ; k<3 ; k++)
				sum[k] += lamp->color[k] * lamp->area;
		}
	if (area <= 0)
		return;
	for (k=0 ; k<3 ; k++)
		sky_color[k] = sum[k] / area;
	most = max (sky_color[0], max (sky_color[1], sky_color[2]));
	if (most <= 0)
		return;
	much = min (powf (most * M_PI / 128, 2.2f), SKY_MOST);
	VectorScale (sky_color, 1 / most, sky_color);
	for (k=0 ; k<3 ; k++)
		sky_color[k] = powf (sky_color[k], PANEL_HUE);
	sky_uses_box = Sky_BoxLight (box_color);		// it changes nothing here, so it's only to be known
	VectorScale (sky_color, much / SKY_GIVES, sky_color);
	map_has_sky = true;
	VectorSet (sun_dir, -0.504f, 0.353f, 0.788f);
	VectorNormalize (sun_dir);
	VectorHue (sky_color, sun_color);
	sun_strength = (8 / M_PI) * min (much / SKY_GIVES / 0.27f, 1.0f);
}

static void SetupSky (void)
{
	model_t		*m = cl.worldmodel;
	texture_t	*tx = NULL;
	byte		*src, p;
	int			i, x, y, half;
	vec3_t		sum;

	map_has_sky = false;
	sky_uses_box = false;
	if (m->brushes)
	{
		QuakeIISky ();
		return;
	}
	for (i=0 ; i<m->numtextures ; i++)
		if (m->textures[i] && etextures[i].kind == TEX_SKY)
		{
			tx = m->textures[i];
			break;
		}
	if (!tx || tx->width < 2)
		return;
	map_has_sky = true;
	sky_uses_box = Sky_BoxLight (box_color);
	if (sky_uses_box)
	{
		VectorCopy (box_color, sky_color);
		goto sunlight;
	}

	// left half: front layer (0 is see-through); right half: back layer
	src = TexturePixels (tx);
	half = tx->width / 2;
	VectorClear (sum);
	for (y=0 ; y<(int)tx->height ; y++)
		for (x=0 ; x<half ; x++)
		{
			p = src[y * tx->width + x];
			if (!p)
				p = src[y * tx->width + x + half];
			VectorAdd (sum, palette_linear[p], sum);
		}
	VectorScale (sum, 1.0f / (half * tx->height), sky_color);
	SetupCloudExposure (tx, src, half);

sunlight:
	// a fixed sun: no map key gives its direction
	VectorSet (sun_dir, -0.504f, 0.353f, 0.788f);
	VectorNormalize (sun_dir);
	VectorHue (sky_color, sun_color);
	sun_strength = (8 / M_PI) * min (max (sky_color[0], max (sky_color[1], sky_color[2])) / 0.27f, 1.0f);
}

/*
=============================================================================

WHAT MOVES, WHERE IT IS NOW

For the light bouncing from what moves (gl_bounce.c): the doors, lifts and
platforms the client has this frame, where they are, as the bake's
blockers are where they start.

=============================================================================
*/

static blocker_t	movers[MAX_BLOCKERS];
static int			nummovers;
static int			*moverof;		// per submodel: its place among them, -1 none
static int			moverofsize;
static int			nearmovers[MAX_BLOCKERS];	// those E_MoversNear found
static int			numnearmovers;

static void E_MoversNow (void)
{
	model_t		*w = cl.worldmodel, *m;
	entity_t	*e;
	blocker_t	*b;
	int			i, sub;

	nummovers = numnearmovers = 0;
	if (!w)
		return;
	if (moverofsize < w->numsubmodels)
	{
		free (moverof);
		moverof = malloc (w->numsubmodels * sizeof(int));
		moverofsize = moverof ? w->numsubmodels : 0;
	}
	for (i=0 ; i<moverofsize ; i++)
		moverof[i] = -1;
	for (i=1, e=cl_entities+1 ; i<cl.num_entities && nummovers<MAX_BLOCKERS ; i++, e++)
	{
		m = e->model;
		if (!m || m->type != mod_brush || m->name[0] != '*' || e->msgtime != cl.mtime[0])
			continue;
		sub = atoi (m->name + 1);
		if (sub <= 0 || sub >= w->numsubmodels)
			continue;
		if (sub < moverofsize)
			moverof[sub] = nummovers;
		b = &movers[nummovers++];
		SetBlocker (b, w, sub, i, e->origin, e->angles);
	}
}

// whether a submodel is among them, and where
brushpose_t *E_MoverAt (int submodel)
{
	if (submodel <= 0 || submodel >= moverofsize || moverof[submodel] < 0)
		return NULL;
	return &movers[moverof[submodel]].pose;
}

int E_SurfaceOwner (msurface_t *surf)
{
	return OwnerOf (surf);
}

// those in a box, for E_BlockedNow to look at; how many
int E_MoversNear (vec3_t mins, vec3_t maxs)
{
	blocker_t	*b;
	int			i;

	numnearmovers = 0;
	for (i=0, b=movers ; i<nummovers ; i++, b++)
		if (b->mins[0] <= maxs[0] && b->maxs[0] >= mins[0] && b->mins[1] <= maxs[1] && b->maxs[1] >= mins[1]
			&& b->mins[2] <= maxs[2] && b->maxs[2] >= mins[2])
			nearmovers[numnearmovers++] = i;
	return numnearmovers;
}

// whether one of those E_MoversNear found stands between two points
qboolean E_BlockedNow (vec3_t start, vec3_t end)
{
	blocker_t	*b;
	vec3_t		s, e;
	etrace_t	tr;
	int			i;

	for (i=0 ; i<numnearmovers ; i++)
	{
		b = &movers[nearmovers[i]];
		if (!SegmentMeetsBox (start, end, b->mins, b->maxs))
			continue;
		E_BrushLocal (&b->pose, start, s);
		E_BrushLocal (&b->pose, end, e);
		memset (&tr, 0, sizeof(tr));
		if (RecursiveTrace (b->head, s, e, &tr) == TR_SOLID)
			return true;
	}
	return false;
}

/*
================
E_TraceNow

The face a ray strikes first, of the world or of a brush entity where it
is now: where, its normal toward the ray's start, and its local material
colour.  Water and slime let it through; lava, the sky and a face not
found end it with nothing struck.
================
*/
qboolean E_TraceNow (vec3_t start, vec3_t end, ehit_t *hit)
{
	etrace_t	tr, best;
	blocker_t	*b, *bestmover = NULL;
	vec3_t		s, e, d;
	float		bestdist = 1e30f, dist, ss, tt;
	msurface_t	*surf;
	int			i, r;

	memset (&tr, 0, sizeof(tr));
	tr.stoplava = true;
	r = RecursiveTrace (cl.worldmodel->nodes, start, end, &tr);
	memset (&best, 0, sizeof(best));
	if (r != TR_EMPTY)
	{
		if (!tr.hit)
			return false;		// it began in a wall
		best = tr;
		if (r != TR_SOLID)
			best.node = NULL;	// the sky or lava: it ends there, lit by nothing here
		VectorSubtract (tr.point, start, d);
		bestdist = DotProduct (d, d);
	}
	for (i=0, b=movers ; i<nummovers ; i++, b++)
	{
		if (!SegmentMeetsBox (start, end, b->mins, b->maxs))
			continue;
		E_BrushLocal (&b->pose, start, s);
		E_BrushLocal (&b->pose, end, e);
		memset (&tr, 0, sizeof(tr));
		if (RecursiveTrace (b->head, s, e, &tr) != TR_SOLID || !tr.hit)
			continue;
		VectorSubtract (tr.point, s, d);
		dist = DotProduct (d, d);
		if (dist < bestdist)
		{
			bestdist = dist;
			best = tr;
			bestmover = b;
		}
	}
	if (!best.node)
		return false;
	surf = SurfaceAtHit (&best, &ss, &tt);
	if (!surf || (surf->flags & (SURF_DRAWSKY | SURF_DRAWTURB)))
		return false;
	VectorCopy (best.point, hit->point);
	if (best.side)
		VectorNegate (best.node->plane->normal, hit->normal);
	else
		VectorCopy (best.node->plane->normal, hit->normal);
	if (bestmover)
	{
		E_BrushPoint (&bestmover->pose, best.point, hit->point);
		E_BrushRotate (&bestmover->pose, hit->normal);
	}
	ReflectedColour (surf, ss, tt, hit->color);
	return true;
}

/*
================
E_AirRay

What a look from start to end meets first in the world, for the air
(gl_atmosphere.c): the sky (2); a face (1): where, its texture's mean
colour, Quake's own light on it there (1 at 128), and whether it's a
liquid's (lava stops it, water and slime let it through); or nothing,
or it began in a wall (0)
================
*/
int E_AirRay (vec3_t start, vec3_t end, vec3_t point, vec3_t color, float *light, qboolean *liquid)
{
	etrace_t	tr;
	msurface_t	*surf;
	float		s, t;
	int			r;
	static const int	compiled[MAXLIGHTMAPS] = {MAPLIGHT_NORMAL};		// its first style's alone

	r = TraceToLava (start, end, &tr);
	if (r == TR_EMPTY || !tr.hit)
		return 0;
	if (r == TR_SKY)
		return 2;
	surf = SurfaceAtHit (&tr, &s, &t);
	if (!surf)
		return 0;
	if (surf->flags & SURF_DRAWSKY)
		return 2;
	VectorCopy (tr.point, point);
	VectorCopy (SurfTexture (surf)->mean, color);
	*liquid = (surf->flags & SURF_DRAWTURB) != 0;
	// (a liquid is drawn unlit, and the loader has done away with its extents)
	*light = *liquid ? 0 : MapLight_At (&surf->light, compiled, (int)s - surf->texturemins[0], (int)t - surf->texturemins[1], NULL) / 128.0f;
	return 1;
}

// the way toward the bake's sun, and the sky's colour (linear); false for
// a map with no sky
qboolean E_SkyAndSun (vec3_t sundir, vec3_t skycolor)
{
	if (!map_has_sky || sun_strength <= 0)
		return false;
	VectorCopy (sun_dir, sundir);
	VectorCopy (sky_color, skycolor);
	return true;
}

/*
=============================================================================

BAKING

=============================================================================
*/

typedef struct
{
	int			style;
	float		*samples;		// size * 3
} bakeslot_t;

enum { REACH_NONE, REACH_COVERED, REACH_BAKED };

typedef struct
{
	bakeslot_t	slots[ENH_MAXSTYLES];
	int			numslots;
	float		buffer[ENH_MAXSTYLES][MAX_LIGHTMAP_SAMPLES*3];
	int			size;
	byte		reach[MAX_ELIGHTS];	// best visibility across the face, indexed like near
	int			near[MAX_ELIGHTS];	// the lights that may reach the face
	float		*share;				// [near][size], when keeping each light's share
	int			sharesize;
} bakesurf_t;

// Sparse links from wall samples to the visible parts of lava faces.
// Keep the world trace and diffuse weight. Only brush visibility can change.
typedef struct
{
	int			sample, face;
	float		weight[LAVA_POINTS];
	unsigned	baked, visible;		// world rays visible at bake and in the last snapshot
	float		pending;			// next correction, written by the worker
	float		from, target;		// correction relative to the bake
	int			style;
} spill_t;

// Each light's share of the bake at every sample it lights (falloff times
// angle times spot, where it's seen), kept so the light can be taken back
// out exactly when the world shader draws it with finer shadows
// (gl_shadow.c).  Per surface, then gathered per light.
typedef struct
{
	int			count;
	int			*lights;
	int			*styles;		// the style whose samples each light went into
	float		**shares;		// each [surface size]
	spill_t		*spill;
	int			numspill, capacity;
	float		spillbox[6];	// bounds of all rays from this surface to lava
	double		spillstart;
	qboolean	spillfading, spillchanged;
	qboolean	hasfire, bakedfire, livefire;
	int			fireframe;
} surfreach_t;

static surfreach_t	*surfreach;			// per cl.worldmodel surface
static int			numsurfreach;
static ereach_t		**lightreach;		// per light
static int			*lightreachcount;
static int			numlightreach;
static int			bakecount;			// bakes so far, so the shadows know theirs is stale

#define	IS_LAVA(style)	((style) >= STYLE_LAVA && (style) < STYLE_LAVA + NUM_LAVA_GROUPS)

static float *SlotFor (bakesurf_t *bs, int style)
{
	int		i, first = -1;

	for (i=0 ; i<bs->numslots ; i++)
		if (bs->slots[i].style == style)
			return bs->slots[i].samples;
	if (bs->numslots == ENH_MAXSTYLES)
	{	// too many: lava's into another of lava's pulses, else into the
		// first, but never the bounce's, which BounceSurface fills alone
		for (i=0 ; i<bs->numslots ; i++)
		{
			if (bs->slots[i].style == STYLE_BOUNCE)
				continue;
			if (IS_LAVA (style) && IS_LAVA (bs->slots[i].style))
				return bs->slots[i].samples;
			if (first < 0)
				first = i;
		}
		return bs->slots[first].samples;
	}
	bs->slots[bs->numslots].style = style;
	bs->slots[bs->numslots].samples = bs->buffer[bs->numslots];
	memset (bs->buffer[bs->numslots], 0, bs->size * 3 * sizeof(float));
	return bs->slots[bs->numslots++].samples;
}

// cosine-weighted hemisphere directions for skylight, shared by all samples
#define	SKY_RAYS	ENH_RAYS
static vec3_t	sky_rays[SKY_RAYS];

static void BuildSkyRays (void)
{
	int		i;
	float	u, v, r, phi;

	for (i=0 ; i<SKY_RAYS ; i++)
	{
		u = (i + 0.5f) / SKY_RAYS;
		v = fmodf (i * 0.618034f, 1.0f);
		r = sqrtf (u);
		phi = 2 * M_PI * v;
		VectorSet (sky_rays[i], r * cosf (phi), r * sinf (phi), sqrtf (max (0.0f, 1 - u)));
	}
}

void E_BounceRays (float (**dirs)[3])
{
	*dirs = sky_rays;
}

/*
================
SamplePoint

A lightmap sample's two points.  at: where its light is weighed, the
sample's own place on the face's plane, even past the polygon's edge, and
as far off it as the world shader takes its pixels (SAMPLE_LIFT), so the
light filtered between samples falls off as the shader draws it.  from:
where it's seen from, for every trace: the nearest point of the face,
kept SAMPLE_INSET in from its edges, 2 units off it.  Past the edge the
sample may be inside a wall, and the samples along a face's edge took the
light of a point toward its middle, half its width in: a wall's top under
a lamp was darker baked than drawn per pixel.  Where even that point is in
solid (a sliver of a face), it's pulled in toward the middle as before.
================
*/
#define	SAMPLE_LIFT		0.5f
#define	SAMPLE_INSET	1.0f

static void SamplePoint (msurface_t *surf, int si, int ti, vec3_t *verts, int numverts, vec3_t centroid,
	vec3_t normal, vec3_t at, vec3_t from)
{
	vec3_t	p, e, in, d;
	float	x;
	int		i, pass, step;

	TexturePoint (surf, surf->texturemins[0] + si*16, surf->texturemins[1] + ti*16, p);
	VectorMA (p, SAMPLE_LIFT, normal, at);

	// into the polygon (convex), past each edge it's beyond; twice, for a
	// corner, where going in past one edge can leave it beyond the next
	for (pass=0 ; pass<2 ; pass++)
		for (i=0 ; i<numverts ; i++)
		{
			VectorSubtract (verts[(i + 1) % numverts], verts[i], e);
			CrossProduct (normal, e, in);
			if (VectorNormalize (in) < 0.01f)
				continue;
			VectorSubtract (centroid, verts[i], d);
			if (DotProduct (d, in) < 0)
				VectorNegate (in, in);
			VectorSubtract (p, verts[i], d);
			x = DotProduct (d, in) - SAMPLE_INSET;
			if (x < 0)
				VectorMA (p, -x, in, p);
		}
	VectorMA (p, 2, normal, from);
	for (step=0 ; step<4 && PointContents (from) == CONTENTS_SOLID ; step++)
	{
		VectorSubtract (centroid, from, d);
		VectorMA (from, 0.5f, d, from);
		VectorMA (from, 1, normal, from);
	}
}

// a face's own frame: its normal, out of its front, and two ways along it
void E_SurfaceFrame (msurface_t *surf, vec3_t normal, vec3_t tangent, vec3_t bitangent)
{
	FaceNormal (surf, normal);
	E_NormalFrame (normal, tangent, bitangent);
}

void E_FacePoints (msurface_t *surf, float *out)
{
	vec3_t	verts[MAX_POLY_VERTS], centroid, normal, at;
	int		n = E_FacePolygon (surf, verts), smax = (surf->extents[0] >> 4) + 1, tmax = (surf->extents[1] >> 4) + 1, s, t;

	FaceArea (verts, n, centroid);
	FaceNormal (surf, normal);
	for (t=0 ; t<tmax ; t++)
		for (s=0 ; s<smax ; s++, out+=3)
			SamplePoint (surf, s, t, verts, n, centroid, normal, at, out);
}

void E_NormalFrame (vec3_t normal, vec3_t tangent, vec3_t bitangent)
{
	if (fabs (normal[2]) < 0.9f)
		VectorSet (tangent, 0, 0, 1);
	else
		VectorSet (tangent, 1, 0, 0);
	CrossProduct (normal, tangent, bitangent);
	VectorNormalize (bitangent);
	CrossProduct (bitangent, normal, tangent);
}

static void SurfaceBasis (msurface_t *surf, vec3_t normal, vec3_t tangent, vec3_t bitangent, vec3_t centroid)
{
	vec3_t	verts[MAX_POLY_VERTS];
	int		n;

	n = E_FacePolygon (surf, verts);
	FaceArea (verts, n, centroid);
	E_SurfaceFrame (surf, normal, tangent, bitangent);
}

static void HemisphereRay (int i, vec3_t normal, vec3_t tangent, vec3_t bitangent, vec3_t dir)
{
	int		j;

	for (j=0 ; j<3 ; j++)
		dir[j] = tangent[j] * sky_rays[i][0] + bitangent[j] * sky_rays[i][1] + normal[j] * sky_rays[i][2];
}

// The style whose samples a light of this style went into: its own, or
// where the surface had too many, the one SlotFor gave it.  Slots are only
// ever added, so one missing now was missing then, with every slot taken.
static int StyleIn (bakesurf_t *bs, int style)
{
	int		i, first = -1;

	for (i=0 ; i<bs->numslots ; i++)
		if (bs->slots[i].style == style)
			return style;
	for (i=0 ; i<bs->numslots ; i++)
	{
		if (bs->slots[i].style == STYLE_BOUNCE)
			continue;
		if (IS_LAVA (style) && IS_LAVA (bs->slots[i].style))
			return bs->slots[i].style;
		if (first < 0)
			first = i;
	}
	return first >= 0 ? bs->slots[first].style : style;
}

static void KeepShares (msurface_t *surf, bakesurf_t *bs, int numnear)
{
	surfreach_t	*sr = &surfreach[surf - cl.worldmodel->surfaces];
	float		*f, *data;
	static float zero[MAX_LIGHTMAP_SAMPLES];	// shared read-only by covered lights
	int			c, pass, n = 0, baked = 0;

	sr->count = 0;
	for (c=0 ; c<numnear ; c++)
	{
		if (bs->reach[c] != REACH_NONE)
			n++;
		if (bs->reach[c] == REACH_BAKED)
			baked++;
	}
	if (!n)
		return;
	data = malloc (n * (2 * sizeof(int) + sizeof(float *)) + baked * bs->size * sizeof(float));
	if (!data)
		return;
	sr->shares = (float **)data;
	sr->lights = (int *)(sr->shares + n);
	sr->styles = sr->lights + n;
	f = (float *)(sr->styles + n);
	// Keep the original lights first when the shader's list fills up.
	// A fully covered light can reach the face after the brush moves,
	// but has no baked contribution to subtract.
	for (pass=REACH_BAKED ; pass>=REACH_COVERED ; pass--)
		for (c=0 ; c<numnear ; c++)
		{
			if (bs->reach[c] != pass)
				continue;
			sr->lights[sr->count] = bs->near[c];
			sr->styles[sr->count] = StyleIn (bs, elights[bs->near[c]].style);
			if (pass == REACH_COVERED)
				sr->shares[sr->count] = zero;
			else
			{
				if (elights[bs->near[c]].fire)
					sr->hasfire = true;
				sr->shares[sr->count] = f;
				memcpy (f, bs->share + c*bs->size, bs->size * sizeof(float));
				f += bs->size;
			}
			sr->count++;
		}
}

static void KeepSpill (surfreach_t *sr, vec3_t p, int sample, int face, float *weights, float scale, unsigned mask)
{
	spill_t *link;
	int k;

	if (sr->numspill == sr->capacity)
	{
		int capacity = sr->capacity ? sr->capacity * 2 : 8;
		link = realloc (sr->spill, capacity * sizeof(*link));
		if (!link)
			return;
		sr->spill = link;
		sr->capacity = capacity;
	}
	if (!sr->numspill)
		ClearBounds (sr->spillbox, sr->spillbox + 3);
	AddPointToBounds (p, sr->spillbox, sr->spillbox + 3);
	link = &sr->spill[sr->numspill++];
	link->sample = sample;
	link->face = face;
	link->baked = link->visible = mask;
	link->from = link->target = link->pending = 0;
	for (k=0 ; k<LAVA_POINTS ; k++)
	{
		link->weight[k] = weights[k] * scale;
		if (weights[k] > 0)
			AddPointToBounds (lavafaces[face].points[k], sr->spillbox, sr->spillbox + 3);
	}
}

// lava's own light at a sample, added to its pulse's slot; near: the
// faces that may reach the surface
static void LavaLight (msurface_t *surf, bakesurf_t *bs, int *near, int numnear, int owner,
	vec3_t p, vec3_t normal, int sample, float *dsum)
{
	lavaface_t	*lf;
	vec3_t		d;
	float		f, w, seen, all, dist, *dst, weights[LAVA_POINTS];
	unsigned	mask;
	qboolean	reachable;
	etrace_t	tr;
	int			c, k;

	for (c=0 ; c<numnear ; c++)
	{
		lf = &lavafaces[near[c]];
		if (p[2] <= lf->maxs[2] + 0.5f)
			continue;		// it gives its light upwards
		for (k=0 ; k<3 ; k++)
			if (p[k] < lf->mins[k] - LAVA_REACH || p[k] > lf->maxs[k] + LAVA_REACH)
				break;
		if (k < 3)
			continue;
		f = FaceLight (p, normal, lf->verts, lf->numverts);
		if (f < 1e-4f)
			continue;

		// as much as is seen of it, each point by how much it gives
		seen = all = 0;
		mask = 0;
		reachable = false;
		memset (weights, 0, sizeof(weights));
		for (k=0 ; k<lf->numpoints ; k++)
		{
			VectorSubtract (lf->points[k], p, d);
			dist = DotProduct (d, d);
			if (dist < 1)
				dist = 1;
			w = DotProduct (d, normal) * -d[2];
			if (w <= 0)
				continue;
			w /= dist * dist;
			all += w;
			if (Trace (p, lf->points[k], &tr) != TR_EMPTY)
				continue;
			reachable = true;
			weights[k] = w;
			if (!Blocked (p, lf->points[k], owner))
			{
				mask |= 1u << k;
				seen += w;
			}
		}
		// Keep even a fully covered face so a door can uncover it.
		if (reachable && !owner && surfreach && baked_bouncemovers > 0)
			KeepSpill (&surfreach[surf - cl.worldmodel->surfaces], p, sample, near[c], weights, f / all, mask);
		if (seen <= 0)
			continue;
		f *= seen / all;

		dst = SlotFor (bs, lf->style) + sample * 3;
		VectorMA (dst, f, lf->color, dst);
		if (dsum)
		{
			VectorSubtract (lf->centre, p, d);
			VectorNormalize (d);
			w = f * Luminance (lf->color);
			VectorMA (dsum, w, d, dsum);
			dsum[3] += w;
		}
	}
}

// A point source right against a face concentrates its cosine response
// into a single texel. Give it a finite width near the source, tapering
// to the original response at the edge. Match LIT_FALLOFF in gl_shader.c.
float E_DiffuseDistance (float distance, float radius)
{
	float x = distance / radius;
	float width = fminf (48, radius * 0.16f) * (1 - x*x);

	return sqrtf (distance*distance + width*width);
}

static void BakeSurface (msurface_t *surf, bakesurf_t *bs, int *outstyles, qboolean bounce, float *dirout)
{
	int			smax, tmax, size, si, ti, i, j, hits, c, numnear, numlava, numverts, owner = OwnerOf (surf);
	int			lavanear[256];
	vec3_t		normal, centroid, verts[MAX_POLY_VERTS], mins, maxs;
	vec3_t		p, at, d, end, tangent, bitangent, dir;
	float		dist, ndotl, atten, spot, *dst, x, *dsum;
	vec3_t		skydir;
	elight_t	*l;
	etrace_t	tr;
	qboolean	keep;

	smax = (surf->extents[0] >> 4) + 1;
	tmax = (surf->extents[1] >> 4) + 1;
	size = smax * tmax;
	bs->size = size;
	bs->numslots = 0;
	if (bounce)
		SlotFor (bs, STYLE_BOUNCE);		// first, so a face lit in many styles keeps it

	SurfaceBasis (surf, normal, tangent, bitangent, centroid);
	numverts = E_FacePolygon (surf, verts);
	ClearBounds (mins, maxs);
	for (j=0 ; j<numverts ; j++)
		AddPointToBounds (verts[j], mins, maxs);

	// cheap reject against the face's bounds
	numnear = 0;
	for (i=0, l=elights ; i<num_elights ; i++, l++)
	{
		for (j=0 ; j<3 ; j++)
			if (l->origin[j] < mins[j] - l->radius || l->origin[j] > maxs[j] + l->radius)
				break;
		if (j == 3)
			bs->near[numnear++] = i;
	}

	// lava's faces that may light it: in reach, and under some of it
	numlava = 0;
	for (i=0 ; i<numlavafaces && numlava < 256 ; i++)
	{
		for (j=0 ; j<3 ; j++)
			if (lavafaces[i].mins[j] > maxs[j] + LAVA_REACH || lavafaces[i].maxs[j] < mins[j] - LAVA_REACH)
				break;
		if (j == 3 && maxs[2] > lavafaces[i].maxs[2])
			lavanear[numlava++] = i;
	}

	// each light's share, once the samples are final
	keep = surfreach && surf >= cl.worldmodel->surfaces && surf < cl.worldmodel->surfaces + cl.worldmodel->numsurfaces;
	if (keep && numnear * size > bs->sharesize)
	{
		free (bs->share);
		bs->sharesize = numnear * size;
		bs->share = malloc (bs->sharesize * sizeof(float));
		if (!bs->share)
			bs->sharesize = 0;
	}
	if (keep && numnear && !bs->share)
		keep = false;
	if (keep)
	{
		memset (bs->reach, 0, numnear);
		memset (bs->share, 0, numnear * size * sizeof(float));
	}

	// a lamp's own face, as Quake II has them: light on it that isn't thrown
	// from it, or taken up by the bounce (DirectLightAt)
	if (SelfLit (surf))
	{
		dst = SlotFor (bs, STYLE_GLOW);
		for (i=0 ; i<size*3 ; i++)
			dst[i] = PANEL_SHOWN;
	}

	for (ti=0 ; ti<tmax ; ti++)
		for (si=0 ; si<smax ; si++)
		{
			// each light weighed at the sample's place, seen from the face
			SamplePoint (surf, si, ti, verts, numverts, centroid, normal, at, p);
			// where its light comes from, each way weighted by how much
			dsum = dirout ? dirout + (ti * smax + si) * 4 : NULL;
			if (dsum)
				dsum[0] = dsum[1] = dsum[2] = dsum[3] = 0;

			for (c=0 ; c<numnear ; c++)
			{
				l = elights + bs->near[c];
				VectorSubtract (l->origin, at, d);
				dist = Length (d);
				if (dist >= l->radius || dist < 0.001f)
					continue;
				ndotl = DotProduct (d, normal) / E_DiffuseDistance (dist, l->radius);
				if (ndotl <= 0)
					continue;
				x = dist / l->radius;
				atten = powf (1 - x*x, l->exponent);
				spot = 1;
				if (l->spot)
				{
					x = -DotProduct (d, l->spotdir) / dist;
					if (x <= l->cosouter)
						continue;
					if (x < l->cosinner)
					{
						x = (x - l->cosouter) / (l->cosinner - l->cosouter);
						spot = x * x * (3 - 2 * x);
					}
				}
				if (Trace (p, l->origin, &tr) != TR_EMPTY)
					continue;
				if (keep && bs->reach[c] == REACH_NONE)
					bs->reach[c] = REACH_COVERED;
				if (Blocked (p, l->origin, owner))
					continue;

				dst = SlotFor (bs, l->style) + (ti * smax + si) * 3;
				x = l->intensity * atten * ndotl * spot;
				VectorMA (dst, x, l->color, dst);
				if (dsum)
				{
					VectorMA (dsum, x * Luminance (l->color) / dist, d, dsum);
					dsum[3] += x * Luminance (l->color);
				}
				if (keep)
				{
					bs->reach[c] = REACH_BAKED;
					bs->share[c*size + ti*smax + si] = atten * ndotl * spot;
				}
			}
			if (numlava)
				LavaLight (surf, bs, lavanear, numlava, owner, p, normal, ti * smax + si, dsum);

			if (!map_has_sky)
				continue;

			// sunlight, where the sky can be seen toward the sun
			ndotl = DotProduct (sun_dir, normal);
			if (ndotl > 0)
			{
				VectorMA (p, 8192, sun_dir, end);
				if (SeesSky (p, end, owner))
				{
					dst = SlotFor (bs, STYLE_SUN) + (ti * smax + si) * 3;
					VectorMA (dst, sun_strength * ndotl, sun_color, dst);
					if (dsum)
					{
						VectorMA (dsum, sun_strength * ndotl * Luminance (sun_color), sun_dir, dsum);
						dsum[3] += sun_strength * ndotl * Luminance (sun_color);
					}
				}
			}

			// skylight: how much of the hemisphere is sky
			hits = 0;
			VectorClear (skydir);
			for (i=0 ; i<SKY_RAYS ; i++)
			{
				HemisphereRay (i, normal, tangent, bitangent, dir);
				VectorMA (p, 4096, dir, end);
				if (SeesSky (p, end, owner))
				{
					hits++;
					VectorAdd (skydir, dir, skydir);
				}
			}
			if (hits)
			{
				dst = SlotFor (bs, STYLE_SKY) + (ti * smax + si) * 3;
				VectorMA (dst, SKY_GIVES * hits / SKY_RAYS, sky_color, dst);
				if (dsum)
				{
					// from the sky it sees, as much as it sees
					VectorNormalize (skydir);
					x = SKY_GIVES * hits / SKY_RAYS * Luminance (sky_color);
					VectorMA (dsum, x, skydir, dsum);
					dsum[3] += x;
				}
			}
		}

	if (surfreach)
	{
		surfreach_t *sr = &surfreach[surf - cl.worldmodel->surfaces];
		for (i=0 ; i<sr->numspill ; i++)
		{
			spill_t *link = &sr->spill[i];
			int style = lavafaces[link->face].style;
			// A fully hidden pool also needs its pulse when uncovered.
			if (!link->baked && bs->numslots < ENH_MAXSTYLES)
				SlotFor (bs, style);
			link->style = StyleIn (bs, style);
		}
	}
	for (i=0 ; i<ENH_MAXSTYLES ; i++)
		outstyles[i] = i < bs->numslots ? bs->slots[i].style : 255;
	if (keep)
		KeepShares (surf, bs, numnear);
}

/*
================
Bounce

Light reaching a sample after one bounce: rays over the hemisphere pick up
the direct light where they land, coloured by that wall's mean colour.
Runs after every surface's direct light is
in, and only writes each surface's own bounce slot.  A ray into lava
ends there: what lava gives is in already (LavaLight), and the floor
under it, lit by the pool's lights, can't be seen through it.  With
r_bouncemovers a ray also stops at a brush entity where it starts, a
closed door or a lift where it waits, and takes the light on it.
================
*/
static float BakeTimeScale (int style)
{
	if (style < 64)
		return r_maplights.value;
	if (style >= STYLE_PANEL && style < STYLE_PANEL + numpanels)
		return r_glowlights.value * panels[style - STYLE_PANEL].mean;
	switch (style)
	{
	case STYLE_GLOW:	return r_glowlights.value;
	case STYLE_SUN:		return r_sun.value;
	case STYLE_SKY:		return r_skylight.value;
	case STYLE_SLIME:	return r_slimelight.value;
	case STYLE_BOUNCE:	return 0;
	}
	return r_lavalight.value * 0.75f;
}

static void DirectLightAt (msurface_t *surf, float s, float t, vec3_t out)
{
	int		smax, tmax, ds, dt, k, idx;
	float	*src, scale;

	VectorClear (out);
	if (!surf->enh_samples || SelfLit (surf))
		return;
	smax = (surf->extents[0] >> 4) + 1;
	tmax = (surf->extents[1] >> 4) + 1;
	ds = bound (0, (int)((s - surf->texturemins[0] + 8) / 16), smax - 1);
	dt = bound (0, (int)((t - surf->texturemins[1] + 8) / 16), tmax - 1);
	idx = (dt * smax + ds) * 3;
	src = surf->enh_samples;
	for (k=0 ; k<ENH_MAXSTYLES && surf->enh_styles[k] != 255 ; k++, src += smax * tmax * 3)
		if ((scale = BakeTimeScale (surf->enh_styles[k])) != 0)	// not the bounce, which may be changing (MovedApply)
			VectorMA (out, scale, src + idx, out);
}

/*
================
RayLight

What a bounce ray brings back: the direct light where it first strikes
the world or one of the brush entities given (not its own, skip), times
that face's local material colour. Nothing if it began in a wall or inside
one of them, or meets the sky or lava first. The world's trace from p to
end is given (r, tr); they are looked for only before where it stopped.
================
*/
static void RayLight (vec3_t p, vec3_t end, int r, etrace_t *tr, blocker_t *list, int count, int skip, vec3_t out)
{
	etrace_t	mtr, nearest, *best = NULL;
	blocker_t	*b;
	vec3_t		s, e, d, stop, lo, hi;
	float		bestdist = 1e30f, dist, ss, tt;
	msurface_t	*hit;
	int			i;

	VectorClear (out);
	VectorCopy (end, stop);
	if (r != TR_EMPTY)
	{
		if (!tr->hit)
			return;		// it began in a wall
		VectorSubtract (tr->point, p, d);
		bestdist = DotProduct (d, d);
		VectorCopy (tr->point, stop);
		if (r == TR_SOLID)
			best = tr;
	}
	for (i=0 ; i<3 ; i++)
	{
		lo[i] = min (p[i], stop[i]) - 1;
		hi[i] = max (p[i], stop[i]) + 1;
	}
	for (i=0, b=list ; i<count ; i++, b++)
	{
		if (b->mins[0] > hi[0] || b->maxs[0] < lo[0] || b->mins[1] > hi[1] || b->maxs[1] < lo[1]
			|| b->mins[2] > hi[2] || b->maxs[2] < lo[2])
			continue;		// not near: quicker than the next
		if (b->submodel == skip || !SegmentMeetsBox (p, stop, b->mins, b->maxs))
			continue;
		E_BrushLocal (&b->pose, p, s);
		E_BrushLocal (&b->pose, stop, e);
		memset (&mtr, 0, sizeof(mtr));
		if (RecursiveTrace (b->head, s, e, &mtr) != TR_SOLID)
			continue;
		if (!mtr.hit)
			return;		// it began inside this one: covered
		VectorSubtract (mtr.point, s, d);
		dist = DotProduct (d, d);
		if (dist < bestdist)
		{
			bestdist = dist;
			nearest = mtr;
			best = &nearest;
		}
	}
	if (!best || !(hit = SurfaceAtHit (best, &ss, &tt)))
		return;
	DirectLightAt (hit, ss, tt, out);
	ReflectedColour (hit, ss, tt, d);
	for (i=0 ; i<3 ; i++)
		out[i] *= d[i];
}

// how far a bounce ray went before it struck something, kept for the light
// bouncing from what moves (gl_bounce.c, MovedSurface): 65535 for as far as
// it looked, 0 only if it began in a wall
static unsigned short SeenDistance (int r, etrace_t *tr, vec3_t p)
{
	vec3_t	d;
	float	dist;

	if (r == TR_EMPTY)
		return 65535;
	if (!tr->hit)
		return 0;		// it began in a wall
	VectorSubtract (tr->point, p, d);
	dist = sqrtf (DotProduct (d, d));
	return dist < 1 ? 1 : dist < 65534 ? (unsigned short)dist : 65534;
}

// the end of what a bounce ray saw, as SeenDistance kept it
static void SeenEnd (vec3_t p, vec3_t dir, int seen, vec3_t out)
{
	VectorMA (p, seen == 65535 ? 2048 : seen + 2, dir, out);
}

// the blockers a surface's bounce rays might strike, but its own: those
// before its face and within the rays' reach of it
static int NearBlockers (msurface_t *surf, vec3_t normal, int owner, blocker_t *out)
{
	vec3_t		verts[MAX_POLY_VERTS], mins, maxs;
	blocker_t	*b;
	float		d;
	int			i, j, n, count = 0;

	n = E_FacePolygon (surf, verts);
	if (!n)
		return 0;
	ClearBounds (mins, maxs);
	for (i=0 ; i<n ; i++)
		AddPointToBounds (verts[i], mins, maxs);
	for (i=0, b=blockers ; i<numblockers ; i++, b++)
	{
		if (b->submodel == owner)
			continue;
		d = -DotProduct (verts[0], normal);		// its farthest corner from the face, out of its front
		for (j=0 ; j<3 ; j++)
			d += normal[j] * (normal[j] > 0 ? b->maxs[j] + 1 : b->mins[j] - 1);
		if (d < 0)
			continue;
		for (j=0 ; j<3 ; j++)
			if (b->mins[j] - 1 > maxs[j] + 2100 || b->maxs[j] + 1 < mins[j] - 2100)
				break;
		if (j == 3)
			out[count++] = *b;
	}
	return count;
}

static void BounceSurface (msurface_t *surf, float *box)
{
	int			smax, tmax, size, si, ti, i, k, r, owner, count, numverts;
	vec3_t		normal, tangent, bitangent, centroid, p, at, dir, end, light, sum, reach;
	vec3_t		verts[MAX_POLY_VERTS];
	float		*dst;
	etrace_t	tr;
	unsigned short	*seen;
	blocker_t	nearby[MAX_BLOCKERS];

	for (k=0 ; k<ENH_MAXSTYLES ; k++)
		if (surf->enh_styles[k] == STYLE_BOUNCE)
			break;
	if (k == ENH_MAXSTYLES)
		return;

	smax = (surf->extents[0] >> 4) + 1;
	tmax = (surf->extents[1] >> 4) + 1;
	size = smax * tmax;
	dst = surf->enh_samples + k * size * 3;
	owner = OwnerOf (surf);
	if (box)
		ClearBounds (box, box + 3);

	SurfaceBasis (surf, normal, tangent, bitangent, centroid);
	numverts = E_FacePolygon (surf, verts);
	count = baked_bouncemovers > 0 ? NearBlockers (surf, normal, owner, nearby) : 0;
	for (ti=0 ; ti<tmax ; ti++)
		for (si=0 ; si<smax ; si++)
		{
			SamplePoint (surf, si, ti, verts, numverts, centroid, normal, at, p);
			if (surf->enh_points)
				VectorCopy (p, surf->enh_points + (ti * smax + si) * 3);
			seen = surf->enh_seen ? surf->enh_seen + (ti * smax + si) * SKY_RAYS : NULL;
			VectorClear (sum);
			for (i=0 ; i<SKY_RAYS ; i++)
			{
				HemisphereRay (i, normal, tangent, bitangent, dir);
				VectorMA (p, 2048, dir, end);
				r = TraceToLava (p, end, &tr);
				if (seen)
				{
					seen[i] = SeenDistance (r, &tr, p);
					if (box && seen[i])
					{
						SeenEnd (p, dir, seen[i], reach);
						AddPointToBounds (p, box, box + 3);
						AddPointToBounds (reach, box, box + 3);
					}
				}
				RayLight (p, end, r, &tr, nearby, count, owner, light);
				VectorAdd (sum, light, sum);
			}
			VectorScale (sum, 1.0f / SKY_RAYS, dst + (ti * smax + si) * 3);
			if (surf->enh_dir)		// from all round: no one way
				surf->enh_dir[(ti * smax + si) * 4 + 3] += Luminance (sum) / SKY_RAYS;
		}
}

/*
=============================================================================

THE BOUNCE FOLLOWING WHAT MOVES

The bake's bounce rays stop at the brush entities where they start. As
a door opens or a lift travels through the room, the world's
rays that pass where it was or where it is now are traced again in the
background: once with each brush entity where the bounce has it, once
with them where they are.  What that changes is added to the samples'
bounce and faded in. Translated faces sample the room as they travel
(BrushBounce).

=============================================================================
*/

#define	MOVED_INTERVAL	0.075	// one job at a time while moving
#define	MOVED_FADE		0.09	// overlap the next snapshot for continuous movement
#define	MAX_FADING		8192

typedef struct
{
	int		surf;		// its number in the world model
	float	*fade;		// as enh_fade
} moved_t;

typedef struct
{
	SDL_Thread	*thread;
	SDL_atomic_t	done, cancel;
	model_t		*model;
	blocker_t	from[MAX_BLOCKERS], to[MAX_BLOCKERS];	// where the bounce has them, where they are
	int			fromcount, count;
	int			changed[MAX_BLOCKERS];		// those that moved, among them
	int			numchanged;
	moved_t		*out;
	int			numout, maxout;
	int			looked, traced;				// rays looked at, and traced again
	double		ms;
} movedjob_t;

static float		(*seenbox)[6];			// per surface: what its bounce rays saw of the world, mins and maxs
static double		nextsnapshot;
static movedjob_t	movedjob;
static msurface_t	*fading[MAX_FADING];	// surfaces whose bounce is fading to a new one
static float		*fadeblock[MAX_FADING];	// ...their enh_fade, freed here even when the map is gone
static double		fadestart[MAX_FADING];
static int			numfading;

static int BounceSlot (msurface_t *surf)
{
	int		k;

	for (k=0 ; k<ENH_MAXSTYLES && surf->enh_styles[k] != 255 ; k++)
		if (surf->enh_styles[k] == STYLE_BOUNCE)
			return k;
	return -1;
}

// with SegmentMeetsBox's unit to spare
static qboolean BoxesMeet (float *amins, float *amaxs, float *bmins, float *bmaxs)
{
	return amins[0] <= bmaxs[0] + 1 && amaxs[0] >= bmins[0] - 1 && amins[1] <= bmaxs[1] + 1
		&& amaxs[1] >= bmins[1] - 1 && amins[2] <= bmaxs[2] + 1 && amaxs[2] >= bmins[2] - 1;
}

static qboolean RayNearMoved (blocker_t **boxes, int n, vec3_t p, vec3_t reach)
{
	int i;

	for (i=0 ; i<n ; i++)
		if (SegmentMeetsBox (p, reach, boxes[i]->mins, boxes[i]->maxs))
			return true;
	return false;
}

// A moving door repeatedly crosses the same rays. The world part of
// each trace stays fixed until the next bake. Index by the sample's
// distance entry (one per ray), checking the key on every cache hit.
// Only the bounce worker accesses this table, and collisions just retrace.
#define WORLD_RAY_CACHE 65536
typedef struct
{
	const unsigned short *key;
	etrace_t trace;
	int result;
} worldray_t;

static worldray_t worldrays[WORLD_RAY_CACHE];

static worldray_t *WorldRay (unsigned short *key, vec3_t p, vec3_t end)
{
	unsigned index = (unsigned)(key - seen_pool);
	worldray_t *ray = &worldrays[index % WORLD_RAY_CACHE];

	if (ray->key != key)
	{
		ray->result = TraceToLava (p, end, &ray->trace);
		ray->key = key;
	}
	return ray;
}

// A surface's seen box includes the start and end of every bounce ray.
// Filter both snapshots once here, preserving blocker order for ties.
static int NearbyBlockers (float *box, blocker_t *list, int count, blocker_t *out)
{
	int i, n = 0;

	for (i=0 ; i<count ; i++)
		if (BoxesMeet (box, box + 3, list[i].mins, list[i].maxs))
			out[n++] = list[i];
	return n;
}

// Test only the old and new boxes that overlap this surface's rays.
static int MovedBoxes (movedjob_t *job, float *box, blocker_t **boxes)
{
	int c, n = 0;
	blocker_t *b;

	for (c=0 ; c<job->numchanged ; c++)
	{
		int idx = job->changed[c];
		b = &job->to[idx];
		if (BoxesMeet (box, box + 3, b->mins, b->maxs))
			boxes[n++] = b;
		if (idx >= job->fromcount)
			continue;
		b = &job->from[idx];
		if (BoxesMeet (box, box + 3, b->mins, b->maxs))
			boxes[n++] = b;
	}
	return n;
}

// a world surface's samples, each ray near one that moved traced both ways:
// what its bounce gains, in a new enh_fade, or NULL for nothing
static float *MovedSurface (movedjob_t *job, msurface_t *surf, float *box)
{
	int			size, idx, i, n, before, after;
	vec3_t		normal, tangent, bitangent, dirs[SKY_RAYS], end, reach, was, now;
	float		*p, *diff = NULL;
	unsigned short	*seen;
	blocker_t *boxes[MAX_BLOCKERS*2], from[MAX_BLOCKERS], to[MAX_BLOCKERS];
	worldray_t *ray;

	n = MovedBoxes (job, box, boxes);
	if (!n)
		return NULL;

	before = NearbyBlockers (box, job->from, job->fromcount, from);
	after = NearbyBlockers (box, job->to, job->count, to);
	size = ((surf->extents[0] >> 4) + 1) * ((surf->extents[1] >> 4) + 1);
	E_SurfaceFrame (surf, normal, tangent, bitangent);
	for (i=0 ; i<SKY_RAYS ; i++)
		HemisphereRay (i, normal, tangent, bitangent, dirs[i]);
	for (idx=0 ; idx<size ; idx++)
	{
		p = surf->enh_points + idx * 3;
		seen = surf->enh_seen + idx * SKY_RAYS;
		for (i=0 ; i<SKY_RAYS ; i++)
		{
			if (!seen[i])
				continue;		// it began in a wall
			SeenEnd (p, dirs[i], seen[i], reach);
			job->looked++;
			if (!RayNearMoved (boxes, n, p, reach))
				continue;
			job->traced++;
			VectorMA (p, 2048, dirs[i], end);
			ray = WorldRay (seen + i, p, end);
			RayLight (p, end, ray->result, &ray->trace, from, before, 0, was);
			RayLight (p, end, ray->result, &ray->trace, to, after, 0, now);
			if (VectorCompare (was, now))
				continue;
			if (!diff && !(diff = calloc (1 + size * 3, sizeof(float))))
				return NULL;
			diff[1 + idx*3 + 0] += (now[0] - was[0]) / SKY_RAYS;
			diff[1 + idx*3 + 1] += (now[1] - was[1]) / SKY_RAYS;
			diff[1 + idx*3 + 2] += (now[2] - was[2]) / SKY_RAYS;
		}
	}
	return diff;
}

// Cull whole surfaces first. With only one or two nearby blockers it
// costs less to test them directly than to check the previous poses too.
// Include stationary brushes so overlapping doors still block each ray.
static void MovedSpill (movedjob_t *job, msurface_t *surf, surfreach_t *sr)
{
	blocker_t *boxes[MAX_BLOCKERS*2], nearby[MAX_BLOCKERS];
	int i, k, count, n;

	n = MovedBoxes (job, sr->spillbox, boxes);
	if (!n)
		return;
	count = NearbyBlockers (sr->spillbox, job->to, job->count, nearby);

	for (i=0 ; i<sr->numspill ; i++)
	{
		spill_t *link = &sr->spill[i];
		lavaface_t *lf = &lavafaces[link->face];
		float *p = surf->enh_points + link->sample * 3;
		unsigned mask = link->visible;

		for (k=0 ; k<lf->numpoints ; k++)
		{
			if (!link->weight[k] || (count > 2 && !RayNearMoved (boxes, n, p, lf->points[k])))
				continue;
			if (BlockedBy (p, lf->points[k], 0, nearby, count))
				mask &= ~(1u << k);
			else
				mask |= 1u << k;
		}
		if (mask == link->visible)
			continue;
		link->visible = mask;
		link->pending = 0;
		for (k=0 ; k<lf->numpoints ; k++)
		{
			unsigned bit = 1u << k;
			if ((mask ^ link->baked) & bit)
				link->pending += (mask & bit) ? link->weight[k] : -link->weight[k];
		}
		sr->spillchanged = true;
	}
}

static int MovedThread (void *data)
{
	movedjob_t	*job = data;
	model_t		*m = job->model;
	msurface_t	*surf;
	moved_t		*grown;
	float		*diff;
	double		t = CPU_Now ();
	int			i;

	for (i=0, surf=m->surfaces ; i<m->numsurfaces && !SDL_AtomicGet (&job->cancel) ; i++, surf++)
	{
		if (!surf->enh_points || !surf->enh_seen || OwnerOf (surf) || BounceSlot (surf) < 0)
			continue;
		if (surfreach && surfreach[i].numspill)
			MovedSpill (job, surf, &surfreach[i]);
		if (!(diff = MovedSurface (job, surf, seenbox[i])))
			continue;
		if (job->numout == job->maxout)
		{
			grown = realloc (job->out, (job->maxout * 2 + 64) * sizeof(moved_t));
			if (!grown)
			{
				free (diff);
				break;
			}
			job->out = grown;
			job->maxout = job->maxout * 2 + 64;
		}
		job->out[job->numout].surf = i;
		job->out[job->numout].fade = diff;
		job->numout++;
	}
	job->ms = (CPU_Now () - t) * 1000;
	SDL_AtomicSet (&job->done, 1);
	return 0;
}

static void MovedFreeOut (void)
{
	int		i;

	for (i=0 ; i<movedjob.numout ; i++)
		free (movedjob.out[i].fade);
	movedjob.numout = 0;
}

// the job stopped and its fades let go of; the surfaces' enh_fade are left
// for the bake to clear, or go with the map
static void MovedStop (void)
{
	int		i;

	if (movedjob.thread)
	{
		SDL_AtomicSet (&movedjob.cancel, 1);
		SDL_WaitThread (movedjob.thread, NULL);
		movedjob.thread = NULL;
	}
	MovedFreeOut ();
	for (i=0 ; i<numfading ; i++)
		free (fadeblock[i]);
	numfading = 0;
}

void E_StopWork (void)
{
	MovedStop ();
	R_BounceStop ();
	R_WaterLightStop ();
}

// as the bake has them: each blocker where it starts
static void MovedReset (void)
{
	memset (worldrays, 0, sizeof(worldrays));
	movedjob.count = numblockers;
	memcpy (movedjob.to, blockers, numblockers * sizeof(blocker_t));
	nextsnapshot = 0;
}

// Blend from the colour on screen even when a new snapshot arrives
// mid-transition. Leave the baked samples intact for the bounce worker.
static float SpillMix (surfreach_t *sr)
{
	float t = bound (0, (realtime - sr->spillstart) / MOVED_FADE, 1);
	return t * t * (3 - 2*t);
}

static void ApplySpill (surfreach_t *sr)
{
	float mix = SpillMix (sr);
	int i;

	for (i=0 ; i<sr->numspill ; i++)
	{
		spill_t *link = &sr->spill[i];
		link->from += mix * (link->target - link->from);
		link->target = link->pending;
	}
	sr->spillchanged = false;
	sr->spillstart = realtime;
	sr->spillfading = true;
}

// the job's changes added to the samples' bounce, fading in from what
// was shown
static void MovedApply (void)
{
	model_t		*m = cl.worldmodel;
	msurface_t	*surf;
	moved_t		*o;
	float		*dst, *old;
	int			i, j, k, c, size;

	for (i=0 ; i<numsurfreach ; i++)
		if (surfreach[i].spillchanged)
			ApplySpill (&surfreach[i]);
	for (i=0, o=movedjob.out ; i<movedjob.numout ; i++, o++)
	{
		surf = m->surfaces + o->surf;
		k = BounceSlot (surf);
		size = ((surf->extents[0] >> 4) + 1) * ((surf->extents[1] >> 4) + 1);
		dst = surf->enh_samples + k * size * 3;
		for (j=0 ; j<size*3 ; j++)
			dst[j] = max (0, dst[j] + o->fade[1+j]);
		surf->enh_cached[k] = -1;
		o->fade[0] = 1;
		if ((old = surf->enh_fade) != NULL)
		{
			// one still fading: what's left of it comes in with this
			for (j=0 ; j<size*3 ; j++)
				o->fade[1+j] += old[1+j] * old[0];
			for (c=0 ; c<numfading && fading[c] != surf ; c++)
				;
			if (c < numfading)
			{
				fadeblock[c] = o->fade;
				fadestart[c] = realtime;
			}
			free (old);
			surf->enh_fade = o->fade;
		}
		else if (numfading < MAX_FADING)
		{
			fading[numfading] = surf;
			fadeblock[numfading] = o->fade;
			fadestart[numfading] = realtime;
			numfading++;
			surf->enh_fade = o->fade;
		}
		else
			free (o->fade);		// too many at once: in at once
		o->fade = NULL;
	}
	movedjob.numout = 0;
}

static void MovedFade (void)
{
	msurface_t	*surf;
	float		left;
	int			i;

	for (i=0 ; i<numfading ; )
	{
		left = 1 - (realtime - fadestart[i]) / MOVED_FADE;
		if (left > 0)
		{
			left = left * left * (3 - 2 * left);
			if (fadeblock[i][0] != left)
			{
				fadeblock[i][0] = left;
				fading[i]->enh_cached[BounceSlot (fading[i])] = -1;		// built again
			}
			i++;
			continue;
		}
		// in: built once more without it
		surf = fading[i];
		surf->enh_cached[BounceSlot (surf)] = -1;
		surf->enh_fade = NULL;
		free (fadeblock[i]);
		numfading--;
		fading[i] = fading[numfading];
		fadeblock[i] = fadeblock[numfading];
		fadestart[i] = fadestart[numfading];
	}
}

// Keep the last known positions for entities outside the client's view.
// Trains omitted from the initial bake join on their first appearance.
static void MovedLook (void)
{
	int i, j, n;
	char names[64];

	if (movedjob.thread)
	{
		if (!SDL_AtomicGet (&movedjob.done))
			return;
		SDL_WaitThread (movedjob.thread, NULL);
		movedjob.thread = NULL;
		names[0] = 0;
		for (i=0 ; i<movedjob.numchanged && strlen (names) < sizeof(names) - 8 ; i++)
			sprintf (names + strlen (names), " *%i", movedjob.to[movedjob.changed[i]].submodel);
		Con_DPrintf ("bounce of what moves:%s moved, %i rays looked at, %i traced again, %i surfaces changed, %.1f ms\n",
			names, movedjob.looked, movedjob.traced, movedjob.numout, movedjob.ms);
		MovedApply ();
	}
	if (baked_bouncemovers <= 0 || !seenbox || realtime < nextsnapshot)
		return;

	n = 0;
	movedjob.fromcount = movedjob.count;
	memcpy (movedjob.from, movedjob.to, movedjob.count * sizeof(blocker_t));
	for (j=0 ; j<nummovers ; j++)
	{
		blocker_t *b = &movers[j];
		if (cl_entities[b->entnum].alpha == ENTALPHA_ZERO)
			continue;
		for (i=0 ; i<movedjob.fromcount ; i++)
			if (movedjob.from[i].entnum == b->entnum && movedjob.from[i].submodel == b->submodel)
				break;
		if (i == movedjob.fromcount)
		{
			if (movedjob.count == MAX_BLOCKERS)
				continue;
			i = movedjob.count++;
			// Same bounds for ray culling, absent from the old lighting.
			movedjob.from[i] = *b;
		}
		else if (VectorCompare (b->pose.origin, movedjob.from[i].pose.origin)
			&& VectorCompare (b->pose.angles, movedjob.from[i].pose.angles))
			continue;
		movedjob.to[i] = *b;
		movedjob.changed[n++] = i;
	}
	// Poll cheaply while idle so the first move starts a job promptly.
	nextsnapshot = realtime + (n ? MOVED_INTERVAL : 0.016);
	if (!n)
		return;
	movedjob.model = cl.worldmodel;
	movedjob.numchanged = n;
	movedjob.looked = movedjob.traced = 0;
	SDL_AtomicSet (&movedjob.done, 0);
	SDL_AtomicSet (&movedjob.cancel, 0);
	movedjob.thread = SDL_CreateThread (MovedThread, "bounce", &movedjob);
	if (!movedjob.thread)
	{
		MovedThread (&movedjob);	// no thread: done here
		MovedApply ();
	}
}

/*
================
Bake threads

Surfaces are independent, so threads take them in turn.  The first pass
bakes each into a block of its own, as big as the styles it turned out to
need; the second puts the blocks in one allocation for all, sized from
them; the third bounces the light.  (The first pass only counted the
styles once, and the second baked it all again: a third of the bake.)
================
*/
typedef struct
{
	SDL_atomic_t	next;
	int				pass;
	int				*numstyles;		// per surface
	int				*offsets;		// per surface, into sample_pool
	int				*diroffsets;	// and into dir_pool
	float			**baked;		// per surface, till it's placed: its styles' samples, then its directions
	byte			(*styles)[ENH_MAXSTYLES];
} bakejob_t;

static int BakeThread (void *data)
{
	bakejob_t	*job = data;
	model_t		*m = cl.worldmodel;
	bakesurf_t	*bs;
	msurface_t	*surf;
	int			i, styles[ENH_MAXSTYLES], k, size;
	float		dir[MAX_LIGHTMAP_SAMPLES*4], *b;

	bs = malloc (sizeof(*bs));
	if (!bs)
		return 0;
	bs->share = NULL;
	bs->sharesize = 0;

	while ((i = SDL_AtomicAdd (&job->next, 1)) < m->numsurfaces)
	{
		surf = m->surfaces + i;
		if (surf->flags & (SURF_DRAWSKY | SURF_DRAWTURB))
			continue;
		if (job->pass == 0)
		{
			BakeSurface (surf, bs, styles, true, dir);
			size = bs->size;
			b = bs->numslots ? malloc ((bs->numslots * size * 3 + size * 4) * sizeof(float)) : NULL;
			if (!b)
			{
				// out of memory: it isn't baked, and no light keeps a share of it
				if (surfreach)
				{
					free (surfreach[i].shares);
					surfreach[i].shares = NULL;
					surfreach[i].count = 0;
				}
				continue;
			}
			for (k=0 ; k<bs->numslots ; k++)
				memcpy (b + k * size * 3, bs->slots[k].samples, size * 3 * sizeof(float));
			memcpy (b + bs->numslots * size * 3, dir, size * 4 * sizeof(float));
			for (k=0 ; k<ENH_MAXSTYLES ; k++)
				job->styles[i][k] = styles[k];
			job->baked[i] = b;
			job->numstyles[i] = bs->numslots;
		}
		else if (job->pass == 1 && job->baked[i])
		{
			size = ((surf->extents[0] >> 4) + 1) * ((surf->extents[1] >> 4) + 1);
			b = job->baked[i];
			surf->enh_samples = sample_pool + job->offsets[i];
			surf->enh_dir = dir_pool ? dir_pool + job->diroffsets[i] : NULL;
			surf->enh_points = point_pool ? point_pool + job->diroffsets[i] / 4 * 3 : NULL;
			surf->enh_seen = seen_pool ? seen_pool + job->diroffsets[i] / 4 * SKY_RAYS : NULL;
			memcpy (surf->enh_samples, b, job->numstyles[i] * size * 3 * sizeof(float));
			if (surf->enh_dir)
				memcpy (surf->enh_dir, b + job->numstyles[i] * size * 3, size * 4 * sizeof(float));
			for (k=0 ; k<ENH_MAXSTYLES ; k++)
			{
				surf->enh_styles[k] = job->styles[i][k];
				surf->enh_cached[k] = -1;
			}
			free (b);
			job->baked[i] = NULL;
		}
		else if (job->pass == 2 && surf->enh_samples)
			BounceSurface (surf, seenbox ? seenbox[i] : NULL);
	}
	free (bs->share);
	free (bs);
	return 0;
}

static void RunBakeThreads (bakejob_t *job)
{
	SDL_Thread	*threads[64];
	int			i, n;

	SDL_AtomicSet (&job->next, 0);
	n = bound (1, SDL_GetCPUCount (), 64);
	for (i=0 ; i<n ; i++)
		threads[i] = SDL_CreateThread (BakeThread, "bake", job);
	for (i=0 ; i<n ; i++)
		if (threads[i])
			SDL_WaitThread (threads[i], NULL);
		else
			BakeThread (job);	// no thread: do the work here
}

static void FreeReach (void)
{
	int		i;

	if (surfreach)
		for (i=0 ; i<numsurfreach ; i++)
		{
			free (surfreach[i].shares);		// the surface's one block
			free (surfreach[i].spill);
		}
	free (surfreach);
	surfreach = NULL;
	numsurfreach = 0;
	if (lightreach)
		for (i=0 ; i<numlightreach ; i++)
			free (lightreach[i]);
	free (lightreach);
	lightreach = NULL;
	free (lightreachcount);
	lightreachcount = NULL;
	numlightreach = 0;
}

// each light's surfaces, from each surface's lights
static void GatherReach (void)
{
	model_t		*m = cl.worldmodel;
	surfreach_t	*sr;
	ereach_t	*r;
	int			i, j, l;

	lightreach = calloc (num_elights, sizeof(ereach_t *));
	lightreachcount = calloc (num_elights, sizeof(int));
	if (!lightreach || !lightreachcount)
		return;
	numlightreach = num_elights;
	for (i=0, sr=surfreach ; i<m->numsurfaces ; i++, sr++)
		for (j=0 ; j<sr->count ; j++)
			lightreachcount[sr->lights[j]]++;
	for (l=0 ; l<num_elights ; l++)
	{
		if (lightreachcount[l])
			lightreach[l] = malloc (lightreachcount[l] * sizeof(ereach_t));
		lightreachcount[l] = 0;		// counted again as they're filled
	}
	for (i=0, sr=surfreach ; i<m->numsurfaces ; i++, sr++)
		for (j=0 ; j<sr->count ; j++)
		{
			l = sr->lights[j];
			if (!lightreach[l])
				continue;
			r = &lightreach[l][lightreachcount[l]++];
			r->surf = m->surfaces + i;
			r->share = sr->shares[j];
		}
}

// how long the last bake's passes took (ms), for host_cputime: the direct
// light, its blocks placed, the bounce (with the lights' surfaces gathered
// before it)
static double	bakepassms[3];

static void Bake (void)
{
	model_t		*m = cl.worldmodel;
	bakejob_t	job;
	int			i, total, dirtotal, smax, tmax;
	msurface_t	*surf;
	double		t;

	bakepassms[0] = bakepassms[1] = bakepassms[2] = 0;
	baked_bouncemovers = r_bouncemovers.value != 0;	// shown only when on (E_Active), so as ENHANCED reads it then
	MovedReset ();

	for (i=0, surf=m->surfaces ; i<m->numsurfaces ; i++, surf++)
	{
		surf->enh_samples = NULL;
		if (surf->brushbounce)
			memset (surf->brushbounce, 0, sizeof(brushbounce_t));
		surf->enh_dir = NULL;
		surf->enh_points = NULL;
		surf->enh_seen = NULL;
		surf->enh_fade = NULL;
		memset (surf->enh_styles, 255, sizeof(surf->enh_styles));
	}
	free (sample_pool);
	sample_pool = NULL;
	free (dir_pool);
	dir_pool = NULL;
	free (point_pool);
	point_pool = NULL;
	free (seen_pool);
	seen_pool = NULL;
	free (seenbox);
	seenbox = NULL;
	FreeReach ();
	bakecount++;

	job.numstyles = calloc (m->numsurfaces, sizeof(int));
	job.offsets = calloc (m->numsurfaces, sizeof(int));
	job.diroffsets = calloc (m->numsurfaces, sizeof(int));
	job.baked = calloc (m->numsurfaces, sizeof(float *));
	job.styles = calloc (m->numsurfaces, sizeof(*job.styles));
	if (!job.numstyles || !job.offsets || !job.diroffsets || !job.baked || !job.styles)
		goto done;

	// each light's share of each surface, kept as it's baked
	surfreach = calloc (m->numsurfaces, sizeof(surfreach_t));
	numsurfreach = surfreach ? m->numsurfaces : 0;
	job.pass = 0;
	t = CPU_Now ();
	RunBakeThreads (&job);
	bakepassms[0] = (CPU_Now () - t) * 1000;

	total = dirtotal = 0;
	for (i=0, surf=m->surfaces ; i<m->numsurfaces ; i++, surf++)
	{
		smax = (surf->extents[0] >> 4) + 1;
		tmax = (surf->extents[1] >> 4) + 1;
		job.offsets[i] = total;
		total += job.numstyles[i] * smax * tmax * 3;
		job.diroffsets[i] = dirtotal;
		if (job.numstyles[i])
			dirtotal += smax * tmax * 4;
	}
	if (total)
	{
		sample_pool = malloc (total * sizeof(float));
		dir_pool = malloc (dirtotal * sizeof(float) + 1);		// without it, relief just doesn't show in the bake
		point_pool = calloc (dirtotal / 4 * 3 + 1, sizeof(float));		// without these, nothing bounces from what moves
		seen_pool = calloc (dirtotal / 4 * SKY_RAYS + 1, sizeof(unsigned short));
		seenbox = calloc (m->numsurfaces, sizeof(*seenbox));
		if (!sample_pool)
		{
			FreeReach ();
			goto done;
		}
		job.pass = 1;
		t = CPU_Now ();
		RunBakeThreads (&job);
		bakepassms[1] = (CPU_Now () - t) * 1000;
		t = CPU_Now ();
		if (surfreach)
			GatherReach ();
		job.pass = 2;
		RunBakeThreads (&job);
		bakepassms[2] = (CPU_Now () - t) * 1000;
	}
	Con_DPrintf ("enhanced lighting: %i KB of samples, %i KB of what they see\n", (int)(total * sizeof(float) / 1024),
		(int)(dirtotal / 4 * (3 * sizeof(float) + SKY_RAYS * sizeof(unsigned short)) / 1024));

done:
	if (job.baked)
		for (i=0 ; i<m->numsurfaces ; i++)
			free (job.baked[i]);		// not placed: out of memory
	free (job.baked);
	free (job.styles);
	free (job.numstyles);
	free (job.offsets);
	free (job.diroffsets);
}

/*
================
MatchLight

A Quake II map's lamps, worked out from what its makers wrote, can come to
more light than they saw, or less.  The light its own tool saved says how
much there should be, over all its walls: the bake's is brought to that,
with the settings as they first are, so they still do what they say
================
*/
#define	GAIN_LEAST	0.6f
#define	GAIN_MOST	1.8f

static float FirstScale (int style)
{
	if (style < 64 || style == STYLE_BOUNCE)
		return 0.5f;
	return style == STYLE_SUN ? 0.8f : IS_LAVA (style) ? 0.75f : 1;
}

static void MatchLight (void)
{
	model_t		*m = cl.worldmodel;
	msurface_t	*surf;
	vec3_t		own;
	double		saved = 0, ours = 0;
	float		*src, scale;
	int			i, j, k, size, scales[MAXLIGHTMAPS], color[3];

	baked_gain = 1;
	if (!m->brushes || !sample_pool || !m->light.grey)
		return;
	for (i=0 ; i<MAXLIGHTMAPS ; i++)
		scales[i] = MAPLIGHT_NORMAL;
	for (i=0, surf=m->surfaces ; i<m->nummodelsurfaces ; i++, surf++)
	{
		if (!surf->enh_samples || !surf->light.grey || SelfLit (surf))
			continue;
		size = surf->light.width * surf->light.height;
		for (j=0 ; j<size ; j++)
		{
			MapLight_At (&surf->light, scales, j % surf->light.width * 16, j / surf->light.width * 16, color);
			for (k=0 ; k<3 ; k++)
				own[k] = powf (min (color[k] / 32768.0f, 2), 2.2f);
			saved += Luminance (own);
		}
		for (k=0, src=surf->enh_samples ; k<ENH_MAXSTYLES && surf->enh_styles[k] != 255 ; k++)
			for (j=0, scale=FirstScale (surf->enh_styles[k]) ; j<size ; j++, src+=3)
				ours += scale * Luminance (src);
	}
	if (ours > 0)
		baked_gain = bound (GAIN_LEAST, saved / ours, GAIN_MOST);
}

/*
================
SendDirections

Where each sample's baked light comes from, beside the lightmaps (RGBA,
texel for texel): its way in the world (RGB, -1 to 1 as 0 to 255), and
how much of the light comes that way rather than from all round (A).  The
world shader shows the relief in the bake's light by it (gl_shader.c).
================
*/
static void SendDirections (void)
{
	model_t		*m = cl.worldmodel;
	msurface_t	*surf;
	byte		*block, *t;
	int			i, b, s, tt, smax, tmax, blocks = 0;
	float		*d, len;

	for (i=0, surf=m->surfaces ; i<m->numsurfaces ; i++, surf++)
		if (surf->enh_dir)
			blocks = max (blocks, surf->lightmaptexturenum + 1);
	block = malloc (LIGHTMAP_SIZE * LIGHTMAP_SIZE * 4);
	if (!block)
		return;
	for (b=0 ; b<blocks && b<LIGHTMAP_BLOCKS ; b++)
	{
		for (i=0 ; i<LIGHTMAP_SIZE * LIGHTMAP_SIZE ; i++)
		{
			block[i*4] = block[i*4+1] = block[i*4+2] = 128;
			block[i*4+3] = 0;		// none of it from one way
		}
		for (i=0, surf=m->surfaces ; i<m->numsurfaces ; i++, surf++)
		{
			if (!surf->enh_dir || surf->lightmaptexturenum != b)
				continue;
			smax = (surf->extents[0] >> 4) + 1;
			tmax = (surf->extents[1] >> 4) + 1;
			for (tt=0 ; tt<tmax ; tt++)
				for (s=0 ; s<smax ; s++)
				{
					d = surf->enh_dir + (tt * smax + s) * 4;
					t = block + ((surf->light_t + tt) * LIGHTMAP_SIZE + surf->light_s + s) * 4;
					len = sqrt (d[0]*d[0] + d[1]*d[1] + d[2]*d[2]);
					if (len < 1e-6f || d[3] < 1e-6f)
						continue;
					t[0] = (byte)bound (0, d[0] / len * 127.5f + 128, 255);
					t[1] = (byte)bound (0, d[1] / len * 127.5f + 128, 255);
					t[2] = (byte)bound (0, d[2] / len * 127.5f + 128, 255);
					t[3] = (byte)bound (0, len / d[3] * 255, 255);
				}
		}
		if (!dirtex[b])
			dirtex[b] = texture_extension_number++;		// as GLQuake names all its textures
		glBindTexture (GL_TEXTURE_2D, dirtex[b]);
		glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
		glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
		glTexImage2D (GL_TEXTURE_2D, 0, GL_RGBA8, LIGHTMAP_SIZE, LIGHTMAP_SIZE, 0, GL_RGBA, GL_UNSIGNED_BYTE, block);
	}
	glBindTexture (GL_TEXTURE_2D, 0);
	currenttexture = -1;		// GL_Bind's notion of what's bound
	free (block);
}

// where the bake's light comes from beside lightmap block b, 0 if not baked
GLuint E_BakeDirTexture (int b)
{
	return dir_pool && b >= 0 && b < LIGHTMAP_BLOCKS ? dirtex[b] : 0;
}

/*
=============================================================================

PER FRAME

=============================================================================
*/

/*
================
E_AnimateLight

Each style's multiplier this frame.  Quake's 64 styles keep their meaning,
in linear terms; the extra ones carry the cvars and lava's pulse.
================
*/
/*
================
E_LightInfo

The baked point lights, for the shadows of moving things (gl_shadow.c):
colour is linear and already times intensity; the light style's scale
this frame is enh_stylescale[style]
================
*/
int E_NumLights (void)
{
	return E_Active () ? num_elights : 0;
}

void E_LightInfo (int i, elightinfo_t *out)
{
	elight_t	*l = &elights[i];

	VectorCopy (l->origin, out->origin);
	VectorScale (l->color, l->intensity, out->color);
	out->radius = l->radius;
	out->exponent = l->exponent;
	out->style = l->style;
	out->spot = l->spot;
	VectorCopy (l->spotdir, out->spotdir);
	out->cosouter = l->cosouter;
	out->cosinner = l->cosinner;
	out->liquid = l->style == STYLE_SLIME || (l->style >= STYLE_LAVA && l->style < STYLE_LAVA + NUM_LAVA_GROUPS);
}

// the surfaces a light reaches, and its share of the bake at their samples
int E_LightReach (int i, ereach_t **reach)
{
	if (!E_Active () || !lightreach || i < 0 || i >= numlightreach)
		return 0;
	*reach = lightreach[i];
	return lightreachcount[i];
}

int E_BakeCount (void)
{
	return bakecount;
}

// The sun's share of the bake at a surface's samples (how square it falls,
// where the sky toward it is seen): its sun style's samples over the sun's
// own colour.  False when the sun doesn't reach the surface.
qboolean E_SunShare (msurface_t *surf, float *out)
{
	int		k, i, c, size;
	float	*src, denom;

	if (!E_Active () || !map_has_sky || !surf->enh_samples)
		return false;
	for (k=0 ; k<ENH_MAXSTYLES && surf->enh_styles[k] != STYLE_SUN ; k++)
		if (surf->enh_styles[k] == 255)
			return false;
	if (k == ENH_MAXSTYLES)
		return false;
	c = sun_color[0] >= sun_color[1] && sun_color[0] >= sun_color[2] ? 0 : sun_color[1] >= sun_color[2] ? 1 : 2;
	denom = sun_strength * sun_color[c];
	if (denom <= 0)
		return false;
	size = ((surf->extents[0] >> 4) + 1) * ((surf->extents[1] >> 4) + 1);
	src = surf->enh_samples + k * size * 3;
	for (i=0 ; i<size ; i++)
		out[i] = src[i*3 + c] / denom;
	return true;
}

// the bake's sun, scaled for this frame; false when there's none
qboolean E_SunInfo (vec3_t dir, vec3_t color)
{
	if (!E_Active () || !map_has_sky || sun_strength <= 0 || enh_stylescale[STYLE_SUN] <= 0)
		return false;
	VectorCopy (sun_dir, dir);
	VectorScale (sun_color, sun_strength * enh_stylescale[STYLE_SUN], color);
	return true;
}

// Keep the map's colour and intensity constant for light selection and
// for subtracting the original bake. Only the light drawn now flickers.
void E_CurrentLightColor (int i, vec3_t out)
{
	elight_t *l = &elights[i];
	VectorScale (l->fire ? l->firecolor : l->color, l->intensity, out);
}

static int fireframe;
static float fireamount;

static void AnimateFire (void)
{
	int i, tick = (int)(cl.time * 10);
	float amount = bound (0, r_fireflicker.value, 2);
	float t = cl.time;
	float frac = cl.time * 10 - tick;

	// Lightmaps left to the CPU needn't upload at the display rate.
	if (amount != fireamount)
		E_InvalidateLightmaps ();
	fireamount = amount;
	fireframe = (int)(cl.time * 40);
	for (i=0 ; i<num_maplights ; i++)
	{
		elight_t *l = &elights[i];
		lightstyle_t *style;
		float phase, wave, gain, heat;
		if (!l->fire)
			continue;
		VectorCopy (l->color, l->firecolor);
		if (!amount)
			continue;

		// Preserve switches, strobes and custom sequences. Interpolate only
		// stock non-black flickers, relative to the engine's current step.
		style = &cl_lightstyle[l->style];
		gain = 1;
		if (l->style >= 32)
			continue;
		if (style->length > 1)
		{
			int a, b;
			if (strcmp (style->map, "mmnmmommommnonmmonqnmmo")
				&& strcmp (style->map, "nmonqnmomnmomomno"))
				continue;
			a = style->map[tick % style->length] - 'a';
			b = style->map[(tick + 1) % style->length] - 'a';
			gain += (powf ((float)b / a, 2.2f) - 1) * frac * frac * (3 - 2*frac) * min (amount, 1);
		}
		else if (l->style != 0)
			continue;

		// Independent slow sway and faster flutter, tied to game time so
		// pausing and replaying a demo don't advance a random generator.
		phase = l->phase;
		wave = 0.55f * sinf (8.3f*t + phase + 0.7f*sinf (3.2f*t + phase))
			+ 0.30f * sinf (19.7f*t + 2.3f*phase) + 0.15f * sinf (34.9f*t + 3.7f*phase);
		heat = amount * wave;
		gain *= 1 + 0.115f * heat;
		VectorScale (l->color, gain, l->firecolor);
		if (l->tintfire)
		{
			l->firecolor[1] *= 1 + 0.045f * heat;
			l->firecolor[2] *= 1 + 0.095f * heat;
		}
	}
}

void E_AnimateLight (void)
{
	int			i;
	float		t, w;
	qboolean	on = E_Active ();
	vec3_t		sky;
	qboolean	box;

	if (on && !enhanced_was_on)
		E_InvalidateLightmaps ();
	enhanced_was_on = on;

	if (!on)
		return;

	box = map_has_sky && Sky_BoxLight (sky);
	// Apply slider changes together when the player leaves the menu.
	if ((key_dest != key_menu && r_lamphue.value != baked_lamphue) || r_walltint.value != baked_walltint
		|| (ENHANCED (r_bouncemovers) != 0) != baked_bouncemovers
		|| box != sky_uses_box || (box && !VectorCompare (sky, box_color)))
		E_Rebake ();
	// Share the brush positions with the flash bounce pass.
	if (baked_bouncemovers || ENHANCED (r_flashbounce) > 0)
		E_MoversNow ();
	MovedFade ();
	MovedLook ();

	for (i=0 ; i<64 ; i++)
		enh_stylescale[i] = r_maplights.value * powf (d_lightstylevalue[i] / 264.0f, 2.2f);
	AnimateFire ();
	enh_stylescale[STYLE_GLOW] = r_glowlights.value;
	AnimatePanels ();
	enh_stylescale[STYLE_SUN] = r_sun.value;
	enh_stylescale[STYLE_SKY] = r_skylight.value * SkyExposure ();
	enh_stylescale[STYLE_SLIME] = r_slimelight.value;
	enh_stylescale[STYLE_BOUNCE] = r_bounce.value;

	// lava rises and falls with its waves, at 30 Hz
	t = floorf (cl.time * 30) / 30;
	for (i=0 ; i<NUM_LAVA_GROUPS ; i++)
	{
		w = 0.5f * (cosf (2 * M_PI * (lava_t[i] + 20 * t) / 128) + cosf (2 * M_PI * (lava_s[i] + 20 * t) / 128));
		enh_stylescale[STYLE_LAVA + i] = r_lavalight.value * (0.75f + 0.35f * w + 0.06f * sinf (7.3f * t + 2.399f * i));
	}
	if (baked_gain != 1)
		for (i=0 ; i<255 ; i++)
			enh_stylescale[i] *= baked_gain;
}

// whether this map's lit by a bake, or will be once it's done (E_Signon)
qboolean E_Bakes (void)
{
	return etextures != NULL;
}

// how much of the map's own light stays
float E_Baked (void)
{
	float	much = cl.worldmodel && cl.worldmodel->brushes ? r_bakedquake2.value : r_baked.value;

	return bound (0, much, 1);
}

// how far the darks are deepened.  Quake II's makers lit their maps with deep
// ones already: as far again would crush them, and dim all the rest
float E_Contrast (void)
{
	float	much = max (r_contrast.value, 0.1f);

	return cl.worldmodel && cl.worldmodel->brushes && much > 1 ? 1 + (much - 1) / 2 : much;
}

qboolean E_Active (void)
{
	return ENHANCED (r_enhancedlighting) && cl.worldmodel && sample_pool;
}

// Estimate travel at the edge of a rotating model, including turns
// through zero. Use the same sampling and fade distances as a lift.
static float BrushTravelSquared (entity_t *e, vec3_t origin, vec3_t angles)
{
	vec3_t delta;
	float travel;
	int i;

	VectorSubtract (e->origin, origin, delta);
	travel = DotProduct (delta, delta);
	if (!VectorCompare (e->angles, angles))
	{
		for (i=0 ; i<3 ; i++)
			delta[i] = remainderf (e->angles[i] - angles[i], 360);
		float scale = fmaxf (32, e->model->radius) * (M_PI / 180);
		travel += DotProduct (delta, delta) * scale * scale;
	}
	return travel;
}

static float BrushBounceMix (entity_t *e)
{
	float t = fminf (1, sqrtf (BrushTravelSquared (e, vec3_origin, vec3_origin)) / 32);
	return t * t * (3 - 2*t);
}

static qboolean BrushBounceChanged (msurface_t *surf)
{
	brushbounce_t *b = surf->brushbounce;
	entity_t *e = currententity;

	if (!b || baked_bouncemovers <= 0 || !e || !e->model || e->model->name[0] != '*'
		|| BounceSlot (surf) < 0)
		return false;
	return BrushTravelSquared (e, b->origin, b->angles) >= 4 || b->mix != BrushBounceMix (e)
		|| !VectorCompare (b->target, b->shown);
}

static void SampleBrushBounce (msurface_t *surf, brushbounce_t *b)
{
	vec3_t normal, tangent, bitangent, p, dir, end, light, sum;
	etrace_t tr;
	brushpose_t pose;
	int i, r, owner = OwnerOf (surf);

	VectorCopy (currententity->origin, b->origin);
	VectorCopy (currententity->angles, b->angles);
	E_BrushPose (&pose, b->origin, b->angles);
	SurfaceBasis (surf, normal, tangent, bitangent, p);
	E_BrushPoint (&pose, p, p);
	E_BrushRotate (&pose, normal);
	E_BrushRotate (&pose, tangent);
	E_BrushRotate (&pose, bitangent);
	VectorMA (p, 1, normal, p);
	VectorClear (sum);
	for (i=0 ; i<SKY_RAYS ; i++)
	{
		HemisphereRay (i, normal, tangent, bitangent, dir);
		VectorMA (p, 2048, dir, end);
		r = TraceToLava (p, end, &tr);
		RayLight (p, end, r, &tr, movers, nummovers, owner, light);
		VectorAdd (sum, light, sum);
	}
	VectorScale (sum, 1.0f / SKY_RAYS, b->target);
}

// Retarget from the displayed colour. A new ray sample never resets an
// unfinished transition. Skip the history for a teleport or first draw.
static void BrushBounce (msurface_t *surf)
{
	brushbounce_t *b = surf->brushbounce;
	vec3_t delta;
	float dt = realtime - b->updated;
	float travel, mix = BrushBounceMix (currententity);

	if (!mix)
	{
		memset (b, 0, sizeof(*b));
		return;
	}
	travel = BrushTravelSquared (currententity, b->origin, b->angles);
	if (!b->mix || travel >= 4)
		SampleBrushBounce (surf, b);
	if (!b->mix || dt > 0.25f || dt < 0 || travel > 128*128)
		VectorCopy (b->target, b->shown);
	else
		VectorLerp (b->shown, 1 - expf (-dt / 0.03f), b->target, b->shown);
	VectorSubtract (b->shown, b->target, delta);
	if (DotProduct (delta, delta) < 1e-10f)
		VectorCopy (b->target, b->shown);
	b->mix = mix;
	b->updated = realtime;
}

static surfreach_t *SurfaceReach (msurface_t *surf)
{
	if (surfreach && surf >= cl.worldmodel->surfaces && surf < cl.worldmodel->surfaces + numsurfreach)
		return &surfreach[surf - cl.worldmodel->surfaces];
	return NULL;
}

// Live lights replace their baked share in the shader. For all other
// flames apply just the RGB difference to their original sample weights.
static void AddFire (msurface_t *surf, int first, int count, float *out, qboolean map)
{
	surfreach_t *sr = SurfaceReach (surf);
	int i, j, k = 0, n = 0, *reach;
	byte *layer;
	vec3_t delta;

	if (!sr || !sr->hasfire || !fireamount)
		return;
	if (map)
	{
		sr->livefire = r_livedirect;
		sr->bakedfire = false;
		sr->fireframe = fireframe;
		if (r_livedirect)
			n = R_ShadowLiveDirect (surf, &reach, &layer);
	}
	for (i=0 ; i<sr->count ; i++)
	{
		elight_t *l = &elights[sr->lights[i]];
		if (k < n && reach[k] == i)
		{
			k++;
			continue;
		}
		if (!l->fire)
			continue;
		if (map)
			sr->bakedfire = true;
		VectorSubtract (l->firecolor, l->color, delta);
		VectorScale (delta, l->intensity * enh_stylescale[sr->styles[i]], delta);
		for (j=0 ; j<count ; j++)
			VectorMA (out + j*3, sr->shares[i][first+j], delta, out + j*3);
	}
}

static void AddSpill (msurface_t *surf, int sample, float *out)
{
	surfreach_t *sr = SurfaceReach (surf);
	float mix;
	int i;

	if (!sr || !sr->numspill)
		return;
	mix = SpillMix (sr);
	if (sample < 0)
		sr->spillfading = mix < 1;
	for (i=0 ; i<sr->numspill ; i++)
	{
		spill_t *link = &sr->spill[i];
		float scale, *dst;
		if (sample >= 0 && link->sample != sample)
			continue;
		dst = sample < 0 ? out + link->sample * 3 : out;
		scale = enh_stylescale[link->style] * (link->from + mix * (link->target - link->from));
		VectorMA (dst, scale, lavafaces[link->face].color, dst);
	}
}

qboolean E_StylesChanged (msurface_t *surf)
{
	surfreach_t *sr;
	int		i;

	if (!surf->enh_samples || !E_Active ())
		return false;
	sr = SurfaceReach (surf);
	if (sr && sr->hasfire && fireamount && (sr->livefire != r_livedirect
		|| (sr->bakedfire && sr->fireframe != fireframe)))
		return true;
	if (sr && sr->spillfading)
		return true;
	if (surf->bounce || surf->bounced || BrushBounceChanged (surf))
		return true;		// light bouncing from what moves on it, or till now
	for (i=0 ; i<ENH_MAXSTYLES && surf->enh_styles[i] != 255 ; i++)
		if (enh_stylescale[surf->enh_styles[i]] != surf->enh_cached[i])
			return true;
	return false;
}

void E_InvalidateLightmaps (void)
{
	model_t		*m = cl.worldmodel;
	int			i, j;

	if (!m)
		return;
	for (i=0 ; i<m->numsurfaces ; i++)
		for (j=0 ; j<ENH_MAXSTYLES ; j++)
			m->surfaces[i].enh_cached[j] = -1;
}

// the lights that reach a world surface by the bake, and how many; and
// the style whose samples each went into
int E_SurfaceReach (msurface_t *surf, int **lights, int **styles)
{
	surfreach_t	*sr;

	if (!E_Active () || !surfreach || !cl.worldmodel || surf < cl.worldmodel->surfaces
		|| surf >= cl.worldmodel->surfaces + numsurfreach)
		return 0;
	sr = &surfreach[surf - cl.worldmodel->surfaces];
	*lights = sr->lights;
	*styles = sr->styles;
	return sr->count;
}

/*
================
E_AddDirect

One light drawn live (gl_shadow.c): its light in a world surface's bake,
for the world shader to take out where it draws it.  k is its place in the
surface's reach (E_SurfaceReach): its share of every sample in its colour,
added into dest (stride in floats, RGB of four), at full brightness, the
shader scaling it by its style's brightness now
================
*/
void E_AddDirect (msurface_t *surf, int k, float *dest, int stride)
{
	surfreach_t	*sr;
	elight_t	*l;
	float		*src;
	vec3_t		c;
	int			smax, tmax, i, j;

	if (!E_Active () || !surfreach || !cl.worldmodel || surf < cl.worldmodel->surfaces
		|| surf >= cl.worldmodel->surfaces + numsurfreach)
		return;
	sr = &surfreach[surf - cl.worldmodel->surfaces];
	if (k < 0 || k >= sr->count)
		return;
	smax = (surf->extents[0] >> 4) + 1;
	tmax = (surf->extents[1] >> 4) + 1;
	l = &elights[sr->lights[k]];
	VectorScale (l->color, l->intensity, c);
	src = sr->shares[k];
	for (i=0 ; i<tmax ; i++, dest += stride)
		for (j=0 ; j<smax ; j++, src++)
		{
			dest[j*4 + 0] += *src * c[0];
			dest[j*4 + 1] += *src * c[1];
			dest[j*4 + 2] += *src * c[2];
		}
}

/*
The world's shader holds the enhanced light back where the map's own is darker
(gl_shader.c's Held).  A flash, or what bounces of one, is no part of what was
baked, and is to be there in full: so where there's any, what's written is what
comes out of that as the light held and all of the passing.  own: the map's, as
light adds up
*/
#define	HELD_LEAST	0.02f		// Held's

static float Held (float own, float light, float holds)
{
	return (holds * min (own, light) + HELD_LEAST * light) / (holds + HELD_LEAST);
}

static float BeforeHeld (float own, float wanted, float holds)
{
	return wanted <= own ? wanted : (wanted * (holds + HELD_LEAST) - holds * own) / HELD_LEAST;
}

static void AddPassing (float *light, const float *passing, const float *own, qboolean colored)
{
	float	holds = E_Baked () * E_Baked (), had, grey, want;
	vec3_t	wanted;
	int		k;

	if (colored)
	{
		for (k=0 ; k<3 ; k++)
			light[k] = BeforeHeld (own[k], Held (own[k], light[k], holds) + passing[k], holds);
		return;
	}
	grey = Luminance (light);
	had = grey > 0 ? Held (own[0], grey, holds) / grey : 0;
	for (k=0 ; k<3 ; k++)
		wanted[k] = light[k] * had + passing[k];
	want = Luminance (wanted);
	VectorScale (wanted, want > 0 ? BeforeHeld (own[0], want, holds) / want : 0, light);
}

/*
================
E_BuildLightMap

Fills the RGB of a surface's lightmap texels (stride in floats); Quake's
own light is in alpha
================
*/
void E_BuildLightMap (msurface_t *surf, float *dest, int stride)
{
	float	accum[MAX_LIGHTMAP_SAMPLES*3], passing[MAX_LIGHTMAP_SAMPLES*3];
	qboolean	passes = false, colored = lit_on && r_lit.value;
	int		smax, tmax, size, i, j, k, lnum, sd, td, s, t;
	float	scale, *src, rad, dist, minlight, v;
	vec3_t	impact, local, origin, own;
	mtexinfo_t	*tex;

	smax = (surf->extents[0] >> 4) + 1;
	tmax = (surf->extents[1] >> 4) + 1;
	size = smax * tmax;
	memset (accum, 0, size * 3 * sizeof(float));
	surf->bounced = false;

	if (E_Active () && surf->enh_samples)
	{
		// light bouncing from what moves (gl_bounce.c)
		if (surf->bounce)
		{
			memcpy (passing, surf->bounce, size * 3 * sizeof(float));
			surf->bounced = passes = true;
		}

		if (BrushBounceChanged (surf))
			BrushBounce (surf);
		src = surf->enh_samples;
		for (k=0 ; k<ENH_MAXSTYLES && surf->enh_styles[k] != 255 ; k++, src += size * 3)
		{
			scale = enh_stylescale[surf->enh_styles[k]];
			surf->enh_cached[k] = scale;
			if (!scale)
				continue;
			if (surf->enh_styles[k] == STYLE_BOUNCE && baked_bouncemovers > 0 && surf->brushbounce && surf->brushbounce->mix)
			{
				// Blend over two lightmap intervals near the baked pose.
				brushbounce_t *b = surf->brushbounce;
				for (i=0 ; i<size*3 ; i++)
					accum[i] += scale * (src[i] + b->mix * (b->shown[i%3] - src[i]));
				continue;
			}
			for (i=0 ; i<size*3 ; i++)
				accum[i] += src[i] * scale;
		}

		AddFire (surf, 0, size, accum, true);
		AddSpill (surf, -1, accum);

		// what the bake's bounce gained as a door or lift moved, still fading in
		if (surf->enh_fade)
		{
			scale = enh_stylescale[STYLE_BOUNCE] * surf->enh_fade[0];
			for (i=0 ; i<size*3 ; i++)
				accum[i] -= surf->enh_fade[1+i] * scale;
		}

		// Quake's dynamic lights, of the same reach, in each one's colour
		if (surf->dlightframe == r_framecount)
		{
			tex = surf->texinfo;
			if (!passes)
				memset (passing, 0, size * 3 * sizeof(float));
			passes = true;
			for (lnum=0 ; lnum<MAX_DLIGHTS ; lnum++)
			{
				if (!(surf->dlightbits & (1<<lnum)) || (r_flashshadowmask & (1<<lnum)))
					continue;
				R_DlightOrigin (lnum, origin);
				rad = cl_dlights[lnum].radius;
				dist = DotProduct (origin, surf->plane->normal) - surf->plane->dist;
				rad -= fabs (dist);
				minlight = cl_dlights[lnum].minlight;
				if (rad < minlight)
					continue;
				minlight = rad - minlight;
				for (i=0 ; i<3 ; i++)
					impact[i] = origin[i] - surf->plane->normal[i]*dist;
				local[0] = DotProduct (impact, tex->vecs[0]) + tex->vecs[0][3] - surf->texturemins[0];
				local[1] = DotProduct (impact, tex->vecs[1]) + tex->vecs[1][3] - surf->texturemins[1];
				for (t=0 ; t<tmax ; t++)
				{
					td = local[1] - t*16;
					if (td < 0)
						td = -td;
					for (s=0 ; s<smax ; s++)
					{
						sd = local[0] - s*16;
						if (sd < 0)
							sd = -sd;
						dist = sd > td ? sd + (td>>1) : td + (sd>>1);
						if (dist < minlight)
						{
							v = r_maplights.value * powf ((rad - dist) / 128.0f, 2.2f);
							passing[(t*smax + s)*3 + 0] += v * cl_dlights[lnum].color[0];
							passing[(t*smax + s)*3 + 1] += v * cl_dlights[lnum].color[1];
							passing[(t*smax + s)*3 + 2] += v * cl_dlights[lnum].color[2];
						}
					}
				}
			}
		}
	}

	for (i=0 ; i<tmax ; i++, dest += stride)
		for (j=0 ; j<smax ; j++)
		{
			k = (i*smax + j) * 3;
			if (passes && passing[k] + passing[k+1] + passing[k+2] > 0)
			{
				const byte	*lit = colored ? litmaps + (dest - lightmaps) + j*4 : NULL;

				for (t=0 ; t<3 ; t++)
					own[t] = powf (2 * (lit ? lit[t] / 255.0f : dest[j*4 + 3]), 2.2f);
				AddPassing (accum + k, passing + k, own, colored);
			}
			dest[j*4 + 0] = accum[(i*smax + j)*3 + 0];
			dest[j*4 + 1] = accum[(i*smax + j)*3 + 1];
			dest[j*4 + 2] = accum[(i*smax + j)*3 + 2];
		}
}

/*
================
E_LightPoint

Enhanced light at a lightmap point found by R_LightPoint, for models
================
*/
void E_LightPoint (msurface_t *surf, int ds, int dt, vec3_t out)
{
	int		smax, tmax, size, k, idx;
	float	scale, *src;

	VectorClear (out);
	if (!surf || !surf->enh_samples || !E_Active ())
		return;
	smax = (surf->extents[0] >> 4) + 1;
	tmax = (surf->extents[1] >> 4) + 1;
	size = smax * tmax;
	idx = ((dt >> 4) * smax + (ds >> 4)) * 3;
	src = surf->enh_samples;
	for (k=0 ; k<ENH_MAXSTYLES && surf->enh_styles[k] != 255 ; k++, src += size * 3)
	{
		scale = enh_stylescale[surf->enh_styles[k]];
		VectorMA (out, scale, src + idx, out);
	}
	AddFire (surf, idx / 3, 1, out, false);
	AddSpill (surf, idx / 3, out);
	if (surf->bounce)
		VectorAdd (out, surf->bounce + idx, out);
	if (surf->enh_fade)
		VectorMA (out, -enh_stylescale[STYLE_BOUNCE] * surf->enh_fade[0], surf->enh_fade + 1 + idx, out);
}

/*
=============================================================================

LIGHT AT A MODEL

A model takes its light where it is, not from the floor under it: each of
the bake's lights that reaches the model's middle (a lamp, a glowing wall,
a pool's glow, a face of lava) gives it the light it would give a wall
there turned toward it, the sun and the sky the same, kept as the light on
each side of a cube: a face turned some way between sides takes them by
the square of each part of its normal.  Lamps on either side of a monster
light either side of it, each in its own colour, and reach a little way
round it (PROBE_WRAP), as light round a body does, so the side away from
them all isn't black.  The rest is what the walls, floor and ceiling round
it send back, gathered as the bake gathers a wall's bounce but all round.

Which lights reach a model is worked out again only when it moves
(PROBE_MOVE) or the map is baked again; their styles are applied each
frame, so they flicker as the walls do.

Each time they're worked out the light would step, most of all through a
doorway.  So the last few samples are kept, and the light goes from one to
the next over about PROBE_BLEND seconds (r_modelblend).  Quake III mixes the
samples of a grid round a model instead; those can be the far side of a
wall, where these are only ever from where the model has been.

=============================================================================
*/

#define	PROBE_LIGHTS	16		// the strongest kept for each model
#define	PROBE_TRACES	48		// tried for them at most, strongest first
#define	PROBE_SLOTS		1024
#define	PROBE_MOVE		8
#define	PROBE_KEPT		8		// samples kept for each model
#define	PROBE_BLEND		0.06f	// seconds for the light to go most of the way to the newest
#define	PROBE_JUMP		64		// moved this far at once, or unseen this long, it's lit afresh
#define	PROBE_UNSEEN	0.25f
#define	PROBE_SKY		(SKY_RAYS / 2)
#define	PROBE_BOUNCE	48		// rays all round for the light off the walls
#define	PROBE_WRAP		0.5f	// how far a lamp reaches round a model (CubeSides)

typedef struct
{
	short	style;
	float	*color;			// linear, times its intensity where that's apart
	float	side[6];		// how much reaches each side of the cube
} probelight_t;

typedef struct
{
	vec3_t			at;
	float			weight;		// its share of the light; a model's add up to 1
	int				numlights;
	probelight_t	lights[PROBE_LIGHTS];
	float			sun[6];		// the sun's, if it's seen, before its colour
	float			sky[6];		// the sky's, before its colour
	vec3_t			bounce[6];	// off the walls round it, before r_bounce
} probe_t;

typedef struct
{
	uintptr_t	key;
	int			bake;
	float		time;			// when it was last lit
	int			newest, count;
	probe_t		kept[PROBE_KEPT];
} modelprobe_t;

static modelprobe_t	*probes;
static vec3_t	probe_rays[PROBE_BOUNCE];	// spread evenly over the sphere

// how much light coming from way d (a unit vector) gives each side; with
// wrap, a side square to it takes a share (wrap / (1 + wrap)) and only the
// far side none, as a light reaches round a body
static void CubeSides (vec3_t d, float amount, float wrap, float *side)
{
	int		k;
	float	x;

	for (k=0 ; k<3 ; k++)
	{
		x = (d[k] + wrap) / (1 + wrap);
		side[k*2] += x > 0 ? x * amount : 0;
		x = (-d[k] + wrap) / (1 + wrap);
		side[k*2+1] += x > 0 ? x * amount : 0;
	}
}

typedef struct
{
	int		index;			// an elight, or -1 - a lava face
	float	strength;
} probecand_t;

static int CompareCandidates (const void *a, const void *b)
{
	float	d = ((probecand_t *)b)->strength - ((probecand_t *)a)->strength;

	return d > 0 ? 1 : d < 0 ? -1 : 0;
}

static void FindProbe (probe_t *pr, vec3_t p)
{
	static const vec3_t	axis[6] = {{1,0,0}, {-1,0,0}, {0,1,0}, {0,-1,0}, {0,0,1}, {0,0,-1}};
	static probecand_t	cand[MAX_ELIGHTS];
	int			i, k, n, r, traced;
	elight_t	*l;
	lavaface_t	*lf;
	probelight_t	*pl;
	vec3_t		d, end, light;
	float		dist, x, spot, seen, all, w;
	etrace_t	tr;

	pr->numlights = 0;
	memset (pr->sun, 0, sizeof (pr->sun));
	memset (pr->sky, 0, sizeof (pr->sky));
	memset (pr->bounce, 0, sizeof (pr->bounce));

	// the light the walls round it send back: what each ray strikes,
	// as Bounce takes it, given to each side by how it faces the ray (4 /
	// rays: as the cosine-weighted mean over that side's half of them)
	for (i=0 ; i<PROBE_BOUNCE ; i++)
	{
		VectorMA (p, 2048, probe_rays[i], end);
		r = TraceToLava (p, end, &tr);
		RayLight (p, end, r, &tr, NULL, 0, -1, light);
		for (k=0 ; k<6 ; k++)
			if ((x = DotProduct (probe_rays[i], axis[k])) > 0)
				VectorMA (pr->bounce[k], x * 4.0f / PROBE_BOUNCE, light, pr->bounce[k]);
	}

	// every light in reach, by what it would give, the strongest first
	n = 0;
	for (i=0, l=elights ; i<num_elights ; i++, l++)
	{
		VectorSubtract (l->origin, p, d);
		dist = Length (d);
		if (dist >= l->radius)
			continue;
		x = dist / l->radius;
		cand[n].index = i;
		cand[n].strength = l->intensity * powf (1 - x*x, l->exponent) * Luminance (l->color);
		n++;
	}
	for (i=0, lf=lavafaces ; i<numlavafaces && n<MAX_ELIGHTS ; i++, lf++)
	{
		if (p[2] <= lf->maxs[2] + 0.5f)
			continue;		// it gives its light upwards
		for (k=0 ; k<3 ; k++)
			if (p[k] < lf->mins[k] - LAVA_REACH || p[k] > lf->maxs[k] + LAVA_REACH)
				break;
		if (k < 3)
			continue;
		cand[n].index = -1 - i;
		cand[n].strength = FaceLight (p, (float *)axis[5], lf->verts, lf->numverts) * Luminance (lf->color);
		n++;
	}
	qsort (cand, n, sizeof (cand[0]), CompareCandidates);

	for (i=0, traced=0 ; i<n && traced<PROBE_TRACES && pr->numlights<PROBE_LIGHTS ; i++)
	{
		if (cand[i].strength <= 0)
			break;
		pl = &pr->lights[pr->numlights];
		memset (pl->side, 0, sizeof (pl->side));
		traced++;
		if (cand[i].index >= 0)
		{
			l = &elights[cand[i].index];
			VectorSubtract (l->origin, p, d);
			dist = Length (d);
			if (dist < 0.001f)
				continue;
			VectorScale (d, 1 / dist, d);
			spot = 1;
			if (l->spot)
			{
				x = -DotProduct (d, l->spotdir);
				if (x <= l->cosouter)
					continue;
				if (x < l->cosinner)
				{
					x = (x - l->cosouter) / (l->cosinner - l->cosouter);
					spot = x * x * (3 - 2 * x);
				}
			}
			if (!Visible (p, l->origin, -1))
				continue;
			x = dist / l->radius;
			CubeSides (d, l->intensity * powf (1 - x*x, l->exponent) * spot, PROBE_WRAP, pl->side);
			pl->style = l->style;
			pl->color = l->fire ? l->firecolor : l->color;
		}
		else
		{
			// as much of the face as is seen, each side by how it faces it
			lf = &lavafaces[-1 - cand[i].index];
			seen = all = 0;
			for (k=0 ; k<lf->numpoints ; k++)
			{
				VectorSubtract (lf->points[k], p, d);
				dist = DotProduct (d, d);
				w = -d[2] / (dist < 1 ? 1 : dist);
				if (w <= 0)
					continue;
				all += w;
				if (Visible (p, lf->points[k], -1))
					seen += w;
			}
			if (seen <= 0)
				continue;
			for (k=0 ; k<6 ; k++)
				pl->side[k] = FaceLight (p, (float *)axis[k], lf->verts, lf->numverts) * seen / all;
			pl->style = lf->style;
			pl->color = lf->color;
		}
		pr->numlights++;
	}

	if (!map_has_sky)
		return;
	if (sun_strength > 0)
	{
		VectorMA (p, 8192, sun_dir, end);
		if (SeesSky (p, end, -1))
			CubeSides (sun_dir, sun_strength, PROBE_WRAP, pr->sun);
	}
	// the sky above as the bake takes it for a floor (its rays fall as
	// the cosine), each side by how it faces each ray that sees sky
	for (i=0 ; i<SKY_RAYS ; i+=SKY_RAYS/PROBE_SKY)
	{
		VectorMA (p, 4096, sky_rays[i], end);
		if (SeesSky (p, end, -1))
			CubeSides (sky_rays[i], 6.0f / PROBE_SKY / max (sky_rays[i][2], 0.2f), 0, pr->sky);
	}
}

// a sample's share of the light, as its lights are now, added to a cube
static void AddProbe (probe_t *pr, float *cube)
{
	probelight_t	*pl;
	float			s;
	int				i, k;

	s = enh_stylescale[STYLE_BOUNCE] * pr->weight;
	for (k=0 ; k<6 ; k++)
		VectorMA (cube + k*3, s, pr->bounce[k], cube + k*3);
	for (i=0, pl=pr->lights ; i<pr->numlights ; i++, pl++)
	{
		s = enh_stylescale[pl->style] * pr->weight;
		if (s <= 0)
			continue;
		for (k=0 ; k<6 ; k++)
			VectorMA (cube + k*3, pl->side[k] * s, pl->color, cube + k*3);
	}
	s = enh_stylescale[STYLE_SUN] * pr->weight;
	if (s > 0)
		for (k=0 ; k<6 ; k++)
			VectorMA (cube + k*3, pr->sun[k] * s, sun_color, cube + k*3);
	s = enh_stylescale[STYLE_SKY] * pr->weight;
	if (s > 0)
		for (k=0 ; k<6 ; k++)
			VectorMA (cube + k*3, pr->sky[k] * s, sky_color, cube + k*3);
}

/*
================
E_ModelLight

The light on each side of a cube at p (+x, -x, +y, -y, +z, -z; linear RGB),
for a model there; key tells one model's from another's, by 16 or more.  False when
there's no bake, or with r_modellight 0: the model takes the floor's.
================
*/
qboolean E_ModelLight (uintptr_t key, vec3_t p, float *cube)
{
	modelprobe_t	*m;
	probe_t			*pr;
	vec3_t			d;
	float			s, moved, passed;
	int				i;
	qboolean		afresh;

	if (!r_modellight.value || !E_Active ())
		return false;
	if (!probes)
	{
		probes = calloc (PROBE_SLOTS, sizeof (modelprobe_t));
		if (!probes)
			return false;
		for (i=0 ; i<PROBE_BOUNCE ; i++)
		{
			s = 1 - 2 * (i + 0.5f) / PROBE_BOUNCE;
			VectorSet (probe_rays[i], sqrtf (1 - s*s) * cosf (i * 2.399963f), sqrtf (1 - s*s) * sinf (i * 2.399963f), s);
		}
	}
	m = &probes[(unsigned)((key >> 4) * 2654435761u) % PROBE_SLOTS];
	pr = &m->kept[m->newest];
	VectorSubtract (p, pr->at, d);
	moved = DotProduct (d, d);
	passed = cl.time - m->time;
	m->time = cl.time;
	afresh = !m->count || m->key != key || m->bake != bakecount || !r_modelblend.value
		|| moved > PROBE_JUMP * PROBE_JUMP || passed < 0 || passed > PROBE_UNSEEN;
	if (afresh ? m->count != 1 || m->key != key || m->bake != bakecount || moved > PROBE_MOVE * PROBE_MOVE
		: moved > PROBE_MOVE * PROBE_MOVE)
	{
		if (afresh)
			m->newest = m->count = 0;
		else
			m->newest = (m->newest + 1) % PROBE_KEPT;
		pr = &m->kept[m->newest];
		if (m->count == PROBE_KEPT)		// the oldest goes, its share to the next oldest
			m->kept[(m->newest + 1) % PROBE_KEPT].weight += pr->weight;
		else
			m->count++;
		pr->weight = afresh ? 1 : 0;
		m->key = key;
		m->bake = bakecount;
		VectorCopy (p, pr->at);
		FindProbe (pr, p);
	}

	// the newest's share grows as the others' fade
	if (m->count > 1)
	{
		s = expf (-passed / PROBE_BLEND);
		for (i=0 ; i<m->count ; i++)
			m->kept[i].weight *= s;
		pr->weight += 1 - s;
	}
	memset (cube, 0, 18 * sizeof (float));
	for (i=0 ; i<m->count ; i++)
		if (m->kept[i].weight > 0.002f || i == m->newest)
			AddProbe (&m->kept[i], cube);
	return true;
}

// a light from way d (toward it, a unit vector) added to a model's cube;
// spread round it, the closer the more, where it's inside the model
void E_CubeAdd (float *cube, vec3_t d, float dist, vec3_t color)
{
	float	side[6] = {0, 0, 0, 0, 0, 0}, near;
	int		k;

	near = 1 - dist / 64;
	if (near < 0)
		near = 0;
	CubeSides (d, 1 - near, PROBE_WRAP, side);
	for (k=0 ; k<6 ; k++)
		VectorMA (cube + k*3, side[k] + near * 0.5f, color, cube + k*3);
}

/*
=============================================================================

SETUP

=============================================================================
*/

static void E_Prepare (void)
{
	R_FlaresClear ();
	num_elights = num_maplights = num_glowlights = num_poollights = 0;
	num_lava_groups = 0;
	memset (lava_s, 0, sizeof(lava_s));
	memset (lava_t, 0, sizeof(lava_t));

	MapWallHue ();
	SetupSky ();
	if (cl.worldmodel->brushes)
	{
		numpanels = 0;
		AddQuakeIILamps ();
	}
	else
	{
		AddLightEntities ();
		AddGlowLights ();
	}
	AddPoolLights ();
	AddLavaFaces ();
}

void E_Rebake (void)
{
	int		start;
	double	t0, t1, t2;
	qboolean	put_off = bake_pending;

	if (!cl.worldmodel)
		return;
	if (!etextures)
	{
		Con_Printf ("Enhanced lighting isn't made for this map yet\n");
		return;
	}
	bake_pending = false;		// whatever this bakes: a map with nothing to bake leaves the pool empty
	MovedStop ();
	start = SDL_GetTicks ();
	baked_lamphue = r_lamphue.value;
	baked_walltint = r_walltint.value;
	t0 = CPU_Now ();
	E_Prepare ();
	t1 = CPU_Now ();
	Bake ();
	MatchLight ();
	t2 = CPU_Now ();
	SendDirections ();
	Con_Printf ("Enhanced lighting: %i map lights, %i glowing walls, %i pools, %s; %i ms\n",
		num_maplights, num_glowlights, num_poollights, map_has_sky ? "sky" : "no sky",
		SDL_GetTicks () - start);
	if (host_cputime.value)
		Con_Printf ("CPU ms, the bake: lights found %.1f, direct %.1f, placed %.1f, bounce %.1f, the rest %.1f, directions sent %.1f\n",
			(t1 - t0) * 1000, bakepassms[0], bakepassms[1], bakepassms[2],
			(t2 - t1) * 1000 - bakepassms[0] - bakepassms[1] - bakepassms[2], (CPU_Now () - t2) * 1000);
	CPU_Aside ();		// timed on its own, above
	E_InvalidateLightmaps ();
	if (put_off)
		R_AtmosphereNewMap ();		// it waited for this bake's sky and sun
}

static void E_Rebake_f (void)
{
	E_Rebake ();
}

/*
================
CompareLight

The bake against the map's own light, over its walls: the mean of each,
and how far apart they are in half of its places and in all but a tenth,
in doublings
================
*/
static int CompareFloats (const void *a, const void *b)
{
	return *(const float *)a < *(const float *)b ? -1 : *(const float *)a > *(const float *)b;
}

static void CompareLight (void)
{
	model_t		*m = cl.worldmodel;
	msurface_t	*surf;
	vec3_t		own, ours;
	double		sums[2][3] = {{0}};
	float		*apart, *src, a, b;
	int			i, j, k, c, size, scales[MAXLIGHTMAPS], color[3];
	size_t		num = 0, most = 0;

	if (!E_Active () || !m->light.grey)
		return;
	// Sky and water can have large extents but have no baked samples.
	for (i=0, surf=m->surfaces ; i<m->nummodelsurfaces ; i++, surf++)
		if (surf->enh_samples && surf->light.grey && !SelfLit (surf))
			most += surf->light.width * surf->light.height;
	if (!most)
		return;
	apart = malloc (most * sizeof(*apart));
	if (!apart)
		return;
	for (i=0, surf=m->surfaces ; i<m->nummodelsurfaces ; i++, surf++)
	{
		if (!surf->enh_samples || !surf->light.grey || SelfLit (surf))
			continue;
		size = surf->light.width * surf->light.height;
		MapLight_Scales (&surf->light, d_lightstylevalue, scales);
		for (j=0 ; j<size ; j++)
		{
			MapLight_At (&surf->light, scales, j % surf->light.width * 16, j / surf->light.width * 16, color);
			VectorClear (ours);
			for (k=0, src=surf->enh_samples + j*3 ; k<ENH_MAXSTYLES && surf->enh_styles[k] != 255 ; k++, src += size*3)
				VectorMA (ours, enh_stylescale[surf->enh_styles[k]], src, ours);
			for (c=0 ; c<3 ; c++)
			{
				own[c] = powf (min (color[c] / 32768.0f, 2), 2.2f);
				sums[0][c] += own[c];
				sums[1][c] += ours[c];
			}
			a = Luminance (own) + 0.02f;
			b = Luminance (ours) + 0.02f;
			apart[num++] = fabsf (log2f (b / a));
		}
	}
	if (num)
	{
		qsort (apart, num, sizeof(float), CompareFloats);
		Con_Printf ("the map's own light: mean %.3f %.3f %.3f; the bake's: %.3f %.3f %.3f; %.1f doublings apart, at most %.1f in all but a tenth\n",
			sums[0][0] / num, sums[0][1] / num, sums[0][2] / num, sums[1][0] / num, sums[1][1] / num, sums[1][2] / num,
			apart[num / 2], apart[num * 9 / 10]);
	}
	free (apart);
}

/*
================
E_LightInfo_f

The lights nearest the view, for checking colours
================
*/
static void E_LightInfo_f (void)
{
	int			i, j, count, order[MAX_ELIGHTS];
	float		dist[MAX_ELIGHTS], t;
	vec3_t		d, light;
	elight_t	*l;
	extern msurface_t	*lightsurf;
	extern int			lightds, lightdt;

	count = Cmd_Argc () > 1 ? Q_atoi (Cmd_Argv (1)) : 8;
	for (i=0 ; i<num_elights ; i++)
	{
		VectorSubtract (elights[i].origin, r_refdef.vieworg, d);
		dist[i] = Length (d);
		order[i] = i;
	}
	for (i=0 ; i<num_elights ; i++)		// few lights: a simple sort is fine
		for (j=i+1 ; j<num_elights ; j++)
			if (dist[order[j]] < dist[order[i]])
			{
				t = order[i]; order[i] = order[j]; order[j] = t;
			}
	for (i=0 ; i<count && i<num_elights ; i++)
	{
		l = &elights[order[i]];
		Con_Printf ("%4.0f away: (%.2f %.2f %.2f) x%.2f r%.0f style %i, %s %s\n", dist[order[i]],
			l->color[0], l->color[1], l->color[2], l->intensity, l->radius, l->style, l->source, l->lamptex);
	}

	R_LightPoint (r_refdef.vieworg);
	E_LightPoint (lightsurf, lightds, lightdt, light);
	Con_Printf ("enhanced light below the view: %.3f %.3f %.3f\n", light[0], light[1], light[2]);
	CompareLight ();
	if (cl.worldmodel->quake3)
		R_Quake3BakeInfo ();
	if (map_has_sky && !sky_uses_box)
		Con_Printf ("cloud skylight exposure: %.4f\n", SkyExposure ());
}

/*
================
E_NewMap

Called before the lightmaps are built for a new map: its textures looked
into, and the last map's bake let go of.  The bake waits for the
brush entities' baselines (E_Signon)
================
*/
void E_NewMap (void)
{
	// nothing of the last map's bake is read against this one's surfaces
	MovedStop ();
	FreeReach ();
	free (sample_pool);
	sample_pool = NULL;
	free (dir_pool);
	dir_pool = NULL;
	free (point_pool);
	point_pool = NULL;
	free (seen_pool);
	seen_pool = NULL;
	free (seenbox);
	seenbox = NULL;
	num_elights = num_maplights = num_glowlights = num_poollights = 0;
	numblockers = 0;
	free (lavafaces);
	lavafaces = NULL;
	numlavafaces = 0;
	// nor its sky and sun, which only a bake sets (SetupSky): with the bake
	// put off, the atmosphere built at sign-on finds none
	map_has_sky = sky_uses_box = false;
	sun_strength = 0;
	VectorClear (sun_dir);
	VectorClear (sun_color);
	VectorClear (sky_color);
	bake_pending = false;

	etextures = NULL;
	surf_etex = NULL;
	if (cl.worldmodel->quake3 || (cl.worldmodel->brushes && !cl.worldmodel->light.numlamps))
		return;		// gl_quake3bake.c handles Quake III. Other maps need lamps for this bake.
	AnalyzeTextures ();
}

/*
================
E_Signon

Once the server has sent where its brush entities start (their
baselines), the bake, which they block.  With enhanced lighting off,
nothing reads the bake, so it waits until that's wanted (E_PendingBake)
or asked for (r_rebake), and bakes the same brushes then
================
*/
void E_Signon (void)
{
	if (!cl.worldmodel || !etextures)
		return;
	MovedStop ();		// it reads the blockers' surfaces
	GatherBlockers ();
	if (!ENHANCED (r_enhancedlighting))
	{
		bake_pending = true;
		return;
	}
	E_Rebake ();
}

/*
================
E_PendingBake

Before a frame's messages are read, and so before anything that frame
is lit by it: the bake put off at sign-on, once enhanced lighting is on
================
*/
void E_PendingBake (void)
{
	if (bake_pending && ENHANCED (r_enhancedlighting))
		E_Rebake ();
}

void E_Init (void)
{
	int		i;

	Cvar_RegisterVariable (&r_enhancedlighting);
	Cvar_RegisterVariable (&r_maplights);
	Cvar_RegisterVariable (&r_baked);
	Cvar_RegisterVariable (&r_bakedquake2);
	Cvar_RegisterVariable (&r_bakedquake3);
	Cvar_RegisterVariable (&r_lamppulse);
	Cvar_RegisterVariable (&r_contrast);
	Cvar_RegisterVariable (&r_fireflicker);
	Cvar_RegisterVariable (&r_lamphue);
	Cvar_RegisterVariable (&r_walltint);
	Cvar_RegisterVariable (&r_glowlights);
	Cvar_RegisterVariable (&r_lavalight);
	Cvar_RegisterVariable (&r_slimelight);
	Cvar_RegisterVariable (&r_sun);
	Cvar_RegisterVariable (&r_skylight);
	Cvar_RegisterVariable (&r_bounce);
	Cvar_RegisterVariable (&r_bouncemovers);
	Cvar_RegisterVariable (&r_modellight);
	Cvar_RegisterVariable (&r_modelblend);
	Cvar_RegisterVariable (&r_pixellight);
	Cmd_AddCommand ("r_rebake", E_Rebake_f);
	Cmd_AddCommand ("r_lightinfo", E_LightInfo_f);

	for (i=0 ; i<256 ; i++)
		VectorSet (palette_linear[i],
			SRGBToLinear (host_basepal[i*3+0] / 255.0f),
			SRGBToLinear (host_basepal[i*3+1] / 255.0f),
			SRGBToLinear (host_basepal[i*3+2] / 255.0f));
	BuildSkyRays ();
}
