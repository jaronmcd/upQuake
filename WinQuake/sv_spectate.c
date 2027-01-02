/*
Copyright (C) 1996-1997 Id Software, Inc.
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
sv_spectate.c -- watching a botmatch

A player who spectates is a ghost: no body, flying through walls, never
hurt, and left alone by the bots.  Fire puts them back in the match by
QuakeC's own PutClientInServer, as a respawn does.  The next weapon (and
the client's F7 and mouse wheel, spectate_next) watches the next player,
the previous weapon the one before; flying free, they fly the ghost to that
player's eyes, still free.  Flying free, the ghost flies where it looks.
Jump and F6 change camera, on the client. In armed free flight the local
spectator shoots instead, and the wheel selects from the shared arsenal.
Changing cameras suspends firing until the spectator returns to free flight.

Watching, the ghost travels with the player watched, so the server sends
what's around them, and the client is told whom by STAT_SPECTATE.  It
draws its camera behind them (cl_spectate.c), or sees through their eyes:
then the server sends the player's own view, status and hurts, as it would
send them to that player (SV_SpectateClientdata).  Whom to watch: whoever
is in the thick of a fight, but kept a good while, as a cut is the biggest
jump there is.
*/

#include "quakedef.h"
#include "sv_bots.h"
#include "gameplay.h"

// a shot lasts at least this, unless its player is gone, and at most this
// if there's anyone else to watch; between them, only a clearly better fight
// ends it
#define	SHORTEST_SHOT	10
#define	LONGEST_SHOT	25
#define	BETTER_FIGHT	2
#define	DEATH_LINGER	2		// how long the camera stays where its player died
#define	FREE_FASTEST	1000

/*
==================
SV_SpectateIntermission

The level's end: everyone stands where QuakeC put them, and fire and jump
are QuakeC's, to go on to the next level.
==================
*/
qboolean SV_SpectateIntermission (void)
{
	static ddef_t	*def;
	static int		progs = -1;

	if (progs != pr_crc)
	{
		def = ED_FindGlobal ("intermission_running");
		progs = pr_crc;
	}
	return def && ((float *)pr_globals)[def->ofs] != 0;
}

/*
==================
SV_Ghost

What a spectator is, kept up before QuakeC runs and after, as QuakeC gives
the player's model back each frame (CheckPowerups).
==================
*/
void SV_Ghost (edict_t *ent)
{
	ent->v.movetype = MOVETYPE_NOCLIP;
	ent->v.solid = SOLID_NOT;
	ent->v.takedamage = DAMAGE_NO;
	ent->v.flags = (int)ent->v.flags | FL_NOTARGET;
	ent->v.waterlevel = 0;
	ent->v.modelindex = 0;
	ent->v.weaponmodel = 0;		// the empty string
	ent->v.weaponframe = 0;
	ent->v.effects = 0;
}

// QuakeC's own function of that name, with self the client's edict
static qboolean SV_ClientFunction (edict_t *ent, char *name)
{
	dfunction_t	*f = ED_FindFunction (name);

	if (!f)
		return false;
	pr_global_struct->time = sv.time;
	pr_global_struct->self = EDICT_TO_PROG(ent);
	PR_ExecuteProgram (f - pr_functions);
	return true;
}

// Keep normal QuakeC attack animations and firing, including the pack's
// own weapon selection. Only the local free camera can opt into this.
static void SV_CameraAmmo (edict_t *ent)
{
	static char *extra[] = {"ammo_shells1", "ammo_nails1", "ammo_rockets1",
		"ammo_cells1", "ammo_lava_nails", "ammo_multi_rockets", "ammo_plasma"};
	int i;

	ent->v.ammo_shells = ent->v.ammo_rockets = 100;
	ent->v.ammo_nails = ent->v.ammo_cells = 200;
	if (rogue)
		for (i=0 ; i<(int)(sizeof(extra)/sizeof(extra[0])) ; i++)
		{
			eval_t *field = GetEdictFieldValue (ent, extra[i]);
			if (field)
				field->_float = 100;
		}
}

static void SV_CameraGhost (client_t *cl)
{
	edict_t *ent = cl->edict;
	int model = ent->v.weaponmodel;
	float frame = ent->v.weaponframe;

	SV_Ghost (ent);
	if (cl->specarmed)
	{
		ent->v.weaponmodel = model;
		ent->v.weaponframe = frame;
	}
}

