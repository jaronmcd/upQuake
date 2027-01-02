/*
Copyright (C) 1996-1997 Id Software, Inc.
Copyright (C) 2026 the upQuake developers
Modified by the upQuake developers on 2026-12-29, 2026-12-30 and 2027-01-01.
Modified 2026-12-20 for player wakes and entry waves.
Modified 2026-12-16 and 2026-12-17 for wakes, currents, sediment and wet models.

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
// gl_liquidfx.c -- what happens at liquids: splashes and bubbles, and what
// disturbs them
//
// What disturbs a liquid's surface raises or presses down its body there
// (gl_liquidsim.c), which carries it off as waves across the whole of it,
// bending the surface and what's under it. Impacts leave a fading ring
// of foam on the surface. The rest are soft sprites:
// - drops thrown up by a splash, and a puff of spray;
// - bubbles that rise and are gone at the surface: carried down by
//   whatever went in, left behind a rocket or nail under water or a shot
//   that went in, breathed out by a swimmer, and shown for QuakeC's own
//   (a drowning player's, a death's, a map's air_bubbles). Bursts, boils
//   and QuakeC's bubbles fizz where they break;
// - in lava, glowing drops instead; where a shot or a body goes into it, a
//   column of soot off what it burnt, and a shot sets it boiling under the
//   crust, a burst of bubbles that break at the top spitting embers.
// What's across a liquid surface from the eye is drawn with the scene the
// liquid shows (gl_liquid.c), so it's bent and murked with it; what's on
// the eye's side is drawn after, faded into the murk if the eye is in it.
//
// What makes them:
// - anything that crosses a liquid surface between frames (rockets, nails,
//   grenades, gibs, monsters, the player), as hard as it was going: it
//   presses the surface down where it went in; and what falls in (all but
//   what flies, a rocket or a nail) the harder the higher it fell from,
//   by the speed QuakeC takes a landing to hurt at (Fall);
// - a nail or spent shell falling in (gl_litter.c): a ripple, no more,
//   though the deeper the higher it fell from;
// - a splash's own drops falling back in, and a body's drips;
// - a shotgun pellet that crosses one (QuakeC's traceline in a game run
//   here; in one only watched, its path from whoever fired to where it
//   struck), and a lightning beam that throws particles where it
//   crosses one;
// - a player or a monster wading, or swimming at the surface, pushing a
//   wave ahead of it as it goes and stirring it at each stride; and
//   swimming just under it, pushing it less the deeper it is. Bodies,
//   gibs and items also press on the surface while they are in it;
// - a swimmer's breath, and bubbles breaking the surface;
// - an explosion under a liquid, which heaves the surface above it up,
//   breaking white, and lets it fall back as waves through the whole of
//   it, and one in the air that reaches a liquid's surface (over it, or
//   against a wall or floor beside it), which presses it down where it
//   reaches it.
// What's fired or set off with the Quad does all of these with four times
// the energy: a blast heaves twice as high and reaches 1.6 times as far
// and as deep, and a shot splashes as one four times as hard.
// Water and slime lie still otherwise (gl_liquid.c), so these are all that
// move them.
//
// A splash sounds as what made it (snd_splashes): Quake's splash for water
// and slime and its sizzle for lava, pitched and as loud as what went in.
// A pellet plips, a nail plunks and a rocket sploshes, a gib plops and a
// body crashes in, the louder the faster it fell, and a beam meeting any
// liquid hisses; bubbles breaking at the top fizz with lava's
// sizzle, quiet and high.  The server's own splash, the same for a nail
// and a body, comes only when what crossed next strikes something, often
// at the bottom of the pool (SV_CheckWaterTransition): it's left out for
// whatever's seen crossing here.  A player's own are QuakeC's, and stay
// so.

#include "quakedef.h"

cvar_t	r_splashes = {"r_splashes", "1", true};	// 0: no splashes, waves or bubbles

extern cvar_t	sv_gravity;

/*
=============================================================================

WHERE

=============================================================================
*/

// Only explicit map currents carry solid objects. The background drift
// used by particles must not keep resting bodies in motion.
qboolean R_MapCurrent (int contents, vec3_t flow)
{
	static const vec3_t currents[] = {
		{24, 0, 0}, {0, 24, 0}, {-24, 0, 0}, {0, -24, 0}, {0, 0, 24}, {0, 0, -24}
	};

	if (contents > CONTENTS_CURRENT_0 || contents < CONTENTS_CURRENT_DOWN)
	{
		flow[0] = flow[1] = flow[2] = 0;
		return false;
	}
	VectorCopy (currents[CONTENTS_CURRENT_0 - contents], flow);
	return true;
}

void R_WaterCurrent (int contents, vec3_t flow)
{
	static int frame = -1;
	static vec3_t drift;

	if (R_MapCurrent (contents, flow))
		return;
	if (frame != r_framecount)
	{
		frame = r_framecount;
		drift[0] = 3 * cos (cl.time * 0.23);
		drift[1] = 3 * sin (cl.time * 0.17);
	}
	VectorCopy (drift, flow);
}

static int Contents (vec3_t p)
{
	return R_LiquidMedium (World_PointContents (cl.worldmodel, p));
}

static qboolean IsLiquid (int contents)
{
	return contents <= CONTENTS_WATER && contents >= CONTENTS_LAVA;
}

/*
=============================================================================

SPRITES

=============================================================================
*/

typedef enum {FX_DROP, FX_SPRAY, FX_BUBBLE, FX_EMBER, FX_BLOOD, FX_RISINGEMBER, FX_STEAM, FX_DRIP, FX_SOOT, FX_SEDIMENT, FX_SHEET, FX_WATERFLASH} fxtype_t;

typedef struct fx_s
{
	vec3_t		org, vel;
	float		size, grow;		// radius, and its growth a second
	float		color[4];		// by its light; alpha
	float		fade;			// alpha lost a second
	float		die;			// cl.time
	float		seed;
	int			type;
	qboolean	washes;
	qboolean	inliquid;		// this frame
	int			fizz;			// breaking out at the top it fizzes, throwing fizz - 1 drops
	unsigned	burst;			// the bubbles released together
	qboolean	hushed;			// and isn't heard doing it
	vec3_t		impulse;	// blast velocity or sheet base
	int			medium;		// last leaf, including directional currents
	float		relight;		// a bubble's next light and blood sample
	float		ramp;			// soot ramp, bubble split time, sheet speed or flash lifetime
	struct fx_s	*next;
} fx_t;

#define	MAX_FX	2048
static fx_t		fxs[MAX_FX], *freefx, *activefx;
static GLuint	softtex, bubbletex;
static unsigned	bubbleburst;

static float Random (void)
{
	return (rand () & 0x7fff) / (float)0x7fff;
}

static float Crandom (void)
{
	return Random () * 2 - 1;
}

// Ambient motion must not change the random sequence used by the game.
static unsigned waterseed;
static float WaterRandom (void)
{
	waterseed = waterseed * 1664525u + 1013904223u;
	return (waterseed >> 8) * (1.0f / 16777216);
}

static fx_t *NewFx (int type, vec3_t org, float life)
{
	fx_t	*f;

	if (!freefx)
		return NULL;
	f = freefx;
	freefx = f->next;
	f->next = activefx;
	activefx = f;

	memset (f, 0, (byte *)&f->next - (byte *)f);
	f->type = type;
	VectorCopy (org, f->org);
	f->die = cl.time + life;
	f->seed = (type == FX_SHEET || type == FX_DRIP || type == FX_WATERFLASH ? WaterRandom () : Random ()) * 100;
	f->color[3] = 1;
	return f;
}

/*
===============
LightAt

How lit what's in a liquid is at a point (a bubble, blood, a burst): by
Quake's light on the ground under it, from half in the dark to full.  It's
seen against the liquid's murk, which is never drawn darker than that
(gl_liquid.c's kinds).
===============
*/
static float LightAt (vec3_t p)
{
	float	l;

	l = R_LightPoint (p) / 128.0;
	if (l > 1)
		l = 1;
	return 0.5 + 0.5 * l;
}

#define	LIGHT_LEAST	0.06	// in the dark: a player's least (R_AliasLighting's 8 of 128)

/*
===============
R_AirLight

How lit what's out of a liquid is at a point (water thrown up, drips
off a body), as a model there is: by Quake's light on the ground under it, from
the least in the dark to full; with enhanced lighting, as the model
shader's Enhance takes something white there (what r_baked keeps of
Quake's light and the enhanced light, linear, through r_contrast's curve
and the shoulder over 0.7, back to display values).  It's seen against the
walls round it, so in the dark it's as dark as they are.
===============
*/
float R_AirLight (vec3_t p)
{
	extern msurface_t	*lightsurf;
	extern int			lightds, lightdt;
	vec3_t	enh;
	float	l, c, own, light, holds;

	l = R_LightPoint (p) / 128.0f;
	if (l > 1)
		l = 1;
	if (E_Active ())
	{
		E_LightPoint (lightsurf, lightds, lightdt, enh);
		own = powf (l, 2.2f);
		light = 1.2f * (enh[0] + enh[1] + enh[2]) / 3;
		holds = E_Baked () * E_Baked ();
		holds = (holds * fminf (own / fmaxf (light, 1e-4f), 1) + 0.02f) / (holds + 0.02f);	// as the shader's LIGHT_HELD
		c = own * (1 - holds * (1 - E_Baked ())) + light * holds;
		c = 0.25f * powf (c / 0.25f, E_Contrast ());
		if (c > 0.7f)
			c = 0.7f + 0.3f * (c - 0.7f) / (c - 0.7f + 0.3f);
		l = powf (c, 1 / 2.2f);
	}
	return fmaxf (l, LIGHT_LEAST);
}

// the colour of drops and spray of each liquid, in full light
static void LiquidColor (int contents, float *c)
{
	if (contents == CONTENTS_LAVA)
		c[0] = 1.0, c[1] = 0.45, c[2] = 0.1;
	else if (contents == CONTENTS_SLIME)
		c[0] = 0.45, c[1] = 0.7, c[2] = 0.15;
	else
		c[0] = 0.72, c[1] = 0.78, c[2] = 0.82;
}

// where a line from a to b crosses from one side of a liquid surface to
// the other (a and b are on different sides)
static void Crossing (vec3_t a, vec3_t b, vec3_t out)
{
	vec3_t		lo, hi, mid;
	qboolean	loliquid;
	int			i;

	VectorCopy (a, lo);
	VectorCopy (b, hi);
	loliquid = IsLiquid (Contents (a));
	for (i=0 ; i<10 ; i++)
	{
		VectorAdd (lo, hi, mid);
		VectorScale (mid, 0.5, mid);
		if (IsLiquid (Contents (mid)) == loliquid)
		{
			VectorCopy (mid, lo);
		}
		else
		{
			VectorCopy (mid, hi);
		}
	}
	VectorAdd (lo, hi, out);
	VectorScale (out, 0.5, out);
}

// the surface of the liquid a point is in, within reach straight up (way
// 1) or down (way -1, where it hangs over air); false if none
static qboolean SurfaceToward (vec3_t p, float reach, float way, vec3_t out)
{
	vec3_t	q;
	float	z;

	VectorCopy (p, q);
	for (z=8 ; z<=reach ; z+=8)
	{
		q[2] = p[2] + z * way;
		if (!IsLiquid (Contents (q)))
		{
			if (Contents (q) == CONTENTS_SOLID)
				return false;
			Crossing (p, q, out);
			return true;
		}
	}
	return false;
}

// the surface above a point in a liquid, within reach; false if none
static qboolean SurfaceAbove (vec3_t p, float reach, vec3_t out)
{
	return SurfaceToward (p, reach, 1, out);
}

// which way from a liquid's surface at p the air is: up (1), or down (-1)
// under liquid hanging over air
static float OpenWay (vec3_t p)
{
	vec3_t	q;

	VectorCopy (p, q);
	q[2] -= 3;
	if (Contents (q) != CONTENTS_EMPTY)
		return 1;
	q[2] += 6;
	return IsLiquid (Contents (q)) ? -1 : 1;
}

// the height at which the liquid p is in ends going straight up, whether
// at its surface or at a ceiling over it
float R_LiquidTop (vec3_t p)
{
	vec3_t	up, top;
	float	z;

	VectorCopy (p, up);
	for (z=16 ; z<4096 ; z+=16)
	{
		up[2] = p[2] + z;
		if (!IsLiquid (Contents (up)))
		{
			Crossing (p, up, top);
			return top[2];
		}
	}
	return up[2];
}

// Foam samples the lamp and flash field twelve units below the
// waterline. Use the same colour and response for the spray it sheds.
static void WaterTint (const vec3_t p, float *color)
{
	const float *rgb = R_WaterLightAt (p);
	int i;

	if (rgb)
		for (i=0 ; i<3 ; i++)
			color[i] += 0.24f * rgb[i] / (1 + rgb[i]);
}

static void BubbleShade (fx_t *f, int contents, float light)
{
	vec3_t	color, blood;
	float	thick;
	int		i;

	LiquidColor (contents, color);
	thick = R_WaterBloodDensity (f->org);
	if (thick > 0)
		R_WaterBloodColor (light, blood);
	for (i=0 ; i<3 ; i++)
	{
		f->color[i] = (0.18f + 0.76f * color[i]) * light;
		if (thick > 0)
			f->color[i] += (blood[i] - f->color[i]) * thick;
	}
	if (contents == CONTENTS_WATER)
		WaterTint (f->org, f->color);
	f->relight = cl.time + 0.12;
}

static fx_t *Bubble (vec3_t org, float size, float light)
{
	fx_t	*f;
	int		contents = Contents (org);

	if (!IsLiquid (contents))
		return NULL;
	f = NewFx (FX_BUBBLE, org, 3 + Random () * 2);
	if (!f)
		return NULL;
	f->medium = contents;
	f->size = size * (0.6 + Random () * 0.8);
	if (contents == CONTENTS_WATER && f->size > 1.4f)
		f->ramp = cl.time + 0.18f + 0.42f * WaterRandom ();
	f->vel[2] = 24 + Random () * 24;
	BubbleShade (f, contents, contents == CONTENTS_LAVA ? 1 : light);
	f->color[3] = 0.75;
	f->inliquid = true;
	return f;
}

// Light scattered by the short-lived exhaust and impact plume. Keep
// it in the existing additive pass and let the water absorb it.
static void WaterFlash (vec3_t org, float radius, float life, float strength)
{
	fx_t *f = NewFx (FX_WATERFLASH, org, life);

	if (!f)
		return;
	f->inliquid = true;
	f->size = radius;
	f->ramp = life;
	f->color[0] = 0.46f;
	f->color[1] = 0.82f;
	f->color[2] = 1;
	f->color[3] = strength;
}

// Trade the rocket fire particles in water for bubbles. The exhaust
// spreads sideways and slows in the same current as blast debris.
qboolean R_WaterRocketTrail (vec3_t start, vec3_t end)
{
	vec3_t a, b, axis, p, kick;
	qboolean wetstart, wetend;
	float length, light, across;
	int i, j, count;
	fx_t *f;

	if (!R_UpWeapons () || !cl.worldmodel || !ENHANCED (r_liquids) || !ENHANCED (r_splashes))
		return false;
	wetstart = Contents (start) == CONTENTS_WATER;
	wetend = Contents (end) == CONTENTS_WATER;
	if (!wetstart && !wetend)
		return false;
	VectorCopy (start, a);
	VectorCopy (end, b);
	if (wetstart != wetend)
	{
		Crossing (start, end, p);
		if (wetstart)
		{
			VectorCopy (p, start);
			VectorCopy (p, b);
		}
		else
		{
			VectorCopy (p, end);
			VectorCopy (p, a);
		}
	}

	VectorSubtract (b, a, axis);
	length = VectorNormalize (axis);
	if (length <= 0 || length > 400)
		return wetstart && wetend;
	// Space light along the wet segment, so a fast rocket still has a
	// continuous tail. Scale by distance to keep its brightness stable.
	count = (int)ceilf (length / 10);
	if (count > 6)
		count = 6;
	for (i=0 ; i<count ; i++)
	{
		VectorMA (b, -(i + 0.5f) * length / count, axis, p);
		if (Contents (p) == CONTENTS_WATER)
			WaterFlash (p, 8, 0.11f, 0.045f * fminf (10, length / count));
	}
	count = (int)(length / 6 + WaterRandom ());
	if (count > 12)
		count = 12;
	if (!count)
		return wetstart && wetend;
	VectorMA (a, length * 0.5f, axis, p);
	light = LightAt (p);
	for (i=0 ; i<count ; i++)
	{
		VectorMA (a, length * (i + WaterRandom ()) / count, axis, p);
		if (Contents (p) != CONTENTS_WATER)
			continue;
		f = Bubble (p, 0.55f + WaterRandom () * 0.7f, light);
		if (!f)
			break;
		for (j=0 ; j<3 ; j++)
			kick[j] = 64 * WaterRandom () - 32;
		across = DotProduct (kick, axis);
		VectorMA (kick, -across - 22, axis, f->impulse);
		f->die = cl.time + 0.8f + WaterRandom () * 0.6f;
		f->fade = 0.54f;
	}
	return wetstart && wetend;
}

// Foam expands over the liquid mesh and fades while the waves travel on.
#define FOAM_RINGS 64

typedef struct
{
	vec3_t	org;
	double	start;
	float	size, strength, life, ripple;
	float	along[2];		// wake heading scaled by beam, zero for an impact
	int		contents;
} foamring_t;

// Player contacts are rebuilt each frame, never left behind as a trail.
static foamring_t foamrings[FOAM_RINGS + MAX_SCOREBOARD];
static int playercontacts;
static unsigned nextfoam;

static void LiquidFoam (vec3_t org, int contents, float size, float strength)
{
	foamring_t	*r;
	vec3_t		d;
	int			i;

	if (!ENHANCED (r_liquids) || !ENHANCED (r_shorefoam) || !IsLiquid (contents))
		return;
	// A shotgun blast can put several pellets through the same patch.
	for (i=0, r=foamrings ; i<FOAM_RINGS ; i++, r++)
	{
		if (r->ripple || r->along[0] || r->along[1] || !r->life || r->contents != contents || cl.time < r->start || cl.time - r->start > 0.055)
			continue;
		VectorSubtract (org, r->org, d);
		if (fabsf (d[2]) < 1 && DotProduct (d, d) < r->size * r->size * 0.25f)
		{
			r->strength = fminf (1, r->strength + 0.2f * strength);
			r->size = fmaxf (r->size, size);
			return;
		}
	}
	r = &foamrings[nextfoam++ % FOAM_RINGS];
	VectorCopy (org, r->org);
	r->start = cl.time;
	r->size = size;
	r->ripple = 0;
	r->along[0] = r->along[1] = 0;
	r->strength = fminf (1, strength);
	r->life = 0.35f + fminf (size / 65, 0.65f);
	r->contents = contents;
}

