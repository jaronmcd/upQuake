/*
Copyright (C) 1996-1997 Id Software, Inc.
Copyright (C) 2026 the upQuake developers
Modified by the upQuake developers on 2026-12-03, 2026-12-09,
2026-12-13, 2026-12-15, 2026-12-16, 2026-12-17, 2026-12-18, 2026-12-27, 2026-12-28, 2026-12-29, 2026-12-30, 2027-01-01.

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
// r_main.c

#include <SDL.h>
#include "quakedef.h"
#include "upfx.h"
#include "q2native.h"
#include "gameplay.h"
#include "gl_q3model.h"

entity_t	r_worldentity;

qboolean	r_cache_thrash;		// compatability

vec3_t		modelorg, r_entorigin;
entity_t	*currententity;

int			r_visframecount;	// bumped when going to a new PVS
int			r_framecount;		// used for dlight push checking

mplane_t	frustum[4];

int			c_brush_polys, c_alias_polys;

qboolean	envmap;				// true during envmap command capture 

int			currenttexture = -1;		// to avoid unnecessary texture sets

int			cnttextures[2] = {-1, -1};     // cached

int			particletexture;	// little dot for particles
int			playertextures;		// up to 16 color translated skins

int			mirrortexturenum;	// quake texturenum, not gltexturenum
qboolean	mirror;
mplane_t	*mirror_plane;

//
// view origin
//
vec3_t	vup;
vec3_t	vpn;
vec3_t	vright;
vec3_t	r_origin;

float	r_world_matrix[16];
float	r_base_world_matrix[16];

//
// screen size info
//
refdef_t	r_refdef;

mleaf_t		*r_viewleaf, *r_oldviewleaf;
int			r_viewcontents;

texture_t	*r_notexture_mip;

int		d_lightstylevalue[256];	// 8.8 fraction of base light value


void R_MarkLeaves (void);

cvar_t	r_norefresh = {"r_norefresh","0"};
cvar_t	r_drawentities = {"r_drawentities","1"};
cvar_t	r_drawviewmodel = {"r_drawviewmodel","1"};
cvar_t	r_speeds = {"r_speeds","0"};
cvar_t	r_fullbright = {"r_fullbright","0"};
cvar_t	r_lightmap = {"r_lightmap","0"};
cvar_t	r_shadows = {"r_shadows","0"};
cvar_t	r_mirroralpha = {"r_mirroralpha","1"};
cvar_t	r_wateralpha = {"r_wateralpha","1"};
cvar_t	r_dynamic = {"r_dynamic","1"};
cvar_t	r_novis = {"r_novis","0"};

cvar_t	gl_finish = {"gl_finish","0"};
cvar_t	gl_clear = {"gl_clear","0"};
cvar_t	gl_cull = {"gl_cull","1"};
cvar_t	gl_texsort = {"gl_texsort","1"};
cvar_t	gl_smoothmodels = {"gl_smoothmodels","1"};
cvar_t	gl_affinemodels = {"gl_affinemodels","0"};
cvar_t	gl_polyblend = {"gl_polyblend","1"};
// 0: dynamic lights light the walls, as in software; 1: GLQuake's glow balls
cvar_t	gl_flashblend = {"gl_flashblend","0"};
cvar_t	gl_playermip = {"gl_playermip","0"};
cvar_t	gl_nocolors = {"gl_nocolors","0"};
cvar_t	gl_keeptjunctions = {"gl_keeptjunctions","0"};
cvar_t	gl_reporttjunctions = {"gl_reporttjunctions","0"};
cvar_t	gl_doubleeyes = {"gl_doubleeys", "1"};

extern	cvar_t	gl_ztrick;

/*
=================
R_CullBox

Returns true if the box is completely outside the frustom
=================
*/
qboolean R_CullBox (vec3_t mins, vec3_t maxs)
{
	int		i;

	for (i=0 ; i<4 ; i++)
		if (BoxOnPlaneSide (mins, maxs, &frustum[i]) == 2)
			return true;
	return false;
}


void R_RotateForEntity (entity_t *e)
{
    glTranslatef (e->origin[0],  e->origin[1],  e->origin[2]);

    glRotatef (e->angles[1],  0, 0, 1);
    glRotatef (-e->angles[0],  0, 1, 0);
    glRotatef (e->angles[2],  1, 0, 0);
}

/*
=============================================================

  SPRITE MODELS

=============================================================
*/

/*
================
R_GetSpriteFrame
================
*/
mspriteframe_t *R_GetSpriteFrame (entity_t *currententity)
{
	msprite_t		*psprite;
	mspritegroup_t	*pspritegroup;
	mspriteframe_t	*pspriteframe;
	int				i, numframes, frame;
	float			*pintervals, fullinterval, targettime, time;

	psprite = currententity->model->cache.data;
	frame = currententity->frame;

	if ((frame >= psprite->numframes) || (frame < 0))
	{
		Con_Printf ("R_DrawSprite: no such frame %d\n", frame);
		frame = 0;
	}

	if (psprite->frames[frame].type == SPR_SINGLE)
	{
		pspriteframe = psprite->frames[frame].frameptr;
	}
	else
	{
		pspritegroup = (mspritegroup_t *)psprite->frames[frame].frameptr;
		pintervals = pspritegroup->intervals;
		numframes = pspritegroup->numframes;
		fullinterval = pintervals[numframes-1];

		time = cl.time + currententity->syncbase;

	// when loading in Mod_LoadSpriteGroup, we guaranteed all interval values
	// are positive, so we don't have to worry about division by 0
		targettime = time - ((int)(time / fullinterval)) * fullinterval;

		for (i=0 ; i<(numframes-1) ; i++)
		{
			if (pintervals[i] > targettime)
				break;
		}

		pspriteframe = pspritegroup->frames[i];
	}

	return pspriteframe;
}


/*
=================
R_DrawSpriteModel

=================
*/
void R_DrawSpriteModel (entity_t *e)
{
	vec3_t	point;
	mspriteframe_t	*frame;
	float		*up, *right;
	vec3_t		v_forward, v_right, v_up;
	msprite_t		*psprite;

	// QuakeC also sends a fireball sprite with a rocket or grenade.
	if (!strcmp (e->model->name, "progs/s_explod.spr") && R_WaterBlastAt (e->origin, point))
		return;

	// don't even bother culling, because it's just a single
	// polygon without a surface cache
	frame = R_GetSpriteFrame (e);
	psprite = currententity->model->cache.data;

	if (psprite->type == SPR_ORIENTED)
	{	// bullet marks on walls
		AngleVectors (currententity->angles, v_forward, v_right, v_up);
		up = v_up;
		right = v_right;
	}
	else
	{	// normal sprite
		up = vup;
		right = vright;
	}

	glColor3f (1,1,1);

	GLSL_Disable ();
	GL_DisableMultitexture();

    GL_Bind(frame->gl_texturenum);

	glEnable (GL_ALPHA_TEST);
	glBegin (GL_QUADS);

	glTexCoord2f (0, 1);
	VectorMA (e->origin, frame->down, up, point);
	VectorMA (point, frame->left, right, point);
	glVertex3fv (point);

	glTexCoord2f (0, 0);
	VectorMA (e->origin, frame->up, up, point);
	VectorMA (point, frame->left, right, point);
	glVertex3fv (point);

	glTexCoord2f (1, 0);
	VectorMA (e->origin, frame->up, up, point);
	VectorMA (point, frame->right, right, point);
	glVertex3fv (point);

	glTexCoord2f (1, 1);
	VectorMA (e->origin, frame->down, up, point);
	VectorMA (point, frame->right, right, point);
	glVertex3fv (point);
	
	glEnd ();

	glDisable (GL_ALPHA_TEST);
}

/*
=============================================================

  ALIAS MODELS

=============================================================
*/


#define NUMVERTEXNORMALS	162

float	r_avertexnormals[NUMVERTEXNORMALS][3] = {
#include "anorms.h"
};

vec3_t	shadevector;
float	shadelight, ambientlight;
vec3_t	shadetint = {1, 1, 1};		// shadelight's colour, from the map's .lit

// precalculated dot products for quantized angles
#define SHADEDOT_QUANT 16
float	r_avertexnormal_dots[SHADEDOT_QUANT][256] =
#include "anorm_dots.h"
;

float	*shadedots = r_avertexnormal_dots[0];

int		lastposes[2];
float	lastblend;

/*
=============
R_PlayerBlends

Whether the player's model blends from one frame to the next: only along
its runs and stands, as it recovers after a shot or a swing, and through
pain and death after their first frame.  Firing, the first frame of a
reaction and the change from one action to another show at once.
=============
*/
static int R_FrameNumber (char *name, int prefix)
{
	int		i, n;

	if (!name[prefix] || name[prefix] == '0' || strlen (name + prefix) > 2)
		return -1;
	for (i = prefix, n = 0 ; name[i] ; i++)
	{
		if (name[i] < '0' || name[i] > '9')
			return -1;
		n = n*10 + name[i] - '0';
	}
	return n;
}

static qboolean R_PlayerBlends (char *from, char *to)
{
	static const struct
	{
		char		*prefix;
		int			first, last;
		qboolean	loop;
	} steps[] =
	{
		{"rockrun", 1, 6, true}, {"axrun", 1, 6, true},
		{"stand", 1, 5, true}, {"axstnd", 1, 12, true},
		{"shotatt", 3, 6, false}, {"rockatt", 2, 6, false},
		{"axattb", 3, 4, false}, {"axattc", 3, 4, false},
		{"axattd", 3, 4, false}, {"axatt", 3, 4, false},
		{"pain", 2, 6, false}, {"axpain", 2, 6, false},
		{"axdeth", 2, 9, false}, {"deatha", 2, 11, false},
		{"deathb", 2, 9, false}, {"deathc", 2, 15, false},
		{"deathd", 2, 9, false}, {"deathe", 2, 9, false}
	};
	int		i, len, a, b;

	for (i=0 ; i<sizeof(steps)/sizeof(steps[0]) ; i++)
	{
		len = strlen (steps[i].prefix);
		if (Q_strncasecmp (from, steps[i].prefix, len) || Q_strncasecmp (to, steps[i].prefix, len))
			continue;
		a = R_FrameNumber (from, len);
		b = R_FrameNumber (to, len);
		if (a < steps[i].first || a > steps[i].last || (a == steps[i].last && !steps[i].loop))
			return false;
		return b == (a == steps[i].last ? steps[i].first : a + 1);
	}
	return false;
}

