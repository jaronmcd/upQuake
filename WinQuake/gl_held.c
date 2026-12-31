/*
Copyright (C) 1996-1997 Id Software, Inc.
Copyright (C) 2026 the upQuake developers
Modified 2026-12-30 for upQuake's muzzle flashes in place of Quake's.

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
// gl_held.c -- the weapon a player holds, seen on them.  id's player is
// built holding one gun whatever they carry; here it holds the weapon
// they have out, its pickup model, made smaller to fit the hands.
//
// The player model's gun is a piece of its own: 38 vertices joined to the
// body by no triangle, as are the axe (16) and the muzzle flash (9).  How
// that piece moves from one frame to the next is fitted once, when the
// model is first drawn, as a turn and a move from where it is in shotatt1;
// the pickup model goes through the same motion from where the gun is
// gripped in that frame.  The flash goes to the end of the new barrel.
//
// Which weapon: the server's own field in a game run here, the status bar
// for your own player in one watched or a demo, and for anyone else the
// sound their last shot made.  A corpse left behind (the body queue)
// holds what its player held where they fell.

#include "quakedef.h"

cvar_t	r_heldweapons = {"r_heldweapons", "1", true};		// players hold the weapon they have out
cvar_t	r_heldweaponlift = {"r_heldweaponlift", "1", true};	// how much the held weapons' skins are brightened: 0 as painted, 1 to the gun they replace

typedef struct
{
	float		q[4];			// w x y z: the gun's turn from the reference frame
	vec3_t		t;				// and its move, after the turn
	qboolean	held;			// the axe frames put the gun away
	qboolean	flash;			// the flash is out at the barrel
} heldpose_t;

typedef struct
{
	model_t		*model;
	char		name[MAX_QPATH];
	qboolean	holds;			// laid out as id's player; else drawn as it is
	int			numverts, numposes, numstrips;
	byte		*vertpart;		// HP_ of each vertex
	byte		*hidegun;		// per strip of the commands: not the gun or the flash
	byte		*flashonly;		// and the flash alone
	byte		*hideflash;		// keep the built-in gun, skip its flash
	heldpose_t	*poses;
	int			numgun;
	int			*gunverts;
	vec3_t		*rest;			// the gun in the reference frame
} heldmodel_t;

#define	MAX_HELDMODELS	8
static heldmodel_t	heldmodels[MAX_HELDMODELS];
static int			numheldmodels;

// A weapon in a player's hands, by its bit in .weapon.  Grip and muzzle
// are the middle of its handle and the end of its barrel in its pickup
// model.  Those models are painted far darker than the gun they stand in
// for: lift is how much brighter its skin's colours have to be to come
// out as bright as that gun's, on average.  The shotgun has no pickup
// model: the gun the player is built with is the shotgun.
typedef struct
{
	int			weapon;
	char		*name;
	float		scale;
	vec3_t		grip, muzzle;
	float		lift;
	model_t		*model;
	int			texnum;
	float		texlift;		// the lift texnum was made with, 0 not yet
} heldshape_t;

static heldshape_t	shapes[] =
{
	{IT_SUPER_SHOTGUN,		"progs/g_shot.mdl",		0.75,	{-12, 0, 30},	{24.4, 0, 36.5},	2.75},
	{IT_NAILGUN,			"progs/g_nail.mdl",		0.9,	{-7, 0, 27},	{16.7, 0, 34},		3.75},
	{IT_SUPER_NAILGUN,		"progs/g_nail2.mdl",	0.75,	{-11.5, 0, 28},	{27.9, 0, 35},		4},
	{IT_GRENADE_LAUNCHER,	"progs/g_rock.mdl",		0.9,	{-7.5, 0, 26.5},	{17.8, 0, 29},	3},
	{IT_ROCKET_LAUNCHER,	"progs/g_rock2.mdl",	0.75,	{-11.5, 0, 28},	{26.5, 0, 32},		2},
	{IT_LIGHTNING,			"progs/g_light.mdl",	0.85,	{-12, 0, 28},	{20.7, 0, 33.5},	2.5},
};
#define	NUM_SHAPES	(sizeof(shapes) / sizeof(shapes[0]))

// In the reference frame: where the hand holding the gun is (the body's
// vertices that keep stillest against it), and where its flash starts
static vec3_t	gunhand = {-6, -10, 8};
static vec3_t	gunmuzzle = {18.5, -10, 13.1};

// strips GL_DrawAliasFrame leaves out, NULL for none
byte	*gl_aliasskip;

/*
=============================================================================

THE GUN'S MOTION

=============================================================================
*/

static void QuatMat (const float q[4], float m[3][3])
{
	float	w = q[0], x = q[1], y = q[2], z = q[3];

	m[0][0] = 1 - 2*(y*y + z*z);	m[0][1] = 2*(x*y - w*z);		m[0][2] = 2*(x*z + w*y);
	m[1][0] = 2*(x*y + w*z);		m[1][1] = 1 - 2*(x*x + z*z);	m[1][2] = 2*(y*z - w*x);
	m[2][0] = 2*(x*z - w*y);		m[2][1] = 2*(y*z + w*x);		m[2][2] = 1 - 2*(x*x + y*y);
}

static void Turn (float m[3][3], const vec3_t v, vec3_t out)
{
	int		i;

	for (i=0 ; i<3 ; i++)
		out[i] = m[i][0]*v[0] + m[i][1]*v[1] + m[i][2]*v[2];
}

