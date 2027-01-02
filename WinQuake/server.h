/*
Copyright (C) 1996-1997 Id Software, Inc.
Copyright (C) 2026 the upQuake developers
Modified by the upQuake developers on 2026-12-09, 2026-12-13, 2026-12-19,
2026-12-20, 2026-12-31.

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
// server.h

typedef struct
{
	int			maxclients;
	int			maxclientslimit;
	struct client_s	*clients;		// [maxclients]
	int			serverflags;		// episode completion information
	qboolean	changelevel_issued;	// cleared when at SV_SpawnServer
} server_static_t;

//=============================================================================

typedef enum {ss_loading, ss_active} server_state_t;

#define	MAX_SIGNON_BUFFERS	256		// of NET_MSGLEN each
#define	MAX_LARGE_EDICT_SOUNDS	(NET_DATAGRAM / 11)	// the smallest protocol 15 sound is 11 bytes
#define	SV_RMQ_FLAGS		(PRFL_INT32COORD | PRFL_SHORTANGLE)

typedef struct
{
	sizebuf_t	*current;
	int		count;
	int		num_statics;
	int		commands;		// complete commands QuakeC wrote to it
	int		qc_start;		// start of the current QuakeC write sequence, or -1
	sizebuf_t	*parts[MAX_SIGNON_BUFFERS];
} sv_signon_t;

#define SV_WATER_BLASTS 4
typedef struct
{
	vec3_t origin;
	float reach, speed, radius;
	byte hit[(MAX_EDICTS + 7) / 8];
} waterblast_t;

typedef struct
{
	qboolean	active;				// false if only a net client

	waterblast_t waterblasts[SV_WATER_BLASTS];
	unsigned nextwaterblast;
	qboolean	paused;
	qboolean	loadgame;			// handle connections specially

	double		time;
	
	int			lastcheck;			// used by PF_checkclient
	double		lastchecktime;
	
	char		name[64];			// map name
#ifdef QUAKE2
	char		startspot[64];
#endif
	char		modelname[64];		// maps/<name>.bsp, for model_precache[0]
	struct model_s 	*worldmodel;
	char		*model_precache[MAX_MODELS];	// NULL terminated
	struct model_s	*models[MAX_MODELS];
	char		*sound_precache[MAX_SOUNDS];	// NULL terminated
	char		*lightstyles[MAX_LIGHTSTYLES];
	int			num_edicts;
	int			max_edicts;
	edict_t		*edicts;			// can NOT be array indexed, because
									// edict_t is variable sized, but can
									// be used to reference the world ent
	server_state_t	state;			// some actions are only valid during load

	int			protocol;			// PROTOCOL_VERSION, PROTOCOL_FITZQUAKE or PROTOCOL_RMQ
	int			protocolflags;		// PRFL_: what protocol 999's coordinates and angles are
	qboolean	signon_needs_rmq;	// the signon holds what protocol 15 can't carry: a static
										// entity's fields, or a command original clients don't know
	qboolean	rmq_unfit;			// the sign-on cannot be sent with wider fields
	int			spawn_protocol;		// protocol declared by QuakeC's svc_version, if any
	int			spawn_high_entity;	// QuakeC entity warning deferred until protocol selection
	qboolean	warned_id_entity_fields;
	qboolean	warned_high_entity;	// QuakeC sent an entity number a client can't take
	qboolean	spawning;
	sizebuf_t	*spawn_messages[MAX_SCOREBOARD];	// MSG_ONE, after the new serverinfo

	sizebuf_t	datagram;
	byte		datagram_buf[MAX_DATAGRAM];
	// sounds in datagram of entities past PROTOCOL15_MAX_EDICTS, on protocol 15:
	// kept apart for clients that can't take them
	struct { int start, end, ent; } large_edict_sounds[MAX_LARGE_EDICT_SOUNDS];
	int			num_large_edict_sounds;

	sizebuf_t	reliable_datagram;	// copied to all clients at end of frame
	byte		reliable_datagram_buf[MAX_DATAGRAM];

// the signon: what's sent once to a joining client, its statics, ambient
// sounds and baselines.  It's in parts of up to NET_MSGLEN, each sent as
// one message. In auto mode on a small map, build the signon with the
// original field widths and an alternate with wider coordinates and angles.
	sv_signon_t	signon;
	sv_signon_t	rmq_signon;
} server_t;


#define	SENDSIGNON_PARTS	2		// client_t sendsignon: the signon's parts are going

#define	NUM_PING_TIMES		16
#define	NUM_SPAWN_PARMS		16

typedef struct client_s
{
	qboolean		active;				// false = client is free
	qboolean		spawned;			// false = don't send datagrams
	qboolean		dropasap;			// has been told to go to another level
	qboolean		privileged;			// can execute any host command
	qboolean		sendsignon;			// only valid before spawned
	int				signonidx;			// the next part of the signon to send, while
										// sendsignon is SENDSIGNON_PARTS (after prespawn)
	qboolean		signon_separate;	// last reliable send was a signon part by itself
	qboolean		bot;				// a native bot: no connection, and its moves come from sv_botglue.c
	int				maxedicts;			// the entities it says it holds ("maxedicts"), 0 if unsaid

	double			last_message;		// reliable messages must be sent
										// periodically

	struct qsocket_s *netconnection;	// communications handle

	usercmd_t		cmd;				// movement
	vec3_t			wishdir;			// intended motion calced from cmd

	sizebuf_t		message;			// can be added to at any time,
										// copied and clear once per frame
	byte			msgbuf[MAX_MSGLEN];
	edict_t			*edict;				// EDICT_NUM(clientnum+1)
	char			name[32];			// for printing to other people
	int				colors;
		
	float			ping_times[NUM_PING_TIMES];
	int				num_pings;			// ping_times[num_pings%NUM_PING_TIMES]

// spawn parms are carried from level to level
	float			spawn_parms[NUM_SPAWN_PARMS];

// client known data for deltas	
	int				old_frags;

// watching a botmatch (sv_spectate.c)
	int				spectate;			// SPECTATE_
	int				spectarget;			// the player followed, an edict number
	float			specheld;			// how long they've been watched
	float			speclost;			// how long since they were last alive
	qboolean		specmanual;			// chosen by spectate_next or jump, so kept
	int				specstep;			// players to step on by, from spectate_next or jump
	const struct arsenal_s *specweapon;
	double			specswitch;
	qboolean		specresume;			// return armed after watching another camera
	qboolean		specarmed;			// local botmatch free camera with weapons
	qboolean		specfirereleased;	// fire let go since spectating began: the next press rejoins
	qboolean		specrejoin;			// fire pressed: back in before the world moves
	int				specsent;			// the STAT_SPECTATE last sent
	int				specsenteyes;		// and STAT_SPECTATEEYES
	qboolean		speclostnow;		// the player watched isn't alive
	int				specdmgent;			// whose damage the next two count from
	float			specdmgtake, specdmgsave;
} client_t;

#define	SPECTATE_OFF		0
#define	SPECTATE_FREE		1		// flying free
#define	SPECTATE_FOLLOW		2		// following the players, from behind
#define	SPECTATE_EYES		3		// through their eyes
#define	SPECTATE_WATCHING(cl)	((cl)->spectate >= SPECTATE_FOLLOW)


//=============================================================================

// edict->movetype values
#define	MOVETYPE_NONE			0		// never moves
#define	MOVETYPE_ANGLENOCLIP	1
#define	MOVETYPE_ANGLECLIP		2
#define	MOVETYPE_WALK			3		// gravity
#define	MOVETYPE_STEP			4		// gravity, special edge handling
#define	MOVETYPE_FLY			5
#define	MOVETYPE_TOSS			6		// gravity
#define	MOVETYPE_PUSH			7		// no clip to world, push and crush
#define	MOVETYPE_NOCLIP			8
#define	MOVETYPE_FLYMISSILE		9		// extra size to monsters
#define	MOVETYPE_BOUNCE			10
#ifdef QUAKE2
#define MOVETYPE_BOUNCEMISSILE	11		// bounce w/o gravity
#define MOVETYPE_FOLLOW			12		// track movement of aiment
#endif

// edict->solid values
#define	SOLID_NOT				0		// no interaction with other objects
#define	SOLID_TRIGGER			1		// touch on edge, but not blocking
#define	SOLID_BBOX				2		// touch on edge, block
#define	SOLID_SLIDEBOX			3		// touch on edge, but not an onground
#define	SOLID_BSP				4		// bsp clip, touch on edge, block

// edict->deadflag values
#define	DEAD_NO					0
#define	DEAD_DYING				1
#define	DEAD_DEAD				2

#define	DAMAGE_NO				0
#define	DAMAGE_YES				1
#define	DAMAGE_AIM				2

// edict->flags
#define	FL_FLY					1
#define	FL_SWIM					2
//#define	FL_GLIMPSE				4
#define	FL_CONVEYOR				4
#define	FL_CLIENT				8
#define	FL_INWATER				16
#define	FL_MONSTER				32
#define	FL_GODMODE				64
#define	FL_NOTARGET				128
#define	FL_ITEM					256
#define	FL_ONGROUND				512
#define	FL_PARTIALGROUND		1024	// not all corners are valid
#define	FL_WATERJUMP			2048	// player jumping out of water
#define	FL_JUMPRELEASED			4096	// for jump debouncing
#ifdef QUAKE2
#define FL_FLASHLIGHT			8192
#define FL_ARCHIVE_OVERRIDE		1048576
#endif

// entity effects

#define	EF_BRIGHTFIELD			1
#define	EF_MUZZLEFLASH 			2
#define	EF_BRIGHTLIGHT 			4
#define	EF_DIMLIGHT 			8
#ifdef QUAKE2
#define EF_DARKLIGHT			16
#define EF_DARKFIELD			32
#define EF_LIGHT				64
#define EF_NODRAW				128
#endif

#define	SPAWNFLAG_NOT_EASY			256
#define	SPAWNFLAG_NOT_MEDIUM		512
#define	SPAWNFLAG_NOT_HARD			1024
#define	SPAWNFLAG_NOT_DEATHMATCH	2048

#ifdef QUAKE2
// server flags
#define	SFL_EPISODE_1		1
#define	SFL_EPISODE_2		2
#define	SFL_EPISODE_3		4
#define	SFL_EPISODE_4		8
#define	SFL_NEW_UNIT		16
#define	SFL_NEW_EPISODE		32
#define	SFL_CROSS_TRIGGERS	65280
#endif

//============================================================================

extern	cvar_t	teamplay;
extern	cvar_t	skill;
extern	cvar_t	deathmatch;
extern	cvar_t	coop;
extern	cvar_t	fraglimit;
extern	cvar_t	timelimit;

extern	server_static_t	svs;				// persistant server info
extern	server_t		sv;					// local server

extern	client_t	*host_client;

extern	vec3_t		sv_skystrike;	// where a missile touching the sky stopped
extern	qboolean	sv_skystruck;	// while its touch runs

extern	jmp_buf 	host_abortserver;

extern	double		host_time;

extern	edict_t		*sv_player;

//===========================================================

void SV_Init (void);

void SV_StartParticle (vec3_t org, vec3_t dir, int color, int count);
void SV_StartSound (edict_t *entity, int channel, char *sample, int volume,
    float attenuation);

void SV_DropClient (qboolean crash);

void SV_SendClientMessages (void);
void SV_ClearDatagram (void);

int SV_ModelIndex (char *name);
void SV_SignonRoom (int need);			// a new part of the signon if this won't fit
void SV_SignonQCRoom (int need, int wide);
void SV_SignonQCWritten (void);
void SV_SignonEndQC (void);
sizebuf_t *SV_ClientQCDest (int clientnum, size_t size);
void SV_WriteQCProtocolFloat (sizebuf_t *msg, void (*write)(sizebuf_t *, float, int), float value);
int SV_EntityAlpha (edict_t *ent);		// ENTALPHA_, from the game's alpha field
qboolean SV_EntityNeedsExtendedProtocol (edict_t *ent);
qboolean SV_ClientIsLocal (client_t *client);
int SV_ClientEdictLimit (client_t *client);
void SV_WarnHighEntity (int entity);

void SV_SetIdealPitch (void);

void SV_AddUpdates (void);

void SV_ClientThink (void);
void SV_AddClientToServer (struct qsocket_s	*ret);

void SV_ClientPrintf (char *fmt, ...);
void SV_BroadcastPrintf (char *fmt, ...);

void SV_Physics (void);
qboolean SV_RunThink (edict_t *ent);
void SV_Impact (edict_t *e1, edict_t *e2);
void SV_CheckVelocity (edict_t *ent);
void SV_CheckStuck (edict_t *ent);
void SV_WaterBlast (edict_t *source, float damage);

qboolean SV_CheckBottom (edict_t *ent);
qboolean SV_movestep (edict_t *ent, vec3_t move, qboolean relink);

void SV_WriteClientdataToMessage (edict_t *ent, sizebuf_t *msg);
void SV_WriteClientdataBody (edict_t *ent, sizebuf_t *msg);
void SV_WriteServerinfo (sizebuf_t *msg, int viewentity);
void SV_WriteEntitiesToClient (client_t *client, sizebuf_t *msg, int limit);
void SV_WriteDatagramEvents (sizebuf_t *msg, int limit);

void SV_MoveToGoal (void);

void SV_CheckForNewClients (void);
void SV_RunClients (void);
void SV_SaveSpawnparms ();
#ifdef QUAKE2
void SV_SpawnServer (char *server, char *startspot);
#else
void SV_SpawnServer (char *server);
#endif

// the native bots (sv_botglue.c; sv_bots.h is their side)
void SV_BotInit (void);

// sv_spectate.c
void SV_SpectateInit (void);
void SV_SpectateBegin (client_t *cl);
qboolean SV_SpectateWeaponPhysics (client_t *cl);
void SV_SpectateButtons (client_t *cl, int bits);
qboolean SV_SpectateClientdata (client_t *cl, sizebuf_t *msg);
void SV_SpectateBeforePhysics (void);
void SV_SpectateAfterPhysics (void);
qboolean SV_SpectateIntermission (void);	// QuakeC has ended the level
void SV_Ghost (edict_t *ent);		// a spectator: unseen, untouched, flying
void SV_NewEdictGeneration (edict_t *ent);
void SV_BotReadMove (client_t *client);
void SV_BotFinishFrame (client_t *client);
void SV_BotHit (edict_t *targ, edict_t *inflictor, edict_t *attacker, float damage);
void SV_BotRecordFrame (client_t *client);
void SV_BotStopDemos (void);
void SV_BotTouch (edict_t *ent, edict_t *trigger, unsigned entgen, unsigned triggergen, const vec3_t before);
void BotSV_DropBot (int entity);
unsigned BotSV_EdictGeneration (int e);
void Bot_Shutdown (void);
void Bot_Frame (void);
void Bot_MapSpawned (void);
void Bot_MapEnding (int transition);
void Bot_ServerStopped (void);
void Bot_MapCommand (void);
void Bot_MapRejected (void);
void Bot_HeardSound (int entity, const char *sample, float volume, float attenuation, const float origin[3]);
void Bot_MuzzleFlash (int entity);
void Bot_PowerArmor (int entity, int shield);
void Bot_Broadcast (const char *text);
int Bot_WantsTriggerReceipts (int entity);
int Bot_ReservesSlot (int entity);
extern	cvar_t	sv_maprotation;
const char *Bot_LevelChange (const char *map);
void Bot_LevelRejected (const char *map);
const char *Bot_LevelFailed (const char *map);
int Bot_TrainingActive (void);
void Bot_TrainingStop (void);
void Bot_TrainingNote (const char *kind, const char *note);
int Bot_TrainingTraceState (float *sincemark);
void Bot_ClientCommand (int entity, const char *text);
const char *Bot_TrainingMode (int *limit);
