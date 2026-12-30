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
/*
q2quake3.c -- Quake III's player in Quake II's own game (inside its library)

As q2quake.c has Quake's.  How they move and when they fire is id's own code,
in the library q3player.  What's fired and what's picked up are id's
g_weapon.c, g_missile.c and g_items.c, as in sv_quake3.c, but for what flies:
that goes as the game's own things do, ten times a second.  Armor is kept as
the game's jacket, so that its own damage finds it, and what lasts from level
to level is in the client's pers.

What each of the game's things is to them is in one table with the arenas'
(gameplay.c).
*/

#include "thirdparty/quake2/game/g_local.h"
#include "q2game.h"
#include "q2gamelocal.h"
#include "q2quake.h"

extern gitem_armor_t	jacketarmor_info, combatarmor_info, bodyarmor_info;

void		check_dodge (edict_t *self, vec3_t start, vec3_t dir, int speed);

/*
All that's between Quake III's weapons and Quake II's monsters is here.  In a
second a machinegun does 70 to the 80 of Quake II's, a shotgun 110 to a super
shotgun's 109, a plasma gun 200 to a hyperblaster's 200, a lightning gun 160 to
a chaingun's 160 and more, and a rocket's the same.  A railgun's shot does 100
to 150.  So nothing needs more than its own.
*/
#define	AGAINST_MONSTERS	1.0f

#define	QUADFACTOR		3
#define	PROTECTION		0.66f		// what armor takes
#define	MOST_AMMO		200
#define	MOST_KNOCKBACK	200

#define	TE_Q3FIRE		(Q2G_QUAKE + 48)	// gameplay.h's, for the engine to show
#define	TE_Q3IMPACT		(Q2G_QUAKE + 49)
#define	TE_Q3RAIL		(Q2G_QUAKE + 50)
#define	TE_Q3BEAM		(Q2G_QUAKE + 51)
#define	Q3SHOT_QUAD		128
#define	IMPRESSIVE		1					// and its q3reward_t

static const q3player_t	*rules;

static const struct {const char *name; char *fire, *ready, *firing; int mod;} weapons[NUM_Q3WEAPONS] =
{
	{"nothing"},
	{"Gauntlet", "q3:weapons/melee/fstatck.wav", NULL, "q3:weapons/melee/fstrun.wav", MOD_HIT},
	{"Machinegun", NULL, NULL, NULL, MOD_MACHINEGUN},
	{"Shotgun", "q3:weapons/shotgun/sshotf1b.wav", NULL, NULL, MOD_SHOTGUN},
	{"Grenade Launcher", "q3:weapons/grenade/grenlf1a.wav", NULL, NULL, MOD_GRENADE},
	{"Rocket Launcher", "q3:weapons/rocket/rocklf1a.wav", NULL, NULL, MOD_ROCKET},
	{"Lightning Gun", "q3:weapons/lightning/lg_fire.wav", "q3:weapons/melee/fsthum.wav", "q3:weapons/lightning/lg_hum.wav", MOD_HYPERBLASTER},
	{"Railgun", "q3:weapons/railgun/railgf1a.wav", "q3:weapons/railgun/rg_hum.wav", "q3:weapons/railgun/rg_hum.wav", MOD_RAILGUN},
	{"Plasma Gun", "q3:weapons/plasma/hyprbf1a.wav", NULL, NULL, MOD_HYPERBLASTER},
	{"BFG10K", "q3:weapons/bfg/bfg_fire.wav", "q3:weapons/bfg/bfg_hum.wav", "q3:weapons/bfg/bfg_hum.wav", MOD_BFG_BLAST},
};

static const struct {char *classname; int damage, splash, radius, speed; float lasts; char *model, *loop; int mod;} shots[NUM_Q3WEAPONS] =
{
	[Q3W_GRENADELAUNCHER] = {"grenade", 100, 100, 150, 700, 2.5, "q3:missile:4", NULL, MOD_G_SPLASH},
	[Q3W_ROCKETLAUNCHER] = {"rocket", 100, 100, 120, 900, 15, "q3:missile:5", "q3:weapons/rocket/rockfly.wav", MOD_R_SPLASH},
	[Q3W_PLASMAGUN] = {"plasma", 20, 15, 20, 2000, 10, "q3:missile:8", "q3:weapons/plasma/lasfly.wav", MOD_R_SPLASH},
	[Q3W_BFG] = {"bfg blast", 100, 100, 120, 2000, 10, "q3:missile:9", "q3:weapons/rocket/rockfly.wav", MOD_BFG_BLAST},
};

#define	HAS(client, w)	((client)->quake3.s.weapons & 1<<(w))

static qboolean Has (const gclient_t *client, q3powerup_t which)
{
	return client->quake3.s.powerups[which] > client->quake3.s.time;
}

static void Sound (edict_t *ent, int channel, const char *name)
{
	NamedSound (ent, channel, name, ATTN_NORM);
}

static qboolean IsSomeone (const edict_t *ent)
{
	return ent->client || ent->svflags & SVF_MONSTER;
}

// What a shot did to what it hit: 1 for someone, and a missile's Q3SHOT_QUAD
static void ShowImpact (int weapon, int what, vec3_t at, vec3_t normal)
{
	gi.WriteByte (svc_temp_entity);
	gi.WriteByte (TE_Q3IMPACT);
	gi.WriteByte (weapon);
	gi.WriteByte (what);
	gi.WritePosition (at);
	gi.WriteDir (normal);
	gi.multicast (at, MULTICAST_PVS);
}

/*
==============================================================================

DAMAGE

==============================================================================
*/

// What pushes them isn't to be walked off at once
static void Knocked (gclient_t *client, int knockback)
{
	q3pstate_t	*s = &client->quake3.s;

	if (s->flagtime || knockback <= 0)
		return;
	s->flagtime = knockback*2 < 50 ? 50 : knockback*2 > 200 ? 200 : knockback*2;
	s->flags |= Q3PMF_TIME_KNOCKBACK;
}