// A drop is smaller than a simulation cell. Carry its signed slope
// with the foam ring without waking a whole pool for a single drop.
static void ContactRipple (vec3_t p, float amount)
{
	foamring_t *r;

	if (!ENHANCED (r_liquids) || !ENHANCED (r_splashes))
		return;
	r = &foamrings[nextfoam++ % FOAM_RINGS];
	VectorCopy (p, r->org);
	r->start = cl.time;
	r->life = 0.55f;
	r->size = 4;
	r->along[0] = r->along[1] = 0;
	r->strength = 0.10f * amount;
	r->ripple = 0.065f * amount;
	r->contents = CONTENTS_WATER;
}

// Each stride leaves a widening patch at its world position. The
// simulation supplies the bow wave and the trough below the bubbles.
static void SwimWake (vec3_t surface, vec3_t vel, float speed, float depth, float scale)
{
	foamring_t *r;

	if (speed < 70 || depth >= 16 || !ENHANCED (r_shorefoam))
		return;
	r = &foamrings[nextfoam++ % FOAM_RINGS];
	VectorCopy (surface, r->org);
	r->along[0] = scale * vel[0] / speed;
	r->along[1] = scale * vel[1] / speed;
	r->start = cl.time;
	r->life = 1.45f;
	r->ripple = 0;
	r->size = fminf (32, speed * 0.17f);
	r->strength = 0.32f * fminf (1, speed / 200) * (1 - fmaxf (0, depth) / 16);
	r->contents = CONTENTS_WATER;
}

int R_LiquidFoamRings (vec3_t eye, float pos[LIQUID_DRAW_RINGS][4], float shape[LIQUID_DRAW_RINGS][4])
{
	foamring_t	*r;
	float		age, dist, detail, nearest[LIQUID_DRAW_RINGS];
	vec3_t		d;
	int			i, j, slot, count = 0;

	if (!ENHANCED (r_splashes))
		return 0;
	for (i=0, r=foamrings ; i<FOAM_RINGS + playercontacts ; i++, r++)
	{
		if (i < FOAM_RINGS && ((!r->ripple && !ENHANCED (r_shorefoam)) || !r->life || cl.time < r->start || cl.time >= r->start + r->life))
			continue;
		age = i < FOAM_RINGS ? (cl.time - r->start) / r->life : 0;
		VectorSubtract (eye, r->org, d);
		dist = DotProduct (d, d);
		// Fade narrow contact rings before they shimmer at a distance.
		// Keep the eight drawing slots for visible disturbances.
		detail = 1;
		if (r->ripple)
		{
			if (dist >= 320 * 320 || DotProduct (d, vpn) > 16)
				continue;
			detail = fminf (1, (320 * 320 - dist) / (320 * 320 - 192 * 192));
		}
		// Let fresh impacts displace old patches even a little farther away.
		if (r->along[0] || r->along[1])
			dist += 16384 * (1 + age);
		if (count < LIQUID_DRAW_RINGS)
			slot = count++;
		else
		{
			for (slot=0, j=1 ; j<count ; j++)
				if (nearest[j] > nearest[slot])
					slot = j;
			if (nearest[slot] <= dist)
				continue;
		}
		nearest[slot] = dist;
		VectorCopy (r->org, pos[slot]);
		if (r->along[0] || r->along[1])
		{
			// Negative radius encodes half-length. The fourth component
			// of shape carries opacity here and slope for a contact ripple.
			pos[slot][3] = -r->size;
			shape[slot][0] = r->along[0];
			shape[slot][1] = r->along[1];
			shape[slot][2] = r->contents;
			shape[slot][3] = r->strength * (1 - age) * (1 - age);
			continue;
		}
		if (i >= FOAM_RINGS)
		{
			// A fixed, narrow band on the liquid mesh, with no slope impulse.
			pos[slot][3] = r->size;
			shape[slot][0] = 2.5f;
			shape[slot][1] = r->strength;
			shape[slot][2] = CONTENTS_WATER;
			shape[slot][3] = 0;
			continue;
		}
		pos[slot][3] = r->size * (0.3f + 2.7f * age);
		shape[slot][0] = 1 + r->size * (0.07f + 0.05f * age);
		shape[slot][1] = detail * r->strength * (1 - age) * (1 - age);
		shape[slot][2] = r->contents;
		shape[slot][3] = detail * r->ripple * (1 - age) * (1 - age);
	}
	return count;
}

/*
===============
Fall

How much bigger a splash is for what fell into a liquid, coming down
into units a second, by the height that speed is a fall from (it goes as
the speed squared, whatever the gravity).  QuakeC's own landing rules
(PlayerPostThink) take a player coming down faster than 300 units a
second as a hard landing, a fall of 56 units at Quake's gravity, and
faster than 650 as one that hurts, from 264.  Up to a hard landing it's
as its speed alone says (1); past it, it grows with the height: twice as
big for a fall that would hurt, and as much again for each further fall
as high as from a hard landing to one that hurts, to FALL_MOST times, a
fall of about 890 units.  Lava and slime take it as water does, as
thickly as they splash at all (BreaksUp)
===============
*/
#define	FALL_HARD	300		// units a second down: QuakeC's hard landing
#define	FALL_HURTS	650		// and a landing that hurts
#define	FALL_MOST	5		// times as big a splash at most

static float Fall (float into)
{
	float	more;

	if (into <= FALL_HARD)
		return 1;
	more = (into*into - FALL_HARD*FALL_HARD) / (float)(FALL_HURTS*FALL_HURTS - FALL_HARD*FALL_HARD);
	return fminf (1 + more, FALL_MOST);
}

// as Fall, for a splash made by something across units wide: a body
// takes all its growth, and a gib, a grenade or a fireball as much less
// as it's smaller, as a splash's own strength stops growing with speed
// alone well before a fall that hurts, and would leave it as big as a
// body's
#define	FALL_BODY	40		// units across: a body's (past radius 20, IsBody)

static float FallOf (float into, float across)
{
	return 1 + (Fall (into) - 1) * fminf (fmaxf (across / FALL_BODY, 0), 1);
}

/*
===============
Splash

Something broke a liquid surface at org, about as hard as strength (a
pellet about 0.2, a rocket about 1, a player jumping in more): going into
it (down, or up into liquid hanging over air), going out of it, or
striking it (a blast, a stride).  Under liquid hanging over air it's
turned over: what's thrown off it falls away.  fall, from a fall (Fall,
1 for none), presses it as much deeper, and makes it as much wider for
its square root: as many more drops thrown that much further, which
reach as much higher again, as much more spray, and air carried as
much deeper
===============
*/
typedef enum {SPLASH_STRUCK, SPLASH_IN, SPLASH_BODY, SPLASH_OUT, SPLASH_SURFACE} splash_t;

// how much a liquid breaks up, struck by a thing size units across going
// speed units a second: by how far it goes its own way against its
// thickness (its Reynolds number), from a quarter to all of it
static float BreaksUp (int contents, float size, float speed)
{
	liquidhold_t	h;
	float			thin;

	thin = 1;
	if (LiquidHold (contents, size, 1000, speed, 0, &h))
		thin = (log10f (fmaxf (h.reynolds, 1)) - 1) / 4.5f;
	if (thin > 1)
		thin = 1;
	if (thin < 0.25f)
		thin = 0.25f;
	return thin;
}

static void SplashAlong (vec3_t org, int contents, float strength, float fall, splash_t how, vec3_t dir, float displacement)
{
	fx_t			*f;
	vec3_t			p, c;
	float			light, air, thin, way, grow, rise;
	int				i, n;

	if (!ENHANCED (r_splashes))
		return;
	if (strength > 2)
		strength = 2;
	grow = sqrtf (fall);
	way = OpenWay (org);

	// how much the liquid breaks up, struck this hard by a thing a foot
	// across: all of it for water, about half for slime, and a quarter for
	// lava, which only gives a few gobs
	thin = BreaksUp (contents, 12, 150 + 450 * strength);

	// A rising swimmer draws a crest up. Other impacts press down, deeper
	// and wider, and the thicker the liquid the slower; what falls out of
	// liquid hanging over air draws its underside down after it, as what
	// falls in at its top presses that down, so the two go together
	R_LiquidDisturb (org, -(0.4 + 1.2 * strength) * fall * displacement * (how == SPLASH_SURFACE || (way < 0 && how == SPLASH_OUT) ? -1 : 1),
		(4 + 6 * strength) * grow * displacement, 0.06 + 0.25 * (1 - thin));
	LiquidFoam (org, contents, (5 + 10 * strength) * grow, 0.3f + 0.55f * strength);
	// what's carried in, and what's thrown out: water's in the air round
	// it, slime's and lava's in their own glow
	light = contents == CONTENTS_LAVA ? 1 : LightAt (org);
	air = contents == CONTENTS_WATER ? R_AirLight (org) : light;
	LiquidColor (contents, c);
	VectorScale (c, air, c);
	if (contents == CONTENTS_WATER)
	{
		VectorCopy (org, p);
		p[2] -= 12 * way;
		WaterTint (p, c);
	}

	// A short crown at the foot of the same spray. Match the launch
	// radius to the displaced patch and let gravity set the lifetime.
	if (how == SPLASH_BODY && contents == CONTENTS_WATER && way > 0
		&& strength >= 0.45f && ENHANCED (r_liquids) && sv_gravity.value > 0)
	{
		rise = fminf (125, (48 + 38 * strength) * grow);
		f = NewFx (FX_SHEET, org, fminf (0.45f, 2 * rise / (0.8f * sv_gravity.value)));
		if (f)
		{
			f->size = fminf (24, (4 + 6 * strength) * grow * displacement);
			f->grow = rise * 0.38f;
			f->ramp = rise;
			f->impulse[2] = org[2];
			f->org[2] += 0.25f;
			VectorCopy (c, f->color);
			f->color[3] = 0.32f;
			f->fade = f->color[3] / fmaxf (0.01f, f->die - cl.time);
		}
	}

	// drops thrown up, falling back
	n = (4 + strength * 18) * thin * grow;
	for (i=0 ; i<n ; i++)
	{
		f = NewFx (contents == CONTENTS_LAVA ? FX_EMBER : FX_DROP, org, 1.5 * grow);
		if (!f)
			break;
		f->washes = contents == CONTENTS_WATER;
		f->org[2] += way;
		f->vel[0] = Crandom () * 40 * (0.4 + strength) * (0.4 + 0.6 * thin) * grow;
		f->vel[1] = Crandom () * 40 * (0.4 + strength) * (0.4 + 0.6 * thin) * grow;
		rise = (60 + Random () * 140) * (0.5 + 0.5 * (strength > 1 ? 1 : strength)) * (0.4 + 0.6 * thin) * grow;
		f->vel[2] = rise * way;
		if (dir && how == SPLASH_BODY)
			VectorMA (f->vel, rise * 0.55f, dir, f->vel);
		else if (dir)
		{
			f->vel[2] *= 0.2f;
			VectorMA (f->vel, rise, dir, f->vel);
		}
		f->size = 0.7 + Random () * 0.8;
		VectorCopy (c, f->color);
		f->color[3] = 0.8;
		f->fade = 0.3;
	}

	// a puff of spray over it: from a fall, more of it, spread wider and
	// thrown faster, each puff no bigger (as one it reads as a smudge)
	n = (2 + strength * 4) * thin * grow;
	for (i=0 ; i<n && contents != CONTENTS_LAVA ; i++)
	{
		f = NewFx (FX_SPRAY, org, 0.6 + Random () * 0.4);
		if (!f)
			break;
		f->org[0] += Crandom () * 6 * strength * grow;
		f->org[1] += Crandom () * 6 * strength * grow;
		f->org[2] += 2 * way;
		f->vel[0] = Crandom () * 20 * grow;
		f->vel[1] = Crandom () * 20 * grow;
		rise = (20 + Random () * 30 * strength) * grow;
		f->vel[2] = rise * way;
		if (dir && how == SPLASH_BODY)
			VectorMA (f->vel, rise * 0.55f, dir, f->vel);
		else if (dir)
		{
			f->vel[2] *= 0.2f;
			VectorMA (f->vel, rise * 1.5f, dir, f->vel);
		}
		f->size = 2 + strength * 3;
		f->grow = 6 + strength * 6;
		VectorCopy (c, f->color);
		f->color[3] = 0.2;
		f->fade = 0.35;
	}

	// what went in carries air in with it
	if ((how == SPLASH_IN || how == SPLASH_BODY) && contents != CONTENTS_LAVA)
	{
		n = (3 + strength * 10) * thin * grow;
		for (i=0 ; i<n ; i++)
		{
			VectorCopy (org, p);
			p[0] += Crandom () * 6 * grow;
			p[1] += Crandom () * 6 * grow;
			p[2] -= (4 + Random () * 20 * (0.5 + strength) * grow) * way;
			if (IsLiquid (Contents (p)))
				Bubble (p, 1.2, light);
		}
	}
}

static void Splash (vec3_t org, int contents, float strength, float fall, splash_t how)
{
	SplashAlong (org, contents, strength, fall, how, NULL, 1);
}

/*
=============================================================================

SOUNDS

=============================================================================
*/

cvar_t	snd_splashes = {"snd_splashes", "1", true};	// 0: the server's one splash, heard late

// what made a splash, for its sound
typedef enum {HEARD_NONE, HEARD_SMALL, HEARD_PELLET, HEARD_BEAM, HEARD_LARGE, HEARD_GIB, HEARD_BODY} heard_t;

#define	PELLET_SOUNDS		2		// of one shot's pellets, those heard
#define	BEAM_SOUND_GAP		0.3		// seconds between a beam's hisses
#define	SLOWEST_BODY_SPLASH	120		// units a second into the surface: a body's quietest
#define	FASTEST_BODY_SPLASH	640		// and its loudest
#define	SMALL_DAMAGE		60		// a missile that does less goes in as a nail does, not a rocket
#define	SLOWEST_GIB_SPLASH	60		// a gib going in slower doesn't smoke in lava

static sfx_t	*splashsfx, *sizzlesfx;
static double	pelletshot;
static int		pelletsheard;
static unsigned	soundseed = 0x53504c53;	// its own, leaving C's rand () to the game

static qboolean Projectile (model_t *m);

static float Within (float lo, float v, float hi)
{
	return v < lo ? lo : v > hi ? hi : v;
}

static qboolean SplashSounds (void)
{
	return ENHANCED (r_splashes) && ENHANCED (snd_splashes) && cl.worldmodel;
}

// a thing crossing a surface, by its model
static heard_t HeardAs (model_t *m)
{
	float	damage = R_MissileDamage (m);

	if (damage)
		return damage < SMALL_DAMAGE ? HEARD_SMALL : HEARD_LARGE;
	if (m->flags & (EF_GIB | EF_ZOMGIB))
		return HEARD_GIB;
	if (strstr (m->name, "missile") || strstr (m->name, "grenade") || strstr (m->name, "lavaball"))
		return HEARD_LARGE;
	if (Projectile (m) || m->radius <= 20)
		return HEARD_SMALL;
	return HEARD_BODY;
}

/*
===============
SplashSound

A splash's sound at org, on the surface, by what made it and the liquid;
speed is how fast it went through the surface, units a second, for a gib
or a body.  It's heard from just off the surface on the air's side, as
the splash is in the air (snd_world.c dulls what's in a liquid).
===============
*/
static void SplashSound (vec3_t org, int contents, heard_t heard, float speed)
{
	qboolean	sizzle;
	float		vol, pitch, fall;
	vec3_t		at;

	if (heard == HEARD_NONE || !SplashSounds ())
		return;
	if (heard == HEARD_PELLET)
	{	// a shot's pellets come in together
		if (realtime - pelletshot > 0.05 || realtime < pelletshot)
		{
			pelletshot = realtime;
			pelletsheard = 0;
		}
		if (pelletsheard++ >= PELLET_SOUNDS)
			return;
	}
	if (!splashsfx)
		splashsfx = S_PrecacheSound ("misc/h2ohit1.wav");
	if (!sizzlesfx)
		sizzlesfx = S_PrecacheSound ("player/inlava.wav");
	if (!splashsfx || !sizzlesfx)
		return;		// no sound

	sizzle = heard == HEARD_BEAM || contents == CONTENTS_LAVA;
	vol = 0.45f;
	pitch = sizzle ? 1.2f : 1.35f;
	switch (heard)
	{
	case HEARD_BEAM:
		vol = 0.35f;
		pitch = 1.5f;
		break;
	case HEARD_PELLET:
		vol = 0.3f;
		pitch = sizzle ? 1.45f : 1.6f;
		break;
	case HEARD_LARGE:
		vol = sizzle ? 0.7f : 0.9f;
		pitch = sizzle ? 0.95f : 0.9f;
		break;
	case HEARD_GIB:
		vol = 0.5f * Within (0.3f, speed / 400, 1);
		pitch = sizzle ? 1.1f : 1.2f;
		break;
	case HEARD_BODY:
		fall = Within (0, (speed - SLOWEST_BODY_SPLASH) / (FASTEST_BODY_SPLASH - SLOWEST_BODY_SPLASH), 1);
		vol = (sizzle ? 0.8f : 1) * (0.4f + 0.6f * fall);
		pitch = sizzle ? 0.85f : 0.75f;
		break;
	default:
		break;
	}
	soundseed = soundseed * 1664525 + 1013904223;
	pitch *= 0.96f + 0.08f * (soundseed >> 8) / (float)(1 << 24);
	VectorCopy (org, at);
	at[2] += 4 * OpenWay (org);
	S_StartSoundPitched (0, 0, sizzle ? sizzlesfx : splashsfx, at, vol, 1, pitch, false);
}

/*
===============
R_LiquidSound

Whether a sound the server sent is one made here instead: its splash
for a thing seen crossing a liquid's surface (on channel 0, where
SV_CheckWaterTransition sends it), which sounds here as it crosses, by
what it is
===============
*/
qboolean R_LiquidSound (int entnum, int channel, sfx_t *sfx)
{
	entity_t	*ent;

	if (channel != 0 || !sfx || !SplashSounds () || strcmp (sfx->name, "misc/h2ohit1.wav"))
		return false;
	if (entnum <= cl.maxclients || entnum >= MAX_EDICTS)
		return false;		// a player's are QuakeC's
	ent = &cl_entities[entnum];
	return ent->model && ent->model->type == mod_alias && ent->msgtime == cl.mtime[0];
}

/*
=============================================================================

LAVA

=============================================================================
*/

