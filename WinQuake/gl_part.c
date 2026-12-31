/*
Copyright (C) 1996-1997 Id Software, Inc.
Copyright (C) 2026 the upQuake developers
Modified 2026-12-17 and 2026-12-19 for particle lighting.
Modified 2026-12-29 for particle colors in fog, and 2026-12-30 for lightning on other games' maps
and for r_weaponfx.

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
// gl_part.c -- Quake's particles drawn and moved the enhanced way
//
// With r_particles on (and enhanced video):
// - each is drawn as software Quake drew it, a square of one solid colour,
//   not GLQuake's blurred dot: 4 of the 320 pixels of Quake's own screen
//   across within 64 units of the eye, 1 from 256 units on, and so a unit
//   and six tenths across in between (at a field of view of 90);
// - it goes by dissolving, not all at once: over the last part of its
//   life its square's pixels (those of the 320 across) drop out in a fixed
//   pattern, each particle's its own, so a single pixel's goes at its own
//   moment and a puff of them thins out; what burns down Quake's fire
//   ramps (explosions, rocket trails) dissolves over the end of the ramp;
// - blood and what's knocked off a wall are lit by the light where they
//   are, through Quake's colormap as the walls are, so they keep to its 256
//   colours; drops of blood darken as they fly; what glows (fire, sparks,
//   the lava's, magic) keeps its own colour;
// - they move as what they are: blood's drops and chips off a wall fall at
//   the world's gravity, slowed a little by the air; chips and sparks
//   bounce; blood's puff and a wall's dust are blown out and hang, slowed
//   hard, and thin out; blood left behind a gib sinks.  None goes through
//   a wall or the floor (Quake's went through anything), and the sky takes
//   any that reach it, by its face (behind it may be sky or solid); a shot
//   into the sky knocks nothing off it.
// Blood flies as drops by how hard the hit was (gl_marks.c).

#include "quakedef.h"

cvar_t	r_particles = {"r_particles", "1", true};	// 0: Quake's own particles, as GLQuake drew them
static cvar_t	r_particlescale = {"r_particlescale", "1", true};	// enhanced particle size (0.25 to 2)

extern particle_t	*active_particles, *free_particles, *particles;
extern cvar_t		sv_gravity;
extern cvar_t		chase_active;

enum {HIT_STOP, HIT_DIE, HIT_BOUNCE, HIT_LAND};

typedef struct
{
	float	weight;		// of the world's gravity it falls by
	float	drag;		// of its speed the air takes away each second
	int		hit;		// what a wall, the floor or a liquid does to it
	float	fadefrom;	// of its life before it starts to dissolve
	float	darken;		// colormap rows it darkens by over its life
} pstyleinfo_t;

static const pstyleinfo_t	styles[ps_count] =
{
	{0, 0, HIT_STOP, 0.6f, 0},			// ps_quake: its motion Quake's own
	{0.1f, 3, HIT_DIE, 0.35f, 0},		// ps_mist
	{1, 0.4f, HIT_LAND, 0.9f, 10},		// ps_drop
	{0.4f, 2, HIT_DIE, 0.3f, 4},		// ps_trail
	{0.05f, 2.5f, HIT_STOP, 0.2f, 6},	// ps_dust
	{1, 0.3f, HIT_BOUNCE, 0.5f, 4},		// ps_chip
	{1, 0.8f, HIT_BOUNCE, 0.5f, 0},		// ps_spark
	{1, 0.8f, HIT_BOUNCE, 0.6f, 0},		// ps_ember
};

// an ember's colours from white-hot to dull red, the palette's glowing ones
// (the weld's own, gl_marks.c), which it keeps in any light
static const byte	embers[] = {254, 253, 252, 239, 238, 237, 236, 235, 234, 233, 232, 231, 230, 229, 228, 227, 226};
#define	EMBER_RAMP	(int)(sizeof(embers) / sizeof(embers[0]))

#define	BOUNCE		0.4f	// of its speed into a wall a chip or spark keeps coming back off it
#define	SCUFF		0.7f	// and of the rest
#define	REST		20		// slower than this, it stops where it lands

static float	pixel;		// scaled width of one of Quake's 320 pixels, in world units a unit away
static qboolean	cullwas;

void R_PartInit (void)
{
	Cvar_RegisterVariable (&r_particles);
	Cvar_RegisterVariable (&r_particlescale);
}

qboolean R_PartEnhanced (void)
{
	return ENHANCED (r_particles) != 0;
}

particle_t *R_PartNew (void)
{
	particle_t	*p;

	if (!free_particles)
		return NULL;
	p = free_particles;
	free_particles = p->next;
	p->next = active_particles;
	active_particles = p;
	VectorCopy (vec3_origin, p->vel);
	p->ramp = 0;
	R_PartFreed (p);
	return p;
}

void R_PartFreed (particle_t *p)
{
	p->ramp = 0;		// not every effect sets it, and how far one's dissolved is read from it
	p->life = 0;
	p->style = ps_quake;
	p->shade = 0;
}

static qboolean IsLiquid (int c)
{
	return c == CONTENTS_WATER || c == CONTENTS_SLIME || c == CONTENTS_LAVA;
}

static int Contents (vec3_t p)
{
	return SV_HullPointContents (cl.worldmodel->hulls, 0, p);
}

// the world's face crossed from a to b is the sky's: what's behind it may
// be sky or solid, as the map was built
static qboolean SkyFace (vec3_t a, vec3_t b)
{
	msurface_t	*s = R_FaceOnLine (a, b);

	return (s && (s->flags & SURF_DRAWSKY)) || CL_WallKind (a, b) == WALL_SKY;
}

/*
===============
R_PartRow

The colormap row what's at org is lit by, as a model there is
(R_AirLight): Quake's row 32 is a colour as it is in full light, and each
row past it darker, to black at 63.  None is lit brighter than its own
colour, as Quake's own particles all show it.
===============
*/
int R_PartRow (vec3_t org)
{
	float	l = cl.worldmodel ? R_AirLight (org) : 1;
	int		row = (int)(63.75f - 32 * l + 0.5f);

	return row < 32 ? 32 : row > 63 ? 63 : row;
}

