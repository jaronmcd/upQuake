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
// q3player.c -- the way in and out of the library q3player: see q3player.h

#include "thirdparty/quake3/game/q_shared.h"
#include "thirdparty/quake3/game/bg_public.h"
#include "q3player.h"

#define	SAME(ours, ids)	_Static_assert ((int)(ours) == (int)(ids), #ours " isn't " #ids)
SAME (Q3W_BFG, WP_BFG);
SAME (Q3W_MACHINEGUN, WP_MACHINEGUN);
SAME (Q3P_FLIGHT, PW_FLIGHT);
SAME (Q3H_MEDKIT, HI_MEDKIT);
SAME (Q3I_HOLDABLE, IT_HOLDABLE);
SAME (Q3S_FIRING, WEAPON_FIRING);
SAME (Q3E_FALL_FAR, EV_FALL_FAR);
SAME (Q3E_USE_ITEM, EV_USE_ITEM0);
SAME (Q3A_LEGS_TURN, LEGS_TURN);
SAME (Q3A_FILE, MAX_ANIMATIONS);
SAME (Q3A_LEGS_BACKWALK, LEGS_BACKWALK);
SAME (Q3A_TOGGLE, ANIM_TOGGLEBIT);
SAME (Q3PMF_DUCKED, PMF_DUCKED);
SAME (Q3PMF_TIME_KNOCKBACK, PMF_TIME_KNOCKBACK);
SAME (Q3PMF_RESPAWNED, PMF_RESPAWNED);
SAME (Q3PMF_USE_ITEM_HELD, PMF_USE_ITEM_HELD);
SAME (Q3B_ATTACK, BUTTON_ATTACK);
SAME (Q3B_USE, BUTTON_USE_HOLDABLE);
SAME (Q3B_WALKING, BUTTON_WALKING);
SAME (Q3C_SOLID, CONTENTS_SOLID);
SAME (Q3C_LAVA, CONTENTS_LAVA);
SAME (Q3C_SLIME, CONTENTS_SLIME);
SAME (Q3C_WATER, CONTENTS_WATER);
SAME (Q3SF_SLICK, SURF_SLICK);
SAME (Q3_NOBODY, ENTITYNUM_NONE);
SAME (Q3_WORLD, ENTITYNUM_WORLD);
SAME (16, MAX_POWERUPS);
SAME (16, MAX_WEAPONS);
SAME (2, MAX_PS_EVENTS);
SAME (32, MAXTOUCH);

static q3move_t	*moving;

void trap_SnapVector (float *v)
{
	int		i;

	for (i=0 ; i<3 ; i++)
		v[i] = rintf (v[i]);
}

// id's code says these only of its own mistakes and in its debugging
void QDECL Com_Error (int level, const char *error, ...)
{
	(void)level;
	(void)error;
	abort ();
}

void QDECL Com_Printf (const char *text, ...)
{
	(void)text;
}

void trap_Cvar_VariableStringBuffer (const char *name, char *buffer, int size)
{
	(void)name;
	if (size > 0)
		buffer[0] = 0;
}

static void ToIds (const q3pstate_t *in, playerState_t *ps)
{
	int		i;

	memset (ps, 0, sizeof(*ps));
	ps->commandTime = in->time;
	ps->pm_type = in->dead ? PM_DEAD : PM_NORMAL;
	ps->bobCycle = in->bobcycle;
	ps->pm_flags = in->flags;
	ps->pm_time = in->flagtime;
	VectorCopy (in->origin, ps->origin);
	VectorCopy (in->velocity, ps->velocity);
	ps->weaponTime = in->weapontime;
	ps->gravity = in->gravity;
	ps->speed = in->speed;
	ps->groundEntityNum = in->ground;
	ps->legsTimer = in->legstimer;
	ps->legsAnim = in->legsanim;
	ps->torsoTimer = in->torsotimer;
	ps->torsoAnim = in->torsoanim;
	ps->movementDir = in->movementdir;
	ps->eFlags = in->eflags;
	ps->eventSequence = in->eventsequence;
	for (i=0 ; i<2 ; i++)
	{
		ps->events[i] = in->events[i];
		ps->eventParms[i] = in->eventparms[i];
	}
	ps->weapon = in->weapon;
	ps->weaponstate = in->weaponstate;
	VectorCopy (in->viewangles, ps->viewangles);
	ps->viewheight = in->viewheight;
	ps->stats[STAT_HEALTH] = in->health;
	ps->stats[STAT_HOLDABLE_ITEM] = in->holdable;
	ps->stats[STAT_WEAPONS] = in->weapons;
	ps->stats[STAT_ARMOR] = in->armor;
	ps->stats[STAT_MAX_HEALTH] = in->maxhealth;
	memcpy (ps->powerups, in->powerups, sizeof(ps->powerups));
	memcpy (ps->ammo, in->ammo, sizeof(ps->ammo));
}

static void FromIds (const playerState_t *ps, q3pstate_t *out)
{
	int		i;

	out->time = ps->commandTime;
	out->bobcycle = ps->bobCycle;
	out->flags = ps->pm_flags;
	out->flagtime = ps->pm_time;
	VectorCopy (ps->origin, out->origin);
	VectorCopy (ps->velocity, out->velocity);
	out->weapontime = ps->weaponTime;
	out->ground = ps->groundEntityNum;
	out->legstimer = ps->legsTimer;
	out->legsanim = ps->legsAnim;
	out->torsotimer = ps->torsoTimer;
	out->torsoanim = ps->torsoAnim;
	out->movementdir = ps->movementDir;
	out->eflags = ps->eFlags;
	out->eventsequence = ps->eventSequence;
	for (i=0 ; i<2 ; i++)
	{
		out->events[i] = ps->events[i];
		out->eventparms[i] = ps->eventParms[i];
	}
	out->weapon = ps->weapon;
	out->weaponstate = ps->weaponstate;
	VectorCopy (ps->viewangles, out->viewangles);
	out->viewheight = ps->viewheight;
	out->holdable = ps->stats[STAT_HOLDABLE_ITEM];
	memcpy (out->ammo, ps->ammo, sizeof(out->ammo));
}

