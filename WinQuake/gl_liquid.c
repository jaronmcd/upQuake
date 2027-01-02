/*
Copyright (C) 1996-1997 Id Software, Inc.
Copyright (C) 2026 the upQuake developers
Modified 2026-12-20 for water quality settings.
Modified 2026-12-18 for cutaway water.
Modified 2026-12-16 and 2026-12-17 for water lighting, texture filtering and surfacing.
Modified 2026-12-29 and 2026-12-30 for Quake III underwater colors, caustics and surfaces.
Modified 2027-01-01 for shared water rendering across map formats.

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
// gl_liquid.c -- water and slime seen through, waves on every liquid, and
// the view from inside one
//
// Quake drew its liquids flat and opaque, the warp worked out at the
// corners of a 128 unit grid.  Here they're drawn after the rest of the
// scene, which is first copied with its depth, by a shader (gl_shader.c)
// that works the warp out at each pixel:
//
// - Water and slime are clear, what's under them fading into their murk
//   the further down it is, the colours their texture lacks first.  A
//   share of Quake's own texture lies on top, and the room shows in the
//   surface, a little looking straight down and more at a glance.  They
//   stir a little of their own, as a breeze would over a body of their
//   size and shape (FindBodies): a small pool or a channel barely, open
//   water more, in longer waves, running the long way.  What disturbs
//   them moves the whole body (gl_liquidsim.c): waves spread, bending the
//   surface and what's under it, run up the walls and come back off them,
//   and foam where they meet the shore or whatever stands in them.
//   There's no hard edge at the shore.
// - Under water, what's lit is dappled with the light its surface
//   gathers (caustics, FindUnderwater and R_DrawCaustics), a net from the
//   fine ripples a breeze raises, drifting the long way as its swell does,
//   and passing waves sweep their own bright lines across the floor.
// - Seen from under, the world above shows through, with the texture's
//   share over it, more of it the lower the look, until at a glance the
//   surface is all texture.
// - Lava and teleporters aren't seen through, but lava heaves, and a
//   teleporter shows where it leads (gl_teleport.c).
// - A brush entity's liquid (a door or wall of water) is set aside as the
//   entities are drawn and drawn with the world's, where its entity is,
//   seen through as they are; its liquid fills only its box, so what's
//   behind that is murked only as far as the way through it.
// - With the eye in a liquid the whole view swims a little and fades into
//   the murk with distance, in place of Quake's flat tint.
//
// Water and slime take the light of where they are, from the ground under
// them; Quake drew them fully lit.  The murk's colour is the texture's.
//
// A map's visibility was worked out with its liquids opaque, so the leafs
// across a liquid surface are added to what's drawn (Mod_AddLiquidPVS),
// and to what the server sends (SV_FatPVS).

#include <ctype.h>
#include <SDL.h>

#include "quakedef.h"

cvar_t	r_waterquality = {"r_waterquality", "2", true};
cvar_t	r_liquids = {"r_liquids", "1", true};		// 0: Quake's flat, opaque liquids
cvar_t	r_murk = {"r_murk", "1", true};				// how quickly liquids swallow what's in them
cvar_t	r_waterwarp = {"r_waterwarp", "1", true};	// how much the view swims inside a liquid
cvar_t	r_caustics = {"r_caustics", "1", true};		// how strongly water's surface gathers light onto what's under it
cvar_t	r_glints = {"r_glints", "1", true};			// how strongly the lights glint off water and slime
cvar_t	r_watertexture = {"r_watertexture", "0.3", true};	// how much of water's own texture lies over it, from above and from below (0 to 1; slime a third more)
cvar_t	r_waterpixels = {"r_waterpixels", "1"};		// water texture cell size in texels (0 for ordinary filtering)
cvar_t	r_waterwaves = {"r_waterwaves", "1", true};	// how far water's and slime's surface rises and falls of its own (0 to 2)
cvar_t	r_wetrim = {"r_wetrim", "1", true};			// how strongly the stone shows where a liquid meets it: wet, stained or glowing (0 to 1)
cvar_t	r_shorefoam = {"r_shorefoam", "1", true};	// how much foam where water or slime meets what holds it or stands in it (0 to 2)

typedef enum {LIQUID_WATER, LIQUID_SLIME, LIQUID_LAVA, LIQUID_TELEPORT} liquidkind_t;

// How each kind is seen (the shader's look: seen through, waves always
// crossing it, how far they bend what's behind, how much of the texture
// shows on top); how it moves (Quake's warp of its texture, always going;
// how much its waves show where something moves it; and how much it
// stirs of its own, as the open water of its body lets it); how bright its
// murk is against its texture, how quickly the murk swallows what's behind
// (per unit), and the least light it's drawn in, in the dark (in full
// light, all of it, as Quake drew it).
//
// Water and slime stir only a little of their own, slime the less, being
// thicker; what disturbs them moves them more, the waves spreading from it
// bending the surface, its texture and what's under it.  Water breaks white
// where they stand steep; slime, too thick to break, hardly does.  Lava
// churns and teleporters swirl, as they always did.
static const struct
{
	float	look[4];
	float	motion[4];
	float	bright, density, minlight;
} kinds[] =
{
	{{1, 0,   0.30, 0.30},	{0, 1,   1,   1   },	1.0,	1.0/700,	0.85},	// water
	{{1, 0,   0.20, 0.40},	{0, 1,   0.4, 0.25},	1.3,	1.0/250,	0.9},	// slime
	{{0, 0.8, 0,    1   },	{1, 0.4, 0,   1   },	1.0,	1.0/10,		1},		// lava
	{{0, 0,   0,    1   },	{1, 0,   0,   0   },	1.0,	1.0/32,		1},		// teleporters
};

#define	WATER_LEAST	0.3f	// the least light Quake III's water is in
#define	SLIME_BAND	48		// how far up the wall slime's glow reaches (R_SurfaceLine)
#define	LAVA_BAND	10		// and lava's

typedef struct
{
	texture_t	*texture;
	int			kind;
	float		texel[2];		// size in the liquid shader's 64-unit tile
	vec3_t		mean;			// the texture's average colour, 0 to 1
	qboolean	quake3;			// one of Quake III's, drawn by look
	q3liquidlook_t	look;
	float		line[8];		// the wall's band beside it (R_SurfaceLine)
	int			lineframe;		// when that was worked out
} liquidtexture_t;

#define	MAX_LIQUID_TEXTURES	64
static liquidtexture_t	liquidtextures[MAX_LIQUID_TEXTURES];
static liquidtexture_t	*LiquidTexture (texture_t *t);
static int				numliquidtextures;
static qboolean			onlywater;	// the host renderer keeps its own slime and lava

// The liquid surfaces of brush entities in sight this frame, set aside as
// the entities are drawn (R_AddLiquidEntitySurface)
typedef struct
{
	msurface_t	*s;
	entity_t	*entity;
	float		place[12];		// from the model to the world: the turn's three columns, then the move
	float		box[6];			// what its liquid fills in the world, mins then maxs
} entityliquid_t;

#define	MAX_ENTITY_LIQUIDS	256
static entityliquid_t	entityliquids[MAX_ENTITY_LIQUIDS];
static int				numentityliquids;

static float	*surflight;		// each surface's light (below 0: not worked out yet)
static int		numsurflight;
static vec3_t	*surftint;		// and that light's colour, on Quake III's maps
static int		surflightframe;	// when those were worked out: Quake III's walls change theirs, and its pools with them

static float	*surfwaterline;	// the height of water, slime or lava beside each world surface
static int		*surfwaterbody;	// and its body, -1 for none
static int		*surfwatertex;	// and its texture (liquidtextures), -1 for none
static int		numsurfwaterline;

typedef struct
{
	int		face, waterface;
	float	top;
} underwaterface_t;

static underwaterface_t *underfaces;
static int		numunderfaces, numopenfaces;

// where the water's open to the air, seen from above, OPEN_TEXEL units a
// texel: the light the caustics gather comes in only there
#define	OPEN_TEXEL	8
#define	OPEN_MOST	2048		// texels along a side, at most: coarser past that
static GLuint	opentex;
static float	openplace[4];	// its least corner, and one over its size, in units

// Each body of liquid in the world, as its own waves see it: the long way
// across it (in the world's x and y), and how far it reaches along that
// and across it, as the sides of a rectangle as big and as spread out; and
// how much its kind stirs of its own
#define	BODY_SIZE	5
static float	*bodies;
static int		*surfbody;		// each world surface's, -1 for none
static int		numsurfbody;
static byte		*surfhang;		// each world surface: 1 where it's the underside of liquid hanging over air
static float	*bodyspan;		// each body's lowest underside and its top, where it hangs over air (else 1e6, -1e6)
static float	(*poolbounds)[6];	// bounds for estimating the sightline through a cutaway pool

// whether world surface i is of a body of liquid hanging over air
static qboolean BodyHangs (int i)
{
	return bodyspan && surfbody && i >= 0 && i < numsurfbody && surfbody[i] >= 0 && bodyspan[surfbody[i]*2] < 1e6;
}

// what the liquid of world surface i fills, for the liquid shader (as a
// brush entity's box): where it hangs over air, from its underside to its
// top, so that a look through it ends there, in the air; NULL for
// everywhere
static float *HangBox (int i)
{
	static float	box[6] = {-1e6, -1e6, 0, 1e6, 1e6, 0};

	if (!BodyHangs (i))
		return NULL;
	box[2] = bodyspan[surfbody[i]*2];
	box[5] = bodyspan[surfbody[i]*2 + 1];
	return box;
}

// the body of water or slime world surface s is the top of, and which; -1
// for anything else, or liquid hanging over air
int R_LiquidPool (msurface_t *s, int *contents)
{
	int		i = s - cl.worldmodel->surfaces, kind;

	if (!surfbody || i < 0 || i >= numsurfbody || surfbody[i] < 0 || BodyHangs (i) || fabs (s->plane->normal[2]) < 0.9f)
		return -1;
	kind = LiquidTexture (s->texinfo->texture)->kind;
	if (kind != LIQUID_WATER && kind != LIQUID_SLIME)
		return -1;
	*contents = kind == LIQUID_SLIME ? CONTENTS_SLIME : CONTENTS_WATER;
	return surfbody[i];
}

static GLuint	scenetex, depthtex;
static int		scenewidth, sceneheight;
static qboolean	blood_ready, translucent_depth_ready;
static int		waterlightframe = -1, lastwaterframe = -1;
static double	waterexit;
static vec3_t	lastwaterpos;
static GLuint	liquidlighttex, liquidbloodtex;
static float	liquidlightfield[7];

// what the eye is in this frame, and its murk (R_DrawLiquids); and the
// murk of the water drawn from out of it
static int		eyein;
static float	eyemurk[4], seenmurk[4];

/*
===============
LiquidTexture

Its kind and colour, worked out the first time a texture is drawn
===============
*/
static liquidtexture_t *LiquidTexture (texture_t *t)
{
	liquidtexture_t	*lt;
	char			name[16];
	byte			*pix;
	const byte		*c, *palette = Mod_TexturePalette (t);
	int				i, n;

	for (i=0, lt=liquidtextures ; i<numliquidtextures ; i++, lt++)
		if (lt->texture == t)
			return lt;
	if (numliquidtextures == MAX_LIQUID_TEXTURES)
		return liquidtextures;		// more than any map has: share the first's

	lt = &liquidtextures[numliquidtextures++];
	lt->texture = t;
	lt->texel[0] = lt->texel[1] = 0;
	memset (&lt->look, 0, sizeof(lt->look));

	for (i=0 ; i<15 && t->name[i] ; i++)
		name[i] = tolower (t->name[i]);
	name[i] = 0;
	if (strstr (name, "lava"))
		lt->kind = LIQUID_LAVA;
	else if (strstr (name, "slime"))
		lt->kind = LIQUID_SLIME;
	else if (strstr (name, "tele"))
		lt->kind = LIQUID_TELEPORT;
	else
		lt->kind = LIQUID_WATER;

	lt->quake3 = R_Quake3LiquidLook (t, &lt->look);
	if (lt->quake3 || !palette)
	{
		VectorCopy (lt->look.murk, lt->mean);
		return lt;
	}
	VectorCopy (vec3_origin, lt->mean);
	n = t->width * t->height;
	pix = (byte *)t + t->offsets[0];
	for (i=0 ; i<n ; i++)
	{
		c = palette + pix[i] * 3;
		lt->mean[0] += c[0] / 255.0;
		lt->mean[1] += c[1] / 255.0;
		lt->mean[2] += c[2] / 255.0;
	}
	if (n)
		VectorScale (lt->mean, 1.0 / n, lt->mean);
	return lt;
}

/*
===============
LightAt

Quake's light on the ground under a point, from the kind's least in the
dark to full in full light
===============
*/
static float LightAt (vec3_t p, int kind)
{
	float	l, least;

	least = kinds[kind].minlight;
	if (least >= 1)
		return 1;
	l = R_LightPoint (p) / 128.0;
	if (l > 1)
		l = 1;
	return least + (1 - least) * l;
}

// Sample above the middle of the whole surface, including all its subdivisions.
static void SurfaceLightPoint (msurface_t *s, vec3_t mid)
{
	glpoly_t	*p;
	float		*v;
	int			i, n = 0;

	VectorCopy (vec3_origin, mid);
	for (p=s->polys ; p ; p=p->next)
		for (i=0, v=p->verts[0] ; i<p->numverts ; i++, v+=VERTEXSIZE, n++)
			VectorAdd (mid, v, mid);
	if (n)
		VectorScale (mid, 1.0 / n, mid);
	mid[2] += 2;
}

/*
===============
PoolLight

Quake III's water in the map's own light, dark where that is and of its
colour: one for the whole of a pool, the average over its faces, or it would
change where they meet.  Sample each face the same way whichever is drawn first.
===============
*/
static void PoolLight (int face)
{
	msurface_t	*s;
	vec3_t		mid, tint, sum = {0, 0, 0};
	float		light, mean;
	int			i, k, num = 0, body = face < numsurfbody ? surfbody[face] : -1;

	for (i=0, s=cl.worldmodel->surfaces ; i<numsurflight ; i++, s++)
	{
		if (i != face && (body < 0 || i >= numsurfbody || surfbody[i] != body))
			continue;
		SurfaceLightPoint (s, mid);
		light = R_LightPoint (mid) / 128.0f;
		R_LightPointTint (tint);
		VectorMA (sum, light, tint, sum);
		num++;
	}
	mean = (sum[0] + sum[1] + sum[2]) / 3;
	for (k=0 ; k<3 ; k++)
		tint[k] = mean > 0 ? sum[k] / mean : 1;
	light = fminf (fmaxf (mean / num, WATER_LEAST), 1);
	for (i=0 ; i<numsurflight ; i++)
		if (i == face || (body >= 0 && i < numsurfbody && surfbody[i] == body))
		{
			surflight[i] = light;
			VectorCopy (tint, surftint[i]);
		}
}

