/*
Copyright (C) 1997-2001 Id Software, Inc.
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
/*
cl_quake2.c -- what a player of Quake II's game sees: its status bar, its view and its shots

After id's client/cl_scrn.c and cl_fx.c, and game/p_view.c and g_spawn.c for
where things go, from https://github.com/id-Software/Quake-2 at revision
372afde46e7defc9dd2d719a1732b8ace1fa096e.

Modified by the upQuake developers on 2026-12-27, 2026-12-28, 2026-12-29, 2026-12-30.
*/

#include "quakedef.h"
#include "q2native.h"
#include "upfx.h"
#include "gameplay.h"

qboolean CL_Q2Active (void)
{
	return cls.state == ca_connected && !q2n_active && cl.stats[STAT_Q2MODE] && !cl.stats[STAT_SPECTATE];
}

/*
==============================================================================

THE STATUS BAR

==============================================================================
*/

typedef struct {char name[32]; int texture, width, height;} pic_t;

static pic_t	pics[96];
static int		numpics;

static const pic_t *Picture (const char *name)
{
	const byte	*colors;
	byte		*data;
	unsigned	*rgba;
	pic_t		*p;
	int			i;

	for (i=0 ; i<numpics ; i++)
		if (!strcmp (pics[i].name, name))
			return &pics[i];
	if (numpics == sizeof(pics)/sizeof(pics[0]))
		return NULL;
	p = &pics[numpics++];
	memset (p, 0, sizeof(*p));		// one that can't be had isn't asked for again
	snprintf (p->name, sizeof(p->name), "%s", name);
	data = Quake2_LoadPicture (va ("q2:pics/%s.pcx", p->name), &p->width, &p->height);
	colors = Quake2_Colors ();
	rgba = data && colors ? malloc (p->width * p->height * sizeof(*rgba)) : NULL;
	if (rgba)
	{
		for (i=0 ; i<p->width*p->height ; i++)
		{
			byte		*out = (byte *)&rgba[i];
			const byte	*c = colors + data[i]*3;

			out[0] = c[0];
			out[1] = c[1];
			out[2] = c[2];
			out[3] = data[i] == 255 ? 0 : 255;
		}
		p->texture = texture_extension_number++;
		GL_Bind (p->texture);
		GL_Upload32 (rgba, p->width, p->height, false, true);
	}
	free (rgba);
	free (data);
	return p;
}

void CL_Q2Picture (int x, int y, const char *name)
{
	const pic_t	*p = Picture (name);

	if (!p || !p->texture)
		return;
	glColor4f (1, 1, 1, 1);
	GL_Bind (p->texture);
	glBegin (GL_QUADS);
	glTexCoord2f (0, 0);
	glVertex2f (x, y);
	glTexCoord2f (1, 0);
	glVertex2f (x + p->width, y);
	glTexCoord2f (1, 1);
	glVertex2f (x + p->width, y + p->height);
	glTexCoord2f (0, 1);
	glVertex2f (x, y + p->height);
	glEnd ();
}

void CL_Q2Number (int x, int y, int value, int width, qboolean red)
{
	char	text[16], *at = text;
	int		length;

	snprintf (text, sizeof(text), "%i", value);
	length = strlen (text);
	if (length > width)
		length = width;
	x += 2 + 16 * (width - length);
	for ( ; length ; length--, at++, x+=16)
		CL_Q2Picture (x, y, va (*at == '-' ? "%snum_minus" : "%snum_%c", red ? "a" : "", *at));
}