void R_PartLight (particle_t *p, int row)
{
	p->shade = row + 1;
}

// Use the palette as the material colour. The light at the blast gives
// the ambient level, and each particle samples lamps and moving flashes
// where it is now. The liquid pass handles absorption along the view ray.
void R_WaterParticleColor (particle_t *p, byte *rgb)
{
	const byte *base = (const byte *)&d_8to24table[(int)p->color & 255];
	const float *light;
	float ambient = 0.23f + 0.42f * (64 - p->shade) / 32.0f;
	float depth = p->waterline - p->org[2];
	float near = 0;
	int i;

	// Airborne spray catches the moving light just inside the surface.
	if (p->type == pt_waterspray)
	{
		vec3_t surface = {p->org[0], p->org[1], p->waterline};
		light = R_WaterLightAt (surface);
	}
	else
		light = R_WaterLightAt (p->org);
	if (p->type == pt_waterbubble && depth >= 0 && depth < 96)
	{
		vec3_t above;
		VectorCopy (p->org, above);
		above[2] = p->waterline + 1;
		if (Mod_PointInLeaf (above, cl.worldmodel)->contents == CONTENTS_EMPTY)
			near = 1 - depth / 96;
	}
	for (i=0 ; i<3 ; i++)
	{
		float energy = light ? fmaxf (0, light[i]) : 0;
		float lit = ambient + (1 - ambient) * energy / (2 + energy);
		// Let the bubbles catch more light as the water above thins.
		lit += (1 - lit) * near * near * 0.55f;
		rgb[i] = (byte)(base[i] * lit + 0.5f);
	}
}

