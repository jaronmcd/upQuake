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
// gl_portal.c -- the mirrors and portals of Quake III's maps
//
// A surface whose shader says "portal" shows another place under its stages:
// what a camera sees that the map has put there, or with no camera what's
// before it.  As in Quake III, the eye is moved through the surface: where it
// is from that, there it's put from the camera, and what's between the two is
// cut away.  The world and what's in it are drawn from there into a picture as
// large as the view, before the view itself, and the surface then shows the
// piece of it that it covers.
//
// What's under its stages is black where there's no picture: too far off to be
// seen through, in another portal's picture, or with r_reflections 0.  Liquids
// are the map's own in these, not gl_liquid.c's.

#include <SDL.h>
#include "quakedef.h"
#include "upfx.h"
#include "gameplay.h"
#include "gl_q3model.h"
#include "q2native.h"

void R_SetupGL (void);
void R_SetFrustum (void);
void R_MarkLeaves (void);
void R_DrawEntitiesOnList (void);
void R_DrawShells (void);

cvar_t	r_reflections = {"r_reflections", "2", true};	// mirrors and portals: 0 black, 1 at half the size, 2 whole

#define	MAX_PICTURED	4			// in sight at once
#define	LOOK_SIDE		5			// places on a surface each way that are looked for behind walls
#define	SWAY_SPEED		3			// radians a second, as Quake III's cameras do
#define	SWAY_FAR		4			// degrees

typedef struct
{
	GLuint	texture;
	int		width, height;
	int		surface;				// -1: none's yet, on this map
} pictured_t;

qboolean	r_portalview;			// the view being drawn is a portal's

static pictured_t	pictured[MAX_PICTURED];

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
static int		depthwidth, depthheight;

void R_PortalNewMap (void)
{
	const q3scene_t	*scene = cl.worldmodel ? cl.worldmodel->quake3 : NULL;
	int		i;

	for (i=0 ; i<MAX_PICTURED ; i++)
		pictured[i].surface = -1;
	for (i=0 ; scene && i<scene->numportals ; i++)
		Con_DPrintf ("%s at %.0f %.0f %.0f facing %.1f %.1f %.1f\n", scene->portals[i].mirror ? "Mirror" : "Portal", scene->portals[i].origin[0],
			scene->portals[i].origin[1], scene->portals[i].origin[2], scene->portals[i].normal[0], scene->portals[i].normal[1], scene->portals[i].normal[2]);
}

/*
================
R_PortalPicture

What a world surface of a Quake III map shows, and the matrix that takes a
place in the world to its own on the picture.  0 for black
================
*/
GLuint R_PortalPicture (int surface, float *matrix)
{
	static const float	half[16] = {0.5f, 0, 0, 0, 0, 0.5f, 0, 0, 0, 0, 0.5f, 0, 0.5f, 0.5f, 0.5f, 1};
	float	project[16], view[16];
	int		i;

	if (r_portalview || !fbo_ok || r_reflections.value <= 0)
		return 0;
	for (i=0 ; i<MAX_PICTURED ; i++)
		if (pictured[i].surface == surface)
			break;
	if (i == MAX_PICTURED)
		return 0;
	glGetFloatv (GL_PROJECTION_MATRIX, project);
	glGetFloatv (GL_MODELVIEW_MATRIX, view);
	glPushMatrix ();
	glLoadMatrixf (half);
	glMultMatrixf (project);
	glMultMatrixf (view);
	glGetFloatv (GL_TEXTURE_MATRIX, matrix);
	glPopMatrix ();
	return pictured[i].texture;
}