static void SV_StopCameraWeapon (client_t *cl)
{
	edict_t *ent = cl->edict;

	ent->v.nextthink = 0;	// cancel any pending QuakeC attack animation
	ent->v.impulse = 0;
	if (cl->specweapon && cl->specweapon->game == GAMEPLAY_QUAKE2)
		SV_Q2ExtraWeapon (ent, 0, 0);
	if (cl->specweapon && cl->specweapon->game == GAMEPLAY_QUAKE3)
		SV_Q3ExtraWeapon (ent, 0, 0);
}

static void SV_EquipCamera (client_t *cl, const arsenal_t *gun)
{
	edict_t *ent = cl->edict;

	cl->specweapon = gun;
	cl->specswitch = realtime;
	ent->v.weaponframe = 0;
	ent->v.weaponmodel = 0;
	if (!gun || gun->game == GAMEPLAY_QUAKE)
	{
		ent->v.weapon = gun ? gun->weapon : IT_SHOTGUN;
		SV_CameraAmmo (ent);
		SV_ClientFunction (ent, "W_SetCurrentAmmo");
	}
}

static void SV_SelectCameraWeapon (client_t *cl, char *arg)
{
	const arsenal_t *gun = Arsenal_Select (cl->specweapon, arg);

	if (!gun)
	{
		Con_Printf ("Camera weapon unavailable. Use camweapon to list weapons.\n");
		return;
	}
	if (gun == cl->specweapon)
		cl->specswitch = realtime;
	else
	{
		SV_StopCameraWeapon (cl);
		SV_EquipCamera (cl, gun);
	}
}

static void SV_CamWeapon_f (void)
{
	if (cmd_source != src_command)
		return;
	if (!CL_ArmedSpectating () || !svs.clients[0].specweapon)
	{
		Con_Printf ("Use spectate armed in a local base-game botmatch first.\n");
		return;
	}
	if (Cmd_Argc () == 1)
	{
		Arsenal_List ();
		Con_Printf ("Equipped %s. Use camweapon <id|0-9|next|prev|variantnext|variantprev>\n", svs.clients[0].specweapon->id);
	}
	else
	{
		// Quake tokenizes an unquoted q2:rocket as three words.
		char *arg = Cmd_Argv (1);
		if (Cmd_Argc () == 4 && !strcmp (Cmd_Argv (2), ":"))
			arg = va ("%s:%s", arg, Cmd_Argv (3));
		SV_SelectCameraWeapon (svs.clients, arg);
	}
}

qboolean SV_SpectateWeaponPhysics (client_t *cl)
{
	edict_t *ent = cl->edict;
	const arsenal_t *gun = cl->specweapon;

	if (!cl->specarmed || !cl->spawned || !gun || gun->game == GAMEPLAY_QUAKE || SV_SpectateIntermission ())
		return false;
	VectorMA (ent->v.origin, host_frametime, ent->v.velocity, ent->v.origin);
	SV_LinkEdict (ent, false);
	if (gun->game == GAMEPLAY_QUAKE2)
		SV_Q2ExtraWeapon (ent, gun->weapon, -1);
	else
		SV_Q3ExtraWeapon (ent, gun->weapon, -1);
	return true;
}

static void SV_ArmCamera (client_t *cl)
{
	edict_t *ent = cl->edict;
	int weapons = IT_SHOTGUN | IT_SUPER_SHOTGUN | IT_NAILGUN | IT_SUPER_NAILGUN
		| IT_GRENADE_LAUNCHER | IT_ROCKET_LAUNCHER | IT_LIGHTNING;
	if (rogue)
		weapons |= RIT_AXE | RIT_LAVA_NAILGUN | RIT_LAVA_SUPER_NAILGUN
			| RIT_MULTI_GRENADE | RIT_MULTI_ROCKET | RIT_PLASMA_GUN;
	else
		weapons |= IT_AXE;
	if (hipnotic)
		weapons |= HIT_PROXIMITY_GUN | HIT_MJOLNIR | HIT_LASER_CANNON;
	ent->v.items = (int)ent->v.items | weapons;
	SV_EquipCamera (cl, standard_quake ? Arsenal_Select (cl->specweapon, NULL) : NULL);
	cl->specarmed = true;
	SV_ClientPrintf ("Armed camera: fire to shoot, wheel to switch, F8 to disarm. Spectate 0 to play.\n");
}

