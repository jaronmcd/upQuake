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
gameplay.h -- whose game the player plays: Quake's, Quake II's or Quake III's

The map is one game's and the player can be another's.  What's the level's
stays the level's: its walls, lifts and doors, and QuakeC's rules for the
match.  What's the player's is here: how they move, what they shoot, what
they pick up and what they see of it.  A bot is a player like any other here:
all that's seen of whoever plays is their view, keys and impulses, so it
makes no difference what thinks of those.

The server chooses when a map starts (gameplay.c), runs it (sv_quake2.c,
sv_quake3.c) and tells the client by STAT_Q2MODE or STAT_Q3MODE, which draws
it (cl_quake2.c, cl_quake3.c).
*/

#ifndef GAMEPLAY_H
#define GAMEPLAY_H

#include "q3player.h"

typedef enum {GAMEPLAY_QUAKE, GAMEPLAY_QUAKE2, GAMEPLAY_NATIVE,	// the last is Quake II's own game, level and all (q2native.h)
	GAMEPLAY_QUAKE3} gameplay_t;

extern cvar_t		gameplay;		// "authentic", "quake", "quake2" or "quake3"
extern cvar_t		sv_botgameplay;	// a botmatch's bots': "same", "mixed", or a game for each in turn
extern gameplay_t	sv_gameplay;	// what the map being played started with: whose its things look like, and what all but the bots play
extern qboolean		sv_mixedgameplay;	// some of its bots play another

typedef struct arsenal_s {
	int slot;
	gameplay_t game;
	int weapon;
	char *id, *name, *variant;
} arsenal_t;

void Arsenal_Init (void);
void Arsenal_List (void);
const arsenal_t *Arsenal_Select (const arsenal_t *current, char *arg);
void Arsenal_Strip (const arsenal_t *current, char *line, int size);
qboolean Gameplay_Weapons (gameplay_t which);
#define ARSENAL_COUNT 28
extern const arsenal_t arsenal[ARSENAL_COUNT];
const arsenal_t *Arsenal_Choose (const arsenal_t *current, char *arg, unsigned available);
int SV_Q2ExtraWeapon (edict_t *ent, int weapon, int ammo);
int SV_Q3ExtraWeapon (edict_t *ent, int weapon, int ammo);
int SV_Q2WeaponAmmo (edict_t *ent, int weapon);
int SV_Q3WeaponAmmo (edict_t *ent, int weapon);

void SV_LootInit (void);
void SV_LootDescribe (void);
void SV_LootNewMap (void);
void SV_LootReset (edict_t *ent);
void SV_LootKilled (edict_t *victim, edict_t *attacker);
void SV_LootPack (edict_t *pack, edict_t *victim);
void SV_LootView (edict_t *ent, string_t *model, float *frame);
void SV_LootFrame (void);
qboolean SV_LootTouch (edict_t *pack, edict_t *ent);
qboolean SV_LootBegin (edict_t *ent);
void SV_LootFire (edict_t *ent, float attack);
qboolean SV_LootKeys (void);
const char *SV_LootHud (void);

void	Gameplay_Init (void);
void	Gameplay_Choose (void);				// for the map just loaded
gameplay_t	Gameplay_Of (struct edict_s *ent);		// whose game this client plays; the map's for anything else
gameplay_t	Gameplay_OfBot (int clientnum);		// what a bot in that slot plays, there or not
qboolean	Gameplay_Runs (gameplay_t which);	// anyone here may
const char	*Gameplay_Short (gameplay_t which);	// "Q3"
const char	*Gameplay_NextBots (const char *now, int dir);	// for the menus, sv_botgameplay's
#define	GAMEPLAY_ASKED	-1
void	Gameplay_Force (int which);			// a saved game's, whatever is asked for; GAMEPLAY_ASKED ends it
qboolean	Gameplay_HaveQuake2 (void);	// and says why not
qboolean	Gameplay_HaveQuake3 (void);
const char	*Gameplay_Next (const char *now, int dir);	// for the menus
const char	*Gameplay_Lacks (const char *choice);	// what it needs that isn't here, or NULL
const char	*Gameplay_Title (gameplay_t which);			// "Quake III's"