// From T_Damage, whoever's it is: the battle suit has half of it, and all of what isn't aimed
int Quake3_Hurt (edict_t *ent, int damage, int knockback, int dflags, int mod)
{
	if (ent->deadflag)
		return damage;
	if (!(dflags & DAMAGE_NO_KNOCKBACK))
		Knocked (ent->client, knockback);
	if (!Has (ent->client, Q3P_BATTLESUIT) || dflags & DAMAGE_NO_PROTECTION || damage < 1)
		return damage;
	if (mod == MOD_LAVA || mod == MOD_SLIME)
		return 0;
	Sound (ent, CHAN_ITEM, "q3:items/protect3.wav");
	return dflags & DAMAGE_RADIUS || mod == MOD_FALLING ? 0 : damage > 1 ? damage / 2 : 1;
}

/*
id's rules for how much, and how hard it pushes a player; the game's for what
comes of it, and how hard it pushes a monster
*/
static void Damage (edict_t *targ, edict_t *inflictor, edict_t *attacker, vec3_t dir, vec3_t point, vec3_t normal, float damage, int flags, int mod)
{
	qboolean	lived = targ->health > 0 && IsSomeone (targ);
	vec3_t		way, at;
	int			knockback;

	if (!targ->inuse || !targ->takedamage)
		return;
	if (!targ->client)
		damage *= AGAINST_MONSTERS;
	damage = floor (damage);
	knockback = damage > MOST_KNOCKBACK ? MOST_KNOCKBACK : (int)damage;
	VectorCopy (dir, way);
	VectorCopy (point, at);
	VectorNormalize (way);
	if (targ->client)
	{
		VectorMA (targ->velocity, 1000.0f * knockback / 200, way, targ->velocity);
		Knocked (targ->client, knockback);
		flags |= DAMAGE_NO_KNOCKBACK;
	}
	if (targ == attacker)
		damage = floor (damage * 0.5f);
	if (damage < 1)
		damage = 1;
	if (lived && targ != attacker && attacker->client)
		attacker->client->quake3.hits++;
	T_Damage (targ, inflictor, attacker, way, at, normal, (int)damage, knockback, flags, mod);
}

static void RadiusDamage (edict_t *inflictor, edict_t *attacker, float damage, float radius, edict_t *ignore, int mod)
{
	edict_t	*ent;
	vec3_t	from, off, dir;
	float	away;
	int		i, j;

	VectorCopy (inflictor->s.origin, from);
	for (i=1 ; i<globals.num_edicts ; i++)
	{
		ent = &g_edicts[i];
		if (!ent->inuse || ent == ignore || ent == inflictor || !ent->takedamage || ent->solid == SOLID_NOT)
			continue;
		for (j=0 ; j<3 ; j++)
			off[j] = from[j] < ent->absmin[j] ? ent->absmin[j] - from[j] : from[j] > ent->absmax[j] ? from[j] - ent->absmax[j] : 0;
		away = VectorLength (off);
		if (away >= radius || !CanDamage (ent, inflictor))
			continue;
		for (j=0 ; j<3 ; j++)
			dir[j] = (ent->solid == SOLID_BSP ? (ent->absmin[j] + ent->absmax[j]) * 0.5f : ent->s.origin[j]) - from[j];
		dir[2] += 24;			// which throws them up more
		Damage (ent, inflictor, attacker, dir, from, vec3_origin, damage * (1 - away / radius), DAMAGE_RADIUS, mod);
	}
}

/*
==============================================================================

WHAT'S FIRED

==============================================================================
*/

static void Explode (edict_t *self, edict_t *other, vec3_t normal)
{
	int		weapon = self->style;

	self->solid = SOLID_NOT;
	self->touch = NULL;
	ShowImpact (weapon, (other && IsSomeone (other)) | (self->dmg > shots[weapon].damage ? Q3SHOT_QUAD : 0), self->s.origin, normal);
	if (other && !other->takedamage)
		other = NULL;
	if (other)
		Damage (other, self, self->owner, self->velocity, self->s.origin, normal, self->dmg, 0, weapons[weapon].mod);
	RadiusDamage (self, self->owner, self->radius_dmg, self->dmg_radius, other, shots[weapon].mod);
	PlayerNoise (self->owner, self->s.origin, PNOISE_IMPACT);
	G_FreeEdict (self);
}

void Quake3_MissileThink (edict_t *self)
{
	vec3_t	up = {0, 0, 1};

	Explode (self, NULL, up);
}

void Quake3_MissileTouch (edict_t *self, edict_t *other, cplane_t *plane, csurface_t *surf)
{
	vec3_t	up = {0, 0, 1}, out;
	float	into;

	if (other == self->owner)
		return;
	if (surf && surf->flags & SURF_SKY)
	{
		G_FreeEdict (self);
		return;
	}
	if (self->style != Q3W_GRENADELAUNCHER || other->takedamage)
	{
		Explode (self, other, plane ? plane->normal : up);
		return;
	}
	NamedSound (self, CHAN_WEAPON, rand () & 1 ? "q3:weapons/grenade/hgrenb1a.wav" : "q3:weapons/grenade/hgrenb2a.wav", ATTN_NORM);
	if (!plane)
		return;
	// id's gives back 0.65 of all of it.  The game's own is still to be done to this, and turns what goes in to half as much out.
	into = DotProduct (self->velocity, plane->normal);
	VectorMA (self->velocity, -2 * into, plane->normal, out);
	VectorScale (out, 0.65f, out);
	VectorMA (out, -3 * DotProduct (out, plane->normal), plane->normal, self->velocity);
}

