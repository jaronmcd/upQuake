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
cl_q2quake3.c -- how a player of Quake III's sees and hears Quake II's own game

As cl_q2quake.c has it for Quake's.  What's lying about is seen as what it's
worth to them, which gameplay.c's table says.
*/

#include "quakedef.h"
#include "q2native.h"
#include "gameplay.h"

#ifdef GLQUAKE

static const struct {const char *model, *classname;} things[] =
{
	{"models/weapons/g_shotg/tris.md2", "weapon_shotgun"},
	{"models/weapons/g_shotg2/tris.md2", "weapon_supershotgun"},
	{"models/weapons/g_machn/tris.md2", "weapon_machinegun"},
	{"models/weapons/g_chain/tris.md2", "weapon_chaingun"},
	{"models/weapons/g_launch/tris.md2", "weapon_grenadelauncher"},
	{"models/weapons/g_rocket/tris.md2", "weapon_rocketlauncher"},
	{"models/weapons/g_hyperb/tris.md2", "weapon_hyperblaster"},
	{"models/weapons/g_rail/tris.md2", "weapon_railgun"},
	{"models/weapons/g_bfg/tris.md2", "weapon_bfg"},
	{"models/items/ammo/shells/medium/tris.md2", "ammo_shells"},
	{"models/items/ammo/bullets/medium/tris.md2", "ammo_bullets"},
	{"models/items/ammo/cells/medium/tris.md2", "ammo_cells"},
	{"models/items/ammo/slugs/medium/tris.md2", "ammo_slugs"},
	{"models/items/ammo/rockets/medium/tris.md2", "ammo_rockets"},
	{"models/items/ammo/grenades/medium/tris.md2", "ammo_grenades"},
	{"models/items/healing/stimpack/tris.md2", "item_health_small"},
	{"models/items/healing/medium/tris.md2", "item_health_medium"},
	{"models/items/healing/large/tris.md2", "item_health_large"},
	{"models/items/mega_h/tris.md2", "item_health_mega"},
	{"models/items/armor/shard/tris.md2", "item_armor_shard"},
	{"models/items/armor/jacket/tris.md2", "item_armor_jacket"},
	{"models/items/armor/combat/tris.md2", "item_armor_combat"},
	{"models/items/armor/body/tris.md2", "item_armor_body"},
	{"models/items/armor/screen/tris.md2", "item_power_screen"},
	{"models/items/armor/shield/tris.md2", "item_power_shield"},
	{"models/items/adrenal/tris.md2", "item_adrenaline"},
	{"models/items/pack/tris.md2", "item_pack"},
	{"models/items/band/tris.md2", "item_bandolier"},
	{"models/items/quaddama/tris.md2", "item_quad"},
	{"models/items/invulner/tris.md2", "item_invulnerability"},
	{"models/items/enviro/tris.md2", "item_enviro"},
};
#define	NUM_THINGS	((int)(sizeof(things)/sizeof(things[0])))

static const char *Look (int i)
{
	static char		names[NUM_THINGS][MAX_QPATH];
	const q3pair_t	*pair = Gameplay_Pair3 (things[i].classname, 0);

	if (!pair)
		return NULL;
	snprintf (names[i], sizeof(names[0]), Q3_ITEMS "1:%s", pair->quake3);
	return names[i];
}

const char *CL_Q2Q3Look (const char *model)
{
	int		i;

	for (i=0 ; i<NUM_THINGS ; i++)
		if (!strcmp (things[i].model, model))
			return Look (i);
	return NULL;
}

// All of them in turn, with what they hold and fire, then NULL
const char *CL_Q2Q3Model (int n)
{
	static const char	*const own[] = {Q3_BODIES "1", Q3_BODIES "2", Q3_BODIES "3", Q3_BODIES "4", Q3_BODIES "5", Q3_BODIES "6",
		Q3_BODIES "7", Q3_BODIES "8", Q3_BODIES "9", Q3_MISSILES "4", Q3_MISSILES "5", Q3_MISSILES "8", Q3_MISSILES "9"};
	const int	num = sizeof(own)/sizeof(own[0]);

	return n < num ? own[n] : n - num < NUM_THINGS ? Look (n - num) : NULL;
}

// by how their names begin; %i is any of so many
static const struct {const char *quake2, *quake3; int any;} sounds[] =
{
	{"*pain25", "q3:player/sarge/pain25_1.wav"},
	{"*pain50", "q3:player/sarge/pain50_1.wav"},
	{"*pain75", "q3:player/sarge/pain75_1.wav"},
	{"*pain", "q3:player/sarge/pain100_1.wav"},
	{"*death", "q3:player/sarge/death%i.wav", 3},
	{"*gurp", "q3:player/gurp%i.wav", 2},
	{"*jump1.wav", "q3:player/sarge/jump1.wav"},
	{"player/step", ""},				// they've their own
	{"player/watr_in.wav", "q3:player/watr_in.wav"},
	{"player/watr_out.wav", "q3:player/watr_out.wav"},
	{"player/watr_un.wav", "q3:player/watr_un.wav"},
	{"player/drown1.wav", "q3:player/sarge/drown.wav"},
	{"player/gasp", "q3:player/sarge/gasp.wav"},
	{"player/burn", "q3:player/sarge/pain50_1.wav"},
	{"misc/udeath.wav", "q3:player/gibsplt1.wav"},
	{"items/damage2.wav", "q3:items/wearoff.wav"},
	{"items/airout.wav", "q3:items/wearoff.wav"},
};

const char *CL_Q2Q3Sound (const char *name)
{
	static char	as[MAX_QPATH];
	int			i;

	for (i=0 ; i<(int)(sizeof(sounds)/sizeof(sounds[0])) ; i++)
		if (!strncmp (name, sounds[i].quake2, strlen (sounds[i].quake2)))
		{
			if (!sounds[i].any)
				return sounds[i].quake3;
			snprintf (as, sizeof(as), sounds[i].quake3, 1 + rand () % sounds[i].any);
			return as;
		}
	return name;
}

#endif