/*
===============
SurfaceLight

A surface's light, from the ground under its middle, worked out once.  On
Quake III's maps it's from the light in the air there, and afresh each frame:
the enhanced light comes in after the map does, and its lamps pulse
===============
*/
static float SurfaceLight (msurface_t *s, int kind)
{
	vec3_t		mid;
	float		*l;
	int			i, n;

	i = s - cl.worldmodel->surfaces;
	if (i < 0 || i >= numsurflight)
		return LightAt (r_origin, kind);
	if (surftint && surflightframe != r_framecount)
	{
		surflightframe = r_framecount;
		for (n=0 ; n<numsurflight ; n++)
		{
			surflight[n] = -1;
			surftint[n][0] = surftint[n][1] = surftint[n][2] = 1;
		}
	}
	l = &surflight[i];
	if (*l >= 0)
		return *l;
	if (!surftint && BodyHangs (i))
	{	// nothing under it but air: the ground below isn't its own, and
		// it has only its own glow
		*l = fminf (kinds[kind].minlight, 1);
		return *l;
	}

	if (surftint && kind == LIQUID_WATER)
		PoolLight (i);
	else
	{
		SurfaceLightPoint (s, mid);
		*l = LightAt (mid, kind);
	}
	return *l;
}

static void LiquidMurk (liquidtexture_t *lt, float light, float *murk)
{
	VectorScale (lt->mean, kinds[lt->kind].bright * light, murk);
	murk[3] = kinds[lt->kind].density * (ENHANCED (r_murk) < 0.05 ? 0.05 : ENHANCED (r_murk));
}

// a liquid's colour as a hue (linear, its brightest 1); slime's a burning
// green when it's green at all
static void LiquidHue (liquidtexture_t *lt, vec3_t hue)
{
	vec3_t	lin;
	float	m;
	int		k;

	for (k=0 ; k<3 ; k++)
		lin[k] = pow (lt->mean[k], 2.2);
	m = lin[0] > lin[1] ? lin[0] : lin[1];
	m = m > lin[2] ? m : lin[2];
	if (lt->kind == LIQUID_SLIME && lin[1] > 0 && lin[1] >= lin[2] && lin[1] >= lin[0] * 0.5f)
	{
		hue[0] = 0.2f;
		hue[1] = 1;
		hue[2] = 0.1f;
	}
	else if (m > 0)
		VectorScale (lin, 1 / m, hue);
	else
		hue[0] = hue[1] = hue[2] = 1;
}

/*
===============
LiquidPaint

Slime burns of itself, however dull its texture: a glow of its own
colour, as bright as a twentieth of white where the texture is as bright
as it is on average (the liquid shader takes it by each texel's
brightness, squared), in display values through the enhanced contrast
(gl_shader.c's Enhance); the last, one over that average.  None for the
other kinds.
===============
*/
static void LiquidPaint (liquidtexture_t *lt, float *paint)
{
	extern cvar_t	r_slimelight;
	vec3_t	hue;
	float	lum, scale, c, o, contrast;
	int		k;

	paint[0] = paint[1] = paint[2] = paint[3] = 0;
	scale = ENHANCED (r_slimelight);
	lum = 0.3f * lt->mean[0] + 0.59f * lt->mean[1] + 0.11f * lt->mean[2];
	if (lt->kind != LIQUID_SLIME || scale <= 0 || lum <= 0)
		return;
	LiquidHue (lt, hue);
	scale *= 0.05f / (0.3f * hue[0] + 0.59f * hue[1] + 0.11f * hue[2]);
	contrast = E_Contrast ();
	for (k=0 ; k<3 ; k++)
	{
		c = 0.25f * pow (hue[k] * scale / 0.25f, contrast);
		o = c > 0.7f ? c - 0.7f : 0;
		c = (c < 0.7f ? c : 0.7f) + 0.3f * o / (o + 0.3f);
		paint[k] = pow (c, 1 / 2.2);
	}
	paint[3] = 1 / lum;
}

/*
===============
SurfaceBody

The body of liquid a surface is part of; one of a brush entity, or not
found, is taken as its own
===============
*/
static float *SurfaceBody (msurface_t *s)
{
	static float	own[BODY_SIZE];
	glpoly_t		*p;
	float			*v, mins[2], maxs[2];
	int				i, j;

	i = s - cl.worldmodel->surfaces;
	if (surfbody && i >= 0 && i < numsurfbody && surfbody[i] >= 0)
		return bodies + surfbody[i]*BODY_SIZE;
	mins[0] = mins[1] = 999999;
	maxs[0] = maxs[1] = -999999;
	for (p=s->polys ; p ; p=p->next)
		for (i=0, v=p->verts[0] ; i<p->numverts ; i++, v+=VERTEXSIZE)
			for (j=0 ; j<2 ; j++)
			{
				mins[j] = fminf (mins[j], v[j]);
				maxs[j] = fmaxf (maxs[j], v[j]);
			}
	j = maxs[1] - mins[1] > maxs[0] - mins[0];
	own[0] = !j;
	own[1] = j;
	own[2] = fmaxf (maxs[j] - mins[j], 1);
	own[3] = fmaxf (maxs[!j] - mins[!j], 1);
	own[4] = 0;
	return own;
}

/*
===============
CopyScene

What's drawn so far and its depth, into textures the shader reads
===============
*/
static void CopyScene (GLint *vp, qboolean copydepth)
{
	if (!scenetex)
	{	// GLQuake names its textures by counting, not with glGenTextures
		scenetex = texture_extension_number++;
		depthtex = texture_extension_number++;
	}

	if (vp[2] != scenewidth || vp[3] != sceneheight)
	{
		glBindTexture (GL_TEXTURE_2D, scenetex);
		glTexImage2D (GL_TEXTURE_2D, 0, GL_RGB8, vp[2], vp[3], 0, GL_RGB, GL_UNSIGNED_BYTE, NULL);
		glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
		glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
		glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
		glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
		glBindTexture (GL_TEXTURE_2D, depthtex);
		glTexImage2D (GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, vp[2], vp[3], 0, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, NULL);
		glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
		glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
		glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
		glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
		scenewidth = vp[2];
		sceneheight = vp[3];
		copydepth = true;
	}

	glBindTexture (GL_TEXTURE_2D, scenetex);
	glCopyTexSubImage2D (GL_TEXTURE_2D, 0, 0, 0, vp[0], vp[1], vp[2], vp[3]);
	if (copydepth)
	{
		glBindTexture (GL_TEXTURE_2D, depthtex);
		glCopyTexSubImage2D (GL_TEXTURE_2D, 0, 0, 0, vp[0], vp[1], vp[2], vp[3]);
	}
	currenttexture = -1;		// unit 0's texture changed under GL_Bind
}

// the blood in the water this frame (gl_waterblood.c): where its field
// lies and how thick it is, and the steps through it, 0 for none
static float	bloodfield[7];
static int		bloodsteps;

// the blood's uniforms, its colour as lit as light (the liquid shader or
// the view from inside in use)
static void SetBlood (float light)
{
	float	color[3] = {0};

	if (bloodsteps)
		R_WaterBloodColor (light, color);
	GLSL_SetWaterBlood (bloodfield, bloodfield + 3, bloodsteps, color, bloodfield[6]);
}

/*
===============
DrawUnderwater

The view from inside a liquid, over everything drawn so far
===============
*/
static void DrawUnderwater (float *viewport, float *depthrange, float *murk, int lightsteps, float *lightfield, float light, float emerging, float identityLight)
{
	float		tanhalf[2];
	qboolean	cull;

	tanhalf[0] = tan (r_refdef.fov_x * M_PI / 360.0);
	tanhalf[1] = tan (r_refdef.fov_y * M_PI / 360.0);
	GLSL_UseUnderwater (viewport, depthrange, animtime, murk, tanhalf, ENHANCED (r_waterwarp), emerging, r_origin, vpn, vright, vup, identityLight);
	if (!emerging)
	{
		GLSL_SetWaterLight (lightfield, lightfield + 3, lightsteps, lightfield[6]);
		SetBlood (light);
	}

	cull = glIsEnabled (GL_CULL_FACE);
	glDisable (GL_CULL_FACE);
	glDisable (GL_DEPTH_TEST);
	glDepthMask (GL_FALSE);
	glBegin (GL_QUADS);
	glVertex2f (-1, -1);
	glVertex2f (1, -1);
	glVertex2f (1, 1);
	glVertex2f (-1, 1);
	glEnd ();
	glDepthMask (GL_TRUE);
	glEnable (GL_DEPTH_TEST);
	if (cull)
		glEnable (GL_CULL_FACE);

	GLSL_Disable ();
}

static void SceneDimensions (const GLint *vp, float *viewport, float *depthrange)
{
	int i;

	for (i=0 ; i<4 ; i++)
		viewport[i] = vp[i];
	depthrange[0] = gldepthmin;
	depthrange[1] = gldepthmax;
	depthrange[2] = R_NEAR_CLIP;
	depthrange[3] = r_farclip;
}

// Refract the completed world briefly on surfacing, before the weapon
// and HUD. Ignore discontinuities from map changes and spectator jumps.
void R_DrawWaterExit (int frame)
{
	GLint	vp[4];
	float	viewport[4], depthrange[4], remaining;
	vec3_t	move;

	VectorSubtract (r_origin, lastwaterpos, move);
	VectorCopy (r_origin, lastwaterpos);
	if (eyein || r_viewcontents != CONTENTS_EMPTY || DotProduct (move, move) > 96*96)
	{
		lastwaterframe = eyein == 1 ? frame : -1;
		waterexit = -1;
		return;
	}
	if (lastwaterframe == frame - 1)
		waterexit = cl.time;
	lastwaterframe = -1;
	remaining = 1 - (cl.time - waterexit) / 0.32;
	if (waterexit < 0 || remaining <= 0 || remaining > 1 || ENHANCED (r_waterwarp) <= 0)
		return;

	GL_DisableMultitexture ();
	glGetIntegerv (GL_VIEWPORT, vp);
	CopyScene (vp, false);
	GLSL_BindLiquidScene (scenetex, depthtex);
	SceneDimensions (vp, viewport, depthrange);
	DrawUnderwater (viewport, depthrange, eyemurk, 0, liquidlightfield, 0, remaining, 1);
}

// how a kind is seen, with as much of its texture over what's seen
// through it as r_watertexture says: water that, slime as much more as it
// has of its own
static void LiquidLook (int kind, float *look)
{
	float	share;

	memcpy (look, kinds[kind].look, sizeof(kinds[kind].look));
	if (look[0] < 0.5)
		return;		// not seen through: all texture
	share = r_watertexture.value < 0 ? 0 : r_watertexture.value > 1 ? 1 : r_watertexture.value;
	look[3] = kinds[kind].look[3] / kinds[LIQUID_WATER].look[3] * share;
	if (look[3] > 1)
		look[3] = 1;
}

/*
===============
Quake3Look

Quake III supplies a material tint and coloured pool lighting. Its shallow
opaque slime needs enough density to hide the floor.
===============
*/
#define	THICK_DENSITY	0.25f		// of slime no look gets far into, per unit
#define	THICK_FILM		2.2f		// how many times the share of its picture shows, over other slime's

static void Quake3Look (liquidtexture_t *lt, int surface, float *murk, float *paint, float *look, float *film, float *tint)
{
	int		k;

	VectorCopy (lt->look.film, film);
	memset (paint, 0, 4 * sizeof(*paint));
	if ((lt->look.thick && lt->kind == LIQUID_SLIME) || lt->kind == LIQUID_LAVA)
	{
		look[3] = fminf (look[3] * THICK_FILM, 1);
		if (!eyein)
			murk[3] = fmaxf (murk[3], THICK_DENSITY);
		return;
	}
	if (surftint && surface >= 0 && surface < numsurflight)
		VectorCopy (surftint[surface], tint);
	for (k=0 ; k<3 ; k++)
		murk[k] = eyein ? eyemurk[k] : murk[k] * tint[k];		// from under it, it's what's around the eye
}

