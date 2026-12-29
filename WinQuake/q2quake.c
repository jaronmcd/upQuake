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
q2quake.c -- Quake's player in Quake II's own game (inside its library)

The level, its monsters, its keys and what's carried are the game's.  Here's
what differs with a player of Quake's in it: their weapons, and what each of
the game's things is worth to them.  The weapons are QuakeC's (weapons.qc,
items.qc and client.qc in qw-qc and QW/progs), which thinks ten times a second
as this game does.  How they move is in the game's pmove.c, and how it all
looks and sounds is the engine's to say (cl_q2quake.c).

Each of Quake's weapons is kept in the inventory as the one of Quake II's it's
got from, so a save, a trigger or a key bound to "use" knows it by that name.
*/

#include "thirdparty/quake2/game/g_local.h"
#include "thirdparty/quake2/game/m_player.h"
#include "q2game.h"
#include "q2gamelocal.h"
#include "q2quake.h"

qboolean	quake_player, quake3_player;

extern gitem_armor_t	jacketarmor_info, combatarmor_info, bodyarmor_info;
extern int	jacket_armor_index, combat_armor_index, body_armor_index;

void		ChangeWeapon (edict_t *ent);
void		check_dodge (edict_t *self, vec3_t start, vec3_t dir, int speed);

/*
All that's between Quake's weapons and Quake II's monsters is here.  A
shotgun's load is 24 from Quake's twice a second and 48 from Quake II's once,
and a rocket's the same from both, so nothing needs more than its own.
*/
#define	AGAINST_MONSTERS	1.0f

typedef enum {Q_AXE, Q_SHOTGUN, Q_SUPERSHOTGUN, Q_NAILGUN, Q_SUPERNAILGUN, Q_GRENADES, Q_ROCKETS, Q_LIGHTNING, NUM_GUNS} gun_t;

// classname, and what it's for: Quake's name and number for it, what it fires, and what comes with one
static const struct {char *item, *name; int bit; char *ammo; int uses, comes; float reload;} guns[NUM_GUNS] =
{
	{"weapon_blaster",			"Axe",				4096,	NULL,			0, 0,	0.5f},
	{"weapon_shotgun",			"Shotgun",			1,		"ammo_shells",	1, 5,	0.5f},
	{"weapon_supershotgun",		"Double-barrelled Shotgun",	2,	"ammo_shells",	2, 5,	0.7f},
	{"weapon_machinegun",		"Nailgun",			4,		"ammo_bullets",	1, 30,	0.1f},
	{"weapon_chaingun",			"Super Nailgun",	8,		"ammo_bullets",	2, 30,	0.1f},
	{"weapon_grenadelauncher",	"Grenade Launcher",	16,		"ammo_rockets",	1, 5,	0.6f},
	{"weapon_rocketlauncher",	"Rocket Launcher",	32,		"ammo_rockets",	1, 5,	0.8f},
	{"weapon_hyperblaster",		"Thunderbolt",		64,		"ammo_cells",	1, 15,	0.1f},
};

// what else there is in its levels, as one of Quake's: ammo is worth about the damage it was
static const struct {char *item, *as, *name; int count;} pairs[] =
{
	{"weapon_railgun",	"weapon_hyperblaster",	"Thunderbolt",	0},
	{"weapon_bfg",		"weapon_hyperblaster",	"Thunderbolt",	0},
	{"ammo_shells",		"ammo_shells",			"Shells",		20},
	{"ammo_bullets",	"ammo_bullets",			"Nails",		50},
	{"ammo_cells",		"ammo_cells",			"Cells",		30},
	{"ammo_rockets",	"ammo_rockets",			"Rockets",		5},
	{"ammo_grenades",	"ammo_rockets",			"Rockets",		5},
	{"ammo_slugs",		"ammo_cells",			"Cells",		30},
};

static gitem_t			ids[64];		// the items as id has them
static int				numids;
static gitem_armor_t	idarmor[3];

static int Gun (const gitem_t *item)
{
	int		i;

	for (i=0 ; item && item->classname && i<NUM_GUNS ; i++)
		if (!strcmp (guns[i].item, item->classname))
			return i;
	return -1;
}

static int *Ammo (gclient_t *client, int gun)
{
	static int	none;

	none = 0;
	return guns[gun].ammo ? &client->pers.inventory[ITEM_INDEX(FindItemByClassname (guns[gun].ammo))] : &none;
}