/*
=============
R_ViewWeaponBlends

Whether the weapon in your hands blends from one frame to the next: only as
it settles after a shot or a swing.  Firing shows at once, and the nailguns
and the lightning gun, never still while they fire, don't blend at all, nor
does a weapon not laid out as id's are.
=============
*/
static qboolean R_ViewWeaponBlends (model_t *m, aliashdr_t *hdr, int from, int to)
{
	char	*name = m->name;

	if (hdr->numframes == 7 && (!Q_strcasecmp (name, "progs/v_shot.mdl")
		|| !Q_strcasecmp (name, "progs/v_shot2.mdl") || !Q_strcasecmp (name, "progs/v_rock.mdl")
		|| !Q_strcasecmp (name, "progs/v_rock2.mdl")))
		return (from >= 2 && from < 6 && to == from + 1) || (from == 6 && to == 0);
	if (hdr->numframes == 9 && !Q_strcasecmp (name, "progs/v_axe.mdl"))
		return (from == 3 && to == 4) || (from == 7 && to == 8) || ((from == 4 || from == 8) && to == 0);
	return false;
}

// the frame a pose belongs to
static int R_PoseFrame (aliashdr_t *hdr, int pose)
{
	int		i;

	for (i=0 ; i<hdr->numframes ; i++)
		if (pose >= hdr->frames[i].firstpose && pose < hdr->frames[i].firstpose + hdr->frames[i].numposes)
			return i;
	return -1;
}

// Keep the firing pose on the shot. Interpolate the kick, recovery and
// return to movement using the player's original frames. Pick a small
// timing variation once per shot, independent of the game's random stream.
static qboolean R_PlayerShot (entity_t *e, char *from, char *to)
{
	static const struct { char *name; int count, kickend; } shots[] = {
		{"shotatt", 6, 3}, {"rockatt", 6, 2}, {"nailatt", 2, 2}, {"light", 2, 2}
	};
	int		i, len, a, b;
	unsigned	seed;

	for (i=0 ; i<sizeof(shots)/sizeof(shots[0]) ; i++)
	{
		len = strlen (shots[i].name);
		if (Q_strncasecmp (from, shots[i].name, len))
			continue;
		a = R_FrameNumber (from, len);
		if (a < 1 || a > shots[i].count || !R_HeldParts (e->model))
			return false;
		b = Q_strncasecmp (to, shots[i].name, len) ? -1 : R_FrameNumber (to, len);
		if (a == 1)
		{
			seed = (unsigned)(e->msgtime * 1000) ^ ((unsigned)(e - cl_entities) * 0x9e3779b9u);
			seed = (seed ^ (seed >> 16)) * 0x7feb352du;
			e->shotvariation = ((seed >> 24) / 255.0f - 0.5f) * 0.32f;
		}
		if (b == a + 1 && b <= shots[i].count)
		{
			// More of the movement early in the kick, less on the return.
			e->lerpbias = (b <= shots[i].kickend ? 0.65f : 0.12f) + e->shotvariation;
			return true;
		}
		if ((a == shots[i].count || shots[i].count == 2)
			&& (!Q_strncasecmp (to, "stand", 5) || !Q_strncasecmp (to, "rockrun", 7)))
		{
			e->lerpbias = 0.5f + e->shotvariation;
			return true;
		}
		return false;
	}
	return false;
}

/*
=============
R_AliasSnaps

Whether a new frame shows at once rather than blending in, so that an
action never lags: the player's model and the weapon in your hands by
their own steps, and anything shown with a muzzle flash, which comes with
the frame it fires in.
=============
*/
static qboolean R_AliasSnaps (entity_t *e, aliashdr_t *hdr, int frompose, int to)
{
	int		from;

	from = R_PoseFrame (hdr, frompose);
	if (from < 0)
		return true;
	if (e == &cl.viewent && Q2_NAME (e->model->name))
		return false;		// id's draws all of them between
	if (e == &cl.viewent)
		return (cl_entities[CL_ViewBody ()].effects & EF_MUZZLEFLASH)
			|| !R_ViewWeaponBlends (e->model, hdr, from, to);
	if (!Q_strcasecmp (e->model->name, "progs/player.mdl"))
	{
		if (e > cl_entities && e <= cl_entities + cl.maxclients
			&& R_PlayerShot (e, hdr->frames[from].name, hdr->frames[to].name))
			return false;
		return !R_PlayerBlends (hdr->frames[from].name, hdr->frames[to].name);
	}
	return (e->effects & EF_MUZZLEFLASH) != 0;
}

// Only retime the player's two complete run loops. A replacement model
// with different frames or pose groups keeps its own animation.
static int R_RunBase (aliashdr_t *hdr, int frame)
{
	char	*name = hdr->frames[frame].name;
	int		len, base, i;

	if (!Q_strncasecmp (name, "rockrun", 7))
		len = 7;
	else if (!Q_strncasecmp (name, "axrun", 5))
		len = 5;
	else
		return -1;
	base = frame - R_FrameNumber (name, len) + 1;
	if (base < 0 || base > frame || frame >= base + 6 || base + 6 > hdr->numframes)
		return -1;
	for (i=0 ; i<6 ; i++)
		if (hdr->frames[base+i].numposes != 1
			|| Q_strncasecmp (hdr->frames[base+i].name, name, len)
			|| R_FrameNumber (hdr->frames[base+i].name, len) != i+1)
			return -1;
	return base;
}

// The run can stop between any two poses, including with both feet up.
// Finish the shorter part of that blend first (at most 30 ms), then
// lower the feet into the weapon's standing pose over a tenth of a second.
static void R_PlayerStop (entity_t *e, float dt)
{
	float	left;

	if (e->walkpose[1] != e->standpose)
	{
		int nearest = e->walkblend >= 0.5f;

		left = e->walkpose[0] == e->walkpose[1] ? 0 : fabsf (nearest - e->walkblend) * 0.06f;
		if (dt < left)
		{
			e->walkblend += (nearest ? dt : -dt) / 0.06f;
			return;
		}
		dt -= left;
		e->walkpose[0] = e->walkpose[nearest];
		e->walkpose[1] = e->standpose;
		e->walkblend = 0;
	}
	e->walkblend = fminf (1, e->walkblend + dt * 10);
}

static int R_PlayerStand (aliashdr_t *hdr, int base)
{
	char	*name = !Q_strncasecmp (hdr->frames[base].name, "axrun", 5) ? "axstnd1" : "stand1";
	int		i;

	for (i=0 ; i<hdr->numframes ; i++)
		if (hdr->frames[i].numposes == 1 && !Q_strcasecmp (hdr->frames[i].name, name))
			return hdr->frames[i].firstpose;
	return -1;
}

// Leave the server's run timing intact. Only override the displayed
// poses at walking speeds. Sample several draws together so coordinate
// rounding and multiple passes in one frame don't change the gait.
static void R_PlayerWalk (entity_t *e, aliashdr_t *hdr, int base, qboolean reset,
	int *pose0, int *pose1, float *blend)
{
	float	dt = cl.time - e->lerpseen, dx, dy, dist, speed;
	int		i;

	dx = e->origin[0] - e->runorigin[0];
	dy = e->origin[1] - e->runorigin[1];
	dist = sqrtf (dx*dx + dy*dy);
	VectorCopy (e->origin, e->runorigin);
	if (reset || !e->runloop || dt < 0 || dist > 100)
	{
		e->runloop = base >= 0;
		e->walking = e->stopping = false;
		e->rundistance = 0;
		e->runsample = cl.time;
		return;
	}

	if (base < 0)
	{
		// Intercept only the return to idle. Attacks, pain, and death
		// take over immediately, even halfway through a landing.
		char *name = hdr->frames[e->frame].name;
		if (Q_strncasecmp (name, "stand", 5) && Q_strncasecmp (name, "axstnd", 6))
		{
			e->runloop = e->walking = e->stopping = false;
			return;
		}
		if (!e->stopping)
		{
			e->standpose = *pose1;
			e->stopping = true;
		}
	}
	if (dt > 0)
		e->rundistance += dist;
	if (base >= 0 && cl.time - e->runsample >= 0.05)
	{
		speed = e->rundistance / (cl.time - e->runsample);
		e->runsample = cl.time;
		e->rundistance = 0;
		// QuakeC can keep cycling the run while friction takes the
		// last bit of speed away. Don't hold a raised foot there.
		if (speed < 24 && !e->stopping)
		{
			e->standpose = R_PlayerStand (hdr, base);
			e->stopping = e->standpose >= 0;
		}
		else if (speed > 48)
			e->stopping = false;
		// Separate thresholds keep a player near the cutoff in one gait.
		if (speed >= 280)
			e->walking = false;
		else if (!e->stopping && !e->walking && speed < 250)
		{
			// Start from the pose already on screen, including the
			// original hold on the first frame of a run.
			e->walkphase = R_PoseFrame (hdr, *pose0) - base;
			if (*pose0 != *pose1)
				e->walkphase += *blend;
			e->walking = true;
			dist = 0;
		}
	}
	if (e->stopping)
	{
		e->walking = false;
		R_PlayerStop (e, dt);
		if (base < 0 && e->walkblend >= 1 && e->walkpose[1] == e->standpose)
		{
			e->runloop = e->stopping = false;
			return;
		}
		*pose0 = e->walkpose[0];
		*pose1 = e->walkpose[1];
		*blend = e->walkblend;
		return;
	}
	if (!e->walking)
		return;

	// At 320 units/s a tenth-second pose covers 32 units.
	if (dt > 0 && dist > 0)
	{
		// Backpedal through the same loop in reverse. A lateral
		// dead zone keeps tiny changes of heading from reversing a strafe.
		float yaw = e->angles[YAW] * (M_PI / 180);
		float along = dx * cosf (yaw) + dy * sinf (yaw);
		e->walkphase += (along < -0.35f * dist ? -dist : dist) / 32;
	}
	e->walkphase = fmodf (e->walkphase + 6, 6);
	i = (int)e->walkphase;
	*pose0 = hdr->frames[base+i].firstpose;
	*pose1 = hdr->frames[base+(i+1)%6].firstpose;
	*blend = e->walkphase - i;
}