void CL_Q2DrawHud (void)
{
	static const char	*const ammos[NUM_Q2AMMO] = {"", "a_shells", "a_bullets", "a_cells", "a_grenades", "a_rockets", "a_slugs"};
	static const char	*const armor[4] = {"", "i_jacketarmor", "i_combatarmor", "i_bodyarmor"};
	static const char	*const timers[5] = {"", "p_quad", "p_invulnerability", "p_envirosuit", "p_rebreather"};
	int			x = (int)(vid.width - 320) / 2, y = vid.height - 24;
	int			i, health = cl.stats[STAT_HEALTH], kind = cl.stats[STAT_Q2AMMOKIND], ammo = cl.stats[STAT_Q2AMMO];
	qboolean	blink = ((int)(cl.time * 10) & 4) != 0;

	CL_Q2Number (x, y, health, 3, health <= 25 && (health <= 0 || blink));
	CL_Q2Picture (x + 50, y, "i_health");
	if (kind > 0 && kind < NUM_Q2AMMO)
	{
		CL_Q2Number (x + 100, y, ammo, 3, ammo <= 5 && blink);
		CL_Q2Picture (x + 150, y, ammos[kind]);
	}
	kind = cl.stats[STAT_Q2ARMOR];
	if (kind & 4 && (kind == 4 || (int)(cl.time * 10) & 8))
	{	// it takes turns with the other
		CL_Q2Number (x + 200, y, cl.stats[STAT_Q2CELLS], 3, false);
		CL_Q2Picture (x + 250, y, "i_powershield");
	}
	else if (kind & 3)
	{
		kind &= 3;
		CL_Q2Number (x + 200, y, cl.stats[STAT_ARMOR], 3, false);
		CL_Q2Picture (x + 250, y, armor[kind]);
	}
	kind = cl.stats[STAT_Q2SELECTED];
	for (i=0 ; kind && i<num_q2items ; i++)
		if ((q2_items[i].kind == Q2I_HELD || q2_items[i].kind == Q2I_POWERARMOR) && q2_items[i].which == kind)
			CL_Q2Picture (x + 296, y, q2_items[i].icon);
	y -= 26;
	kind = cl.stats[STAT_Q2PICKUP];
	if (kind > 0 && kind <= num_q2items)
	{
		CL_Q2Picture (x, y, q2_items[kind - 1].icon);
		Draw_String (x + 26, y + 8, q2_items[kind - 1].name);
	}
	kind = cl.stats[STAT_Q2TIMER];
	if (kind > 0 && kind < 5)
	{
		CL_Q2Number (x + 246, y, cl.stats[STAT_Q2SECONDS], 2, false);
		CL_Q2Picture (x + 296, y, timers[kind]);
	}
	Sbar_DrawCarried (x + 160, y + 4, cl.items);		// what the level's own game has them carry
	if (cl.gametype == GAME_DEATHMATCH && cl.viewentity > 0 && cl.viewentity <= cl.maxclients)
		CL_Q2Number (vid.width - 50, 2, cl.scores[cl.viewentity - 1].frags, 3, false);
}

/*
==============================================================================

THE VIEW

==============================================================================
*/

static float	bobtime;
static double	swaytime;
static vec3_t	swayfrom, sway[2];

// what the BFG leaves for a moment
static struct {vec3_t org; double start;}		hits[16];
static struct {vec3_t start, end; double die;}	lasers[32];

void CL_Q2NewMap (void)
{
	int		i, kept = 0;

	CL_Q2ClearBlasts ();
	if (sv.active && Gameplay_Weapons (GAMEPLAY_QUAKE2))
		CL_Q2PrecacheBlasts ();

	// Retry missing pictures without losing the textures cached after them.
	for (i=0 ; i<numpics ; i++)
		if (pics[i].texture)
			pics[kept++] = pics[i];
	numpics = kept;
	bobtime = 0;
	swaytime = 0;
	memset (sway, 0, sizeof(sway));
	memset (hits, 0, sizeof(hits));
	memset (lasers, 0, sizeof(lasers));
}

