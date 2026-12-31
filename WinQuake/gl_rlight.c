/*
Copyright (C) 1996-1997 Id Software, Inc.
Copyright (C) 2026 the upQuake developers
Modified by the upQuake developers on 2026-12-03, 2026-12-09, 2026-12-13, 2026-12-28, 2026-12-29, 2026-12-30.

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
// r_light.c

#include "quakedef.h"

int	r_dlightframecount;


/*
==================
R_AnimateLight
==================
*/
void R_AnimateLight (void)
{
	int			j;
	
//
// light animations
// 'm' is normal light, 'a' is no light, 'z' is double bright
	for (j=0 ; j<MAX_LIGHTSTYLES ; j++)
		d_lightstylevalue[j] = MapLight_StyleScale (cl_lightstyle[j].map, cl_lightstyle[j].length, cl.time);

	E_AnimateLight ();
}

/*
=============================================================================

DYNAMIC LIGHTS BLEND RENDERING

=============================================================================
*/

void AddLightBlend (float r, float g, float b, float a2)
{
	float	a;

	v_blend[3] = a = v_blend[3] + a2*(1-v_blend[3]);

	a2 = a2/a;

	v_blend[0] = v_blend[1]*(1-a2) + r*a2;
	v_blend[1] = v_blend[1]*(1-a2) + g*a2;
	v_blend[2] = v_blend[2]*(1-a2) + b*a2;
}

void R_RenderDlight (dlight_t *light)
{
	int		i, j;
	float	a;
	vec3_t	v;
	float	rad;

	rad = light->radius * 0.35;

	VectorSubtract (light->origin, r_origin, v);
	if (Length (v) < rad)
	{	// view is inside the dlight
		AddLightBlend (1, 0.5, 0, light->radius * 0.0003);
		return;
	}

	glBegin (GL_TRIANGLE_FAN);
	glColor3f (0.2,0.1,0.0);
	for (i=0 ; i<3 ; i++)
		v[i] = light->origin[i] - vpn[i]*rad;
	glVertex3fv (v);
	glColor3f (0,0,0);
	for (i=16 ; i>=0 ; i--)
	{
		a = i/16.0 * M_PI*2;
		for (j=0 ; j<3 ; j++)
			v[j] = light->origin[j] + vright[j]*cos(a)*rad
				+ vup[j]*sin(a)*rad;
		glVertex3fv (v);
	}
	glEnd ();
}

/*
=============
R_RenderDlights
=============
*/
void R_RenderDlights (void)
{
	int		i;
	dlight_t	*l;

	if (!gl_flashblend.value)
		return;

	r_dlightframecount = r_framecount + 1;	// because the count hasn't
											//  advanced yet for this frame
	glDepthMask (0);
	glDisable (GL_TEXTURE_2D);
	glShadeModel (GL_SMOOTH);
	glEnable (GL_BLEND);
	glBlendFunc (GL_ONE, GL_ONE);

	l = cl_dlights;
	for (i=0 ; i<MAX_DLIGHTS ; i++, l++)
	{
		if (l->die < cl.time || !l->radius)
			continue;
		R_RenderDlight (l);
	}

	glColor3f (1,1,1);
	glDisable (GL_BLEND);
	glEnable (GL_TEXTURE_2D);
	glBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	glDepthMask (1);
}


/*
=============================================================================

DYNAMIC LIGHTS

=============================================================================
*/

/*
=============
R_MarkLights
=============
*/
void R_MarkLights (dlight_t *light, int bit, mnode_t *node)
{
	mplane_t	*splitplane;
	float		dist;
	msurface_t	*surf;
	int			i;
	
	if (node->contents < 0)
		return;

	splitplane = node->plane;
	dist = DotProduct (light->origin, splitplane->normal) - splitplane->dist;
	
	if (dist > light->radius)
	{
		R_MarkLights (light, bit, node->children[0]);
		return;
	}
	if (dist < -light->radius)
	{
		R_MarkLights (light, bit, node->children[1]);
		return;
	}
		
// mark the polygons
	surf = cl.worldmodel->surfaces + node->firstsurface;
	for (i=0 ; i<node->numsurfaces ; i++, surf++)
	{
		if (surf->dlightframe != r_dlightframecount)
		{
			surf->dlightbits = 0;
			surf->dlightframe = r_dlightframecount;
		}
		surf->dlightbits |= bit;
	}

	R_MarkLights (light, bit, node->children[0]);
	R_MarkLights (light, bit, node->children[1]);
}


