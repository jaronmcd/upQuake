/*
Copyright (C) 1999-2005 Id Software, Inc.
Copyright (C) 2026 the upQuake developers
Modified by the upQuake developers on 2026-12-29, 2026-12-30, 2026-12-31.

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
sv_quake3.c -- a player who plays Quake III's game, in a match Quake's code runs

How they move and when their weapon fires is id's own code, in the library
q3player.  What it fires, what that does and what's picked up are id's
g_weapon.c, g_missile.c, g_combat.c, g_items.c and g_active.c, from
https://github.com/id-Software/Quake-III-Arena at revision
dbe4ddb10315479fc00086f08e25d968b4b43c49, with their numbers.

QuakeC has the rest, as for a player of Quake II's (sv_quake2.c): joining,
dying, scores and doors.  Its fields say what this player has in Quake's
terms, and what they do to anyone goes through its T_Damage.
*/

#include "quakedef.h"
#include "gameplay.h"
#include "gamedata.h"
#include "sv_bots.h"
#include "sv_player.h"

#define	LOOP_CHANNEL	6
#define	FIRE_CHANNEL	1
#define	QUADFACTOR		3
#define	PROTECTION		0.66f		// what armor takes
#define	MOST_AMMO		200
#define	MOST_KNOCKBACK	200

typedef enum {MOD_NONE, MOD_GAUNTLET, MOD_MACHINEGUN, MOD_SHOTGUN, MOD_GRENADE, MOD_GRENADE_SPLASH, MOD_ROCKET,
	MOD_ROCKET_SPLASH, MOD_PLASMA, MOD_PLASMA_SPLASH, MOD_RAILGUN, MOD_LIGHTNING, MOD_BFG, MOD_BFG_SPLASH,
	MOD_WATER, MOD_SLIME, MOD_LAVA, MOD_FALLING, NUM_MODS} mod_t;

#define	DAMAGE_RADIUS	1
#define	DAMAGE_NO_ARMOR	2

// what lasts from one level to the next with a player who does
typedef struct
{
	int		weapons, weapon, holdable, ammo[16];
} carried_t;

typedef struct
{
	qboolean	alive;					// playing the life s is for
	qboolean	fresh;					// QuakeC has just put them in the game
	qboolean	kept;					// carry is from the level before
	carried_t	carry;
	q3pstate_t	s;

	int			want;					// the weapon asked for
	float		view;					// how high the eyes are, on the way to s.viewheight
	int			water;
	int			airtime, hurttime, drown;	// thousandths of a second, as in s
	int			second;					// of the last second, what's gone
	qboolean	firing;
	int			death;
	int			railhits;
	int			lastkill;
	const char	*loop;

	int			pickup, pickups, hits, land, lands, reward, rewards, hurtby;
	int			sent[NUM_Q3STATS];
} player_t;

typedef struct
{
	int			weapon;					// 0: no missile
	int			damage, splash;
	float		radius;
	int			die;
	vec3_t		base, delta;			// where it was at a time, and how fast
	int			time;
	qboolean	falls;
	qboolean	loops;					// its sound has begun
} missile_t;

extern cvar_t		sv_gravity;

static player_t		players[MAX_SCOREBOARD];
static missile_t	missiles[MAX_EDICTS];
static signed char	itemof[MAX_EDICTS];		// its place in id's items
static const q3pair_t	*pairof[MAX_EDICTS];	// how many are in it, where that isn't id's
static struct {int model, frame;} queued[MAX_EDICTS];	// how a body that's been left behind looks
static int			bodymodels[NUM_Q3WEAPONS], quakebody;
static func_t		f_damage, f_regen, f_null, f_targets, f_backpack, f_spot, f_telefrag;

static struct {qboolean active, self; mod_t mod; int piece;} obituary;
static qboolean		hurting;			// Damage is doing it, and has seen to what T_Damage's hook would
static struct {edict_t *targ; vec3_t point, dir;}	hurtat;	// what T_Damage isn't told

typedef struct
{
	player_t	p;
	char		(*models)[MAX_QPATH];	// by the numbers they had
	signed char	itemof[MAX_EDICTS];
	const q3pair_t	*pairof[MAX_EDICTS];
	missile_t	missiles[MAX_EDICTS];
} save_t;
static save_t		*loaded;
static qboolean		loadedmap;			// the map is in, and its player isn't yet

static const struct {const char *name; int quake; char *fire, *ready, *firing;} weapons[NUM_Q3WEAPONS] =
{
	{"nothing", 0, NULL, NULL, NULL},
	{"Gauntlet", IT_AXE, "q3:weapons/melee/fstatck.wav", NULL, "q3:weapons/melee/fstrun.wav"},
	{"Machinegun", IT_SHOTGUN, NULL, NULL, NULL},
	{"Shotgun", IT_SUPER_SHOTGUN, "q3:weapons/shotgun/sshotf1b.wav", NULL, NULL},
	{"Grenade Launcher", IT_GRENADE_LAUNCHER, "q3:weapons/grenade/grenlf1a.wav", NULL, NULL},
	{"Rocket Launcher", IT_ROCKET_LAUNCHER, "q3:weapons/rocket/rocklf1a.wav", NULL, NULL},
	{"Lightning Gun", IT_LIGHTNING, "q3:weapons/lightning/lg_fire.wav", "q3:weapons/melee/fsthum.wav", "q3:weapons/lightning/lg_hum.wav"},
	{"Railgun", IT_LIGHTNING, "q3:weapons/railgun/railgf1a.wav", "q3:weapons/railgun/rg_hum.wav", "q3:weapons/railgun/rg_hum.wav"},
	{"Plasma Gun", IT_SUPER_NAILGUN, "q3:weapons/plasma/hyprbf1a.wav", NULL, NULL},
	{"BFG10K", IT_LIGHTNING, "q3:weapons/bfg/bfg_fire.wav", "q3:weapons/bfg/bfg_hum.wav", "q3:weapons/bfg/bfg_hum.wav"},
};
static char	*const bodies[NUM_Q3WEAPONS] = {"", "q3:body:1", "q3:body:2", "q3:body:3", "q3:body:4", "q3:body:5", "q3:body:6",
	"q3:body:7", "q3:body:8", "q3:body:9"};
static const char	*const powerupnames[NUM_Q3POWERUPS] = {"", "Quad Damage", "Battle Suit", "Speed", "Invisibility", "Regeneration", "Flight"};

static const struct {mod_t hit, splash; int damage, splashdamage, radius, speed, lasts; char *model, *loop;} shots[NUM_Q3WEAPONS] =
{
	[Q3W_GRENADELAUNCHER] = {MOD_GRENADE, MOD_GRENADE_SPLASH, 100, 100, 150, 700, 2500, "q3:missile:4", NULL},
	[Q3W_ROCKETLAUNCHER] = {MOD_ROCKET, MOD_ROCKET_SPLASH, 100, 100, 120, 900, 15000, "q3:missile:5", "q3:weapons/rocket/rockfly.wav"},
	[Q3W_PLASMAGUN] = {MOD_PLASMA, MOD_PLASMA_SPLASH, 20, 15, 20, 2000, 10000, "q3:missile:8", "q3:weapons/plasma/lasfly.wav"},
	[Q3W_BFG] = {MOD_BFG, MOD_BFG_SPLASH, 100, 100, 120, 2000, 10000, "q3:missile:9", "q3:weapons/rocket/rockfly.wav"},
};

static int Now (void)
{
	return (int)(sv.time * 1000);
}

static player_t *PlayerOf (const edict_t *ent)
{
	return &players[NUM_FOR_EDICT ((edict_t *)ent) - 1];
}

// The camera and captured guns run only this game's weapon clock.
// Each shooter keeps a separate inventory and movement state.
static player_t extra[MAX_SCOREBOARD];

static player_t *WeaponPlayer (edict_t *ent)
{
	player_t *p = &extra[NUM_FOR_EDICT (ent) - 1];
	return p->s.weapon ? p : PlayerOf (ent);
}

static qboolean Has (const player_t *p, q3powerup_t which)
{
	return p->s.powerups[which] > Now ();
}

// The sound that goes on while a weapon does what it's doing
static void StopLoop (edict_t *ent)
{
	if (sv.reliable_datagram.cursize < sv.reliable_datagram.maxsize - 16)
	{
		MSG_WriteByte (&sv.reliable_datagram, svc_stopsound);
		MSG_WriteShort (&sv.reliable_datagram, NUM_FOR_EDICT (ent)<<3 | LOOP_CHANNEL);
	}
}

static void SetLoop (edict_t *ent, const char *name)
{
	player_t	*p = WeaponPlayer (ent);

	if (p->loop == name)
		return;
	if (p->loop)
		StopLoop (ent);
	p->loop = name;
	if (name)
		SVP_Sound (ent, LOOP_CHANNEL, (char *)name, 1);
}

static void WriteDir (const vec3_t dir)
{
	int		i;

	for (i=0 ; i<3 ; i++)
		MSG_WriteChar (&sv.datagram, (int)(dir[i] * 127));
}

// What a shot did to what it hit: 1 for someone, 2 for metal, and a missile's Q3SHOT_QUAD
static void ShowImpact (int weapon, int what, const vec3_t at, const vec3_t normal)
{
	int		i;

	if (sv.datagram.cursize > MAX_DATAGRAM - 64)
		return;
	MSG_WriteByte (&sv.datagram, svc_temp_entity);
	MSG_WriteByte (&sv.datagram, TE_Q3IMPACT);
	MSG_WriteByte (&sv.datagram, weapon);
	MSG_WriteByte (&sv.datagram, what);
	for (i=0 ; i<3 ; i++)
		MSG_WriteCoord (&sv.datagram, at[i], sv.protocolflags);
	WriteDir (normal);
}

static qboolean IsSomeone (const edict_t *ent)
{
	return ((int)ent->v.flags & (FL_CLIENT|FL_MONSTER)) != 0;
}

/*
==============================================================================

DAMAGE

==============================================================================
*/

static void Reward (player_t *p, q3reward_t which)
{
	p->reward = which;
	p->rewards = (p->rewards + 1) & 255;
}

// What pushes them isn't to be walked off at once
static void Knocked (player_t *p, int knockback)
{
	if (p->s.flagtime)
		return;
	p->s.flagtime = knockback*2 < 50 ? 50 : knockback*2 > 200 ? 200 : knockback*2;
	p->s.flags |= Q3PMF_TIME_KNOCKBACK;
}

/*
Before QuakeC's T_Damage sees it, whoever's shot it is: the battle suit takes
half, and armor always takes as much as Quake III's does
*/
float SV_Q3Armor (edict_t *targ, edict_t *attacker, float damage)
{
	player_t	*p;
	qboolean	ours = hurting;

	hurting = false;			// it's for this one only
	if (damage <= 0 || !SV_Q3Plays (targ) || !targ->v.takedamage || !PlayerOf (targ)->alive)
		return damage;
	p = PlayerOf (targ);
	p->hurtby = (int)attacker->v.flags & FL_CLIENT ? NUM_FOR_EDICT (attacker) : 0;
	if (ours)
		return damage;
	targ->v.armortype = PROTECTION;
	Knocked (p, (int)damage);
	if (Has (p, Q3P_BATTLESUIT))
	{
		SVP_Sound (targ, 3, "q3:items/protect3.wav", 1);
		damage *= 0.5f;
	}
	return damage;
}

qboolean SV_Q3HurtAt (edict_t *targ, vec3_t point, vec3_t dir)
{
	if (!hurtat.targ || hurtat.targ != targ)
		return false;
	VectorCopy (hurtat.point, point);
	VectorCopy (hurtat.dir, dir);
	return true;
}

/*
id's rules for how much, and how hard it pushes; QuakeC's for what comes of
it.  A quad's part is in damage already.
*/
static void Damage (edict_t *targ, edict_t *inflictor, edict_t *attacker, const vec3_t dir, const vec3_t point,
	float damage, int flags, mod_t mod)
{
	eval_t		*quad = GetEdictFieldValue (attacker, "super_damage_finished");
	float		oldquad = 0, oldtype = targ->v.armortype, movetype = targ->v.movetype;
	player_t	*theirs = SV_Q3Plays (targ) ? PlayerOf (targ) : NULL;
	player_t	*mine = attacker != sv.edicts && SV_Q3Plays (attacker) ? PlayerOf (attacker) : NULL;
	qboolean	lived = targ->v.health > 0;
	int			knockback, self, i;
	vec3_t		way = {0, 0, 0};

	if (targ->free || !targ->v.takedamage || !f_damage)
		return;
	damage = floorf (damage);
	knockback = damage > MOST_KNOCKBACK ? MOST_KNOCKBACK : (int)damage;
	if (dir)
	{
		VectorCopy (dir, way);
		VectorNormalize (way);
	}
	if (dir && knockback > 0 && movetype == MOVETYPE_WALK)
	{
		VectorMA (targ->v.velocity, 1000.0f * knockback / 200, way, targ->v.velocity);
		if (theirs)
			Knocked (theirs, knockback);
		else if (targ->v.velocity[2] > 0)
			targ->v.flags = (int)targ->v.flags & ~FL_ONGROUND;
	}
	if (theirs && Has (theirs, Q3P_BATTLESUIT))
	{
		SVP_Sound (targ, 3, "q3:items/protect3.wav", 1);
		if (flags & DAMAGE_RADIUS || mod == MOD_FALLING)
			return;
		damage *= 0.5f;
	}
	if (targ == attacker)
		damage = floorf (damage * 0.5f);
	if (damage < 1)
		damage = 1;
	if (point && IsSomeone (targ))
	{
		vec3_t	back;

		VectorScale (way, -1, back);
		SV_StartParticle ((float *)point, back, 73, damage*2 < 255 ? (int)damage*2 : 254);
	}
	if (mine && targ != attacker && lived && IsSomeone (targ))
		mine->hits = (mine->hits + 1) & 0xffff;

	if (flags & DAMAGE_NO_ARMOR)
		targ->v.armortype = 0;
	else if (theirs)
		targ->v.armortype = PROTECTION;
	if (attacker != sv.edicts && quad)
	{
		oldquad = quad->_float;
		quad->_float = 0;
	}
	if (movetype == MOVETYPE_WALK)
		targ->v.movetype = MOVETYPE_FLY;		// which it doesn't push

	memset (&obituary, 0, sizeof(obituary));
	obituary.active = mod != MOD_NONE;
	obituary.self = targ == attacker;
	obituary.mod = mod;
	hurting = true;
	hurtat.targ = targ;
	VectorCopy (way, hurtat.dir);
	if (point)
	{
		VectorCopy (point, hurtat.point);
	}
	else
		for (i=0 ; i<3 ; i++)
			hurtat.point[i] = targ->v.origin[i] + (targ->v.mins[i] + targ->v.maxs[i]) * 0.5f;
	pr_global_struct->time = sv.time;
	self = pr_global_struct->self;
	G_INT (OFS_PARM0) = EDICT_TO_PROG (targ);
	G_INT (OFS_PARM1) = EDICT_TO_PROG (inflictor);
	G_INT (OFS_PARM2) = EDICT_TO_PROG (attacker);
	G_FLOAT (OFS_PARM3) = damage;
	PR_ExecuteProgram (f_damage);
	pr_global_struct->self = self;
	obituary.active = false;
	hurting = false;
	hurtat.targ = NULL;

	if (attacker != sv.edicts && quad)
		quad->_float = oldquad;
	if (targ->free)
		return;
	if (movetype == MOVETYPE_WALK && targ->v.movetype == MOVETYPE_FLY)
		targ->v.movetype = MOVETYPE_WALK;
	if (flags & DAMAGE_NO_ARMOR && targ->v.health > 0)
		targ->v.armortype = oldtype;
	if (mine && targ != attacker && lived && targ->v.health <= 0 && (int)targ->v.flags & FL_CLIENT)
	{
		if (mod == MOD_GAUNTLET)
			Reward (mine, Q3R_HUMILIATION);
		else if (mine->lastkill && Now () - mine->lastkill < 3000)
			Reward (mine, Q3R_EXCELLENT);
		mine->lastkill = Now ();
	}
}

