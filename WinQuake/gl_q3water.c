/*
Copyright (C) 2027 the upQuake developers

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
// gl_q3water.c -- submit Arena's world view to the shared water renderer

#include "quakedef.h"
#include "gl_q3model.h"
#include "q3game.h"
#include "q3native.h"

extern cvar_t r_waterlight, r_enhancedlighting, r_splashes;

static byte *waterfaces;
static int watermark;
static qboolean checked, haswater, wakes;

void Q3N_ClearWater (void)
{
	if (waterfaces)
	{
		R_Quake3FreeWater ();
		free (waterfaces);
		waterfaces = NULL;
		Hunk_FreeToLowMark (watermark);
		r_viewleaf = NULL;
	}
	checked = haswater = false;
}

// The worker releases the converted map through Q3N_LiquidBSP. Only the
// renderer thread may upload textures or draw from it. The GL context
// survives Arena's vid_restart, while the faces live for one map.
static void PrepareWater (void *bsp, q3lightmap_t lightmap)
{
	static qboolean initialized, available;
	model_t *model = cl.worldmodel;
	const q3scene_t *scene = model->quake3;
	int i, face, found = 0;

	checked = true;
	if (!initialized)
	{
		initialized = true;
		// Arena names its images from 1024. Keep GLQuake's names separate.
		texture_extension_number = 65536;
		available = GLSL_InitWater ();
		if (available)
		{
			R_LiquidSimInit ();
			R_WaterLightGL ();
			R_AnimateLight ();
		}
	}
	if (!available)
		return;

	waterfaces = calloc (scene->numsurfaces, 1);
	if (!waterfaces)
		return;
	watermark = Hunk_LowMark ();
	Mod_LoadQ3Water (model, bsp);
	R_Quake3ShowLiquids (lightmap);
	for (i=0 ; i<scene->numsurfaces ; i++)
	{
		face = scene->surfaces[i].face;
		if (face >= 0 && face < model->numsurfaces)
		{
			texture_t *t = model->surfaces[face].texinfo->texture;
			if (t->gl_texturenum && !strncmp (t->name, "*water", 6))
			{
				waterfaces[i] = 1;
				found++;
			}
		}
	}
	haswater = found > 0;
	if (found)
	{
		R_LiquidsNewMap (true);
		R_WaterLightNewMap ();
	}
}

const byte *Q3N_WaterFaces (int count, q3setting_t setting, q3lightmap_t lightmap)
{
	void *bsp = Q3N_LiquidBSP ();
	int i;

	if (!bsp || (checked && !haswater) || count != cl.worldmodel->quake3->numsurfaces)
		return NULL;
	for (i=0 ; r_liquidsettings[i] ; i++)
	{
		cvar_t *cv = r_liquidsettings[i];
		cv->value = setting (cv->name, cv->string, cv->archive);
	}
	if (!r_liquids.value)
		return NULL;
	wakes = setting (r_splashes.name, r_splashes.string, r_splashes.archive) != 0;
	r_waterlight.value = setting (r_waterlight.name, r_waterlight.string, r_waterlight.archive);
	r_maplights.value = setting (r_maplights.name, r_maplights.string, r_maplights.archive);
	r_enhancedlighting.value = Q3N_Relit () && setting (r_enhancedlighting.name, r_enhancedlighting.string, r_enhancedlighting.archive);
	if (!checked)
	{
		glPushAttrib (GL_ALL_ATTRIB_BITS);
		currenttexture = -1;
		PrepareWater (bsp, lightmap);
		glPopAttrib ();
	}
	return haswater ? waterfaces : NULL;
}

void Q3N_DrawWater (const q3waterview_t *view, const int *faces, int count)
{
	const q3scene_t *scene = cl.worldmodel->quake3;
	msurface_t *s;
	int i;

	cl.time = animtime = view->time;
	r_framecount++;
	R_Quake3BakeWater (view->lightFade);
	VectorCopy (view->origin, r_origin);
	VectorCopy (view->origin, r_refdef.vieworg);
	VectorCopy (view->axis[0], vpn);
	VectorSubtract (vec3_origin, view->axis[1], vright);
	VectorCopy (view->axis[2], vup);
	r_refdef.fov_x = view->fovx;
	r_refdef.fov_y = view->fovy;
	r_farclip = view->farclip;
	gldepthmin = 0;
	gldepthmax = 1;
	r_viewleaf = Mod_PointInLeaf (r_origin, cl.worldmodel);
	r_viewcontents = World_PointContents (cl.worldmodel, r_origin);
	R_SetFrustum ();
	for (i=0 ; i<count ; i++)
	{
		s = cl.worldmodel->surfaces + scene->surfaces[faces[i]].face;
		s->texturechain = waterchain;
		waterchain = s;
	}

	// Preserve Arena's fixed-function state and its cached bindings.
	glPushAttrib (GL_ALL_ATTRIB_BITS);
	glPushClientAttrib (GL_CLIENT_ALL_ATTRIB_BITS);
	glMatrixMode (GL_MODELVIEW);
	glPushMatrix ();
	glGetFloatv (GL_MODELVIEW_MATRIX, r_world_matrix);
	currenttexture = -1;
	glDisableClientState (GL_COLOR_ARRAY);
	glDisableClientState (GL_TEXTURE_COORD_ARRAY);
	glDisable (GL_ALPHA_TEST);
	glDisable (GL_BLEND);
	glDisable (GL_CULL_FACE);
	glDisable (GL_FOG);
	glFogf (GL_FOG_DENSITY, 0);
	glEnable (GL_DEPTH_TEST);
	glDepthFunc (GL_LEQUAL);
	glDepthMask (GL_TRUE);
	if (wakes)
		for (i=0 ; i<view->numplayers ; i++)
		{
			const q3waterplayer_t *p = &view->players[i];
			R_LiquidPlayerHull (p->feet, p->head, p->width, p->vz, p->entity + 1);
		}
	R_LiquidSimFrame ();
	R_DrawCaustics ();
	R_DrawLiquids (view->identityLight);
	// Bodies and lamps also advance r_framecount between Arena views.
	R_DrawWaterExit (view->frame);
	glPopMatrix ();
	glPopClientAttrib ();
	glPopAttrib ();
}