// whether any of a surface can be seen from the eye, and how far off its nearest corner is
static qboolean InSight (const q3scene_t *scene, q3portal_t *p)
{
	const q3surface_t	*s = &scene->surfaces[p->surface];
	const q3vert_t		*v = scene->verts + s->firstvert;
	const byte	*vis;
	vec3_t		at, off;
	trace_t		trace;
	float		nearest = 1e9f;
	int			i, j, k, leaf;

	VectorSubtract (r_origin, p->origin, off);
	if (DotProduct (off, p->normal) <= 0 || R_CullBox ((float *)s->mins, (float *)s->maxs))
		return false;
	for (i=0 ; i<s->numverts && p->range > 0 ; i++)
	{
		VectorSubtract (v[i].xyz, r_origin, off);
		nearest = fminf (nearest, Length (off));
	}
	if (p->range > 0 && nearest > p->range)
		return false;

	vis = Mod_LeafPVS (r_viewleaf, cl.worldmodel);
	for (leaf=1 ; leaf<=cl.worldmodel->numleafs && leaf<=scene->numleafs ; leaf++)
		if (vis[(leaf-1)>>3] & (1<<((leaf-1)&7)))
		{
			for (j=0 ; j<scene->leafs[leaf][1] && scene->leafsurfaces[scene->leafs[leaf][0] + j] != p->surface ; j++)
				;
			if (j < scene->leafs[leaf][1])
				break;
		}
	if (leaf > cl.worldmodel->numleafs || leaf > scene->numleafs)
		return false;

	// a sliver missed here shows what it last did
	for (i=0 ; i<LOOK_SIDE ; i++)
		for (j=0 ; j<LOOK_SIDE ; j++)
		{
			vec3_t	side, up;

			PerpendicularVector (side, p->normal);
			CrossProduct (p->normal, side, up);
			for (k=0 ; k<3 ; k++)
				at[k] = (s->mins[k] + s->maxs[k]) / 2;
			nearest = 0;
			for (k=0 ; k<3 ; k++)
				nearest += (s->maxs[k] - s->mins[k]) * (s->maxs[k] - s->mins[k]);
			nearest = sqrtf (nearest) * 0.48f;
			VectorMA (at, nearest * (2.0f * i / (LOOK_SIDE - 1) - 1), side, at);
			VectorMA (at, nearest * (2.0f * j / (LOOK_SIDE - 1) - 1), up, at);
			for (k=0 ; k<3 ; k++)
				at[k] = at[k] < s->mins[k] ? s->mins[k] : at[k] > s->maxs[k] ? s->maxs[k] : at[k];
			VectorMA (at, 3, p->normal, at);
			memset (&trace, 0, sizeof(trace));
			trace.fraction = 1;
			CL_TraceWorld (r_origin, at, &trace);
			if (trace.fraction == 1)
				return true;
		}
	return false;
}

// a place or a way from one set of axes to the same in another
static void Through (vec3_t from[3], vec3_t to[3], vec3_t v)
{
	vec3_t	in;
	int		i;

	VectorCopy (v, in);
	VectorCopy (vec3_origin, v);
	for (i=0 ; i<3 ; i++)
		VectorMA (v, DotProduct (in, from[i]), to[i], v);
}

// the eye put where the portal has it, and what the view's kept as set to match
static void MoveEye (q3portal_t *p, vec3_t cut, float *cutdist)
{
	vec3_t	surface[3], camera[3], side, off;
	float	turn, m[16];
	int		i;

	VectorCopy (p->normal, surface[0]);
	PerpendicularVector (surface[1], surface[0]);
	CrossProduct (surface[0], surface[1], surface[2]);
	if (p->mirror)
	{
		VectorScale (surface[0], -1, camera[0]);
		VectorCopy (surface[1], camera[1]);
		VectorCopy (surface[2], camera[2]);
	}
	else
	{
		VectorScale (p->dir, -1, camera[0]);
		PerpendicularVector (side, p->dir);
		turn = p->roll;
		if (p->sways)
			turn = p->turns ? fmod (cl.time * p->turns, 1) * 360 : p->roll + sin (cl.time * SWAY_SPEED) * SWAY_FAR;
		RotatePointAroundVector (camera[1], camera[0], side, turn);
		CrossProduct (camera[0], camera[1], camera[2]);
	}
	VectorScale (camera[0], -1, cut);
	*cutdist = DotProduct (p->camera, cut);

	VectorSubtract (r_origin, p->origin, off);
	Through (surface, camera, off);
	VectorAdd (p->camera, off, r_origin);
	Through (surface, camera, vpn);
	Through (surface, camera, vright);
	Through (surface, camera, vup);
	VectorCopy (r_origin, r_refdef.vieworg);
	r_refdef.viewangles[PITCH] = -asinf (fmaxf (-1, fminf (1, vpn[2]))) / M_PI * 180;
	r_refdef.viewangles[YAW] = atan2f (vpn[1], vpn[0]) / M_PI * 180;
	r_refdef.viewangles[ROLL] = atan2f (-vright[2], vup[2]) / M_PI * 180;

	for (i=0 ; i<3 ; i++)
	{
		m[i*4] = vright[i];
		m[i*4+1] = vup[i];
		m[i*4+2] = -vpn[i];
		m[i*4+3] = 0;
	}
	m[12] = -DotProduct (r_origin, vright);
	m[13] = -DotProduct (r_origin, vup);
	m[14] = DotProduct (r_origin, vpn);
	m[15] = 1;
	glMatrixMode (GL_MODELVIEW);
	glLoadMatrixf (m);
	memcpy (r_world_matrix, m, sizeof(m));
}