static int Has (gclient_t *client, int gun)
{
	return client->pers.inventory[ITEM_INDEX(FindItemByClassname (guns[gun].item))];
}

/*
==============================================================================

WHAT'S FIRED

==============================================================================
*/

#define	TE_Q1SPIKE			(Q2G_QUAKE + 0)		// Quake's own, for the engine to show
#define	TE_Q1SUPERSPIKE		(Q2G_QUAKE + 1)
#define	TE_Q1GUNSHOT		(Q2G_QUAKE + 2)
#define	TE_Q1EXPLOSION		(Q2G_QUAKE + 3)
#define	TE_Q1LIGHTNING2		(Q2G_QUAKE + 6)

static void Show (int type, vec3_t at)
{
	gi.WriteByte (svc_temp_entity);
	gi.WriteByte (type);
	gi.WritePosition (at);
	gi.multicast (at, MULTICAST_PVS);
}

static int Worth (edict_t *owner, float damage)
{
	damage *= AGAINST_MONSTERS;
	if (owner->client && owner->client->quad_framenum > level.framenum)
		damage *= 4;
	return (int)damage;
}

static void Sound (edict_t *ent, char *name)
{
	gi.sound (ent, CHAN_WEAPON, gi.soundindex (name), 1, ATTN_NORM, 0);
}

static void Muzzle (edict_t *ent, vec3_t start)
{
	VectorCopy (ent->s.origin, start);
	start[2] += ent->viewheight - 6;		// 16 from the middle, unless they're ducked
}

// All of a shot's pellets on one thing hurt it at once, as T_Damage hears of it
static void FireBullets (edict_t *ent, int count, vec3_t dir, float spreadx, float spready)
{
	struct {edict_t *ent; int damage; vec3_t at, normal;} hit[16];
	vec3_t	start, end, way, right, up, forward, angles;
	trace_t	tr;
	int		i, k, num = 0;

	vectoangles (dir, angles);
	AngleVectors (angles, forward, right, up);
	Muzzle (ent, start);
	VectorMA (start, 10, forward, start);
	for ( ; count ; count--)
	{
		VectorMA (dir, crandom () * spreadx, right, way);
		VectorMA (way, crandom () * spready, up, way);
		VectorMA (start, 2048, way, end);
		tr = gi.trace (ent->s.origin, NULL, NULL, start, ent, MASK_SHOT);
		if (tr.fraction == 1)
			tr = gi.trace (start, NULL, NULL, end, ent, MASK_SHOT);
		if (tr.fraction == 1 || (tr.surface && tr.surface->flags & SURF_SKY))
			continue;
		if (!tr.ent->takedamage)
		{
			VectorMA (tr.endpos, -4, way, end);
			Show (TE_Q1GUNSHOT, end);
			continue;
		}
		for (k=0 ; k<num && hit[k].ent!=tr.ent ; k++)
			;
		if (k == (int)(sizeof(hit)/sizeof(hit[0])))
			continue;
		if (k == num)
		{
			num++;
			hit[k].ent = tr.ent;
			hit[k].damage = 0;
			VectorCopy (tr.endpos, hit[k].at);
			VectorCopy (tr.plane.normal, hit[k].normal);
		}
		hit[k].damage += 4;
	}
	for (i=0 ; i<num ; i++)
		if (hit[i].ent->inuse)			// one before it may have blown it up
			T_Damage (hit[i].ent, ent, ent, dir, hit[i].at, hit[i].normal, Worth (ent, hit[i].damage), Worth (ent, hit[i].damage),
				DAMAGE_BULLET, MOD_SHOTGUN);
	PlayerNoise (ent, start, PNOISE_IMPACT);
}

void Quake_SpikeTouch (edict_t *self, edict_t *other, cplane_t *plane, csurface_t *surf)
{
	if (other == self->owner)
		return;
	if (!(surf && surf->flags & SURF_SKY))
	{
		if (other->takedamage)
			T_Damage (other, self, self->owner, self->velocity, self->s.origin, plane ? plane->normal : vec3_origin, self->dmg, self->dmg,
				0, MOD_MACHINEGUN);
		else
			Show (self->count ? TE_Q1SUPERSPIKE : TE_Q1SPIKE, self->s.origin);
		if (self->owner->client)
			PlayerNoise (self->owner, self->s.origin, PNOISE_IMPACT);
	}
	G_FreeEdict (self);
}

