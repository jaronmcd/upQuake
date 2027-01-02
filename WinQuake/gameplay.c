/*
Copyright (C) 1997-2001 Id Software, Inc.
Copyright (C) 2026 the upQuake developers
Modified by the upQuake developers on 2026-12-31.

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
// gameplay.c -- whose game the player plays, and the other games' own files for it

#ifdef GLQUAKE
#include <SDL.h>
#endif
#include "quakedef.h"
#include "q2native.h"
#include "gameplay.h"
#include "gamedata.h"
#include "map_quake2.h"
#include "q2_art.h"
#include "sv_bots.h"

cvar_t		gameplay = {"gameplay", "authentic", true};
cvar_t		sv_botgameplay = {"sv_botgameplay", "same", true};
gameplay_t	sv_gameplay;
qboolean	sv_mixedgameplay;
static gameplay_t	botgames[MAX_SCOREBOARD];	// by client slot, whoever's in it
static unsigned		weapons;					// includes the local camera, independent of the roster
static unsigned		running;					// a bit for each gameplay_t someone here may play

static int			forced = GAMEPLAY_ASKED;
static gamedata_t	*q2data;
static char			q2root[GAMEDATA_PATH];
static byte			q2colors[768];

#define	ROTATE		8				// EF_ROTATE
#define	CORNER		{16, 16, 15}	// Quake's box begins at its corner
#define	FLOOR		{0, 0, 15}		// at the middle of its base
#define	RAISED		{0, 0, -9}		// 24 above that

// id's itemlist (game/g_items.c)
const q2item_t	q2_items[] =
{
	{"weapon_shotgun", Q2I_WEAPON, Q2W_SHOTGUN, 0, 30, "q2:models/weapons/g_shotg/tris.md2", "q2:misc/w_pkup.wav", "w_shotgun", "Shotgun", FLOOR, ROTATE},
	{"weapon_supershotgun", Q2I_WEAPON, Q2W_SUPERSHOTGUN, 0, 30, "q2:models/weapons/g_shotg2/tris.md2", "q2:misc/w_pkup.wav", "w_sshotgun", "Super Shotgun", FLOOR, ROTATE},
	{"weapon_machinegun", Q2I_WEAPON, Q2W_MACHINEGUN, 0, 30, "q2:models/weapons/g_machn/tris.md2", "q2:misc/w_pkup.wav", "w_machinegun", "Machinegun", FLOOR, ROTATE},
	{"weapon_chaingun", Q2I_WEAPON, Q2W_CHAINGUN, 0, 30, "q2:models/weapons/g_chain/tris.md2", "q2:misc/w_pkup.wav", "w_chaingun", "Chaingun", FLOOR, ROTATE},
	{"weapon_grenadelauncher", Q2I_WEAPON, Q2W_GRENADELAUNCHER, 0, 30, "q2:models/weapons/g_launch/tris.md2", "q2:misc/w_pkup.wav", "w_glauncher", "Grenade Launcher", FLOOR, ROTATE},
	{"weapon_rocketlauncher", Q2I_WEAPON, Q2W_ROCKETLAUNCHER, 0, 30, "q2:models/weapons/g_rocket/tris.md2", "q2:misc/w_pkup.wav", "w_rlauncher", "Rocket Launcher", FLOOR, ROTATE},
	{"weapon_hyperblaster", Q2I_WEAPON, Q2W_HYPERBLASTER, 0, 30, "q2:models/weapons/g_hyperb/tris.md2", "q2:misc/w_pkup.wav", "w_hyperblaster", "HyperBlaster", FLOOR, ROTATE},
	{"weapon_railgun", Q2I_WEAPON, Q2W_RAILGUN, 0, 30, "q2:models/weapons/g_rail/tris.md2", "q2:misc/w_pkup.wav", "w_railgun", "Railgun", FLOOR, ROTATE},
	{"weapon_bfg", Q2I_WEAPON, Q2W_BFG, 0, 30, "q2:models/weapons/g_bfg/tris.md2", "q2:misc/w_pkup.wav", "w_bfg", "BFG10K", FLOOR, ROTATE},
	{"ammo_shells", Q2I_AMMO, Q2A_SHELLS, 10, 30, "q2:models/items/ammo/shells/medium/tris.md2", "q2:misc/am_pkup.wav", "a_shells", "Shells", CORNER, 0},
	{"ammo_bullets", Q2I_AMMO, Q2A_BULLETS, 50, 30, "q2:models/items/ammo/bullets/medium/tris.md2", "q2:misc/am_pkup.wav", "a_bullets", "Bullets", CORNER, 0},
	{"ammo_cells", Q2I_AMMO, Q2A_CELLS, 50, 30, "q2:models/items/ammo/cells/medium/tris.md2", "q2:misc/am_pkup.wav", "a_cells", "Cells", CORNER, 0},
	{"ammo_grenades", Q2I_AMMO, Q2A_GRENADES, 5, 30, "q2:models/items/ammo/grenades/medium/tris.md2", "q2:misc/am_pkup.wav", "a_grenades", "Grenades", CORNER, 0},
	{"ammo_rockets", Q2I_AMMO, Q2A_ROCKETS, 5, 30, "q2:models/items/ammo/rockets/medium/tris.md2", "q2:misc/am_pkup.wav", "a_rockets", "Rockets", CORNER, 0},
	{"ammo_slugs", Q2I_AMMO, Q2A_SLUGS, 10, 30, "q2:models/items/ammo/slugs/medium/tris.md2", "q2:misc/am_pkup.wav", "a_slugs", "Slugs", CORNER, 0},
	{"item_health_small", Q2I_HEALTH, 1, 2, 30, "q2:models/items/healing/stimpack/tris.md2", "q2:items/s_health.wav", "i_health", "Health", FLOOR, 0},
	{"item_health", Q2I_HEALTH, 0, 10, 30, "q2:models/items/healing/medium/tris.md2", "q2:items/n_health.wav", "i_health", "Health", CORNER, 0},
	{"item_health_large", Q2I_HEALTH, 0, 25, 30, "q2:models/items/healing/large/tris.md2", "q2:items/l_health.wav", "i_health", "Health", CORNER, 0},
	{"item_health_mega", Q2I_MEGA, 0, 100, 20, "q2:models/items/mega_h/tris.md2", "q2:items/m_health.wav", "i_health", "Health", CORNER, 0},
	{"item_armor_jacket", Q2I_ARMOR, 1, 0, 20, "q2:models/items/armor/jacket/tris.md2", "q2:misc/ar1_pkup.wav", "i_jacketarmor", "Jacket Armor", FLOOR, ROTATE},
	{"item_armor_combat", Q2I_ARMOR, 2, 0, 20, "q2:models/items/armor/combat/tris.md2", "q2:misc/ar1_pkup.wav", "i_combatarmor", "Combat Armor", FLOOR, ROTATE},
	{"item_armor_body", Q2I_ARMOR, 3, 0, 20, "q2:models/items/armor/body/tris.md2", "q2:misc/ar1_pkup.wav", "i_bodyarmor", "Body Armor", FLOOR, ROTATE},
	{"item_armor_shard", Q2I_SHARD, 0, 2, 20, "q2:models/items/armor/shard/tris.md2", "q2:misc/ar2_pkup.wav", "i_jacketarmor", "Armor Shard", FLOOR, ROTATE},
	{"item_pack", Q2I_PACK, 0, 0, 180, "q2:models/items/pack/tris.md2", "q2:items/pkup.wav", "i_pack", "Ammo Pack", FLOOR, ROTATE},
	{"item_bandolier", Q2I_BANDOLIER, 0, 0, 60, "q2:models/items/band/tris.md2", "q2:items/pkup.wav", "p_bandolier", "Bandolier", FLOOR, ROTATE},
	{"item_adrenaline", Q2I_ADRENALINE, 0, 0, 60, "q2:models/items/adrenal/tris.md2", "q2:items/pkup.wav", "p_adrenaline", "Adrenaline", FLOOR, ROTATE},
	{"item_silencer", Q2I_HELD, Q2H_SILENCER, 0, 30, "q2:models/items/silencer/tris.md2", "q2:items/pkup.wav", "p_silencer", "Silencer", FLOOR, ROTATE},
	{"item_quad", Q2I_HELD, Q2H_QUAD, 0, 60, "q2:models/items/quaddama/tris.md2", "q2:items/pkup.wav", "p_quad", "Quad Damage", RAISED, ROTATE},
	{"item_invulnerability", Q2I_HELD, Q2H_INVULNERABILITY, 0, 300, "q2:models/items/invulner/tris.md2", "q2:items/pkup.wav", "p_invulnerability", "Invulnerability", RAISED, ROTATE},
	{"item_enviro", Q2I_HELD, Q2H_ENVIRO, 0, 60, "q2:models/items/enviro/tris.md2", "q2:items/pkup.wav", "p_envirosuit", "Environment Suit", RAISED, ROTATE},
	{"item_breather", Q2I_HELD, Q2H_BREATHER, 0, 60, "q2:models/items/breather/tris.md2", "q2:items/pkup.wav", "p_rebreather", "Rebreather", FLOOR, ROTATE},
	{"item_power_screen", Q2I_POWERARMOR, Q2H_SCREEN, 0, 60, "q2:models/items/armor/screen/tris.md2", "q2:misc/ar3_pkup.wav", "i_powerscreen", "Power Screen", FLOOR, ROTATE},
	{"item_power_shield", Q2I_POWERARMOR, Q2H_SHIELD, 0, 60, "q2:models/items/armor/shield/tris.md2", "q2:misc/ar3_pkup.wav", "i_powershield", "Power Shield", FLOOR, ROTATE},
};
const int	num_q2items = sizeof(q2_items) / sizeof(q2_items[0]);

/*
Quake's things as Quake II's.  Ammo is worth about the damage Quake's is, and
health is as much, so that a level is as hard.  Quake III's maps come with
Quake's things too (map_quake3.c).  Keys, runes, the Ring of Shadows, and the
mission packs' Horn of Conjuring, belt and spheres aren't here: QuakeC keeps
those.
*/
static const q2pair_t	pairs[] =
{
	{"weapon_supershotgun", 0, 0, "weapon_supershotgun"},
	{"weapon_nailgun", 0, 0, "weapon_machinegun"},
	{"weapon_supernailgun", 0, 0, "weapon_chaingun"},
	{"weapon_grenadelauncher", 0, 0, "weapon_grenadelauncher"},
	{"weapon_rocketlauncher", 0, 0, "weapon_rocketlauncher"},
	{"weapon_lightning", 0, 0, "weapon_hyperblaster"},
	{"item_shells", 1, 0, "ammo_shells", 10},
	{"item_shells", 1, 1, "ammo_shells", 20},
	{"item_spikes", 1, 0, "ammo_bullets", 25},
	{"item_spikes", 1, 1, "ammo_bullets", 50},
	{"item_rockets", 1, 0, "ammo_rockets", 5, Q2A_GRENADES},
	{"item_rockets", 1, 1, "ammo_rockets", 10, Q2A_GRENADES},
	{"item_cells", 1, 0, "ammo_cells", 10},
	{"item_cells", 1, 1, "ammo_cells", 20},
	{"item_weapon", 9, 1, "ammo_shells", 10},		// an old way to say the same
	{"item_weapon", 9, 9, "ammo_shells", 20},
	{"item_weapon", 12, 4, "ammo_bullets", 25},
	{"item_weapon", 12, 12, "ammo_bullets", 50},
	{"item_weapon", 10, 2, "ammo_rockets", 5, Q2A_GRENADES},
	{"item_weapon", 10, 10, "ammo_rockets", 10, Q2A_GRENADES},
	{"item_health", 3, 0, "item_health_large", 25},
	{"item_health", 1, 1, "item_health", 15},
	{"item_health", 3, 2, "item_health_mega", 100},
	{"item_armor1", 0, 0, "item_armor_jacket"},
	{"item_armor2", 0, 0, "item_armor_combat"},
	{"item_armorInv", 0, 0, "item_armor_body"},
	{"item_artifact_super_damage", 0, 0, "item_quad"},
	{"item_artifact_invulnerability", 0, 0, "item_invulnerability"},
	{"item_artifact_envirosuit", 0, 0, "item_enviro"},
};