// changelevel keeps the client, but replaces its edict and all weapon state.
void SV_SpectateBegin (client_t *cl)
{
	if (cl->specarmed)
	{
		if (Bot_MatchActive () && !Bot_TrainingActive () && ED_FindFunction ("W_SetCurrentAmmo"))
			SV_ArmCamera (cl);
		else
			cl->specarmed = false;
	}
}

/*
==================
SV_StartSpectating

Dead, the body is left as a respawn leaves it, and the ghost starts where
it lay.  QuakeC's respawn also sets a telefrag where it puts the player,
which a ghost mustn't do: it goes before anything can touch it.
==================
*/
static void SV_StartSpectating (client_t *cl, int mode)
{
	edict_t		*ent = cl->edict, *e;
	vec3_t		spot;
	int			i;

	if (!cl->spectate && (ent->v.health <= 0 || ent->v.deadflag))
	{
		VectorCopy (ent->v.origin, spot);
		if (SV_ClientFunction (ent, "respawn"))
		{
			for (i=1 ; i<sv.num_edicts ; i++)
			{
				e = EDICT_NUM(i);
				if (!e->free && e->v.owner == EDICT_TO_PROG(ent) && !strcmp (PR_GetString (e->v.classname), "teledeath"))
					ED_Free (e);
			}
			VectorCopy (spot, ent->v.origin);
			ent->v.velocity[0] = ent->v.velocity[1] = ent->v.velocity[2] = 0;
			SV_LinkEdict (ent, false);
		}
	}
	if (!cl->spectate)
	{	// starting; another camera later keeps the player watched
		cl->specfirereleased = false;
		cl->spectarget = 0;
		cl->specheld = cl->speclost = 0;
		cl->specmanual = false;
		cl->specstep = 0;
	}
	if (cl->specarmed)
	{
		SV_StopCameraWeapon (cl);
		cl->specresume = mode != SPECTATE_FREE;
		ent->v.button0 = ent->v.impulse = 0;
		cl->specfirereleased = false;
	}
	cl->specarmed = cl->specrejoin = false;
	SV_LootReset (ent);
	cl->spectate = mode;
	SV_Ghost (ent);
}

/*
==================
SV_StopSpectating

Back in the match, as a respawn puts a player in but without a body left.
==================
*/
static void SV_StopSpectating (client_t *cl)
{
	edict_t	*ent = cl->edict;

	if (cl->specarmed)
	{
		SV_StopCameraWeapon (cl);
		ent->v.button0 = ent->v.impulse = 0;
	}
	cl->specarmed = cl->specresume = false;
	cl->spectate = SPECTATE_OFF;
	cl->specrejoin = false;
	pr_global_struct->time = sv.time;
	pr_global_struct->self = EDICT_TO_PROG(ent);
	PR_ExecuteProgram (pr_global_struct->SetNewParms);
	pr_global_struct->self = EDICT_TO_PROG(ent);
	PR_ExecuteProgram (pr_global_struct->PutClientInServer);
}

// the camera a word names, or otherwise
static int SV_SpectateCamera (char *word, int otherwise)
{
	if (!Q_strcasecmp (word, "follow") || !Q_strcasecmp (word, "cinematic"))
		return SPECTATE_FOLLOW;
	if (!Q_strcasecmp (word, "eyes"))
		return SPECTATE_EYES;
	if (!Q_strcasecmp (word, "free"))
		return SPECTATE_FREE;
	return otherwise;
}

