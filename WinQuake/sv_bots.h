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
sv_bots.h -- the native bots, and the engine they run in

The bots are C++ (bots/, over the core library in bots/core/), and
see the server only through this: the engine's accessors below, which
sv_botglue.c implements, and the bots' entry points, which bots/BotBridge.cpp
implements.  Nothing here needs quakedef.h, so the C++ never includes it.

Coordinates are Quake's; an entity is its edict number; a client slot's
edict is its slot plus one.
*/

#ifndef SV_BOTS_H
#define SV_BOTS_H

#ifdef __cplusplus
extern "C" {
#endif

// a trace, as SV_Move returns it
typedef struct
{
	int		allsolid, startsolid, inopen, inwater;
	float	fraction;
	float	endpos[3];
	float	normal[3];
	float	dist;
	int		ent;				// edict number; 0 the world, and nothing hit
} bottrace_t;

#define BOT_DEBUG_ROUTE_POINTS 32
#define BOT_DEBUG_LINES 16

// Read-only navigation state for the local spectator.
typedef struct
{
	int		colors, alive, haswaypoint, hasgoal, hasenemy, numroute, numlines;
	char	name[32], activity[64], lines[BOT_DEBUG_LINES][192];
	float	origin[3], velocity[3], wishmove[3], waypoint[3], goal[3], enemy[3];
	float	route[BOT_DEBUG_ROUTE_POINTS][3];
} botdebug_t;

/*
==============================================================================

THE ENGINE, FOR THE BOTS

==============================================================================
*/

// the server
int			BotSV_Active (void);			// a map is loaded and running
int			BotSV_Dedicated (void);
int			BotSV_MaxClients (void);
double		BotSV_Time (void);
int			BotSV_Intermission (void);		// QuakeC has ended the level, and everyone sees the scores
const char	*BotSV_MapName (void);			// "dm4"
const char	*BotSV_BrainDir (void);			// the routes that come with the program, beside it, or "": only read
const char	*BotSV_GameDir (void);			// the game's directory, in full: only read
const char	*BotSV_WriteDir (void);			// the user's folder for it, for profiles, routes and training
const char	*BotSV_BaseDir (void);			// the directory id1 is in
const char	*BotSV_EntityString (void);		// the map's own entity lump

// edicts
int			BotSV_NumEdicts (void);
int			BotSV_EdictInUse (int e);
unsigned	BotSV_EdictGeneration (int e);	// never zero; changes whenever the edict is freed or reused
int			BotSV_EntityFields (void);		// words of progs fields per edict
unsigned	*BotSV_EdictFields (int e);		// null for an edict out of range
unsigned	*BotSV_LiveEdictFields (int e);	// null for an edict out of range or free

// the progs
int			BotPR_NumFieldDefs (void);
const char	*BotPR_FieldDef (int i, int *type, int *ofs);	// its name; null if out of range
int			BotPR_NumGlobalDefs (void);
const char	*BotPR_GlobalDef (int i, int *type, int *ofs);
int			BotPR_NumFunctions (void);
const char	*BotPR_Function (int f, int *first, int *parmstart, int *locals, int *numparms);
int			BotPR_NumStatements (void);
int			BotPR_Statement (int i, int *op, int *a, int *b, int *c);
int			BotPR_NumGlobals (void);
unsigned	*BotPR_Globals (void);
const char	*BotPR_String (int s);
unsigned short BotPR_CRC (void);

// collision
void		BotSV_Move (const float start[3], const float mins[3], const float maxs[3], const float end[3],
				int type, int passent, bottrace_t *out);
int			BotSV_PointContents (const float p[3]);		// currents read as water, as SV_PointContents
const struct cworld_s	*BotSV_Collision (void);	// the map's, to be held (collide.h); null with none to trace
int			BotSV_LineFreeOfHazards (const float start[3], const float end[3]);
int			BotSV_BurningNear (const float mins[3], const float maxs[3]);	// a slime or lava leaf meets the box
int			BotSV_PadFlight (int game);		// that game's players thrown by a jump pad steer as in Quake III
int			BotSV_LightPoint (const float p[3], int *light);	// 0 if no lit face lies below
float		BotSV_SoundReach (const float eye[3], const float source[3], float *walls);	// as the mixer hears it: 1 all, less through walls and liquids
const char	*BotSV_FaceOnLine (const float start[3], const float end[3]);	// its texture's name; null for none
int			BotSV_SubmodelOf (int e);		// a brush edict's submodel of this map; -1 for any other

// cvars, commands and files
float		BotSV_CvarValue (const char *name);
const char	*BotSV_CvarString (const char *name);
// a cvar by its handle: cvars are never freed, only their strings
const void	*BotSV_FindCvar (const char *name);		// null for none
const char	*BotSV_CvarHandleString (const void *cvar);
float		BotSV_CvarHandleValue (const void *cvar);	// as Cvar_VariableValue reads it
void		BotSV_CvarSet (const char *name, const char *value);
void		BotSV_InsertCommands (const char *text);	// run before anything else waiting
void		BotSV_SetMaxClients (int n);	// only with no server running
const char	*BotSV_Quake3Root (void);
void		*BotSV_LoadFile (const char *path, int *length);	// from the game's search path; free() it
int		BotSV_MapEntityRange (const void *map, int length, int *offset, int *size);
char		*BotSV_LoadMapEntities (const char *path);	// NUL-terminated BSP entity lump; free() it
void		*BotSV_LoadRereleaseFile (const char *path, int *length);	// from the rerelease installed beside the game; free() it
void		BotSV_ListFiles (const char *prefix, const char *suffix, void (*found) (const char *name, void *context), void *context);
void		BotSV_ListArenas (void (*found) (const char *name, void *context), void *context);	// Quake II's that can be played: "q2:q2dm1"
int			BotSV_MapReady (const char *map);		// whether it can be played, telling the player why not
int			BotSV_MapRevision (const char *map);	// of how another game's map becomes Quake's; 0 for Quake's own
void		BotSV_Print (const char *text);
void		BotSV_DPrint (const char *text);

// clients
int			BotSV_ClientActive (int entity);
int			BotSV_ClientSpawned (int entity);
int			BotSV_ClientIsBot (int entity);
int			BotSV_ClientPlaying (int entity);		// in the game, and not watching it
const char	*BotSV_ClientName (int entity);
int			BotSV_ClientFrags (int entity);
int			BotSV_ClientColors (int entity);	// -1 for no client
int			BotSV_ConnectBot (int entity, const char *name, int colors, char *error, int errorsize);
void		BotSV_DropBot (int entity);
// a NetQuake demo of what the bot sees, a datagram every interval seconds (0, every frame)
int			BotSV_StartDemo (int entity, const char *path, float interval, char *error, int errorsize);
void		BotSV_StopDemo (int entity);
void		BotSV_StageCommand (int entity, const float angles[3], int attack, int jump, int impulse,
				float forward, float side, float up);
void		BotSV_SpectateOnJoin (int armed);	// this machine's player spectates once in the game
void		BotSV_CenterPrint (const char *text);	// to every player
void		BotSV_ChangeLevel (const char *map);	// as QuakeC's changelevel
const char	*BotSV_SpectatorCamera (int *target);	// this machine's player's camera, and whom it watches
/*
Whose game the players play (gameplay.h), and what one has of it.  Their
numbers for things are used: q2weapon_t and q2held_t, or q3weapon_t,
q3powerup_t and q3holdable_t.  This is what there is to know, for whatever
plays: what to make of it is the bots' own (bots/QuakeBotArms.cpp).
*/
typedef struct botarms_s
{
	int			game;			// 0: Quake's, which QuakeC's own fields tell all of.  Else 2 or 3
	int			weapon;			// in hand; 0 before they're in the game
	unsigned	have;			// a bit for each
	int			shots[16];		// left in each; -1 needs nothing
	unsigned	held;			// what's carried until it's used, a bit for each
	int			power, cells;	// Quake II's power armor is on, and what it runs on
	int			spinning, charging;	// Quake II chaingun firing, BFG between flash and release
	int			ready;			// Quake II or III: the gun in hand would fire at once
	int			refire;			// milliseconds until one can fire again after a Quake III shot
	float		suit, breather, haste, regen;	// seconds left on one's own protection and boosts
	int			silenced;		// Quake II shots left
} botarms_t;

typedef enum {BOTITEM_NONE, BOTITEM_WEAPON, BOTITEM_AMMO, BOTITEM_HEALTH, BOTITEM_ARMOR, BOTITEM_POWERUP, BOTITEM_HELD} botitemkind_t;
typedef struct botitem_s
{
	botitemkind_t	kind;
	int			which;			// a powerup's number, or a held thing's
	unsigned	weapons;		// the one it is, or those it's ammo for
	int			gain;			// what they'd get of it now; 0: it would stay where it is.  Armor in points of damage
	int			past;			// health past the most they should have
	int			cells, shard;	// Quake II cells gained and whether this is an armor shard
	int			armorDecay;		// Quake III armor points that decay would make room for
	int			healthRoom;		// missing health before Quake III regeneration
	float		respawn;		// seconds till it's back
} botitem_t;

// Something fired that's still on its way.  Anyone who sees it knows what it is and what that does.
typedef struct botmissile_s
{
	int			gun;			// its firer's number for the weapon; of Quake's, as Bot_Hit has it
	float		damage, splash, radius;	// to who it strikes, and near it, and how near
} botmissile_t;
int			BotSV_Missile (int e, botmissile_t *out);	// 0 if it isn't one

#define	BOTPOWER_GLOW		1			// a quad, or one that can't be hurt: they look the same
#define	BOTPOWER_SUIT		2			// Quake III's battle suit
#define	BOTPOWER_REGEN		4			// a tenth of every second
#define	BOTPOWER_FLIGHT		8
int			BotSV_SeenPowers (int entity);	// those anybody looking at that player now sees on them
int			BotSV_BotGame (int entity);		// 0, 2 or 3: what a bot in that slot plays on this map, there or not
void		BotSV_Arms (int entity, botarms_t *out);
int			BotSV_PlayerGame (int entity);	// the same of any player there is, this computer's too
unsigned	BotSV_GamesInPlay (void);		// a bit for each that somebody there plays: 1<<0, 1<<2 and 1<<3
int			BotSV_ItemFor (int item, int entity, botitem_t *out);	// what it is to them; 0 if it's Quake's
float		BotSV_ItemRespawn (int item, int game);	// seconds till it's back when one of that game's players takes it; 0 if QuakeC says
const char	*BotSV_ItemName (int item);		// its class in Quake III's game or II's if it's from there, else Quake's: for logs
int			BotSV_ItemSounds (int item, const char *sample);	// Quake II's or III's players make this noise, as the bots hear it, taking it
int			BotPR_EntityGlobal (const char *name);	// the entity a global (self, other) holds
int			BotPR_EntityNumber (int value);	// the entity an entity field's value refers to, or 0
int			BotPR_EntityValue (int entity);	// the value an entity field holds to refer to it
int			BotPR_ObituaryPair (int *target, int *attacker);	// in QuakeC's ClientObituary: its two players

/*
==============================================================================

THE BOTS, FOR THE ENGINE

==============================================================================
*/

void		Bot_Init (int argc, const char **argv);		// once, after the filesystem
void		Bot_Shutdown (void);
void		Bot_Frame (void);					// each server frame, before clients think
void		Bot_MapSpawned (void);				// a new map is running
void		Bot_MapEnding (int transition);		// before the world goes; transition keeps the bots for the next
void		Bot_ServerStopped (void);
void		Bot_MapCommand (void);				// a map or saved game is starting by command, not by the game, and the last server is gone
void		Bot_MapRejected (void);			// that map can't be played, so whatever is running goes on
void		Bot_Command (int argc, const char **argv);
int			Bot_MapHasDeathmatchStart (const char *map, char *title, int titlesize);	// title is optional
void		Bot_ListMatchMaps (void (*found) (const char *name, const char *title, void *context), void *context);	// every level a botmatch can be played on, Quake's first
void		Bot_LevelRejected (const char *map);	// the level can't change to that one, so it hasn't
const char	*Bot_LevelFailed (const char *map);	// nor load it, with the last one gone: which to try instead, or ""

// what the server saw
void		Bot_HeardSound (int entity, const char *sample, float volume, float attenuation, const float origin[3]);
void		Bot_MuzzleFlash (int entity);
void		Bot_PowerArmor (int entity, int shield);	// it sparks, taking a hit
// one player's shot hurts another, for that much before armor.  gun is as botarms_t numbers them, and
// Quake's are 0 the axe to 7 the lightning gun, as impulses less one
void		Bot_Hit (int attacker, int target, int gun, float damage);
void		Bot_Broadcast (const char *text);
int			Bot_WantsTriggerReceipts (int entity);
// whether a botmatch keeps this client slot for one of its bots
int			Bot_ReservesSlot (int entity);
int			Bot_MatchActive (void);			// a botmatch is being played
int			Bot_MatchWanted (void);			// or its map is only now being loaded
void		Bot_MixedOrder (int *order, int slots, int games);	// indices into this match's available games
int			Bot_GetDebugSnapshot (int entity, int details, botdebug_t *out);
int			Bot_FindDoubleJump (int entity, int which, float start[3]);	// developer test: where the map's double jump of that number starts; 0 for none
void		Bot_TryDoubleJump (int entity, int which);	// and has a bot put there make it
int			Bot_TryRocketJump (int entity);		// developer test: from where it stands, to any floor it can; 0 for no such bot
const char	*Bot_LevelChange (const char *map);	// the level QuakeC's changelevel goes to: in bot training, training's, in a rotation, its next, or "" when none is left
int			Bot_TrainingActive (void);		// bot training (bottrain) is running
void		Bot_TrainingStop (void);		// as bottrain stop, quietly
void		Bot_TrainingNote (const char *kind, const char *note);	// for training's session trace
int			Bot_TrainingTraceState (float *sincemark);	// 0 off, 1 recording, 2 failed
void		Bot_ClientCommand (int entity, const char *text);	// QuakeC's stuffcmd to a player
const char	*Bot_TrainingMode (int *limit);	// its score, and "stay", "cycle" or "auto"
void		Bot_TriggerTouched (int entity, int trigger, const float before[3], const float after[3]);

#ifdef __cplusplus
}
#endif

#endif