// What Scourge of Armagon adds, or has another use for: its laser cannon runs on cells, and the railgun on slugs
static const q2pair_t	hipnoticpairs[] =
{
	{"weapon_laser_gun", 0, 0, "weapon_railgun"},
	{"weapon_mjolnir", 0, 0, "weapon_bfg"},
	{"weapon_proximity_gun", 0, 0, "weapon_grenadelauncher"},
	{"item_cells", 1, 0, "ammo_cells", 10, Q2A_SLUGS, 2},
	{"item_cells", 1, 1, "ammo_cells", 20, Q2A_SLUGS, 4},
	{"item_artifact_wetsuit", 0, 0, "item_breather"},
	{"item_artifact_empathy_shields", 0, 0, "item_power_shield"},
};

// Dissolution of Eternity's.  Its weapons are other ammo for Quake's, and worth more.
static const q2pair_t	roguepairs[] =
{
	{"item_lava_spikes", 1, 0, "ammo_bullets", 40},
	{"item_lava_spikes", 1, 1, "ammo_bullets", 80},
	{"item_multi_rockets", 1, 0, "ammo_rockets", 8, Q2A_GRENADES},
	{"item_multi_rockets", 1, 1, "ammo_rockets", 16, Q2A_GRENADES},
	{"item_plasma", 1, 0, "ammo_cells", 35},
	{"item_plasma", 1, 1, "ammo_cells", 70},
	{"item_powerup_shield", 0, 0, "item_power_shield"},
};