static void Trace (trace_t *out, const vec3_t start, const vec3_t mins, const vec3_t maxs, const vec3_t end, int pass, int mask)
{
	q3ptrace_t	t;

	(void)pass;
	(void)mask;
	memset (&t, 0, sizeof(t));
	moving->trace (moving->context, start, mins, maxs, end, &t);
	memset (out, 0, sizeof(*out));
	out->allsolid = t.allsolid;
	out->startsolid = t.startsolid;
	out->fraction = t.fraction;
	VectorCopy (t.endpos, out->endpos);
	VectorCopy (t.normal, out->plane.normal);
	out->plane.dist = DotProduct (t.endpos, t.normal);
	out->surfaceFlags = t.surfaceflags & ~Q3SF_LADDER;
	out->contents = t.contents;
	out->entityNum = t.ent;
}

static int PointContents (const vec3_t point, int pass)
{
	(void)pass;
	return moving->contents (moving->context, point);
}

// Quake II's levels have ladders, which Quake III's never did: it's its flight up one
static int OnLadder (const q3move_t *move)
{
	static const vec3_t	mins = {-15, -15, -24}, maxs = {15, 15, 32};
	vec3_t		angles, forward, to;
	q3ptrace_t	t;

	VectorSet (angles, 0, move->angles[YAW], 0);
	AngleVectors (angles, forward, NULL, NULL);
	VectorMA (move->state->origin, 2, forward, to);
	memset (&t, 0, sizeof(t));
	move->trace (move->context, move->state->origin, mins, maxs, to, &t);
	return t.fraction < 1 && t.surfaceflags & Q3SF_LADDER;
}

static void Move (q3move_t *move)
{
	pmove_t			pm;
	playerState_t	ps;
	int				i, ladder;

	moving = move;
	ToIds (move->state, &ps);
	memset (&pm, 0, sizeof(pm));
	pm.ps = &ps;
	pm.cmd.serverTime = move->time;
	for (i=0 ; i<3 ; i++)
		pm.cmd.angles[i] = ANGLE2SHORT (move->angles[i]);
	pm.cmd.buttons = move->buttons;
	pm.cmd.weapon = move->weapon;
	pm.cmd.forwardmove = move->forward;
	pm.cmd.rightmove = move->right;
	pm.cmd.upmove = move->up;
	pm.gauntletHit = move->gauntlethit;
	pm.tracemask = move->state->dead ? MASK_PLAYERSOLID & ~CONTENTS_BODY : MASK_PLAYERSOLID;
	pm.trace = Trace;
	pm.pointcontents = PointContents;

	ladder = !move->state->dead && OnLadder (move);
	if (ladder)
	{
		if (!ps.powerups[PW_FLIGHT])
			ps.powerups[PW_FLIGHT] = move->time + 1000;
		if (pm.cmd.forwardmove > 0)
		{	// level, or up: up.  Pressed against it, they'd go nowhere otherwise.
			pm.cmd.upmove = move->angles[PITCH] > 15 ? -127 : 127;
			pm.cmd.forwardmove = 20;
		}
	}
	Pmove (&pm);
	FromIds (&ps, move->state);
	VectorCopy (pm.mins, move->mins);
	VectorCopy (pm.maxs, move->maxs);
	move->watertype = pm.watertype;
	move->waterlevel = pm.waterlevel;
	move->numtouched = pm.numtouch;
	memcpy (move->touched, pm.touchents, sizeof(move->touched));
	moving = NULL;
}

static q3pitem_t	items[64];

static int CanTake (const q3pstate_t *state, int item, int left)
{
	playerState_t	ps;
	entityState_t	ent;

	if (item < 1 || item >= bg_numItems)
		return 0;
	ToIds (state, &ps);
	memset (&ent, 0, sizeof(ent));
	ent.modelindex = item;
	(void)left;
	return BG_CanItemBeGrabbed (GT_FFA, &ent, &ps);
}

static void AddEvent (q3pstate_t *state, int event, int parm)
{
	state->events[state->eventsequence & 1] = event;
	state->eventparms[state->eventsequence & 1] = parm;
	state->eventsequence++;
}

static q3player_t	player = {Q3PLAYER_VERSION, sizeof(q3player_t), 0, items, Move, CanTake, AddEvent};

#ifdef _WIN32
__declspec(dllexport)
#else
__attribute__ ((visibility ("default")))
#endif
const q3player_t *Q3Player_Open (void)
{
	int		i, j;

	for (i=0 ; i<bg_numItems && i<(int)(sizeof(items)/sizeof(items[0])) ; i++)
	{
		const gitem_t	*in = &bg_itemlist[i];

		items[i].classname = in->classname;
		items[i].sound = in->pickup_sound;
		for (j=0 ; j<4 ; j++)
			items[i].models[j] = in->world_model[j];
		items[i].icon = in->icon;
		items[i].name = in->pickup_name;
		items[i].quantity = in->quantity;
		items[i].kind = in->giType > IT_HOLDABLE ? Q3I_OTHER : (q3itemkind_t)in->giType;
		items[i].which = in->giTag;
	}
	player.numitems = i;
	return &player;
}