/*
================
FitMotion

The turn and move that best carry one set of points onto another, by
Horn's quaternion method: the turn that does is the eigenvector of this
matrix with the largest eigenvalue, found by power iteration after a shift
that makes them all positive
================
*/
static void FitMotion (vec3_t *from, vec3_t *to, int n, float q[4], vec3_t t)
{
	double	s[3][3], nm[4][4], qq[4], next[4], shift, size;
	vec3_t	fm, tm, r;
	float	m[3][3];
	int		i, a, b, step;

	fm[0] = fm[1] = fm[2] = tm[0] = tm[1] = tm[2] = 0;
	for (i=0 ; i<n ; i++)
	{
		VectorAdd (fm, from[i], fm);
		VectorAdd (tm, to[i], tm);
	}
	VectorScale (fm, 1.0f / n, fm);
	VectorScale (tm, 1.0f / n, tm);
	memset (s, 0, sizeof(s));
	for (i=0 ; i<n ; i++)
		for (a=0 ; a<3 ; a++)
			for (b=0 ; b<3 ; b++)
				s[a][b] += (from[i][a] - fm[a]) * (to[i][b] - tm[b]);
	shift = 0;
	for (a=0 ; a<3 ; a++)
		for (b=0 ; b<3 ; b++)
			shift += fabs (s[a][b]);

	nm[0][0] = s[0][0] + s[1][1] + s[2][2] + shift;
	nm[0][1] = nm[1][0] = s[1][2] - s[2][1];
	nm[0][2] = nm[2][0] = s[2][0] - s[0][2];
	nm[0][3] = nm[3][0] = s[0][1] - s[1][0];
	nm[1][1] = s[0][0] - s[1][1] - s[2][2] + shift;
	nm[1][2] = nm[2][1] = s[0][1] + s[1][0];
	nm[1][3] = nm[3][1] = s[2][0] + s[0][2];
	nm[2][2] = s[1][1] - s[0][0] - s[2][2] + shift;
	nm[2][3] = nm[3][2] = s[1][2] + s[2][1];
	nm[3][3] = s[2][2] - s[0][0] - s[1][1] + shift;

	qq[0] = qq[1] = qq[2] = qq[3] = 0.5;
	for (step=0 ; step<1000 ; step++)
	{
		for (a=0 ; a<4 ; a++)
			next[a] = nm[a][0]*qq[0] + nm[a][1]*qq[1] + nm[a][2]*qq[2] + nm[a][3]*qq[3];
		size = sqrt (next[0]*next[0] + next[1]*next[1] + next[2]*next[2] + next[3]*next[3]);
		if (size <= 0)
			break;
		for (a=0 ; a<4 ; a++)
			qq[a] = next[a] / size;
	}
	for (a=0 ; a<4 ; a++)
		q[a] = qq[a];
	QuatMat (q, m);
	Turn (m, fm, r);
	VectorSubtract (tm, r, t);
}

static void RealVert (aliashdr_t *hdr, trivertx_t *v, vec3_t out)
{
	int		k;

	for (k=0 ; k<3 ; k++)
		out[k] = v->v[k] * hdr->scale[k] + hdr->scale_origin[k];
}

static int Root (int *parent, int v)
{
	while (parent[v] != v)
		v = parent[v] = parent[parent[v]];
	return v;
}