static const q2pair_t *FindPair (const q2pair_t *list, int count, const char *classname, int spawnflags)
{
	int		i;

	for (i=0 ; i<count ; i++)
		if (!strcmp (list[i].quake, classname) && (spawnflags & list[i].mask) == list[i].flags)
			return &list[i];
	return NULL;
}
#define	FIND_PAIR(list)	FindPair (list, sizeof(list) / sizeof(list[0]), classname, spawnflags)

const q2pair_t *Gameplay_Pair (const char *classname, int spawnflags)
{
	const q2pair_t	*pair = hipnotic ? FIND_PAIR (hipnoticpairs) : rogue ? FIND_PAIR (roguepairs) : NULL;

	return pair ? pair : FIND_PAIR (pairs);
}

/*
Quake's things, then Quake II's, as Quake III's.  Everyone has its machinegun
from the start, so Quake's nailguns are two that nobody has, and shells fit
it too, as they fit what a player of Quake's starts with.  Ammo is worth
about the damage it was.  Quake's Pentagram and what else has nothing like it
stays Quake's; of Quake II's, that isn't there.
*/
static const q3pair_t	pairs3[] =
{
	{"weapon_supershotgun", 0, 0, "weapon_shotgun"},
	{"weapon_nailgun", 0, 0, "weapon_plasmagun"},
	{"weapon_supernailgun", 0, 0, "weapon_railgun"},
	{"weapon_grenadelauncher", 0, 0, "weapon_grenadelauncher"},
	{"weapon_rocketlauncher", 0, 0, "weapon_rocketlauncher"},
	{"weapon_lightning", 0, 0, "weapon_lightning"},
	{"item_shells", 1, 0, "ammo_shells", 5, {{Q3W_MACHINEGUN, 25}}},
	{"item_shells", 1, 1, "ammo_shells", 10, {{Q3W_MACHINEGUN, 50}}},
	{"item_spikes", 1, 0, "ammo_cells", 15, {{Q3W_MACHINEGUN, 25}, {Q3W_RAILGUN, 3}}},
	{"item_spikes", 1, 1, "ammo_cells", 30, {{Q3W_MACHINEGUN, 50}, {Q3W_RAILGUN, 5}}},
	{"item_rockets", 1, 0, "ammo_rockets", 5, {{Q3W_GRENADELAUNCHER, 5}}},
	{"item_rockets", 1, 1, "ammo_rockets", 10, {{Q3W_GRENADELAUNCHER, 10}}},
	{"item_cells", 1, 0, "ammo_lightning", 30},
	{"item_cells", 1, 1, "ammo_lightning", 60},
	{"item_weapon", 9, 1, "ammo_shells", 5, {{Q3W_MACHINEGUN, 25}}},
	{"item_weapon", 9, 9, "ammo_shells", 10, {{Q3W_MACHINEGUN, 50}}},
	{"item_weapon", 12, 4, "ammo_cells", 15, {{Q3W_MACHINEGUN, 25}, {Q3W_RAILGUN, 3}}},
	{"item_weapon", 12, 12, "ammo_cells", 30, {{Q3W_MACHINEGUN, 50}, {Q3W_RAILGUN, 5}}},
	{"item_weapon", 10, 2, "ammo_rockets", 5, {{Q3W_GRENADELAUNCHER, 5}}},
	{"item_weapon", 10, 10, "ammo_rockets", 10, {{Q3W_GRENADELAUNCHER, 10}}},
	{"item_health", 3, 0, "item_health"},
	{"item_health", 1, 1, "item_health", 15},
	{"item_health", 3, 2, "item_health_mega"},
	{"item_armor1", 0, 0, "item_armor_combat"},
	{"item_armor2", 0, 0, "item_armor_combat", 75},
	{"item_armorInv", 0, 0, "item_armor_body"},
	{"item_artifact_super_damage", 0, 0, "item_quad"},
	{"item_artifact_invisibility", 0, 0, "item_invis"},
	{"item_artifact_envirosuit", 0, 0, "item_enviro"},

	{"weapon_shotgun", 0, 0, "weapon_shotgun"},
	{"weapon_machinegun", 0, 0, "weapon_machinegun"},
	{"weapon_chaingun", 0, 0, "weapon_lightning"},
	{"weapon_hyperblaster", 0, 0, "weapon_plasmagun"},
	{"weapon_railgun", 0, 0, "weapon_railgun"},
	{"weapon_bfg", 0, 0, "weapon_bfg"},
	{"ammo_shells", 0, 0, "ammo_shells"},
	{"ammo_bullets", 0, 0, "ammo_bullets", 50, {{Q3W_LIGHTNING, 50}}},
	{"ammo_cells", 0, 0, "ammo_cells", 50, {{Q3W_BFG, 5}}},
	{"ammo_grenades", 0, 0, "ammo_grenades"},
	{"ammo_rockets", 0, 0, "ammo_rockets"},
	{"ammo_slugs", 0, 0, "ammo_slugs"},
	{"item_health_small", 0, 0, "item_health_small"},
	{"item_health_medium", 0, 0, "item_health", 10},	// Quake II's item_health, whose name is Quake's too
	{"item_health_large", 0, 0, "item_health"},
	{"item_health_mega", 0, 0, "item_health_mega"},
	{"item_armor_shard", 0, 0, "item_armor_shard"},
	{"item_armor_jacket", 0, 0, "item_armor_combat", 25},
	{"item_armor_combat", 0, 0, "item_armor_combat"},
	{"item_armor_body", 0, 0, "item_armor_body"},
	{"item_power_screen", 0, 0, "item_armor_combat"},
	{"item_power_shield", 0, 0, "item_armor_body"},
	{"item_adrenaline", 0, 0, "holdable_medkit"},
	{"item_bandolier", 0, 0, "ammo_bullets", 50, {{Q3W_SHOTGUN, 10}, {Q3W_PLASMAGUN, 30}}},
	{"item_pack", 0, 0, "ammo_bullets", 100, {{Q3W_ROCKETLAUNCHER, 10}, {Q3W_PLASMAGUN, 50}}},
	{"item_quad", 0, 0, "item_quad"},
	{"item_invulnerability", 0, 0, "item_enviro"},
	{"item_enviro", 0, 0, "item_enviro"},
};

