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
sv_quake2.c -- a player who plays Quake II's game, in a match Quake's code runs

How they move is q2_pmove.c.  Their weapons, what those do and what's picked
up are id's game/p_weapon.c, g_weapon.c, g_combat.c, g_items.c, p_view.c and
p_client.c, from https://github.com/id-Software/Quake-2 at revision
372afde46e7defc9dd2d719a1732b8ace1fa096e: their numbers, frames and order of
things, ten times a second, as id's server runs.

QuakeC has the rest: joining, dying, scores, doors, powerups.  So its fields
say what this player has in Quake's terms, for it and for the bots, and what
they do to anyone goes through its T_Damage.  It's kept from their buttons,
and from its own swimming and falling.

Modified by the upQuake developers on 2026-12-27, 2026-12-28, 2026-12-29,
2026-12-30, 2026-12-31.
*/

#include "quakedef.h"
#include "gameplay.h"
#include "gamedata.h"
#include "q2_pmove.h"
#include "sv_bots.h"
#include "sv_player.h"

#define	TICK			0.1
#define	FALL_TIME		0.3
#define	LOOP_CHANNEL	6
#define	GRENADE_TIMER	3.0
#define	DAMAGE_TIME		0.5

typedef enum {W_READY, W_ACTIVATING, W_DROPPING, W_FIRING} weaponstate_t;

typedef enum {MOD_NONE, MOD_BLASTER, MOD_SHOTGUN, MOD_SSHOTGUN, MOD_MACHINEGUN, MOD_CHAINGUN, MOD_GRENADE, MOD_G_SPLASH,
	MOD_ROCKET, MOD_R_SPLASH, MOD_HYPERBLASTER, MOD_RAILGUN, MOD_HANDGRENADE, MOD_HG_SPLASH, MOD_HELD_GRENADE,
	MOD_BFG_LASER, MOD_BFG_BLAST, MOD_BFG_EFFECT,
	MOD_WATER, MOD_SLIME, MOD_LAVA, MOD_FALLING, NUM_MODS} mod_t;

#define	DAMAGE_ENERGY	1
#define	DAMAGE_NO_ARMOR	2

typedef struct
{
	unsigned	have;					// a bit for each q2weapon_t
	int			ammo[NUM_Q2AMMO], max[NUM_Q2AMMO];
	q2weapon_t	weapon;
	int			held[NUM_Q2HELD];
	q2held_t	selected;
	qboolean	power;					// its power armor is on
} carried_t;

// What the rest see of them: a frame of id's player, by id's rules for which
typedef enum {ANIM_BASIC, ANIM_WAVE, ANIM_JUMP, ANIM_PAIN, ANIM_ATTACK, ANIM_DEATH, ANIM_REVERSE} anim_t;
typedef struct
{
	int			model, frame, end;
	anim_t		priority;
	qboolean	duck, run;
	int			health, armor;			// at the last tick
} body_t;

typedef struct
{
	qboolean	alive;					// playing the life c is for
	qboolean	fresh;					// QuakeC has just put them in the game
	qboolean	kept;					// carry is from the level before
	carried_t	c, carry;

	q2weapon_t	newweapon;
	weaponstate_t	state;
	int			gunframe;
	qboolean	attack, latched, thunk;
	double		grenadetime;
	qboolean	blewup;
	int			mgshots;
	int			silenced;
	double		nextnoammo;
	double		nextbody;				// when the model may start another shot

	float		kick[3];				// the weapon's, until the next tick
	double		recoiltime;				// and the BFG's, which goes in half a second
	float		recoil[2];
	double		falltime;
	float		fallvalue;
	float		fallspeed;				// the last tick's
	double		nexttick;

	pmove_t		pm;						// what lasts from a move to the next
	float		view;					// how high the eyes are, on the way to pm.viewheight

	int			water;
	double		airtime, drowntime, burntime;
	int			drown;
	float		bobtime;
	double		breather;				// when the rebreather runs out
	double		breathtime;
	int			breath;
	body_t		body;

	const char	*loop;
	struct {char *name; double time;} late[4];

	int			pickup;
	double		pickuptime;
	int			sent[NUM_Q2STATS];
} player_t;

typedef struct
{
	mod_t		hit, splash;			// hit MOD_NONE: no missile
	int			damage, splashdamage;
	float		radius;
	double		die;
	qboolean	explodes;				// when its time's up
	int			frame;					// the BFG's: 0 flying, then one more than its blast's
	double		next;
	qboolean	loops;					// its sound has begun
} missile_t;

extern cvar_t		sv_gravity;

static player_t		players[MAX_SCOREBOARD];
static missile_t	missiles[MAX_EDICTS];
static signed char	itemof[MAX_EDICTS];		// which of q2_items an entity is, plus one
static struct {edict_t *owner; double next;} mega[MAX_EDICTS];	// whose health a megahealth waits for
static struct {int model, frame;} queued[MAX_EDICTS];	// how a body that's been left behind looks
static int			bodymodels[NUM_Q2WEAPONS], quakebody;
static qboolean		quakethings;		// the level's things are Quake's, as all but Quake II's own maps have them: they're paired (gameplay.c)
static func_t		f_damage, f_regen, f_null, f_shot, f_rocket, f_targets, f_backpack;

static struct {qboolean active, self; mod_t mod; int piece;} obituary;
static struct {qboolean active; int flags; vec3_t point;} hurting;	// what T_Damage isn't told

typedef struct
{
	player_t	p;
	char		(*models)[MAX_QPATH];	// by the numbers they had
	signed char	itemof[MAX_EDICTS];
	missile_t	missiles[MAX_EDICTS];
	struct {int owner; double next;} mega[MAX_EDICTS];
	char		loop[MAX_QPATH];
} save_t;
static save_t		*loaded;
static qboolean		loadedmap;			// the map is in, and its player isn't yet

static const struct {char *model; q2ammo_t ammo; int uses, quake; const char *name;} weapons[NUM_Q2WEAPONS] =
{
	{"", Q2A_NONE, 0, 0, ""},
	{"q2:models/weapons/v_blast/tris.md2", Q2A_NONE, 0, IT_SHOTGUN, "Blaster"},
	{"q2:models/weapons/v_shotg/tris.md2", Q2A_SHELLS, 1, IT_SHOTGUN, "Shotgun"},
	{"q2:models/weapons/v_shotg2/tris.md2", Q2A_SHELLS, 2, IT_SUPER_SHOTGUN, "Super Shotgun"},
	{"q2:models/weapons/v_machn/tris.md2", Q2A_BULLETS, 1, IT_NAILGUN, "Machinegun"},
	{"q2:models/weapons/v_chain/tris.md2", Q2A_BULLETS, 1, IT_SUPER_NAILGUN, "Chaingun"},
	{"q2:models/weapons/v_launch/tris.md2", Q2A_GRENADES, 1, IT_GRENADE_LAUNCHER, "Grenade Launcher"},
	{"q2:models/weapons/v_rocket/tris.md2", Q2A_ROCKETS, 1, IT_ROCKET_LAUNCHER, "Rocket Launcher"},
	{"q2:models/weapons/v_hyperb/tris.md2", Q2A_CELLS, 1, IT_LIGHTNING, "HyperBlaster"},
	{"q2:models/weapons/v_rail/tris.md2", Q2A_SLUGS, 1, IT_LIGHTNING, "Railgun"},
	{"q2:models/weapons/v_bfg/tris.md2", Q2A_CELLS, 50, IT_LIGHTNING, "BFG10K"},
	{"q2:models/weapons/v_handgr/tris.md2", Q2A_GRENADES, 1, IT_GRENADE_LAUNCHER, "Grenades"},
};
// the gun a body holds: its model is the pair (gameplay.c)
static char	*const bodies[NUM_Q2WEAPONS] = {"", "q2:players/male/w_blaster.md2", "q2:players/male/w_shotgun.md2",
	"q2:players/male/w_sshotgun.md2", "q2:players/male/w_machinegun.md2", "q2:players/male/w_chaingun.md2",
	"q2:players/male/w_glauncher.md2", "q2:players/male/w_rlauncher.md2", "q2:players/male/w_hyperblaster.md2",
	"q2:players/male/w_railgun.md2", "q2:players/male/w_bfg.md2", "q2:players/male/a_grenades.md2"};
static const char	*const heldnames[NUM_Q2HELD] = {"", "Quad Damage", "Invulnerability", "Environment Suit", "Rebreather",
	"Silencer", "Power Screen", "Power Shield"};
static const char	*const ammonames[NUM_Q2AMMO] = {"", "Shells", "Bullets", "Cells", "Grenades", "Rockets", "Slugs"};
static const int	pickupcount[NUM_Q2AMMO] = {0, 10, 50, 50, 5, 5, 10};

static const struct {int base, max; float normal, energy;} armors[4] =
	{{0, 0, 0, 0}, {25, 50, .3f, 0}, {50, 100, .6f, .3f}, {100, 200, .8f, .6f}};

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
	return p->c.weapon ? p : PlayerOf (ent);
}

static qboolean HasQuad (edict_t *ent)
{
	return SVP_FieldTime (ent, "super_damage_finished") > sv.time;
}

static int ArmorKind (const edict_t *ent)
{
	int		i;

	if (ent->v.armorvalue > 0)
		for (i=3 ; i>0 ; i--)
			if (ent->v.armortype > armors[i].normal - 0.05f)
				return i;
	return 0;
}

/*
The gun of Quake's that one of these is, in the bits of the QuakeC that's
running.  Gremlins in Scourge of Armagon steal the one in hand by them.
*/
static int QuakeGun (int w, qboolean inhand)
{
	if (hipnotic && w == Q2W_RAILGUN)
		return HIT_LASER_CANNON;
	if (hipnotic && w == Q2W_BFG && inhand)
		return IT_SHOTGUN;		// as Mjolnir, it's not one they take, and that would change the body
	return weapons[w].quake;
}

static const q2pair_t *PairOf (edict_t *ent)
{
	return quakethings ? Gameplay_Pair (PR_GetString (ent->v.classname), (int)ent->v.spawnflags) : NULL;
}

static void WeaponSound (edict_t *ent, char *name)
{
	SVP_Sound (ent, 1, name, WeaponPlayer (ent)->silenced ? 0.2f : 1);
}

static void LateSound (player_t *p, char *name, double delay)
{
	int		i;

	for (i=0 ; i<4 ; i++)
		if (!p->late[i].name)
		{
			p->late[i].name = name;
			p->late[i].time = sv.time + delay;
			return;
		}
}

// The sound that goes on while a weapon does what it's doing
static void SetLoop (edict_t *ent, const char *name)
{
	player_t	*p = WeaponPlayer (ent);

	if (p->loop == name)
		return;
	if (p->loop && sv.reliable_datagram.cursize < sv.reliable_datagram.maxsize - 16)
	{
		MSG_WriteByte (&sv.reliable_datagram, svc_stopsound);
		MSG_WriteShort (&sv.reliable_datagram, NUM_FOR_EDICT (ent)<<3 | LOOP_CHANNEL);
	}
	p->loop = name;
	if (name)
		SVP_Sound (ent, LOOP_CHANNEL, (char *)name, 1);
}

/*
==============================================================================

DAMAGE

==============================================================================
*/

/*
Power armor takes its part before QuakeC's T_Damage sees any, whoever's shot
it is.  QuakeC multiplies by a quad afterwards, so what's saved is divided.
*/
float SV_Q2PowerArmor (edict_t *targ, edict_t *inflictor, edict_t *attacker, float damage)
{
	player_t	*p;
	qboolean	shield, told = hurting.active;
	vec3_t		angles, forward, right, up, point, way;
	int			i, whole, save, percell, times = 1;

	hurting.active = false;			// it's for this one only
	if (damage <= 0 || !SV_Q2Plays (targ) || !targ->v.takedamage)
		return damage;
	p = PlayerOf (targ);
	shield = p->c.held[Q2H_SHIELD] > 0;
	if (!p->alive || !p->c.power || p->c.ammo[Q2A_CELLS] < 1 || (!shield && p->c.held[Q2H_SCREEN] < 1)
		|| (told && hurting.flags & DAMAGE_NO_ARMOR)
		|| (int)targ->v.flags & FL_GODMODE || SVP_FieldTime (targ, "invincible_finished") >= sv.time)
		return damage;
	if (SVP_FieldTime (attacker, "super_damage_finished") > sv.time)
		times = deathmatch.value == 4 ? 8 : 4;
	whole = (int)ceil (damage * times);

	if (told)
	{
		VectorCopy (hurting.point, point);
	}
	else if (inflictor == sv.edicts)
	{
		VectorCopy (targ->v.origin, point);
	}
	else
		for (i=0 ; i<3 ; i++)
			point[i] = (inflictor->v.absmin[i] + inflictor->v.absmax[i]) * 0.5;
	VectorSubtract (point, targ->v.origin, way);
	VectorNormalize (way);
	if (shield)
	{
		percell = 2;
		whole = 2 * whole / 3;
	}
	else
	{	// only from in front
		angles[PITCH] = targ->v.v_angle[PITCH] / 3;
		angles[YAW] = targ->v.v_angle[YAW];
		angles[ROLL] = 0;
		AngleVectors (angles, forward, right, up);
		if (DotProduct (way, forward) <= 0.3)
			return damage;
		percell = 1;
		whole /= 3;
	}
	save = p->c.ammo[Q2A_CELLS] * percell;
	if (save > whole)
		save = whole;
	if (save < 1)
		return damage;
	p->c.ammo[Q2A_CELLS] -= save / percell;
	Bot_PowerArmor (NUM_FOR_EDICT(targ), shield);
	VectorMA (targ->v.origin, 20, way, point);
	if (SVP_BeginTempEntity (TE_Q2SPARKS, point))
	{
		for (i=0 ; i<3 ; i++)
			MSG_WriteChar (&sv.datagram, (int)(way[i] * 127));
		MSG_WriteByte (&sv.datagram, shield ? 0xb0 : 0xd0);
	}
	damage -= (float)save / times;
	return damage > 0 ? damage : 0;
}

static qboolean Explosive (mod_t mod)
{
	return mod >= MOD_GRENADE && mod <= MOD_HELD_GRENADE && mod != MOD_HYPERBLASTER && mod != MOD_RAILGUN;
}

/*
id's rules for how much, and how hard it pushes; QuakeC's for what comes of
it.  A quad's part is in damage already.
*/
static void Damage (edict_t *targ, edict_t *inflictor, edict_t *attacker, vec3_t dir, vec3_t point,
	int damage, int knockback, int flags, mod_t mod)
{
	eval_t	*quad = GetEdictFieldValue (attacker, "super_damage_finished");
	float	oldquad = 0, oldtype = targ->v.armortype, movetype = targ->v.movetype;
	int		i, kind, taken;
	vec3_t	way;
	ddef_t	*explosion;

	if (targ->free || !targ->v.takedamage || !f_damage || damage < 1)
		return;
	if (!deathmatch.value && !skill.value && (int)targ->v.flags & FL_CLIENT)
		damage = damage > 1 ? damage / 2 : 1;
	if (Explosive (mod) && !strcmp (PR_GetString (targ->v.classname), "monster_shambler"))
		damage = damage > 1 ? damage / 2 : 1;		// QuakeC's rule for whatever explodes

	if (knockback && (movetype == MOVETYPE_WALK || movetype == MOVETYPE_STEP))
	{
		vec3_t	pushed;

		// id's monsters have a mass each: a tank's for Quake's big ones
		VectorCopy (dir, way);
		VectorNormalize (way);
		VectorMA (targ->v.velocity, (targ == attacker ? 1600.0 : 500.0) * knockback
			/ (movetype == MOVETYPE_STEP && targ->v.size[0] > 32 ? 500 : 200), way, pushed);
		if (movetype == MOVETYPE_WALK)
		{
			VectorCopy (pushed, targ->v.velocity);
		}
		else if (!((int)targ->v.flags & (FL_FLY|FL_SWIM)) && (pushed[2] > 0 || !((int)targ->v.flags & FL_ONGROUND)))
		{	// one that stays on its feet would keep the speed for its next jump
			VectorCopy (pushed, targ->v.velocity);
			targ->v.flags = (int)targ->v.flags & ~FL_ONGROUND;
		}
	}
	if ((int)targ->v.flags & (FL_CLIENT|FL_MONSTER) && point)
	{
		VectorScale (dir, -1, way);
		VectorNormalize (way);
		SV_StartParticle ((float *)point, way, 73, damage*2 < 255 ? damage*2 : 254);
	}

	// Quake's armor, and Quake III's, take the same from everything
	kind = SV_Q2Plays (targ) ? ArmorKind (targ) : 0;
	if (flags & DAMAGE_NO_ARMOR)
		targ->v.armortype = 0;
	else if (flags & DAMAGE_ENERGY && kind)
		targ->v.armortype = armors[kind].energy;
	taken = targ->v.armorvalue;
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
	if (rogue && (explosion = ED_FindGlobal ("IsExplosionDamage")) != NULL)
		G_FLOAT (explosion->ofs) = Explosive (mod) || mod == MOD_BFG_BLAST;		// some walls ask
	hurting.active = true;
	hurting.flags = flags;
	if (!point)
		point = inflictor == sv.edicts ? targ->v.origin : inflictor->v.origin;
	VectorCopy (point, hurting.point);
	pr_global_struct->time = sv.time;
	i = pr_global_struct->self;
	G_INT (OFS_PARM0) = EDICT_TO_PROG (targ);
	G_INT (OFS_PARM1) = EDICT_TO_PROG (inflictor);
	G_INT (OFS_PARM2) = EDICT_TO_PROG (attacker);
	G_FLOAT (OFS_PARM3) = damage;
	PR_ExecuteProgram (f_damage);
	pr_global_struct->self = i;
	obituary.active = false;
	hurting.active = false;

	if (targ->free)
		return;
	if (movetype == MOVETYPE_WALK && targ->v.movetype == MOVETYPE_FLY)
		targ->v.movetype = MOVETYPE_WALK;
	if (attacker != sv.edicts && quad)
		quad->_float = oldquad;
	if (flags & (DAMAGE_NO_ARMOR|DAMAGE_ENERGY) && targ->v.health > 0 && taken > 0)
		targ->v.armortype = targ->v.armorvalue > 0 ? oldtype : 0;
}

