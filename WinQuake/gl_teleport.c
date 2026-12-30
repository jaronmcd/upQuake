/*
Copyright (C) 1996-1997 Id Software, Inc.
Copyright (C) 2026 the upQuake developers
Modified by the upQuake developers on 2026-12-29.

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
// gl_teleport.c -- teleporters showing where they lead
//
// A teleporter's face shows the place it puts you, as the map's own light
// shows it, seen behind the specks of its texture.  Each place is pictured
// once, when the map is first drawn (and again if how the world's lit is
// changed), in a cube around the eye of a player put there: the world in
// sight of that point and the brush entities where they start, without
// what moves or the lights that come and go (R_DrawPicture, gl_rsurf.c).
//
// A look into the face carries on from the same place on the way out,
// turned as the player is turned, as far as a ball around the eye
// pictured, which is what makes the view shift as you move (the teleporter
// shader, gl_shader.c, drawn with the liquids, gl_liquid.c).
//
// Which place a face shows: its teleporter's, the trigger_teleport nearest
// it, within a little way.  A level's exit, a trigger_changelevel, leads to
// another map, so it keeps its look.

#include <SDL.h>
#include <ctype.h>

#include "quakedef.h"

cvar_t	r_teleportlayers = {"r_teleportlayers", "1", true};	// how much of two more swirls, turning over it (0: Quake's one, to 2)
cvar_t	r_teleportviews = {"r_teleportviews", "1", true};	// how much a teleporter shows where it leads (0: Quake's look)

// how the world's lit, which the pictures are taken with
extern cvar_t	r_contrast, r_maplights, gl_fullbrights, gl_overbright, r_pixellight;

#define	MAX_PLACES		32
#define	MAX_TRIGGERS	128
#define	MAX_WAYS		256
#define	PLACE_SIZE		512		// each side of a picture's cube
#define	PLACE_REACH		48		// how far a teleporter's face may be from its trigger
#define	PLACE_DEPTH		512		// the ball around the eye that the picture is seen as
#define	PLACE_LIGHT		2		// how much the picture's brightened, as Quake's dark rooms need to read through the specks
#define	PLACE_RISE		27		// QuakeC raises a destination by this
#define	EYE_HEIGHT		22		// and a player's eye is this far over where they stand

typedef struct
{
	char		name[64];		// its targetname
	vec3_t		eye;
	float		yaw;			// the way the player's turned, in degrees
	qboolean	shown;			// a teleporter's face shows it
	GLuint		cube;			// its picture
} place_t;

typedef struct
{
	vec3_t	mins, maxs;
	int		place;
} trigger_t;

// a way into a place: a teleporter's faces on one plane
typedef struct
{
	int				place;
	vec3_t			normal;		// facing out of them
	float			dist;
	vec3_t			mins, maxs;
	glteleview_t	view;
} way_t;

static place_t		places[MAX_PLACES];
static int			numplaces;
static trigger_t	triggers[MAX_TRIGGERS];
static int			numtriggers;
static way_t		ways[MAX_WAYS];
static int			numways;
static short		*surfway;		// per world surface: the way into it, -1 none
static int			numsurfway;
static GLuint		cubes[MAX_PLACES];	// kept from map to map, the places taking them in turn
static qboolean		pictured;		// this map's places, as lit when they were
static float		picturedas[8];

static PFNGLGENFRAMEBUFFERSPROC			qglGenFramebuffers;
static PFNGLBINDFRAMEBUFFERPROC			qglBindFramebuffer;
static PFNGLFRAMEBUFFERTEXTURE2DPROC	qglFramebufferTexture2D;
static PFNGLGENRENDERBUFFERSPROC		qglGenRenderbuffers;
static PFNGLBINDRENDERBUFFERPROC		qglBindRenderbuffer;
static PFNGLRENDERBUFFERSTORAGEPROC		qglRenderbufferStorage;
static PFNGLFRAMEBUFFERRENDERBUFFERPROC	qglFramebufferRenderbuffer;
static PFNGLCHECKFRAMEBUFFERSTATUSPROC	qglCheckFramebufferStatus;

static qboolean	fbo_ok;
static GLuint	fbo, depthbuffer;

/*
=============================================================================

WHERE THEY LEAD

=============================================================================
*/