// Quake II's own files, whatever map is played: names begin "q2:".
#define	Q2_NAME(name)	(!strncmp (name, "q2:", 3))
#define	Q2_ART_MODEL	"q2:models/"
#define	Q2_BODIES		"q2:players/"
#define	Q2_PLAIN		"q2:="				// before a model's or a sound's: as its own game has it
void	*Quake2_LoadModel (const char *name);		// as an .mdl; free() it
void	*Quake2_LoadFile (const char *name, int *length);	// free() it
FILE	*Quake2_OpenFile (const char *name, int *length);	// as a stream, named without "q2:"
byte	*Quake2_LoadPicture (const char *name, int *width, int *height);	// free() it
int		Quake2_BodyVerts (const char *name);		// how many of a Q2_BODIES model's vertices are the body: the rest, after them, are its gun.  0 if it isn't loaded.
const byte	*Quake2_Colors (void);				// 768 bytes; NULL if they can't be had
qboolean	Quake2_SoundLoops (const char *name);

// Quake III's, whose names begin "q3:"
#define	IS_QUAKE3(name)	(!strncmp (name, "q3:", 3))
#define	Q3_ITEMS		"q3:item"			// "q3:item0:weapon_shotgun": a pickup, all of it.  The digit: what its origin is of the thing
#define	Q3_MISSILES		"q3:missile:"		// "q3:missile:5": what that weapon fires
#define	Q3_BODIES		"q3:body:"			// "q3:body:5": a player with that weapon
#define	Q3_RAGDOLL		"q3:ragdoll"		// a player's body as one .mdl (gl_q3model.c)
void	*Quake3_LoadFile (const char *name, int *length);	// free() it
void	Quake3_ListFiles (const char *prefix, const char *suffix, void (*found) (const char *name, void *context), void *context);
const q3player_t	*Quake3_Rules (void);		// the library q3player, or NULL
const q3pitem_t		*Quake3_Item (int i);
int		Quake3_ItemNamed (const char *classname);		// 0 for none
qboolean	Quake3_SoundLoops (const char *name);

/*
What there is to carry
*/
typedef enum {Q2A_NONE, Q2A_SHELLS, Q2A_BULLETS, Q2A_CELLS, Q2A_GRENADES, Q2A_ROCKETS, Q2A_SLUGS, NUM_Q2AMMO} q2ammo_t;

// in the order of the keys that choose them; thrown grenades have g
typedef enum {Q2W_NONE, Q2W_BLASTER, Q2W_SHOTGUN, Q2W_SUPERSHOTGUN, Q2W_MACHINEGUN, Q2W_CHAINGUN, Q2W_GRENADELAUNCHER,
	Q2W_ROCKETLAUNCHER, Q2W_HYPERBLASTER, Q2W_RAILGUN, Q2W_BFG, Q2W_GRENADES, NUM_Q2WEAPONS} q2weapon_t;

typedef enum {Q2I_WEAPON, Q2I_AMMO, Q2I_HEALTH, Q2I_MEGA, Q2I_ARMOR, Q2I_SHARD, Q2I_PACK, Q2I_BANDOLIER, Q2I_ADRENALINE,
	Q2I_HELD, Q2I_POWERARMOR} q2itemkind_t;

// what's carried until it's used
typedef enum {Q2H_NONE, Q2H_QUAD, Q2H_INVULNERABILITY, Q2H_ENVIRO, Q2H_BREATHER, Q2H_SILENCER, Q2H_SCREEN, Q2H_SHIELD, NUM_Q2HELD} q2held_t;