/*
================
Analyse

Whether a model is laid out as id's player is, and if so, which strips
are its gun and how the gun moves.  A mod's own player keeps its gun.
================
*/
static void Analyse (heldmodel_t *hm, aliashdr_t *hdr)
{
	mtriangle_t	*tris = (mtriangle_t *)((byte *)hdr + hdr->srctris);
	trivertx_t	*src = (trivertx_t *)((byte *)hdr + hdr->srcverts);
	int			*order = (int *)((byte *)hdr + hdr->commands);
	int			*vorder = (int *)((byte *)hdr + hdr->order);
	int			n = hdr->numverts, *parent, sizes[4], roots[4], numroots, ref, i, j, k, v, f, p, count, at;
	byte		part;
	vec3_t		*moved, c, d;
	float		m[3][3], sq;
	heldpose_t	*hp;

	hm->holds = false;
	ref = -1;
	for (f=0 ; f<hdr->numframes ; f++)
		if (!Q_strcasecmp (hdr->frames[f].name, "shotatt1"))
			ref = f;
	if (ref < 0 || hdr->frames[ref].numposes != 1 || !hdr->order)
		return;

	// the pieces no triangle joins
	parent = malloc (n * sizeof(int));
	for (v=0 ; v<n ; v++)
		parent[v] = v;
	for (i=0 ; i<hdr->numtris ; i++)
	{
		j = Root (parent, tris[i].vertindex[0]);
		parent[Root (parent, tris[i].vertindex[1])] = j;
		parent[Root (parent, tris[i].vertindex[2])] = j;
	}
	numroots = 0;
	for (v=0 ; v<n ; v++)
	{
		j = Root (parent, v);
		for (k=0 ; k<numroots ; k++)
			if (roots[k] == j)
				break;
		if (k == numroots)
		{
			if (numroots == 4)
			{
				free (parent);
				return;
			}
			roots[numroots] = j;
			sizes[numroots++] = 0;
		}
		sizes[k]++;
	}

	hm->vertpart = malloc (n);
	for (v=0 ; v<n ; v++)
	{
		j = Root (parent, v);
		for (k=0 ; roots[k] != j ; k++)
			;
		hm->vertpart[v] = sizes[k] == 38 ? HP_GUN : sizes[k] == 16 ? HP_AXE : sizes[k] == 9 ? HP_FLASH : sizes[k] == 149 ? HP_BODY : 255;
		if (hm->vertpart[v] == 255)
			numroots = 0;	// not id's player
	}
	free (parent);
	if (numroots != 4)
		return;

	// which strips are which
	hm->numstrips = 0;
	for (i=0 ; order[i] ; i += 1 + 2 * abs (order[i]))
		hm->numstrips++;
	hm->hidegun = malloc (hm->numstrips);
	hm->flashonly = malloc (hm->numstrips);
	hm->hideflash = malloc (hm->numstrips);
	at = 0;
	for (i=0, j=0 ; order[i] ; i += 1 + 2 * count, j++)
	{
		count = abs (order[i]);
		part = hm->vertpart[vorder[at]];
		for (k=0 ; k<count ; k++)
			if (hm->vertpart[vorder[at + k]] != part)
				return;		// a strip across pieces: can't happen in a model as made
		at += count;
		hm->hidegun[j] = part == HP_GUN || part == HP_FLASH;
		hm->flashonly[j] = part != HP_FLASH;
		hm->hideflash[j] = part == HP_FLASH;
	}

	// the gun in the reference frame
	hm->gunverts = malloc (38 * sizeof(int));
	hm->rest = malloc (38 * sizeof(vec3_t));
	hm->numgun = 0;
	for (v=0 ; v<n ; v++)
		if (hm->vertpart[v] == HP_GUN)
		{
			hm->gunverts[hm->numgun] = v;
			RealVert (hdr, &src[hdr->frames[ref].firstpose * n + v], hm->rest[hm->numgun]);
			hm->numgun++;
		}

	// and how it moves in every pose
	hm->numposes = hdr->numposes;
	hm->poses = calloc (hdr->numposes, sizeof(heldpose_t));
	moved = malloc (38 * sizeof(vec3_t));
	for (f=0 ; f<hdr->numframes ; f++)
		for (p=hdr->frames[f].firstpose ; p<hdr->frames[f].firstpose + hdr->frames[f].numposes && p<hdr->numposes ; p++)
		{
			hp = &hm->poses[p];
			if (!Q_strncasecmp (hdr->frames[f].name, "ax", 2))
				continue;
			hp->held = true;
			for (i=0 ; i<hm->numgun ; i++)
				RealVert (hdr, &src[p * n + hm->gunverts[i]], moved[i]);
			FitMotion (hm->rest, moved, hm->numgun, hp->q, hp->t);
			QuatMat (hp->q, m);
			sq = 0;
			for (i=0 ; i<hm->numgun ; i++)
			{
				Turn (m, hm->rest[i], c);
				VectorAdd (c, hp->t, c);
				VectorSubtract (c, moved[i], d);
				sq += DotProduct (d, d);
			}
			// the worst of id's is .28 of a unit; vertices only land on every third or so
			if (sqrt (sq / hm->numgun) > 0.5)
			{
				Con_DPrintf ("%s: %s's gun doesn't move whole\n", hm->name, hdr->frames[f].name);
				free (moved);
				return;
			}
			c[0] = c[1] = c[2] = 0;
			for (v=0, k=0 ; v<n ; v++)
				if (hm->vertpart[v] == HP_FLASH)
				{
					RealVert (hdr, &src[p * n + v], d);
					VectorAdd (c, d, c);
					k++;
				}
			VectorScale (c, 1.0f / k, c);
			VectorSubtract (c, hp->t, c);
			// out past the old barrel, in the gun's own frame
			hp->flash = m[0][0]*c[0] + m[1][0]*c[1] + m[2][0]*c[2] > 15;
		}
	free (moved);
	hm->holds = true;
}

static heldmodel_t *HeldModel (model_t *m)
{
	heldmodel_t	*hm;
	aliashdr_t	*hdr;
	int			i;

	if (!m || m->type != mod_alias)
		return NULL;
	for (i=0 ; i<numheldmodels ; i++)
		if (heldmodels[i].model == m && !strcmp (heldmodels[i].name, m->name))
			return heldmodels[i].holds ? &heldmodels[i] : NULL;
	// only a model with as many vertices as id's player could be one
	hdr = (aliashdr_t *)Mod_Extradata (m);
	if (hdr->numverts != 149 + 38 + 16 + 9 || numheldmodels == MAX_HELDMODELS)
		return NULL;
	hm = &heldmodels[numheldmodels++];
	memset (hm, 0, sizeof(*hm));
	hm->model = m;
	Q_strncpy (hm->name, m->name, sizeof(hm->name) - 1);
	Analyse (hm, hdr);
	return hm->holds ? hm : NULL;
}

/*
=============================================================================

WHICH WEAPON

=============================================================================
*/

static int		heardweapon[MAX_SCOREBOARD + 1];

typedef struct
{
	qboolean	valid;
	vec3_t		origin;
	int			frame;
	int			weapon;
} fallen_t;

static fallen_t	fallen[MAX_SCOREBOARD + 1];		// each player where they last lay dead
static fallen_t	corpses[MAX_EDICTS];			// what each corpse was matched to