/*
===============
DrawLiquidSurface

One liquid surface, the world's or a brush entity's (el: where its
entity puts it, and what its liquid fills), with the liquid shader in
use.  last and laststeps: the liquid whose texture is bound, and the
steps through the light in the water set, kept from one to the next
===============
*/
static void DrawLiquidSurface (msurface_t *s, entityliquid_t *el, qboolean lit, float *lightfield,
	liquidtexture_t **last, int *laststeps)
{
	liquidtexture_t	*lt;
	glpoly_t		*p;
	float			*v, *m, murk[4], paint[4], look[4], film[3] = {1, 1, 1}, light, w[3];
	vec3_t			tint = {1, 1, 1};
	const float		*place;
	GLuint			simtex = 0;
	int				i, j, steps;

	lt = LiquidTexture (s->texinfo->texture);
	steps = lit && lt->kind == LIQUID_WATER ? R_WaterLightSteps () : 0;		// water only has light in it
	if (steps != *laststeps)
	{
		GLSL_SetWaterLight (lightfield, lightfield + 3, steps, lightfield[6]);
		*laststeps = steps;
	}
	if (!el && (lt->kind == LIQUID_LAVA || lt->kind == LIQUID_SLIME))
		R_LiquidFxSurface (s, lt->kind == LIQUID_LAVA);		// embers, haze
	light = SurfaceLight (s, lt->kind);
	LiquidMurk (lt, light, murk);
	LiquidPaint (lt, paint);
	SetBlood (light);
	LiquidLook (lt->kind, look);
	if (lt->quake3)
		Quake3Look (lt, s - cl.worldmodel->surfaces, murk, paint, look, film, tint);
	GLSL_SetLiquid (murk, look, (float *)kinds[lt->kind].motion, SurfaceBody (s), s->texinfo->vecs,
		el ? el->box : HangBox (s - cl.worldmodel->surfaces), paint, film, CONTENTS_WATER - (int)lt->kind);
	if (cl.worldmodel->quake3)
		GLSL_SetWaterMaterial (el ? NULL : R_Quake3WaterMaterial (s - cl.worldmodel->surfaces));
	place = NULL;
	if (!el && surfbody)
	{
		i = s - cl.worldmodel->surfaces;
		if (i >= 0 && i < numsurfbody)
			place = R_LiquidSimPlace (surfbody[i], &simtex);
	}
	GLSL_SetSim (place, simtex);
	if (lt != *last)
	{
		GL_Bind (s->texinfo->texture->gl_texturenum);
		if (lt->kind == LIQUID_WATER && !lt->texel[0])
		{
			// The BSP's tile dimensions can differ from the uploaded picture,
			// especially when a Quake III shader supplies the texture.
			GLint width, height;
			glGetTexLevelParameteriv (GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &width);
			glGetTexLevelParameteriv (GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &height);
			lt->texel[0] = width > 0 ? 64.0f / width : 1;
			lt->texel[1] = height > 0 ? 64.0f / height : 1;
		}
		GLSL_SetWaterPixels (lt->texel);
		*last = lt;
	}
	glColor3f (light * tint[0], light * tint[1], light * tint[2]);
	if (place && (j = R_LiquidSimMesh (i, &v)))
	{	// its body moving: a fine mesh, raised and lowered with its level
		glEnableClientState (GL_VERTEX_ARRAY);
		glEnableClientState (GL_TEXTURE_COORD_ARRAY);
		glVertexPointer (4, GL_FLOAT, 6 * sizeof(float), v);
		glTexCoordPointer (2, GL_FLOAT, 6 * sizeof(float), v + 4);
		glDrawArrays (GL_TRIANGLES, 0, j);
		glDisableClientState (GL_TEXTURE_COORD_ARRAY);
		glDisableClientState (GL_VERTEX_ARRAY);
		return;
	}
	m = el ? el->place : NULL;
	for (p=s->polys ; p ; p=p->next)
	{
		glBegin (GL_POLYGON);
		for (i=0, v=p->verts[0] ; i<p->numverts ; i++, v+=VERTEXSIZE)
		{
			glTexCoord2f (v[3], v[4]);
			if (m)
			{	// the shader takes where it is in the world from the point
				for (j=0 ; j<3 ; j++)
					w[j] = m[9+j] + m[j] * v[0] + m[3+j] * v[1] + m[6+j] * v[2];
				glVertex3fv (w);
			}
			else
				glVertex3fv (v);
		}
		glEnd ();
	}
}

/*
===============
DrawTeleporters

The teleporters' faces that show where they lead (gl_teleport.c), with
their own shader
===============
*/
static void DrawTeleporters (qboolean under, float *fog)
{
	const glteleview_t	*view;
	liquidtexture_t		*lt;
	msurface_t			*s;
	glpoly_t			*p;
	float				*v, murk[4], light;
	int					i;
	qboolean			any = false;

	for (s=waterchain ; s ; s=s->texturechain)
	{
		if (!(view = R_TeleportView (s)))
			continue;
		if (!any)
			GLSL_UseTeleporter (animtime, r_origin, under, fog);
		any = true;
		lt = LiquidTexture (s->texinfo->texture);
		light = SurfaceLight (s, lt->kind);
		LiquidMurk (lt, light, murk);
		GLSL_SetTeleporter (view, murk[3]);
		GL_Bind (s->texinfo->texture->gl_texturenum);
		glColor3f (light, light, light);
		for (p=s->polys ; p ; p=p->next)
		{
			glBegin (GL_POLYGON);
			for (i=0, v=p->verts[0] ; i<p->numverts ; i++, v+=VERTEXSIZE)
			{
				glTexCoord2f (v[3], v[4]);
				glVertex3fv (v);
			}
			glEnd ();
		}
	}
}

// Caustics, particles and the liquid pass share one field per frame.
static void UpdateWaterLighting (void)
{
	if (waterlightframe != r_framecount)
	{
		waterlightframe = r_framecount;
		memset (liquidlightfield, 0, sizeof(liquidlightfield));
		liquidlighttex = R_WaterLightFrame () ?
			R_WaterLightField (liquidlightfield, liquidlightfield + 3, liquidlightfield + 6) : 0;
	}
}

static qboolean BindWaterLighting (void)
{
	UpdateWaterLighting ();
	if (liquidlighttex)
		GLSL_BindWaterLight (liquidlighttex);
	return liquidlighttex != 0;
}

static qboolean BeginLiquidScene (float *viewport, float *depthrange, float *lightfield,
	qboolean refraction, qboolean translucent)
{
	GLint		vp[4];

	GL_DisableMultitexture ();
	glGetIntegerv (GL_VIEWPORT, vp);
	if (refraction)
	{
		// Opaque liquids may have written depth since the world copy.
		// The sorted translucent pass leaves that depth alone.
		CopyScene (vp, !translucent || !translucent_depth_ready);
		if (translucent)
			translucent_depth_ready = true;
	}
	SceneDimensions (vp, viewport, depthrange);
	GLSL_BindLiquidScene (scenetex, depthtex);

	BindWaterLighting ();
	if (!blood_ready)
	{
		blood_ready = true;
		memset (bloodfield, 0, sizeof(bloodfield));
		liquidbloodtex = R_WaterBloodField (bloodfield, bloodfield + 3, bloodfield + 6);
		bloodsteps = liquidbloodtex ? WATERBLOOD_STEPS : 0;
	}
	memcpy (lightfield, liquidlightfield, sizeof(liquidlightfield));
	if (liquidbloodtex)
		GLSL_BindWaterBlood (liquidbloodtex, R_WaterBloodGrain ());
	return liquidlighttex != 0;
}

/*
===============
R_DrawLiquids

The liquid surfaces R_DrawWorld chained, the view from inside one, and
the splashes and bubbles (gl_liquidfx.c), after the scene and before the
gun
===============
*/
static void DrawWaterOnSurfaces (qboolean cutaway, qboolean lit);

// whether a liquid surface is seen through (water, slime), and so samples
// the scene copied behind it; lava and teleporters aren't
static qboolean SeenThrough (msurface_t *s)
{
	return kinds[LiquidTexture (s->texinfo->texture)->kind].look[0] > 0.5;
}

// whether any of the brush entities' liquids queued is
static qboolean EntityLiquidsSeenThrough (void)
{
	int		i;

	for (i=0 ; i<numentityliquids ; i++)
		if (SeenThrough (entityliquids[i].s))
			return true;
	return false;
}

// whether any of the world's liquids queued, or the brush entities', is
static qboolean LiquidsSeenThrough (void)
{
	msurface_t	*s;

	for (s=waterchain ; s ; s=s->texturechain)
		if (SeenThrough (s))
			return true;
	return EntityLiquidsSeenThrough ();
}

void R_DrawLiquids (float identityLight)
{
	msurface_t		*s;
	liquidtexture_t	*lt, *last, *eyeliquid;
	float			viewport[4], depthrange[4], fog[4], eyelight = 1, lightfield[7];
	int				i, eyekind, laststeps;
	qboolean		under, lit, cutaway, cull;

	blood_ready = translucent_depth_ready = false;
	R_LiquidFxFrame ();
	R_WaterLightBake ();		// as soon as the bake's done, before the water's seen

	under = onlywater ? R_LiquidMedium (r_viewcontents) == CONTENTS_WATER
		: r_viewcontents <= CONTENTS_WATER && R_LiquidMedium (r_viewcontents) >= CONTENTS_LAVA;
	cutaway = r_viewcontents == CONTENTS_SOLID;
	eyekind = LIQUID_WATER;
	eyein = 0;
	seenmurk[3] = 0;
	if (!waterchain && !numentityliquids && !under)
	{	// no liquid in sight: only what's out of them
		if (cutaway)
			DrawWaterOnSurfaces (true, false);
		R_LiquidFxDraw (false, NULL);
		return;
	}

	// the murk around the eye: the kind it's in, in a texture of that kind
	// if one's in sight, by the light where the eye is
	fog[0] = fog[1] = fog[2] = fog[3] = 0;
	if (under)
	{
		eyekind = r_viewcontents == CONTENTS_LAVA ? LIQUID_LAVA
			: r_viewcontents == CONTENTS_SLIME ? LIQUID_SLIME : LIQUID_WATER;
		eyeliquid = NULL;
		for (s=waterchain ; s ; s=s->texturechain)
		{
			lt = LiquidTexture (s->texinfo->texture);
			if (lt->kind == eyekind)
			{
				eyeliquid = lt;
				break;
			}
		}
		eyelight = LightAt (r_origin, eyekind);
		if (eyeliquid && !eyeliquid->quake3)
			LiquidMurk (eyeliquid, eyelight, fog);
		else if (R_Quake3LiquidColor (r_origin, fog))
		{
			vec3_t	tint = {1, 1, 1};

			if (eyekind == LIQUID_WATER)
				R_LightPointTint (tint);		// LightAt's
			for (i=0 ; i<3 ; i++)
				fog[i] *= kinds[eyekind].bright * eyelight * tint[i];
			fog[3] = kinds[eyekind].density * (ENHANCED (r_murk) < 0.05 ? 0.05 : ENHANCED (r_murk));
		}
		else
		{	// none in sight: Quake's own tint for it
			fog[0] = (eyekind == LIQUID_LAVA ? 1.0 : eyekind == LIQUID_SLIME ? 0.0 : 0.51) * 0.45 * eyelight;
			fog[1] = (eyekind == LIQUID_LAVA ? 0.31 : eyekind == LIQUID_SLIME ? 0.1 : 0.31) * 0.45 * eyelight;
			fog[2] = (eyekind == LIQUID_LAVA ? 0.0 : eyekind == LIQUID_SLIME ? 0.02 : 0.2) * 0.45 * eyelight;
			fog[3] = kinds[eyekind].density * (ENHANCED (r_murk) < 0.05 ? 0.05 : ENHANCED (r_murk));
		}
	}

	if (under)
	{
		eyein = eyekind == LIQUID_WATER ? 1 : 2;
		memcpy (eyemurk, fog, sizeof(eyemurk));
	}

	// what's across the surfaces from the eye goes with what's behind them
	R_LiquidFxDraw (!under, NULL);

	// the scene copied for the view from under a liquid and for the liquids
	// seen through; lava and teleporters only cover it
	lit = BeginLiquidScene (viewport, depthrange, lightfield, under || LiquidsSeenThrough (), false);

	// The liquid surfaces sample the scene we just copied and cover this tint
	// wherever the view actually goes through them.
	if (cutaway)
		DrawWaterOnSurfaces (true, lit);

	if (under)
		DrawUnderwater (viewport, depthrange, fog, lit && eyekind == LIQUID_WATER ? R_WaterLightSteps () : 0, lightfield, eyelight, 0, identityLight);

	if (waterchain || numentityliquids)
	{
		glLoadMatrixf (r_world_matrix);
		DrawTeleporters (under, fog);		// first, with their own shader
		GLSL_UseLiquid (viewport, depthrange, animtime, r_origin, under, fog, under ? 0 : ENHANCED (r_glints), identityLight);
		last = NULL;
		laststeps = -1;
		cull = glIsEnabled (GL_CULL_FACE);
		if (cl.worldmodel->quake3)
			glDisable (GL_CULL_FACE);		// its liquids have one face for both sides
		// the world's water last, so that from out of it the sunlight in
		// the air can go on into it where it's drawn (gl_atmosphere.c);
		// brush entities' liquids before that, which the sunlight takes
		// for solid, as their liquid fills only their boxes
		for (s=waterchain ; s ; s=s->texturechain)
			if (LiquidTexture (s->texinfo->texture)->kind != LIQUID_WATER && !R_TeleportView (s))
				DrawLiquidSurface (s, NULL, lit, lightfield, &last, &laststeps);
		for (i=0 ; i<numentityliquids ; i++)
			DrawLiquidSurface (entityliquids[i].s, &entityliquids[i], lit, lightfield, &last, &laststeps);
		for (s=waterchain ; s ; s=s->texturechain)
		{
			lt = LiquidTexture (s->texinfo->texture);
			if (lt->kind != LIQUID_WATER)
				continue;
			if (!under && !seenmurk[3])
			{
				if (R_AtmosphereBeforeWater ())
					last = NULL;		// unit 0's texture changed
				LiquidMurk (lt, 1, seenmurk);
			}
			DrawLiquidSurface (s, NULL, lit, lightfield, &last, &laststeps);
		}
		if (cull)
			glEnable (GL_CULL_FACE);
		glColor3f (1, 1, 1);
		GLSL_Disable ();
		waterchain = NULL;
		numentityliquids = 0;
	}

	// and what's on the eye's side, in the murk if the eye's in a liquid
	R_LiquidFxDraw (under, under ? fog : NULL);
}

/*
================
R_DrawTranslucentBrushLiquids

Draw the queued liquid faces at their place in the brush's sorted faces,
capturing the color behind them when they refract it.
================
*/
void R_DrawTranslucentBrushLiquids (void)
{
	liquidtexture_t	*last = NULL;
	float			viewport[4], depthrange[4], lightfield[7], fog[3] = {0};
	int				i, laststeps = -1;
	qboolean		lit, refraction;

	if (!numentityliquids)
		return;
	refraction = EntityLiquidsSeenThrough ();
	glPushMatrix ();
	glLoadMatrixf (r_world_matrix);
	lit = BeginLiquidScene (viewport, depthrange, lightfield, refraction, true);
	if (eyein)
		VectorCopy (eyemurk, fog);
	GLSL_UseLiquid (viewport, depthrange, animtime, r_origin, eyein != 0, fog,
		eyein ? 0 : ENHANCED (r_glints), 1);

	R_EntityAlphaBlend ();
	glDepthMask (GL_FALSE);
	for (i=0 ; i<numentityliquids ; i++)
		DrawLiquidSurface (entityliquids[i].s, &entityliquids[i], lit, lightfield, &last, &laststeps);
	numentityliquids = 0;
	glColor3f (1, 1, 1);
	GLSL_Disable ();
	glPopMatrix ();
}