static void Burst (edict_t *self, edict_t *other)
{
	T_RadiusDamage (self, self->owner, self->radius_dmg, other, self->dmg_radius, self->style ? MOD_G_SPLASH : MOD_R_SPLASH);
	if (self->owner->client)
		PlayerNoise (self->owner, self->s.origin, PNOISE_IMPACT);
	VectorMA (self->s.origin, -0.02, self->velocity, self->s.origin);
	Show (TE_Q1EXPLOSION, self->s.origin);
	G_FreeEdict (self);
}

void Quake_RocketTouch (edict_t *self, edict_t *other, cplane_t *plane, csurface_t *surf)
{
	if (other == self->owner)
		return;
	if (surf && surf->flags & SURF_SKY)
	{
		G_FreeEdict (self);
		return;
	}
	if (other->takedamage)
		T_Damage (other, self, self->owner, self->velocity, self->s.origin, plane ? plane->normal : vec3_origin, self->dmg, 0, 0, MOD_ROCKET);
	Burst (self, other);
}

void Quake_GrenadeThink (edict_t *self)
{
	Burst (self, NULL);
}

void Quake_GrenadeTouch (edict_t *self, edict_t *other, cplane_t *plane, csurface_t *surf)
{
	if (other == self->owner)
		return;
	if (surf && surf->flags & SURF_SKY)
		G_FreeEdict (self);
	else if (other->takedamage)
		Burst (self, NULL);			// it's in the middle of it: no more for touching it
	else
		gi.sound (self, CHAN_WEAPON, gi.soundindex ("quake:weapons/bounce.wav"), 1, ATTN_NORM, 0);
}

static edict_t *Launch (edict_t *ent, vec3_t start, vec3_t dir, float speed, char *model, int damage, float lasts)
{
	edict_t	*m = G_Spawn ();

	VectorCopy (start, m->s.origin);
	VectorCopy (start, m->s.old_origin);
	vectoangles (dir, m->s.angles);
	VectorScale (dir, speed, m->velocity);
	m->movetype = MOVETYPE_FLYMISSILE;
	m->clipmask = MASK_SHOT;
	m->solid = SOLID_BBOX;
	VectorClear (m->mins);
	VectorClear (m->maxs);
	m->s.modelindex = gi.modelindex (model);
	m->owner = ent;
	m->dmg = damage;
	m->nextthink = level.time + lasts;
	m->think = G_FreeEdict;
	return m;
}

// One that begins in something has hit it, since nothing then stops it
static void Away (edict_t *ent, edict_t *m, vec3_t dir)
{
	trace_t	tr;

	gi.linkentity (m);
	tr = gi.trace (ent->s.origin, NULL, NULL, m->s.origin, m, MASK_SHOT);
	if (tr.fraction < 1)
	{
		VectorMA (tr.endpos, -4, dir, m->s.origin);
		m->touch (m, tr.ent, &tr.plane, tr.surface);
	}
}

static void FireNail (edict_t *ent, vec3_t dir, vec3_t right, qboolean super)
{
	vec3_t	start;
	edict_t	*m;

	Muzzle (ent, start);
	if (!super)
	{	// from one barrel and then the other
		VectorMA (start, ent->client->machinegun_shots & 1 ? 4 : -4, right, start);
		ent->client->machinegun_shots++;
	}
	check_dodge (ent, start, dir, 1000);
	m = Launch (ent, start, dir, 1000, super ? "quake:progs/s_spike.mdl" : "quake:progs/spike.mdl", Worth (ent, super ? 18 : 9), 6);
	m->classname = "spike";
	m->count = super;
	m->touch = Quake_SpikeTouch;
	Away (ent, m, dir);
}

static void FireRocket (edict_t *ent, vec3_t dir)
{
	vec3_t	start;
	edict_t	*m;

	Muzzle (ent, start);
	VectorMA (start, 8, dir, start);
	check_dodge (ent, start, dir, 1000);
	m = Launch (ent, start, dir, 1000, "quake:progs/missile.mdl", Worth (ent, 100 + random () * 20), 5);
	m->classname = "rocket";
	m->radius_dmg = Worth (ent, 120);
	m->dmg_radius = m->radius_dmg + 40;
	m->touch = Quake_RocketTouch;
	Away (ent, m, dir);
}

