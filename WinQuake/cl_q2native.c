/*
Copyright (C) 1997-2001 Id Software, Inc.
Copyright (C) 2026 the upQuake developers
Modified by the upQuake developers on 2026-12-29 and 2026-12-30.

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
cl_q2native.c -- what Quake II's own game shows

The things in it, the flashes and sounds its client made for them, the
player's eyes and gun, and the status bar, which the game itself lays out.
From id's cl_ents.c, cl_fx.c, cl_tent.c, cl_scrn.c and cl_inv.c.
*/

#include "quakedef.h"
#include "upfx.h"
#include "gameplay.h"
#include "q2native.h"

// id's, of the entities
#define	EF_Q2ROTATE			0x00000001
#define	EF_Q2GIB			0x00000002
#define	EF_Q2BLASTER		0x00000008
#define	EF_Q2ROCKET			0x00000010
#define	EF_Q2GRENADE		0x00000020
#define	EF_Q2HYPERBLASTER	0x00000040
#define	EF_Q2BFG			0x00000080
#define	EF_Q2COLOR_SHELL	0x00000100
#define	EF_Q2POWERSCREEN	0x00000200
#define	EF_Q2ANIM01			0x00000400
#define	EF_Q2ANIM23			0x00000800
#define	EF_Q2ANIM_ALL		0x00001000
#define	EF_Q2ANIM_ALLFAST	0x00002000
#define	EF_Q2FLIES			0x00004000
#define	EF_Q2QUAD			0x00008000
#define	EF_Q2PENT			0x00010000

#define	RF_FULLBRIGHT		8
#define	RF_TRANSLUCENT		32
#define	RF_BEAM				128
#define	RF_GLOW				512
#define	RF_SHELL_RED		1024
#define	RF_SHELL_GREEN		2048
#define	RF_SHELL_BLUE		4096

#define	RDF_UNDERWATER		1

enum {EV_NONE, EV_ITEM_RESPAWN, EV_FOOTSTEP, EV_FALLSHORT, EV_FALL, EV_FALLFAR, EV_PLAYER_TELEPORT, EV_OTHER_TELEPORT};

enum {Q2TE_GUNSHOT, Q2TE_BLOOD, Q2TE_BLASTER, Q2TE_RAILTRAIL, Q2TE_SHOTGUN, Q2TE_EXPLOSION1, Q2TE_EXPLOSION2, Q2TE_ROCKET_EXPLOSION,
	Q2TE_GRENADE_EXPLOSION, Q2TE_SPARKS, Q2TE_SPLASH, Q2TE_BUBBLETRAIL, Q2TE_SCREEN_SPARKS, Q2TE_SHIELD_SPARKS, Q2TE_BULLET_SPARKS,
	Q2TE_LASER_SPARKS, Q2TE_PARASITE_ATTACK, Q2TE_ROCKET_EXPLOSION_WATER, Q2TE_GRENADE_EXPLOSION_WATER, Q2TE_MEDIC_CABLE_ATTACK,
	Q2TE_BFG_EXPLOSION, Q2TE_BFG_BIGEXPLOSION, Q2TE_BOSSTPORT, Q2TE_BFG_LASER, Q2TE_GRAPPLE_CABLE, Q2TE_WELDING_SPARKS,
	Q2TE_GREENBLOOD, Q2TE_BLUEHYPERBLASTER, Q2TE_PLASMA_EXPLOSION, Q2TE_TUNNEL_SPARKS};

#define	bound(low, x, high)		((x) < (low) ? (low) : (x) > (high) ? (high) : (x))
#define	VectorSet(v, x, y, z)	((v)[0] = (x), (v)[1] = (y), (v)[2] = (z))

// places in ps.stats
enum {Q2STAT_HEALTH_ICON, Q2STAT_HEALTH, Q2STAT_AMMO_ICON, Q2STAT_AMMO, Q2STAT_ARMOR_ICON, Q2STAT_ARMOR, Q2STAT_SELECTED_ICON,
	Q2STAT_PICKUP_ICON, Q2STAT_PICKUP_STRING, Q2STAT_TIMER_ICON, Q2STAT_TIMER, Q2STAT_HELPICON, Q2STAT_SELECTED_ITEM,
	Q2STAT_LAYOUTS, Q2STAT_FRAGS, Q2STAT_FLASHES};

#define	PM_DEAD			2
#define	PLAYER			1
#define	LIGHT_KEYS		(MAX_EDICTS)		// past any of Quake's
#define	ATTN_LOOPED		3
#define	CHAN_BODY		4
#define	CHAN_WEAPON		1

/*
==============================================================================

ITS FILES

==============================================================================
*/

#define	MAX_NAMES		256

static struct {char name[MAX_QPATH]; model_t *model; qboolean asked; const q2qlook_t *look;}	drawn[MAX_NAMES];
static struct {char name[MAX_QPATH]; sfx_t *sfx;}						loops[MAX_NAMES];

static model_t *FileModel (const char *name)
{
	char	full[MAX_QPATH];

	if (snprintf (full, sizeof(full), Q2_PLAIN "%s", name) >= (int)sizeof(full))
		return NULL;
	return Mod_ForName (full, false);
}

static model_t *IndexModel (int index)
{
	const char	*name;
	int			i;

	if (index <= 0 || index >= MAX_NAMES)
		return NULL;
	if (index == 255)
		return Mod_ForName ("q2:players/male/weapon.md2", false);
	name = Q2N_Game ()->ConfigString (Q2G_CS_MODELS + index);
	if (drawn[index].asked && !strcmp (drawn[index].name, name))
		return drawn[index].model;
	drawn[index].asked = true;
	drawn[index].look = NULL;
	snprintf (drawn[index].name, sizeof(drawn[0].name), "%s", name);
	i = atoi (name + (name[0] == '*'));
	if (name[0] == '#')
		return NULL;			// not a model: a gun a player's body can have
	if (name[0] == '*')
		drawn[index].model = i > 0 && i < sv.worldmodel->numsubmodels ? sv.models[i + 1] : NULL;
	else if (!strncmp (name, "quake:", 6))
		drawn[index].model = Mod_ForName ((char *)name + 6, false);
	else if (IS_QUAKE3 (name))
		drawn[index].model = Mod_ForName ((char *)name, false);
	else if (q2n_quake3 && CL_Q2Q3Look (name) && (drawn[index].model = Mod_ForName ((char *)CL_Q2Q3Look (name), false)) != NULL)
		;
	else if (q2n_quake && (drawn[index].look = CL_Q2QLook (name)) != NULL
		&& (drawn[index].model = Mod_ForName ((char *)drawn[index].look->quake, false)) != NULL)
		;
	else
		drawn[index].model = strstr (name, ".md2") || strstr (name, ".sp2") ? FileModel (name) : NULL;
	return drawn[index].model;
}

// The body's own sounds have a star for a name
static sfx_t *Sample (const char *name, qboolean looped)
{
	char	full[MAX_QPATH];

	if (!strncmp (name, "quake:", 6))
		return S_PrecacheSound ((char *)name + 6);
	if (IS_QUAKE3 (name))
		return S_PrecacheSound ((char *)name);
	if (!name[0] || snprintf (full, sizeof(full), "%s%s%s", looped ? Q2_PLAIN : "q2:", name[0] == '*' ? "player/male/" : "",
		name + (name[0] == '*')) >= (int)sizeof(full))
		return NULL;
	return S_PrecacheSound (full);
}

static sfx_t *IndexLoop (int index)
{
	const char	*name;

	if (index <= 0 || index >= MAX_NAMES)
		return NULL;
	name = Q2N_Game ()->ConfigString (Q2G_CS_SOUNDS + index);
	if (strcmp (loops[index].name, name))
	{
		snprintf (loops[index].name, sizeof(loops[0].name), "%s", name);
		loops[index].sfx = Sample (name, true);
	}
	return loops[index].sfx;
}

/*
==============================================================================

SOUNDS

==============================================================================
*/

#define	MAX_LATE	16

static struct {int ent, channel; sfx_t *sfx; vec3_t org; float volume, attenuation; double time;}	late[MAX_LATE];

// Quake's attenuation of 1 is silent at 1000 units; id's here at 2080, but for what stands still
static float Carry (float attenuation)
{
	return attenuation == ATTN_LOOPED ? attenuation : attenuation * 0.5f;
}

static void Play (int ent, const vec3_t org, int channel, sfx_t *sfx, float volume, float attenuation, float delay)
{
	vec3_t	at;
	int		i;

	if (!sfx)
		return;
	VectorCopy (org, at);
	if (delay <= 0)
	{
		S_StartSound (ent, channel, sfx, at, volume, Carry (attenuation));
		return;
	}
	for (i=0 ; i<MAX_LATE && late[i].sfx ; i++)
		;
	if (i == MAX_LATE)
		return;
	late[i].ent = ent;
	late[i].channel = channel;
	late[i].sfx = sfx;
	VectorCopy (at, late[i].org);
	late[i].volume = volume;
	late[i].attenuation = attenuation;
	late[i].time = cl.time + delay;
}