typedef struct
{
	char	classname[64], targetname[64], target[64], origin[64], angle[32], angles[64], model[16];
} tentity_t;

static void Keep (char *dest, int size, char *value)
{
	strncpy (dest, value, size - 1);
	dest[size-1] = 0;
}

static char *ParseEntity (char *data, tentity_t *e)
{
	char	key[64];

	memset (e, 0, sizeof(*e));
	while (1)
	{
		data = COM_Parse (data);
		if (!data || com_token[0] == '}')
			return data;
		Keep (key, sizeof(key), com_token);
		data = COM_Parse (data);
		if (!data)
			return NULL;
		if (!strcmp (key, "classname"))
			Keep (e->classname, sizeof(e->classname), com_token);
		else if (!strcmp (key, "targetname"))
			Keep (e->targetname, sizeof(e->targetname), com_token);
		else if (!strcmp (key, "target"))
			Keep (e->target, sizeof(e->target), com_token);
		else if (!strcmp (key, "origin"))
			Keep (e->origin, sizeof(e->origin), com_token);
		else if (!strcmp (key, "angle"))
			Keep (e->angle, sizeof(e->angle), com_token);
		else if (!strcmp (key, "angles"))
			Keep (e->angles, sizeof(e->angles), com_token);
		else if (!strcmp (key, "model"))
			Keep (e->model, sizeof(e->model), com_token);
	}
}

// the places teleporters put you: where the player's eye is, turned as
// QuakeC turns them (by the destination's angles; "angle" -1 and -2, up
// and down, leave them facing east)
static void FindPlaces (void)
{
	tentity_t	e;
	place_t		*p;
	vec3_t		o, a;
	char		*data = cl.worldmodel->entities;

	while (data && (data = COM_Parse (data)) != NULL && com_token[0] == '{' && numplaces < MAX_PLACES)
	{
		data = ParseEntity (data, &e);
		if (strcmp (e.classname, "info_teleport_destination") || !e.targetname[0]
			|| sscanf (e.origin, "%f %f %f", &o[0], &o[1], &o[2]) != 3)
			continue;
		p = &places[numplaces++];
		memset (p, 0, sizeof(*p));
		Keep (p->name, sizeof(p->name), e.targetname);
		VectorCopy (o, p->eye);
		p->eye[2] += PLACE_RISE + EYE_HEIGHT;
		if (sscanf (e.angles, "%f %f %f", &a[0], &a[1], &a[2]) == 3)
			p->yaw = a[1];
		else if (e.angle[0])
			p->yaw = atof (e.angle) < 0 ? 0 : atof (e.angle);
	}
}

// the teleporters, by their triggers' boxes, and the places they lead
static void FindTriggers (void)
{
	tentity_t	e;
	trigger_t	*t;
	dmodel_t	*sub;
	char		*data = cl.worldmodel->entities;
	int			i, n;

	while (data && (data = COM_Parse (data)) != NULL && com_token[0] == '{' && numtriggers < MAX_TRIGGERS)
	{
		data = ParseEntity (data, &e);
		if (strcmp (e.classname, "trigger_teleport") || e.model[0] != '*')
			continue;
		n = atoi (e.model + 1);
		if (n <= 0 || n >= cl.worldmodel->numsubmodels)
			continue;
		for (i=0 ; i<numplaces ; i++)
			if (!strcmp (places[i].name, e.target))
				break;
		if (i == numplaces)
			continue;
		sub = &cl.worldmodel->submodels[n];
		t = &triggers[numtriggers++];
		VectorCopy (sub->mins, t->mins);
		VectorCopy (sub->maxs, t->maxs);
		t->place = i;
	}
}

// the place a teleporter's face at p leads: its trigger's, the nearest
// within reach; -1 none
static int PlaceAt (vec3_t p)
{
	float	d, near = PLACE_REACH * PLACE_REACH, out;
	int		i, k, place = -1;

	for (i=0 ; i<numtriggers ; i++)
	{
		d = 0;
		for (k=0 ; k<3 ; k++)
		{
			out = p[k] < triggers[i].mins[k] ? triggers[i].mins[k] - p[k]
				: p[k] > triggers[i].maxs[k] ? p[k] - triggers[i].maxs[k] : 0;
			d += out * out;
		}
		if (d <= near)
		{
			near = d;
			place = triggers[i].place;
		}
	}
	return place;
}