static void Launch (edict_t *ent, int weapon, vec3_t start, vec3_t dir, int quad)
{
	edict_t	*m;
	trace_t	tr;

	check_dodge (ent, start, dir, shots[weapon].speed);
	m = G_Spawn ();
	VectorCopy (start, m->s.origin);
	VectorCopy (start, m->s.old_origin);
	vectoangles (dir, m->s.angles);
	VectorScale (dir, shots[weapon].speed, m->velocity);
	m->classname = shots[weapon].classname;
	m->movetype = weapon == Q3W_GRENADELAUNCHER ? MOVETYPE_BOUNCE : MOVETYPE_FLYMISSILE;
	m->clipmask = MASK_SHOT;
	m->solid = SOLID_BBOX;
	m->s.modelindex = gi.modelindex (shots[weapon].model);
	if (shots[weapon].loop)
		m->s.sound = gi.soundindex (shots[weapon].loop);
	m->owner = ent;
	m->style = weapon;
	m->dmg = shots[weapon].damage * quad;
	m->radius_dmg = shots[weapon].splash * quad;
	m->dmg_radius = shots[weapon].radius;
	m->touch = Quake3_MissileTouch;
	m->think = Quake3_MissileThink;
	m->nextthink = level.time + shots[weapon].lasts;
	gi.linkentity (m);
	// one that begins in something has hit it, since nothing then stops it
	tr = gi.trace (ent->s.origin, NULL, NULL, start, m, MASK_SHOT);
	if (tr.fraction < 1)
	{
		VectorMA (tr.endpos, -4, dir, m->s.origin);
		gi.linkentity (m);
		if (weapon != Q3W_GRENADELAUNCHER || tr.ent->takedamage)
			m->touch (m, tr.ent, &tr.plane, tr.surface);
	}
}

static void Aim (edict_t *ent, vec3_t forward, vec3_t right, vec3_t up, vec3_t muzzle)
{
	int		i;

	AngleVectors (ent->client->v_angle, forward, right, up);
	VectorCopy (ent->s.origin, muzzle);
	muzzle[2] += ent->viewheight;
	VectorMA (muzzle, 14, forward, muzzle);
	for (i=0 ; i<3 ; i++)
		muzzle[i] = (int)muzzle[i];
}

// From the eyes, as what's nearer than the muzzle is in the way too
static trace_t Shot (edict_t *ent, vec3_t muzzle, vec3_t end)
{
	trace_t	tr = gi.trace (ent->s.origin, NULL, NULL, muzzle, ent, MASK_SHOT);

	return tr.fraction < 1 ? tr : gi.trace (muzzle, NULL, NULL, end, ent, MASK_SHOT);
}

static qboolean Sky (const trace_t *tr)
{
	return tr->surface && tr->surface->flags & SURF_SKY;
}

static void Pellet (edict_t *ent, vec3_t muzzle, vec3_t forward, vec3_t right, vec3_t up, float r, float u, int damage, int weapon)
{
	vec3_t	end;
	trace_t	tr;

	// id's reaches sixteen times as far, and spreads as much more
	VectorMA (muzzle, 8192, forward, end);
	VectorMA (end, r, right, end);
	VectorMA (end, u, up, end);
	tr = Shot (ent, muzzle, end);
	if (tr.fraction == 1 || Sky (&tr))
		return;
	ShowImpact (weapon, IsSomeone (tr.ent), tr.endpos, tr.plane.normal);
	if (tr.ent->takedamage)
		Damage (tr.ent, ent, ent, forward, tr.endpos, tr.plane.normal, damage, DAMAGE_BULLET, weapons[weapon].mod);
}

static void FireRailgun (edict_t *ent, int damage)
{
	gclient_t	*client = ent->client;
	vec3_t		forward, right, up, muzzle, from, end, start;
	edict_t		*through[4];
	solid_t		solid[4];
	trace_t		tr;
	int			i, count = 0, hits = 0;

	Aim (ent, forward, right, up, muzzle);
	VectorCopy (muzzle, from);
	VectorMA (muzzle, 8192, forward, end);
	for (;;)
	{
		tr = Shot (ent, from, end);
		if (tr.fraction == 1)
			break;
		if (tr.ent->takedamage)
		{
			hits += IsSomeone (tr.ent);
			Damage (tr.ent, ent, ent, forward, tr.endpos, tr.plane.normal, damage, 0, MOD_RAILGUN);
		}
		if (count == 4 || !tr.ent->inuse || !IsSomeone (tr.ent) || tr.ent->solid == SOLID_NOT)
			break;
		through[count] = tr.ent;		// on through each body it meets
		solid[count++] = tr.ent->solid;
		tr.ent->solid = SOLID_NOT;
		VectorCopy (tr.endpos, from);
	}
	for (i=0 ; i<count ; i++)
		if (through[i]->inuse && through[i]->solid == SOLID_NOT)
			through[i]->solid = solid[i];
	VectorMA (muzzle, 4, right, start);
	VectorMA (start, -1, up, start);
	gi.WriteByte (svc_temp_entity);
	gi.WriteByte (TE_Q3RAIL);
	gi.WritePosition (start);
	gi.WritePosition (tr.endpos);
	gi.multicast (ent->s.origin, MULTICAST_PHS);
	if (tr.fraction < 1 && !Sky (&tr))
		ShowImpact (Q3W_RAILGUN, 0, tr.endpos, tr.plane.normal);
	PlayerNoise (ent, tr.endpos, PNOISE_IMPACT);
	client->quake3.railhits = hits ? client->quake3.railhits + hits : 0;
	if (client->quake3.railhits >= 2)
	{
		client->quake3.railhits -= 2;
		client->quake3.reward = IMPRESSIVE;
		client->quake3.rewards++;
	}
}

static void FireLightning (edict_t *ent, int damage)
{
	vec3_t	forward, right, up, muzzle, end;
	trace_t	tr;

	Aim (ent, forward, right, up, muzzle);
	VectorMA (muzzle, 768, forward, end);
	tr = Shot (ent, muzzle, end);
	gi.WriteByte (svc_temp_entity);
	gi.WriteByte (TE_Q3BEAM);
	gi.WriteShort (ent - g_edicts);
	gi.WritePosition (tr.endpos);
	gi.multicast (ent->s.origin, MULTICAST_PVS);
	if (tr.fraction == 1)
		return;
	if (!Sky (&tr))
		ShowImpact (Q3W_LIGHTNING, IsSomeone (tr.ent), tr.endpos, tr.plane.normal);
	if (tr.ent->takedamage)
		Damage (tr.ent, ent, ent, forward, tr.endpos, tr.plane.normal, damage, DAMAGE_ENERGY, MOD_HYPERBLASTER);
	PlayerNoise (ent, tr.endpos, PNOISE_IMPACT);
}