static void PlayName (int ent, const vec3_t org, int channel, const char *name, float volume, float attenuation, float delay)
{
	if (ent == PLAYER && q2n_quake)
		name = CL_Q2QSound (name);
	else if (ent == PLAYER && q2n_quake3)
		name = CL_Q2Q3Sound (name);
	Play (ent, org, channel, Sample (name, false), volume, attenuation, delay);
}

void CL_Q2NSound (int ent, const float origin[3], int channel, const char *name, float volume, float attenuation, float delay)
{
	PlayName (ent, origin, channel, name, volume, attenuation, delay);
}

static void LateSounds (void)
{
	int		i;

	for (i=0 ; i<MAX_LATE ; i++)
		if (late[i].sfx && late[i].time <= cl.time)
		{
			S_StartSound (late[i].ent, late[i].channel, late[i].sfx, late[i].org, late[i].volume, Carry (late[i].attenuation));
			late[i].sfx = NULL;
		}
}

/*
==============================================================================

SPARKS, LIGHTS AND BLASTS

==============================================================================
*/

typedef enum {BLAST_MISC, BLAST_FLASH, BLAST_FIRE} blastkind_t;

typedef struct
{
	blastkind_t	kind;
	entity_t	ent;
	double		start;
	int			frames, base;
	float		light, color[3], alpha;
} blast_t;

static const char	*const blastmodels[] = {"models/objects/smoke/tris.md2", "models/objects/flash/tris.md2",
	"models/objects/explode/tris.md2", "models/objects/r_explode/tris.md2"};

#define	MAX_BLASTS	64
static blast_t	blasts[MAX_BLASTS];			// frames 0 is a free one

#define	MAX_CABLES	32
static struct {int ent; vec3_t start, end; double die;}	cables[MAX_CABLES];
static entity_t	links[MAX_CABLES*40];

static float frand (void)
{
	return (rand () & 32767) * (1.0f / 32767);
}

static float crand (void)
{
	return frand () * 2 - 1;
}

static void LightForKey (const vec3_t org, int key, float radius, double lasts, float decay, float r, float g, float b)
{
	dlight_t	*dl = CL_AllocDlight (key);

	VectorCopy (org, dl->origin);
	dl->radius = radius;
	dl->die = cl.time + lasts;
	dl->decay = decay;
	VectorSet (dl->color, r, g, b);
}

static void Light (const vec3_t org, int key, float radius, double lasts, float decay, float r, float g, float b)
{
	LightForKey (org, key ? LIGHT_KEYS + key : 0, radius, lasts, decay, r, g, b);
}

// id's CL_ParticleEffect: some way along dir, and falling
static void Sparks (const vec3_t org, const vec3_t dir, int color, int vary, int reach, int count)
{
	particle_t	*p;
	int			i, j, d;

	for (i=0 ; i<count && (p = R_PartNew ()) != NULL ; i++)
	{
		p->color = CL_Q2Nearest (color + (rand () & vary));
		p->type = pt_grav;
		p->die = cl.time + 0.4 + frand () * 0.3;
		d = rand () & reach;
		for (j=0 ; j<3 ; j++)
		{
			p->org[j] = org[j] + ((rand () & 7) - 4) + d*dir[j];
			p->vel[j] = crand () * 20;
		}
	}
}

static void Burst (const vec3_t org, int color, int vary, int count, float size, float speed, float lasts)
{
	particle_t	*p;
	int			i, j;

	for (i=0 ; i<count && (p = R_PartNew ()) != NULL ; i++)
	{
		p->color = CL_Q2Nearest (color + (rand () & vary));
		p->type = pt_grav;
		p->die = cl.time + lasts * (0.6 + frand () * 0.4);
		for (j=0 ; j<3 ; j++)
		{
			p->org[j] = org[j] + crand () * size;
			p->vel[j] = crand () * speed;
		}
	}
}

// Along a line, each so far apart
static void Trail (const vec3_t from, const vec3_t to, float apart, int color, int vary, float spread, float speed, float rise, float lasts)
{
	particle_t	*p;
	vec3_t		along;
	float		length, at;
	int			j;

	VectorSubtract (to, from, along);
	length = VectorNormalize (along);
	if (length > 600)
		return;						// it's jumped
	for (at=frand () * apart ; at<length && (p = R_PartNew ()) != NULL ; at+=apart)
	{
		p->color = CL_Q2Nearest (color + (rand () & vary));
		p->type = rise < 0 ? pt_grav : pt_static;
		p->die = cl.time + lasts * (0.6 + frand () * 0.4);
		for (j=0 ; j<3 ; j++)
		{
			p->org[j] = from[j] + along[j]*at + crand () * spread;
			p->vel[j] = crand () * speed;
		}
		if (rise > 0)
			p->vel[2] += rise;
	}
}

static void TeleportSparks (const vec3_t org)
{
	particle_t	*p;
	vec3_t		dir;
	float		speed;
	int			i, j, k;

	for (i=-16 ; i<=16 ; i+=8)
		for (j=-16 ; j<=16 ; j+=8)
			for (k=-16 ; k<=32 ; k+=8)
			{
				p = R_PartNew ();
				if (!p)
					return;
				p->color = CL_Q2Nearest (7 + (rand () & 7));
				p->type = pt_grav;
				p->die = cl.time + 0.3 + (rand () & 7) * 0.02;
				p->org[0] = org[0] + i + (rand () & 3);
				p->org[1] = org[1] + j + (rand () & 3);
				p->org[2] = org[2] + k + (rand () & 3);
				VectorSet (dir, j*8, i*8, k*8);
				VectorNormalize (dir);
				speed = 50 + (rand () & 63);
				VectorScale (dir, speed, p->vel);
			}
}

static blast_t *Blast (blastkind_t kind, const vec3_t org, const char *model, int base, int frames, float light, float r, float g, float b)
{
	blast_t	*x = blasts;
	int		i;

	for (i=0 ; i<MAX_BLASTS ; i++)
	{
		if (!blasts[i].frames)
		{
			x = &blasts[i];
			break;
		}
		if (blasts[i].start < x->start)
			x = &blasts[i];
	}
	memset (x, 0, sizeof(*x));
	x->kind = kind;
	x->ent.model = FileModel (model);
	x->ent.colormap = vid.colormap;
	x->ent.q2draw = Q2DRAW_NATIVE | Q2DRAW_FULLBRIGHT;
	VectorCopy (org, x->ent.origin);
	x->start = cl.time - 0.1;
	x->base = base;
	x->frames = frames;
	x->light = light;
	VectorSet (x->color, r, g, b);
	x->alpha = 1;
	return x;
}

/*
The same for its weapons on a level upQuake runs itself (cl_quake2.c)
*/
qboolean CL_Q2Blast (vec3_t org, qboolean grenade)
{
	blast_t	*x;

	if (!FileModel ("models/objects/r_explode/tris.md2"))
		return false;			// its files aren't here
	x = Blast (BLAST_FIRE, org, "models/objects/r_explode/tris.md2", grenade ? 30 : frand () < 0.5 ? 15 : 0, grenade ? 19 : 15, 350, 1, 0.5, 0.5);
	x->ent.angles[1] = rand () % 360;
	Burst (org, 0xe0, 7, 128, 16, 192, 0.8);
	return true;
}

void CL_Q2BlasterBurst (vec3_t at, vec3_t dir)
{
	blast_t	*x = Blast (BLAST_MISC, at, "models/objects/explode/tris.md2", 0, 4, 0, 0, 0, 0);

	x->ent.angles[0] = -acos (bound (-1, dir[2], 1)) / M_PI * 180;
	x->ent.angles[1] = dir[0] || dir[1] ? atan2 (dir[1], dir[0]) / M_PI * 180 : 0;
}

static void SmokeAndFlash (const vec3_t org)
{
	Blast (BLAST_MISC, org, "models/objects/smoke/tris.md2", 0, 4, 0, 0, 0, 0)->ent.q2draw &= ~Q2DRAW_FULLBRIGHT;
	Blast (BLAST_FLASH, org, "models/objects/flash/tris.md2", 0, 2, 0, 0, 0, 0);
}

void CL_Q2Bullet (vec3_t org, vec3_t dir, qboolean pellet)
{
	Sparks (org, dir, 0, 7, 31, pellet ? 20 : 40);
	SmokeAndFlash (org);
}