/*
The bob, the lean of a run and the gun's sway, after everything else has moved the view
*/
void CL_Q2View (entity_t *gun)
{
	vec3_t	forward, right, up;
	float	speed = sqrt (cl.velocity[0]*cl.velocity[0] + cl.velocity[1]*cl.velocity[1]);
	float	time = bobtime, wave, bob, delta, blend, back;
	int		i, side;

	if (speed < 5)
		bobtime = time = 0;
	else if (cl.onground)
	{
		bobtime += host_frametime * (speed > 210 ? 2.5 : speed > 100 ? 1.25 : 0.625);
		time = bobtime;
	}
	if (cl.viewheight < 10)
		time *= 4;				// ducked
	side = (int)time & 1 ? -1 : 1;
	wave = fabs (sin (time * M_PI));

	bob = wave * speed * 0.005;
	r_refdef.vieworg[2] += bob > 6 ? 6 : bob;
	AngleVectors (cl.viewangles, forward, right, up);
	back = cl.punchangle[0] <= -1 && cl.punchangle[0] >= -3 ? (cl.punchangle[0] <= -3 ? -3 : -2) : 0;
	VectorMA (r_refdef.vieworg, back, forward, r_refdef.vieworg);

	delta = wave * speed * 0.002 * (cl.viewheight < 10 ? 6 : 1);
	r_refdef.viewangles[PITCH] += DotProduct (cl.velocity, forward) * 0.002 + delta;
	r_refdef.viewangles[ROLL] += DotProduct (cl.velocity, right) * 0.005 + delta * side;

	// the gun is behind the eyes' turn, as they were a tenth of a second ago
	if (cl.time >= swaytime + 0.1 || cl.time < swaytime)
	{
		VectorCopy (sway[1], sway[0]);
		for (i=0 ; i<3 ; i++)
		{
			delta = swaytime ? swayfrom[i] - cl.viewangles[i] : 0;
			if (delta > 180)
				delta -= 360;
			if (delta < -180)
				delta += 360;
			sway[1][i] = delta > 45 ? 45 : delta < -45 ? -45 : delta;
		}
		VectorCopy (cl.viewangles, swayfrom);
		swaytime = cl.time;
	}
	blend = (cl.time - swaytime) * 10;
	VectorCopy (r_refdef.vieworg, gun->origin);
	VectorCopy (r_refdef.viewangles, gun->angles);
	for (i=0 ; i<3 ; i++)
	{
		delta = sway[0][i] + (sway[1][i] - sway[0][i]) * blend;
		gun->angles[i] += 0.2 * delta;
		if (i == YAW)
			gun->angles[ROLL] += 0.1 * delta;
	}
	gun->angles[PITCH] += wave * speed * 0.005;
	gun->angles[YAW] += wave * speed * 0.01 * side;
	gun->angles[ROLL] += wave * speed * 0.005 * side;
	gun->angles[PITCH] = -gun->angles[PITCH];		// entities' go the other way
}

/*
==============================================================================

SHOTS

==============================================================================
*/

// Quake's nearest to one of Quake II's colors
int CL_Q2Nearest (int color)
{
	static short	found[256];
	const byte		*want = Quake2_Colors ();
	int				i, best = 0, least = 1<<30;

	color &= 255;			// the server's can be any, and a spark's is up to 7 more
	if (!want)
		return 15;
	if (found[color])
		return found[color] - 1;
	want += color * 3;
	for (i=0 ; i<255 ; i++)
	{
		const byte	*c = (const byte *)&d_8to24table[i];
		int			r = c[0] - want[0], g = c[1] - want[1], b = c[2] - want[2], off = r*r + g*g + b*b;

		if (off < least)
		{
			least = off;
			best = i;
		}
	}
	found[color] = best + 1;
	return best;
}

static float crand (void)
{
	return (rand () & 32767) * (2.0 / 32767) - 1;
}

static void Read3 (vec3_t v)
{
	int		i;

	for (i=0 ; i<3 ; i++)
		v[i] = MSG_ReadCoord (cl.protocolflags);
}