void R_ClearHeld (void)
{
	int		i;

	memset (heardweapon, 0, sizeof(heardweapon));
	memset (fallen, 0, sizeof(fallen));
	memset (corpses, 0, sizeof(corpses));
	// load the weapons now, not on the first shot
	if (HeldModel (Mod_ForName ("progs/player.mdl", false)))
		for (i=0 ; i<NUM_SHAPES ; i++)
			shapes[i].model = Mod_ForName (shapes[i].name, false);
}

/*
================
R_HeldSound

What a player fired, by its sound
================
*/
void R_HeldSound (int ent, sfx_t *sfx)
{
	static const struct { char *sound; int weapon; } sounds[] =
	{
		{"weapons/guncock.wav", IT_SHOTGUN},
		{"weapons/shotgn2.wav", IT_SUPER_SHOTGUN},
		{"weapons/rocket1i.wav", IT_NAILGUN},
		{"weapons/spike2.wav", IT_SUPER_NAILGUN},
		{"weapons/grenade.wav", IT_GRENADE_LAUNCHER},
		{"weapons/sgun1.wav", IT_ROCKET_LAUNCHER},
		{"weapons/lstart.wav", IT_LIGHTNING},
		{"weapons/lhit.wav", IT_LIGHTNING},
		{"weapons/ax1.wav", IT_AXE},
	};
	int		i;

	if (ent < 1 || ent > MAX_SCOREBOARD || !sfx)
		return;
	for (i=0 ; i<sizeof(sounds)/sizeof(sounds[0]) ; i++)
		if (!strcmp (sfx->name, sounds[i].sound))
			heardweapon[ent] = sounds[i].weapon;
}

static qboolean DeathFrame (entity_t *e)
{
	aliashdr_t	*hdr = (aliashdr_t *)Mod_Extradata (e->model);
	char		*name;

	if (e->frame < 0 || e->frame >= hdr->numframes)
		return false;
	name = hdr->frames[e->frame].name;
	return !Q_strncasecmp (name, "death", 5) || !Q_strncasecmp (name, "axdeth", 6);
}

static int PlayerWeapon (int num)
{
	if (sv.active && num <= svs.maxclients)
		return (int)EDICT_NUM (num)->v.weapon;
	if (num == cl.viewentity)
		return cl.stats[STAT_ACTIVEWEAPON];
	return heardweapon[num];
}

/*
================
R_HeldWeapon

The weapon an entity holds in place of its own gun, by its bit; 0 for
its own gun, or for a model that holds none
================
*/
int R_HeldWeapon (entity_t *e)
{
	int			num = e - cl_entities, k;
	fallen_t	*c;
	vec3_t		d;

	if (!ENHANCED (r_heldweapons) || num < 1 || num >= MAX_EDICTS || !HeldModel (e->model))
		return 0;
	if (num <= cl.maxclients && num <= MAX_SCOREBOARD)
		return PlayerWeapon (num);

	// a corpse: where a player lay dead, as they lay
	c = &corpses[num];
	VectorSubtract (c->origin, e->origin, d);
	if (c->valid && (c->frame != e->frame || DotProduct (d, d) > 1))
		c->valid = false;
	if (c->valid)
		return c->weapon;
	for (k=1 ; k<=cl.maxclients && k<=MAX_SCOREBOARD ; k++)
	{
		VectorSubtract (fallen[k].origin, e->origin, d);
		if (fallen[k].valid && fallen[k].frame == e->frame && DotProduct (d, d) <= 64)
		{
			c->valid = true;
			c->frame = e->frame;
			VectorCopy (e->origin, c->origin);
			c->weapon = fallen[k].weapon;
			fallen[k].valid = false;
			return c->weapon;
		}
	}
	return 0;
}

/*
================
R_HeldTrack

Each frame, for every entity: where each player lies dead, for the corpse
they leave
================
*/
void R_HeldTrack (int num, entity_t *e)
{
	if (num < 1 || num > cl.maxclients || num > MAX_SCOREBOARD || !HeldModel (e->model) || !DeathFrame (e))
		return;
	fallen[num].valid = true;
	VectorCopy (e->origin, fallen[num].origin);
	fallen[num].frame = e->frame;
	fallen[num].weapon = PlayerWeapon (num);
}

/*
=============================================================================

DRAWING

=============================================================================
*/

static heldshape_t *ShapeFor (int weapon)
{
	int		i;

	for (i=0 ; i<NUM_SHAPES ; i++)
		if (shapes[i].weapon == weapon)
		{
			if (!shapes[i].model)
				shapes[i].model = Mod_ForName (shapes[i].name, false);
			return shapes[i].model && shapes[i].model->type == mod_alias ? &shapes[i] : NULL;
		}
	return NULL;
}