static qboolean Teleporter (msurface_t *s)
{
	char	name[16];
	int		i;

	if (!(s->flags & SURF_DRAWTURB))
		return false;
	for (i=0 ; i<15 && s->texinfo->texture->name[i] ; i++)
		name[i] = tolower (s->texinfo->texture->name[i]);
	name[i] = 0;
	return strstr (name, "tele") != NULL;		// as the liquids tell (gl_liquid.c)
}

/*
================
TurnFrom

From the way into a face (out of it, normal) to the way out of the place
it shows: looking straight in is looking straight out.  Through an
upright face, a turn about what's up, which keeps it up even for a half
turn, which has no one way of going between the two; otherwise the least
turn between them, so looking down into a pad on the floor is looking
straight out.  By columns.
================
*/
static void TurnFrom (vec3_t normal, float yaw, float *m)
{
	vec3_t	into, forward, k;
	float	a, c, s, t;

	VectorScale (normal, -1, into);
	forward[0] = cos (yaw * M_PI / 180);
	forward[1] = sin (yaw * M_PI / 180);
	forward[2] = 0;
	if (fabs (into[2]) < 0.1)
	{
		a = atan2 (forward[1], forward[0]) - atan2 (into[1], into[0]);
		k[0] = k[1] = 0;
		k[2] = 1;
		c = cos (a);
		s = sin (a);
	}
	else
	{
		CrossProduct (into, forward, k);
		s = VectorNormalize (k);
		c = DotProduct (into, forward);
	}
	t = 1 - c;
	m[0] = c + t * k[0] * k[0];
	m[1] = t * k[0] * k[1] + s * k[2];
	m[2] = t * k[0] * k[2] - s * k[1];
	m[3] = t * k[0] * k[1] - s * k[2];
	m[4] = c + t * k[1] * k[1];
	m[5] = t * k[1] * k[2] + s * k[0];
	m[6] = t * k[0] * k[2] + s * k[1];
	m[7] = t * k[1] * k[2] - s * k[0];
	m[8] = c + t * k[2] * k[2];
}

// each teleporter's face of the world's, with the way into the place it
// shows: by its place and its plane
static void FindWays (void)
{
	model_t		*w = cl.worldmodel;
	msurface_t	*s;
	glpoly_t	*poly;
	way_t		*way;
	vec3_t		mins, maxs, mid, n;
	float		*v, dist;
	int			i, j, k, place;

	surfway = malloc (w->numsurfaces * sizeof(short));
	if (!surfway)
		return;
	numsurfway = w->numsurfaces;
	for (i=0 ; i<numsurfway ; i++)
		surfway[i] = -1;

	for (i=0, s=w->surfaces ; i<w->nummodelsurfaces ; i++, s++)
	{
		if (!Teleporter (s) || !s->polys)
			continue;
		mins[0] = mins[1] = mins[2] = 99999;
		maxs[0] = maxs[1] = maxs[2] = -99999;
		for (poly=s->polys ; poly ; poly=poly->next)
			for (j=0, v=poly->verts[0] ; j<poly->numverts ; j++, v+=VERTEXSIZE)
				for (k=0 ; k<3 ; k++)
				{
					mins[k] = v[k] < mins[k] ? v[k] : mins[k];
					maxs[k] = v[k] > maxs[k] ? v[k] : maxs[k];
				}
		for (k=0 ; k<3 ; k++)
			mid[k] = 0.5 * (mins[k] + maxs[k]);
		place = PlaceAt (mid);
		if (place < 0)
			continue;
		VectorCopy (s->plane->normal, n);
		dist = s->plane->dist;
		if (s->flags & SURF_PLANEBACK)
		{
			VectorScale (n, -1, n);
			dist = -dist;
		}
		for (j=0, way=ways ; j<numways ; j++, way++)
			if (way->place == place && DotProduct (way->normal, n) > 0.999 && fabs (way->dist - dist) < 1)
				break;
		if (j == numways)
		{
			if (numways == MAX_WAYS)
				continue;
			numways++;
			memset (way, 0, sizeof(*way));
			way->place = place;
			VectorCopy (n, way->normal);
			way->dist = dist;
			VectorCopy (mins, way->mins);
			VectorCopy (maxs, way->maxs);
		}
		for (k=0 ; k<3 ; k++)
		{
			way->mins[k] = mins[k] < way->mins[k] ? mins[k] : way->mins[k];
			way->maxs[k] = maxs[k] > way->maxs[k] ? maxs[k] : way->maxs[k];
		}
		surfway[i] = j;
	}

	for (j=0, way=ways ; j<numways ; j++, way++)
	{
		for (k=0 ; k<3 ; k++)
			way->view.middle[k] = 0.5 * (way->mins[k] + way->maxs[k]);
		TurnFrom (way->normal, places[way->place].yaw, way->view.turn);
		way->view.portal[1] = PLACE_LIGHT;
		way->view.portal[2] = PLACE_DEPTH;
		places[way->place].shown = true;
	}
}