// Quake's own impulses end at 12, but for a cheat's
#define	Q2IMP_GRENADES		14
#define	Q2IMP_BFG			15
#define	Q2IMP_QUAD			16		// these six in the order of q2held_t, with one for both kinds of power armor
#define	Q2IMP_POWERARMOR	21
#define	Q2IMP_NEXTITEM		22
#define	Q2IMP_PREVITEM		23
#define	Q2IMP_USEITEM		24
#define	Q2IMP_LAST			24
#define	Q2IMP_HELP			25		// these two in its own game alone
#define	Q2IMP_INVENTORY		26

typedef struct
{
	char			*classname;
	q2itemkind_t	kind;
	int				which;		// the weapon, ammo, armor or q2held_t
	int				count;
	float			respawn;
	char			*model, *sound, *icon, *name;
	float			offset[3];	// from the corner Quake's code puts it by to id's middle
	int				flags;		// EF_ in the model
} q2item_t;

extern const q2item_t	q2_items[];
extern const int		num_q2items;

// one of Quake's things on its own maps, and which of those it is to a player of Quake II's
typedef struct
{
	const char		*quake;
	int				mask, flags;	// its spawnflags & mask
	const char		*quake2;
	int				count;			// 0: as many as id's has
	q2ammo_t		also;			// as many again: Quake's launchers share theirs
	int				alsocount;		// or this many
} q2pair_t;

const q2pair_t	*Gameplay_Pair (const char *classname, int spawnflags);	// NULL: it stays Quake's

const q3pair_t	*Gameplay_Pair3 (const char *classname, int spawnflags);

/*
What the client's told, in cl.stats
*/
#define	STAT_Q2MODE			16		// 1: Quake II's gameplay
#define	STAT_Q2AMMOKIND		17		// q2ammo_t
#define	STAT_Q2AMMO			18
#define	STAT_Q2ARMOR		19		// 0, or 1-3 for its kind, and 4 with power armor on
#define	STAT_Q2PICKUP		20		// what was just picked up: its place in q2_items, plus one
#define	STAT_Q2TIMER		21		// 1 quad, 2 invulnerability, 3 enviro, 4 rebreather
#define	STAT_Q2SECONDS		22		// of it left
#define	STAT_Q2CELLS		23		// what power armor runs on
#define	STAT_Q2SELECTED		24		// q2held_t
#define	STAT_Q2FIRST		STAT_Q2MODE
#define	NUM_Q2STATS			9

#define	STAT_Q3MODE			32		// 1: Quake III's gameplay
#define	STAT_Q3WEAPON		33
#define	STAT_Q3WEAPONS		34		// a bit for each q3weapon_t
#define	STAT_Q3AMMO			35		// and one for each after it
#define	STAT_Q3TORSO		45		// what the arms are doing
#define	STAT_Q3HOLDABLE		46		// its place in id's items
#define	STAT_Q3PICKUP		47		// the same of what was just picked up, and 256 more for each
#define	STAT_Q3POWERUP		48		// seconds left of each after Q3P_NONE
#define	STAT_Q3HITS			54		// shots that have hurt someone
#define	STAT_Q3FIRING		55		// 1 while the trigger's held and it does something
#define	STAT_Q3LAND			56		// how far the last landing threw the view, and 256 for each
#define	STAT_Q3REWARD		57		// a q3reward_t, and 256 for each
#define	STAT_Q3HURTBY		58		// who last did, by their entity
#define	STAT_Q3FIRST		STAT_Q3MODE
#define	NUM_Q3STATS			27

typedef enum {Q3R_NONE, Q3R_IMPRESSIVE, Q3R_EXCELLENT, Q3R_HUMILIATION} q3reward_t;