// Soot off where something went into lava: specks thrown up off the entry,
// faster than a body lying in it gives its smoke off (R_LiquidEating), as
// something has just struck the pool, wandering as they rise and slowing
// as they cool down Quake's greys to black
#define	SOOT_SPECKS		7		// for a pellet's entry
#define	SOOT_SPREAD		5		// how far across the entry they start: a pellet's
#define	SOOT_WIDE		11		// and a rocket's or a body's, its splash's width
#define	SOOT_MOST		2.5		// a body smokes no harder than this, however it fell
#define	SOOT_SLOWEST	30		// units a second up, and the fastest
#define	SOOT_FASTEST	72
#define	SOOT_WANDER		7		// units a second sideways at most
#define	SOOT_COOLING	3.2		// greys a second
#define	SOOT_SIZE		1.6

static const int	sootramp[] = {12, 10, 8, 7, 6, 5, 4, 3, 2, 1, 0};	// Quake's palette, pale to black
#define	SOOT_RAMP		(int)(sizeof(sootramp) / sizeof(sootramp[0]))

static void SootColour (fx_t *f)
{
	unsigned	c;
	float		left;

	c = d_8to24table[sootramp[(int)f->ramp]];
	f->color[0] = (c & 255) / 255.0;
	f->color[1] = ((c >> 8) & 255) / 255.0;
	f->color[2] = ((c >> 16) & 255) / 255.0;
	// and thinning away over its last two greys
	left = (SOOT_RAMP - f->ramp) / 2;
	f->color[3] = 0.9 * (left < 1 ? left : 1);
}

// A burst of bubbles about a point in a liquid, the largest let go first,
// which break at the top (Fizz); the first one there is heard.  A shot
// sets the lava it goes into boiling with one from just under the crust
// (Boil), and slime fizzes with one at the feet of the living in it
// (LivingInLiquid)
#define	BOIL_DEPTH		10		// how far under the crust a boil starts
#define	BOIL_SHARE		0.18	// how much of a whole burst a pellet's is
#define	BURST_BUBBLES	48		// a whole burst
#define	BURST_REACH		12		// how far round its middle they start
#define	BURST_RELEASE	0.35	// seconds over which they're let go
#define	BURST_NEAREST	32		// none starts nearer the eye
#define	BURST_MOST		64		// bubbles started by bursts in a frame at most

static const float	burstsize[4] = {0.6, 0.9, 1.2, 1.6};
static const float	burstrise[4] = {28, 38, 52, 70};		// units a second up at least
static const float	burstfaster[4] = {14, 18, 22, 30};		// and how much faster it may
static int			burstbubbles;		// started this frame

static unsigned NewBurst (void)
{
	if (!++bubbleburst)
		++bubbleburst;
	return bubbleburst;
}

static void Burst (vec3_t start, int contents, float share, float spread, float nearest)
{
	vec3_t		org, off, d;
	float		through, rise, late, light;
	int			i, n, size;
	qboolean	lead;
	fx_t		*f;
	unsigned	burst = NewBurst ();

	n = BURST_BUBBLES * share + 0.5;
	light = contents == CONTENTS_LAVA ? 1 : LightAt (start);
	lead = true;
	for (i=0 ; i<n && burstbubbles < BURST_MOST ; i++)
	{
		through = (float)i / n;
		size = through < 0.2 ? 3 : through < 0.45 ? 2 : through < 0.75 ? 1 : 0;
		do
		{
			off[0] = Crandom ();
			off[1] = Crandom ();
			off[2] = Crandom ();
		} while (DotProduct (off, off) > 1 || DotProduct (off, off) < 0.01);
		VectorNormalize (off);
		VectorMA (start, Random () * BURST_REACH * spread * (size == 3 ? 0.5 : 1), off, org);
		VectorSubtract (org, r_origin, d);
		if (Contents (org) != contents || DotProduct (d, d) < nearest * nearest)
			continue;
		// the first to go is the fastest, so it's the first there too; the
		// later one goes the deeper it starts, as far down as it would have
		// risen meanwhile, where that's the liquid still
		rise = burstrise[size] + (lead ? 1 : Random ()) * burstfaster[size];
		late = through * through * BURST_RELEASE + Random () * 0.04;
		org[2] -= rise * late;
		if (Contents (org) != contents)
			org[2] += rise * late;
		f = Bubble (org, burstsize[size], light);
		if (!f)
			return;
		burstbubbles++;
		f->vel[2] = rise;
		f->fizz = size > 1 ? 3 : 2;
		f->burst = burst;
		lead = false;
	}
}

void R_WaterGibBubbles (vec3_t pos)
{
	if (ENHANCED (r_liquids) && ENHANCED (r_splashes))
		Burst (pos, CONTENTS_WATER, 0.25f, 0.6f, 0);
}

static void Boil (vec3_t top, float share)
{
	vec3_t	start;

	VectorCopy (top, start);
	start[2] -= BOIL_DEPTH;
	Burst (start, CONTENTS_LAVA, share, 1, BURST_NEAREST);
}

// How hard a body going into lava smokes: by how fast it went in, from the
// slowest that splashes at all to the fastest, and by how wide it is
// against a player
static float BodySmoke (float into, float width)
{
	float	fall, wide;

	if (into < SLOWEST_BODY_SPLASH)
		return 0;
	fall = (into - SLOWEST_BODY_SPLASH) / (FASTEST_BODY_SPLASH - SLOWEST_BODY_SPLASH);
	if (fall > 1)
		fall = 1;
	wide = width / 32;
	if (wide < 0.75f)
		wide = 0.75f;
	if (wide > 1.6f)
		wide = 1.6f;
	return fminf (2 * (0.55f + 0.6f * fall) * wide, SOOT_MOST);
}

/*
===============
LavaEntry

Something gone into lava at org, on its surface: a column of soot off the
entry, as much as smoking says (a pellet's or a nail's 1, a rocket's 2, a
body's by how it fell), as wide as its splash (wide: a rocket's or a
body's).  A shot also sets the lava boiling, where it went in at the top.
Lava hanging over air smokes downward, the way its drops fall
===============
*/
static void LavaEntry (vec3_t org, float smoking, qboolean wide, qboolean shot)
{
	fx_t	*f;
	float	way, spread;
	int		i, n;

	if (!ENHANCED (r_splashes) || smoking <= 0)
		return;
	way = OpenWay (org);
	spread = (wide ? SOOT_WIDE : SOOT_SPREAD) * fminf (smoking, SOOT_MOST);
	n = SOOT_SPECKS * smoking + 0.5;
	for (i=0 ; i<n ; i++)
	{
		f = NewFx (FX_SOOT, org, 10);		// gone when it's cooled to black
		if (!f)
			return;
		f->org[0] += Crandom () * spread;
		f->org[1] += Crandom () * spread;
		f->org[2] += 2 * way;
		f->vel[0] = Crandom () * SOOT_WANDER;
		f->vel[1] = Crandom () * SOOT_WANDER;
		f->vel[2] = (SOOT_SLOWEST + Random () * (SOOT_FASTEST - SOOT_SLOWEST)) * way;
		// grey or charcoal, and now and then a pale speck at the source
		f->ramp = Random () < 0.08 ? 0 : 2 + Random () * 6;
		f->size = f->ramp < 2 ? SOOT_SIZE * 0.65 : SOOT_SIZE;
		SootColour (f);
	}
	if (shot && way > 0)
		Boil (org, smoking * BOIL_SHARE);
}

/*
===============
R_LiquidEating

A part of a body (at org, on the surface, size units across) that lava
or slime is eating, as far through as amount, over the last frametime
seconds.  Lava burns it: smoke rolling up thick and dark, lit red from
under, tongues of flame licking up it and sparks.  Slime fizzes about
it: bubbles breaking round it, stirring the surface, and a green haze.
Each the less as there's less of it left.  In water, the air caught in
it works out as bubbles, as fast as amount
===============
*/
static int Several (float rate)
{
	return (int)(rate + Random ());
}

void R_LiquidEating (vec3_t org, int contents, float amount, float size, float frametime)
{
	fx_t	*f;
	vec3_t	p;
	float	big, left, light;
	int		i, n;
	unsigned burst;

	if (!ENHANCED (r_splashes) || frametime <= 0 || !cl.worldmodel)
		return;
	big = size / 16;
	left = 1.2f - amount;

	if (contents == CONTENTS_LAVA)
	{
		n = Several (14 * big * left * frametime);
		for (i=0 ; i<n ; i++)
		{
			f = NewFx (FX_STEAM, org, 2.5 + Random () * 2);
			if (!f)
				return;
			f->org[0] += Crandom () * size * 0.4f;
			f->org[1] += Crandom () * size * 0.4f;
			f->org[2] += 2 + Random () * size * 0.3f;
			f->vel[0] = Crandom () * 8;
			f->vel[1] = Crandom () * 8;
			f->vel[2] = 45 + Random () * 35;
			f->size = (3 + Random () * 3) * (0.6f + 0.4f * big);
			f->grow = 9;
			f->color[0] = 0.13;
			f->color[1] = 0.07;
			f->color[2] = 0.045;
			f->color[3] = 0.5;
			f->fade = 0.17;
		}
		n = Several (10 * big * left * frametime);
		for (i=0 ; i<n ; i++)
		{
			f = NewFx (FX_RISINGEMBER, org, 0.25 + Random () * 0.25);
			if (!f)
				return;
			f->org[0] += Crandom () * size * 0.35f;
			f->org[1] += Crandom () * size * 0.35f;
			f->org[2] += 1;
			f->vel[0] = Crandom () * 6;
			f->vel[1] = Crandom () * 6;
			f->vel[2] = 30 + Random () * 30;
			f->size = 2.5 + Random () * 2.5;
			f->grow = -4;
			f->color[0] = 1.0;
			f->color[1] = 0.4 + Random () * 0.25;
			f->color[2] = 0.08;
			f->color[3] = 0.6;
			f->fade = 2;
		}
		n = Several (6 * big * left * frametime);
		for (i=0 ; i<n ; i++)
		{
			f = NewFx (FX_RISINGEMBER, org, 0.8 + Random () * 1.2);
			if (!f)
				return;
			f->org[0] += Crandom () * size * 0.4f;
			f->org[1] += Crandom () * size * 0.4f;
			f->org[2] += 2;
			f->vel[0] = Crandom () * 25;
			f->vel[1] = Crandom () * 25;
			f->vel[2] = 50 + Random () * 70;
			f->size = 0.6 + Random () * 0.6;
			f->color[0] = 1.0;
			f->color[1] = 0.55 + Random () * 0.3;
			f->color[2] = 0.15;
			f->color[3] = 0.95;
			f->fade = 0.6;
		}
		return;
	}

	if (contents != CONTENTS_SLIME)
	{
		// water: the air caught in it working out (amount: how fast),
		// bubbles rising from under it and breaking round it
		if (!IsLiquid (contents) || amount <= 0)
			return;
		light = LightAt (org);
		n = Several (10 * big * amount * frametime);
		for (i=0 ; i<n ; i++)
		{
			VectorCopy (org, p);
			p[0] += Crandom () * size * 0.4f;
			p[1] += Crandom () * size * 0.4f;
			p[2] -= 2 + Random () * size * 0.5f;
			if (IsLiquid (Contents (p)))
				Bubble (p, 0.6f + Random () * 0.6f, light);
		}
		return;
	}
	light = LightAt (org);
	// Bubbles rise from the slime and throw their drops when they break.
	n = Several (16 * big * left * frametime);
	burst = n ? NewBurst () : 0;
	for (i=0 ; i<n ; i++)
	{
		VectorCopy (org, p);
		p[0] += Crandom () * size * 0.6f;
		p[1] += Crandom () * size * 0.6f;
		p[2] -= 1 + Random () * 6;
		if (Contents (p) == CONTENTS_SLIME && (f = Bubble (p, 0.5f + Random () * 0.4f, light)))
		{
			f->fizz = 2;
			f->burst = burst;
		}
	}
	// and a haze off it
	n = Several (3 * big * left * frametime);
	for (i=0 ; i<n ; i++)
	{
		f = NewFx (FX_STEAM, org, 2 + Random () * 2);
		if (!f)
			return;
		f->org[0] += Crandom () * size * 0.4f;
		f->org[1] += Crandom () * size * 0.4f;
		f->org[2] += 2;
		f->vel[2] = 10 + Random () * 12;
		f->size = 5 + Random () * 5;
		f->grow = 6;
		f->color[0] = 0.3 * light;
		f->color[1] = 0.55 * light;
		f->color[2] = 0.15 * light;
		f->color[3] = 0.22;
		f->fade = 0.1;
	}
}

/*
===============
R_LiquidEnter

Something size units across (a part of a body) going down into a liquid
at org, on its surface, at speed units a second: a splash as hard as it
falls and as big as it is, the bigger the higher it fell from (FallOf:
a body by all of it, a piece torn off one by its size), and drops of
lava or slime onto what's near, and in lava soot, each as much more as
the splash is wider.  heard says how it sounds: as a body crashing in (one still whole, or
its trunk), a piece torn off one, or not at all
===============
*/
void R_LiquidEnter (vec3_t org, int contents, float speed, float size, int heard)
{
	float	strength, fall, c[3];

	if (!cl.worldmodel || !ENHANCED (r_liquids))
		return;
	strength = speed / 600 * size / 12;
	if (strength < 0.15f)
		strength = 0.15f;
	fall = FallOf (speed, heard == ENTER_PIECE ? size : FALL_BODY);
	SplashAlong (org, contents, strength, fall, heard == ENTER_BODY ? SPLASH_BODY : SPLASH_IN, NULL,
		contents == CONTENTS_WATER ? fminf (1.8f, fmaxf (1, size / 16)) : 1);
	SplashSound (org, contents, heard == ENTER_BODY ? HEARD_BODY : heard == ENTER_PIECE ? HEARD_GIB : HEARD_NONE, speed);
	if (contents == CONTENTS_LAVA || contents == CONTENTS_SLIME)
	{
		LiquidColor (contents, c);
		R_MarkSpatter (org, contents, (strength > 1 ? 1 : strength) * sqrtf (fall), c);
	}
	// a body is a player's width, whatever part of it went in first
	if (contents == CONTENTS_LAVA)
		LavaEntry (org, BodySmoke (speed, 32) * sqrtf (fall), true, false);
}

/*
===============
R_LiquidRipple

Something small (a nail, a spent shell: size units across) going from a
to b at speed units a second, one of them in a liquid and the other out
of it: it dents the surface where it crossed, a ripple and no more, as
deep as it's big and fast; falling in, as deep as the height it fell
from says (Fall) where that's more, and as much wider for its square
root.  Lava smooths waves this short away as they're made, so it's
left still
===============
*/
#define	RIPPLE_DEPTH	0.16	// how deep the dent, for each unit across what went in
#define	RIPPLE_SPEED	300		// going in this fast; twice as fast at most, as deep again

void R_LiquidRipple (vec3_t a, vec3_t b, float speed, float size)
{
	vec3_t		cross, move;
	float		depth, thin, len, fall;
	int			ca, cb, in;

	if (!ENHANCED (r_splashes) || !ENHANCED (r_liquids) || !cl.worldmodel)
		return;
	ca = Contents (a);
	cb = Contents (b);
	if (IsLiquid (ca) == IsLiquid (cb) || ca == CONTENTS_SOLID || cb == CONTENTS_SOLID)
		return;
	in = IsLiquid (cb) ? cb : ca;
	if (in == CONTENTS_LAVA)
		return;
	Crossing (a, b, cross);
	VectorSubtract (b, a, move);
	len = Length (move);
	fall = Fall (len > 0 && IsLiquid (cb) ? speed * -move[2] / len : 0);
	depth = RIPPLE_DEPTH * size * fmaxf (fminf (speed / RIPPLE_SPEED, 2), fall > 1 ? fall : 0);
	thin = BreaksUp (in, size, speed);
	// pressed down where it went in, as a splash is; and what falls out of
	// liquid hanging over air draws its underside down after it
	R_LiquidDisturb (cross, -depth * (OpenWay (cross) < 0 && !IsLiquid (cb) ? -1 : 1), size * sqrtf (fall), 0.06 + 0.25 * (1 - thin));
}

// What's fired or set off with the Quad strikes four times as hard, and
// so carries four times the energy into a liquid.  A wave's energy goes
// as its height squared, so a blast's heave stands twice as high; and as
// the reach of a blast of a given strength goes as the cube root of its
// energy, it reaches 1.6 times as far, from as much deeper, and spreads as
// much wider.  A shot into the surface splashes as an impact four times as
// hard (Splash's fall): pressed four times as deep, its drops and spray
// twice as many, thrown twice as fast and spread twice as wide.
// Another game's weapons go by what they do against Quake's the same way: a
// blast's energy is its damage against a rocket's, and a shot strikes the
// surface as hard as the square root of its damage.
#define	MOST_ENERGY		4.0f		// that a blast is shown with
#define	MOST_REACH		1.587f		// cbrt (4)
#define	QUAD_FALL		4.0f

// Keep R_PartNew's stock Quake style and palette with slow gravity.
static void LightningSpray (vec3_t org, int contents, float fall)
{
	static const byte water[] = {11, 13, 14, 15, 46, 47, 244, 245};
	static const byte slime[] = {176, 177, 178, 179, 180, 181, 11, 13};
	const byte *colors = contents == CONTENTS_SLIME ? slime : water;
	float way = OpenWay (org);
	int i, row = R_PartRow (org), count = 8 + 4 * sqrtf (fall);

	for (i=0 ; i<count ; i++)
	{
		particle_t *p = R_PartNew ();
		if (!p)
			break;
		p->type = pt_waterspray;
		R_PartLight (p, row);
		p->waterline = (short)Within (-32768, org[2] - 2 * way, 32767);
		p->color = colors[(int)(WaterRandom () * 8)];
		p->die = cl.time + 0.22f + WaterRandom () * 0.28f;
		VectorCopy (org, p->org);
		p->org[2] += 2 * way;
		p->vel[0] = 60 * WaterRandom () - 30;
		p->vel[1] = 60 * WaterRandom () - 30;
		p->vel[2] = (28 + 46 * WaterRandom ()) * way;
	}
}

// Steam or soot where a beam crosses the surface.
static void BeamVapour (vec3_t org, int contents, float fall)
{
	fx_t	*f;
	vec3_t	color;
	float	way, light;
	int		i, count;

	if (contents == CONTENTS_LAVA)
	{
		LavaEntry (org, 0.65f * sqrtf (fall), false, true);
		return;
	}
	way = OpenWay (org);
	light = R_AirLight (org);
	LiquidColor (contents, color);
	count = 2 + sqrtf (fall);
	for (i=0 ; i<count ; i++)
	{
		f = NewFx (FX_STEAM, org, 0.8f + Random () * 0.7f);
		if (!f)
			return;
		f->org[2] += 2 * way;
		f->vel[0] = Crandom () * 12;
		f->vel[1] = Crandom () * 12;
		f->vel[2] = (30 + Random () * 42) * way;
		f->size = 2 + Random () * 3;
		f->grow = 13;
		VectorScale (color, light, f->color);
		f->color[3] = 0.44;
		f->fade = 0.32;
	}
}