/*
==================
SV_Spectate_f

spectate				flying free, or back in the match
spectate 0				back in the match
spectate 1				flying free
(typed, the client sends the camera wanted in place of those that start
spectating: CL_SpectateTyped)
spectate follow			following the players, from behind
spectate eyes			through their eyes
spectate free [x y z]	flying free, from there (the camera's eyes)
spectate armed			local free camera with weapons
spectate auto			following the players
spectate death [camera]	quietly, when dead (the client's kill cam hands over)
==================
*/
void SV_Spectate_f (void)
{
	char	*arg = Cmd_Argv (1);
	qboolean armed = !Q_strcasecmp (arg, "armed");
	int		mode, i;
	edict_t	*ent;

	if (cmd_source == src_command)
	{
		CL_SpectateTyped ();	// with the camera wanted
		return;
	}
	if (host_client->bot || !host_client->spawned)
		return;
	if (!Q_strcasecmp (arg, "death"))
	{	// quietly, as every death in deathmatch asks
		if (!Bot_MatchActive () || host_client->spectate || sv_player->v.health > 0 || SV_SpectateIntermission ())
			return;
		mode = SV_SpectateCamera (Cmd_Argv (2), SPECTATE_FOLLOW);
	}
	else if (!Bot_MatchActive ())
	{
		SV_ClientPrintf ("Spectating is only in a botmatch\n");
		return;
	}
	else if (SV_SpectateIntermission ())
		return;
	else if (armed)
	{
		if (host_client != svs.clients || !host_client->netconnection
			|| host_client->netconnection->driver != 0 || Bot_TrainingActive ()
			|| !ED_FindFunction ("W_SetCurrentAmmo"))
		{
			SV_ClientPrintf ("Armed camera requires a local bot match with standard weapons.\n");
			return;
		}
		mode = SPECTATE_FREE;
	}
	else if (!Q_strcasecmp (arg, "auto"))
		mode = SPECTATE_FOLLOW;
	else if (SV_SpectateCamera (arg, 0))
		mode = SV_SpectateCamera (arg, 0);
	else if (Cmd_Argc () > 1)
		mode = atoi (arg) ? SPECTATE_FREE : SPECTATE_OFF;
	else
		mode = host_client->spectate ? SPECTATE_OFF : SPECTATE_FREE;

	if (mode == SPECTATE_OFF)
	{
		if (host_client->spectate)
			SV_StopSpectating (host_client);
	}
	else
		SV_StartSpectating (host_client, mode);

	if (mode == SPECTATE_FREE)
	{
		if (armed || (host_client->specresume && !Bot_TrainingActive () && ED_FindFunction ("W_SetCurrentAmmo")))
			SV_ArmCamera (host_client);
		host_client->specresume = false;
	}
	if (mode == SPECTATE_FREE && Cmd_Argc () >= 5)
	{	// from where the camera was
		ent = host_client->edict;
		for (i=0 ; i<3 ; i++)
			ent->v.origin[i] = atof (Cmd_Argv (2 + i)) - ent->v.view_ofs[i];
		SV_LinkEdict (ent, false);
	}
}

typedef struct
{
	int		entity;
	vec3_t	origin;
	int		enemy;
	qboolean	firing;
} subject_t;

static subject_t	subjects[MAX_SCOREBOARD];

// who can be watched: the other players in the match, alive, in the
// roster's order
static int SV_SpectateSubjects (client_t *cl)
{
	client_t	*other;
	edict_t		*e;
	int			i, count = 0;

	for (i=0, other=svs.clients ; i<svs.maxclients ; i++, other++)
	{
		if (other == cl || !other->active || !other->spawned || other->spectate)
			continue;
		e = other->edict;
		if (e->free || e->v.health <= 0 || e->v.deadflag || !e->v.modelindex)
			continue;
		subjects[count].entity = NUM_FOR_EDICT(e);
		VectorCopy (e->v.origin, subjects[count].origin);
		subjects[count].enemy = e->v.enemy ? NUM_FOR_EDICT(PROG_TO_EDICT(e->v.enemy)) : 0;
		subjects[count].firing = e->v.weaponframe > 0;
		count++;
	}
	return count;
}

// "steps" on from "current" in the roster's order; from someone not in it,
// the first or the last
static int SV_SpectateStepFrom (int current, int steps, int count)
{
	int		i;

	for (i=0 ; i<count && subjects[i].entity != current ; i++)
		;
	if (i == count)
		i = steps > 0 ? count - 1 : 0;
	return subjects[(i + steps % count + count) % count].entity;
}