static void FireGrenade (edict_t *ent, vec3_t dir, vec3_t right, vec3_t up)
{
	vec3_t	start;
	edict_t	*m;
	int		i;

	VectorCopy (ent->s.origin, start);
	m = Launch (ent, start, dir, 600, "quake:progs/grenade.mdl", Worth (ent, 120), 2.5);
	if (ent->client->v_angle[PITCH])
		for (i=0 ; i<3 ; i++)
			m->velocity[i] = dir[i]*600 + up[i]*200 + crandom () * right[i]*10 + crandom () * up[i]*10;
	else
		m->velocity[2] = 200;
	VectorSet (m->avelocity, 300, 300, 300);
	m->classname = "grenade";
	m->movetype = MOVETYPE_BOUNCE;
	m->style = 1;
	m->radius_dmg = m->dmg;
	m->dmg_radius = m->radius_dmg + 40;
	m->think = Quake_GrenadeThink;
	m->touch = Quake_GrenadeTouch;
	gi.linkentity (m);
}

static void FireAxe (edict_t *ent, vec3_t dir)
{
	vec3_t	start, end;
	trace_t	tr;

	Muzzle (ent, start);
	VectorMA (start, 64, dir, end);
	tr = gi.trace (start, NULL, NULL, end, ent, MASK_SHOT);
	if (tr.fraction == 1)
		return;
	if (tr.ent->takedamage)
		T_Damage (tr.ent, ent, ent, dir, tr.endpos, tr.plane.normal, Worth (ent, 20), Worth (ent, 20), 0, MOD_HIT);
	else
	{
		Sound (ent, "quake:player/axhit2.wav");
		VectorMA (tr.endpos, -4, dir, end);
		Show (TE_Q1GUNSHOT, end);
	}
	PlayerNoise (ent, tr.endpos, PNOISE_IMPACT);
}

static void FireLightning (edict_t *ent, vec3_t dir, int *cells)
{
	vec3_t	start, end;
	trace_t	tr;
	float	radius;

	if (ent->waterlevel > 1)
	{	// all of it at once, to everything near and to them
		radius = 35 * *cells;
		*cells = 0;
		T_RadiusDamage (ent, ent, Worth (ent, radius), NULL, Worth (ent, radius) + 40, MOD_BFG_BLAST);
		return;
	}
	Muzzle (ent, start);
	VectorMA (start, 600, dir, end);
	tr = gi.trace (start, NULL, NULL, end, ent, MASK_SHOT);
	gi.WriteByte (svc_temp_entity);
	gi.WriteByte (TE_Q1LIGHTNING2);
	gi.WriteShort (ent - g_edicts);
	gi.WritePosition (start);
	gi.WritePosition (tr.endpos);
	gi.multicast (start, MULTICAST_PVS);
	if (tr.fraction < 1 && tr.ent->takedamage)
		T_Damage (tr.ent, ent, ent, dir, tr.endpos, tr.plane.normal, Worth (ent, 30), Worth (ent, 30), DAMAGE_ENERGY, MOD_HYPERBLASTER);
	PlayerNoise (ent, tr.endpos, PNOISE_IMPACT);
}

/*
==============================================================================

THE WEAPON IN HAND

==============================================================================
*/

static void Best (edict_t *ent)
{
	static const byte	order[] = {Q_LIGHTNING, Q_SUPERNAILGUN, Q_SUPERSHOTGUN, Q_NAILGUN, Q_SHOTGUN, Q_AXE};
	int		i, g;

	for (i=0 ; i<(int)sizeof(order) ; i++)
	{
		g = order[i];
		if (!Has (ent->client, g) || *Ammo (ent->client, g) < guns[g].uses || (g == Q_LIGHTNING && ent->waterlevel > 1))
			continue;
		ent->client->newweapon = FindItemByClassname (guns[g].item);
		return;
	}
}