/*
=============
R_PushDlights
=============
*/
void R_PushDlights (void)
{
	int		i;
	dlight_t	*l;

	// the nearest few, with shadows, are the world shader's (gl_shadow.c)
	R_ShadowChooseFlashes ();

	if (gl_flashblend.value)
		return;

	r_dlightframecount = r_framecount + 1;	// because the count hasn't
											//  advanced yet for this frame
	l = cl_dlights;

	for (i=0 ; i<MAX_DLIGHTS ; i++, l++)
	{
		if (l->die < cl.time || !l->radius || (r_flashshadowmask & (1<<i)))
			continue;
		R_MarkLights ( l, 1<<i, cl.worldmodel->nodes );
	}
}


/*
=============================================================================

LIGHT SAMPLING

=============================================================================
*/

mplane_t		*lightplane;
vec3_t			lightspot;
msurface_t		*lightsurf;		// the surface and texture offsets R_LightPoint read
int				lightds, lightdt;

int RecursiveLightPoint (mnode_t *node, vec3_t start, vec3_t end)
{
	int			r;
	float		front, back, frac;
	int			side;
	mplane_t	*plane;
	vec3_t		mid;
	msurface_t	*surf;
	int			s, t, ds, dt;
	int			i;
	mtexinfo_t	*tex;
	int			scales[MAXLIGHTMAPS];

	if (node->contents < 0)
		return -1;		// didn't hit anything
	
// calculate mid point

// FIXME: optimize for axial
	plane = node->plane;
	front = DotProduct (start, plane->normal) - plane->dist;
	back = DotProduct (end, plane->normal) - plane->dist;
	side = front < 0;
	
	if ( (back < 0) == side)
		return RecursiveLightPoint (node->children[side], start, end);
	
	frac = front / (front-back);
	mid[0] = start[0] + (end[0] - start[0])*frac;
	mid[1] = start[1] + (end[1] - start[1])*frac;
	mid[2] = start[2] + (end[2] - start[2])*frac;
	
// go down front side	
	r = RecursiveLightPoint (node->children[side], start, mid);
	if (r >= 0)
		return r;		// hit something
		
	if ( (back < 0) == side )
		return -1;		// didn't hit anuthing
		
// check for impact on this node
	VectorCopy (mid, lightspot);
	lightplane = plane;

	surf = cl.worldmodel->surfaces + node->firstsurface;
	for (i=0 ; i<node->numsurfaces ; i++, surf++)
	{
		if (surf->flags & SURF_DRAWTILED)
			continue;	// no lightmaps

		tex = surf->texinfo;
		
		s = DotProduct (mid, tex->vecs[0]) + tex->vecs[0][3];
		t = DotProduct (mid, tex->vecs[1]) + tex->vecs[1][3];;

		if (s < surf->texturemins[0] ||
		t < surf->texturemins[1])
			continue;
		
		ds = s - surf->texturemins[0];
		dt = t - surf->texturemins[1];
		
		if ( ds > surf->extents[0] || dt > surf->extents[1] )
			continue;

		lightsurf = surf;
		lightds = ds;
		lightdt = dt;

		MapLight_Scales (&surf->light, d_lightstylevalue, scales);
		return MapLight_At (&surf->light, scales, ds, dt, NULL);
	}

// go down back side
	return RecursiveLightPoint (node->children[!side], mid, end);
}

static vec3_t	quake3tint;		// what R_LightPoint last read from its light grid

/*
=============
R_LightPointTint

The colour of the light R_LightPoint last read, from the map's .lit, as a
tint that keeps its brightness ((1, 1, 1) without one): for models
=============
*/
void R_LightPointTint (vec3_t tint)
{
	int		scales[MAXLIGHTMAPS], sum[3], c;
	float	mean;

	if (cl.worldmodel->quake3)
	{
		VectorCopy (quake3tint, tint);
		return;
	}
	tint[0] = tint[1] = tint[2] = 1;
	if (!lit_on || !r_lit.value || !lightsurf || !lightsurf->light.color)
		return;
	MapLight_Scales (&lightsurf->light, d_lightstylevalue, scales);
	MapLight_At (&lightsurf->light, scales, lightds, lightdt, sum);
	mean = (float)(sum[0] + sum[1] + sum[2]) / 3;
	if (mean > 0)
		for (c=0 ; c<3 ; c++)
			tint[c] = sum[c] * (1 / mean);
}