// Bias changes the timing inside a frame without moving either endpoint.
// The live rig must sample the same curve when a hit interrupts a shot.
float R_AliasBlend (entity_t *e)
{
	float f = (cl.time - e->lerpstart) / e->lerpinterval;

	if (f <= 0 || f >= 1)
		return f <= 0 ? 0 : 1;
	return f + e->lerpbias * f * (1 - f);
}

/*
=============
R_AliasLerp

Smooth animation: which two poses to show blended, and how far.  A new
frame blends in from the one before over the tenth of a second a think
takes, unless it should show at once (R_AliasSnaps).  Frame groups (flames,
the scrag's spit) flicker, so they cycle as made.
=============
*/
cvar_t	r_lerpmodels = {"r_lerpmodels", "1", true};

void R_AliasLerp (entity_t *e, aliashdr_t *hdr, int *pose0, int *pose1, float *blend)
{
	int			frame, pose, numposes, base = -1;
	float		interval;
	qboolean	reset;

	frame = e->frame;
	if (frame >= hdr->numframes || frame < 0)
	{
		Con_DPrintf ("R_AliasSetupFrame: no such frame %d\n", frame);
		frame = 0;
	}
	pose = hdr->frames[frame].firstpose;
	numposes = hdr->frames[frame].numposes;
	interval = 0.1;
	if (numposes > 1)
		pose += (int)(cl.time / hdr->frames[frame].interval) % numposes;

	if (e->q2draw & Q2DRAW_NATIVE)
	{	// its game has the time of both
		*pose1 = pose;
		*pose0 = e->q2from >= 0 && e->q2from < hdr->numframes ? hdr->frames[e->q2from].firstpose : pose;
		*blend = 1 - e->q2back;
		return;
	}

	reset = !ENHANCED (r_lerpmodels) || e->lerpmodel != e->model
		|| cl.time - e->lerpseen > 0.25 || cl.time < e->lerpstart
		|| numposes > 1;

	if (reset)
	{
		e->shotvariation = e->lerpbias = 0;
		e->lerpmodel = e->model;
		e->lerppose[0] = e->lerppose[1] = pose;
		e->lerpstart = cl.time;
		e->lerpinterval = interval;
	}
	else if (pose != e->lerppose[1])
	{
		e->lerpbias = 0;
		if (R_AliasSnaps (e, hdr, e->lerppose[1], frame))
			e->lerppose[0] = pose;
		else
			e->lerppose[0] = e->lerppose[1];
		e->lerppose[1] = pose;
		e->lerpstart = cl.time;
		e->lerpinterval = interval;
	}
	*pose0 = e->lerppose[0];
	*pose1 = e->lerppose[1];
	*blend = R_AliasBlend (e);
	if (*blend == 1)
		*pose0 = *pose1;

	if (ENHANCED (r_lerpmodels) && !Q_strcasecmp (e->model->name, "progs/player.mdl")
		&& e > cl_entities && e <= cl_entities + cl.maxclients)
		base = R_RunBase (hdr, frame);
	if (base >= 0 || e->runloop)
	{
		R_PlayerWalk (e, hdr, base, reset || frame != e->frame, pose0, pose1, blend);
		if (e->runloop && !e->stopping)
		{
			e->walkpose[0] = *pose0;
			e->walkpose[1] = *pose1;
			e->walkblend = *blend;
		}
	}
	e->lerpseen = cl.time;
}

/*
=============
GL_DrawAliasFrame
=============
*/
void GL_DrawAliasFrame (aliashdr_t *paliashdr, int pose0, int pose1, float blend)
{
	float 	l, d, *n0, *n1;
	trivertx_t	*verts, *verts1;
	int		*order;
	int		count, strip, i;
	vec3_t	square = {1, 1, 1};

	// the matrix's scale undone, for light by the way a face is turned
	for (i=0 ; i<3 && R_GridEnhanced () ; i++)
		square[i] = paliashdr->scale[i];

	lastposes[0] = pose0;
	lastposes[1] = pose1;
	lastblend = blend;

	verts = (trivertx_t *)((byte *)paliashdr + paliashdr->posedata);
	verts1 = verts + pose1 * paliashdr->poseverts;
	verts += pose0 * paliashdr->poseverts;
	order = (int *)((byte *)paliashdr + paliashdr->commands);

	for (strip=0 ; ; strip++)
	{
		// get the vertex count and primitive type
		count = *order++;
		if (!count)
			break;		// done
		// a held weapon's own gun and flash (gl_held.c)
		if (gl_aliasskip && gl_aliasskip[strip])
		{
			count = abs (count);
			order += 2 * count;
			verts += count;
			verts1 += count;
			continue;
		}
		if (count < 0)
		{
			count = -count;
			glBegin (GL_TRIANGLE_FAN);
		}
		else
			glBegin (GL_TRIANGLE_STRIP);

		do
		{
			// texture coordinates come from the draw list
			glTexCoord2f (((float *)order)[0], ((float *)order)[1]);
			order += 2;

			// normals and vertexes come from the frame list, blended
			// half scale: vertex colours clamp at 1 and the shader
			// doubles them, so models can brighten as in software
			d = shadedots[verts->lightnormalindex];
			d += (shadedots[verts1->lightnormalindex] - d) * blend;
			l = d * shadelight * 0.5;
			glColor4f (l * shadetint[0], l * shadetint[1], l * shadetint[2], d * 0.5);
			n0 = r_avertexnormals[verts->lightnormalindex];
			n1 = r_avertexnormals[verts1->lightnormalindex];
			glNormal3f ((n0[0] + (n1[0] - n0[0]) * blend) * square[0], (n0[1] + (n1[1] - n0[1]) * blend) * square[1],
				(n0[2] + (n1[2] - n0[2]) * blend) * square[2]);
			glVertex3f (verts->v[0] + (verts1->v[0] - verts->v[0]) * blend,
				verts->v[1] + (verts1->v[1] - verts->v[1]) * blend,
				verts->v[2] + (verts1->v[2] - verts->v[2]) * blend);
			verts++;
			verts1++;
		} while (--count);

		glEnd ();
	}
}


/*
=============
GL_DrawAliasShadow
=============
*/
extern	vec3_t			lightspot;
extern	msurface_t		*lightsurf;
extern	int				lightds, lightdt;

void GL_DrawAliasShadow (aliashdr_t *paliashdr, int pose0, int pose1, float blend)
{
	trivertx_t	*verts, *verts1;
	const byte	*skip = NULL;
	int		*order;
	vec3_t	point;
	float	height, lheight;
	int		count, k, strip;

	if (pose0 != pose1 && !Q_strcasecmp (currententity->model->name, "progs/player.mdl"))
		skip = R_HeldFlashOff (currententity->model, pose0, pose1);

	lheight = currententity->origin[2] - lightspot[2];

	height = 0;
	verts = (trivertx_t *)((byte *)paliashdr + paliashdr->posedata);
	verts1 = verts + pose1 * paliashdr->poseverts;
	verts += pose0 * paliashdr->poseverts;
	order = (int *)((byte *)paliashdr + paliashdr->commands);

	height = -lheight + 1.0;

	for (strip=0 ; ; strip++)
	{
		// get the vertex count and primitive type
		count = *order++;
		if (!count)
			break;		// done
		if (skip && skip[strip])
		{
			count = abs (count);
			order += 2 * count;
			verts += count;
			verts1 += count;
			continue;
		}
		if (count < 0)
		{
			count = -count;
			glBegin (GL_TRIANGLE_FAN);
		}
		else
			glBegin (GL_TRIANGLE_STRIP);

		do
		{
			// texture coordinates come from the draw list
			// (skipped for shadows) glTexCoord2fv ((float *)order);
			order += 2;

			// normals and vertexes come from the frame list
			for (k=0 ; k<3 ; k++)
				point[k] = (verts->v[k] + (verts1->v[k] - verts->v[k]) * blend)
					* paliashdr->scale[k] + paliashdr->scale_origin[k];

			point[0] -= shadevector[0]*(point[2]+lheight);
			point[1] -= shadevector[1]*(point[2]+lheight);
			point[2] = height;
//			height -= 0.001;
			glVertex3fv (point);

			verts++;
			verts1++;
		} while (--count);

		glEnd ();
	}	
}



/*
=================
R_SetupAliasFrame

=================
*/
void R_SetupAliasFrame (entity_t *e, aliashdr_t *paliashdr)
{
	int		pose0, pose1;
	float	blend;

	R_AliasLerp (e, paliashdr, &pose0, &pose1, &blend);
	GL_DrawAliasFrame (paliashdr, pose0, pose1, blend);
}



/*
=================
CasterPose

An alias model's triangles posed for a shadow: only where its points are,
blended between its poses, in its own unscaled space, as GL_DrawAliasFrame
places them (its strips and fans undone into triangles, a held weapon's
own parts left out as gl_aliasskip says).  A model drawn into a shadow is
usually drawn into several, each face of each light's cube that it's in,
so each is posed once a frame and kept: the first point and how many, in
casterpoints.
=================
*/
#define	MAX_POSED_CASTERS	256

