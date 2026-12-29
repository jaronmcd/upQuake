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
cl_q2quake.c -- how a player of Quake's sees and hears Quake II's own game

The level and its monsters are Quake II's.  What's lying about for the player,
what they hear of themselves and their body are Quake's, by the names the game
has for its own.  What each is worth is in q2quake.c.
*/

#include "quakedef.h"
#include "q2native.h"

#ifdef GLQUAKE

#define	BOX		{-16, -16, -15}		// a .bsp's corner, from the middle of the game's box
#define	BASE	{0, 0, 9}			// a model that stands 24 above its own middle

static const q2qlook_t	looks[] =
{
	{"models/weapons/g_shotg/tris.md2", "maps/b_shell0.bsp", 0, BOX},		// Quake's players have that one already
	{"models/weapons/g_shotg2/tris.md2", "progs/g_shot.mdl", 0, BASE},
	{"models/weapons/g_machn/tris.md2", "progs/g_nail.mdl", 0, BASE},
	{"models/weapons/g_chain/tris.md2", "progs/g_nail2.mdl", 0, BASE},
	{"models/weapons/g_launch/tris.md2", "progs/g_rock.mdl", 0, BASE},
	{"models/weapons/g_rocket/tris.md2", "progs/g_rock2.mdl", 0, BASE},
	{"models/weapons/g_hyperb/tris.md2", "progs/g_light.mdl", 0, BASE},
	{"models/weapons/g_rail/tris.md2", "progs/g_light.mdl", 0, BASE},
	{"models/weapons/g_bfg/tris.md2", "progs/g_light.mdl", 0, BASE},
	{"models/items/ammo/shells/medium/tris.md2", "maps/b_shell0.bsp", 0, BOX},
	{"models/items/ammo/bullets/medium/tris.md2", "maps/b_nail0.bsp", 0, BOX},
	{"models/items/ammo/cells/medium/tris.md2", "maps/b_batt0.bsp", 0, BOX},
	{"models/items/ammo/slugs/medium/tris.md2", "maps/b_batt0.bsp", 0, BOX},
	{"models/items/ammo/rockets/medium/tris.md2", "maps/b_rock0.bsp", 0, BOX},
	{"models/items/ammo/grenades/medium/tris.md2", "maps/b_rock0.bsp", 0, BOX},
	{"models/items/healing/stimpack/tris.md2", "maps/b_bh10.bsp", 0, BOX},
	{"models/items/healing/medium/tris.md2", "maps/b_bh10.bsp", 0, BOX},
	{"models/items/healing/large/tris.md2", "maps/b_bh25.bsp", 0, BOX},
	{"models/items/mega_h/tris.md2", "maps/b_bh100.bsp", 0, BOX},
	{"models/items/armor/jacket/tris.md2", "progs/armor.mdl", 0, BASE},
	{"models/items/armor/combat/tris.md2", "progs/armor.mdl", 1, BASE},
	{"models/items/armor/body/tris.md2", "progs/armor.mdl", 2, BASE},
	{"models/items/armor/screen/tris.md2", "progs/armor.mdl", 1, BASE},
	{"models/items/armor/shield/tris.md2", "progs/armor.mdl", 2, BASE},
	{"models/items/pack/tris.md2", "progs/backpack.mdl", 0, {0, 0, -15}},
	{"models/items/band/tris.md2", "progs/backpack.mdl", 0, {0, 0, -15}},
	{"models/items/quaddama/tris.md2", "progs/quaddama.mdl", 0, BASE},
	{"models/items/invulner/tris.md2", "progs/invulner.mdl", 0, BASE},
	{"models/items/enviro/tris.md2", "progs/suit.mdl", 0, BASE},
};

const q2qlook_t *CL_Q2QLook (const char *model)
{
	int		i;

	for (i=0 ; i<(int)(sizeof(looks)/sizeof(looks[0])) ; i++)
		if (!strcmp (looks[i].quake2, model))
			return &looks[i];
	return NULL;
}