/*
================
LiftedSkin

The pickup's skin with each colour moved along its own row of the
palette (rows of 16 are ramps of one hue, some of them backwards) to the
one nearest the brightness wanted.  The last two rows are fullbright and
stay as they are.
================
*/
static int LiftedSkin (heldshape_t *s)
{
	extern qboolean	gl_fullbright_mask;
	aliashdr_t	*hdr = (aliashdr_t *)Mod_Extradata (s->model);
	float		lift = pow (s->lift, fminf (fmaxf (r_heldweaponlift.value, 0), 2)), lum[256], off, best;
	byte		table[256], *texels, *lifted;
	char		name[MAX_QPATH + 16];
	int			i, j, row, size;

	if (s->texlift == lift + 1)
		return s->texnum;
	for (i=0 ; i<256 ; i++)
		lum[i] = 0.299f * host_basepal[i*3] + 0.587f * host_basepal[i*3+1] + 0.114f * host_basepal[i*3+2];
	for (i=0 ; i<256 ; i++)
	{
		table[i] = i;
		if (i >= 224)
			continue;
		row = i & ~15;
		best = 1e9;
		for (j=row ; j<row+16 ; j++)
		{
			off = fabs (lum[j] - lum[i] * lift);
			if (off < best)
			{
				best = off;
				table[i] = j;
			}
		}
	}
	size = hdr->skinwidth * hdr->skinheight;
	texels = (byte *)hdr + hdr->texels[0];
	lifted = malloc (size);
	for (i=0 ; i<size ; i++)
		lifted[i] = table[texels[i]];
	sprintf (name, "%s_held_%.2f", s->name, lift);
	gl_fullbright_mask = true;
	s->texnum = GL_LoadTexture (name, hdr->skinwidth, hdr->skinheight, lifted, true, false);
	gl_fullbright_mask = false;
	free (lifted);
	s->texlift = lift + 1;
	return s->texnum;
}

// the gun's motion and what's drawn for it, from R_HeldBegin to R_HeldDraw
static struct
{
	heldmodel_t	*hm;
	heldshape_t	*shape;
	float		m[3][3];		// the gun's turn
	vec3_t		t;				// and move
	qboolean	flash;
	int			pose0, pose1;
	float		blend;
} cur;

static qboolean GunMotion (heldmodel_t *hm, int pose0, int pose1, float blend, float m[3][3], vec3_t t)
{
	heldpose_t	*p0, *p1;
	float		q[4], s, len;
	int			k;

	if (pose0 < 0 || pose0 >= hm->numposes || pose1 < 0 || pose1 >= hm->numposes)
		return false;
	p0 = &hm->poses[pose0];
	p1 = &hm->poses[pose1];
	if (!p1->held)
		return false;
	if (!p0->held)
		p0 = p1;
	s = p0->q[0]*p1->q[0] + p0->q[1]*p1->q[1] + p0->q[2]*p1->q[2] + p0->q[3]*p1->q[3] < 0 ? -1 : 1;
	len = 0;
	for (k=0 ; k<4 ; k++)
	{
		q[k] = p0->q[k] + (s * p1->q[k] - p0->q[k]) * blend;
		len += q[k] * q[k];
	}
	len = sqrt (len);
	for (k=0 ; k<4 ; k++)
		q[k] /= len;
	QuatMat (q, m);
	for (k=0 ; k<3 ; k++)
		t[k] = p0->t[k] + (p1->t[k] - p0->t[k]) * blend;
	return true;
}

// the pickup model's own space to the gun's, as a GL matrix
static void PlaceMatrix (heldshape_t *s, float m[3][3], vec3_t t, float out[16])
{
	vec3_t	a, b;
	int		i, j;

	// p -> m (gunhand + scale (p - grip)) + t
	VectorMA (gunhand, -s->scale, s->grip, a);
	Turn (m, a, b);
	for (j=0 ; j<3 ; j++)
	{
		for (i=0 ; i<3 ; i++)
			out[j*4 + i] = m[i][j] * s->scale;
		out[j*4 + 3] = 0;
		out[12 + j] = b[j] + t[j];
	}
	out[15] = 1;
}

byte *R_HeldFlashOff (model_t *m, int pose0, int pose1)
{
	heldmodel_t *hm = HeldModel (m);

	// The stock model hides the flash inside the body. Don't draw
	// it traveling back from the muzzle as the arms recoil.
	if (hm && pose0 >= 0 && pose0 < hm->numposes && pose1 >= 0 && pose1 < hm->numposes
		&& hm->poses[pose0].flash && !hm->poses[pose1].flash)
		return hm->hideflash;
	return NULL;
}

/*
================
ViewFlash

The flash of one of Quake's own guns in view: a small piece no triangle joins
to the rest, kept inside the gun and out at the end of its barrel in a frame
it fires in.  NULL for a gun without one
================
*/
typedef struct
{
	char	name[MAX_QPATH];
	int		numverts;
	byte	*hide;				// per strip, NULL for none
	vec3_t	at;					// where it comes out, in the gun's own space
} viewflash_t;