typedef struct
{
	entity_t	*e;
	aliashdr_t	*hdr;
	int			pose0, pose1;
	float		blend;
	byte		*skip;
	int			first, count;
} posedcaster_t;

static posedcaster_t	posedcasters[MAX_POSED_CASTERS];
static int				numposedcasters, posedframe = -1;
static float			*casterpoints;		// xyz each
static int				casterpointsmax, numcasterpoints;

static void CasterPoint (trivertx_t *v0, trivertx_t *v1, float blend)
{
	float	*p = casterpoints + numcasterpoints++ * 3;

	p[0] = v0->v[0] + (v1->v[0] - v0->v[0]) * blend;
	p[1] = v0->v[1] + (v1->v[1] - v0->v[1]) * blend;
	p[2] = v0->v[2] + (v1->v[2] - v0->v[2]) * blend;
}

static posedcaster_t *CasterPose (entity_t *e, aliashdr_t *hdr, int pose0, int pose1, float blend)
{
	posedcaster_t	*pc;
	trivertx_t		*verts, *verts1;
	int				*order, *o, count, strip, i, need;

	if (posedframe != r_framecount)
	{
		posedframe = r_framecount;
		numposedcasters = numcasterpoints = 0;
	}
	for (i=0, pc=posedcasters ; i<numposedcasters ; i++, pc++)
		if (pc->e == e && pc->hdr == hdr && pc->pose0 == pose0 && pc->pose1 == pose1
			&& pc->blend == blend && pc->skip == gl_aliasskip)
			return pc;
	if (numposedcasters == MAX_POSED_CASTERS)
		return NULL;

	// room for its triangles: a strip or fan of n points makes n - 2
	order = (int *)((byte *)hdr + hdr->commands);
	need = 0;
	for (o=order ; (count = *o++) ; o += 2 * abs (count))
		need += (abs (count) - 2) * 3;
	if (numcasterpoints + need > casterpointsmax)
	{
		float	*grown;

		casterpointsmax = (numcasterpoints + need) * 2;
		grown = realloc (casterpoints, casterpointsmax * 3 * sizeof(float));
		if (!grown)
			Sys_Error ("CasterPose: out of memory");
		casterpoints = grown;
	}

	pc = &posedcasters[numposedcasters++];
	pc->e = e;
	pc->hdr = hdr;
	pc->pose0 = pose0;
	pc->pose1 = pose1;
	pc->blend = blend;
	pc->skip = gl_aliasskip;
	pc->first = numcasterpoints;

	verts = (trivertx_t *)((byte *)hdr + hdr->posedata);
	verts1 = verts + pose1 * hdr->poseverts;
	verts += pose0 * hdr->poseverts;
	for (strip=0 ; (count = *order++) ; strip++)
	{
		qboolean	fan = count < 0;

		count = abs (count);
		order += 2 * count;		// its texture places, not needed here
		if (!(gl_aliasskip && gl_aliasskip[strip]))
			for (i=2 ; i<count ; i++)
			{
				if (fan)
				{
					CasterPoint (verts, verts1, blend);
					CasterPoint (verts + i - 1, verts1 + i - 1, blend);
				}
				else if (i & 1)		// a strip's every other triangle turns the other way
				{
					CasterPoint (verts + i - 1, verts1 + i - 1, blend);
					CasterPoint (verts + i - 2, verts1 + i - 2, blend);
				}
				else
				{
					CasterPoint (verts + i - 2, verts1 + i - 2, blend);
					CasterPoint (verts + i - 1, verts1 + i - 1, blend);
				}
				CasterPoint (verts + i, verts1 + i, blend);
			}
		verts += count;
		verts1 += count;
	}
	pc->count = numcasterpoints - pc->first;
	return pc;
}

/*
=================
R_EatenShrink

A gib or head lava or slime is eating, smaller about its middle as it goes,
as a body's loose pieces do: after R_RotateForEntity
=================
*/
static void R_EatenShrink (entity_t *e, aliashdr_t *hdr)
{
	maliasframedesc_t	*fr;
	float				line, eaten, k;
	vec3_t				mid;
	int					contents, i;

	if (e < cl_entities || e >= cl_entities + MAX_EDICTS)
		return;		// the gun in hand
	eaten = R_PieceEaten (e - cl_entities, &line, &contents);
	if (eaten <= 0)
		return;
	fr = &hdr->frames[e->frame >= 0 && e->frame < hdr->numframes ? e->frame : 0];
	for (i=0 ; i<3 ; i++)
		mid[i] = hdr->scale_origin[i] + hdr->scale[i] * (fr->bboxmin.v[i] + fr->bboxmax.v[i]) * 0.5f;
	k = 1 - eaten;
	glTranslatef (mid[0], mid[1], mid[2]);
	glScalef (k, k, k);
	glTranslatef (-mid[0], -mid[1], -mid[2]);
}

/*
=================
R_DrawAliasCaster

An alias model as bare triangles, posed as it's shown, for a shadow
=================
*/
void R_DrawAliasCaster (entity_t *e)
{
	aliashdr_t		*paliashdr = (aliashdr_t *)Mod_Extradata (e->model);
	int				pose0, pose1;
	float			blend;
	qboolean		held;
	posedcaster_t	*pc;

	R_AliasLerp (e, paliashdr, &pose0, &pose1, &blend);
	held = R_HeldBegin (e, paliashdr, pose0, pose1, blend);
	glPushMatrix ();
	R_RotateForEntity (e);
	R_EatenShrink (e, paliashdr);
	glPushMatrix ();
	glTranslatef (paliashdr->scale_origin[0], paliashdr->scale_origin[1], paliashdr->scale_origin[2]);
	glScalef (paliashdr->scale[0], paliashdr->scale[1], paliashdr->scale[2]);
	if ((pc = CasterPose (e, paliashdr, pose0, pose1, blend)))
	{
		if (pc->count)
		{
			glEnableClientState (GL_VERTEX_ARRAY);
			glVertexPointer (3, GL_FLOAT, 0, casterpoints);
			glDrawArrays (GL_TRIANGLES, pc->first, pc->count);
			glDisableClientState (GL_VERTEX_ARRAY);
		}
	}
	else
		GL_DrawAliasFrame (paliashdr, pose0, pose1, blend);		// more than are kept a frame
	glPopMatrix ();
	if (held)
		R_HeldDraw (paliashdr, true);
	glPopMatrix ();
}

/*
=================
R_AliasLighting

Light for an alias model where it stands: shadelight, ambientlight,
shadedots and shadevector, and the enhanced light
=================
*/
float		r_modelcube[18];	// the enhanced light on each side of the model R_AliasLighting lit
qboolean	r_modelcubed;		// ...or none: the floor's, shaded as Quake shades
gridlight_t	r_modelgrid;		// a Quake III map's own, if it's gridded
qboolean	r_modelgridded;

// The gun is lit at the eye, almost on top of both the muzzle light
// and the departing rocket. Leave headroom for its own shading.
float R_ModelFlash (uintptr_t key, const dlight_t *dl, const vec3_t p)
{
	float	seen = R_FlashSeen (dl, p);
	int		n = dl->key;

	if (key == (uintptr_t)&cl.viewent && cl.viewent.model && cl.viewent.model->type == mod_quake3 && R_UpWeapons ())
	{
		if (n > 0 && n == CL_ViewBody ())
			return seen * 0.08f;
		if (n > 0 && n < cl.num_entities && cl_entities[n].model
			&& !strncmp (cl_entities[n].model->name, Q3_MISSILES, strlen (Q3_MISSILES)))
			return seen * 0.25f;
	}
	return seen;
}

/*
=================
R_ModelCube

The enhanced light on each side of a cube at p for a model (E_ModelLight),
with the dynamic lights from where they are.  False where there's no
bake.
=================
*/
qboolean R_ModelCube (uintptr_t key, vec3_t p, float *cube)
{
	vec3_t	d, c;
	float	dist, add;
	int		lnum;

	if (!E_ModelLight (key, p, cube))
		return false;
	for (lnum=0 ; lnum<MAX_DLIGHTS ; lnum++)
	{
		if (cl_dlights[lnum].die < cl.time)
			continue;
		VectorSubtract (cl_dlights[lnum].origin, p, d);
		dist = Length (d);
		add = cl_dlights[lnum].radius - dist;
		if (add <= 0)
			continue;
		// as bright as the walls get it (gl_enhance.c)
		VectorScale (cl_dlights[lnum].color, r_maplights.value * pow (add / 128.0, 2.2) * R_ModelFlash (key, &cl_dlights[lnum], p), c);
		if (dist > 0.001f)
			VectorScale (d, 1 / dist, d);
		E_CubeAdd (cube, d, dist, c);
	}
	return true;
}

// As id's ref_gl does it: a tenth more light and less, but never less than 0.8 of what there is
static float Pulsed (float light, float by)
{
	return light + by < light * 0.8f ? light * 0.8f : light + by;
}

static void PulseLinear (float *light, int count)
{
	float	by = 0.2 * sin (cl.time * 7);		// 128 is all of it here

	for ( ; count ; count--, light++)
		*light = pow (Pulsed (pow (*light > 0 ? *light : 0, 1 / 2.2), by), 2.2);
}