void CL_Q2BlasterHit (vec3_t org, vec3_t dir)
{
	particle_t	*p;
	dlight_t	*dl;
	int			i, j, d;

	if (R_UpWeapons ())
		R_UpImpact (UP_BLASTER, org, dir, 4);
	else
		CL_Q2BlasterBurst (org, dir);
	for (i=0 ; !R_UpWeapons () && i<40 && (p = R_PartNew ()) != NULL ; i++)
	{
		p->color = CL_Q2Nearest (0xe0 + (rand () & 7));
		p->type = pt_grav;
		p->die = cl.time + 0.5 + (rand () & 255) / 850.0;
		d = rand () & 15;
		for (j=0 ; j<3 ; j++)
		{
			p->org[j] = org[j] + ((rand () & 7) - 4) + d*dir[j];
			p->vel[j] = dir[j]*30 + crand ()*40;
		}
	}
	dl = CL_AllocDlight (0);
	VectorCopy (org, dl->origin);
	dl->radius = 150;
	dl->die = cl.time + 0.3;
	dl->decay = 400;
	if (R_UpWeapons ())
		R_MarkShot (org, MARK_BURN, 15 / DAMAGE_SPIKE);
	S_StartSound (-1, 0, S_PrecacheSound ("q2:weapons/lashit.wav"), org, 1, 1);
}

void CL_Q2RailTrail (vec3_t start, vec3_t end)
{
	vec3_t		along, right, up, dir;
	particle_t	*p;
	entity_t	*by;
	float		length, at, step, times, damage = cl.gametype == GAME_DEATHMATCH ? 100 : 150;
	int			i, j;

	VectorSubtract (end, start, along);
	length = VectorNormalize (along);
	right[0] = along[1];
	right[1] = -along[0];
	right[2] = 0;
	if (!VectorNormalize (right))
		right[0] = 1;
	CrossProduct (right, along, up);

	// id's has a spark for each unit; far shots are thinned so there are some left for the rest
	step = length > 700 ? length / 700 : 1;
	if (R_UpWeapons ())
		R_UpRail (UP_PLASMA, start, end);
	for (at=0 ; !R_UpWeapons () && at<length && (p = R_PartNew ()) != NULL ; at+=step)
	{
		float	c = cos (at * 0.1), s = sin (at * 0.1);

		p->color = CL_Q2Nearest (0x74 + (rand () & 7));
		p->type = pt_static;
		p->die = cl.time + 0.8 + (rand () & 255) / 1275.0;
		for (j=0 ; j<3 ; j++)
		{
			dir[j] = right[j]*c + up[j]*s;
			p->org[j] = start[j] + along[j]*at + dir[j]*3;
			p->vel[j] = dir[j]*6;
		}
	}
	for (i=0, at=0 ; !R_UpWeapons () && at<length && (p = R_PartNew ()) != NULL ; at+=step, i++)
	{
		p->color = CL_Q2Nearest (rand () & 15);
		p->type = pt_static;
		p->die = cl.time + 0.4 + (rand () & 255) / 1275.0;
		for (j=0 ; j<3 ; j++)
		{
			p->org[j] = start[j] + along[j]*at + crand ()*3;
			p->vel[j] = crand ()*3;
		}
	}
	by = R_ShotFrom (end, dir);
	times = by && R_HasQuad (by - cl_entities) ? 4 : 1;
	R_LiquidShot (start, end, damage, times);
	R_MarkTrace (start, end, times);
	VectorMA (end, -4, along, dir);
	if (R_UpWeapons ())
		R_UpImpact (UP_PLASMA, dir, NULL, 4);
	if (R_UpWeapons ())
		R_MarkShot (dir, MARK_HOLE, damage / DAMAGE_PELLET);
}

static void GreenLight (vec3_t org, int key, float radius, double lasts, float decay)
{
	dlight_t	*dl = CL_AllocDlight (key);

	VectorCopy (org, dl->origin);
	dl->radius = radius;
	dl->die = cl.time + lasts;
	dl->decay = decay;
	dl->color[0] = 0.2;
	dl->color[1] = 1;
	dl->color[2] = 0.2;
}

