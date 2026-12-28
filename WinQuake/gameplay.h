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
gameplay.h -- whose game the player plays: Quake's, or Quake II's

The map is one game's and the player can be another's.  What's the level's
stays the level's: its walls, lifts and doors, and QuakeC's rules for the
match.  What's the player's is here: how they move, what they shoot, what
they pick up and what they see of it.  Bots play Quake's either way.

The server chooses when a map starts (gameplay.c), runs it (sv_quake2.c) and
tells the client by STAT_Q2MODE, which draws it (cl_quake2.c).
*/

#ifndef GAMEPLAY_H
#define GAMEPLAY_H

typedef enum {GAMEPLAY_QUAKE, GAMEPLAY_QUAKE2} gameplay_t;

extern cvar_t		gameplay;		// "authentic", "quake" or "quake2"
extern gameplay_t	sv_gameplay;	// what the map being played started with

void	Gameplay_Init (void);
void	Gameplay_Choose (void);				// for the map just loaded
void	Gameplay_ForceQuake (qboolean on);	// a saved game holds Quake's only
const char	*Gameplay_Next (const char *now, int dir);	// for the menus

// Quake II's own files, whatever map is played: names begin "q2:".
#define	Q2_NAME(name)	(!strncmp (name, "q2:", 3))
#define	Q2_ART_MODEL	"q2:models/"
void	*Quake2_LoadModel (const char *name);		// as an .mdl; free() it
void	*Quake2_LoadFile (const char *name, int *length);	// free() it
byte	*Quake2_LoadPicture (const char *name, int *width, int *height);	// free() it
const byte	*Quake2_Colors (void);				// 768 bytes; NULL if they can't be had
qboolean	Quake2_SoundLoops (const char *name);

/*
What there is to carry
*/
typedef enum {Q2A_NONE, Q2A_SHELLS, Q2A_BULLETS, Q2A_CELLS, Q2A_GRENADES, Q2A_ROCKETS, Q2A_SLUGS, NUM_Q2AMMO} q2ammo_t;

// in the order of the keys that choose them; thrown grenades have g
typedef enum {Q2W_NONE, Q2W_BLASTER, Q2W_SHOTGUN, Q2W_SUPERSHOTGUN, Q2W_MACHINEGUN, Q2W_CHAINGUN, Q2W_GRENADELAUNCHER,
	Q2W_ROCKETLAUNCHER, Q2W_HYPERBLASTER, Q2W_RAILGUN, Q2W_GRENADES, NUM_Q2WEAPONS} q2weapon_t;

typedef enum {Q2I_WEAPON, Q2I_AMMO, Q2I_HEALTH, Q2I_MEGA, Q2I_ARMOR, Q2I_SHARD, Q2I_PACK, Q2I_BANDOLIER, Q2I_ADRENALINE,
	Q2I_SILENCER, Q2I_POWERUP} q2itemkind_t;

typedef struct
{
	char			*classname;
	q2itemkind_t	kind;
	int				which;		// the weapon, ammo or armor
	int				count;
	float			respawn;
	char			*model, *sound, *icon, *name;
	float			offset[3];	// from the corner Quake's code puts it by to id's middle
	int				flags;		// EF_ in the model
} q2item_t;

extern const q2item_t	q2_items[];
extern const int		num_q2items;

/*
What the client's told, in cl.stats
*/
#define	STAT_Q2MODE			16		// 1: Quake II's gameplay
#define	STAT_Q2AMMOKIND		17		// q2ammo_t
#define	STAT_Q2AMMO			18
#define	STAT_Q2ARMOR		19		// 0, or 1-3 for its kind
#define	STAT_Q2PICKUP		20		// what was just picked up: its place in q2_items, plus one
#define	STAT_Q2TIMER		21		// 1 quad, 2 invulnerability, 3 enviro
#define	STAT_Q2SECONDS		22		// of it left
#define	STAT_Q2FIRST		STAT_Q2MODE
#define	NUM_Q2STATS			7

// and shown.  Past every number QuakeC's sent.
#define	TE_Q2ROCKET			40		// place
#define	TE_Q2GRENADE		41		// place
#define	TE_Q2BLASTER		42		// place, direction in bytes
#define	TE_Q2RAIL			43		// start, end

/*
sv_quake2.c
*/
void	SV_Q2NewMap (void);						// before its entities are read
void	SV_Q2Precache (void);					// while that's allowed
qboolean	SV_Q2Plays (edict_t *ent);
qboolean	SV_Q2ClientPhysics (edict_t *ent);	// false if Quake's should
void	SV_Q2Frame (void);						// after everything has moved
void	SV_Q2Spawned (edict_t *ent);			// QuakeC is putting them in the game
void	SV_Q2Connected (int clientnum);
void	SV_Q2Leaving (void);					// a level change: what's carried goes along
void	SV_Q2SendStats (struct client_s *client, qboolean all);
qboolean	SV_Q2Impact (edict_t *ent, edict_t *other);
qboolean	SV_Q2Touch (edict_t *item, edict_t *ent);
void	SV_Q2EdictKey (edict_t *ent, const char *item);	// "_q2" in a map's entity
qboolean	SV_Q2SpawnPickup (edict_t *ent);
void	SV_Q2DressPickup (edict_t *ent);
void	SV_Q2EdictCleared (edict_t *ent);
char	*SV_Q2Obituary (char *text);			// what a killer's weapon makes of a piece of one
char	*SV_Q2Sound (edict_t *ent, char *sample);
const char	*SV_Q2HeardAs (const char *sample);
qboolean	SV_Q2Give (edict_t *ent, const char *what, int count);
qboolean	SV_Q2Loadout (edict_t *ent);

/*
cl_quake2.c
*/
#ifdef GLQUAKE
qboolean	CL_Q2Active (void);
void	CL_Q2DrawHud (void);
void	CL_Q2View (entity_t *gun);
void	CL_Q2NewMap (void);
qboolean	CL_Q2TempEntity (int type);
#else
#define	CL_Q2Active()	false
#endif
int		CL_Q2KeyImpulse (int key);

#endif
