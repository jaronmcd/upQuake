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
// Arsenal by family. The stable names also work in binds and saved preferences.
#include "quakedef.h"
#include "gameplay.h"

const arsenal_t arsenal[ARSENAL_COUNT] = {
	{1, GAMEPLAY_QUAKE, IT_AXE, "q1:axe", "Axe", "Q1"},
	{1, GAMEPLAY_QUAKE3, Q3W_GAUNTLET, "q3:gauntlet", "Gauntlet", "Q3"},
	{2, GAMEPLAY_QUAKE, IT_SHOTGUN, "q1:shotgun", "Shotgun", "Q1"},
	{2, GAMEPLAY_QUAKE2, Q2W_SHOTGUN, "q2:shotgun", "Shotgun", "Q2"},
	{2, GAMEPLAY_QUAKE3, Q3W_SHOTGUN, "q3:shotgun", "Shotgun", "Q3"},
	{3, GAMEPLAY_QUAKE, IT_SUPER_SHOTGUN, "q1:ssg", "Super shotgun", "Q1"},
	{3, GAMEPLAY_QUAKE2, Q2W_SUPERSHOTGUN, "q2:ssg", "Super shotgun", "Q2"},
	{4, GAMEPLAY_QUAKE, IT_NAILGUN, "q1:nailgun", "Nailgun", "Q1"},
	{4, GAMEPLAY_QUAKE2, Q2W_MACHINEGUN, "q2:mg", "Machinegun", "Q2"},
	{4, GAMEPLAY_QUAKE3, Q3W_MACHINEGUN, "q3:mg", "Machinegun", "Q3"},
	{5, GAMEPLAY_QUAKE, IT_SUPER_NAILGUN, "q1:sng", "Super nailgun", "Q1"},
	{5, GAMEPLAY_QUAKE2, Q2W_CHAINGUN, "q2:chaingun", "Chaingun", "Q2"},
	{6, GAMEPLAY_QUAKE, IT_GRENADE_LAUNCHER, "q1:grenade", "Grenade launcher", "Q1"},
	{6, GAMEPLAY_QUAKE2, Q2W_GRENADELAUNCHER, "q2:grenade", "Grenade launcher", "Q2"},
	{6, GAMEPLAY_QUAKE3, Q3W_GRENADELAUNCHER, "q3:grenade", "Grenade launcher", "Q3"},
	{6, GAMEPLAY_QUAKE2, Q2W_GRENADES, "q2:hand", "Hand grenades", "Q2 Hand"},
	{7, GAMEPLAY_QUAKE, IT_ROCKET_LAUNCHER, "q1:rocket", "Rocket launcher", "Q1"},
	{7, GAMEPLAY_QUAKE2, Q2W_ROCKETLAUNCHER, "q2:rocket", "Rocket launcher", "Q2"},
	{7, GAMEPLAY_QUAKE3, Q3W_ROCKETLAUNCHER, "q3:rocket", "Rocket launcher", "Q3"},
	{8, GAMEPLAY_QUAKE, IT_LIGHTNING, "q1:lightning", "Lightning gun", "Q1"},
	{8, GAMEPLAY_QUAKE3, Q3W_LIGHTNING, "q3:lightning", "Lightning gun", "Q3"},
	{8, GAMEPLAY_QUAKE2, Q2W_BLASTER, "q2:blaster", "Blaster", "Q2 B"},
	{8, GAMEPLAY_QUAKE2, Q2W_HYPERBLASTER, "q2:hyper", "Hyperblaster", "Q2 HB"},
	{8, GAMEPLAY_QUAKE3, Q3W_PLASMAGUN, "q3:plasma", "Plasma gun", "Q3 P"},
	{9, GAMEPLAY_QUAKE2, Q2W_RAILGUN, "q2:railgun", "Railgun", "Q2"},
	{9, GAMEPLAY_QUAKE3, Q3W_RAILGUN, "q3:railgun", "Railgun", "Q3"},
	{0, GAMEPLAY_QUAKE2, Q2W_BFG, "q2:bfg", "BFG10K", "Q2"},
	{0, GAMEPLAY_QUAKE3, Q3W_BFG, "q3:bfg", "BFG", "Q3"}
};
#define GUNS ((int)(sizeof(arsenal) / sizeof(arsenal[0])))