/*
===============
ShotPath

A shot from start to end: where it crosses a liquid it splashes, as hard
as strength, sounding as heard says, and under it leaves up to the given
number of bubbles. Into lava or slime it throws drops as spatter says.
Fall is as in Splash, what a powerup has made of the shot. Returns
the number of surfaces crossed.
===============
*/
typedef enum {SHOT_PELLET, SHOT_BEAM, SHOT_LIGHTNING} shotkind_t;
#define	PELLET_STRENGTH	0.2f

static int ShotPath (vec3_t start, vec3_t end, float strength, float fall, int most, float spatter, heard_t heard, shotkind_t kind)
{
	vec3_t		dir, a, b, cross, c;
	float		len, d, step;
	int			ca, cb, bubbles, crossed, liquid;
	qboolean	lightning = kind == SHOT_LIGHTNING;
	qboolean	splash = ENHANCED (r_splashes) != 0;

	if ((!splash && !lightning) || !cl.worldmodel || !ENHANCED (r_liquids))
		return 0;

	VectorSubtract (end, start, dir);
	len = VectorNormalize (dir);
	if (len < 1)
		return 0;

	step = 16;
	VectorCopy (start, a);
	ca = Contents (a);
	bubbles = crossed = 0;
	for (d=step ; ; d+=step)
	{
		if (d > len)
			d = len;
		VectorMA (start, d, dir, b);
		cb = Contents (b);
		if (lightning && (ca == CONTENTS_WATER || cb == CONTENTS_WATER))
		{
			R_WaterBolt (ca == CONTENTS_WATER ? a : b);
			lightning = false;
			if (!splash)
				break;
		}
		if (splash && IsLiquid (ca) != IsLiquid (cb) && ca != CONTENTS_SOLID && cb != CONTENTS_SOLID)
		{
			Crossing (a, b, cross);
			liquid = IsLiquid (cb) ? cb : ca;
			SplashAlong (cross, liquid, strength, fall, IsLiquid (cb) ? SPLASH_IN : SPLASH_OUT, IsLiquid (cb) ? NULL : dir, 1);
			SplashSound (cross, liquid, heard, 0);
			if (kind == SHOT_LIGHTNING && liquid != CONTENTS_LAVA)
				LightningSpray (cross, liquid, fall);
			else if (kind != SHOT_PELLET)
				BeamVapour (cross, liquid, fall);
			crossed++;
			if (IsLiquid (cb) && spatter > 0)
			{
				LiquidColor (cb, c);
				R_MarkSpatter (cross, cb, spatter, c);
			}
			if (cb == CONTENTS_LAVA && heard == HEARD_PELLET)
				LavaEntry (cross, fminf (2, strength / PELLET_STRENGTH), false, true);
		}
		if (splash && IsLiquid (cb) && cb != CONTENTS_LAVA && bubbles < most && (rand () & 1))
		{
			Bubble (b, 0.8, LightAt (b));
			bubbles++;
		}
		if (d >= len)
			break;
		VectorCopy (b, a);
		ca = cb;
	}
	return crossed;
}

/*
===============
R_LiquidShot

A shotgun pellet from start to end (QuakeC's traceline, from
FireBullets), or another game's shot that does damage; times is 4 if its
shooter has the Quad (Quake III's is 3)
===============
*/
void R_LiquidShot (vec3_t start, vec3_t end, float damage, float times)
{
	float	hard = sqrtf (damage / DAMAGE_PELLET);

	ShotPath (start, end, PELLET_STRENGTH * hard, times, 8, 0.15f * hard, HEARD_PELLET, SHOT_PELLET);
}

/*
===============
R_ShotFrom

Where the shotgun pellet that struck at hit was fired from, told from the
messages alone: whoever fires has their muzzle flash in the same message,
sent before its strikes, and the shot came from the one of those most
facing the strike, from where FireBullets starts it: 10 units along
v_forward (a player's view, though only its yaw and a third of its pitch
are sent; a monster's v_angle is never set, so due east), seven tenths of
the way up their box (a player's 56 high, a soldier's 64).  Who it was,
or NULL if no muzzle flashed.
===============
*/
entity_t *R_ShotFrom (vec3_t hit, vec3_t start)
{
	entity_t	*ent, *from;
	vec3_t		to;
	float		best, d, yaw;
	int			i;

	from = NULL;
	best = -2;
	for (i=1, ent=cl_entities+1 ; i<cl.num_entities ; i++, ent++)
	{
		if (!ent->model || !(ent->effects & EF_MUZZLEFLASH) || ent->msgtime != cl.mtime[0])
			continue;
		VectorSubtract (hit, ent->msg_origins[0], to);
		to[2] = 0;
		VectorNormalize (to);
		yaw = ent->msg_angles[0][YAW] * M_PI / 180;
		d = to[0] * cos (yaw) + to[1] * sin (yaw);
		if (d > best)
		{
			best = d;
			from = ent;
		}
	}
	if (!from)
		return NULL;
	VectorCopy (from->msg_origins[0], start);
	if (strstr (from->model->name, "player"))
	{
		yaw = from->msg_angles[0][YAW] * M_PI / 180;
		d = 10 * cos (3 * from->msg_angles[0][PITCH] * M_PI / 180);
		start[0] += d * cos (yaw);
		start[1] += d * sin (yaw);
		start[2] += 0.7 * 56 - 24;
	}
	else
	{
		start[0] += 10;
		start[2] += 0.7 * 64 - 24;
	}
	return from;
}

/*
===============
R_LiquidShotHit

A shotgun pellet's strike, its puff off a wall or its blood, in a game
only watched here (run on a server elsewhere, or a demo), where no
traceline is seen: its way, from whoever fired it
===============
*/
void R_LiquidShotHit (vec3_t hit, float damage)
{
	vec3_t		start;
	entity_t	*from;

	if (sv.active)
		return;		// a game run here: its traceline gave the shot's path
	if ((from = R_ShotFrom (hit, start)) != NULL)
		R_LiquidShot (start, hit, damage, R_HasQuad (from - cl_entities) ? QUAD_FALL : 1);
}

/*
===============
R_LiquidBeam

A lightning beam from start to end, sent again each frame it lasts:
where it goes into a liquid the surface boils up, hissing, and under it
the beam fizzes with bubbles
===============
*/
static float	lastbeam[MAX_EDICTS], lastbeamsound[MAX_EDICTS];

void R_LiquidBeam (int ent, vec3_t start, vec3_t end, qboolean lightning, float damage, float times)
{
	int		slot = (unsigned)ent % MAX_EDICTS;
	heard_t	heard;

	if (cl.time >= lastbeam[slot] && cl.time - lastbeam[slot] < 0.1)
		return;
	lastbeam[slot] = cl.time;
	heard = HEARD_BEAM;
	if (cl.time >= lastbeamsound[slot] && cl.time - lastbeamsound[slot] < BEAM_SOUND_GAP)
		heard = HEARD_NONE;
	if (ShotPath (start, end, 0.4f * sqrtf (damage / DAMAGE_BOLT), times, 6, 0, heard, lightning ? SHOT_LIGHTNING : SHOT_BEAM) && heard != HEARD_NONE)
		lastbeamsound[slot] = cl.time;
}

/*
=============================================================================

WHAT A BLAST REACHES

=============================================================================
*/

// The world's level liquid surfaces, for the nearest a blast reaches: each
// one's height, which way from it the air is (1 up; -1 down, under liquid
// hanging over air), its extent across, and its corners
typedef struct
{
	float	z, way;
	float	mins[2], maxs[2];
	int		first, count;		// in liquidcorners, x and y each
} liquidface_t;

static liquidface_t	*liquidfaces;
static float		*liquidcorners;
static int			numliquidfaces;

// how far a rocket's or grenade's blast reaches: QuakeC's T_RadiusDamage,
// 40 beyond its 120 damage
#define	BLAST_REACH		160
#define	BLAST_TRIES		8		// the nearest surfaces tried, for one it reaches

static void FindLiquidFaces (void)
{
	model_t			*m;
	msurface_t		*s;
	liquidface_t	*f;
	vec3_t			mid;
	float			*v, *c;
	int				i, j, e, n, corners;

	free (liquidfaces);
	free (liquidcorners);
	liquidfaces = NULL;
	liquidcorners = NULL;
	numliquidfaces = 0;
	m = cl.worldmodel;
	if (!m)
		return;

	for (i=n=corners=0, s=m->surfaces ; i<m->nummodelsurfaces ; i++, s++)
		if ((s->flags & SURF_DRAWTURB) && fabs (s->plane->normal[2]) > 0.99)
		{
			n++;
			corners += s->numedges;
		}
	liquidfaces = malloc (n * sizeof(*liquidfaces) + 1);
	liquidcorners = malloc (corners * 2 * sizeof(float) + 1);
	if (!liquidfaces || !liquidcorners)
		Sys_Error ("FindLiquidFaces: out of memory");

	for (i=corners=0, s=m->surfaces ; i<m->nummodelsurfaces ; i++, s++)
	{
		if (!(s->flags & SURF_DRAWTURB) || fabs (s->plane->normal[2]) <= 0.99)
			continue;
		f = &liquidfaces[numliquidfaces];
		// the side seen from the air: over it, or under liquid hanging
		// over air
		f->way = ((s->flags & SURF_PLANEBACK) ? -s->plane->normal[2] : s->plane->normal[2]) > 0 ? 1 : -1;
		f->first = corners;
		f->count = s->numedges;
		f->mins[0] = f->mins[1] = 999999;
		f->maxs[0] = f->maxs[1] = -999999;
		mid[0] = mid[1] = 0;
		for (j=0 ; j<s->numedges ; j++)
		{
			e = m->surfedges[s->firstedge + j];
			v = m->vertexes[e >= 0 ? m->edges[e].v[0] : m->edges[-e].v[1]].position;
			c = liquidcorners + (corners + j)*2;
			c[0] = v[0];
			c[1] = v[1];
			f->mins[0] = fminf (f->mins[0], v[0]);
			f->mins[1] = fminf (f->mins[1], v[1]);
			f->maxs[0] = fmaxf (f->maxs[0], v[0]);
			f->maxs[1] = fmaxf (f->maxs[1], v[1]);
			mid[0] += v[0] / s->numedges;
			mid[1] += v[1] / s->numedges;
		}
		f->z = s->plane->dist / s->plane->normal[2];
		mid[2] = f->z - 2 * f->way;
		if (!IsLiquid (Contents (mid)))
			continue;		// a teleporter's, or the side seen from in the liquid
		corners += s->numedges;
		numliquidfaces++;
	}
	Con_DPrintf ("%i level liquid surfaces\n", numliquidfaces);
}

// whether nothing solid stands between a and b
static qboolean Clear (vec3_t a, vec3_t b)
{
	trace_t	trace;

	memset (&trace, 0, sizeof(trace));
	trace.fraction = 1;
	trace.allsolid = true;
	VectorCopy (b, trace.endpos);
	CL_TraceWorld (a, b, &trace);
	return trace.fraction == 1 && !trace.allsolid && !trace.startsolid;
}

// the nearest point of a face to (x, y), across it (out); how far
static float NearestOnFace (liquidface_t *f, float x, float y, float *out)
{
	float	*c, *a, *b, dx, dy, t, ex, ey, d, best, side;
	int		i, left, right;

	c = liquidcorners + f->first*2;
	best = 999999999;
	left = right = 0;
	for (i=0 ; i<f->count ; i++)
	{
		a = c + i*2;
		b = c + ((i + 1) % f->count)*2;
		dx = b[0] - a[0];
		dy = b[1] - a[1];
		side = dx*(y - a[1]) - dy*(x - a[0]);
		left += side >= 0;
		right += side <= 0;
		t = dx*dx + dy*dy;
		t = t > 0 ? ((x - a[0])*dx + (y - a[1])*dy) / t : 0;
		t = t < 0 ? 0 : t > 1 ? 1 : t;
		ex = a[0] + dx*t;
		ey = a[1] + dy*t;
		d = (ex - x)*(ex - x) + (ey - y)*(ey - y);
		if (d < best)
		{
			best = d;
			out[0] = ex;
			out[1] = ey;
		}
	}
	if (left == f->count || right == f->count)
	{	// within it
		out[0] = x;
		out[1] = y;
		return 0;
	}
	return sqrt (best);
}

/*
===============
BlastReaches

Where a blast in the air reaches a liquid's surface: the nearest point of
one within its reach that it gets to through the air, straight or across
at its own height and down, as its push goes over a bank's lip; where a
wall or floor stands between, it doesn't.  Its distance; 0 for none.
Where the nearest point is the surface's edge, the wave starts a little
in from it; where that's out of reach (under a ledge the blast is on),
further out, past the ledge's lip.  Under liquid hanging over air it's
the same turned over: up to its underside.  way: which way from the
surface the blast is, 1 up or -1 down.  reach: how far it reaches,
BLAST_REACH, or further or less far by its energy.
===============
*/
#define	BLAST_STEPS		5
static const float	blaststeps[BLAST_STEPS] = {4, 16, 32, 64, 96};

static float BlastReaches (vec3_t org, vec3_t out, float *way, float reach)
{
	liquidface_t	*f;
	float			nearest[BLAST_TRIES][5], xy[2], across, d, len, h;		// x, y, z; how far; which way
	vec3_t			p, over;
	int				i, j, k, count;

	count = 0;
	for (i=0, f=liquidfaces ; i<numliquidfaces ; i++, f++)
	{
		h = (org[2] - f->z) * f->way;		// how far out from it, on its side in the air
		if (h <= 0 || h > reach)
			continue;
		if (org[0] < f->mins[0] - reach || org[0] > f->maxs[0] + reach
		|| org[1] < f->mins[1] - reach || org[1] > f->maxs[1] + reach)
			continue;
		across = NearestOnFace (f, org[0], org[1], xy);
		d = sqrt (across*across + h*h);
		if (d > reach)
			continue;
		// kept nearest first
		for (j=count ; j>0 && nearest[j-1][3] > d ; j--)
			if (j < BLAST_TRIES)
				memcpy (nearest[j], nearest[j-1], sizeof(nearest[j]));
		if (j < BLAST_TRIES)
		{
			nearest[j][0] = xy[0];
			nearest[j][1] = xy[1];
			nearest[j][2] = f->z;
			nearest[j][3] = d;
			nearest[j][4] = f->way;
			if (count < BLAST_TRIES)
				count++;
		}
	}

	for (i=0 ; i<count ; i++)
	{
		across = sqrt ((nearest[i][0] - org[0])*(nearest[i][0] - org[0]) + (nearest[i][1] - org[1])*(nearest[i][1] - org[1]));
		for (k=0 ; k<BLAST_STEPS ; k++)
		{
			// over it, or off its edge in from it, along the way the blast came
			VectorCopy (nearest[i], p);
			if (across > 0.5)
			{
				len = blaststeps[k] / across;
				p[0] += (nearest[i][0] - org[0]) * len;
				p[1] += (nearest[i][1] - org[1]) * len;
			}
			else if (k)
				break;
			d = sqrt ((p[0] - org[0])*(p[0] - org[0]) + (p[1] - org[1])*(p[1] - org[1]) + (p[2] - org[2])*(p[2] - org[2]));
			if (d > reach)
				break;
			p[2] -= 2 * nearest[i][4];
			if (!IsLiquid (Contents (p)))
				continue;		// past where the liquid ends
			p[2] += 3 * nearest[i][4];		// in the air over it (under it)
			VectorCopy (p, over);
			over[2] = org[2];
			if (Clear (org, p) || (Clear (org, over) && Clear (over, p)))
			{
				p[2] -= nearest[i][4];
				VectorCopy (p, out);
				*way = nearest[i][4];
				return d > 0.001 ? d : 0.001;
			}
		}
	}
	return 0;
}

/*
===============
OutOfSolid

An explosion's place, as the server sends it, can lie a little inside a
floor or wall: a grenade lying on the floor of a pool goes off there, and
its place comes rounded to an eighth of a unit.  Moved to the nearest open
point a few units out, up first; false if there's none
===============
*/
static qboolean OutOfSolid (vec3_t org)
{
	static float	dirs[6][3] = {{0,0,1}, {1,0,0}, {-1,0,0}, {0,1,0}, {0,-1,0}, {0,0,-1}};
	vec3_t	p;
	float	d;
	int		i;

	for (d=1 ; d<=8 ; d*=2)
		for (i=0 ; i<6 ; i++)
		{
			VectorMA (org, d, dirs[i], p);
			if (Contents (p) != CONTENTS_SOLID)
			{
				VectorCopy (p, org);
				return true;
			}
		}
	return false;
}

// Use the same water test for the fire sprite, the particles and the
// light, including grenade origins rounded into the bottom of a pool.
qboolean R_WaterBlastAt (vec3_t at, vec3_t origin)
{
	if (!cl.worldmodel || !ENHANCED (r_liquids) || !ENHANCED (r_splashes))
		return false;
	VectorCopy (at, origin);
	if (Contents (origin) == CONTENTS_SOLID && !OutOfSolid (origin))
		return false;
	return Contents (origin) == CONTENTS_WATER;
}

// Track recent blasts until their pressure has reached nearby objects.
#define WATER_SHOCKS 3
#define WATER_SHOCK_SPEED 500.0
#define WATER_SHOCK_RADIUS 10.0
static struct
{
	vec3_t org;
	double start;
	float reach, strength;
} shocks[WATER_SHOCKS];
static unsigned nextshock;

static qboolean WaterPath (vec3_t from, vec3_t to)
{
	trace_t trace = {0};
	trace.fraction = 1;
	CL_TraceWorld (from, to, &trace);
	return !trace.inopen && !trace.startsolid && trace.fraction == 1;
}