static viewflash_t *ViewFlash (model_t *m)
{
	static viewflash_t	known[16];
	static int	next;
	viewflash_t	*vf;
	aliashdr_t	*hdr;
	mtriangle_t	*tris;
	trivertx_t	*src;
	int			*order, *vorder, *parent, i, j, v, n, f, count, root = -1, strips, at;
	float		x, rest, far, best = 18, least;
	vec3_t		p;

	if (!m || m->type != mod_alias)
		return NULL;
	hdr = (aliashdr_t *)Mod_Extradata (m);
	n = hdr->numverts;
	for (i=0, vf=known ; i<16 ; i++, vf++)
		if (vf->numverts == n && !strcmp (vf->name, m->name))
			return vf->hide ? vf : NULL;
	vf = &known[next++ % 16];
	free (vf->hide);
	memset (vf, 0, sizeof(*vf));
	snprintf (vf->name, sizeof(vf->name), "%s", m->name);
	vf->numverts = n;
	if (!hdr->order || !hdr->numposes || !hdr->srcverts)
		return NULL;
	tris = (mtriangle_t *)((byte *)hdr + hdr->srctris);
	src = (trivertx_t *)((byte *)hdr + hdr->srcverts);
	if (strncmp (m->name, "progs/v_", 8))
		return NULL;			// Quake II's have none: Barrel
	order = (int *)((byte *)hdr + hdr->commands);
	vorder = (int *)((byte *)hdr + hdr->order);

	parent = malloc (n * sizeof(int));
	for (v=0 ; v<n ; v++)
		parent[v] = v;
	for (i=0 ; i<hdr->numtris ; i++)
	{
		j = Root (parent, tris[i].vertindex[0]);
		parent[Root (parent, tris[i].vertindex[1])] = j;
		parent[Root (parent, tris[i].vertindex[2])] = j;
	}
	for (i=0 ; i<n ; i++)
	{
		if (Root (parent, i) != i)
			continue;
		rest = 0;
		for (f=0 ; f<hdr->numposes ; f++)
		{
			far = 0;
			least = 1e9;
			for (v=0, count=0 ; v<n ; v++)
				if (Root (parent, v) == i)
				{
					RealVert (hdr, &src[f * n + v], p);
					far += p[0];
					least = fminf (least, p[0]);
					count++;
				}
			if (count > 16)
				break;
			x = far / count;
			if (!f)
				rest = x;
			if (rest > 17 || x - rest <= best)
				continue;
			best = x - rest;
			root = i;
			VectorCopy (vec3_origin, vf->at);
			for (v=0 ; v<n ; v++)
				if (Root (parent, v) == i)
				{
					RealVert (hdr, &src[f * n + v], p);
					VectorAdd (vf->at, p, vf->at);
				}
			VectorScale (vf->at, 1.0f / count, vf->at);
			vf->at[0] = least;
		}
	}
	if (root >= 0)
	{
		for (i=0, strips=0 ; order[i] ; i += 1 + 2 * abs (order[i]))
			strips++;
		vf->hide = malloc (strips);
		for (i=0, j=0, at=0 ; order[i] ; i += 1 + 2 * abs (order[i]), j++)
		{
			vf->hide[j] = Root (parent, vorder[at]) == root;
			at += abs (order[i]);
		}
	}
	free (parent);
	return vf->hide ? vf : NULL;
}

// The end of the barrel of one of Quake II's, as it's held now: what's furthest forward
static qboolean Barrel (entity_t *e, vec3_t at)
{
	aliashdr_t	*hdr;
	trivertx_t	*src;
	vec3_t		p;
	float		far = -1e9;
	int			v, count = 0;

	if (!e->model || e->model->type != mod_alias)
		return false;
	hdr = (aliashdr_t *)Mod_Extradata (e->model);
	if (!hdr->srcverts || e->frame < 0 || e->frame >= hdr->numframes)
		return false;
	src = (trivertx_t *)((byte *)hdr + hdr->srcverts) + hdr->frames[e->frame].firstpose * hdr->numverts;
	for (v=0 ; v<hdr->numverts ; v++)
	{
		RealVert (hdr, &src[v], p);
		far = fmaxf (far, p[0]);
	}
	VectorCopy (vec3_origin, at);
	for (v=0 ; v<hdr->numverts ; v++)
	{
		RealVert (hdr, &src[v], p);
		if (p[0] < far - 2)
			continue;
		VectorAdd (at, p, at);
		count++;
	}
	VectorScale (at, 1.0f / count, at);
	at[0] = far;
	return true;
}

// Where the flash of the gun in view comes out, in the world: false if it hasn't one
qboolean R_ViewFlashAt (vec3_t out)
{
	viewflash_t	*vf = ViewFlash (cl.viewent.model);
	vec3_t		fwd, right, up, at;

	if (vf)
		VectorCopy (vf->at, at);
	if (!vf && !Barrel (&cl.viewent, at))
		return false;
	AngleVectors (r_refdef.viewangles, fwd, right, up);
	VectorMA (cl.viewent.origin, at[0], fwd, out);
	VectorMA (out, -at[1], right, out);
	VectorMA (out, at[2], up, out);
	return true;
}

/*
================
R_HeldBegin

Whether an entity shown in these poses holds a weapon of its own: if so,
the strips of its gun and flash are left out of it (gl_aliasskip), and
R_HeldDraw draws what's in their place. For the built-in gun the same
call pair can hide just the flash as it goes out.
================
*/
qboolean R_HeldBegin (entity_t *e, aliashdr_t *hdr, int pose0, int pose1, float blend)
{
	if (e == &cl.viewent && R_UpWeapons ())
	{	// upQuake's flash is in its place
		viewflash_t	*vf = ViewFlash (e->model);

		cur.shape = NULL;
		gl_aliasskip = vf ? vf->hide : NULL;
		return vf != NULL;
	}
	if (e == &cl.viewent || !(cur.hm = HeldModel (e->model)))
		return false;
	cur.shape = ShapeFor (R_HeldWeapon (e));
	if (!cur.shape)
	{
		gl_aliasskip = R_UpWeapons () ? cur.hm->hideflash : R_HeldFlashOff (e->model, pose0, pose1);
		return gl_aliasskip != NULL;
	}
	if (!GunMotion (cur.hm, pose0, pose1, blend, cur.m, cur.t))
		return false;
	cur.flash = cur.hm->poses[pose1].flash && !R_UpWeapons ();
	cur.pose0 = pose0;
	cur.pose1 = pose1;
	cur.blend = blend;
	gl_aliasskip = cur.hm->hidegun;
	return true;
}

