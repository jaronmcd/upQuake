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
// gl_q3relight.c -- enhanced lighting for Quake III Arena by itself
//
// It has its own renderer (thirdparty/quake3), which draws a map by the
// light its compiler saved.  The new light is the same as upQuake works out
// for that map (gl_quake3bake.c), laid out as the map's own is, so all that
// renderer has to do is put it in the old light's place (tr_bsp.c).
//
// Nothing of Quake's is running then: no map, no console, no settings.  The
// map is read again here, as far as light needs, and everything's done on one
// thread of its own that the game never waits for but to leave a map.

#include "quakedef.h"
#include "map_quake3.h"
#include "gamedata.h"
#include "q3game.h"
#include "q3native.h"
#include <SDL.h>

void Mod_LoadQuake3Lamps (model_t *mod, const q3files_t *files);	// gl_model.c

static struct
{
	SDL_Thread		*thread;
	SDL_atomic_t	stop, over;		// over: the thread's done
	void			*bsp;
	int				length;
	float			mix;
	model_t			model;
	q3map_t			map;
	qboolean		good;
	q3relit_t		out;
	byte			*light, *corners;
	float			*places;
	int				*first, *num;
} relight;

static void *LoadSource (void *context, const char *name, int *length)
{
	(void)context;
	return MapSource_Load (name, length);
}

static void ListSource (void *context, const char *prefix, const char *suffix, void (*found) (const char *name, void *to), void *to)
{
	(void)context;
	MapSource_List (prefix, suffix, found, to);
}

// One stop request covers both the bounce map and the bake, including
// the interval when either is being initialized.
qboolean R_RelightStopping (void)
{
	return SDL_AtomicGet (&relight.stop) != 0;
}

// the new light, and the map's own where there's none, as the renderer's to have it
static qboolean Gather (void)
{
	const q3scene_t		*scene = relight.model.quake3;
	const q3surface_t	*s;
	const byte	*light, *covered, *grid;
	size_t		i, texels = (size_t)scene->numlightmaps * Q3_LIGHTMAP * Q3_LIGHTMAP;
	int			k;

	if (!R_Quake3BakeNow (&light, &covered, &grid) || R_RelightStopping ())
		return false;
	relight.light = malloc (texels * 3 + 1);
	relight.corners = malloc ((size_t)scene->numverts * 3 + 1);
	relight.first = malloc ((scene->numsurfaces + 1) * sizeof(int));
	relight.num = malloc ((scene->numsurfaces + 1) * sizeof(int));
	relight.places = malloc ((size_t)scene->numverts * 3 * sizeof(float) + 1);
	if (!relight.light || !relight.corners || !relight.places || !relight.first || !relight.num)
		return false;
	for (i=0 ; i<texels ; i++)
		memcpy (relight.light + i*3, (covered[i] ? light : scene->lightmaps) + i*3, 3);
	for (i=0 ; i<(size_t)scene->numverts ; i++)
	{
		memcpy (relight.places + i*3, scene->verts[i].xyz, 3 * sizeof(float));
		memcpy (relight.corners + i*3, covered[texels + i] ? light + (texels + i)*3 : scene->verts[i].color, 3);
	}
	for (k=0, s=scene->surfaces ; k<scene->numsurfaces ; k++, s++)
	{
		relight.first[k] = s->lightmap < 0 && s->numindexes ? s->firstvert : -1;
		relight.num[k] = s->numverts;
	}
	relight.out.light = relight.light;
	relight.out.pages = scene->numlightmaps;
	relight.out.corners = relight.corners;
	relight.out.places = relight.places;
	relight.out.first = relight.first;
	relight.out.num = relight.num;
	relight.out.surfaces = scene->numsurfaces;
	relight.out.grid = grid;
	relight.out.gridbytes = scene->gridsize[0] * scene->gridsize[1] * scene->gridsize[2] * 8;
	return true;
}

static int Work (void *data)
{
	q3files_t	files = {LoadSource, ListSource, NULL};
	char		why[160];

	(void)data;
	if ((MapSource_Holds (GAME_QUAKE3) || MapSource_Begin ("q3:")) && !R_RelightStopping ()
		&& Quake3_Convert (relight.bsp, relight.length, &files, &relight.map, why, sizeof(why)) && relight.map.scene && !R_RelightStopping ())
	{
		relight.model.quake3 = relight.map.scene;
		relight.map.scene = NULL;
		relight.model.brushes = Collide_Retain (relight.map.world);
		Mod_LoadQuake3Lamps (&relight.model, &files);
		cl.worldmodel = &relight.model;
		r_bakedquake3.value = relight.mix;
		R_Quake3Undrawn (&relight.model);
		relight.good = !R_RelightStopping () && Gather ();
	}
	SDL_AtomicSet (&relight.over, 1);
	return 0;
}

static void Stop (void)
{
	if (relight.thread)
	{
		SDL_AtomicSet (&relight.stop, 1);
		SDL_WaitThread (relight.thread, NULL);
	}
	if (relight.model.quake3)
	{
		R_BounceStop ();
		R_Quake3Undrawn (NULL);
		Quake3_FreeScene (relight.model.quake3);
		Collide_Release (relight.model.brushes);
	}
	Quake3_Free (&relight.map);
	free (relight.bsp);
	free (relight.light);
	free (relight.corners);
	free (relight.places);
	free (relight.first);
	free (relight.num);
	cl.worldmodel = NULL;
	memset (&relight, 0, sizeof(relight));
}

/*
================
Q3N_Relight

A map's begun: its new light's to be worked out, with this much of its own
left in.  NULL for one that's over
================
*/
void Q3N_Relight (const void *bsp, int length, float mix)
{
	Stop ();
	if (!bsp || length <= 0)
		return;
	relight.bsp = malloc (length);
	if (!relight.bsp)
		return;
	memcpy (relight.bsp, bsp, length);
	relight.length = length;
	relight.mix = mix;
	relight.thread = SDL_CreateThread (Work, "relight", NULL);
	if (!relight.thread)
		Stop ();
}

// The light once it's there, till the next map's begun; NULL before, or if there's none to be had
const q3relit_t *Q3N_Relit (void)
{
	return relight.thread && SDL_AtomicGet (&relight.over) && relight.good ? &relight.out : NULL;
}

/*
================
Q3N_FollowLamps, Q3N_FollowGrid

The light of lamps that blink, flicker or fade, once it's there.  Quake III's
clock is the one its shaders go by, so the light goes with the lamp
================
*/
void Q3N_FollowLamps (float time, float swing, const int *surfaces, int num,
	void (*patch) (int surface, int page, int s, int t, int width, int height, const unsigned char *light))
{
	if (!Q3N_Relit ())
		return;
	cl.time = time;
	r_framecount++;
	R_Quake3PatchTo (patch);
	R_Quake3BakeFollow (swing, surfaces, num);
	R_Quake3PatchTo (NULL);
}

void Q3N_FollowGrid (const float *at, void (*patch) (int place, const unsigned char *light))
{
	vec3_t	p;

	if (!Q3N_Relit ())
		return;
	VectorCopy (at, p);
	R_Quake3BakeGridAt (p, patch);
}