const q3pair_t *Gameplay_Pair3 (const char *classname, int spawnflags)
{
	int		i;

	for (i=0 ; i<(int)(sizeof(pairs3)/sizeof(pairs3[0])) ; i++)
		if (!strcmp (pairs3[i].thing, classname) && (spawnflags & pairs3[i].mask) == pairs3[i].flags)
			return &pairs3[i];
	return NULL;
}

static const struct {const char *name; int flags;} thrown[] =
{
	{"q2:models/objects/rocket/tris.md2", 1},		// EF_ROCKET: its smoke, and its motor's sound
	{"q2:models/objects/grenade/tris.md2", 2},		// EF_GRENADE
	{"q2:models/objects/grenade2/tris.md2", 2},
	{"q2:models/objects/laser/tris.md2", 64},		// EF_TRACER2: orange sparks
};

static qboolean OpenQuake2 (void)
{
	const char	*root = MapSource_Root (GAME_QUAKE2);

	if (q2data && !strcmp (root, q2root))
		return true;
	GameData_Unmount (q2data);
	q2data = NULL;
	if (!root[0] || strlen (root) >= sizeof(q2root))
		return false;
	q2data = GameData_Mount (GAME_QUAKE2, root, NULL);
	if (!q2data)
		return false;
	if (!GameData_Quake2Palette (q2data, q2colors))
	{
		GameData_Unmount (q2data);
		q2data = NULL;
		return false;
	}
	strcpy (q2root, root);
	return true;
}

const byte *Quake2_Colors (void)
{
	return OpenQuake2 () ? q2colors : NULL;
}

void *Quake2_LoadFile (const char *name, int *length)
{
	*length = 0;
	if (!strncmp (name, Q2_PLAIN, sizeof(Q2_PLAIN)-1))
		name += sizeof(Q2_PLAIN)-1;
	else if (Q2_NAME (name))
		name += 3;
	return OpenQuake2 () ? GameData_Load (q2data, name, length) : NULL;
}

FILE *Quake2_OpenFile (const char *name, int *length)
{
	*length = 0;
	return OpenQuake2 () ? GameData_Open (q2data, name, length) : NULL;
}

byte *Quake2_LoadPicture (const char *name, int *width, int *height)
{
	int		length;
	void	*file = Quake2_LoadFile (name, &length);
	byte	*pic = file ? Q2Art_Picture (file, length, width, height) : NULL;

	free (file);
	return pic;
}