// The nearest plane moved onto the one that what's behind is cut away by (Lengyel's): no shader has to know of it
static void CutBehind (const vec3_t cut, float cutdist)
{
	float	m[16], c[4], q[4], scale;

	c[0] = DotProduct (cut, vright);
	c[1] = DotProduct (cut, vup);
	c[2] = -DotProduct (cut, vpn);
	c[3] = DotProduct (cut, r_origin) - cutdist;
	if (c[3] > -R_NEAR_CLIP)
		return;				// the eye's all but on it
	glMatrixMode (GL_PROJECTION);
	glGetFloatv (GL_PROJECTION_MATRIX, m);
	q[0] = ((c[0] > 0) - (c[0] < 0) + m[8]) / m[0];
	q[1] = ((c[1] > 0) - (c[1] < 0) + m[9]) / m[5];
	q[2] = -1;
	q[3] = (1 + m[10]) / m[14];
	scale = c[0]*q[0] + c[1]*q[1] + c[2]*q[2] + c[3]*q[3];
	if (scale > 0)
	{
		scale = 2 / scale;
		m[2] = c[0] * scale;
		m[6] = c[1] * scale;
		m[10] = c[2] * scale + 1;
		m[14] = c[3] * scale;
		glLoadMatrixf (m);
	}
	glMatrixMode (GL_MODELVIEW);
}