int R_LightPoint (vec3_t p)
{
	vec3_t		end;
	int			r;
	
	lightsurf = NULL;
	if (cl.worldmodel->quake3)
		return R_Quake3Light (p, quake3tint);
	if (!cl.worldmodel->light.grey)
		return 255;
	
	end[0] = p[0];
	end[1] = p[1];
	end[2] = p[2] - 2048;
	
	lightsurf = NULL;
	r = RecursiveLightPoint (cl.worldmodel->nodes, p, end);
	
	if (r == -1)
		r = 0;

	return r;
}

/*
=============
R_LightPointBox

R_LightPoint for what lies on something (a body, a piece of one), from
the middle of its box.  When the floor found there is well under the box,
the middle hangs past an edge, over a drop, and the light down there (a
slime pit's green) isn't what the thing lies in: then the floor under each
of the box's top corners is looked at too, those clear of the world and in
sight of the top's middle, and the one nearest the box's underside is read.
The globals are left as R_LightPoint leaves them, for that reading.
=============
*/
#define	LIGHT_DROP	24		// how far from a box's underside its floor may lie before the corners are looked at

int R_LightPointBox (vec3_t mins, vec3_t maxs)
{
	vec3_t		mid, top, corner, best;
	trace_t		tr;
	float		gap, bestgap;
	qboolean	topclear, found = false;
	int			i, r;

	for (i=0 ; i<3 ; i++)
		mid[i] = (mins[i] + maxs[i]) * 0.5f;
	r = R_LightPoint (mid);
	if (!cl.worldmodel->light.grey)
		return r;
	bestgap = lightsurf ? fabs (lightspot[2] - mins[2]) : 1e9;
	if (bestgap <= LIGHT_DROP)
		return r;

	top[0] = mid[0];
	top[1] = mid[1];
	top[2] = fmax (maxs[2] - 1, mid[2]);
	topclear = Mod_PointInLeaf (top, cl.worldmodel)->contents != CONTENTS_SOLID;
	for (i=0 ; i<4 ; i++)
	{
		corner[0] = i & 1 ? fmax (maxs[0] - 1, mid[0]) : fmin (mins[0] + 1, mid[0]);
		corner[1] = i & 2 ? fmax (maxs[1] - 1, mid[1]) : fmin (mins[1] + 1, mid[1]);
		corner[2] = top[2];
		if (Mod_PointInLeaf (corner, cl.worldmodel)->contents == CONTENTS_SOLID)
			continue;
		if (topclear)
		{
			memset (&tr, 0, sizeof(tr));
			tr.fraction = 1;
			tr.allsolid = true;
			VectorCopy (corner, tr.endpos);
			CL_TraceWorld (top, corner, &tr);
			if (tr.fraction < 1)
				continue;		// behind a wall
		}
		R_LightPoint (corner);
		if (!lightsurf || (gap = fabs (lightspot[2] - mins[2])) >= bestgap)
			continue;
		bestgap = gap;
		VectorCopy (corner, best);
		found = true;
	}
	return R_LightPoint (found ? best : mid);
}



/*
=============================================================================

POWERUPS

The Quad's light and the Pentagram's in colours of their own: the Quad's
a light blue, the Pentagram's red, far enough off white to read across a
room, and still blue and red once they've come off a brown wall.  Who has
which is had from the client's own items for its player, from the server
in a local game, from the rerelease's own flags for its game, and
otherwise from the powerups' sounds, which every client hears (picked up,
running out, striking, struck), for as long as the light they bring
lasts; so demos and games on another server have them too.  With both,
the Pentagram's shows.  What a player with the Quad fires glows blue as
well: rockets, grenades and nails, which have no light of their own in
Quake, get one.

=============================================================================
*/

cvar_t	r_poweruphue = {"r_poweruphue", "1", true};		// 0: Quake's own light; 1: their colours

#define	POWER_QUAD		1
#define	POWER_PENT		2
#define	EF_QUADLIGHT	16		// the rerelease's game code's own
#define	EF_PENTALIGHT	32