/*
===============
Shown

How much of a particle is still shown, 1 to 0 as it dissolves, and how
far through its life it is (t): by its time, or by its ramp for what
burns down one
===============
*/
static float Shown (particle_t *p, float *t)
{
	float	from = styles[p->style].fadefrom, f;

	switch (p->type)
	{
	case pt_explode:
	case pt_explode2:
		f = p->ramp / 8;
		break;
	case pt_fire:
		f = p->ramp / 6;
		break;
	default:
		if (!p->life)
			p->life = p->die - cl.time > 0.001f ? p->die - cl.time : 0.001f;
		f = p->life < 0.02f ? 0 : 1 - (p->die - cl.time) / p->life;
		break;
	}
	f = f < 0 ? 0 : f > 1 ? 1 : f;
	*t = f;
	return f <= from ? 1 : (1 - f) / (1 - from);
}

// R_BeamLights reserves keys above the entity range. Reuse its pulse
// and Quad tint on shaded particles without creating any new lights.
static dlight_t *boltlights[MAX_DLIGHTS];
static int numbolts;

static void BoltTint (vec3_t pos, byte *rgb, byte *out)
{
	int i;
	vec3_t d;
	float radius, weight, best = 0;
	dlight_t *nearest = NULL;
	trace_t trace;

	for (i=0 ; i<numbolts ; i++)
	{
		dlight_t *l = boltlights[i];
		VectorSubtract (pos, l->origin, d);
		radius = fminf (96, l->radius * 0.4f);
		weight = 1 - DotProduct (d, d) / (radius * radius);
		if (weight > best)
		{
			nearest = l;
			best = weight;
		}
	}
	if (!nearest || !R_TraceSolid (pos, nearest->origin, &trace) || trace.fraction < 1 || trace.inwater)
		return;
	for (i=0 ; i<3 ; i++)
		out[i] = fminf (255, rgb[i] + fminf (1, nearest->color[i]) * 60 * best * best);
}

/*
===============
R_PartBegin

Before they're drawn: false to draw them as GLQuake did
===============
*/
qboolean R_PartBegin (void)
{
	float	scale;
	int i;

	if (!R_PartEnhanced () || !GLSL_UseParticles ())
		return false;
	numbolts = 0;
	if (ENHANCED (r_beamlight) > 0 && (E_Active () || R_ForeignLit ()))
		for (i=0 ; i<MAX_DLIGHTS ; i++)
		{
			dlight_t *l = &cl_dlights[i];
			if (l->key > MAX_EDICTS && l->die >= cl.time && l->radius > 0)
				boltlights[numbolts++] = l;
		}
	scale = fminf (2.0f, fmaxf (0.25f, r_particlescale.value));
	pixel = (2 * tan (r_refdef.fov_x * M_PI / 360) / 320) * scale;
	glDisable (GL_BLEND);
	cullwas = glIsEnabled (GL_CULL_FACE);
	glDisable (GL_CULL_FACE);
	glBegin (GL_QUADS);
	return true;
}