/*
================
R_TeleportNewMap

Once the map's surfaces are built: its teleporters and where they lead,
to be pictured when it's first drawn
================
*/
void R_TeleportNewMap (void)
{
	int		i, n;

	numplaces = numtriggers = numways = 0;
	free (surfway);
	surfway = NULL;
	numsurfway = 0;
	pictured = false;
	if (!cl.worldmodel || !cl.worldmodel->entities)
		return;
	FindPlaces ();
	FindTriggers ();
	FindWays ();
	for (i=n=0 ; i<numplaces ; i++)
		if (places[i].shown)
			places[i].cube = cubes[n++];		// 0 until first made
}

/*
=============================================================================

PICTURING THEM

=============================================================================
*/

static GLuint NewCube (void)
{
	GLuint	tex;
	int		face;

	tex = texture_extension_number++;		// as GLQuake names all its textures
	glBindTexture (GL_TEXTURE_CUBE_MAP, tex);
	glTexParameteri (GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	glTexParameteri (GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	glTexParameteri (GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri (GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	glTexParameteri (GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
	for (face=0 ; face<6 ; face++)
		glTexImage2D (GL_TEXTURE_CUBE_MAP_POSITIVE_X + face, 0, GL_RGBA8, PLACE_SIZE, PLACE_SIZE, 0, GL_RGBA,
			GL_UNSIGNED_BYTE, NULL);
	glBindTexture (GL_TEXTURE_CUBE_MAP, 0);
	return tex;
}

// how the world's lit, as the pictures are taken
static void LitAs (float *as)
{
	as[0] = E_Active ();
	as[1] = E_Baked ();
	as[2] = r_contrast.value;
	as[3] = r_maplights.value;
	as[4] = gl_fullbrights.value;
	as[5] = gl_overbright.value;
	as[6] = r_lit.value;
	as[7] = r_pixellight.value;
}

static void Picture (void)
{
	place_t	*p;
	float	clear[4];
	GLint	depthfunc;
	double	start = Sys_FloatTime ();
	int		i, n, face;
	qboolean	fog;

	glGetFloatv (GL_COLOR_CLEAR_VALUE, clear);
	glGetIntegerv (GL_DEPTH_FUNC, &depthfunc);
	fog = glIsEnabled (GL_FOG);
	glDisable (GL_FOG);
	glDisable (GL_BLEND);
	glDisable (GL_ALPHA_TEST);
	glDisable (GL_CULL_FACE);		// R_DrawPicture draws only what faces the eye
	glEnable (GL_DEPTH_TEST);
	glDepthMask (1);
	glDepthFunc (GL_LEQUAL);
	glDepthRange (0, 1);
	glClearColor (0, 0, 0, 1);
	qglBindFramebuffer (GL_FRAMEBUFFER, fbo);
	qglFramebufferRenderbuffer (GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, depthbuffer);
	glViewport (0, 0, PLACE_SIZE, PLACE_SIZE);
	glMatrixMode (GL_PROJECTION);
	glLoadIdentity ();
	glFrustum (-4, 4, -4, 4, 4, 8192);

	for (i=n=0, p=places ; i<numplaces && fbo_ok ; i++, p++)
	{
		if (!p->shown)
			continue;
		if (!p->cube)
			p->cube = cubes[n] = NewCube ();
		n++;
		for (face=0 ; face<6 ; face++)
		{
			qglFramebufferTexture2D (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_CUBE_MAP_POSITIVE_X + face, p->cube, 0);
			if (qglCheckFramebufferStatus (GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
			{
				Con_Printf ("No teleporter views: the framebuffer isn't complete\n");
				fbo_ok = false;
				break;
			}
			glClear (GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
			R_CubeFace (face, p->eye);
			R_DrawPicture (p->eye);
		}
	}

	qglBindFramebuffer (GL_FRAMEBUFFER, 0);
	glMatrixMode (GL_MODELVIEW);
	glClearColor (clear[0], clear[1], clear[2], clear[3]);
	glDepthFunc (depthfunc);
	glDepthRange (gldepthmin, gldepthmax);
	if (fog)
		glEnable (GL_FOG);
	else
		glDisable (GL_FOG);
	glColor4f (1, 1, 1, 1);
	Con_DPrintf ("Teleporters: pictured %i places in %.1f ms\n", n, (Sys_FloatTime () - start) * 1000);
}

/*
================
R_TeleportFrame

Before the view: the places pictured, the first time the map's drawn or
when how it's lit has changed
================
*/
void R_TeleportFrame (void)
{
	float	as[8];

	if (!numways || !fbo_ok || !ENHANCED (r_teleportviews) || !ENHANCED (r_liquids))
		return;
	LitAs (as);
	if (pictured && !memcmp (as, picturedas, sizeof(as)))
		return;
	Picture ();
	memcpy (picturedas, as, sizeof(as));
	pictured = fbo_ok;
}

/*
================
R_TeleportView

What a world surface drawn with the liquids shows, if it's a teleporter's
face and its place is pictured; NULL if not
================
*/
const glteleview_t *R_TeleportView (msurface_t *s)
{
	way_t	*way;
	int		i;

	if (!pictured || !surfway || !ENHANCED (r_teleportviews))
		return NULL;
	i = s - cl.worldmodel->surfaces;
	if (i < 0 || i >= numsurfway || surfway[i] < 0)
		return NULL;
	way = &ways[surfway[i]];
	way->view.cube = places[way->place].cube;
	way->view.portal[0] = ENHANCED (r_teleportviews) > 1 ? 1 : ENHANCED (r_teleportviews);
	return &way->view;
}

void R_TeleportInit (void)
{
	Cvar_RegisterVariable (&r_teleportviews);
	Cvar_RegisterVariable (&r_teleportlayers);

	qglGenFramebuffers = SDL_GL_GetProcAddress ("glGenFramebuffers");
	qglBindFramebuffer = SDL_GL_GetProcAddress ("glBindFramebuffer");
	qglFramebufferTexture2D = SDL_GL_GetProcAddress ("glFramebufferTexture2D");
	qglGenRenderbuffers = SDL_GL_GetProcAddress ("glGenRenderbuffers");
	qglBindRenderbuffer = SDL_GL_GetProcAddress ("glBindRenderbuffer");
	qglRenderbufferStorage = SDL_GL_GetProcAddress ("glRenderbufferStorage");
	qglFramebufferRenderbuffer = SDL_GL_GetProcAddress ("glFramebufferRenderbuffer");
	qglCheckFramebufferStatus = SDL_GL_GetProcAddress ("glCheckFramebufferStatus");
	fbo_ok = qglGenFramebuffers && qglBindFramebuffer && qglFramebufferTexture2D && qglGenRenderbuffers
		&& qglBindRenderbuffer && qglRenderbufferStorage && qglFramebufferRenderbuffer && qglCheckFramebufferStatus;
	if (!fbo_ok)
	{
		Con_Printf ("No teleporter views: framebuffers missing\n");
		return;
	}
	qglGenFramebuffers (1, &fbo);
	qglGenRenderbuffers (1, &depthbuffer);
	qglBindRenderbuffer (GL_RENDERBUFFER, depthbuffer);
	qglRenderbufferStorage (GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, PLACE_SIZE, PLACE_SIZE);
	qglBindRenderbuffer (GL_RENDERBUFFER, 0);
}