static byte		heard[MAX_EDICTS];			// the powerups each was last heard with
static double	heardat[MAX_EDICTS];
static double	heardends[MAX_EDICTS][2];	// when each runs out, once that's been heard; 0: not yet
static byte		quadshot[MAX_EDICTS];		// fired by a player with the Quad
static double	shotseen[MAX_EDICTS];		// when each shot was last seen as one, and where
static vec3_t	shotat[MAX_EDICTS];
static int		quadblasts;

static const float	quadblue[3] = {0.12, 0.34, 1}, pentred[3] = {1, 0.09, 0.06};

void R_ClearPowerups (void)
{
	memset (heard, 0, sizeof(heard));
	memset (heardends, 0, sizeof(heardends));
	memset (quadshot, 0, sizeof(quadshot));
	memset (shotseen, 0, sizeof(shotseen));
	quadblasts = 0;
}

/*
=============
R_PowerupSound

A sound the server started on entity ent: the powerups' own tell who has
them.  Each warns three seconds before it runs out (its "2" sound)
=============
*/
void R_PowerupSound (int ent, sfx_t *sfx)
{
	const char	*n;
	int			k;

	if (ent <= 0 || ent >= MAX_EDICTS || !sfx)
		return;
	n = sfx->name;
	if (!strncmp (n, "items/damage", 12))
		k = 0;
	else if (!strncmp (n, "items/protect", 13))
		k = 1;
	else
		return;
	heard[ent] |= 1 << k;
	heardat[ent] = cl.time;
	if (n[12 + k] == '2')
		heardends[ent][k] = cl.time + 3;
	else if (n[12 + k] == '.')
		heardends[ent][k] = 0;		// picked up (again)
}

static int Powerups (int num, entity_t *ent)
{
	edict_t	*e;
	int		items, got, k;

	if (num == CL_ViewBody ())
		items = cl.items;
	else if (sv.active && num <= svs.maxclients)
	{
		e = EDICT_NUM (num);
		if (e->free || e->v.health <= 0)
			return 0;
		items = (int)e->v.items;
	}
	else
	{
		got = 0;
		if (rerelease)
			got = (ent->effects & EF_QUADLIGHT ? POWER_QUAD : 0) | (ent->effects & EF_PENTALIGHT ? POWER_PENT : 0);
		if (got || num > cl.maxclients)
			return got;
		// heard: until its light goes, or it's run out
		if (!(ent->effects & EF_DIMLIGHT) && cl.time - heardat[num] > 1)
			heard[num] = 0;
		for (k=0 ; k<2 ; k++)
			if ((heard[num] & (1 << k)) && (!heardends[num][k] || cl.time < heardends[num][k]))
				got |= 1 << k;
		return got;
	}
	return (items & IT_QUAD ? POWER_QUAD : 0) | (items & IT_INVULNERABILITY ? POWER_PENT : 0);
}

static qboolean IsShot (entity_t *ent)
{
	return (ent->model->flags & (EF_ROCKET | EF_GRENADE)) || !strcmp (ent->model->name, "progs/spike.mdl")
		|| !strcmp (ent->model->name, "progs/s_spike.mdl");
}

// whether the shot num was fired by a player with the Quad: its owner in a
// local game; otherwise, when it's first seen, a player with the Quad close
// enough to have fired it
static qboolean QuadShot (int num, entity_t *ent)
{
	edict_t	*e;
	vec3_t	d;
	int		owner, p;

	if (sv.active)
	{
		e = EDICT_NUM (num);
		owner = e->free ? 0 : NUM_FOR_EDICT (PROG_TO_EDICT (e->v.owner));
		return owner >= 1 && owner <= svs.maxclients && (Powerups (owner, &cl_entities[owner]) & POWER_QUAD);
	}
	if (!ent->forcelink)
		return quadshot[num];
	quadshot[num] = false;
	for (p=1 ; p<=cl.maxclients ; p++)
	{
		if (!cl_entities[p].model || !(Powerups (p, &cl_entities[p]) & POWER_QUAD))
			continue;
		VectorSubtract (ent->origin, cl_entities[p].origin, d);
		if (DotProduct (d, d) < 160 * 160)
			quadshot[num] = true;
	}
	return quadshot[num];
}