/*
===============
R_PartDraw

One particle, a square facing the eye: as many of the 320 pixels across
as software Quake gave it, by how far off it is along the view, in its
palette colour (lit by the colormap row it was given, darkening as it
goes, or an ember's cooling); how much of it is shown is its alpha, which the shader dissolves
it by, its texture coordinates its own pixels and where in the pattern
it starts
===============
*/
void R_PartDraw (particle_t *p)
{
	vec3_t	d, r, u;
	float	z, px, half, shown, t, seed;
	int		c, row;
	byte	*rgb, water[3];

	shown = Shown (p, &t);		// first, so its life is from when it was made, seen or not
	VectorSubtract (p->org, r_origin, d);
	z = DotProduct (d, vpn);
	if (z < 4 || shown <= 0)
		return;
	px = 256 / z;
	px = px < 1 ? 1 : px > 4 ? 4 : px;
	half = 0.5f * px * pixel * z;
	c = (int)p->color & 255;
	if (p->type == pt_waterbubble || p->type == pt_watergrit || p->type == pt_waterspray)
	{
		R_WaterParticleColor (p, water);
		rgb = water;
	}
	else
	{
		if (p->style == ps_ember)
		{	// cooling as it flies
			row = (int)(t * EMBER_RAMP);
			c = embers[row < EMBER_RAMP ? row : EMBER_RAMP - 1];
		}
		else if (p->shade)
		{
			row = p->shade - 1 + (int)(styles[p->style].darken * t + 0.5f);
			c = host_colormap[(row > 63 ? 63 : row) * 256 + c];
		}
		rgb = (byte *)&d_8to24table[c];
		if (numbolts && p->shade && c < 224)
		{
			memcpy (water, rgb, 3);
			BoltTint (p->org, rgb, water);
			rgb = water;
		}
	}
	if (R_FogVolumeTint (p->org, rgb, water))
		rgb = water;
	glColor4ub (rgb[0], rgb[1], rgb[2], shown >= 1 ? 255 : (byte)(shown * 255));
	seed = (p - particles) * 0.6180339887f;
	seed -= floor (seed);
	VectorScale (vright, half, r);
	VectorScale (vup, half, u);
	glTexCoord3f (0, 0, seed);
	glVertex3f (p->org[0] - r[0] - u[0], p->org[1] - r[1] - u[1], p->org[2] - r[2] - u[2]);
	glTexCoord3f (px, 0, seed);
	glVertex3f (p->org[0] + r[0] - u[0], p->org[1] + r[1] - u[1], p->org[2] + r[2] - u[2]);
	glTexCoord3f (px, px, seed);
	glVertex3f (p->org[0] + r[0] + u[0], p->org[1] + r[1] + u[1], p->org[2] + r[2] + u[2]);
	glTexCoord3f (0, px, seed);
	glVertex3f (p->org[0] - r[0] + u[0], p->org[1] - r[1] + u[1], p->org[2] - r[2] + u[2]);
}

void R_PartEnd (void)
{
	glEnd ();
	GLSL_Disable ();
	if (cullwas)
		glEnable (GL_CULL_FACE);
	glColor4f (1, 1, 1, 1);
}

/*
===============
Hit

A particle moved from from into where it now is: what a wall, the floor
or a liquid does to it.  The sky takes anything, by its face or what's
behind it
===============
*/
static void Hit (particle_t *p, vec3_t from, int how)
{
	trace_t	trace;
	float	d;
	int		c;

	if (p->die < cl.time)
		return;
	c = Contents (p->org);
	if (c == CONTENTS_SKY || (c == CONTENTS_SOLID && SkyFace (from, p->org)))
	{
		p->die = -1;
		return;
	}
	if (c != CONTENTS_SOLID)
	{	// into a liquid from out of it: gone in it
		if (how != HIT_STOP && IsLiquid (c) && !IsLiquid (Contents (from)))
			p->die = -1;
		return;
	}
	switch (how)
	{
	case HIT_STOP:
		VectorCopy (from, p->org);
		VectorCopy (vec3_origin, p->vel);
		break;
	case HIT_BOUNCE:
		if (!R_TraceSolid (from, p->org, &trace) || trace.fraction >= 1 || trace.startsolid)
		{
			VectorCopy (from, p->org);
			VectorCopy (vec3_origin, p->vel);
			break;
		}
		VectorMA (trace.endpos, 0.25f, trace.plane.normal, p->org);
		d = DotProduct (p->vel, trace.plane.normal);
		VectorMA (p->vel, -d, trace.plane.normal, p->vel);
		VectorScale (p->vel, SCUFF, p->vel);
		VectorMA (p->vel, -d * BOUNCE, trace.plane.normal, p->vel);
		if (DotProduct (p->vel, p->vel) < REST * REST)
			VectorCopy (vec3_origin, p->vel);
		break;
	default:
		p->die = -1;
		break;
	}
}