const char *CL_Q2QModel (int n)
{
	return n < (int)(sizeof(looks)/sizeof(looks[0])) ? looks[n].quake : NULL;
}

// by how their names begin; %i is any of so many
static const struct {const char *quake2, *quake; int any;} sounds[] =
{
	{"*jump1.wav", "player/plyrjmp8.wav"},
	{"*pain", "player/pain%i.wav", 6},
	{"*death", "player/death%i.wav", 5},
	{"*gurp", "player/drown%i.wav", 2},
	{"*fall", "player/land2.wav"},
	{"player/land1.wav", "player/land.wav"},
	{"player/step", ""},				// Quake's have none
	{"player/lava_in.wav", "player/inlava.wav"},
	{"player/watr_in.wav", "player/inh2o.wav"},
	{"player/watr_out.wav", "misc/outwater.wav"},
	{"player/watr_un.wav", ""},
	{"player/drown1.wav", "player/h2odeath.wav"},
	{"player/gasp", "player/gasp%i.wav", 2},
	{"player/burn", "player/lburn%i.wav", 2},
	{"misc/udeath.wav", "player/udeath.wav"},
	{"misc/w_pkup.wav", "weapons/pkup.wav"},
	{"misc/am_pkup.wav", "weapons/lock4.wav"},
	{"misc/ar", "items/armor1.wav"},
	{"items/pkup.wav", "weapons/lock4.wav"},
	{"items/s_health.wav", "items/r_item1.wav"},
	{"items/n_health.wav", "items/r_item1.wav"},
	{"items/l_health.wav", "items/health1.wav"},
	{"items/m_health.wav", "items/r_item2.wav"},
	{"items/damage.wav", "items/damage.wav"},
	{"items/damage2.wav", "items/damage2.wav"},
	{"items/protect.wav", "items/protect.wav"},
	{"items/protect2.wav", "items/protect2.wav"},
	{"items/protect4.wav", "items/protect3.wav"},
	{"items/airout.wav", "items/suit2.wav"},
};

const char *CL_Q2QSound (const char *name)
{
	static char	as[MAX_QPATH];
	int			i;

	for (i=0 ; i<(int)(sizeof(sounds)/sizeof(sounds[0])) ; i++)
	{
		if (strncmp (name, sounds[i].quake2, strlen (sounds[i].quake2)))
			continue;
		if (!sounds[i].quake[0])
			return "";
		strcpy (as, "quake:");
		if (sounds[i].any)
			snprintf (as + 6, sizeof(as) - 6, sounds[i].quake, 1 + rand () % sounds[i].any);
		else
			snprintf (as + 6, sizeof(as) - 6, "%s", sounds[i].quake);
		return as;
	}
	return name;
}

// Runs of frames in Quake II's body, and those of Quake's that do the same
int CL_Q2QBody (int frame)
{
	static const struct {short first, last, quake, count;} runs[] =
	{
		{0, 39, 12, 5}, {40, 45, 6, 6}, {46, 53, 113, 6}, {54, 65, 35, 6}, {66, 71, 6, 1},
		{135, 153, 12, 5}, {154, 159, 6, 6}, {160, 168, 113, 6}, {169, 172, 35, 6}, {173, 177, 61, 9},
		{178, 183, 50, 11}, {184, 189, 61, 9}, {190, 197, 85, 9},
	};
	int		i, at;

	for (i=0 ; i<(int)(sizeof(runs)/sizeof(runs[0])) ; i++)
		if (frame >= runs[i].first && frame <= runs[i].last)
		{
			at = frame - runs[i].first;
			if (frame >= 173)		// a death ends where Quake's does
				at = at * (runs[i].count - 1) / (runs[i].last - runs[i].first);
			return runs[i].quake + at % runs[i].count;
		}
	return 12;
}

#endif