void R_AliasLighting (entity_t *e, vec3_t enhlight)
{
	int			i, lnum;
	vec3_t		dist, p;
	float		add, an;
	model_t		*clmodel = e->model;
	aliashdr_t	*hdr;

	currententity = e;
	ambientlight = shadelight = R_LightPoint (currententity->origin);
	R_LightPointTint (shadetint);
	E_LightPoint (lightsurf, lightds, lightdt, enhlight);

	// the light where it is: halfway up it as it first stands (its own
	// box: an item's origin is on the floor), unless that's in a wall; the
	// gun's where the eye is
	VectorCopy (e->origin, p);
	if (e != &cl.viewent)
	{
		hdr = (aliashdr_t *)Mod_Extradata (clmodel);
		p[2] += (hdr->frames[0].bboxmin.v[2] + hdr->frames[0].bboxmax.v[2]) * 0.5f * hdr->scale[2] + hdr->scale_origin[2];
		if (Mod_PointInLeaf (p, cl.worldmodel)->contents == CONTENTS_SOLID)
			VectorCopy (e->origin, p);
	}
	r_modelcubed = R_ModelCube ((uintptr_t)e, p, r_modelcube);
	r_modelgridded = R_GridEnhanced () && R_GridLight ((uintptr_t)e, p, &r_modelgrid);

	// allways give the gun some light
	if (e == &cl.viewent && ambientlight < 24)
		ambientlight = shadelight = 24;
	if (e == &cl.viewent && r_modelcubed)
		for (i=0 ; i<18 ; i++)
			if (r_modelcube[i] < 0.025f)
				r_modelcube[i] = 0.025f;		// 24 of 128, made linear

	for (lnum=0 ; lnum<MAX_DLIGHTS && !r_modelcubed ; lnum++)		// the cube has them, from where they are
	{
		if (cl_dlights[lnum].die >= cl.time)
		{
			VectorSubtract (currententity->origin,
							cl_dlights[lnum].origin,
							dist);
			add = cl_dlights[lnum].radius - Length(dist);

			if (add > 0 && (add *= R_FlashSeen (&cl_dlights[lnum], p)) > 0) {
				ambientlight += add;
				//ZOID models should be affected by dlights as well
				shadelight += add;
				// in the light's colour, as the walls get it (gl_enhance.c)
				add = r_maplights.value * pow (add / 128.0, 2.2);
				enhlight[0] += add * cl_dlights[lnum].color[0];
				enhlight[1] += add * cl_dlights[lnum].color[1];
				enhlight[2] += add * cl_dlights[lnum].color[2];
			}
		}
	}

	// clamp lighting so it doesn't overbright as much
	if (ambientlight > 128)
		ambientlight = 128;
	if (ambientlight + shadelight > 192)
		shadelight = 192 - ambientlight;

	// ZOID: never allow players to go totally black
	i = currententity - cl_entities;
	if (i >= 1 && i<=cl.maxclients /* && !strcmp (currententity->model->name, "progs/player.mdl") */)
		if (ambientlight < 8)
			ambientlight = shadelight = 8;

	// HACK HACK HACK -- no fullbright colors, so make torches full light
	if (!strcmp (clmodel->name, "progs/flame2.mdl")
		|| !strcmp (clmodel->name, "progs/flame.mdl") )
	{
		ambientlight = shadelight = 256;
		r_modelgridded = false;
	}

	if (e->q2draw & Q2DRAW_FULLBRIGHT)
	{
		ambientlight = shadelight = 256;
		r_modelcubed = r_modelgridded = false;
		enhlight[0] = enhlight[1] = enhlight[2] = 1;
	}

	shadedots = r_avertexnormal_dots[((int)(e->angles[1] * (SHADEDOT_QUANT / 360.0))) & (SHADEDOT_QUANT - 1)];
	shadelight = shadelight / 200.0;
	if (e->q2draw & Q2DRAW_GLOW || !strncmp (clmodel->name, "q2:models/items/", 16) || !strncmp (clmodel->name, "q2:models/weapons/g_", 20))
	{	// Quake II's pickups glow
		shadelight = Pulsed (shadelight, 0.1 * sin (cl.time * 7));
		PulseLinear (enhlight, 3);
		if (r_modelcubed)
			PulseLinear (r_modelcube, 18);
		for (i=0 ; i<3 && r_modelgridded ; i++)
			r_modelgrid.ambient[i] = Pulsed (r_modelgrid.ambient[i], 0.1 * sin (cl.time * 7));
	}

	an = e->angles[1]/180*M_PI;
	shadevector[0] = cos(-an);
	shadevector[1] = sin(-an);
	shadevector[2] = 1;
	VectorNormalize (shadevector);

}

/*
=================
R_DrawAliasModel

=================
*/
void R_DrawAliasModel (entity_t *e)
{
	int			i;
	vec3_t		enhlight;
	model_t		*clmodel;
	vec3_t		mins, maxs;
	aliashdr_t	*paliashdr;
	int			anim, pose0, pose1;
	float		blend;
	qboolean	held;

	clmodel = currententity->model;
	if (e->q2draw & Q2DRAW_SHELL)
		return;

	VectorAdd (currententity->origin, clmodel->mins, mins);
	VectorAdd (currententity->origin, clmodel->maxs, maxs);

	if (R_CullBox (mins, maxs))
		return;
	e->viewseen = cl.time;

	VectorCopy (currententity->origin, r_entorigin);
	VectorSubtract (r_origin, r_entorigin, modelorg);

	R_AliasLighting (e, enhlight);

	//
	// locate the proper data
	//
	paliashdr = (aliashdr_t *)Mod_Extradata (currententity->model);

	c_alias_polys += paliashdr->numtris;

	//
	// draw all the triangles
	//

	GL_DisableMultitexture();

    glPushMatrix ();
	R_RotateForEntity (e);
	R_EatenShrink (e, paliashdr);

	if (!strcmp (clmodel->name, "progs/eyes.mdl") && gl_doubleeyes.value) {
		glTranslatef (paliashdr->scale_origin[0], paliashdr->scale_origin[1], paliashdr->scale_origin[2] - (22 + 8));
// double size of eyes, since they are really hard to see in gl
		glScalef (paliashdr->scale[0]*2, paliashdr->scale[1]*2, paliashdr->scale[2]*2);
	} else {
		glTranslatef (paliashdr->scale_origin[0], paliashdr->scale_origin[1], paliashdr->scale_origin[2]);
		glScalef (paliashdr->scale[0], paliashdr->scale[1], paliashdr->scale[2]);
	}

	anim = (int)(cl.time*10) & 3;
    GL_Bind(paliashdr->gl_texturenum[currententity->skinnum][anim]);

	// we can't dynamically colormap textures, so they are cached
	// seperately for the players.  Heads are just uncolored.
	if (currententity->colormap != vid.colormap && !gl_nocolors.value)
	{
		i = currententity - cl_entities;
		if (i >= 1 && i<=cl.maxclients && !Q2_NAME (clmodel->name))
		    GL_Bind(playertextures - 1 + i);
	}

	if (gl_smoothmodels.value)
		glShadeModel (GL_SMOOTH);
	glTexEnvf(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);

	if (gl_affinemodels.value)
		glHint (GL_PERSPECTIVE_CORRECTION_HINT, GL_FASTEST);

	GLSL_UseAlias (mins, maxs);
	GLSL_SetModelLight (enhlight, r_modelcubed ? r_modelcube : NULL, r_modelgridded ? &r_modelgrid : NULL);
	// its wounds (gl_wounds.c), if it's one of the game's entities
	i = e == &cl.viewent ? 0 : currententity - cl_entities;
	R_ModelWet (i, e == &cl.viewent);
	R_WoundsBind (i > 0 && i < MAX_EDICTS ? R_WoundsOf (i, clmodel) : 0);
	{	// a gib or head lava or slime is eating, charred or stained
		float	line, eaten;
		int		contents;

		if (e >= cl_entities && e < cl_entities + MAX_EDICTS
			&& (eaten = R_PieceEaten (i, &line, &contents)) > 0)
			GLSL_SetModelBurn (eaten, line, contents);
	}
	{
		extern vec3_t	lightspot;
		float			share[SHADOW_SLOTS + 1] = {0};

		// the gun in hand would be shadowed by the player's own body
		if (e != &cl.viewent)
			R_ShadowShares (lightsurf ? lightspot : e->origin, enhlight, share);
		GLSL_SetModelShadow (share);
	}
	R_AliasLerp (e, paliashdr, &pose0, &pose1, &blend);
	held = R_HeldBegin (e, paliashdr, pose0, pose1, blend);
	GL_DrawAliasFrame (paliashdr, pose0, pose1, blend);
	if (held)
	{
		// the weapon in the hands, in the entity's space
		glPopMatrix ();
		glPushMatrix ();
		R_RotateForEntity (e);
		R_HeldDraw (paliashdr, false);
	}
	GLSL_Disable ();

	glTexEnvf(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);

	glShadeModel (GL_FLAT);
	if (gl_affinemodels.value)
		glHint (GL_PERSPECTIVE_CORRECTION_HINT, GL_NICEST);

	glPopMatrix ();

	if (r_shadows.value)
	{
		glPushMatrix ();
		R_RotateForEntity (e);
		glDisable (GL_TEXTURE_2D);
		glEnable (GL_BLEND);
		glColor4f (0,0,0,0.5);
		GL_DrawAliasShadow (paliashdr, lastposes[0], lastposes[1], lastblend);
		glEnable (GL_TEXTURE_2D);
		glDisable (GL_BLEND);
		glColor4f (1,1,1,1);
		glPopMatrix ();
	}

}

/*
=============
R_DrawShells

Quake II's light around what's powered up: the model again, four units out
from itself, in plain color
=============
*/
#define	SHELL_OUT	4.0f