/*
===============
R_LiquidEye

What the eye was in when the liquids were drawn this frame: 0 the air, 1
water, 2 slime or lava (or any, with Quake's own liquids).  In water, its
murk (colour, and how much it swallows per unit) and the height of its
surface over the eye; in the air, the murk of the water in sight, with
none swallowed (murk[3] 0) when there's none.
===============
*/
int R_LiquidEye (float *murk, float *surface)
{
	if (!ENHANCED (r_liquids))
		return r_viewcontents <= CONTENTS_WATER && R_LiquidMedium (r_viewcontents) >= CONTENTS_LAVA ? 2 : 0;
	if (eyein == 1)
	{
		memcpy (murk, eyemurk, sizeof(eyemurk));
		*surface = R_LiquidTop (r_origin);
	}
	else
		memcpy (murk, seenmurk, sizeof(seenmurk));
	return eyein;
}

// The side view misses the surface film. Use the same scatter colour
// for submerged geometry and models, retaining each pool's texture hue.
static void CutawayMurk (int face, float *murk)
{
	msurface_t *water = cl.worldmodel->surfaces + face;
	liquidtexture_t *lt = LiquidTexture (water->texinfo->texture);

	LiquidMurk (lt, SurfaceLight (water, lt->kind), murk);
	murk[0] *= 0.78f;
	murk[1] += 0.065f;
	murk[2] += 0.10f;
}

float R_CausticStrength (void)
{
	return R_WaterQuality () >= WATER_HIGH ? fminf (2, fmaxf (0, ENHANCED (r_caustics))) : 0;
}

// All map formats share the lighting pass. Only the receiver geometry
// differs between BSP faces and Quake III's clipped triangles.
static void BeginCaustics (float strength, qboolean cutaway, qboolean lit)
{
	GL_DisableMultitexture ();
	if (!cutaway)
		lit = BindWaterLighting ();
	GLSL_UseCaustics (animtime, strength, cutaway, opentex ? openplace : NULL, opentex);
	GLSL_SetWaterLight (liquidlightfield, liquidlightfield + 3, lit ? 1 : 0, liquidlightfield[6]);
	glDepthMask (GL_FALSE);
	glEnable (GL_BLEND);
	if (!cutaway)
		glBlendFunc (GL_DST_COLOR, GL_SRC_COLOR);
}

/*
===============
DrawWaterOnSurfaces

Draw the water's caustics over the world, or blend its murk over the
submerged faces visible in a spectator cutaway.
===============
*/
static void DrawWaterOnSurfaces (qboolean cutaway, qboolean lit)
{
	static float	still[BODY_SIZE] = {1, 0, 1, 1, 0};
	underwaterface_t	*face;
	msurface_t		*s;
	glpoly_t		*p;
	float			*v, strength, murk[4];
	const float		*place, *bodyparams, *watermurk, *box;
	GLuint			simtex = 0;
	int				i, j, drawn, body, lastwater = -1;
	int				count = cutaway ? numunderfaces : numopenfaces;
	qboolean		alphatest = false;

	strength = cutaway ? 0 : R_CausticStrength ();
	if (!ENHANCED (r_liquids) || (!cutaway && strength <= 0) || !count || !cl.worldmodel)
		return;
	drawn = 0;
	for (i=0, face=underfaces ; i<count ; i++, face++)
	{
		s = cl.worldmodel->surfaces + face->face;
		if (s->visframe != r_framecount)
			continue;
		if (!drawn++)
		{
			BeginCaustics (strength, cutaway, lit);
			if (cutaway)
			{
				alphatest = glIsEnabled (GL_ALPHA_TEST);
				glDisable (GL_ALPHA_TEST);
				glLoadMatrixf (r_world_matrix);
				glDepthFunc (GL_EQUAL);	// tint only the surfaces the world pass actually drew
				glBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
			}
		}
		body = surfbody && face->waterface < numsurfbody ? surfbody[face->waterface] : -1;
		bodyparams = watermurk = box = NULL;
		if (cutaway)
		{
			if (lastwater != face->waterface)
			{
				CutawayMurk (face->waterface, murk);
				watermurk = murk;
				box = body >= 0 && poolbounds ? poolbounds[body] : NULL;
				lastwater = face->waterface;
			}
		}
		else
		{
			bodyparams = body >= 0 && bodies ? bodies + body*BODY_SIZE : still;
			place = R_LiquidSimPlace (body, &simtex);
			GLSL_SetSim (place, simtex);
			// Which way the surface faces, for how squarely the light meets it.
			if (s->flags & SURF_PLANEBACK)
				glNormal3f (-s->plane->normal[0], -s->plane->normal[1], -s->plane->normal[2]);
			else
				glNormal3fv (s->plane->normal);
		}
		GLSL_SetCaustics (face->top, bodyparams, watermurk, box);
		// Match the world's geometry so the depth test still agrees.
		p = s->polys;
		glBegin (GL_TRIANGLE_FAN);
		for (j=0, v=p->verts[0] ; j<p->numverts ; j++, v+=VERTEXSIZE)
			glVertex3fv (v);
		glEnd ();
	}
	if (drawn)
	{
		glBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
		glDisable (GL_BLEND);
		if (cutaway)
			glDepthFunc (gldepthmin > gldepthmax ? GL_GEQUAL : GL_LEQUAL);
		if (alphatest)
			glEnable (GL_ALPHA_TEST);
		glDepthMask (GL_TRUE);
		GLSL_Disable ();
	}
}

/*
=============================================================================

QUAKE III'S WATER

What's under the shared surface is found from Quake III's brushes: each
triangle that's in one, cut to it.

=============================================================================
*/

typedef struct
{
	float	xyz[3], normal[3];
} wetvert_t;

typedef struct
{
	vec3_t	mins, maxs;
	float	top;
	int		first, num;
	int		body;			// the body of water it's of, -1 where none of its surface was found
	int		rim;			// a kind of liquid and one more: what's just over that; 0: what's under water
} wetpool_t;

static wetvert_t	*wetverts;
static wetpool_t	*wetpools;
static int			numwetverts, maxwetverts, numwetpools;

#define	WET_CORNERS	64

static int PointContents (vec3_t p);

// Only reflect onto low ceilings with open air down to the surface.
static qboolean AirOverPool (vec3_t p, float top, float ceiling)
{
	p[2] = top - 1;
	if (R_LiquidMedium (World_PointContents (cl.worldmodel, p)) != CONTENTS_WATER)
		return false;
	for (p[2] = top + 1 ; p[2] < ceiling ; p[2] += 8)
		if (R_LiquidMedium (World_PointContents (cl.worldmodel, p)) != CONTENTS_EMPTY)
			return false;
	// Check for a solid underside at the overlap before seeding a drip.
	p[2] = ceiling + 1;
	if (World_PointContents (cl.worldmodel, p) == CONTENTS_SOLID)
	{
		p[2] -= 2;
		if (World_PointContents (cl.worldmodel, p) == CONTENTS_EMPTY)
			R_WaterLedge (p);
	}
	return true;
}

// what of a polygon is behind a plane, or less than slack before it
static int CutWet (const wetvert_t *in, int num, const float *plane, float slack, wetvert_t *out)
{
	float	d, next, f;
	int		i, k, n = 0;

	for (i=0 ; i<num ; i++)
	{
		const wetvert_t	*a = &in[i], *b = &in[(i+1) % num];

		d = DotProduct (a->xyz, plane) - plane[3] - slack;
		next = DotProduct (b->xyz, plane) - plane[3] - slack;
		if (d <= 0 && n < WET_CORNERS)
			out[n++] = *a;
		if ((d < 0 && next > 0) || (d > 0 && next < 0))
		{
			if (n == WET_CORNERS)
				break;
			f = d / (d - next);
			for (k=0 ; k<3 ; k++)
			{
				out[n].xyz[k] = a->xyz[k] + f * (b->xyz[k] - a->xyz[k]);
				out[n].normal[k] = a->normal[k] + f * (b->normal[k] - a->normal[k]);
			}
			n++;
		}
	}
	return n;
}

static void AddWet (const wetvert_t *v, int num)
{
	int		i;

	if (numwetverts + (num - 2)*3 > maxwetverts)
	{
		maxwetverts = (numwetverts + num*3) * 2;
		wetverts = realloc (wetverts, maxwetverts * sizeof(*wetverts));
		if (!wetverts)
			Sys_Error ("AddWet: out of memory");
	}
	for (i=2 ; i<num ; i++)
	{
		wetverts[numwetverts++] = v[0];
		wetverts[numwetverts++] = v[i-1];
		wetverts[numwetverts++] = v[i];
	}
}

// the body whose surface is at top somewhere over a box, -1 for none
static int BodyOver (const float *mins, const float *maxs, float top, int kind)
{
	msurface_t	*s = cl.worldmodel->surfaces;
	glpoly_t	*p;
	float		lo[2], hi[2];
	int			i, j, k;

	for (i=0 ; i<numsurfbody ; i++, s++)
	{
		if (surfbody[i] < 0 || fabsf (s->plane->dist / s->plane->normal[2] - top) > 2
		|| LiquidTexture (s->texinfo->texture)->kind != kind)
			continue;
		lo[0] = lo[1] = 999999;
		hi[0] = hi[1] = -999999;
		for (p=s->polys ; p ; p=p->next)
			for (j=0 ; j<p->numverts ; j++)
				for (k=0 ; k<2 ; k++)
				{
					lo[k] = fminf (lo[k], p->verts[j][k]);
					hi[k] = fmaxf (hi[k], p->verts[j][k]);
				}
		if (lo[0] < maxs[0] && hi[0] > mins[0] && lo[1] < maxs[1] && hi[1] > mins[1])
			return surfbody[i];
	}
	return -1;
}

// What of a wall just over a liquid stands in it: a brush of that runs on
// under floors, so a piece at a time
#define	WET_RIM		24
#define	WET_PIECE	16

static void AddRim (const wetvert_t *v, int num, float top, int kind)
{
	wetvert_t	piece[2][WET_CORNERS];
	vec3_t		along, mid;
	float		plane[4], d, least = 999999, most = -999999, at;
	int			i, n;

	along[0] = -v->normal[1];
	along[1] = v->normal[0];
	along[2] = 0;
	if (VectorNormalize (along) <= 0)
		return;
	for (i=0 ; i<num ; i++)
	{
		d = DotProduct (v[i].xyz, along);
		least = fminf (least, d);
		most = fmaxf (most, d);
	}
	for (at=floorf (least / WET_PIECE) * WET_PIECE ; at<most ; at+=WET_PIECE)
	{
		VectorCopy (along, plane);
		plane[3] = at + WET_PIECE;
		n = CutWet (v, num, plane, 0, piece[0]);
		VectorScale (along, -1, plane);
		plane[3] = -at;
		n = n < 3 ? 0 : CutWet (piece[0], n, plane, 0, piece[1]);
		if (n < 3)
			continue;
		VectorCopy (vec3_origin, mid);
		for (i=0 ; i<n ; i++)
			VectorMA (mid, 1.0f / n, piece[1][i].xyz, mid);
		VectorMA (mid, 4, (float *)v->normal, mid);
		mid[2] = top - 2;
		if (PointContents (mid) == CONTENTS_WATER - kind)
			AddWet (piece[1], n);
	}
}

// what of the world's walls and floors is in a brush of liquid, or, for its
// rim, of the walls just over it

static void AddWetPool (const q3liquid_t *q, wetpool_t *pool)
{
	const q3scene_t		*scene = cl.worldmodel->quake3;
	const q3surface_t	*s;
	const q3vert_t		*v;
	wetvert_t			cut[2][WET_CORNERS];
	vec3_t				lo, hi, mid;
	float				plane[4];
	qboolean			waterbank = pool->rim == 1 + LIQUID_WATER, ceiling;
	int					j, k, n, t, now;

	pool->first = numwetverts;
	VectorCopy (q->mins, lo);
	VectorCopy (q->maxs, hi);
	if (pool->rim)
	{
		lo[2] = pool->top;
		hi[2] = pool->top + (waterbank ? WATER_BOUNCE_HEIGHT : WET_RIM);
	}
	for (j=scene->models[0][0] ; j<scene->models[0][0] + scene->models[0][1] ; j++)
	{
		s = &scene->surfaces[j];
		if (!R_Quake3Solid (j))
			continue;
		for (k=0 ; k<3 && s->mins[k] <= hi[k] + 1 && s->maxs[k] >= lo[k] - 1 ; k++)
			;
		if (k < 3)
			continue;
		for (t=0 ; t+2<s->numindexes ; t+=3)
		{
			for (k=0 ; k<3 ; k++)
			{
				v = &scene->verts[s->firstvert + scene->indexes[s->firstindex + t + k]];
				VectorCopy (v->xyz, cut[0][k].xyz);
				VectorCopy (v->normal, cut[0][k].normal);
			}
			ceiling = waterbank && cut[0][0].normal[2] < -0.95f;
			if (pool->rim && !ceiling && (fabsf (cut[0][0].normal[2]) > 0.7f || s->mins[2] > pool->top + WET_RIM))
				continue;
			for (k=0, n=3, now=0 ; k<q->numplanes && n>=3 ; k++, now^=1)
			{
				memcpy (plane, q->planes[k], sizeof(plane));
				if (pool->rim && fabsf (plane[2]) > 0.99f)
				{	// between its surface and a little over that
					plane[0] = plane[1] = 0;
					plane[3] = plane[2] > 0 ? hi[2] : -lo[2];
					plane[2] = plane[2] > 0 ? 1 : -1;
				}
				n = CutWet (cut[now], n, plane, 0.25f, cut[now^1]);
			}
			if (n >= 3 && ceiling)
			{
				VectorCopy (vec3_origin, mid);
				for (k=0 ; k<n ; k++)
					VectorMA (mid, 1.0f / n, cut[now][k].xyz, mid);
				if (AirOverPool (mid, pool->top, mid[2]))
					AddWet (cut[now], n);
			}
			else if (n >= 3 && pool->rim)
				AddRim (cut[now], n, pool->top, pool->rim - 1);
			else if (n >= 3)
				AddWet (cut[now], n);
		}
	}
	pool->num = numwetverts - pool->first;
	if (!pool->num)
		return;
	VectorCopy (lo, pool->mins);
	VectorCopy (hi, pool->maxs);
	numwetpools++;
}