static qboolean ClearLine (vec3_t from, const vec3_t dest, edict_t *pass, edict_t *targ)
{
	vec3_t	end;
	trace_t	trace;

	VectorCopy (dest, end);
	trace = SV_Move (from, vec3_origin, vec3_origin, end, MOVE_NOMONSTERS, pass);
	return trace.fraction == 1 || trace.ent == targ;
}

static qboolean CanDamage (edict_t *targ, vec3_t from, edict_t *pass)
{
	static const float	corners[5][2] = {{0, 0}, {15, 15}, {15, -15}, {-15, 15}, {-15, -15}};
	vec3_t	mid, dest;
	int		i;

	for (i=0 ; i<3 ; i++)
		mid[i] = (targ->v.absmin[i] + targ->v.absmax[i]) * 0.5;
	for (i=0 ; i<5 ; i++)
	{
		VectorCopy (mid, dest);
		dest[0] += corners[i][0];
		dest[1] += corners[i][1];
		if (ClearLine (from, dest, pass, targ))
			return true;
	}
	return false;
}

static void RadiusDamage (vec3_t from, edict_t *inflictor, edict_t *attacker, float damage, float radius, edict_t *ignore, mod_t mod)
{
	edict_t	*ent;
	vec3_t	off, dir;
	float	away;
	int		i, j;

	SV_WaterBlast (inflictor, damage);
	for (i=1 ; i<sv.num_edicts ; i++)
	{
		ent = EDICT_NUM (i);
		if (ent->free || ent == ignore || !ent->v.takedamage || ent->v.solid == SOLID_NOT)
			continue;
		for (j=0 ; j<3 ; j++)
			off[j] = from[j] < ent->v.absmin[j] ? ent->v.absmin[j] - from[j] : from[j] > ent->v.absmax[j] ? from[j] - ent->v.absmax[j] : 0;
		away = Length (off);
		if (away >= radius || !CanDamage (ent, from, inflictor))
			continue;
		if (ent->v.movetype == MOVETYPE_PUSH)		// its origin isn't where it is
		{
			for (j=0 ; j<3 ; j++)
				dir[j] = (ent->v.absmin[j] + ent->v.absmax[j]) * 0.5 - from[j];
		}
		else
			VectorSubtract (ent->v.origin, from, dir);
		dir[2] += 24;			// which throws them up more
		Damage (ent, inflictor, attacker, dir, NULL, damage * (1 - away / radius), DAMAGE_RADIUS, mod);
	}
}

/*
QuakeC says who killed whom in four pieces: a name, how, a name and its end.
The bots keep score by its own words, so only what's shown is changed.
*/
char *SV_Q3Obituary (char *text)
{
	static char	*const ways[][2] =
	{
		{NULL, NULL}, {" was pummeled by ", "\n"}, {" was machinegunned by ", "\n"}, {" was gunned down by ", "\n"},
		{" ate ", "'s grenade\n"}, {" was shredded by ", "'s shrapnel\n"}, {" ate ", "'s rocket\n"},
		{" almost dodged ", "'s rocket\n"}, {" was melted by ", "'s plasmagun\n"}, {" was melted by ", "'s plasmagun\n"},
		{" was railed by ", "\n"}, {" was electrocuted by ", "\n"}, {" was blasted by ", "'s BFG\n"}, {" was blasted by ", "'s BFG\n"},
	};

	if (!obituary.active || !pr_xfunction || strcmp (PR_GetString (pr_xfunction->s_name), "ClientObituary"))
		return text;
	obituary.piece++;
	if (obituary.self || obituary.mod >= MOD_WATER)
	{	// a name, and the rest
		if (obituary.piece != 2)
			return obituary.piece == 1 ? text : "";
		switch (obituary.mod)
		{
		case MOD_WATER: return " sank like a rock.\n";
		case MOD_SLIME: return " melted.\n";
		case MOD_LAVA: return " does a back flip into the lava.\n";
		case MOD_FALLING: return " cratered.\n";
		case MOD_GRENADE:
		case MOD_GRENADE_SPLASH: return " tripped on its own grenade.\n";
		case MOD_ROCKET_SPLASH: return " blew itself up.\n";
		case MOD_PLASMA_SPLASH: return " melted itself.\n";
		case MOD_BFG_SPLASH: return " should have used a smaller gun.\n";
		default: return " killed itself.\n";
		}
	}
	if (teamplay.value)
		return text;
	if (obituary.piece == 2 || obituary.piece == 4)
		return ways[obituary.mod][obituary.piece/2 - 1];
	return text;
}

/*
==============================================================================

WHAT'S FIRED

==============================================================================
*/

static void MissilePlace (const missile_t *m, int time, vec3_t out)
{
	float	t = (time - m->time) * 0.001f;

	VectorMA ((float *)m->base, t, (float *)m->delta, out);
	if (m->falls)
		out[2] -= 0.5f * 800 * t * t;
}

static void MissileSpeed (const missile_t *m, int time, vec3_t out)
{
	VectorCopy (m->delta, out);
	if (m->falls)
		out[2] -= 800 * (time - m->time) * 0.001f;
}

static void PointAlong (edict_t *m)
{
	const float	*v = m->v.velocity;

	if (!v[0] && !v[1] && !v[2])
		return;
	m->v.angles[YAW] = atan2 (v[1], v[0]) * 180 / M_PI;
	m->v.angles[PITCH] = atan2 (v[2], sqrt (v[0]*v[0] + v[1]*v[1])) * 180 / M_PI;
}

static void Launch (edict_t *ent, int weapon, vec3_t start, vec3_t dir, int quad)
{
	edict_t		*m = ED_Alloc ();
	missile_t	*info = &missiles[NUM_FOR_EDICT (m)];

	m->v.owner = EDICT_TO_PROG (ent);
	m->v.classname = SVP_Name (weapon == Q3W_GRENADELAUNCHER ? "grenade" : "missile");
	m->v.movetype = weapon == Q3W_GRENADELAUNCHER ? MOVETYPE_BOUNCE : MOVETYPE_FLYMISSILE;	// what the bots go by: it moves itself
	m->v.solid = SOLID_BBOX;
	m->v.touch = f_null;
	memset (info, 0, sizeof(*info));
	info->weapon = weapon;
	info->damage = shots[weapon].damage * quad;
	info->splash = shots[weapon].splashdamage * quad;
	info->radius = shots[weapon].radius;
	info->die = Now () + shots[weapon].lasts;
	info->time = Now () - 50;		// a bit along already
	info->falls = weapon == Q3W_GRENADELAUNCHER;
	VectorCopy (start, info->base);
	VectorScale (dir, shots[weapon].speed, info->delta);
	VectorCopy (start, m->v.origin);
	VectorCopy (start, m->v.oldorigin);
	VectorCopy (info->delta, m->v.velocity);
	PointAlong (m);
	SVP_SetModel (m, shots[weapon].model);
	SV_LinkEdict (m, false);
}

static void FreeMissile (edict_t *m)
{
	missile_t	*info = &missiles[NUM_FOR_EDICT (m)];

	if (info->loops)
		StopLoop (m);
	info->weapon = 0;
	ED_Free (m);
}

static void Explode (edict_t *m, edict_t *other, const vec3_t normal, int what)
{
	missile_t	info = missiles[NUM_FOR_EDICT (m)];
	edict_t		*owner = PROG_TO_EDICT (m->v.owner);
	vec3_t		speed;

	missiles[NUM_FOR_EDICT (m)].weapon = 0;		// whatever this sets off, it's gone off
	m->v.solid = SOLID_NOT;
	ShowImpact (info.weapon, what | (info.damage > shots[info.weapon].damage ? Q3SHOT_QUAD : 0), m->v.origin, normal);
	if (other && other->v.takedamage)
	{
		MissileSpeed (&info, Now (), speed);
		if (!Length (speed))
			speed[2] = 1;
		Damage (other, m, owner, speed, m->v.origin, info.damage, 0, shots[info.weapon].hit);
	}
	RadiusDamage (m->v.origin, m, owner, info.splash, info.radius, other && other->v.takedamage ? other : NULL, shots[info.weapon].splash);
	if (info.loops)
		StopLoop (m);
	ED_Free (m);
}

static void Bounce (edict_t *m, missile_t *info, vec3_t normal, float fraction)
{
	int		now = Now ();
	vec3_t	speed;

	MissileSpeed (info, now - (int)(host_frametime * 1000 * (1 - fraction)), speed);
	VectorMA (speed, -2 * DotProduct (speed, normal), normal, info->delta);
	VectorScale (info->delta, 0.65f, info->delta);
	info->time = now;
	if (normal[2] > 0.2f && Length (info->delta) < 40)
	{
		VectorCopy (vec3_origin, info->delta);
		info->falls = false;
		m->v.flags = (int)m->v.flags | FL_ONGROUND;
	}
	else
		VectorAdd (m->v.origin, normal, m->v.origin);
	VectorCopy (m->v.origin, info->base);
	SVP_Sound (m, 2, rand () & 1 ? "q3:weapons/grenade/hgrenb1a.wav" : "q3:weapons/grenade/hgrenb2a.wav", 1);
}

// id's G_RunMissile, in place of Quake's own way for things to fly
qboolean SV_Q3Missile (edict_t *ent)
{
	missile_t	*info = &missiles[NUM_FOR_EDICT (ent)];
	edict_t		*other;
	vec3_t		to, up = {0, 0, 1};
	trace_t		trace;

	if (!Gameplay_Weapons (GAMEPLAY_QUAKE3) || !info->weapon)
		return false;
	if (shots[info->weapon].loop && !info->loops)
	{
		SVP_Sound (ent, LOOP_CHANNEL, shots[info->weapon].loop, 1);
		info->loops = true;
	}
	MissilePlace (info, Now (), to);
	trace = SV_Move (ent->v.origin, vec3_origin, vec3_origin, to, MOVE_NORMAL, ent);
	if (trace.startsolid || trace.allsolid)
		trace.fraction = 0;
	else
		VectorCopy (trace.endpos, ent->v.origin);
	MissileSpeed (info, Now (), ent->v.velocity);
	if (info->weapon != Q3W_GRENADELAUNCHER)
		PointAlong (ent);
	SV_LinkEdict (ent, true);
	if (ent->free || !info->weapon)
		return true;
	if (trace.fraction < 1)
	{
		VectorCopy (info->delta, to);
		VectorNormalize (to);
		other = trace.ent ? trace.ent : sv.edicts;
		if (other == sv.edicts && SVP_IsSky (ent->v.origin, to))
		{
			FreeMissile (ent);
			return true;
		}
		if (info->weapon == Q3W_GRENADELAUNCHER && !other->v.takedamage)
			Bounce (ent, info, trace.fraction > 0 ? trace.plane.normal : up, trace.fraction);
		else
		{
			Explode (ent, other, trace.fraction > 0 ? trace.plane.normal : up, IsSomeone (other));
			return true;
		}
	}
	if (info->die <= Now ())
		Explode (ent, NULL, up, 0);
	return true;
}

// Something ran into one: it's not solid to them till it moves itself
qboolean SV_Q3Impact (edict_t *ent, edict_t *other)
{
	return Gameplay_Weapons (GAMEPLAY_QUAKE3) && (missiles[NUM_FOR_EDICT (ent)].weapon || missiles[NUM_FOR_EDICT (other)].weapon);
}

static void Aim (edict_t *ent, vec3_t forward, vec3_t right, vec3_t up, vec3_t muzzle)
{
	int		i;

	AngleVectors (ent->v.v_angle, forward, right, up);
	VectorCopy (ent->v.origin, muzzle);
	muzzle[2] += WeaponPlayer (ent)->s.viewheight;
	VectorMA (muzzle, 14, forward, muzzle);
	for (i=0 ; i<3 ; i++)
		muzzle[i] = (int)muzzle[i];
}

