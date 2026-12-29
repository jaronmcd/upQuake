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
q2native.h -- Quake II's campaign, played by its own game

id's game code runs as a library (q2game.h), with this computer's one player
in it.  Quake's server stays under it with nothing in its level but that
player, who is moved to where the library has them: it keeps the time, and
takes the keys.  What the library shows is drawn straight from its entities,
not sent, so there's no demo of it and nobody else can join.
*/

#ifndef Q2NATIVE_H
#define Q2NATIVE_H

#ifdef GLQUAKE

#include "q2game.h"

/*
sv_q2native.c
*/
qboolean	Q2N_Wanted (void);				// for the map just loaded: its campaign, alone, and the library's there
char	*Q2N_MapEntities (void);			// what Quake's server has in it
void	Q2N_Spawn (void);					// the level, in the library.  Host_Errors if it can't be
void	Q2N_Physics (edict_t *ent);			// the player's frame, and all else with it
void	Q2N_Leaving (void);					// a level change
void	Q2N_Restarting (void);				// the same level again, as it was come into
void	Q2N_NewGame (void);
void	Q2N_Stop (void);
qboolean	Q2N_Command (void);				// a command from the player: false if it isn't the game's
const char	*Q2N_Save (FILE *f);				// first with NULL, which says why it can't be if it can't; then after the version and the comment
const char	*Q2N_ReadSave (FILE *f, char *problem, int size);	// the map to spawn once it's taken, or NULL and why not
void	Q2N_TakeSave (void);
void	Q2N_DropSave (void);
qboolean	Q2N_IsCampaign (const char *name);	// "q2:base1": it can be asked before the switch to it
qboolean	Q2N_Alone (const char *name);	// whether it can be played without Quake's files, saying why not
void	Q2N_Init (void);
void	Q2N_Describe (void);

// for drawing.  Entities are as they were at the last two tenths of a second, blend of the way from one to the next.
typedef struct
{
	q2gentity_t	now, before;
	qboolean	fresh;						// not there before, or somewhere else: before is now
} q2nentity_t;

typedef struct
{
	q2gview_t	now, before;
	float		blend;
	vec3_t		origin;						// theirs, as smooth as frames are
	float		stepped;					// up a stair just now, still to be seen
	int			ticks;						// tenths of a second played
} q2nview_t;

extern qboolean	q2n_active;					// a level of it's being played
extern qboolean	q2n_quake;					// and by Quake's player, with their weapons, movement and status bar
extern qboolean	q2n_quake3;					// or by Quake III's
qboolean	Q2N_HaveQuake (void);				// says so if not
qboolean	Q2N_Intermission (void);
qboolean	Q2N_View (q2nview_t *out);		// false till the player's in
int			Q2N_Bring (const char *classname);	// for sv_testkill: as Bring and Hurt in q2game.h
int			Q2N_Hurt (int damage, qboolean bodies);
qboolean	Q2N_Dead (int number);			// somebody's body, or what's left of it
qboolean	Q2N_Stands (int number);		// on their feet, on the ground
qboolean	Q2N_Lives (int number);			// a player or a monster alive, who can move on a rig
int		Q2N_Entities (const q2nentity_t **out, float *blend);
const q2game_t	*Q2N_Game (void);
qboolean	Q2N_Seen (const float mins[3], const float maxs[3], const int areas[2]);	// from where the player's eyes are

/*
cl_q2native.c
*/
void	CL_Q2NNewMap (void);
void	CL_Q2NPrecache (void);
void	CL_Q2NRelink (void);				// its entities into those to draw, with their lights, trails and sounds
void	CL_Q2NEffect (const q2geffect_t *effect);
void	CL_Q2NFlash (int ent, int kind, int monster, const float origin[3], const float angles[3], const float offset[3]);
void	CL_Q2NSound (int ent, const float origin[3], int channel, const char *name, float volume, float attenuation, float delay);
qboolean	CL_Q2NView (void);				// false if there's none to give
void	CL_Q2NDrawHud (void);
int		CL_Q2NNumber (const struct entity_s *ent);	// whose body that is to draw, 0 if it's something else
int		CL_Q2NLit (int key, const struct entity_s *ent);	// whether the dynamic light of that key is ent's own
struct entity_s	*CL_Q2NShown (int number);		// as it was just drawn, or would have been from outside; NULL if it wasn't
void	CL_Q2NPlace (const q2nentity_t *p, float blend, float *origin, float *angles);	// where it's drawn
struct model_s	*CL_Q2NModel (int index);		// from Q2G_CS_MODELS
void	CL_Q2NDrawBeams (void);
int		CL_Q2NLightLevel (const float eyes[3]);
qboolean	CL_Q2NBlend (float blend[4]);	// the screen's color

/*
cl_q2quake.c: its things, sounds and what its status bar hasn't, with Quake's player
*/
typedef struct {const char *quake2, *quake; int skin; vec3_t offset;} q2qlook_t;
const q2qlook_t	*CL_Q2QLook (const char *model);	// NULL if it's as Quake II has it
const char	*CL_Q2QModel (int n);				// all of Quake's in turn, then NULL
const char	*CL_Q2QSound (const char *name);		// "" for none.  One of the player's own.
int		CL_Q2QBody (int frame);						// Quake's for one of Quake II's
void	CL_Q2QDrawHud (int bottom, int right);	// with Quake III's too: what's over its own, and where the keys end

/*
cl_q2quake3.c: the same with Quake III's player
*/
const char	*CL_Q2Q3Look (const char *model);	// the name of what's to be seen for it, or NULL
const char	*CL_Q2Q3Model (int n);
const char	*CL_Q2Q3Sound (const char *name);

/*
cl_q2film.c.  While one shows, the server, the client and their time stand still.
*/
void	CL_FilmInit (void);
void	CL_FilmStart (const char *names, const char *then);	// "one.cin+two.pcx", and a command for when they've been seen
void	CL_FilmStop (void);					// without that
qboolean	CL_FilmShowing (void);
qboolean	CL_FilmKey (void);				// one was pressed: true if it's the film's
void	CL_FilmFrame (void);
void	CL_FilmDraw (void);

#else

#define	CL_FilmStop()
#define	CL_FilmShowing()	false
#define	CL_FilmKey()		false
#define	CL_FilmFrame()
#define	q2n_active			false
#define	q2n_quake			false
#define	q2n_quake3			false
#define	Q2N_Wanted()		false
#define	Q2N_MapEntities()	NULL
#define	Q2N_Spawn()
#define	Q2N_Physics(ent)
#define	Q2N_Leaving()
#define	Q2N_Restarting()
#define	Q2N_NewGame()
#define	Q2N_Stop()
#define	Q2N_Command()		false
#define	Q2N_Save(f)			((const char *)NULL)
#define	Q2N_ReadSave(f, problem, size)	(snprintf (problem, size, "Quake II's campaign needs glquake"), (const char *)NULL)
#define	Q2N_TakeSave()
#define	Q2N_DropSave()
#define	Q2N_IsCampaign(name)	false
#define	Q2N_Alone(name)		true
#define	Q2N_Init()
#define	Q2N_Describe()

#endif

#endif