void R_DrawShells (void)
{
	entity_t	*e;
	aliashdr_t	*hdr;
	trivertx_t	*v0, *v1;
	vec3_t		mins, maxs, at;
	const float	*n;
	float		blend;
	int			i, k, count, pose0, pose1, *order;
	qboolean	any = false;

	if (!r_drawentities.value)
		return;
	for (i=0 ; i<cl_numvisedicts ; i++)
	{
		e = cl_visedicts[i];
		if (!(e->q2draw & (Q2DRAW_RED|Q2DRAW_GREEN|Q2DRAW_BLUE)) || e->model->type != mod_alias)
			continue;
		for (k=0 ; k<3 ; k++)
		{
			mins[k] = e->origin[k] + e->model->mins[k] - SHELL_OUT;
			maxs[k] = e->origin[k] + e->model->maxs[k] + SHELL_OUT;
		}
		if (R_CullBox (mins, maxs))
			continue;
		if (!any)
		{
			any = true;
			GL_DisableMultitexture ();
			glDisable (GL_TEXTURE_2D);
			glEnable (GL_BLEND);
			glBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
			glDepthMask (GL_FALSE);
		}
		glColor4f (e->q2draw & Q2DRAW_RED ? 1 : 0, e->q2draw & Q2DRAW_GREEN ? 1 : 0, e->q2draw & Q2DRAW_BLUE ? 1 : 0, 0.3);
		if (Rag_DrawShell (Rag_NumberOf (e), SHELL_OUT))
			continue;
		hdr = (aliashdr_t *)Mod_Extradata (e->model);
		R_AliasLerp (e, hdr, &pose0, &pose1, &blend);
		v0 = v1 = (trivertx_t *)((byte *)hdr + hdr->posedata);
		v0 += pose0 * hdr->poseverts;
		v1 += pose1 * hdr->poseverts;
		glPushMatrix ();
		R_RotateForEntity (e);
		for (order=(int *)((byte *)hdr + hdr->commands) ; (count = *order++) != 0 ; )
		{
			glBegin (count < 0 ? GL_TRIANGLE_FAN : GL_TRIANGLE_STRIP);
			for (count=abs (count) ; count ; count--, order+=2, v0++, v1++)
			{
				n = r_avertexnormals[v1->lightnormalindex % NUMVERTEXNORMALS];
				for (k=0 ; k<3 ; k++)
					at[k] = (v0->v[k] + (v1->v[k] - v0->v[k]) * blend) * hdr->scale[k] + hdr->scale_origin[k] + n[k] * SHELL_OUT;
				glVertex3fv (at);
			}
			glEnd ();
		}
		glPopMatrix ();
	}
	if (!any)
		return;
	glColor4f (1, 1, 1, 1);
	glDepthMask (GL_TRUE);
	glDisable (GL_BLEND);
	glEnable (GL_TEXTURE_2D);
}

//==================================================================================

/*
=============
See-through entities

An entity the game makes see-through (its alpha field, sent on protocols
666 and 999: the later maps' glass, water and ghosts) is drawn after the
opaque world and entities and after the liquids, so it's seen over them,
farthest first. Whatever its shaders give, it's blended over what's
behind it at its alpha (OpenGL's constant alpha), and writes no depth
=============
*/
float	r_entalpha = 1;			// the entity being drawn's, 1 when opaque
static PFNGLBLENDCOLORPROC	qglBlendColor;
static qboolean	blendcolor_checked;

// an entity's alpha: 0 not drawn, 1 opaque
float R_EntityAlpha (entity_t *e)
{
	float alpha = ENTALPHA_DECODE (e->alpha);

	if (alpha <= 0 || alpha >= 1)
		return alpha;
	if (!blendcolor_checked)
	{
		qglBlendColor = SDL_GL_GetProcAddress ("glBlendColor");
		if (!qglBlendColor)
			qglBlendColor = SDL_GL_GetProcAddress ("glBlendColorEXT");
		blendcolor_checked = true;
	}
	// Keep ghosted geometry visible on contexts without constant alpha.
	return qglBlendColor ? alpha : 1.0f;
}

// a see-through entity's blending, again before each of its surfaces, as
// a surface's own drawing may change it
void R_EntityAlphaBlend (void)
{
	if (r_entalpha >= 1)
		return;
	glEnable (GL_BLEND);
	glBlendFunc (GL_CONSTANT_ALPHA, GL_ONE_MINUS_CONSTANT_ALPHA);
}

static void R_EntityAlphaBegin (float alpha)
{
	r_entalpha = alpha;
	qglBlendColor (0, 0, 0, alpha);
	glDepthMask (GL_FALSE);
	R_EntityAlphaBlend ();
}

static void R_EntityAlphaEnd (void)
{
	r_entalpha = 1;
	glBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);		// as GLQuake keeps it
	glDisable (GL_BLEND);
	glDepthMask (GL_TRUE);
}

/*
=============
R_DrawTranslucentEntities

The see-through entities in sight, farthest first
=============
*/
void R_DrawTranslucentEntities (void)
{
	static entity_t	*list[MAX_VISEDICTS];
	static float	dist[MAX_VISEDICTS];
	entity_t		*e;
	vec3_t			mid;
	float			a, d;
	int				i, j, n;

	if (!r_drawentities.value)
		return;
	for (i=n=0 ; i<cl_numvisedicts ; i++)
	{
		e = cl_visedicts[i];
		a = R_EntityAlpha (e);
		if (a <= 0 || a >= 1)
			continue;
		for (j=0 ; j<3 ; j++)
			mid[j] = e->origin[j] + (e->model->mins[j] + e->model->maxs[j]) * 0.5f - r_origin[j];
		d = DotProduct (mid, mid);
		for (j=n++ ; j>0 && dist[j-1] < d ; j--)
		{
			list[j] = list[j-1];
			dist[j] = dist[j-1];
		}
		list[j] = e;
		dist[j] = d;
	}
	for (i=0 ; i<n ; i++)
	{
		currententity = e = list[i];
		R_EntityAlphaBegin (R_EntityAlpha (e));
		switch (e->model->type)
		{
		case mod_brush:
			R_DrawBrushModel (e);
			break;
		case mod_alias:
			if (!Rag_HidesEntity (Rag_NumberOf (e)))
				R_DrawAliasModel (e);
			Rag_DrawEntity (Rag_NumberOf (e));		// a body standing in for it, as see-through
			break;
		case mod_sprite:
			R_DrawSpriteModel (e);
			break;
		}
		R_EntityAlphaEnd ();
	}
}

/*
=============
R_DrawEntitiesOnList
=============
*/
void R_DrawEntitiesOnList (void)
{
	int		i;

	if (!r_drawentities.value)
		return;

	// draw sprites seperately, because of alpha blending
	for (i=0 ; i<cl_numvisedicts ; i++)
	{
		currententity = cl_visedicts[i];
		if (R_EntityAlpha (currententity) < 1)
			continue;		// not drawn, or drawn see-through after the liquids

		switch (currententity->model->type)
		{
		case mod_alias:
			if (!Rag_HidesEntity (Rag_NumberOf (currententity)))
				R_DrawAliasModel (currententity);
			break;

		case mod_brush:
			R_DrawBrushModel (currententity);
			break;

		case mod_quake3:
			if (!Rag_HidesEntity (Rag_NumberOf (currententity)))
				R_Q3DrawEntity (currententity, false);
			break;

		default:
			break;
		}
	}

	R_DrawRagdolls ();
	R_DrawLitter ();		// nails and shells lying about, and in the air

	for (i=0 ; i<cl_numvisedicts ; i++)
	{
		currententity = cl_visedicts[i];

		if (currententity->model->type == mod_sprite && R_EntityAlpha (currententity) == 1)
			R_DrawSpriteModel (currententity);
	}
}

/*
=============
R_DrawViewModel
=============
*/
void R_DrawViewModel (void)
{
	float		alpha;

	if (!r_drawviewmodel.value)
		return;

	if (chase_active.value || v_frozen)
		return;

	if (envmap)
		return;

	if (!r_drawentities.value)
		return;

	if (cl.stats[STAT_HEALTH] <= 0)
		return;

	currententity = &cl.viewent;
	// In a bot's eyes the gun belongs to the player being watched.
	// CL_Q3Active is false for spectators, even with a Quake III gun.
	if (!currententity->model)
		return;
	if (currententity->model->type == mod_quake3)
	{	// one that can't be seen has a skin of its own
		glDepthRange (gldepthmin, gldepthmin + 0.3*(gldepthmax-gldepthmin));
		CL_Q3DrawGun (currententity);
		glDepthRange (gldepthmin, gldepthmax);
		return;
	}

	if (currententity->model->type != mod_alias || (cl.items & IT_INVISIBILITY))
		return;

	// R_AliasLighting lights it, with its least light and the dynamic lights

	// hack the depth range to prevent view model from poking into walls
	glDepthRange (gldepthmin, gldepthmin + 0.3*(gldepthmax-gldepthmin));
	alpha = R_EntityAlpha (currententity);
	if (alpha > 0 && alpha < 1)
	{	// as see-through as its holder
		R_EntityAlphaBegin (alpha);
		R_DrawAliasModel (currententity);
		R_EntityAlphaEnd ();
	}
	else if (alpha >= 1)
		R_DrawAliasModel (currententity);
	glDepthRange (gldepthmin, gldepthmax);
}


/*
============
R_PolyBlend
============
*/
void R_PolyBlend (void)
{
	if (!gl_polyblend.value)
		return;
	if (!v_blend[3])
		return;

	GL_DisableMultitexture();

	glDisable (GL_ALPHA_TEST);
	glEnable (GL_BLEND);
	glDisable (GL_DEPTH_TEST);
	glDisable (GL_TEXTURE_2D);

    glLoadIdentity ();

    glRotatef (-90,  1, 0, 0);	    // put Z going up
    glRotatef (90,  0, 0, 1);	    // put Z going up

	glColor4fv (v_blend);

	glBegin (GL_QUADS);

	glVertex3f (10, 100, 100);
	glVertex3f (10, -100, 100);
	glVertex3f (10, -100, -100);
	glVertex3f (10, 100, -100);
	glEnd ();

	glDisable (GL_BLEND);
	glEnable (GL_TEXTURE_2D);
	glEnable (GL_ALPHA_TEST);
}


int SignbitsForPlane (mplane_t *out)
{
	int	bits, j;

	// for fast box on planeside test

	bits = 0;
	for (j=0 ; j<3 ; j++)
	{
		if (out->normal[j] < 0)
			bits |= 1<<j;
	}
	return bits;
}