static void FindQuake3Wet (void)
{
	const q3scene_t		*scene = cl.worldmodel ? cl.worldmodel->quake3 : NULL;
	const q3liquid_t	*q, *over;
	wetpool_t			*pool;
	vec3_t				p;
	float				top;
	int					i, j, k, kind;
	qboolean			more;

	free (wetverts);
	free (wetpools);
	wetverts = NULL;
	wetpools = NULL;
	numwetverts = maxwetverts = numwetpools = 0;
	if (!scene || !scene->numliquids)
		return;
	wetpools = calloc (scene->numliquids * 2, sizeof(*wetpools));
	if (!wetpools)
		Sys_Error ("FindQuake3Wet: out of memory");
	for (i=0, q=scene->liquids ; i<scene->numliquids ; i++, q++)
	{
		if ((q->contents != CONTENTS_WATER && q->contents != CONTENTS_SLIME && q->contents != CONTENTS_LAVA) || q->maxs[2] >= 65536)
			continue;
		kind = CONTENTS_WATER - q->contents;
		if (onlywater && kind != LIQUID_WATER)
			continue;
		// up through what water's on this, to the air
		for (k=0 ; k<2 ; k++)
			p[k] = (q->mins[k] + q->maxs[k]) * 0.5f;
		top = q->maxs[2];
		do
		{
			more = false;
			for (j=0, over=scene->liquids ; j<scene->numliquids ; j++, over++)
				if (over->contents == q->contents && over->maxs[2] < 65536 && over->maxs[2] > top + 1 && over->mins[2] <= top + 1
					&& p[0] > over->mins[0] && p[0] < over->maxs[0] && p[1] > over->mins[1] && p[1] < over->maxs[1])
				{
					top = over->maxs[2];
					more = true;
				}
		} while (more);
		if (kind == LIQUID_WATER)
		{
			pool = &wetpools[numwetpools];
			pool->rim = 0;
			pool->top = top;
			pool->body = BodyOver (q->mins, q->maxs, top, kind);
			AddWetPool (q, pool);
		}
		pool = &wetpools[numwetpools];
		pool->rim = 1 + kind;
		pool->top = top;
		pool->body = BodyOver (q->mins, q->maxs, top, kind);
		if (top == q->maxs[2] && pool->body >= 0)
			AddWetPool (q, pool);
	}
	Con_DPrintf ("%i triangles wet by %i brushes of liquid\n", numwetverts / 3, numwetpools);
}

static void DrawQuake3Caustics (void)
{
	float			still[BODY_SIZE] = {1, 0, 1, 1, kinds[LIQUID_WATER].motion[2]};		// for those with no body
	static const vec3_t	stains[3] = {{0, 0, 0}, {-0.675f, 0.375f, -0.806f}, {-0.875f, -0.875f, -0.875f}};		// water's, and slime's (for a green) and lava's as R_SurfaceLine has them
	const float		*place;
	GLuint			simtex = 0;
	float			strength = R_CausticStrength (), rim = fminf (ENHANCED (r_wetrim), 1);
	qboolean		any = false, cull = false;
	int				i;

	if (!ENHANCED (r_liquids) || (strength <= 0 && rim <= 0))
		return;
	for (i=0 ; i<numwetpools ; i++)
	{
		qboolean waterbank = wetpools[i].rim == 1 + LIQUID_WATER;

		if ((wetpools[i].rim ? rim : strength) <= 0 && !(waterbank && strength > 0))
			continue;
		if (R_CullBox (wetpools[i].mins, wetpools[i].maxs))
			continue;
		if (!any)
		{
			any = true;
			BeginCaustics (strength, false, false);
			// cut, its depths aren't to the last bit what they were drawn at
			glEnable (GL_POLYGON_OFFSET_FILL);
			glPolygonOffset (gldepthmin > gldepthmax ? 1 : -1, gldepthmin > gldepthmax ? 2 : -2);
			cull = glIsEnabled (GL_CULL_FACE);
			glDisable (GL_CULL_FACE);
			glEnableClientState (GL_VERTEX_ARRAY);
			glEnableClientState (GL_NORMAL_ARRAY);
			glVertexPointer (3, GL_FLOAT, sizeof(wetvert_t), wetverts->xyz);
			glNormalPointer (GL_FLOAT, sizeof(wetvert_t), wetverts->normal);
		}
		GLSL_SetRim (wetpools[i].rim ? rim : 0, wetpools[i].rim ? stains[wetpools[i].rim - 1] : NULL, waterbank);
		place = R_LiquidSimPlace (wetpools[i].body, &simtex);
		GLSL_SetSim (place, simtex);
		GLSL_SetCaustics (wetpools[i].top, wetpools[i].body >= 0 ? bodies + wetpools[i].body*BODY_SIZE : still, NULL, NULL);
		glDrawArrays (GL_TRIANGLES, wetpools[i].first, wetpools[i].num);
	}
	if (!any)
		return;
	glDisableClientState (GL_NORMAL_ARRAY);
	glDisableClientState (GL_VERTEX_ARRAY);
	glPolygonOffset (0, 0);
	glDisable (GL_POLYGON_OFFSET_FILL);
	if (cull)
		glEnable (GL_CULL_FACE);
	glBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	glDisable (GL_BLEND);
	glDepthMask (GL_TRUE);
	GLSL_Disable ();
}

void R_DrawCaustics (void)
{
	// Particles draw before the water. Keep their lamp and flash samples
	// current even when caustics are disabled or no lit floor is visible.
	if (ENHANCED (r_liquids) && (waterchain || numentityliquids
		|| (r_viewleaf && R_LiquidMedium (r_viewcontents) == CONTENTS_WATER)))
		UpdateWaterLighting ();
	DrawWaterOnSurfaces (false, false);
	DrawQuake3Caustics ();
}

/*
===============
R_SurfaceWaterline

The height of the water or slime beside a world surface, for the band
along it that's wet (the world shader), NO_WATERLINE for none
===============
*/
float R_SurfaceWaterline (msurface_t *s)
{
	int		i;

	if (!ENHANCED (r_liquids) || !surfwaterline)
		return NO_WATERLINE;
	i = s - cl.worldmodel->surfaces;
	if (i < 0 || i >= numsurfwaterline)
		return NO_WATERLINE;
	return surfwaterline[i];
}

/*
===============
R_SurfaceShore

The body of water or slime beside a world surface, as the world shader's
wet stone needs it: how it stirs, as the liquid shader's (axis x and y,
how far it reaches along and across, how much it stirs of its own); NULL
for none
===============
*/
const float *R_SurfaceShore (msurface_t *s)
{
	int		i;

	if (!ENHANCED (r_liquids) || !surfwaterbody || !bodies)
		return NULL;
	i = s - cl.worldmodel->surfaces;
	if (i < 0 || i >= numsurfwaterline || surfwaterbody[i] < 0)
		return NULL;
	return bodies + surfwaterbody[i]*BODY_SIZE;
}

/*
===============
R_SurfaceLine

How the liquid beside a world surface marks it, for the world shader: a
band of its glow up the wall from where it meets it, lava's bright and
short, slime's fainter and reaching further (its colour, as strong as it
is, then how high it reaches), and what it leaves on the stone, as the
colour the stone is taken to where it's wet through (lava chars it,
slime stains it its own green as it darkens it less).  NULL for water,
which only darkens it.
===============
*/
const float *R_SurfaceLine (msurface_t *s)
{
	extern cvar_t	r_lavalight, r_slimelight;
	liquidtexture_t	*lt;
	vec3_t			hue;
	float			glow, *line;
	int				i, k;

	if (!ENHANCED (r_liquids) || !surfwatertex)
		return NULL;
	i = s - cl.worldmodel->surfaces;
	if (i < 0 || i >= numsurfwaterline || surfwatertex[i] < 0)
		return NULL;
	lt = &liquidtextures[surfwatertex[i]];
	if (lt->kind != LIQUID_LAVA && lt->kind != LIQUID_SLIME)
		return NULL;
	line = lt->line;
	if (lt->lineframe == r_framecount)
		return line;
	lt->lineframe = r_framecount;

	LiquidHue (lt, hue);

	if (lt->kind == LIQUID_LAVA)
	{
		glow = r_lavalight.value;
		line[3] = LAVA_BAND;
		for (k=0 ; k<3 ; k++)
			line[4+k] = 1 - 0.75f / 0.4f;		// a quarter left, wet through (the shader's wet is 0.4)
	}
	else
	{
		glow = 0.3f * r_slimelight.value;
		line[3] = SLIME_BAND;
		for (k=0 ; k<3 ; k++)
			line[4+k] = 1 + ((1 + (hue[k] - 1) * 0.7f) * 0.75f - 1) / 0.4f;
	}
	glow = glow < 0 ? 0 : glow;
	for (k=0 ; k<3 ; k++)
		line[k] = hue[k] * glow;
	line[7] = glow < 1 ? glow : 1;		// the glow lies over the stain as strongly as it is
	return line;
}

/*
===============
R_SurfaceSim

The body of water or slime beside a world surface moving, for its wet
stone (gl_liquidsim.c's R_LiquidSimPlace: where, and its texture in tex);
NULL for still, or none
===============
*/
const float *R_SurfaceSim (msurface_t *s, GLuint *tex)
{
	int		i;

	if (!ENHANCED (r_liquids) || !surfwaterbody)
		return NULL;
	i = s - cl.worldmodel->surfaces;
	if (i < 0 || i >= numsurfwaterline || surfwaterbody[i] < 0)
		return NULL;
	return R_LiquidSimPlace (surfwaterbody[i], tex);
}

static void SurfaceBounds (msurface_t *s, float *mins, float *maxs)
{
	glpoly_t	*p;
	float		*v;
	int			i, j;

	for (j=0 ; j<3 ; j++)
	{
		mins[j] = 999999;
		maxs[j] = -999999;
	}
	for (p=s->polys ; p ; p=p->next)
		for (i=0, v=p->verts[0] ; i<p->numverts ; i++, v+=VERTEXSIZE)
			for (j=0 ; j<3 ; j++)
			{
				if (v[j] < mins[j])
					mins[j] = v[j];
				if (v[j] > maxs[j])
					maxs[j] = v[j];
			}
}

// At map load, associate the underside of a nearby ceiling or walkway
// with the pool below only if their overlap has open air in between.
static qboolean OverPool (msurface_t *s, const float *sb, const float *lb)
{
	vec3_t p;
	float normal = s->flags & SURF_PLANEBACK ? -s->plane->normal[2] : s->plane->normal[2];
	int j;

	if (normal > -0.95f || sb[2] - lb[2] >= WATER_BOUNCE_HEIGHT)
		return false;
	for (j=0 ; j<2 ; j++)
	{
		float low = fmaxf (sb[j], lb[j]), high = fminf (sb[j+3], lb[j+3]);
		if (high - low < 2)
			return false;
		p[j] = (high + low) * 0.5f;
	}
	return AirOverPool (p, lb[2], sb[2]);
}

/*
===============
FindWaterlines

Each world surface that reaches from under the top of water, slime or
lava to not far above it, beside it, takes its height: walls and banks
along the waterline.  Slime's glow reaches further up the wall.
===============
*/
static void FindWaterlines (void)
{
	model_t			*m;
	msurface_t		*l, *s;
	liquidtexture_t	*lt;
	float			*bounds, *lb, *sb, z, above;
	int				i, j, k, n;

	free (surfwaterline);
	free (surfwaterbody);
	free (surfwatertex);
	surfwaterline = NULL;
	surfwaterbody = NULL;
	surfwatertex = NULL;
	numsurfwaterline = 0;
	m = cl.worldmodel;
	if (!m)
		return;
	n = m->nummodelsurfaces;
	surfwaterline = malloc (n * sizeof(float) + 1);
	surfwaterbody = malloc (n * sizeof(int) + 1);
	surfwatertex = malloc (n * sizeof(int) + 1);
	bounds = malloc (n * 6 * sizeof(float) + 1);
	if (!surfwaterline || !surfwaterbody || !surfwatertex || !bounds)
		Sys_Error ("FindWaterlines: out of memory");
	numsurfwaterline = n;
	for (i=0 ; i<n ; i++)
	{
		surfwaterline[i] = NO_WATERLINE;
		surfwaterbody[i] = -1;
		surfwatertex[i] = -1;
		SurfaceBounds (&m->surfaces[i], bounds + i*6, bounds + i*6 + 3);
	}

	for (i=0, l=m->surfaces ; i<n ; i++, l++)
	{
		if (!(l->flags & SURF_DRAWTURB) || (surfhang && i < numsurfbody && surfhang[i]))
			continue;		// not a liquid's top
		lb = bounds + i*6;
		if (lb[5] - lb[2] > 1)
			continue;		// not a level surface
		lt = LiquidTexture (l->texinfo->texture);
		if (lt->kind == LIQUID_TELEPORT)
			continue;
		z = lb[2];
		above = lt->kind == LIQUID_SLIME ? SLIME_BAND + 2 : 12;
		for (j=0, s=m->surfaces ; j<n ; j++, s++)
		{
			if (s->flags & (SURF_DRAWTURB | SURF_DRAWSKY))
				continue;
			sb = bounds + j*6;
			if (sb[2] > z + WATER_BOUNCE_HEIGHT || sb[5] < z - 2)
				continue;		// all above the band, or all under the liquid
			if (sb[0] > lb[3] + 4 || sb[3] < lb[0] - 4 || sb[1] > lb[4] + 4 || sb[4] < lb[1] - 4)
				continue;		// not beside it
			if (sb[2] > z + above && (lt->kind != LIQUID_WATER || !OverPool (s, sb, lb)))
				continue;
			if (z > surfwaterline[j])
			{
				surfwaterline[j] = z;
				// lava doesn't run up the stone
				surfwaterbody[j] = surfbody && i < numsurfbody && lt->kind != LIQUID_LAVA ? surfbody[i] : -1;
				surfwatertex[j] = lt - liquidtextures;
			}
		}
	}
	free (bounds);

	for (i=j=k=0 ; i<n ; i++)
	{
		if (surfwaterline[i] != NO_WATERLINE)
			j++;
		if (surfwaterbody[i] >= 0)
			k++;
	}
	Con_DPrintf ("%i surfaces along water, slime or lava, %i by a body of it\n", j, k);
}