/*
==================
SV_SpectateStep

Another player watched.  Flying free, the ghost flies to their eyes,
looking where they look, and is still free.
==================
*/
static void SV_SpectateStep (client_t *cl, int steps)
{
	edict_t	*ent = cl->edict, *e;
	int		count, i;

	if (cl->spectate != SPECTATE_FREE)
	{
		cl->specstep += steps;
		return;
	}
	count = SV_SpectateSubjects (cl);
	if (!count || !steps)
		return;
	cl->spectarget = SV_SpectateStepFrom (cl->spectarget, steps, count);
	cl->specmanual = true;		// and watched from here, if a camera watches
	cl->specheld = 0;
	e = EDICT_NUM(cl->spectarget);
	VectorCopy (e->v.origin, ent->v.origin);
	VectorCopy (e->v.view_ofs, ent->v.view_ofs);
	for (i=0 ; i<3 ; i++)
	{
		ent->v.velocity[i] = 0;
		ent->v.angles[i] = i == ROLL ? 0 : e->v.v_angle[i];
	}
	ent->v.fixangle = true;
	SV_LinkEdict (ent, false);
	Con_DPrintf ("%s flies to %s\n", cl->name, svs.clients[cl->spectarget-1].name);
}

/*
==================
SV_SpectateNext_f

spectate_next [steps]: watch another player, as jump does
==================
*/
void SV_SpectateNext_f (void)
{
	if (cmd_source == src_command)
	{
		Cmd_ForwardToServer ();
		return;
	}
	if (!host_client->spectate || SV_SpectateIntermission ())
		return;
	SV_SpectateStep (host_client, Cmd_Argc () > 1 ? atoi (Cmd_Argv (1)) : 1);
}

/*
==================
SV_SpectateButtons

A spectator's fire, jump and weapon keys, as SV_ReadClientMove reads them:
they're the spectator's own, never QuakeC's.  Fire, held from before,
waits to be let go; jump is the client's, which changes camera with it
(cl_spectate.c).
==================
*/
void SV_SpectateButtons (client_t *cl, int bits)
{
	int		impulse = cl->edict->v.impulse;

	if (!cl->spectate || SV_SpectateIntermission ())
		return;
	if (cl->specarmed && !Bot_TrainingActive ())
	{
		cl->edict->v.button2 = 0;
		if (cl->specweapon && impulse)
		{
			cl->edict->v.impulse = 0;
			if (impulse == 10 || impulse == 12)
				SV_SelectCameraWeapon (cl, impulse == 10 ? "next" : "prev");
			else if ((impulse >= 1 && impulse <= 9) || impulse == 15)
				SV_SelectCameraWeapon (cl, va ("%d", impulse == 15 ? 0 : impulse));
		}
		else if (impulse && !(impulse >= 1 && impulse <= 8) && impulse != 10 && impulse != 12
			&& !(hipnotic && impulse >= 225 && impulse <= 226))
			cl->edict->v.impulse = 0;
		return;	// mission packs still handle their own impulses
	}
	if (!(bits & 1))
		cl->specfirereleased = true;
	else if (cl->specfirereleased && !Bot_TrainingActive ())
		cl->specrejoin = true;		// training's fire is the client's, for the camera
	if (impulse == 10 || impulse == 12)		// the next weapon, the previous
		SV_SpectateStep (cl, impulse == 10 ? 1 : -1);
	cl->edict->v.button0 = 0;
	cl->edict->v.button2 = 0;
	cl->edict->v.impulse = 0;
}

/*
==================
SV_SpectateFly

Flying free, the ghost goes where it looks, as fast as the keys say, not
held to a runner's speed or tilted by a third as a body is
(SV_ClientThink).
==================
*/
static void SV_SpectateFly (client_t *cl)
{
	edict_t	*ent = cl->edict;
	vec3_t	forward, right, up, velocity;
	float	speed;
	int		i;

	AngleVectors (ent->v.v_angle, forward, right, up);
	for (i=0 ; i<3 ; i++)
		velocity[i] = forward[i] * cl->cmd.forwardmove + right[i] * cl->cmd.sidemove;
	velocity[2] += cl->cmd.upmove;
	speed = Length (velocity);
	if (speed > FREE_FASTEST)
		VectorScale (velocity, FREE_FASTEST / speed, velocity);
	VectorCopy (velocity, ent->v.velocity);
}