/*
=============
R_HasQuad, R_QuadShot, R_NoteBlast, R_BlastEnergy

For what the Quad's shots do to liquids (gl_liquidfx.c): whether the
player num has it; whether the shot num was fired with it; and how much
the blast at org does against a rocket of Quake's, 4 for one set off with
it: in a game run here, as QuakeC's T_RadiusDamage tells (R_PowerupHook),
or Quake II's rules (R_NoteBlast); otherwise if the shot last seen
nearest there was fired with it.  The one that blew is no longer a shot
in the message the explosion comes in: QuakeC turns it into the
explosion's sprite (BecomeExplosion), and the server sends the entities
before the explosion, so where each shot was last seen is kept
=============
*/
qboolean R_HasQuad (int num)
{
	if (num < 1 || num > cl.maxclients || num >= MAX_EDICTS)
		return false;
	return (Powerups (num, &cl_entities[num]) & POWER_QUAD) != 0;
}

qboolean R_QuadShot (int num, entity_t *ent)
{
	if (num <= cl.maxclients || num >= MAX_EDICTS || !ent->model || (!IsShot (ent) && !R_MissileDamage (ent->model)))
		return false;
	return QuadShot (num, ent);
}

#define	QUAD_BLASTS		8		// the server's latest, kept for the client to find
#define	QUAD_BLAST_NEAR	32		// units from where QuakeC's blast is to the explosion sent
#define	QUAD_SHOT_NEAR	160		// and from where a rocket was last seen: as far as one goes in a sixth of a second
#define	QUAD_SHOT_GONE	0.25	// seconds a shot is still looked for after it was last seen

static vec3_t	quadblastat[QUAD_BLASTS];
static double	quadblasttime[QUAD_BLASTS];
static float	quadblastenergy[QUAD_BLASTS];

void R_NoteBlast (vec3_t org, float damage)
{
	int		i = quadblasts++ % QUAD_BLASTS;

	VectorCopy (org, quadblastat[i]);
	quadblasttime[i] = realtime;
	quadblastenergy[i] = damage / DAMAGE_BLAST;
}

void R_PowerupHook (prhook_t hook)
{
	edict_t	*attacker;
	int		n;

	if (hook != PRHOOK_T_RADIUSDAMAGE || !sv.active)
		return;
	// (inflictor, attacker, damage, ignore)
	attacker = G_EDICT (OFS_PARM1);
	n = NUM_FOR_EDICT (attacker);
	if (n < 1 || n > svs.maxclients || !((int)attacker->v.items & IT_QUAD))
		return;
	R_NoteBlast (G_EDICT (OFS_PARM0)->v.origin, 4 * DAMAGE_BLAST);
}

float R_BlastEnergy (vec3_t org)
{
	vec3_t	d;
	float	best, dd;
	int		i, n;

	if (sv.active)
	{
		for (n=quadblasts-1 ; n>=0 && n>=quadblasts-QUAD_BLASTS ; n--)		// the latest first
		{
			i = n % QUAD_BLASTS;
			VectorSubtract (org, quadblastat[i], d);
			if (realtime - quadblasttime[i] < 0.25 && DotProduct (d, d) < QUAD_BLAST_NEAR * QUAD_BLAST_NEAR)
				return quadblastenergy[i];
		}
		return 1;
	}
	n = 0;
	best = QUAD_SHOT_NEAR * QUAD_SHOT_NEAR;
	for (i=cl.maxclients+1 ; i<cl.num_entities && i<MAX_EDICTS ; i++)
	{
		if (!shotseen[i] || cl.mtime[0] - shotseen[i] > QUAD_SHOT_GONE)
			continue;
		VectorSubtract (org, shotat[i], d);
		dd = DotProduct (d, d);
		if (dd < best)
		{
			best = dd;
			n = i;
		}
	}
	return n && quadshot[n] ? 4 : 1;
}

static dlight_t *LightOf (int key)
{
	dlight_t	*dl;
	int			i;

	for (i=0, dl=cl_dlights ; i<MAX_DLIGHTS ; i++, dl++)
		if (dl->key == key && dl->die >= cl.time && dl->radius > 0)
			return dl;
	return NULL;
}