// False for something that isn't one of its shots
qboolean CL_Q2ShotTrail (entity_t *ent, int key, vec3_t from)
{
	const char	*name = ent->model->name;
	int			look, kind;

	if (!strcmp (name, "q2:models/objects/rocket/tris.md2"))
		kind = EF_Q2ROCKET;
	else if (!strncmp (name, "q2:models/objects/grenade", 25))
		kind = EF_Q2GRENADE;
	else if (!strcmp (name, "q2:models/objects/laser/tris.md2"))
		kind = EF_Q2BLASTER;
	else
		return false;
	if (kind == EF_Q2ROCKET)
		R_LitterRocket (from, ent->origin);
	// This is a cl_entities index. ReachCasters needs it unchanged to
	// exclude the projectile from its own light's shadow map.
	if (kind != EF_Q2GRENADE)
		LightForKey (ent->origin, key, 200, 0.01, 0, 1, 1, 0.2);
	if (ent->forcelink)
		return true;
	if (R_UpWeapons ())
	{
		look = kind == EF_Q2BLASTER ? UP_BLASTER : UP_FIRE;
		R_UpTrail (look, from, ent->origin, kind == EF_Q2GRENADE ? 0.6f : 1);
	}
	else if (kind == EF_Q2ROCKET)
	{
		Trail (from, ent->origin, 3, 4, 7, 1, 5, 20, 1);
		Trail (from, ent->origin, 8, 0xdc, 3, 5, 20, -1, 1);
	}
	else if (kind == EF_Q2GRENADE)
		Trail (from, ent->origin, 4, 4, 7, 1, 5, 20, 1);
	else if (ent->effects & EF_DIMLIGHT)		// the HyperBlaster's have none
		Trail (from, ent->origin, 5, 0xe0, 0, 1, 5, 0, 0.45);
	return true;
}

static void Explosion (const vec3_t org, int base, int frames, const char *sound)
{
	blast_t	*x = Blast (BLAST_FIRE, org, "models/objects/r_explode/tris.md2", base, frames, 350, 1, 0.5, 0.5);
	vec3_t	at, blast;
	qboolean	submerged, up = R_UpWeapons ();

	x->ent.angles[1] = rand () % 360;
	if (up)
		x->ent.model = NULL;		// its light, and upQuake's fire
	else
		Burst (org, 0xe0, 7, 128, 16, 192, 0.8);
	PlayName (-1, org, 0, sound, 1, 1, 0);
	VectorCopy (org, at);
	submerged = R_WaterBlastAt (at, blast);
	R_LiquidExplosion (at, 1, submerged);
	if (submerged && R_UpWeapons ())
		R_WaterBlastParticles (blast, 1);
	if (R_UpWeapons ())
		R_MarkBlast (at, MARK_SCORCH, 1);
	R_LitterBlast (submerged ? blast : at, false);
	if (up)
		R_UpBlast (UP_FIRE, submerged ? blast : at, 1);
}

static void Cable (int ent, const vec3_t start, const vec3_t end)
{
	int		i, to = 0;

	for (i=0 ; i<MAX_CABLES ; i++)
	{
		if (cables[i].ent == ent)
		{
			to = i;
			break;
		}
		if (cables[i].die < cables[to].die)
			to = i;
	}
	cables[to].ent = ent;
	VectorCopy (start, cables[to].start);
	VectorCopy (end, cables[to].end);
	cables[to].die = cl.time + 0.2;
}

static void Hole (const vec3_t org, float damage)
{
	vec3_t	at;

	VectorCopy (org, at);
	if (R_UpWeapons ())
		R_MarkShot (at, MARK_HOLE, damage / DAMAGE_PELLET);
}

/*
A bullet going into a liquid: id's says where, then what it struck, which
tells a machinegun's from a shotgun's, and last how far it went under it
*/
static struct {qboolean in; vec3_t from; float damage;} bullet;
#define	BULLET_DAMAGE	8.0f
#define	SPLASH_BULLET	8			// how many sparks its splash has: a map's own have others

void CL_Q2NEffect (const q2geffect_t *e)
{
	static const byte	splashes[7] = {0x00, 0xe0, 0xb0, 0x50, 0xd0, 0xe0, 0xe8};
	static const char	*const ricochets[3] = {"world/ric1.wav", "world/ric2.wav", "world/ric3.wav"};
	static const char	*const crackles[3] = {"world/spark5.wav", "world/spark6.wav", "world/spark7.wav"};
	vec3_t	at, dir, end;
	int		i;

	VectorCopy (e->pos[0], at);
	VectorCopy (e->pos[1], end);
	VectorCopy (e->dir, dir);
	switch (e->type)
	{
	case Q2TE_BLOOD:
		Sparks (at, dir, 0xe8, 7, 31, 60);
		R_MarkBlood (at, dir, 10);
		break;
	case Q2TE_GREENBLOOD:
		Sparks (at, dir, 0xdf, 0, 7, 30);
		break;

	case Q2TE_GUNSHOT:
	case Q2TE_SPARKS:
	case Q2TE_BULLET_SPARKS:
		if (e->type != Q2TE_SPARKS && R_UpWeapons ())
			R_UpImpact (UP_METAL, at, dir, BULLET_DAMAGE / DAMAGE_PELLET);
		else if (e->type == Q2TE_GUNSHOT)
			Sparks (at, dir, 0, 7, 31, 40);
		else
			Sparks (at, dir, 0xe0, 7, 31, 6);
		if (e->type == Q2TE_SPARKS)
			break;
		if (!R_UpWeapons ())
			SmokeAndFlash (at);
		Hole (at, bullet.damage = BULLET_DAMAGE);
		i = rand () & 15;
		if (i < 3)
			PlayName (-1, at, 0, ricochets[i], 1, 1, 0);
		break;
	case Q2TE_SHOTGUN:
		if (R_UpWeapons ())
			R_UpImpact (UP_METAL, at, dir, 1);
		else
		{
			Sparks (at, dir, 0, 7, 31, 20);
			SmokeAndFlash (at);
		}
		Hole (at, bullet.damage = DAMAGE_PELLET);
		break;

	case Q2TE_SCREEN_SPARKS:
	case Q2TE_SHIELD_SPARKS:
		Sparks (at, dir, e->type == Q2TE_SCREEN_SPARKS ? 0xd0 : 0xb0, 7, 31, 40);
		PlayName (-1, at, 0, "weapons/lashit.wav", 1, 1, 0);
		break;

	case Q2TE_SPLASH:
		i = e->num[1];
		Sparks (at, dir, i >= 0 && i < 7 ? splashes[i] : 0, 7, 31, e->num[0]);
		if (i >= 2 && i <= 5 && e->num[0] == SPLASH_BULLET)
		{
			bullet.in = true;
			bullet.damage = BULLET_DAMAGE;
			VectorMA (at, 2, dir, bullet.from);
		}
		if (i == 1)
			PlayName (-1, at, 0, crackles[rand () % 3], 1, 3, 0);
		break;
	case Q2TE_LASER_SPARKS:
	case Q2TE_WELDING_SPARKS:
	case Q2TE_TUNNEL_SPARKS:
		Sparks (at, dir, e->num[1], 0, 7, e->num[0]);
		if (e->type == Q2TE_WELDING_SPARKS)
			Light (at, 0, 100 + rand () % 75, 0.1, 0, 1, 1, 0.3);
		break;

	case Q2TE_BLUEHYPERBLASTER:
	case Q2TE_BLASTER:
	{
		if (e->type == Q2TE_BLUEHYPERBLASTER)
			VectorCopy (end, dir);
		CL_Q2BlasterHit (at, dir);
		break;
	}
	case Q2TE_RAILTRAIL:
		CL_Q2RailTrail (at, end);
		PlayName (-1, end, 0, "weapons/railgf1a.wav", 1, 1, 0);
		break;

	case Q2TE_EXPLOSION2:
	case Q2TE_GRENADE_EXPLOSION:
		Explosion (at, 30, 19, "weapons/grenlx1a.wav");
		break;
	case Q2TE_GRENADE_EXPLOSION_WATER:
		Explosion (at, 30, 19, "weapons/xpld_wat.wav");
		break;
	case Q2TE_EXPLOSION1:
	case Q2TE_ROCKET_EXPLOSION:
	case Q2TE_PLASMA_EXPLOSION:
		Explosion (at, frand () < 0.5 ? 15 : 0, 15, "weapons/rocklx1a.wav");
		break;
	case Q2TE_ROCKET_EXPLOSION_WATER:
		Explosion (at, frand () < 0.5 ? 15 : 0, 15, "weapons/xpld_wat.wav");
		break;

	case Q2TE_BFG_EXPLOSION:
		CL_Q2BfgHit (at);
		break;
	case Q2TE_BFG_BIGEXPLOSION:
		CL_Q2BfgBlast (at);
		break;
	case Q2TE_BFG_LASER:
		CL_Q2BfgLaser (at, end);
		break;

	case Q2TE_BUBBLETRAIL:
		if (bullet.in)
			R_LiquidShot (bullet.from, end, bullet.damage, 1);
		bullet.in = false;
		Trail (at, end, 32, 4, 7, 2, 5, 6, 1.2);
		break;
	case Q2TE_PARASITE_ATTACK:
	case Q2TE_MEDIC_CABLE_ATTACK:
		Cable (e->num[0], at, end);
		break;
	case Q2TE_BOSSTPORT:
		Burst (at, 0x90, 7, 700, 40, 100, 1.5);
		PlayName (-1, at, 0, "misc/bigtele.wav", 1, 0, 0);
		break;
	default:
		Con_DPrintf ("Quake II's game showed something unknown: %i\n", e->type);
	}
}