/*
===============
FindUnderwater

Each world surface under water, with the water open to the air straight
over its middle or near one of its corners, takes the water's height there
and its body, for the caustics: a pool's floor and its walls below the
surface, but not the ceiling of a room beneath one, or what's wholly under
a ledge.  Which of it the light reaches is worked out where it's drawn,
from where the water's open (MakeOpenWater), so a face partly under a
ledge or a walkway is lit where it isn't, not wholly or not at all.
===============
*/
static int PointContents (vec3_t p)
{
	return R_LiquidMedium (World_PointContents (cl.worldmodel, p));
}

typedef struct
{
	float	mins[2], maxs[2], top;
	int		face;
} waterlevel_t;

// from p, in the water a little out from a surface, straight up to where
// the water ends: the liquid face there, if open to the air
static const waterlevel_t *OpenOver (vec3_t start, const waterlevel_t *liquids, int numliquids)
{
	vec3_t	p;
	float	lo, hi, mid;
	int		k;

	VectorCopy (start, p);
	if (PointContents (p) != CONTENTS_WATER)
		return NULL;
	lo = p[2];
	for (hi=lo+8 ; hi<lo+4096 ; hi+=8)
	{
		p[2] = hi;
		if (PointContents (p) != CONTENTS_WATER)
			break;
		lo = hi;
	}
	for (k=0 ; k<8 ; k++)
	{
		p[2] = mid = (lo + hi) / 2;
		if (PointContents (p) == CONTENTS_WATER)
			lo = mid;
		else
			hi = mid;
	}
	p[2] = hi + 0.5;
	if (PointContents (p) != CONTENTS_EMPTY)
		return NULL;
	for (k=0 ; k<numliquids ; k++, liquids++)
		if (fabs (liquids->top - hi) < 2 && p[0] > liquids->mins[0] - 1 && p[0] < liquids->maxs[0] + 1
			&& p[1] > liquids->mins[1] - 1 && p[1] < liquids->maxs[1] + 1)
			return liquids;
	return NULL;
}

// Soften the footprint of incoming light across the whole opening,
// including where adjacent water faces meet. Filter only the red channel.
// The floor mask in green must still reach zero under cover.
static void SoftenOpening (byte *open, int width, int height)
{
	byte *row = malloc (width * height);
	int x, y, i, k, sum;

	if (!row)
		return;
	// A separable tent with a radius of four texels, once per map.
	for (y=0 ; y<height ; y++)
		for (x=0 ; x<width ; x++)
		{
			i = y * width + x;
			for (sum=0, k=-3 ; k<=3 ; k++)
				if (x+k >= 0 && x+k < width)
					sum += (4 - abs (k)) * open[2 * (i+k)];
			row[i] = (sum + 8) / 16;
		}
	for (y=0 ; y<height ; y++)
		for (x=0 ; x<width ; x++)
		{
			i = y * width + x;
			for (sum=0, k=-3 ; k<=3 ; k++)
				if (y+k >= 0 && y+k < height)
					sum += (4 - abs (k)) * row[i + k*width];
			open[2*i] = (sum + 8) / 16;
		}
	free (row);
}

/*
===============
MakeOpenWater

The water's level faces, open to the air, drawn from above into a map of
where they are, for the caustics: what's under a ledge or a walkway lying
on the water, or a ceiling, takes no light gathered there.  Each texel
whose middle is in one is open; filtered, the edges soften.
===============
*/
static void MakeOpenWater (void)
{
	model_t		*m = cl.worldmodel;
	msurface_t	*s;
	glpoly_t	*poly;
	byte		*open;
	float		*v, *w, texel, area, side, x, y;
	int			i, j, k, size[2], lo[2], hi[2], tx, ty, numopen = 0;
	qboolean	in;

	if (opentex)
		glDeleteTextures (1, &opentex);
	opentex = 0;
	memset (openplace, 0, sizeof(openplace));
	if (!m)
		return;

	texel = OPEN_TEXEL;
	while ((m->maxs[0] - m->mins[0]) / texel + 3 > OPEN_MOST || (m->maxs[1] - m->mins[1]) / texel + 3 > OPEN_MOST)
		texel *= 2;
	for (j=0 ; j<2 ; j++)
		size[j] = (int)ceilf ((m->maxs[j] - m->mins[j]) / texel) + 3;		// a texel of nothing all round
	open = calloc (size[0] * size[1], 2);
	if (!open)
		return;
	openplace[0] = m->mins[0] - texel;
	openplace[1] = m->mins[1] - texel;
	openplace[2] = 1.0f / (size[0] * texel);
	openplace[3] = 1.0f / (size[1] * texel);

	for (i=0, s=m->surfaces ; i<m->nummodelsurfaces ; i++, s++)
	{
		if (!(s->flags & SURF_DRAWTURB) || fabs (s->plane->normal[2]) < 0.99
		|| LiquidTexture (s->texinfo->texture)->kind != LIQUID_WATER)
			continue;
		for (poly=s->polys ; poly ; poly=poly->next)
		{
			if (poly->numverts < 3)
				continue;
			// which way round it goes, seen from above
			area = 0;
			for (k=0 ; k<poly->numverts ; k++)
			{
				v = poly->verts[k];
				w = poly->verts[(k + 1) % poly->numverts];
				area += v[0] * w[1] - w[0] * v[1];
			}
			if (fabs (area) < 1e-3f)
				continue;
			lo[0] = lo[1] = 1 << 30;
			hi[0] = hi[1] = -(1 << 30);
			for (k=0 ; k<poly->numverts ; k++)
				for (j=0 ; j<2 ; j++)
				{
					x = (poly->verts[k][j] - openplace[j]) / texel;
					if (lo[j] > (int)floorf (x))
						lo[j] = (int)floorf (x);
					if (hi[j] < (int)ceilf (x))
						hi[j] = (int)ceilf (x);
				}
			for (j=0 ; j<2 ; j++)
			{
				if (lo[j] < 0)
					lo[j] = 0;
				if (hi[j] > size[j] - 1)
					hi[j] = size[j] - 1;
			}
			for (ty=lo[1] ; ty<=hi[1] ; ty++)
				for (tx=lo[0] ; tx<=hi[0] ; tx++)
				{
					x = openplace[0] + (tx + 0.5f) * texel;
					y = openplace[1] + (ty + 0.5f) * texel;
					in = true;
					for (k=0 ; k<poly->numverts && in ; k++)
					{
						v = poly->verts[k];
						w = poly->verts[(k + 1) % poly->numverts];
						side = (w[0] - v[0]) * (y - v[1]) - (w[1] - v[1]) * (x - v[0]);
						in = area > 0 ? side >= 0 : side <= 0;
					}
					if (in && !open[2 * (ty * size[0] + tx)])
					{
						open[2 * (ty * size[0] + tx)] = 255;
						numopen++;
					}
				}
		}
	}

	if (numopen)
	{
		// Red retains the opening for slanted rays. Green fades inward
		// over three cells so light dies away before a covered floor
		// face drops out of the draw list. Work across BSP seams.
		for (ty=0 ; ty<size[1] ; ty++)
			for (tx=0 ; tx<size[0] ; tx++)
			{
				int index = 2 * (ty * size[0] + tx);
				float d2 = 16, t;

				if (!open[index])
					continue;
				for (j=-3 ; j<=3 ; j++)
					for (k=-3 ; k<=3 ; k++)
						if (tx+k < 0 || tx+k >= size[0] || ty+j < 0 || ty+j >= size[1]
						|| !open[index + 2 * (j * size[0] + k)])
							d2 = fminf (d2, j*j + k*k);
				t = (sqrtf (d2) - 1) / 3;
				open[index+1] = (byte)(255 * t*t * (3 - 2*t) + 0.5f);
			}
		SoftenOpening (open, size[0], size[1]);
		opentex = texture_extension_number++;
		glBindTexture (GL_TEXTURE_2D, opentex);
		glPixelStorei (GL_UNPACK_ALIGNMENT, 1);
		glTexImage2D (GL_TEXTURE_2D, 0, GL_RG8, size[0], size[1], 0, GL_RG, GL_UNSIGNED_BYTE, open);
		glPixelStorei (GL_UNPACK_ALIGNMENT, 4);
		glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
		glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
		glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
		glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
		glBindTexture (GL_TEXTURE_2D, 0);
		currenttexture = -1;		// bound here behind GL_Bind's back
	}
	else
		memset (openplace, 0, sizeof(openplace));
	free (open);
	Con_DPrintf ("Open water: %i texels of %.0f units, of %i x %i\n", numopen, texel, size[0], size[1]);
}

// Fully roofed water still scatters light in a cutaway. Choose a nearby
// surface for its colour and height, never for caustics.
static const waterlevel_t *NearbyWater (vec3_t p, const waterlevel_t *levels, int count)
{
	const waterlevel_t *best = NULL;
	float nearest = 1e30f;
	int i;

	for (i=0 ; i<count ; i++)
	{
		const waterlevel_t *l = &levels[i];
		float x, y, z = l->top - p[2], dist;

		if (z <= 0)
			continue;
		x = fmaxf (0, fmaxf (l->mins[0] - p[0], p[0] - l->maxs[0]));
		y = fmaxf (0, fmaxf (l->mins[1] - p[1], p[1] - l->maxs[1]));
		dist = x*x + y*y + z*z;
		if (dist < nearest)
		{
			nearest = dist;
			best = l;
		}
	}
	return best;
}

static waterlevel_t *waterlevels;
static int numwaterlevels;

// Test the middle and feet so a partly submerged model can cross the line.
qboolean R_CutawayModel (vec3_t mins, vec3_t maxs, float *murk, const float **box, float *top)
{
	const waterlevel_t *level;
	vec3_t p;
	int body;

	if (!numwaterlevels || !ENHANCED (r_liquids) || !r_viewleaf || r_viewcontents != CONTENTS_SOLID)
		return false;
	VectorAdd (mins, maxs, p);
	VectorScale (p, 0.5f, p);
	if (PointContents (p) != CONTENTS_WATER)
	{
		p[2] = mins[2] + 1;
		if (PointContents (p) != CONTENTS_WATER)
			return false;
	}
	level = NearbyWater (p, waterlevels, numwaterlevels);
	if (!level || !surfbody || level->face >= numsurfbody || !poolbounds)
		return false;
	body = surfbody[level->face];
	if (body < 0)
		return false;
	CutawayMurk (level->face, murk);
	*box = poolbounds[body];
	*top = level->top;
	return true;
}

static void FindUnderwater (void)
{
	model_t			*m;
	msurface_t		*s;
	glpoly_t		*poly;
	const waterlevel_t *over;
	float			*v, *normal, sign, mins[3], maxs[3];
	vec3_t			c, p, q;
	int				i, j, n, corners, covered;

	free (waterlevels);
	waterlevels = NULL;
	numwaterlevels = 0;
	free (underfaces);
	underfaces = NULL;
	numopenfaces = numunderfaces = 0;
	m = cl.worldmodel;
	if (!m)
		return;
	n = m->nummodelsurfaces;
	covered = n;
	underfaces = malloc (n * sizeof(*underfaces) + 1);
	waterlevels = malloc (n * sizeof(*waterlevels) + 1);
	if (!underfaces || !waterlevels)
		Sys_Error ("FindUnderwater: out of memory");

	// the water's level faces
	for (i=0, s=m->surfaces ; i<n ; i++, s++)
	{
		if (!(s->flags & SURF_DRAWTURB) || fabs (s->plane->normal[2]) < 0.99
		|| LiquidTexture (s->texinfo->texture)->kind != LIQUID_WATER)
			continue;
		SurfaceBounds (s, mins, maxs);
		waterlevels[numwaterlevels++] = (waterlevel_t){{mins[0], mins[1]}, {maxs[0], maxs[1]}, mins[2], i};
	}

	for (i=0, s=m->surfaces ; i<n ; i++, s++)
	{
		s->pooltop = NO_WATERLINE;
		if (!(s->flags & SURF_UNDERWATER) || (s->flags & (SURF_DRAWTURB | SURF_DRAWSKY)) || !numwaterlevels)
			continue;

		// its middle, a unit out in front of it
		VectorCopy (vec3_origin, c);
		corners = 0;
		for (poly=s->polys ; poly ; poly=poly->next)
			for (j=0, v=poly->verts[0] ; j<poly->numverts ; j++, v+=VERTEXSIZE, corners++)
				VectorAdd (c, v, c);
		if (!corners)
			continue;
		VectorScale (c, 1.0 / corners, c);
		normal = s->plane->normal;
		sign = (s->flags & SURF_PLANEBACK) ? -1 : 1;
		VectorMA (c, sign, normal, p);
		if (PointContents (p) != CONTENTS_WATER)
			continue;

		// straight up from its middle, or from near each corner, a unit
		// out in front of it, to where the water ends, open to the air
		over = OpenOver (p, waterlevels, numwaterlevels);
		for (poly=s->polys ; poly && !over ; poly=poly->next)
			for (j=0, v=poly->verts[0] ; j<poly->numverts && !over ; j++, v+=VERTEXSIZE)
			{
				VectorSubtract (v, c, q);
				VectorMA (c, 0.85f, q, q);
				VectorMA (q, sign, normal, q);
				over = OpenOver (q, waterlevels, numwaterlevels);
			}
		// Store covered faces at the far end until the open set is complete.
		if (!over)
		{
			over = NearbyWater (p, waterlevels, numwaterlevels);
			if (over)
				underfaces[--covered] = (underwaterface_t){i, over->face, over->top};
		}
		else
		{
			int body = surfbody && over->face < numsurfbody ? surfbody[over->face] : -1;

			underfaces[numopenfaces++] = (underwaterface_t){i, over->face, over->top};
			if (body >= 0 && poolbounds)
			{
				SurfaceBounds (s, mins, maxs);
				poolbounds[body][2] = fminf (poolbounds[body][2], mins[2]);
			}
		}
		if (over)
			s->pooltop = over->top;
	}
	memmove (underfaces + numopenfaces, underfaces + covered, (n - covered) * sizeof(*underfaces));
	numunderfaces = numopenfaces + (n - covered);
	// Keep only the water levels for model queries, not a slot per world face.
	waterlevel_t *levels = realloc (waterlevels, numwaterlevels * sizeof(*waterlevels) + 1);
	if (levels)
		waterlevels = levels;
	MakeOpenWater ();
	Con_DPrintf ("%i surfaces under open water\n", numopenfaces);
}

