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
// gl_upfx.c -- upQuake's weapon effects (upfx.c) in the maps it draws itself
//
// r_weaponfx 1 has them in place of each game's own.  Where a shot goes, what
// it does, its sound and its light stay the game's.

#include "quakedef.h"
#include "upfx.h"

extern cvar_t	sv_gravity, chase_active;
static double	fired[MAX_SCOREBOARD + 1];

static float Trace (const float *a, const float *b, float *normal)
{
	trace_t	trace;
	vec3_t	from, to;

	VectorCopy (a, from);
	VectorCopy (b, to);
	VectorCopy (vec3_origin, normal);
	if (!cl.worldmodel)
		return 1;
	if (!R_TraceSolid (from, to, &trace))
		return 0;			// it starts in a wall
	VectorCopy (trace.plane.normal, normal);
	return trace.fraction;
}

static int Wet (const float *at)
{
	vec3_t	p;
	int		c;

	if (!cl.worldmodel)
		return false;
	VectorCopy (at, p);
	c = Mod_PointInLeaf (p, cl.worldmodel)->contents;
	return c <= CONTENTS_WATER && c >= CONTENTS_LAVA;
}

static void Lit (const float *at, float *rgb)
{
	vec3_t	p;

	VectorCopy (at, p);
	rgb[0] = rgb[1] = rgb[2] = cl.worldmodel ? R_AirLight (p) : 1;
}

static const upworld_t *World (void)
{
	static upworld_t	world = {Trace, Wet, Lit, 800};

	world.gravity = sv_gravity.value;
	return &world;
}

static qboolean Stuck (vec3_t at)
{
	trace_t	trace;
	vec3_t	to;

	VectorCopy (at, to);
	to[2] += 0.1f;
	return cl.worldmodel && !R_TraceSolid (at, to, &trace);
}

// What's sent of where may be rounded into the wall it struck: out of it, by the shortest way there is
static void Free (vec3_t at)
{
	vec3_t	to;
	int		i, k, far;

	if (!Stuck (at))
		return;
	for (far=1 ; far<=16 ; far*=2)
		for (i=1 ; i<27 ; i++)
		{
			VectorCopy (at, to);
			for (k=0 ; k<3 ; k++)
				to[k] += far * (((k == 0 ? i : k == 1 ? i/3 : i/9) % 3 + 1) % 3 - 1);
			if (!Stuck (to))
			{
				VectorCopy (to, at);
				return;
			}
		}
}

// The way out from whatever it's gone off against, and none in the open
static void Away (vec3_t at, vec3_t out)
{
	vec3_t	end, n;
	int		i;

	VectorCopy (vec3_origin, out);
	for (i=0 ; i<6 ; i++)
	{
		VectorCopy (at, end);
		end[i >> 1] += i & 1 ? 18 : -18;
		if (Trace (at, end, n) < 1)
			VectorAdd (out, n, out);
	}
	VectorNormalize (out);
}

qboolean R_UpSide (int side, vec3_t at)
{
	return side == UP_BOTH || (Wet (at) != Wet (r_origin)) == (side == UP_BEYOND);
}

void R_UpAway (vec3_t at, vec3_t out)
{
	Away (at, out);
}

void R_UpBlast (int look, vec3_t where, float size)
{
	vec3_t	at, away;

	VectorCopy (where, at);
	Free (at);
	Away (at, away);
	UpFx_Run (World (), cl.time);
	UpFx_Blast (World (), look, at, away, size);
}

void R_UpImpact (int look, vec3_t where, float *away, float size)
{
	vec3_t	at, out;

	VectorCopy (where, at);
	Free (at);
	if (away)
	{
		VectorCopy (away, out);
	}
	else
		Away (at, out);
	UpFx_Run (World (), cl.time);
	UpFx_Impact (World (), look, at, out, size);
}

void R_UpTrail (int look, vec3_t from, vec3_t to, float size)
{
	if (cl.time > cl.oldtime)
	{
		UpFx_Run (World (), cl.time);
		UpFx_Trail (World (), look, from, to, size);
	}
}

void R_UpBeam (int look, int key, vec3_t from, vec3_t to)
{
	UpFx_Run (World (), cl.time);
	UpFx_Beam (look, key, from, to);
}

void R_UpRail (int look, vec3_t from, vec3_t to)
{
	UpFx_Run (World (), cl.time);
	UpFx_Rail (look, from, to);
}

