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

Modified by the upQuake developers on 2026-12-27.
*/

#include "quakedef.h"
#include "gameplay.h"

qboolean CL_Q2Active (void)
{
	return cls.state == ca_connected && cl.stats[STAT_Q2MODE] && !cl.stats[STAT_SPECTATE];
}

/*
==============================================================================

THE STATUS BAR

==============================================================================
*/

typedef struct {char name[32]; int texture, width, height;} pic_t;

static pic_t	pics[64];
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

static void DrawPicture (int x, int y, const char *name)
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

static void DrawNumber (int x, int y, int value, int width, qboolean red)
{
	char	text[16], *at = text;
	int		length;

	snprintf (text, sizeof(text), "%i", value);
	length = strlen (text);
	if (length > width)
		length = width;
	x += 2 + 16 * (width - length);
	for ( ; length ; length--, at++, x+=16)
		DrawPicture (x, y, va (*at == '-' ? "%snum_minus" : "%snum_%c", red ? "a" : "", *at));
}

void CL_Q2DrawHud (void)
{
	static const char	*const ammos[NUM_Q2AMMO] = {"", "a_shells", "a_bullets", "a_cells", "a_grenades", "a_rockets", "a_slugs"};
	static const char	*const armor[4] = {"", "i_jacketarmor", "i_combatarmor", "i_bodyarmor"};
	static const char	*const timers[4] = {"", "p_quad", "p_invulnerability", "p_envirosuit"};
	int			x = (int)(vid.width - 320) / 2, y = vid.height - 24;
	int			health = cl.stats[STAT_HEALTH], kind = cl.stats[STAT_Q2AMMOKIND], ammo = cl.stats[STAT_Q2AMMO];
	qboolean	blink = ((int)(cl.time * 10) & 4) != 0;

	DrawNumber (x, y, health, 3, health <= 25 && (health <= 0 || blink));
	DrawPicture (x + 50, y, "i_health");
	if (kind > 0 && kind < NUM_Q2AMMO)
	{
		DrawNumber (x + 100, y, ammo, 3, ammo <= 5 && blink);
		DrawPicture (x + 150, y, ammos[kind]);
	}
	kind = cl.stats[STAT_Q2ARMOR];
	if (kind > 0 && kind < 4)
	{
		DrawNumber (x + 200, y, cl.stats[STAT_ARMOR], 3, false);
		DrawPicture (x + 250, y, armor[kind]);
	}
	y -= 26;
	kind = cl.stats[STAT_Q2PICKUP];
	if (kind > 0 && kind <= num_q2items)
	{
		DrawPicture (x, y, q2_items[kind - 1].icon);
		Draw_String (x + 26, y + 8, q2_items[kind - 1].name);
	}
	kind = cl.stats[STAT_Q2TIMER];
	if (kind > 0 && kind < 4)
	{
		DrawNumber (x + 246, y, cl.stats[STAT_Q2SECONDS], 2, false);
		DrawPicture (x + 296, y, timers[kind]);
	}
	if (cl.gametype == GAME_DEATHMATCH && cl.viewentity > 0 && cl.viewentity <= cl.maxclients)
		DrawNumber (vid.width - 50, 2, cl.scores[cl.viewentity - 1].frags, 3, false);
}

/*
==============================================================================

THE VIEW

==============================================================================
*/

static float	bobtime;
static double	swaytime;
static vec3_t	swayfrom, sway[2];

void CL_Q2NewMap (void)
{
	int		i, kept = 0;

	// Retry missing pictures without losing the textures cached after them.
	for (i=0 ; i<numpics ; i++)
		if (pics[i].texture)
			pics[kept++] = pics[i];
	numpics = kept;
	bobtime = 0;
	swaytime = 0;
	memset (sway, 0, sizeof(sway));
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
static int Nearest (int color)
{
	static short	found[256];
	const byte		*want = Quake2_Colors ();
	int				i, best = 0, least = 1<<30;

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

static void BlasterHit (vec3_t org, vec3_t dir)
{
	particle_t	*p;
	dlight_t	*dl;
	int			i, j, d;

	for (i=0 ; i<40 && (p = R_PartNew ()) != NULL ; i++)
	{
		p->color = Nearest (0xe0 + (rand () & 7));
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
	R_MarkShot (org, MARK_BURN);
	S_StartSound (-1, 0, S_PrecacheSound ("q2:weapons/lashit.wav"), org, 1, 1);
}

static void RailTrail (vec3_t start, vec3_t end)
{
	vec3_t		along, right, up, dir;
	particle_t	*p;
	float		length, at, step;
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
	for (at=0 ; at<length && (p = R_PartNew ()) != NULL ; at+=step)
	{
		float	c = cos (at * 0.1), s = sin (at * 0.1);

		p->color = Nearest (0x74 + (rand () & 7));
		p->type = pt_static;
		p->die = cl.time + 0.8 + (rand () & 255) / 1275.0;
		for (j=0 ; j<3 ; j++)
		{
			dir[j] = right[j]*c + up[j]*s;
			p->org[j] = start[j] + along[j]*at + dir[j]*3;
			p->vel[j] = dir[j]*6;
		}
	}
	for (i=0, at=0 ; at<length && (p = R_PartNew ()) != NULL ; at+=step, i++)
	{
		p->color = Nearest (rand () & 15);
		p->type = pt_static;
		p->die = cl.time + 0.4 + (rand () & 255) / 1275.0;
		for (j=0 ; j<3 ; j++)
		{
			p->org[j] = start[j] + along[j]*at + crand ()*3;
			p->vel[j] = crand ()*3;
		}
	}
	VectorMA (end, -2, along, dir);
	R_MarkShot (dir, MARK_HOLE);
}

// False for one of Quake's, and explosions, which are its but for their sound
qboolean CL_Q2TempEntity (int type)
{
	vec3_t	org, to;
	int		i;

	switch (type)
	{
	case TE_Q2BLASTER:
		Read3 (org);
		for (i=0 ; i<3 ; i++)
			to[i] = MSG_ReadChar () / 127.0;
		BlasterHit (org, to);
		return true;

	case TE_Q2RAIL:
		Read3 (org);
		Read3 (to);
		RailTrail (org, to);
		return true;
	}
	return false;
}
