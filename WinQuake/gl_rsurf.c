/*
Copyright (C) 1996-1997 Id Software, Inc.
Copyright (C) 2026 the upQuake developers
Modified by the upQuake developers on 2026-12-03, 2026-12-09, 2026-12-13, 2026-12-18, 2026-12-27, 2026-12-28, 2026-12-29.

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
// r_surf.c: surface-related refresh code

#include <SDL.h>
#include "quakedef.h"
#include <float.h>

int			skytexturenum;

#ifndef GL_RGBA4
#define	GL_RGBA4	0
#endif


int		lightmap_bytes;		// 1, 2, or 4

int		lightmap_textures;

#define	BLOCK_WIDTH		LIGHTMAP_SIZE
#define	BLOCK_HEIGHT	LIGHTMAP_SIZE

#define	MAX_LIGHTMAPS	LIGHTMAP_BLOCKS
int			active_lightmaps;

typedef struct glRect_s {
	unsigned char l,t,w,h;
} glRect_t;

glpoly_t	*lightmap_polys[MAX_LIGHTMAPS];
qboolean	lightmap_modified[MAX_LIGHTMAPS];
glRect_t	lightmap_rectchange[MAX_LIGHTMAPS];

int			allocated[MAX_LIGHTMAPS][BLOCK_WIDTH];
static int	allocatedlow[MAX_LIGHTMAPS];	// each block's lowest column, so a full one is passed at once

// the lightmap texture data needs to be kept in
// main memory so texsubimage can update properly
// RGBA half floats on the GPU: RGB enhanced light (gl_enhance.c), A Quake's light/2.
// Grown a block at a time as a map's surfaces take them (GrowLightmaps),
// with litmaps beside them: a BSP2 map can take a few hundred.
float		*lightmaps;
static int	lightmapsroom;		// blocks lightmaps and litmaps have room for

// When the map has a .lit, Quake's light/2 in colour beside them, texel
// for texel (RGB; surfaces without colour, such as ammo boxes', grey),
// for the world shader to read in place of the alpha above
qboolean	lit_on;
int			lit_textures;
byte		*litmaps;

// When every map light is drawn live (gl_shadow.c), their light in the
// bake beside the lightmaps, texel for texel, for the world shader to take
// out: a layer for each of a surface's styles, at full brightness, the
// shader scaling each by its style's brightness now.  So they're built
// once for the bake, not again as the styles change, when sending them
// with the lightmaps cost demo3 a sixth of its frame rate.
static int	direct_textures;
static int	direct_layers[MAX_LIGHTMAPS];	// each block's, 0 not built

// For gl_texsort 0
msurface_t  *skychain = NULL;
msurface_t  *waterchain = NULL;
static msurface_t	*glasschain;		// the world's in sight, furthest first

void R_RenderDynamicLightmaps (msurface_t *fa);
static qboolean R_ChainLightmap (msurface_t *fa);

// GLQuake swayed what's under water, its stand-in for the water bending
// what's seen through it; seen through still water (gl_liquid.c), which
// bends it where something stirs it, it stays put
static float UnderwaterWobble (void)
{
	return ENHANCED (r_liquids) ? 0 : 8;
}

// a vertex of a face under water, wobbled by that much; with none, its
// sines aren't worked out
static void WaterVertex (float *v, float wobble)
{
	vec3_t	nv;

	if (!wobble)
	{
		glVertex3fv (v);
		return;
	}
	nv[0] = v[0] + wobble*sin(v[1]*0.05+animtime)*sin(v[2]*0.05+animtime);
	nv[1] = v[1] + wobble*sin(v[0]*0.05+animtime)*sin(v[2]*0.05+animtime);
	nv[2] = v[2];
	glVertex3fv (nv);
}

/*
===============
R_UploadLightmap

The rows of lightmap block i changed since it was last sent, and its
colour beside it; the block is bound on the active unit
===============
*/
void R_UploadLightmap (int i)
{
	glRect_t	*theRect = &lightmap_rectchange[i];

	lightmap_modified[i] = false;
	glTexSubImage2D (GL_TEXTURE_2D, 0, 0, theRect->t, BLOCK_WIDTH, theRect->h, GL_RGBA, GL_FLOAT,
		lightmaps + (i*BLOCK_HEIGHT + theRect->t) * BLOCK_WIDTH*lightmap_bytes);
	if (lit_on)
	{
		GL_Bind (lit_textures + i);
		glTexSubImage2D (GL_TEXTURE_2D, 0, 0, theRect->t, BLOCK_WIDTH, theRect->h, GL_RGBA, GL_UNSIGNED_BYTE,
			litmaps + (i*BLOCK_HEIGHT + theRect->t) * BLOCK_WIDTH*4);
		GL_Bind (lightmap_textures + i);
	}
	theRect->l = BLOCK_WIDTH;
	theRect->t = BLOCK_HEIGHT;
	theRect->h = 0;
	theRect->w = 0;
}

static msurface_t	**worlddrawn;		// the world's surfaces in sight, as R_RecursiveWorldNode found them
static int			numworlddrawn, maxworlddrawn;
static msurface_t	**lightmap_updates;
static int			numlightmap_updates;
static qboolean		defer_lightmaps;
static qboolean		lightmapsfresh;		// drawing them: their lightmaps are freshened and sent already
static int			*wornfresh, maxwornfresh;	// by world surface: the frame its lightmap was freshened with the world's (FreshenWornPartners)
static void R_FinishLightmapUpdates (void);

/*
===============
R_UploadLightmaps

Every lightmap block changed, sent at once before anything is drawn from
it: sent between the draws that use it, as each surface found its own
changed, the driver has to keep a copy of the block for the draws before,
or wait for them, block by block (on demo3 it was half the world pass)
===============
*/
static void R_UploadLightmaps (void)
{
	int		i;

	for (i=0 ; i<MAX_LIGHTMAPS ; i++)
		if (lightmap_modified[i])
		{
			GL_EnableMultitexture ();	// on the lightmaps' unit, as they're drawn
			GL_Bind (lightmap_textures + i);
			R_UploadLightmap (i);
		}
}