void R_SetFrustum (void)
{
	int		i;

	if (r_refdef.fov_x == 90) 
	{
		// front side is visible

		VectorAdd (vpn, vright, frustum[0].normal);
		VectorSubtract (vpn, vright, frustum[1].normal);

		VectorAdd (vpn, vup, frustum[2].normal);
		VectorSubtract (vpn, vup, frustum[3].normal);
	}
	else
	{
		// rotate VPN right by FOV_X/2 degrees
		RotatePointAroundVector( frustum[0].normal, vup, vpn, -(90-r_refdef.fov_x / 2 ) );
		// rotate VPN left by FOV_X/2 degrees
		RotatePointAroundVector( frustum[1].normal, vup, vpn, 90-r_refdef.fov_x / 2 );
		// rotate VPN up by FOV_X/2 degrees
		RotatePointAroundVector( frustum[2].normal, vright, vpn, 90-r_refdef.fov_y / 2 );
		// rotate VPN down by FOV_X/2 degrees
		RotatePointAroundVector( frustum[3].normal, vright, vpn, -( 90 - r_refdef.fov_y / 2 ) );
	}

	for (i=0 ; i<4 ; i++)
	{
		frustum[i].type = PLANE_ANYZ;
		frustum[i].dist = DotProduct (r_origin, frustum[i].normal);
		frustum[i].signbits = SignbitsForPlane (&frustum[i]);
	}
}



/*
===============
R_SetupFrame
===============
*/
void R_SetupFrame (void)
{
	int				edgecount;
	vrect_t			vrect;
	float			w, h;

// don't allow cheats in multiplayer
	if (cl.maxclients > 1)
		Cvar_Set ("r_fullbright", "0");

	R_AnimateLight ();

	r_framecount++;

// build the transformation matrix for the given view angles
	VectorCopy (r_refdef.vieworg, r_origin);

	AngleVectors (r_refdef.viewangles, vpn, vright, vup);

// current viewleaf
	r_oldviewleaf = r_viewleaf;
	r_viewleaf = Mod_PointInLeaf (r_origin, cl.worldmodel);
	r_viewcontents = cl.worldmodel->quake3 ? World_PointContents (cl.worldmodel, r_origin) : r_viewleaf->contents;

	V_SetContentsColor (r_viewcontents);
	V_CalcBlend ();

	r_cache_thrash = false;

	c_brush_polys = 0;
	c_alias_polys = 0;

}


void MYgluPerspective( GLdouble fovy, GLdouble aspect,
		     GLdouble zNear, GLdouble zFar )
{
   GLdouble xmin, xmax, ymin, ymax;

   ymax = zNear * tan( fovy * M_PI / 360.0 );
   ymin = -ymax;

   xmin = ymin * aspect;
   xmax = ymax * aspect;

   glFrustum( xmin, xmax, ymin, ymax, zNear, zFar );
}


/*
=============
R_SetupGL
=============
*/
void R_SetupGL (void)
{
	float	screenaspect;
	float	yfov;
	int		i;
	extern	int glwidth, glheight;
	int		x, x2, y2, y, w, h;

	//
	// set up viewpoint
	//
	glMatrixMode(GL_PROJECTION);
    glLoadIdentity ();
	x = r_refdef.vrect.x * glwidth/vid.width;
	x2 = (r_refdef.vrect.x + r_refdef.vrect.width) * glwidth/vid.width;
	y = (vid.height-r_refdef.vrect.y) * glheight/vid.height;
	y2 = (vid.height - (r_refdef.vrect.y + r_refdef.vrect.height)) * glheight/vid.height;

	// fudge around because of frac screen scale
	if (x > 0)
		x--;
	if (x2 < glwidth)
		x2++;
	if (y2 < 0)
		y2--;
	if (y < glheight)
		y++;

	w = x2 - x;
	h = y - y2;

	if (envmap)
	{
		x = y2 = 0;
		w = h = 256;
	}

	glViewport (glx + x, gly + y2, w, h);
    screenaspect = (float)r_refdef.vrect.width/r_refdef.vrect.height;
//	yfov = 2*atan((float)r_refdef.vrect.height/r_refdef.vrect.width)*180/M_PI;
	MYgluPerspective (r_refdef.fov_y, screenaspect, R_NEAR_CLIP, r_farclip);

	if (mirror)
	{
		if (mirror_plane->normal[2])
			glScalef (1, -1, 1);
		else
			glScalef (-1, 1, 1);
		glCullFace(GL_BACK);
	}
	else
		glCullFace(GL_FRONT);

	glMatrixMode(GL_MODELVIEW);
    glLoadIdentity ();

    glRotatef (-90,  1, 0, 0);	    // put Z going up
    glRotatef (90,  0, 0, 1);	    // put Z going up
    glRotatef (-r_refdef.viewangles[2],  1, 0, 0);
    glRotatef (-r_refdef.viewangles[0],  0, 1, 0);
    glRotatef (-r_refdef.viewangles[1],  0, 0, 1);
    glTranslatef (-r_refdef.vieworg[0],  -r_refdef.vieworg[1],  -r_refdef.vieworg[2]);

	glGetFloatv (GL_MODELVIEW_MATRIX, r_world_matrix);

	//
	// set drawing parms
	//
	if (gl_cull.value)
		glEnable(GL_CULL_FACE);
	else
		glDisable(GL_CULL_FACE);

	glDisable(GL_BLEND);
	glDisable(GL_ALPHA_TEST);
	glEnable(GL_DEPTH_TEST);
}

/*
=============================================================================

TIMING THE PASSES

With r_gputime, how long the GPU takes over each pass of the frame, and
how far into it the CPU is as it sends each, averaged over 300 frames (or
as many as r_gputime says, above 1) and printed.  The GPU's times are stamped as it reaches each point, read a few
frames later so nothing waits on them.  A pass the CPU is slow to send
shows as GPU time too, the GPU waiting for it: compare a small window's
times with a large one's to see what the pixels cost.

=============================================================================
*/

#include <SDL.h>

cvar_t	r_gputime = {"r_gputime", "0"};

enum {GPU_START, GPU_SHADOWS, GPU_TEXELS, GPU_WORLD, GPU_CAUSTICS, GPU_ENTITIES, GPU_LIQUIDS, GPU_ATMOSPHERE, GPU_END, GPU_STAMPS};
#define	GPU_FRAMES		4		// frames' stamps in flight
#define	GPU_AVERAGE		300		// frames to a print; r_gputime's value instead, above 1 (10 at least)

static const char	*gpupasses[GPU_STAMPS] = {"all", "shadows", "texels", "world", "caustics", "entities", "liquids", "atmosphere", "the rest"};

static void (APIENTRY *qglQueryCounter) (GLuint, GLenum);
static void (APIENTRY *qglGenQueries) (GLsizei, GLuint *);
static void (APIENTRY *qglGetQueryObjectui64v) (GLuint, GLenum, GLuint64 *);
static GLuint	gpuqueries[GPU_FRAMES][GPU_STAMPS];
static int		gpustamped[GPU_FRAMES];		// a bit for each stamp made
static int		gpuframe, gpucount;
static qboolean	gpuready, gpunone;
static double	gpucpustart, gpucpu[GPU_STAMPS];
static double	gpusum[GPU_STAMPS], gpucpusum[GPU_STAMPS];

static void GpuStamp (int stamp)
{
	GLuint64	t[GPU_STAMPS];
	int			i, now, oldest;
	char		line[512];

	if (!r_gputime.value || gpunone)
		return;
	if (!gpuready)
	{
		qglQueryCounter = SDL_GL_GetProcAddress ("glQueryCounter");
		qglGenQueries = SDL_GL_GetProcAddress ("glGenQueries");
		qglGetQueryObjectui64v = SDL_GL_GetProcAddress ("glGetQueryObjectui64v");
		if (!qglQueryCounter || !qglGenQueries || !qglGetQueryObjectui64v)
		{
			Con_Printf ("r_gputime: this OpenGL can't time the GPU\n");
			gpunone = true;
			return;
		}
		qglGenQueries (GPU_FRAMES * GPU_STAMPS, gpuqueries[0]);
		gpuready = true;
	}

	now = gpuframe % GPU_FRAMES;
	if (stamp == GPU_START)
	{
		gpustamped[now] = 0;
		gpucpustart = Sys_FloatTime ();
	}
	qglQueryCounter (gpuqueries[now][stamp], GL_TIMESTAMP);
	gpustamped[now] |= 1 << stamp;
	gpucpu[stamp] = Sys_FloatTime () - gpucpustart;
	if (stamp != GPU_END)
		return;

	// the oldest frame's stamps, if it made them all, in order (a frame
	// drawn in two goes, or cut short and begun again, stamps out of order,
	// and its unsigned steps would come out near 2^64 ns)
	oldest = (gpuframe + 1) % GPU_FRAMES;
	if (gpustamped[oldest] == (1 << GPU_STAMPS) - 1)
	{
		for (i=0 ; i<GPU_STAMPS ; i++)
			qglGetQueryObjectui64v (gpuqueries[oldest][i], GL_QUERY_RESULT, &t[i]);
		for (i=1 ; i<GPU_STAMPS && t[i] >= t[i-1] ; i++)
			;
		if (i < GPU_STAMPS)
			gpustamped[oldest] = 0;		// passed over
	}
	if (gpustamped[oldest] == (1 << GPU_STAMPS) - 1)
	{
		gpusum[0] += (t[GPU_END] - t[GPU_START]) * 1e-6;
		for (i=1 ; i<GPU_STAMPS ; i++)
			gpusum[i] += (t[i] - t[i-1]) * 1e-6;
		for (i=0 ; i<GPU_STAMPS ; i++)
			gpucpusum[i] += gpucpu[i] * 1000;
		gpucount++;
	}
	gpustamped[oldest] = 0;
	gpuframe++;

	if (gpucount < (r_gputime.value > 1 ? (int)fmax (r_gputime.value, 10) : GPU_AVERAGE))
		return;
	line[0] = 0;
	for (i=0 ; i<GPU_STAMPS ; i++)
		Q_strcat (line, va ("%s%s %.3f", i ? ", " : "", gpupasses[i], gpusum[i] / gpucount));
	Con_Printf ("GPU ms: %s\n", line);
	line[0] = 0;
	for (i=1 ; i<GPU_STAMPS ; i++)
		Q_strcat (line, va ("%s%s %.3f", i > 1 ? ", " : "", gpupasses[i], gpucpusum[i] / gpucount));
	Con_Printf ("CPU ms, each sent by: %s\n", line);
	memset (gpusum, 0, sizeof(gpusum));
	memset (gpucpusum, 0, sizeof(gpucpusum));
	gpucount = 0;
}