/*
================
R_HeldDraw

After R_HeldBegin and the body: the flash at the new barrel and the
weapon, in the entity's space (R_RotateForEntity, without the model's
scale).  A shadow's caster takes the weapon alone, bare.
================
*/
void R_HeldDraw (aliashdr_t *hdr, qboolean caster)
{
	extern int		lastposes[2];
	extern float	lastblend;
	aliashdr_t	*pk;
	heldshape_t	*s = cur.shape;
	float		gl[16];
	vec3_t		a, move;
	int			last0 = lastposes[0], last1 = lastposes[1];
	float		lastb = lastblend;

	gl_aliasskip = NULL;
	if (!s)
		return;
	if (cur.flash && !caster)
	{
		VectorSubtract (s->muzzle, s->grip, a);
		VectorScale (a, s->scale, a);
		VectorAdd (a, gunhand, a);
		VectorSubtract (a, gunmuzzle, a);
		Turn (cur.m, a, move);
		glPushMatrix ();
		glTranslatef (move[0] + hdr->scale_origin[0], move[1] + hdr->scale_origin[1], move[2] + hdr->scale_origin[2]);
		glScalef (hdr->scale[0], hdr->scale[1], hdr->scale[2]);
		gl_aliasskip = cur.hm->flashonly;
		GL_DrawAliasFrame (hdr, cur.pose0, cur.pose1, cur.blend);
		gl_aliasskip = NULL;
		glPopMatrix ();
	}

	pk = (aliashdr_t *)Mod_Extradata (s->model);
	PlaceMatrix (s, cur.m, cur.t, gl);
	glPushMatrix ();
	glMultMatrixf (gl);
	glTranslatef (pk->scale_origin[0], pk->scale_origin[1], pk->scale_origin[2]);
	glScalef (pk->scale[0], pk->scale[1], pk->scale[2]);
	if (!caster)
	{
		GLSL_SetModelWounds (0);		// the body's are on its own skin
		GL_Bind (LiftedSkin (s));
	}
	GL_DrawAliasFrame (pk, 0, 0, 0);
	glPopMatrix ();
	c_alias_polys += pk->numtris;

	lastposes[0] = last0;
	lastposes[1] = last1;
	lastblend = lastb;
	cur.shape = NULL;
}

/*
================
R_HeldMuzzle

The end of the barrel of the gun in a player's hands, in the world as
they're drawn this frame: where their lightning comes out.  False in a
pose with no gun out.
================
*/
qboolean R_HeldMuzzle (entity_t *e, vec3_t out)
{
	heldmodel_t	*hm;
	heldshape_t	*s;
	float		m[3][3], blend, sy, cy, sp, cp, sr, cr;
	vec3_t		t, a, p;
	int			pose0, pose1;

	if (e == &cl.viewent || !(hm = HeldModel (e->model)))
		return false;
	R_AliasLerp (e, (aliashdr_t *)Mod_Extradata (e->model), &pose0, &pose1, &blend);
	if (!GunMotion (hm, pose0, pose1, blend, m, t))
		return false;
	if ((s = ShapeFor (R_HeldWeapon (e))))
	{	// the pickup in the hand, as PlaceMatrix puts it
		VectorSubtract (s->muzzle, s->grip, a);
		VectorMA (gunhand, s->scale, a, a);
	}
	else
		VectorCopy (gunmuzzle, a);		// the gun the player is built with
	if (Rag_LightningMuzzle (e, a, out))
		return true;
	Turn (m, a, p);
	VectorAdd (p, t, p);

	// R_RotateForEntity: yaw about z, then -pitch about y, then roll about x
	sy = sin (e->angles[1] * M_PI / 180);	cy = cos (e->angles[1] * M_PI / 180);
	sp = sin (-e->angles[0] * M_PI / 180);	cp = cos (-e->angles[0] * M_PI / 180);
	sr = sin (e->angles[2] * M_PI / 180);	cr = cos (e->angles[2] * M_PI / 180);
	out[0] = e->origin[0] + cy*cp*p[0] + (cy*sp*sr - sy*cr)*p[1] + (cy*sp*cr + sy*sr)*p[2];
	out[1] = e->origin[1] + sy*cp*p[0] + (sy*sp*sr + cy*cr)*p[1] + (sy*sp*cr - cy*sr)*p[2];
	out[2] = e->origin[2] - sp*p[0] + cp*sr*p[1] + cp*cr*p[2];
	return true;
}

/*
=============================================================================

ON A BODY (gl_ragdoll.c)

=============================================================================
*/

// HP_ of each vertex of a model that holds weapons, else NULL
const byte *R_HeldParts (model_t *m)
{
	heldmodel_t	*hm = HeldModel (m);

	return hm ? hm->vertpart : NULL;
}

/*
================
R_HeldPlace

Where the weapon sits for a model whose vertices are at these points (in
any space): a 3x4 from the pickup model's own space to that one
================
*/
qboolean R_HeldPlace (model_t *model, int weapon, vec3_t *verts, float out[3][4])
{
	heldmodel_t	*hm = HeldModel (model);
	heldshape_t	*s;
	vec3_t		moved[38], t;
	float		m[3][3], q[4], gl[16];
	int			i, j;

	if (!hm || !(s = ShapeFor (weapon)))
		return false;
	for (i=0 ; i<hm->numgun ; i++)
		VectorCopy (verts[hm->gunverts[i]], moved[i]);
	FitMotion (hm->rest, moved, hm->numgun, q, t);
	QuatMat (q, m);
	PlaceMatrix (s, m, t, gl);
	for (i=0 ; i<3 ; i++)
		for (j=0 ; j<4 ; j++)
			out[i][j] = gl[j*4 + i];
	return true;
}