/*
===============
FindBodies

The world's liquid surfaces gathered into bodies: level ones of a kind,
at one height, that touch (a corner of one on an edge of the other); and
the underside of liquid hanging over air, with the top over it.  Each
body's shape is its area's spread about its middle: the long way is the
way it spreads most, and a rectangle spread as much has the sides
sqrt(12) times the spreads
===============
*/
#define	MAX_BODY_EDGES	64

static int BodyRoot (int *up, int i)
{
	while (up[i] != i)
		i = up[i] = up[up[i]];
	return i;
}

static int FaceCorners (model_t *m, msurface_t *s, float *xy)
{
	int		i, e, n;
	float	*v;

	n = s->numedges < MAX_BODY_EDGES ? s->numedges : MAX_BODY_EDGES;
	for (i=0 ; i<n ; i++)
	{
		e = m->surfedges[s->firstedge + i];
		v = m->vertexes[e >= 0 ? m->edges[e].v[0] : m->edges[-e].v[1]].position;
		xy[i*2] = v[0];
		xy[i*2+1] = v[1];
	}
	return n;
}

static qboolean CornerOnEdge (float *xy, int n, float x, float y)
{
	int		i;
	float	*a, *b, dx, dy, t, ex, ey;

	for (i=0 ; i<n ; i++)
	{
		a = xy + i*2;
		b = xy + ((i + 1) % n)*2;
		dx = b[0] - a[0];
		dy = b[1] - a[1];
		t = dx*dx + dy*dy;
		t = t > 0 ? ((x - a[0])*dx + (y - a[1])*dy) / t : 0;
		t = t < 0 ? 0 : t > 1 ? 1 : t;
		ex = a[0] + dx*t - x;
		ey = a[1] + dy*t - y;
		if (ex*ex + ey*ey < 0.25)
			return true;
	}
	return false;
}

// whether a level liquid face at height z, its middle at mid, is the
// underside of liquid hanging over air: liquid just over it, air just
// under it
static qboolean Underside (float *mid, float z)
{
	vec3_t	p;
	int		c;

	p[0] = mid[0];
	p[1] = mid[1];
	p[2] = z + 2;
	c = PointContents (p);
	if (c > CONTENTS_WATER || c < CONTENTS_LAVA)
		return false;
	p[2] = z - 2;
	return PointContents (p) == CONTENTS_EMPTY;
}

// going straight up from p, in a liquid, the height where it ends; false
// where that's under a ceiling rather than open to the air
static qboolean OpenTop (vec3_t p, float *top)
{
	vec3_t	q;
	float	lo, hi, mid;
	int		c, k;

	VectorCopy (p, q);
	c = PointContents (q);
	lo = q[2];
	for (hi=lo+8 ; hi<lo+4096 ; hi+=8)
	{
		q[2] = hi;
		if (PointContents (q) != c)
			break;
		lo = hi;
	}
	for (k=0 ; k<8 ; k++)
	{
		q[2] = mid = (lo + hi) / 2;
		if (PointContents (q) == c)
			lo = mid;
		else
			hi = mid;
	}
	*top = hi;
	q[2] = hi + 0.5;
	return PointContents (q) == CONTENTS_EMPTY;
}

// The ambient light from above a pool, shared by the lava and its banks.
// Trace once on loading the map, so a deck out of sight still shades the
// pool. Keep the height of the underside so it can't shade its own top.
#define COVER_HEIGHT 384
#define COVER_BANK 96
static GLuint covertex;
static vec3_t coverfrom, coverto, coverper;

GLuint R_LavaCover (vec3_t from, vec3_t per)
{
	extern cvar_t r_dynshadows;

	if (!coverper[0] || !ENHANCED (r_dynshadows) || !ENHANCED (r_liquids) ||
		r_fullbright.value || (!E_Active () && !R_ForeignLit ()) || R_CullBox (coverfrom, coverto))
		return 0;
	VectorCopy (coverfrom, from);
	VectorCopy (coverper, per);
	return covertex;
}

// A bank may begin a little above the liquid. Start above it in that
// case, but never trace down through a roof from an unrelated floor.
static float CoverHeight (float x, float y, float level)
{
	vec3_t	start = {x, y, level + 2}, end = {x, y, level + COVER_HEIGHT};
	trace_t	tr;
	msurface_t *face;

	for ( ; start[2] < level + COVER_BANK ; start[2] += 32)
	{
		memset (&tr, 0, sizeof(tr));
		tr.fraction = 1;
		tr.allsolid = true;
		CL_TraceWorld (start, end, &tr);
		if (tr.startsolid || tr.allsolid)
			continue;
		if (tr.fraction == 1 || tr.plane.normal[2] > -0.5f)
			return 0;
		if (cl.worldmodel->quake3 ? CL_WallKind (start, end) == WALL_SKY :
			((face = R_FaceOnLine (start, end)) && (face->flags & SURF_DRAWSKY)))
			return 0;
		return tr.endpos[2] - level;
	}
	return 0;
}

// Fade across the banks of individual faces, leaving gaps between
// separate arms of a winding pool. Keep the local level even where two
// pools at slightly different heights share a layer.
static void CoverBank (const float *box, const int *size, const float *step, byte *bank, float *levels)
{
	int		k, x, y, lo[2], hi[2], i, value;
	float	px, py, dx, dy;

	for (k=0 ; k<2 ; k++)
	{
		lo[k] = fmaxf (1, (box[k] - COVER_BANK - coverfrom[k]) / step[k]);
		hi[k] = (int)((box[k+2] + COVER_BANK - coverfrom[k]) / step[k]);
	}
	for (y=lo[1] ; y<=hi[1] && y<size[1]-1 ; y++)
		for (x=lo[0] ; x<=hi[0] && x<size[0]-1 ; x++)
		{
			px = coverfrom[0] + (x + 0.5f)*step[0];
			py = coverfrom[1] + (y + 0.5f)*step[1];
			dx = fmaxf (0, fmaxf (box[0] - px, px - box[2]));
			dy = fmaxf (0, fmaxf (box[1] - py, py - box[3]));
			value = 255 * fminf (1, 2 * (1 - sqrtf (dx*dx + dy*dy) / COVER_BANK));
			i = y*size[0] + x;
			if (value > bank[i])
			{
				bank[i] = value;
				levels[i] = box[4];
			}
		}
}

// Soften edges across two cells without blurring vertically through the deck.
static void SoftenCover (byte *field, byte *scratch, const int *size)
{
	int k, x, y, z, i, d, stride = size[0]*size[1];

	for (z=1 ; z<size[2]-1 ; z++)
		for (k=0 ; k<2 ; k++)
		{
			d = k ? size[0] : 1;
			memcpy (scratch, field + z*stride, stride);
			for (y=1 ; y<size[1]-1 ; y++)
				for (x=1 ; x<size[0]-1 ; x++)
				{
					i = y*size[0] + x;
					field[z*stride+i] = (scratch[i-d] + 2*scratch[i] + scratch[i+d] + 2) / 4;
				}
		}
}

