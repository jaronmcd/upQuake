/*
Copyright (C) 1997-2001 Id Software, Inc.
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
q2game.h -- between the engine and Quake II's own game

id's game code (thirdparty/quake2/game) is a library of its own beside the
engine, since its names are Quake's names for other things.  This is all
either knows of the other: q2game.c is the library's side, and sv_q2native.c
the engine's.  Everything is plain C, with nothing of either's headers.

Whose memory is whose: each side frees only what it allocated.  A string or
an array handed over is the giver's, and good until the next call, but for
the host and its functions, which must outlast the game.  Entities are
numbers.  Nothing longjmps across: a call the game gave up on returns 0,
with why in Error (), and then only Stop may follow.  One game at a time,
from one thread.
*/

#ifndef Q2GAME_H
#define Q2GAME_H

#include "q3player.h"

#define	Q2GAME_VERSION		6		// goes up with any change below
#define	Q2GAME_ENTRY		"Q2Game_Open"

#define	Q2G_MAXENTITIES		1024
#define	Q2G_STATS			32
#define	Q2G_ITEMS			256
#define	Q2G_MODELS			4

// whose player it is
#define	Q2G_PLAYER_QUAKE2	0
#define	Q2G_PLAYER_QUAKE	1
#define	Q2G_PLAYER_QUAKE3	2

// places in the config strings, id's CS_
#define	Q2G_CS_NAME			0
#define	Q2G_CS_TRACK		1
#define	Q2G_CS_SKY			2
#define	Q2G_CS_STATUSBAR	5
#define	Q2G_CS_MODELS		32
#define	Q2G_CS_SOUNDS		(Q2G_CS_MODELS + 256)
#define	Q2G_CS_IMAGES		(Q2G_CS_SOUNDS + 256)
#define	Q2G_CS_LIGHTS		(Q2G_CS_IMAGES + 256)
#define	Q2G_CS_ITEMS		(Q2G_CS_LIGHTS + 256)
#define	Q2G_CS_MAX			(Q2G_CS_ITEMS + 256 + 256 + 512)

typedef struct
{
	int		allsolid, startsolid;
	float	fraction, endpos[3], normal[3];
	int		contents, surfaceflags;
} q2gtrace_t;

// something to see or hear once: an svc_temp_entity, as its parts came.  From Q2G_QUAKE on it's one of Quake's, or this engine's own with it.
#define	Q2G_QUAKE			200
typedef struct
{
	int		type;				// id's TE_
	int		numpos, numnum;
	float	pos[4][3], dir[3];
	int		num[8];
} q2geffect_t;

typedef struct
{
	int			number;
	float		origin[3], angles[3], oldorigin[3];
	float		absmin[3], absmax[3];
	int			model[Q2G_MODELS];	// from Q2G_CS_MODELS, 255 a player's
	int			frame, skin;
	unsigned	effects;			// id's EF_, RF_ and EV_
	int			renderfx, sound, event;
	int			solid;				// 1 for a brush model
	int			areas[2];			// 0 for none
} q2gentity_t;

// what a player of Quake III's has, for its status bar and its view
typedef struct
{
	int		weapon, weapons, ammo[NUM_Q3WEAPONS];
	int		legs, torso;			// q3anim_t
	int		holdable;				// its place in id's items
	int		pickup, pickups;		// the same of what was picked up last, and how many there've been
	int		powerups[NUM_Q3POWERUPS];	// seconds left
	int		hits, firing, land, lands, reward, rewards;
} q2g3view_t;

typedef struct
{
	float	origin[3], velocity[3], mins[3], maxs[3];
	float	viewheight;
	int		health, dead, onground, waterlevel, noclip;
	int		movetype;				// id's pmtype_t
	float	viewangles[3], viewoffset[3], kick[3];
	float	gunangles[3], gunoffset[3];
	int		gunmodel, gunframe;
	float	blend[4], fov;
	int		flags;					// id's RDF_
	int		intermission;
	short	stats[Q2G_STATS];

	// with Quake's player, what they have as Quake numbers it: its IT_ bits, and shells, nails, rockets and cells
	int		player;					// Q2G_PLAYER_: what's below is for the other two
	int		items, weapon, ammo[4], armor;
	int		flashes;				// shots so far
	int		keys[8];				// pictures of the keys and other things the level's to be got through with
	float	hurtfrom[3];			// where the last harm came from
	float	picked;					// changes as something's picked up
	int		body;					// their body's frame, one of id's
	q2g3view_t	quake3;
} q2gview_t;

typedef struct
{
	int		msec;					// up to 250
	int		attack, use, any;
	float	angles[3];
	float	forwardmove, sidemove, upmove;
	int		lightlevel;
} q2gcmd_t;

// The player or a monster has died, or their body's been blown apart, or both at once.  It's told as it happens: after
// what killed them pushed them, before anything else of the player is changed.  A monster that goes off like a bomb, or
// has a death that's a scene of its own, isn't told of.
typedef struct q2gdeath_s
{
	int		number, died, gibbed, damage;
	int		skin;					// what the body wears from now on
	int		head;					// from Q2G_CS_MODELS: what's thrown in place of its head once it's gibbed
	float	velocity[3];
	int		known;					// whether it came from anywhere, for the next two
	float	dir[3], point[3];		// the way it went, and where it struck
} q2gdeath_t;