// id's MZ2_, by whose they are.  Light 0 is yellow, 1 a rocket's, 2 a railgun's, 3 a BFG's.
static const struct {byte first, last, light, smoke; const char *sound;}	guns[] =
{
	{1, 3,		0, 0, "tank/tnkatck3.wav"},
	{4, 22,		0, 2, "tank/tnkatk2%c.wav"},
	{23, 25,	1, 0, "tank/tnkatck1.wav"},
	{26, 38,	0, 2, "infantry/infatck1.wav"},
	{39, 40,	0, 0, "soldier/solatck2.wav"},
	{41, 42,	0, 1, "soldier/solatck1.wav"},
	{43, 44,	0, 2, "soldier/solatck3.wav"},
	{45, 52,	0, 2, "gunner/gunatck2.wav"},
	{53, 56,	1, 0, "gunner/gunatck3.wav"},
	{57, 57,	1, 0, "chick/chkatck2.wav"},
	{58, 59,	0, 0, "flyer/flyatck3.wav"},
	{60, 60,	0, 0, "medic/medatck1.wav"},
	{61, 61,	2, 0, NULL},
	{62, 62,	0, 0, "hover/hovatck1.wav"},
	{63, 69,	0, 2, "infantry/infatck1.wav"},
	{70, 72,	1, 0, "tank/rocket.wav"},
	{73, 77,	0, 2, "infantry/infatck1.wav"},		// heard everywhere
	{78, 81,	1, 0, "tank/rocket.wav"},
	{82, 82,	0, 0, "floater/fltatck1.wav"},
	{101, 101,	3, 0, NULL},
	{102, 118,	0, 0, "makron/blaster.wav"},
	{119, 119,	2, 0, NULL},
	{120, 125,	0, 2, "boss3/xfire.wav"},
	{126, 131,	0, 2, NULL},
	{132, 132,	3, 0, NULL},
	{133, 137,	0, 2, NULL},
};

/*
A gun going off: its light, and its sound, which the game leaves to whoever
shows it.  A monster's is by where on it the gun is.
*/
void CL_Q2NFlash (int ent, int kind, int monster, const float origin[3], const float angles[3], const float offset[3])
{
	static const char	*const bullets[5] = {"weapons/machgf1b.wav", "weapons/machgf2b.wav", "weapons/machgf3b.wav",
		"weapons/machgf4b.wav", "weapons/machgf5b.wav"};
	static const float	colors[4][3] = {{1, 1, 0}, {1, 0.5, 0.2}, {0.5, 0.5, 1}, {0.5, 1, 0.5}};
	const char	*sound = NULL, *reload = NULL;
	vec3_t		a, forward, right, up, at;
	float		radius = 200 + (rand () & 31), volume = 1;
	int			i, color = 0, more = 0;

	VectorCopy (angles, a);
	AngleVectors (a, forward, right, up);
	if (!monster)
	{
		if (kind & 128)
		{	// silenced
			kind &= 127;
			volume = 0.2;
			radius -= 100;
		}
		for (i=0 ; i<3 ; i++)
			at[i] = origin[i] + forward[i]*18 + right[i]*16;
		switch (kind)
		{
		case 0:		sound = "weapons/blastf1a.wav"; break;
		case 14:	sound = "weapons/hyprbf1a.wav"; break;
		case 1:		sound = bullets[rand () % 5]; break;
		case 2:		sound = "weapons/shotgf1b.wav"; reload = "weapons/shotgr1b.wav"; break;
		case 13:	sound = "weapons/sshotf1b.wav"; break;
		case 3:
		case 4:
		case 5:
			sound = bullets[rand () % 5];
			more = kind - 3;
			radius += 25 * more;
			break;
		case 6:		sound = "weapons/railgf1a.wav"; color = 2; break;
		case 7:		sound = "weapons/rocklf1a.wav"; reload = "weapons/rocklr1b.wav"; color = 1; break;
		case 8:		sound = "weapons/grenlf1a.wav"; reload = "weapons/grenlr1b.wav"; color = 1; break;
		case 12:	sound = "weapons/bfg__f1y.wav"; color = 3; break;
		case 9:
		case 10:
		case 11:
			TeleportSparks (origin);
			sound = "weapons/grenlf1a.wav";
			volume = 1;
			break;
		default:
			return;
		}
		if (!R_UpWeapons ())
			;			// id's throws nothing out
		else if (kind == 2 || kind == 13)
			R_LitterShells (ent, ent == PLAYER ? NULL : origin, angles, false, kind == 13 ? 2 : 1);
		else if (kind == 1 || (kind >= 3 && kind <= 5))
			R_LitterShells (ent, ent == PLAYER ? NULL : origin, angles, true, kind == 1 ? 1 : kind - 2);
		Light (at, ent, radius, 0.1, 0, colors[color][0], colors[color][1], colors[color][2]);
		if (R_UpWeapons () && (kind < 9 || kind > 11))
		{
			at[2] += 22;		// up from the middle of them to the gun
			R_UpFlash (color == 3 ? UP_GREEN : color == 2 ? UP_PLASMA : kind == 0 || kind == 14 ? UP_BLASTER : UP_FIRE,
				ent, at, forward, kind == 13 ? 1.3f : 1);
		}
		PlayName (ent, origin, CHAN_WEAPON, sound, volume, 1, 0);
		for (i=1 ; i<=more ; i++)
			PlayName (ent, origin, 0, bullets[rand () % 5], volume, 1, i * 0.1 / (more + 1));
		if (reload)
			PlayName (ent, origin, 0, reload, volume, 1, 0.1);
		return;
	}

	for (i=0 ; i<3 ; i++)
		at[i] = origin[i] + forward[i]*offset[0] + right[i]*offset[1];
	at[2] += offset[2];
	if (kind >= 83 && kind <= 100)
		kind = 39 + (kind - 83) % 3 * 2;		// a soldier's, three kinds in turn
	for (i=0 ; i<(int)(sizeof(guns)/sizeof(guns[0])) && (kind < guns[i].first || kind > guns[i].last) ; i++)
		;
	if (i == sizeof(guns)/sizeof(guns[0]))
		return;
	color = guns[i].light;
	Light (at, ent, radius, 0.1, 0, colors[color][0], colors[color][1], colors[color][2]);
	if (R_UpWeapons ())
		R_UpFlash (color == 3 ? UP_GREEN : color == 2 ? UP_PLASMA : guns[i].smoke || color == 1 ? UP_FIRE : UP_BLASTER, ent, at, forward, 1);
	else if (guns[i].smoke > 1)
		Sparks (at, vec3_origin, 0, 7, 31, 40);
	if (guns[i].smoke)
	{	// a shotgun, 1, or a machinegun: what it throws out comes from behind where it's lit
		if (!R_UpWeapons ())
			SmokeAndFlash (at);
		VectorMA (at, -26, forward, at);
		at[2] -= 12;			// Eject's own height over a place
		if (R_UpWeapons ())
			R_LitterShells (ent, at, angles, guns[i].smoke > 1, 1);
	}
	if (guns[i].sound)
		PlayName (ent, origin, CHAN_WEAPON, va ((char *)guns[i].sound, 'a' + rand () % 5), 1, kind >= 73 && kind <= 77 ? 0 : 1, 0);
}

/*
==============================================================================

THE THINGS IN THE LEVEL

==============================================================================
*/

static entity_t	things[Q2G_MAXENTITIES][Q2G_MODELS];
static entity_t	screens[Q2G_MAXENTITIES];
static vec3_t	trailfrom[Q2G_MAXENTITIES];
static int		trailtick[Q2G_MAXENTITIES];
static int		eventtick;
static qboolean	playing[Q2G_MAXENTITIES];		// a sound of its own
static struct {vec3_t start, end; float width; int color;}	lasers[128];
static int		numlasers;
static int		frames;
static int		thingframe[Q2G_MAXENTITIES];	// when each of things was last put where it's to be seen
static double	fliessince[Q2G_MAXENTITIES];

void CL_Q2NNewMap (void)
{
	memset (drawn, 0, sizeof(drawn));
	memset (loops, 0, sizeof(loops));
	memset (late, 0, sizeof(late));
	memset (blasts, 0, sizeof(blasts));
	memset (cables, 0, sizeof(cables));
	memset (things, 0, sizeof(things));
	memset (thingframe, 0, sizeof(thingframe));
	memset (trailtick, 0, sizeof(trailtick));
	memset (playing, 0, sizeof(playing));
	memset (fliessince, 0, sizeof(fliessince));
	eventtick = numlasers = 0;
	bullet.in = false;
}

int CL_Q2NNumber (const entity_t *ent)
{
	ptrdiff_t	i;

	if (!q2n_active || ent < &things[0][0] || ent >= &things[Q2G_MAXENTITIES][0])
		return 0;
	i = ent - &things[0][0];
	return i % Q2G_MODELS ? 0 : i / Q2G_MODELS;		// its first is its body
}

int CL_Q2NLit (int key, const entity_t *ent)
{
	ptrdiff_t	i;

	if (!q2n_active || !ent)
		return false;
	if (ent >= &things[0][0] && ent < &things[Q2G_MAXENTITIES][0])
		i = (ent - &things[0][0]) / Q2G_MODELS;
	else if (ent == &cl_entities[cl.viewentity])
		i = PLAYER;
	else
		return false;
	return key == LIGHT_KEYS + i || (i == PLAYER && key == cl.viewentity);
}

