/*
Copyright (C) 2027 the upQuake developers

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
// Optional cross-game death backpacks for local mixed matches.
#include "quakedef.h"
#include "gameplay.h"
#include "sv_bots.h"
#include "sv_player.h"

static cvar_t sv_weapondrops = {"sv_weapondrops", "0"};

typedef struct {
	const arsenal_t *gun;
	int ammo, killer;
	unsigned life, generation;
	qboolean fallback;
	vec3_t origin;
} drop_t;

typedef struct {
	unsigned life;
	int ammo[ARSENAL_COUNT];	// zero unavailable, -1 for weapons with no ammo cost
	const arsenal_t *active, *last;
	string_t model;
	float weaponframe, frame, nextthink;
	func_t think;
} loot_t;

static loot_t held[MAX_SCOREBOARD];
static drop_t pending[MAX_SCOREBOARD], packs[MAX_EDICTS];

static qboolean Enabled (void)
{
	return sv_weapondrops.value && sv.active && standard_quake && sv_mixedgameplay
		&& sv_gameplay != GAMEPLAY_NATIVE && cls.state != ca_dedicated
		&& Bot_MatchActive () && !Bot_TrainingActive ();
}

static qboolean Playing (int n)
{
	return n > 0 && n <= svs.maxclients && svs.clients[n-1].active && !svs.clients[n-1].spectate;
}

static void Equip (edict_t *ent, loot_t *l, const arsenal_t *gun)
{
	if (l->active == gun)
		return;
	if (l->active && l->active->game == GAMEPLAY_QUAKE2)
		SV_Q2ExtraWeapon (ent, 0, 0);
	if (l->active && l->active->game == GAMEPLAY_QUAKE3)
		SV_Q3ExtraWeapon (ent, 0, 0);
	l->active = gun;
	l->model = l->think = 0;
	l->weaponframe = l->frame = l->nextthink = 0;
}

void SV_LootNewMap (void)
{
	memset (held, 0, sizeof(held));
	memset (pending, 0, sizeof(pending));
	memset (packs, 0, sizeof(packs));
}

void SV_LootReset (edict_t *ent)
{
	int n = NUM_FOR_EDICT (ent);
	loot_t *l;
	unsigned life;

	if (n < 1 || n > svs.maxclients)
		return;
	l = &held[n-1];
	life = l->life + 1;
	Equip (ent, l, NULL);
	memset (l, 0, sizeof(*l));
	l->life = life;
}

static float *AmmoField (edict_t *ent, int slot)
{
	switch (slot)
	{
	case 2: case 3: return &ent->v.ammo_shells;
	case 4: case 5: return &ent->v.ammo_nails;
	case 6: case 7: return &ent->v.ammo_rockets;
	default: return &ent->v.ammo_cells;
	}
}

static int NativeAmmo (edict_t *ent, const arsenal_t *gun)
{
	int ammo;
	if (gun->game == GAMEPLAY_QUAKE2)
		return SV_Q2WeaponAmmo (ent, gun->weapon);
	if (gun->game == GAMEPLAY_QUAKE3)
		return SV_Q3WeaponAmmo (ent, gun->weapon);
	if (!((int)ent->v.items & gun->weapon))
		return 0;
	if (gun->weapon == IT_AXE)
		return -1;
	ammo = *AmmoField (ent, gun->slot);
	return ammo >= (gun->slot == 3 || gun->slot == 5 ? 2 : 1) ? ammo : 0;
}

static const arsenal_t *Current (int n)
{
	edict_t *ent = EDICT_NUM (n);
	gameplay_t game = Gameplay_Of (ent);
	int i, w = ent->v.weapon;
	botarms_t arms;

	if (held[n-1].active)
		return held[n-1].active;
	if (game != GAMEPLAY_QUAKE)
	{
		BotSV_Arms (n, &arms);
		w = arms.weapon;
	}
	for (i=0 ; i<ARSENAL_COUNT ; i++)
		if (arsenal[i].game == game && arsenal[i].weapon == w)
			return &arsenal[i];
	return NULL;
}

static int Limit (const arsenal_t *gun)
{
	switch (gun->slot)
	{
	case 0: return gun->game == GAMEPLAY_QUAKE2 ? 50 : 3;
	case 2: case 3: return 10;
	case 6: case 7: case 9: return 5;
	default: return 30;
	}
}

// Killed runs before PlayerDie clears the view weapon and drops the pack.
void SV_LootKilled (edict_t *victim, edict_t *attacker)
{
	int n, k, ammo;
	const arsenal_t *gun;
	drop_t *d;

	if (!Enabled () || victim == attacker)
		return;
	n = NUM_FOR_EDICT (victim);
	k = NUM_FOR_EDICT (attacker);
	if (!Playing (n) || !Playing (k) || attacker->v.health <= 0
		|| (teamplay.value && victim->v.team && victim->v.team == attacker->v.team))
		return;
	gun = Current (n);
	if (!gun || gun->game == Gameplay_Of (attacker))
		return;
	ammo = held[n-1].active ? held[n-1].ammo[gun-arsenal] : NativeAmmo (victim, gun);
	if (!ammo)
		return;
	d = &pending[n-1];
	d->gun = gun;
	d->ammo = ammo > Limit (gun) ? Limit (gun) : ammo;
	d->killer = k;
	d->life = held[k-1].life;
	VectorCopy (victim->v.origin, d->origin);
}

void SV_LootPack (edict_t *pack, edict_t *victim)
{
	int n = NUM_FOR_EDICT (victim), index = NUM_FOR_EDICT (pack);
	drop_t *d;

	if (n < 1 || n > svs.maxclients || !pending[n-1].gun)
		return;
	d = &packs[index];
	*d = pending[n-1];
	d->generation = BotSV_EdictGeneration (index);
	pending[n-1].gun = NULL;
}

// QuakeC skips DropBackpack when all four Quake ammo pools are empty.
void SV_LootFrame (void)
{
	int i;
	for (i=0 ; i<svs.maxclients ; i++)
	{
		edict_t *pack;
		if (!pending[i].gun)
			continue;
		pack = ED_Alloc ();
		pack->v.classname = SVP_Name ("backpack");
		pack->v.movetype = MOVETYPE_TOSS;
		pack->v.solid = SOLID_TRIGGER;
		pack->v.flags = FL_ITEM;
		pack->v.touch = SVP_Function ("BackpackTouch");
		pack->v.think = SVP_Function ("SUB_Remove");
		pack->v.nextthink = sv.time + 120;
		VectorCopy (pending[i].origin, pack->v.origin);
		pack->v.origin[2] -= 24;
		pack->v.velocity[2] = 300;
		SVP_SetModel (pack, "progs/backpack.mdl");
		pack->v.mins[0] = pack->v.mins[1] = -16;
		pack->v.maxs[0] = pack->v.maxs[1] = 16;
		pack->v.maxs[2] = 56;
		VectorSubtract (pack->v.maxs, pack->v.mins, pack->v.size);
		SV_LootPack (pack, EDICT_NUM (i+1));
		packs[NUM_FOR_EDICT (pack)].fallback = true;
		SV_LinkEdict (pack, false);
	}
}

qboolean SV_LootTouch (edict_t *pack, edict_t *ent)
{
	drop_t *d = &packs[NUM_FOR_EDICT (pack)];
	loot_t *l;
	int *ammo;
	if (!d->gun || d->generation != pack->generation)
		return false;
	l = &held[d->killer-1];
	if (!Enabled () || !Playing (d->killer) || l->life != d->life
		|| EDICT_NUM (d->killer)->v.health <= 0)
	{
		d->gun = NULL;
		if (d->fallback)
		{
			ED_Free (pack);
			return true;
		}
		return false;
	}
	if (ent != EDICT_NUM (d->killer))
		return true;
	ammo = &l->ammo[d->gun-arsenal];
	*ammo = d->ammo < 0 ? -1 : fmin (*ammo + d->ammo, Limit (d->gun));
	l->last = d->gun;
	if (!svs.clients[d->killer-1].bot)
		Con_Printf ("Captured %s. Press %d to select its family.\n", d->gun->id, d->gun->slot);
	else
		Con_DPrintf ("Bot %d captured %s\n", d->killer, d->gun->id);
	SVP_Sound (ent, 3, "weapons/lock4.wav", 1);
	d->gun = NULL;
	ED_Free (pack);
	return true;
}

// Let QuakeC own the attack and its delayed animation callbacks. Only the
// borrowed weapon fields travel between frames. Damage and recoil stay real.
static int QuakeWeapon (edict_t *ent, loot_t *l, int ammo)
{
	entvars_t v = ent->v;
	const arsenal_t *gun = l->active;
	float *pool = AmmoField (ent, gun->slot);

	ent->v.weapon = gun->weapon;
	ent->v.items = (int)v.items | gun->weapon;
	ent->v.impulse = 0;
	ent->v.think = l->think;
	ent->v.nextthink = l->nextthink;
	ent->v.frame = l->frame;
	ent->v.ammo_shells = ent->v.ammo_nails = ent->v.ammo_rockets = ent->v.ammo_cells = 0;
	*pool = ent->v.currentammo = ammo < 0 ? 0 : ammo;
	if (!l->model)
		SVP_CallProgs (SVP_Function ("W_SetCurrentAmmo"), ent, sv.edicts);
	SV_RunThink (ent);
	if (ent->v.health > 0 && (ammo < 0 || *pool > 0))
		SVP_CallProgs (SVP_Function ("W_WeaponFrame"), ent, sv.edicts);
	if (ent->v.health <= 0)
		return 0;
	l->think = ent->v.think;
	l->nextthink = ent->v.nextthink;
	l->frame = ent->v.frame;
	if (ammo > 0)
		ammo = NativeAmmo (ent, gun);
	ent->v.weapon = v.weapon;
	ent->v.items = v.items;
	ent->v.impulse = v.impulse;
	ent->v.frame = v.frame;
	ent->v.nextthink = v.nextthink;
	ent->v.think = v.think;
	ent->v.currentammo = v.currentammo;
	ent->v.ammo_shells = v.ammo_shells;
	ent->v.ammo_nails = v.ammo_nails;
	ent->v.ammo_rockets = v.ammo_rockets;
	ent->v.ammo_cells = v.ammo_cells;
	return ammo;
}

qboolean SV_LootBegin (edict_t *ent)
{
	int n = NUM_FOR_EDICT (ent);
	loot_t *l = &held[n-1];
	if (!l->last)
		return false;
	if (!Enabled () || !Playing (n) || ent->v.health <= 0 || SV_SpectateIntermission ())
	{
		SV_LootReset (ent);
		return false;
	}
	if (l->active && !l->ammo[l->active-arsenal])
		Equip (ent, l, NULL);
	if (svs.clients[n-1].bot)
	{
		// Prefer the latest drop, then try any remaining finite supply.
		// An ammo-free weapon would displace the bot's own choice forever.
		if (!l->active && ent->v.button0)
		{
			int i;
			if (l->ammo[l->last-arsenal] > 0)
				Equip (ent, l, l->last);
			for (i=0 ; !l->active && i<ARSENAL_COUNT ; i++)
				if (l->ammo[i] > 0)
					Equip (ent, l, &arsenal[i]);
		}
	}
	else if (ent->v.impulse > 0 && ent->v.impulse <= Q2IMP_BFG)
		Equip (ent, l, NULL);
	return l->active != NULL;
}

void SV_LootFire (edict_t *ent, float attack)
{
	loot_t *l = &held[NUM_FOR_EDICT (ent)-1];
	const arsenal_t *gun = l->active;
	int *ammo;
	string_t model = ent->v.weaponmodel;
	float frame = ent->v.weaponframe;

	ent->v.button0 = attack;
	if (!gun || ent->v.health <= 0 || SV_SpectateIntermission ())
		return;
	ammo = &l->ammo[gun-arsenal];
	ent->v.weaponmodel = l->model;
	ent->v.weaponframe = l->weaponframe;
	if (gun->game == GAMEPLAY_QUAKE2)
		*ammo = SV_Q2ExtraWeapon (ent, gun->weapon, *ammo);
	else if (gun->game == GAMEPLAY_QUAKE3)
		*ammo = SV_Q3ExtraWeapon (ent, gun->weapon, *ammo);
	else
		*ammo = QuakeWeapon (ent, l, *ammo);
	if (ent->v.health > 0)
	{
		l->model = ent->v.weaponmodel;
		l->weaponframe = ent->v.weaponframe;
		ent->v.weaponmodel = model;
		ent->v.weaponframe = frame;
	}
}

void SV_LootView (edict_t *ent, string_t *model, float *frame)
{
	int n = NUM_FOR_EDICT (ent);
	if (n > 0 && n <= svs.maxclients && held[n-1].model && ent->v.health > 0)
	{
		*model = held[n-1].model;
		*frame = held[n-1].weaponframe;
	}
}

qboolean SV_LootKeys (void)
{
	int i;
	if (!held[0].last || !Enabled () || !Playing (1) || EDICT_NUM (1)->v.health <= 0)
		return false;
	for (i=0 ; i<ARSENAL_COUNT ; i++)
		if (held[0].ammo[i])
			return true;
	return false;
}

const char *SV_LootHud (void)
{
	const arsenal_t *gun = held[0].active;
	int ammo;
	if (!gun || !SV_LootKeys ())
		return NULL;
	ammo = held[0].ammo[gun-arsenal];
	if (ammo < 0)
		return va ("%s %s  Unlimited", Gameplay_Short (gun->game), gun->name);
	return va ("%s %s  %d", Gameplay_Short (gun->game), gun->name, ammo);
}

static void LootWeapon_f (void)
{
	edict_t *ent;
	const arsenal_t *current, *gun;
	unsigned available = 0;
	int i, ammo;
	char *arg;

	if (cmd_source != src_command)
		return;
	if (!SV_LootKeys ())
	{
		Con_Printf ("No captured weapons.\n");
		return;
	}
	ent = EDICT_NUM (1);
	current = Current (1);
	if (!current)
		return;
	for (i=0 ; i<ARSENAL_COUNT ; i++)
	{
		gun = &arsenal[i];
		ammo = gun->game == Gameplay_Of (ent) ? NativeAmmo (ent, gun) : held[0].ammo[i];
		if (!ammo)
			continue;
		available |= 1u << i;
		if (Cmd_Argc () == 1)
			Con_Printf ("%c %d  %-14s %s\n", gun == current ? '*' : ' ', gun->slot, gun->id,
				ammo < 0 ? "unlimited" : va ("%d", ammo));
	}
	if (Cmd_Argc () == 1)
		return;
	arg = Cmd_Argv (1);
	if (Cmd_Argc () == 4 && !strcmp (Cmd_Argv (2), ":"))
		arg = va ("%s:%s", arg, Cmd_Argv (3));
	gun = Arsenal_Choose (current, arg, available);
	if (!gun)
	{
		Con_Printf ("Weapon unavailable. Use lootweapon to list weapons.\n");
		return;
	}
	if (gun->game != Gameplay_Of (ent))
		Equip (ent, held, gun);
	else
	{
		Equip (ent, held, NULL);
		ent->v.impulse = gun->game == GAMEPLAY_QUAKE ? gun->slot : gun->weapon;
		if (gun->game == GAMEPLAY_QUAKE2 && gun->weapon == Q2W_BFG)
			ent->v.impulse = Q2IMP_BFG;
		if (gun->game == GAMEPLAY_QUAKE2 && gun->weapon == Q2W_GRENADES)
			ent->v.impulse = Q2IMP_GRENADES;
	}
}

void SV_LootDescribe (void)
{
	int i, ammo;
	if (!Enabled ())
		return;
	for (i=0 ; i<svs.maxclients ; i++)
	{
		const arsenal_t *gun = held[i].active;
		if (!gun || !Playing (i+1))
			continue;
		ammo = held[i].ammo[gun-arsenal];
		Con_Printf ("%s equipped captured %s (%s)\n", svs.clients[i].name, gun->id,
			ammo < 0 ? "unlimited" : va ("%d", ammo));
	}
}

void SV_LootInit (void)
{
	Cvar_RegisterVariable (&sv_weapondrops);
	Cmd_AddCommand ("lootweapon", LootWeapon_f);
}