void CL_Q2BfgBlast (vec3_t org)
{
	particle_t	*p;
	vec3_t		blast;
	qboolean	submerged;
	int			i, j;

	if (R_UpWeapons ())
		R_UpBlast (UP_GREEN, org, 1.3f);
	for (i=0 ; !R_UpWeapons () && i<256 && (p = R_PartNew ()) != NULL ; i++)
	{
		p->color = CL_Q2Nearest (0xd0 + (rand () & 7));
		p->type = pt_grav;
		p->die = cl.time + 0.6 + (rand () & 255) / 680.0;
		for (j=0 ; j<3 ; j++)
		{
			p->org[j] = org[j] + (rand () % 32) - 16;
			p->vel[j] = (rand () % 384) - 192;
		}
	}
	GreenLight (org, 0, 350, 0.5, 500);
	submerged = R_WaterBlastAt (org, blast);
	R_LiquidExplosion (org, 200 / DAMAGE_BLAST, submerged);
	if (submerged && R_UpWeapons ())
		R_WaterBlastParticles (blast, 200 / DAMAGE_BLAST);
	if (R_UpWeapons ())
		R_MarkBlast (org, MARK_SCORCH, 200 / DAMAGE_BLAST);
	R_LitterBlast (submerged ? blast : org, false);
}

// id's CL_ParticleEffect
static void Sparks (vec3_t org, vec3_t dir, int color)
{
	particle_t	*p;
	int			i, j, d;

	for (i=0 ; i<40 && (p = R_PartNew ()) != NULL ; i++)
	{
		p->color = CL_Q2Nearest (color + (rand () & 7));
		p->type = pt_grav;
		p->die = cl.time + 0.5 + (rand () & 255) / 850.0;
		d = rand () & 31;
		for (j=0 ; j<3 ; j++)
		{
			p->org[j] = org[j] + ((rand () & 7) - 4) + d*dir[j];
			p->vel[j] = crand ()*20;
		}
	}
	S_StartSound (-1, 0, S_PrecacheSound ("q2:weapons/lashit.wav"), org, 1, 1);
}

#define	NUMVERTEXNORMALS	162
extern float	r_avertexnormals[NUMVERTEXNORMALS][3];

// The sparks that crawl about it as it flies, new for each picture
void CL_Q2BfgSparks (vec3_t org)
{
	static vec3_t	turns[NUMVERTEXNORMALS];
	particle_t	*p;
	vec3_t		away;
	float		sy, cy, sp, cp, dist;
	int			i, j;

	if (!turns[0][0])
		for (i=0 ; i<NUMVERTEXNORMALS ; i++)
			for (j=0 ; j<3 ; j++)
				turns[i][j] = ((rand () & 255) + 1) * 0.01;
	for (i=0 ; i<NUMVERTEXNORMALS && (p = R_PartNew ()) != NULL ; i++)
	{
		sy = sin (cl.time * turns[i][0]);
		cy = cos (cl.time * turns[i][0]);
		sp = sin (cl.time * turns[i][1]);
		cp = cos (cl.time * turns[i][1]);
		dist = sin (cl.time + i) * 64;
		away[0] = r_avertexnormals[i][0]*dist + cp*cy*16;
		away[1] = r_avertexnormals[i][1]*dist + cp*sy*16;
		away[2] = r_avertexnormals[i][2]*dist - sp*16;
		VectorAdd (org, away, p->org);
		VectorCopy (vec3_origin, p->vel);
		p->color = CL_Q2Nearest (0xd0 + (int)(Length (away) / 90 * 7));
		p->type = pt_static;
		p->die = cl.time;
	}
}

void CL_Q2BfgTrail (entity_t *ent)
{
	if (strcmp (ent->model->name, "q2:sprites/s_bfg1.sp2"))
		return;
	GreenLight (ent->origin, ent - cl_entities, 200, 0.001, 0);
	CL_Q2BfgSparks (ent->origin);
}

void CL_Q2BfgHit (vec3_t org)
{
	int		i, best;

	for (i=best=0 ; i<(int)(sizeof(hits)/sizeof(hits[0])) ; i++)
		if (hits[i].start < hits[best].start)
			best = i;
	VectorCopy (org, hits[best].org);
	hits[best].start = cl.time;
	GreenLight (org, 0, 350, 0.4, 0);
}