// Test both ends of the step so a moving object gets one kick as the
// front overtakes it. Only trace through the world on an actual crossing.
static void PushInWater (vec3_t from, vec3_t to, double previousTime, vec3_t velocity)
{
	unsigned i;

	if (!nextshock || cl.time <= previousTime ||
		previousTime - shocks[(nextshock - 1) % WATER_SHOCKS].start >
			(BLAST_REACH * MOST_REACH - WATER_SHOCK_RADIUS) / WATER_SHOCK_SPEED)
		return;
	for (i=0 ; i<WATER_SHOCKS && i<nextshock ; i++)
	{
		float age = cl.time - shocks[i].start;
		float radius = WATER_SHOCK_RADIUS + WATER_SHOCK_SPEED * age;
		// Recompute both radii from timestamps so adjacent steps share
		// the same boundary even when the frame interval rounds down.
		float prior = previousTime - shocks[i].start;
		float before = prior < 0 ? 0 : WATER_SHOCK_RADIUS + WATER_SHOCK_SPEED * prior;
		float distance, k;
		vec3_t delta, old;

		if (age < 0 || before >= shocks[i].reach)
			continue;
		VectorSubtract (to, shocks[i].org, delta);
		if (DotProduct (delta, delta) > radius * radius)
			continue;
		// Particles born at the center already have their launch velocity.
		VectorSubtract (from, shocks[i].org, old);
		if (DotProduct (old, old) <= before * before)
			continue;
		distance = Length (delta);
		if (distance < 1 || distance >= shocks[i].reach || !WaterPath (shocks[i].org, to))
			continue;
		k = 1 - distance / shocks[i].reach;
		VectorMA (velocity, shocks[i].strength * k * k / distance, delta, velocity);
	}
}

// Entrained water carries a fraction of the bubble impulse into solids.
qboolean R_WaterPressure (vec3_t pos, vec3_t velocity, float dt, float response)
{
	vec3_t previous, kick = {0, 0, 0};

	if (!nextshock || dt <= 0 || response <= 0 || !ENHANCED (r_splashes)
		|| !ENHANCED (r_liquids) || cl.time <= cl.oldtime)
		return false;
	VectorMA (pos, -dt, velocity, previous);
	PushInWater (previous, pos, cl.oldtime, kick);
	if (DotProduct (kick, kick) < 0.01f)
		return false;
	VectorMA (velocity, response, kick, velocity);
	return true;
}

// The trunk drives one wake per body. Deep motion still sheds bubbles.
void R_SubmergedWake (vec3_t pos, vec3_t velocity, float top, float size, float dt)
{
	vec3_t surface;
	float speed = Length (velocity);
	float depth = top - pos[2] - size * 0.5f;
	fx_t *f;

	if (dt <= 0 || speed < 45 || depth <= 0 || !ENHANCED (r_liquids) || !ENHANCED (r_splashes))
		return;
	if (depth < 64)
	{
		float width = Within (6, size, 32);
		VectorCopy (pos, surface);
		surface[2] = top;
		R_LiquidPush (surface, velocity, width, depth, dt);
		if (fabsf (velocity[2]) > 30)
		{
			// A sinking trunk draws down the surface, a rising one lifts it.
			float lift = Within (-180, velocity[2], 180) * (1 - depth / 64);
			R_LiquidDisturb (surface, lift * 0.08f * fminf (dt, 0.05f), width, dt);
		}
	}
	if (WaterRandom () < fminf (12, (speed - 45) / 10) * dt)
	{
		f = Bubble (pos, 0.8f, LightAt (pos));
		if (f)
			VectorScale (velocity, 0.18f, f->impulse);
	}
}

// The same Quake particle pool and palette as a dry explosion. The
// smaller bubbles shine blue and silver among the round ones from Burst.
void R_WaterBlastParticles (vec3_t org, float energy)
{
	static const byte colors[] = {11, 13, 15, 46, 47, 244, 245, 246};
	float reach = cbrtf (energy = Within (0.05f, energy, MOST_ENERGY));
	int row = R_PartRow (org);
	vec3_t dir, surface;
	// One depth probe for the burst. Individual exits use the actual BSP.
	float top = SurfaceAbove (org, 192, surface) ? surface[2] : -32768;
	particle_t *p;
	int i, j, slot = nextshock++ % WATER_SHOCKS;

	R_WaterBloodBlast (org, energy);
	VectorCopy (org, shocks[slot].org);
	shocks[slot].start = cl.time;
	shocks[slot].reach = BLAST_REACH * reach;
	shocks[slot].strength = 200 * sqrtf (energy);

	// The core collapses first, leaving the expanding cloud lit for
	// another fraction of a second.
	WaterFlash (org, 24 * reach, 0.12f, 1);
	WaterFlash (org, 58 * reach, 0.29f, 0.65f);
	for (i=0 ; i<(energy > 2 && R_PartEnhanced () ? 240 : 192 * fminf (1, energy)) ; i++)
	{
		qboolean grit = (i % 4 == 0);
		p = R_PartNew ();
		if (!p)
			break;
		do
		{
			for (j=0 ; j<3 ; j++)
				dir[j] = 2 * WaterRandom () - 1;
		} while (DotProduct (dir, dir) > 1 || DotProduct (dir, dir) < 0.01f);
		VectorNormalize (dir);
		VectorCopy (org, p->org);
		VectorScale (dir, (140 + 340 * WaterRandom ()) * reach, p->vel);
		p->type = grit ? pt_watergrit : pt_waterbubble;
		R_PartLight (p, row);
		p->waterline = (short)Within (-32768, top, 32767);
		p->color = grit ? 4 + (int)(WaterRandom () * 5) : colors[(int)(WaterRandom () * 8)];
		p->die = cl.time + 0.45f + WaterRandom () * (grit ? 1.05f : 1.8f);
		p->ramp = grit ? -8 - 16 * WaterRandom () : 18 + 32 * WaterRandom ();
	}
}

// Integrate drag toward the local current plus each particle's terminal
// rise or settling speed. The burst travels the same distance at low FPS.
void R_MoveWaterParticle (particle_t *p, float dt)
{
	vec3_t flow, from, at;
	float drag = p->type == pt_watergrit ? 5 : 7;
	float change = 1 - expf (-drag * dt);
	int contents = World_PointContents (cl.worldmodel, p->org);
	int j;

	VectorCopy (p->org, from);
	R_LocalCurrent (p->org, contents, true, flow);
	flow[2] += p->ramp;
	for (j=0 ; j<3 ; j++)
	{
		float delta = (p->vel[j] - flow[j]) * change;
		p->org[j] += flow[j] * dt + delta / drag;
		p->vel[j] -= delta;
	}
	contents = Contents (p->org);
	if (contents == CONTENTS_WATER)
	{
		if (p->type == pt_waterbubble)
			PushInWater (from, p->org, cl.oldtime, p->vel);
		return;
	}
	// Sample the cluster of pops so it cannot crowd out larger rings.
	if (contents == CONTENTS_EMPTY && p->type == pt_waterbubble
		&& p->org[2] > from[2] && WaterRandom () < 0.15f)
	{
		Crossing (from, p->org, at);
		ContactRipple (at, 0.35f);
	}
	p->die = -1;
}

/*
===============
R_LiquidExplosion

An explosion under a liquid is a burst of bubbles, and it heaves the
surface above it up, over a moment, and lets it fall back as waves
through the whole body: high and tight from close under, low and wide
from deep down (the wider, the more of it goes into the longest waves,
which slosh the whole of a pool), and breaking into spray from just under
it.  One in the air presses the surface down where it reaches it, the
less the further (over it, or against a wall or floor beside it), and
close by throws up spray.  Liquid hanging over air is the same turned
over from below: a blast under it presses its underside up into it.
energy is what it does against a rocket of Quake's.  One set off with the
Quad has four times the energy: it heaves the
surface twice as high, from as much as 1.6 times as deep, spread 1.6
times as wide, and its spray is thrown as from a strike four times as
hard; in the air it presses twice as hard and reaches 1.6 times as far.
===============
*/
void R_LiquidExplosion (vec3_t at, float energy, qboolean shock)
{
	vec3_t		org, p, surface;
	float		depth, k, way, height, reach, fall, deepest;
	int			contents;
	qboolean	found;

	if (!ENHANCED (r_splashes) || !cl.worldmodel || !ENHANCED (r_liquids))
		return;
	VectorCopy (at, org);
	contents = Contents (org);
	if (contents == CONTENTS_SOLID && !OutOfSolid (org))
		return;
	contents = Contents (org);
	fall = Within (0.05f, energy, MOST_ENERGY);
	height = sqrtf (fall);
	reach = cbrtf (fall);
	if (!IsLiquid (contents))
	{
		depth = BlastReaches (org, surface, &way, BLAST_REACH * reach);
		if (depth <= 0)
			return;
		VectorCopy (surface, p);
		p[2] -= 4 * way;
		contents = Contents (p);
		k = 1 - depth / (BLAST_REACH * reach);
		R_LiquidDisturb (surface, -k*k * (2 + 12 * k*k) * height, (20 + depth * 0.3) * reach, 0.08);
		if (k*k*k*k > 0.05)
			Splash (surface, contents, 1.5 * k*k*k*k, fall, SPLASH_STRUCK);
		else
			LiquidFoam (surface, contents, (10 + depth * 0.15f) * reach, k * k * height);
		return;
	}
	// The wave simulation already takes the pressure at the surface.
	// Transfer the impulse to existing particles, without emitting more.
	if (contents == CONTENTS_WATER)
	{
		fx_t *f;
		for (f=activefx ; f ; f=f->next)
		{
			// Rocket and grenade waves reach the bubbles as they travel.
			if (f->type != FX_SEDIMENT && (shock || f->type != FX_BUBBLE))
				continue;
			if (R_LiquidMedium (f->medium) != CONTENTS_WATER)
				continue;
			VectorSubtract (f->org, org, p);
			depth = Length (p);
			if (depth < 1 || depth >= BLAST_REACH * reach || !Clear (org, f->org))
				continue;
			k = 1 - depth / (BLAST_REACH * reach);
			VectorMA (f->impulse, 200 * height * k * k / depth, p, f->impulse);
		}
	}
	Burst (org, contents, height * (contents == CONTENTS_LAVA ? 0.4f : 0.85f), 2 * reach, 0);
	// the surface it heaves out: the one over it, or under liquid hanging
	// over air, the underside, whichever's nearer
	deepest = 256 * reach;
	found = SurfaceAbove (org, deepest, surface);
	if (SurfaceToward (org, found ? surface[2] - org[2] : deepest, -1, p))
	{
		VectorCopy (p, surface);
		found = true;
	}
	if (found)
	{
		depth = fabs (surface[2] - org[2]);
		// Shallow water lifts as a broad cap before the trough pulls it back.
		k = contents == CONTENTS_WATER ? fmaxf (0, 1 - depth / (96 * reach)) : 0;
		R_LiquidDisturb (surface, (30 + 10 * k) * (1 - depth / deepest) * height,
			(24 + depth * 0.4 + 16 * k) * reach, 0.15 - 0.07 * k);
		if (depth < 48 * reach)
		{
			Splash (surface, contents, 1.5 * (1 - depth / (48 * reach)), fall, SPLASH_STRUCK);
			LiquidColor (contents, p);
			R_MarkSpatter (surface, contents, 1.5 * height, p);		// lava or slime heaved up and thrown
		}
		else
			LiquidFoam (surface, contents, (12 + depth * 0.1f) * reach, (1 - depth / deepest) * height);
	}
}

static float	fxframetime;	// this frame's, for what's made at a rate

static void BloodCloud (vec3_t org, vec3_t dir, float light, float size)
{
	fx_t	*f;
	int		j;

	f = NewFx (FX_BLOOD, org, 4 + Random () * 2);
	if (!f)
		return;
	for (j=0 ; j<3 ; j++)
	{
		f->org[j] += Crandom () * 3;
		f->vel[j] = dir[j] * 2 + Crandom () * 10;
	}
	f->size = size * (0.7 + Random () * 0.6);
	f->grow = 3 + Random () * 3;
	f->color[0] = 0.32 * light;
	f->color[1] = 0.02 * light;
	f->color[2] = 0.02 * light;
	f->color[3] = 0.55;
	f->fade = 0.12;
}

/*
===============
R_LiquidBlood

Blood (Quake's red particles) let into a liquid is a cloud that spreads
and thins, not drops that fall; true if this took it
===============
*/
qboolean R_LiquidBlood (vec3_t org, vec3_t dir, int color, int count)
{
	float	light;
	int		i, n, contents;

	if (!ENHANCED (r_splashes) || !ENHANCED (r_liquids) || !cl.worldmodel || color < 64 || color > 79)
		return false;
	contents = Contents (org);
	if (!IsLiquid (contents) || contents == CONTENTS_LAVA)
		return false;

	light = LightAt (org);
	n = 1 + count / 6;
	if (n > 8)
		n = 8;
	for (i=0 ; i<n ; i++)
		BloodCloud (org, dir, light, 2.5 + count * 0.08);
	return true;
}

/*
===============
R_LiquidBloodWisp

A wisp of blood curling off what bleeds in a liquid (gl_waterblood.c):
a cloud about size across, lit where it is, that drifts out from it at
its own height, slowing, spreading and thinning over four or five
seconds; true if it was made
===============
*/
qboolean R_LiquidBloodWisp (vec3_t org, float size)
{
	fx_t	*f;
	float	light, a;
	int		contents, j;

	if (!ENHANCED (r_splashes) || !ENHANCED (r_liquids) || !cl.worldmodel)
		return false;
	contents = Contents (org);
	if (!IsLiquid (contents) || contents == CONTENTS_LAVA)
		return false;
	f = NewFx (FX_BLOOD, org, 3.5 + Random () * 1.5);
	if (!f)
		return false;
	a = Random () * M_PI * 2;			// spreading out from it at its own height, as blood is heavier than water
	for (j=0 ; j<2 ; j++)
	{
		f->vel[j] = (j ? sin (a) : cos (a));
		f->org[j] += f->vel[j] * size * Random ();
		f->vel[j] *= 12 + Random () * 8;
	}
	f->org[2] += Crandom () * size * 0.5;
	f->vel[2] = Crandom () * 1.5;
	f->size = size * (0.8 + Random () * 0.4);
	f->grow = 2.5 + Random () * 1.5;
	light = LightAt (org);
	f->color[0] = 0.5 * light;
	f->color[1] = 0.04 * light;
	f->color[2] = 0.03 * light;
	f->color[3] = 0.4;
	f->fade = 0.09;
	return true;
}

/*
===============
R_LiquidFxSurface

A lava or slime surface in sight, once a frame: embers rise off lava, and
a haze off slime, more the bigger it is
===============
*/
void R_LiquidFxSurface (msurface_t *s, qboolean lava)
{
	glpoly_t	*p;
	fx_t		*f;
	float		*v0, *v1, *v2, area, a, b, rate;
	vec3_t		e1, e2, n, org;
	int			i, count;

	if (!ENHANCED (r_splashes) || fxframetime <= 0)
		return;

	area = 0;
	for (p=s->polys ; p ; p=p->next)
		for (i=2 ; i<p->numverts ; i++)
		{
			VectorSubtract (p->verts[i-1], p->verts[0], e1);
			VectorSubtract (p->verts[i], p->verts[0], e2);
			CrossProduct (e1, e2, n);
			area += Length (n) * 0.5;
		}

	// a 128 unit square of lava: about six embers a second; of slime, a
	// wisp a second
	rate = area / (128 * 128) * (lava ? 6 : 1);
	count = rate * fxframetime;
	if (Random () < rate * fxframetime - count)
		count++;

	while (count-- > 0)
	{
		// a point on a random triangle of a random part of it
		for (p=s->polys, i=rand () % 4 ; p->next && i ; p=p->next, i--)
			;
		if (p->numverts < 3)
			continue;
		i = 2 + rand () % (p->numverts - 2);
		v0 = p->verts[0];
		v1 = p->verts[i-1];
		v2 = p->verts[i];
		a = Random ();
		b = Random ();
		if (a + b > 1)
		{
			a = 1 - a;
			b = 1 - b;
		}
		for (i=0 ; i<3 ; i++)
			org[i] = v0[i] + (v1[i] - v0[i]) * a + (v2[i] - v0[i]) * b;
		if (!lava && Random () < 0.3f)
		{
			vec3_t	start;

			VectorCopy (org, start);
			start[2] -= 8;
			if (Contents (start) == CONTENTS_SLIME)
				Burst (start, CONTENTS_SLIME, 0.125f, 1, BURST_NEAREST);
		}
		org[2] += 2;

		f = NewFx (lava ? FX_RISINGEMBER : FX_STEAM, org, lava ? 1 + Random () * 1.5 : 3 + Random () * 2);
		if (!f)
			return;
		if (lava)
		{
			f->vel[0] = Crandom () * 15;
			f->vel[1] = Crandom () * 15;
			f->vel[2] = 30 + Random () * 50;
			f->size = 0.8 + Random () * 1.0;
			f->color[0] = 1.0;
			f->color[1] = 0.45 + Random () * 0.3;
			f->color[2] = 0.1;
			f->color[3] = 0.9;
			f->fade = 0.5;
		}
		else
		{
			f->vel[2] = 8 + Random () * 10;
			f->size = 8 + Random () * 8;
			f->grow = 5;
			f->color[0] = 0.35;
			f->color[1] = 0.55;
			f->color[2] = 0.2;
			f->color[3] = 0.16;
			f->fade = 0.04;
		}
	}
}

/*
=============================================================================

WHAT MAKES THEM

=============================================================================
*/

static vec3_t	lastorg[MAX_EDICTS];
static qboolean	lastvalid[MAX_EDICTS];
static float	lastsplash[MAX_EDICTS];
static vec3_t	splashat[MAX_EDICTS];	// where it last went through a surface
static qboolean	splashheld[MAX_EDICTS];	// and it's been no further from there since

// how far something must get from where it went through a surface before
// it splashes there again: what floats bobs across it by a fraction of a
// unit, and is only lying in it
#define	SPLASH_CLEAR	4
static float	lastwading[MAX_EDICTS];
static float	lastwade, nextbreath;

/*
===============
Drips

A body come up out of water or slime drips from what was under, for a
few seconds: many drops at first, fewer as it drains, each falling from
its outline at a height that was in, in the liquid's colour, and denting
the surface a little where it falls back in.  Lava leaves nothing to drip
===============
*/
#define	DRIP_TIME		4		// seconds
#define	DRIP_RATE		14		// drops a second as it comes out, from a body a player's size
#define	DRIP_DRAIN		1.2		// seconds for the rate to fall to a third

static float	wetsince[MAX_EDICTS];	// cl.time it came out (0: dry)
static float	wetreach[MAX_EDICTS];	// how far over its origin it was in
static float	wetdeepest[MAX_EDICTS];	// while it's in, the furthest yet
static qboolean	wetin[MAX_EDICTS];
static int		wetliquid[MAX_EDICTS];
static float	dripsowed[MAX_EDICTS];
static double gunwet;

// Reuse the overhead contacts found for reflected light.
#define MAX_LEDGES 256
static vec3_t ledges[MAX_LEDGES];
static int numledges;
static double nextdrip;

void R_WaterLedge (vec3_t p)
{
	if (numledges < MAX_LEDGES)
	{
		VectorCopy (p, ledges[numledges]);
		numledges++;
	}
}