/*
=============
R_PowerupLights

Each entity in the client's frame, after its own lights: a powerup's
colour on whoever has one, and on what the Quad fires
=============
*/
void R_PowerupLights (int num, entity_t *ent)
{
	dlight_t	*dl;
	const float	*c;
	float		h, bright;
	int			got, k;

	if (num <= 0 || num >= MAX_EDICTS)
		return;
	if (num > cl.maxclients && ent->model && IsShot (ent))
	{	// told when it's first seen, and where it was last seen, for the
		// liquids too (R_QuadShot, R_BlastEnergy)
		QuadShot (num, ent);
		shotseen[num] = ent->msgtime;
		VectorCopy (ent->msg_origins[0], shotat[num]);
	}
	if (!ENHANCED (r_poweruphue))
		return;
	if (num <= cl.maxclients)
	{
		if (!(got = Powerups (num, ent)))
			return;
		c = got & POWER_PENT ? pentred : quadblue;
		if (!(dl = LightOf (num)))
		{	// the rerelease's own flags bring no light of Quake's
			if (!(ent->effects & (EF_QUADLIGHT | EF_PENTALIGHT)))
				return;
			dl = CL_AllocDlight (num);
			VectorCopy (ent->origin, dl->origin);
			dl->radius = 200 + (rand()&31);
			dl->die = cl.time + 0.001;
		}
	}
	else
	{
		if (!IsShot (ent) || !QuadShot (num, ent))
			return;
		c = quadblue;
		if (!(dl = LightOf (num)))
		{
			dl = CL_AllocDlight (num);
			VectorCopy (ent->origin, dl->origin);
			dl->radius = 110;
			dl->die = cl.time + 0.001;
		}
	}
	// as bright as the light it colours, so it reads as blue or red light
	// rather than as less of it
	h = fminf (fmaxf (r_poweruphue.value, 0), 1);
	bright = (0.3f * dl->color[0] + 0.59f * dl->color[1] + 0.11f * dl->color[2]) / (0.3f * c[0] + 0.59f * c[1] + 0.11f * c[2]);
	for (k=0 ; k<3 ; k++)
		dl->color[k] += (c[k] * bright - dl->color[k]) * h;
}


/*
=============================================================================

LIGHTNING

A beam lights what's round it along its whole length: a few lights spread
along it (one for each 200 units, three at most), in the bolt's own pale
blue, or the Quad's when whoever fires it has the Quad.  Each runs from
the gun to the far end, swelling and dying away as it goes so it never
pops, then starts again as another, quicker or slower, stronger or
weaker, so the beam flickers forward along itself without a beat.  Your
own beam is drawn along your aim as it is each frame, where the server's
would be, rather than where it last said.  Anyone else's comes out of
the end of the gun they're seen holding, as they're drawn that frame.

=============================================================================
*/

cvar_t	r_weaponfx = {"r_weaponfx", "0", true};		// weapons' effects.  0: as id made each game's; 1: upQuake's, for all of them
cvar_t	r_beamlight = {"r_beamlight", "1", true};		// how bright; 0: none
cvar_t	r_beamreach = {"r_beamreach", "350", true};		// how far each light reaches
cvar_t	r_beampulse = {"r_beampulse", "0.5", true};		// how much it pulses, 0 to 1
cvar_t	cl_beamfollow = {"cl_beamfollow", "1", true};	// your own beam on your aim, others' from their guns

#define	BEAM_LIGHTS		3
#define	BEAM_APART		200
#define	BEAM_FOREIGN	0.45f	// of it on Quake III's maps, whose light adds as it's shown: all of it would wash them out

typedef struct
{
	float	along;			// from the gun, 0, to the end, 1
	float	speed;			// beam lengths a second
	float	peak;
} beampulse_t;

#define	ALL_BEAMS		(MAX_BEAMS + MAX_SCOREBOARD + 1)	// the client's, then one for each player's Quake III gun

static beampulse_t	pulses[ALL_BEAMS][BEAM_LIGHTS];
static double		pulsed[ALL_BEAMS];

static void NewPulse (beampulse_t *p)
{
	p->speed = 1 + 1.5 * (rand () & 1023) / 1023.0;
	p->peak = 0.5 + (rand () & 1023) / 1023.0;
}

// whether upQuake's effects stand in for each game's own
qboolean R_UpWeapons (void)
{
	return ENHANCED (r_weaponfx) != 0;
}