entity_t *CL_Q2NShown (int number)
{
	if (!q2n_active || number < 1 || number >= Q2G_MAXENTITIES || !thingframe[number] || frames - thingframe[number] > 1)
		return NULL;
	return things[number][0].model ? &things[number][0] : NULL;
}

model_t *CL_Q2NModel (int index)
{
	return IndexModel (index);
}

// All it's named, read now and not in the middle of a fight
void CL_Q2NPrecache (void)
{
	const char	*name;
	int			i;

	for (i=1 ; i<255 ; i++)
		IndexModel (i);
	CL_Q2PrecacheBlasts ();
	for (i=1 ; i<MAX_NAMES ; i++)
	{
		name = Q2N_Game ()->ConfigString (Q2G_CS_SOUNDS + i);
		if (name[0])
			Sample (name, false);
	}
}

static float LerpAngle (float from, float to, float by)
{
	float	d = to - from;

	while (d > 180)
		d -= 360;
	while (d < -180)
		d += 360;
	return from + d * by;
}

static qboolean Show (entity_t *ent)
{
	if (!ent->model || cl_numvisedicts == MAX_VISEDICTS)
		return false;
	cl_visedicts[cl_numvisedicts++] = ent;
	return true;
}

static int Alpha (float a)
{
	return 1 + (int)(254 * bound (0, a, 1));
}

// What a frame of the game started, once
static void Event (const q2gentity_t *e)
{
	switch (e->event)
	{
	case EV_ITEM_RESPAWN:
		PlayName (e->number, e->origin, CHAN_WEAPON, "items/respawn1.wav", 1, 2, 0);
		Burst (e->origin, 0xd4, 3, 64, 8, 8, 1);
		break;
	case EV_PLAYER_TELEPORT:
		PlayName (e->number, e->origin, CHAN_WEAPON, "misc/tele1.wav", 1, 2, 0);
		TeleportSparks (e->origin);
		break;
	case EV_FOOTSTEP:
		PlayName (e->number, e->origin, CHAN_BODY, va ("player/step%i.wav", 1 + (rand () & 3)), 1, 1, 0);
		break;
	case EV_FALLSHORT:
		PlayName (e->number, e->origin, 0, "player/land1.wav", 1, 1, 0);
		break;
	case EV_FALL:
		PlayName (e->number, e->origin, 0, "*fall2.wav", 1, 1, 0);
		break;
	case EV_FALLFAR:
		PlayName (e->number, e->origin, 0, "*fall1.wav", 1, 1, 0);
		break;
	}
}

static void Flies (int num, const vec3_t org)
{
	extern float	r_avertexnormals[162][3];
	particle_t	*p;
	double		since;
	float		angle, d;
	int			i, j, count;

	if (!fliessince[num] || fliessince[num] > cl.time)
		fliessince[num] = cl.time;
	since = fmod (cl.time - fliessince[num], 60);
	count = 162 * (since < 20 ? since / 20 : since > 40 ? (60 - since) / 20 : 1);
	for (i=0 ; i<count ; i+=2)
	{
		p = R_PartNew ();
		if (!p)
			return;
		angle = cl.time * (1 + (i * 37 % 100) * 0.01);
		d = sin (cl.time + i) * 64;
		p->org[0] = org[0] + r_avertexnormals[i][0]*d + cos (angle) * 16;
		p->org[1] = org[1] + r_avertexnormals[i][1]*d + sin (angle) * 16;
		p->org[2] = org[2] + r_avertexnormals[i][2]*d + sin (angle * 0.7) * 16;
		for (j=0 ; j<3 ; j++)
			p->vel[j] = 0;
		p->color = CL_Q2Nearest (0);
		p->type = pt_static;
		p->die = cl.time;
	}
}

// What Quake's own missiles leave, and a rocket's light
static void QuakeTrail (const model_t *m, int number, const vec3_t from, const vec3_t org)
{
	vec3_t	a, b;

	VectorCopy (from, a);
	VectorCopy (org, b);
	if (m->flags & EF_ROCKET)
	{
		R_RocketTrail (a, b, 0);
		R_LitterRocket (a, b);
		Light (org, number, 200, 0.01, 0, 1, 1, 1);
	}
	else if (m->flags & EF_GRENADE)
		R_RocketTrail (a, b, 1);
}

static void Trails (const q2gentity_t *e, const vec3_t org, const model_t *m)
{
	vec3_t	from;

	if (trailtick[e->number] != frames - 1)
		VectorCopy (org, trailfrom[e->number]);
	VectorCopy (trailfrom[e->number], from);
	VectorCopy (org, trailfrom[e->number]);
	trailtick[e->number] = frames;

	if (m)
		QuakeTrail (m, e->number, from, org);
	else if (e->effects & EF_Q2ROCKET)
	{
		if (R_UpWeapons ())
			R_UpTrail (UP_FIRE, from, (float *)org, 1);
		else
		{
			Trail (from, org, 3, 4, 7, 1, 5, 20, 1);
			Trail (from, org, 8, 0xdc, 3, 5, 20, -1, 1);
		}
		Light (org, e->number, 200, 0.01, 0, 1, 1, 0.2);
	}
	else if (e->effects & EF_Q2BLASTER)
	{
		if (R_UpWeapons ())
			R_UpTrail (UP_BLASTER, from, (float *)org, 1);
		else
			Trail (from, org, 5, 0xe0, 0, 1, 5, 0, 0.45);
		Light (org, e->number, 200, 0.01, 0, 1, 1, 0.2);
	}
	else if (e->effects & EF_Q2HYPERBLASTER)
		Light (org, e->number, 200, 0.01, 0, 1, 1, 0.2);
	else if (e->effects & EF_Q2GIB)
		Trail (from, org, 4, 0xe8, 7, 1, 5, -1, 1.2);
	else if (e->effects & EF_Q2GRENADE && R_UpWeapons ())
		R_UpTrail (UP_FIRE, from, (float *)org, 0.6f);
	else if (e->effects & EF_Q2GRENADE)
		Trail (from, org, 4, 4, 7, 1, 5, 20, 1);
	else if (e->effects & EF_Q2FLIES)
		Flies (e->number, org);
	else if (e->effects & EF_Q2BFG)
	{
		static const short	ramp[6] = {300, 400, 600, 300, 150, 75};
		vec3_t	at;

		VectorCopy (org, at);
		if (e->effects & EF_Q2ANIM_ALLFAST)
			CL_Q2BfgSparks (at);
		Light (org, e->number, e->effects & EF_Q2ANIM_ALLFAST ? 200 : ramp[bound (0, e->frame, 5)], 0.01, 0, 0.2, 1, 0.2);
	}
}

static int Frame (const q2gentity_t *e, const model_t *m, int *from)
{
	int		n = m->numframes > 0 ? m->numframes : 1, cycle = (int)(cl.time * 2), f = e->frame;

	if (e->effects & EF_Q2ANIM01)
		f = cycle & 1;
	else if (e->effects & EF_Q2ANIM23)
		f = 2 + (cycle & 1);
	else if (e->effects & EF_Q2ANIM_ALL)
		f = cycle % n;
	else if (e->effects & EF_Q2ANIM_ALLFAST)
		f = (int)(cl.time * 10) % n;
	else
	{
		*from = bound (0, *from, n - 1);
		return bound (0, f, n - 1);
	}
	*from = f = bound (0, f, n - 1);
	return f;
}

// A power screen's another model, seen only as a shell
static void Screen (const q2gentity_t *e, const vec3_t org, const vec3_t angles)
{
	entity_t	*ent = &screens[e->number];

	memset (ent, 0, sizeof(*ent));
	ent->model = FileModel ("models/items/armor/effect/tris.md2");
	if (!ent->model || ent->model->type != mod_alias)
		return;
	ent->colormap = vid.colormap;
	ent->q2draw = Q2DRAW_NATIVE | Q2DRAW_SHELL | Q2DRAW_GREEN;
	ent->alpha = Alpha (0.3);
	VectorCopy (org, ent->origin);
	VectorSet (ent->angles, -angles[0], angles[1], -angles[2]);
	Show (ent);
}