static void LedgeDrip (void)
{
	vec3_t d, color;
	float *p;
	fx_t *f;
	int i, start;

	if (!numledges || cl.time < nextdrip)
		return;
	nextdrip = cl.time + 0.65f + WaterRandom () * 1.6f;
	start = (int)(WaterRandom () * numledges);
	for (i=0 ; i<numledges ; i++)
	{
		p = ledges[(start + i) % numledges];
		VectorSubtract (p, r_origin, d);
		if (DotProduct (d, d) > 512 * 512)
			continue;
		f = NewFx (FX_DRIP, p, 1.5f);
		if (!f)
			return;
		f->washes = true;
		LiquidColor (CONTENTS_WATER, color);
		VectorScale (color, R_AirLight (p), f->color);
		f->size = 0.85f;
		f->color[3] = 0.75f;
		return;
	}
}

// Use the highest mark from the same immersion that supplies the drips.
// The weapon seen in first person follows the eye instead of the feet.
void R_ModelWet (int i, qboolean gun)
{
	float line = 1e6f, wet = 0;

	if (ENHANCED (r_liquids) && ENHANCED (r_wetrim) > 0)
	{
		if (gun && gunwet > 0)
			wet = 1 - (cl.time - gunwet) / DRIP_TIME;
		else if (!gun && i > cl.maxclients && i < MAX_EDICTS && wetliquid[i] == CONTENTS_WATER
			&& ENHANCED (r_splashes) && (wetin[i] || wetsince[i]))
		{
			line = cl_entities[i].origin[2] + (wetin[i] ? wetdeepest[i] : wetreach[i]);
			wet = wetin[i] ? 1 : 1 - (cl.time - wetsince[i]) / DRIP_TIME;
		}
	}
	GLSL_SetModelWet (wet > 0 && wet <= 1 ? wet : 0, line);
}

static qboolean IsBody (entity_t *ent)
{
	return ent->model->type == mod_alias && ent->model->radius > 20 && !Projectile (ent->model);
}

// the box of the frame a body's in, from its origin (not turned with it)
static void BodyBox (entity_t *ent, vec3_t mins, vec3_t maxs)
{
	aliashdr_t	*hdr = (aliashdr_t *)Mod_Extradata (ent->model);
	maliasframedesc_t	*fr;
	int			j;

	fr = &hdr->frames[ent->frame >= 0 && ent->frame < hdr->numframes ? ent->frame : 0];
	for (j=0 ; j<3 ; j++)
	{
		mins[j] = hdr->scale_origin[j] + hdr->scale[j] * fr->bboxmin.v[j];
		maxs[j] = hdr->scale_origin[j] + hdr->scale[j] * fr->bboxmax.v[j];
	}
}

// Taper the contact at both ends of the player hull. The moving body
// presses down on entry and unloads the surface as it rises out.
static float PlayerPressDepth (float feet, float head, float vz)
{
	float t = Within (0, fminf (feet, head) / 12, 1);
	float stroke = Within (-1, vz / 240, 1);
	return 8 * t * t * (3 - 2 * t) * (1 - 0.8f * stroke);
}

static void PressPlayer (vec3_t surface, float feet, float head, float vz, float width, int index)
{
	float depth = PlayerPressDepth (feet, head, vz);
	R_LiquidPress (surface, 0.16f * width * width * depth, width, -index);
}

// A player supplied as a hull by a native game, without a Quake entity.
void R_LiquidPlayerHull (const float *feet, float head, float width, float vz, int index)
{
	vec3_t lo, hi, surface;

	VectorCopy (feet, lo);
	VectorCopy (feet, hi);
	lo[2] += 0.5f;
	hi[2] = head - 0.5f;
	if (lo[2] >= hi[2] || Contents (lo) != CONTENTS_WATER || Contents (hi) != CONTENTS_EMPTY)
		return;
	Crossing (lo, hi, surface);
	PressPlayer (surface, surface[2] - lo[2], hi[2] - surface[2], vz, width, index);
}

// An animated body, a gib or a pickup still displaces the surface at rest.
static void PressEntity (entity_t *ent, int index)
{
	model_t	*m = ent->model;
	vec3_t	mins, maxs, lo, hi, surface;
	float	width, depth;
	int		bottom, top;

	if (ent->alpha == ENTALPHA_ZERO)
		return;
	if (m->type == mod_alias)
	{
		if (!IsBody (ent) && !(m->flags & (EF_GIB | EF_ZOMGIB | EF_ROTATE)) && strcmp (m->name, "progs/backpack.mdl"))
			return;
		if (index <= cl.maxclients)
		{
			// The player hull stays fixed as breathing and weapon poses change.
			mins[0] = mins[1] = -16;
			maxs[0] = maxs[1] = 16;
			mins[2] = -24;
			maxs[2] = 32;
		}
		else
			BodyBox (ent, mins, maxs);
	}
	else if (m->type == mod_brush && !strncmp (m->name, "maps/b_", 7))
	{
		// Ammo and health boxes use separate brush models.
		VectorCopy (m->mins, mins);
		VectorCopy (m->maxs, maxs);
	}
	else
		return;
	if (Rag_DeadStandsIn (index))
		return;

	VectorCopy (ent->origin, lo);
	if (m->type == mod_brush)
	{
		lo[0] += 0.5f * (mins[0] + maxs[0]);
		lo[1] += 0.5f * (mins[1] + maxs[1]);
	}
	VectorCopy (lo, hi);
	lo[2] += mins[2] + 0.5f;
	hi[2] += maxs[2] - 0.5f;
	if (lo[2] >= hi[2])
		return;
	bottom = Contents (lo);
	top = Contents (hi);
	if (!((IsLiquid (bottom) && top == CONTENTS_EMPTY) || (IsLiquid (top) && bottom == CONTENTS_EMPTY)))
		return;
	Crossing (lo, hi, surface);
	width = fminf (48, sqrtf (fmaxf (1, (maxs[0] - mins[0]) * (maxs[1] - mins[1]))));
	depth = fminf (0.25f * width, fabsf (surface[2] - (IsLiquid (bottom) ? lo[2] : hi[2])));
	if (index <= cl.maxclients && bottom == CONTENTS_WATER)
	{
		float vz = 0;
		if (lastvalid[index] && fxframetime > 0)
		{
			vec3_t delta;
			VectorSubtract (ent->origin, lastorg[index], delta);
			if (DotProduct (delta, delta) <= 128 * 128)
				vz = delta[2] / fxframetime;
		}
		PressPlayer (surface, surface[2] - lo[2], hi[2] - surface[2], vz, width, index);
		if (ENHANCED (r_shorefoam) && ENHANCED (r_liquids) && playercontacts < MAX_SCOREBOARD)
		{
			foamring_t *r = &foamrings[FOAM_RINGS + playercontacts++];
			float contact = fminf (surface[2] - lo[2], hi[2] - surface[2]);
			VectorCopy (surface, r->org);
			r->size = 9 + fminf (5, contact * 0.5f);
			r->strength = 0.20f * fminf (1, contact / 5);
		}
		return;
	}
	R_LiquidPress (surface, 0.16f * width * width * depth, width, -index);
	// An occasional capillary ripple where the ambient swell meets
	// an idle object. Limit these small contacts to the area near the viewer.
	if (bottom == CONTENTS_WATER && ENHANCED (r_waterwaves) > 0 && lastvalid[index]
		&& ent->origin[0] == lastorg[index][0] && ent->origin[1] == lastorg[index][1]
		&& WaterRandom () < fxframetime * 0.45f)
	{
		vec3_t d;
		VectorSubtract (surface, r_origin, d);
		if (DotProduct (d, d) < 320 * 320)
		{
			float angle = WaterRandom () * 2 * M_PI;
			surface[0] += cosf (angle) * width * 0.45f;
			surface[1] += sinf (angle) * width * 0.45f;
			surface[2] -= 1;
			if (Contents (surface) == CONTENTS_WATER)
			{
				surface[2] += 1;
				ContactRipple (surface, 0.65f * ENHANCED (r_waterwaves));
			}
		}
	}
}

static void Drips (int i, entity_t *ent, vec3_t vel, float frametime)
{
	fx_t	*f;
	vec3_t	p, c, mins, maxs;
	float	t, r, a, top, bottom, light;
	int		contents;

	t = cl.time - wetsince[i];
	if (t < 0 || t > DRIP_TIME || Rag_DeadStandsIn (i))
	{
		wetsince[i] = 0;
		return;
	}
	BodyBox (ent, mins, maxs);
	r = ((maxs[0] - mins[0]) + (maxs[1] - mins[1])) * 0.25 * 0.8;		// a little in from its outline
	dripsowed[i] += DRIP_RATE * (r / 13) * exp (-t / DRIP_DRAIN) * frametime;
	bottom = mins[2];
	top = fmin (wetreach[i], maxs[2]);
	if (top <= bottom)
		return;
	LiquidColor (wetliquid[i], c);
	for ( ; dripsowed[i] >= 1 ; dripsowed[i] -= 1)
	{
		a = Random () * 2 * M_PI;
		p[0] = ent->origin[0] + cos (a) * r;
		p[1] = ent->origin[1] + sin (a) * r;
		p[2] = ent->origin[2] + bottom + (top - bottom) * Random ();
		contents = Contents (p);
		if (IsLiquid (contents) || contents == CONTENTS_SOLID)
			continue;		// still in, or in a wall
		f = NewFx (FX_DRIP, p, 1.5);
		if (!f)
			break;
		f->washes = wetliquid[i] == CONTENTS_WATER;
		f->vel[0] = vel[0] * 0.6 + Crandom () * 8;
		f->vel[1] = vel[1] * 0.6 + Crandom () * 8;
		f->vel[2] = vel[2] * 0.3 - Random () * 10;
		f->size = 0.6 + Random () * 0.4;
		light = R_AirLight (p);		// on the body, lit as it is
		VectorScale (c, light, f->color);
		f->color[3] = 0.85;
		f->fade = 0.2;
	}
}

// models that trail bubbles under a liquid
// Quake II's and III's, by their models
float R_MissileDamage (model_t *m)
{
	static const struct {const char *name; float damage;} missiles[] =
	{
		{"q3:missile:8", 20}, {"q3:missile:", 100},
		{"objects/laser/", 15}, {"objects/rocket/", 120}, {"objects/grenade", 120}, {"sprites/s_bfg1", 200}
	};
	int		i;

	for (i=0 ; i<(int)(sizeof(missiles)/sizeof(missiles[0])) ; i++)
		if (strstr (m->name, missiles[i].name))
			return missiles[i].damage;
	return 0;
}

static qboolean Projectile (model_t *m)
{
	return R_MissileDamage (m) || strstr (m->name, "spike") || strstr (m->name, "missile") || strstr (m->name, "grenade")
		|| strstr (m->name, "lavaball") || strstr (m->name, "laser") || strstr (m->name, "w_spike")
		|| strstr (m->name, "v_spike");
}

// those that fly as they're driven, not falling: all but a grenade and a
// lavaball (a map's fireball leaps out of lava and falls back; Chthon's
// fly no faster than a hard landing, so splash as they did)
static qboolean Flies (model_t *m)
{
	return Projectile (m) && !strstr (m->name, "grenade") && !strstr (m->name, "lavaball") && !strstr (m->name, "q3:missile:4");
}

/*
===============
Wade

Something moving through a liquid at vel, its origin at org and its top
top over it.  Wading, or swimming at the surface, it pushes a wave ahead
of it (R_LiquidPush) and stirs the surface at each stride, and running
throws up a little spray; a body swimming under it pushes the surface
too, the less the deeper its top is, and from more than WADE_DEEPEST
down not at all (what's smaller than a body only as it breaks the
surface).  laststride: when its last stride was
===============
*/
#define	WADE_DEEPEST	64		// as far under the surface as a body's top moves it

static void Wade (vec3_t org, float top, vec3_t vel, qboolean body, qboolean player, float scale, float frametime, float *laststride)
{
	vec3_t	feet, surface;
	float	speed, depth;

	speed = sqrt (vel[0]*vel[0] + vel[1]*vel[1]);
	if (speed <= 30 || frametime <= 0)
		return;
	VectorCopy (org, feet);
	feet[2] -= 20;
	if (!IsLiquid (Contents (feet)) || !SurfaceAbove (feet, 20 + top + (body ? WADE_DEEPEST : 0), surface))
		return;
	depth = surface[2] - (org[2] + top);		// below 0: it breaks the surface
	surface[0] = org[0];
	surface[1] = org[1];
	R_LiquidPush (surface, vel, 16 * scale, depth, frametime);
	if (depth >= 16 || cl.time - *laststride < 0.35 - (speed > 200 ? 0.15 : 0))
		return;
	if (body && Contents (feet) == CONTENTS_WATER)
		SwimWake (surface, vel, speed, depth, scale);
	*laststride = cl.time;
	if (depth > 0)
		return;
	surface[0] += vel[0] * 0.05;
	surface[1] += vel[1] * 0.05;
	R_LiquidDisturb (surface, -(1.5 + speed / 320 * 3) * scale, 8 * scale, 0.05);
	if (speed > 250 && (!player || Contents (feet) != CONTENTS_WATER) && (rand () & 1))
		Splash (surface, Contents (feet), 0.15, 1, SPLASH_STRUCK);
}

#define	ROCKET_STRENGTH	(1000 / 600.0f)		// Quake's, by its speed

static void EntityCrossings (float frametime)
{
	entity_t	*ent;
	vec3_t		move, cross, p, vel, bmins, bmaxs;
	float		dist, speed, strength, s, into, fall, grow, damage;
	int			i, c0, c1, n;
	qboolean	large;

	for (i=1, ent=cl_entities+1 ; i<cl.num_entities && i<MAX_EDICTS ; i++, ent++)
	{
		if (ent->model && ent->msgtime == cl.mtime[0])
			PressEntity (ent, i);
		if (!ent->model || ent->model->type == mod_brush || ent->msgtime != cl.mtime[0])
		{
			lastvalid[i] = false;
			splashheld[i] = false;
			wetsince[i] = 0;
			wetin[i] = false;
			continue;
		}
		if (!lastvalid[i])
		{
			VectorCopy (ent->origin, lastorg[i]);
			lastvalid[i] = true;
			continue;
		}

		VectorSubtract (ent->origin, lastorg[i], move);
		dist = Length (move);
		vel[0] = vel[1] = vel[2] = 0;
		if (dist < 400 && frametime > 0)
			VectorScale (move, 1 / frametime, vel);
		// a body in water or slime, over its middle or only wading: how
		// far up it the liquid comes; and coming out, it drips (Drips)
		if (i > cl.maxclients && IsBody (ent) && (c1 = Contents (ent->origin)) != CONTENTS_SOLID)
		{
			BodyBox (ent, bmins, bmaxs);
			strength = bmaxs[2];	// its top, over its origin
			s = -bmins[2] - 1;		// its feet, under it
			n = c1;
			if (IsLiquid (c1))
				s = SurfaceAbove (ent->origin, strength, cross) ? cross[2] - ent->origin[2] : strength;
			else
			{
				VectorCopy (ent->origin, p);
				p[2] -= s;
				n = Contents (p);
				if (IsLiquid (n) && SurfaceAbove (p, s, cross))
					s = cross[2] - ent->origin[2];
				else
					n = CONTENTS_EMPTY;
			}
			if (IsLiquid (n) && n != CONTENTS_LAVA)
			{
				if (!wetin[i] || s > wetdeepest[i])
					wetdeepest[i] = s;
				wetin[i] = true;
				wetsince[i] = 0;
				wetliquid[i] = n;
			}
			else if (!IsLiquid (n) && wetin[i])
			{
				wetin[i] = false;
				wetsince[i] = cl.time;
				wetreach[i] = wetdeepest[i];
				dripsowed[i] = 0;
			}
		}

		VectorSubtract (ent->origin, splashat[i], p);
		if (DotProduct (p, p) > SPLASH_CLEAR * SPLASH_CLEAR)
			splashheld[i] = false;
		if (dist > 0.01 && dist < 400)
		{
			c0 = Contents (lastorg[i]);
			c1 = Contents (ent->origin);
			if (IsLiquid (c0) != IsLiquid (c1) && c0 != CONTENTS_SOLID && c1 != CONTENTS_SOLID
				&& cl.time - lastsplash[i] > 0.3 && !splashheld[i])
			{
				Crossing (lastorg[i], ent->origin, cross);
				speed = dist / (frametime > 0.001 ? frametime : 0.001);
				strength = speed / 600;
				damage = R_MissileDamage (ent->model);
				if (damage && Flies (ent->model))
					strength = ROCKET_STRENGTH * sqrtf (damage / DAMAGE_BLAST);		// not all of what's fast is heavy
				else if (!damage && ent->model->radius > 20)
					strength *= 1.6;		// a body, not a nail
				if (strength < 0.15)
					strength = 0.15;
				// what falls in, by how far it fell; a body drawn as a
				// ragdoll by its ragdoll's parts going in (R_LiquidEnter)
				into = -move[2] / (frametime > 0.001 ? frametime : 0.001);
				fall = 1;
				if (IsLiquid (c1) && !Flies (ent->model) && !Rag_DeadStandsIn (i))
					fall = FallOf (into, IsBody (ent) ? FALL_BODY : 2 * ent->model->radius);
				if (R_QuadShot (i, ent))
					fall *= strstr (ent->model->name, "q3:missile:") ? 3 : QUAD_FALL;
				grow = sqrtf (fall);
				if (!IsLiquid (c1) && Projectile (ent->model))
				{
					VectorScale (move, 1 / dist, p);
					SplashAlong (cross, c0, strength, fall, SPLASH_OUT, p, 1);
				}
				else if (i <= cl.maxclients && c0 == CONTENTS_WATER && c1 == CONTENTS_EMPTY
					&& into < -10 && !Rag_DeadStandsIn (i))
					Splash (cross, c0, strength, fall, SPLASH_SURFACE);
				else if (c1 == CONTENTS_WATER && into > 0 && IsBody (ent) && !Rag_DeadStandsIn (i))
				{
					// Widen the displaced patch on hard entries without
					// increasing the number of drops or the maximum wave.
					float size = fmaxf (1, ent->model->radius / 48);
					float impact = Within (0, (into - FALL_HARD) / (float)(FALL_HURTS - FALL_HARD), 1);
					// Carry horizontal momentum into the spray, preserving lift.
					VectorScale (move, 1 / dist, p);
					p[2] = 0;
					SplashAlong (cross, c1, strength, fall, SPLASH_BODY, p,
						fminf (1.8f, size + 0.25f * impact));
				}
				else
					Splash (cross, IsLiquid (c1) ? c1 : c0, strength, fall, IsLiquid (c1) ? SPLASH_IN : SPLASH_OUT);
				lastsplash[i] = cl.time;
				VectorCopy (cross, splashat[i]);
				splashheld[i] = true;
				// a player's own are QuakeC's, and a ragdoll's splash its own
				if (i > cl.maxclients && ent->model->type == mod_alias && !Rag_DeadStandsIn (i))
					SplashSound (cross, IsLiquid (c1) ? c1 : c0, HeardAs (ent->model),
						fabs (move[2]) / (frametime > 0.001 ? frametime : 0.001));
				if (IsLiquid (c1) && !(ent->model->flags & EF_ROTATE))
				{	// into lava or slime: a rocket, a grenade or a body throws
					// a lot of it, a nail or a gib less; an item (a dead
					// player's backpack) none
					LiquidColor (c1, p);
					large = damage ? damage >= SMALL_DAMAGE : Projectile (ent->model) && (strstr (ent->model->name, "missile")
						|| strstr (ent->model->name, "grenade") || strstr (ent->model->name, "lavaball"));
					if (Projectile (ent->model))
						s = large ? 1 : 0.4f;
					else
						s = ent->model->radius > 20 ? 1 : 0.4f;
					R_MarkSpatter (cross, c1, s * grow, p);

					// lava smokes where it went in, and a shot sets it
					// boiling; a body drawn as a ragdoll smokes where the
					// ragdoll goes in (R_LiquidEnter)
					if (c1 == CONTENTS_LAVA && !Rag_DeadStandsIn (i))
					{
						into = fabs (into);
						if (Projectile (ent->model))
							LavaEntry (cross, (large ? 2 : 1) * grow, large, true);
						else if (IsBody (ent))
						{
							BodyBox (ent, bmins, bmaxs);
							LavaEntry (cross, BodySmoke (into, bmaxs[0] - bmins[0]) * grow, true, false);
						}
						else if (into >= SLOWEST_GIB_SPLASH)
							LavaEntry (cross, grow, false, false);
					}
				}
			}

			// wading or swimming, as the player does (PlayerInLiquid)
			if (i != CL_ViewBody () && ent->model->type == mod_alias && !Projectile (ent->model) && frametime > 0)
			{
				qboolean body = IsBody (ent);
				float scale = 1;
				if (body)
				{
					BodyBox (ent, bmins, bmaxs);
					scale = fminf (2, fmaxf (1, (bmaxs[0] - bmins[0] + bmaxs[1] - bmins[1]) / 88));
				}
				else
					bmaxs[2] = 12;
				Wade (ent->origin, bmaxs[2], vel, body, i <= cl.maxclients, scale, frametime, &lastwading[i]);
			}

			// under a liquid, what's shot leaves bubbles behind it
			if (IsLiquid (c1) && c1 != CONTENTS_LAVA && Projectile (ent->model)
				&& !(c1 == CONTENTS_WATER && ENHANCED (r_liquids) && (ent->model->flags & EF_ROCKET)))
			{
				n = dist / 10;
				if (n > 8)
					n = 8;
				for (s=0 ; s<n ; s++)
				{
					VectorMA (lastorg[i], (s + Random ()) / n, move, p);
					if (IsLiquid (Contents (p)))
						Bubble (p, 0.9, LightAt (p));
				}
			}
		}
		if (wetsince[i])
			Drips (i, ent, vel, frametime);
		VectorCopy (ent->origin, lastorg[i]);
	}
}