/*
=============
R_BeamFollow

Your own beam, as the server fires it: from 16 units over your origin,
600 along your aim, to the first thing solid (it goes through what's
alive)
=============
*/
void R_BeamFollow (beam_t *b)
{
	vec3_t	forward, right, up, end;
	trace_t	trace;

	if (!ENHANCED (cl_beamfollow) || cl.intermission)
		return;
	VectorCopy (cl_entities[CL_ViewBody ()].origin, b->start);
	b->start[2] += 16;
	AngleVectors (cl.viewangles, forward, right, up);
	VectorMA (b->start, 600, forward, end);
	if (R_TraceSolid (b->start, end, &trace))
		VectorCopy (trace.endpos, b->end);
}

/*
=============
R_BeamFrom

A beam from someone whose body is drawn comes from them as they're drawn
this frame, not from where the server last had them: out of the end of
the weapon they hold, else from the place on them it started.  Where it
ends stays the server's.
=============
*/
void R_BeamFrom (beam_t *b)
{
	entity_t	*e;

	if (!ENHANCED (cl_beamfollow) || !b->onbody || cl.intermission)
		return;
	if (b->entity == CL_ViewBody () && !chase_active.value && !v_frozenbody)
		return;		// seen from inside, R_BeamFollow's
	e = &cl_entities[b->entity];
	if (!e->model || e->msgtime != cl.mtime[0])
		return;		// out of sight
	if (!R_HeldMuzzle (e, b->start))
		VectorAdd (e->origin, b->offset, b->start);
}

/*
=============
R_BeamLights

Each beam in sight, each frame (n: which of the client's beams it is, or
MAX_BEAMS and the player whose Quake III lightning gun it's from)
=============
*/
void R_BeamLights (beam_t *b, int n)
{
	static const float	own[3] = {0.65, 0.8, 1};
	beampulse_t	*p;
	dlight_t	*dl;
	vec3_t		dir;
	float		len, along, swell, share, col[3], h, bright;
	double		passed;
	int			count, i, k;

	if (n < 0 || n >= ALL_BEAMS || ENHANCED (r_beamlight) <= 0 || !R_UpWeapons () || (!E_Active () && !R_ForeignLit ()))
		return;
	VectorSubtract (b->end, b->start, dir);
	len = VectorNormalize (dir);
	if (len <= 0)
		return;
	count = (int)ceil (len / BEAM_APART);
	if (count > BEAM_LIGHTS)
		count = BEAM_LIGHTS;

	passed = cl.time - pulsed[n];
	if (passed < 0 || passed > 0.5)
	{	// a beam begun: its pulses start anywhere along it
		passed = 0;
		for (i=0 ; i<BEAM_LIGHTS ; i++)
		{
			pulses[n][i].along = (rand () & 1023) / 1024.0;
			NewPulse (&pulses[n][i]);
		}
	}
	pulsed[n] = cl.time;

	// the bolt's pale blue, the Quad's deeper one when its gun has the Quad
	VectorCopy (own, col);
	if (b->entity >= 1 && b->entity <= cl.maxclients && ENHANCED (r_poweruphue)
		&& (Powerups (b->entity, &cl_entities[b->entity]) & POWER_QUAD))
	{
		h = fminf (fmaxf (r_poweruphue.value, 0), 1);
		bright = (0.3f * own[0] + 0.59f * own[1] + 0.11f * own[2]) / (0.3f * quadblue[0] + 0.59f * quadblue[1] + 0.11f * quadblue[2]);
		for (k=0 ; k<3 ; k++)
			col[k] += (quadblue[k] * bright - col[k]) * h;
	}

	share = fminf (fmaxf (r_beampulse.value, 0), 1);
	for (i=0 ; i<count ; i++)
	{
		p = &pulses[n][i];
		p->along += passed * p->speed;
		if (p->along >= 1)
		{
			p->along -= floor (p->along);
			NewPulse (p);
		}
		along = share > 0 ? p->along : (i + 0.5f) / count;
		swell = sin (M_PI * along);
		swell = 1 + (p->peak * 2 * swell * swell - 1) * share;		// 0 to 3; held at 1 without pulses

		dl = CL_AllocDlight (MAX_EDICTS + 1 + n * BEAM_LIGHTS + i);
		VectorMA (b->start, len * along, dir, dl->origin);
		dl->radius = fmaxf (r_beamreach.value, 1) * (0.6f + 0.2f * fminf (swell, 2));
		dl->die = cl.time + 0.001;
		for (k=0 ; k<3 ; k++)
			dl->color[k] = col[k] * ENHANCED (r_beamlight) * (E_Active () ? 1 : BEAM_FOREIGN);
	}
}