/*
Quake III's own: what its player fires, what's there for them, and their body.
That's drawn as the one that Quake would have, by which it's known from the last.
*/
static void Thing3 (const q2nentity_t *p, model_t *m, const vec3_t org, const vec3_t angles, qboolean unseen)
{
	const q2gentity_t	*e = &p->now;
	entity_t	*ent = e->number == PLAYER ? &cl_entities[cl.viewentity] : &things[e->number][0];
	vec3_t		from;

	if (ent->model != m && ent != &cl_entities[cl.viewentity])
		memset (ent, 0, sizeof(*ent));
	ent->model = m;
	ent->colormap = vid.colormap;
	VectorCopy (org, ent->origin);
	VectorSet (ent->angles, -angles[0], angles[1], -angles[2]);
	if (e->number == PLAYER)
	{
		q2nview_t	v;
		int			i;

		if (!Q2N_View (&v))
			return;
		ent->frame = (v.now.quake3.legs & 255) | (v.now.quake3.torso & 255) << 8;
		for (i=1, ent->skinnum=0 ; i<NUM_Q3POWERUPS ; i++)
			if (v.now.quake3.powerups[i])
				ent->skinnum |= 1<<i;
		if (things[PLAYER][0].viewseen > ent->viewseen && things[PLAYER][0].viewseen <= cl.time)
			ent->viewseen = things[PLAYER][0].viewseen;		// on its rig, that's the one seen
		things[PLAYER][0] = *ent;		// for CL_Q2NShown: unseen, the other's model goes (CL_Q2NRelink)
		thingframe[PLAYER] = frames;
	}
	else if (!strncmp (m->name, Q3_ITEMS, strlen (Q3_ITEMS)))
		ent->origin[2] -= 15;			// it's by the floor that they're put there
	else
	{
		if (trailtick[e->number] != frames - 1)
			VectorCopy (org, trailfrom[e->number]);
		VectorCopy (trailfrom[e->number], from);
		VectorCopy (org, trailfrom[e->number]);
		trailtick[e->number] = frames;
		CL_Q3Trail (ent, LIGHT_KEYS + e->number, from);
	}
	if (!unseen)
		Show (ent);
}

void CL_Q2NPlace (const q2nentity_t *p, float blend, float *origin, float *angles)
{
	int		i;

	for (i=0 ; i<3 ; i++)
	{
		origin[i] = p->before.origin[i] + (p->now.origin[i] - p->before.origin[i]) * blend;
		angles[i] = LerpAngle (p->before.angles[i], p->now.angles[i], blend);
	}
	if (p->now.effects & EF_Q2ROTATE)
		VectorSet (angles, 0, anglemod (cl.time * 100), 0);
}

static void Thing (const q2nentity_t *p, float blend)
{
	const q2gentity_t	*e = &p->now;
	vec3_t		org, angles;
	entity_t	*ent;
	model_t		*m;
	float		alpha = 1;
	int			k, from, draw = Q2DRAW_NATIVE, renderfx = e->renderfx;
	qboolean	quakes, unseen = e->number == PLAYER && !chase_active.value;
	const q2qlook_t	*look;

	if (renderfx & RF_BEAM)
	{
		if (e->model[0] && e->frame > 0 && numlasers < (int)(sizeof(lasers)/sizeof(lasers[0])))
		{
			VectorCopy (e->origin, lasers[numlasers].start);
			VectorCopy (e->oldorigin, lasers[numlasers].end);
			lasers[numlasers].width = e->frame;
			lasers[numlasers++].color = ((unsigned)e->skin >> ((rand () & 3) * 8)) & 255;
		}
		return;
	}
	CL_Q2NPlace (p, blend, org, angles);
	if (unseen && q2n_quake)
		return;				// their own eyes don't see them
	m = IndexModel (e->model[0]);
	if (e->number == PLAYER && q2n_quake)
		m = Mod_ForName ("progs/player.mdl", false);
	if (e->number == PLAYER && q2n_quake3)
	{
		q2nview_t	v;

		m = Q2N_View (&v) && v.now.quake3.weapon > 0 && e->model[0] == 255 ? Mod_ForName (va (Q3_BODIES "%i", v.now.quake3.weapon), false) : m;
	}
	if (m && m->type == mod_quake3)
	{	// nor this, but how they stand is kept for when they fall (Rag_Q2Death)
		Thing3 (p, m, org, angles, unseen);
		return;
	}
	quakes = m && m->type == mod_alias && !Q2_NAME (m->name);
	if (unseen && q2n_quake3)
		return;
	if (unseen)
		;					// nor these, but how they stand is kept for when they fall (Rag_Q2Death)
	else if (Rag_DeadStandsIn (e->number))
		;					// the body bleeds by itself
	else if (quakes && m->flags & (EF_ROCKET|EF_GRENADE))
		Trails (e, org, m);
	else if (e->effects & ~EF_Q2ROTATE)
		Trails (e, org, NULL);
	if (!e->model[0])
		return;
	if (Rag_DeadStandsIn (e->number))
		return;				// the body's drawn by itself

	if (renderfx & RF_FULLBRIGHT)
		draw |= Q2DRAW_FULLBRIGHT;
	if (renderfx & RF_GLOW)
		draw |= Q2DRAW_GLOW;
	if (e->effects & EF_Q2COLOR_SHELL)
		draw |= (renderfx & RF_SHELL_RED ? Q2DRAW_RED : 0) | (renderfx & RF_SHELL_GREEN ? Q2DRAW_GREEN : 0)
			| (renderfx & RF_SHELL_BLUE ? Q2DRAW_BLUE : 0);
	if (e->effects & EF_Q2PENT)
		draw |= Q2DRAW_RED;
	if (e->effects & EF_Q2QUAD)
		draw |= Q2DRAW_BLUE;
	if (renderfx & RF_TRANSLUCENT)
		alpha = 0.7;
	if (e->effects & EF_Q2BFG)
		alpha = 0.3;

	look = e->model[0] > 0 && e->model[0] < 255 ? drawn[e->model[0]].look : NULL;
	if (quakes || (look && m && m->type == mod_brush))
	{	// drawn as Quake draws it
		ent = &things[e->number][0];
		if (ent->model != m)
			memset (ent, 0, sizeof(*ent));
		ent->model = m;
		ent->colormap = vid.colormap;
		VectorCopy (org, ent->origin);
		VectorSet (ent->angles, -angles[0], angles[1], -angles[2]);
		if (look)
		{
			VectorAdd (ent->origin, look->offset, ent->origin);
			ent->skinnum = look->skin;
			if (m->type == mod_brush)
				VectorCopy (vec3_origin, ent->angles);
		}
		if (e->number == PLAYER)
			ent->frame = CL_Q2QBody (e->frame);
		Show (ent);
		return;
	}
	for (k=0 ; k<Q2G_MODELS ; k++)
	{
		m = IndexModel (e->model[k]);
		if (!m || (k && e->model[k] == 255))
			continue;
		ent = &things[e->number][k];
		if (ent->model != m)
			memset (ent, 0, sizeof(*ent));
		ent->model = m;
		ent->colormap = vid.colormap;
		ent->q2draw = draw;
		VectorCopy (org, ent->origin);
		VectorCopy (angles, ent->angles);
		if (m->type == mod_alias)
		{	// Quake has these two the other way for its models
			ent->angles[0] = -angles[0];
			ent->angles[2] = -angles[2];
		}
		ent->alpha = alpha < 1 && m->type != mod_sprite ? Alpha (alpha) : 0;
		from = p->before.model[k] == e->model[k] ? p->before.frame : e->frame;
		ent->frame = Frame (e, m, &from);
		ent->q2from = from;
		ent->q2back = 1 - blend;
		ent->skinnum = 0;
		if (m->type == mod_alias && !k)
		{
			aliashdr_t	*hdr = (aliashdr_t *)Mod_Extradata (m);

			ent->skinnum = hdr && e->skin >= 0 && e->skin < hdr->numskins && e->model[0] != 255 ? e->skin : 0;
		}
		if (!k)
			thingframe[e->number] = frames;
		if (!unseen)
			Show (ent);
	}
	if (e->effects & EF_Q2POWERSCREEN && !unseen)
		Screen (e, org, angles);
}

static void ShowBlasts (void)
{
	aliashdr_t	*hdr;
	blast_t		*x;
	float		past;
	int			i, f, skin;

	for (i=0, x=blasts ; i<MAX_BLASTS ; i++, x++)
	{
		if (!x->frames)
			continue;
		past = (cl.time - x->start) * 10;
		f = (int)past;
		if (past < 0 || f >= (x->kind == BLAST_FLASH ? 2 : x->frames - 1))
		{
			x->frames = 0;
			continue;
		}
		skin = 0;
		if (x->kind == BLAST_MISC)
			x->alpha = 1 - past / (x->frames - 1);
		else if (x->kind == BLAST_FIRE)
		{
			x->alpha = (16 - f) / 16.0f;
			skin = f < 10 ? f >> 1 : f < 13 ? 5 : 6;
		}
		if (x->light)
			Light (x->ent.origin, Q2G_MAXENTITIES + i, x->light * x->alpha, 0.01, 0, x->color[0], x->color[1], x->color[2]);
		if (!x->ent.model || x->ent.model->type != mod_alias)
			continue;
		hdr = (aliashdr_t *)Mod_Extradata (x->ent.model);
		x->ent.skinnum = hdr && skin < hdr->numskins ? skin : 0;
		x->ent.q2from = bound (0, x->base + f, x->ent.model->numframes - 1);
		x->ent.frame = bound (0, x->base + f + 1, x->ent.model->numframes - 1);
		x->ent.q2back = 1 - (past - f);
		x->ent.alpha = x->kind == BLAST_MISC || (x->kind == BLAST_FIRE && f >= 10) ? Alpha (x->alpha) : 0;
		Show (&x->ent);
	}
}

void CL_Q2ShowBlasts (void)
{
	if (!q2n_active)
		ShowBlasts ();
}

void CL_Q2ClearBlasts (void)
{
	memset (blasts, 0, sizeof(blasts));
}