static cvar_t preferred[10] = {
	{"cl_weapon0", "", true}, {"cl_weapon1", "", true}, {"cl_weapon2", "", true},
	{"cl_weapon3", "", true}, {"cl_weapon4", "", true}, {"cl_weapon5", "", true},
	{"cl_weapon6", "", true}, {"cl_weapon7", "", true}, {"cl_weapon8", "", true},
	{"cl_weapon9", "", true}
};

void Arsenal_Init (void)
{
	int i;
	for (i=0 ; i<10 ; i++)
		Cvar_RegisterVariable (&preferred[i]);
}

void Arsenal_List (void)
{
	int i;
	for (i=0 ; i<GUNS ; i++)
		if (Gameplay_Weapons (arsenal[i].game))
			Con_Printf ("%d  %-14s %s\n", arsenal[i].slot, arsenal[i].id, arsenal[i].name);
}

static const arsenal_t *Family (int slot, unsigned available)
{
	int i;
	const arsenal_t *first = NULL;

	for (i=0 ; i<GUNS ; i++)
		if (arsenal[i].slot == slot && (available & (1u << i)))
		{
			if (!Q_strcasecmp (arsenal[i].id, preferred[slot].string))
				return &arsenal[i];
			if (!first)
				first = &arsenal[i];
		}
	return first;
}

const arsenal_t *Arsenal_Choose (const arsenal_t *current, char *arg, unsigned available)
{
	const arsenal_t *pick = NULL;
	int i, dir, slot;

	// On entry, keep the exact gun if possible, then try the same family.
	if (!arg)
	{
		if (current && (available & (1u << (current - arsenal))))
			return current;
		if (current && (pick = Family (current->slot, available)) != NULL)
			return pick;
		return Family (2, available);
	}
	if (!Q_strcasecmp (arg, "next") || !Q_strcasecmp (arg, "prev"))
	{
		dir = !Q_strcasecmp (arg, "next") ? 1 : -1;
		slot = current->slot;
		for (i=0 ; i<10 && !pick ; i++)
		{
			slot = (slot + dir + 10) % 10;
			pick = Family (slot, available);
		}
		return pick;
	}
	if (arg[0] >= '0' && arg[0] <= '9' && !arg[1])
	{
		if (current->slot != arg[0] - '0')
			return Family (arg[0] - '0', available);
		arg = "variantnext";
	}
	if (!Q_strcasecmp (arg, "variantnext") || !Q_strcasecmp (arg, "variantprev"))
	{
		int at = current - arsenal;
		dir = !Q_strcasecmp (arg, "variantnext") ? 1 : -1;
		for (i=0 ; i<GUNS ; i++)
		{
			at = (at + dir + GUNS) % GUNS;
			if (arsenal[at].slot == current->slot && (available & (1u << at)))
			{
				pick = &arsenal[at];
				break;
			}
		}
	}
	else
		for (i=0 ; i<GUNS ; i++)
			if (!Q_strcasecmp (arsenal[i].id, arg) && (available & (1u << i)))
				pick = &arsenal[i];
	if (pick)
		Cvar_Set (preferred[pick->slot].name, pick->id);
	return pick;
}

const arsenal_t *Arsenal_Select (const arsenal_t *current, char *arg)
{
	unsigned available = 0;
	int i;

	for (i=0 ; i<GUNS ; i++)
		if (Gameplay_Weapons (arsenal[i].game))
			available |= 1u << i;
	return Arsenal_Choose (current, arg, available);
}

void Arsenal_Strip (const arsenal_t *current, char *line, int size)
{
	static const char *family[] = {"BFG", "Melee", "Shotgun", "Double", "Rapid", "Heavy", "Grenades", "Rockets", "Energy", "Rail"};
	int i, used = snprintf (line, size, "%d %s ", current->slot, family[current->slot]);
	for (i=0 ; i<GUNS && used<size ; i++)
		if (arsenal[i].slot == current->slot && Gameplay_Weapons (arsenal[i].game))
			used += snprintf (line+used, size-used, &arsenal[i] == current ? "[%s]" : " %s ", arsenal[i].variant);
}