/*
===============
R_PartMove

A particle just moved from from by its speed: with a style of its own,
the rest of its motion, gravity and the air; Quake's own, only what a wall
does to it (its motion is Quake's)
===============
*/
void R_PartMove (particle_t *p, vec3_t from, float frametime)
{
	const pstyleinfo_t	*s = &styles[p->style];
	float				k;

	if (!cl.worldmodel)
		return;
	if (p->style == ps_quake)
	{
		if (p->type != pt_static && p->type != pt_blooddrop && p->type != pt_bloodtrace)
			Hit (p, from, HIT_STOP);
		return;
	}
	k = 1 - s->drag * frametime;
	VectorScale (p->vel, k > 0 ? k : 0, p->vel);
	p->vel[2] -= sv_gravity.value * s->weight * frametime;
	if (p->type == pt_blooddrop || p->type == pt_bloodtrace)
	{	// lands, marking where (gl_marks.c)
		if (R_BloodLands (from, p->org))
			p->die = -1;
		return;
	}
	Hit (p, from, s->hit);
}

/*
===============
WallNormal

Which way the wall a shot struck faces, from where its puff is: QuakeC
sends it four units back along the shot.  The nearest wall a short way off
any of the six ways, and whether it's the sky's; false if none
===============
*/
static qboolean WallNormal (vec3_t org, vec3_t n, qboolean *sky)
{
	static float	dirs[6][3] = {{1,0,0}, {-1,0,0}, {0,1,0}, {0,-1,0}, {0,0,1}, {0,0,-1}};
	trace_t		trace;
	vec3_t		end;
	float		best = 2;
	int			i;

	for (i=0 ; i<6 ; i++)
	{
		VectorMA (org, 12, dirs[i], end);
		if (!R_TraceSolid (org, end, &trace) || trace.startsolid || trace.fraction >= best)
			continue;
		best = trace.fraction;
		VectorCopy (trace.plane.normal, n);
		*sky = SkyFace (org, end);
	}
	return best < 1;
}

/*
===============
R_PartPuff

A shot's puff off a wall (Quake's dark greys, QuakeC's TE_GUNSHOT and
TE_SPIKE), no brighter and hardly longer than Quake's own: a tenth of its
count chips knocked off the wall, thrown out of it and up, which fall and
bounce; and six tenths of it dust blown out of the wall, which hangs a
fifth to half a second, darkening as it thins out.  Both of Quake's
darkest greys and lit by the light there.  One off the sky is nothing.
False to make it Quake's way (not a wall's, or in a liquid)
===============
*/
qboolean R_PartPuff (vec3_t org, int color, int count)
{
	particle_t	*p;
	vec3_t		n;
	int			i, k, chips, dust, row;
	qboolean	sky = false;

	if (!R_PartEnhanced () || !R_UpWeapons () || !cl.worldmodel || (color & ~7) != 0 || count >= 1024)
		return false;
	k = Contents (org);
	if (k == CONTENTS_SKY)
		return true;
	if (k != CONTENTS_EMPTY)
		return false;
	if (!WallNormal (org, n, &sky))
		n[0] = n[1] = 0, n[2] = 1;
	else if (sky)
		return true;	// the sky: nothing to knock off it
	row = R_PartRow (org);
	chips = count / 10 > 1 ? count / 10 : 1;
	dust = count * 6 / 10;
	for (i=0 ; i<chips+dust ; i++)
	{
		if (!(p = R_PartNew ()))
			break;
		for (k=0 ; k<3 ; k++)
			p->org[k] = org[k] + (rand () % 7) - 3;
		p->type = pt_slowgrav;
		if (i < chips)
		{
			p->style = ps_chip;
			p->color = 1 + rand () % 6;
			for (k=0 ; k<3 ; k++)
				p->vel[k] = n[k] * (60 + (rand () % 81)) + ((rand () % 121) - 60);
			p->vel[2] += 30;
			p->die = cl.time + 0.5f + (rand () % 4) * 0.1f;
		}
		else
		{
			p->style = ps_dust;
			p->color = (color & ~7) + rand () % 6;
			for (k=0 ; k<3 ; k++)
				p->vel[k] = n[k] * (10 + (rand () % 31)) + ((rand () % 31) - 15);
			p->die = cl.time + 0.2f + (rand () % 4) * 0.1f;
		}
		R_PartLight (p, row);
	}
	return true;
}