void CL_Q2PrecacheBlasts (void)
{
	int		i;

	for (i=0 ; i<(int)(sizeof(blastmodels)/sizeof(blastmodels[0])) ; i++)
		FileModel (blastmodels[i]);
}

// The parasite's tongue and the medic's cable, link by link
static void ShowCables (void)
{
	model_t		*m;
	entity_t	*ent;
	vec3_t		along, org;
	float		length, step, yaw, pitch;
	int			i, k, n, used = 0;

	for (i=0 ; i<MAX_CABLES ; i++)
	{
		if (cables[i].die <= cl.time || cables[i].die > cl.time + 1)
			continue;
		m = FileModel ("models/monsters/parasite/segment/tris.md2");
		if (!m)
			return;
		VectorSubtract (cables[i].end, cables[i].start, along);
		yaw = atan2 (along[1], along[0]) * 180 / M_PI;
		pitch = atan2 (along[2], sqrt (along[0]*along[0] + along[1]*along[1])) * 180 / M_PI;
		length = VectorNormalize (along);
		n = ceil (length / 30);
		step = n > 1 ? (length - 30) / (n - 1) : 0;
		for (k=0 ; k<n && used<(int)(sizeof(links)/sizeof(links[0])) ; k++)
		{
			ent = &links[used++];
			memset (ent, 0, sizeof(*ent));
			VectorMA (cables[i].start, step * k, along, org);
			VectorCopy (org, ent->origin);
			ent->model = m;
			ent->colormap = vid.colormap;
			ent->q2draw = Q2DRAW_NATIVE;
			ent->angles[0] = pitch;
			ent->angles[1] = yaw;
			ent->angles[2] = rand () % 360;
			Show (ent);
		}
	}
}

void CL_Q2NRelink (void)
{
	const q2nentity_t	*list;
	q2nview_t	view;
	entity_t	*body;
	sfx_t		*sfx;
	vec3_t		at;
	float		blend;
	int			i, k, num;
	static qboolean	kept[Q2G_MAXENTITIES];

	if (!q2n_active || !Q2N_View (&view))
		return;
	if (host_frametime > 0)
		frames++;
	numlasers = 0;
	LateSounds ();
	memset (kept, 0, sizeof(kept));
	num = Q2N_Entities (&list, &blend);
	for (i=0 ; i<num ; i++)
	{
		const q2gentity_t	*e = &list[i].now;

		if (view.ticks != eventtick && e->event && Q2N_Seen (e->absmin, e->absmax, e->areas))
			Event (e);
		if (e->sound)
		{
			for (k=0 ; k<3 ; k++)
				at[k] = e->solid ? (e->absmin[k] + e->absmax[k]) * 0.5f : e->origin[k];
			sfx = IndexLoop (e->sound);
			if (sfx && S_KeepLooping (e->number, sfx, at, 1, e->number == PLAYER ? 0 : ATTN_LOOPED))
				kept[e->number] = true;
		}
		if (e->renderfx & RF_BEAM || Q2N_Seen (e->absmin, e->absmax, e->areas))
			Thing (&list[i], blend);
	}
	for (i=1 ; i<Q2G_MAXENTITIES ; i++)
	{
		if (playing[i] && !kept[i])
			S_StopSound (i, S_LOOPCHANNEL);
		playing[i] = kept[i];
	}
	eventtick = view.ticks;
	ShowBlasts ();
	ShowCables ();

	// the player's own body isn't Quake's, but it's where their sounds are heard from
	body = &cl_entities[cl.viewentity];
	if (!chase_active.value)
		body->model = NULL;
	VectorCopy (view.origin, body->origin);
	VectorCopy (view.now.velocity, cl.velocity);
	cl.onground = view.now.onground;
}

void CL_Q2NDrawBeams (void)
{
	const byte	*colors = Quake2_Colors ();
	vec3_t		along, up, side, a, b;
	int			i, k;

	if (!q2n_active || !numlasers || !colors)
		return;
	glDisable (GL_TEXTURE_2D);
	glDisable (GL_CULL_FACE);
	glEnable (GL_BLEND);
	glBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	glDepthMask (GL_FALSE);
	for (i=0 ; i<numlasers ; i++)
	{
		const byte	*c = colors + lasers[i].color*3;

		VectorSubtract (lasers[i].end, lasers[i].start, along);
		if (!VectorNormalize (along))
			continue;
		VectorSet (up, 0, 0, 1);
		if (fabs (along[2]) > 0.9)
			VectorSet (up, 1, 0, 0);
		CrossProduct (along, up, side);
		VectorNormalize (side);
		CrossProduct (side, along, up);
		glColor4f (c[0]/255.0, c[1]/255.0, c[2]/255.0, 0.3);
		glBegin (GL_QUAD_STRIP);
		for (k=0 ; k<=6 ; k++)
		{
			float	s = sin (k * M_PI / 3) * lasers[i].width * 0.5, t = cos (k * M_PI / 3) * lasers[i].width * 0.5;
			int		j;

			for (j=0 ; j<3 ; j++)
			{
				a[j] = lasers[i].start[j] + side[j]*s + up[j]*t;
				b[j] = lasers[i].end[j] + side[j]*s + up[j]*t;
			}
			glVertex3fv (a);
			glVertex3fv (b);
		}
		glEnd ();
	}
	glColor4f (1, 1, 1, 1);
	glDepthMask (GL_TRUE);
	glDisable (GL_BLEND);
	glEnable (GL_CULL_FACE);
	glEnable (GL_TEXTURE_2D);
}

/*
==============================================================================

THE PLAYER'S EYES

==============================================================================
*/

int CL_Q2NLightLevel (const float eyes[3])
{
	vec3_t	at;
	int		level;

	if (!cl.worldmodel)
		return 128;
	VectorCopy (eyes, at);
	level = R_LightPoint (at) * 150 / 255;
	return bound (0, level, 255);
}

qboolean CL_Q2NView (void)
{
	q2nview_t	v;
	entity_t	*gun = &cl.viewent, *body = &cl_entities[cl.viewentity];
	model_t		*m;
	qboolean	jumped = false;
	int			i;

	if (!q2n_active || !Q2N_View (&v))
		return false;
	if ((q2n_quake || q2n_quake3) && !v.now.intermission)
	{	// Quake's own, from where the last of its players' frames has them
		cl_entities[cl.viewentity].angles[ROLL] = 0;
		return false;
	}
	for (i=0 ; i<3 ; i++)
		if (fabs (v.now.origin[i] - v.before.origin[i]) > 256)
			jumped = true;
	if (jumped)
		v.before = v.now;
	for (i=0 ; i<3 ; i++)
	{
		r_refdef.vieworg[i] = v.origin[i] + v.before.viewoffset[i] + (v.now.viewoffset[i] - v.before.viewoffset[i]) * v.blend + 1.0/32;
		if (v.now.movetype >= PM_DEAD)
			r_refdef.viewangles[i] = LerpAngle (v.before.viewangles[i], v.now.viewangles[i], v.blend);
		else
			r_refdef.viewangles[i] = cl.viewangles[i];
	}
	r_refdef.vieworg[2] -= v.stepped;
	if (v.now.movetype < PM_DEAD)
		r_refdef.viewangles[PITCH] = bound (-89, r_refdef.viewangles[PITCH], 89);
	for (i=0 ; i<3 ; i++)
		r_refdef.viewangles[i] += LerpAngle (v.before.kick[i], v.now.kick[i], v.blend);
	cl.viewheight = v.now.viewheight;
	VectorCopy (v.origin, body->origin);
	body->angles[YAW] = r_refdef.viewangles[YAW];
	body->angles[PITCH] = -r_refdef.viewangles[PITCH];

	m = v.now.intermission ? NULL : IndexModel (v.now.gunmodel);
	if (gun->model != m)
		memset (gun, 0, sizeof(*gun));
	gun->model = m;
	if (m && m->type == mod_alias)
	{
		for (i=0 ; i<3 ; i++)
		{
			gun->origin[i] = r_refdef.vieworg[i] + v.before.gunoffset[i] + (v.now.gunoffset[i] - v.before.gunoffset[i]) * v.blend;
			gun->angles[i] = r_refdef.viewangles[i] + LerpAngle (v.before.gunangles[i], v.now.gunangles[i], v.blend);
		}
		gun->angles[0] = -gun->angles[0];
		gun->angles[2] = -gun->angles[2];
		gun->colormap = vid.colormap;
		gun->q2draw = Q2DRAW_NATIVE;
		gun->frame = bound (0, v.now.gunframe, m->numframes - 1);
		// one just taken up doesn't come from the last one's
		gun->q2from = v.now.gunframe && v.before.gunmodel == v.now.gunmodel ? bound (0, v.before.gunframe, m->numframes - 1) : gun->frame;
		gun->q2back = 1 - v.blend;
	}
	if (chase_active.value)
		Chase_Update ();
	return true;
}