qboolean SV_Q2HurtAt (vec3_t point)
{
	if (!hurting.active)
		return false;
	VectorCopy (hurting.point, point);
	return true;
}

static qboolean ClearLine (edict_t *from, vec3_t dest, edict_t *targ)
{
	vec3_t	end;
	trace_t	trace;

	VectorCopy (dest, end);
	trace = SV_Move (from->v.origin, vec3_origin, vec3_origin, end, MOVE_NOMONSTERS, from);
	return trace.fraction == 1 || (targ && trace.ent == targ);
}

static qboolean CanDamage (edict_t *targ, edict_t *inflictor)
{
	static const float	corners[5][2] = {{0, 0}, {15, 15}, {15, -15}, {-15, 15}, {-15, -15}};
	vec3_t	dest;
	int		i;

	if (targ->v.movetype == MOVETYPE_PUSH)
	{	// its origin isn't where it is
		for (i=0 ; i<3 ; i++)
			dest[i] = (targ->v.absmin[i] + targ->v.absmax[i]) * 0.5;
		return ClearLine (inflictor, dest, targ);
	}
	for (i=0 ; i<5 ; i++)
	{
		VectorCopy (targ->v.origin, dest);
		dest[0] += corners[i][0];
		dest[1] += corners[i][1];
		if (ClearLine (inflictor, dest, NULL))
			return true;
	}
	return false;
}

static float Distance (edict_t *inflictor, edict_t *ent)
{
	vec3_t	v;
	int		i;

	for (i=0 ; i<3 ; i++)
		v[i] = inflictor->v.origin[i] - (ent->v.origin[i] + (ent->v.mins[i] + ent->v.maxs[i]) * 0.5);
	return Length (v);
}

static void RadiusDamage (edict_t *inflictor, edict_t *attacker, float damage, edict_t *ignore, float radius, mod_t mod)
{
	edict_t	*ent;
	float	points, away;
	vec3_t	dir;
	int		i;

	SV_WaterBlast (inflictor, damage);
#ifdef GLQUAKE
	R_NoteBlast (inflictor->v.origin, damage);
#endif
	for (i=1 ; i<sv.num_edicts ; i++)
	{
		ent = EDICT_NUM (i);
		if (ent->free || ent == ignore || !ent->v.takedamage || ent->v.solid == SOLID_NOT)
			continue;
		away = Distance (inflictor, ent);
		points = damage - 0.5 * away;
		if (ent == attacker)
			points *= 0.5;
		if (away > radius || points <= 0 || !CanDamage (ent, inflictor))
			continue;
		VectorSubtract (ent->v.origin, inflictor->v.origin, dir);
		Damage (ent, inflictor, attacker, dir, NULL, (int)points, (int)points, 0, mod);
	}
}