// and shown.  Past every number QuakeC's sent.
#define	TE_Q2ROCKET			40		// place
#define	TE_Q2GRENADE		41		// place
#define	TE_Q2BLASTER		42		// place, direction in bytes
#define	TE_Q2RAIL			43		// start, end
#define	TE_Q2BFGHIT			44		// place: someone the BFG's blast found
#define	TE_Q2BFGBLAST		45		// place
#define	TE_Q2BFGLASER		46		// start, end
#define	TE_Q2SPARKS			47		// place, direction in bytes, color: power armor's
#define	TE_Q3FIRE			48		// entity (short), weapon: its flash
#define	TE_Q3IMPACT			49		// weapon, 1 for someone hit and 2 for metal, place, the way it faces in bytes
#define	TE_Q3RAIL			50		// start, end
#define	TE_Q3BEAM			51		// entity (short), end: the lightning gun's
#define	TE_Q2SHOT			52		// place, what it does without the Quad: a bullet's
#define	Q3SHOT_QUAD			128		// with the weapon in TE_Q3FIRE, and what's hit in TE_Q3IMPACT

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
qboolean	SV_Q2HurtAt (vec3_t point);		// where one of its weapons is hitting; false if T_Damage isn't one's doing
qboolean	SV_Q2Shown (edict_t *ent, int *model, int *frame);	// how a body of theirs looks, if not as QuakeC has it
struct botarms_s;
struct botmissile_s;
struct botitem_s;
void	SV_Q2Arms (edict_t *ent, struct botarms_s *out);	// for bots (sv_bots.h)
int		SV_Q2HurtingGun (void);		// whose shot is hurting someone just now, 0 for none of Quake II's
int		SV_Q2MissileFor (edict_t *m, struct botmissile_s *out);	// 0 if it isn't one of Quake II's
qboolean	SV_Q2ItemFor (edict_t *thing, edict_t *ent, struct botitem_s *out);
int		SV_Q2ItemRespawn (edict_t *thing);		// to whoever plays it, in seconds; 0 if it's nothing to them
const char	*SV_Q2ItemName (edict_t *thing);
const char	*SV_Q2ItemSound (edict_t *thing);		// as they take it
void	SV_Q2TestHit (edict_t *targ, edict_t *attacker, vec3_t dir, int damage, qboolean energy);
void	SV_Q2TestGuard (edict_t *ent, qboolean on);
void	SV_Q2Describe (void);					// what the player of this computer's game has
void	SV_Q2BodyQueued (edict_t *ent, edict_t *body);
qboolean	SV_Q3HurtAt (edict_t *targ, vec3_t point, vec3_t dir);	// the same of Quake III's; dir is 0 0 0 if it came from nowhere
float	SV_Q2PowerArmor (edict_t *targ, edict_t *inflictor, edict_t *attacker, float damage);	// what's left for T_Damage

/*
A saved game's lines on it.  Reading them changes nothing, so that a bad one
can be refused with the game before it still there.
*/
void	SV_Q2WriteSave (FILE *f);
qboolean	SV_Q2ReadSave (FILE *f, char *why, int size);
void	SV_Q2RestoreSave (void);				// once the map and its edicts are in
void	SV_Q2DropSave (void);