/*
==================
SV_SpectateBeforePhysics

Spectators who fired go back in; the rest are ghosts as QuakeC thinks,
and those flying free move.
==================
*/
void SV_SpectateBeforePhysics (void)
{
	client_t	*cl;
	int			i;

	if (SV_SpectateIntermission ())
		return;
	for (i=0, cl=svs.clients ; i<svs.maxclients ; i++, cl++)
	{
		if (!cl->active || !cl->spawned || !cl->spectate)
			continue;
		if (cl->specrejoin)
			SV_StopSpectating (cl);
		else
		{
			if (cl->specarmed && Bot_TrainingActive ())
				SV_StartSpectating (cl, SPECTATE_FREE);
			SV_CameraGhost (cl);
			if (cl->specarmed && (!cl->specweapon || cl->specweapon->game == GAMEPLAY_QUAKE))
				SV_CameraAmmo (cl->edict);
			if (cl->spectate == SPECTATE_FREE)
				SV_SpectateFly (cl);
		}
	}
}

/*
==================
SV_SpectateChoose

Whom to watch: one firing, near others, and fighting one of them.
==================
*/
static int SV_SpectateChoose (subject_t *s, int count, int current, float held)
{
	int			i, j, chosen = 0;
	float		score, best = -1e9, holding = -1e9;
	vec3_t		d;
	qboolean	existing = false, leave;

	for (i=0 ; i<count ; i++)
		if (s[i].entity == current)
			existing = true;
	if (existing && held < SHORTEST_SHOT)
		return current;
	leave = existing && held >= LONGEST_SHOT && count > 1;
	for (i=0 ; i<count ; i++)
	{
		score = s[i].firing ? 3 : 0;
		for (j=0 ; j<count ; j++)
		{
			if (i == j)
				continue;
			VectorSubtract (s[i].origin, s[j].origin, d);
			score += fmax (0, 1 - Length (d) / 1200);
			if (s[i].enemy == s[j].entity)
				score += 2;
		}
		if (s[i].entity == current)
		{
			holding = score;
			if (leave)
				continue;
		}
		if (score > best)
		{
			best = score;
			chosen = s[i].entity;
		}
	}
	return existing && !leave && best < holding + BETTER_FIGHT ? current : chosen;
}

/*
==================
SV_SpectateFollow

Who's watched, and the ghost taken there.
==================
*/
static void SV_SpectateFollow (client_t *cl)
{
	subject_t	*s = subjects;
	edict_t		*ent = cl->edict, *e;
	int			i, count, next;
	qboolean	lost;

	count = SV_SpectateSubjects (cl);

	cl->specheld += host_frametime;
	lost = cl->spectarget != 0;
	for (i=0 ; i<count ; i++)
		if (s[i].entity == cl->spectarget)
			lost = false;
	cl->speclost = lost ? cl->speclost + host_frametime : 0;

	// with no one to watch, or just after losing them, the shot holds
	if (cl->spectarget && !cl->specstep && (!count || (lost && cl->speclost < DEATH_LINGER)))
		next = cl->spectarget;
	else if (cl->specstep && count)
	{	// spectate_next: the next in the roster's order, kept
		next = SV_SpectateStepFrom (cl->spectarget, cl->specstep, count);
		cl->specmanual = true;
	}
	else if (cl->specmanual && !lost && cl->spectarget)
		next = cl->spectarget;
	else
	{
		cl->specmanual = false;
		next = SV_SpectateChoose (s, count, cl->spectarget, cl->specheld);
	}
	cl->specstep = 0;
	if (next != cl->spectarget)
	{
		cl->spectarget = next;
		cl->specheld = 0;
		if (next)
			Con_DPrintf ("%s watches %s\n", cl->name, svs.clients[next-1].name);
	}
	if (!cl->spectarget)
		return;

	// where they are (a body, for a moment, after they die), so what's
	// around them is sent
	e = EDICT_NUM(cl->spectarget);
	if (e->free)
		return;
	VectorCopy (e->v.origin, ent->v.origin);
	VectorCopy (e->v.view_ofs, ent->v.view_ofs);
	if (ent->v.view_ofs[2] < 8)
		ent->v.view_ofs[2] = 22;	// a body's
	ent->v.velocity[0] = ent->v.velocity[1] = ent->v.velocity[2] = 0;
	SV_LinkEdict (ent, false);
}