// Whether it hit someone
static qboolean Pellet (edict_t *ent, vec3_t muzzle, vec3_t forward, vec3_t right, vec3_t up,
	float r, float u, int damage, int weapon, mod_t mod)
{
	vec3_t	end, dir;
	trace_t	trace;

	// id's reaches sixteen times as far, and spreads as much more
	VectorMA (muzzle, 8192, forward, end);
	VectorMA (end, r, right, end);
	VectorMA (end, u, up, end);
	VectorSubtract (end, muzzle, dir);
	VectorNormalize (dir);
	trace = SV_Move (muzzle, vec3_origin, vec3_origin, end, MOVE_NORMAL, ent);
	if (trace.fraction == 1 || !trace.ent || SVP_IsSky (trace.endpos, dir))
		return false;
	if (IsSomeone (trace.ent))
		ShowImpact (weapon, 1, trace.endpos, trace.plane.normal);
	else
		ShowImpact (weapon, 0, trace.endpos, trace.plane.normal);
	if (!trace.ent->v.takedamage)
		return false;
	Damage (trace.ent, ent, ent, forward, trace.endpos, damage, 0, mod);
	return true;
}

static void FireRailgun (edict_t *ent, player_t *p, int damage)
{
	vec3_t	forward, right, up, muzzle, from, end, start;
	edict_t	*through[4];
	float	solid[4];
	trace_t	trace;
	int		i, count = 0, hits = 0;

	Aim (ent, forward, right, up, muzzle);
	VectorCopy (muzzle, from);
	VectorMA (muzzle, 8192, forward, end);
	while (count < 4)
	{
		trace = SV_Move (from, vec3_origin, vec3_origin, end, MOVE_NORMAL, ent);
		if (trace.fraction == 1 || !trace.ent)
			break;
		if (trace.ent->v.takedamage)
		{
			hits += IsSomeone (trace.ent);
			Damage (trace.ent, ent, ent, forward, trace.endpos, damage, 0, MOD_RAILGUN);
		}
		if (trace.ent->free || !IsSomeone (trace.ent) || trace.ent->v.solid == SOLID_NOT)
			break;
		through[count] = trace.ent;		// on through each body it meets
		solid[count++] = trace.ent->v.solid;
		trace.ent->v.solid = SOLID_NOT;
		VectorCopy (trace.endpos, from);
	}
	for (i=0 ; i<count ; i++)
		if (through[i]->v.solid == SOLID_NOT && through[i]->v.health > 0)
			through[i]->v.solid = solid[i];
	VectorMA (muzzle, 4, right, start);
	VectorMA (start, -1, up, start);
	if (SVP_BeginTempEntity (TE_Q3RAIL, start))
		for (i=0 ; i<3 ; i++)
			MSG_WriteCoord (&sv.datagram, trace.endpos[i], sv.protocolflags);
	if (trace.fraction < 1 && !SVP_IsSky (trace.endpos, forward))
		ShowImpact (Q3W_RAILGUN, 0, trace.endpos, trace.plane.normal);
	p->railhits = hits ? p->railhits + hits : 0;
	if (p->railhits >= 2)
	{
		p->railhits -= 2;
		Reward (p, Q3R_IMPRESSIVE);
	}
}

static void FireLightning (edict_t *ent, int damage)
{
	vec3_t	forward, right, up, muzzle, end;
	trace_t	trace;
	int		i;

	Aim (ent, forward, right, up, muzzle);
	VectorMA (muzzle, 768, forward, end);
	trace = SV_Move (muzzle, vec3_origin, vec3_origin, end, MOVE_NORMAL, ent);
	if (sv.datagram.cursize < MAX_DATAGRAM - 64)
	{
		MSG_WriteByte (&sv.datagram, svc_temp_entity);
		MSG_WriteByte (&sv.datagram, TE_Q3BEAM);
		MSG_WriteShort (&sv.datagram, NUM_FOR_EDICT (ent));
		for (i=0 ; i<3 ; i++)
			MSG_WriteCoord (&sv.datagram, trace.endpos[i], sv.protocolflags);
	}
	if (trace.fraction == 1 || !trace.ent)
		return;
	if (IsSomeone (trace.ent) || !SVP_IsSky (trace.endpos, forward))
		ShowImpact (Q3W_LIGHTNING, IsSomeone (trace.ent), trace.endpos, trace.plane.normal);
	if (trace.ent->v.takedamage)
		Damage (trace.ent, ent, ent, forward, trace.endpos, damage, 0, MOD_LIGHTNING);
}

// Whether a blow lands, which is what makes it one
static qboolean FireGauntlet (edict_t *ent, player_t *p)
{
	vec3_t	forward, right, up, muzzle, end;
	trace_t	trace;

	Aim (ent, forward, right, up, muzzle);
	VectorMA (muzzle, 32, forward, end);
	trace = SV_Move (muzzle, vec3_origin, vec3_origin, end, MOVE_NORMAL, ent);
	if (trace.fraction == 1 || !trace.ent || !trace.ent->v.takedamage)
		return false;
	if (Has (p, Q3P_QUAD))
		SVP_Sound (ent, 3, "q3:items/damage3.wav", 1);
	Damage (trace.ent, ent, ent, forward, trace.endpos, Has (p, Q3P_QUAD) ? 50 * QUADFACTOR : 50, 0, MOD_GAUNTLET);
	return true;
}

static void Fire (edict_t *ent, player_t *p)
{
	static char	*const rattle[4] = {"q3:weapons/machinegun/machgf1b.wav", "q3:weapons/machinegun/machgf2b.wav",
		"q3:weapons/machinegun/machgf3b.wav", "q3:weapons/machinegun/machgf4b.wav"};
	eval_t	*heard = GetEdictFieldValue (ent, "show_hostile");
	int		i, quad = Has (p, Q3P_QUAD) ? QUADFACTOR : 1;
	vec3_t	forward, right, up, muzzle;
	float	r, u;

	if (heard)
		heard->_float = sv.time + 1;
	if (quad > 1)
		SVP_Sound (ent, 3, "q3:items/damage3.wav", 1);
	if (p->s.weapon == Q3W_MACHINEGUN)
		SVP_Sound (ent, FIRE_CHANNEL, rattle[rand () & 3], 1);
	else if (weapons[p->s.weapon].fire && (p->s.weapon != Q3W_LIGHTNING || p->loop != weapons[Q3W_LIGHTNING].firing))
		SVP_Sound (ent, FIRE_CHANNEL, weapons[p->s.weapon].fire, 1);
	if (sv.datagram.cursize < MAX_DATAGRAM - 64)
	{
		MSG_WriteByte (&sv.datagram, svc_temp_entity);
		MSG_WriteByte (&sv.datagram, TE_Q3FIRE);
		MSG_WriteShort (&sv.datagram, NUM_FOR_EDICT (ent));
		MSG_WriteByte (&sv.datagram, p->s.weapon | (quad > 1 ? Q3SHOT_QUAD : 0));
	}
	Aim (ent, forward, right, up, muzzle);
	switch (p->s.weapon)
	{
	case Q3W_MACHINEGUN:
		r = SVP_Random () * M_PI * 2;
		u = sin (r) * SVP_CRandom () * 200;
		r = cos (r) * SVP_CRandom () * 200;
		Pellet (ent, muzzle, forward, right, up, r, u, (teamplay.value ? 5 : 7) * quad, Q3W_MACHINEGUN, MOD_MACHINEGUN);
		break;
	case Q3W_SHOTGUN:
		for (i=0 ; i<11 ; i++)
			Pellet (ent, muzzle, forward, right, up, SVP_CRandom () * 700, SVP_CRandom () * 700, 10 * quad, Q3W_SHOTGUN, MOD_SHOTGUN);
		break;
	case Q3W_GRENADELAUNCHER:
		forward[2] += 0.2f;
		VectorNormalize (forward);
		Launch (ent, p->s.weapon, muzzle, forward, quad);
		break;
	case Q3W_ROCKETLAUNCHER:
	case Q3W_PLASMAGUN:
	case Q3W_BFG:
		Launch (ent, p->s.weapon, muzzle, forward, quad);
		break;
	case Q3W_LIGHTNING:
		FireLightning (ent, 8 * quad);
		break;
	case Q3W_RAILGUN:
		FireRailgun (ent, p, 100 * quad);
		break;
	}
}

/*
==============================================================================

WEAPONS AND WHAT'S CARRIED

==============================================================================
*/

#define	HAS(p, w)	((p)->s.weapons & 1<<(w))

static qboolean Usable (const player_t *p, int w)
{
	return HAS (p, w) && p->s.ammo[w];
}

static void NextWeapon (player_t *p, int dir)
{
	int		i, w = p->want;

	for (i=1 ; i<NUM_Q3WEAPONS ; i++)
	{
		w += dir;
		if (w < Q3W_GAUNTLET)
			w = NUM_Q3WEAPONS - 1;
		if (w == NUM_Q3WEAPONS)
			w = Q3W_GAUNTLET;
		if (w != Q3W_GAUNTLET && Usable (p, w))		// id's passes the gauntlet over too
		{
			p->want = w;
			return;
		}
	}
}

static void OutOfAmmo (edict_t *ent, player_t *p)
{
	int		w;

	SVP_Sound (ent, 2, "q3:weapons/noammo.wav", 1);
	for (w=NUM_Q3WEAPONS-1 ; w>0 ; w--)
		if (Usable (p, w))
		{
			p->want = w;
			return;
		}
}

static qboolean Impulse (player_t *p, int impulse)
{
	if (impulse >= 1 && impulse <= 9)
	{
		if (HAS (p, impulse))
			p->want = impulse;
	}
	else if (impulse == Q2IMP_BFG)
	{
		if (HAS (p, Q3W_BFG))
			p->want = Q3W_BFG;
	}
	else if (impulse == 10)
		NextWeapon (p, 1);
	else if (impulse == 12)
		NextWeapon (p, -1);
	else
		return false;
	return true;
}

static void AddAmmo (player_t *p, int weapon, int count)
{
	if (p->s.ammo[weapon] < 0)
		return;
	p->s.ammo[weapon] += count;
	if (p->s.ammo[weapon] > MOST_AMMO)
		p->s.ammo[weapon] = MOST_AMMO;
}

static void ToState (edict_t *ent, player_t *p)
{
	p->s.health = ent->v.health;
	p->s.armor = ent->v.armorvalue;
	p->s.maxhealth = ent->v.max_health > 0 ? ent->v.max_health : 100;
}

static int RespawnOf (const q3pitem_t *item)
{
	switch (item->kind)
	{
	case Q3I_WEAPON: return 5;
	case Q3I_AMMO: return 40;
	case Q3I_ARMOR: return 25;
	case Q3I_HEALTH: return 35;
	case Q3I_POWERUP: return 120;
	case Q3I_HOLDABLE: return 60;
	default: return 0;
	}
}

// 0 if it's left where it is; else the seconds till it's back
static int Take (edict_t *ent, player_t *p, int which, const q3pair_t *pair)
{
	const q3pitem_t	*item = Quake3_Item (which);
	int			i, count, most, more = false;

	ToState (ent, p);
	count = pair && pair->count ? pair->count : item->quantity;
	for (i=0 ; pair && i<2 ; i++)
		if (pair->also[i].weapon && p->s.ammo[pair->also[i].weapon] >= 0 && p->s.ammo[pair->also[i].weapon] < MOST_AMMO)
			more = true;
	if (!more && !Quake3_Rules ()->CanTake (&p->s, which, count))
		return 0;
	for (i=0 ; pair && i<2 ; i++)
		if (pair->also[i].weapon)
			AddAmmo (p, pair->also[i].weapon, pair->also[i].count);
	switch (item->kind)
	{
	case Q3I_WEAPON:
		p->s.weapons |= 1<<item->which;
		AddAmmo (p, item->which, p->s.ammo[item->which] < count ? count - p->s.ammo[item->which] : 1);
		if (item->which != Q3W_MACHINEGUN)
			p->want = item->which;
		return RespawnOf (item);
	case Q3I_AMMO:
		AddAmmo (p, item->which, count);
		return RespawnOf (item);
	case Q3I_ARMOR:
		ent->v.armorvalue += count;
		if (ent->v.armorvalue > p->s.maxhealth * 2)
			ent->v.armorvalue = p->s.maxhealth * 2;
		ent->v.armortype = PROTECTION;
		return RespawnOf (item);
	case Q3I_HEALTH:
		most = item->quantity == 5 || item->quantity == 100 ? p->s.maxhealth * 2 : p->s.maxhealth;
		ent->v.health = ent->v.health + count > most ? most : ent->v.health + count;
		return RespawnOf (item);
	case Q3I_POWERUP:
		if (item->which <= Q3P_NONE || item->which >= NUM_Q3POWERUPS)
			return 0;
		if (!Has (p, item->which))
			p->s.powerups[item->which] = Now () - Now () % 1000;
		p->s.powerups[item->which] += count * 1000;
		return RespawnOf (item);
	case Q3I_HOLDABLE:
		p->s.holdable = which;
		return RespawnOf (item);
	default:
		return 0;
	}
}

static void Show (edict_t *ent, player_t *p, int which)
{
	p->pickup = which;
	p->pickups = (p->pickups + 1) & 255;
	MSG_WriteByte (&svs.clients[NUM_FOR_EDICT (ent) - 1].message, svc_stufftext);
	MSG_WriteString (&svs.clients[NUM_FOR_EDICT (ent) - 1].message, "bf\n");
}

// What someone dropped is Quake's: the gun it's nearest to, and what fits it
static void TakeBackpack (edict_t *pack, edict_t *ent, player_t *p)
{
	int		w, items = pack->v.items;

	for (w=Q3W_SHOTGUN ; w<=Q3W_PLASMAGUN ; w++)
		if (w != Q3W_RAILGUN && items & weapons[w].quake && !HAS (p, w))
		{
			p->s.weapons |= 1<<w;
			p->want = w;
		}
	AddAmmo (p, Q3W_SHOTGUN, pack->v.ammo_shells / 4);
	AddAmmo (p, Q3W_MACHINEGUN, pack->v.ammo_nails + pack->v.ammo_shells * 2);
	AddAmmo (p, Q3W_PLASMAGUN, pack->v.ammo_nails / 2);
	AddAmmo (p, Q3W_ROCKETLAUNCHER, pack->v.ammo_rockets);
	AddAmmo (p, Q3W_GRENADELAUNCHER, pack->v.ammo_rockets);
	AddAmmo (p, Q3W_LIGHTNING, pack->v.ammo_cells * 3);
	SVP_Sound (ent, 3, "q3:misc/am_pkup.wav", 1);
	Show (ent, p, 0);
	ED_Free (pack);
}

