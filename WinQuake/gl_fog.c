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
// gl_fog.c -- fog, when a map asks for it
//
// As later Quake maps and engines write it: the worldspawn's "fog" key,
// "density red green blue", and a fog command taking the same (and a
// time to fade over), which a map's game code can also send.  What's
// drawn keeps exp(-(density/64 * distance)^2) of its own colour and takes
// the rest of the fog's.  The sky takes the fog's colour over it, as much
// as the map's "_skyfog" says (the rerelease's maps give one), else
// r_skyfog.  None of id's own maps ask for fog.
//
// One fog state serves everything: OpenGL's own, which fogs what's drawn
// without a shader (particles, sprites), and which the shaders read
// (gl_Fog, with the distance their vertex shaders give gl_FogFragCoord).

#include "quakedef.h"

cvar_t	r_fog = {"r_fog", "1", true};			// 0: maps' fog left out
cvar_t	r_skyfog = {"r_skyfog", "0.5", true};	// the fog's share over the sky, where a map doesn't say

typedef struct
{
	float	density;
	float	color[3];
} fog_t;

static fog_t	fog_old, fog_new;		// fading from one to the other
static double	fade_start, fade_end;	// cl.time
static float	map_skyfog;				// the map's own, -1 if it gives none
static qboolean	fog_drawn;				// fog this frame

static void Fog_Current (fog_t *out);

static void Fog_Set (fog_t *f, float time)
{
	fog_t	now;

	Fog_Current (&now);
	fog_old = now;
	fog_new = *f;
	fade_start = cl.time;
	fade_end = cl.time + (time > 0 ? time : 0);
}

/*
=============
Fog_Current

The fog now, partway through a fade
=============
*/
static void Fog_Current (fog_t *out)
{
	float	f;
	int		i;

	if (cl.time >= fade_end || fade_end <= fade_start)
	{
		*out = fog_new;
		return;
	}
	f = (cl.time - fade_start) / (fade_end - fade_start);
	if (f < 0)
		f = 0;
	out->density = fog_old.density + (fog_new.density - fog_old.density) * f;
	for (i=0 ; i<3 ; i++)
		out->color[i] = fog_old.color[i] + (fog_new.color[i] - fog_old.color[i]) * f;
}

static float Density (char *arg)
{
	float	d = atof (arg);

	return d > 0 ? d : 0;
}

/*
=============
Fog_f

fog: what it is now
fog <density>
fog <density> <seconds to fade over>
fog <red> <green> <blue>
fog <density> <red> <green> <blue> [<seconds to fade over>]
=============
*/
static void Fog_f (void)
{
	fog_t	f;
	int		i;

	Fog_Current (&f);
	switch (Cmd_Argc ())
	{
	case 1:
		Con_Printf ("fog: density %g, colour %g %g %g\n", f.density, f.color[0], f.color[1], f.color[2]);
		Con_Printf ("usage: fog <density> [<seconds>], fog <red> <green> <blue>, or fog <density> <red> <green> <blue> [<seconds>]\n");
		return;
	case 2:
	case 3:
		f.density = Density (Cmd_Argv (1));
		Fog_Set (&f, Cmd_Argc () == 3 ? atof (Cmd_Argv (2)) : 0);
		break;
	case 4:
		for (i=0 ; i<3 ; i++)
			f.color[i] = atof (Cmd_Argv (1 + i));
		Fog_Set (&f, 0);
		break;
	default:
		f.density = Density (Cmd_Argv (1));
		for (i=0 ; i<3 ; i++)
			f.color[i] = atof (Cmd_Argv (2 + i));
		Fog_Set (&f, Cmd_Argc () > 5 ? atof (Cmd_Argv (5)) : 0);
		break;
	}
}

/*
=============
Fog_Message

The fog a game sends (svc_fog), as the fog command sets it
=============
*/
void Fog_Message (float density, float red, float green, float blue, float time)
{
	fog_t	f;

	f.density = density > 0 ? density : 0;
	f.color[0] = red;
	f.color[1] = green;
	f.color[2] = blue;
	Fog_Set (&f, time);
}