/*
QuakeC says who killed whom in four pieces: a name, how, a name and its end.
The bots keep score by its own words, so only what's shown is changed.
*/
char *SV_Q2Obituary (char *text)
{
	static char	*const ways[][2] =
	{
		{NULL, NULL}, {" was blasted by ", "\n"}, {" was gunned down by ", "\n"}, {" was blown away by ", "'s super shotgun\n"},
		{" was machinegunned by ", "\n"}, {" was cut in half by ", "'s chaingun\n"}, {" was popped by ", "'s grenade\n"},
		{" was shredded by ", "'s shrapnel\n"}, {" ate ", "'s rocket\n"}, {" almost dodged ", "'s rocket\n"},
		{" was melted by ", "'s hyperblaster\n"}, {" was railed by ", "\n"}, {" caught ", "'s handgrenade\n"},
		{" didn't see ", "'s handgrenade\n"}, {" feels ", "'s pain\n"},
		{" saw the pretty lights from ", "'s BFG\n"}, {" was disintegrated by ", "'s BFG blast\n"},
		{" couldn't hide from ", "'s BFG\n"},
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
		case MOD_HELD_GRENADE: return " tried to put the pin back in.\n";
		case MOD_G_SPLASH:
		case MOD_HG_SPLASH: return " tripped on its own grenade.\n";
		case MOD_R_SPLASH: return " blew itself up.\n";
		case MOD_BFG_BLAST: return " should have used a smaller gun.\n";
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

static void Flash (edict_t *ent)
{
	player_t	*p = WeaponPlayer (ent);
	func_t		f = p->c.weapon == Q2W_ROCKETLAUNCHER || p->c.weapon == Q2W_GRENADELAUNCHER ? f_rocket : f_shot;

	eval_t		*heard = GetEdictFieldValue (ent, "show_hostile");

	ent->v.effects = (int)ent->v.effects | EF_MUZZLEFLASH;
	if (heard && !p->silenced)
		heard->_float = sv.time + 1;		// it wakes Quake's monsters
	if (p == PlayerOf (ent) && sv.time >= p->nextbody && f)
	{	// Quake's body plays its own shot
		SVP_CallProgs (f, ent, sv.edicts);
		p->nextbody = sv.time + 0.4;
	}
}

static void ProjectSource (edict_t *ent, float ahead, float side, float up, vec3_t forward, vec3_t right, vec3_t start)
{
	VectorMA (ent->v.origin, ahead, forward, start);
	VectorMA (start, side, right, start);
	start[2] += up + WeaponPlayer (ent)->pm.viewheight - 8;
}

static void FireLead (edict_t *ent, vec3_t start, vec3_t aim, int damage, int kick, int hspread, int vspread, mod_t mod)
{
	vec3_t	angles, forward, right, up, from, end;
	trace_t	trace;
	float	r, u;
	int		quad = HasQuad (ent) ? 4 : 1;

	VectorCopy (start, from);
	trace = SV_Move (ent->v.origin, vec3_origin, vec3_origin, from, MOVE_NORMAL, ent);
	if (trace.fraction == 1)
	{
		angles[YAW] = atan2 (aim[1], aim[0]) * 180 / M_PI;
		angles[PITCH] = -atan2 (aim[2], sqrt (aim[0]*aim[0] + aim[1]*aim[1])) * 180 / M_PI;
		angles[ROLL] = 0;
		AngleVectors (angles, forward, right, up);
		r = SVP_CRandom () * hspread;
		u = SVP_CRandom () * vspread;
		if (SV_PointContents (from) <= CONTENTS_WATER && SV_PointContents (from) >= CONTENTS_LAVA)
		{
			r *= 2;
			u *= 2;
		}
		VectorMA (from, 8192, forward, end);
		VectorMA (end, r, right, end);
		VectorMA (end, u, up, end);
		trace = SV_Move (from, vec3_origin, vec3_origin, end, MOVE_NORMAL, ent);
	}
	else
		VectorCopy (ent->v.origin, from);
#ifdef GLQUAKE
	R_LiquidShot (from, trace.endpos, damage / quad, quad);
#endif
	if (trace.fraction == 1 || !trace.ent || SVP_IsSky (trace.endpos, aim))
		return;
	if (trace.ent->v.takedamage)
		Damage (trace.ent, ent, ent, aim, trace.endpos, damage, kick, 0, mod);
	else
	{
		vec3_t	near, way;

		VectorSubtract (trace.endpos, from, way);		// not quite aim, so the mark's where it struck
		VectorNormalize (way);
		VectorMA (trace.endpos, -4, way, near);
#ifdef GLQUAKE
		R_MarkTrace (from, trace.endpos, quad);
#endif
		if (SVP_BeginTempEntity (TE_Q2SHOT, near))
			MSG_WriteByte (&sv.datagram, damage / quad);
	}
}

static void FireRail (edict_t *ent, vec3_t start, vec3_t aim, int damage, int kick)
{
	float	solid[MAX_SCOREBOARD + 32];
	edict_t	*through[MAX_SCOREBOARD + 32];
	vec3_t	from, end;
	trace_t	trace;
	int		i, count = 0;

	VectorCopy (start, from);
	VectorMA (start, 8192, aim, end);
	// on through each body it meets
	for ( ; ; )
	{
		trace = SV_Move (from, vec3_origin, vec3_origin, end, MOVE_NORMAL, ent);
		if (trace.fraction == 1 || !trace.ent || !((int)trace.ent->v.flags & (FL_CLIENT|FL_MONSTER)) || count == MAX_SCOREBOARD + 32)
			break;
		through[count] = trace.ent;
		solid[count++] = trace.ent->v.solid;
		trace.ent->v.solid = SOLID_NOT;
		VectorCopy (trace.endpos, from);
	}
	for (i=0 ; i<count ; i++)
		through[i]->v.solid = solid[i];
	if (SVP_BeginTempEntity (TE_Q2RAIL, start))
		for (i=0 ; i<3 ; i++)
			MSG_WriteCoord (&sv.datagram, trace.endpos[i], sv.protocolflags);
	for (i=0 ; i<count ; i++)
	{
		vec3_t	at;
		float	along;

		VectorSubtract (through[i]->v.origin, start, at);
		along = DotProduct (at, aim);
		VectorMA (start, along, aim, at);
		Damage (through[i], ent, ent, aim, at, damage, kick, 0, MOD_RAILGUN);
	}
	if (trace.fraction < 1 && trace.ent && trace.ent->v.takedamage)
		Damage (trace.ent, ent, ent, aim, trace.endpos, damage, kick, 0, MOD_RAILGUN);
}

static edict_t *Launch (edict_t *ent, vec3_t start, vec3_t dir, float speed, char *model, mod_t hit, mod_t splash,
	int damage, int splashdamage, float radius, double lasts)
{
	edict_t		*m = ED_Alloc ();
	missile_t	*info = &missiles[NUM_FOR_EDICT (m)];
	qboolean	bounces = hit == MOD_GRENADE || hit == MOD_HANDGRENADE;

	m->v.owner = EDICT_TO_PROG (ent);
	m->v.classname = SVP_Name (bounces ? "grenade" : "missile");
	m->v.movetype = bounces ? MOVETYPE_BOUNCE : MOVETYPE_FLYMISSILE;
	m->v.solid = SOLID_BBOX;
	m->v.touch = f_null;
	VectorCopy (start, m->v.origin);
	VectorCopy (start, m->v.oldorigin);
	VectorScale (dir, speed, m->v.velocity);
	m->v.angles[YAW] = atan2 (dir[1], dir[0]) * 180 / M_PI;
	m->v.angles[PITCH] = atan2 (dir[2], sqrt (dir[0]*dir[0] + dir[1]*dir[1])) * 180 / M_PI;
	SVP_SetModel (m, model);
	info->hit = hit;
	info->splash = splash;
	info->damage = damage;
	info->splashdamage = splashdamage;
	info->radius = radius;
	info->die = sv.time + lasts;
	info->explodes = bounces;
	info->frame = 0;
	info->next = sv.time + TICK;
	info->loops = false;
	SV_LinkEdict (m, false);
	return m;
}

static void StopLoop (edict_t *ent)
{
	if (sv.reliable_datagram.cursize < sv.reliable_datagram.maxsize - 16)
	{
		MSG_WriteByte (&sv.reliable_datagram, svc_stopsound);
		MSG_WriteShort (&sv.reliable_datagram, NUM_FOR_EDICT (ent)<<3 | LOOP_CHANNEL);
	}
}

static void FreeMissile (edict_t *m)
{
	if (missiles[NUM_FOR_EDICT (m)].loops)
		StopLoop (m);
	missiles[NUM_FOR_EDICT (m)].hit = MOD_NONE;
	ED_Free (m);
}

static void Explode (edict_t *m, edict_t *other)
{
	missile_t	info = missiles[NUM_FOR_EDICT (m)];
	edict_t		*owner = PROG_TO_EDICT (m->v.owner);
	vec3_t		org, dir;

	missiles[NUM_FOR_EDICT (m)].hit = MOD_NONE;		// whatever this sets off, it's gone off
	m->v.solid = SOLID_NOT;
	VectorMA (m->v.origin, -0.02, m->v.velocity, org);
	if (other && other->v.takedamage)
	{
		if (info.explodes)
		{
			int		points = info.damage - 0.5 * Distance (m, other);

			VectorSubtract (other->v.origin, m->v.origin, dir);
			Damage (other, m, owner, dir, m->v.origin, points, points, 0, info.hit);
		}
		else
			Damage (other, m, owner, m->v.velocity, m->v.origin, info.damage, 0, 0, info.hit);
	}
	RadiusDamage (m, owner, info.splashdamage, other && other->v.takedamage ? other : NULL, info.radius, info.splash);
	SVP_BeginTempEntity (info.explodes && (int)m->v.flags & FL_ONGROUND ? TE_Q2GRENADE : TE_Q2ROCKET, org);
	ED_Free (m);
}

/*
The BFG's: it burns what's near as it goes, breaks where it hits, and a tick
later finds everyone its owner could see too
*/
static void BfgLasers (edict_t *m, edict_t *owner)
{
	int		i, j, damage = deathmatch.value ? 5 : 10;
	edict_t	*ent, *pass;
	vec3_t	dir, start, end;
	trace_t	trace;

	for (i=1 ; i<sv.num_edicts ; i++)
	{
		ent = EDICT_NUM (i);
		if (ent->free || ent == m || ent == owner || !ent->v.takedamage || ent->v.solid == SOLID_NOT
			|| !((int)ent->v.flags & (FL_CLIENT|FL_MONSTER)) || Distance (m, ent) > 256)
			continue;
		for (j=0 ; j<3 ; j++)
			dir[j] = (ent->v.absmin[j] + ent->v.absmax[j]) * 0.5 - m->v.origin[j];
		VectorNormalize (dir);
		VectorCopy (m->v.origin, start);
		VectorMA (start, 2048, dir, end);
		pass = m;
		for (j=0 ; ; j++)
		{
			trace = SV_Move (start, vec3_origin, vec3_origin, end, MOVE_NORMAL, pass);
			if (trace.fraction == 1 || !trace.ent || trace.allsolid || j == MAX_SCOREBOARD)
				break;
			if (trace.ent->v.takedamage && trace.ent != owner)
				Damage (trace.ent, m, owner, dir, trace.endpos, damage, 1, DAMAGE_ENERGY, MOD_BFG_LASER);
			if (!((int)trace.ent->v.flags & (FL_CLIENT|FL_MONSTER)))
				break;
			pass = trace.ent;
			VectorCopy (trace.endpos, start);
		}
		if (SVP_BeginTempEntity (TE_Q2BFGLASER, m->v.origin))
			for (j=0 ; j<3 ; j++)
				MSG_WriteCoord (&sv.datagram, trace.endpos[j], sv.protocolflags);
	}
}

static void BfgTouch (edict_t *m, edict_t *other)
{
	missile_t	*info = &missiles[NUM_FOR_EDICT (m)];
	edict_t		*owner = PROG_TO_EDICT (m->v.owner);

	if (info->frame)
		return;
	info->frame = 1;			// first: what this sets off may touch it
	info->next = sv.time + TICK;
	m->v.solid = SOLID_NOT;
	if (other->v.takedamage)
		Damage (other, m, owner, m->v.velocity, m->v.origin, 200, 0, 0, MOD_BFG_BLAST);
	RadiusDamage (m, owner, 200, other, 100, MOD_BFG_BLAST);
	if (info->loops)
		StopLoop (m);
	info->loops = false;
	SVP_Sound (m, 2, "q2:weapons/bfg__x1b.wav", 1);
	VectorMA (m->v.origin, -TICK, m->v.velocity, m->v.origin);
	VectorCopy (vec3_origin, m->v.velocity);
	m->v.movetype = MOVETYPE_NONE;
	m->v.touch = 0;
	SVP_SetModel (m, "q2:sprites/s_bfg3.sp2");
	m->v.frame = 0;
	SV_LinkEdict (m, false);
	SVP_BeginTempEntity (TE_Q2BFGBLAST, m->v.origin);
}

static void BfgEffect (edict_t *m, edict_t *owner, const missile_t *info)
{
	edict_t	*ent;
	float	away;
	int		i;

	for (i=1 ; i<sv.num_edicts ; i++)
	{
		ent = EDICT_NUM (i);
		if (ent->free || ent == owner || !ent->v.takedamage || ent->v.solid == SOLID_NOT)
			continue;
		away = Distance (m, ent);
		if (away > info->radius || !CanDamage (ent, m) || !CanDamage (ent, owner))
			continue;
		SVP_BeginTempEntity (TE_Q2BFGHIT, ent->v.origin);
		Damage (ent, m, owner, m->v.velocity, ent->v.origin, (int)(info->splashdamage * (1 - sqrt (away / info->radius))), 0,
			DAMAGE_ENERGY, MOD_BFG_EFFECT);
	}
}

static void RunBfg (edict_t *m, missile_t *info)
{
	edict_t	*owner = PROG_TO_EDICT (m->v.owner);

	if (!info->frame && !info->loops)
	{
		SVP_Sound (m, LOOP_CHANNEL, "q2:weapons/bfg__l1a.wav", 1);
		info->loops = true;
	}
	if (info->next > sv.time)
		return;
	info->next = sv.time + TICK;
	if (!info->frame)
	{
		m->v.frame = !m->v.frame;
		BfgLasers (m, owner);
		return;
	}
	if (info->frame == 1)
		BfgEffect (m, owner, info);
	if (info->frame == 5)
		FreeMissile (m);
	else
		m->v.frame = info->frame++;
}

qboolean SV_Q2Impact (edict_t *ent, edict_t *other)
{
	missile_t	*info;
	edict_t		*owner;
	vec3_t		way;
	int			i;

	if (!Gameplay_Weapons (GAMEPLAY_QUAKE2))
		return false;
	if (missiles[NUM_FOR_EDICT (ent)].hit == MOD_NONE)
	{
		if (missiles[NUM_FOR_EDICT (other)].hit == MOD_NONE)
			return false;
		owner = ent;			// something ran into it
		ent = other;
		other = owner;
	}
	info = &missiles[NUM_FOR_EDICT (ent)];
	owner = PROG_TO_EDICT (ent->v.owner);
	if (other == owner)
		return true;
	VectorCopy (ent->v.velocity, way);
	VectorNormalize (way);
	if (sv_skystruck || (other == sv.edicts && SVP_IsSky (ent->v.origin, way)))
	{
		FreeMissile (ent);
		return true;
	}
	if (info->hit == MOD_BFG_BLAST)
	{
		BfgTouch (ent, other);
		return true;
	}
	if (info->explodes && !other->v.takedamage)
	{
		if (info->hit == MOD_GRENADE)
			SVP_Sound (ent, 2, "q2:weapons/grenlb1b.wav", 1);
		else
			SVP_Sound (ent, 2, rand () & 1 ? "q2:weapons/hgrenb1a.wav" : "q2:weapons/hgrenb2a.wav", 1);
		return true;
	}
	if (info->radius)
	{
		Explode (ent, other);
		return true;
	}
	// a bolt
	if (other->v.takedamage)
		Damage (other, ent, owner, ent->v.velocity, ent->v.origin, info->damage, 1, DAMAGE_ENERGY, info->hit);
	else if (SVP_BeginTempEntity (TE_Q2BLASTER, ent->v.origin))
		for (i=0 ; i<3 ; i++)
			MSG_WriteChar (&sv.datagram, (int)(way[i] * -127));
	FreeMissile (ent);
	return true;
}

static void RunMissiles (void)
{
	edict_t	*ent;
	int		i;

	for (i=svs.maxclients+1 ; i<sv.num_edicts ; i++)
	{
		if (missiles[i].hit == MOD_NONE)
			continue;
		ent = EDICT_NUM (i);
		if (ent->free)
			missiles[i].hit = MOD_NONE;
		else if (missiles[i].die <= sv.time)
		{
			if (missiles[i].explodes)
				Explode (ent, NULL);
			else
				FreeMissile (ent);
		}
		else if (missiles[i].hit == MOD_BFG_BLAST)
			RunBfg (ent, &missiles[i]);
	}
}

/*
==============================================================================

THE WEAPONS

==============================================================================
*/

static void Animate (player_t *p, anim_t priority, int stand, int standend, int duck, int duckend)
{
	qboolean	ducked = (p->pm.pm_flags & PMF_DUCKED) != 0;

	p->body.priority = priority;
	p->body.frame = ducked ? duck : stand;
	p->body.end = ducked ? duckend : standend;
}
#define	AnimateAttack(p, back)	Animate (p, ANIM_ATTACK, 46 - (back), 53, 160 - (back), 168)
#define	AnimateDrop(p)			Animate (p, ANIM_REVERSE, 66, 62, 173, 169)

// The one to change to when what's in hand is of no use
static void BestWeapon (player_t *p)
{
	carried_t	*c = &p->c;

#define	HAS(w)	(c->have & 1u<<(w))
	if (c->ammo[Q2A_SLUGS] && HAS (Q2W_RAILGUN))
		p->newweapon = Q2W_RAILGUN;
	else if (c->ammo[Q2A_CELLS] && HAS (Q2W_HYPERBLASTER))
		p->newweapon = Q2W_HYPERBLASTER;
	else if (c->ammo[Q2A_BULLETS] && HAS (Q2W_CHAINGUN))
		p->newweapon = Q2W_CHAINGUN;
	else if (c->ammo[Q2A_BULLETS] && HAS (Q2W_MACHINEGUN))
		p->newweapon = Q2W_MACHINEGUN;
	else if (c->ammo[Q2A_SHELLS] > 1 && HAS (Q2W_SUPERSHOTGUN))
		p->newweapon = Q2W_SUPERSHOTGUN;
	else if (c->ammo[Q2A_SHELLS] && HAS (Q2W_SHOTGUN))
		p->newweapon = Q2W_SHOTGUN;
	else
		p->newweapon = Q2W_BLASTER;
#undef HAS
}

static void NoAmmo (edict_t *ent, player_t *p)
{
	if (sv.time >= p->nextnoammo)
	{
		SVP_Sound (ent, 2, "q2:weapons/noammo.wav", 1);
		p->nextnoammo = sv.time + 1;
	}
	BestWeapon (p);
}

static void ThrowGrenade (edict_t *ent, player_t *p, qboolean held)
{
	vec3_t	forward, right, up, start, dir;
	edict_t	*m;
	int		damage = HasQuad (ent) ? 500 : 125;
	float	timer = p->grenadetime - sv.time, speed;

	AngleVectors (ent->v.v_angle, forward, right, up);
	ProjectSource (ent, 8, 8, 0, forward, right, start);
	speed = 400 + (GRENADE_TIMER - timer) * (400 / GRENADE_TIMER);
	VectorScale (forward, speed, dir);
	VectorMA (dir, 200 + SVP_CRandom () * 10, up, dir);
	VectorMA (dir, SVP_CRandom () * 10, right, dir);
	m = Launch (ent, start, dir, 1, "q2:models/objects/grenade2/tris.md2", MOD_HANDGRENADE,
		held ? MOD_HELD_GRENADE : MOD_HG_SPLASH, damage, damage, 165, timer);
	VectorCopy (vec3_origin, m->v.angles);
	m->v.avelocity[0] = m->v.avelocity[1] = m->v.avelocity[2] = 300;
	if (p->c.ammo[Q2A_GRENADES] > 0)
		p->c.ammo[Q2A_GRENADES]--;
	p->grenadetime = sv.time + 1;
	if (timer <= 0)
		Explode (m, NULL);
	else
		WeaponSound (ent, "q2:weapons/hgrent1a.wav");
	if (ent->v.health > 0)
		Animate (p, p->pm.pm_flags & PMF_DUCKED ? ANIM_ATTACK : ANIM_REVERSE, 119, 112, 159, 162);
}

static void ChangeWeapon (edict_t *ent, player_t *p)
{
	if (p->grenadetime)
	{
		p->grenadetime = sv.time;
		SetLoop (ent, NULL);
		ThrowGrenade (ent, p, false);
		p->grenadetime = 0;
	}
	p->c.weapon = p->newweapon;
	p->newweapon = Q2W_NONE;
	p->mgshots = 0;
	p->state = W_ACTIVATING;
	p->gunframe = 0;
	Animate (p, ANIM_PAIN, 62, 65, 169, 172);
	SetLoop (ent, p->c.weapon == Q2W_RAILGUN ? "q2:weapons/rg_hum.wav" : NULL);
}

static void Tell (player_t *p, char *text)
{
	sizebuf_t	*msg = &svs.clients[p - players].message;

	MSG_WriteByte (msg, svc_print);
	MSG_WriteString (msg, text);
}

/*
A gremlin has what was in hand, and as much ammo as QuakeC lets it take: the
gun's bit is gone from what Mirror wrote.  Its backpack gives them back.
*/
static void Robbed (edict_t *ent, player_t *p)
{
	static const int	most[NUM_Q2AMMO] = {0, 20, 40, 40, 5, 5, 5};
	carried_t	*c = &p->c;
	q2ammo_t	ammo = weapons[c->weapon].ammo;

	if ((int)ent->v.items & QuakeGun (c->weapon, true))
		return;
	if (c->weapon == Q2W_MACHINEGUN || c->weapon == Q2W_CHAINGUN || c->weapon == Q2W_HYPERBLASTER || c->weapon == Q2W_RAILGUN)
		Tell (p, va ("That was your %s\n", weapons[c->weapon].name));		// QuakeC said Quake's
	c->have &= ~(1u << (c->weapon == Q2W_GRENADES ? Q2W_GRENADELAUNCHER : c->weapon));
	c->ammo[ammo] = c->ammo[ammo] > most[ammo] ? c->ammo[ammo] - most[ammo] : 0;
	BestWeapon (p);
	p->grenadetime = 0;			// one that's lit goes too
	ChangeWeapon (ent, p);
}

static void Kick (player_t *p, float pitch)
{
	p->kick[0] = pitch;
	p->kick[1] = p->kick[2] = 0;
}

static void FireBolt (edict_t *ent, const float offset[3], int damage, mod_t mod)
{
	vec3_t	forward, right, up, start;
	trace_t	trace;
	edict_t	*m;

	if (HasQuad (ent))
		damage *= 4;
	AngleVectors (ent->v.v_angle, forward, right, up);
	ProjectSource (ent, 24 + offset[0], 8 + offset[1], offset[2], forward, right, start);
	Kick (WeaponPlayer (ent), -1);
	m = Launch (ent, start, forward, 1000, "q2:models/objects/laser/tris.md2", mod, MOD_NONE, damage, 0, 0, 2);
	if (mod != MOD_HYPERBLASTER)
		m->v.effects = EF_DIMLIGHT;		// which has it trail sparks (cl_q2native.c); its light is the bolt's own
	trace = SV_Move (ent->v.origin, vec3_origin, vec3_origin, start, MOVE_NORMAL, ent);
	if (trace.fraction < 1 && trace.ent)
	{	// it's begun on the far side of something
		VectorMA (trace.endpos, -1, forward, m->v.origin);
		SV_LinkEdict (m, false);
		SV_Q2Impact (m, trace.ent);
	}
	Flash (ent);
}

static void FireBlaster (edict_t *ent, player_t *p)
{
	FireBolt (ent, vec3_origin, deathmatch.value ? 15 : 10, MOD_BLASTER);
	WeaponSound (ent, "q2:weapons/blastf1a.wav");
	p->gunframe++;
}

static void FireHyperBlaster (edict_t *ent, player_t *p)
{
	int		*ammo = &p->c.ammo[Q2A_CELLS];

	SetLoop (ent, "q2:weapons/hyprbl1a.wav");
	if (!p->attack)
		p->gunframe++;
	else
	{
		if (!*ammo)
			NoAmmo (ent, p);
		else
		{
			float	turn = (p->gunframe - 5) * 2*M_PI/6;
			vec3_t	offset = {-4 * sin (turn), 0, 4 * cos (turn)};

			FireBolt (ent, offset, deathmatch.value ? 15 : 20, MOD_HYPERBLASTER);
			WeaponSound (ent, "q2:weapons/hyprbf1a.wav");
			(*ammo)--;
			AnimateAttack (p, 1);
		}
		p->gunframe++;
		if (p->gunframe == 12 && *ammo)
			p->gunframe = 6;
	}
	if (p->gunframe == 12)
	{
		SetLoop (ent, NULL);
		SVP_Sound (ent, 5, "q2:weapons/hyprbd1a.wav", 1);
	}
}

static void GunSound (edict_t *ent, double delay)
{
	static char	*const shots[5] = {"q2:weapons/machgf1b.wav", "q2:weapons/machgf2b.wav", "q2:weapons/machgf3b.wav",
		"q2:weapons/machgf4b.wav", "q2:weapons/machgf5b.wav"};

	if (delay)
		LateSound (WeaponPlayer (ent), shots[rand () % 5], delay);
	else
		WeaponSound (ent, shots[rand () % 5]);
}

static void FireMachinegun (edict_t *ent, player_t *p)
{
	int		i, damage = 8, kick = 2;
	vec3_t	forward, right, up, start, angles;

	if (!p->attack)
	{
		p->mgshots = 0;
		p->gunframe++;
		return;
	}
	p->gunframe = p->gunframe == 5 ? 4 : 5;
	if (p->c.ammo[Q2A_BULLETS] < 1)
	{
		p->gunframe = 6;
		NoAmmo (ent, p);
		return;
	}
	if (HasQuad (ent))
	{
		damage *= 4;
		kick *= 4;
	}
	p->kick[0] = p->mgshots * -1.5;
	p->kick[1] = SVP_CRandom () * 0.7;
	p->kick[2] = SVP_CRandom () * 0.7;
	if (!deathmatch.value && p->mgshots < 9)
		p->mgshots++;			// the gun climbs
	for (i=0 ; i<3 ; i++)
		angles[i] = ent->v.v_angle[i] + p->kick[i];
	AngleVectors (angles, forward, right, up);
	ProjectSource (ent, 0, 8, 0, forward, right, start);
	FireLead (ent, start, forward, damage, kick, 300, 500, MOD_MACHINEGUN);
	GunSound (ent, 0);
	Flash (ent);
	p->c.ammo[Q2A_BULLETS]--;
	AnimateAttack (p, (int)(SVP_Random () + 0.25));
}

static void FireChaingun (edict_t *ent, player_t *p)
{
	int		i, shots, damage = deathmatch.value ? 6 : 8, kick = 2, *ammo = &p->c.ammo[Q2A_BULLETS];
	vec3_t	forward, right, up, start;

	if (p->gunframe == 5)
		SVP_Sound (ent, 5, "q2:weapons/chngnu1a.wav", 1);
	if (p->gunframe == 14 && !p->attack)
	{
		p->gunframe = 32;
		SetLoop (ent, NULL);
		return;
	}
	if (p->gunframe == 21 && p->attack && *ammo)
		p->gunframe = 15;
	else
		p->gunframe++;
	if (p->gunframe == 22)
	{
		SetLoop (ent, NULL);
		SVP_Sound (ent, 5, "q2:weapons/chngnd1a.wav", 1);
	}
	else
		SetLoop (ent, "q2:weapons/chngnl1a.wav");

	if (p->gunframe <= 9)
		shots = 1;
	else if (p->gunframe <= 14)
		shots = p->attack ? 2 : 1;
	else
		shots = 3;
	if (shots > *ammo)
		shots = *ammo;
	if (!shots)
	{
		NoAmmo (ent, p);
		return;
	}
	if (HasQuad (ent))
	{
		damage *= 4;
		kick *= 4;
	}
	for (i=0 ; i<3 ; i++)
		p->kick[i] = SVP_CRandom () * 0.7;
	AngleVectors (ent->v.v_angle, forward, right, up);
	for (i=0 ; i<shots ; i++)
	{
		float	side = 7 + SVP_CRandom () * 4;

		ProjectSource (ent, 0, side, SVP_CRandom () * 4, forward, right, start);
		FireLead (ent, start, forward, damage, kick, 300, 500, MOD_CHAINGUN);
		GunSound (ent, i * 0.033);
	}
	Flash (ent);
	*ammo -= shots;
	AnimateAttack (p, p->gunframe & 1);
}

static void FireShotgun (edict_t *ent, player_t *p)
{
	int		i, damage = 4, kick = 8;
	vec3_t	forward, right, up, start;

	if (p->gunframe == 9)
	{
		p->gunframe++;
		return;
	}
	if (HasQuad (ent))
	{
		damage *= 4;
		kick *= 4;
	}
	AngleVectors (ent->v.v_angle, forward, right, up);
	Kick (p, -2);
	ProjectSource (ent, 0, 8, 0, forward, right, start);
	for (i=0 ; i<12 ; i++)
		FireLead (ent, start, forward, damage, kick, 500, 500, MOD_SHOTGUN);
	WeaponSound (ent, "q2:weapons/shotgf1b.wav");
	LateSound (p, "q2:weapons/shotgr1b.wav", 0.1);
	Flash (ent);
	p->gunframe++;
	p->c.ammo[Q2A_SHELLS]--;
}

static void FireSuperShotgun (edict_t *ent, player_t *p)
{
	int		i, damage = 6, kick = 12;
	vec3_t	forward, right, up, start, angles, unused;

	if (HasQuad (ent))
	{
		damage *= 4;
		kick *= 4;
	}
	AngleVectors (ent->v.v_angle, forward, right, up);
	Kick (p, -2);
	ProjectSource (ent, 0, 8, 0, forward, right, start);
	VectorCopy (ent->v.v_angle, angles);
	for (i=0 ; i<20 ; i++)
	{
		angles[YAW] = ent->v.v_angle[YAW] + (i < 10 ? -5 : 5);
		AngleVectors (angles, forward, unused, up);
		FireLead (ent, start, forward, damage, kick, 1000, 500, MOD_SSHOTGUN);
	}
	WeaponSound (ent, "q2:weapons/sshotf1b.wav");
	Flash (ent);
	p->gunframe++;
	p->c.ammo[Q2A_SHELLS] -= 2;
}

static void FireGrenadeLauncher (edict_t *ent, player_t *p)
{
	int		damage = HasQuad (ent) ? 480 : 120;
	vec3_t	forward, right, up, start, dir;
	edict_t	*m;

	AngleVectors (ent->v.v_angle, forward, right, up);
	ProjectSource (ent, 8, 8, 0, forward, right, start);
	Kick (p, -1);
	VectorScale (forward, 600, dir);
	VectorMA (dir, 200 + SVP_CRandom () * 10, up, dir);
	VectorMA (dir, SVP_CRandom () * 10, right, dir);
	m = Launch (ent, start, dir, 1, "q2:models/objects/grenade/tris.md2", MOD_GRENADE, MOD_G_SPLASH, damage, damage, 160, 2.5);
	VectorCopy (vec3_origin, m->v.angles);
	m->v.avelocity[0] = m->v.avelocity[1] = m->v.avelocity[2] = 300;
	WeaponSound (ent, "q2:weapons/grenlf1a.wav");
	LateSound (p, "q2:weapons/grenlr1b.wav", 0.1);
	Flash (ent);
	p->gunframe++;
	p->c.ammo[Q2A_GRENADES]--;
}

static void FireRocketLauncher (edict_t *ent, player_t *p)
{
	int		quad = HasQuad (ent) ? 4 : 1;
	vec3_t	forward, right, up, start;

	AngleVectors (ent->v.v_angle, forward, right, up);
	ProjectSource (ent, 8, 8, 0, forward, right, start);
	Kick (p, -1);
	Launch (ent, start, forward, 650, "q2:models/objects/rocket/tris.md2", MOD_ROCKET, MOD_R_SPLASH,
		(100 + (int)(SVP_Random () * 20)) * quad, 120 * quad, 120, 8000.0 / 650);
	WeaponSound (ent, "q2:weapons/rocklf1a.wav");
	LateSound (p, "q2:weapons/rocklr1b.wav", 0.1);
	Flash (ent);
	p->gunframe++;
	p->c.ammo[Q2A_ROCKETS]--;
}

static void FireRailgun (edict_t *ent, player_t *p)
{
	int		quad = HasQuad (ent) ? 4 : 1;
	vec3_t	forward, right, up, start;

	AngleVectors (ent->v.v_angle, forward, right, up);
	Kick (p, -3);
	ProjectSource (ent, 0, 7, 0, forward, right, start);
	WeaponSound (ent, "q2:weapons/railgf1a.wav");
	FireRail (ent, start, forward, (deathmatch.value ? 100 : 150) * quad, (deathmatch.value ? 200 : 250) * quad);
	Flash (ent);
	p->gunframe++;
	p->c.ammo[Q2A_SLUGS]--;
}

static void FireBfg (edict_t *ent, player_t *p)
{
	vec3_t	forward, right, up, start;
	edict_t	*m;
	int		damage = deathmatch.value ? 200 : 500;

	if (p->gunframe == 9)
	{	// it only starts to
		WeaponSound (ent, "q2:weapons/bfg__f1y.wav");
		Flash (ent);
		p->gunframe++;
		return;
	}
	p->gunframe++;
	if (p->c.ammo[Q2A_CELLS] < 50)
		return;				// power armor has had them since
	if (HasQuad (ent))
		damage *= 4;
	AngleVectors (ent->v.v_angle, forward, right, up);
	p->recoil[0] = -40;
	p->recoil[1] = SVP_CRandom () * 8;
	p->recoiltime = sv.time + DAMAGE_TIME;
	ProjectSource (ent, 8, 8, 0, forward, right, start);
	p->c.ammo[Q2A_CELLS] -= 50;
	m = Launch (ent, start, forward, 400, "q2:sprites/s_bfg1.sp2", MOD_BFG_BLAST, MOD_BFG_EFFECT, 200, damage, 1000, 60);
	VectorCopy (vec3_origin, m->v.angles);
}

static const struct
{
	int		activated, fired, idled, dropped;	// the last frame of each
	int		pauses[5], fires[18];
	void	(*fire) (edict_t *ent, player_t *p);
} moves[NUM_Q2WEAPONS] =
{
	{0},
	{4, 8, 52, 55, {19, 32}, {5}, FireBlaster},
	{7, 18, 36, 39, {22, 28, 34}, {8, 9}, FireShotgun},
	{6, 17, 57, 61, {29, 42, 57}, {7}, FireSuperShotgun},
	{3, 5, 45, 49, {23, 45}, {4, 5}, FireMachinegun},
	{4, 31, 61, 64, {38, 43, 51, 61}, {5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21}, FireChaingun},
	{5, 16, 59, 64, {34, 51, 59}, {6}, FireGrenadeLauncher},
	{4, 12, 50, 54, {25, 33, 42, 50}, {5}, FireRocketLauncher},
	{5, 20, 49, 53, {0}, {6, 7, 8, 9, 10, 11}, FireHyperBlaster},
	{3, 18, 56, 61, {56}, {4}, FireRailgun},
	{8, 32, 55, 58, {39, 45, 50, 55}, {9, 17}, FireBfg},
};

static qboolean Listed (const int *frames, int max, int frame)
{
	int		i;

	for (i=0 ; i<max && frames[i] ; i++)
		if (frames[i] == frame)
			return true;
	return false;
}

static void ThinkGrenade (edict_t *ent, player_t *p)
{
	if (p->newweapon && p->state == W_READY)
	{
		ChangeWeapon (ent, p);
		return;
	}
	if (p->state == W_ACTIVATING)
	{
		p->state = W_READY;
		p->gunframe = 16;
		return;
	}
	if (p->state == W_READY)
	{
		if (p->latched || p->attack)
		{
			p->latched = false;
			if (p->c.ammo[Q2A_GRENADES])
			{
				p->gunframe = 1;
				p->state = W_FIRING;
				p->grenadetime = 0;
			}
			else
				NoAmmo (ent, p);
			return;
		}
		if ((p->gunframe == 29 || p->gunframe == 34 || p->gunframe == 39 || p->gunframe == 48) && rand () & 15)
			return;
		if (++p->gunframe > 48)
			p->gunframe = 16;
		return;
	}
	if (p->state != W_FIRING)
		return;
	if (p->gunframe == 5)
		WeaponSound (ent, "q2:weapons/hgrena1b.wav");
	if (p->gunframe == 11)
	{
		if (!p->grenadetime)
		{
			p->grenadetime = sv.time + GRENADE_TIMER + 0.2;
			SetLoop (ent, "q2:weapons/hgrenc1b.wav");
		}
		if (!p->blewup && sv.time >= p->grenadetime)
		{	// they waited too long
			SetLoop (ent, NULL);
			ThrowGrenade (ent, p, true);
			p->blewup = true;
		}
		if (p->attack)
			return;
		if (p->blewup)
		{
			if (sv.time < p->grenadetime)
				return;
			p->gunframe = 15;
			p->blewup = false;
		}
	}
	if (p->gunframe == 12)
	{
		SetLoop (ent, NULL);
		ThrowGrenade (ent, p, false);
	}
	if (p->gunframe == 15 && sv.time < p->grenadetime)
		return;
	p->gunframe++;
	if (p->gunframe == 16)
	{
		p->grenadetime = 0;
		p->state = W_READY;
	}
}

static void ThinkWeapon (edict_t *ent, player_t *p)
{
	int			w = p->c.weapon, idle = moves[w].fired + 1;
	q2ammo_t	ammo = weapons[w].ammo;

	if (w == Q2W_GRENADES)
	{
		ThinkGrenade (ent, p);
		return;
	}
	if (p->state == W_DROPPING)
	{
		if (p->gunframe >= moves[w].dropped)
			ChangeWeapon (ent, p);
		else
		{
			if (moves[w].dropped - p->gunframe == 4)
				AnimateDrop (p);
			p->gunframe++;
		}
		return;
	}
	if (p->state == W_ACTIVATING)
	{
		if (p->gunframe >= moves[w].activated)
		{
			p->state = W_READY;
			p->gunframe = idle;
		}
		else
			p->gunframe++;
		return;
	}
	if (p->newweapon && p->state != W_FIRING)
	{
		p->state = W_DROPPING;
		p->gunframe = moves[w].idled + 1;
		if (moves[w].dropped - p->gunframe < 4)
			AnimateDrop (p);
		return;
	}
	if (p->state == W_READY)
	{
		if (!p->latched && !p->attack)
		{
			if (p->gunframe >= moves[w].idled)
				p->gunframe = idle;
			else if (!Listed (moves[w].pauses, 5, p->gunframe) || !(rand () & 15))
				p->gunframe++;
			return;
		}
		p->latched = false;
		if (ammo != Q2A_NONE && p->c.ammo[ammo] < weapons[w].uses)
		{
			NoAmmo (ent, p);
			return;
		}
		p->gunframe = moves[w].activated + 1;
		p->state = W_FIRING;
		AnimateAttack (p, 1);
	}
	// firing
	if (Listed (moves[w].fires, 18, p->gunframe))
	{
		if (HasQuad (ent))
			SVP_Sound (ent, 3, "q2:items/damage3.wav", 1);
		moves[w].fire (ent, p);
		if (p->silenced)
			p->silenced--;
	}
	else
		p->gunframe++;
	if (p->gunframe == idle + 1)
		p->state = W_READY;
}

static void UseWeapon (player_t *p, int w, qboolean tell)
{
	q2ammo_t	ammo = weapons[w].ammo;

	if (w == p->c.weapon && !p->newweapon)
		return;
	if (w == Q2W_GRENADES ? !p->c.ammo[Q2A_GRENADES] : !(p->c.have & 1u<<w))
	{
		if (tell)
			Tell (p, va ("Out of item: %s\n", weapons[w].name));
		return;
	}
	if (w != Q2W_GRENADES && ammo != Q2A_NONE && p->c.ammo[ammo] < weapons[w].uses)
	{
		if (tell)
			Tell (p, va (p->c.ammo[ammo] ? "Not enough %s for %s.\n" : "No %s for %s.\n", ammonames[ammo], weapons[w].name));
		return;
	}
	p->newweapon = w;
}

static void NextWeapon (player_t *p, int dir)
{
	int		i, w = p->newweapon ? p->newweapon : p->c.weapon, was = p->newweapon;

	for (i=1 ; i<NUM_Q2WEAPONS-1 ; i++)
	{
		w += dir;
		if (w < Q2W_BLASTER)
			w = NUM_Q2WEAPONS - 1;
		if (w == NUM_Q2WEAPONS)
			w = Q2W_BLASTER;
		if (w == p->c.weapon)
		{	// back to what's in hand, which comes up again if it's on its way down
			p->newweapon = p->state == W_DROPPING ? p->c.weapon : Q2W_NONE;
			return;
		}
		p->newweapon = Q2W_NONE;
		UseWeapon (p, w, false);
		if (p->newweapon)
			return;
	}
	p->newweapon = was;
}

/*
What's carried until it's used.  QuakeC keeps the time of the three it has.
*/
static void NextHeld (carried_t *c, int dir)
{
	int		i, at = c->selected;

	for (i=1 ; i<NUM_Q2HELD ; i++)
	{
		at += dir;
		if (at < 1)
			at = NUM_Q2HELD - 1;
		if (at == NUM_Q2HELD)
			at = 1;
		if (c->held[at])
		{
			c->selected = at;
			return;
		}
	}
	if (!c->held[c->selected])
		c->selected = Q2H_NONE;
}

static void StartPowerup (edict_t *ent, char *until, char *warned, int item)
{
	eval_t	*finished = GetEdictFieldValue (ent, until), *flag = GetEdictFieldValue (ent, warned);

	if (!finished)
		return;
	finished->_float = (finished->_float > sv.time ? finished->_float : sv.time) + 30;
	if (flag)
		flag->_float = 1;			// it's to say when it's running out
	ent->v.items = (int)ent->v.items | item;
}

static void UseHeld (edict_t *ent, player_t *p, int which)
{
	carried_t	*c = &p->c;

	if (which == Q2H_SCREEN || which == Q2H_SHIELD)
	{
		if (!c->held[Q2H_SCREEN] && !c->held[Q2H_SHIELD])
			Tell (p, va ("Out of item: %s\n", heldnames[Q2H_SHIELD]));
		else if (!c->power && !c->ammo[Q2A_CELLS])
			Tell (p, "No cells for power armor.\n");
		else
		{
			c->power = !c->power;
			SVP_Sound (ent, 0, c->power ? "q2:misc/power1.wav" : "q2:misc/power2.wav", 1);
		}
		return;
	}
	if (!c->held[which])
	{
		Tell (p, va ("Out of item: %s\n", heldnames[which]));
		return;
	}
	c->held[which]--;
	if (!c->held[c->selected])
		NextHeld (c, 1);
	switch (which)
	{
	case Q2H_QUAD:
		StartPowerup (ent, "super_damage_finished", "super_time", IT_QUAD);
		SVP_Sound (ent, 3, "q2:items/damage.wav", 1);
		break;
	case Q2H_INVULNERABILITY:
		StartPowerup (ent, "invincible_finished", "invincible_time", IT_INVULNERABILITY);
		SVP_Sound (ent, 3, "q2:items/protect.wav", 1);
		break;
	case Q2H_ENVIRO:
		StartPowerup (ent, "radsuit_finished", "rad_time", IT_SUIT);
		break;
	case Q2H_BREATHER:
		p->breather = (p->breather > sv.time ? p->breather : sv.time) + 30;
		break;
	case Q2H_SILENCER:
		p->silenced += 30;
		break;
	}
}

static qboolean Impulse (edict_t *ent, player_t *p, int impulse)
{
	if (impulse >= 1 && impulse <= 9)
		UseWeapon (p, impulse, true);
	else if (impulse == Q2IMP_GRENADES)
		UseWeapon (p, Q2W_GRENADES, true);
	else if (impulse == Q2IMP_BFG)
		UseWeapon (p, Q2W_BFG, true);
	else if (impulse == Q2IMP_POWERARMOR)
		UseHeld (ent, p, Q2H_SHIELD);
	else if (impulse >= Q2IMP_QUAD && impulse < Q2IMP_POWERARMOR)
		UseHeld (ent, p, impulse - Q2IMP_QUAD + Q2H_QUAD);
	else if (impulse == Q2IMP_NEXTITEM)
		NextHeld (&p->c, 1);
	else if (impulse == Q2IMP_PREVITEM)
		NextHeld (&p->c, -1);
	else if (impulse == Q2IMP_USEITEM)
	{
		if (p->c.selected)
			UseHeld (ent, p, p->c.selected);
		else
			Tell (p, "No item to use.\n");
	}
	else if (impulse == 10)
		NextWeapon (p, 1);
	else if (impulse == 12)
		NextWeapon (p, -1);
	else
		return false;
	return true;
}

/*
==============================================================================

PICKUPS

==============================================================================
*/

static qboolean AddAmmo (carried_t *c, q2ammo_t ammo, int count)
{
	if (c->ammo[ammo] >= c->max[ammo])
		return false;
	c->ammo[ammo] += count;
	if (c->ammo[ammo] > c->max[ammo])
		c->ammo[ammo] = c->max[ammo];
	return true;
}

static void RaiseMax (carried_t *c, const int max[NUM_Q2AMMO], const char *with)
{
	int		i;

	for (i=1 ; i<NUM_Q2AMMO ; i++)
	{
		if (c->max[i] < max[i])
			c->max[i] = max[i];
		if (with[i] == '1')
			AddAmmo (c, i, pickupcount[i]);
	}
}

static qboolean TakeArmor (edict_t *ent, int kind)
{
	int		old = ArmorKind (ent), count;

	if (!old)
		count = armors[kind].base;
	else if (armors[kind].normal > armors[old].normal)
	{
		count = armors[kind].base + (int)(armors[old].normal / armors[kind].normal * ent->v.armorvalue);
		if (count > armors[kind].max)
			count = armors[kind].max;
	}
	else
	{
		count = ent->v.armorvalue + (int)(armors[kind].normal / armors[old].normal * armors[kind].base);
		if (count > armors[old].max)
			count = armors[old].max;
		if (ent->v.armorvalue >= count)
			return false;
		kind = old;
	}
	ent->v.armorvalue = count;
	ent->v.armortype = armors[kind].normal;
	return true;
}

static qboolean Take (edict_t *ent, player_t *p, const q2item_t *item)
{
	static const int	pack[NUM_Q2AMMO] = {0, 200, 300, 300, 100, 100, 100}, bandolier[NUM_Q2AMMO] = {0, 150, 250, 250, 0, 0, 75};
	carried_t	*c = &p->c;
	qboolean	had;

	switch (item->kind)
	{
	case Q2I_WEAPON:
		had = (c->have & 1u<<item->which) != 0;
		if (had && coop.value)
			return false;
		c->have |= 1u<<item->which;
		AddAmmo (c, weapons[item->which].ammo, pickupcount[weapons[item->which].ammo]);
		if (!had && c->weapon != item->which && (!deathmatch.value || c->weapon == Q2W_BLASTER))
			p->newweapon = item->which;
		return true;

	case Q2I_AMMO:
		had = c->ammo[item->which] > 0;
		if (!AddAmmo (c, item->which, item->count))
			return false;
		if (item->which == Q2A_GRENADES && !had && (!deathmatch.value || c->weapon == Q2W_BLASTER) && c->weapon != Q2W_GRENADES)
			p->newweapon = Q2W_GRENADES;
		return true;

	case Q2I_HEALTH:
		if (item->which)		// a stimpack goes past the most
			ent->v.health += item->count;
		else
		{
			if (ent->v.health >= ent->v.max_health)
				return false;
			ent->v.health += item->count;
			if (ent->v.health > ent->v.max_health)
				ent->v.health = ent->v.max_health;
		}
		return true;

	case Q2I_MEGA:
		ent->v.health += item->count;
		return true;

	case Q2I_ARMOR:
		return TakeArmor (ent, item->which);

	case Q2I_SHARD:
		if (!ArmorKind (ent))
		{
			ent->v.armorvalue = 0;
			ent->v.armortype = armors[1].normal;
		}
		ent->v.armorvalue += item->count;
		return true;

	case Q2I_PACK:
		RaiseMax (c, pack, " 111111");
		return true;

	case Q2I_BANDOLIER:
		RaiseMax (c, bandolier, " 110000");
		return true;

	case Q2I_ADRENALINE:
		if (!deathmatch.value)
			ent->v.max_health++;
		if (ent->v.health < ent->v.max_health)
			ent->v.health = ent->v.max_health;
		return true;

	case Q2I_HELD:
		if ((current_skill == 1 && c->held[item->which] >= 2) || (current_skill >= 2 && c->held[item->which] >= 1))
			return false;
		c->held[item->which]++;
		c->selected = item->which;
		return true;

	case Q2I_POWERARMOR:
		c->held[item->which]++;
		c->selected = item->which;
		if (deathmatch.value && c->held[item->which] == 1 && !c->power && c->ammo[Q2A_CELLS])
			UseHeld (ent, p, item->which);
		return true;

	default:
		return false;
	}
}

static void Show (edict_t *ent, player_t *p, int which)
{
	p->pickup = which;
	p->pickuptime = sv.time + 3;
	MSG_WriteByte (&svs.clients[NUM_FOR_EDICT (ent) - 1].message, svc_stufftext);
	MSG_WriteString (&svs.clients[NUM_FOR_EDICT (ent) - 1].message, "bf\n");
}

// What someone dropped is Quake's: its ammo is worth as much, and so is the gun it's nearest to
static void TakeBackpack (edict_t *pack, edict_t *ent, player_t *p)
{
	carried_t	*c = &p->c;
	int			w, items = pack->v.items, shells = pack->v.ammo_shells, nails = pack->v.ammo_nails;
	int			rockets = pack->v.ammo_rockets, cells = pack->v.ammo_cells;

	if (hipnotic)
	{	// its own guns
		if (items & HIT_PROXIMITY_GUN)
			items |= IT_GRENADE_LAUNCHER;
		if (items & HIT_LASER_CANNON)
		{
			AddAmmo (c, Q2A_SLUGS, cells / 8);
			cells = 0;
		}
	}
	else if (rogue)
	{	// what's Quake's goes by other names, and there are three more
		shells = SVP_FieldTime (pack, "ammo_shells1");
		nails = SVP_FieldTime (pack, "ammo_nails1") + SVP_FieldTime (pack, "ammo_lava_nails") * 8 / 5;
		rockets = SVP_FieldTime (pack, "ammo_rockets1") + SVP_FieldTime (pack, "ammo_multi_rockets") * 8 / 5;
		cells = SVP_FieldTime (pack, "ammo_cells1") + SVP_FieldTime (pack, "ammo_plasma") * 35 / 6;
	}
	for (w=Q2W_SUPERSHOTGUN ; w<=Q2W_BFG ; w++)
		if (items & (w == Q2W_BFG ? hipnotic ? HIT_MJOLNIR : 0 : w == Q2W_RAILGUN && !hipnotic ? 0 : QuakeGun (w, false))
			&& !(c->have & 1u<<w))
		{
			c->have |= 1u<<w;
			if (!deathmatch.value || c->weapon == Q2W_BLASTER)
				p->newweapon = w;
		}
	AddAmmo (c, Q2A_SHELLS, shells);
	AddAmmo (c, Q2A_BULLETS, nails);
	AddAmmo (c, Q2A_CELLS, cells);
	if (quakethings || pack->v.items == IT_GRENADE_LAUNCHER)
		AddAmmo (c, Q2A_GRENADES, rockets);
	if (quakethings || pack->v.items != IT_GRENADE_LAUNCHER)
		AddAmmo (c, Q2A_ROCKETS, rockets);
	SVP_Sound (ent, 3, "q2:misc/am_pkup.wav", 1);
	Show (ent, p, 0);
	ED_Free (pack);
}

qboolean SV_Q2Touch (edict_t *thing, edict_t *ent)
{
	int			num = NUM_FOR_EDICT (thing);
	q2item_t	item;
	const q2pair_t	*pair;
	player_t	*p;
	ddef_t		*activator;
	qboolean	took;

	if (!Gameplay_Runs (GAMEPLAY_QUAKE2) || !SV_Q2Plays (ent) || ent->v.health <= 0)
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
	item = q2_items[itemof[num] - 1];
	pair = PairOf (thing);
	if (pair && pair->count)
		item.count = pair->count;
	took = Take (ent, p, &item);
	if (pair && pair->also && AddAmmo (&p->c, pair->also, pair->alsocount ? pair->alsocount : item.count))
		took = true;
	if (!took)
		return true;
	Show (ent, p, itemof[num]);
	Con_DPrintf ("%s took %s, a %s\n", PR_GetString (ent->v.netname), item.classname, PR_GetString (thing->v.classname));
	SVP_Sound (ent, 3, item.sound, 1);

	if (item.kind == Q2I_WEAPON && coop.value && !deathmatch.value)
	{	// it stays for the others, and sets off what it does once
		activator = ED_FindGlobal ("activator");
		if (activator)
			G_INT (activator->ofs) = EDICT_TO_PROG (ent);
		SVP_CallProgs (f_targets, thing, ent);
		if (!thing->free)
			thing->v.target = 0;
		return true;
	}
	thing->v.model = 0;
	thing->v.solid = SOLID_NOT;
	if (item.kind == Q2I_MEGA)
	{
		mega[num].owner = ent;
		mega[num].next = sv.time + 5;
		thing->v.nextthink = 0;
	}
	else if (deathmatch.value)
	{
		thing->v.think = f_regen;
		thing->v.nextthink = sv.time + item.respawn;
	}
	else
		thing->v.nextthink = 0;
	activator = ED_FindGlobal ("activator");
	if (activator)
		G_INT (activator->ofs) = EDICT_TO_PROG (ent);
	SVP_CallProgs (f_targets, thing, ent);
	return true;
}

/*
What a bot can know: what it has, and what a thing would give it (sv_bots.h)
*/
void SV_Q2Arms (edict_t *ent, botarms_t *out)
{
	const player_t	*p = PlayerOf (ent);
	int				w;

	if (!SV_Q2Plays (ent) || !p->alive || p->fresh)
		return;
	out->weapon = p->c.weapon;
	out->have = p->c.have;
	if (p->c.ammo[Q2A_GRENADES])
		out->have |= 1u<<Q2W_GRENADES;
	for (w=1 ; w<NUM_Q2WEAPONS ; w++)
		out->shots[w] = weapons[w].uses ? p->c.ammo[weapons[w].ammo] / weapons[w].uses : -1;
	for (w=1 ; w<NUM_Q2HELD ; w++)
		if (p->c.held[w])
			out->held |= 1u<<w;
	out->power = p->c.power;
	out->cells = p->c.ammo[Q2A_CELLS];
	out->suit = fmax (0, SVP_FieldTime (ent, "radsuit_finished") - sv.time);
	out->breather = fmax (0, p->breather - sv.time);
	out->silenced = p->silenced;
	out->ready = p->state == W_READY && !p->newweapon && !p->attack && !p->thunk;
	if (p->state == W_FIRING)
	{
		// gunframe is the next frame. FireChaingun loops through 21,
		// FireBfg flashes on 9 and commits the cells on 17.
		out->spinning = p->c.weapon == Q2W_CHAINGUN && p->gunframe <= 21;
		out->charging = p->c.weapon == Q2W_BFG && p->gunframe > 9 && p->gunframe <= 17;
	}
}

static const byte	gunof[NUM_MODS] = {[MOD_BLASTER] = Q2W_BLASTER, [MOD_SHOTGUN] = Q2W_SHOTGUN, [MOD_SSHOTGUN] = Q2W_SUPERSHOTGUN,
	[MOD_MACHINEGUN] = Q2W_MACHINEGUN, [MOD_CHAINGUN] = Q2W_CHAINGUN, [MOD_GRENADE] = Q2W_GRENADELAUNCHER, [MOD_G_SPLASH] = Q2W_GRENADELAUNCHER,
	[MOD_ROCKET] = Q2W_ROCKETLAUNCHER, [MOD_R_SPLASH] = Q2W_ROCKETLAUNCHER, [MOD_HYPERBLASTER] = Q2W_HYPERBLASTER, [MOD_RAILGUN] = Q2W_RAILGUN,
	[MOD_HANDGRENADE] = Q2W_GRENADES, [MOD_HG_SPLASH] = Q2W_GRENADES, [MOD_HELD_GRENADE] = Q2W_GRENADES,
	[MOD_BFG_LASER] = Q2W_BFG, [MOD_BFG_BLAST] = Q2W_BFG, [MOD_BFG_EFFECT] = Q2W_BFG};

int SV_Q2HurtingGun (void)
{
	return obituary.active ? gunof[obituary.mod] : 0;
}

int SV_Q2MissileFor (edict_t *m, botmissile_t *out)
{
	const missile_t		*info = &missiles[NUM_FOR_EDICT (m)];

	if (info->hit == MOD_NONE)
		return false;
	out->gun = gunof[info->hit];
	out->damage = info->damage;
	out->splash = info->splashdamage;
	out->radius = info->radius;
	return true;
}

static unsigned Feeds (const carried_t *c, q2ammo_t ammo, int count, int *gain, botitem_t *out)
{
	unsigned	fed = 0;
	int			w, room = c->max[ammo] - c->ammo[ammo];

	for (w=1 ; w<NUM_Q2WEAPONS ; w++)
		if (ammo != Q2A_NONE && weapons[w].ammo == ammo)
			fed |= 1u<<w;
	if (room > 0)
	{
		int amount = count < room ? count : room;
		*gain += amount;
		if (ammo == Q2A_CELLS)
			out->cells += amount;
	}
	return fed;
}

// What a thing is to anyone who plays this: seconds till it's back, and its noise.  0 and NULL if it's nothing to them.
int SV_Q2ItemRespawn (edict_t *thing)
{
	int		which = Gameplay_Runs (GAMEPLAY_QUAKE2) ? itemof[NUM_FOR_EDICT (thing)] : 0;

	return which ? q2_items[which - 1].respawn : 0;
}

const char *SV_Q2ItemName (edict_t *thing)
{
	int		which = Gameplay_Runs (GAMEPLAY_QUAKE2) ? itemof[NUM_FOR_EDICT (thing)] : 0;

	return which ? q2_items[which - 1].classname : "nothing";
}

const char *SV_Q2ItemSound (edict_t *thing)
{
	int		which = Gameplay_Runs (GAMEPLAY_QUAKE2) ? itemof[NUM_FOR_EDICT (thing)] : 0;

	return which ? q2_items[which - 1].sound : NULL;
}

// For tests: a hit as one of its weapons makes it (sv_botglue.c)
void SV_Q2TestHit (edict_t *targ, edict_t *attacker, vec3_t dir, int damage, qboolean energy)
{
	Damage (targ, attacker, attacker, dir, targ->v.origin, damage, damage, energy ? DAMAGE_ENERGY : 0, energy ? MOD_HYPERBLASTER : MOD_MACHINEGUN);
}

// For tests: the power shield on, with the cells for it, or off
void SV_Q2TestGuard (edict_t *ent, qboolean on)
{
	carried_t	*c = &PlayerOf (ent)->c;

	c->held[Q2H_SHIELD] = on;
	c->held[Q2H_SCREEN] = 0;
	c->power = on;
	c->ammo[Q2A_CELLS] = on ? 200 : 0;
}

qboolean SV_Q2ItemFor (edict_t *thing, edict_t *ent, botitem_t *out)
{
	const q2item_t	*item;
	const q2pair_t	*pair;
	const carried_t	*c;
	int				i, count, gain = 0;
	float			value, type;

	if (!Gameplay_Runs (GAMEPLAY_QUAKE2) || !SV_Q2Plays (ent) || !itemof[NUM_FOR_EDICT (thing)])
		return false;
	item = &q2_items[itemof[NUM_FOR_EDICT (thing)] - 1];
	pair = PairOf (thing);
	c = &PlayerOf (ent)->c;
	count = pair && pair->count ? pair->count : item->count;
	out->respawn = item->respawn;
	out->which = item->which;
	switch (item->kind)
	{
	case Q2I_WEAPON:
		out->kind = BOTITEM_WEAPON;
		out->weapons = 1u<<item->which;
		Feeds (c, weapons[item->which].ammo, pickupcount[weapons[item->which].ammo], &gain, out);
		if (!(c->have & 1u<<item->which))
			gain++;
		else if (coop.value)
			gain = 0;
		break;
	case Q2I_AMMO:
		out->kind = BOTITEM_AMMO;
		out->weapons = Feeds (c, item->which, count, &gain, out);
		if (pair && pair->also)
			out->weapons |= Feeds (c, pair->also, pair->alsocount ? pair->alsocount : count, &gain, out);
		break;
	case Q2I_PACK:
	case Q2I_BANDOLIER:
		out->kind = BOTITEM_AMMO;
		for (i=1 ; i<NUM_Q2AMMO ; i++)
			if (item->kind == Q2I_PACK || i == Q2A_SHELLS || i == Q2A_BULLETS)
				out->weapons |= Feeds (c, i, pickupcount[i], &gain, out);
		gain++;						// it raises the most they can carry
		break;
	case Q2I_HEALTH:
	case Q2I_MEGA:
	case Q2I_ADRENALINE:
		out->kind = BOTITEM_HEALTH;
		out->past = item->kind == Q2I_MEGA || (item->kind == Q2I_HEALTH && item->which);
		gain = ent->v.max_health - ent->v.health;
		if (out->past || (item->kind == Q2I_HEALTH && gain > count))
			gain = count;
		break;
	case Q2I_ARMOR:
	case Q2I_SHARD:
		out->kind = BOTITEM_ARMOR;
		value = ent->v.armorvalue;
		type = ent->v.armortype;
		if (item->kind == Q2I_SHARD)
		{
			out->shard = true;
			gain = count;
		}
		else if (TakeArmor (ent, item->which))
		{	// by trying it on
			gain = ent->v.armorvalue * ent->v.armortype - value * type;
			ent->v.armorvalue = value;
			ent->v.armortype = type;
		}
		break;
	case Q2I_HELD:
		out->kind = BOTITEM_HELD;
		gain = !((current_skill == 1 && c->held[item->which] >= 2) || (current_skill >= 2 && c->held[item->which] >= 1));
		break;
	case Q2I_POWERARMOR:
		out->kind = BOTITEM_HELD;
		gain = !c->held[item->which];
		break;
	}
	out->gain = gain > 0 ? gain : 0;
	return true;
}

// It goes down to the most by itself, and then the thing comes back
static void RunMega (void)
{
	edict_t		*ent, *thing;
	int			i;

	for (i=svs.maxclients+1 ; i<sv.num_edicts ; i++)
	{
		ent = mega[i].owner;
		if (!ent || mega[i].next > sv.time)
			continue;
		thing = EDICT_NUM (i);
		if (!thing->free && ent->v.health > ent->v.max_health)
		{
			ent->v.health--;
			PlayerOf (ent)->body.health--;	// which doesn't hurt
			mega[i].next = sv.time + 1;
			continue;
		}
		mega[i].owner = NULL;
		if (!thing->free && deathmatch.value)
		{
			thing->v.think = f_regen;
			thing->v.nextthink = sv.time + 20;
		}
	}
}

void SV_Q2EdictKey (edict_t *ent, const char *name)
{
	int		i;

	for (i=0 ; i<num_q2items ; i++)
		if (!strcmp (q2_items[i].classname, name))
			itemof[NUM_FOR_EDICT (ent)] = i + 1;
}

// One Quake has nothing like.  False if it's not to be there.
qboolean SV_Q2SpawnPickup (edict_t *ent)
{
	static vec3_t	mins = {-16, -16, 0}, maxs = {16, 16, 32};
	eval_t	*mdl = GetEdictFieldValue (ent, "mdl");

	if (sv_gameplay != GAMEPLAY_QUAKE2 || !itemof[NUM_FOR_EDICT (ent)] || !mdl)
		return false;
	ent->v.solid = SOLID_TRIGGER;
	ent->v.movetype = MOVETYPE_NONE;
	ent->v.flags = FL_ITEM;
	ent->v.touch = f_null;
	VectorCopy (mins, ent->v.mins);
	VectorCopy (maxs, ent->v.maxs);
	VectorSubtract (maxs, mins, ent->v.size);
	SV_Q2DressPickup (ent);
	mdl->string = ent->v.model;
	SV_LinkEdict (ent, false);
	return true;
}

// Right after its spawn function, before it falls to the floor and keeps its model to come back with
void SV_Q2DressPickup (edict_t *ent)
{
	int			num = NUM_FOR_EDICT (ent);
	model_t		*model;
	const q2pair_t	*pair;

	if (!Gameplay_Runs (GAMEPLAY_QUAKE2) || ent->free)
		return;
	if (!itemof[num] && (pair = PairOf (ent)) != NULL)
		SV_Q2EdictKey (ent, pair->quake2);
	if (!itemof[num] || sv_gameplay != GAMEPLAY_QUAKE2)
		return;			// it's this to those who play Quake II's, and looks like the map's
	model = Mod_ForName (q2_items[itemof[num] - 1].model, false);
	if (!model)
		return;			// it keeps Quake's
	SVP_Precache (sv.model_precache, MAX_MODELS, q2_items[itemof[num] - 1].model);
	SVP_SetModel (ent, q2_items[itemof[num] - 1].model);
	ent->v.skin = 0;		// Quake's three armors are one model's
}

void SV_Q2EdictCleared (edict_t *ent)
{
	int		i = NUM_FOR_EDICT (ent);

	missiles[i].hit = MOD_NONE;
	itemof[i] = 0;
	mega[i].owner = NULL;
	queued[i].model = 0;
}

/*
==============================================================================

THE PLAYER

==============================================================================
*/

qboolean SV_Q2Plays (edict_t *ent)
{
	int			num;
	client_t	*cl;

	if (Gameplay_Of (ent) != GAMEPLAY_QUAKE2)
		return false;
	num = NUM_FOR_EDICT (ent);
	if (num < 1 || num > svs.maxclients)
		return false;
	cl = &svs.clients[num - 1];
	return cl->active && cl->spawned && cl->spectate == SPECTATE_OFF;
}

static void Fresh (carried_t *c)
{
	static const int	most[NUM_Q2AMMO] = {0, 100, 200, 200, 50, 50, 50};

	memset (c, 0, sizeof(*c));
	memcpy (c->max, most, sizeof(most));
	c->have = 1u<<Q2W_BLASTER;
	c->weapon = Q2W_BLASTER;
}

/*
A body's frame each tick (id's G_SetClientFrame), and what it does when hurt
*/
static void RunBody (edict_t *ent, player_t *p)
{
	static int	turn;
	body_t		*b = &p->body;
	qboolean	duck = (p->pm.pm_flags & PMF_DUCKED) != 0, ground = ((int)ent->v.flags & FL_ONGROUND) != 0;
	qboolean	run = fabs (ent->v.velocity[0]) > 1 || fabs (ent->v.velocity[1]) > 1;

	b->model = bodymodels[p->c.weapon];
	if ((ent->v.health < b->health || ent->v.armorvalue < b->armor) && b->priority < ANIM_PAIN)
	{
		turn = (turn + 1) % 3;
		Animate (p, ANIM_PAIN, 53 + turn*4, 57 + turn*4, 168, 172);
	}
	b->health = ent->v.health;
	b->armor = ent->v.armorvalue;

	if (!(duck != b->duck && b->priority < ANIM_DEATH) && !(run != b->run && b->priority == ANIM_BASIC)
		&& !(!ground && b->priority <= ANIM_WAVE))
	{
		if (b->priority == ANIM_REVERSE)
		{
			if (b->frame > b->end)
			{
				b->frame--;
				return;
			}
		}
		else if (b->frame < b->end)
		{
			b->frame++;
			return;
		}
		if (b->priority == ANIM_JUMP)
		{
			if (!ground)
				return;
			b->priority = ANIM_WAVE;
			b->frame = 68;
			b->end = 71;
			return;
		}
	}
	b->priority = ANIM_BASIC;
	b->duck = duck;
	b->run = run;
	if (!ground)
	{
		b->priority = ANIM_JUMP;
		if (b->frame != 67)
			b->frame = 66;
		b->end = 67;
	}
	else if (run)
		Animate (p, ANIM_BASIC, 40, 45, 154, 159);
	else
		Animate (p, ANIM_BASIC, 0, 39, 135, 153);
}

static void RunDeadBody (player_t *p)
{
	static const int	ends[3][2] = {{177, 183}, {183, 189}, {189, 197}};
	static int	turn;

	if (p->body.priority != ANIM_DEATH)
	{
		turn = (turn + 1) % 3;
		Animate (p, ANIM_DEATH, ends[turn][0], ends[turn][1], 172, 177);
		p->nexttick = sv.time;
	}
	if (sv.time < p->nexttick)
		return;
	p->nexttick = sv.time + TICK;
	if (p->body.frame < p->body.end)
		p->body.frame++;
}

// Not in a team game: QuakeC's teams are told apart by the color of Quake's
qboolean SV_Q2Shown (edict_t *ent, int *model, int *frame)
{
	int		num, m, f;

	if (!Gameplay_Runs (GAMEPLAY_QUAKE2) || teamplay.value || !quakebody || (int)ent->v.modelindex != quakebody)
		return false;
	num = NUM_FOR_EDICT (ent);
	if (num <= svs.maxclients)
	{
		if (!SV_Q2Plays (ent))
			return false;
		m = players[num - 1].body.model;
		f = players[num - 1].body.frame;
	}
	else
	{
		m = queued[num].model;
		f = queued[num].frame;
	}
	if (!m || (sv.protocol == PROTOCOL_VERSION && m > 255))
		return false;
	*model = m;
	*frame = f;
	return true;
}

void SV_Q2BodyQueued (edict_t *ent, edict_t *body)
{
	int		num = NUM_FOR_EDICT (body);
	body_t	*b;

	queued[num].model = 0;
	if (NUM_FOR_EDICT (ent) <= svs.maxclients && SV_Q2Shown (ent, &queued[num].model, &queued[num].frame))
	{	// all the way down, even of one that "kill" never let fall
		b = &PlayerOf (ent)->body;
		queued[num].frame = b->priority == ANIM_DEATH ? b->end : 183;
	}
}

static void ApplySave (edict_t *ent, player_t *p);

// QuakeC takes it all away for the next episode (its DecodeLevelParms)
static qboolean EpisodeBegins (void)
{
	if (!quakethings)
		return false;
	if (hipnotic)
		return !strcmp (sv.name, "start") || !strcmp (sv.name, "hip1m1") || !strcmp (sv.name, "hip2m1") || !strcmp (sv.name, "hip3m1");
	if (rogue && !strcmp (sv.name, "r2m1"))
		return true;
	return svs.serverflags && !strcmp (sv.name, "start");
}

static void BeginLife (edict_t *ent, player_t *p)
{
	int			sent[NUM_Q2STATS];
	qboolean	kept = p->kept;
	carried_t	carry = p->carry;

	SetLoop (ent, NULL);
	memcpy (sent, p->sent, sizeof(sent));
	memset (p, 0, sizeof(*p));
	memcpy (p->sent, sent, sizeof(sent));
	p->kept = kept;
	p->carry = carry;
	p->alive = true;
	if (EpisodeBegins ())
		kept = false;
	if (kept && !deathmatch.value)
	{
		p->c = carry;
		if (quakethings && p->c.have & 1u<<Q2W_SHOTGUN && p->c.ammo[Q2A_SHELLS] < 25)
			p->c.ammo[Q2A_SHELLS] = 25;		// its least on a new level
	}
	else
	{
		Fresh (&p->c);
		if (quakethings)
		{	// what Quake begins with, which its levels count on and don't have lying about
			p->c.have |= 1u<<Q2W_SHOTGUN;
			p->c.ammo[Q2A_SHELLS] = 25;
			if (!deathmatch.value)
				p->c.weapon = Q2W_SHOTGUN;
		}
		if (ent->v.armorvalue <= 0)
			ent->v.armortype = 0;
	}
	p->state = W_ACTIVATING;
	p->view = ent->v.view_ofs[2];
	p->pm.viewheight = 22;
	p->nexttick = sv.time;
	p->body.health = ent->v.health;
	p->body.armor = ent->v.armorvalue;
	p->body.model = bodymodels[p->c.weapon];
	p->airtime = sv.time + 12;
	p->drown = 2;
	p->latched = false;
	p->attack = true;		// what they pressed to come back isn't a shot
	if (p->c.weapon == Q2W_RAILGUN)
		SetLoop (ent, "q2:weapons/rg_hum.wav");
}

static void PmTrace (void *context, const float start[3], const float mins[3], const float maxs[3], const float end[3], pmtrace_t *out)
{
	edict_t		*ent = context;
	vec3_t		s, e, lo, hi;
	trace_t		t;
	cquery_t	query;
	ctrace_t	c;

	VectorCopy (start, s);
	VectorCopy (end, e);
	VectorCopy (mins, lo);
	VectorCopy (maxs, hi);
	t = SV_Move (s, lo, hi, e, MOVE_NORMAL, ent);
	out->allsolid = t.allsolid;
	out->startsolid = t.startsolid;
	out->fraction = t.fraction;
	VectorCopy (t.endpos, out->endpos);
	VectorCopy (t.plane.normal, out->normal);
	out->contents = out->surfaceflags = 0;
	out->ent = -1;
	if (t.fraction == 1 && !t.startsolid)
		return;
	out->ent = t.ent ? NUM_FOR_EDICT (t.ent) : 0;
	out->contents = Q2_CONTENTS_SOLID;
	if (out->ent == 0 && !quakethings && SV_Collision ())
	{	// a ladder, or ice.  Quake III's bits for other things are these
		VectorCopy (s, query.start);
		VectorCopy (e, query.end);
		VectorCopy (lo, query.mins);
		VectorCopy (hi, query.maxs);
		query.mask = Collide_Mask (COLLIDE_QUAKE2, CLIP_PLAYER);
		if (Collide_TraceWorld (SV_Collision (), &query, &c))
		{
			out->contents = c.contents;
			out->surfaceflags = c.surfaceflags;
		}
	}
}

static int PmContents (void *context, const float point[3])
{
	int		contents = 0;
	vec3_t	at;

	(void)context;
	if (!quakethings && SV_Collision ())
	{
		Collide_WorldContents (SV_Collision (), point, &contents);
		return contents;
	}
	VectorCopy (point, at);
	switch (SV_PointContents (at))		// numbers, not Quake II's bits
	{
	case CONTENTS_SOLID:	return Q2_CONTENTS_SOLID;
	case CONTENTS_WATER:	return Q2_CONTENTS_WATER;
	case CONTENTS_SLIME:	return Q2_CONTENTS_SLIME;
	case CONTENTS_LAVA:		return Q2_CONTENTS_LAVA;
	default:				return 0;
	}
}

static void Move (edict_t *ent, player_t *p, client_t *cl, qboolean jump)
{
	pmove_t		*pm = &p->pm;
	int			i, j, origin[3], ground;
	edict_t		*touched;
	float		height, gravity = SVP_FieldTime (ent, "gravity");		// the packs' belt, and parts of their levels

	for (i=0 ; i<3 ; i++)
	{
		origin[i] = (int)(ent->v.origin[i] * 8);
		if (origin[i] != pm->origin[i])
			pm->snapinitial = true;		// moved by something else
		pm->origin[i] = origin[i];
		pm->velocity[i] = (int)(ent->v.velocity[i] * 8);
		pm->viewangles[i] = ent->v.v_angle[i];
	}
	pm->frametime = host_frametime;
	pm->forwardmove = cl->cmd.forwardmove;
	pm->sidemove = cl->cmd.sidemove;
	pm->upmove = jump ? 200 : cl->cmd.upmove;
	pm->gravity = sv_gravity.value * (gravity ? gravity : 1);
	pm->context = ent;
	pm->trace = PmTrace;
	pm->pointcontents = PmContents;
	Quake2_Pmove (pm);
	pm->snapinitial = false;

	for (i=0 ; i<3 ; i++)
	{
		ent->v.origin[i] = pm->origin[i] * 0.125;
		ent->v.velocity[i] = pm->velocity[i] * 0.125;
		ent->v.mins[i] = pm->mins[i];
		ent->v.maxs[i] = pm->maxs[i];
		ent->v.size[i] = pm->maxs[i] - pm->mins[i];
	}
	ent->v.waterlevel = pm->waterlevel;
	ent->v.watertype = pm->waterlevel ? Collide_QuakeContents (COLLIDE_QUAKE2, pm->watertype) : CONTENTS_EMPTY;
	ground = pm->groundentity;
	ent->v.flags = (int)ent->v.flags & ~(FL_ONGROUND|FL_WATERJUMP);
	if (ground >= 0)
	{
		ent->v.flags = (int)ent->v.flags | FL_ONGROUND;
		ent->v.groundentity = EDICT_TO_PROG (EDICT_NUM (ground));
	}
	if (pm->jumped && pm->waterlevel == 0)
		SVP_Sound (ent, 2, "q2:player/male/jump1.wav", 1);

	// id's client has a tenth of a second between heights too
	height = 240 * host_frametime;
	if (p->view < pm->viewheight)
		p->view = p->view + height < pm->viewheight ? p->view + height : pm->viewheight;
	else
		p->view = p->view - height > pm->viewheight ? p->view - height : pm->viewheight;

	SV_LinkEdict (ent, true);
	for (i=0 ; i<pm->numtouch ; i++)
	{
		for (j=0 ; j<i && pm->touchents[j] != pm->touchents[i] ; j++)
			;
		touched = EDICT_NUM (pm->touchents[i]);
		if (j == i && !touched->free && touched != ent)
			SV_Impact (touched, ent);
	}
}

static void Hurt (edict_t *ent, int damage, int flags, mod_t mod)
{
	eval_t	*type = GetEdictFieldValue (ent, "deathtype");

	if (type)
		type->string = mod == MOD_FALLING ? SVP_Name ("falling") : 0;
	Damage (ent, sv.edicts, sv.edicts, vec3_origin, NULL, damage, 0, flags, mod);
	if (type && ent->v.health > 0)
		type->string = 0;
}

static void Falling (edict_t *ent, player_t *p)
{
	qboolean	ground = ((int)ent->v.flags & FL_ONGROUND) != 0;
	float		delta;

	if (p->fallspeed < 0 && ent->v.velocity[2] > p->fallspeed && !ground)
		delta = p->fallspeed;
	else if (ground)
		delta = ent->v.velocity[2] - p->fallspeed;
	else
		return;
	delta = delta * delta * 0.0001;
	if (ent->v.waterlevel == 3)
		return;
	if (ent->v.waterlevel == 2)
		delta *= 0.25;
	if (ent->v.waterlevel == 1)
		delta *= 0.5;
	if (delta < 1)
		return;
	if (delta < 15)
	{
		SVP_Sound (ent, 4, va ("q2:player/step%i.wav", 1 + (rand () & 3)), 1);
		return;
	}
	p->fallvalue = delta * 0.5 > 40 ? 40 : delta * 0.5;
	p->falltime = sv.time + FALL_TIME;
	if (delta > 30)
	{
		int		damage = (delta - 30) / 2;

		SVP_Sound (ent, 2, delta >= 55 ? "q2:player/male/fall1.wav" : "q2:player/male/fall2.wav", 1);
		Hurt (ent, damage < 1 ? 1 : damage, 0, MOD_FALLING);
	}
	else
		SVP_Sound (ent, 2, "q2:player/land1.wav", 1);
}

static void WorldEffects (edict_t *ent, player_t *p)
{
	int			level = ent->v.waterlevel, was = p->water;
	qboolean	suit = SVP_FieldTime (ent, "radsuit_finished") > sv.time;

	p->water = level;
	if (!was && level)
	{
		SVP_Sound (ent, 4, ent->v.watertype == CONTENTS_LAVA ? "q2:player/lava_in.wav" : "q2:player/watr_in.wav", 1);
		p->burntime = 0;
	}
	if (was && !level)
		SVP_Sound (ent, 4, "q2:player/watr_out.wav", 1);
	if (was != 3 && level == 3)
		SVP_Sound (ent, 4, "q2:player/watr_un.wav", 1);
	if (was == 3 && level != 3)
	{
		if (p->airtime < sv.time)
			SVP_Sound (ent, 2, "q2:player/gasp1.wav", 1);
		else if (p->airtime < sv.time + 11)
			SVP_Sound (ent, 2, "q2:player/gasp2.wav", 1);
	}
	if (level == 3)
	{
		if (suit || p->breather > sv.time)
		{
			p->airtime = sv.time + 10;
			if (p->breathtime <= sv.time || p->breathtime > sv.time + 2.5)
			{
				SVP_Sound (ent, 0, p->breath ? "q2:player/u_breath2.wav" : "q2:player/u_breath1.wav", 1);
				p->breath = !p->breath;
				p->breathtime = sv.time + 2.5;
			}
		}
		if (p->airtime < sv.time && p->drowntime < sv.time)
		{
			p->drowntime = sv.time + 1;
			p->drown = p->drown + 2 > 15 ? 15 : p->drown + 2;
			if (ent->v.health <= p->drown)
				SVP_Sound (ent, 2, "q2:player/drown1.wav", 1);
			else
				SVP_Sound (ent, 2, rand () & 1 ? "q2:player/male/gurp1.wav" : "q2:player/male/gurp2.wav", 1);
			Hurt (ent, p->drown, DAMAGE_NO_ARMOR, MOD_WATER);
		}
	}
	else
	{
		p->airtime = sv.time + 12;
		p->drown = 2;
	}
	if (ent->v.health <= 0 || !level)
		return;
	if (ent->v.watertype == CONTENTS_LAVA)
	{
		if (p->burntime <= sv.time && SVP_FieldTime (ent, "invincible_finished") < sv.time)
		{
			SVP_Sound (ent, 2, rand () & 1 ? "q2:player/burn1.wav" : "q2:player/burn2.wav", 1);
			p->burntime = sv.time + 1;
		}
		Hurt (ent, (suit ? 1 : 3) * level, 0, MOD_LAVA);
	}
	else if (ent->v.watertype == CONTENTS_SLIME && !suit)
		Hurt (ent, level, 0, MOD_SLIME);
}

static void Footsteps (edict_t *ent, player_t *p)
{
	float	speed = sqrt (ent->v.velocity[0]*ent->v.velocity[0] + ent->v.velocity[1]*ent->v.velocity[1]);
	int		was = (int)p->bobtime;

	if (speed < 5)
		p->bobtime = 0;
	else if ((int)ent->v.flags & FL_ONGROUND)
	{
		p->bobtime += speed > 210 ? 0.25 : speed > 100 ? 0.125 : 0.0625;
		if ((int)p->bobtime != was && speed > 225)
			SVP_Sound (ent, 4, va ("q2:player/step%i.wav", 1 + (rand () & 3)), 1);
	}
}

static void SetField (edict_t *ent, char *field, float value)
{
	eval_t	*v = GetEdictFieldValue (ent, field);

	if (v)
		v->_float = value;
}

// What they have, as Quake would have it
static void Mirror (edict_t *ent, player_t *p)
{
	static const int	guns = IT_SHOTGUN|IT_SUPER_SHOTGUN|IT_NAILGUN|IT_SUPER_NAILGUN|IT_GRENADE_LAUNCHER|IT_ROCKET_LAUNCHER|IT_LIGHTNING;
	static const int	quakes = IT_AXE|IT_SHELLS|IT_NAILS|IT_ROCKETS|IT_CELLS|IT_ARMOR1|IT_ARMOR2|IT_ARMOR3;
	// those are other bits in Dissolution of Eternity, whose armor is told by its worth alone
	static const int	rogues = RIT_AXE|RIT_SHELLS|RIT_NAILS|RIT_ROCKETS|RIT_CELLS|RIT_ARMOR1|RIT_ARMOR2|RIT_ARMOR3
		|RIT_LAVA_NAILGUN|RIT_LAVA_SUPER_NAILGUN|RIT_MULTI_GRENADE|RIT_MULTI_ROCKET|RIT_PLASMA_GUN;
	carried_t	*c = &p->c;
	int			w, kind = ArmorKind (ent), items = (int)ent->v.items & ~(guns | (rogue ? rogues : quakes));
	q2ammo_t	ammo = weapons[c->weapon].ammo;
	double		left, back;

	if (hipnotic)
		items &= ~(HIT_LASER_CANNON|HIT_PROXIMITY_GUN|HIT_MJOLNIR);
	for (w=1 ; w<NUM_Q2WEAPONS ; w++)
		if (c->have & 1u<<w)
			items |= QuakeGun (w, false);
	if (c->ammo[Q2A_GRENADES])
		items |= IT_GRENADE_LAUNCHER;
	if (kind && !rogue)
		items |= IT_ARMOR1 << (kind - 1);
	ent->v.items = items;
	ent->v.ammo_shells = c->ammo[Q2A_SHELLS];
	ent->v.ammo_nails = c->ammo[Q2A_BULLETS];
	ent->v.ammo_rockets = c->ammo[Q2A_ROCKETS] + c->ammo[Q2A_GRENADES];
	ent->v.ammo_cells = c->ammo[Q2A_CELLS];
	if (rogue)
	{	// it keeps them here, and shows those
		SetField (ent, "ammo_shells1", ent->v.ammo_shells);
		SetField (ent, "ammo_nails1", ent->v.ammo_nails);
		SetField (ent, "ammo_rockets1", ent->v.ammo_rockets);
		SetField (ent, "ammo_cells1", ent->v.ammo_cells);
		SetField (ent, "ammo_lava_nails", 0);
		SetField (ent, "ammo_multi_rockets", 0);
		SetField (ent, "ammo_plasma", 0);
	}
	ent->v.currentammo = c->ammo[ammo];
	ent->v.weapon = QuakeGun (c->weapon, true);
	ent->v.weaponmodel = SVP_Name (SVP_LoadedIndex (sv.model_precache, MAX_MODELS, weapons[c->weapon].model) ? weapons[c->weapon].model : "");
	ent->v.weaponframe = p->gunframe;

	left = (p->falltime - sv.time) / FALL_TIME;
	if (left < 0)
		left = 0;
	ent->v.view_ofs[0] = ent->v.view_ofs[1] = 0;
	ent->v.view_ofs[2] = p->view - left * p->fallvalue * 0.4;
	if (ent->v.view_ofs[2] < -22)
		ent->v.view_ofs[2] = -22;
	back = (p->recoiltime - sv.time) / DAMAGE_TIME;
	if (back < 0)
		back = 0;
	ent->v.punchangle[0] = rint (p->kick[0] + left * p->fallvalue + back * p->recoil[0]);
	ent->v.punchangle[1] = rint (p->kick[1]);
	ent->v.punchangle[2] = rint (p->kick[2] + back * p->recoil[1]);
}

static qboolean WeaponTick (edict_t *ent, player_t *p, qboolean attack)
{
	if (attack && !p->attack)
		p->latched = true;
	p->attack = attack != 0;
	if (p->latched && !p->thunk)
	{
		p->thunk = true;
		ThinkWeapon (ent, p);
	}
	if (sv.time >= p->nexttick)
	{
		p->nexttick += TICK;
		if (p->nexttick <= sv.time)
			p->nexttick = sv.time + TICK;
		p->kick[0] = p->kick[1] = p->kick[2] = 0;
		if (!p->thunk)
			ThinkWeapon (ent, p);
		p->thunk = false;
		p->latched = false;
		return true;
	}
	return false;
}

static void WeaponSounds (edict_t *ent, player_t *p)
{
	int i;

	for (i=0 ; i<4 ; i++)
		if (p->late[i].name && p->late[i].time <= sv.time)
		{
			SVP_Sound (ent, 5, p->late[i].name, p->silenced ? 0.2f : 1);
			p->late[i].name = NULL;
		}
}

int SV_Q2WeaponAmmo (edict_t *ent, int weapon)
{
	const carried_t *c = &PlayerOf (ent)->c;
	int ammo = c->ammo[weapons[weapon].ammo];

	if (weapon != Q2W_GRENADES && !(c->have & (1u << weapon)))
		return 0;
	if (!weapons[weapon].uses)
		return -1;
	return ammo >= weapons[weapon].uses ? ammo : 0;
}

int SV_Q2ExtraWeapon (edict_t *ent, int weapon, int ammo)
{
	player_t *p = &extra[NUM_FOR_EDICT (ent) - 1];
	int kind = weapons[weapon].ammo;

	if (!weapon)
	{
		SetLoop (ent, NULL);
		memset (p, 0, sizeof(*p));
		return 0;
	}
	if (!p->c.weapon)
	{
		p->newweapon = weapon;
		ChangeWeapon (ent, p);
	}
	p->pm.viewheight = ent->v.view_ofs[2];
	p->c.ammo[kind] = ammo < 0 ? 200 : ammo;
	WeaponTick (ent, p, ent->v.button0 != 0);
	WeaponSounds (ent, p);
	ent->v.weaponmodel = SVP_Name (SVP_LoadedIndex (sv.model_precache, MAX_MODELS, weapons[weapon].model) ? weapons[weapon].model : "");
	ent->v.weaponframe = p->gunframe;
	return ammo < 0 ? -1 : p->c.ammo[kind] >= weapons[weapon].uses ? p->c.ammo[kind] : 0;
}

qboolean SV_Q2ClientPhysics (edict_t *ent)
{
	int			num = NUM_FOR_EDICT (ent);
	client_t	*cl = &svs.clients[num - 1];
	player_t	*p = &players[num - 1];
	eval_t		*jumpflag;
	float		attack, jump, impulse, level;

	if (loadedmap)
	{
		if (!SV_Q2Plays (ent))
			return true;			// a loaded game waits for its player
		ApplySave (ent, p);			// however they move: they may be flying
	}
	if (!SV_Q2Plays (ent) || ent->v.movetype != MOVETYPE_WALK || ent->v.health <= 0 || ent->v.deadflag)
	{
		if (SV_Q2Plays (ent) && ent->v.health <= 0)
			RunDeadBody (p);
		if (Gameplay_Runs (GAMEPLAY_QUAKE2) && p->alive && (ent->v.health <= 0 || !SV_Q2Plays (ent)))
			p->alive = false;
		if (Gameplay_Runs (GAMEPLAY_QUAKE2) && !extra[num-1].c.weapon)
			SetLoop (ent, NULL);
		if (SV_Q2Plays (ent) && ent->v.impulse > 0 && ent->v.impulse <= Q2IMP_LAST)
			ent->v.impulse = 0;			// QuakeC knows other weapons by them
		return false;
	}
	if (!p->alive || p->fresh)
		BeginLife (ent, p);
	else if (hipnotic)
		Robbed (ent, p);

	// QuakeC looks after the rest of them, and thinks they're standing still on dry land
	attack = ent->v.button0;
	jump = ent->v.button2;
	impulse = ent->v.impulse;
	level = ent->v.waterlevel;
	ent->v.button0 = ent->v.button2 = ent->v.waterlevel = 0;
	ent->v.impulse = impulse > Q2IMP_LAST ? impulse : 0;
	pr_global_struct->time = sv.time;
	pr_global_struct->self = EDICT_TO_PROG (ent);
	PR_ExecuteProgram (pr_global_struct->PlayerPreThink);
	ent->v.waterlevel = level;
	if (ent->v.movetype == MOVETYPE_WALK && ent->v.health > 0 && SV_RunThink (ent) && !p->fresh)
	{
		SV_CheckVelocity (ent);
		SV_CheckStuck (ent);
		Move (ent, p, cl, jump != 0);
	}
	jumpflag = GetEdictFieldValue (ent, "jump_flag");
	if (jumpflag)
		jumpflag->_float = 0;
	pr_global_struct->time = sv.time;
	pr_global_struct->self = EDICT_TO_PROG (ent);
	PR_ExecuteProgram (pr_global_struct->PlayerPostThink);
	if (ent->v.movetype != MOVETYPE_WALK || ent->v.health <= 0 || p->fresh)
	{
		ent->v.button0 = attack;
		ent->v.button2 = jump;
		return true;
	}

	if (impulse && Impulse (ent, p, (int)impulse))
		ent->v.impulse = 0;
	if (WeaponTick (ent, p, attack != 0))
	{
		if (ent->v.health > 0)
			WorldEffects (ent, p);
		if (ent->v.health > 0)
			Falling (ent, p);
		if (ent->v.health > 0)
			Footsteps (ent, p);
		if (ent->v.health > 0)
			RunBody (ent, p);
		if (p->c.power && !p->c.ammo[Q2A_CELLS])
		{
			p->c.power = false;
			SVP_Sound (ent, 3, "q2:misc/power2.wav", 1);
		}
		if (p->breather - sv.time <= 3 && p->breather - sv.time > 3 - TICK)
			SVP_Sound (ent, 3, "q2:items/airout.wav", 1);
		p->fallspeed = ent->v.velocity[2];
	}
	WeaponSounds (ent, p);
	ent->v.button0 = attack;
	ent->v.button2 = jump;
	if (ent->v.health > 0)
		Mirror (ent, p);
	return true;
}

void SV_Q2Frame (void)
{
	if (!Gameplay_Weapons (GAMEPLAY_QUAKE2) || sv.state != ss_active)
		return;
	RunMissiles ();
	if (Gameplay_Runs (GAMEPLAY_QUAKE2))
		RunMega ();
}

void SV_Q2SendStats (client_t *client, qboolean all)
{
	static char	*const timers[3] = {"super_damage_finished", "invincible_finished", "radsuit_finished"};
	edict_t		*ent = client->edict;
	player_t	*p;
	int			i, now[NUM_Q2STATS];

	if (!Gameplay_Runs (GAMEPLAY_QUAKE2))
		return;
	p = PlayerOf (ent);
	memset (now, 0, sizeof(now));
	if (SV_Q2Plays (ent) || (all && Gameplay_Of (ent) == GAMEPLAY_QUAKE2))
	{
		now[0] = 1;
		now[STAT_Q2AMMOKIND - STAT_Q2FIRST] = weapons[p->c.weapon].ammo;
		now[STAT_Q2AMMO - STAT_Q2FIRST] = p->c.ammo[weapons[p->c.weapon].ammo];
		now[STAT_Q2ARMOR - STAT_Q2FIRST] = ArmorKind (ent) | (p->c.power ? 4 : 0);
		now[STAT_Q2CELLS - STAT_Q2FIRST] = p->c.ammo[Q2A_CELLS];
		now[STAT_Q2SELECTED - STAT_Q2FIRST] = p->c.selected;
		if (p->pickuptime > sv.time)
			now[STAT_Q2PICKUP - STAT_Q2FIRST] = p->pickup;
		for (i=0 ; i<4 ; i++)
		{
			float	left = (i < 3 ? SVP_FieldTime (ent, timers[i]) : p->breather) - sv.time;

			if (left > 0)
			{
				now[STAT_Q2TIMER - STAT_Q2FIRST] = i + 1;
				now[STAT_Q2SECONDS - STAT_Q2FIRST] = (int)left;
				break;
			}
		}
	}
	for (i=0 ; i<NUM_Q2STATS ; i++)
		if (all || now[i] != p->sent[i])
		{
			MSG_WriteByte (&client->message, svc_updatestat);
			MSG_WriteByte (&client->message, STAT_Q2FIRST + i);
			MSG_WriteLong (&client->message, now[i]);
			p->sent[i] = now[i];
		}
}

/*
==============================================================================

COMING AND GOING

==============================================================================
*/

void SV_Q2NewMap (void)
{
	int		i;
	game_t	game;

	MapSource_Split (sv.name, &game);
	quakethings = game != GAME_QUAKE2;
	SVP_NewMap ();
	memset (extra, 0, sizeof(extra));
	memset (missiles, 0, sizeof(missiles));
	memset (itemof, 0, sizeof(itemof));
	memset (mega, 0, sizeof(mega));
	memset (&obituary, 0, sizeof(obituary));
	memset (&hurting, 0, sizeof(hurting));
	memset (queued, 0, sizeof(queued));
	memset (bodymodels, 0, sizeof(bodymodels));
	quakebody = 0;
	if (loadedmap)
		SV_Q2DropSave ();		// one that was never begun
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
	f_shot = SVP_Function ("player_shot1");
	f_rocket = SVP_Function ("player_rocket1");
	f_targets = SVP_Function ("SUB_UseTargets");
	f_backpack = SVP_Function ("BackpackTouch");
}

void SV_Q2Precache (void)
{
	static char	*const models[] = {"q2:models/objects/rocket/tris.md2", "q2:models/objects/grenade/tris.md2",
		"q2:models/objects/grenade2/tris.md2", "q2:models/objects/laser/tris.md2",
		"q2:sprites/s_bfg1.sp2", "q2:sprites/s_bfg2.sp2", "q2:sprites/s_bfg3.sp2"};
	static char	*const sounds[] = {
		"q2:weapons/bfg__f1y.wav", "q2:weapons/bfg__l1a.wav", "q2:weapons/bfg__x1b.wav",
		"q2:items/damage.wav", "q2:items/damage2.wav", "q2:items/protect.wav", "q2:items/protect2.wav", "q2:items/protect4.wav",
		"q2:items/airout.wav", "q2:misc/power1.wav", "q2:misc/power2.wav", "q2:player/u_breath1.wav", "q2:player/u_breath2.wav",
		"q2:weapons/blastf1a.wav", "q2:weapons/hyprbf1a.wav", "q2:weapons/hyprbl1a.wav", "q2:weapons/hyprbd1a.wav",
		"q2:weapons/machgf1b.wav", "q2:weapons/machgf2b.wav", "q2:weapons/machgf3b.wav", "q2:weapons/machgf4b.wav", "q2:weapons/machgf5b.wav",
		"q2:weapons/shotgf1b.wav", "q2:weapons/shotgr1b.wav", "q2:weapons/sshotf1b.wav",
		"q2:weapons/chngnu1a.wav", "q2:weapons/chngnl1a.wav", "q2:weapons/chngnd1a.wav",
		"q2:weapons/railgf1a.wav", "q2:weapons/rg_hum.wav", "q2:weapons/rocklf1a.wav", "q2:weapons/rocklr1b.wav", "q2:weapons/rocklx1a.wav",
		"q2:weapons/grenlf1a.wav", "q2:weapons/grenlr1b.wav", "q2:weapons/grenlb1b.wav", "q2:weapons/grenlx1a.wav",
		"q2:weapons/hgrena1b.wav", "q2:weapons/hgrenc1b.wav", "q2:weapons/hgrent1a.wav", "q2:weapons/hgrenb1a.wav", "q2:weapons/hgrenb2a.wav",
		"q2:weapons/noammo.wav", "q2:weapons/lashit.wav", "q2:items/damage3.wav",
		"q2:player/step1.wav", "q2:player/step2.wav", "q2:player/step3.wav", "q2:player/step4.wav", "q2:player/land1.wav",
		"q2:player/lava_in.wav", "q2:player/watr_in.wav", "q2:player/watr_out.wav", "q2:player/watr_un.wav",
		"q2:player/gasp1.wav", "q2:player/gasp2.wav", "q2:player/drown1.wav", "q2:player/burn1.wav", "q2:player/burn2.wav",
		"q2:player/male/jump1.wav", "q2:player/male/fall1.wav", "q2:player/male/fall2.wav",
		"q2:player/male/gurp1.wav", "q2:player/male/gurp2.wav",
		"q2:player/male/pain25_1.wav", "q2:player/male/pain25_2.wav", "q2:player/male/pain50_1.wav", "q2:player/male/pain50_2.wav",
		"q2:player/male/pain75_1.wav", "q2:player/male/pain75_2.wav", "q2:player/male/pain100_1.wav", "q2:player/male/pain100_2.wav",
		"q2:player/male/death1.wav", "q2:player/male/death2.wav", "q2:player/male/death3.wav", "q2:player/male/death4.wav",
	};
	int		i;

	if (!Gameplay_Weapons (GAMEPLAY_QUAKE2))
		return;
	for (i=1 ; i<NUM_Q2WEAPONS ; i++)
		SVP_Precache (sv.model_precache, MAX_MODELS, weapons[i].model);
	for (i=0 ; i<(int)(sizeof(models)/sizeof(models[0])) ; i++)
		if (Mod_ForName (models[i], false))
			SVP_Precache (sv.model_precache, MAX_MODELS, models[i]);
	SVP_Precache (sv.model_precache, MAX_MODELS, "progs/player.mdl");
	quakebody = SVP_LoadedIndex (sv.model_precache, MAX_MODELS, "progs/player.mdl");
	for (i=1 ; i<NUM_Q2WEAPONS ; i++)
		if (Mod_ForName (bodies[i], false))
		{
			SVP_Precache (sv.model_precache, MAX_MODELS, bodies[i]);
			bodymodels[i] = SVP_LoadedIndex (sv.model_precache, MAX_MODELS, bodies[i]);
		}
	for (i=0 ; i<(int)(sizeof(sounds)/sizeof(sounds[0])) ; i++)
		SVP_Precache (sv.sound_precache, MAX_SOUNDS, sounds[i]);
	for (i=0 ; i<num_q2items ; i++)
		SVP_Precache (sv.sound_precache, MAX_SOUNDS, q2_items[i].sound);
}

void SV_Q2Spawned (edict_t *ent)
{
	int		num = NUM_FOR_EDICT (ent);

	if (num >= 1 && num <= svs.maxclients)
		players[num - 1].fresh = true;
}

void SV_Q2Connected (int clientnum)
{
	memset (&players[clientnum], 0, sizeof(players[clientnum]));
}

void SV_Q2Leaving (void)
{
	int		i;

	for (i=0 ; i<svs.maxclients ; i++)
	{
		player_t		*p = &players[i];
		const player_t	*now = loadedmap && !i ? &loaded->p : p;	// a loaded one may not be back yet

		p->kept = svs.clients[i].active && Gameplay_Of (svs.clients[i].edict) == GAMEPLAY_QUAKE2
			&& now->alive && svs.clients[i].edict->v.health > 0;
		p->carry = now->c;
	}
}

// QuakeC's own noises for them.  None is NULL: it's been made already, or isn't one of Quake II's.
char *SV_Q2Sound (edict_t *ent, char *sample)
{
	static char	*const pains[4][2] = {{"q2:player/male/pain25_1.wav", "q2:player/male/pain25_2.wav"},
		{"q2:player/male/pain50_1.wav", "q2:player/male/pain50_2.wav"}, {"q2:player/male/pain75_1.wav", "q2:player/male/pain75_2.wav"},
		{"q2:player/male/pain100_1.wav", "q2:player/male/pain100_2.wav"}};
	static char	*const deaths[4] = {"q2:player/male/death1.wav", "q2:player/male/death2.wav", "q2:player/male/death3.wav", "q2:player/male/death4.wav"};
	static char	*const powerups[][2] = {{"items/damage2.wav", "q2:items/damage2.wav"}, {"items/protect2.wav", "q2:items/protect2.wav"},
		{"items/protect3.wav", "q2:items/protect4.wav"}, {"items/suit2.wav", "q2:items/airout.wav"}};
	char	*to = NULL;
	int		level;

	if (!SV_Q2Plays (ent))
		return sample;
	for (level=0 ; level<(int)(sizeof(powerups)/sizeof(powerups[0])) ; level++)
		if (!strcmp (sample, powerups[level][0]) && SVP_LoadedIndex (sv.sound_precache, MAX_SOUNDS, powerups[level][1]))
			return powerups[level][1];
	if (strncmp (sample, "player/", 7))
		return sample;
	if (!strncmp (sample + 7, "pain", 4) || !strncmp (sample + 7, "axhit", 5))
	{
		level = ent->v.health < 25 ? 0 : ent->v.health < 50 ? 1 : ent->v.health < 75 ? 2 : 3;
		to = pains[level][rand () & 1];
	}
	else if (!strncmp (sample + 7, "death", 5) || !strncmp (sample + 7, "h2odeath", 8))
		to = deaths[rand () & 3];
	return to && SVP_LoadedIndex (sv.sound_precache, MAX_SOUNDS, to) ? to : sample;
}

// The bots know what Quake's sounds mean
const char *SV_Q2HeardAs (const char *sample)
{
	static const char	*const same[][2] =
	{
		{"q2:misc/w_pkup.wav", "weapons/pkup.wav"}, {"q2:misc/am_pkup.wav", "weapons/lock4.wav"},
		{"q2:misc/ar1_pkup.wav", "items/armor1.wav"}, {"q2:misc/ar2_pkup.wav", "items/armor1.wav"},
		{"q2:items/s_health.wav", "items/health1.wav"}, {"q2:items/n_health.wav", "items/health1.wav"},
		{"q2:items/l_health.wav", "items/health1.wav"}, {"q2:items/m_health.wav", "items/r_item2.wav"},
	};
	int		i;

	if (!Q2_NAME (sample))
		return sample;
	for (i=0 ; i<(int)(sizeof(same)/sizeof(same[0])) ; i++)
		if (!strcmp (sample, same[i][0]))
			return same[i][1];
	return sample + 3;
}

qboolean SV_Q2Give (edict_t *ent, const char *what, int count)
{
	player_t	*p;
	int			i;

	if (!SV_Q2Plays (ent) || !PlayerOf (ent)->alive)
		return false;
	p = PlayerOf (ent);
	if (count < 0)
		count = 0;
	if (count > 999)
		count = 999;
	if (what[0] >= '1' && what[0] <= '9')
		p->c.have |= 1u << (what[0] - '0');
	else switch (what[0])
	{
	case '0': p->c.have |= 1u<<Q2W_BFG; break;
	case 'p':
		for (i=1 ; i<NUM_Q2HELD ; i++)
			if (!p->c.held[i])
				p->c.held[i] = 1;
		if (!p->c.selected)
			p->c.selected = Q2H_QUAD;
		break;
	case 's': p->c.ammo[Q2A_SHELLS] = count; break;
	case 'n':
	case 'b': p->c.ammo[Q2A_BULLETS] = count; break;
	case 'r': p->c.ammo[Q2A_ROCKETS] = count; break;
	case 'g': p->c.ammo[Q2A_GRENADES] = count; break;
	case 'c': p->c.ammo[Q2A_CELLS] = count; break;
	case 'l': p->c.ammo[Q2A_SLUGS] = count; break;
	case 'a':
		for (i=1 ; i<NUM_Q2WEAPONS-1 ; i++)
			p->c.have |= 1u<<i;
		for (i=1 ; i<NUM_Q2AMMO ; i++)
			p->c.ammo[i] = p->c.max[i];
		break;
	default:
		return false;
	}
	return true;
}

void SV_Q2Describe (void)
{
	player_t	*p;
	int			i;

	if (!Gameplay_Runs (GAMEPLAY_QUAKE2) || !sv.active)
		return;
	for (i=0, p=players ; i<svs.maxclients ; i++, p++)
		if (svs.clients[i].active && svs.clients[i].bot && p->alive)
			Con_Printf ("%s: %s\n", svs.clients[i].name, weapons[p->c.weapon].name);
	p = &players[0];
	if (!p->alive)
		return;
	Con_Printf ("Weapon: %s\nAmmo:", weapons[p->c.weapon].name);
	for (i=1 ; i<NUM_Q2AMMO ; i++)
		Con_Printf (" %i %s", p->c.ammo[i], ammonames[i]);
	Con_Printf ("\nHeld:");
	for (i=1 ; i<NUM_Q2HELD ; i++)
		if (p->c.held[i])
			Con_Printf (" %i %s,", p->c.held[i], heldnames[i]);
	Con_Printf (" power armor %s\nActive:", p->c.power ? "on" : "off");
	if (HasQuad (svs.clients[0].edict))
		Con_Printf (" Quad Damage %i", (int)(SVP_FieldTime (svs.clients[0].edict, "super_damage_finished") - sv.time));
	if (p->breather > sv.time)
		Con_Printf (" Rebreather %i", (int)(p->breather - sv.time));
	Con_Printf (" silenced shots %i\n", p->silenced);
}

// debugmode's
qboolean SV_Q2Loadout (edict_t *ent)
{
	return SV_Q2Give (ent, "all", 0);
}

/*
==============================================================================

SAVED GAMES

QuakeC's fields are saved with its edicts.  This is the rest: what's kept
here for the player, and for the edicts that are Quake II's.  All of it goes
by name, so a build that numbers its weapons or its models otherwise can
still load it.

==============================================================================
*/

#define	SAVE_FORMAT		1

typedef enum {S_INT, S_FLOAT, S_DOUBLE} savetype_t;

#define	FIELD(type, name)	{#name, type, offsetof (player_t, name)}
static const struct {const char *name; savetype_t type; size_t at;} fields[] =
{
	FIELD (S_INT, alive), FIELD (S_INT, kept), FIELD (S_INT, state), FIELD (S_INT, gunframe), FIELD (S_INT, attack),
	FIELD (S_INT, latched), FIELD (S_INT, thunk), FIELD (S_DOUBLE, grenadetime), FIELD (S_INT, blewup), FIELD (S_INT, mgshots),
	FIELD (S_INT, silenced), FIELD (S_DOUBLE, nextnoammo), FIELD (S_DOUBLE, nextbody),
	FIELD (S_DOUBLE, falltime), FIELD (S_FLOAT, fallvalue), FIELD (S_FLOAT, fallspeed), FIELD (S_DOUBLE, nexttick),
	FIELD (S_INT, pm.pm_flags), FIELD (S_INT, pm.pm_time), FIELD (S_FLOAT, pm.pm_left), FIELD (S_FLOAT, pm.viewheight),
	FIELD (S_FLOAT, view), FIELD (S_INT, water), FIELD (S_DOUBLE, airtime), FIELD (S_DOUBLE, drowntime),
	FIELD (S_DOUBLE, burntime), FIELD (S_INT, drown), FIELD (S_FLOAT, bobtime), FIELD (S_DOUBLE, breather),
	FIELD (S_DOUBLE, breathtime), FIELD (S_INT, breath),
};
#undef FIELD
#define	NUM_FIELDS	((int)(sizeof(fields) / sizeof(fields[0])))

static const char	*const modnames[NUM_MODS] = {"none", "blaster", "shotgun", "sshotgun", "machinegun", "chaingun", "grenade",
	"g_splash", "rocket", "r_splash", "hyperblaster", "railgun", "handgrenade", "hg_splash", "held_grenade",
	"bfg_laser", "bfg_blast", "bfg_effect", "water", "slime", "lava", "falling"};
static const char	*const heldkeys[NUM_Q2HELD] = {"none", "quad", "invulnerability", "enviro", "breather", "silencer", "screen", "shield"};
static const char	*const weaponkeys[NUM_Q2WEAPONS] = {"none", "blaster", "shotgun", "supershotgun", "machinegun", "chaingun",
	"grenadelauncher", "rocketlauncher", "hyperblaster", "railgun", "bfg", "grenades"};

static int Named (const char *const *list, int num, const char *name)
{
	int		i;

	for (i=0 ; i<num ; i++)
		if (!strcmp (list[i], name))
			return i;
	return -1;
}

static void WriteCarried (FILE *f, const char *whose, const carried_t *c)
{
	int		i;

	for (i=1 ; i<NUM_Q2WEAPONS ; i++)
		if (c->have & 1u<<i)
			fprintf (f, "%s gun %s\n", whose, weaponkeys[i]);
	for (i=1 ; i<NUM_Q2AMMO ; i++)
		fprintf (f, "%s ammo %s %i %i\n", whose, ammonames[i], c->ammo[i], c->max[i]);
	for (i=1 ; i<NUM_Q2HELD ; i++)
		if (c->held[i])
			fprintf (f, "%s held %s %i\n", whose, heldkeys[i], c->held[i]);
	fprintf (f, "%s weapon %s\n", whose, weaponkeys[c->weapon]);
	fprintf (f, "%s selected %s\n", whose, heldkeys[c->selected]);
	fprintf (f, "%s power %i\n", whose, c->power);
}

void SV_Q2WriteSave (FILE *f)
{
	const player_t	*p = loadedmap ? &loaded->p : &players[0];	// one just loaded may not be back yet
	const char		*loop = loadedmap ? loaded->loop : p->loop;
	int				i;

	fprintf (f, "quake2 %i\n", SAVE_FORMAT);
	for (i=0 ; i<NUM_FIELDS ; i++)
	{
		const byte	*at = (const byte *)p + fields[i].at;

		if (fields[i].type == S_INT)
			fprintf (f, "field %s %i\n", fields[i].name, *(const int *)at);
		else
			fprintf (f, "field %s %.17g\n", fields[i].name, fields[i].type == S_FLOAT ? *(const float *)at : *(const double *)at);
	}
	WriteCarried (f, "has", &p->c);
	if (p->kept)
		WriteCarried (f, "carry", &p->carry);
	if (p->newweapon)
		fprintf (f, "next %s\n", weaponkeys[p->newweapon]);
	if (loop && loop[0])
		fprintf (f, "loop %s\n", loop);
	for (i=1 ; i<MAX_MODELS && sv.model_precache[i] ; i++)
		fprintf (f, "model %i %s\n", i, sv.model_precache[i]);
	for (i=svs.maxclients+1 ; i<sv.num_edicts ; i++)
	{
		const missile_t	*m = &missiles[i];

		if (EDICT_NUM (i)->free)
			continue;
		if (itemof[i])
			fprintf (f, "item %i %s\n", i, q2_items[itemof[i] - 1].classname);
		if (mega[i].owner)
			fprintf (f, "mega %i %i %.17g\n", i, NUM_FOR_EDICT (mega[i].owner), mega[i].next);
		if (m->hit != MOD_NONE)
			fprintf (f, "missile %i %s %s %i %i %.9g %.17g %i %i %.17g\n", i, modnames[m->hit], modnames[m->splash],
				m->damage, m->splashdamage, m->radius, m->die, m->explodes, m->frame, m->next);
	}
	fprintf (f, "endquake2\n");
}

void SV_Q2DropSave (void)
{
	if (loaded)
		free (loaded->models);
	free (loaded);
	loaded = NULL;
	loadedmap = false;
}

static qboolean ReadCarried (const char *line, carried_t *c)
{
	char	what[16], name[32];
	int		i, count = 0, max = 0, got = sscanf (line, "%*s %15s %31s %i %i", what, name, &count, &max);

	if (got < 2)
		return false;
	if (!strcmp (what, "power"))
	{
		c->power = atoi (name) != 0;
		return true;
	}
	if (!strcmp (what, "ammo"))
	{
		i = Named (ammonames, NUM_Q2AMMO, name);
		if (i < 1 || got != 4 || count < 0 || count > 9999 || max < 0 || max > 9999)
			return false;
		c->ammo[i] = count;
		c->max[i] = max;
		return true;
	}
	if (!strcmp (what, "held") || !strcmp (what, "selected"))
	{
		i = Named (heldkeys, NUM_Q2HELD, name);
		if (i < 0)
			return false;
		if (what[0] == 's')
			c->selected = i;
		else if (i < 1 || got != 3 || count < 0 || count > 9999)
			return false;
		else
			c->held[i] = count;
		return true;
	}
	i = Named (weaponkeys, NUM_Q2WEAPONS, name);
	if (i < 0 || (!i && strcmp (what, "weapon")))
		return false;
	if (!strcmp (what, "gun"))
		c->have |= 1u<<i;
	else if (!strcmp (what, "weapon"))
		c->weapon = i;
	else
		return false;
	return true;
}

static qboolean ReadField (const char *line, player_t *p, int *seen)
{
	char	name[32];
	double	value;
	int		i;

	if (sscanf (line, "%*s %31s %lf", name, &value) != 2 || !(fabs (value) < 1e9))
		return false;
	for (i=0 ; i<NUM_FIELDS ; i++)
		if (!strcmp (fields[i].name, name))
		{
			byte	*at = (byte *)p + fields[i].at;

			if (fields[i].type == S_INT)
				*(int *)at = (int)value;
			else if (fields[i].type == S_FLOAT)
				*(float *)at = value;
			else
				*(double *)at = value;
			(*seen)++;
			return true;
		}
	return false;
}

static qboolean ReadLine (const char *line, int *seen)
{
	char		word[16], name[MAX_QPATH], other[32];
	missile_t	m;
	double		next;
	int			i, num, owner;

	if (sscanf (line, "%15s", word) != 1)
		return false;
	if (!strcmp (word, "field"))
		return ReadField (line, &loaded->p, seen);
	if (!strcmp (word, "has"))
		return ReadCarried (line, &loaded->p.c);
	if (!strcmp (word, "carry"))
		return ReadCarried (line, &loaded->p.carry);
	if (!strcmp (word, "next"))
	{
		if (sscanf (line, "%*s %63s", name) != 1 || (i = Named (weaponkeys, NUM_Q2WEAPONS, name)) < 1)
			return false;
		loaded->p.newweapon = i;
		return true;
	}
	if (!strcmp (word, "loop"))
		return sscanf (line, "%*s %63s", loaded->loop) == 1;
	if (sscanf (line, "%*s %i", &num) != 1 || num < 1)
		return false;
	if (!strcmp (word, "model"))
		return num < MAX_MODELS && sscanf (line, "%*s %*i %63s", loaded->models[num]) == 1;
	if (num <= 1 || num >= MAX_EDICTS)
		return false;
	if (!strcmp (word, "item"))
	{
		if (sscanf (line, "%*s %*i %63s", name) != 1)
			return false;
		for (i=0 ; i<num_q2items ; i++)
			if (!strcmp (q2_items[i].classname, name))
				loaded->itemof[num] = i + 1;
		return loaded->itemof[num] != 0;
	}
	if (!strcmp (word, "mega"))
	{
		if (sscanf (line, "%*s %*i %i %lf", &owner, &next) != 2 || owner != 1 || !(fabs (next) < 1e9))
			return false;
		loaded->mega[num].owner = owner;
		loaded->mega[num].next = next;
		return true;
	}
	if (!strcmp (word, "missile"))
	{
		memset (&m, 0, sizeof(m));
		if (sscanf (line, "%*s %*i %63s %31s %i %i %f %lf %i %i %lf", name, other, &m.damage, &m.splashdamage, &m.radius,
			&m.die, (int *)&m.explodes, &m.frame, &m.next) != 9)
			return false;
		i = Named (modnames, NUM_MODS, name);
		owner = Named (modnames, NUM_MODS, other);
		if (i < 1 || owner < 0 || m.frame < 0 || m.frame > 5 || !(fabsf (m.radius) < 1e6) || !(fabs (m.die) < 1e9) || !(fabs (m.next) < 1e9))
			return false;
		m.hit = i;
		m.splash = owner;
		loaded->missiles[num] = m;
		return true;
	}
	return false;
}

qboolean SV_Q2ReadSave (FILE *f, char *why, int size)
{
	char		line[256];
	player_t	*p;
	int			format = 0, seen = 0, last;
	size_t		length;

	SV_Q2DropSave ();
	snprintf (why, size, "the part on Quake II's gameplay is damaged");
	if (!fgets (line, sizeof(line), f) || sscanf (line, "quake2 %i", &format) != 1)
		return false;
	if (format != SAVE_FORMAT)
	{
		snprintf (why, size, "Quake II's gameplay is saved as version %i, not %i", format, SAVE_FORMAT);
		return false;
	}
	loaded = calloc (1, sizeof(*loaded));
	if (loaded)
		loaded->models = calloc (MAX_MODELS, sizeof(*loaded->models));
	if (!loaded || !loaded->models)
	{
		SV_Q2DropSave ();
		snprintf (why, size, "there isn't enough memory");
		return false;
	}
	loaded->p.c.weapon = NUM_Q2WEAPONS;		// until it's read
	while (fgets (line, sizeof(line), f))
	{
		length = strlen (line);
		if (!length || line[length-1] != '\n')
			break;
		if (!strncmp (line, "endquake2", 9))
		{
			p = &loaded->p;
			if (seen != NUM_FIELDS || p->c.weapon == NUM_Q2WEAPONS)
				break;
			if (!p->alive && !p->kept)
				return true;		// saved before they'd begun, which they do anew
			// a switch that was called off halfway used to lose the weapon
			if (p->alive && p->c.weapon == Q2W_NONE)
			{
				p->c.weapon = Q2W_BLASTER;
				p->state = W_ACTIVATING;
				p->gunframe = 0;
			}
			if (p->state == W_DROPPING && !p->newweapon)
				p->newweapon = p->c.weapon;
			last = p->c.weapon == Q2W_GRENADES ? 48 : moves[p->c.weapon].dropped;
			if (p->state < W_READY || p->state > W_FIRING
				|| p->gunframe < 0 || p->gunframe > last
				|| (p->state == W_FIRING && p->c.weapon != Q2W_GRENADES && p->gunframe > moves[p->c.weapon].fired + 1)
				|| (p->kept && p->carry.weapon == Q2W_NONE) || p->silenced < 0)
				break;
			return true;
		}
		if (!ReadLine (line, &seen))
		{
			line[strcspn (line, "\r\n")] = 0;
			snprintf (why, size, "it has \"%.80s\", which this version can't read", line);
			break;
		}
	}
	SV_Q2DropSave ();
	return false;
}

// The number a model has now
static int Renumbered (int was)
{
	if (was < 1 || was >= MAX_MODELS || !loaded->models[was][0])
		return 0;
	return SVP_LoadedIndex (sv.model_precache, MAX_MODELS, loaded->models[was]);
}

void SV_Q2RestoreSave (void)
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
		itemof[i] = 0;
		missiles[i].hit = MOD_NONE;
		mega[i].owner = NULL;
		queued[i].model = 0;
		if (ent->free)
			continue;
		if (ent->v.modelindex)
			ent->v.modelindex = Renumbered ((int)ent->v.modelindex);
		itemof[i] = loaded->itemof[i];
		missiles[i] = loaded->missiles[i];
		if (loaded->mega[i].owner)
		{
			mega[i].owner = EDICT_NUM (loaded->mega[i].owner);
			mega[i].next = loaded->mega[i].next;
		}
	}
	loadedmap = true;
}

// Connecting cleared what was here, so the player's part waits until they're in
static void ApplySave (edict_t *ent, player_t *p)
{
	static const char	*const loops[] = {"q2:weapons/rg_hum.wav", "q2:weapons/hyprbl1a.wav", "q2:weapons/chngnl1a.wav", "q2:weapons/hgrenc1b.wav"};
	int		i, sent[NUM_Q2STATS];

	memcpy (sent, p->sent, sizeof(sent));
	*p = loaded->p;
	memcpy (p->sent, sent, sizeof(sent));
	p->body.health = ent->v.health;
	p->body.armor = ent->v.armorvalue;
	p->body.model = bodymodels[p->c.weapon];
	for (i=0 ; i<(int)(sizeof(loops)/sizeof(loops[0])) ; i++)
		if (!strcmp (loops[i], loaded->loop))
			SetLoop (ent, loops[i]);
	SV_Q2DropSave ();
}