static char *PickupSound (int which)
{
	static char	*kept[64];
	const q3pitem_t	*item = Quake3_Item (which);

	if (!item || which >= 64 || !item->sound || strncmp (item->sound, "sound/", 6))
		return NULL;
	if (!kept[which])
	{
		kept[which] = malloc (strlen (item->sound) + 1);
		if (!kept[which])
			return NULL;
		sprintf (kept[which], "q3:%s", item->sound + 6);
	}
	return kept[which];
}

qboolean SV_Q3Touch (edict_t *thing, edict_t *ent)
{
	int			num = NUM_FOR_EDICT (thing), back;
	player_t	*p;
	ddef_t		*activator;

	if (!Gameplay_Runs (GAMEPLAY_QUAKE3) || !SV_Q3Plays (ent) || ent->v.health <= 0)
		return false;
	p = PlayerOf (ent);
	if (f_backpack && thing->v.touch == f_backpack)
	{
		if (p->alive)
			TakeBackpack (thing, ent, p);
		return true;
	}
	if (!itemof[num])
		return false;
	if (!p->alive)
		return true;
	back = Take (ent, p, itemof[num], pairof[num]);
	if (!back)
		return true;
	Show (ent, p, itemof[num]);
	Con_DPrintf ("%s took %s, a %s\n", PR_GetString (ent->v.netname), Quake3_Item (itemof[num])->classname, PR_GetString (thing->v.classname));
	if (PickupSound (itemof[num]))
		SVP_Sound (ent, 3, PickupSound (itemof[num]), 1);
	thing->v.model = 0;
	thing->v.solid = SOLID_NOT;
	thing->v.nextthink = 0;
	if (deathmatch.value)
	{
		thing->v.think = f_regen;
		thing->v.nextthink = sv.time + back;
	}
	activator = ED_FindGlobal ("activator");
	if (activator)
		G_INT (activator->ofs) = EDICT_TO_PROG (ent);
	SVP_CallProgs (f_targets, thing, ent);
	return true;
}

/*
What a bot can know: what it has, and what a thing would give it (sv_bots.h)
*/
void SV_Q3Arms (edict_t *ent, botarms_t *out)
{
	const player_t	*p = PlayerOf (ent);
	int				w;

	if (!SV_Q3Plays (ent) || !p->alive || p->fresh)
		return;
	out->weapon = p->s.weapon;
	out->have = p->s.weapons;
	if (Has (p, Q3P_BATTLESUIT))
		out->suit = (p->s.powerups[Q3P_BATTLESUIT] - Now ()) * 0.001f;
	if (Has (p, Q3P_HASTE))
		out->haste = (p->s.powerups[Q3P_HASTE] - Now ()) * 0.001f;
	if (Has (p, Q3P_REGEN))
		out->regen = (p->s.powerups[Q3P_REGEN] - Now ()) * 0.001f;
	out->ready = p->s.weaponstate == Q3S_READY && p->s.weapontime <= 0 && p->want == p->s.weapon;
	if (p->s.weaponstate == Q3S_FIRING && p->s.weapontime > 0)
		out->refire = p->s.weapontime;
	for (w=1 ; w<NUM_Q3WEAPONS ; w++)
		out->shots[w] = p->s.ammo[w];
	if (p->s.holdable && Quake3_Item (p->s.holdable))
		out->held = 1u<<Quake3_Item (p->s.holdable)->which;
}

int SV_Q3HurtingGun (void)
{
	static const byte	gunof[NUM_MODS] = {[MOD_GAUNTLET] = Q3W_GAUNTLET, [MOD_MACHINEGUN] = Q3W_MACHINEGUN, [MOD_SHOTGUN] = Q3W_SHOTGUN,
		[MOD_GRENADE] = Q3W_GRENADELAUNCHER, [MOD_GRENADE_SPLASH] = Q3W_GRENADELAUNCHER, [MOD_ROCKET] = Q3W_ROCKETLAUNCHER,
		[MOD_ROCKET_SPLASH] = Q3W_ROCKETLAUNCHER, [MOD_PLASMA] = Q3W_PLASMAGUN, [MOD_PLASMA_SPLASH] = Q3W_PLASMAGUN,
		[MOD_RAILGUN] = Q3W_RAILGUN, [MOD_LIGHTNING] = Q3W_LIGHTNING, [MOD_BFG] = Q3W_BFG, [MOD_BFG_SPLASH] = Q3W_BFG};

	return obituary.active ? gunof[obituary.mod] : 0;
}

int SV_Q3MissileFor (edict_t *m, botmissile_t *out)
{
	const missile_t	*info = &missiles[NUM_FOR_EDICT (m)];

	if (!info->weapon)
		return false;
	out->gun = info->weapon;
	out->damage = info->damage;
	out->splash = info->splash;
	out->radius = info->radius;
	return true;
}

// What's drawn over them just now (Layer in gl_q3model.c), and that they fly.  Nothing shows on someone
// invisible, and regeneration only flashes, for the first tenth of each second.
int SV_Q3SeenPowers (edict_t *ent)
{
	const player_t	*p = PlayerOf (ent);

	if (!SV_Q3Plays (ent) || !p->alive)
		return 0;
	return (Has (p, Q3P_FLIGHT) ? BOTPOWER_FLIGHT : 0) | (Has (p, Q3P_INVIS) ? 0 :
		(Has (p, Q3P_QUAD) ? BOTPOWER_GLOW : 0) | (Has (p, Q3P_BATTLESUIT) ? BOTPOWER_SUIT : 0) | (Has (p, Q3P_REGEN) && !((int)(sv.time * 10) % 10) ? BOTPOWER_REGEN : 0));
}

// What a thing is to anyone who plays this: seconds till it's back, and its noise.  0 and NULL if it's nothing to them.
int SV_Q3ItemRespawn (edict_t *thing)
{
	int		which = Gameplay_Runs (GAMEPLAY_QUAKE3) ? itemof[NUM_FOR_EDICT (thing)] : 0;

	return which ? RespawnOf (Quake3_Item (which)) : 0;
}

const char *SV_Q3ItemName (edict_t *thing)
{
	int		which = Gameplay_Runs (GAMEPLAY_QUAKE3) ? itemof[NUM_FOR_EDICT (thing)] : 0;

	return which ? Quake3_Item (which)->classname : "nothing";
}

const char *SV_Q3ItemSound (edict_t *thing)
{
	int		which = Gameplay_Runs (GAMEPLAY_QUAKE3) ? itemof[NUM_FOR_EDICT (thing)] : 0;

	return which ? PickupSound (which) : NULL;
}

// For tests: a hit as one of its weapons makes it (sv_botglue.c)
void SV_Q3TestHit (edict_t *targ, edict_t *attacker, vec3_t dir, int damage)
{
	Damage (targ, attacker, attacker, dir, targ->v.origin, damage, 0, MOD_MACHINEGUN);
}

// For tests: the battle suit on for a minute, or off
void SV_Q3TestGuard (edict_t *ent, qboolean on)
{
	PlayerOf (ent)->s.powerups[Q3P_BATTLESUIT] = on ? Now () + 60000 : 0;
}

static int Room (const player_t *p, int weapon, int count)
{
	int		room = MOST_AMMO - p->s.ammo[weapon];

	return p->s.ammo[weapon] < 0 || room <= 0 ? 0 : count < room ? count : room;
}

qboolean SV_Q3ItemFor (edict_t *thing, edict_t *ent, botitem_t *out)
{
	int				num = NUM_FOR_EDICT (thing), i, count, most;
	const q3pitem_t	*item;
	const q3pair_t	*pair;
	player_t		*p;

	if (!Gameplay_Runs (GAMEPLAY_QUAKE3) || !SV_Q3Plays (ent) || !itemof[num])
		return false;
	item = Quake3_Item (itemof[num]);
	pair = pairof[num];
	p = PlayerOf (ent);
	ToState (ent, p);
	count = pair && pair->count ? pair->count : item->quantity;
	out->which = item->which;
	out->respawn = RespawnOf (item);
	switch (item->kind)
	{
	case Q3I_WEAPON:
		out->kind = BOTITEM_WEAPON;
		out->weapons = 1u<<item->which;
		out->gain = p->s.ammo[item->which] < count ? count - p->s.ammo[item->which] : Room (p, item->which, 1);
		if (!HAS (p, item->which))
			out->gain++;
		break;
	case Q3I_AMMO:
		out->kind = BOTITEM_AMMO;
		out->weapons = 1u<<item->which;
		out->gain = Room (p, item->which, count);
		for (i=0 ; pair && i<2 ; i++)
			if (pair->also[i].weapon)
			{
				out->weapons |= 1u<<pair->also[i].weapon;
				out->gain += Room (p, pair->also[i].weapon, pair->also[i].count);
			}
		break;
	case Q3I_ARMOR:
		out->kind = BOTITEM_ARMOR;
		most = p->s.maxhealth * 2 - p->s.armor;
		out->gain = (count < most ? count : most) * PROTECTION;
		if (most < count && p->s.armor > p->s.maxhealth)
			out->armorDecay = fmin (count - most, p->s.armor - p->s.maxhealth);
		break;
	case Q3I_HEALTH:
		out->kind = BOTITEM_HEALTH;
		out->past = item->quantity == 5 || item->quantity == 100;
		most = (out->past ? p->s.maxhealth * 2 : p->s.maxhealth) - p->s.health;
		out->healthRoom = most;
		out->gain = count < most ? count : most;
		break;
	case Q3I_POWERUP:
		out->kind = BOTITEM_POWERUP;
		out->gain = 1;
		break;
	case Q3I_HOLDABLE:
		out->kind = BOTITEM_HELD;
		out->gain = !p->s.holdable;
		break;
	default:
		return false;
	}
	if (out->gain < 0)
		out->gain = 0;
	return true;
}

void SV_Q3EdictKey (edict_t *ent, const char *name, qboolean own)
{
	int		num = NUM_FOR_EDICT (ent);

	if (!Gameplay_Runs (GAMEPLAY_QUAKE3))
		return;
	if (!own)
	{
		pairof[num] = Gameplay_Pair3 (!strcmp (name, "item_health") ? "item_health_medium" : name, 0);
		name = pairof[num] ? pairof[num]->quake3 : "";
	}
	itemof[num] = Quake3_ItemNamed (name);
}

static qboolean Dress (edict_t *ent)
{
	static char	names[64*3][MAX_QPATH];
	int			which = itemof[NUM_FOR_EDICT (ent)], kind;
	char		*name;

	kind = ent->v.mins[0] >= 0 ? 0 : ent->v.mins[2] < 0 ? 2 : 1;	// Quake's boxes are by their corner, its artifacts by their middle
	name = names[which*3 + kind];
	snprintf (name, MAX_QPATH, Q3_ITEMS "%i:%s", kind, Quake3_Item (which)->classname);
	if (!Mod_ForName (name, false))
		return false;
	SVP_Precache (sv.model_precache, MAX_MODELS, name);
	SVP_SetModel (ent, name);
	ent->v.skin = 0;
	return true;
}

// One Quake has nothing like.  False if it's not to be there.
qboolean SV_Q3SpawnPickup (edict_t *ent)
{
	static vec3_t	mins = {-16, -16, 0}, maxs = {16, 16, 32};
	eval_t	*mdl = GetEdictFieldValue (ent, "mdl");

	if (sv_gameplay != GAMEPLAY_QUAKE3 || !itemof[NUM_FOR_EDICT (ent)] || !mdl)
		return false;
	VectorCopy (mins, ent->v.mins);
	VectorCopy (maxs, ent->v.maxs);
	VectorSubtract (maxs, mins, ent->v.size);
	if (!Dress (ent))
		return false;
	ent->v.solid = SOLID_TRIGGER;
	ent->v.movetype = MOVETYPE_NONE;
	ent->v.flags = FL_ITEM;
	ent->v.touch = f_null;
	mdl->string = ent->v.model;
	SV_LinkEdict (ent, false);
	return true;
}

// Right after its spawn function, before it falls to the floor and keeps its model to come back with
void SV_Q3DressPickup (edict_t *ent)
{
	int		num = NUM_FOR_EDICT (ent);

	if (!Gameplay_Runs (GAMEPLAY_QUAKE3) || ent->free)
		return;
	if (!itemof[num] && (pairof[num] = Gameplay_Pair3 (PR_GetString (ent->v.classname), (int)ent->v.spawnflags)) != NULL)
		itemof[num] = Quake3_ItemNamed (pairof[num]->quake3);
	if (itemof[num] && sv_gameplay == GAMEPLAY_QUAKE3)
		Dress (ent);			// or it keeps the look it has
}

void SV_Q3EdictCleared (edict_t *ent)
{
	int		i = NUM_FOR_EDICT (ent);

	missiles[i].weapon = 0;
	itemof[i] = 0;
	pairof[i] = NULL;
	queued[i].model = 0;
}

/*
==============================================================================

THE PLAYER

==============================================================================
*/

qboolean SV_Q3Plays (edict_t *ent)
{
	int			num;
	client_t	*cl;

	if (Gameplay_Of (ent) != GAMEPLAY_QUAKE3)
		return false;
	num = NUM_FOR_EDICT (ent);
	if (num < 1 || num > svs.maxclients)
		return false;
	cl = &svs.clients[num - 1];
	return cl->active && cl->spawned && cl->spectate == SPECTATE_OFF;
}

// Not in a team game: QuakeC's teams are told apart by the color of Quake's.  Legs' animation, and the arms' above it.
qboolean SV_Q3Shown (edict_t *ent, int *model, int *frame)
{
	int		num, m, f;

	if (!Gameplay_Runs (GAMEPLAY_QUAKE3) || teamplay.value || !quakebody || (int)ent->v.modelindex != quakebody
		|| sv.protocol == PROTOCOL_VERSION)
		return false;
	num = NUM_FOR_EDICT (ent);
	if (num <= svs.maxclients)
	{
		if (!SV_Q3Plays (ent))
			return false;
		m = bodymodels[players[num - 1].s.weapon];
		f = (players[num - 1].s.legsanim & 255) | (players[num - 1].s.torsoanim & 255) << 8;
	}
	else
	{
		m = queued[num].model;
		f = queued[num].frame;
	}
	if (!m)
		return false;
	*model = m;
	*frame = f;
	return true;
}