static void Fire (edict_t *ent, gclient_t *client, int gun)
{
	vec3_t	forward, right, up;
	int		*ammo = Ammo (client, gun);

	AngleVectors (client->v_angle, forward, right, up);
	if (client->quad_framenum > level.framenum && gun != Q_NAILGUN && gun != Q_SUPERNAILGUN && gun != Q_LIGHTNING)
		gi.sound (ent, CHAN_BODY, gi.soundindex ("quake:items/damage3.wav"), 1, ATTN_NORM, 0);
	client->quake_attack = level.time + guns[gun].reload;
	client->anim_priority = ANIM_ATTACK;
	ent->s.frame = FRAME_attack1 - 1;
	client->anim_end = FRAME_attack8;
	switch (gun)
	{
	case Q_AXE:
		Sound (ent, "quake:weapons/ax1.wav");
		client->ps.gunframe = client->machinegun_shots++ & 1 ? 5 : 1;
		return;						// it's the third frame that hits
	case Q_SHOTGUN:
		Sound (ent, "quake:weapons/guncock.wav");
		*ammo -= 1;
		FireBullets (ent, 6, forward, 0.04, 0.04);
		break;
	case Q_SUPERSHOTGUN:
		Sound (ent, "quake:weapons/shotgn2.wav");
		*ammo -= 2;
		FireBullets (ent, 14, forward, 0.14, 0.08);
		break;
	case Q_NAILGUN:
	case Q_SUPERNAILGUN:
		if (gun == Q_SUPERNAILGUN && *ammo >= 2)
		{
			Sound (ent, "quake:weapons/spike2.wav");
			*ammo -= 2;
			FireNail (ent, forward, right, true);
		}
		else
		{
			Sound (ent, "quake:weapons/rocket1i.wav");
			*ammo -= 1;
			FireNail (ent, forward, right, false);
		}
		client->ps.gunframe = client->ps.gunframe % 8 + 1;
		break;
	case Q_GRENADES:
		Sound (ent, "quake:weapons/grenade.wav");
		*ammo -= 1;
		FireGrenade (ent, forward, right, up);
		break;
	case Q_ROCKETS:
		Sound (ent, "quake:weapons/sgun1.wav");
		*ammo -= 1;
		FireRocket (ent, forward);
		break;
	case Q_LIGHTNING:
		if (client->quake_hum <= level.time)
		{	// its hum, begun again as it runs out
			Sound (ent, client->ps.gunframe ? "quake:weapons/lhit.wav" : "quake:weapons/lstart.wav");
			client->quake_hum = level.time + 0.6;
		}
		*ammo -= 1;
		FireLightning (ent, forward, ammo);
		client->ps.gunframe = client->ps.gunframe % 4 + 1;
		break;
	}
	if (gun != Q_NAILGUN && gun != Q_SUPERNAILGUN && gun != Q_LIGHTNING)
		client->ps.gunframe = 1;
	client->quake_flashes++;
	PlayerNoise (ent, ent->s.origin, PNOISE_WEAPON);
}

// Once for each tenth of a second
void Quake_Weapon (edict_t *ent)
{
	gclient_t	*client = ent->client;
	int			gun = Gun (client->pers.weapon), last;
	vec3_t		forward;

	if (ent->deadflag || gun < 0)
		return;
	if (client->newweapon)
	{	// at once, but for what the last one has still to do
		if (client->quake_attack > level.time + 0.05)
			return;
		client->quake_hum = 0;
		ChangeWeapon (ent);
		client->machinegun_shots = 0;
		gun = Gun (client->pers.weapon);
		if (gun < 0)
			return;
	}

	last = gun == Q_AXE ? (client->ps.gunframe > 4 ? 8 : 4) : 6;
	if (gun == Q_NAILGUN || gun == Q_SUPERNAILGUN || gun == Q_LIGHTNING)
		;
	else if (client->ps.gunframe && client->ps.gunframe < last)
		client->ps.gunframe++;
	else
		client->ps.gunframe = 0;
	if (gun == Q_AXE && (client->ps.gunframe == 3 || client->ps.gunframe == 7))
	{
		AngleVectors (client->v_angle, forward, NULL, NULL);
		FireAxe (ent, forward);
	}

	if (!((client->latched_buttons | client->buttons) & BUTTON_ATTACK))
	{
		if (gun == Q_NAILGUN || gun == Q_SUPERNAILGUN || gun == Q_LIGHTNING)
			client->ps.gunframe = 0;
		if (gun == Q_LIGHTNING)
			client->quake_hum = 0;
		return;
	}
	if (client->quake_attack > level.time + 0.05)
		return;
	client->latched_buttons &= ~BUTTON_ATTACK;
	if (*Ammo (client, gun) < (gun == Q_SUPERNAILGUN ? 1 : guns[gun].uses))
	{
		client->ps.gunframe = 0;
		client->quake_hum = 0;
		Best (ent);
		return;
	}
	Fire (ent, client, gun);
}