// Whether a blow lands, which is what makes it one
static qboolean FireGauntlet (edict_t *ent)
{
	vec3_t	forward, right, up, muzzle, end;
	trace_t	tr;
	int		quad = Has (ent->client, Q3P_QUAD) ? QUADFACTOR : 1;

	Aim (ent, forward, right, up, muzzle);
	VectorMA (muzzle, 32, forward, end);
	tr = Shot (ent, muzzle, end);
	if (tr.fraction == 1 || !tr.ent->takedamage)
		return false;
	if (quad > 1)
		Sound (ent, CHAN_ITEM, "q3:items/damage3.wav");
	Damage (tr.ent, ent, ent, forward, tr.endpos, tr.plane.normal, 50 * quad, 0, MOD_HIT);
	return true;
}

static void Fire (edict_t *ent)
{
	static const char	*const rattle[4] = {"q3:weapons/machinegun/machgf1b.wav", "q3:weapons/machinegun/machgf2b.wav",
		"q3:weapons/machinegun/machgf3b.wav", "q3:weapons/machinegun/machgf4b.wav"};
	gclient_t	*client = ent->client;
	int			i, weapon = client->quake3.s.weapon, quad = Has (client, Q3P_QUAD) ? QUADFACTOR : 1;
	vec3_t		forward, right, up, muzzle;
	float		r, u;

	if (quad > 1)
		Sound (ent, CHAN_ITEM, "q3:items/damage3.wav");
	if (weapon == Q3W_MACHINEGUN)
		Sound (ent, CHAN_WEAPON, rattle[rand () & 3]);
	else if (weapons[weapon].fire && (weapon != Q3W_LIGHTNING || !client->quake3.firing))
		Sound (ent, CHAN_WEAPON, weapons[weapon].fire);
	gi.WriteByte (svc_temp_entity);
	gi.WriteByte (TE_Q3FIRE);
	gi.WriteShort (ent - g_edicts);
	gi.WriteByte (weapon | (quad > 1 ? Q3SHOT_QUAD : 0));
	gi.multicast (ent->s.origin, MULTICAST_PVS);
	PlayerNoise (ent, ent->s.origin, PNOISE_WEAPON);

	Aim (ent, forward, right, up, muzzle);
	switch (weapon)
	{
	case Q3W_MACHINEGUN:
		r = random () * M_PI * 2;
		u = sin (r) * crandom () * 200;
		r = cos (r) * crandom () * 200;
		Pellet (ent, muzzle, forward, right, up, r, u, 7 * quad, weapon);
		break;
	case Q3W_SHOTGUN:
		for (i=0 ; i<11 ; i++)
			Pellet (ent, muzzle, forward, right, up, crandom () * 700, crandom () * 700, 10 * quad, weapon);
		break;
	case Q3W_GRENADELAUNCHER:
		forward[2] += 0.2f;
		VectorNormalize (forward);
		Launch (ent, weapon, muzzle, forward, quad);
		break;
	case Q3W_ROCKETLAUNCHER:
	case Q3W_PLASMAGUN:
	case Q3W_BFG:
		Launch (ent, weapon, muzzle, forward, quad);
		break;
	case Q3W_LIGHTNING:
		FireLightning (ent, 8 * quad);
		break;
	case Q3W_RAILGUN:
		FireRailgun (ent, 100 * quad);
		break;
	}
}

/*
==============================================================================

WHAT'S CARRIED

==============================================================================
*/

static int *Armor (gclient_t *client)
{
	return &client->pers.inventory[jacket_armor_index];
}

// Where it lasts, and nothing of Quake II's but what its levels are got through with
static void Keep (gclient_t *client)
{
	int		i, *have = client->pers.inventory;

	client->pers.q3weapons = client->quake3.s.weapons;
	client->pers.q3weapon = client->quake3.s.weapon;
	client->pers.q3holdable = client->quake3.s.holdable;
	memcpy (client->pers.q3ammo, client->quake3.s.ammo, sizeof(client->pers.q3ammo));
	for (i=1 ; i<game.num_items ; i++)
	{
		if (!have[i] || i == jacket_armor_index || itemlist[i].flags & IT_KEY)
			continue;
		if (i == combat_armor_index || i == body_armor_index)
			*Armor (client) += have[i];
		have[i] = 0;
	}
	if (*Armor (client) > client->pers.max_health * 2)
		*Armor (client) = client->pers.max_health * 2;
}

void Quake3_Begins (gclient_t *client)
{
	memset (client->pers.inventory, 0, sizeof(client->pers.inventory));
	client->pers.q3weapons = 1<<Q3W_GAUNTLET | 1<<Q3W_MACHINEGUN;
	client->pers.q3weapon = Q3W_MACHINEGUN;
	client->pers.q3holdable = 0;
	memset (client->pers.q3ammo, 0, sizeof(client->pers.q3ammo));
	client->pers.q3ammo[Q3W_GAUNTLET] = -1;
	client->pers.q3ammo[Q3W_MACHINEGUN] = 100;
	client->pers.health = 125;		// which goes in as many seconds
}

// The first that's asked of them in a level that's just begun
static void Live (edict_t *ent)
{
	gclient_t	*client = ent->client;
	q3pstate_t	*s = &client->quake3.s;

	if (s->time)
		return;
	memset (&client->quake3, 0, sizeof(client->quake3));
	s->weapons = client->pers.q3weapons;
	s->weapon = client->quake3.want = client->pers.q3weapon;
	s->holdable = client->pers.q3holdable;
	memcpy (s->ammo, client->pers.q3ammo, sizeof(client->pers.q3ammo));
	s->time = client->quake3.second = 1000;
	s->flags = Q3PMF_RESPAWNED;		// what they pressed to come here isn't a shot
	s->viewheight = 26;
	s->weaponstate = Q3S_RAISING;
	s->weapontime = 250;
	s->torsoanim = Q3A_TORSO_RAISE;
	s->legsanim = Q3A_LEGS_IDLE;
	s->ground = Q3_NOBODY;
}