// the player wading or swimming (Wade), by the velocity the server gives
// rather than how far the body's moved; under the surface, breathes out
static void PlayerInLiquid (float frametime)
{
	entity_t	*ent;
	vec3_t		p, mins, maxs;
	int			i, n;

	if (CL_ViewBody () <= 0 || CL_ViewBody () >= MAX_EDICTS)
		return;
	ent = &cl_entities[CL_ViewBody ()];

	if (ent->model && IsBody (ent))
		BodyBox (ent, mins, maxs);
	else
		maxs[2] = 32;		// the player's box
	Wade (ent->origin, maxs[2], cl.velocity, true, true, 1, frametime, &lastwade);

	if (IsLiquid (R_LiquidMedium (r_viewcontents)) && R_LiquidMedium (r_viewcontents) != CONTENTS_LAVA)
	{
		if (cl.time > nextbreath)
		{
			n = 3 + (rand () & 3);
			for (i=0 ; i<n ; i++)
			{
				VectorMA (r_origin, 20, vpn, p);
				VectorMA (p, -8 - Random () * 4, vup, p);
				VectorMA (p, Crandom () * 3, vright, p);
				if (IsLiquid (Contents (p)))
					Bubble (p, 0.5, LightAt (p));
			}
			nextbreath = cl.time + 1.5 + Random () * 1.5;
		}
	}
	else
		nextbreath = cl.time + 0.5;
}

/*
===============
LivingInLiquid

A player alive in lava or slime.  Lava sears them where they break its
surface, in the second or two it leaves them, as it does a body lying in
it (R_LiquidEating); not once they're under it, where none of it would be
seen.  Slime is an acid, and fizzes at their feet, wading or swimming: a
burst of bubbles every BODY_FIZZ_GAP seconds, breaking at the top
===============
*/
#define	BODY_FIZZ_GAP	0.12	// seconds
#define	PLAYER_WIDTH	32		// a player's box, across

static double	nextfizz[MAX_SCOREBOARD + 1];

// alive: no dead body standing in (a living rig is still alive), not in
// its death frames, and for the one seen through, by the health the
// server gives
static qboolean Living (int i, entity_t *ent)
{
	aliashdr_t	*hdr = (aliashdr_t *)Mod_Extradata (ent->model);
	char		*name;

	if (Rag_DeadStandsIn (i))
		return false;
	if (i == CL_ViewBody ())
		return cl.stats[STAT_HEALTH] > 0;
	if (ent->frame < 0 || ent->frame >= hdr->numframes)
		return true;
	name = hdr->frames[ent->frame].name;
	return Q_strncasecmp (name, "death", 5) && Q_strncasecmp (name, "axdeth", 6);
}

static void LivingInLiquid (float frametime)
{
	entity_t	*ent;
	vec3_t		feet, top, mins, maxs;
	int			i, c;

	for (i=1 ; i<=cl.maxclients && i<=MAX_SCOREBOARD && i<MAX_EDICTS ; i++)
	{
		ent = &cl_entities[i];
		if (!ent->model || ent->model->type != mod_alias || ent->msgtime != cl.mtime[0]
			|| !IsBody (ent) || !Living (i, ent))
		{
			nextfizz[i] = 0;
			continue;
		}
		BodyBox (ent, mins, maxs);
		VectorCopy (ent->origin, feet);
		feet[2] += mins[2] + 1;
		c = Contents (feet);

		if (c != CONTENTS_SLIME)
			nextfizz[i] = 0;
		else if (cl.time >= nextfizz[i])
		{
			nextfizz[i] = cl.time + BODY_FIZZ_GAP;
			Burst (feet, c, 1, 1, BURST_NEAREST);
		}

		if (c == CONTENTS_LAVA && SurfaceAbove (feet, maxs[2] - mins[2], top)
			&& top[2] - feet[2] < PLAYER_WIDTH)
		{
			top[0] = ent->origin[0];
			top[1] = ent->origin[1];
			R_LiquidEating (top, c, 0, PLAYER_WIDTH, frametime);
		}
	}
}

/*
=============================================================================

WHAT LAVA AND SLIME EAT OF QUAKEC'S PIECES

The gibs and heads the game throws (models with a trail of blood), where no
ragdoll stands in for them.  Lava burns them and slime eats them as they do
a body's pieces (gl_ragdoll.c), as fast: charred or stained (the model
shader's burn), smaller about their middle and at last gone, and smoking or
fizzing while they break the surface (R_LiquidEating).  A head QuakeC
copies to the body queue as its player comes back keeps what was done to
it.  A piece out of sight is followed still; its entity starts afresh
when it seems to hold a new piece (it jumps, or it's seen elsewhere after
long enough out of sight).

=============================================================================
*/

#define	EAT_LAVA	0.2		// of a piece a second, as of a body
#define	EAT_SLIME	0.12
#define	EAT_CARRY	1		// seconds a piece gone is kept for a copy of it to take up
#define	EAT_REUSED	0.5		// seconds out of sight after which its entity may be a new one
#define	EAT_FORGET	30		// seconds out of sight after which it's let go
#define	EAT_LOST	8

typedef struct
{
	model_t		*model;		// what it is (none: not followed)
	float		burn;		// how far it's eaten, 0 to 1
	int			contents;	// by which
	float		line;		// the liquid's height where it was last in it
	vec3_t		at;			// its origin where last seen
	double		seen;		// cl.time
} eaten_t;

static eaten_t	eaten[MAX_EDICTS];
static eaten_t	eatenlost[EAT_LOST];		// gone, a moment, for a copy to take up
static int		eatenlostnext;

static qboolean Piece (entity_t *ent)
{
	return ent->model && ent->model->type == mod_alias && (ent->model->flags & EF_GIB);
}

// as it's drawn: how far lava or slime has eaten it, at which height and
// by which; 0 for none
float R_PieceEaten (int entnum, float *line, int *contents)
{
	eaten_t	*e;

	if (entnum <= 0 || entnum >= MAX_EDICTS || !ENHANCED (r_liquids))
		return 0;
	e = &eaten[entnum];
	if (!e->model || e->model != cl_entities[entnum].model)
		return 0;
	*line = e->line;
	*contents = e->contents;
	return e->burn;
}

qboolean R_PieceGone (int entnum)
{
	float	line;
	int		contents;

	return R_PieceEaten (entnum, &line, &contents) >= 1;
}

static void EatenPieces (float frametime)
{
	eaten_t		*e, *l;
	entity_t	*ent;
	vec3_t		mins, maxs, mid, low, top, d;
	float		size, height, rate;
	int			i, j, c;
	qboolean	present, middle;

	if (!ENHANCED (r_liquids))
		return;

	// those gone, or turned into something else: kept a moment for a copy
	for (i=1 ; i<cl.num_entities && i<MAX_EDICTS ; i++)
	{
		e = &eaten[i];
		ent = &cl_entities[i];
		if (!e->model)
			continue;
		present = ent->model && ent->msgtime == cl.mtime[0];
		if (!present)
		{
			if (cl.time - e->seen > EAT_FORGET || cl.time < e->seen)
				e->model = NULL;
			continue;
		}
		if (ent->model == e->model)
			continue;
		if (e->burn > 0)
		{
			eatenlost[eatenlostnext] = *e;
			eatenlostnext = (eatenlostnext + 1) % EAT_LOST;
		}
		e->model = NULL;
	}

	for (i=1 ; i<cl.num_entities && i<MAX_EDICTS ; i++)
	{
		e = &eaten[i];
		ent = &cl_entities[i];
		if (!Piece (ent) || ent->msgtime != cl.mtime[0])
			continue;
		// a new piece in an old one's entity: it jumped, as the client
		// judges a teleport; or it's elsewhere after long enough out of
		// sight; or, all eaten and so lying still, it moved at a bound (a
		// body queue's head, copied in where a player died)
		VectorSubtract (ent->origin, e->at, d);
		if (e->model && (fabsf (d[0]) > 100 || fabsf (d[1]) > 100 || fabsf (d[2]) > 100
			|| ((cl.time - e->seen > EAT_REUSED || e->burn >= 1) && DotProduct (d, d) > 16 * 16)))
			e->model = NULL;
		if (e->model && e->burn >= 1)
		{	// all gone already
			VectorCopy (ent->origin, e->at);
			e->seen = cl.time;
			continue;
		}
		if (Rag_DeadStandsIn (i))
		{	// its ragdoll's pieces are eaten instead
			e->model = NULL;
			continue;
		}
		if (!e->model)
		{
			memset (e, 0, sizeof(*e));
			e->model = ent->model;
			// a copy of one just gone takes up what was done to it
			for (j=0, l=eatenlost ; j<EAT_LOST ; j++, l++)
			{
				VectorSubtract (ent->origin, l->at, d);
				if (l->model == ent->model && cl.time - l->seen <= EAT_CARRY && cl.time >= l->seen
					&& DotProduct (d, d) <= 8 * 8)
				{
					*e = *l;
					l->model = NULL;
					break;
				}
			}
		}
		VectorCopy (ent->origin, e->at);
		e->seen = cl.time;

		// in it, by its middle or its underside
		BodyBox (ent, mins, maxs);
		VectorAdd (mins, maxs, mid);
		VectorMA (ent->origin, 0.5f, mid, mid);
		size = (maxs[0] - mins[0] + maxs[1] - mins[1]) / 2;
		height = maxs[2] - mins[2];
		VectorCopy (mid, low);
		low[2] -= height / 2;
		c = Contents (mid);
		middle = c == CONTENTS_LAVA || c == CONTENTS_SLIME;
		if (!middle)
			c = Contents (low);
		if (c != CONTENTS_LAVA && c != CONTENTS_SLIME)
			continue;

		rate = c == CONTENTS_LAVA ? EAT_LAVA : EAT_SLIME;
		e->burn = fminf (e->burn + rate * frametime, 1);
		e->contents = c;
		if (SurfaceAbove (middle ? mid : low, 64, top))
		{
			e->line = top[2];
			// breaking the surface, its middle not more than halfway
			// down itself: smoking or fizzing
			if (!middle || top[2] - mid[2] < height / 2)
			{
				top[0] = mid[0];
				top[1] = mid[1];
				R_LiquidEating (top, c, e->burn, size, frametime);
			}
		}
		else
			e->line = mid[2] + 64;		// deep under: all of it
	}
}

/*
=============================================================================

QUAKEC'S BUBBLES

A drowning player's breath, a death's bubbles and a map's air_bubbles
are entities with a sprite (progs/s_bubble.spr) that QuakeC moves with
nothing to stop them at the surface: they rise on out of the water and
bob in the air for seconds.  With the liquids on, the sprite isn't
drawn: each is one of the bubbles here instead, which rises to the top
and breaks there with a little fizz, a ring, a drop or two from the
larger and a quiet hiss.  Picked out by its model, so as well in a demo
or on a server elsewhere.

=============================================================================
*/

#define	BUBBLE_NEAREST	32		// none starts nearer the eye, where one would fill much of the view
#define	FIZZ_VOLUME		0.22	// Quake's sizzle, quieter
#define	FIZZ_PITCH		1.8		// and higher, as a froth of small pops
#define	FIZZ_SOUND_GAP	0.2		// seconds between those heard, for a stream of them

static const float	quakebubblesizes[4] = {0.6, 0.9, 1.2, 1.6};
static qboolean	quakebubblestarted[MAX_EDICTS];	// this life's bubble
static double	lastfizz;

/*
===============
R_LiquidQuakeBubble

An entity being shown, before its forcelink is cleared: whether it's
QuakeC's bubble, to be left out.  Once in each of its lives (a life
starts when it wasn't in the message before, or was something else) it
starts one bubble where it is, in water or slime; none in the air, or in
lava, which has none.  Near the eye, or with none free, it tries again
on a later frame
===============
*/
qboolean R_LiquidQuakeBubble (int entnum, entity_t *ent)
{
	vec3_t	d;
	fx_t	*f;
	int		contents, size;

	if (entnum < 0 || entnum >= MAX_EDICTS)
		return false;
	if (!ent->model || ent->model->type != mod_sprite || strcmp (ent->model->name, "progs/s_bubble.spr"))
	{
		quakebubblestarted[entnum] = false;
		return false;
	}
	if (ent->forcelink)
		quakebubblestarted[entnum] = false;
	if (!ENHANCED (r_liquids) || !cl.worldmodel)
		return false;
	if (quakebubblestarted[entnum] || !ENHANCED (r_splashes))
		return true;

	contents = Contents (ent->origin);
	if (!IsLiquid (contents) || contents == CONTENTS_LAVA)
	{
		quakebubblestarted[entnum] = true;
		return true;
	}
	VectorSubtract (ent->origin, r_origin, d);
	if (DotProduct (d, d) < BUBBLE_NEAREST * BUBBLE_NEAREST)
		return true;
	size = Random () * 3.999;
	f = Bubble (ent->origin, quakebubblesizes[size], LightAt (ent->origin));
	if (!f)
		return true;
	f->fizz = size > 1 ? size : 1;
	quakebubblestarted[entnum] = true;
	return true;
}

// A bubble breaking out at the top throws drops. The first of a burst
// also rings the surface and can be heard.
static void Fizz (fx_t *b, vec3_t from)
{
	vec3_t	at, c;
	fx_t	*f;
	float		light, pitch, way;
	int			i, liquid;
	qboolean	lava, first = !b->hushed;

	liquid = Contents (from);
	if (!IsLiquid (liquid))
		return;
	Crossing (from, b->org, at);
	way = OpenWay (at);
	lava = liquid == CONTENTS_LAVA;
	if (first)
	{
		if (b->burst)
			for (f=activefx ; f ; f=f->next)
				if (f->burst == b->burst)
					f->hushed = true;
		R_LiquidDisturb (at, lava ? -0.4f : -0.25f, 4, 0.04);
		LiquidFoam (at, liquid, 3 + b->size * 2, 0.55f);
	}
	light = lava ? 1 : R_AirLight (at);
	LiquidColor (liquid, c);
	for (i=1 ; i<b->fizz ; i++)
	{
		f = NewFx (lava ? FX_EMBER : FX_DROP, at, 1.5);
		if (!f)
			break;
		f->washes = liquid == CONTENTS_WATER;
		f->org[2] += way;
		f->vel[0] = Crandom () * 12;
		f->vel[1] = Crandom () * 12;
		f->vel[2] = (45 + Random () * 30) * way;
		f->size = 0.5 + Random () * 0.4;
		VectorScale (c, light, f->color);
		f->color[3] = 0.8;
		f->fade = 0.3;
	}

	if (!first || !SplashSounds () || (realtime - lastfizz < FIZZ_SOUND_GAP && realtime >= lastfizz))
		return;
	if (!sizzlesfx)
		sizzlesfx = S_PrecacheSound ("player/inlava.wav");
	if (!sizzlesfx)
		return;		// no sound
	lastfizz = realtime;
	soundseed = soundseed * 1664525 + 1013904223;
	pitch = FIZZ_PITCH * (0.96f + 0.08f * (soundseed >> 8) / (float)(1 << 24));
	at[2] += 4 * way;	// heard on the air's side
	S_StartSoundPitched (0, 0, sizzlesfx, at, FIZZ_VOLUME, 1, pitch, false);
}