/*
==================
SV_SpectateAfterPhysics

Ghosts again, taken to whom they watch, and the client told.
==================
*/
void SV_SpectateAfterPhysics (void)
{
	client_t	*cl;
	int			i, stat;

	for (i=0, cl=svs.clients ; i<svs.maxclients ; i++, cl++)
	{
		if (!cl->active || !cl->spawned)
			continue;
		if (cl->spectate && !SV_SpectateIntermission ())
		{
			SV_CameraGhost (cl);
			if (SPECTATE_WATCHING(cl))
				SV_SpectateFollow (cl);
		}
		if (cl->bot)
			continue;
		stat = cl->spectate == SPECTATE_OFF ? 0 : cl->spectate == SPECTATE_FREE || !cl->spectarget ? -1 : cl->spectarget;
		if (stat != cl->specsent)
		{
			MSG_WriteByte (&cl->message, svc_updatestat);
			MSG_WriteByte (&cl->message, STAT_SPECTATE);
			MSG_WriteLong (&cl->message, stat);
			cl->specsent = stat;
		}
		stat = cl->spectate == SPECTATE_EYES && cl->spectarget;
		if (stat != cl->specsenteyes)
		{
			MSG_WriteByte (&cl->message, svc_updatestat);
			MSG_WriteByte (&cl->message, STAT_SPECTATEEYES);
			MSG_WriteLong (&cl->message, stat);
			cl->specsenteyes = stat;
		}
	}
}

/*
==================
SV_SpectateClientdata

Through the eyes of the player watched: their view, status and hurts, as
they'd be sent to them, but taking nothing from them (the bots keep their
own count of what they've been hurt), and where they look, to the
hundredth of a degree for the client to ease between frames.  False when
the spectator's own goes instead.
==================
*/
qboolean SV_SpectateClientdata (client_t *cl, sizebuf_t *msg)
{
	edict_t	*e, *other;
	float	take, save;
	int		i;

	if (cl->spectate != SPECTATE_EYES || !cl->spectarget || SV_SpectateIntermission ())
	{
		cl->specdmgent = 0;
		return false;
	}
	e = EDICT_NUM(cl->spectarget);
	if (e->free)
		return false;

	// what's been taken since last time: the counts only grow, but for a
	// bot's or QuakeC's clearing them
	take = e->v.dmg_take >= cl->specdmgtake ? e->v.dmg_take - cl->specdmgtake : e->v.dmg_take;
	save = e->v.dmg_save >= cl->specdmgsave ? e->v.dmg_save - cl->specdmgsave : e->v.dmg_save;
	if (cl->specdmgent != cl->spectarget)
		take = save = 0;		// a new player: from now on
	cl->specdmgent = cl->spectarget;
	cl->specdmgtake = e->v.dmg_take;
	cl->specdmgsave = e->v.dmg_save;
	if (take >= 1 || save >= 1)
	{
		other = PROG_TO_EDICT(e->v.dmg_inflictor);
		MSG_WriteByte (msg, svc_damage);
		MSG_WriteByte (msg, fmin (save, 255));
		MSG_WriteByte (msg, fmin (take, 255));
		for (i=0 ; i<3 ; i++)
			MSG_WriteCoord (msg, other->v.origin[i] + 0.5*(other->v.mins[i] + other->v.maxs[i]), sv.protocolflags);
	}

	MSG_WriteByte (msg, svc_updatestat);
	MSG_WriteByte (msg, STAT_SPECTATEPITCH);
	MSG_WriteLong (msg, (int)floor (e->v.v_angle[PITCH] * 100 + 0.5));
	MSG_WriteByte (msg, svc_updatestat);
	MSG_WriteByte (msg, STAT_SPECTATEYAW);
	MSG_WriteLong (msg, (int)floor (anglemod (e->v.v_angle[YAW]) * 100 + 0.5));

	SV_WriteClientdataBody (e, msg);
	return true;
}

void SV_SpectateInit (void)
{
	Arsenal_Init ();
	SV_LootInit ();
	Cmd_AddCommand ("camweapon", SV_CamWeapon_f);
	Cmd_AddCommand ("spectate", SV_Spectate_f);
	Cmd_AddCommand ("spectate_next", SV_SpectateNext_f);
}
