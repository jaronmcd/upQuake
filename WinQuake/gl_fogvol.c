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
// gl_fogvol.c -- the fog Quake III's maps are made with
//
// A map has it in brushes.  What's in one is hidden by the square root of
// how far off it is, all of it at the distance the fog's shader says, and
// from out of the fog only by the share of the way that's under its
// surface.  Quake III draws each thing in it over again for that.  Here
// it's drawn once, over all that's solid, whichever game that's from, by
// the depth of each pixel (the shader's in gl_shader.c).  What's seen
// through comes after, and is faded as it's drawn, as Quake III does.
//
// It's as the map's maker had it, so it's there in the original look too.

#include "quakedef.h"

cvar_t	r_fogvolumes = {"r_fogvolumes", "1", true};		// the fog of Quake III's maps (0: none)

#define	FOG_LEAFS	256

typedef struct
{
	int		numleafs;		// those it's in, to tell whether it's in sight; FOG_LEAFS if there are more
	mleaf_t	*leafs[FOG_LEAFS];
} fogplace_t;

static const q3scene_t	*scene;
static fogplace_t	*places;
static GLuint		depthtex;
static int			depthwidth, depthheight;

void R_FogVolumesInit (void)
{
	Cvar_RegisterVariable (&r_fogvolumes);
}

void R_FogVolumesNewMap (void)
{
	model_t			*m = cl.worldmodel;
	const q3fog_t	*fog;
	mleaf_t			*leaf;
	int				i, j, k;

	free (places);
	places = NULL;
	scene = m ? m->quake3 : NULL;
	if (!scene || !scene->numfogs)
	{
		scene = NULL;
		return;
	}
	places = calloc (scene->numfogs, sizeof(*places));
	if (!places)
		Sys_Error ("R_FogVolumesNewMap: out of memory");
	for (i=0, fog=scene->fogs ; i<scene->numfogs ; i++, fog++)
		for (j=1, leaf=m->leafs+1 ; j<=m->numleafs && fog->opaque > 0 ; j++, leaf++)
		{
			if (leaf->contents == CONTENTS_SOLID)
				continue;
			for (k=0 ; k<3 && leaf->minmaxs[k] < fog->maxs[k] && leaf->minmaxs[k+3] > fog->mins[k] ; k++)
				;
			if (k == 3 && places[i].numleafs < FOG_LEAFS)
				places[i].leafs[places[i].numleafs++] = leaf;
		}
}

static qboolean Showing (void)
{
	return scene && cl.worldmodel && cl.worldmodel->quake3 == scene && r_fogvolumes.value;
}

static qboolean FogSeen (int i)
{
	const q3fog_t	*fog = &scene->fogs[i];
	int		j;

	if (!(fog->opaque > 0) || R_CullBox ((float *)fog->mins, (float *)fog->maxs))
		return false;
	for (j=0 ; j<places[i].numleafs ; j++)
		if (places[i].leafs[j]->visframe == r_visframecount)
			return true;
	return places[i].numleafs == FOG_LEAFS;
}

static const q3fog_t *Round (const vec3_t p)
{
	const q3fog_t	*fog;
	int		i, k;

	for (i=0, fog=scene->fogs ; i<scene->numfogs ; i++, fog++)
	{
		if (!(fog->opaque > 0))
			continue;
		for (k=0 ; k<3 && p[k] > fog->mins[k] && p[k] < fog->maxs[k] ; k++)
			;
		if (k < 3)
			continue;
		for (k=0 ; k<fog->numplanes && DotProduct (p, fog->planes[k]) < fog->planes[k][3] ; k++)
			;
		if (k == fog->numplanes)
			return fog;
	}
	return NULL;
}

// The body of fog a place is in, NULL for none
const q3fog_t *R_FogVolumeAt (const vec3_t p)
{
	return Showing () ? Round (p) : NULL;
}

// whether the map has any there, shown or not
qboolean R_FogVolumeRound (const vec3_t p)
{
	return scene && Round (p);
}

const q3fog_t *R_FogVolume (int i)
{
	return Showing () && i >= 0 && i < scene->numfogs && scene->fogs[i].opaque > 0 ? &scene->fogs[i] : NULL;
}

// How much of what's at p in it is seen from the eye: the shader's sum
float R_FogVolumeLeft (const q3fog_t *fog, const vec3_t p)
{
	vec3_t	d;
	float	far, under = 1, eye = 1;

	VectorSubtract (p, r_refdef.vieworg, d);
	far = DotProduct (d, vpn) / fog->opaque;
	if (fog->surface >= 0)
	{
		under = fog->planes[fog->surface][3] - DotProduct (p, fog->planes[fog->surface]);
		eye = fog->planes[fog->surface][3] - DotProduct (r_refdef.vieworg, fog->planes[fog->surface]);
	}
	if (eye < 0)
		far *= under < 1 ? 0 : under / (under - eye);
	else if (under < 0)
		far = 0;
	return far <= 0 ? 1 : far >= 1 ? 0 : 1 - sqrtf (far);
}

// A solid color at p, as it's seen through what fog it's in; false if that's as it was
qboolean R_FogVolumeTint (const vec3_t p, const byte *in, byte out[3])
{
	const q3fog_t	*fog = R_FogVolumeAt (p);
	float	left;
	int		i;

	if (!fog)
		return false;
	left = R_FogVolumeLeft (fog, p);
	for (i=0 ; i<3 ; i++)
		out[i] = (byte)(in[i] * left + fog->color[i] * 255 * (1 - left));
	return true;
}

/*
===============
R_DrawFogVolumes

Over the map and all that's solid in it, before what's seen through
===============
*/
void R_DrawFogVolumes (void)
{
	const q3fog_t	*fog;
	float		viewport[4], depthrange[4];
	vec3_t		mins, maxs;
	GLint		vp[4];
	int			i, k;
	qboolean	any = false, cull = false;

	if (!Showing ())
		return;
	for (i=0, fog=scene->fogs ; i<scene->numfogs ; i++, fog++)
	{
		if (!FogSeen (i))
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
			currenttexture = -1;
			GLSL_BindLiquidScene (0, depthtex);
			for (k=0 ; k<4 ; k++)
				viewport[k] = vp[k];
			depthrange[0] = gldepthmin;
			depthrange[1] = gldepthmax;
			depthrange[2] = R_NEAR_CLIP;
			depthrange[3] = r_farclip;
			GLSL_UseFogVolumes (viewport, depthrange, r_refdef.vieworg, vpn);
			cull = glIsEnabled (GL_CULL_FACE);
			glEnable (GL_CULL_FACE);
			glDisable (GL_DEPTH_TEST);
			glDepthMask (GL_FALSE);
			glEnable (GL_BLEND);
			glBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
		}
		for (k=0 ; k<3 ; k++)
		{	// round what's level with its sides
			mins[k] = fog->mins[k] - 1;
			maxs[k] = fog->maxs[k] + 1;
		}
		GLSL_SetFogVolume (fog);
		R_DrawBoxInside (mins, maxs);
	}
	if (!any)
		return;
	glDisable (GL_BLEND);
	glDepthMask (GL_TRUE);
	glEnable (GL_DEPTH_TEST);
	if (!cull)
		glDisable (GL_CULL_FACE);
	currenttexture = -1;
	GLSL_Disable ();
}