// A model's own skin, a width the renderer takes
static byte *LoadSkinNumber (const void *md2, int length, int which, int *width, int *height)
{
	char	name[Q2ART_SKINNAME];
	byte	*skin;
	int		x, y, wide;

	if (!Q2Art_SkinNumber (md2, length, which, name))
		return NULL;
	skin = Quake2_LoadPicture (name, width, height);
	if (!skin)
		return NULL;
	wide = *width & ~3;
	if (!wide)
	{
		free (skin);
		return NULL;
	}
	if (wide != *width)
		for (y=0 ; y<*height ; y++)
			for (x=0 ; x<wide ; x++)
				skin[y*wide + x] = skin[y**width + x**width/wide];
	*width = wide;
	return skin;
}

static byte *LoadSkin (const void *md2, int length, int *width, int *height)
{
	return LoadSkinNumber (md2, length, 0, width, height);
}

// One as its own game shows it, with all its skins: a monster in pain has another
static void *LoadPlain (const void *md2, int length, int *outlength)
{
	char	name[Q2ART_SKINNAME];
	byte	*skins, *skin;
	void	*model;
	int		i, x, y, num, width, height, w, h;

	skin = LoadSkinNumber (md2, length, 0, &width, &height);
	if (!skin)
		return NULL;
	for (num=1 ; num<Q2ART_SKINS && Q2Art_SkinNumber (md2, length, num, name) ; num++)
		;
	skins = malloc ((size_t)num * width * height);
	for (i=0 ; skins && i<num ; i++)
	{	// one that can't be had looks like the first
		if (i)
			skin = LoadSkinNumber (md2, length, i, &w, &h);
		else
		{
			w = width;
			h = height;
		}
		for (y=0 ; y<height ; y++)
			for (x=0 ; x<width ; x++)
				skins[(i*height + y)*width + x] = skin ? skin[y*h/height*w + x*w/width] : skins[y*width + x];
		free (skin);
		skin = NULL;
	}
	free (skin);
	model = skins ? Q2Art_Skinned (md2, length, skins, num, width, height, 0, outlength) : NULL;
	free (skins);
	return model;
}

static struct {char name[MAX_QPATH]; int verts;}	bodyverts[32];

int Quake2_BodyVerts (const char *name)
{
	int		i;

	for (i=0 ; i<(int)(sizeof(bodyverts)/sizeof(bodyverts[0])) && bodyverts[i].name[0] ; i++)
		if (!strcmp (bodyverts[i].name, name))
			return bodyverts[i].verts;
	return 0;
}

static void KeepBodyVerts (const char *name, int verts)
{
	int		i;

	for (i=0 ; i<(int)(sizeof(bodyverts)/sizeof(bodyverts[0])) ; i++)
		if (!bodyverts[i].name[0] || !strcmp (bodyverts[i].name, name))
		{
			snprintf (bodyverts[i].name, sizeof(bodyverts[i].name), "%s", name);
			bodyverts[i].verts = verts;
			return;
		}
}

/*
id draws a player's gun as a second model on the same frames.  Here the name
is the gun's, and the body comes with it: "q2:players/male/w_bfg.md2".
*/
static void *LoadBody (const char *name)
{
	static const float	none[3];
	q2part_t	parts[2];
	char		folder[MAX_QPATH];
	void		*files[2] = {NULL, NULL}, *model = NULL;
	byte		*skins[2] = {NULL, NULL};
	int			i, length;

	snprintf (folder, sizeof(folder), "%s", name);
	*strrchr (folder, '/') = 0;
	files[0] = Quake2_LoadFile (va ("%s/tris.md2", folder), &parts[0].length);
	if (files[0])
	{	// its file names no skin: the player chooses one
		skins[0] = Quake2_LoadPicture (va ("%s/grunt.pcx", folder), &parts[0].width, &parts[0].height);
		if (skins[0] && parts[0].width & 3)
		{
			free (skins[0]);
			skins[0] = NULL;
		}
	}
	files[1] = Quake2_LoadFile (name, &parts[1].length);
	if (!files[1])				// before 3.20 there was one gun for all
		files[1] = Quake2_LoadFile (va ("%s/weapon.md2", folder), &parts[1].length);
	if (files[1])
		skins[1] = LoadSkin (files[1], parts[1].length, &parts[1].width, &parts[1].height);
	for (i=0 ; i<2 ; i++)
	{
		parts[i].md2 = files[i];
		parts[i].skin = skins[i];
	}
	if (skins[0])
		model = Q2Art_Join (parts, skins[1] ? 2 : 1, none, 0, &length);
	if (model)
		KeepBodyVerts (name, parts[0].numverts);
	for (i=0 ; i<2 ; i++)
	{
		free (files[i]);
		free (skins[i]);
	}
	return model;
}

void *Quake2_LoadModel (const char *name)
{
	static const float	none[3];
	const float	*offset = none;
	void	*file, *model = NULL;
	byte	*skin;
	int		i, length, width, height, flags = 0;

	if (!strncmp (name, Q2_BODIES, sizeof(Q2_BODIES)-1))
		return LoadBody (name);
	file = Quake2_LoadFile (name, &length);
	if (!file)
		return NULL;
	i = strlen (name);
	if (i > 4 && !strcmp (name + i - 4, ".sp2"))
		model = Q2Art_Sprite (file, length, Quake2_LoadPicture, &length);
	else if (!strncmp (name, Q2_PLAIN, sizeof(Q2_PLAIN)-1))
		model = LoadPlain (file, length, &length);
	else if ((skin = LoadSkin (file, length, &width, &height)) != NULL)
	{
		for (i=0 ; i<num_q2items ; i++)
			if (!strcmp (q2_items[i].model, name))
			{
				offset = q2_items[i].offset;
				flags = q2_items[i].flags;
			}
		for (i=0 ; i<(int)(sizeof(thrown)/sizeof(thrown[0])) ; i++)
			if (!strcmp (thrown[i].name, name))
				flags = thrown[i].flags;
		model = Q2Art_Model (file, length, skin, width, height, offset, flags, &length);
		free (skin);
	}
	free (file);
	return model;
}