/*
The color over the screen.  The game puts a liquid's under the rest, which is
taken out again where the view from inside one is drawn as murk.
*/
qboolean CL_Q2NBlend (float blend[4])
{
	static const float	liquids[3][4] = {{1, 0.3, 0, 0.6}, {0, 0.1, 0.05, 0.6}, {0.5, 0.3, 0.2, 0.4}};
	q2nview_t	v;
	float		under, over;
	int			i, contents, which;

	if (!q2n_active || q2n_quake || q2n_quake3 || !Q2N_View (&v))
		return false;
	for (i=0 ; i<4 ; i++)
		blend[i] = v.now.blend[i];
	contents = r_viewleaf ? r_viewleaf->contents : CONTENTS_EMPTY;
	which = contents == CONTENTS_LAVA ? 0 : contents == CONTENTS_SLIME ? 1 : contents == CONTENTS_WATER ? 2 : -1;
	if (which >= 0 && ENHANCED (r_liquids) && blend[3] >= liquids[which][3] - 0.001f)
	{
		over = (blend[3] - liquids[which][3]) / (1 - liquids[which][3]);
		under = 1 - over / blend[3];
		for (i=0 ; i<3 ; i++)
			blend[i] = over > 0.001f ? bound (0, (blend[i] - liquids[which][i]*under) / (1 - under), 1) : 0;
		blend[3] = over > 0.001f ? over : 0;
	}
	return true;
}

/*
==============================================================================

THE STATUS BAR

A little program of the game's says what goes where.
==============================================================================
*/

static const char *Word (const char **at)
{
	static char	word[1024];
	const char	*s = *at;
	int			n = 0;

	while (*s && *s <= ' ')
		s++;
	if (*s == '"')
	{
		for (s++ ; *s && *s != '"' ; s++)
			if (n < (int)sizeof(word) - 1)
				word[n++] = *s;
		if (*s)
			s++;
	}
	else
		for ( ; *s > ' ' ; s++)
			if (n < (int)sizeof(word) - 1)
				word[n++] = *s;
	word[n] = 0;
	*at = s;
	return word;
}

static int Number (const char **at)
{
	return atoi (Word (at));
}

static void Text (int x, int y, const char *text, int center, int gold)
{
	int		n, left;

	while (*text)
	{
		n = strcspn (text, "\n");
		left = center ? x + (center - n*8) / 2 : x;
		for ( ; n ; n--, text++, left+=8)
			Draw_Character (left, y, (byte)*text ^ gold);
		if (*text)
			text++;
		y += 8;
	}
}

static void Layout (const char *s, const q2nview_t *v)
{
	const q2game_t	*game = Q2N_Game ();
	const short	*stats = v->now.stats;
	const char	*w;
	int			x = 0, y = 0, value, width;
	qboolean	blink = (v->ticks >> 2) & 1;

#define	STAT(n)	((n) >= 0 && (n) < Q2G_STATS ? stats[n] : 0)
	while (*s)
	{
		w = Word (&s);
		if (!w[0])
			break;
		if (!strcmp (w, "xl"))
			x = Number (&s);
		else if (!strcmp (w, "xr"))
			x = vid.width + Number (&s);
		else if (!strcmp (w, "xv"))
			x = (int)vid.width / 2 - 160 + Number (&s);
		else if (!strcmp (w, "yt"))
			y = Number (&s);
		else if (!strcmp (w, "yb"))
			y = vid.height + Number (&s);
		else if (!strcmp (w, "yv"))
			y = (int)vid.height / 2 - 120 + Number (&s);
		else if (!strcmp (w, "pic"))
		{
			value = Number (&s);
			value = STAT (value);
			if (value > 0 && value < MAX_NAMES)
				CL_Q2Picture (x, y, game->ConfigString (Q2G_CS_IMAGES + value));
		}
		else if (!strcmp (w, "picn"))
			CL_Q2Picture (x, y, Word (&s));
		else if (!strcmp (w, "num"))
		{
			width = Number (&s);
			value = Number (&s);
			CL_Q2Number (x, y, STAT (value), bound (1, width, 5), false);
		}
		else if (!strcmp (w, "hnum"))
		{
			value = stats[Q2STAT_HEALTH];
			if (stats[Q2STAT_FLASHES] & 1)
				CL_Q2Picture (x, y, "field_3");
			CL_Q2Number (x, y, value, 3, value <= 25 && (value <= 0 || blink));
		}
		else if (!strcmp (w, "anum"))
		{
			value = stats[Q2STAT_AMMO];
			if (value < 0)
				continue;
			if (stats[Q2STAT_FLASHES] & 4)
				CL_Q2Picture (x, y, "field_3");
			CL_Q2Number (x, y, value, 3, value <= 5 && blink);
		}
		else if (!strcmp (w, "rnum"))
		{
			value = stats[Q2STAT_ARMOR];
			if (value < 1)
				continue;
			if (stats[Q2STAT_FLASHES] & 2)
				CL_Q2Picture (x, y, "field_3");
			CL_Q2Number (x, y, value, 3, false);
		}
		else if (!strcmp (w, "stat_string"))
		{
			value = Number (&s);
			Text (x, y, game->ConfigString (STAT (value)), 0, 0);
		}
		else if (!strcmp (w, "cstring"))
			Text (x, y, Word (&s), 320, 0);
		else if (!strcmp (w, "cstring2"))
			Text (x, y, Word (&s), 320, 0x80);
		else if (!strcmp (w, "string"))
			Text (x, y, Word (&s), 0, 0);
		else if (!strcmp (w, "string2"))
			Text (x, y, Word (&s), 0, 0x80);
		else if (!strcmp (w, "if"))
		{
			value = Number (&s);
			if (!STAT (value))
				while (*s && strcmp (Word (&s), "endif"))
					;
		}
	}
#undef STAT
}

static void Inventory (const q2nview_t *v)
{
	const q2game_t	*game = Q2N_Game ();
	const int	*have = game->Inventory ();
	int			items[Q2G_ITEMS], num = 0, chosen = 0, selected = v->now.stats[Q2STAT_SELECTED_ITEM], i, top;
	int			x = ((int)vid.width - 256) / 2, y = ((int)vid.height - 240) / 2;
	char		line[80];

	for (i=0 ; i<Q2G_ITEMS ; i++)
	{
		if (i == selected)
			chosen = num;
		if (have[i])
			items[num++] = i;
	}
	top = chosen - 17/2;
	if (num - top < 17)
		top = num - 17;
	if (top < 0)
		top = 0;
	CL_Q2Picture (x, y + 8, "inventory");
	x += 24;
	y += 24;
	Text (x, y, "    ### item\n    --- ----", 0, 0);
	y += 16;
	for (i=top ; i<num && i<top+17 ; i++, y+=8)
	{
		snprintf (line, sizeof(line), "    %3i %s", have[items[i]], game->ConfigString (Q2G_CS_ITEMS + items[i]));
		Text (x, y, line, 0, items[i] == selected ? 0 : 0x80);
		if (items[i] == selected && (int)(realtime * 10) & 1)
			Draw_Character (x + 16, y, 13);
	}
}

/*
What the level's own game has to say, over Quake's status bar: its keys at the
right, one just found or a new objective at the left, and its screens
*/
void CL_Q2QDrawHud (int bottom, int right)
{
	const q2game_t	*game = Q2N_Game ();
	q2nview_t	v;
	int			i, x, y = bottom - 26, icon;
	qboolean	key = false;

	if (!Q2N_View (&v))
		return;
	icon = v.now.stats[Q2STAT_PICKUP_ICON];
	for (i=0, x=right-26 ; i<(int)(sizeof(v.now.keys)/sizeof(v.now.keys[0])) ; i++, x-=26)
		if (v.now.keys[i] > 0 && v.now.keys[i] < MAX_NAMES)
		{
			CL_Q2Picture (x, y, game->ConfigString (Q2G_CS_IMAGES + v.now.keys[i]));
			key |= icon == v.now.keys[i];
		}
	if (key)
	{
		CL_Q2Picture (2, y, game->ConfigString (Q2G_CS_IMAGES + icon));
		i = v.now.stats[Q2STAT_PICKUP_STRING];
		if (i > 0 && i < Q2G_CS_MAX)
			Text (30, y + 8, game->ConfigString (i), 0, 0);
	}
	else if (v.now.stats[Q2STAT_HELPICON] > 0 && v.now.stats[Q2STAT_HELPICON] < MAX_NAMES)
		CL_Q2Picture (2, y, game->ConfigString (Q2G_CS_IMAGES + v.now.stats[Q2STAT_HELPICON]));
	if (v.now.stats[Q2STAT_LAYOUTS] & 1)
		Layout (game->Layout (), &v);
	if (v.now.stats[Q2STAT_LAYOUTS] & 2)
		Inventory (&v);
}

void CL_Q2NDrawHud (void)
{
	q2nview_t	v;

	if (!Q2N_View (&v))
		return;
	Layout (Q2N_Game ()->ConfigString (Q2G_CS_STATUSBAR), &v);
	if (v.now.stats[Q2STAT_LAYOUTS] & 1)
		Layout (Q2N_Game ()->Layout (), &v);
	if (v.now.stats[Q2STAT_LAYOUTS] & 2)
		Inventory (&v);
}