// Nothing, or one of the items that's to be used.  A save is looked at before its player's chosen, so rules may not be there
static qboolean Holdable (int which)
{
	const q3player_t	*player;

	if (!which)
		return true;
	player = Quake3Player ();
	return player && which > 0 && which < player->numitems && player->items[which].kind == Q3I_HOLDABLE;
}

const char *Quake3_Wrong (const gclient_t *client)
{
	const int	weapons[3] = {client->pers.q3weapon, client->quake3.s.weapon, client->quake3.want};
	int			i;

	for (i=0 ; i<3 ; i++)
		if (weapons[i] < 0 || weapons[i] >= NUM_Q3WEAPONS)
			return "its player holds a weapon there isn't";
	if (!Holdable (client->pers.q3holdable) || !Holdable (client->quake3.s.holdable))
		return "its player holds a thing there isn't";
	if (client->quake3.s.weaponstate < Q3S_READY || client->quake3.s.weaponstate > Q3S_FIRING)
		return "its player's weapon does what there isn't";
	return NULL;
}

static qboolean Usable (const gclient_t *client, int w)
{
	return HAS (client, w) && client->quake3.s.ammo[w];
}

static void NextWeapon (gclient_t *client, int dir)
{
	int		i, w = client->quake3.want;

	for (i=1 ; i<NUM_Q3WEAPONS ; i++)
	{
		w += dir;
		if (w < Q3W_GAUNTLET)
			w = NUM_Q3WEAPONS - 1;
		if (w == NUM_Q3WEAPONS)
			w = Q3W_GAUNTLET;
		if (w != Q3W_GAUNTLET && Usable (client, w))		// id's passes the gauntlet over too
		{
			client->quake3.want = w;
			return;
		}
	}
}

static void AddAmmo (gclient_t *client, int weapon, int count)
{
	int		*ammo = &client->quake3.s.ammo[weapon];

	if (*ammo >= 0)
		*ammo = *ammo + count > MOST_AMMO ? MOST_AMMO : *ammo + count;
}

static void ToState (edict_t *ent)
{
	q3pstate_t	*s = &ent->client->quake3.s;

	s->health = ent->health;
	s->armor = *Armor (ent->client);
	s->maxhealth = ent->max_health > 0 ? ent->max_health : 100;
}

// scale: how many there are against how many there'd be
static qboolean Take (edict_t *ent, int which, const q3pair_t *pair, float scale)
{
	const q3pitem_t	*item = &rules->items[which];
	gclient_t	*client = ent->client;
	q3pstate_t	*s = &client->quake3.s;
	int			i, count, most, *armor = Armor (client);
	qboolean	more = false;

	Live (ent);
	ToState (ent);
	count = ceil ((pair && pair->count ? pair->count : item->quantity) * scale);
	for (i=0 ; pair && i<2 ; i++)
		if (pair->also[i].weapon && s->ammo[pair->also[i].weapon] >= 0 && s->ammo[pair->also[i].weapon] < MOST_AMMO)
			more = true;
	if (!more && !rules->CanTake (s, which, count))
		return false;
	for (i=0 ; pair && i<2 ; i++)
		if (pair->also[i].weapon)
			AddAmmo (client, pair->also[i].weapon, ceil (pair->also[i].count * scale));
	switch (item->kind)
	{
	case Q3I_WEAPON:
		s->weapons |= 1<<item->which;
		AddAmmo (client, item->which, s->ammo[item->which] < count ? count - s->ammo[item->which] : 1);
		if (item->which != Q3W_MACHINEGUN)
			client->quake3.want = item->which;
		break;
	case Q3I_AMMO:
		AddAmmo (client, item->which, count);
		break;
	case Q3I_ARMOR:
		*armor = *armor + count > s->maxhealth * 2 ? s->maxhealth * 2 : *armor + count;
		break;
	case Q3I_HEALTH:
		most = item->quantity == 5 || item->quantity == 100 ? s->maxhealth * 2 : s->maxhealth;
		if (ent->health < most)
			ent->health = ent->health + count > most ? most : ent->health + count;
		break;
	case Q3I_POWERUP:
		if (item->which <= Q3P_NONE || item->which >= NUM_Q3POWERUPS)
			return false;
		if (!Has (client, item->which))
			s->powerups[item->which] = s->time;
		s->powerups[item->which] += count * 1000;
		break;
	case Q3I_HOLDABLE:
		s->holdable = which;
		break;
	default:
		return false;
	}
	client->quake3.pickup = which;
	client->quake3.pickups++;
	if (item->sound && !strncmp (item->sound, "sound/", 6))
		Sound (ent, CHAN_ITEM, va ("q3:%s", item->sound + 6));
	Keep (client);
	return true;
}

static int ItemNamed (const char *classname)
{
	int		i;

	for (i=1 ; i<rules->numitems ; i++)
		if (rules->items[i].classname && !strcmp (rules->items[i].classname, classname))
			return i;
	return 0;
}

// Quake II's health is all one thing to its game but for its classname, one of which is Quake's too
static const q3pair_t *PairOf (const gitem_t *item, const char *classname)
{
	if (item->pickup_name && !strcmp (item->pickup_name, "Health"))
		return Quake3Pair (!classname || !strcmp (classname, "item_health") ? "item_health_medium" : classname);
	return item->classname ? Quake3Pair (item->classname) : NULL;
}

static qboolean Pickup (edict_t *ent, edict_t *other)
{
	const q3pair_t	*pair = PairOf (ent->item, ent->classname);
	const q3pitem_t	*item;
	int			which = pair ? ItemNamed (pair->quake3) : 0;
	float		scale = 1;

	if (!which)
		return false;
	item = &rules->items[which];
	if (item->kind == Q3I_AMMO && ent->count > 0 && ent->item->quantity > 0)
		scale = (float)ent->count / ent->item->quantity;	// what somebody drops, or a map counts
	return Take (other, which, pair, scale);
}

// Quake III has nothing like it, and it's needed: it begins as it's touched
static qboolean PickupBreather (edict_t *ent, edict_t *other)
{
	other->client->pers.inventory[ITEM_INDEX(ent->item)]++;
	ent->item->use (other, ent->item);
	gi.cprintf (other, PRINT_HIGH, "You got the %s\n", ent->item->pickup_name);
	return true;
}