// id's game says which of its sounds go round; the files don't
qboolean Quake2_SoundLoops (const char *name)
{
	static const char	*const loops[] = {"q2:weapons/chngnl1a.wav", "q2:weapons/hyprbl1a.wav", "q2:weapons/rg_hum.wav", "q2:weapons/hgrenc1b.wav",
		"q2:weapons/bfg__l1a.wav"};
	int		i;

	if (!strncmp (name, Q2_PLAIN, sizeof(Q2_PLAIN)-1))
		return true;			// a thing's own sound, in its own game, goes on as long as it does
	for (i=0 ; i<(int)(sizeof(loops)/sizeof(loops[0])) ; i++)
		if (!strcmp (name, loops[i]))
			return true;
	return false;
}

/*
==============================================================================

QUAKE III'S

==============================================================================
*/

static gamedata_t	*q3data;
static char			q3root[GAMEDATA_PATH];

static qboolean OpenQuake3 (void)
{
	const char	*root = MapSource_Root (GAME_QUAKE3);

	if (q3data && !strcmp (root, q3root))
		return true;
	GameData_Unmount (q3data);
	q3data = NULL;
	if (!root[0] || strlen (root) >= sizeof(q3root))
		return false;
	q3data = GameData_Mount (GAME_QUAKE3, root, NULL);
	if (q3data)
		strcpy (q3root, root);
	return q3data != NULL;
}

void *Quake3_LoadFile (const char *name, int *length)
{
	*length = 0;
	return OpenQuake3 () ? GameData_Load (q3data, IS_QUAKE3 (name) ? name + 3 : name, length) : NULL;
}

void Quake3_ListFiles (const char *prefix, const char *suffix, void (*found) (const char *name, void *context), void *context)
{
	if (OpenQuake3 ())
		GameData_List (q3data, prefix, suffix, found, context);
}

// id's code says which go round, as Quake II's does
qboolean Quake3_SoundLoops (const char *name)
{
	static const char	*const loops[] = {"q3:weapons/melee/fstrun.wav", "q3:weapons/melee/fsthum.wav", "q3:weapons/lightning/lg_hum.wav",
		"q3:weapons/railgun/rg_hum.wav", "q3:weapons/bfg/bfg_hum.wav", "q3:weapons/rocket/rockfly.wav", "q3:weapons/plasma/lasfly.wav"};
	int		i;

	for (i=0 ; i<(int)(sizeof(loops)/sizeof(loops[0])) ; i++)
		if (!strcmp (name, loops[i]))
			return true;
	return false;
}

#ifdef GLQUAKE
#ifdef _WIN32
#define	Q3PLAYER_FILE	"q3player.dll"
#elif defined(__APPLE__)
#define	Q3PLAYER_FILE	"q3player.dylib"
#else
#define	Q3PLAYER_FILE	"q3player.so"
#endif
#endif

const q3player_t *Quake3_Rules (void)
{
#ifdef GLQUAKE
	static const q3player_t	*rules;
	static qboolean	tried;
	char		name[MAX_OSPATH], *folder;
	void		*library = NULL;
	q3popen_t	entry;

	if (tried)
		return rules;
	tried = true;
	folder = SDL_GetBasePath ();
	if (folder && snprintf (name, sizeof(name), "%s%s", folder, Q3PLAYER_FILE) < (int)sizeof(name))
		library = SDL_LoadObject (name);
	SDL_free (folder);
	if (!library)
	{
		Con_Printf ("%s isn't beside the program\n", Q3PLAYER_FILE);
		return NULL;
	}
	entry = (q3popen_t)SDL_LoadFunction (library, Q3PLAYER_ENTRY);
	rules = entry ? entry () : NULL;
	if (rules && (rules->version != Q3PLAYER_VERSION || rules->size != (int)sizeof(*rules)))
		rules = NULL;
	if (!rules)
	{
		Con_Printf ("%s is from another version of this program\n", name);
		SDL_UnloadObject (library);
	}
	return rules;
#else
	return NULL;
#endif
}

const q3pitem_t *Quake3_Item (int i)
{
	const q3player_t	*rules = Quake3_Rules ();

	return rules && i > 0 && i < rules->numitems ? &rules->items[i] : NULL;
}

int Quake3_ItemNamed (const char *classname)
{
	const q3pitem_t	*item;
	int		i;

	for (i=1 ; (item = Quake3_Item (i)) != NULL ; i++)
		if (item->classname && !strcmp (item->classname, classname))
			return i;
	return 0;
}

/*
==============================================================================

THE CHOICE

==============================================================================
*/

static const char	*const choices[] = {"authentic", "quake", "quake2", "quake3"};
#define	NUM_CHOICES	4

const char *Gameplay_Title (gameplay_t which)
{
	return which == GAMEPLAY_QUAKE3 ? "Quake III's" : which == GAMEPLAY_QUAKE ? "Quake's" : "Quake II's";
}

const char *Gameplay_Next (const char *now, int dir)
{
	int		i;

	for (i=0 ; i<NUM_CHOICES-1 ; i++)
		if (!Q_strcasecmp ((char *)now, (char *)choices[i]))
			break;
	if (i == NUM_CHOICES-1 && Q_strcasecmp ((char *)now, (char *)choices[i]))
		i = 0;
	return choices[(i + dir + NUM_CHOICES) % NUM_CHOICES];
}

void Gameplay_Force (int which)
{
	forced = which;
}

#ifdef GLQUAKE
static qboolean HaveFile (const char *name)
{
	int		length;
	void	*file = Quake2_LoadFile (name, &length);

	if (!file)
		return false;
	free (file);
	return true;
}
#endif