/*
A gun's flash.  at and way are where it's seen from outside; whoever's eyes
these are has it out at the gun in view
*/
void R_UpFlash (int look, int ent, const float *at, const float *way, float size)
{
	vec3_t	from, fwd, right, up;

	UpFx_Run (World (), cl.time);
	if (ent == cl.viewentity && !chase_active.value)
	{
		AngleVectors (cl.viewangles, fwd, right, up);
		if (!R_ViewFlashAt (from))
		{
			VectorMA (r_refdef.vieworg, 30, fwd, from);
			VectorMA (from, 8, right, from);
			VectorMA (from, -6, up, from);
		}
		UpFx_Flash (look, ent, from, fwd, size * 0.6f);
		return;
	}
	UpFx_Flash (look, ent, at, way, size);
}

void R_UpGun (int num, entity_t *ent)
{
	static const struct {const char *name; int look; float size;}	guns[] =
	{
		{"progs/v_shot2", UP_FIRE, 1.3f}, {"progs/v_nail2", UP_FIRE, 0.7f}, {"progs/v_nail", UP_FIRE, 0.55f}, {"progs/v_light", UP_BOLT, 0.6f},
		{"v_blast", UP_BLASTER, 0.7f}, {"v_hyperb", UP_BLASTER, 0.7f}, {"v_rail", UP_PLASMA, 1}, {"v_bfg", UP_GREEN, 1.4f}, {"v_shotg2", UP_FIRE, 1.3f}
	};
	model_t	*gun = cl.viewent.model;
	vec3_t	at, fwd, right, up;
	float	size = 1;
	int		i, look = UP_FIRE;

	if (num < 1 || num > cl.maxclients || num > MAX_SCOREBOARD || !ent->model || fired[num] == cl.mtime[0])
		return;
	fired[num] = cl.mtime[0];
	if (num == cl.viewentity && gun)
	{
		for (i=0 ; i<(int)(sizeof(guns)/sizeof(guns[0])) ; i++)
			if (strstr (gun->name, guns[i].name))
			{
				look = guns[i].look;
				size = guns[i].size;
				break;
			}
		if (!chase_active.value && R_ViewFlashAt (at))
		{
			AngleVectors (cl.viewangles, fwd, right, up);
			UpFx_Run (World (), cl.time);
			UpFx_Flash (look, num, at, fwd, size * 0.7f);
			return;
		}
	}
	else if (R_HeldWeapon (ent) == IT_LIGHTNING)
		look = UP_BOLT;
	AngleVectors (ent->angles, fwd, right, up);
	VectorMA (ent->origin, 26, fwd, at);
	VectorMA (at, 4, right, at);
	at[2] += 10;
	R_UpFlash (look, num, at, fwd, size);
}

void R_UpNewMap (void)
{
	memset (fired, 0, sizeof(fired));
	UpFx_Clear ();
}

void R_UpFrame (void)
{
	if (R_UpWeapons ())
		UpFx_Run (World (), cl.time);
	else
		UpFx_Clear ();
}

static void Triangles (const upvert_t *v, int num)
{
	byte	fogged[3];
	int		i;

	glBegin (GL_TRIANGLES);
	for (i=0 ; i<num ; i++, v++)
	{
		if (R_FogVolumeTint (v->at, v->color, fogged))
			glColor4ub (fogged[0], fogged[1], fogged[2], v->color[3]);
		else
			glColor4ubv (v->color);
		glVertex3fv (v->at);
	}
	glEnd ();
}

void R_DrawUpEffects (int side)
{
	const upvert_t	*verts;
	int		num, laid;

	if (!R_UpWeapons ())
		return;
	num = UpFx_Build (World (), r_origin, side, &verts, &laid);
	if (!num)
		return;
	glDisable (GL_TEXTURE_2D);
	glDisable (GL_CULL_FACE);
	glEnable (GL_BLEND);
	glShadeModel (GL_SMOOTH);
	glDepthMask (GL_FALSE);
	glBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	Triangles (verts, laid);
	glBlendFunc (GL_ONE, GL_ONE);
	Triangles (verts + laid, num - laid);
	glBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	glColor4f (1, 1, 1, 1);
	glDepthMask (GL_TRUE);
	glShadeModel (GL_FLAT);
	glDisable (GL_BLEND);
	glEnable (GL_CULL_FACE);
	glEnable (GL_TEXTURE_2D);
}