static qboolean PickupNothing (edict_t *ent, edict_t *other)
{
	(void)ent;
	(void)other;
	return false;
}

void Quake3_Rules (void)
{
	gitem_t	*it;

	rules = Quake3Player ();
	if (!rules)
		Fail ("Quake III's player needs the library q3player");
	for (it=itemlist+1 ; it<itemlist+game.num_items ; it++)
	{
		if (!it->pickup || it->flags & IT_KEY)
			continue;
		it->flags &= ~(IT_WEAPON|IT_AMMO);		// none of them is carried as Quake II's
		if (it->classname && !strcmp (it->classname, "item_breather"))
		{
			it->pickup = PickupBreather;
			continue;
		}
		if (PairOf (it, NULL))
		{
			it->pickup = Pickup;
			it->pickup_sound = NULL;
		}
		else if (it->use)
			it->pickup = PickupNothing;
		it->use = NULL;
		it->weaponthink = NULL;
	}
	FindItem ("Blaster")->weaponthink = NULL;		// which the game has them hold
	jacketarmor_info.normal_protection = jacketarmor_info.energy_protection = PROTECTION;
	combatarmor_info.normal_protection = combatarmor_info.energy_protection = PROTECTION;
	bodyarmor_info.normal_protection = bodyarmor_info.energy_protection = PROTECTION;
}

static int WeaponNamed (const char *name)
{
	const q3pair_t	*pair;
	gitem_t	*item;
	int		i;

	for (i=1 ; i<NUM_Q3WEAPONS ; i++)
		if (!Q_stricmp ((char *)name, (char *)weapons[i].name))
			return i;
	item = FindItem ((char *)name);				// or by what Quake II's keys call them
	if (!item || !item->classname || strncmp (item->classname, "weapon_", 7))
		return 0;
	if (!strcmp (item->classname, "weapon_blaster"))
		return Q3W_GAUNTLET;
	pair = Quake3Pair (item->classname);
	i = pair ? ItemNamed (pair->quake3) : 0;
	return i && rules->items[i].kind == Q3I_WEAPON ? rules->items[i].which : 0;
}

static void Give (edict_t *ent, const char *what)
{
	gclient_t	*client = ent->client;
	int			i;

	for (i=Q3W_MACHINEGUN ; i<NUM_Q3WEAPONS ; i++)
	{
		if (strcmp (what, "ammo"))
			client->quake3.s.weapons |= 1<<i;
		if (strcmp (what, "weapons"))
			client->quake3.s.ammo[i] = MOST_AMMO;
	}
	Keep (client);
}

qboolean Quake3_Command (edict_t *ent, int argc, const char *const *argv, const char *args)
{
	gclient_t	*client = ent->client;
	int			i;

	if (ent->health <= 0 || ent->deadflag || level.intermissiontime)
		return false;
	Live (ent);
	if (!strcmp (argv[0], "q3weapon") && argc > 1)
	{
		i = atoi (argv[1]);
		if (i > 0 && i < NUM_Q3WEAPONS && HAS (client, i))
			client->quake3.want = i;
		return true;
	}
	if (!strcmp (argv[0], "weapnext") || !strcmp (argv[0], "weapprev"))
	{
		NextWeapon (client, !strcmp (argv[0], "weapnext") ? 1 : -1);
		return true;
	}
	if (!strcmp (argv[0], "invuse"))
	{
		client->quake3.use = true;
		return true;
	}
	if (!strcmp (argv[0], "use") && (i = WeaponNamed (args)) != 0)
	{
		if (HAS (client, i))
			client->quake3.want = i;
		return true;
	}
	if (strcmp (argv[0], "give"))
		return false;
	if (!strcmp (args, "weapons") || !strcmp (args, "ammo"))
	{
		Give (ent, args);
		return true;
	}
	if (!strcmp (args, "all"))
		Give (ent, args);			// and the game has the rest of it
	for (i=1 ; i<rules->numitems ; i++)
		if (rules->items[i].name && !Q_stricmp ((char *)rules->items[i].name, (char *)args))
		{
			Take (ent, i, NULL, 1);
			return true;
		}
	return false;
}

/*
==============================================================================

THE PLAYER

==============================================================================
*/

// Crouched they're as low as Quake II's player, which its levels have places for, and not twelve units more
#define	CROUCHED		16
#define	LOW				4
#define	LOWEYES			(-2)

static void MoveTrace (void *context, const float start[3], const float mins[3], const float maxs[3], const float end[3], q3ptrace_t *out)
{
	edict_t	*ent = context;
	vec3_t	s, e, lo, hi;
	trace_t	tr;

	VectorCopy (start, s);
	VectorCopy (end, e);
	VectorCopy (mins, lo);
	VectorCopy (maxs, hi);
	if (hi[2] == CROUCHED)
		hi[2] = LOW;
	tr = gi.trace (s, lo, hi, e, ent, MASK_PLAYERSOLID);
	out->allsolid = tr.allsolid;
	out->startsolid = tr.startsolid;
	out->fraction = tr.fraction;
	VectorCopy (tr.endpos, out->endpos);
	VectorCopy (tr.plane.normal, out->normal);
	out->contents = out->surfaceflags = 0;
	out->ent = Q3_NOBODY;
	if (tr.fraction == 1 && !tr.startsolid)
		return;
	out->contents = Q3C_SOLID;
	out->ent = !tr.ent || tr.ent == g_edicts ? Q3_WORLD : tr.ent - g_edicts < Q3_WORLD ? tr.ent - g_edicts : Q3_WORLD - 1;
	if (tr.surface && tr.surface->flags & SURF_SLICK)
		out->surfaceflags |= Q3SF_SLICK;
	if (tr.contents & CONTENTS_LADDER)
		out->surfaceflags |= Q3SF_LADDER;
}

static int MoveContents (void *context, const float point[3])
{
	vec3_t	at;

	(void)context;
	VectorCopy (point, at);
	return gi.pointcontents (at) & (Q3C_SOLID|Q3C_LAVA|Q3C_SLIME|Q3C_WATER);	// the same bits
}