static qboolean MakeRoom (pictured_t *to, int width, int height)
{
	if (!to->texture || to->width != width || to->height != height)
	{
		if (!to->texture)
			to->texture = texture_extension_number++;	// as GLQuake names all its textures
		glBindTexture (GL_TEXTURE_2D, to->texture);
		glTexImage2D (GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
		glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
		glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
		glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
		glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
		currenttexture = -1;
		to->width = width;
		to->height = height;
	}
	if (depthwidth != width || depthheight != height)
	{
		qglBindRenderbuffer (GL_RENDERBUFFER, depthbuffer);
		qglRenderbufferStorage (GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, width, height);
		qglBindRenderbuffer (GL_RENDERBUFFER, 0);
		depthwidth = width;
		depthheight = height;
	}
	qglBindFramebuffer (GL_FRAMEBUFFER, fbo);
	qglFramebufferRenderbuffer (GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, depthbuffer);
	qglFramebufferTexture2D (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, to->texture, 0);
	if (qglCheckFramebufferStatus (GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE)
		return true;
	qglBindFramebuffer (GL_FRAMEBUFFER, 0);
	Con_Printf ("No mirrors or portals: the framebuffer isn't complete\n");
	fbo_ok = false;
	return false;
}

static void Picture (q3portal_t *p, pictured_t *to)
{
	extern cvar_t	chase_active;
	entity_t	*body;
	refdef_t	refdef = r_refdef;
	mleaf_t		*leaf = r_viewleaf;
	double		oldtime = cl.oldtime;
	vec3_t		origin, forward, right, up, cut, at;
	mplane_t	planes[4];
	float		clear[4], chase = chase_active.value, near = gldepthmin, far = gldepthmax, cutdist;
	GLint		depthfunc, viewport[4];
	int			i, own = -1, width, height, contents = r_viewcontents;

	VectorCopy (r_origin, origin);
	VectorCopy (vpn, forward);
	VectorCopy (vright, right);
	VectorCopy (vup, up);
	memcpy (planes, frustum, sizeof(planes));

	R_SetupGL ();
	glGetIntegerv (GL_VIEWPORT, viewport);
	width = r_reflections.value >= 2 ? viewport[2] : (viewport[2] + 1) / 2;
	height = r_reflections.value >= 2 ? viewport[3] : (viewport[3] + 1) / 2;
	if (width < 1 || height < 1 || !MakeRoom (to, width, height))
		return;
	glGetFloatv (GL_COLOR_CLEAR_VALUE, clear);
	glGetIntegerv (GL_DEPTH_FUNC, &depthfunc);
	gldepthmin = 0;
	gldepthmax = 1;
	glDepthFunc (GL_LEQUAL);
	glDepthRange (0, 1);
	glDepthMask (1);
	glColorMask (1, 1, 1, 1);
	glViewport (0, 0, width, height);
	glClearColor (0, 0, 0, 1);
	glClear (GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
	glFrontFace (p->mirror ? GL_CW : GL_CCW);

	r_portalview = true;
	cl.oldtime = cl.time;			// nothing moves on for being drawn twice
	MoveEye (p, cut, &cutdist);
	CutBehind (cut, cutdist);
	R_SetFrustum ();
	VectorMA (p->camera, 8, cut, at);
	r_viewleaf = Mod_PointInLeaf (at, cl.worldmodel);
	r_viewcontents = World_PointContents (cl.worldmodel, at);
	r_oldviewleaf = NULL;
	R_ShadowView ();
	R_MarkLeaves ();

	// one's own body is seen in it, as it is by the chase camera
	body = &cl_entities[CL_ViewBody ()];
	if (!chase && !v_frozenbody && body->model && cl.stats[STAT_HEALTH] > 0 && !cl.intermission && cl_numvisedicts < MAX_VISEDICTS)
	{
		own = cl_numvisedicts;
		cl_visedicts[cl_numvisedicts++] = body;
	}
	chase_active.value = 1;

	R_DrawWorld ();
	R_DrawEntitiesOnList ();
	GL_DisableMultitexture ();
	R_RenderDlights ();
	R_Quake3DrawLater ();
	R_DrawParticles ();
	CL_Q2DrawBeams ();
	CL_Q2NDrawBeams ();
	R_Q3DrawLater ();
	CL_Q3DrawEffects (UP_BOTH);
	R_DrawUpEffects (UP_BOTH);
	R_DrawTranslucentEntities ();
	R_DrawShells ();

	chase_active.value = chase;
	if (own >= 0)
	{	// the world may have added its own after it
		for (i=own ; i<cl_numvisedicts-1 ; i++)
			cl_visedicts[i] = cl_visedicts[i+1];
		cl_numvisedicts--;
	}
	cl.oldtime = oldtime;
	r_portalview = false;

	qglBindFramebuffer (GL_FRAMEBUFFER, 0);
	glFrontFace (GL_CCW);
	glClearColor (clear[0], clear[1], clear[2], clear[3]);
	gldepthmin = near;
	gldepthmax = far;
	glDepthRange (near, far);
	glDepthFunc (depthfunc);
	r_refdef = refdef;
	r_viewleaf = leaf;
	r_viewcontents = contents;
	r_oldviewleaf = NULL;
	VectorCopy (origin, r_origin);
	VectorCopy (forward, vpn);
	VectorCopy (right, vright);
	VectorCopy (up, vup);
	memcpy (frustum, planes, sizeof(planes));
	to->surface = p->surface;
}

/*
================
R_PortalFrame

Before the view, whose frustum's set: what each mirror and portal in it shows
================
*/
void R_PortalFrame (void)
{
	const q3scene_t	*scene;
	int		i, k, slot = 0;

	if (!fbo_ok || envmap || r_portalview || r_reflections.value <= 0 || !R_Quake3World ())
		return;
	scene = cl.worldmodel->quake3;
	for (i=0 ; i<scene->numportals && slot < MAX_PICTURED ; i++)
	{
		if (!InSight (scene, &scene->portals[i]))
			continue;
		for (k=0 ; k<MAX_PICTURED ; k++)
			if (pictured[k].surface == scene->portals[i].surface && k != slot)
				pictured[k].surface = -1;
		Picture (&scene->portals[i], &pictured[slot++]);
		if (!fbo_ok)
			return;
	}
}

void R_PortalInit (void)
{
	Cvar_RegisterVariable (&r_reflections);
	R_PortalNewMap ();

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
		Con_Printf ("No mirrors or portals: framebuffers missing\n");
		return;
	}
	qglGenFramebuffers (1, &fbo);
	qglGenRenderbuffers (1, &depthbuffer);
	qglBindRenderbuffer (GL_RENDERBUFFER, depthbuffer);
	qglRenderbufferStorage (GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, 1, 1);
	qglBindRenderbuffer (GL_RENDERBUFFER, 0);
	depthwidth = depthheight = 1;
}