void SV_Q3BodyQueued (edict_t *ent, edict_t *body)
{
	int		num = NUM_FOR_EDICT (body), dead;

	queued[num].model = 0;
	if (NUM_FOR_EDICT (ent) <= svs.maxclients && SV_Q3Shown (ent, &queued[num].model, &queued[num].frame))
	{	// all the way down
		dead = (PlayerOf (ent)->death % 3) * 2 + Q3A_DEAD1;
		queued[num].frame = dead | dead << 8;
	}
}

static void ApplySave (edict_t *ent, player_t *p);
static cformat_t WorldKind (void);

static void BeginLife (edict_t *ent, player_t *p)
{
	int			sent[NUM_Q3STATS], w, rewards = p->rewards, pickups = p->pickups, lands = p->lands, hits = p->hits;
	qboolean	kept = p->kept;
	carried_t	carry = p->carry;

	SetLoop (ent, NULL);
	memcpy (sent, p->sent, sizeof(sent));
	memset (p, 0, sizeof(*p));
	memcpy (p->sent, sent, sizeof(sent));
	p->rewards = rewards;			// a change is what's seen of these
	p->pickups = pickups;
	p->lands = lands;
	p->hits = hits;
	p->kept = kept;
	p->carry = carry;
	p->alive = true;
	p->s.ammo[Q3W_GAUNTLET] = -1;
	if (WorldKind () == COLLIDE_QUAKE && svs.serverflags && !strcmp (sv.name, "start"))
		kept = false;		// QuakeC takes it all away for the next episode
	if (kept && !deathmatch.value)
	{
		p->s.weapons = carry.weapons;
		p->s.weapon = carry.weapon;
		p->s.holdable = carry.holdable;
		memcpy (p->s.ammo, carry.ammo, sizeof(p->s.ammo));
		if (p->s.ammo[Q3W_MACHINEGUN] < 100)
			p->s.ammo[Q3W_MACHINEGUN] = 100;	// as QuakeC sees to it that no level's begun without shells
	}
	else
	{
		p->s.weapons = 1<<Q3W_GAUNTLET | 1<<Q3W_MACHINEGUN;
		p->s.weapon = Q3W_MACHINEGUN;
		p->s.ammo[Q3W_MACHINEGUN] = teamplay.value ? 50 : 100;
		if (ent->v.health == ent->v.max_health)
			ent->v.health += 25;		// which goes in as many seconds
		if (ent->v.armorvalue <= 0)
			ent->v.armortype = 0;
		// one that's been made to begin with a rocket launcher, or all of them, does here too
		for (w=Q3W_SHOTGUN ; deathmatch.value == 4 && w<Q3W_BFG ; w++)
		{
			p->s.weapons |= 1<<w;
			p->s.ammo[w] = MOST_AMMO;
		}
	}
	p->want = p->s.weapon;
	p->s.time = Now ();
	p->s.flags = Q3PMF_RESPAWNED;		// what they pressed to come back isn't a shot
	p->s.viewheight = 26;
	p->s.weaponstate = Q3S_RAISING;
	p->s.weapontime = 250;
	p->s.torsoanim = Q3A_TORSO_RAISE;
	p->s.legsanim = Q3A_LEGS_IDLE;
	p->s.ground = Q3_NOBODY;
	p->view = 26;
	p->airtime = Now () + 12000;
	p->drown = 2;
	VectorCopy (ent->v.origin, p->s.origin);
}

static cformat_t WorldKind (void)
{
	game_t	game;

	MapSource_Split (sv.name, &game);
	return game == GAME_QUAKE3 ? COLLIDE_QUAKE3 : game == GAME_QUAKE2 ? COLLIDE_QUAKE2 : COLLIDE_QUAKE;
}

/*
Quake's levels are hollowed for a box a unit wider each way than Quake III's
player, and have no other
*/
static void MoveTrace (void *context, const float start[3], const float mins[3], const float maxs[3], const float end[3], q3ptrace_t *out)
{
	edict_t		*ent = context;
	cformat_t	kind = WorldKind ();
	vec3_t		s, e, lo, hi;
	trace_t		t;
	cquery_t	query;
	ctrace_t	c;
	int			i;

	VectorCopy (start, s);
	VectorCopy (end, e);
	VectorCopy (mins, lo);
	VectorCopy (maxs, hi);
	for (i=0 ; i<2 && kind == COLLIDE_QUAKE ; i++)
	{
		lo[i] = -16;
		hi[i] = 16;
	}
	t = SV_Move (s, lo, hi, e, MOVE_NORMAL, ent);
	out->allsolid = t.allsolid;
	out->startsolid = t.startsolid;
	out->fraction = t.fraction;
	VectorCopy (t.endpos, out->endpos);
	VectorCopy (t.plane.normal, out->normal);
	out->contents = out->surfaceflags = 0;
	out->ent = Q3_NOBODY;
	if (t.fraction == 1 && !t.startsolid)
		return;
	out->contents = Q3C_SOLID;
	out->ent = t.ent && t.ent != sv.edicts ? NUM_FOR_EDICT (t.ent) : Q3_WORLD;
	if (out->ent >= Q3_WORLD && t.ent != sv.edicts)
		out->ent = Q3_WORLD - 1;			// id's numbers stop there
	if (out->ent == Q3_WORLD && kind != COLLIDE_QUAKE && SV_Collision ())
	{
		VectorCopy (s, query.start);
		VectorCopy (e, query.end);
		VectorCopy (lo, query.mins);
		VectorCopy (hi, query.maxs);
		query.mask = Collide_Mask (kind, CLIP_PLAYER);
		if (Collide_TraceWorld (SV_Collision (), &query, &c))
		{
			out->surfaceflags = kind == COLLIDE_QUAKE3 ? c.surfaceflags & ~Q3SF_LADDER : c.surfaceflags & Q3SF_SLICK;
			if (kind == COLLIDE_QUAKE2 && c.contents & Q3C_LADDER)
				out->surfaceflags |= Q3SF_LADDER;
		}
	}
}

static int MoveContents (void *context, const float point[3])
{
	int		contents = 0;
	vec3_t	at;

	(void)context;
	if (WorldKind () != COLLIDE_QUAKE && SV_Collision ())
	{	// Quake II's and Quake III's bits for these are the same
		Collide_WorldContents (SV_Collision (), point, &contents);
		return contents & (Q3C_SOLID|Q3C_LAVA|Q3C_SLIME|Q3C_WATER);
	}
	VectorCopy (point, at);
	switch (SV_PointContents (at))
	{
	case CONTENTS_SOLID:	return Q3C_SOLID;
	case CONTENTS_WATER:	return Q3C_WATER;
	case CONTENTS_SLIME:	return Q3C_SLIME;
	case CONTENTS_LAVA:		return Q3C_LAVA;
	default:				return 0;
	}
}

static void Hurt (edict_t *ent, int damage, int flags, mod_t mod)
{
	eval_t	*type = GetEdictFieldValue (ent, "deathtype");

	if (type)
		type->string = mod == MOD_FALLING ? SVP_Name ("falling") : 0;
	Damage (ent, sv.edicts, sv.edicts, NULL, NULL, damage, flags, mod);
	if (type && ent->v.health > 0)
		type->string = 0;
}

static void Landed (player_t *p, int how)
{
	p->land = how;
	p->lands = (p->lands + 1) & 255;
}

// Somewhere else, with a flash at each end
static void Teleport (edict_t *ent, player_t *p)
{
	edict_t	*spot;
	vec3_t	forward, right, up;

	if (!f_spot)
		return;
	SVP_CallProgs (f_spot, ent, sv.edicts);
	spot = PROG_TO_EDICT (G_INT (OFS_RETURN));
	if (spot == sv.edicts || spot->free)
		return;
	SVP_BeginTempEntity (TE_TELEPORT, ent->v.origin);
	SVP_Sound (ent, 0, "q3:world/teleout.wav", 1);
	VectorCopy (spot->v.origin, ent->v.origin);
	ent->v.origin[2] += 1;
	VectorCopy (spot->v.angles, ent->v.angles);
	VectorCopy (spot->v.angles, ent->v.v_angle);
	ent->v.fixangle = 1;
	AngleVectors (ent->v.angles, forward, right, up);
	VectorScale (forward, 400, ent->v.velocity);
	VectorCopy (ent->v.origin, p->s.origin);
	VectorCopy (ent->v.velocity, p->s.velocity);
	p->s.flagtime = 160;
	p->s.flags |= Q3PMF_TIME_KNOCKBACK;
	if (f_telefrag)
	{
		VectorCopy (ent->v.origin, G_VECTOR (OFS_PARM0));
		G_INT (OFS_PARM1) = EDICT_TO_PROG (ent);
		SVP_CallProgs (f_telefrag, ent, sv.edicts);
	}
	SV_LinkEdict (ent, false);
	SVP_BeginTempEntity (TE_TELEPORT, ent->v.origin);
	SVP_Sound (ent, 0, "q3:world/telein.wav", 1);
}

static void Event (edict_t *ent, player_t *p, int event)
{
	static char	*const boots[4] = {"q3:player/footsteps/boot1.wav", "q3:player/footsteps/boot2.wav", "q3:player/footsteps/boot3.wav", "q3:player/footsteps/boot4.wav"};
	static char	*const clanks[4] = {"q3:player/footsteps/clank1.wav", "q3:player/footsteps/clank2.wav", "q3:player/footsteps/clank3.wav", "q3:player/footsteps/clank4.wav"};
	static char	*const splashes[4] = {"q3:player/footsteps/splash1.wav", "q3:player/footsteps/splash2.wav", "q3:player/footsteps/splash3.wav", "q3:player/footsteps/splash4.wav"};

	switch (event)
	{
	case Q3E_FOOTSTEP:
		SVP_Sound (ent, 5, boots[rand () & 3], 1);
		break;
	case Q3E_FOOTSTEP_METAL:
		SVP_Sound (ent, 5, clanks[rand () & 3], 1);
		break;
	case Q3E_FOOTSPLASH:
	case Q3E_FOOTWADE:
	case Q3E_SWIM:
		SVP_Sound (ent, 5, splashes[rand () & 3], 1);
		break;
	case Q3E_FALL_SHORT:
		SVP_Sound (ent, 0, "q3:player/land1.wav", 1);
		Landed (p, 8);
		break;
	case Q3E_FALL_MEDIUM:
	case Q3E_FALL_FAR:
		SVP_Sound (ent, 2, event == Q3E_FALL_FAR ? "q3:player/sarge/fall1.wav" : "q3:player/sarge/pain100_1.wav", 1);
		Landed (p, event == Q3E_FALL_FAR ? 24 : 16);
		p->hurttime = Now () + 200;
		Hurt (ent, event == Q3E_FALL_FAR ? 10 : 5, 0, MOD_FALLING);
		break;
	case Q3E_JUMP:
		SVP_Sound (ent, 2, "q3:player/sarge/jump1.wav", 1);
		break;
	case Q3E_WATER_TOUCH:
		SVP_Sound (ent, 0, "q3:player/watr_in.wav", 1);
		break;
	case Q3E_WATER_LEAVE:
		SVP_Sound (ent, 0, "q3:player/watr_out.wav", 1);
		break;
	case Q3E_WATER_UNDER:
		SVP_Sound (ent, 0, "q3:player/watr_un.wav", 1);
		break;
	case Q3E_WATER_CLEAR:
		SVP_Sound (ent, 2, "q3:player/sarge/gasp.wav", 1);
		break;
	case Q3E_NOAMMO:
		OutOfAmmo (ent, p);
		break;
	case Q3E_CHANGE_WEAPON:
		SVP_Sound (ent, 0, "q3:weapons/change.wav", 1);
		break;
	case Q3E_FIRE_WEAPON:
		Fire (ent, p);
		break;
	case Q3E_USE_ITEM:
		SVP_Sound (ent, 4, "q3:items/use_nothing.wav", 1);
		break;
	case Q3E_USE_ITEM + Q3H_TELEPORTER:
		Teleport (ent, p);
		break;
	case Q3E_USE_ITEM + Q3H_MEDKIT:
		SVP_Sound (ent, 4, "q3:items/use_medkit.wav", 1);
		ent->v.health = p->s.maxhealth + 25;
		break;
	}
}

// id's P_WorldEffects
static void WorldEffects (edict_t *ent, player_t *p)
{
	int			level = ent->v.waterlevel, now = Now ();
	qboolean	suit = Has (p, Q3P_BATTLESUIT);

	if (level == 3)
	{
		if (suit)
			p->airtime = now + 10000;
		if (p->airtime < now)
		{
			p->airtime += 1000;
			p->drown = p->drown + 2 > 15 ? 15 : p->drown + 2;
			SVP_Sound (ent, 2, ent->v.health <= p->drown ? "q3:player/sarge/drown.wav"
				: rand () & 1 ? "q3:player/gurp1.wav" : "q3:player/gurp2.wav", 1);
			p->hurttime = now + 200;
			Hurt (ent, p->drown, DAMAGE_NO_ARMOR, MOD_WATER);
		}
	}
	else
	{
		p->airtime = now + 12000;
		p->drown = 2;
	}
	if (!level || ent->v.health <= 0 || p->hurttime > now || (ent->v.watertype != CONTENTS_LAVA && ent->v.watertype != CONTENTS_SLIME))
		return;
	p->hurttime = now + 700;		// as long as it hurts, in id's
	if (suit)
		SVP_Sound (ent, 3, "q3:items/protect3.wav", 1);
	else if (ent->v.watertype == CONTENTS_LAVA)
		Hurt (ent, 30 * level, 0, MOD_LAVA);
	else
		Hurt (ent, 10 * level, 0, MOD_SLIME);
}