// Water that flows, and belts: Quake III's code knows of neither
static void Carried (edict_t *ent, float time)
{
	static const struct {int bit; vec3_t way;} ways[] =
	{
		{CONTENTS_CURRENT_0, {1, 0, 0}}, {CONTENTS_CURRENT_90, {0, 1, 0}}, {CONTENTS_CURRENT_180, {-1, 0, 0}},
		{CONTENTS_CURRENT_270, {0, -1, 0}}, {CONTENTS_CURRENT_UP, {0, 0, 1}}, {CONTENTS_CURRENT_DOWN, {0, 0, -1}},
	};
	vec3_t	at, way;
	trace_t	tr;
	float	speed, more;
	int		i, contents;

	if (ent->waterlevel)
	{
		VectorCopy (ent->s.origin, at);
		at[2] += ent->mins[2] + 1;
		contents = gi.pointcontents (at);
		VectorClear (way);
		for (i=0 ; i<6 ; i++)
			if (contents & ways[i].bit)
				VectorAdd (way, ways[i].way, way);
		if (VectorNormalize (way))
		{	// up to what Quake II's player would swim with it
			speed = 150 - DotProduct (ent->velocity, way);
			more = 10 * 150 * time;
			if (speed > 0)
				VectorMA (ent->velocity, more < speed ? more : speed, way, ent->velocity);
		}
	}
	if (!ent->groundentity)
		return;
	VectorCopy (ent->s.origin, at);
	at[2] -= 0.25;
	tr = gi.trace (ent->s.origin, ent->mins, ent->maxs, at, ent, MASK_PLAYERSOLID);
	VectorClear (way);
	for (i=0 ; i<6 ; i++)
		if (tr.fraction < 1 && tr.contents & ways[i].bit)
			VectorAdd (way, ways[i].way, way);
	if (!VectorNormalize (way))
		return;
	VectorMA (ent->s.origin, 100 * time, way, at);
	tr = gi.trace (ent->s.origin, ent->mins, ent->maxs, at, ent, MASK_PLAYERSOLID);
	if (!tr.startsolid)
		VectorCopy (tr.endpos, ent->s.origin);
}

static void Landed (gclient_t *client, int how)
{
	client->quake3.land = how;
	client->quake3.lands++;
}

static void Event (edict_t *ent, int event)
{
	gclient_t	*client = ent->client;
	int			w;

	switch (event)
	{
	case Q3E_FOOTSTEP:
		Sound (ent, CHAN_BODY, va ("q3:player/footsteps/boot%i.wav", 1 + (rand () & 3)));
		break;
	case Q3E_FOOTSTEP_METAL:
		Sound (ent, CHAN_BODY, va ("q3:player/footsteps/clank%i.wav", 1 + (rand () & 3)));
		break;
	case Q3E_FOOTSPLASH:
	case Q3E_FOOTWADE:
	case Q3E_SWIM:
		Sound (ent, CHAN_BODY, va ("q3:player/footsteps/splash%i.wav", 1 + (rand () & 3)));
		break;
	case Q3E_FALL_SHORT:
		Sound (ent, CHAN_AUTO, "q3:player/land1.wav");
		Landed (client, 8);
		break;
	case Q3E_FALL_MEDIUM:
	case Q3E_FALL_FAR:
		Sound (ent, CHAN_VOICE, event == Q3E_FALL_FAR ? "q3:player/sarge/fall1.wav" : "q3:player/sarge/pain100_1.wav");
		Landed (client, event == Q3E_FALL_FAR ? 24 : 16);
		ent->pain_debounce_time = level.time + 0.2;
		T_Damage (ent, world, world, vec3_origin, ent->s.origin, vec3_origin, event == Q3E_FALL_FAR ? 10 : 5, 0, 0, MOD_FALLING);
		break;
	case Q3E_JUMP:
		Sound (ent, CHAN_VOICE, "q3:player/sarge/jump1.wav");
		PlayerNoise (ent, ent->s.origin, PNOISE_SELF);
		break;
	case Q3E_NOAMMO:
		Sound (ent, CHAN_VOICE, "q3:weapons/noammo.wav");
		for (w=NUM_Q3WEAPONS-1 ; w>0 && !Usable (client, w) ; w--)
			;
		if (w)
			client->quake3.want = w;
		break;
	case Q3E_CHANGE_WEAPON:
		Sound (ent, CHAN_AUTO, "q3:weapons/change.wav");
		break;
	case Q3E_FIRE_WEAPON:
		Fire (ent);
		break;
	case Q3E_USE_ITEM:
		Sound (ent, CHAN_BODY, "q3:items/use_nothing.wav");
		break;
	case Q3E_USE_ITEM + Q3H_MEDKIT:
		Sound (ent, CHAN_BODY, "q3:items/use_medkit.wav");
		ent->health = ent->max_health + 25;
		break;
	}
}

static int Way (float speed)
{
	speed *= 127.0f / 200;			// Quake's walk, which is where its keys start
	return speed > 127 ? 127 : speed < -127 ? -127 : (int)speed;
}

// Seconds of the game's own that one of theirs lasts, for what the game does about it
static float Until (const gclient_t *client, q3powerup_t which)
{
	return Has (client, which) ? level.framenum + ceil ((client->quake3.s.powerups[which] - client->quake3.s.time) * 0.01f) : 0;
}