void Quake_Use (edict_t *ent, gitem_t *item)
{
	int		gun = Gun (item);

	if (gun < 0 || item == ent->client->pers.weapon)
		return;
	if (*Ammo (ent->client, gun) < (gun == Q_SUPERNAILGUN ? 1 : guns[gun].uses))
		gi.cprintf (ent, PRINT_HIGH, "not enough ammo.\n");
	else
		ent->client->newweapon = item;
}

/*
==============================================================================

THINGS TO PICK UP

==============================================================================
*/

static void Got (edict_t *ent, char *what)
{
	gi.cprintf (ent, PRINT_HIGH, "You got the %s\n", what);
}

static qboolean Fill (edict_t *ent, char *classname, int count)
{
	return Add_Ammo (ent, FindItemByClassname (classname), count);
}

static qboolean PickupWeapon (edict_t *ent, edict_t *other)
{
	int			i, gun = Gun (ent->item);
	gclient_t	*client = other->client;
	gitem_t		*item;
	qboolean	had;

	for (i=0 ; gun < 0 && i<(int)(sizeof(pairs)/sizeof(pairs[0])) ; i++)
		if (!strcmp (pairs[i].item, ent->item->classname))
			gun = Gun (FindItemByClassname (pairs[i].as));
	if (gun < 0)
		return false;
	item = FindItemByClassname (guns[gun].item);
	had = client->pers.inventory[ITEM_INDEX(item)] > 0;
	client->pers.inventory[ITEM_INDEX(item)] = 1;
	if (guns[gun].ammo)
		Fill (other, guns[gun].ammo, guns[gun].comes);
	Got (other, guns[gun].name);
	if (!had)
		client->newweapon = item;
	return true;
}

static qboolean PickupAmmo (edict_t *ent, edict_t *other)
{
	int		i, count;

	for (i=0 ; i<(int)(sizeof(pairs)/sizeof(pairs[0])) ; i++)
		if (pairs[i].count && !strcmp (pairs[i].item, ent->item->classname))
		{
			// what somebody drops, or a map counts, is in Quake II's own measure
			count = ent->count && ent->item->quantity ? ceil ((float)ent->count * pairs[i].count / ent->item->quantity) : pairs[i].count;
			if (!Fill (other, pairs[i].as, count))
				return false;
			gi.cprintf (other, PRINT_HIGH, "You got the %s\n", pairs[i].name);
			return true;
		}
	return false;
}

static qboolean PickupPack (edict_t *ent, edict_t *other)
{
	qboolean	big = !strcmp (ent->item->classname, "item_pack");

	Fill (other, "ammo_shells", 20);
	Fill (other, "ammo_bullets", 50);
	if (big)
	{
		Fill (other, "ammo_cells", 30);
		Fill (other, "ammo_rockets", 10);
	}
	gi.cprintf (other, PRINT_HIGH, "You get a backpack\n");
	return true;
}

// Whichever would save the most, and never two together
static qboolean PickupArmor (edict_t *ent, edict_t *other)
{
	gitem_armor_t	*was, *is = NULL;
	int		*have = other->client->pers.inventory, old = ArmorIndex (other), new;

	was = old == body_armor_index ? &bodyarmor_info : old == combat_armor_index ? &combatarmor_info : &jacketarmor_info;
	if (ent->item->tag == ARMOR_SHARD)
	{
		have[old ? old : jacket_armor_index] += 2;
		return true;
	}
	if (!strcmp (ent->item->classname, "item_armor_body") || !strcmp (ent->item->classname, "item_power_shield"))
		is = &bodyarmor_info, new = body_armor_index;
	else if (!strcmp (ent->item->classname, "item_armor_jacket"))
		is = &jacketarmor_info, new = jacket_armor_index;
	else
		is = &combatarmor_info, new = combat_armor_index;
	if (old && was->normal_protection * have[old] >= is->normal_protection * is->base_count)
		return false;
	if (old)
		have[old] = 0;
	have[new] = is->base_count;
	gi.cprintf (other, PRINT_HIGH, "You got armor\n");
	return true;
}