#ifdef GLQUAKE
static qboolean HaveFile3 (const char *name)
{
	int		length;
	void	*file = Quake3_LoadFile (name, &length);

	if (!file)
		return false;
	free (file);
	return true;
}
#endif

static const char *LacksQuake2 (void)
{
#ifdef GLQUAKE
	Host_FindGames ();
	if (!Quake2_Colors () || !HaveFile ("q2:models/weapons/v_blast/tris.md2") || !HaveFile ("q2:pics/num_0.pcx"))
		return "Quake II's own files";
	return NULL;
#else
	return "glquake";
#endif
}

static const char *LacksQuake3 (void)
{
#ifdef GLQUAKE
	Host_FindGames ();
	if (!standard_quake)
		return "Quake without a mission pack";
	if (!HaveFile3 ("models/weapons2/machinegun/machinegun.md3") || !HaveFile3 ("gfx/2d/numbers/zero_32b.tga"))
		return "Quake III Arena's own files";
	if (!Quake3_Rules ())
		return "the library q3player";
	return NULL;
#else
	return "glquake";
#endif
}

qboolean Gameplay_HaveQuake2 (void)
{
	const char	*lacks = LacksQuake2 ();

	if (lacks)
		Con_Printf ("Quake II's gameplay needs %s.\n", lacks);
	return !lacks;
}

qboolean Gameplay_HaveQuake3 (void)
{
	const char	*lacks = LacksQuake3 ();

	if (lacks)
		Con_Printf ("Quake III's gameplay needs %s.\n", lacks);
	return !lacks;
}

// For the menus, which ask at each frame
const char *Gameplay_Lacks (const char *choice)
{
	static const char	*lacks;
	static char			asked[16];
	static double		until;

	if (strcmp (asked, choice) || realtime >= until || realtime < until - 1)
	{
		Q_strncpy (asked, (char *)choice, sizeof(asked) - 1);
		until = realtime + 1;
		lacks = !Q_strcasecmp (asked, "quake2") ? LacksQuake2 () : !Q_strcasecmp (asked, "quake3") ? LacksQuake3 () : NULL;
	}
	return lacks;
}

/*
What each bot of a botmatch plays. "mixed" shuffles each round of the
available games. An explicit list repeats in the order given.
*/
static void ChooseBots (void)
{
	static const struct {char *name; gameplay_t which;} names[] =
		{{"quake", GAMEPLAY_QUAKE}, {"quake2", GAMEPLAY_QUAKE2}, {"quake3", GAMEPLAY_QUAKE3}};
	gameplay_t	order[MAX_SCOREBOARD];
	int			mix[MAX_SCOREBOARD-1];
	qboolean	mixed = !Q_strcasecmp (sv_botgameplay.string, "mixed");
	char		*text = mixed ? "quake quake2 quake3" : sv_botgameplay.string;
	int			i, count = 0;

	sv_mixedgameplay = false;
	running = 1u<<sv_gameplay;
	for (i=0 ; i<MAX_SCOREBOARD ; i++)
		botgames[i] = sv_gameplay;
	if (sv_gameplay == GAMEPLAY_NATIVE || forced != GAMEPLAY_ASKED || !Bot_MatchWanted ())
		return;
	while (count < MAX_SCOREBOARD && (text = COM_Parse (text)) != NULL)
	{
		if (!Q_strcasecmp (com_token, "same"))
		{
			order[count++] = sv_gameplay;
			continue;
		}
		for (i=0 ; i<3 && Q_strcasecmp (com_token, names[i].name) ; i++)
			;
		if (i == 3)
		{
			Con_Printf ("sv_botgameplay %s is none of same, mixed, quake, quake2 and quake3. The bots play as you do.\n", com_token);
			return;
		}
		if (names[i].which == sv_gameplay || names[i].which == GAMEPLAY_QUAKE
			|| (names[i].which == GAMEPLAY_QUAKE2 ? Gameplay_HaveQuake2 () : Gameplay_HaveQuake3 ()))
			order[count++] = names[i].which;
		else if (!mixed)
			order[count++] = sv_gameplay;	// the others keep their places
	}
	if (mixed)
		Bot_MixedOrder (mix, MAX_SCOREBOARD-1, count);
	for (i=1 ; count && i<MAX_SCOREBOARD ; i++)
	{
		botgames[i] = order[mixed ? mix[i-1] : (i-1) % count];	// slot zero is this computer's player
		if (botgames[i] != sv_gameplay)
			sv_mixedgameplay = true;
		running |= 1u<<botgames[i];
	}
}

gameplay_t Gameplay_OfBot (int clientnum)
{
	return clientnum >= 0 && clientnum < MAX_SCOREBOARD ? botgames[clientnum] : sv_gameplay;
}

gameplay_t Gameplay_Of (edict_t *ent)
{
	int		num;

	if (!sv_mixedgameplay)
		return sv_gameplay;
	num = NUM_FOR_EDICT (ent) - 1;
	return num >= 0 && num < svs.maxclients && svs.clients[num].bot ? botgames[num] : sv_gameplay;
}

qboolean Gameplay_Runs (gameplay_t which)
{
	return (running & 1u<<which) != 0;
}

const char *Gameplay_Short (gameplay_t which)
{
	return which == GAMEPLAY_QUAKE3 ? "Q3" : which == GAMEPLAY_QUAKE ? "Q1" : "Q2";
}

const char *Gameplay_NextBots (const char *now, int dir)
{
	static const char	*const choices[] = {"same", "mixed", "quake", "quake2", "quake3"};
	int		i, count = sizeof(choices) / sizeof(choices[0]);

	for (i=0 ; i<count && Q_strcasecmp ((char *)now, (char *)choices[i]) ; i++)
		;
	if (i == count)
		return choices[0];		// a list of them
	return choices[(i + dir + count) % count];
}