// What each second does
static void Second (edict_t *ent, player_t *p)
{
	int		most = p->s.maxhealth;

	if (Has (p, Q3P_REGEN))
	{
		if (ent->v.health < most)
			ent->v.health = ent->v.health + 15 > (int)(most * 1.1) ? (int)(most * 1.1) : ent->v.health + 15;
		else if (ent->v.health < most * 2)
			ent->v.health = ent->v.health + 5 > most * 2 ? most * 2 : ent->v.health + 5;
		else
			return;
		SVP_Sound (ent, 3, "q3:items/regen.wav", 1);
	}
	else if (ent->v.health > most)
		ent->v.health--;
	if (ent->v.armorvalue > most)
		ent->v.armorvalue--;
}

static int Way (float speed)
{
	speed *= 127.0f / 200;			// Quake's walk, which is where its keys start
	return speed > 127 ? 127 : speed < -127 ? -127 : (int)speed;
}

static void Move (edict_t *ent, player_t *p, client_t *cl, qboolean attack, qboolean jump, qboolean use)
{
	const q3player_t	*rules = Quake3_Rules ();
	q3move_t	move;
	int			i, j, before = p->s.eventsequence;
	edict_t		*touched;
	float		height;

	memset (&move, 0, sizeof(move));
	ToState (ent, p);
	VectorCopy (ent->v.origin, p->s.origin);
	VectorCopy (ent->v.velocity, p->s.velocity);
	if (p->s.time > Now () || p->s.time < Now () - 1000)
		p->s.time = Now ();
	p->s.gravity = sv_gravity.value * (GetEdictFieldValue (ent, "gravity") && SVP_FieldTime (ent, "gravity") ? SVP_FieldTime (ent, "gravity") : 1);
	p->s.speed = Has (p, Q3P_HASTE) ? 416 : 320;
	for (i=1 ; i<16 ; i++)
		if (p->s.powerups[i] && p->s.powerups[i] < Now ())
			p->s.powerups[i] = 0;
	move.state = &p->s;
	move.time = Now ();
	VectorCopy (ent->v.v_angle, move.angles);
	move.forward = Way (cl->cmd.forwardmove);
	move.right = Way (cl->cmd.sidemove);
	move.up = jump ? 127 : Way (cl->cmd.upmove);
	if (abs (move.forward) < 64 && abs (move.right) < 64 && (move.forward || move.right))
		move.buttons |= Q3B_WALKING;
	if (attack)
		move.buttons |= Q3B_ATTACK;
	if (use)
		move.buttons |= Q3B_USE;
	move.weapon = p->want;
	move.context = ent;
	move.trace = MoveTrace;
	move.contents = MoveContents;
	if (p->s.weapon == Q3W_GAUNTLET && attack && !(p->s.flags & Q3PMF_RESPAWNED) && p->s.weapontime <= 0)
	{
		move.gauntlethit = FireGauntlet (ent, p);
		if (ent->free || ent->v.health <= 0 || p->fresh)
			return;
	}
	rules->Move (&move);

	VectorCopy (p->s.origin, ent->v.origin);
	VectorCopy (p->s.velocity, ent->v.velocity);
	VectorCopy (move.mins, ent->v.mins);
	VectorCopy (move.maxs, ent->v.maxs);
	for (i=0 ; i<2 && WorldKind () == COLLIDE_QUAKE ; i++)
	{	// as MoveTrace has them: one of another size is put beside the box its levels are hollowed for
		ent->v.mins[i] = -16;
		ent->v.maxs[i] = 16;
	}
	VectorSubtract (ent->v.maxs, ent->v.mins, ent->v.size);
	ent->v.waterlevel = move.waterlevel;
	ent->v.watertype = !move.waterlevel ? CONTENTS_EMPTY : move.watertype & Q3C_LAVA ? CONTENTS_LAVA
		: move.watertype & Q3C_SLIME ? CONTENTS_SLIME : CONTENTS_WATER;
	ent->v.flags = (int)ent->v.flags & ~(FL_ONGROUND|FL_WATERJUMP);
	if (p->s.ground != Q3_NOBODY)
	{
		ent->v.flags = (int)ent->v.flags | FL_ONGROUND;
		touched = p->s.ground < sv.num_edicts && p->s.ground < Q3_WORLD ? EDICT_NUM (p->s.ground) : sv.edicts;
		ent->v.groundentity = EDICT_TO_PROG (touched);
	}
	p->firing = attack && !(p->s.flags & Q3PMF_RESPAWNED) && p->s.weaponstate != Q3S_DROPPING && p->s.ammo[p->s.weapon];
	height = 140 * host_frametime;		// id's client has a tenth of a second between them
	if (p->view < p->s.viewheight)
		p->view = p->view + height < p->s.viewheight ? p->view + height : p->s.viewheight;
	else
		p->view = p->view - height > p->s.viewheight ? p->view - height : p->s.viewheight;

	SV_LinkEdict (ent, true);
	for (i=0 ; i<move.numtouched && i<32 ; i++)
	{
		for (j=0 ; j<i && move.touched[j] != move.touched[i] ; j++)
			;
		if (j < i || move.touched[i] <= 0 || move.touched[i] >= sv.num_edicts || move.touched[i] >= Q3_WORLD)
			continue;
		touched = EDICT_NUM (move.touched[i]);
		if (!touched->free && touched != ent)
			SV_Impact (touched, ent);
	}
	if (before < p->s.eventsequence - 2)
		before = p->s.eventsequence - 2;
	for (i=before ; i<p->s.eventsequence && ent->v.health > 0 && !p->fresh ; i++)
		Event (ent, p, p->s.events[i & 1]);
}

// What they have, as Quake would have it
static void Mirror (edict_t *ent, player_t *p)
{
	static const int	guns = IT_SHOTGUN|IT_SUPER_SHOTGUN|IT_NAILGUN|IT_SUPER_NAILGUN|IT_GRENADE_LAUNCHER|IT_ROCKET_LAUNCHER|IT_LIGHTNING|IT_AXE;
	static const struct {q3powerup_t which; char *until, *warned; int item;} shared[] = {
		{Q3P_QUAD, "super_damage_finished", "super_time", IT_QUAD},
		{Q3P_BATTLESUIT, "radsuit_finished", "rad_time", IT_SUIT},
		{Q3P_INVIS, "invisible_finished", "invisible_time", IT_INVISIBILITY},
	};
	int			i, w, items = (int)ent->v.items & ~(guns|IT_SHELLS|IT_NAILS|IT_ROCKETS|IT_CELLS|IT_ARMOR1|IT_ARMOR2|IT_ARMOR3);
	eval_t		*until, *warned;

	for (w=1 ; w<NUM_Q3WEAPONS ; w++)
		if (HAS (p, w))
			items |= weapons[w].quake;
	if (ent->v.armorvalue > 0)
	{
		items |= IT_ARMOR2;
		ent->v.armortype = PROTECTION;
	}
	for (i=0 ; i<3 ; i++)
	{	// QuakeC shows these to the others, and says when they're going
		until = GetEdictFieldValue (ent, shared[i].until);
		if (!until || !Has (p, shared[i].which) || until->_float > sv.time)
			continue;
		until->_float = p->s.powerups[shared[i].which] * 0.001f;
		warned = GetEdictFieldValue (ent, shared[i].warned);
		if (warned)
			warned->_float = 1;
		items |= shared[i].item;
	}
	until = GetEdictFieldValue (ent, "invisible_sound");
	if (until)
		until->_float = sv.time + 10;		// Quake's ring is heard, and id's isn't
	ent->v.items = items;
	ent->v.ammo_shells = p->s.ammo[Q3W_SHOTGUN];
	ent->v.ammo_nails = p->s.ammo[Q3W_MACHINEGUN];
	ent->v.ammo_rockets = p->s.ammo[Q3W_ROCKETLAUNCHER];
	ent->v.ammo_cells = p->s.ammo[Q3W_LIGHTNING];
	ent->v.currentammo = p->s.ammo[p->s.weapon] < 0 ? 0 : p->s.ammo[p->s.weapon];
	ent->v.weapon = weapons[p->s.weapon].quake;
	ent->v.weaponmodel = SVP_Name (bodies[p->s.weapon]);		// the client knows how it's held
	ent->v.weaponframe = 0;
	ent->v.skin = 0;
	if (!teamplay.value && sv.protocol != PROTOCOL_VERSION)		// Quake's own body has but one
		for (w=1 ; w<NUM_Q3POWERUPS ; w++)
			if (p->alive && p->s.powerups[w] > Now ())
				ent->v.skin = (int)ent->v.skin | 1<<w;	// what's drawn over them (gl_q3model.c)
	ent->v.view_ofs[0] = ent->v.view_ofs[1] = 0;
	ent->v.view_ofs[2] = p->view;
	VectorCopy (vec3_origin, ent->v.punchangle);
}

static void Dead (edict_t *ent, player_t *p)
{
	int		anim, now = Now ();

	if (p->alive)
	{
		p->alive = false;
		p->firing = false;
		p->death = rand () % 3;
		anim = p->death * 2 + Q3A_DEATH1;
		p->s.legsanim = ((p->s.legsanim & Q3A_TOGGLE) ^ Q3A_TOGGLE) | anim;
		p->s.torsoanim = ((p->s.torsoanim & Q3A_TOGGLE) ^ Q3A_TOGGLE) | anim;
		p->second = now;
	}
	SetLoop (ent, NULL);
}

qboolean SV_Q3ClientPhysics (edict_t *ent)
{
	int			num = NUM_FOR_EDICT (ent), impulse;
	client_t	*cl = &svs.clients[num - 1];
	player_t	*p = &players[num - 1];
	eval_t		*jumpflag;
	float		attack, jump, level;
	qboolean	use;

	if (loadedmap)
	{
		if (!SV_Q3Plays (ent))
			return true;			// a loaded game waits for its player
		ApplySave (ent, p);
	}
	if (!SV_Q3Plays (ent) || ent->v.movetype != MOVETYPE_WALK || ent->v.health <= 0 || ent->v.deadflag)
	{
		if (SV_Q3Plays (ent))
		{
			if (ent->v.health <= 0)
				Dead (ent, p);
			if (ent->v.impulse > 0 && ent->v.impulse <= Q2IMP_LAST)
				ent->v.impulse = 0;			// QuakeC knows other weapons by them
		}
		else if (Gameplay_Runs (GAMEPLAY_QUAKE3))
		{
			p->alive = false;
			if (!extra[num-1].s.weapon)
				SetLoop (ent, NULL);
		}
		return false;
	}
	if (!p->alive || p->fresh)
		BeginLife (ent, p);

	// QuakeC looks after the rest of them, and thinks they're standing still on dry land
	attack = ent->v.button0;
	jump = ent->v.button2;
	impulse = (int)ent->v.impulse;
	level = ent->v.waterlevel;
	ent->v.button0 = ent->v.button2 = ent->v.waterlevel = 0;
	ent->v.impulse = impulse > Q2IMP_LAST ? impulse : 0;
	pr_global_struct->time = sv.time;
	pr_global_struct->self = EDICT_TO_PROG (ent);
	PR_ExecuteProgram (pr_global_struct->PlayerPreThink);
	ent->v.waterlevel = level;
	use = impulse == Q2IMP_USEITEM;
	if (!use && impulse)
		Impulse (p, impulse);
	if (ent->v.movetype == MOVETYPE_WALK && ent->v.health > 0 && SV_RunThink (ent) && !p->fresh)
	{
		SV_CheckVelocity (ent);
		SV_CheckStuck (ent);
		Move (ent, p, cl, attack != 0, jump != 0, use);
	}
	jumpflag = GetEdictFieldValue (ent, "jump_flag");
	if (jumpflag)
		jumpflag->_float = 0;
	pr_global_struct->time = sv.time;
	pr_global_struct->self = EDICT_TO_PROG (ent);
	level = ent->v.waterlevel;
	ent->v.waterlevel = 0;
	PR_ExecuteProgram (pr_global_struct->PlayerPostThink);
	ent->v.waterlevel = level;
	ent->v.button0 = attack;
	ent->v.button2 = jump;
	if (ent->v.movetype != MOVETYPE_WALK || ent->v.health <= 0 || p->fresh)
		return true;

	WorldEffects (ent, p);
	if (ent->v.health > 0 && !p->fresh && Now () - p->second >= 1000)
	{
		p->second = Now () - p->second >= 2000 ? Now () : p->second + 1000;
		Second (ent, p);
	}
	if (ent->v.health <= 0 || p->fresh)
		return true;
	SetLoop (ent, p->firing && weapons[p->s.weapon].firing ? weapons[p->s.weapon].firing : weapons[p->s.weapon].ready);
	Mirror (ent, p);
	return true;
}

int SV_Q3WeaponAmmo (edict_t *ent, int weapon)
{
	const player_t *p = PlayerOf (ent);
	return HAS (p, weapon) ? p->s.ammo[weapon] : 0;
}

// Run Arena's weapon clock and consume only the fire events. Its movement,
// trigger touches and environmental effects belong to the original player.
int SV_Q3ExtraWeapon (edict_t *ent, int weapon, int ammo)
{
	player_t *p = &extra[NUM_FOR_EDICT (ent) - 1];
	q3move_t move;
	int i, before = p->s.eventsequence;

	if (!weapon)
	{
		SetLoop (ent, NULL);
		memset (p, 0, sizeof(*p));
		return 0;
	}
	if (!p->s.weapon)
	{
		p->s.time = Now () - 1;
		p->s.health = p->s.maxhealth = 100;
		p->s.ground = Q3_NOBODY;
		p->s.weapon = weapon;
		p->s.weapons = 1 << weapon;
	}
	p->s.ammo[weapon] = ammo;
	// Quake and Quake II carry their damage powerup on the QuakeC clock.
	if (!svs.clients[NUM_FOR_EDICT (ent)-1].specarmed)
		p->s.powerups[Q3P_QUAD] = (int)(SVP_FieldTime (ent, "super_damage_finished") * 1000);
	VectorCopy (ent->v.origin, p->s.origin);
	VectorCopy (vec3_origin, p->s.velocity);
	p->s.viewheight = ent->v.view_ofs[2];
	p->firing = ent->v.button0 != 0;
	memset (&move, 0, sizeof(move));
	move.state = &p->s;
	move.time = Now ();
	VectorCopy (ent->v.v_angle, move.angles);
	move.weapon = weapon;
	move.buttons = p->firing ? Q3B_ATTACK : 0;
	move.context = ent;
	move.trace = MoveTrace;
	move.contents = MoveContents;
	if (weapon == Q3W_GAUNTLET && p->firing && p->s.weapontime <= 0)
		move.gauntlethit = FireGauntlet (ent, p);
	Quake3_Rules ()->Move (&move);
	p->s.viewheight = ent->v.view_ofs[2];
	if (before < p->s.eventsequence - 2)
		before = p->s.eventsequence - 2;
	for (i=before ; i<p->s.eventsequence ; i++)
		if (p->s.events[i & 1] == Q3E_FIRE_WEAPON)
			Fire (ent, p);
	SetLoop (ent, p->firing && weapons[weapon].firing ? weapons[weapon].firing : weapons[weapon].ready);
	ent->v.weaponmodel = SVP_Name (bodies[weapon]);
	ent->v.weaponframe = 0;
	return p->s.ammo[weapon];
}