// between the world's texels lit (gl_texel.c) and the world drawn
void R_GpuStampTexels (void)
{
	GpuStamp (GPU_TEXELS);
}

/*
================
R_RenderScene

r_refdef must be set before the first call
================
*/
void R_RenderScene (void)
{
	R_SetupFrame ();

	R_SetFrustum ();

	GpuStamp (GPU_START);
	R_ReliefFrame ();
	CPU_Begin (CPU_SHADOWS);
	R_ShadowFrame ();	// shadows of moving things: their cubes, before the view
	CPU_End (CPU_SHADOWS);
	CPU_Begin (CPU_BOUNCE);
	R_Quake3BakeFrame ();
	R_BounceFrame ();	// the dynamic lights' light bounced, before the lightmaps are built
	CPU_End (CPU_BOUNCE);
	R_TeleportFrame ();	// the places teleporters lead, pictured when the map's first drawn
	R_LiquidSimFrame ();	// the bodies of liquid moving, before anything shows them
	R_MarksFrame ();		// weapons' marks and blood painted since, before the world shows them
	R_WoundsFrame ();		// and bodies' wounds
	R_LitterFrame ();		// shells thrown out, and what's in the air moved
	R_UpFrame ();			// before any view places a flash at a gun's muzzle

	R_PortalFrame ();		// what the mirrors and portals in view show

	R_SetupGL ();
	Fog_Frame ();		// after the shadows' own drawing, before the view's

	R_ShadowView ();

	R_MarkLeaves ();	// done here so we know if we're in water

	GpuStamp (GPU_SHADOWS);
	CPU_Begin (CPU_WORLD);
	R_DrawWorld ();		// adds static entities to the list
	CPU_End (CPU_WORLD);
	GpuStamp (GPU_WORLD);
	R_DrawCaustics ();	// light the water gathers onto what's under it
	GpuStamp (GPU_CAUSTICS);

	S_ExtraUpdate ();	// don't let sound get messed up if going slow

	R_DrawEntitiesOnList ();

	GL_DisableMultitexture();

	GLSL_DrawContacts ();
	R_RenderDlights ();
	R_DrawFogVolumes ();	// over what's solid: what's seen through is faded as it's drawn
	R_Quake3DrawLater ();

	R_DrawParticles ();
	CL_Q2DrawBeams ();
	CL_Q2NDrawBeams ();
	R_Q3DrawLater ();
	CL_Q3DrawEffects (UP_BEYOND);
	R_DrawUpEffects (UP_BEYOND);

#ifdef GLTEST
	Test_Draw ();
#endif

}


/*
=============
R_Clear
=============
*/
void R_Clear (void)
{
	static int trickframe;
	qboolean freecam = CL_FreeSpectating ()
		|| (noclip_anglehack && Mod_PointInLeaf (r_refdef.vieworg, cl.worldmodel)->contents == CONTENTS_SOLID);
	GLbitfield clear = freecam || gl_clear.value ? GL_COLOR_BUFFER_BIT : 0;

	if (r_mirroralpha.value != 1.0)
	{
		clear |= GL_DEPTH_BUFFER_BIT;
		gldepthmin = 0;
		gldepthmax = 0.5;
		glDepthFunc (GL_LEQUAL);
	}
	else if (gl_ztrick.value && !freecam)
	{
		trickframe++;
		if (trickframe & 1)
		{
			gldepthmin = 0;
			gldepthmax = 0.49999;
			glDepthFunc (GL_LEQUAL);
		}
		else
		{
			gldepthmin = 1;
			gldepthmax = 0.5;
			glDepthFunc (GL_GEQUAL);
		}
	}
	else
	{
		clear |= GL_DEPTH_BUFFER_BIT;
		gldepthmin = 0;
		gldepthmax = 1;
		glDepthFunc (GL_LEQUAL);
	}

	if (freecam)
	{
		GLfloat color[4];

		// The camera can leave the BSP, where no world polygons cover the background.
		trickframe = 0;
		glGetFloatv (GL_COLOR_CLEAR_VALUE, color);
		glClearColor (0, 0, 0, 1);
		glClear (clear);
		glClearColor (color[0], color[1], color[2], color[3]);
	}
	else if (clear)
		glClear (clear);

	glDepthRange (gldepthmin, gldepthmax);
}

/*
=============
R_Mirror
=============
*/
void R_Mirror (void)
{
	float		d;
	msurface_t	*s;
	entity_t	*ent;

	if (!mirror)
		return;

	memcpy (r_base_world_matrix, r_world_matrix, sizeof(r_base_world_matrix));

	d = DotProduct (r_refdef.vieworg, mirror_plane->normal) - mirror_plane->dist;
	VectorMA (r_refdef.vieworg, -2*d, mirror_plane->normal, r_refdef.vieworg);

	d = DotProduct (vpn, mirror_plane->normal);
	VectorMA (vpn, -2*d, mirror_plane->normal, vpn);

	r_refdef.viewangles[0] = -asin (vpn[2])/M_PI*180;
	r_refdef.viewangles[1] = atan2 (vpn[1], vpn[0])/M_PI*180;
	r_refdef.viewangles[2] = -r_refdef.viewangles[2];

	ent = &cl_entities[CL_ViewBody ()];
	if (cl_numvisedicts < MAX_VISEDICTS)
	{
		cl_visedicts[cl_numvisedicts] = ent;
		cl_numvisedicts++;
	}

	gldepthmin = 0.5;
	gldepthmax = 1;
	glDepthRange (gldepthmin, gldepthmax);
	glDepthFunc (GL_LEQUAL);

	R_RenderScene ();
	R_DrawWaterSurfaces ();

	gldepthmin = 0;
	gldepthmax = 0.5;
	glDepthRange (gldepthmin, gldepthmax);
	glDepthFunc (GL_LEQUAL);

	// blend on top
	glEnable (GL_BLEND);
	glMatrixMode(GL_PROJECTION);
	if (mirror_plane->normal[2])
		glScalef (1,-1,1);
	else
		glScalef (-1,1,1);
	glCullFace(GL_FRONT);
	glMatrixMode(GL_MODELVIEW);

	glLoadMatrixf (r_base_world_matrix);

	glColor4f (1,1,1,r_mirroralpha.value);
	s = cl.worldmodel->textures[mirrortexturenum]->texturechain;
	for ( ; s ; s=s->texturechain)
		R_RenderBrushPoly (s);
	cl.worldmodel->textures[mirrortexturenum]->texturechain = NULL;
	glDisable (GL_BLEND);
	glColor4f (1,1,1,1);
}

/*
================
R_RenderView

r_refdef must be set before the first call
================
*/
void R_RenderView (void)
{
	double	time1, time2;
	GLfloat colors[4] = {(GLfloat) 0.0, (GLfloat) 0.0, (GLfloat) 1, (GLfloat) 0.20};

	if (r_norefresh.value)
		return;

	if (!r_worldentity.model || !cl.worldmodel)
		Sys_Error ("R_RenderView: NULL worldmodel");

	if (r_speeds.value)
	{
		glFinish ();
		time1 = Sys_FloatTime ();
		c_brush_polys = 0;
		c_alias_polys = 0;
	}

	mirror = false;

	if (gl_finish.value)
		glFinish ();

	R_Clear ();

	// render normal view

/***** Experimental silly looking fog ******
****** Use r_fullbright if you enable ******
	glFogi(GL_FOG_MODE, GL_LINEAR);
	glFogfv(GL_FOG_COLOR, colors);
	glFogf(GL_FOG_END, 512.0);
	glEnable(GL_FOG);
********************************************/

	R_RenderScene ();
	GpuStamp (GPU_ENTITIES);
	R_WaterBloodFrame ();		// what's bled into the water, in sight or not; none (cleared) when it isn't shown
	if (ENHANCED (r_liquids))
	{
		R_DrawLiquids (1);		// before the gun, which they'd otherwise show in them
		R_DrawGlass ();
		R_DrawTranslucentEntities ();
		R_DrawShells ();
	}
	GpuStamp (GPU_LIQUIDS);
	R_DrawMist ();				// over the pools, and what's in it
	if (ENHANCED (r_liquids))
	{	// this side of the liquids
		CL_Q3DrawEffects (UP_HERE);
		R_DrawUpEffects (UP_HERE);
	}
	R_DrawFlares ();			// round lamps
	R_DrawAtmosphere ();		// sunlight in the air, before the gun too
	GpuStamp (GPU_ATMOSPHERE);
	if (ENHANCED (r_liquids))
		R_DrawWaterExit (r_framecount);
	R_DrawViewModel ();
	if (!ENHANCED (r_liquids))
	{
		R_DrawWaterSurfaces ();
		R_DrawGlass ();
		R_DrawTranslucentEntities ();
		R_DrawShells ();
		CL_Q3DrawEffects (UP_HERE);
		R_DrawUpEffects (UP_HERE);
	}

//  More fog right here :)
//	glDisable(GL_FOG);
//  End of all fog code...

	// render mirror view
	R_Mirror ();

	Fog_EndFrame ();
	R_PolyBlend ();
	GpuStamp (GPU_END);

	if (r_speeds.value)
	{
//		glFinish ();
		time2 = Sys_FloatTime ();
		Con_Printf ("%3i ms  %4i wpoly %4i epoly\n", (int)((time2-time1)*1000), c_brush_polys, c_alias_polys); 
	}
}