qboolean Quake3_Think (edict_t *ent, usercmd_t *ucmd)
{
	gclient_t		*client = ent->client;
	q3pstate_t		*s = &client->quake3.s;
	pmove_state_t	*ps = &client->ps.pmove;
	q3move_t	move;
	edict_t		*other;
	int			i, j, before, now, most;

	if (ent->movetype == MOVETYPE_NOCLIP || ent->deadflag || ent->health <= 0 || ent->s.modelindex != 255 || client->resp.spectator)
	{
		client->quake3.firing = false;
		client->weapon_sound = 0;
		return false;
	}
	Live (ent);
	before = s->eventsequence;
	now = s->time + ucmd->msec;
	ToState (ent);
	VectorCopy (ent->s.origin, s->origin);
	VectorCopy (ent->velocity, s->velocity);
	s->gravity = sv_gravity->value;
	s->speed = Has (client, Q3P_HASTE) ? 416 : 320;
	for (i=1 ; i<NUM_Q3POWERUPS ; i++)
		if (s->powerups[i] < now)
			s->powerups[i] = 0;
	if (ps->pm_flags & PMF_TIME_TELEPORT)
	{	// held for a moment where they've come out
		s->flagtime = 160;
		s->flags |= Q3PMF_TIME_KNOCKBACK;
	}

	memset (&move, 0, sizeof(move));
	for (i=0 ; i<3 ; i++)
	{
		client->resp.cmd_angles[i] = SHORT2ANGLE(ucmd->angles[i]);
		move.angles[i] = SHORT2ANGLE((short)(ucmd->angles[i] + ps->delta_angles[i]));
	}
	if (move.angles[PITCH] > 89)
		move.angles[PITCH] = 89;
	else if (move.angles[PITCH] < -89)
		move.angles[PITCH] = -89;
	VectorCopy (move.angles, client->v_angle);
	VectorCopy (move.angles, client->ps.viewangles);
	move.state = s;
	move.time = now;
	move.forward = Way (ucmd->forwardmove);
	move.right = Way (ucmd->sidemove);
	move.up = Way (ucmd->upmove);
	if (abs (move.forward) < 64 && abs (move.right) < 64 && (move.forward || move.right))
		move.buttons |= Q3B_WALKING;
	if (ucmd->buttons & BUTTON_ATTACK)
		move.buttons |= Q3B_ATTACK;
	if (client->quake3.use)
		move.buttons |= Q3B_USE;
	client->quake3.use = false;
	move.weapon = client->quake3.want;
	move.context = ent;
	move.trace = MoveTrace;
	move.contents = MoveContents;
	if (s->weapon == Q3W_GAUNTLET && move.buttons & Q3B_ATTACK && !(s->flags & Q3PMF_RESPAWNED) && s->weapontime <= 0)
	{
		move.gauntlethit = FireGauntlet (ent);
		if (ent->health <= 0)
			return true;
	}
	rules->Move (&move);

	VectorCopy (s->origin, ent->s.origin);
	VectorCopy (s->velocity, ent->velocity);
	VectorCopy (move.mins, ent->mins);
	VectorCopy (move.maxs, ent->maxs);
	ent->viewheight = s->viewheight;
	if (ent->maxs[2] == CROUCHED)
	{
		ent->maxs[2] = LOW;
		ent->viewheight = LOWEYES;
	}
	ent->waterlevel = move.waterlevel;
	ent->watertype = move.waterlevel ? move.watertype : 0;
	ent->groundentity = s->ground == Q3_NOBODY ? NULL : s->ground >= Q3_WORLD ? g_edicts : &g_edicts[s->ground];
	if (ent->groundentity)
		ent->groundentity_linkcount = ent->groundentity->linkcount;
	Carried (ent, ucmd->msec * 0.001f);
	ps->pm_type = PM_NORMAL;
	ps->pm_flags = (s->flags & Q3PMF_DUCKED ? PMF_DUCKED : 0) | (ent->groundentity ? PMF_ON_GROUND : 0);
	ps->pm_time = 0;

	gi.linkentity (ent);
	G_TouchTriggers (ent);
	for (i=0 ; i<move.numtouched && i<32 ; i++)
	{
		for (j=0 ; j<i && move.touched[j] != move.touched[i] ; j++)
			;
		if (j < i || move.touched[i] <= 0 || move.touched[i] >= Q3_WORLD)
			continue;
		other = &g_edicts[move.touched[i]];
		if (other->inuse && other->touch)
			other->touch (other, ent, NULL, NULL);
	}

	if (before < s->eventsequence - 2)
		before = s->eventsequence - 2;
	for (i=before ; i<s->eventsequence && ent->health > 0 && !level.intermissiontime ; i++)
		Event (ent, s->events[i & 1]);
	client->quake3.firing = ucmd->buttons & BUTTON_ATTACK && !(s->flags & Q3PMF_RESPAWNED) && s->weaponstate != Q3S_DROPPING
		&& s->ammo[s->weapon];
	if (ent->health <= 0 || level.intermissiontime)
		return true;

	if (s->time - client->quake3.second >= 1000)
	{	// what each second does
		client->quake3.second = s->time;
		most = ent->max_health;
		if (ent->health > most)
			ent->health--;
		if (*Armor (client) > most)
			--*Armor (client);
	}
	client->quad_framenum = Until (client, Q3P_QUAD);
	client->enviro_framenum = Until (client, Q3P_BATTLESUIT);
	client->weapon_sound = client->quake3.firing && weapons[s->weapon].firing ? gi.soundindex (weapons[s->weapon].firing)
		: weapons[s->weapon].ready ? gi.soundindex (weapons[s->weapon].ready) : 0;
	client->pers.max_health = ent->max_health;
	Keep (client);
	return true;
}

void Quake3_View (edict_t *ent, q2g3view_t *out)
{
	const gclient_t		*client = ent->client;
	const q3pstate_t	*s = &client->quake3.s;
	int			i, left;

	out->weapon = s->weapon;
	out->weapons = s->weapons;
	memcpy (out->ammo, s->ammo, sizeof(out->ammo));
	out->legs = s->legsanim;
	out->torso = s->torsoanim;
	if (ent->deadflag)			// one of three ways, as the game's own body has gone
		out->legs = out->torso = Q3A_DEATH1 + client->anim_end % 3 * 2;
	out->holdable = s->holdable;
	out->pickup = client->quake3.pickup;
	out->pickups = client->quake3.pickups;
	for (i=1 ; i<NUM_Q3POWERUPS ; i++)
	{
		left = s->powerups[i] - s->time;
		out->powerups[i] = left > 0 && !ent->deadflag ? (left + 999) / 1000 : 0;
	}
	out->hits = client->quake3.hits;
	out->firing = client->quake3.firing;
	out->land = client->quake3.land;
	out->lands = client->quake3.lands;
	out->reward = client->quake3.reward;
	out->rewards = client->quake3.rewards;
}