/*
=============
Fog_NewMap

The new map's fog and sky fog, from its worldspawn: none if it gives none
=============
*/
void Fog_NewMap (void)
{
	char	key[128], *data;
	fog_t	f;
	int		n;

	memset (&f, 0, sizeof(f));
	f.color[0] = f.color[1] = f.color[2] = 0.3f;
	map_skyfog = -1;
	data = cl.worldmodel ? cl.worldmodel->entities : NULL;
	if (data)
		data = COM_Parse (data);
	if (data && com_token[0] == '{')
		while (1)
		{
			data = COM_Parse (data);
			if (!data || com_token[0] == '}')
				break;
			strncpy (key, com_token, sizeof(key) - 1);
			key[sizeof(key) - 1] = 0;
			for (n = strlen (key) ; n && key[n-1] == ' ' ; n--)
				key[n-1] = 0;		// the rerelease writes "_skyfog "
			data = COM_Parse (data);
			if (!data)
				break;
			if (!strcmp (key, "fog"))
				sscanf (com_token, "%f %f %f %f", &f.density, &f.color[0], &f.color[1], &f.color[2]);
			else if (!strcmp (key, "_skyfog"))
				map_skyfog = atof (com_token);
		}
	Fog_Set (&f, 0);
}

/*
=============
Fog_Frame

OpenGL's fog for the view about to be drawn, which the shaders read too:
none (density 0) when there's no fog
=============
*/
void Fog_Frame (void)
{
	fog_t	f;
	float	color[4];

	Fog_Current (&f);
	fog_drawn = r_fog.value && f.density > 0;
	color[0] = f.color[0];
	color[1] = f.color[1];
	color[2] = f.color[2];
	color[3] = 1;
	glFogi (GL_FOG_MODE, GL_EXP2);
	glFogf (GL_FOG_DENSITY, fog_drawn ? f.density / 64 : 0);
	glFogfv (GL_FOG_COLOR, color);
	if (fog_drawn)
		glEnable (GL_FOG);
	else
		glDisable (GL_FOG);
}

// after the view: nothing in 2D is fogged
void Fog_EndFrame (void)
{
	glDisable (GL_FOG);
}

// the sky's layers aren't fogged by their distance (its polygons are
// only where its brushes are); Fog_Sky covers them after
void Fog_SkyBegin (void)
{
	if (fog_drawn)
		glDisable (GL_FOG);
}

void Fog_SkyEnd (void)
{
	if (fog_drawn)
		glEnable (GL_FOG);
}

/*
=============
Fog_Sky

The fog's colour over a sky surface drawn, as much as the sky takes
=============
*/
void Fog_Sky (msurface_t *fa)
{
	fog_t		f;
	glpoly_t	*p;
	float		*v, share;
	int			i;

	share = map_skyfog >= 0 ? map_skyfog : r_skyfog.value;
	if (!fog_drawn || share <= 0)
		return;
	Fog_Current (&f);
	if (share > 1)
		share = 1;
	glDisable (GL_FOG);
	glDisable (GL_TEXTURE_2D);
	glEnable (GL_BLEND);
	glBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	glColor4f (f.color[0], f.color[1], f.color[2], share);
	for (p=fa->polys ; p ; p=p->next)
	{
		glBegin (GL_POLYGON);
		for (i=0, v=p->verts[0] ; i<p->numverts ; i++, v+=VERTEXSIZE)
			glVertex3fv (v);
		glEnd ();
	}
	glColor4f (1, 1, 1, 1);
	glDisable (GL_BLEND);
	glEnable (GL_TEXTURE_2D);
	glEnable (GL_FOG);
}

void Fog_Init (void)
{
	Cvar_RegisterVariable (&r_fog);
	Cvar_RegisterVariable (&r_skyfog);
	Cmd_AddCommand ("fog", Fog_f);
}