// What a living monster or the player was hurt by, before they show their pain
typedef struct q2ghit_s
{
	int		number, damage;
	int		health;					// what they had before it
	int		known;					// whether it came from anywhere, for the rest
	int		direct;					// it struck them there itself, and isn't a blast from there
	float	dir[3], point[3];
} q2ghit_t;

// what the engine does for the game
typedef struct
{
	int		version, size;

	void	(*Print) (int level, const char *text);			// id's PRINT_
	void	(*CenterPrint) (const char *text);
	void	(*Command) (const char *text);					// for the console, once this frame's done
	int		(*Cvar) (const char *name, char *value, int size);	// 0 if it's not one of the engine's
	void	(*SetCvar) (const char *name, const char *value);

	// the map, in Quake II's own contents and surface flags.  Model 0 is the world.
	int		(*NumModels) (void);
	void	(*ModelBounds) (int model, float mins[3], float maxs[3]);
	void	(*Trace) (int model, const float *origin, const float *angles, const float start[3], const float mins[3],
				const float maxs[3], const float end[3], int mask, q2gtrace_t *out);
	int		(*Contents) (int model, const float *origin, const float *angles, const float p[3]);
	int		(*Visible) (const float from[3], const float to[3], int hearing);
	void	(*BoxAreas) (const float mins[3], const float maxs[3], int areas[2]);
	int		(*AreasConnected) (int area1, int area2);
	void	(*SetPortal) (int portal, int open);

	void	(*ConfigString) (int index, const char *text);	// it's changed
	// origin is where it is now.  Its name is as in Q2G_CS_SOUNDS.
	void	(*Sound) (int ent, const float origin[3], int channel, const char *name, float volume, float attenuation, float delay);
	void	(*Effect) (const q2geffect_t *effect);
	void	(*Flash) (int ent, int kind, int monster, const float origin[3], const float angles[3], const float offset[3]);	// id's MZ_, or MZ2_
	void	(*Death) (const q2gdeath_t *death);
	void	(*Hit) (const q2ghit_t *hit);

	// how Quake III's player moves, NULL if that isn't here, and what one of the game's things is to them
	const q3player_t	*(*Quake3) (void);
	const q3pair_t	*(*Quake3Pair) (const char *classname, int spawnflags);
} q2ghost_t;

// what the game does for the engine.  Each returns 0 if it failed.
typedef struct
{
	int		version, size;

	int		(*Start) (void);		// a new game
	void	(*Stop) (void);			// frees everything
	// between levels: whose the player is, a Q2G_PLAYER_.  One who takes over from another has only the keys.
	int		(*Player) (int whose);
	// a level, from the map's own entities, or as WriteLevel had it: left, and so gone on with for a while, or not
	int		(*Spawn) (const char *map, const char *entities, const char *spawnpoint, const char *was, int left);
	int		(*Begin) (const char *name);	// the player comes in
	int		(*Think) (const q2gcmd_t *cmd, float turned[3]);	// and how far the game itself turned them
	int		(*Frame) (float turned[3]);		// a tenth of a second
	int		(*Command) (int argc, const char *const *argv, const char *args);

	int		(*Place) (const float origin[3]);	// puts the player there, still: for tests
	// And these.  One of a kind of monster stood before the player: its number, or 0.  And that much damage from the
	// player to every living monster, or just enough of it if it's 0; or to the bodies too: how many were hurt.
	int		(*Bring) (const char *classname);
	int		(*Hurt) (int damage, int bodies);

	void	(*View) (q2gview_t *out);
	int		(*Entities) (const q2gentity_t **out);		// how many, as they were after the last frame
	int		(*Dead) (int ent);							// whether that's somebody's body, or what's left of it, at this moment
	int		(*Stands) (int ent);						// or has its feet on the ground, and isn't swimming
	int		(*Lives) (int ent);							// or is a player or monster, alive, and moves as one body
	const char	*(*ConfigString) (int index);
	const char	*(*Layout) (void);
	const int	*(*Inventory) (void);					// Q2G_ITEMS of them

	// saves, as text: any version of the game that knows all they name can have them
	const char	*(*WriteLevel) (int player);			// with the player in it, or as it's left behind
	const char	*(*WriteGame) (void);					// what goes from level to level
	int		(*ReadGame) (const char *text);				// in place of a new one's
	// What's wrong with one, or NULL: a game's if there's no map, else that map's, with as many models as it has
	// and the player in it or not.  Any time: the game being played doesn't notice.
	const char	*(*Check) (const char *text, const char *map, int nummodels, int player);

	const char	*(*Error) (void);
} q2game_t;

// NULL if the versions differ
typedef const q2game_t *(*q2gopen_t) (const q2ghost_t *host);

#endif