/*
===============
R_BuildDirectMaps

The live lights' light in every world surface's bake, built and sent at
once, when they start to be drawn live or are chosen again (gl_shadow.c):
block by block, a layer for each style of the surfaces in it
===============
*/
void R_BuildDirectMaps (void)
{
	static PFNGLTEXIMAGE3DPROC	qglTexImage3D;
	model_t		*m = cl.worldmodel;
	msurface_t	*surf;
	int			b, i, j, n, layers, *reach;
	byte		*layer;
	float		*buf, *base;

	if (!qglTexImage3D)
		qglTexImage3D = SDL_GL_GetProcAddress ("glTexImage3D");
	if (!m || !direct_textures || !qglTexImage3D)
		return;
	buf = malloc (LIVE_STYLES * BLOCK_WIDTH*BLOCK_HEIGHT*4 * sizeof(float));
	if (!buf)
		return;
	for (b=0 ; b<MAX_LIGHTMAPS && allocated[b][0] ; b++)
	{
		memset (buf, 0, LIVE_STYLES * BLOCK_WIDTH*BLOCK_HEIGHT*4 * sizeof(float));
		layers = 1;
		for (i=0, surf=m->surfaces ; i<m->numsurfaces ; i++, surf++)
		{
			if (surf->lightmaptexturenum != b || surf->flags & (SURF_DRAWSKY|SURF_DRAWTURB))
				continue;
			base = buf + (surf->light_t * BLOCK_WIDTH + surf->light_s) * 4;
			for (j=0, n=R_ShadowLiveDirect (surf, &reach, &layer) ; j<n ; j++)
			{
				E_AddDirect (surf, reach[j], base + layer[j] * BLOCK_WIDTH*BLOCK_HEIGHT*4, BLOCK_WIDTH*4);
				if (layer[j] >= layers)
					layers = layer[j] + 1;
			}
		}
		// sampled as the lightmap is, so what's taken out is what's there
		glBindTexture (GL_TEXTURE_2D_ARRAY, direct_textures + b);
		glTexParameteri (GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
		glTexParameteri (GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
		qglTexImage3D (GL_TEXTURE_2D_ARRAY, 0, GL_RGBA16F, BLOCK_WIDTH, BLOCK_HEIGHT, layers, 0, GL_RGBA, GL_FLOAT, buf);
		direct_layers[b] = layers;
	}
	glBindTexture (GL_TEXTURE_2D_ARRAY, 0);
	free (buf);
}

// lightmap block i's live lights' light, 0 when they aren't drawn live
GLuint R_DirectTexture (int i)
{
	return r_livedirect && i >= 0 && i < MAX_LIGHTMAPS && direct_layers[i] ? direct_textures + i : 0;
}

// lightmap block i's colour beside it, 0 when the map has no .lit
GLuint R_LitTexture (int i)
{
	return lit_on ? lit_textures + i : 0;
}

// Brush planes and lightmap axes stay in model space. Use the same
// transform for BSP marking and both lightmap passes.
void R_DlightOrigin (int index, vec3_t origin)
{
	entity_t *e = currententity;
	vec3_t delta, forward, right, up;

	if (!e || e->model == cl.worldmodel)
	{
		VectorCopy (cl_dlights[index].origin, origin);
		return;
	}
	VectorSubtract (cl_dlights[index].origin, e->origin, delta);
	if (VectorCompare (e->angles, vec3_origin))
	{
		VectorCopy (delta, origin);
		return;
	}
	AngleVectors (e->angles, forward, right, up);
	origin[0] = DotProduct (delta, forward);
	origin[1] = -DotProduct (delta, right);
	origin[2] = DotProduct (delta, up);
}

/*
===============
R_AddDynamicLights
===============
*/
static void R_AddDynamicLights (msurface_t *surf, unsigned *blocklights, unsigned *blocklit)
{
	int			lnum;
	int			sd, td;
	float		dist, rad, minlight;
	vec3_t		impact, local, origin;
	int			s, t;
	int			i;
	int			smax, tmax;
	mtexinfo_t	*tex;
	float		tint[3];
	// in the lights' own colors and as bright as r_maplights has them, as
	// those with shadows are there
	qboolean	foreign = R_ForeignLit ();
	float		level = foreign ? 256 * R_ForeignScale () : 256;

	smax = (surf->extents[0]>>4)+1;
	tmax = (surf->extents[1]>>4)+1;
	tex = surf->texinfo;

	for (lnum=0 ; lnum<MAX_DLIGHTS ; lnum++)
	{
		if ( !(surf->dlightbits & (1<<lnum) ) )
			continue;		// not lit by this light
		if (r_flashshadowmask & (1<<lnum))
			continue;		// the world shader draws it, with its shadows

		R_DlightOrigin (lnum, origin);
		rad = cl_dlights[lnum].radius;
		dist = DotProduct (origin, surf->plane->normal) -
				surf->plane->dist;
		rad -= fabs(dist);
		minlight = cl_dlights[lnum].minlight;
		if (rad < minlight)
			continue;
		minlight = rad - minlight;
		for (i=0 ; i<3 ; i++)
			tint[i] = foreign ? cl_dlights[lnum].color[i]*level : level;

		for (i=0 ; i<3 ; i++)
		{
			impact[i] = origin[i] -
					surf->plane->normal[i]*dist;
		}

		local[0] = DotProduct (impact, tex->vecs[0]) + tex->vecs[0][3];
		local[1] = DotProduct (impact, tex->vecs[1]) + tex->vecs[1][3];

		local[0] -= surf->texturemins[0];
		local[1] -= surf->texturemins[1];
		
		for (t = 0 ; t<tmax ; t++)
		{
			td = local[1] - t*16;
			if (td < 0)
				td = -td;
			for (s=0 ; s<smax ; s++)
			{
				sd = local[0] - s*16;
				if (sd < 0)
					sd = -sd;
				if (sd > td)
					dist = sd + (td>>1);
				else
					dist = td + (sd>>1);
				if (dist < minlight)
				{
					blocklights[t*smax + s] += (rad - dist)*level;
					if (lit_on)
					{
						i = (t*smax + s) * 3;
						blocklit[i] += (rad - dist)*tint[0];
						blocklit[i+1] += (rad - dist)*tint[1];
						blocklit[i+2] += (rad - dist)*tint[2];
					}
				}
			}
		}
	}
}


static unsigned AddBounce (unsigned shown, float more)
{
	return more > 0 ? 32768 * powf (powf (shown / 32768.0f, 2.2f) + more, 1 / 2.2f) : shown;
}

/*
===============
R_BuildLightMap

Combine and scale multiple lightmaps into the 8.8 format in blocklights
===============
*/
void R_BuildLightMap (msurface_t *surf, float *dest, int stride)
{
	unsigned	blocklights[MAX_LIGHTMAP_SAMPLES], blocklit[MAX_LIGHTMAP_SAMPLES*3];
	int			smax, tmax;
	int			t;
	int			i, j, k, size;
	unsigned	*bl;
	byte		*litdest;

	surf->cached_dlight = (surf->dlightframe == r_framecount);

	smax = (surf->extents[0]>>4)+1;
	tmax = (surf->extents[1]>>4)+1;
	size = smax*tmax;

// set to normal brightness if no light data
	if (r_fullbright.value || !cl.worldmodel->light.grey)
	{
		for (i=0 ; i<size ; i++)
			blocklights[i] = 128*256;
		for (i=0 ; i<size*3 ; i++)
			blocklit[i] = 128*256;
		goto store;
	}

// clear to no light
	for (i=0 ; i<size ; i++)
		blocklights[i] = 0;
	if (lit_on)
		memset (blocklit, 0, size * 3 * sizeof(blocklit[0]));

// add all the lightmaps
	if (surf->light.grey)
	{
		MapLight_Scales (&surf->light, d_lightstylevalue, surf->cached_light);
		MapLight_Add (&surf->light, surf->cached_light, blocklights, lit_on ? blocklit : NULL);
	}

// add all the dynamic lights
	if (surf->dlightframe == r_framecount)
		R_AddDynamicLights (surf, blocklights, blocklit);

// and what bounces of them, on a map that isn't baked: as light adds up,
// where 1 is a face's own color, not as it's shown
	if (surf->bounce && R_ForeignLit ())
		for (i=0 ; i<size ; i++)
		{
			float	*b = surf->bounce + i*3;

			blocklights[i] = AddBounce (blocklights[i], 0.30f * b[0] + 0.59f * b[1] + 0.11f * b[2]);
			for (k=0 ; k<3 && lit_on ; k++)
				blocklit[i*3+k] = AddBounce (blocklit[i*3+k], b[k]);
		}

// bound and shift into the alpha of each texel
store:
	switch (gl_lightmap_format)
	{
	case GL_RGBA:
		// light/2: the shader doubles it, so 128 is normal brightness and
		// 255 the brightest the software renderer shows
		bl = blocklights;
		for (i=0 ; i<tmax ; i++)
		{
			for (j=0 ; j<smax ; j++)
			{
				t = *bl++;
				t >>= 8;
				if (t > 255)
					t = 255;
				dest[i*stride + j*4 + 3] = t * (1.0f / 255);
			}
		}
		if (lit_on)
		{
			// the same place in the colour, texel for texel
			litdest = litmaps + (dest - lightmaps);
			bl = blocklit;
			for (i=0 ; i<tmax ; i++)
				for (j=0 ; j<smax ; j++)
					for (k=0 ; k<3 ; k++)
					{
						t = *bl++ >> 8;
						litdest[i*stride + j*4 + k] = t > 255 ? 255 : t;
					}
		}
		E_BuildLightMap (surf, dest, stride);
		if (surf->bounce)
			surf->bounced = true;		// to be built again once it's gone
		break;
	default:
		Sys_Error ("Bad lightmap format");
	}
}


/*
===============
R_TextureAnimation

Returns the proper texture for a given time and base texture
===============
*/
static texture_t *TextureAnimation (texture_t *base, int frame)
{
	int		reletive;
	int		count;

	if (frame)
	{
		if (base->alternate_anims)
			base = base->alternate_anims;
	}
	
	if (!base->anim_total)
		return base;

	reletive = (int)(cl.time*10) % base->anim_total;

	count = 0;	
	while (base->anim_min > reletive || base->anim_max <= reletive)
	{
		base = base->anim_next;
		if (!base)
			Sys_Error ("R_TextureAnimation: broken cycle");
		if (++count > 100)
			Sys_Error ("R_TextureAnimation: infinite cycle");
	}

	return base;
}

texture_t *R_TextureAnimation (texture_t *base)
{
	return TextureAnimation (base, currententity->frame);
}

/*
=============================================================

	BRUSH MODELS

=============================================================
*/


extern	int		solidskytexture;
extern	int		alphaskytexture;
extern	float	speedscale;		// for top sky and bottom sky

void DrawGLWaterPoly (glpoly_t *p);
void DrawGLWaterPolyLightmap (glpoly_t *p);

lpMTexFUNC qglMTexCoord2fSGIS = NULL;
lpMTex3FUNC qglMTexCoord3f = NULL;
lpSelTexFUNC qglSelectTextureSGIS = NULL;

qboolean mtexenabled = false;

void GL_SelectTexture (GLenum target);

void GL_DisableMultitexture(void) 
{
	if (mtexenabled) {
		glDisable(GL_TEXTURE_2D);
		GL_SelectTexture(TEXTURE0_SGIS);
		mtexenabled = false;
	}
}

void GL_EnableMultitexture(void) 
{
	if (gl_mtexable) {
		GL_SelectTexture(TEXTURE1_SGIS);
		glEnable(GL_TEXTURE_2D);
		mtexenabled = true;
	}
}

#if 0
/*
================
R_DrawSequentialPoly

Systems that have fast state and texture changes can
just do everything as it passes with no need to sort
================
*/
void R_DrawSequentialPoly (msurface_t *s)
{
	glpoly_t	*p;
	float		*v;
	int			i;
	texture_t	*t;

	//
	// normal lightmaped poly
	//
	if (! (s->flags & (SURF_DRAWSKY|SURF_DRAWTURB|SURF_UNDERWATER) ) )
	{
		p = s->polys;

		t = R_TextureAnimation (s->texinfo->texture);
		GL_Bind (t->gl_texturenum);
		glBegin (GL_POLYGON);
		v = p->verts[0];
		for (i=0 ; i<p->numverts ; i++, v+= VERTEXSIZE)
		{
			glTexCoord2f (v[3], v[4]);
			glVertex3fv (v);
		}
		glEnd ();

		GL_Bind (lightmap_textures + s->lightmaptexturenum);
		glEnable (GL_BLEND);
		glBegin (GL_POLYGON);
		v = p->verts[0];
		for (i=0 ; i<p->numverts ; i++, v+= VERTEXSIZE)
		{
			glTexCoord2f (v[5], v[6]);
			glVertex3fv (v);
		}
		glEnd ();

		glDisable (GL_BLEND);

		return;
	}

	//
	// subdivided water surface warp
	//
	if (s->flags & SURF_DRAWTURB)
	{
		GL_Bind (s->texinfo->texture->gl_texturenum);
		EmitWaterPolys (s);
		return;
	}

	//
	// subdivided sky warp
	//
	if (s->flags & SURF_DRAWSKY)
	{
		GL_Bind (solidskytexture);
		speedscale = animtime*8;
		speedscale -= (int)speedscale;

		EmitSkyPolys (s);

		glEnable (GL_BLEND);
		glBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
		GL_Bind (alphaskytexture);
		speedscale = animtime*16;
		speedscale -= (int)speedscale;
		EmitSkyPolys (s);
		if (gl_lightmap_format == GL_LUMINANCE)
			glBlendFunc (GL_ZERO, GL_ONE_MINUS_SRC_COLOR);

		glDisable (GL_BLEND);
	}

	//
	// underwater warped with lightmap
	//
	p = s->polys;

	t = R_TextureAnimation (s->texinfo->texture);
	GL_Bind (t->gl_texturenum);
	DrawGLWaterPoly (p);

	GL_Bind (lightmap_textures + s->lightmaptexturenum);
	glEnable (GL_BLEND);
	DrawGLWaterPolyLightmap (p);
	glDisable (GL_BLEND);
}
#else
/*
================
R_DrawSequentialPoly

Systems that have fast state and texture changes can
just do everything as it passes with no need to sort
================
*/
// the surface's normal, facing out, for the world shader
static void SurfaceNormal (msurface_t *s)
{
	float	*n = s->plane->normal;

	if (s->flags & SURF_PLANEBACK)
		glNormal3f (-n[0], -n[1], -n[2]);
	else
		glNormal3fv (n);
}

static msurface_t	*worldsurfs;	// the world buffer's surfaces (none: no buffer)
static int			numworldsurfs;
static qboolean		worldpolys;		// the buffer bound for the world shader holds their triangles
static vec3_t		(*worldbounds)[2];	// the face bounds within large BSP nodes

// the worn faces drawn whole in this frame's pass, as the world's surface
// numbers: where R_DrawWornPartners starts
static int			*drawnworn, numdrawnworn, maxdrawnworn, drawnwornframe = -1;
static int			*wornpartners, maxwornpartners;

static void NoteDrawnWorn (msurface_t *s)
{
	if (drawnwornframe != r_framecount)
	{
		drawnwornframe = r_framecount;
		numdrawnworn = 0;
	}
	if (numdrawnworn == maxdrawnworn)
	{
		maxdrawnworn = maxdrawnworn ? maxdrawnworn * 2 : 1024;
		drawnworn = realloc (drawnworn, maxdrawnworn * sizeof(*drawnworn));
		if (!drawnworn)
			Sys_Error ("NoteDrawnWorn: out of memory");
	}
	drawnworn[numdrawnworn++] = s - cl.worldmodel->surfaces;
}

static qboolean BrushFaceVisible (msurface_t *surf);

/*
================
R_ShadeQuake2

The light of the map's own lamps, which its lightmaps have however things
have moved since, taken off where something's in its way: off a map of
Quake II's (gl_quake3.c has Quake III's).  Those surfaces of the world, or an
entity's
================
*/
void R_ShadeQuake2 (msurface_t **surfs, int num, entity_t *e)
{
	msurface_t	*s;
	glpoly_t	*p;
	float		*v, side;
	int			i, j, mask;
	qboolean	begun = false;

	if (R_Quake3World () || !R_ForeignLit ())
		return;
	if (e)
		num = e->model->nummodelsurfaces;
	for (i=0 ; i<num ; i++)
	{
		s = e ? e->model->surfaces + e->model->firstmodelsurface + i : surfs[i];
		if (!s->light.grey || (s->flags & (SURF_DRAWTURB | SURF_DRAWSKY | SURF_DRAWGLASS)) || (e && !BrushFaceVisible (s)))
			continue;
		mask = GLSL_LampSurfaceMask (s, e);
		if (!mask)
			continue;
		if (!begun && !GLSL_BeginLamps (255))
			return;
		begun = true;
		GL_Bind (lit_on ? R_LitTexture (s->lightmaptexturenum) : lightmap_textures + s->lightmaptexturenum);
		GLSL_LampSurface (mask, !lit_on);
		side = s->flags & SURF_PLANEBACK ? -1 : 1;
		glNormal3f (s->plane->normal[0] * side, s->plane->normal[1] * side, s->plane->normal[2] * side);
		for (p=s->polys ; p ; p=p->next)
		{
			glBegin (GL_POLYGON);
			for (j=0, v=p->verts[0] ; j<p->numverts ; j++, v+=VERTEXSIZE)
			{
				glTexCoord2f (v[5], v[6]);
				glVertex3fv (v);
			}
			glEnd ();
		}
	}
	if (begun)
		GLSL_EndLamps ();
}

/*
================
DrawWorldSurface

A world surface for the world shader: its polygon, or the mesh drawn in
its place where its corners are worn round (gl_relief.c), each point with
its normal and its wear (the lightmap's third coordinate); from the buffer
bound where it's there (R_WornBegin), else point by point
================
*/
static void DrawWorldSurface (msurface_t *s, glpoly_t *p, qboolean roundings)
{
	wornmesh_t	*w = s->worn;
	float		*v;
	int			i;

	if (w)
	{
		if (!roundings && w->drawnframe != r_framecount)
		{
			w->drawnframe = r_framecount;
			NoteDrawnWorn (s);
		}
		R_DrawWornMesh (s, roundings);
		return;
	}
	if (worldpolys && s->meshcount && s >= worldsurfs && s < worldsurfs + numworldsurfs)
	{	// its triangles, in the buffer bound
		glDrawElements (GL_TRIANGLES, s->meshcount, GL_UNSIGNED_INT, (void *)(s->meshfirst * sizeof(GLuint)));
		return;
	}
	SurfaceNormal (s);
	glBegin (GL_POLYGON);
	v = p->verts[0];
	for (i=0 ; i<p->numverts ; i++, v+= VERTEXSIZE)
	{
		qglMTexCoord2fSGIS (TEXTURE0_SGIS, v[3], v[4]);
		qglMTexCoord2fSGIS (TEXTURE1_SGIS, v[5], v[6]);
		glVertex3fv (v);
	}
	glEnd ();
}

/*
================
DrawShaded

A lightmapped world surface through the world shader; or, of one with worn
corners, only its halves of their roundings
================
*/
static void UseShadedSurface (msurface_t *s)
{
	texture_t	*t;
	const float	*sim;
	GLuint		simtex = 0;
	int			i;

	t = R_TextureAnimation (s->texinfo->texture);
	// Binds world to texture env 0
	GL_SelectTexture(TEXTURE0_SGIS);
	GL_Bind (t->gl_texturenum);
	glTexEnvf(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
	// Binds lightmap to texenv 1
	GL_EnableMultitexture(); // Same as SelectTexture (TEXTURE1)
	GL_Bind (lightmap_textures + s->lightmaptexturenum);
	i = s->lightmaptexturenum;
	if (lightmap_modified[i])
		R_UploadLightmap (i);
	GLSL_UseWorld ();
	GLSL_SetWorldTexture (t);
	GLSL_SetFence (t->fence);
	sim = R_SurfaceSim (s, &simtex);
	GLSL_SetWaterline (R_SurfaceWaterline (s), R_SurfaceShore (s), sim, simtex, R_SurfaceLine (s));
	GLSL_SetSurface (s);
	GLSL_SetRelief (t->reliefnum);
}

static void DrawShaded (msurface_t *s, qboolean roundings)
{
	UseShadedSurface (s);
	DrawWorldSurface (s, s->polys, roundings);
}

static int CompareInts (const void *a, const void *b)
{
	return *(const int *)a - *(const int *)b;
}

/*
================
R_DrawWornPartners

After a brush model's surfaces: one with worn corners that wasn't drawn
(out of the map's sight, or turned away) while a face across one of its
corners was still draws its halves of their roundings, which may be in
sight, as it would have drawn them itself.  They're found from the faces
that were drawn whole (NoteDrawnWorn): each face lists those across its
corners, and is listed by them
================
*/
static void R_DrawWornPartners (msurface_t *first, int count)
{
	msurface_t	*surfs;
	wornmesh_t	*w;
	int			i, k, n, m, start, end, last;
	qboolean	defer;

	if (drawnwornframe != r_framecount || !cl.worldmodel)
		return;		// nothing drawn whole this frame, so nothing owed
	surfs = cl.worldmodel->surfaces;
	if (first < surfs || first + count > surfs + cl.worldmodel->numsurfaces)
		return;		// not the world's: only its surfaces have worn corners
	start = first - surfs;
	end = start + count;

	// the faces across the corners of those drawn whole, which are of the
	// same brush model; in order, each once
	for (i=0, n=0 ; i<numdrawnworn ; i++)
	{
		if (drawnworn[i] < start || drawnworn[i] >= end || !(w = surfs[drawnworn[i]].worn))
			continue;
		if (n + w->numpartners > maxwornpartners)
		{
			maxwornpartners = (n + w->numpartners) * 2;
			wornpartners = realloc (wornpartners, maxwornpartners * sizeof(*wornpartners));
			if (!wornpartners)
				Sys_Error ("R_DrawWornPartners: out of memory");
		}
		for (k=0 ; k<w->numpartners ; k++)
			wornpartners[n++] = w->partners[k] - surfs;
	}
	qsort (wornpartners, n, sizeof(*wornpartners), CompareInts);

	// those owed their halves: not drawn whole, with worn corners
	for (i=0, m=0, last=-1 ; i<n ; i++)
	{
		if (wornpartners[i] == last || wornpartners[i] < start || wornpartners[i] >= end)
			continue;
		last = wornpartners[i];
		w = surfs[last].worn;
		if (!w || w->drawnframe == r_framecount)
			continue;
		wornpartners[m++] = last;
	}
	if (!m)
		return;

	// their lightmaps freshened, every block changed sent at once, then
	// drawn, as the world's are (R_UploadLightmaps); the world's partners
	// were freshened with it, before any was drawn
	defer = lightmap_updates && m <= maxworlddrawn;
	numlightmap_updates = 0;
	defer_lightmaps = defer;
	for (i=0 ; i<m ; i++)
	{
		k = wornpartners[i];
		if (k < maxwornfresh && wornfresh[k] == r_framecount)
			R_ChainLightmap (surfs + k);
		else
			R_RenderDynamicLightmaps (surfs + k);
	}
	defer_lightmaps = false;
	if (defer)
		R_FinishLightmapUpdates ();
	R_UploadLightmaps ();
	for (i=0 ; i<m ; i++)
		DrawShaded (surfs + wornpartners[i], true);
}

void R_DrawSequentialPoly (msurface_t *s)
{
	glpoly_t	*p;
	float		*v;
	int			i;
	texture_t	*t;
	vec3_t		dir;
	float		ss, ss2, length, wobble;
	float		s1, t1;
	const float	*sim;
	GLuint		simtex = 0;

	//
	// normal lightmaped poly
	//

	if (! (s->flags & (SURF_DRAWSKY|SURF_DRAWTURB|SURF_UNDERWATER) ) )
	{
		if (!lightmapsfresh)
			R_RenderDynamicLightmaps (s);
		if (gl_mtexable) {
			DrawShaded (s, false);
			return;
		} else {
			p = s->polys;

			t = R_TextureAnimation (s->texinfo->texture);
			GL_Bind (t->gl_texturenum);
			glBegin (GL_POLYGON);
			v = p->verts[0];
			for (i=0 ; i<p->numverts ; i++, v+= VERTEXSIZE)
			{
				glTexCoord2f (v[3], v[4]);
				glVertex3fv (v);
			}
			glEnd ();

			GL_Bind (lightmap_textures + s->lightmaptexturenum);
			glEnable (GL_BLEND);
			glBegin (GL_POLYGON);
			v = p->verts[0];
			for (i=0 ; i<p->numverts ; i++, v+= VERTEXSIZE)
			{
				glTexCoord2f (v[5], v[6]);
				glVertex3fv (v);
			}
			glEnd ();

			glDisable (GL_BLEND);
		}

		return;
	}

	//
	// subdivided water surface warp
	//

	if (s->flags & SURF_DRAWTURB)
	{
		GL_DisableMultitexture();
		if (ENHANCED (r_liquids))
		{	// a brush entity's: drawn with the world's, seen through as they are
			R_AddLiquidEntitySurface (s);
			return;
		}
		GLSL_Disable ();
		GL_Bind (s->texinfo->texture->gl_texturenum);
		EmitWaterPolys (s);
		return;
	}

	//
	// subdivided sky warp
	//
	if (s->flags & SURF_DRAWSKY)
	{
		GLSL_Disable ();
		GL_DisableMultitexture();
		if (Sky_DrawBox (s))
		{
			Fog_Sky (s);
			return;
		}
		GL_Bind (solidskytexture);
		speedscale = animtime*8;
		speedscale -= (int)speedscale & ~127;

		EmitSkyPolys (s);

		glEnable (GL_BLEND);
		GL_Bind (alphaskytexture);
		speedscale = animtime*16;
		speedscale -= (int)speedscale & ~127;
		EmitSkyPolys (s);
		Fog_Sky (s);

		glDisable (GL_BLEND);
		return;
	}

	//
	// underwater warped with lightmap
	//
	if (!lightmapsfresh)
		R_RenderDynamicLightmaps (s);
	if (gl_mtexable) {
		p = s->polys;

		t = R_TextureAnimation (s->texinfo->texture);
		GL_SelectTexture(TEXTURE0_SGIS);
		GL_Bind (t->gl_texturenum);
		glTexEnvf(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
		GL_EnableMultitexture();
		GL_Bind (lightmap_textures + s->lightmaptexturenum);
		i = s->lightmaptexturenum;
		if (lightmap_modified[i])
			R_UploadLightmap (i);
		GLSL_UseWorld ();
		GLSL_SetWorldTexture (t);
		GLSL_SetFence (t->fence);
		sim = R_SurfaceSim (s, &simtex);
		GLSL_SetWaterline (R_SurfaceWaterline (s), R_SurfaceShore (s), sim, simtex, R_SurfaceLine (s));
		GLSL_SetSurface (s);
		GLSL_SetRelief (t->reliefnum);
		SurfaceNormal (s);
		wobble = UnderwaterWobble ();
		glBegin (GL_TRIANGLE_FAN);
		v = p->verts[0];
		for (i=0 ; i<p->numverts ; i++, v+= VERTEXSIZE)
		{
			qglMTexCoord2fSGIS (TEXTURE0_SGIS, v[3], v[4]);
			qglMTexCoord2fSGIS (TEXTURE1_SGIS, v[5], v[6]);
			WaterVertex (v, wobble);
		}
		glEnd ();

	} else {
		p = s->polys;

		t = R_TextureAnimation (s->texinfo->texture);
		GL_Bind (t->gl_texturenum);
		DrawGLWaterPoly (p);

		GL_Bind (lightmap_textures + s->lightmaptexturenum);
		glEnable (GL_BLEND);
		DrawGLWaterPolyLightmap (p);
		glDisable (GL_BLEND);
	}
}
#endif


/*
================
DrawGLWaterPoly

Warp the vertex coordinates
================
*/
void DrawGLWaterPoly (glpoly_t *p)
{
	int		i;
	float	*v, wobble = UnderwaterWobble ();

	GL_DisableMultitexture();

	glBegin (GL_TRIANGLE_FAN);
	v = p->verts[0];
	for (i=0 ; i<p->numverts ; i++, v+= VERTEXSIZE)
	{
		glTexCoord2f (v[3], v[4]);
		WaterVertex (v, wobble);
	}
	glEnd ();
}

void DrawGLWaterPolyLightmap (glpoly_t *p)
{
	int		i;
	float	*v, wobble = UnderwaterWobble ();

	GL_DisableMultitexture();

	glBegin (GL_TRIANGLE_FAN);
	v = p->verts[0];
	for (i=0 ; i<p->numverts ; i++, v+= VERTEXSIZE)
	{
		glTexCoord2f (v[5], v[6]);
		WaterVertex (v, wobble);
	}
	glEnd ();
}

/*
================
DrawGLPoly
================
*/
void DrawGLPoly (glpoly_t *p)
{
	int		i;
	float	*v;

	glBegin (GL_POLYGON);
	v = p->verts[0];
	for (i=0 ; i<p->numverts ; i++, v+= VERTEXSIZE)
	{
		glTexCoord2f (v[3], v[4]);
		glVertex3fv (v);
	}
	glEnd ();
}


/*
================
R_BlendLightmaps
================
*/
void R_BlendLightmaps (void)
{
	int			i, j;
	glpoly_t	*p;
	float		*v;

	if (r_fullbright.value)
		return;
	if (!gl_texsort.value)
		return;

	glDepthMask (0);		// don't bother writing Z

	if (gl_lightmap_format == GL_LUMINANCE)
		glBlendFunc (GL_ZERO, GL_ONE_MINUS_SRC_COLOR);
	else if (gl_lightmap_format == GL_INTENSITY)
	{
		glTexEnvf(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
		glColor4f (0,0,0,1);
		glBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	}

	if (!r_lightmap.value)
	{
		glEnable (GL_BLEND);
	}

	for (i=0 ; i<MAX_LIGHTMAPS ; i++)
	{
		p = lightmap_polys[i];
		if (!p)
			continue;
		GL_Bind(lightmap_textures+i);
		if (lightmap_modified[i])
			R_UploadLightmap (i);
		for ( ; p ; p=p->chain)
		{
			if (p->flags & SURF_UNDERWATER)
				DrawGLWaterPolyLightmap (p);
			else
			{
				glBegin (GL_POLYGON);
				v = p->verts[0];
				for (j=0 ; j<p->numverts ; j++, v+= VERTEXSIZE)
				{
					glTexCoord2f (v[5], v[6]);
					glVertex3fv (v);
				}
				glEnd ();
			}
		}
	}

	glDisable (GL_BLEND);
	if (gl_lightmap_format == GL_LUMINANCE)
		glBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	else if (gl_lightmap_format == GL_INTENSITY)
	{
		glTexEnvf(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
		glColor4f (1,1,1,1);
	}

	glDepthMask (1);		// back to normal Z buffering
}

static void R_RebuildLightmap (msurface_t *surface)
{
	size_t offset = ((size_t)surface->lightmaptexturenum * BLOCK_HEIGHT + surface->light_t)
		* BLOCK_WIDTH + surface->light_s;

	R_BuildLightMap (surface, lightmaps + offset*lightmap_bytes, BLOCK_WIDTH*lightmap_bytes);
}

// Large maps can refresh thousands of disjoint atlas rectangles in one
// frame. Build their samples together and leave the upload to the GL thread.
#define LIGHTMAP_WORKERS 7
#define LIGHTMAP_JOB_SIZE 32
static SDL_Thread *lightmap_workers[LIGHTMAP_WORKERS];
static SDL_sem *lightmap_begin, *lightmap_end;
static SDL_atomic_t lightmap_next;
static int numlightmap_workers;
static qboolean lightmap_stop;

static void R_BuildLightmapJobs (void)
{
	int first, end, i;

	while ((first = SDL_AtomicAdd (&lightmap_next, LIGHTMAP_JOB_SIZE)) < numlightmap_updates)
	{
		end = first + LIGHTMAP_JOB_SIZE;
		if (end > numlightmap_updates)
			end = numlightmap_updates;
		for (i=first ; i<end ; i++)
			R_RebuildLightmap (lightmap_updates[i]);
	}
}

static int R_LightmapWorker (void *unused)
{
	for (;;)
	{
		SDL_SemWait (lightmap_begin);
		if (lightmap_stop)
			return 0;
		R_BuildLightmapJobs ();
		SDL_SemPost (lightmap_end);
	}
}

void R_ShutdownLightmapWorkers (void)
{
	int i;

	lightmap_stop = true;
	for (i=0 ; i<numlightmap_workers ; i++)
		SDL_SemPost (lightmap_begin);
	for (i=0 ; i<numlightmap_workers ; i++)
		SDL_WaitThread (lightmap_workers[i], NULL);
	if (lightmap_begin)
		SDL_DestroySemaphore (lightmap_begin);
	if (lightmap_end)
		SDL_DestroySemaphore (lightmap_end);
	lightmap_begin = lightmap_end = NULL;
	numlightmap_workers = 0;
}

static void R_FinishLightmapUpdates (void)
{
	int workers = 0, i;

	if (numlightmap_updates >= 512)
	{
		if (!lightmap_begin && !lightmap_stop)
		{
			int want = SDL_GetCPUCount () - 1;

			lightmap_begin = SDL_CreateSemaphore (0);
			lightmap_end = SDL_CreateSemaphore (0);
			if (lightmap_begin && lightmap_end)
				for (i=0 ; i<want && i<LIGHTMAP_WORKERS ; i++)
				{
					lightmap_workers[i] = SDL_CreateThread (R_LightmapWorker, "lightmap", NULL);
					if (!lightmap_workers[i])
						break;
					numlightmap_workers++;
				}
		}
		workers = numlightmap_workers;
	}
	if (!workers)
	{
		for (i=0 ; i<numlightmap_updates ; i++)
			R_RebuildLightmap (lightmap_updates[i]);
		return;
	}
	SDL_AtomicSet (&lightmap_next, 0);
	for (i=0 ; i<workers ; i++)
		SDL_SemPost (lightmap_begin);
	R_BuildLightmapJobs ();
	for (i=0 ; i<workers ; i++)
		SDL_SemWait (lightmap_end);
}

/*
================
FreshenLightmap

A surface's lightmap brought up to date, if its light styles, the
enhanced light's or the dynamic lights on it changed: sent when its block
is next bound
================
*/
static void FreshenLightmap (msurface_t *fa)
{
	int			maps;
	glRect_t	*theRect;
	int			smax, tmax;

	for (maps = 0 ; maps < MAXLIGHTMAPS && fa->light.styles[maps] != 255 ;
		 maps++)
		if (d_lightstylevalue[fa->light.styles[maps]] != fa->cached_light[maps])
			goto dynamic;
	if (E_StylesChanged (fa) || fa->bounce || fa->bounced)
		goto dynamic;

	if (fa->dlightframe == r_framecount	// dynamic this frame
		|| fa->cached_dlight)			// dynamic previously
	{
dynamic:
		if (r_dynamic.value)
		{
			lightmap_modified[fa->lightmaptexturenum] = true;
			theRect = &lightmap_rectchange[fa->lightmaptexturenum];
			if (fa->light_t < theRect->t) {
				if (theRect->h)
					theRect->h += theRect->t - fa->light_t;
				theRect->t = fa->light_t;
			}
			if (fa->light_s < theRect->l) {
				if (theRect->w)
					theRect->w += theRect->l - fa->light_s;
				theRect->l = fa->light_s;
			}
			smax = (fa->extents[0]>>4)+1;
			tmax = (fa->extents[1]>>4)+1;
			if ((theRect->w + theRect->l) < (fa->light_s + smax))
				theRect->w = (fa->light_s-theRect->l)+smax;
			if ((theRect->h + theRect->t) < (fa->light_t + tmax))
				theRect->h = (fa->light_t-theRect->t)+tmax;
			if (defer_lightmaps)
				lightmap_updates[numlightmap_updates++] = fa;
			else
				R_RebuildLightmap (fa);
		}
	}
}

/*
================
R_RenderBrushPoly
================
*/
void R_RenderBrushPoly (msurface_t *fa)
{
	texture_t	*t;

	c_brush_polys++;

	if (fa->flags & SURF_DRAWSKY)
	{	// warp texture, no lightmaps
		EmitBothSkyLayers (fa);
		return;
	}
		
	t = R_TextureAnimation (fa->texinfo->texture);
	GL_Bind (t->gl_texturenum);

	if (fa->flags & SURF_DRAWTURB)
	{	// warp texture, no lightmaps
		EmitWaterPolys (fa);
		return;
	}

	if (fa->flags & SURF_UNDERWATER)
		DrawGLWaterPoly (fa->polys);
	else
		DrawGLPoly (fa->polys);

	// add the poly to the proper lightmap chain, for the sorted path that
	// blends them (R_BlendLightmaps)
	if (gl_texsort.value)
	{
		fa->polys->chain = lightmap_polys[fa->lightmaptexturenum];
		lightmap_polys[fa->lightmaptexturenum] = fa->polys;
	}

	FreshenLightmap (fa);
}

/*
================
R_RenderDynamicLightmaps
Multitexture

R_ChainLightmap counts the surface and chains it for the sorted path, and
says whether it has a lightmap
================
*/
static qboolean R_ChainLightmap (msurface_t *fa)
{
	c_brush_polys++;

	if (fa->flags & ( SURF_DRAWSKY | SURF_DRAWTURB) )
		return false;

	if (gl_texsort.value)		// only the sorted path blends the chains (R_BlendLightmaps)
	{
		fa->polys->chain = lightmap_polys[fa->lightmaptexturenum];
		lightmap_polys[fa->lightmaptexturenum] = fa->polys;
	}
	return true;
}

void R_RenderDynamicLightmaps (msurface_t *fa)
{
	if (R_ChainLightmap (fa))
		FreshenLightmap (fa);
}

/*
================
R_MirrorChain
================
*/
void R_MirrorChain (msurface_t *s)
{
	if (mirror)
		return;
	mirror = true;
	mirror_plane = s->plane;
}


#if 0
/*
================
R_DrawWaterSurfaces
================
*/
void R_DrawWaterSurfaces (void)
{
	int			i;
	msurface_t	*s;
	texture_t	*t;

	if (r_wateralpha.value == 1.0)
		return;

	//
	// go back to the world matrix
	//
    glLoadMatrixf (r_world_matrix);

	glEnable (GL_BLEND);
	glColor4f (1,1,1,r_wateralpha.value);
	glTexEnvf(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);

	for (i=0 ; i<cl.worldmodel->numtextures ; i++)
	{
		t = cl.worldmodel->textures[i];
		if (!t)
			continue;
		s = t->texturechain;
		if (!s)
			continue;
		if ( !(s->flags & SURF_DRAWTURB) )
			continue;

		// set modulate mode explicitly
		GL_Bind (t->gl_texturenum);

		for ( ; s ; s=s->texturechain)
			R_RenderBrushPoly (s);

		t->texturechain = NULL;
	}

	glTexEnvf(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);

	glColor4f (1,1,1,1);
	glDisable (GL_BLEND);
}
#else
/*
================
R_DrawWaterSurfaces
================
*/
void R_DrawWaterSurfaces (void)
{
	int			i;
	msurface_t	*s;
	texture_t	*t;
	float		alpha;

	if (r_wateralpha.value == 1.0 && gl_texsort.value)
		return;

	//
	// go back to the world matrix
	//

    glLoadMatrixf (r_world_matrix);

	if (r_wateralpha.value < 1.0) {
		glEnable (GL_BLEND);
		glColor4f (1,1,1,r_wateralpha.value);
		glTexEnvf(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
	}

	if (!gl_texsort.value) {
		if (!waterchain)
			return;

		for ( s = waterchain ; s ; s=s->texturechain) {
			// Quake II says how solid each liquid is
			alpha = s->texinfo->flags & TEX_THIRD ? 0.33f : s->texinfo->flags & TEX_TWOTHIRDS ? 0.66f : 1;
			if (alpha < 1)
			{
				glEnable (GL_BLEND);
				glColor4f (1, 1, 1, fminf (alpha, r_wateralpha.value));
				glTexEnvf (GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
			}
			GL_Bind (s->texinfo->texture->gl_texturenum);
			EmitWaterPolys (s);
			if (alpha < 1)
			{
				glColor4f (1, 1, 1, r_wateralpha.value);
				if (r_wateralpha.value >= 1)
				{
					glTexEnvf (GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
					glDisable (GL_BLEND);
				}
			}
		}
		
		waterchain = NULL;
	} else {

		for (i=0 ; i<cl.worldmodel->numtextures ; i++)
		{
			t = cl.worldmodel->textures[i];
			if (!t)
				continue;
			s = t->texturechain;
			if (!s)
				continue;
			if ( !(s->flags & SURF_DRAWTURB ) )
				continue;

			// set modulate mode explicitly
			
			GL_Bind (t->gl_texturenum);

			for ( ; s ; s=s->texturechain)
				EmitWaterPolys (s);
			
			t->texturechain = NULL;
		}

	}

	if (r_wateralpha.value < 1.0) {
		glTexEnvf(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);

		glColor4f (1,1,1,1);
		glDisable (GL_BLEND);
	}

}

#endif

/*
================
DrawTextureChains
================
*/
void DrawTextureChains (void)
{
	int		i;
	msurface_t	*s;
	texture_t	*t;

	if (!gl_texsort.value) {
		GL_DisableMultitexture();

		if (skychain) {
			R_DrawSkyChain(skychain);
			skychain = NULL;
		}

		return;
	} 

	for (i=0 ; i<cl.worldmodel->numtextures ; i++)
	{
		t = cl.worldmodel->textures[i];
		if (!t)
			continue;
		s = t->texturechain;
		if (!s)
			continue;
		if (i == skytexturenum)
			R_DrawSkyChain (s);
		else if (i == mirrortexturenum && r_mirroralpha.value != 1.0)
		{
			R_MirrorChain (s);
			continue;
		}
		else
		{
			if ((s->flags & SURF_DRAWTURB) && r_wateralpha.value != 1.0)
				continue;	// draw translucent water later
			for ( ; s ; s=s->texturechain)
				R_RenderBrushPoly (s);
		}

		t->texturechain = NULL;
	}
}

/*
=================
R_DrawGlass

Quake II's see-through faces, unlit as it has them, over what's drawn
already.  They hide nothing drawn after them.
=================
*/
static void BeginGlass (void)
{
	GL_DisableMultitexture ();
	GLSL_Disable ();
	glEnable (GL_BLEND);
	glBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	glDepthMask (GL_FALSE);
	glTexEnvf (GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
}

static void DrawGlassFace (msurface_t *s)
{
	glpoly_t	*p;

	GL_Bind (R_TextureAnimation (s->texinfo->texture)->gl_texturenum);
	glColor4f (1, 1, 1, s->texinfo->flags & TEX_THIRD ? 0.33f : 0.66f);
	for (p=s->polys ; p ; p=p->next)
		DrawGLPoly (p);
}

static void EndGlass (void)
{
	glColor4f (1, 1, 1, 1);
	glTexEnvf (GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
	glDepthMask (GL_TRUE);
	glDisable (GL_BLEND);
}

void R_DrawGlass (void)
{
	msurface_t	*s;

	if (!glasschain)
		return;
	currententity = &cl_entities[0];
	glLoadMatrixf (r_world_matrix);
	BeginGlass ();
	for (s=glasschain ; s ; s=s->texturechain)
		DrawGlassFace (s);
	EndGlass ();
	glasschain = NULL;
}

static qboolean BrushFaceVisible (msurface_t *surf)
{
	float dot = DotProduct (modelorg, surf->plane->normal) - surf->plane->dist;

	return surf->flags & SURF_PLANEBACK ? dot < -BACKFACE_EPSILON : dot > BACKFACE_EPSILON;
}

typedef struct
{
	msurface_t	*surf;
	float		depth;
} brush_face_t;

static int CompareBrushFaceDepth (const void *a, const void *b)
{
	const brush_face_t *fa = a, *fb = b;

	if (fa->depth > fb->depth)
		return -1;
	if (fa->depth < fb->depth)
		return 1;
	return (fa->surf > fb->surf) - (fa->surf < fb->surf);
}

static qboolean DrawTranslucentLiquidBrush (msurface_t *first, int count)
{
	static brush_face_t *faces;
	static int capacity;
	brush_face_t *grown;
	msurface_t	*surf;
	glpoly_t	*p;
	float		matrix[16], depth, *v;
	int			i, j, n, verts;

	if (r_entalpha >= 1 || gl_texsort.value || !ENHANCED (r_liquids))
		return false;
	for (i=0 ; i<count ; i++)
		if ((first[i].flags & SURF_DRAWTURB) && BrushFaceVisible (first + i))
			break;
	if (i == count)
		return false;

	// These faces blend without writing depth. Sort the visible liquid and
	// solid faces together so nearer glass is composited over the liquid.
	if (count > capacity)
	{
		grown = realloc (faces, count * sizeof(*faces));
		if (!grown)
			Sys_Error ("DrawTranslucentLiquidBrush: no memory for %i faces", count);
		faces = grown;
		capacity = count;
	}
	glGetFloatv (GL_MODELVIEW_MATRIX, matrix);
	for (i=n=0, surf=first ; i<count ; i++, surf++)
	{
		if (!BrushFaceVisible (surf))
			continue;
		depth = 0;
		verts = 0;
		for (p=surf->polys ; p ; p=p->next)
			for (j=0, v=p->verts[0] ; j<p->numverts ; j++, v+=VERTEXSIZE)
			{
				depth -= matrix[2] * v[0] + matrix[6] * v[1] + matrix[10] * v[2];
				verts++;
			}
		if (verts)
		{
			faces[n].surf = surf;
			faces[n++].depth = depth / verts;
		}
	}
	qsort (faces, n, sizeof(*faces), CompareBrushFaceDepth);
	for (i=0 ; i<n ; i++)
	{
		surf = faces[i].surf;
		if (!(surf->flags & SURF_DRAWTURB))
			R_DrawTranslucentBrushLiquids ();
		R_EntityAlphaBlend ();
		R_DrawSequentialPoly (surf);
	}
	R_DrawTranslucentBrushLiquids ();
	return true;
}

/*
=================
R_DrawBrushModel
=================
*/
void R_DrawBrushModel (entity_t *e)
{
	int			k;
	vec3_t		mins, maxs;
	int			i;
	msurface_t	*psurf;
	model_t		*clmodel;
	qboolean	rotated, tinted, glass = false;

	currententity = e;
	currenttexture = -1;

	clmodel = e->model;

	if (e->angles[0] || e->angles[1] || e->angles[2])
	{
		rotated = true;
		for (i=0 ; i<3 ; i++)
		{
			mins[i] = e->origin[i] - clmodel->radius;
			maxs[i] = e->origin[i] + clmodel->radius;
		}
	}
	else
	{
		rotated = false;
		VectorAdd (e->origin, clmodel->mins, mins);
		VectorAdd (e->origin, clmodel->maxs, maxs);
	}

	if (R_CullBox (mins, maxs))
		return;

	glColor3f (1,1,1);
	if (gl_texsort.value)		// only it chains the lightmaps
		memset (lightmap_polys, 0, sizeof(lightmap_polys));

	VectorSubtract (r_refdef.vieworg, e->origin, modelorg);
	if (rotated)
	{
		vec3_t	temp;
		vec3_t	forward, right, up;

		VectorCopy (modelorg, temp);
		AngleVectors (e->angles, forward, right, up);
		modelorg[0] = DotProduct (temp, forward);
		modelorg[1] = -DotProduct (temp, right);
		modelorg[2] = DotProduct (temp, up);
	}

	if (clmodel->quake3)
	{
		R_Quake3DrawMover (e);
		return;
	}
	psurf = &clmodel->surfaces[clmodel->firstmodelsurface];

// calculate dynamic lighting for bmodel if it's not an
// instanced model
	if (clmodel->firstmodelsurface != 0 && !gl_flashblend.value)
	{
		for (k=0 ; k<MAX_DLIGHTS ; k++)
		{
			dlight_t light;

			if ((cl_dlights[k].die < cl.time) ||
				(!cl_dlights[k].radius) || (r_flashshadowmask & (1<<k)))
				continue;

			light = cl_dlights[k];
			R_DlightOrigin (k, light.origin);
			R_MarkLights (&light, 1<<k,
				clmodel->nodes + clmodel->hulls[0].firstclipnode);
		}
	}

    glPushMatrix ();
e->angles[0] = -e->angles[0];	// stupid quake bug
	R_RotateForEntity (e);
e->angles[0] = -e->angles[0];	// stupid quake bug

	//
	// draw texture
	//
	tinted = GLSL_BrushFog (mins, maxs);
	worldpolys = R_WornBegin (true);
	if (!DrawTranslucentLiquidBrush (psurf, clmodel->nummodelsurfaces))
		for (i=0 ; i<clmodel->nummodelsurfaces ; i++, psurf++)
		{
			if (!BrushFaceVisible (psurf))
				continue;
			if ((psurf->flags & SURF_DRAWGLASS) && r_entalpha >= 1)
			{
				glass = true;
				continue;
			}
			R_EntityAlphaBlend ();
			if (gl_texsort.value)
				R_RenderBrushPoly (psurf);
			else
				R_DrawSequentialPoly (psurf);
		}
	R_EntityAlphaBlend ();
	R_DrawWornPartners (clmodel->surfaces + clmodel->firstmodelsurface, clmodel->nummodelsurfaces);
	R_WornEnd ();
	worldpolys = false;

	R_BlendLightmaps ();

	if (tinted)
		GLSL_EndBrushFog ();
	GLSL_Disable ();
	if (r_entalpha >= 1)
		R_ShadeQuake2 (NULL, 0, e);
	if (glass)
	{
		BeginGlass ();
		for (i=0, psurf=clmodel->surfaces+clmodel->firstmodelsurface ; i<clmodel->nummodelsurfaces ; i++, psurf++)
			if ((psurf->flags & SURF_DRAWGLASS) && BrushFaceVisible (psurf))
				DrawGlassFace (psurf);
		EndGlass ();
	}
	glPopMatrix ();
}

/*
=============================================================

	THE WORLD'S POLYGONS IN ONE BUFFER

	Each world surface's polygons but the liquids' (the liquid shader has
	its own), as triangles in one buffer on the GPU, laid out as the worn
	corners' meshes are (WORN_VERTEX: xyz, texture st, lightmap st and
	wear, normal), so the same pointers serve both; a surface's triangles
	are meshcount indices from meshfirst.  Made with the lightmaps, when
	the polygons' places in them are known.  The world's brush entities
	(*1, *2...) share its surfaces, so they're in it too; the models loaded
	from their own files (the ammo boxes) aren't.

=============================================================
*/

static PFNGLGENBUFFERSPROC			qglGenBuffers;
static PFNGLBINDBUFFERPROC			qglBindBuffer;
static PFNGLBUFFERDATAPROC			qglBufferData;
static PFNGLDELETEBUFFERSPROC		qglDeleteBuffers;
static PFNGLMULTIDRAWELEMENTSPROC	qglMultiDrawElements;

static GLuint		worldbuffers[2];	// the points, and the triangles
static float		*worldverts;		// kept: the worn corners' buffer begins with them (R_WorldPoints)
static GLuint		*worldtris;
static int			numworldverts, numworldindices;
static int			worldbuffergen;		// how many have been made, to know a copy of one current

// What casters gather to draw at once: ranges of the world's buffer, and
// of the worn corners' (counts in indices, offsets in bytes), each
// surface's joined onto the last where they run on
typedef struct
{
	int			n, nworn, nfences;
	GLsizei		*count, *worncount;
	const void	**offset, **wornoffset;
	msurface_t	**fences;
} castbatch_t;

static castbatch_t	castsphere, castwhole, castscratch;
static castbatch_t	*castinto;		// being gathered, or NULL: drawn as they come
static int			castsphereframe = -1, castwholeframe = -1;	// r_framecount they were gathered in, -1 none
static float		casteralpha = 1;

static void FreeCastBatch (castbatch_t *b)
{
	free (b->count);
	free (b->worncount);
	free (b->offset);
	free (b->wornoffset);
	free (b->fences);
	memset (b, 0, sizeof(*b));
}

static qboolean AllocCastBatch (castbatch_t *b, int size)
{
	b->count = malloc (size * sizeof(GLsizei));
	b->worncount = malloc (size * sizeof(GLsizei));
	b->offset = malloc (size * sizeof(void *));
	b->wornoffset = malloc (size * sizeof(void *));
	b->fences = malloc (size * sizeof(*b->fences));
	return b->count && b->worncount && b->offset && b->wornoffset && b->fences;
}

/*
================
BuildWorldBuffer

The world's polygons into the buffer, once its lightmaps are made
================
*/
static void BuildWorldBuffer (void)
{
	model_t		*m = cl.worldmodel;
	msurface_t	*s;
	glpoly_t	*p;
	float		*verts, *o, *v, *n, back[3];
	GLuint		*tris;
	int			i, j, k, numverts = 0, numindices = 0, base;

	if (!qglGenBuffers)
	{
		qglGenBuffers = SDL_GL_GetProcAddress ("glGenBuffers");
		qglBindBuffer = SDL_GL_GetProcAddress ("glBindBuffer");
		qglBufferData = SDL_GL_GetProcAddress ("glBufferData");
		qglDeleteBuffers = SDL_GL_GetProcAddress ("glDeleteBuffers");
		qglMultiDrawElements = SDL_GL_GetProcAddress ("glMultiDrawElements");
	}
	if (worldbuffers[0])
		qglDeleteBuffers (2, worldbuffers);
	worldbuffers[0] = worldbuffers[1] = 0;
	worldsurfs = NULL;
	numworldsurfs = 0;
	free (worldverts);
	free (worldtris);
	free (worldbounds);
	worldverts = NULL;
	worldtris = NULL;
	worldbounds = NULL;
	numworldverts = numworldindices = 0;
	worldbuffergen++;
	FreeCastBatch (&castsphere);
	FreeCastBatch (&castwhole);
	FreeCastBatch (&castscratch);
	castsphereframe = castwholeframe = -1;
	if (!m || !qglGenBuffers || !qglBindBuffer || !qglBufferData || !qglDeleteBuffers || !qglMultiDrawElements)
		return;

	for (i=0, s=m->surfaces ; i<m->numsurfaces ; i++, s++)
	{
		s->meshfirst = s->meshcount = 0;
		if (s->flags & (SURF_DRAWTURB | SURF_DRAWGLASS))
			continue;
		for (p=s->polys ; p ; p=p->next)
			if (p->numverts >= 3)
			{
				numverts += p->numverts;
				numindices += (p->numverts - 2) * 3;
			}
	}
	if (!numindices)
		return;
	verts = malloc (numverts * WORN_VERTEX * sizeof(float));
	tris = malloc (numindices * sizeof(GLuint));
	if (!verts || !tris)
		Sys_Error ("BuildWorldBuffer: out of memory");
	if (m->numsurfaces >= 8192)
		worldbounds = malloc ((size_t)m->numsurfaces * sizeof(*worldbounds));

	numverts = numindices = 0;
	for (i=0, s=m->surfaces ; i<m->numsurfaces ; i++, s++)
	{
		if (s->flags & (SURF_DRAWTURB | SURF_DRAWGLASS))
			continue;
		n = s->plane->normal;		// facing out, as SurfaceNormal gives it
		if (s->flags & SURF_PLANEBACK)
		{
			back[0] = -n[0];
			back[1] = -n[1];
			back[2] = -n[2];
			n = back;
		}
		s->meshfirst = numindices;
		if (worldbounds)
			for (k=0 ; k<3 ; k++)
			{
				worldbounds[i][0][k] = FLT_MAX;
				worldbounds[i][1][k] = -FLT_MAX;
			}
		for (p=s->polys ; p ; p=p->next)
		{
			if (p->numverts < 3)
				continue;
			base = numverts;
			for (j=0, v=p->verts[0] ; j<p->numverts ; j++, v+=VERTEXSIZE)
			{
				o = verts + numverts++ * WORN_VERTEX;
				VectorCopy (v, o);
				o[3] = v[3];
				o[4] = v[4];
				o[5] = v[5];
				o[6] = v[6];
				o[7] = 0;			// no wear
				o[8] = n[0];
				o[9] = n[1];
				o[10] = n[2];
				if (worldbounds)
					for (k=0 ; k<3 ; k++)
					{
						if (v[k] < worldbounds[i][0][k])
							worldbounds[i][0][k] = v[k];
						if (v[k] > worldbounds[i][1][k])
							worldbounds[i][1][k] = v[k];
					}
			}
			for (j=2 ; j<p->numverts ; j++)
			{	// a fan, as GL_POLYGON draws it
				tris[numindices++] = base;
				tris[numindices++] = base + j - 1;
				tris[numindices++] = base + j;
			}
		}
		s->meshcount = numindices - s->meshfirst;
	}

	qglGenBuffers (2, worldbuffers);
	qglBindBuffer (GL_ARRAY_BUFFER, worldbuffers[0]);
	qglBufferData (GL_ARRAY_BUFFER, numverts * WORN_VERTEX * sizeof(float), verts, GL_STATIC_DRAW);
	qglBindBuffer (GL_ARRAY_BUFFER, 0);
	qglBindBuffer (GL_ELEMENT_ARRAY_BUFFER, worldbuffers[1]);
	qglBufferData (GL_ELEMENT_ARRAY_BUFFER, numindices * sizeof(GLuint), tris, GL_STATIC_DRAW);
	qglBindBuffer (GL_ELEMENT_ARRAY_BUFFER, 0);
	worldverts = verts;
	worldtris = tris;
	numworldverts = numverts;
	numworldindices = numindices;

	// a gathering holds each surface at most once
	if (!AllocCastBatch (&castsphere, m->numsurfaces) || !AllocCastBatch (&castwhole, m->numsurfaces)
		|| !AllocCastBatch (&castscratch, m->numsurfaces))
		Sys_Error ("BuildWorldBuffer: out of memory");
	worldsurfs = m->surfaces;
	numworldsurfs = m->numsurfaces;
	Con_DPrintf ("the world's buffer: %i points, %i triangles\n", numverts, numindices / 3);
}

/*
================
R_WorldPoints

The world buffer's points and triangles, which the worn corners' buffer
begins with (gl_relief.c), so the world pass draws the world's polygons
and its worn corners from one; and which world buffer they are, 0 for
none
================
*/
int R_WorldPoints (float **verts, int *numverts, GLuint **tris, int *numindices)
{
	*verts = worldverts;
	*numverts = numworldverts;
	*tris = worldtris;
	*numindices = numworldindices;
	return worldsurfs ? worldbuffergen : 0;
}

/*
================
R_BindWorldBuffer

The world buffer bound for drawing, where it's of this world (R_WornBegin,
with no worn corners); the generation of world buffer, 0 for none
================
*/
int R_BindWorldBuffer (void)
{
	if (!worldsurfs || !cl.worldmodel || worldsurfs != cl.worldmodel->surfaces)
		return 0;
	qglBindBuffer (GL_ARRAY_BUFFER, worldbuffers[0]);
	qglBindBuffer (GL_ELEMENT_ARRAY_BUFFER, worldbuffers[1]);
	return worldbuffergen;
}

// the generation of the world buffer that's of this world, 0 for none
int R_WorldBufferGen (void)
{
	if (!worldsurfs || !cl.worldmodel || worldsurfs != cl.worldmodel->surfaces)
		return 0;
	return worldbuffergen;
}

/*
=============================================================

	SHADOW CASTERS (gl_shadow.c)

	Bare polygons: the world within reach of a light, which blocks it as
	the enhanced bake's traces do (liquids don't), and brush entities,
	which the bake never saw.  The world's surfaces are gathered and drawn
	from its buffer in a call or two (CastBegin, CastEnd); a model of its
	own file's are drawn as they come.

=============================================================
*/

// a range onto a gathering, joined onto the last where it runs on
static void CastRange (int *n, GLsizei *count, const void **offset, int first, int indices)
{
	const byte	*at = (const byte *)NULL + first * sizeof(GLuint);

	if (*n && (const byte *)offset[*n-1] + count[*n-1] * sizeof(GLuint) == at)
	{
		count[*n-1] += indices;
		return;
	}
	count[*n] = indices;
	offset[*n] = at;
	(*n)++;
}

static void DrawFenceCaster (msurface_t *surf, int frame)
{
	glpoly_t	*p;
	float		*v;
	int			i;

	GLSL_BindShadowMask (TextureAnimation (surf->texinfo->texture, frame)->gl_texturenum);
	GLSL_SetShadowCutout (true, casteralpha);
	for (p=surf->polys ; p ; p=p->next)
	{
		glBegin (GL_POLYGON);
		for (i=0, v=p->verts[0] ; i<p->numverts ; i++, v+=VERTEXSIZE)
		{
			glTexCoord2fv (v + 3);
			glVertex3fv (v);
		}
		glEnd ();
	}
	GLSL_SetShadowCutout (false, casteralpha);
}

static qboolean DrawCasterSurfaces (msurface_t *surf, int count, vec3_t origin, float radius, qboolean nosky, int frame)
{
	castbatch_t	*b = castinto;
	glpoly_t	*p;
	float		*v, dist;
	int			i, j, first, indices;
	qboolean	animated = false;

	for (i=0 ; i<count ; i++, surf++)
	{
		if (surf->flags & (SURF_DRAWTURB | SURF_DRAWGLASS))
			continue;		// light comes through glass
		if (nosky && (surf->flags & SURF_DRAWSKY))
			continue;		// sunlight comes through the sky
		if (origin)
		{
			dist = DotProduct (origin, surf->plane->normal) - surf->plane->dist;
			if (dist > radius || dist < -radius)
				continue;
		}
		if (surf->texinfo->texture->fence)
		{
			animated |= surf->texinfo->texture->anim_total > TEXTURE_ANIM_CYCLE;
			if (b && surf >= worldsurfs && surf < worldsurfs + numworldsurfs)
				b->fences[b->nfences++] = surf;
			else
				DrawFenceCaster (surf, frame);
			continue;
		}
		if (b && surf >= worldsurfs && surf < worldsurfs + numworldsurfs)
		{	// the world's: gathered
			if (surf->worn)
			{
				if (R_WornRange (surf, false, &first, &indices))
					CastRange (&b->nworn, b->worncount, b->wornoffset, first, indices);
			}
			else if (surf->meshcount)
				CastRange (&b->n, b->count, b->offset, surf->meshfirst, surf->meshcount);
			continue;
		}
		if (surf->worn)
		{
			R_WornBegin (false);
			R_DrawWornMesh (surf, false);		// where its corners are worn round
			R_WornEnd ();
			continue;
		}
		for (p=surf->polys ; p ; p=p->next)
		{
			glBegin (GL_POLYGON);
			for (j=0, v=p->verts[0] ; j<p->numverts ; j++, v+=VERTEXSIZE)
				glVertex3fv (v);
			glEnd ();
		}
	}
	return animated;
}

// what's gathered, drawn: the world's buffer's in one call, the worn
// corners' in another
static void DrawCastBatch (castbatch_t *b, int frame)
{
	int i;

	if (b->n)
	{
		qglBindBuffer (GL_ARRAY_BUFFER, worldbuffers[0]);
		qglBindBuffer (GL_ELEMENT_ARRAY_BUFFER, worldbuffers[1]);
		glEnableClientState (GL_VERTEX_ARRAY);
		glVertexPointer (3, GL_FLOAT, WORN_VERTEX * sizeof(float), (void *)0);
		qglMultiDrawElements (GL_TRIANGLES, b->count, GL_UNSIGNED_INT, (const void *const *)b->offset, b->n);
		glDisableClientState (GL_VERTEX_ARRAY);
		qglBindBuffer (GL_ARRAY_BUFFER, 0);
		qglBindBuffer (GL_ELEMENT_ARRAY_BUFFER, 0);
	}
	if (b->nworn)
	{
		R_WornBegin (false);
		qglMultiDrawElements (GL_TRIANGLES, b->worncount, GL_UNSIGNED_INT, (const void *const *)b->wornoffset, b->nworn);
		R_WornEnd ();
	}
	for (i=0 ; i<b->nfences ; i++)
		DrawFenceCaster (b->fences[i], frame);
}

// gathering into b; false where there's no buffer for this world, and
// they're drawn as they come
static qboolean CastBegin (castbatch_t *b)
{
	castinto = NULL;
	if (!worldsurfs || !cl.worldmodel || worldsurfs != cl.worldmodel->surfaces)
		return false;
	b->n = b->nworn = b->nfences = 0;
	castinto = b;
	return true;
}

static void CastEnd (castbatch_t *b, qboolean gathered, int frame)
{
	castinto = NULL;
	if (gathered)
		DrawCastBatch (b, frame);
}

/*
================
R_DrawWorldCaster

The whole world near a light, for its static cube: gathered for its first
face and drawn again for the other five, which see the same surfaces
================
*/
qboolean R_DrawWorldCaster (vec3_t origin, float radius, qboolean nosky)
{
	model_t			*m = cl.worldmodel;
	static vec3_t	lastorigin;
	static float	lastradius;
	static qboolean	lastnosky, animated;
	qboolean		gathered;

	if (R_Quake3World ())
	{
		R_Quake3CastWorld (origin, radius);
		return false;
	}
	if (castwholeframe == r_framecount && VectorCompare (origin, lastorigin) && radius == lastradius && nosky == lastnosky)
	{
		DrawCastBatch (&castwhole, 0);
		return animated;
	}
	gathered = CastBegin (&castwhole);
	animated = DrawCasterSurfaces (m->surfaces + m->firstmodelsurface, m->nummodelsurfaces, origin, radius, nosky, 0);
	CastEnd (&castwhole, gathered, 0);
	castwholeframe = gathered ? r_framecount : -1;
	VectorCopy (origin, lastorigin);
	lastradius = radius;
	lastnosky = nosky;
	return animated;
}

/*
================
R_DrawWorldRegion

The world, without its sky, within a square across the sun's direction
(axes u and v, centred at cu, cv, half wide): the BSP's nodes cull
what's outside, and each surface belongs to exactly one node
================
*/
static qboolean DrawRegionNode (mnode_t *node, vec3_t u, vec3_t v, float cu, float cv, float half)
{
	vec3_t	c, e;
	float	pc, pe;
	int		k;
	qboolean	animated;

	if (node->contents < 0)
		return false;	// a leaf: its surfaces are its nodes'
	for (k=0 ; k<3 ; k++)
	{
		c[k] = 0.5f * (node->minmaxs[k] + node->minmaxs[k+3]);
		e[k] = 0.5f * (node->minmaxs[k+3] - node->minmaxs[k]);
	}
	pc = DotProduct (c, u);
	pe = fabs (u[0]) * e[0] + fabs (u[1]) * e[1] + fabs (u[2]) * e[2];
	if (pc + pe < cu - half || pc - pe > cu + half)
		return false;
	pc = DotProduct (c, v);
	pe = fabs (v[0]) * e[0] + fabs (v[1]) * e[1] + fabs (v[2]) * e[2];
	if (pc + pe < cv - half || pc - pe > cv + half)
		return false;

	animated = DrawCasterSurfaces (cl.worldmodel->surfaces + node->firstsurface, node->numsurfaces, NULL, 0, true, 0);
	animated |= DrawRegionNode (node->children[0], u, v, cu, cv, half);
	animated |= DrawRegionNode (node->children[1], u, v, cu, cv, half);
	return animated;
}

qboolean R_DrawWorldRegion (vec3_t u, vec3_t v, float cu, float cv, float half)
{
	qboolean	gathered, animated;

	if (R_Quake3World ())
	{
		R_Quake3CastWorld (NULL, 0);
		return false;
	}
	gathered = CastBegin (&castscratch);
	animated = DrawRegionNode (cl.worldmodel->nodes, u, v, cu, cv, half);

	CastEnd (&castscratch, gathered, 0);
	return animated;
}

/*
================
R_DrawWorldSphere

The world within reach of a point, sky and all (it blocks light from
inside the map), through the BSP's nodes
================
*/
static void DrawSphereNode (mnode_t *node, vec3_t origin, float radius)
{
	int		k;

	if (node->contents < 0)
		return;
	for (k=0 ; k<3 ; k++)
		if (origin[k] < node->minmaxs[k] - radius || origin[k] > node->minmaxs[k+3] + radius)
			return;
	DrawCasterSurfaces (cl.worldmodel->surfaces + node->firstsurface, node->numsurfaces, origin, radius, false, 0);
	DrawSphereNode (node->children[0], origin, radius);
	DrawSphereNode (node->children[1], origin, radius);
}

// gathered for a light's first face and drawn again for the other five,
// which see the same surfaces
void R_DrawWorldSphere (vec3_t origin, float radius)
{
	static vec3_t	lastorigin;
	static float	lastradius;
	qboolean		gathered;

	if (R_Quake3World ())
	{
		R_Quake3CastWorld (origin, radius);
		return;
	}
	if (castsphereframe == r_framecount && VectorCompare (origin, lastorigin) && radius == lastradius)
	{
		DrawCastBatch (&castsphere, 0);
		return;
	}
	gathered = CastBegin (&castsphere);
	DrawSphereNode (cl.worldmodel->nodes, origin, radius);
	CastEnd (&castsphere, gathered, 0);
	castsphereframe = gathered ? r_framecount : -1;
	VectorCopy (origin, lastorigin);
	lastradius = radius;
}

void R_DrawBrushCaster (entity_t *e)
{
	model_t		*m = e->model;
	qboolean	gathered;

	if (m->quake3)
	{
		R_Quake3CastMover (e);
		return;
	}
	if (!m->nummodelsurfaces)
		return;
	casteralpha = ENTALPHA_DECODE (e->alpha);
	if (casteralpha < 1)
		GLSL_SetShadowCutout (false, casteralpha);
	glPushMatrix ();
e->angles[0] = -e->angles[0];	// stupid quake bug
	R_RotateForEntity (e);
e->angles[0] = -e->angles[0];	// stupid quake bug
	gathered = CastBegin (&castscratch);
	DrawCasterSurfaces (m->surfaces + m->firstmodelsurface, m->nummodelsurfaces, NULL, 0, false, e->frame);
	CastEnd (&castscratch, gathered, e->frame);
	glPopMatrix ();
	if (casteralpha < 1)
		GLSL_SetShadowCutout (false, 1);
	casteralpha = 1;
}

/*
=============================================================

	A PLACE PICTURED (gl_teleport.c)

	The world from a point as the map's own light shows it: what's in
	sight of the point's leaf and faces it, and the brush entities where
	they start, lit through the picture shader; the sky and the liquids as
	Quake drew them.  Nothing that moves, and none of the lights that come
	and go.

=============================================================
*/

static byte	*picturemarks;		// per world surface: in sight this time
static int	numpicturemarks;

static qboolean Faces (msurface_t *s, vec3_t eye)
{
	float	dot = DotProduct (eye, s->plane->normal) - s->plane->dist;

	return (s->flags & SURF_PLANEBACK) ? dot < -BACKFACE_EPSILON : dot > BACKFACE_EPSILON;
}

// sky and liquids false: the lightmapped surfaces, through the picture
// shader; true: the rest, as Quake drew them
static void PictureSurfaces (msurface_t *s, int count, vec3_t eye, byte *marks, qboolean warped)
{
	texture_t	*t;
	glpoly_t	*p;
	float		*v;
	int			i, j;

	for (i=0 ; i<count ; i++, s++)
	{
		if ((marks && !marks[i]) || !Faces (s, eye) || (s->flags & SURF_DRAWGLASS))
			continue;
		if (!(s->flags & (SURF_DRAWSKY | SURF_DRAWTURB)) != !warped)
			continue;
		if (s->flags & SURF_DRAWSKY)
		{
			EmitBothSkyLayers (s);
			continue;
		}
		t = R_TextureAnimation (s->texinfo->texture);
		if (s->flags & SURF_DRAWTURB)
		{
			GL_Bind (t->gl_texturenum);
			EmitWaterPolys (s);
			continue;
		}
		GL_SelectTexture (TEXTURE0_SGIS);
		GL_Bind (t->gl_texturenum);
		GL_EnableMultitexture ();
		GL_Bind (lightmap_textures + s->lightmaptexturenum);
		FreshenLightmap (s);
		if (lightmap_modified[s->lightmaptexturenum])
			R_UploadLightmap (s->lightmaptexturenum);
		GLSL_SetPictureSurface (t->width, t->height, R_LitTexture (s->lightmaptexturenum), t->fence);
		for (p=s->polys ; p ; p=p->next)
		{
			glBegin (GL_POLYGON);
			for (j=0, v=p->verts[0] ; j<p->numverts ; j++, v+=VERTEXSIZE)
			{
				qglMTexCoord2fSGIS (TEXTURE0_SGIS, v[3], v[4]);
				qglMTexCoord2fSGIS (TEXTURE1_SGIS, v[5], v[6]);
				glVertex3fv (v);
			}
			glEnd ();
		}
	}
}

// the brush entities where the server says they start (triggers it sends
// as nothing), each drawn as its own surfaces are
static void PictureEntities (vec3_t eye, qboolean warped)
{
	static entity_t	e;
	entity_state_t	*base;
	model_t			*m;
	vec3_t			local, temp, forward, right, up;
	int				i;

	for (i=1 ; i<MAX_EDICTS ; i++)
	{
		base = &cl_entities[i].baseline;
		if (!base->modelindex || base->modelindex >= MAX_MODELS)
			continue;
		m = cl.model_precache[base->modelindex];
		if (!m || m->type != mod_brush || m->name[0] != '*' || !m->nummodelsurfaces)
			continue;
		memset (&e, 0, sizeof(e));
		e.model = m;
		e.frame = base->frame;
		VectorCopy (base->origin, e.origin);
		VectorCopy (base->angles, e.angles);
		currententity = &e;
		VectorSubtract (eye, e.origin, local);
		if (e.angles[0] || e.angles[1] || e.angles[2])
		{	// the eye in the entity's own axes
			AngleVectors (e.angles, forward, right, up);
			VectorCopy (local, temp);
			local[0] = DotProduct (temp, forward);
			local[1] = -DotProduct (temp, right);
			local[2] = DotProduct (temp, up);
		}
		glPushMatrix ();
		e.angles[0] = -e.angles[0];	// as R_DrawBrushModel turns them
		R_RotateForEntity (&e);
		e.angles[0] = -e.angles[0];
		PictureSurfaces (m->surfaces + m->firstmodelsurface, m->nummodelsurfaces, local, NULL, warped);
		glPopMatrix ();
	}
}

void R_DrawPicture (vec3_t eye)
{
	model_t		*w = cl.worldmodel;
	mleaf_t		*leaf;
	msurface_t	**mark;
	byte		*vis;
	vec3_t		origin;
	int			i, j;

	if (numpicturemarks < w->numsurfaces)
	{
		free (picturemarks);
		picturemarks = malloc (w->numsurfaces);
		numpicturemarks = picturemarks ? w->numsurfaces : 0;
		if (!picturemarks)
			return;
	}
	memset (picturemarks, 0, w->numsurfaces);
	leaf = Mod_PointInLeaf (eye, w);
	vis = Mod_LeafPVS (leaf, w);
	for (i=0 ; i<w->numleafs ; i++)
	{
		if (!(vis[i>>3] & (1<<(i&7))) && &w->leafs[i+1] != leaf)
			continue;
		mark = w->leafs[i+1].firstmarksurface;
		for (j=0 ; j<w->leafs[i+1].nummarksurfaces ; j++)
			picturemarks[mark[j] - w->surfaces] = 1;
	}

	// the sky's drawn as seen from here
	VectorCopy (r_origin, origin);
	VectorCopy (eye, r_origin);

	glColor4f (1, 1, 1, 1);
	currententity = &r_worldentity;
	GLSL_UsePicture ();
	PictureSurfaces (w->surfaces + w->firstmodelsurface, w->nummodelsurfaces, eye, picturemarks + w->firstmodelsurface, false);
	PictureEntities (eye, false);
	GLSL_Disable ();
	GL_DisableMultitexture ();
	glTexEnvf (GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
	currententity = &r_worldentity;
	PictureSurfaces (w->surfaces + w->firstmodelsurface, w->nummodelsurfaces, eye, picturemarks + w->firstmodelsurface, true);
	PictureEntities (eye, true);
	currententity = &r_worldentity;

	VectorCopy (origin, r_origin);
}

/*
=============================================================

	WORLD MODEL

=============================================================
*/

/*
================
R_RecursiveWorldNode
================
*/
void R_RecursiveWorldNode (mnode_t *node)
{
	int			i, c, side, *pindex;
	vec3_t		acceptpt, rejectpt;
	mplane_t	*plane;
	msurface_t	*surf, **mark;
	mleaf_t		*pleaf;
	double		d, dot;
	vec3_t		mins, maxs;

	if (node->contents == CONTENTS_SOLID)
		return;		// solid

	if (node->visframe != r_visframecount)
		return;
	if (R_CullBox (node->minmaxs, node->minmaxs+3))
		return;
	
// if a leaf node, draw stuff
	if (node->contents < 0)
	{
		pleaf = (mleaf_t *)node;

		mark = pleaf->firstmarksurface;
		c = pleaf->nummarksurfaces;

		if (c)
		{
			do
			{
				(*mark)->visframe = r_framecount;
				mark++;
			} while (--c);
		}

	// deal with model fragments in this leaf
		if (pleaf->efrags)
			R_StoreEfrags (&pleaf->efrags);

		return;
	}

// node is just a decision point, so go down the apropriate sides

// find which side of the node we are on
	plane = node->plane;

	switch (plane->type)
	{
	case PLANE_X:
		dot = modelorg[0] - plane->dist;
		break;
	case PLANE_Y:
		dot = modelorg[1] - plane->dist;
		break;
	case PLANE_Z:
		dot = modelorg[2] - plane->dist;
		break;
	default:
		dot = DotProduct (modelorg, plane->normal) - plane->dist;
		break;
	}

	if (dot >= 0)
		side = 0;
	else
		side = 1;

// recurse down the children, front side first
	R_RecursiveWorldNode (node->children[side]);

// draw stuff
	c = node->numsurfaces;

	if (c)
	{
		surf = cl.worldmodel->surfaces + node->firstsurface;

		if (dot < 0 -BACKFACE_EPSILON)
			side = SURF_PLANEBACK;
		else if (dot > BACKFACE_EPSILON)
			side = 0;
		{
			for ( ; c ; c--, surf++)
			{
				if (surf->visframe != r_framecount)
					continue;

				// don't backface underwater surfaces, because they warp
				if ( !(surf->flags & SURF_UNDERWATER) && ( (dot < 0) ^ !!(surf->flags & SURF_PLANEBACK)) )
					continue;		// wrong side
				if (worldbounds && surf->meshcount && !surf->worn && !(surf->flags & SURF_UNDERWATER)
					&& R_CullBox (worldbounds[surf - worldsurfs][0], worldbounds[surf - worldsurfs][1]))
					continue;

				if (surf->flags & SURF_DRAWGLASS)
				{
					surf->texturechain = glasschain;
					glasschain = surf;
				}
				// if sorting by texture, just store it out
				else if (gl_texsort.value)
				{
					if (!mirror
					|| surf->texinfo->texture != cl.worldmodel->textures[mirrortexturenum])
					{
						surf->texturechain = surf->texinfo->texture->texturechain;
						surf->texinfo->texture->texturechain = surf;
					}
				} else if (surf->flags & SURF_DRAWSKY) {
					surf->texturechain = skychain;
					skychain = surf;
				} else if (surf->flags & SURF_DRAWTURB) {
					surf->texturechain = waterchain;
					waterchain = surf;
				} else if (numworlddrawn < maxworlddrawn)
					worlddrawn[numworlddrawn++] = surf;		// drawn once all their lightmaps are sent
				else
					R_DrawSequentialPoly (surf);

			}
		}

	}

// recurse down the back side
	R_RecursiveWorldNode (node->children[!side]);
}



// Preserve the BSP's front-to-back order. Consecutive dry faces may use
// one draw when their texture, plane, lightmap, and shader state agree.
static qboolean WorldBatchable (msurface_t *s)
{
	return s->meshcount && !s->worn && !(s->flags & SURF_UNDERWATER)
		&& R_SurfaceWaterline (s) == NO_WATERLINE;
}

static void R_DrawWorldBatches (void)
{
	int i, j, n;
	GLsizei count[64];
	const void *offset[64];
	msurface_t *a, *b;

	for (i=0 ; i<numworlddrawn ; i=j)
	{
		a = worlddrawn[i];
		j = i + 1;
		if (!worldpolys || !worldbounds || !WorldBatchable (a))
		{
			R_DrawSequentialPoly (a);
			continue;
		}
		n = 0;
		CastRange (&n, count, offset, a->meshfirst, a->meshcount);
		for ( ; j<numworlddrawn && n<64 ; j++)
		{
			b = worlddrawn[j];
			if (a->texinfo->texture != b->texinfo->texture || a->lightmaptexturenum != b->lightmaptexturenum
				|| a->plane != b->plane || ((a->flags ^ b->flags) & SURF_PLANEBACK)
				|| !WorldBatchable (b) || !GLSL_SameWorldLighting (a, b))
				break;
			CastRange (&n, count, offset, b->meshfirst, b->meshcount);
		}
		UseShadedSurface (a);
		if (n == 1)
			glDrawElements (GL_TRIANGLES, count[0], GL_UNSIGNED_INT, offset[0]);
		else
			qglMultiDrawElements (GL_TRIANGLES, count, GL_UNSIGNED_INT, offset, n);
	}
}

/*
=============
FreshenWornPartners

The faces across the worn corners of the world's in sight, which may draw
their halves of the roundings after it (R_DrawWornPartners): their
lightmaps freshened with the world's, so that every block changed is sent
before anything is drawn from it.  Each surface's once a frame (wornfresh)
=============
*/
static void FreshenWornPartners (void)
{
	msurface_t	*surfs = cl.worldmodel->surfaces, *s;
	wornmesh_t	*w;
	int			i, k, n;

	if (maxwornfresh < cl.worldmodel->numsurfaces)
	{
		free (wornfresh);
		wornfresh = calloc (cl.worldmodel->numsurfaces, sizeof(*wornfresh));
		maxwornfresh = wornfresh ? cl.worldmodel->numsurfaces : 0;
	}
	if (!maxwornfresh)
		return;
	for (i=0 ; i<numworlddrawn ; i++)
		wornfresh[worlddrawn[i] - surfs] = r_framecount;		// freshened already
	for (i=0 ; i<numworlddrawn ; i++)
	{
		if (!(w = worlddrawn[i]->worn))
			continue;
		for (k=0 ; k<w->numpartners ; k++)
		{
			s = w->partners[k];
			n = s - surfs;
			if (wornfresh[n] == r_framecount || !s->worn || (s->flags & (SURF_DRAWSKY | SURF_DRAWTURB)))
				continue;
			wornfresh[n] = r_framecount;
			FreshenLightmap (s);
		}
	}
}

/*
=============
R_DrawWorld
=============
*/
void R_DrawWorld (void)
{
	entity_t	ent;
	int			i;
	qboolean	texel;

	if (R_Quake3World ())
	{
		R_Quake3DrawWorld ();
		return;
	}
	memset (&ent, 0, sizeof(ent));
	ent.model = cl.worldmodel;

	VectorCopy (r_refdef.vieworg, modelorg);

	currententity = &ent;
	currenttexture = -1;
	glasschain = NULL;

	glColor3f (1,1,1);
	if (gl_texsort.value)		// only it chains the lightmaps
		memset (lightmap_polys, 0, sizeof(lightmap_polys));
#ifdef QUAKE2
	R_ClearSkyBox ();
#endif

	// lighting is done by the shaders in R_DrawSequentialPoly; the sorted
	// fixed-function path can't overbright or keep fullbrights
	if (gl_texsort.value)
		Cvar_SetValue ("gl_texsort", 0);

	if (maxworlddrawn < cl.worldmodel->numsurfaces)
	{
		free (worlddrawn);
		worlddrawn = malloc (2 * (size_t)cl.worldmodel->numsurfaces * sizeof(*worlddrawn));
		maxworlddrawn = worlddrawn ? cl.worldmodel->numsurfaces : 0;
		lightmap_updates = worlddrawn ? worlddrawn + maxworlddrawn : NULL;
	}
	numworlddrawn = 0;

	worldpolys = R_WornBegin (true);
	R_RecursiveWorldNode (cl.worldmodel->nodes);
	// what's in sight: its lightmaps freshened, every block changed sent at
	// once, then drawn as it came
	numlightmap_updates = 0;
	defer_lightmaps = true;
	for (i=0 ; i<numworlddrawn ; i++)
		R_RenderDynamicLightmaps (worlddrawn[i]);	// (no sky or liquid: they're chained)
	FreshenWornPartners ();
	defer_lightmaps = false;
	R_FinishLightmapUpdates ();
	R_UploadLightmaps ();
	lightmapsfresh = true;
	// each texel's light worked out once (gl_texel.c): those surfaces drawn
	// first, taking it from there (worn corners' roundings, off the face's
	// plane, lighting each pixel in the same draw), then the rest lighting
	// each pixel
	texel = R_TexelFrame (worlddrawn, numworlddrawn, worldpolys);
	R_GpuStampTexels ();
	if (texel)
	{
		for (i=0 ; i<numworlddrawn ; i++)
			if (R_TexelPlaced (worlddrawn[i]))
				R_DrawSequentialPoly (worlddrawn[i]);
		GLSL_TexelWorld (false, 0);
	}
	if (!texel)
		R_DrawWorldBatches ();
	else
		for (i=0 ; i<numworlddrawn ; i++)
			if (!R_TexelPlaced (worlddrawn[i]))
				R_DrawSequentialPoly (worlddrawn[i]);
	lightmapsfresh = false;
	R_ShadeQuake2 (worlddrawn, numworlddrawn, NULL);
	R_DrawWornPartners (cl.worldmodel->surfaces + cl.worldmodel->firstmodelsurface, cl.worldmodel->nummodelsurfaces);
	R_WornEnd ();
	worldpolys = false;
	GLSL_Disable ();

	DrawTextureChains ();

	R_BlendLightmaps ();

#ifdef QUAKE2
	R_DrawSkyBox ();
#endif
}


/*
===============
R_MarkLeaves
===============
*/
void R_MarkLeaves (void)
{
	byte	*vis;
	mnode_t	*node;
	int		i;
	static byte	solid[MAX_MAP_LEAFS/8];
	static qboolean	liquidvis;

	if (r_oldviewleaf == r_viewleaf && !r_novis.value && liquidvis == (ENHANCED (r_liquids) != 0))
		return;
	liquidvis = ENHANCED (r_liquids) != 0;
	
	if (mirror)
		return;

	r_visframecount++;
	r_oldviewleaf = r_viewleaf;

	if (r_novis.value)
	{
		vis = solid;
		memset (solid, 0xff, (cl.worldmodel->numleafs+7)>>3);
	}
	else
	{
		vis = solid;
		memcpy (solid, Mod_LeafPVS (r_viewleaf, cl.worldmodel), (cl.worldmodel->numleafs+7)>>3);
		if (liquidvis)		// liquids are seen through: what's across them too
			Mod_AddLiquidPVS (cl.worldmodel, solid);
	}

	for (i=0 ; i<cl.worldmodel->numleafs ; i++)
	{
		if (vis[i>>3] & (1<<(i&7)))
		{
			node = (mnode_t *)&cl.worldmodel->leafs[i+1];
			do
			{
				if (node->visframe == r_visframecount)
					break;
				node->visframe = r_visframecount;
				node = node->parent;
			} while (node);
		}
	}
}



/*
=============================================================================

  LIGHTMAP ALLOCATION

=============================================================================
*/

// room in lightmaps and litmaps for blocks 0 to blocks-1
static void GrowLightmaps (int blocks)
{
	int		room = lightmapsroom ? lightmapsroom : 64;
	float	*l;
	byte	*c;

	if (blocks <= lightmapsroom)
		return;
	while (room < blocks)
		room *= 2;
	if (room > MAX_LIGHTMAPS)
		room = MAX_LIGHTMAPS;
	l = realloc (lightmaps, (size_t)room * BLOCK_WIDTH*BLOCK_HEIGHT*4 * sizeof(float));
	c = realloc (litmaps, (size_t)room * BLOCK_WIDTH*BLOCK_HEIGHT*4);
	if (!l || !c)
		Sys_Error ("GrowLightmaps: no memory for %i lightmap blocks", room);
	memset (l + (size_t)lightmapsroom * BLOCK_WIDTH*BLOCK_HEIGHT*4, 0, (size_t)(room - lightmapsroom) * BLOCK_WIDTH*BLOCK_HEIGHT*4 * sizeof(float));
	memset (c + (size_t)lightmapsroom * BLOCK_WIDTH*BLOCK_HEIGHT*4, 0, (size_t)(room - lightmapsroom) * BLOCK_WIDTH*BLOCK_HEIGHT*4);
	lightmaps = l;
	litmaps = c;
	lightmapsroom = room;
}

// returns a texture number and the position inside it
int AllocBlock (int w, int h, int *x, int *y)
{
	int		i, j;
	int		best, best2;
	int		bestx;
	int		texnum;

	for (texnum=0 ; texnum<MAX_LIGHTMAPS ; texnum++)
	{
		if (allocatedlow[texnum] + h > BLOCK_HEIGHT)
			continue;		// no column low enough: no spot would be found
		best = BLOCK_HEIGHT;

		for (i=0 ; i<BLOCK_WIDTH-w ; i++)
		{
			best2 = 0;

			for (j=0 ; j<w ; j++)
			{
				if (allocated[texnum][i+j] >= best)
					break;
				if (allocated[texnum][i+j] > best2)
					best2 = allocated[texnum][i+j];
			}
			if (j == w)
			{	// this is a valid spot
				*x = i;
				*y = best = best2;
			}
		}

		if (best + h > BLOCK_HEIGHT)
			continue;

		for (i=0 ; i<w ; i++)
			allocated[texnum][*x + i] = best + h;
		allocatedlow[texnum] = BLOCK_HEIGHT;
		for (i=0 ; i<BLOCK_WIDTH-1 ; i++)	// the search leaves the last column unused
			if (allocated[texnum][i] < allocatedlow[texnum])
				allocatedlow[texnum] = allocated[texnum][i];

		GrowLightmaps (texnum + 1);
		return texnum;
	}

	Sys_Error ("AllocBlock: full");
}


mvertex_t	*r_pcurrentvertbase;
model_t		*currentmodel;

int	nColinElim;

/*
================
BuildSurfaceDisplayList
================
*/
void BuildSurfaceDisplayList (msurface_t *fa)
{
	int			i, lindex, lnumverts, s_axis, t_axis;
	float		dist, lastdist, lzi, scale, u, v, frac;
	unsigned	mask;
	vec3_t		local, transformed;
	medge_t		*pedges, *r_pedge;
	mplane_t	*pplane;
	int			vertpage, newverts, newpage, lastvert;
	qboolean	visible;
	float		*vec;
	float		s, t;
	glpoly_t	*poly;

// reconstruct the polygon
	pedges = currentmodel->edges;
	lnumverts = fa->numedges;
	vertpage = 0;

	//
	// draw texture
	//
	poly = Hunk_Alloc (sizeof(glpoly_t) + (lnumverts-4) * VERTEXSIZE*sizeof(float));
	poly->next = fa->polys;
	poly->flags = fa->flags;
	fa->polys = poly;
	poly->numverts = lnumverts;

	for (i=0 ; i<lnumverts ; i++)
	{
		lindex = currentmodel->surfedges[fa->firstedge + i];

		if (lindex > 0)
		{
			r_pedge = &pedges[lindex];
			vec = r_pcurrentvertbase[r_pedge->v[0]].position;
		}
		else
		{
			r_pedge = &pedges[-lindex];
			vec = r_pcurrentvertbase[r_pedge->v[1]].position;
		}
		s = DotProduct (vec, fa->texinfo->vecs[0]) + fa->texinfo->vecs[0][3];
		s /= fa->texinfo->texture->width;

		t = DotProduct (vec, fa->texinfo->vecs[1]) + fa->texinfo->vecs[1][3];
		t /= fa->texinfo->texture->height;

		VectorCopy (vec, poly->verts[i]);
		poly->verts[i][3] = s;
		poly->verts[i][4] = t;

		//
		// lightmap texture coordinates
		//
		s = DotProduct (vec, fa->texinfo->vecs[0]) + fa->texinfo->vecs[0][3];
		s -= fa->texturemins[0];
		s += fa->light_s*16;
		s += 8;
		s /= BLOCK_WIDTH*16; //fa->texinfo->texture->width;

		t = DotProduct (vec, fa->texinfo->vecs[1]) + fa->texinfo->vecs[1][3];
		t -= fa->texturemins[1];
		t += fa->light_t*16;
		t += 8;
		t /= BLOCK_HEIGHT*16; //fa->texinfo->texture->height;

		poly->verts[i][5] = s;
		poly->verts[i][6] = t;
	}

	//
	// remove co-linear points - Ed
	//
	if (!gl_keeptjunctions.value && !(fa->flags & SURF_UNDERWATER) )
	{
		for (i = 0 ; i < lnumverts ; ++i)
		{
			vec3_t v1, v2;
			float *prev, *this, *next;
			float f;

			prev = poly->verts[(i + lnumverts - 1) % lnumverts];
			this = poly->verts[i];
			next = poly->verts[(i + 1) % lnumverts];

			VectorSubtract( this, prev, v1 );
			VectorNormalize( v1 );
			VectorSubtract( next, prev, v2 );
			VectorNormalize( v2 );

			// skip co-linear points
			#define COLINEAR_EPSILON 0.001
			if ((fabs( v1[0] - v2[0] ) <= COLINEAR_EPSILON) &&
				(fabs( v1[1] - v2[1] ) <= COLINEAR_EPSILON) && 
				(fabs( v1[2] - v2[2] ) <= COLINEAR_EPSILON))
			{
				int j;
				for (j = i + 1; j < lnumverts; ++j)
				{
					int k;
					for (k = 0; k < VERTEXSIZE; ++k)
						poly->verts[j - 1][k] = poly->verts[j][k];
				}
				--lnumverts;
				++nColinElim;
				// retry next vertex next time, which is now current vertex
				--i;
			}
		}
	}
	poly->numverts = lnumverts;

}

/*
========================
GL_CreateSurfaceLightmap
========================
*/
void GL_CreateSurfaceLightmap (msurface_t *surf)
{
	int		smax, tmax, s, t, l, i;
	float	*base;

	if (surf->flags & (SURF_DRAWSKY|SURF_DRAWTURB))
		return;

	smax = (surf->extents[0]>>4)+1;
	tmax = (surf->extents[1]>>4)+1;

	surf->lightmaptexturenum = AllocBlock (smax, tmax, &surf->light_s, &surf->light_t);
	base = lightmaps + surf->lightmaptexturenum*lightmap_bytes*BLOCK_WIDTH*BLOCK_HEIGHT;
	base += (surf->light_t * BLOCK_WIDTH + surf->light_s) * lightmap_bytes;
	R_BuildLightMap (surf, base, BLOCK_WIDTH*lightmap_bytes);
}


/*
==================
GL_BuildLightmaps

Builds the lightmap texture
with all the surfaces from all brush models
==================
*/
void GL_BuildLightmaps (void)
{
	int		i, j;
	model_t	*m;
	extern qboolean isPermedia;

	memset (allocated, 0, sizeof(allocated));
	memset (allocatedlow, 0, sizeof(allocatedlow));

	r_framecount = 1;		// no dlightcache
	free (wornfresh);		// its frames are of the last map's count
	wornfresh = NULL;
	maxwornfresh = 0;

	if (!lightmap_textures)
	{
		lightmap_textures = texture_extension_number;
		texture_extension_number += MAX_LIGHTMAPS;
		lit_textures = texture_extension_number;
		texture_extension_number += MAX_LIGHTMAPS;
		direct_textures = texture_extension_number;
		texture_extension_number += MAX_LIGHTMAPS;
	}
	memset (direct_layers, 0, sizeof(direct_layers));		// another map's
	lit_on = cl.worldmodel->light.color && GLSL_LitUnit ();

	// RGBA, read by the world shader (gl_shader.c); the 1997 choice of
	// formats existed for the blend-based lighting it replaces
	gl_lightmap_format = GL_RGBA;

	switch (gl_lightmap_format)
	{
	case GL_RGBA:
		lightmap_bytes = 4;
		break;
	case GL_RGBA4:
		lightmap_bytes = 2;
		break;
	case GL_LUMINANCE:
	case GL_INTENSITY:
	case GL_ALPHA:
		lightmap_bytes = 1;
		break;
	}

	for (j=1 ; j<MAX_MODELS ; j++)
	{
		m = cl.model_precache[j];
		if (!m)
			break;
		if (m->name[0] == '*')
			continue;
		r_pcurrentvertbase = m->vertexes;
		currentmodel = m;
		for (i=0 ; i<m->numsurfaces ; i++)
		{
			GL_CreateSurfaceLightmap (m->surfaces + i);
			if ( m->surfaces[i].flags & SURF_DRAWTURB )
				continue;
#ifndef QUAKE2
			if ( m->surfaces[i].flags & SURF_DRAWSKY )
				continue;
#endif
			BuildSurfaceDisplayList (m->surfaces + i);
		}
	}

 	if (!gl_texsort.value)
 		GL_SelectTexture(TEXTURE1_SGIS);

	//
	// upload all lightmaps that were filled
	//
	for (i=0 ; i<MAX_LIGHTMAPS ; i++)
	{
		if (!allocated[i][0])
			break;		// no more used
		lightmap_modified[i] = false;
		lightmap_rectchange[i].l = BLOCK_WIDTH;
		lightmap_rectchange[i].t = BLOCK_HEIGHT;
		lightmap_rectchange[i].w = 0;
		lightmap_rectchange[i].h = 0;
		GL_Bind(lightmap_textures + i);
		glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
		glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
		glTexImage2D (GL_TEXTURE_2D, 0, GL_RGBA16F, BLOCK_WIDTH, BLOCK_HEIGHT, 0,
			GL_RGBA, GL_FLOAT, lightmaps+i*BLOCK_WIDTH*BLOCK_HEIGHT*lightmap_bytes);
		if (lit_on)
		{
			GL_Bind (lit_textures + i);
			glTexParameterf (GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
			glTexParameterf (GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
			glTexImage2D (GL_TEXTURE_2D, 0, GL_RGBA8, BLOCK_WIDTH, BLOCK_HEIGHT, 0,
				GL_RGBA, GL_UNSIGNED_BYTE, litmaps + i*BLOCK_WIDTH*BLOCK_HEIGHT*4);
		}
	}

 	if (!gl_texsort.value)
 		GL_SelectTexture(TEXTURE0_SGIS);

	BuildWorldBuffer ();
}