static void LavaCover (int count, const float *boxes, const int *kind, const byte *hang)
{
	PFNGLTEXIMAGE3DPROC upload;
	vec3_t	mins = {1e6, 1e6, 1e6}, maxs = {-1e6, -1e6, -1e6}, step = {8, 8, 16};
	const float	*box;
	float	*levels, level, px, py, height, z, shade;
	int		i, k, j, size[3], stride, value;
	byte	*field, *bank;
	qboolean any = false;

	for (i=0, box=boxes ; i<count ; i++, box+=5)
		if (kind[i] == LIQUID_LAVA && !hang[i])
		{
			for (k=0 ; k<2 ; k++)
			{
				mins[k] = fminf (mins[k], box[k]);
				maxs[k] = fmaxf (maxs[k], box[k+2]);
			}
			mins[2] = fminf (mins[2], box[4]);
			maxs[2] = fmaxf (maxs[2], box[4]);
		}
	if (maxs[0] <= mins[0])
		return;
	upload = SDL_GL_GetProcAddress ("glTexImage3D");
	if (!upload)
		return;
	// A bounded volume even for very large maps. A clear border keeps
	// the clamped texture from casting shade past its bounds.
	for (k=0 ; k<3 ; k++)
	{
		float pad = k == 2 ? 32 : COVER_BANK;
		float span = maxs[k] - mins[k] + pad + (k == 2 ? COVER_HEIGHT : pad);
		int limit = k == 2 ? 64 : 256;
		step[k] = fmaxf (step[k], span / (limit - 4));
		size[k] = ((int)ceilf (span / step[k]) + 6) & ~3;	// border and GL row alignment
		coverfrom[k] = mins[k] - pad - step[k];
		coverto[k] = coverfrom[k] + size[k]*step[k];
	}
	stride = size[0]*size[1];
	field = calloc (stride, size[2]);
	bank = malloc (stride);
	levels = malloc (stride * sizeof(float));
	if (!field || !bank || !levels)
		Sys_Error ("LavaCover: out of memory");
	for (k=1 ; k<size[2]-1 ; k++)
	{
		memset (bank, 0, stride);
		for (i=0, box=boxes ; i<count ; i++, box+=5)
			if (kind[i] == LIQUID_LAVA && !hang[i] && (int)((box[4] - coverfrom[2]) / step[2]) == k)
				CoverBank (box, size, step, bank, levels);

		// Trace once per occupied cell, stopping the shade at the underside.
		for (i=0 ; i<stride ; i++)
		{
			if (!bank[i])
				continue;
			level = levels[i];
			px = coverfrom[0] + (i % size[0] + 0.5f)*step[0];
			py = coverfrom[1] + (i / size[0] + 0.5f)*step[1];
			height = CoverHeight (px, py, level);
			if (height <= 0)
				continue;
			shade = bank[i] * fminf (1, (COVER_HEIGHT - height) / (COVER_HEIGHT / 2));
			for (j=k > 1 ? k-1 : 1 ; j<size[2]-1 ; j++)
			{
				z = coverfrom[2] + (j + 0.5f)*step[2] - level;
				if (z >= height)
					break;
				value = (int)(shade * fminf (1, (height - z) / step[2]) + 0.5f);
				if (value > field[j*stride+i])
				{
					field[j*stride+i] = value;
					any = true;
				}
			}
		}
	}
	free (levels);
	if (any)
	{
		SoftenCover (field, bank, size);
		for (k=0 ; k<3 ; k++)
			coverper[k] = 1 / (size[k] * step[k]);
		if (!covertex)
			covertex = texture_extension_number++;
		glBindTexture (GL_TEXTURE_3D, covertex);
		upload (GL_TEXTURE_3D, 0, GL_R8, size[0], size[1], size[2], 0, GL_RED, GL_UNSIGNED_BYTE, field);
		glTexParameteri (GL_TEXTURE_3D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
		glTexParameteri (GL_TEXTURE_3D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
		glTexParameteri (GL_TEXTURE_3D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
		glTexParameteri (GL_TEXTURE_3D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
		glTexParameteri (GL_TEXTURE_3D, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
		glBindTexture (GL_TEXTURE_3D, 0);
	}
	free (bank);
	free (field);
}

static void FindBodies (void)
{
	model_t		*m;
	msurface_t	*s;
	float		*box, *xy, *sum, *b, *b2, *mid, ax, ay, a, x[3], y[3], cxx, cyy, cxy, mx, my, half, root, l1, l2, z;
	int			*up, *corners, *list, *kind, *bodykinds, n, count, i, j, k, ri, rj, numbodies, up_or_down;
	byte		*hang, *top;
	vec3_t		p;

	VectorCopy (vec3_origin, coverper);
	free (bodies);
	free (surfbody);
	free (surfhang);
	free (bodyspan);
	free (poolbounds);
	bodies = NULL;
	surfbody = NULL;
	surfhang = NULL;
	bodyspan = NULL;
	poolbounds = NULL;
	numsurfbody = 0;
	m = cl.worldmodel;
	if (!m)
		return;
	n = m->nummodelsurfaces;
	surfbody = malloc (n * sizeof(int) + 1);
	surfhang = calloc (n + 1, 1);
	list = malloc (n * sizeof(int) + 1);
	if (!surfbody || !surfhang || !list)
		Sys_Error ("FindBodies: out of memory");
	numsurfbody = n;
	for (i=0, count=0, s=m->surfaces ; i<n ; i++, s++)
	{
		surfbody[i] = -1;
		if ((s->flags & SURF_DRAWTURB) && fabs (s->plane->normal[2]) > 0.99)
			list[count++] = i;
	}

	box = malloc (count * 5 * sizeof(float) + 1);			// mins, maxs, height
	xy = malloc (count * MAX_BODY_EDGES * 2 * sizeof(float) + 1);
	mid = malloc (count * 2 * sizeof(float) + 1);
	corners = malloc (count * sizeof(int) + 1);
	kind = malloc (count * sizeof(int) + 1);
	up = malloc (count * sizeof(int) + 1);
	sum = malloc (count * 8 * sizeof(float) + 1);			// area, its first and second moments; up and down
	hang = malloc (count + 1);
	top = calloc (count + 1, 1);
	if (!box || !xy || !mid || !corners || !kind || !up || !sum || !hang || !top)
		Sys_Error ("FindBodies: out of memory");
	for (i=0 ; i<count ; i++)
	{
		s = m->surfaces + list[i];
		corners[i] = FaceCorners (m, s, xy + i*MAX_BODY_EDGES*2);
		box[i*5] = box[i*5+1] = 999999;
		box[i*5+2] = box[i*5+3] = -999999;
		mid[i*2] = mid[i*2+1] = 0;
		for (j=0 ; j<corners[i] ; j++)
			for (k=0 ; k<2 ; k++)
			{
				box[i*5+k] = fminf (box[i*5+k], xy[(i*MAX_BODY_EDGES + j)*2 + k]);
				box[i*5+2+k] = fmaxf (box[i*5+2+k], xy[(i*MAX_BODY_EDGES + j)*2 + k]);
				mid[i*2+k] += xy[(i*MAX_BODY_EDGES + j)*2 + k] / corners[i];
			}
		box[i*5+4] = s->plane->dist * s->plane->normal[2];
		kind[i] = LiquidTexture (s->texinfo->texture)->kind;
		hang[i] = kind[i] != LIQUID_TELEPORT && Underside (mid + i*2, box[i*5+4]);
		up[i] = i;
	}
	LavaCover (count, box, kind, hang);

	for (i=0 ; i<count ; i++)
		for (j=i+1 ; j<count ; j++)
		{
			if (kind[i] != kind[j] || fabs (box[i*5+4] - box[j*5+4]) > 1)
				continue;
			if (box[i*5] > box[j*5+2] + 1 || box[j*5] > box[i*5+2] + 1
			|| box[i*5+1] > box[j*5+3] + 1 || box[j*5+1] > box[i*5+3] + 1)
				continue;
			ri = BodyRoot (up, i);
			rj = BodyRoot (up, j);
			if (ri == rj)
				continue;
			for (k=0 ; k<corners[i] ; k++)
				if (CornerOnEdge (xy + j*MAX_BODY_EDGES*2, corners[j], xy[(i*MAX_BODY_EDGES + k)*2], xy[(i*MAX_BODY_EDGES + k)*2 + 1]))
					break;
			if (k == corners[i])
				for (k=0 ; k<corners[j] ; k++)
					if (CornerOnEdge (xy + i*MAX_BODY_EDGES*2, corners[i], xy[(j*MAX_BODY_EDGES + k)*2], xy[(j*MAX_BODY_EDGES + k)*2 + 1]))
						break;
			if (k < corners[i] || k < corners[j])
				up[rj] = ri;
		}

	// the underside of liquid hanging over air is of the body over it, the
	// same liquid up to where it's open to the air: its waves are the
	// top's, and the top's are its own
	for (i=0 ; i<count ; i++)
	{
		if (!hang[i])
			continue;
		p[0] = mid[i*2];
		p[1] = mid[i*2+1];
		p[2] = box[i*5+4] + 2;
		if (!OpenTop (p, &z))
			continue;		// under a ceiling there
		for (j=0 ; j<count ; j++)
			if (!hang[j] && kind[j] == kind[i] && fabs (box[j*5+4] - z) < 2
				&& p[0] > box[j*5] - 1 && p[0] < box[j*5+2] + 1 && p[1] > box[j*5+1] - 1 && p[1] < box[j*5+3] + 1)
				break;
		if (j == count)
			continue;
		ri = BodyRoot (up, i);
		rj = BodyRoot (up, j);
		if (ri != rj)
			up[ri] = rj;
	}
	for (i=0 ; i<count ; i++)
		if (!hang[i])
			top[BodyRoot (up, i)] = 1;

	// each face's area and its moments, about the first corner of its
	// body's root to keep them small, by the triangles of a fan; and how
	// much faces up and how much down, as a liquid's surface is a face
	// from each side.  A body's shape is its top's, where it has one.
	memset (sum, 0, count * 8 * sizeof(float));
	for (i=0 ; i<count ; i++)
	{
		ri = BodyRoot (up, i);
		if (hang[i] && top[ri])
			continue;
		ax = xy[ri*MAX_BODY_EDGES*2];
		ay = xy[ri*MAX_BODY_EDGES*2 + 1];
		b = sum + ri*8;
		s = m->surfaces + list[i];
		up_or_down = ((s->flags & SURF_PLANEBACK) ? -s->plane->normal[2] : s->plane->normal[2]) > 0 ? 6 : 7;
		for (j=1 ; j+1<corners[i] ; j++)
		{
			x[0] = xy[i*MAX_BODY_EDGES*2] - ax;		y[0] = xy[i*MAX_BODY_EDGES*2 + 1] - ay;
			x[1] = xy[(i*MAX_BODY_EDGES + j)*2] - ax;	y[1] = xy[(i*MAX_BODY_EDGES + j)*2 + 1] - ay;
			x[2] = xy[(i*MAX_BODY_EDGES + j+1)*2] - ax;	y[2] = xy[(i*MAX_BODY_EDGES + j+1)*2 + 1] - ay;
			a = fabs ((x[1] - x[0])*(y[2] - y[0]) - (x[2] - x[0])*(y[1] - y[0])) * 0.5;
			b[0] += a;
			b[up_or_down] += a;
			b[1] += a * (x[0] + x[1] + x[2]) / 3;
			b[2] += a * (y[0] + y[1] + y[2]) / 3;
			b[3] += a / 6 * (x[0]*x[0] + x[1]*x[1] + x[2]*x[2] + x[0]*x[1] + x[1]*x[2] + x[2]*x[0]);
			b[4] += a / 6 * (y[0]*y[0] + y[1]*y[1] + y[2]*y[2] + y[0]*y[1] + y[1]*y[2] + y[2]*y[0]);
			b[5] += a / 12 * (2*x[0]*y[0] + 2*x[1]*y[1] + 2*x[2]*y[2] + x[0]*y[1] + x[1]*y[0] + x[1]*y[2] + x[2]*y[1] + x[2]*y[0] + x[0]*y[2]);
		}
	}

	// the bodies' shapes, each numbered at its root (kind, done with,
	// keeps each face's root)
	for (i=0 ; i<count ; i++)
		kind[i] = BodyRoot (up, i);
	bodies = malloc (count * BODY_SIZE * sizeof(float) + 1);
	bodykinds = malloc (count * sizeof(int) + 1);
	if (!bodies || !bodykinds)
		Sys_Error ("FindBodies: out of memory");
	numbodies = 0;
	for (i=0 ; i<count ; i++)
	{
		if (kind[i] != i)
			continue;
		b = sum + i*8;
		b[0] = fmaxf (b[0], 1);
		mx = b[1] / b[0];
		my = b[2] / b[0];
		cxx = b[3] / b[0] - mx*mx;
		cyy = b[4] / b[0] - my*my;
		cxy = b[5] / b[0] - mx*my;
		half = (cxx + cyy) / 2;
		root = sqrt ((cxx - cyy)*(cxx - cyy) / 4 + cxy*cxy);
		l1 = fmaxf (half + root, 0);
		l2 = fmaxf (half - root, 0);
		a = atan2 (2*cxy, cxx - cyy) / 2;
		b2 = bodies + numbodies*BODY_SIZE;
		b2[0] = cos (a);
		b2[1] = sin (a);
		b2[2] = fmaxf (sqrt (12*l1), 1);
		// no wider than its area over its length, which a winding or
		// bent channel's spread is
		b2[3] = fmaxf (fminf (sqrt (12*l2), fmaxf (b[6], b[7]) / b2[2]), 1);
		bodykinds[numbodies] = LiquidTexture (m->surfaces[list[i]].texinfo->texture)->kind;
		b2[4] = kinds[bodykinds[numbodies]].motion[2];
		if (bodykinds[numbodies] == LIQUID_TELEPORT)
			bodykinds[numbodies] = -1;		// not moved (gl_liquidsim.c)
		up[i] = numbodies++;		// its number, from here on
	}
	// and where each hangs over air, from its lowest underside to its top
	bodyspan = malloc (numbodies * 2 * sizeof(float) + 1);
	poolbounds = malloc (numbodies * sizeof(*poolbounds) + 1);
	if (!bodyspan || !poolbounds)
		Sys_Error ("FindBodies: out of memory");
	for (i=0 ; i<numbodies ; i++)
	{
		bodyspan[i*2] = 1e6;
		bodyspan[i*2+1] = -1e6;
		for (k=0 ; k<3 ; k++)
		{
			poolbounds[i][k] = 1e6;
			poolbounds[i][k+3] = -1e6;
		}
	}
	for (i=0 ; i<count ; i++)
	{
		j = up[kind[i]];
		surfbody[list[i]] = j;
		surfhang[list[i]] = hang[i];
		for (k=0 ; k<2 ; k++)
		{
			poolbounds[j][k] = fminf (poolbounds[j][k], box[i*5+k]);
			poolbounds[j][k+3] = fmaxf (poolbounds[j][k+3], box[i*5+k+2]);
		}
		poolbounds[j][2] = fminf (poolbounds[j][2], box[i*5+4]);
		poolbounds[j][5] = fmaxf (poolbounds[j][5], box[i*5+4]);
		if (hang[i])
			bodyspan[j*2] = fminf (bodyspan[j*2], box[i*5+4]);
		else
			bodyspan[j*2+1] = fmaxf (bodyspan[j*2+1], box[i*5+4]);
	}
	for (i=0 ; i<numbodies ; i++)
		if (bodyspan[i*2+1] < -1e5)
			bodyspan[i*2+1] = 1e6;		// no top: up to whatever's over it
	Con_DPrintf ("%i bodies of liquid\n", numbodies);
	if (developer.value)
		for (i=0 ; i<numbodies ; i++)
		{
			Con_DPrintf ("  %4.0f by %4.0f, the long way (%.2f %.2f)\n", bodies[i*BODY_SIZE+2], bodies[i*BODY_SIZE+3], bodies[i*BODY_SIZE], bodies[i*BODY_SIZE+1]);
			if (bodyspan[i*2] < 1e6)
				Con_DPrintf ("    hanging over air, from %.0f up to %.0f\n", bodyspan[i*2] + 0.0f, bodyspan[i*2+1] + 0.0f);	// + 0: no -0
		}

	R_LiquidSimNewMap (numbodies, surfbody, numsurfbody, bodykinds, surfhang);

	free (box);
	free (xy);
	free (mid);
	free (hang);
	free (top);
	free (corners);
	free (kind);
	free (up);
	free (sum);
	free (list);
	free (bodykinds);
}

/*
===============
R_AddLiquidEntitySurface

A liquid surface on a brush entity (a door or wall of water, a
teleporter), as the entities are drawn: set aside to be drawn with the
world's, once the scene behind it has been, so it's seen through as
theirs are.  Where its entity puts it is had from how it's being drawn
(the world's matrix taken back off), so it goes where the entity is
drawn, however that's worked out; and the box of all its entity's liquid
surfaces, which the liquid fills
===============
*/
void R_AddLiquidEntitySurface (msurface_t *s)
{
	entityliquid_t	*el;
	model_t			*m;
	msurface_t		*ms;
	glpoly_t		*p;
	float			mv[16], *w, *v, mins[3], maxs[3], c[3], x;
	int				i, j, k;

	if (numentityliquids == MAX_ENTITY_LIQUIDS)
		return;
	el = &entityliquids[numentityliquids];
	el->s = s;
	if (numentityliquids && el[-1].entity == currententity)
	{	// another of the same entity's
		el->entity = currententity;
		memcpy (el->place, el[-1].place, sizeof(el->place));
		memcpy (el->box, el[-1].box, sizeof(el->box));
		numentityliquids++;
		return;
	}
	el->entity = currententity;

	// the world's matrix is a turn and a move, so its turn's transpose
	// takes it back off
	glGetFloatv (GL_MODELVIEW_MATRIX, mv);
	w = r_world_matrix;
	for (i=0 ; i<3 ; i++)
	{
		for (j=0 ; j<3 ; j++)
			el->place[j*3+i] = w[i*4] * mv[j*4] + w[i*4+1] * mv[j*4+1] + w[i*4+2] * mv[j*4+2];
		el->place[9+i] = w[i*4] * (mv[12] - w[12]) + w[i*4+1] * (mv[13] - w[13]) + w[i*4+2] * (mv[14] - w[14]);
	}

	// the box of its liquid surfaces, in the model, then where it is
	m = currententity->model;
	for (i=0 ; i<3 ; i++)
	{
		mins[i] = 999999;
		maxs[i] = -999999;
	}
	for (k=0, ms=m->surfaces+m->firstmodelsurface ; k<m->nummodelsurfaces ; k++, ms++)
		if (ms->flags & SURF_DRAWTURB)
			for (p=ms->polys ; p ; p=p->next)
				for (i=0, v=p->verts[0] ; i<p->numverts ; i++, v+=VERTEXSIZE)
					for (j=0 ; j<3 ; j++)
					{
						mins[j] = fminf (mins[j], v[j]);
						maxs[j] = fmaxf (maxs[j], v[j]);
					}
	for (i=0 ; i<3 ; i++)
	{
		el->box[i] = 999999;
		el->box[3+i] = -999999;
	}
	for (k=0 ; k<8 ; k++)
	{
		for (j=0 ; j<3 ; j++)
			c[j] = k & (1 << j) ? maxs[j] : mins[j];
		for (i=0 ; i<3 ; i++)
		{
			x = el->place[9+i] + el->place[i] * c[0] + el->place[3+i] * c[1] + el->place[6+i] * c[2];
			el->box[i] = fminf (el->box[i], x);
			el->box[3+i] = fmaxf (el->box[3+i], x);
		}
	}
	numentityliquids++;
}

/*
===============
R_LiquidsNewMap
===============
*/
void R_LiquidsNewMap (qboolean wateronly)
{
	int		i;

	onlywater = wateronly;
	waterlightframe = lastwaterframe = -1;
	waterexit = -1;
	numliquidtextures = 0;
	numentityliquids = 0;
	free (surflight);
	free (surftint);
	surftint = NULL;
	surflightframe = -1;
	numsurflight = cl.worldmodel ? cl.worldmodel->numsurfaces : 0;
	surflight = malloc (numsurflight * sizeof(float) + 1);
	if (!surflight)
		Sys_Error ("R_LiquidsNewMap: out of memory");
	for (i=0 ; i<numsurflight ; i++)
		surflight[i] = -1;
	if (cl.worldmodel && cl.worldmodel->quake3 && !(surftint = calloc (numsurflight + 1, sizeof(*surftint))))
		Sys_Error ("R_LiquidsNewMap: out of memory");
	FindBodies ();		// first: each wall along a waterline takes its body
	R_LiquidFxNewMap ();
	FindWaterlines ();
	FindUnderwater ();
	FindQuake3Wet ();
}

/*
===============
R_LiquidsInit
===============
*/
cvar_t *const r_liquidsettings[] = {
	&r_liquids, &r_waterquality, &r_murk, &r_waterwarp, &r_caustics, &r_glints,
	&r_watertexture, &r_waterpixels, &r_waterwaves, &r_wetrim, &r_shorefoam, NULL
};

void R_LiquidsInit (void)
{
	int i;

	for (i=0 ; r_liquidsettings[i] ; i++)
		Cvar_RegisterVariable (r_liquidsettings[i]);
	R_LiquidSimInit ();
	R_LiquidFxInit ();
}