// Split once, conserving volume and sharing the blast impulse.
// NewFx prepends the child so its first move is next frame.
static void SplitBubble (fx_t *f)
{
	fx_t *child = NewFx (FX_BUBBLE, f->org, f->die - cl.time);
	f->ramp = 0;
	if (!child)
		return;
	f->size *= 0.7937005f;  // cube root of one half
	f->vel[2] *= 0.9f;
	child->size = f->size;
	child->medium = f->medium;
	child->inliquid = true;
	child->vel[2] = f->vel[2] * 0.9f;
	VectorCopy (f->impulse, child->impulse);
	// Equal and opposite impulses along a different axis for each split.
	child->impulse[0] += 12 * cosf (f->seed);
	child->impulse[1] += 12 * sinf (f->seed);
	f->impulse[0] = 2 * f->impulse[0] - child->impulse[0];
	f->impulse[1] = 2 * f->impulse[1] - child->impulse[1];
	memcpy (child->color, f->color, sizeof (f->color));
	child->relight = f->relight;
}

static void MoveFx (float frametime, double previousTime)
{
	fx_t		*f, **prev;
	float		grav, fall;
	vec3_t		previous;
	int			contents, washes = 0;

	grav = sv_gravity.value * 0.8 * frametime;
	for (prev=&activefx, f=activefx ; f ; f=*prev)
	{
		if (f->die < cl.time || f->color[3] <= 0)
		{
			*prev = f->next;
			f->next = freefx;
			freefx = f;
			continue;
		}

		switch (f->type)
		{
		case FX_WATERFLASH:
			// Evaluate expansion and decay by age when drawn.
			prev = &f->next;
			continue;
		case FX_SHEET:
			f->ramp -= grav;
			f->org[2] += (f->ramp + 0.5f * grav) * frametime;
			if (f->ramp < 0 && f->org[2] <= f->impulse[2])
				f->die = 0;
			break;
		case FX_DROP:
		case FX_EMBER:
		case FX_DRIP:
			f->vel[2] -= grav;
			break;
		case FX_SPRAY:
		case FX_STEAM:
			VectorScale (f->vel, 1 - 2 * frametime, f->vel);
			break;
		case FX_BLOOD:		// spreads, and slows in the liquid
			VectorScale (f->vel, 1 - 1.5 * frametime, f->vel);
			break;
		case FX_RISINGEMBER:	// hot: rises, wavering
			f->vel[0] += sin (cl.time * 5 + f->seed) * 30 * frametime;
			f->vel[1] += cos (cl.time * 4 + f->seed) * 30 * frametime;
			break;
		case FX_SEDIMENT:
			f->vel[0] = 2 * sin (cl.time * 0.6 + f->seed);
			f->vel[1] = 2 * cos (cl.time * 0.5 + f->seed);
			break;
		case FX_BUBBLE:
			VectorCopy (f->org, previous);
			if (f->ramp && cl.time >= f->ramp)
				SplitBubble (f);
			f->vel[0] = sin (cl.time * 7 + f->seed) * 10;
			f->vel[1] = cos (cl.time * 6 + f->seed * 1.3) * 10;
			break;
		case FX_SOOT:		// wanders as the air over something hot moves, slowing as it cools
			f->vel[0] += sin (cl.time * 1.7 + f->org[1] * 0.05) * 16 * frametime;
			f->vel[1] += cos (cl.time * 1.3 + f->org[0] * 0.05) * 16 * frametime;
			f->vel[2] -= f->vel[2] * fminf (frametime * 0.6, 1);
			f->ramp += SOOT_COOLING * frametime;
			if (f->ramp < SOOT_RAMP)
				SootColour (f);
			else
				f->die = 0;
			break;
		}
		if ((f->type == FX_SEDIMENT || f->type == FX_BUBBLE) && R_LiquidMedium (f->medium) == CONTENTS_WATER)
		{
			vec3_t flow;
			R_LocalCurrent (f->org, f->medium, true, flow);
			VectorAdd (flow, f->impulse, flow);
			VectorMA (f->org, frametime, flow, f->org);
			VectorScale (f->impulse, 1 / (1 + 6 * frametime), f->impulse);
		}
		VectorMA (f->org, frametime, f->vel, f->org);
		f->size += f->grow * frametime;
		f->color[3] -= f->fade * frametime;

		f->medium = World_PointContents (cl.worldmodel, f->org);
		contents = R_LiquidMedium (f->medium);
		if (f->type == FX_BUBBLE)
		{
			if (contents == CONTENTS_WATER)
				PushInWater (previous, f->org, previousTime, f->impulse);
			if (IsLiquid (contents) && cl.time >= f->relight)
				BubbleShade (f, contents, contents == CONTENTS_LAVA ? 1 : LightAt (f->org));
			else if (f->inliquid && contents == CONTENTS_EMPTY)
			{
				if (f->fizz)
					Fizz (f, previous);
				else if (Contents (previous) == CONTENTS_WATER)
				{
					if (f->size >= 1 || WaterRandom () < 0.35f)
					{
						vec3_t at;
						Crossing (previous, f->org, at);
						ContactRipple (at, fminf (1, 0.65f * f->size));
					}
				}
				else if (Random () < 0.35f)
					R_LiquidDisturb (f->org, -0.12f, 3, 0.03);
			}
		}
		if ((f->type == FX_DRIP || f->type == FX_DROP) && !f->inliquid && IsLiquid (contents)
			&& contents != CONTENTS_LAVA && f->vel[2] < 0 && (f->type == FX_DRIP || Random () < 0.5))
		{	// falling back in, the harder the higher it fell from
			vec3_t at, from;
			fall = Fall (-f->vel[2]);
			if (f->type == FX_DRIP && contents == CONTENTS_WATER)
			{
				VectorMA (f->org, -frametime, f->vel, from);
				Crossing (from, f->org, at);
				ContactRipple (at, fminf (1, -f->vel[2] / FALL_HARD));
			}
			else
				R_LiquidDisturb (f->org, -0.15 * fall, 2 * sqrtf (fall), 0.02);
		}
		if (contents == CONTENTS_SOLID && f->washes && washes < 8)
		{
			VectorMA (f->org, -frametime, f->vel, previous);
			R_WashBlood (previous, f->org);
			washes++;
		}
		f->inliquid = IsLiquid (contents);
		if (contents == CONTENTS_SOLID
			|| (f->type == FX_SEDIMENT && contents != CONTENTS_WATER)
			|| (f->type == FX_BUBBLE && !f->inliquid)		// out at the surface
			|| ((f->type == FX_DROP || f->type == FX_EMBER || f->type == FX_DRIP) && f->inliquid && f->vel[2] < 0)	// fallen back in
			|| ((f->type == FX_RISINGEMBER || f->type == FX_STEAM || f->type == FX_SOOT) && f->inliquid))
			f->die = 0;

		prev = &f->next;
	}
}

// Spawn in world space around the swimmer. Keep the budget independent
// of frame rate and fade both ends of each mote's life.
static float sedimentbudget;

static void Sediment (float dt)
{
	vec3_t p;
	fx_t *f;
	float light;
	int j;

	if (R_LiquidMedium (r_viewcontents) != CONTENTS_WATER)
		return;
	sedimentbudget += 64 * dt;
	while (sedimentbudget >= 1)
	{
		sedimentbudget -= 1;
		for (j=0 ; j<3 ; j++)
			p[j] = r_origin[j] + 100 * Crandom () + 60 * vpn[j];
		if (Contents (p) != CONTENTS_WATER)
			continue;
		light = R_AirLight (p);
		f = NewFx (FX_SEDIMENT, p, 3.5f);
		if (!f)
		{
			sedimentbudget = 0;
			return;
		}
		f->size = 0.28f + Random () * 0.32f;
		f->vel[2] = -0.6f - Random ();
		f->color[0] = f->color[1] = f->color[2] = 0.82f;
		f->color[3] = 0.18f * light;
	}
}

/*
===============
R_LiquidFxFrame

Once a frame, before anything's drawn
===============
*/
void R_LiquidFxFrame (void)
{
	static double	lasttime;
	double		previousTime = lasttime;
	float			frametime;

	frametime = cl.time - lasttime;
	lasttime = cl.time;
	if (frametime < 0 || frametime > 0.1)
		frametime = 0;
	fxframetime = frametime;
	if (!cl.worldmodel || frametime == 0)
		return;

	if (R_LiquidMedium (r_viewcontents) == CONTENTS_WATER)
		gunwet = cl.time;
	else if (R_LiquidMedium (r_viewcontents) != CONTENTS_EMPTY || cl.time < gunwet)
		gunwet = 0;
	burstbubbles = 0;
	playercontacts = 0;
	if (ENHANCED (r_splashes))
	{
		EntityCrossings (frametime);
		PlayerInLiquid (frametime);
		LivingInLiquid (frametime);
		Sediment (frametime);
		if (ENHANCED (r_liquids))
			LedgeDrip ();
	}
	EatenPieces (frametime);
	MoveFx (frametime, previousTime);
}

/*
===============
R_LiquidFxDraw

The sprites in a liquid, or those out of one.  fog (colour, then how
quickly it swallows them) fades them into the murk with distance, for
those around an eye under the surface; fog[3] 0 for none.
===============
*/
// how each kind is drawn: 0 a bubble, 1 soft and blended, 2 soft and
// added (it glows)
static int DrawPass (int type)
{
	if (type == FX_BUBBLE)
		return 0;
	if (type == FX_EMBER || type == FX_RISINGEMBER || type == FX_WATERFLASH)
		return 2;
	return 1;
}

// A flared skirt, broken at the rim. Both sides use the same soft
// texture and lighting as the airborne droplets in this batch.
static void DrawSheet (fx_t *f)
{
	vec3_t last[3], edge[3];
	float h = f->org[2] - f->impulse[2];
	int i, j;

	if (h <= 0 || !ENHANCED (r_liquids) || !ENHANCED (r_splashes))
		return;
	for (i=0 ; i<=12 ; i++)
	{
		float angle = i * (M_PI / 6) + f->seed;
		float x = cosf (angle), y = sinf (angle);
		float crest = 0.78f + 0.22f * sinf (angle * 5 + f->seed);
		for (j=0 ; j<3 ; j++)
		{
			float radius = f->size * (j == 0 ? 0.64f : j == 1 ? 0.74f : 1);
			edge[j][0] = f->org[0] + radius * x;
			edge[j][1] = f->org[1] + radius * y;
			edge[j][2] = f->impulse[2] + 0.1f + h * (j == 0 ? 0 : j == 1 ? 0.5f : crest);
		}
		if (i)
			for (j=0 ; j<2 ; j++)
			{
				glTexCoord2f (0.35f, 0.4f + 0.2f*j); glVertex3fv (last[j]);
				glTexCoord2f (0.65f, 0.4f + 0.2f*j); glVertex3fv (edge[j]);
				glTexCoord2f (0.65f, 0.6f + 0.2f*j); glVertex3fv (edge[j+1]);
				glTexCoord2f (0.35f, 0.6f + 0.2f*j); glVertex3fv (last[j+1]);
			}
		memcpy (last, edge, sizeof (last));
	}
}

void R_LiquidFxDraw (qboolean inliquid, float *fog)
{
	fx_t		*f;
	vec3_t		right, up, d;
	float		c[4], keep, s;
	qboolean	cull;
	int			pass;

	if (!activefx)
		return;

	glLoadMatrixf (r_world_matrix);
	GL_DisableMultitexture ();
	glEnable (GL_BLEND);
	glDepthMask (GL_FALSE);
	cull = glIsEnabled (GL_CULL_FACE);
	glDisable (GL_CULL_FACE);
	glTexEnvf (GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);

	for (pass=0 ; pass<3 ; pass++)
	{
		glBlendFunc (GL_SRC_ALPHA, pass == 2 ? GL_ONE : GL_ONE_MINUS_SRC_ALPHA);
		glBindTexture (GL_TEXTURE_2D, pass == 0 ? bubbletex : softtex);
		glBegin (GL_QUADS);
		for (f=activefx ; f ; f=f->next)
		{
			if (f->inliquid != inliquid || f->die < cl.time || DrawPass (f->type) != pass)
				continue;
			VectorCopy (f->color, c);
			c[3] = f->color[3];
			// A rocket can pass close to the eye. Fade its exhaust before
			// the nearest bubbles fill the view.
			if (f->type == FX_BUBBLE && f->fade > 0)
			{
				VectorSubtract (f->org, r_origin, d);
				c[3] *= fminf (1, DotProduct (d, d) / (32 * 32));
			}
			if (f->type == FX_SEDIMENT)
			{
				const float *rgb;
				float left = f->die - cl.time, energy;
				if (!fog || R_LiquidMedium (r_viewcontents) != CONTENTS_WATER || !ENHANCED (r_splashes))
					continue;
				rgb = R_WaterLightAt (f->org);
				if (rgb)
				{
					int channel;
					energy = 0.30f * rgb[0] + 0.59f * rgb[1] + 0.11f * rgb[2];
					c[3] += 0.24f * energy / (0.3f + energy);
					for (channel=0 ; channel<3 ; channel++)
						c[channel] += 0.2f * rgb[channel] / (1 + energy);
				}
				VectorSubtract (f->org, r_origin, d);
				c[3] *= fminf (1, fminf (left, 3.5f - left) * 2);
				c[3] *= fminf (1, DotProduct (d, d) / 625);
			}
			if (fog && fog[3] > 0)
			{
				VectorSubtract (f->org, r_origin, d);
				keep = exp (-Length (d) * fog[3]);
				if (f->type == FX_WATERFLASH)
					c[3] *= keep;	// additive light fades to zero in the murk
				else
				{
					c[0] = fog[0] + (c[0] - fog[0]) * keep;
					c[1] = fog[1] + (c[1] - fog[1]) * keep;
					c[2] = fog[2] + (c[2] - fog[2]) * keep;
				}
			}
			s = f->size;
			if (f->type == FX_WATERFLASH)
			{
				float left = (f->die - cl.time) / f->ramp;
				if (!ENHANCED (r_liquids) || !ENHANCED (r_splashes))
					continue;
				VectorSubtract (f->org, r_origin, d);
				s *= 2 - left;
				c[3] *= left * fminf (1, DotProduct (d, d) / (48 * 48));
			}
			else if (pass == 2)		// embers flicker as they cool
				c[3] *= 0.6 + 0.4 * sin (cl.time * 23 + f->seed);
			glColor4fv (c);
			if (f->type == FX_SHEET)
			{
				DrawSheet (f);
				continue;
			}
			VectorScale (vright, s, right);
			VectorScale (vup, s, up);
			glTexCoord2f (0, 0); glVertex3f (f->org[0] - right[0] - up[0], f->org[1] - right[1] - up[1], f->org[2] - right[2] - up[2]);
			glTexCoord2f (1, 0); glVertex3f (f->org[0] + right[0] - up[0], f->org[1] + right[1] - up[1], f->org[2] + right[2] - up[2]);
			glTexCoord2f (1, 1); glVertex3f (f->org[0] + right[0] + up[0], f->org[1] + right[1] + up[1], f->org[2] + right[2] + up[2]);
			glTexCoord2f (0, 1); glVertex3f (f->org[0] - right[0] + up[0], f->org[1] - right[1] + up[1], f->org[2] - right[2] + up[2]);
		}
		glEnd ();
	}

	glColor4f (1, 1, 1, 1);
	glBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	glTexEnvf (GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
	if (cull)
		glEnable (GL_CULL_FACE);
	glDepthMask (GL_TRUE);
	glDisable (GL_BLEND);
	currenttexture = -1;		// bound here behind GL_Bind's back
}

/*
===============
R_LiquidFxNewMap
===============
*/
void R_LiquidFxNewMap (void)
{
	int		i;

	nextshock = 0;
	freefx = fxs;
	activefx = NULL;
	for (i=0 ; i<MAX_FX-1 ; i++)
		fxs[i].next = &fxs[i+1];
	fxs[MAX_FX-1].next = NULL;
	FindLiquidFaces ();
	memset (foamrings, 0, sizeof(foamrings));
	playercontacts = 0;
	gunwet = 0;
	waterseed = 1;
	numledges = 0;
	nextdrip = 0;
	nextfoam = bubbleburst = 0;
	sedimentbudget = 0;
	memset (lastvalid, 0, sizeof(lastvalid));
	memset (lastwading, 0, sizeof(lastwading));
	memset (lastsplash, 0, sizeof(lastsplash));
	memset (splashheld, 0, sizeof(splashheld));
	memset (wetsince, 0, sizeof(wetsince));
	memset (wetin, 0, sizeof(wetin));
	memset (lastbeam, 0, sizeof(lastbeam));
	memset (lastbeamsound, 0, sizeof(lastbeamsound));
	memset (quakebubblestarted, 0, sizeof(quakebubblestarted));
	memset (nextfizz, 0, sizeof(nextfizz));
	memset (eaten, 0, sizeof(eaten));
	memset (eatenlost, 0, sizeof(eatenlost));
	lastwade = nextbreath = lastfizz = 0;
}

/*
===============
R_LiquidFxInit

The sprites' textures: a soft round one, and a bubble's bright rim
===============
*/
void R_LiquidFxInit (void)
{
	byte	soft[32][32][4], bubble[32][32][4];
	float	dx, dy, r, a;
	int		x, y;

	Cvar_RegisterVariable (&r_splashes);
	Cvar_RegisterVariable (&snd_splashes);

	for (y=0 ; y<32 ; y++)
		for (x=0 ; x<32 ; x++)
		{
			dx = (x + 0.5) / 16 - 1;
			dy = (y + 0.5) / 16 - 1;
			r = sqrt (dx*dx + dy*dy);
			a = r >= 1 ? 0 : (1 - r) * (1 - r);
			soft[y][x][0] = soft[y][x][1] = soft[y][x][2] = 255;
			soft[y][x][3] = a * 255;

			// a thin bright rim, a little milky inside, a glint up and left
			a = r >= 1 ? 0 : exp (-(r - 0.8) * (r - 0.8) * 60) * 0.9 + 0.15 * (1 - r);
			a += exp (-((dx + 0.35) * (dx + 0.35) + (dy - 0.35) * (dy - 0.35)) * 40) * 0.8;
			if (a > 1)
				a = 1;
			bubble[y][x][0] = bubble[y][x][1] = bubble[y][x][2] = 255;
			bubble[y][x][3] = r >= 1 ? 0 : a * 255;
		}

	// GLQuake names its textures by counting: a name from glGenTextures
	// could be given to a map's texture later
	softtex = texture_extension_number++;
	bubbletex = texture_extension_number++;
	glBindTexture (GL_TEXTURE_2D, softtex);
	glTexImage2D (GL_TEXTURE_2D, 0, GL_RGBA, 32, 32, 0, GL_RGBA, GL_UNSIGNED_BYTE, soft);
	glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
	glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	glBindTexture (GL_TEXTURE_2D, bubbletex);
	glTexImage2D (GL_TEXTURE_2D, 0, GL_RGBA, 32, 32, 0, GL_RGBA, GL_UNSIGNED_BYTE, bubble);
	glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
	glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	currenttexture = -1;

	R_LiquidFxNewMap ();
}