void SV_Q3SendStats (client_t *client, qboolean all)
{
	edict_t		*ent = client->edict;
	player_t	*p;
	int			i, now[NUM_Q3STATS], left;

	if (!Gameplay_Weapons (GAMEPLAY_QUAKE3))
		return;
	p = PlayerOf (ent);
	memset (now, 0, sizeof(now));
#define	STAT(which)	now[(which) - STAT_Q3FIRST]
	if (extra[client - svs.clients].s.weapon)
	{
		STAT (STAT_Q3TORSO) = extra[client - svs.clients].s.torsoanim;
		STAT (STAT_Q3FIRING) = extra[client - svs.clients].firing;
	}
	else if (SV_Q3Plays (ent) || (all && Gameplay_Of (ent) == GAMEPLAY_QUAKE3))
	{
		STAT (STAT_Q3MODE) = 1;
		STAT (STAT_Q3WEAPON) = p->s.weapon;
		STAT (STAT_Q3WEAPONS) = p->s.weapons;
		for (i=1 ; i<NUM_Q3WEAPONS ; i++)
			STAT (STAT_Q3AMMO + i) = p->s.ammo[i];
		STAT (STAT_Q3TORSO) = p->s.torsoanim;
		STAT (STAT_Q3HOLDABLE) = p->s.holdable;
		STAT (STAT_Q3PICKUP) = p->pickup | p->pickups << 8;
		for (i=1 ; i<NUM_Q3POWERUPS ; i++)
		{
			left = p->s.powerups[i] - Now ();
			STAT (STAT_Q3POWERUP + i - 1) = left > 0 && p->alive ? (left + 999) / 1000 : 0;
		}
		STAT (STAT_Q3HITS) = p->hits;
		STAT (STAT_Q3FIRING) = p->firing;
		STAT (STAT_Q3LAND) = p->land | p->lands << 8;
		STAT (STAT_Q3REWARD) = p->reward | p->rewards << 8;
		STAT (STAT_Q3HURTBY) = p->hurtby;
	}
#undef STAT
	for (i=0 ; i<NUM_Q3STATS ; i++)
		if (all || now[i] != p->sent[i])
		{
			MSG_WriteByte (&client->message, svc_updatestat);
			MSG_WriteByte (&client->message, STAT_Q3FIRST + i);
			MSG_WriteLong (&client->message, now[i]);
			p->sent[i] = now[i];
		}
}

/*
==============================================================================

COMING AND GOING

==============================================================================
*/

void SV_Q3NewMap (void)
{
	int		i;

	memset (extra, 0, sizeof(extra));
	memset (missiles, 0, sizeof(missiles));
	memset (itemof, 0, sizeof(itemof));
	memset (pairof, 0, sizeof(pairof));
	memset (&obituary, 0, sizeof(obituary));
	memset (queued, 0, sizeof(queued));
	memset (bodymodels, 0, sizeof(bodymodels));
	hurting = false;
	quakebody = 0;
	if (loadedmap)
		SV_Q3DropSave ();		// one that was never begun
	for (i=0 ; i<MAX_SCOREBOARD ; i++)
	{
		qboolean	kept = players[i].kept;
		carried_t	carry = players[i].carry;

		memset (&players[i], 0, sizeof(players[i]));
		players[i].kept = kept;
		players[i].carry = carry;
	}
	f_damage = SVP_Function ("T_Damage");
	f_regen = SVP_Function ("SUB_regen");
	f_null = SVP_Function ("SUB_Null");
	f_targets = SVP_Function ("SUB_UseTargets");
	f_backpack = SVP_Function ("BackpackTouch");
	f_spot = SVP_Function ("SelectSpawnPoint");
	f_telefrag = SVP_Function ("spawn_tdeath");
}

void SV_Q3Precache (void)
{
	static char	*const sounds[] = {
		"q3:weapons/machinegun/machgf1b.wav", "q3:weapons/machinegun/machgf2b.wav", "q3:weapons/machinegun/machgf3b.wav", "q3:weapons/machinegun/machgf4b.wav",
		"q3:weapons/grenade/hgrenb1a.wav", "q3:weapons/grenade/hgrenb2a.wav", "q3:weapons/noammo.wav", "q3:weapons/change.wav",
		"q3:items/damage3.wav", "q3:items/protect3.wav", "q3:items/regen.wav", "q3:items/use_nothing.wav", "q3:items/use_medkit.wav",
		"q3:items/wearoff.wav", "q3:misc/am_pkup.wav", "q3:world/telein.wav", "q3:world/teleout.wav",
		"q3:player/land1.wav", "q3:player/watr_in.wav", "q3:player/watr_out.wav", "q3:player/watr_un.wav", "q3:player/gurp1.wav", "q3:player/gurp2.wav",
		"q3:player/footsteps/boot1.wav", "q3:player/footsteps/boot2.wav", "q3:player/footsteps/boot3.wav", "q3:player/footsteps/boot4.wav",
		"q3:player/footsteps/clank1.wav", "q3:player/footsteps/clank2.wav", "q3:player/footsteps/clank3.wav", "q3:player/footsteps/clank4.wav",
		"q3:player/footsteps/splash1.wav", "q3:player/footsteps/splash2.wav", "q3:player/footsteps/splash3.wav", "q3:player/footsteps/splash4.wav",
		"q3:player/sarge/jump1.wav", "q3:player/sarge/fall1.wav", "q3:player/sarge/gasp.wav", "q3:player/sarge/drown.wav",
		"q3:player/sarge/pain25_1.wav", "q3:player/sarge/pain50_1.wav", "q3:player/sarge/pain75_1.wav", "q3:player/sarge/pain100_1.wav",
		"q3:player/sarge/death1.wav", "q3:player/sarge/death2.wav", "q3:player/sarge/death3.wav",
	};
	char	*name;
	int		i;

	if (!Gameplay_Weapons (GAMEPLAY_QUAKE3))
		return;
	for (i=1 ; i<NUM_Q3WEAPONS ; i++)
	{
		SVP_Precache (sv.model_precache, MAX_MODELS, bodies[i]);
		if (sv.models[SVP_LoadedIndex (sv.model_precache, MAX_MODELS, bodies[i])])
			bodymodels[i] = SVP_LoadedIndex (sv.model_precache, MAX_MODELS, bodies[i]);
		if (shots[i].model)
			SVP_Precache (sv.model_precache, MAX_MODELS, shots[i].model);
		if (shots[i].loop)
			SVP_Precache (sv.sound_precache, MAX_SOUNDS, shots[i].loop);
		if (weapons[i].fire)
			SVP_Precache (sv.sound_precache, MAX_SOUNDS, weapons[i].fire);
		if (weapons[i].ready)
			SVP_Precache (sv.sound_precache, MAX_SOUNDS, weapons[i].ready);
		if (weapons[i].firing)
			SVP_Precache (sv.sound_precache, MAX_SOUNDS, weapons[i].firing);
	}
	SVP_Precache (sv.model_precache, MAX_MODELS, "progs/player.mdl");
	quakebody = SVP_LoadedIndex (sv.model_precache, MAX_MODELS, "progs/player.mdl");
	for (i=0 ; i<(int)(sizeof(sounds)/sizeof(sounds[0])) ; i++)
		SVP_Precache (sv.sound_precache, MAX_SOUNDS, sounds[i]);
	for (i=1 ; Quake3_Item (i) ; i++)
		if (Quake3_Item (i)->kind != Q3I_OTHER && (name = PickupSound (i)) != NULL)
			SVP_Precache (sv.sound_precache, MAX_SOUNDS, name);
}

void SV_Q3Spawned (edict_t *ent)
{
	int		num = NUM_FOR_EDICT (ent);

	if (num >= 1 && num <= svs.maxclients)
		players[num - 1].fresh = true;
}

void SV_Q3Connected (int clientnum)
{
	memset (&players[clientnum], 0, sizeof(players[clientnum]));
}

void SV_Q3Leaving (void)
{
	int		i;

	for (i=0 ; i<svs.maxclients ; i++)
	{
		player_t		*p = &players[i];
		const player_t	*now = loadedmap && !i ? &loaded->p : p;	// a loaded one may not be back yet

		p->kept = svs.clients[i].active && Gameplay_Of (svs.clients[i].edict) == GAMEPLAY_QUAKE3
			&& now->alive && svs.clients[i].edict->v.health > 0;
		p->carry.weapons = now->s.weapons;
		p->carry.weapon = now->s.weapon;
		p->carry.holdable = now->s.holdable;
		memcpy (p->carry.ammo, now->s.ammo, sizeof(p->carry.ammo));
	}
}

// QuakeC's own noises for them.  None is NULL: it's been made already, or isn't one of Quake III's.
char *SV_Q3Sound (edict_t *ent, char *sample)
{
	static char	*const pains[4] = {"q3:player/sarge/pain25_1.wav", "q3:player/sarge/pain50_1.wav", "q3:player/sarge/pain75_1.wav", "q3:player/sarge/pain100_1.wav"};
	static char	*const deaths[3] = {"q3:player/sarge/death1.wav", "q3:player/sarge/death2.wav", "q3:player/sarge/death3.wav"};
	static const char	*const ends[] = {"items/damage2.wav", "items/suit2.wav", "items/inv2.wav"};
	char	*to = NULL;
	int		i;

	if (!SV_Q3Plays (ent))
		return sample;
	for (i=0 ; i<3 ; i++)
		if (!strcmp (sample, ends[i]))
			to = "q3:items/wearoff.wav";
	if (!strncmp (sample, "player/pain", 11) || !strncmp (sample, "player/axhit", 12))
		to = pains[ent->v.health < 25 ? 0 : ent->v.health < 50 ? 1 : ent->v.health < 75 ? 2 : 3];
	else if (!strncmp (sample, "player/death", 12) || !strncmp (sample, "player/h2odeath", 15))
		to = deaths[rand () % 3];
	return to && SVP_LoadedIndex (sv.sound_precache, MAX_SOUNDS, to) ? to : sample;
}

// The bots know what Quake's sounds mean
const char *SV_Q3HeardAs (const char *sample)
{
	static const char	*const same[][2] =
	{
		{"q3:misc/w_pkup.wav", "weapons/pkup.wav"}, {"q3:misc/am_pkup.wav", "weapons/lock4.wav"},
		{"q3:misc/ar1_pkup.wav", "items/armor1.wav"}, {"q3:misc/ar2_pkup.wav", "items/armor1.wav"},
		{"q3:items/s_health.wav", "items/health1.wav"}, {"q3:items/n_health.wav", "items/health1.wav"},
		{"q3:items/l_health.wav", "items/health1.wav"}, {"q3:items/m_health.wav", "items/r_item2.wav"},
	};
	int		i;

	if (!IS_QUAKE3 (sample))
		return sample;
	for (i=0 ; i<(int)(sizeof(same)/sizeof(same[0])) ; i++)
		if (!strcmp (sample, same[i][0]))
			return same[i][1];
	return sample + 3;
}

qboolean SV_Q3Give (edict_t *ent, const char *what, int count)
{
	player_t	*p;
	int			i, w = 0;

	if (!SV_Q3Plays (ent) || !PlayerOf (ent)->alive)
		return false;
	p = PlayerOf (ent);
	count = count < 0 ? 0 : count > 999 ? 999 : count;
	if (what[0] >= '1' && what[0] <= '9')
	{
		w = what[0] - '0';
		p->s.weapons |= 1<<w;
		if (w != Q3W_GAUNTLET && !p->s.ammo[w])
			p->s.ammo[w] = 10;
		return true;
	}
	switch (what[0])
	{
	case 's': w = Q3W_SHOTGUN; break;
	case 'b':
	case 'n': w = Q3W_MACHINEGUN; break;
	case 'r': w = Q3W_ROCKETLAUNCHER; break;
	case 'g': w = Q3W_GRENADELAUNCHER; break;
	case 'c': w = Q3W_PLASMAGUN; break;
	case 'l': w = Q3W_RAILGUN; break;
	case 'p':
		for (i=1 ; i<NUM_Q3POWERUPS ; i++)
			if (!count || count == i)	// or the one of that number
				p->s.powerups[i] = Now () + 30000;
		if (!p->s.holdable)
			p->s.holdable = Quake3_ItemNamed ("holdable_medkit");
		return true;
	case 'a':
		for (i=2 ; i<NUM_Q3WEAPONS ; i++)
		{
			p->s.weapons |= 1<<i;
			p->s.ammo[i] = MOST_AMMO;
		}
		return true;
	default:
		return false;
	}
	p->s.ammo[w] = count;
	return true;
}

qboolean SV_Q3Loadout (edict_t *ent)
{
	return SV_Q3Give (ent, "all", 0);
}