void CL_Q2BfgLaser (vec3_t start, vec3_t end)
{
	int		i, best;

	for (i=best=0 ; i<(int)(sizeof(lasers)/sizeof(lasers[0])) ; i++)
		if (lasers[i].die < lasers[best].die)
			best = i;
	VectorCopy (start, lasers[best].start);
	VectorCopy (end, lasers[best].end);
	lasers[best].die = cl.time + 0.1;
}

void CL_Q2UpdateTEnts (entity_t *(*add) (void))
{
	entity_t	*ent;
	int			i, frame;

	CL_Q2ShowBlasts ();
	for (i=0 ; i<(int)(sizeof(hits)/sizeof(hits[0])) ; i++)
	{
		frame = (int)((cl.time - hits[i].start) * 10);
		if (!hits[i].start || frame < 0 || frame > 3)
			continue;
		ent = add ();
		if (!ent)
			return;
		VectorCopy (hits[i].org, ent->origin);
		ent->model = Mod_ForName ("q2:sprites/s_bfg2.sp2", false);
		ent->frame = frame;
		if (!ent->model || frame >= ent->model->numframes)
			cl_numvisedicts--;			// the one just added
	}
}

void CL_Q2DrawBeams (void)
{
	vec3_t	along, look, side;
	int		i;

	for (i=0 ; i<(int)(sizeof(lasers)/sizeof(lasers[0])) ; i++)
	{
		if (lasers[i].die <= cl.time || lasers[i].die > cl.time + 1)
			continue;
		VectorSubtract (lasers[i].end, lasers[i].start, along);
		VectorSubtract (r_origin, lasers[i].start, look);
		CrossProduct (along, look, side);
		if (!VectorNormalize (side))
			continue;
		VectorScale (side, 2, side);
		glDisable (GL_TEXTURE_2D);
		glDisable (GL_CULL_FACE);
		glEnable (GL_BLEND);
		glBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
		glDepthMask (GL_FALSE);
		glColor4f (0.1, 1, 0.1, 0.4);
		glBegin (GL_QUADS);
		glVertex3f (lasers[i].start[0] + side[0], lasers[i].start[1] + side[1], lasers[i].start[2] + side[2]);
		glVertex3f (lasers[i].start[0] - side[0], lasers[i].start[1] - side[1], lasers[i].start[2] - side[2]);
		glVertex3f (lasers[i].end[0] - side[0], lasers[i].end[1] - side[1], lasers[i].end[2] - side[2]);
		glVertex3f (lasers[i].end[0] + side[0], lasers[i].end[1] + side[1], lasers[i].end[2] + side[2]);
		glEnd ();
		glColor4f (1, 1, 1, 1);
		glDepthMask (GL_TRUE);
		glDisable (GL_BLEND);
		glEnable (GL_CULL_FACE);
		glEnable (GL_TEXTURE_2D);
	}
}

// False for one of Quake's, and explosions, which are its but for their sound
qboolean CL_Q2TempEntity (int type)
{
	vec3_t	org, to;
	int		i;

	switch (type)
	{
	case TE_Q2BFGHIT:
		Read3 (org);
		CL_Q2BfgHit (org);
		return true;

	case TE_Q2BFGBLAST:
		Read3 (org);
		CL_Q2BfgBlast (org);
		return true;

	case TE_Q2BFGLASER:
		Read3 (org);
		Read3 (to);
		CL_Q2BfgLaser (org, to);
		return true;

	case TE_Q2SPARKS:
		Read3 (org);
		for (i=0 ; i<3 ; i++)
			to[i] = MSG_ReadChar () / 127.0;
		Sparks (org, to, MSG_ReadByte ());
		return true;

	case TE_Q2BLASTER:
		Read3 (org);
		for (i=0 ; i<3 ; i++)
			to[i] = MSG_ReadChar () / 127.0;
		CL_Q2BlasterHit (org, to);
		return true;

	case TE_Q2RAIL:
		Read3 (org);
		Read3 (to);
		CL_Q2RailTrail (org, to);
		return true;
	}
	return false;
}