/*
================
R_HeldLiving

A body drawn from its own vertices as it lives (a living rig, gl_ragdoll.c),
in this pose of its animation: whether a weapon stands in for its own gun,
as R_HeldBegin has it (not for its own gun, nor in a pose with the gun put
away), and if so where it's placed and how far its own flash moves to show
at the new barrel, while the pose shows the flash
================
*/
qboolean R_HeldLiving (model_t *model, int weapon, int pose, vec3_t *verts, float place[3][4],
	vec3_t flashmove, qboolean *flash)
{
	heldmodel_t	*hm = HeldModel (model);
	heldshape_t	*s;
	vec3_t		moved[38], t, a;
	float		m[3][3], q[4], gl[16];
	int			i, j;

	*flash = false;
	if (!hm || !(s = ShapeFor (weapon)) || pose < 0 || pose >= hm->numposes || !hm->poses[pose].held)
		return false;
	for (i=0 ; i<hm->numgun ; i++)
		VectorCopy (verts[hm->gunverts[i]], moved[i]);
	FitMotion (hm->rest, moved, hm->numgun, q, t);
	QuatMat (q, m);
	PlaceMatrix (s, m, t, gl);
	for (i=0 ; i<3 ; i++)
		for (j=0 ; j<4 ; j++)
			place[i][j] = gl[j*4 + i];
	*flash = hm->poses[pose].flash;
	VectorSubtract (s->muzzle, s->grip, a);
	VectorScale (a, s->scale, a);
	VectorAdd (a, gunhand, a);
	VectorSubtract (a, gunmuzzle, a);
	Turn (m, a, flashmove);
	return true;
}

/*
================
R_HeldBox

The box of a weapon placed so: its middle, its axes as the columns of
rot, and its half sizes
================
*/
void R_HeldBox (int weapon, float place[3][4], vec3_t center, float rot[3][3], vec3_t half)
{
	heldshape_t	*s = ShapeFor (weapon);
	aliashdr_t	*pk;
	trivertx_t	*v;
	vec3_t		mins, maxs, p, mid;
	int			i, k;

	if (!s)
		return;
	pk = (aliashdr_t *)Mod_Extradata (s->model);
	v = (trivertx_t *)((byte *)pk + pk->srcverts);
	mins[0] = mins[1] = mins[2] = 1e9;
	maxs[0] = maxs[1] = maxs[2] = -1e9;
	for (i=0 ; i<pk->numverts ; i++)
	{
		RealVert (pk, &v[i], p);
		for (k=0 ; k<3 ; k++)
		{
			mins[k] = fminf (mins[k], p[k]);
			maxs[k] = fmaxf (maxs[k], p[k]);
		}
	}
	for (k=0 ; k<3 ; k++)
	{
		mid[k] = (mins[k] + maxs[k]) * 0.5f;
		half[k] = (maxs[k] - mins[k]) * 0.5f * s->scale;
	}
	for (i=0 ; i<3 ; i++)
	{
		center[i] = place[i][0]*mid[0] + place[i][1]*mid[1] + place[i][2]*mid[2] + place[i][3];
		for (k=0 ; k<3 ; k++)
			rot[i][k] = place[i][k] / s->scale;
	}
}

/*
================
R_HeldDrawPlaced

A weapon drawn where place puts it, in the light given (as an alias
model is lit: shadelight and its tint); bare for a shadow's caster
================
*/
void R_HeldDrawPlaced (int weapon, float place[3][4], float light, vec3_t tint, qboolean caster)
{
	extern float	shadelight, *shadedots;
	extern vec3_t	shadetint;
	extern float	r_avertexnormal_dots[16][256];
	heldshape_t	*s = ShapeFor (weapon);
	aliashdr_t	*pk;
	float		gl[16], oldlight = shadelight, *olddots = shadedots;
	vec3_t		oldtint;
	int			i, j;

	if (!s)
		return;
	pk = (aliashdr_t *)Mod_Extradata (s->model);
	for (i=0 ; i<3 ; i++)
		for (j=0 ; j<4 ; j++)
			gl[j*4 + i] = place[i][j];
	gl[3] = gl[7] = gl[11] = 0;
	gl[15] = 1;
	VectorCopy (shadetint, oldtint);
	if (!caster)
	{
		shadelight = light;
		VectorCopy (tint, shadetint);
		shadedots = r_avertexnormal_dots[0];
		GLSL_SetModelWounds (0);
		GL_Bind (LiftedSkin (s));
	}
	glPushMatrix ();
	glMultMatrixf (gl);
	glTranslatef (pk->scale_origin[0], pk->scale_origin[1], pk->scale_origin[2]);
	glScalef (pk->scale[0], pk->scale[1], pk->scale[2]);
	GL_DrawAliasFrame (pk, 0, 0, 0);
	glPopMatrix ();
	shadelight = oldlight;
	shadedots = olddots;
	VectorCopy (oldtint, shadetint);
}

void R_HeldInit (void)
{
	Cvar_RegisterVariable (&r_heldweapons);
	Cvar_RegisterVariable (&r_heldweaponlift);
}