void SV_Q3Describe (void)
{
	player_t	*p;
	int			i;

	if (!Gameplay_Runs (GAMEPLAY_QUAKE3) || !sv.active)
		return;
	for (i=0, p=players ; i<svs.maxclients ; i++, p++)
		if (svs.clients[i].active && svs.clients[i].bot && p->alive)
			Con_Printf ("%s: %s\n", svs.clients[i].name, weapons[p->s.weapon].name);
	p = &players[0];
	if (!p->alive)
		return;
	Con_Printf ("Weapon: %s\nCarried:", weapons[p->s.weapon].name);
	for (i=2 ; i<NUM_Q3WEAPONS ; i++)
		if (HAS (p, i) || p->s.ammo[i])
			Con_Printf (" %s%s %i,", HAS (p, i) ? "" : "no ", weapons[i].name, p->s.ammo[i]);
	Con_Printf (" %s\nActive:", Quake3_Item (p->s.holdable) ? Quake3_Item (p->s.holdable)->name : "nothing to use");
	for (i=1 ; i<NUM_Q3POWERUPS ; i++)
		if (Has (p, i))
			Con_Printf (" %s %i", powerupnames[i], (p->s.powerups[i] - Now ()) / 1000);
	Con_Printf ("\n");
}

/*
==============================================================================

SAVED GAMES

As sv_quake2.c's: QuakeC's fields are saved with its edicts, and this is what
is kept here for the player and for the edicts that are Quake III's.  Names
where a number could come to mean something else.

==============================================================================
*/

#define	SAVE_FORMAT		1

typedef enum {S_INT, S_FLOAT} savetype_t;

#define	FIELD(type, name)	{#name, type, offsetof (player_t, name)}
static const struct {const char *name; savetype_t type; size_t at;} fields[] =
{
	FIELD (S_INT, alive), FIELD (S_INT, kept), FIELD (S_INT, want), FIELD (S_FLOAT, view), FIELD (S_INT, airtime),
	FIELD (S_INT, hurttime), FIELD (S_INT, drown), FIELD (S_INT, second), FIELD (S_INT, railhits), FIELD (S_INT, lastkill),
	FIELD (S_INT, s.time), FIELD (S_INT, s.bobcycle), FIELD (S_INT, s.flags), FIELD (S_INT, s.flagtime), FIELD (S_INT, s.weapontime),
	FIELD (S_INT, s.ground), FIELD (S_INT, s.legstimer), FIELD (S_INT, s.legsanim), FIELD (S_INT, s.torsotimer),
	FIELD (S_INT, s.torsoanim), FIELD (S_INT, s.movementdir), FIELD (S_INT, s.weapon), FIELD (S_INT, s.weaponstate),
	FIELD (S_INT, s.weapons), FIELD (S_INT, s.viewheight),
};
#undef FIELD
#define	NUM_FIELDS	((int)(sizeof(fields) / sizeof(fields[0])))

void SV_Q3WriteSave (FILE *f)
{
	const player_t	*p = loadedmap ? &loaded->p : &players[0];	// one just loaded may not be back yet
	const missile_t	*m;
	int				i;

	fprintf (f, "quake3 %i\n", SAVE_FORMAT);
	for (i=0 ; i<NUM_FIELDS ; i++)
		if (fields[i].type == S_INT)
			fprintf (f, "field %s %i\n", fields[i].name, *(const int *)((const byte *)p + fields[i].at));
		else
			fprintf (f, "field %s %.9g\n", fields[i].name, *(const float *)((const byte *)p + fields[i].at));
	for (i=1 ; i<NUM_Q3WEAPONS ; i++)
		fprintf (f, "ammo %i %i\n", i, p->s.ammo[i]);
	for (i=1 ; i<NUM_Q3POWERUPS ; i++)
		if (p->s.powerups[i])
			fprintf (f, "powerup %i %i\n", i, p->s.powerups[i]);
	if (Quake3_Item (p->s.holdable))
		fprintf (f, "holdable %s\n", Quake3_Item (p->s.holdable)->classname);
	if (p->kept)
	{	// what a restart of the level begins with
		fprintf (f, "carry %i %i %s", p->carry.weapons, p->carry.weapon,
			Quake3_Item (p->carry.holdable) ? Quake3_Item (p->carry.holdable)->classname : "-");
		for (i=1 ; i<NUM_Q3WEAPONS ; i++)
			fprintf (f, " %i", p->carry.ammo[i]);
		fprintf (f, "\n");
	}
	for (i=1 ; i<MAX_MODELS && sv.model_precache[i] ; i++)
		fprintf (f, "model %i %s\n", i, sv.model_precache[i]);
	for (i=svs.maxclients+1 ; i<sv.num_edicts ; i++)
	{
		if (EDICT_NUM (i)->free)
			continue;
		m = &missiles[i];
		if (itemof[i])
			fprintf (f, "item %i %s %s\n", i, Quake3_Item (itemof[i])->classname, pairof[i] ? pairof[i]->thing : "-");
		if (m->weapon)
			fprintf (f, "missile %i %i %i %i %.9g %i %i %i %.9g %.9g %.9g %.9g %.9g %.9g\n", i, m->weapon, m->damage, m->splash, m->radius,
				m->die, m->time, m->falls, m->base[0], m->base[1], m->base[2], m->delta[0], m->delta[1], m->delta[2]);
	}
	fprintf (f, "endquake3\n");
}

void SV_Q3DropSave (void)
{
	if (loaded)
		free (loaded->models);
	free (loaded);
	loaded = NULL;
	loadedmap = false;
}

static qboolean ReadLine (const char *line, int *seen)
{
	char		word[16], name[MAX_QPATH], other[MAX_QPATH];
	missile_t	m;
	double		value;
	int			i, num;

	if (sscanf (line, "%15s", word) != 1)
		return false;
	if (!strcmp (word, "field"))
	{
		if (sscanf (line, "%*s %63s %lf", name, &value) != 2 || !(fabs (value) < 2e9))
			return false;
		for (i=0 ; i<NUM_FIELDS ; i++)
			if (!strcmp (fields[i].name, name))
			{
				if (fields[i].type == S_INT)
					*(int *)((byte *)&loaded->p + fields[i].at) = (int)value;
				else
					*(float *)((byte *)&loaded->p + fields[i].at) = value;
				(*seen)++;
				return true;
			}
		return false;
	}
	if (!strcmp (word, "holdable"))
	{
		if (sscanf (line, "%*s %63s", name) != 1)
			return false;
		loaded->p.s.holdable = Quake3_ItemNamed (name);
		return Quake3_Item (loaded->p.s.holdable) && Quake3_Item (loaded->p.s.holdable)->kind == Q3I_HOLDABLE;
	}
	if (!strcmp (word, "carry"))
	{
		int		*ammo = loaded->p.carry.ammo;

		if (sscanf (line, "%*s %i %i %63s %i %i %i %i %i %i %i %i %i", &loaded->p.carry.weapons, &loaded->p.carry.weapon, name,
			&ammo[1], &ammo[2], &ammo[3], &ammo[4], &ammo[5], &ammo[6], &ammo[7], &ammo[8], &ammo[9]) != NUM_Q3WEAPONS + 2)
			return false;
		loaded->p.carry.holdable = strcmp (name, "-") ? Quake3_ItemNamed (name) : 0;
		if (strcmp (name, "-") && (!Quake3_Item (loaded->p.carry.holdable) || Quake3_Item (loaded->p.carry.holdable)->kind != Q3I_HOLDABLE))
			return false;
		for (i=1 ; i<NUM_Q3WEAPONS ; i++)
			if (ammo[i] < -1 || ammo[i] > 999)
				return false;
		return loaded->p.carry.weapon > 0 && loaded->p.carry.weapon < NUM_Q3WEAPONS
			&& loaded->p.carry.weapons & 1<<loaded->p.carry.weapon;
	}
	if (sscanf (line, "%*s %i", &num) != 1 || num < 1)
		return false;
	if (!strcmp (word, "ammo"))
		return num < NUM_Q3WEAPONS && sscanf (line, "%*s %*i %i", &loaded->p.s.ammo[num]) == 1
			&& loaded->p.s.ammo[num] >= -1 && loaded->p.s.ammo[num] <= 999;
	if (!strcmp (word, "powerup"))
		return num < NUM_Q3POWERUPS && sscanf (line, "%*s %*i %i", &loaded->p.s.powerups[num]) == 1;
	if (!strcmp (word, "model"))
		return num < MAX_MODELS && sscanf (line, "%*s %*i %63s", loaded->models[num]) == 1;
	if (num <= 1 || num >= MAX_EDICTS)
		return false;
	if (!strcmp (word, "item"))
	{
		if (sscanf (line, "%*s %*i %63s %63s", name, other) != 2)
			return false;
		loaded->itemof[num] = Quake3_ItemNamed (name);
		if (!loaded->itemof[num] || Quake3_Item (loaded->itemof[num])->kind == Q3I_OTHER)
			return false;
		// of the pairs for a thing, the one that's this, by how many are in it: its spawnflags come with its edict
		loaded->pairof[num] = strcmp (other, "-") ? Gameplay_Pair3 (other, 0) : NULL;
		return true;
	}
	if (!strcmp (word, "missile"))
	{
		memset (&m, 0, sizeof(m));
		if (sscanf (line, "%*s %*i %i %i %i %f %i %i %i %f %f %f %f %f %f", &m.weapon, &m.damage, &m.splash, &m.radius, &m.die, &m.time,
			(int *)&m.falls, &m.base[0], &m.base[1], &m.base[2], &m.delta[0], &m.delta[1], &m.delta[2]) != 13)
			return false;
		if (m.weapon <= 0 || m.weapon >= NUM_Q3WEAPONS || !shots[m.weapon].model || !(m.radius >= 0 && m.radius < 1e4)
			|| abs (m.damage) > 10000 || abs (m.splash) > 10000)
			return false;
		for (i=0 ; i<3 ; i++)
			if (!(fabsf (m.base[i]) < 1e6f) || !(fabsf (m.delta[i]) < 1e6f))
				return false;
		loaded->missiles[num] = m;
		return true;
	}
	return false;
}

static qboolean Whole (const player_t *p)
{
	const q3pstate_t	*s = &p->s;

	return s->weapon > 0 && s->weapon < NUM_Q3WEAPONS && p->want > 0 && p->want < NUM_Q3WEAPONS
		&& s->weaponstate >= Q3S_READY && s->weaponstate <= Q3S_FIRING && s->ground >= 0 && s->ground <= Q3_NOBODY
		&& (s->legsanim & ~Q3A_TOGGLE) >= 0 && (s->legsanim & ~Q3A_TOGGLE) < NUM_Q3ANIMS
		&& (s->torsoanim & ~Q3A_TOGGLE) >= 0 && (s->torsoanim & ~Q3A_TOGGLE) < Q3A_FILE
		&& s->weapontime >= -1000 && s->weapontime <= 10000 && s->viewheight >= -24 && s->viewheight <= 32 && fabsf (p->view) < 100;
}

qboolean SV_Q3ReadSave (FILE *f, char *why, int size)
{
	char		line[512];
	int			format = 0, seen = 0;
	size_t		length;

	SV_Q3DropSave ();
	snprintf (why, size, "the part on Quake III's gameplay is damaged");
	if (!fgets (line, sizeof(line), f) || sscanf (line, "quake3 %i", &format) != 1)
		return false;
	if (format != SAVE_FORMAT)
	{
		snprintf (why, size, "Quake III's gameplay is saved as version %i, not %i", format, SAVE_FORMAT);
		return false;
	}
	if (!Quake3_Rules ())
	{
		snprintf (why, size, "it was played by Quake III's rules, which aren't here");
		return false;
	}
	loaded = calloc (1, sizeof(*loaded));
	if (loaded)
		loaded->models = calloc (MAX_MODELS, sizeof(*loaded->models));
	if (!loaded || !loaded->models)
	{
		SV_Q3DropSave ();
		snprintf (why, size, "there isn't enough memory");
		return false;
	}
	while (fgets (line, sizeof(line), f))
	{
		length = strlen (line);
		if (!length || line[length-1] != '\n')
			break;
		if (!strncmp (line, "endquake3", 9))
		{
			if (seen != NUM_FIELDS || (loaded->p.alive && !Whole (&loaded->p)))
				break;
			if (!loaded->p.carry.weapon)
				loaded->p.kept = false;
			return true;		// one saved before they'd begun begins anew
		}
		if (!ReadLine (line, &seen))
		{
			line[strcspn (line, "\r\n")] = 0;
			snprintf (why, size, "it has \"%.80s\", which this version can't read", line);
			break;
		}
	}
	SV_Q3DropSave ();
	return false;
}

// The number a model has now
static int Renumbered (int was)
{
	if (was < 1 || was >= MAX_MODELS || !loaded->models[was][0])
		return 0;
	return SVP_LoadedIndex (sv.model_precache, MAX_MODELS, loaded->models[was]);
}

void SV_Q3RestoreSave (void)
{
	static char	*const globals[] = {"modelindex_player", "modelindex_eyes"};
	ddef_t		*def;
	edict_t		*ent;
	int			i;

	if (!loaded)
		return;
	for (i=0 ; i<(int)(sizeof(globals)/sizeof(globals[0])) ; i++)
		if ((def = ED_FindGlobal (globals[i])) != NULL)
			G_FLOAT (def->ofs) = Renumbered ((int)G_FLOAT (def->ofs));
	for (i=1 ; i<sv.num_edicts ; i++)
	{
		ent = EDICT_NUM (i);
		SV_Q3EdictCleared (ent);
		if (ent->free)
			continue;
		if (ent->v.modelindex)
			ent->v.modelindex = Renumbered ((int)ent->v.modelindex);
		itemof[i] = loaded->itemof[i];
		if (loaded->pairof[i])
		{
			pairof[i] = Gameplay_Pair3 (loaded->pairof[i]->thing, (int)ent->v.spawnflags);
			if (!pairof[i])
				pairof[i] = loaded->pairof[i];
		}
		missiles[i] = loaded->missiles[i];
	}
	loadedmap = true;
}

// Connecting cleared what was here, so the player's part waits until they're in
static void ApplySave (edict_t *ent, player_t *p)
{
	int		sent[NUM_Q3STATS];

	memcpy (sent, p->sent, sizeof(sent));
	*p = loaded->p;
	memcpy (p->sent, sent, sizeof(sent));
	(void)ent;
	SV_Q3DropSave ();
}