static void Choose (void)
{
	game_t	game;
	char	*asked = gameplay.string;
	qboolean	have;

	sv_gameplay = GAMEPLAY_QUAKE;
	MapSource_Split (sv.name, &game);
	if (forced != GAMEPLAY_ASKED && forced != GAMEPLAY_NATIVE)
		asked = forced == GAMEPLAY_QUAKE2 ? "quake2" : forced == GAMEPLAY_QUAKE3 ? "quake3" : "quake";
	if (game == GAME_QUAKE2 && (forced == GAMEPLAY_ASKED || forced == GAMEPLAY_NATIVE) && Q2N_Wanted ())
	{
		sv_gameplay = GAMEPLAY_NATIVE;
		return;
	}
	if (!Q_strcasecmp (asked, "quake"))
		return;
	if (Q_strcasecmp (asked, "quake2") && Q_strcasecmp (asked, "quake3"))
	{
		if (Q_strcasecmp (asked, "authentic"))
			Con_Printf ("gameplay %s is none of authentic, quake, quake2 and quake3. Playing authentic.\n", asked);
		if (game == GAME_QUAKE)
			return;
		asked = game == GAME_QUAKE3 ? "quake3" : "quake2";
	}
	have = !Q_strcasecmp (asked, "quake3") ? Gameplay_HaveQuake3 () : Gameplay_HaveQuake2 ();
	if (have)
		sv_gameplay = !Q_strcasecmp (asked, "quake3") ? GAMEPLAY_QUAKE3 : GAMEPLAY_QUAKE2;
	else
		Con_Printf ("Playing Quake's.\n");
}

void Gameplay_Choose (void)
{
	Choose ();
	ChooseBots ();
	weapons = running;
	if (standard_quake && sv_gameplay != GAMEPLAY_NATIVE && cls.state != ca_dedicated
		&& Bot_MatchWanted () && !Bot_TrainingActive ())
	{
		weapons |= 1u<<GAMEPLAY_QUAKE;
		if (!LacksQuake2 ())
			weapons |= 1u<<GAMEPLAY_QUAKE2;
		if (!LacksQuake3 ())
			weapons |= 1u<<GAMEPLAY_QUAKE3;
	}
}

qboolean Gameplay_Weapons (gameplay_t which)
{
	return (weapons & 1u<<which) != 0;
}

static void Gameplay_f (void)
{
	int		i;

	if (sv.active && sv_gameplay == GAMEPLAY_NATIVE)
	{
		Q2N_Describe ();
		return;
	}
	if (com_quake2alone)
	{
		Con_Printf ("Quake II's campaign isn't being played\n");
		return;
	}
#ifdef GLQUAKE
	if (!sv.active && cls.state == ca_connected)
	{	// the server's choice, not this side's
		Con_Printf ("Playing %s gameplay\n", Gameplay_Title (cl.stats[STAT_Q3MODE] ? GAMEPLAY_QUAKE3 : cl.stats[STAT_Q2MODE] ? GAMEPLAY_QUAKE2 : GAMEPLAY_QUAKE));
		return;
	}
#endif
	Con_Printf ("Playing %s gameplay\n", Gameplay_Title (sv_gameplay));
	for (i=0 ; sv.active && sv_mixedgameplay && i<svs.maxclients ; i++)
		if (svs.clients[i].active && svs.clients[i].bot)
			Con_Printf ("%s plays %s\n", svs.clients[i].name, Gameplay_Title (botgames[i]));
	SV_Q2Describe ();
	SV_Q3Describe ();
	SV_LootDescribe ();
}

void Gameplay_Init (void)
{
	Cvar_RegisterVariable (&gameplay);
	Cvar_RegisterVariable (&sv_botgameplay);
	Cmd_AddCommand ("gameplay_info", Gameplay_f);
	Q2N_Init ();
}

/*
id's keys for what Quake has no word for, where the player's config leaves
them alone.  Quake's own config has 0 as an impulse that does nothing.
*/
int CL_Q2KeyImpulse (int key, const char *binding)
{
	static const struct {int key, impulse;} keys[] =
	{
		{'9', Q2W_RAILGUN}, {'0', Q2IMP_BFG}, {'g', Q2IMP_GRENADES},
		{'q', Q2IMP_QUAD}, {'i', Q2IMP_QUAD + Q2H_INVULNERABILITY - 1}, {'e', Q2IMP_QUAD + Q2H_ENVIRO - 1},
		{'b', Q2IMP_QUAD + Q2H_BREATHER - 1}, {'s', Q2IMP_QUAD + Q2H_SILENCER - 1}, {'p', Q2IMP_POWERARMOR},
		{'[', Q2IMP_PREVITEM}, {']', Q2IMP_NEXTITEM}, {K_ENTER, Q2IMP_USEITEM},
	};
	int		i;

#ifdef GLQUAKE
	if (q2n_active && cls.state == ca_connected && binding && (!strcmp (binding, "help") || !strcmp (binding, "+showscores")))
		return !strcmp (binding, "help") ? Q2IMP_HELP : Q2IMP_INVENTORY;
#endif
	if (cls.state == ca_connected && cl.stats[STAT_Q3MODE])
		return key == K_ENTER && (!binding || !strcmp (binding, "impulse 0")) ? Q2IMP_USEITEM : 0;
	if (cls.state != ca_connected || (!q2n_active && !cl.stats[STAT_Q2MODE]) || (binding && strcmp (binding, "impulse 0")))
		return 0;
	for (i=0 ; i<(int)(sizeof(keys)/sizeof(keys[0])) ; i++)
		if (keys[i].key == key)
			return keys[i].impulse;
	return 0;
}