// Quake's begin as they're touched
static qboolean PickupPowerup (edict_t *ent, edict_t *other)
{
	other->client->pers.inventory[ITEM_INDEX(ent->item)]++;
	ent->item->use (other, ent->item);
	Got (other, Quake_ItemName (ent->item));
	return true;
}

/*
==============================================================================

THE PLAYER

==============================================================================
*/

char *Quake_ItemName (gitem_t *item)
{
	int		i;

	if (quake_player && item->classname)
	{
		i = Gun (item);
		if (i >= 0)
			return guns[i].name;
		for (i=0 ; i<(int)(sizeof(pairs)/sizeof(pairs[0])) ; i++)
			if (!strcmp (pairs[i].item, item->classname))
				return pairs[i].name;
		if (!strcmp (item->classname, "item_invulnerability"))
			return "Pentagram of Protection";
		if (!strcmp (item->classname, "item_enviro"))
			return "Biosuit";
	}
	return item->pickup_name;
}

static void Rules (void)
{
	static const struct {char *item; qboolean (*pickup) (edict_t *ent, edict_t *other);} others[] =
	{
		{"item_armor_body", PickupArmor}, {"item_armor_combat", PickupArmor}, {"item_armor_jacket", PickupArmor}, {"item_armor_shard", PickupArmor},
		{"item_power_screen", PickupArmor}, {"item_power_shield", PickupArmor}, {"item_quad", PickupPowerup}, {"item_invulnerability", PickupPowerup},
		{"item_silencer", PickupPowerup}, {"item_breather", PickupPowerup}, {"item_enviro", PickupPowerup}, {"item_bandolier", PickupPack},
		{"item_pack", PickupPack},
	};
	gitem_t	*it;
	int		i;

	if (!numids)
	{	// the first time
		if (game.num_items > (int)(sizeof(ids)/sizeof(ids[0])))
			Fail ("the game has too many items");
		numids = game.num_items;
		memcpy (ids, itemlist, numids * sizeof(ids[0]));
		idarmor[0] = jacketarmor_info;
		idarmor[1] = combatarmor_info;
		idarmor[2] = bodyarmor_info;
	}
	memcpy (itemlist, ids, numids * sizeof(ids[0]));
	jacketarmor_info = idarmor[0];
	combatarmor_info = idarmor[1];
	bodyarmor_info = idarmor[2];
	if (quake3_player)
		Quake3_Rules ();
	if (!quake_player)
		return;

	for (i=1, it=itemlist+1 ; i<numids ; i++, it++)
	{
		if (!it->classname)
			continue;
		if (it->flags & IT_WEAPON)
		{
			it->pickup = it->flags & IT_AMMO ? PickupAmmo : PickupWeapon;
			if (Gun (it) < 0)
			{	// it's never carried
				it->flags &= ~IT_WEAPON;
				it->use = NULL;
				it->weaponthink = NULL;
			}
			else
			{
				it->use = Quake_Use;
				it->weaponthink = Quake_Weapon;
				it->ammo = guns[Gun (it)].ammo ? (!strcmp (guns[Gun (it)].ammo, "ammo_shells") ? "Shells" : !strcmp (guns[Gun (it)].ammo, "ammo_bullets")
					? "Bullets" : !strcmp (guns[Gun (it)].ammo, "ammo_cells") ? "Cells" : "Rockets") : NULL;
			}
		}
		else if (it->flags & IT_AMMO)
			it->pickup = PickupAmmo;
	}
	for (i=0 ; i<(int)(sizeof(others)/sizeof(others[0])) ; i++)
		for (it=itemlist+1 ; it<itemlist+numids ; it++)
			if (it->classname && !strcmp (it->classname, others[i].item))
			{
				it->pickup = others[i].pickup;
				if (others[i].pickup == PickupArmor)
					it->use = NULL;
			}
	// Quake's take the same from everything, and are never added to
	jacketarmor_info.base_count = jacketarmor_info.max_count = 100;
	combatarmor_info.base_count = combatarmor_info.max_count = 150;
	bodyarmor_info.base_count = bodyarmor_info.max_count = 200;
	jacketarmor_info.energy_protection = jacketarmor_info.normal_protection;
	combatarmor_info.energy_protection = combatarmor_info.normal_protection;
	bodyarmor_info.energy_protection = bodyarmor_info.normal_protection;
}

