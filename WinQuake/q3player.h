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
q3player.h -- how a player of Quake III's moves and works their weapons, wherever they are

The library q3player holds id's own code for it, unchanged (bg_pmove.c,
bg_slidemove.c and bg_misc.c in thirdparty/quake3/game), and shows one name,
Q3Player_Open.  What that needs of the world it asks for by q3move_t's
callbacks, so that it may be a level of any of the games.  sv_quake3.c is
its caller.

The numbers here are id's (bg_public.h); q3player.c fails to compile if one
differs.  Times are in thousandths of a second.
*/

#ifndef Q3PLAYER_H
#define Q3PLAYER_H

#define	Q3PLAYER_VERSION	1
#define	Q3PLAYER_ENTRY		"Q3Player_Open"

typedef enum {Q3W_NONE, Q3W_GAUNTLET, Q3W_MACHINEGUN, Q3W_SHOTGUN, Q3W_GRENADELAUNCHER, Q3W_ROCKETLAUNCHER, Q3W_LIGHTNING,
	Q3W_RAILGUN, Q3W_PLASMAGUN, Q3W_BFG, NUM_Q3WEAPONS} q3weapon_t;
typedef enum {Q3P_NONE, Q3P_QUAD, Q3P_BATTLESUIT, Q3P_HASTE, Q3P_INVIS, Q3P_REGEN, Q3P_FLIGHT, NUM_Q3POWERUPS} q3powerup_t;
typedef enum {Q3H_NONE, Q3H_TELEPORTER, Q3H_MEDKIT, NUM_Q3HOLDABLES} q3holdable_t;
typedef enum {Q3I_BAD, Q3I_WEAPON, Q3I_AMMO, Q3I_ARMOR, Q3I_HEALTH, Q3I_POWERUP, Q3I_HOLDABLE, Q3I_OTHER} q3itemkind_t;
typedef enum {Q3S_READY, Q3S_RAISING, Q3S_DROPPING, Q3S_FIRING} q3weaponstate_t;

typedef enum {Q3E_NONE, Q3E_FOOTSTEP, Q3E_FOOTSTEP_METAL, Q3E_FOOTSPLASH, Q3E_FOOTWADE, Q3E_SWIM,
	Q3E_STEP_4, Q3E_STEP_8, Q3E_STEP_12, Q3E_STEP_16, Q3E_FALL_SHORT, Q3E_FALL_MEDIUM, Q3E_FALL_FAR,
	Q3E_JUMP_PAD, Q3E_JUMP, Q3E_WATER_TOUCH, Q3E_WATER_LEAVE, Q3E_WATER_UNDER, Q3E_WATER_CLEAR,
	Q3E_ITEM_PICKUP, Q3E_GLOBAL_ITEM_PICKUP, Q3E_NOAMMO, Q3E_CHANGE_WEAPON, Q3E_FIRE_WEAPON, Q3E_USE_ITEM} q3event_t;

// a body's animations, in the order of a model's animation.cfg
typedef enum {Q3A_DEATH1, Q3A_DEAD1, Q3A_DEATH2, Q3A_DEAD2, Q3A_DEATH3, Q3A_DEAD3, Q3A_TORSO_GESTURE, Q3A_TORSO_ATTACK,
	Q3A_TORSO_ATTACK2, Q3A_TORSO_DROP, Q3A_TORSO_RAISE, Q3A_TORSO_STAND, Q3A_TORSO_STAND2, Q3A_LEGS_WALKCR, Q3A_LEGS_WALK,
	Q3A_LEGS_RUN, Q3A_LEGS_BACK, Q3A_LEGS_SWIM, Q3A_LEGS_JUMP, Q3A_LEGS_LAND, Q3A_LEGS_JUMPB, Q3A_LEGS_LANDB,
	Q3A_LEGS_IDLE, Q3A_LEGS_IDLECR, Q3A_LEGS_TURN, Q3A_FILE = 31, Q3A_LEGS_BACKCR = 32, Q3A_LEGS_BACKWALK, NUM_Q3ANIMS} q3anim_t;
#define	Q3A_TOGGLE			128		// changes when one starts again

#define	Q3PMF_DUCKED		1
#define	Q3PMF_TIME_KNOCKBACK	64
#define	Q3PMF_RESPAWNED		512
#define	Q3PMF_USE_ITEM_HELD	1024

#define	Q3B_ATTACK			1
#define	Q3B_USE				4
#define	Q3B_WALKING			16

#define	Q3C_SOLID			1
#define	Q3C_LAVA			8
#define	Q3C_SLIME			16
#define	Q3C_WATER			32
#define	Q3C_LADDER			0x20000000	// Quake II's: Quake III has none
#define	Q3SF_SLICK			2
#define	Q3SF_LADDER			0x40000000	// not id's: the surface is of one

#define	Q3_NOBODY			1023		// an entity's number for none
#define	Q3_WORLD			1022

// playerState_t, less what only a client or a team game has.  All of it lasts.
typedef struct
{
	int		time;						// how far it's got
	int		bobcycle, flags, flagtime;
	float	origin[3], velocity[3];
	int		weapontime, gravity, speed;
	int		ground;						// what's stood on
	int		legstimer, legsanim, torsotimer, torsoanim, movementdir;
	int		eflags;
	int		eventsequence, events[2], eventparms[2];
	int		weapon, weaponstate;
	float	viewangles[3];
	int		viewheight;
	int		health, holdable, weapons, armor, maxhealth;	// holdable is its place in the items
	int		powerups[16];				// when each runs out, 0 without it
	int		ammo[16];
	int		dead;
} q3pstate_t;

typedef struct
{
	int		allsolid, startsolid;
	float	fraction, endpos[3], normal[3];
	int		surfaceflags, contents, ent;
} q3ptrace_t;

typedef struct
{
	q3pstate_t	*state;
	int			time;						// to move until
	float		angles[3];
	int			forward, right, up;			// -127 to 127
	int			buttons, weapon;			// weapon: the one wanted
	int			gauntlethit;				// a blow would land
	void		*context;
	void		(*trace) (void *context, const float start[3], const float mins[3], const float maxs[3], const float end[3], q3ptrace_t *out);
	int			(*contents) (void *context, const float point[3]);
	// results
	float		mins[3], maxs[3];
	int			watertype, waterlevel;
	int			touched[32], numtouched;
} q3move_t;

// id's bg_itemlist, whose first is nothing
typedef struct
{
	const char		*classname, *sound, *models[4], *icon, *name;
	int				quantity, which;		// which: the weapon, powerup or holdable; armor and health have none
	q3itemkind_t	kind;
} q3pitem_t;

typedef struct
{
	int				version, size;
	int				numitems;
	const q3pitem_t	*items;
	void			(*Move) (q3move_t *move);
	int				(*CanTake) (const q3pstate_t *state, int item, int left);	// left: how many are in it, 0 for as many as id's has
	void			(*AddEvent) (q3pstate_t *state, int event, int parm);
} q3player_t;

// a thing on another game's map, and which of Quake III's it is to a player of that
typedef struct
{
	const char		*thing;			// Quake's classname, or Quake II's
	int				mask, flags;
	const char		*quake3;
	int				count;			// 0: as many as id's has
	struct {q3weapon_t weapon; int count;} also[2];	// and ammo for these
} q3pair_t;

typedef const q3player_t *(*q3popen_t) (void);

#endif