/*
sv_quake3.c, the same for the most part
*/
void	SV_Q3NewMap (void);
void	SV_Q3Precache (void);
qboolean	SV_Q3Plays (edict_t *ent);
qboolean	SV_Q3ClientPhysics (edict_t *ent);
qboolean	SV_Q3Missile (edict_t *ent);			// one of theirs, which moves by itself
void	SV_Q3Spawned (edict_t *ent);
void	SV_Q3Connected (int clientnum);
void	SV_Q3Leaving (void);
void	SV_Q3SendStats (struct client_s *client, qboolean all);
qboolean	SV_Q3Impact (edict_t *ent, edict_t *other);
qboolean	SV_Q3Touch (edict_t *item, edict_t *ent);
void	SV_Q3EdictKey (edict_t *ent, const char *item, qboolean own);	// "_q3", or "_q2" of another map
qboolean	SV_Q3SpawnPickup (edict_t *ent);
void	SV_Q3DressPickup (edict_t *ent);
void	SV_Q3EdictCleared (edict_t *ent);
char	*SV_Q3Obituary (char *text);
char	*SV_Q3Sound (edict_t *ent, char *sample);
const char	*SV_Q3HeardAs (const char *sample);
qboolean	SV_Q3Give (edict_t *ent, const char *what, int count);
qboolean	SV_Q3Loadout (edict_t *ent);
qboolean	SV_Q3Shown (edict_t *ent, int *model, int *frame);
void	SV_Q3Arms (edict_t *ent, struct botarms_s *out);
int		SV_Q3HurtingGun (void);
int		SV_Q3MissileFor (edict_t *m, struct botmissile_s *out);
int		SV_Q3SeenPowers (edict_t *ent);
int		SV_Q3ItemRespawn (edict_t *thing);
const char	*SV_Q3ItemName (edict_t *thing);
const char	*SV_Q3ItemSound (edict_t *thing);
void	SV_Q3TestHit (edict_t *targ, edict_t *attacker, vec3_t dir, int damage);
void	SV_Q3TestGuard (edict_t *ent, qboolean on);
qboolean	SV_Q3ItemFor (edict_t *thing, edict_t *ent, struct botitem_s *out);
void	SV_Q3Describe (void);
void	SV_Q3BodyQueued (edict_t *ent, edict_t *body);
float	SV_Q3Armor (edict_t *targ, edict_t *attacker, float damage);
void	SV_Q3WriteSave (FILE *f);
qboolean	SV_Q3ReadSave (FILE *f, char *why, int size);
void	SV_Q3RestoreSave (void);
void	SV_Q3DropSave (void);

/*
cl_quake3.c, and gl_q3model.c for what's drawn of it
*/
#ifdef GLQUAKE
qboolean	CL_Q3Active (void);
void	CL_Q3NewMap (void);
void	CL_Q3DrawHud (void);
void	CL_Q3View (entity_t *gun);
qboolean	CL_Q3TempEntity (int type);
void	CL_Q3Trail (entity_t *ent, int key, vec3_t from);	// what one of its missiles leaves behind it
void	CL_Q3BeamLights (void);
void	CL_Q3DrawEffects (int side);			// an upside_t (upfx.h)
void	CL_Q3DrawGun (entity_t *gun);
#else
#define	CL_Q3Active()	false
#endif

/*
cl_quake2.c
*/
#ifdef GLQUAKE
qboolean	CL_Q2Active (void);
void	CL_Q2DrawHud (void);
void	CL_Q2View (entity_t *gun);
void	CL_Q2NewMap (void);
qboolean	CL_Q2TempEntity (int type);
void	CL_Q2UpdateTEnts (entity_t *(*add) (void));
void	CL_Q2BfgTrail (entity_t *ent);
void	CL_Q2DrawBeams (void);
#else
#define	CL_Q2Active()	false
#endif
#ifdef GLQUAKE
void	CL_Q2Picture (int x, int y, const char *name);	// one of pics/
void	CL_Q2Number (int x, int y, int value, int width, qboolean red);
int		CL_Q2Nearest (int color);				// Quake's nearest to one of Quake II's colors
void	CL_Q2BlasterHit (vec3_t org, vec3_t dir);
void	CL_Q2RailTrail (vec3_t start, vec3_t end);
void	CL_Q2BfgHit (vec3_t org);
void	CL_Q2BfgBlast (vec3_t org);
void	CL_Q2BfgLaser (vec3_t start, vec3_t end);
void	CL_Q2BfgSparks (vec3_t org);
qboolean	CL_Q2Blast (vec3_t org, qboolean grenade);	// id's rocket or grenade going off, but for its sound: false without its files
void	CL_Q2BlasterBurst (vec3_t at, vec3_t dir);
void	CL_Q2Bullet (vec3_t org, vec3_t dir, qboolean pellet);
qboolean	CL_Q2ShotTrail (entity_t *ent, int key, vec3_t from);
void	CL_Q2ShowBlasts (void);
void	CL_Q2ClearBlasts (void);
void	CL_Q2PrecacheBlasts (void);
#endif
int		CL_Q2KeyImpulse (int key, const char *binding);

#endif