void Quake_Begins (gclient_t *client)
{
	if (quake3_player)
		Quake3_Begins (client);
	if (!quake_player)
		return;
	client->pers.max_shells = 100;
	client->pers.max_bullets = 200;
	client->pers.max_rockets = 100;
	client->pers.max_cells = 100;
	client->pers.max_grenades = client->pers.max_slugs = 0;
	client->pers.weapon = FindItemByClassname ("weapon_shotgun");
	client->pers.selected_item = ITEM_INDEX(client->pers.weapon);
	client->pers.inventory[client->pers.selected_item] = 1;
	client->pers.inventory[ITEM_INDEX(FindItemByClassname ("ammo_shells"))] = 25;
}

/*
Another player's weapons are no use to the one who comes next: they begin as
new, with the keys they'd found, for the levels need those.
*/
void Quake_Choose (int whose)
{
	static int			now;
	gclient_t			*client = game.clients;
	client_persistant_t	was;
	int		i;

	if (whose == now && numids)
		return;
	now = whose;
	quake_player = whose == Q2G_PLAYER_QUAKE;
	quake3_player = whose == Q2G_PLAYER_QUAKE3;
	Rules ();
	if (!client || !client->pers.weapon)
		return;						// there's nobody yet
	was = client->pers;
	InitClientPersistant (client);
	memcpy (client->pers.userinfo, was.userinfo, sizeof(was.userinfo));
	memcpy (client->pers.netname, was.netname, sizeof(was.netname));
	client->pers.hand = was.hand;
	client->pers.connected = was.connected;
	client->pers.savedFlags = was.savedFlags & (FL_GODMODE|FL_NOTARGET);
	client->pers.power_cubes = was.power_cubes;
	client->pers.game_helpchanged = was.game_helpchanged;
	client->pers.helpchanged = was.helpchanged;
	for (i=1 ; i<game.num_items ; i++)
		if (itemlist[i].flags & IT_KEY)
			client->pers.inventory[i] = was.inventory[i];
	g_edicts[1].health = client->pers.health;		// which a new level takes them from
	g_edicts[1].max_health = client->pers.max_health;
	g_edicts[1].flags &= ~FL_POWER_ARMOR;
}

void Quake_Falling (edict_t *ent)
{
	float	speed = ent->client->oldvelocity[2];

	if (!ent->groundentity || speed >= -300 || ent->health <= 0)
		return;
	if (ent->watertype & CONTENTS_WATER)
		gi.sound (ent, CHAN_BODY, gi.soundindex ("quake:player/h2ojump.wav"), 1, ATTN_NORM, 0);
	else if (speed < -650)
	{
		ent->s.event = EV_FALLFAR;
		ent->pain_debounce_time = level.time;
		T_Damage (ent, world, world, vec3_origin, ent->s.origin, vec3_origin, 5, 0, 0, MOD_FALLING);
	}
	else
		ent->s.event = EV_FALLSHORT;
}

int Quake_Items (edict_t *ent)
{
	static const int	ammo[4] = {256, 512, 1024, 2048};
	gclient_t	*client = ent->client;
	int			i, items = 0, gun = Gun (client->pers.weapon), armor = ArmorIndex (ent);

	for (i=0 ; i<NUM_GUNS ; i++)
		if (Has (client, i))
			items |= guns[i].bit;
	if (gun == Q_SHOTGUN || gun == Q_SUPERSHOTGUN)
		items |= ammo[0];
	else if (gun == Q_NAILGUN || gun == Q_SUPERNAILGUN)
		items |= ammo[1];
	else if (gun == Q_GRENADES || gun == Q_ROCKETS)
		items |= ammo[2];
	else if (gun == Q_LIGHTNING)
		items |= ammo[3];
	if (armor)
		items |= armor == body_armor_index ? 32768 : armor == combat_armor_index ? 16384 : 8192;
	if (ent->health > ent->max_health)
		items |= 65536;
	if (client->invincible_framenum > level.framenum)
		items |= 1048576;
	if (client->enviro_framenum > level.framenum)
		items |= 2097152;
	if (client->quad_framenum > level.framenum)
		items |= 4194304;
	return items;
}

// for the engine
int Quake_GunBit (edict_t *ent)
{
	int		gun = Gun (ent->client->pers.weapon);

	return gun < 0 ? 0 : guns[gun].bit;
}
