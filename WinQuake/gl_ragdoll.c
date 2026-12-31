/*
Copyright (C) 1996-1997 Id Software, Inc.
Copyright (C) 2026 the upQuake developers
Modified by the upQuake developers on 2026-12-29 and 2026-12-30.
Modified 2026-12-20 for wave buoyancy, underwater gibbing, contact friction and directional drag.
Modified 2026-12-17 and 2026-12-18 for water on animated models.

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
// gl_ragdoll.c -- ragdolls on rigs fitted to each model
//
// When a monster or player dies, the pose it was last shown in is captured
// and becomes a set of rigid boxes, one per part of the rig worked out from
// its model's own frames (gl_autorig.c), joined by limited joints and
// simulated in the physics world (gl_physics.cpp).  The model's own mesh is drawn deformed
// by the parts, so its skin, colours and lighting carry over.  QuakeC's
// corpse stays as it is, hidden while the ragdoll stands in for it.
//
// A living monster that's hit gets a rig too, driven toward its animation
// and knocked off it by the hit (HIT REACTIONS below).
//
// Deaths and hits come from QuakeC itself (pr_functionhook), so this works
// for local games; a client of a remote server sees Quake's death frames.
// Quake II's own game tells of its player's and monsters' (Rag_Q2Death,
// Rag_Q2Hit), and of who lives (Q2N_Lives).  So does Quake III's by itself
// (Rag_Q3Event), which has none of Quake running round it: its map's read, its
// players are posed and its bodies drawn by others (gl_q3bodies.c), and what
// a body leaves on the map or in the air is only told of (Q3N_Sign).

#include <stddef.h>
#include "quakedef.h"
#include "gameplay.h"
#include "q2native.h"
#include "q3bodies.h"
#include "gl_q3model.h"
#include "gl_ragdoll.h"
#include "gl_physics.h"

extern cvar_t	sv_gravity;

cvar_t	cl_ragdolls = {"cl_ragdolls", "1", true};
cvar_t	cl_corpsedamage = {"cl_corpsedamage", "1", true};		// shots shove bodies, blasts burst them
cvar_t	cl_corpseblastpush = {"cl_corpseblastpush", "0.8", true};	// how far blasts push intact bodies
cvar_t	cl_corpsetime = {"cl_corpsetime", "0", true};			// seconds a body outlives its corpse
cvar_t	cl_killcam = {"cl_killcam", "0", true};					// follow your own body when you die
cvar_t	cl_hitreactions = {"cl_hitreactions", "1", true};		// living monsters react to hits
cvar_t	cl_liverigs = {"cl_liverigs", "8", true};		// the living kept on their rigs, nearest first; 0 only while hit
cvar_t	cl_monstermotion = {"cl_monstermotion", "1", true};	// local monster locomotion
cvar_t	cl_playerfeet = {"cl_playerfeet", "1", true};	// adapt walking feet to terrain
cvar_t	cl_playeraim = {"cl_playeraim", "1", true};		// third-person aim and weapon recoil
cvar_t	cl_playeridle = {"cl_playeridle", "1", true};	// breathing and shifting at rest
cvar_t	cl_playerlean = {"cl_playerlean", "1", true};	// movement of the live player's upper body
cvar_t	cl_playerinertia = {"cl_playerinertia", "1", true};	// carry motion across changes of action
cvar_t	cl_playerjoints = {"cl_playerjoints", "1", true};	// knees and elbows on the live player
cvar_t	cl_playerland = {"cl_playerland", "1", true};		// absorb a landing at the knees
cvar_t	cl_playerswim = {"cl_playerswim", "1", true};		// player strokes in deep water
cvar_t	cl_painturn = {"cl_painturn", "1", true};				// and their pain frames turn toward the hit
cvar_t	cl_physthreads = {"cl_physthreads", "-1", true};		// Jolt's workers: below 0, one fewer than the CPUs, 8 at most

static qboolean	killcam_on;

#define	MAX_BODIES		20			// the dead
#define	MAX_LIVERIGS	24			// the living: cl_liverigs kept, the rest while hit
#define	MAX_RAGDOLLS	(MAX_BODIES + MAX_LIVERIGS)
#define	MAX_RAGVERTS	1280		// Quake II's bodies: gl_autorig.c takes fewer of others
#define	PAIN_SEAMVERTS	48
#define	MAX_RAGTRIS		1024
#define	MAX_RAGEDGES	(MAX_RAGTRIS * 3)

#define	PART_MASS		4.0f		// every part of every model
#define	PART_DAMPING	0.4f
#define	REST_TIME		0.75f		// seconds of every part asleep before the mesh freezes
#define	FALLEN_OUT		2048		// units below the map a body goes on falling

#define	DEG2RAD(a)		((a) * (M_PI / 180.0))
#define	RAD2DEG(a)		((a) * (180.0 / M_PI))

// expression forms, safe in an unbraced if/else (mathlib's are blocks)
#undef	min
#undef	max
#define	min(a,b)			((a) < (b) ? (a) : (b))
#define	max(a,b)			((a) > (b) ? (a) : (b))
#define	VectorClear(v)		((v)[0]=(v)[1]=(v)[2]=0)
#define	VectorSet(v,x,y,z)	((v)[0]=(x),(v)[1]=(y),(v)[2]=(z))
#undef	VectorCopy
#undef	VectorAdd
#undef	VectorSubtract
#define	VectorCopy(a,b)		((b)[0]=(a)[0],(b)[1]=(a)[1],(b)[2]=(a)[2])
#define	VectorAdd(a,b,c)	((c)[0]=(a)[0]+(b)[0],(c)[1]=(a)[1]+(b)[1],(c)[2]=(a)[2]+(b)[2])
#define	VectorSubtract(a,b,c)	((c)[0]=(a)[0]-(b)[0],(c)[1]=(a)[1]-(b)[1],(c)[2]=(a)[2]-(b)[2])

typedef struct
{
	int		count;
	int		part[4];
	float	weight[4];
} influence_t;

typedef struct
{
	unsigned	arm;
	int			shoulder;
	float		yaw, trail;
	float		weight, phase, effort, pitch, roll, upper;
	float		bob, entry;
} swim_t;

typedef struct
{
	vec3_t		anchor, correction;
	float		time;
	qboolean	released;
} contact_t;

typedef enum
{
	MM_NONE, MM_WALK, MM_OGRE, MM_DOG, MM_FIEND, MM_VORE, MM_SPAWN, MM_SCRAG, MM_FISH
} monsterkind_t;

typedef struct
{
	monsterkind_t kind;
	int			feet;
	byte		foot[MAX_RAGVERTS], weight[MAX_RAGVERTS];
	contact_t	contact[4];
	float		floor[4], yaw, turn, rise, speed, cruise, fall, land, age;
	qboolean	active, grounded;
} monsterpose_t;

typedef enum { Q2M_NONE, Q2M_WALKS, Q2M_FLIES, Q2M_SWIMS } q2kind_t;

// QUAKE II'S BODIES IN MOTION
typedef struct
{
	q2kind_t	kind;
	int			feet;						// 0 where none are known
	float		sole, hips, tall;			// from its origin, as it stands; and its height
	float		stance[4];					// how far out each foot is
	float		most[4];					// and how far round it may be left by a turn
	byte		leg[MAX_RAGVERTS];			// whose leg each vertex is of, from 1
	byte		low[MAX_RAGVERTS];			// 0 where that leaves the hips, 255 at the foot
	byte		tread[MAX_RAGVERTS];		// of the sole
	unsigned	pelvis;						// the parts more than one leg hangs from
	byte		upper[MAX_RAGVERTS];		// 255 of the body over its hips, or the end of a tail

	qboolean	began, fresh, grounded;
	float		weight, ground;				// of all of it, and of what's done with the ground
	vec3_t		put[4], held[4];			// where each foot was put down, and what holds it there now
	qboolean	planted[4];
	float		floor[4], twist[4], step, drop, still;
	int			swing;
	float		yaw, turn, fall;
	vec3_t		fast, slow;					// how it travels
	vec3_t		lean, leanspeed;
	float		trail, trailspeed, land, landspeed, bank, bankspeed;
	vec3_t		flinch, flinchspeed;		// Quake III's, which has no frames of pain
} q2pose_t;

#define	Q2_STEP		0.15f		// seconds each foot takes to come round after a turn

// Two knees followed by two elbows. Each chain is sampled from three
// rings of the stock mesh, with no dependency on vertex numbering.
typedef struct
{
	byte		node[MAX_RAGVERTS];	// 1 + 3 * limb + root, hinge or end
	byte		bend[MAX_RAGVERTS];	// influence taper toward each endpoint
	vec3_t		offset[4];
	float		upper[4], lower[4], load;
} flex_t;

typedef struct
{
	int			pose, run[6], weapon;
	float		phase, stride, weight, age, bias, variation, yawbias;
	float		impact;
	qboolean	flash, showflash;
} fire_t;

typedef struct
{
	unsigned	legs, firstleg;
	int			foot[2], hips;
	int			stand[2];		// gun and axe reference poses
	qboolean	tracking;
	vec3_t		velocity, lean, lag, shift;
	float		descent, landing, landtime, takeoff, preload, groundz;
	float		gripyaw, trail, load, exchange, cadence;
	float		gaze, shoulders, strideyaw, exertion;
	int			carried;
	qboolean	reversing;
	contact_t	contact[2];
	qboolean	grounded, turning;
	float		yaw, twist[2], step;
	int			swing;
	float		brace, bracetime;
	float		floor[2], lateral, shorten, idle, airtime, settle, stance;
	vec3_t		drift;
	byte		legheight[MAX_RAGVERTS];	// ankle to hip in the standing pose
	swim_t		swim;
	fire_t		fire;
	flex_t		flex;
} balance_t;

#define	MAX_RAGWEAPONS	4
#define	MAX_GRIP		64
#define	MAX_CAPTRIS		384
#define	WEAPON_MASS		2.0f

typedef struct
{
	int			body;			// -1 while still in the hand
	int			hand;			// part it follows until then
	double		release, expire;
	vec3_t		startpos;		// its box in the captured pose
	float		startrot[3][3];
	vec3_t		half;
	qboolean	gone, wet;
} ragweapon_t;

typedef struct
{
	vec3_t		pos[3];			// captured space
	int			part[3];
	float		st[3][2];
	int			frag;
} ragcap_t;

typedef struct
{
	qboolean	active;
	int			entnum;			// entity it stands in for; -1 once ownerless
	double		ownerless;		// when an ownerless body goes, 0 never
	char		ownermodel[MAX_QPATH];	// the game's name for what that entity shows while this lives
	model_t		*model;
	const rprofile_t	*profile;

	int			numtris;
	byte		triweapon[MAX_RAGTRIS];	// 0 the body, else weapon number + 1
	byte		triflash[MAX_RAGTRIS];	// the muzzle flash, which only the living show
	byte		trifrag[MAX_RAGTRIS];	// fragment, once gibbed
	byte		tripart[MAX_RAGTRIS];	// part its borrowed corners follow, once gibbed

	int			numweapons;
	ragweapon_t	weapons[MAX_RAGWEAPONS];

	// a player's weapon (gl_held.c), drawn in place of the model's own gun
	int			held;			// its bit, 0 none
	int			heldweapon;		// which of weapons carries it, -1 none
	float		heldplace[3][4];	// from its pickup model to the captured pose
	int			q3gun;			// Quake III's instead, 0 none: no model of its bodies has a gun
	qboolean	q3holds, q3shoots;	// the living one: whether it can be told what's in its hand
	q3place_t	q3hand;			// and where, in its animation
	float		q3yaw[2];		// which way its legs and torso face
	int			numgrip;		// the vertices of the hand, and where its animation has them
	int			grip[MAX_GRIP];
	vec3_t		gripfrom[MAX_GRIP];
	vec3_t		animnormals[MAX_RAGVERTS];	// that animation's own

	// liquids
	float		waterdamage;	// cumulative submerged blast damage
	double		gibtime;
	double		waterentry;		// when it first touched water, 0 if not yet
	float		burn;			// how much slime or lava has eaten, 0 to 1
	float		burnline;		// the height of the liquid eating it
	int			burnin;			// which liquid, by its contents; 0 none yet
	float		looseat[RAG_MAXPARTS];	// burn when each part came away, 0 if attached
	float		lastgravity[RAG_MAXPARTS];
	byte		wetslide[RAG_MAXPARTS];
	signed char	partin[RAG_MAXPARTS];	// the liquid each part was in last frame, 0 none
	float		partwet[RAG_MAXPARTS];	// time each part has been seeping into water
	float		pushed[RAG_MAXPARTS];	// how much of the liquid it keeps out has flowed aside
	double		lastsplash;		// when a part last went into one
	double		lastcrash;		// and when the whole body was last heard to
	qboolean	consumed;		// eaten entirely; still hides the corpse
	qboolean	swims;			// a swimmer: no air caught in it, and it rolls onto a flank
	vec3_t		sidenormal;		// a swimmer's flank, in the trunk box's frame

	qboolean	gibbed;
	qboolean	headapart;		// its head had no part of its own: QuakeC's thrown head shows as itself
	int			numfrags;
	byte		partfrag[RAG_MAXPARTS];
	double		fragexpire[RAG_MAXPARTS];	// 0: lasts as long as the body
	vec3_t		fragvel[RAG_MAXPARTS];		// how each fragment moved last frame, for its knocks
	double		fragstill[RAG_MAXPARTS];	// since when it has lain still, 0 moving
	qboolean	fragpooled[RAG_MAXPARTS];	// has bled where it lies
	vec3_t		partvel[RAG_MAXPARTS];		// a whole body: how each part moved last frame
	double		partknock[RAG_MAXPARTS];	// when each last struck something hard
	double		lastknock;					// and when any did
	int			numcaps;
	ragcap_t	caps[MAX_CAPTRIS];

	int			numparts;
	int			body[RAG_MAXPARTS];
	vec3_t		half[RAG_MAXPARTS];		// box half extents
	vec3_t		startpos[RAG_MAXPARTS];
	float		startrot[RAG_MAXPARTS][3][3];	// columns are the box axes
	int			numjoints;
	int			joint[RAG_MAXJOINTS];

	int			numverts;
	vec3_t		verts[MAX_RAGVERTS];			// the captured pose, in the world
	influence_t	influence[MAX_RAGVERTS];
	vec3_t		drawverts[MAX_RAGVERTS];

	int			skinnum;
	int			playerslot;		// translated player skin, or -1
	int			wounds;			// its skin's wounds (gl_wounds.c), 0 none
	double		starttime;
	unsigned	litterfeet;
	float		litterfall;
	double		nextlitter;
	double		quiettime;		// when every part was last seen asleep, or 0
	double		wettime;		// when a part of it was last in water or slime
	double		bleedtime;		// when it began to bleed there: going in, or shot there (gl_waterblood.c)
	qboolean	resting;
	qboolean	gentle;			// landed without bounce until disturbed

	// a living monster's hit reaction (HIT REACTIONS)
	qboolean	live;
	qboolean	kept;						// one of the nearest, on its rig the whole time
	float		tone[RAG_MAXPARTS];			// 1 holds the animation, 0 limp
	double		hold[RAG_MAXPARTS];			// tone stays down until then
	float		recover;					// seconds from no tone to full
	double		lasthittime;
	float		fade;						// 0 drawn from the parts, 1 the animation
	int			pose0, pose1;				// the animation shown
	float		blend;
	vec3_t		animverts[MAX_RAGVERTS];	// that animation, in the world
	vec3_t		targetpos[RAG_MAXPARTS];	// each part's box where the animation has it
	float		targetrot[RAG_MAXPARTS][3][3];	// and its rotation since the captured pose
	vec3_t		lasttargetpos[RAG_MAXPARTS];	// the frame before, for the speed it moves at
	float		lasttargetrot[RAG_MAXPARTS][3][3];
	float		targetq[RAG_MAXPARTS][4];	// the same, where the next fit starts
	qboolean	driven;						// the targets have been fitted once
	vec3_t		lastorigin;					// travel between poses, separate from the action
	vec3_t		animlin[RAG_MAXPARTS], animang[RAG_MAXPARTS];	// how fast the animation moves each
	vec3_t		anchor[RAG_MAXPARTS];		// where each part is jointed to the one it hangs from, at the start

	// Sole contacts at the hit, in world space.
	vec3_t		plantpose[MAX_RAGVERTS];
	int			sole[RAG_MAXPARTS];
	float		plant[RAG_MAXPARTS];
	balance_t	balance;
	monsterpose_t monster;
	q2pose_t	q2;

	// pain frames turned toward the hit (PAIN BY DIRECTION)
	vec3_t		steerpos[RAG_MAXPARTS];		// where each part is steered: its fit, turned
	float		steerrot[RAG_MAXPARTS][3][3];
	vec3_t		laststeerpos[RAG_MAXPARTS];
	float		laststeerrot[RAG_MAXPARTS][3][3];
	vec3_t		hitdir;						// the last hit's way, level
	float		hitseverity;
	qboolean	painwaiting;				// a hit whose pain frames haven't begun
	int			painfirst, paincount;		// the frames being turned, -1 none
	int			painlast;					// the last of them shown
	double		painstart;
	float		painway;					// the frames' way, from the way it faces (radians)
	float		painturn;					// radians about the vertical, from there to the hit's
	float		painscale;					// the spine's bends, by how hard the hit was
	qboolean	painfall;					// the frames tip the whole body over
	float		painweight;					// how much of the turn shows now
	int			standpose;
	int			chainlen;					// root to head; 0 not worked out yet
	int			chain[RAG_MAXPARTS];
	int			chainjoint[RAG_MAXPARTS];	// chain[k] on chain[k-1], -1 none
	int			chainof[RAG_MAXPARTS];		// each part's nearest chain place toward the root
	short		seam[RAG_MAXPARTS][PAIN_SEAMVERTS];	// where chain[k] meets chain[k-1]
	int			numseam[RAG_MAXPARTS];
} ragdoll_t;

static ragdoll_t	ragdolls[MAX_RAGDOLLS];

static void Rag_UpdateBrushes (float dt);
static void Rag_Shot (vec3_t start, vec3_t end, float damage, woundkind_t kind, qboolean rocket);
static void Rag_Blast (vec3_t origin, float damage);
static void WoundBody (ragdoll_t *r, vec3_t start, vec3_t end, vec3_t hint, woundkind_t kind, float damage);
static ragdoll_t *Rag_StartLive (int entnum);

/*
=============================================================================

WHAT QUAKEC SAYS

QuakeC's own functions report deaths and hits as they happen, in the server
frame; the events are applied before the client takes the frame's update,
so the pose captured is the last one shown alive.

=============================================================================
*/

typedef struct
{
	double		time;
	float		damage;
	vec3_t		dir;
	vec3_t		point;
	qboolean	known;
	qboolean	located;		// a direct hit with a measured line of impact
} raghit_t;

typedef enum {REV_DEATH, REV_GIB, REV_BODYQUE, REV_RESPAWN, REV_BLAST, REV_SHOT, REV_HIT} ragevtype_t;

typedef struct
{
	ragevtype_t	type;
	int			ent, ent2;
	vec3_t		velocity;
	raghit_t	hit;
	// the pose it was last given, from the server: QuakeC's death
	// function hasn't changed the frame yet when Killed is called
	model_t		*model;
	char		ownermodel[MAX_QPATH];	// what the game calls it, which may not be what's shown
	int			frame, skinnum;
	vec3_t		origin, angles;
	qboolean	colormapped;
	qboolean	swims;					// a swimmer (FL_SWIM): no air in it, and it rolls onto a flank
	char		headmodel[MAX_QPATH];	// REV_GIB: what ThrowHead turns it into
	vec3_t		start, end;				// REV_BLAST: start; REV_SHOT: start to end
	float		damage;
	woundkind_t	wound;					// REV_SHOT: the mark it leaves (gl_wounds.c)
} ragevent_t;

static void LiveHit (ragdoll_t *r, raghit_t *hit, float damage);

#define	MAX_RAGEVENTS	64
static ragevent_t	events[MAX_RAGEVENTS];
static int			numevents;
static raghit_t		lasthit[MAX_EDICTS];
static float		vitality[MAX_EDICTS];		// most health seen: how hard a hit is

// FireBullets reports one damage total after several traces. Its last
// trace may even have missed. Keep the center of the hits on each player.
typedef struct
{
	double	time;
	int		attacker, count;
	vec3_t	start, sum;
} pelletgroup_t;

static pelletgroup_t	pellets[MAX_SCOREBOARD];

// Keep QuakeC's chosen direction for this shot, including auto-aim.
// The renderer never writes back to the player or to the trace.
static struct
{
	double time;
	vec3_t dir;
	int weapon;
} playeraim[MAX_SCOREBOARD];

void Rag_PlayerAim (int entnum, const vec3_t dir)
{
	if (entnum < 1 || entnum > svs.maxclients || entnum > MAX_SCOREBOARD)
		return;
	playeraim[entnum-1].time = sv.time;
	playeraim[entnum-1].weapon = EDICT_NUM (entnum)->v.weapon;
	VectorCopy (dir, playeraim[entnum-1].dir);
}

static void PlayerImpact (raghit_t *hit, int n, edict_t *inflictor, edict_t *attacker)
{
	pelletgroup_t	*g = &pellets[n-1];
	char	*caller = pr_xfunction ? PR_GetString (pr_xfunction->s_name) : "";
	vec3_t	dir;

	if (!strcmp (caller, "ApplyMultiDamage") && g->count && g->time == sv.time
		&& g->attacker == NUM_FOR_EDICT (attacker))
	{
		VectorScale (g->sum, 1.0f / g->count, hit->point);
		VectorSubtract (hit->point, g->start, dir);
		g->count = 0;
	}
	else if (inflictor != attacker && inflictor->v.movetype == MOVETYPE_FLYMISSILE
		&& strcmp (caller, "T_RadiusDamage"))
	{
		VectorCopy (inflictor->v.velocity, dir);
		if (DotProduct (dir, dir) == 0)
			return;
		VectorCopy (inflictor->v.origin, hit->point);
	}
	else
	{
		hit->located = inflictor == attacker && inflictor != sv.edicts
			&& PROG_TO_EDICT (pr_global_struct->trace_ent) == EDICT_NUM (n);
		return;
	}
	if (VectorNormalize (dir) > 0)
	{
		VectorCopy (dir, hit->dir);
		hit->located = true;
	}
}

static void EdictCenter (edict_t *e, vec3_t out)
{
	out[0] = 0.5f * (e->v.absmin[0] + e->v.absmax[0]);
	out[1] = 0.5f * (e->v.absmin[1] + e->v.absmax[1]);
	out[2] = 0.5f * (e->v.absmin[2] + e->v.absmax[2]);
}

static ragevent_t *NewEvent (ragevtype_t type, int ent)
{
	ragevent_t	*ev;

	if (numevents == MAX_RAGEVENTS)
		return NULL;
	ev = &events[numevents++];
	memset (ev, 0, sizeof(*ev));
	ev->type = type;
	ev->ent = ent;
	return ev;
}

/*
================
Rag_RecordHit

T_Damage (targ, inflictor, attacker, damage): where the hit came from.
Hitscan and melee (inflictor == attacker) use the shot's trace when it
ended on the target; projectiles and blasts push away from where they are.
================
*/
static void Rag_RecordHit (edict_t *targ, edict_t *inflictor, edict_t *attacker, float damage)
{
	raghit_t	*h = &lasthit[NUM_FOR_EDICT (targ)];
	vec3_t		center, from;

	EdictCenter (targ, center);
	VectorCopy (inflictor->v.origin, from);
	if (inflictor == attacker)
		VectorAdd (from, inflictor->v.view_ofs, from);

	if (inflictor == attacker && PROG_TO_EDICT (pr_global_struct->trace_ent) == targ)
		VectorCopy (pr_global_struct->trace_endpos, h->point);
	else
		VectorCopy (center, h->point);
	VectorSubtract (h->point, from, h->dir);
	if (VectorNormalize (h->dir) == 0)
		VectorSet (h->dir, 0, 0, 1);

	h->damage = damage < 1000 ? damage : 1000;
	h->time = sv.time;
	h->known = true;
	h->located = false;

	// Quake III's weapons say where they hit and which way, and its falls and
	// pools that it was no way
	if (SV_Q3HurtAt (targ, h->point, from))
	{
		h->known = DotProduct (from, from) > 0;
		h->located = h->known && inflictor == attacker;
		if (h->known)
			VectorCopy (from, h->dir);
		return;
	}

	// Quake II's weapons say where they hit.  A fall or a pool, which are the
	// world's, come from nowhere
	if (SV_Q2HurtAt (from))
	{
		if (inflictor == sv.edicts)
			h->known = false;
		else if (inflictor == attacker)
		{
			VectorCopy (from, h->point);
			VectorSubtract (h->point, inflictor->v.origin, h->dir);
			VectorSubtract (h->dir, inflictor->v.view_ofs, h->dir);
			if (VectorNormalize (h->dir) == 0)
				VectorSet (h->dir, 0, 0, 1);
			h->located = true;
		}
	}
}

/*
================
AddHit

Quake II and Quake III hurt by the pellet: those of one frame land on a body as one blow,
where most of the harm was
================
*/
static void AddHit (int n, const raghit_t *hit, float damage)
{
	ragevent_t	*ev = NULL;
	float		all;
	int			i;

	for (i=numevents-1 ; i>=0 ; i--)
		if (events[i].ent == n && events[i].type != REV_BLAST && events[i].type != REV_SHOT)
		{
			ev = events[i].type == REV_HIT ? &events[i] : NULL;
			break;
		}
	if (!ev)
	{
		ev = NewEvent (REV_HIT, n);
		if (!ev)
			return;
		ev->hit = *hit;
		ev->damage = damage;
		return;
	}
	all = ev->damage + damage;
	if (!ev->hit.known)
		ev->hit = *hit;
	else if (hit->known && all > 0)
	{
		for (i=0 ; i<3 ; i++)
		{
			ev->hit.point[i] += (hit->point[i] - ev->hit.point[i]) * damage / all;
			ev->hit.dir[i] += (hit->dir[i] - ev->hit.dir[i]) * damage / all;
		}
		if (VectorNormalize (ev->hit.dir) == 0)
			VectorCopy (hit->dir, ev->hit.dir);
		ev->hit.located = ev->hit.located && hit->located;
	}
	ev->damage = all;
}

static void Rag_FunctionHook (prhook_t hook)
{
	edict_t		*e;
	ragevent_t	*ev;
	int			n;
	ddef_t		*def;
	vec3_t		at, dir;

	R_WoundsHook (hook);
	R_PowerupHook (hook);
	R_BloodHook (hook);
	if (!ENHANCED (cl_ragdolls) || !sv.active)
		return;

	switch (hook)
	{
	case PRHOOK_T_DAMAGE:
		e = G_EDICT (OFS_PARM0);
		n = NUM_FOR_EDICT (e);
		Rag_RecordHit (e, G_EDICT (OFS_PARM1), G_EDICT (OFS_PARM2), G_FLOAT (OFS_PARM3));
		// a living thing hit; if it dies of it, the death follows
		if (e->v.health > 0 && e->v.takedamage && ((int)e->v.flags & (FL_MONSTER | FL_CLIENT))
			&& !((int)e->v.flags & FL_GODMODE))
		{
			if (e->v.health > vitality[n])
				vitality[n] = e->v.health;
			if (SV_Q2HurtAt (at) || SV_Q3HurtAt (e, at, dir))
			{
				AddHit (n, &lasthit[n], G_FLOAT (OFS_PARM3));
				break;
			}
			ev = NewEvent (REV_HIT, n);
			if (ev)
			{
				ev->hit = lasthit[n];
				if (n >= 1 && n <= svs.maxclients && n <= MAX_SCOREBOARD)
					PlayerImpact (&ev->hit, n, G_EDICT (OFS_PARM1), G_EDICT (OFS_PARM2));
				ev->damage = G_FLOAT (OFS_PARM3);
			}
		}
		break;

	case PRHOOK_KILLED:
		e = G_EDICT (OFS_PARM0);
		n = NUM_FOR_EDICT (e);
		if (e->v.modelindex <= 0 || e->v.modelindex >= MAX_MODELS || !sv.models[(int)e->v.modelindex])
			break;
		ev = NewEvent (REV_DEATH, n);
		if (ev)
		{
			VectorCopy (e->v.velocity, ev->velocity);
			if (lasthit[n].known && sv.time - lasthit[n].time < 0.5)
				ev->hit = lasthit[n];
			ev->model = sv.models[(int)e->v.modelindex];
			Q_strncpy (ev->ownermodel, PR_GetString (e->v.model), MAX_QPATH - 1);
			ev->frame = e->v.frame;
			ev->skinnum = e->v.skin;
			{
				int		model = 0, frame = 0;

				if ((SV_Q2Shown (e, &model, &frame) || SV_Q3Shown (e, &model, &frame)) && sv.models[model])
				{
					ev->model = sv.models[model];
					ev->frame = frame;
				}
			}
			VectorCopy (e->v.origin, ev->origin);
			VectorCopy (e->v.angles, ev->angles);
			ev->colormapped = e->v.colormap > 0;
			ev->swims = ((int)e->v.flags & FL_SWIM) != 0;
		}
		break;

	case PRHOOK_THROWHEAD:
		ev = NewEvent (REV_GIB, NUM_FOR_EDICT (PROG_TO_EDICT (pr_global_struct->self)));
		if (ev)
			Q_strncpy (ev->headmodel, G_STRING (OFS_PARM0), MAX_QPATH - 1);
		break;

	case PRHOOK_COPYTOBODYQUE:
		// the body goes to bodyque_head, a QuakeC global
		def = ED_FindGlobal ("bodyque_head");
		ev = NewEvent (REV_BODYQUE, NUM_FOR_EDICT (G_EDICT (OFS_PARM0)));
		if (ev)
			ev->ent2 = def ? NUM_FOR_EDICT (PROG_TO_EDICT (((int *)pr_globals)[def->ofs])) : -1;
		break;

	case PRHOOK_PUTCLIENTINSERVER:
		NewEvent (REV_RESPAWN, NUM_FOR_EDICT (PROG_TO_EDICT (pr_global_struct->self)));
		break;

	case PRHOOK_T_RADIUSDAMAGE:
		// (inflictor, attacker, damage, ignore): a blast where the inflictor is
		ev = NewEvent (REV_BLAST, 0);
		if (ev)
		{
			VectorCopy (G_EDICT (OFS_PARM0)->v.origin, ev->start);
			ev->damage = G_FLOAT (OFS_PARM2);
		}
		break;

	default:
		break;
	}
}

/*
================
Rag_Q2Death

Quake II's own game says its player or a monster has died, or been blown
apart then or since (sv_q2native.c).  The pose is the one last shown: it has
begun its own death already.  One that wasn't being shown keeps that death.
================
*/
void Rag_Q2Death (const q2gdeath_t *d)
{
	const entity_t	*shown;
	ragevent_t	*ev;
	raghit_t	*h;

	if (!ENHANCED (cl_ragdolls) || d->number < 1 || d->number >= Q2G_MAXENTITIES)
		return;
	h = &lasthit[d->number];
	memset (h, 0, sizeof(*h));
	h->time = sv.time;
	h->damage = d->damage < 1000 ? d->damage : 1000;
	h->known = d->known;
	VectorCopy (d->dir, h->dir);
	VectorCopy (d->point, h->point);
	if (d->died)
	{
		shown = CL_Q2NShown (d->number);
		if (!shown || (shown->model->type != mod_quake3 && (shown->model->type != mod_alias || !Q2_NAME (shown->model->name)))
			|| !(ev = NewEvent (REV_DEATH, d->number)))
			return;
		VectorCopy (d->velocity, ev->velocity);
		ev->hit = *h;
		ev->model = shown->model;
		ev->frame = shown->frame;
		ev->skinnum = shown->model->type == mod_alias && d->number != cl.viewentity && d->skin >= 0 && d->skin < ((aliashdr_t *)Mod_Extradata (shown->model))->numskins ? d->skin : shown->skinnum;
		VectorCopy (shown->origin, ev->origin);
		VectorCopy (shown->angles, ev->angles);
	}
	if (d->gibbed && (ev = NewEvent (REV_GIB, d->number)) != NULL && CL_Q2NModel (d->head))
		Q_strncpy (ev->headmodel, CL_Q2NModel (d->head)->name, MAX_QPATH - 1);
}

/*
================
Rag_Q2Hit

And that something hurt them that they live through
================
*/
void Rag_Q2Hit (const q2ghit_t *hit)
{
	raghit_t	h;

	if (!ENHANCED (cl_ragdolls) || !ENHANCED (cl_hitreactions) || hit->number < 1 || hit->number >= Q2G_MAXENTITIES)
		return;
	if (hit->number == cl.viewentity && !chase_active.value)
		return;				// it's their view that shows it
	if (hit->health > vitality[hit->number])
		vitality[hit->number] = hit->health;
	memset (&h, 0, sizeof(h));
	h.time = sv.time;
	h.damage = hit->damage;
	h.known = hit->known;
	h.located = hit->direct;
	VectorCopy (hit->dir, h.dir);
	VectorCopy (hit->point, h.point);
	AddHit (hit->number, &h, h.damage);
}

/*
================
Rag_Q3Event

What Quake III's own game says (q3game.h).  Its bodies fall from how they
were last shown, too
================
*/
void Rag_Q3Event (const q3bodyevent_t *e)
{
	const entity_t	*shown;
	ragevent_t	*ev;
	raghit_t	h;
	int			n = e->entity + 1;

	if (!ENHANCED (cl_ragdolls) || n < 1 || n >= Q3N_MOST)
		return;
	memset (&h, 0, sizeof(h));
	h.time = cl.time;
	h.damage = min (e->damage, 1000);
	h.known = e->known;
	h.located = e->direct;
	VectorCopy (e->way, h.dir);
	VectorCopy (e->point, h.point);
	switch (e->type)
	{
	case Q3B_HURT:
		if (!ENHANCED (cl_hitreactions) || Q3N_Unseen (n))
			break;
		if (e->health > vitality[n])
			vitality[n] = e->health;
		lasthit[n] = h;
		AddHit (n, &h, h.damage);
		break;
	case Q3B_DIED:
		lasthit[n] = h;
		shown = Q3N_Shown (n);
		if (!shown || !(ev = NewEvent (REV_DEATH, n)))
			break;			// it wasn't in sight, and has its game's death
		VectorCopy (e->velocity, ev->velocity);
		ev->hit = h;
		ev->model = shown->model;
		VectorCopy (shown->origin, ev->origin);
		VectorCopy (shown->angles, ev->angles);
		break;
	case Q3B_GIBBED:
		if (e->known)
			lasthit[n] = h;
		NewEvent (REV_GIB, n);
		break;
	case Q3B_LEFT:
		if (e->other >= 0 && e->other + 1 < Q3N_MOST && (ev = NewEvent (REV_BODYQUE, n)))
			ev->ent2 = e->other + 1;
		break;
	case Q3B_GONE:
		NewEvent (REV_RESPAWN, n);
		break;
	case Q3B_SHOT:
		if (cl_corpsedamage.value && (ev = NewEvent (REV_SHOT, 0)))
		{
			VectorCopy (e->start, ev->start);
			VectorCopy (e->end, ev->end);
			ev->damage = e->damage;
		}
		break;
	case Q3B_BLAST:
		if ((ev = NewEvent (REV_BLAST, 0)))
		{
			VectorCopy (e->start, ev->start);
			ev->damage = e->damage;
		}
		break;
	}
}

/*
================
Rag_TraceHook

Every QuakeC traceline, with what it hit.  Those that are shots (the
shotgun's pellets, a lightning beam) can shove a body lying in their path;
a pellet that goes into a liquid splashes there (gl_liquidfx.c); they
mark the skin of the living they hit (gl_wounds.c); and a pellet's or the
axe's on a wall says where its mark goes (gl_marks.c).
================
*/
static void Rag_TraceHook (float *start, float *end, edict_t *hit)
{
	ragevent_t	*ev;
	char		*name;
	float		damage;

	if (!pr_xfunction)
		return;
	R_WoundsTrace (start, end, hit);
	name = PR_GetString (pr_xfunction->s_name);
	if (!strcmp (name, "FireBullets"))
	{
		int attacker = NUM_FOR_EDICT (PROG_TO_EDICT (pr_global_struct->self));
		int n = hit ? NUM_FOR_EDICT (hit) : 0;

		R_LiquidShot (start, end, DAMAGE_PELLET, R_HasQuad (attacker) ? 4 : 1);
		if (n >= 1 && n <= svs.maxclients && n <= MAX_SCOREBOARD && ENHANCED (cl_hitreactions))
		{
			pelletgroup_t *g = &pellets[n-1];
			if (!g->count || g->time != sv.time || g->attacker != attacker)
			{
				g->time = sv.time;
				g->attacker = attacker;
				g->count = 0;
				VectorCopy (start, g->start);
				VectorClear (g->sum);
			}
			VectorAdd (g->sum, end, g->sum);
			g->count++;
		}
	}
	// one that struck a wall: where, for its mark (gl_marks.c)
	if ((!strcmp (name, "FireBullets") || !strcmp (name, "W_FireAxe")) && hit && !hit->v.takedamage)
		R_MarkTrace (start, end, R_HasQuad (NUM_FOR_EDICT (PROG_TO_EDICT (pr_global_struct->self))) ? 4 : 1);
	if (!ENHANCED (cl_ragdolls) || !cl_corpsedamage.value)
		return;
	if (!strcmp (name, "FireBullets"))
		damage = 4;
	else if (!strcmp (name, "LightningDamage"))
		damage = pr_globals[pr_xfunction->parm_start + 7];	// (p1, p2, from, damage)
	else
		return;
	ev = NewEvent (REV_SHOT, 0);
	if (!ev)
		return;
	VectorCopy (start, ev->start);
	VectorCopy (end, ev->end);
	ev->damage = damage;
	ev->wound = !strcmp (name, "FireBullets") ? WOUND_PELLET : WOUND_BURN;
}

/*
=============================================================================

SMALL MATHS

=============================================================================
*/

static void MatToQuat (float m[3][3], float q[4])
{
	// m[row][col]; columns are the rotated axes
	float	t = m[0][0] + m[1][1] + m[2][2], s;

	if (t > 0)
	{
		s = sqrtf (t + 1.0f) * 2;
		q[3] = 0.25f * s;
		q[0] = (m[2][1] - m[1][2]) / s;
		q[1] = (m[0][2] - m[2][0]) / s;
		q[2] = (m[1][0] - m[0][1]) / s;
	}
	else if (m[0][0] > m[1][1] && m[0][0] > m[2][2])
	{
		s = sqrtf (1.0f + m[0][0] - m[1][1] - m[2][2]) * 2;
		q[3] = (m[2][1] - m[1][2]) / s;
		q[0] = 0.25f * s;
		q[1] = (m[0][1] + m[1][0]) / s;
		q[2] = (m[0][2] + m[2][0]) / s;
	}
	else if (m[1][1] > m[2][2])
	{
		s = sqrtf (1.0f + m[1][1] - m[0][0] - m[2][2]) * 2;
		q[3] = (m[0][2] - m[2][0]) / s;
		q[0] = (m[0][1] + m[1][0]) / s;
		q[1] = 0.25f * s;
		q[2] = (m[1][2] + m[2][1]) / s;
	}
	else
	{
		s = sqrtf (1.0f + m[2][2] - m[0][0] - m[1][1]) * 2;
		q[3] = (m[1][0] - m[0][1]) / s;
		q[0] = (m[0][2] + m[2][0]) / s;
		q[1] = (m[1][2] + m[2][1]) / s;
		q[2] = 0.25f * s;
	}
}

static void QuatToMat (float q[4], float m[3][3])
{
	float	x = q[0], y = q[1], z = q[2], w = q[3];

	m[0][0] = 1 - 2*(y*y + z*z);	m[0][1] = 2*(x*y - z*w);		m[0][2] = 2*(x*z + y*w);
	m[1][0] = 2*(x*y + z*w);		m[1][1] = 1 - 2*(x*x + z*z);	m[1][2] = 2*(y*z - x*w);
	m[2][0] = 2*(x*z - y*w);		m[2][1] = 2*(y*z + x*w);		m[2][2] = 1 - 2*(x*x + y*y);
}

static void MatVec (float m[3][3], vec3_t v, vec3_t out)
{
	out[0] = m[0][0]*v[0] + m[0][1]*v[1] + m[0][2]*v[2];
	out[1] = m[1][0]*v[0] + m[1][1]*v[1] + m[1][2]*v[2];
	out[2] = m[2][0]*v[0] + m[2][1]*v[1] + m[2][2]*v[2];
}

// out = a * transpose(b)
static void MatMulTranspose (float a[3][3], float b[3][3], float out[3][3])
{
	int		i, j;

	for (i=0 ; i<3 ; i++)
		for (j=0 ; j<3 ; j++)
			out[i][j] = a[i][0]*b[j][0] + a[i][1]*b[j][1] + a[i][2]*b[j][2];
}

// out = a * b
static void MatMul (float a[3][3], float b[3][3], float out[3][3])
{
	int		i, j;

	for (i=0 ; i<3 ; i++)
		for (j=0 ; j<3 ; j++)
			out[i][j] = a[i][0]*b[0][j] + a[i][1]*b[1][j] + a[i][2]*b[2][j];
}

// out = transpose(a) * b
static void MatTransposeMul (float a[3][3], float b[3][3], float out[3][3])
{
	int		i, j;

	for (i=0 ; i<3 ; i++)
		for (j=0 ; j<3 ; j++)
			out[i][j] = a[0][i]*b[0][j] + a[1][i]*b[1][j] + a[2][i]*b[2][j];
}

// a rotation as its axis scaled by its angle in radians
static void RotVec (float m[3][3], vec3_t out)
{
	float	q[4], s, a;
	int		k;

	MatToQuat (m, q);
	if (q[3] < 0)
		for (k=0 ; k<4 ; k++)
			q[k] = -q[k];
	s = sqrtf (q[0]*q[0] + q[1]*q[1] + q[2]*q[2]);
	if (s < 1e-6f)
	{
		VectorSet (out, 2*q[0], 2*q[1], 2*q[2]);
		return;
	}
	a = 2 * atan2f (s, q[3]);
	VectorSet (out, q[0] / s * a, q[1] / s * a, q[2] / s * a);
}

typedef struct
{
	float		rot[3][3];		// rotation since the captured pose
	vec3_t		from, to;		// p' = rot * (p - from) * scale + to
	float		scale;
	qboolean	ok;
} xform_t;

static void ApplyXform (xform_t *x, vec3_t p, vec3_t out)
{
	vec3_t	d, r;

	VectorSubtract (p, x->from, d);
	MatVec (x->rot, d, r);
	VectorMA (x->to, x->scale, r, out);
}

static float Clamp (float x, float lo, float hi)
{
	return x < lo ? lo : x > hi ? hi : x;
}

static float RandomRange (float lo, float hi)
{
	return lo + (hi - lo) * (rand () & 0x7fff) / (float)0x7fff;
}

/*
=============================================================================

BUILDING A BODY

=============================================================================
*/

typedef struct
{
	const rprofile_t	*profile;
	aliashdr_t	*hdr;
	int			numverts, numtris;
	mtriangle_t	*tris;
	vec3_t		*verts;					// captured pose
	int			label[MAX_RAGVERTS];	// part that shapes and owns it, or -1
	int			follow[MAX_RAGVERTS];	// part it moves with (labelled or not)
	int			numedges;
	int			edges[MAX_RAGEDGES][2];

	vec3_t		center[RAG_MAXPARTS];	// box centres
	float		axes[RAG_MAXPARTS][3][3];
	vec3_t		half[RAG_MAXPARTS];

	// each part from the model's first pose to the captured one
	vec3_t		firstpose[MAX_RAGVERTS];
	float		refrot[RAG_MAXPARTS][3][3];
	vec3_t		refc0[RAG_MAXPARTS], refcC[RAG_MAXPARTS];
} rigbuild_t;

static rigbuild_t	rb;		// one at a time; a few kilobytes

// The first of the vertices at the same place, where the skin's seams part them
static int Welded (const rprofile_t *p, int v)
{
	return p->weld ? p->weld[v] : v;
}

/*
================
PointSolid

Another game's map says by its brushes: Quake III's leafs don't
================
*/
static qboolean PointSolid (vec3_t p)
{
	const cworld_t	*world = cl.worldmodel->brushes;
	int		contents;

	if (world && Collide_WorldContents (world, p, &contents))
		return Collide_QuakeContents (Collide_Format (world), contents) == CONTENTS_SOLID;
	return Mod_PointInLeaf (p, cl.worldmodel)->contents == CONTENTS_SOLID;
}

// Quake III's own game has its brushes and no leafs
static int ContentsAt (vec3_t p)
{
	int		contents;

	if (!q3n_active)
		return Mod_PointInLeaf (p, cl.worldmodel)->contents;
	if (!Collide_WorldContents (cl.worldmodel->brushes, p, &contents))
		return CONTENTS_EMPTY;
	return Collide_QuakeContents (Collide_Format (cl.worldmodel->brushes), contents);
}

static qboolean InLiquid (vec3_t p)
{
	int		c = R_LiquidMedium (ContentsAt (p));

	return c <= CONTENTS_WATER && c >= CONTENTS_LAVA;
}

static float LiquidTop (vec3_t p)
{
	vec3_t	at;
	float	step = 16;

	if (!q3n_active)
		return R_LiquidTop (p);
	VectorCopy (p, at);
	while (at[2] < p[2] + 4096 && InLiquid (at))
		at[2] += step;
	for (step=8 ; step>0.2f ; step/=2)
		at[2] += InLiquid (at) ? step : -step;
	return at[2];
}

static void BuildEdges (void)
{
	int		i, j, a, b, k;

	rb.numedges = 0;
	for (i=0 ; i<rb.numtris ; i++)
		for (j=0 ; j<3 ; j++)
		{
			a = Welded (rb.profile, rb.tris[i].vertindex[j]);
			b = Welded (rb.profile, rb.tris[i].vertindex[(j+1) % 3]);
			if (a > b)
			{
				k = a;
				a = b;
				b = k;
			}
			for (k=0 ; k<rb.numedges ; k++)
				if (rb.edges[k][0] == a && rb.edges[k][1] == b)
					break;
			if (k == rb.numedges && rb.numedges < MAX_RAGEDGES)
			{
				rb.edges[k][0] = a;
				rb.edges[k][1] = b;
				rb.numedges++;
			}
		}
}

/*
================
LabelVertices

The rig's parts own their vertices; weapons and flashes follow a part
without shaping it.  Each part needs enough vertices for its box.
================
*/
static qboolean LabelVertices (void)
{
	const rprofile_t	*p = rb.profile;
	const short	*g;
	int			i, v, part, count[RAG_MAXPARTS];

	for (v=0 ; v<rb.numverts ; v++)
	{
		rb.label[v] = p->trunk;
		rb.follow[v] = p->trunk;
	}
	for (part=0 ; part<p->numparts ; part++)
		for (g=p->groups[part] ; g && *g >= 0 ; g++)
			if (*g < rb.numverts)
				rb.label[*g] = rb.follow[*g] = part;
	for (i=0 ; i<p->numattachments ; i++)
		for (v=p->attachments[i].first ; v<p->attachments[i].first + p->attachments[i].count && v<rb.numverts ; v++)
		{
			rb.label[v] = -1;
			rb.follow[v] = p->attachments[i].part;
		}

	memset (count, 0, sizeof(count));
	for (v=0 ; v<rb.numverts ; v++)
		if (rb.label[v] >= 0)
			count[rb.label[v]]++;
	for (i=0 ; i<p->numparts ; i++)
		if (count[i] < 4)
		{
			Con_DPrintf ("ragdoll %s: part %i has %i vertices\n", p->model, i, count[i]);
			return false;
		}
	return true;
}

/*
================
FitBox

Oriented box around a part's own vertices: axes by principal components
(power iteration), extents from the vertices in that frame
================
*/
static void FitPoints (int *list, int n, vec3_t center, float axes[3][3], vec3_t half)
{
	vec3_t	mean, d, axis, mins, maxs, c, v;
	float	cov[3][3], x;
	int		i, j, k, iter;

	VectorClear (mean);
	for (i=0 ; i<n ; i++)
		VectorAdd (mean, rb.verts[list[i]], mean);
	VectorScale (mean, 1.0f / n, mean);

	memset (cov, 0, sizeof(cov));
	for (i=0 ; i<n ; i++)
	{
		VectorSubtract (rb.verts[list[i]], mean, d);
		for (j=0 ; j<3 ; j++)
			for (k=0 ; k<3 ; k++)
				cov[j][k] += d[j] * d[k];
	}

	// the two strongest directions; the third completes the frame
	for (k=0 ; k<2 ; k++)
	{
		VectorSet (axis, 0.57735f, 0.57735f + k * 0.1f, 0.57735f - k * 0.2f);
		for (iter=0 ; iter<48 ; iter++)
		{
			MatVec (cov, axis, v);
			if (VectorNormalize (v) < 1e-6f)
				break;
			VectorCopy (v, axis);
		}
		if (k == 1)
		{
			// keep it perpendicular to the first
			x = DotProduct (axis, axes[0]);
			for (j=0 ; j<3 ; j++)
				axis[j] -= x * axes[0][j];
			if (VectorNormalize (axis) < 1e-6f)
			{
				vec3_t	up = {0, 0, 1};

				CrossProduct (axes[0], up, axis);
				if (VectorNormalize (axis) < 1e-6f)
					VectorSet (axis, 1, 0, 0);
			}
		}
		VectorCopy (axis, axes[k]);

		// deflate: remove this direction's variance
		MatVec (cov, axis, v);
		x = DotProduct (axis, v);
		for (i=0 ; i<3 ; i++)
			for (j=0 ; j<3 ; j++)
				cov[i][j] -= x * axis[i] * axis[j];
	}
	CrossProduct (axes[0], axes[1], axes[2]);

	// extents in that frame (axes[k] is the k-th axis vector)
	VectorSet (mins, 1e9, 1e9, 1e9);
	VectorSet (maxs, -1e9, -1e9, -1e9);
	for (i=0 ; i<n ; i++)
	{
		VectorSubtract (rb.verts[list[i]], mean, d);
		for (k=0 ; k<3 ; k++)
		{
			x = DotProduct (d, axes[k]);
			mins[k] = min (mins[k], x);
			maxs[k] = max (maxs[k], x);
		}
	}
	VectorCopy (mean, c);
	for (k=0 ; k<3 ; k++)
	{
		x = 0.5f * (mins[k] + maxs[k]);
		VectorMA (c, x, axes[k], c);
		half[k] = max (0.64f, 0.5f * (maxs[k] - mins[k]));
	}
	VectorCopy (c, center);
}

static void FitBox (int part)
{
	int		list[MAX_RAGVERTS], n = 0, i;

	for (i=0 ; i<rb.numverts ; i++)
		if (rb.label[i] == part)
			list[n++] = i;
	FitPoints (list, n, rb.center[part], rb.axes[part], rb.half[part]);
}

static void BoxMatrix (int part, float m[3][3])
{
	int		i, k;

	// columns are the axes
	for (i=0 ; i<3 ; i++)
		for (k=0 ; k<3 ; k++)
			m[i][k] = rb.axes[part][k][i];
}

static void MakeJoint (const rjoint_t *j, physpart_t *out)
{
	// measured on the first pose: carried to the captured one by each
	// part's own motion, the proximal's frame set at the mean pose
	const rautojoint_t	*aj = j->autoj;
	float	mean[3][3], pm[3][3], q[4];
	vec3_t	d;
	int		p = j->proximal, dd = j->distal;

	q[0] = aj->mean[0];
	q[1] = aj->mean[1];
	q[2] = aj->mean[2];
	q[3] = aj->mean[3];
	QuatToMat (q, mean);
	MatMul (rb.refrot[p], mean, pm);
	VectorSubtract (aj->anchor, rb.refc0[p], d);
	MatVec (rb.refrot[p], d, out->anchor);
	VectorAdd (out->anchor, rb.refcC[p], out->anchor);
	MatVec (pm, (float *)aj->axis, out->axis1);
	MatVec (rb.refrot[dd], (float *)aj->axis, out->axis2);
	MatVec (pm, (float *)aj->normal, out->normal1);
	MatVec (rb.refrot[dd], (float *)aj->normal, out->normal2);
	out->parent = p;
	out->hinge = j->kind == RJ_HINGE;
	out->lo = aj->lo;
	out->hi = aj->hi;
	out->normalcone = aj->normalcone;
	out->planecone = aj->planecone;
	out->twistlo = aj->twistlo;
	out->twisthi = aj->twisthi;
}

/*
================
SeamInfluences

A vertex on a part's edge, with a mesh neighbour in another part, takes
half its own part and shares the rest with those neighbours, so seams bend
instead of tearing.  Everything else moves rigidly with its part.
================
*/
static void SeamInfluences (ragdoll_t *r)
{
	int			i, j, v, other, k;
	influence_t	*inf;

	for (v=0 ; v<rb.numverts ; v++)
	{
		inf = &r->influence[v];
		inf->count = 1;
		inf->part[0] = rb.follow[v];
		inf->weight[0] = 1;
	}

	for (i=0 ; i<rb.numedges ; i++)
		for (j=0 ; j<2 ; j++)
		{
			v = rb.edges[i][j];
			other = rb.label[rb.edges[i][!j]];
			if (rb.label[v] < 0 || other < 0 || other == rb.label[v])
				continue;
			inf = &r->influence[v];
			for (k=1 ; k<inf->count ; k++)
				if (inf->part[k] == other)
					break;
			if (k == inf->count && inf->count < 4)
				inf->part[inf->count++] = other;
		}

	for (v=0 ; v<rb.numverts ; v++)
	{
		inf = &r->influence[v];
		if (inf->count < 2)
			continue;
		inf->weight[0] = 0.5f;
		for (k=1 ; k<inf->count ; k++)
			inf->weight[k] = 0.5f / (inf->count - 1);
	}
	for (v=0 ; v<rb.numverts ; v++)
		if (Welded (rb.profile, v) != v)
			r->influence[v] = r->influence[Welded (rb.profile, v)];
}

/*
================
CapturePose

The pose an entity is shown in, in world space
================
*/
static void CapturePose (entity_t *ent, aliashdr_t *hdr, int pose0, int pose1, float blend, vec3_t *out)
{
	trivertx_t	*src, *src1;
	float		m[3][3], sy, cy, sp, cp, sr, cr, yaw, pitch, roll;
	vec3_t		p, w;
	int			v, k;

	// R_RotateForEntity: yaw about z, then -pitch about y, then roll about x
	yaw = DEG2RAD (ent->angles[1]);
	pitch = DEG2RAD (-ent->angles[0]);
	roll = DEG2RAD (ent->angles[2]);
	sy = sinf (yaw); cy = cosf (yaw);
	sp = sinf (pitch); cp = cosf (pitch);
	sr = sinf (roll); cr = cosf (roll);
	m[0][0] = cy*cp;	m[0][1] = cy*sp*sr - sy*cr;		m[0][2] = cy*sp*cr + sy*sr;
	m[1][0] = sy*cp;	m[1][1] = sy*sp*sr + cy*cr;		m[1][2] = sy*sp*cr - cy*sr;
	m[2][0] = -sp;		m[2][1] = cp*sr;				m[2][2] = cp*cr;

	src = (trivertx_t *)((byte *)hdr + hdr->srcverts) + pose0 * hdr->numverts;
	src1 = (trivertx_t *)((byte *)hdr + hdr->srcverts) + pose1 * hdr->numverts;
	for (v=0 ; v<hdr->numverts ; v++)
	{
		for (k=0 ; k<3 ; k++)
			p[k] = (src[v].v[k] + (src1[v].v[k] - src[v].v[k]) * blend)
				* hdr->scale[k] + hdr->scale_origin[k];
		MatVec (m, p, w);
		VectorAdd (w, ent->origin, out[v]);
	}
}

/*
=============================================================================

LIFE OF A BODY

=============================================================================
*/

static void Rag_Remove (ragdoll_t *r)
{
	int		i;

	for (i=0 ; i<r->numjoints ; i++)
		PHYS_DestroyConstraint (r->joint[i]);
	for (i=0 ; i<r->numparts ; i++)
		PHYS_DestroyBody (r->body[i]);
	for (i=0 ; i<r->numweapons ; i++)
		PHYS_DestroyBody (r->weapons[i].body);
	if (r->wounds)
		R_WoundsDrop (r->wounds);
	r->wounds = 0;
	r->active = false;
}

// which of the bodies' pieces a part is, for its blood in the water
// (gl_waterblood.c): the body, or a piece of one cut up, numbered from
// its first
static int BloodFirst (ragdoll_t *r)
{
	return MAX_EDICTS + (r - ragdolls) * RAG_MAXPARTS;
}

static int BloodPiece (ragdoll_t *r, int part)
{
	return BloodFirst (r) + (r->gibbed ? r->partfrag[part] : 0);
}

/*
================
Rag_Clear

A body cleared away, not handed back to the game's corpse: what's left of
it goes, and its blood in the water with it
================
*/
static void Rag_Clear (ragdoll_t *r)
{
	vec3_t	pos[RAG_MAXPARTS];
	float	q[4];
	int		i, n = 0;

	if (!r->live && !r->consumed && !q3n_active)
	{
		for (i=0 ; i<r->numparts ; i++)
			if (r->body[i] >= 0)
				PHYS_GetTransform (r->body[i], pos[n++], q);
		R_WaterBloodGone (pos, n, BloodFirst (r), RAG_MAXPARTS);
	}
	Rag_Remove (r);
}

/*
================
Rag_Release

The game has reclaimed the corpse: the body goes, or stays for
cl_corpsetime seconds on its own
================
*/
static void Rag_Release (ragdoll_t *r)
{
	if (cl_corpsetime.value <= 0)
	{
		Rag_Clear (r);
		return;
	}
	r->entnum = -1;
	r->ownerless = cl.time + min (cl_corpsetime.value, 600);
}

static ragdoll_t *Rag_ForEntity (int entnum)
{
	int		i;

	if (entnum < 0)
		return NULL;
	for (i=0 ; i<MAX_RAGDOLLS ; i++)
		if (ragdolls[i].active && ragdolls[i].entnum == entnum)
			return &ragdolls[i];
	return NULL;
}

/*
================
Rag_Slot

A free slot for a body or a living rig.  When the dead are all taken, the
oldest ownerless body goes first, then the oldest monster's, whose QuakeC
corpse shows again; when the living are, the rig hit longest ago lets go.
None started or hit this frame lets go: a blast through a crowd would
build a rig for everything it hit and throw most of them away unseen
(35 monsters at once, 3 to 6 ms), so past the slots the rest go without.
================
*/
static ragdoll_t *Rag_Slot (qboolean live)
{
	ragdoll_t	*r, *oldest = NULL, *empty = NULL;
	int			pass, i, n = 0;

	for (i=0 ; i<MAX_RAGDOLLS ; i++)
	{
		r = &ragdolls[i];
		if (!r->active)
		{
			if (!empty)
				empty = r;
		}
		else if (r->live == live)
			n++;
	}
	if (empty && n < (live ? MAX_LIVERIGS : MAX_BODIES))
		return empty;

	if (live)
	{
		for (i=0 ; i<MAX_RAGDOLLS ; i++)
		{
			r = &ragdolls[i];
			if (r->active && r->live && (!oldest || (oldest->kept && !r->kept)
				|| (oldest->kept == r->kept && r->lasthittime < oldest->lasthittime)))
				oldest = r;
		}
	}
	else
		for (pass=0 ; pass<2 && !oldest ; pass++)
			for (i=0 ; i<MAX_RAGDOLLS ; i++)
			{
				r = &ragdolls[i];
				if (!r->active || r->live)
					continue;
				if (pass == 0 ? r->entnum >= 0 : r->entnum <= cl.maxclients)
					continue;
				if (!oldest || r->starttime < oldest->starttime)
					oldest = r;
			}
	if (oldest && (live ? oldest->lasthittime : oldest->starttime) >= cl.time)
		return NULL;
	if (oldest && !live && oldest->entnum < 0)
		Rag_Clear (oldest);
	else if (oldest)
		Rag_Remove (oldest);
	return oldest;
}

/*
================
Launch

The launch: QuakeC's velocity, kept along the killing blow and damped
across it, plus a kick from the damage, a spread pushing parts away from
the hit, and a spin about the body from where it struck.
================
*/
static void Launch (ragdoll_t *r, vec3_t qcvelocity, raghit_t *hit)
{
	vec3_t	v, along, across, spread[RAG_MAXPARTS], mean, bodycenter, lever, impulse, spin, d, p;
	vec3_t	closest, best;
	float	dmg, x, kick, maxs, sumsq, bestd;
	int		i, k;

	VectorCopy (qcvelocity, v);
	dmg = hit->known ? hit->damage : 0;

	if (hit->known)
	{
		VectorScale (hit->dir, DotProduct (v, hit->dir), along);
		VectorSubtract (v, along, across);
	}
	else
	{
		VectorClear (along);
		VectorCopy (v, across);
	}
	across[0] *= 0.8f;
	across[1] *= 0.8f;
	if (across[2] > 0)
		across[2] *= 0.4f;		// falling speed is kept
	VectorAdd (along, across, v);

	if (hit->known)
	{
		kick = Clamp (5 * dmg, 0, 240) - DotProduct (v, hit->dir);
		if (kick > 0)
			VectorMA (v, kick, hit->dir, v);
	}

	VectorClear (bodycenter);
	for (i=0 ; i<r->numparts ; i++)
		VectorAdd (bodycenter, rb.center[i], bodycenter);
	VectorScale (bodycenter, 1.0f / r->numparts, bodycenter);

	// spread: each part pushed away from the hit, less with distance
	VectorClear (mean);
	for (i=0 ; i<r->numparts ; i++)
	{
		VectorClear (spread[i]);
		if (!hit->known)
			continue;
		VectorSubtract (rb.center[i], hit->point, d);
		x = VectorNormalize (d);
		VectorScale (d, min (dmg, 300) * 8 / (1 + x / 64), spread[i]);
		VectorAdd (mean, spread[i], mean);
	}
	VectorScale (mean, 1.0f / r->numparts, mean);
	maxs = 0;
	for (i=0 ; i<r->numparts ; i++)
	{
		VectorSubtract (spread[i], mean, spread[i]);
		maxs = max (maxs, Length (spread[i]));
	}
	if (maxs > 400)
		for (i=0 ; i<r->numparts ; i++)
			VectorScale (spread[i], 400 / maxs, spread[i]);

	// spin from the point on the body nearest the hit
	VectorClear (spin);
	if (hit->known)
	{
		bestd = 1e9;
		VectorCopy (bodycenter, best);
		for (i=0 ; i<r->numparts ; i++)
		{
			VectorSubtract (hit->point, rb.center[i], d);
			VectorCopy (rb.center[i], closest);
			for (k=0 ; k<3 ; k++)
			{
				x = Clamp (DotProduct (d, rb.axes[i][k]), -rb.half[i][k], rb.half[i][k]);
				VectorMA (closest, x, rb.axes[i][k], closest);
			}
			VectorSubtract (hit->point, closest, d);
			x = DotProduct (d, d);
			if (x < bestd)
			{
				bestd = x;
				VectorCopy (closest, best);
			}
		}
		VectorSubtract (best, bodycenter, lever);
		VectorScale (hit->dir, min (dmg, 300) * 8, impulse);
		sumsq = 0;
		for (i=0 ; i<r->numparts ; i++)
		{
			VectorSubtract (rb.center[i], bodycenter, d);
			sumsq += DotProduct (d, d);
		}
		if (sumsq > 1e-3f)
		{
			CrossProduct (lever, impulse, spin);
			VectorScale (spin, 3 / sumsq, spin);
			x = Length (spin);
			if (x > 14)
				VectorScale (spin, 14 / x, spin);
		}
	}

	r->gentle = Length (v) <= 120;
	for (i=0 ; i<r->numparts ; i++)
	{
		// v + spread + spin x (centre - body centre)
		VectorSubtract (rb.center[i], bodycenter, d);
		CrossProduct (spin, d, p);
		VectorAdd (p, v, p);
		VectorAdd (p, spread[i], p);
		PHYS_SetVelocity (r->body[i], p, spin);
		if (r->gentle)
			PHYS_SetRestitution (r->body[i], 0);
	}
}

/*
=============================================================================

WEAPONS

A held weapon follows its hand, then leaves it a moment after death and
falls on its own.  It takes every triangle touching it, so a blade joined
to its fist comes away whole.  A muzzle flash is out only in the frame its
owner fires, folded away into the body in every other, so a body doesn't
show it: one that died firing would otherwise keep it hanging in the air.

=============================================================================
*/

static void SetupWeapons (ragdoll_t *r)
{
	const rprofile_t	*p = r->profile;
	const byte	*vp = R_HeldParts (r->model);
	int			weaponof[MAX_RAGVERTS], list[MAX_RAGVERTS], n, i, j, v, w;
	byte		used[MAX_RAGVERTS], flash[MAX_RAGVERTS];
	ragweapon_t	*rw;
	float		axes[3][3];

	for (v=0 ; v<rb.numverts ; v++)
	{
		weaponof[v] = -1;
		flash[v] = vp && vp[v] == HP_FLASH;
	}
	for (i=0 ; i<p->numattachments ; i++)
		if (p->attachments[i].flash)
			for (v=p->attachments[i].first ; v<p->attachments[i].first + p->attachments[i].count && v<rb.numverts ; v++)
				flash[v] = 1;
	r->numweapons = 0;

	for (i=0 ; i<p->numattachments && r->numweapons < MAX_RAGWEAPONS ; i++)
	{
		if (!p->attachments[i].drops)
			continue;
		// consecutive drop ranges on one hand are one weapon, whose
		// vertices needn't be in one run (the player's gun)
		w = r->numweapons;
		if (w > 0 && r->weapons[w-1].hand == p->attachments[i].part && i > 0 && p->attachments[i-1].drops)
			w--;
		else
		{
			r->weapons[w].hand = p->attachments[i].part;
			r->numweapons++;
		}
		for (v=p->attachments[i].first ; v<p->attachments[i].first + p->attachments[i].count && v<rb.numverts ; v++)
			weaponof[v] = w;
	}

	for (i=0 ; i<rb.numtris ; i++)
		for (j=0 ; j<3 ; j++)
		{
			if (weaponof[rb.tris[i].vertindex[j]] >= 0)
				r->triweapon[i] = weaponof[rb.tris[i].vertindex[j]] + 1;
			if (flash[rb.tris[i].vertindex[j]])
				r->triflash[i] = 1;
		}

	for (w=0 ; w<r->numweapons ; w++)
	{
		rw = &r->weapons[w];
		memset (used, 0, sizeof(used));
		n = 0;
		for (i=0 ; i<rb.numtris ; i++)
			if (r->triweapon[i] == w + 1)
				for (j=0 ; j<3 ; j++)
				{
					v = rb.tris[i].vertindex[j];
					if (!used[v])
					{
						used[v] = 1;
						list[n++] = v;
					}
				}
		rw->body = -1;
		rw->gone = n < 3;
		if (rw->gone)
			continue;
		FitPoints (list, n, rw->startpos, axes, rw->half);
		for (i=0 ; i<3 ; i++)
			for (j=0 ; j<3 ; j++)
				rw->startrot[i][j] = axes[j][i];
		rw->release = cl.time + RandomRange (0.12f, 0.6f);
	}
}

/*
================
SetupHeld

A player holding a weapon of their own (gl_held.c): it takes the place of
the model's gun, and falls as a box its size
================
*/
static void SetupHeld (ragdoll_t *r, int entnum)
{
	const byte	*vp = R_HeldParts (r->model);
	aliashdr_t	*hdr;
	mtriangle_t	*tris;
	ragweapon_t	*rw;
	int			i, weapon;

	r->held = 0;
	r->heldweapon = -1;
	if (!vp || entnum < 1 || entnum >= MAX_EDICTS)
		return;
	weapon = R_HeldWeapon (&cl_entities[entnum]);
	if (!weapon || !R_HeldPlace (r->model, weapon, r->verts, r->heldplace))
		return;
	r->held = weapon;
	hdr = (aliashdr_t *)Mod_Extradata (r->model);
	tris = (mtriangle_t *)((byte *)hdr + hdr->srctris);
	for (i=0 ; i<r->numtris ; i++)
		if (vp[tris[i].vertindex[0]] == HP_GUN && r->triweapon[i])
		{
			r->heldweapon = r->triweapon[i] - 1;
			break;
		}
	if (r->heldweapon < 0)
		return;
	rw = &r->weapons[r->heldweapon];
	if (!rw->gone)
		R_HeldBox (weapon, r->heldplace, rw->startpos, rw->startrot, rw->half);
}

static void PartTransform (ragdoll_t *r, int part, float rot[3][3], vec3_t pos)
{
	float	cur[3][3], q[4];

	PHYS_GetTransform (r->body[part], pos, q);
	QuatToMat (q, cur);
	MatMulTranspose (cur, r->startrot[part], rot);
}

/*
================
ReleaseWeapon

From where its hand has it now, with the hand's motion at that point
================
*/
static void ReleaseWeapon (ragdoll_t *r, ragweapon_t *w)
{
	float	rot[3][3], m[3][3], q[4], lin[3], ang[3], x;
	vec3_t	handpos, c, d;
	int		i, j, k;

	if (r->body[w->hand] < 0)
	{
		w->gone = true;
		return;
	}
	PartTransform (r, w->hand, rot, handpos);
	VectorSubtract (w->startpos, r->startpos[w->hand], d);
	MatVec (rot, d, c);
	VectorAdd (c, handpos, c);
	for (i=0 ; i<3 ; i++)
		for (j=0 ; j<3 ; j++)
		{
			m[i][j] = 0;
			for (k=0 ; k<3 ; k++)
				m[i][j] += rot[i][k] * w->startrot[k][j];
		}
	MatToQuat (m, q);

	// a hand down on the floor may hold it partly through: raised clear,
	// or it would fall out of the world
	x = fabsf (m[2][0]) * w->half[0] + fabsf (m[2][1]) * w->half[1] + fabsf (m[2][2]) * w->half[2];
	for (i=0 ; i<=x + 2 ; i++)
	{
		VectorCopy (c, d);
		d[2] -= x;
		if (!PointSolid (d))
			break;
		c[2] += 1;
	}
	w->body = PHYS_CreateBox (c, q, w->half, WEAPON_MASS, 0.15f, 0.25f);

	PHYS_GetVelocity (r->body[w->hand], lin, ang);
	VectorSubtract (c, handpos, d);
	CrossProduct (ang, d, d);
	VectorAdd (lin, d, lin);
	x = Length (lin);
	if (x > 1200)
		VectorScale (lin, 1200 / x, lin);
	x = Length (ang);
	if (x > 20)
		VectorScale (ang, 20 / x, ang);
	PHYS_SetVelocity (w->body, lin, ang);
	w->expire = cl.time + RandomRange (10, 20);
}

/*
=============================================================================

GIBS

An overkill splits the body into fragments: a core (the gib core part and
any neighbour of it joined to three or more parts) and every chain of parts
hanging off it.  Joints inside a fragment hold; the rest let go.  Cut rims
are capped in Quake's reds.

=============================================================================
*/

static int		capstexture;

static void Rag_InitCapTexture (void)
{
	byte	data[8*8];
	int		i;

	// Quake's red ramp, 70-78, scattered
	for (i=0 ; i<64 ; i++)
		data[i] = 70 + (rand () % 9);
	capstexture = GL_LoadTexture ("ragdoll_caps", 8, 8, data, true, false);
}

static int CornerPart (ragdoll_t *r, int tri, int corner)
{
	int		part = r->influence[rb.tris[tri].vertindex[corner]].part[0];

	return r->partfrag[part] == r->trifrag[tri] ? part : r->tripart[tri];
}

static void AddCap (ragdoll_t *r, int frag, vec3_t *pos, int *part, int n)
{
	vec3_t	centre, normal, u, v, d;
	float	smin, smax, tmin, tmax, ss[64], tt[64], cs, ct;
	int		i, centrepart;
	ragcap_t	*cap;

	if (n < 3 || n > 64)
		return;
	VectorClear (centre);
	VectorClear (normal);
	for (i=0 ; i<n ; i++)
	{
		float	*a = pos[i], *b = pos[(i+1) % n];

		VectorAdd (centre, a, centre);
		normal[0] += (a[1] - b[1]) * (a[2] + b[2]);
		normal[1] += (a[2] - b[2]) * (a[0] + b[0]);
		normal[2] += (a[0] - b[0]) * (a[1] + b[1]);
	}
	VectorScale (centre, 1.0f / n, centre);
	if (VectorNormalize (normal) < 1e-6f)
		VectorSet (normal, 0, 0, 1);
	VectorSet (u, 1, 0, 0);
	if (fabs (normal[0]) > 0.9f)
		VectorSet (u, 0, 1, 0);
	CrossProduct (normal, u, v);
	VectorNormalize (v);
	CrossProduct (v, normal, u);

	// planar texture coordinates over the rim, 0 to 1
	smin = tmin = 1e9;
	smax = tmax = -1e9;
	for (i=0 ; i<n ; i++)
	{
		VectorSubtract (pos[i], centre, d);
		ss[i] = DotProduct (d, u);
		tt[i] = DotProduct (d, v);
		smin = min (smin, ss[i]); smax = max (smax, ss[i]);
		tmin = min (tmin, tt[i]); tmax = max (tmax, tt[i]);
	}
	cs = -smin / max (smax - smin, 0.01f);
	ct = -tmin / max (tmax - tmin, 0.01f);
	centrepart = part[0];

	for (i=0 ; i<n && r->numcaps < MAX_CAPTRIS ; i++)
	{
		cap = &r->caps[r->numcaps++];
		cap->frag = frag;
		VectorCopy (centre, cap->pos[0]);
		cap->part[0] = centrepart;
		cap->st[0][0] = cs;
		cap->st[0][1] = ct;
		VectorCopy (pos[i], cap->pos[1]);
		cap->part[1] = part[i];
		cap->st[1][0] = (ss[i] - smin) / max (smax - smin, 0.01f);
		cap->st[1][1] = (tt[i] - tmin) / max (tmax - tmin, 0.01f);
		VectorCopy (pos[(i+1) % n], cap->pos[2]);
		cap->part[2] = part[(i+1) % n];
		cap->st[2][0] = (ss[(i+1) % n] - smin) / max (smax - smin, 0.01f);
		cap->st[2][1] = (tt[(i+1) % n] - tmin) / max (tmax - tmin, 0.01f);
	}
}

/*
================
BuildCaps

Edges where a fragment's triangles meet another fragment's are chained into
rims, and each rim is closed with a fan
================
*/
static void BuildCaps (ragdoll_t *r)
{
	static int	cut[MAX_RAGTRIS * 3][3];	// from, to, part at "from"
	static byte	usedcut[MAX_RAGTRIS * 3];
	vec3_t		loop[64];
	int			loopparts[64];
	int			numcut, i, j, k, t, u, a, b, frag, start, cur, n;

	r->numcaps = 0;
	for (frag=0 ; frag<r->numfrags ; frag++)
	{
		numcut = 0;
		for (t=0 ; t<rb.numtris ; t++)
		{
			if (r->triweapon[t] || r->trifrag[t] != frag)
				continue;
			for (j=0 ; j<3 ; j++)
			{
				a = Welded (r->profile, rb.tris[t].vertindex[j]);
				b = Welded (r->profile, rb.tris[t].vertindex[(j+1) % 3]);
				for (u=0 ; u<rb.numtris ; u++)
				{
					if (u == t || r->triweapon[u] || r->trifrag[u] == frag)
						continue;
					for (k=0 ; k<3 ; k++)
						if (Welded (r->profile, rb.tris[u].vertindex[k]) == b
							&& Welded (r->profile, rb.tris[u].vertindex[(k+1) % 3]) == a)
							break;
					if (k < 3)
						break;
				}
				if (u < rb.numtris && numcut < MAX_RAGTRIS * 3)
				{
					cut[numcut][0] = a;
					cut[numcut][1] = b;
					cut[numcut][2] = CornerPart (r, t, j);
					numcut++;
				}
			}
		}

		memset (usedcut, 0, numcut);
		for (start=0 ; start<numcut ; start++)
		{
			if (usedcut[start])
				continue;
			n = 0;
			cur = start;
			while (cur >= 0 && !usedcut[cur] && n < 64)
			{
				usedcut[cur] = 1;
				VectorCopy (rb.verts[cut[cur][0]], loop[n]);
				loopparts[n] = cut[cur][2];
				n++;
				// the edge that starts where this one ends
				for (i=0 ; i<numcut ; i++)
					if (!usedcut[i] && cut[i][0] == cut[cur][1])
						break;
				cur = i < numcut ? i : -1;
			}
			AddCap (r, frag, loop, loopparts, n);
		}
	}
}

static qboolean InWater (vec3_t pos)
{
	return R_LiquidMedium (ContentsAt (pos)) == CONTENTS_WATER;
}

/*
================
Rag_Gib

Split a body into fragments and throw them apart from the hit.  At death
the head fragment stands in for QuakeC's head (headmodel) and lasts while
it does; a head with no part of its own is cut away instead, and QuakeC's
own is seen.  Every other fragment goes after 10 to 20 seconds.
================
*/
static void Rag_Gib (ragdoll_t *r, raghit_t *hit, qboolean deathgib, char *headmodel)
{
	const rprofile_t	*p = r->profile;
	int			neighbours[RAG_MAXPARTS], core[RAG_MAXPARTS], stack[RAG_MAXPARTS];
	int			i, j, k, t, a, b, sp, frag, count[RAG_MAXPARTS], best, headfrag;
	vec3_t		fragcentre[RAG_MAXPARTS], bodycentre, v, pos, d, outward, away, spin, lin, ang;
	float		q[4], dmg, scatter, x;
	int			fragparts[RAG_MAXPARTS];
	static byte	headcut[MAX_RAGVERTS];

	// the mesh this body was built from (a burst comes long after)
	{
		aliashdr_t	*hdr = (aliashdr_t *)Mod_Extradata (r->model);

		rb.tris = (mtriangle_t *)((byte *)hdr + hdr->srctris);
		rb.numtris = hdr->numtris;
		rb.verts = r->verts;
		rb.numverts = r->numverts;
	}

	memset (neighbours, 0, sizeof(neighbours));
	for (i=0 ; i<p->numjoints ; i++)
	{
		neighbours[p->joints[i].distal]++;
		neighbours[p->joints[i].proximal]++;
	}
	memset (core, 0, sizeof(core));
	core[p->gibcore] = 1;
	for (i=0 ; i<p->numjoints ; i++)
	{
		a = p->joints[i].distal;
		b = p->joints[i].proximal;
		if (a == p->gibcore && neighbours[b] >= 3)
			core[b] = 1;
		if (b == p->gibcore && neighbours[a] >= 3)
			core[a] = 1;
	}

	// fragment 0 is the core; each chain off it is another
	for (i=0 ; i<r->numparts ; i++)
		r->partfrag[i] = core[i] ? 0 : 255;
	r->numfrags = 1;
	for (i=0 ; i<r->numparts ; i++)
	{
		if (r->partfrag[i] != 255)
			continue;
		frag = r->numfrags++;
		sp = 0;
		stack[sp++] = i;
		r->partfrag[i] = frag;
		while (sp)
		{
			k = stack[--sp];
			for (j=0 ; j<p->numjoints ; j++)
			{
				a = p->joints[j].distal;
				b = p->joints[j].proximal;
				if (a == k && r->partfrag[b] == 255)
				{
					r->partfrag[b] = frag;
					stack[sp++] = b;
				}
				else if (b == k && r->partfrag[a] == 255)
				{
					r->partfrag[a] = frag;
					stack[sp++] = a;
				}
			}
		}
	}

	// joints between fragments let go
	for (i=0 ; i<p->numjoints ; i++)
		if (r->partfrag[p->joints[i].distal] != r->partfrag[p->joints[i].proximal])
		{
			PHYS_DestroyConstraint (r->joint[i]);
			r->joint[i] = -1;
		}

	// a head that's no part of its own is cut from the root, to be hidden
	// as QuakeC throws its own: what's within that head's size of its top
	headfrag = -1;
	if (deathgib && p->head < 0 && p->headtop >= 0 && p->headtop < r->numverts && headmodel && headmodel[0]
		&& r->numfrags < RAG_MAXPARTS)
	{
		model_t		*thrown = Mod_ForName (headmodel, false);
		aliashdr_t	*hhdr;
		float		size = 0;

		if (thrown && thrown->type == mod_alias)
		{
			hhdr = (aliashdr_t *)Mod_Extradata (thrown);
			for (j=0 ; j<3 ; j++)
				size = max (size, hhdr->scale[j] * (hhdr->frames[0].bboxmax.v[j] - hhdr->frames[0].bboxmin.v[j]) * 0.5f);
		}
		if (size > 0)
		{
			headfrag = r->numfrags++;
			for (i=0 ; i<r->numverts ; i++)
			{
				VectorSubtract (r->verts[i], r->verts[p->headtop], d);
				headcut[i] = r->influence[i].part[0] == p->trunk && DotProduct (d, d) <= size * size;
			}
		}
	}

	// each triangle goes with most of its corners
	for (t=0 ; t<rb.numtris ; t++)
	{
		int	fr[3], pt[3];

		for (j=0 ; j<3 ; j++)
		{
			pt[j] = r->influence[rb.tris[t].vertindex[j]].part[0];
			fr[j] = headfrag >= 0 && headcut[rb.tris[t].vertindex[j]] ? headfrag : r->partfrag[pt[j]];
		}
		if (fr[0] == fr[1] || fr[0] == fr[2])
			frag = fr[0];
		else if (fr[1] == fr[2])
			frag = fr[1];
		else
			frag = min (fr[0], min (fr[1], fr[2]));
		r->trifrag[t] = frag;
		memset (count, 0, sizeof(count));
		best = -1;
		for (j=0 ; j<3 ; j++)
			if (fr[j] == frag && (best < 0 || ++count[pt[j]] > count[best]))
				best = pt[j];
		r->tripart[t] = best;
	}
	BuildCaps (r);

	// throw the fragments apart
	dmg = hit->known ? hit->damage : 0;
	scatter = 1 + 0.6f * Clamp (dmg / 180, 0, 1);
	VectorClear (bodycentre);
	for (i=0 ; i<r->numparts ; i++)
	{
		PHYS_GetTransform (r->body[i], pos, q);
		VectorAdd (bodycentre, pos, bodycentre);
	}
	VectorScale (bodycentre, 1.0f / r->numparts, bodycentre);

	Con_DPrintf ("ragdoll: gibbed into %i fragments%s\n", r->numfrags,
		InWater (bodycentre) ? " underwater" : "");
	r->gibtime = cl.time;
	if (InWater (bodycentre) && !q3n_active)
		R_WaterGibBubbles (bodycentre);
	for (frag=0 ; frag<r->numfrags ; frag++)
	{
		VectorClear (fragcentre[frag]);
		VectorClear (v);
		fragparts[frag] = 0;
		for (i=0 ; i<r->numparts ; i++)
			if (r->partfrag[i] == frag)
			{
				PHYS_GetTransform (r->body[i], pos, q);
				VectorAdd (fragcentre[frag], pos, fragcentre[frag]);
				PHYS_GetVelocity (r->body[i], lin, ang);
				VectorAdd (v, lin, v);
				fragparts[frag]++;
			}
		if (!fragparts[frag])
			continue;
		VectorScale (fragcentre[frag], 1.0f / fragparts[frag], fragcentre[frag]);
		VectorScale (v, 1.0f / fragparts[frag], v);

		// a third of its own motion, then scattered out and up
		x = sqrtf (v[0]*v[0] + v[1]*v[1]);
		if (x > 240)
		{
			v[0] *= 240 / x;
			v[1] *= 240 / x;
		}
		v[0] *= 0.35f;
		v[1] *= 0.35f;
		v[2] = Clamp (0.35f * v[2], -45, 140);
		VectorSubtract (fragcentre[frag], bodycentre, outward);
		if (VectorNormalize (outward) < 1e-3f)
			VectorSet (outward, 0, 0, 1);
		VectorMA (v, scatter * RandomRange (65, 110), outward, v);
		v[2] += scatter * RandomRange (200, 300);
		if (hit->known)
			VectorSubtract (fragcentre[frag], hit->point, away);
		else
			VectorCopy (outward, away);
		away[2] = 0;
		if (VectorNormalize (away) > 1e-3f)
			VectorMA (v, 30, away, v);

		VectorSet (spin, RandomRange (-8, 8), RandomRange (-8, 8), RandomRange (-8, 8));
		if (InWater (fragcentre[frag]))
		{
			VectorScale (v, 0.6f, v);
			v[2] *= 0.5f;
			VectorScale (spin, 0.5f, spin);
		}
		for (i=0 ; i<r->numparts ; i++)
			if (r->partfrag[i] == frag)
			{
				PHYS_GetTransform (r->body[i], pos, q);
				VectorSubtract (pos, fragcentre[frag], d);
				CrossProduct (spin, d, lin);
				VectorAdd (lin, v, lin);
				PHYS_SetVelocity (r->body[i], lin, spin);
				PHYS_SetRestitution (r->body[i], 0.1f);
			}
		r->fragexpire[frag] = cl.time + RandomRange (10, 20);
		VectorCopy (v, r->fragvel[frag]);
		r->fragstill[frag] = 0;
		r->fragpooled[frag] = false;
	}
	if (deathgib && p->head >= 0)
		r->fragexpire[r->partfrag[p->head]] = 0;	// QuakeC throws a head of its own
	if (headfrag >= 0)
	{
		r->fragexpire[headfrag] = -1;		// gone with QuakeC's head
		r->headapart = true;
	}

	r->gibbed = true;
	r->gentle = false;
	r->resting = false;
	r->quiettime = 0;
}

/*
================
Rag_Start

Turn the entity's last shown pose into a body.  False leaves Quake's own
death frames to play.
================
*/
// Quake II's and III's bodies are pieces, which their animations slide on each other (SteerJoints)
static qboolean Slides (const model_t *model)
{
	return Q2_NAME (model->name) || IS_QUAKE3 (model->name);
}

// Their players, of all of those
static qboolean PlayerBody (const model_t *model)
{
	return !strncmp (model->name, Q2_BODIES, sizeof(Q2_BODIES)-1) || IS_QUAKE3 (model->name);
}

/*
================
BuildRig

Boxes and joints for the pose in r->verts.  A body may be raised out of
the floor (lift); a living one stands where it is.
================
*/
static qboolean BuildRig (ragdoll_t *r, model_t *model, aliashdr_t *hdr, const rprofile_t *profile,
	int entnum, qboolean lift)
{
	float		m[3][3], q[4], volume;
	vec3_t		raise, p;
	int			i, step, best, in, inpart, bestin, last = 0, bodyjoint[RAG_MAXPARTS];
	physpart_t	parts[RAG_MAXPARTS];

	rb.profile = profile;
	rb.hdr = hdr;
	rb.numverts = hdr->numverts;
	rb.numtris = hdr->numtris;
	rb.tris = (mtriangle_t *)((byte *)hdr + hdr->srctris);
	rb.verts = r->verts;
	BuildEdges ();
	if (!LabelVertices ())
	{
		Con_DPrintf ("ragdoll: %s not made, its vertices not all in parts\n", model->name);
		return false;
	}
	for (i=0 ; i<profile->numparts ; i++)
		FitBox (i);

	// a body sunk into the floor is raised a unit at a time, up to four,
	// mesh and boxes together, as little as leaves the fewest parts in the
	// world.  A limb the animation put through a wall (a claw, a head
	// against a lift's shaft) is left there for its joint to draw out, the
	// world being in the physics without its back faces; it may catch a
	// moment on the way.  Only with its root in the world is there no body
	VectorClear (raise);
	best = -1;
	bestin = profile->numparts + 1;
	for (step=0 ; step<=(lift ? 4 : 0) && bestin ; step++)
	{
		for (in=0, inpart=-1, i=0 ; i<profile->numparts ; i++)
		{
			VectorCopy (rb.center[i], p);
			p[2] += step;
			if (!PointSolid (p))
				continue;
			in += i == profile->trunk ? profile->numparts + 1 : 1;
			inpart = i;
		}
		if (in < bestin)
		{
			bestin = in;
			best = step;
			last = inpart;
		}
	}
	if (lift && bestin > profile->numparts)
	{
		Con_DPrintf ("ragdoll: %s not made, its root in the world at %.0f %.0f %.0f\n", model->name,
			rb.center[profile->trunk][0], rb.center[profile->trunk][1], rb.center[profile->trunk][2]);
		return false;
	}
	if (lift && bestin)
		Con_DPrintf ("ragdoll: %s made through the world, %i of its parts (part %i at %.0f %.0f %.0f)\n",
			model->name, bestin, last, rb.center[last][0], rb.center[last][1], rb.center[last][2]);
	raise[2] = best;
	for (i=0 ; i<profile->numparts ; i++)
		VectorAdd (rb.center[i], raise, rb.center[i]);
	for (i=0 ; i<hdr->numverts ; i++)
		VectorAdd (r->verts[i], raise, r->verts[i]);

	{
		trivertx_t	*src = (trivertx_t *)((byte *)hdr + hdr->srcverts);
		int			list[MAX_RAGVERTS], n, v, k;

		for (v=0 ; v<hdr->numverts ; v++)
			for (k=0 ; k<3 ; k++)
				rb.firstpose[v][k] = src[v].v[k] * hdr->scale[k] + hdr->scale_origin[k];
		for (i=0 ; i<profile->numparts ; i++)
		{
			for (n=0, v=0 ; v<hdr->numverts ; v++)
				if (rb.label[v] == i)
					list[n++] = v;
			Rag_FitRigid (rb.firstpose, r->verts, list, n, rb.refrot[i], rb.refc0[i], rb.refcC[i]);
		}
	}

	r->active = true;
	r->entnum = entnum;
	Q_strncpy (r->ownermodel, model->name, MAX_QPATH - 1);
	r->model = model;
	r->numtris = rb.numtris;
	r->profile = profile;
	r->numparts = profile->numparts;
	r->numverts = rb.numverts;
	r->starttime = cl.time;

	// one jointed body: the parts weighed by their size, the body as a
	// whole always the same, Jolt evening them out along each chain
	volume = 0;
	for (i=0 ; i<r->numparts ; i++)
		volume += rb.half[i][0] * rb.half[i][1] * rb.half[i][2];
	for (i=0 ; i<r->numparts ; i++)
	{
		BoxMatrix (i, m);
		MatToQuat (m, q);
		VectorCopy (rb.center[i], parts[i].center);
		memcpy (parts[i].quat, q, sizeof(q));
		VectorCopy (rb.half[i], parts[i].half);
		parts[i].mass = PART_MASS * r->numparts * rb.half[i][0] * rb.half[i][1] * rb.half[i][2] / volume;
		parts[i].parent = -1;
		VectorCopy (rb.half[i], r->half[i]);
		VectorCopy (rb.center[i], r->startpos[i]);
		memcpy (r->startrot[i], m, sizeof(m));
	}
	for (i=0 ; i<profile->numjoints ; i++)
	{
		physpart_t	*distal = &parts[profile->joints[i].distal];

		MakeJoint (&profile->joints[i], distal);
		VectorCopy (distal->anchor, r->anchor[profile->joints[i].distal]);
		if (!lift && Slides (model) && distal->hinge)
		{	// its elbows turn aside of any one axis too: alive, they give that way as far as they're taken
			distal->hinge = 0;
			distal->twistlo = distal->lo;
			distal->twisthi = distal->hi;
			distal->normalcone = distal->planecone = 0.1f;
		}
	}
	if (!PHYS_CreateRig (r->numparts, parts, PART_DAMPING, PART_DAMPING, !lift, r->body, bodyjoint))
	{
		Con_DPrintf ("ragdoll: %s not made, no room in the physics\n", model->name);
		r->active = false;
		return false;
	}
	for (i=0 ; i<profile->numjoints ; i++)
		r->joint[r->numjoints++] = bodyjoint[profile->joints[i].distal];
	SeamInfluences (r);
	return true;
}

/*
================
ShownPose

The poses an entity was last drawn blending, if it was drawn just now
================
*/
static qboolean ShownPose (const entity_t *ent, model_t *model, int *pose0, int *pose1, float *blend)
{
	if (ent->q2draw & Q2DRAW_NATIVE && ent->model == model)
	{	// its game has the time of both (R_AliasLerp); it was shown just now, or there'd be none (CL_Q2NShown)
		aliashdr_t	*hdr = (aliashdr_t *)Mod_Extradata (model);

		if (ent->frame < 0 || ent->frame >= hdr->numframes || ent->q2from < 0 || ent->q2from >= hdr->numframes)
			return false;
		*pose0 = hdr->frames[ent->q2from].firstpose;
		*pose1 = hdr->frames[ent->frame].firstpose;
		*blend = 1 - ent->q2back;
		return true;
	}
	if (ent->model != model || ent->lerpmodel != model || cl.time - ent->lerpseen > 0.1)
		return false;
	if (ent->walking || ent->stopping)
	{
		*pose0 = ent->walkpose[0];
		*pose1 = ent->walkpose[1];
		*blend = ent->walkblend;
		return true;
	}
	*pose0 = ent->lerppose[0];
	*pose1 = ent->lerppose[1];
	*blend = R_AliasBlend ((entity_t *)ent);
	return true;
}

static void LiveDrawVerts (ragdoll_t *r, vec3_t *out);
static qboolean LiveHand (ragdoll_t *r, vec3_t *drawn, float place[3][4]);

// The entity as it's drawn now, by the number its game has for it: NULL if it isn't
static entity_t *ShownEntity (int entnum)
{
	entity_t	*ent;

	if (q2n_active)
		return CL_Q2NShown (entnum);
	if (q3n_active)
		return Q3N_Shown (entnum);
	if (entnum <= 0 || entnum >= MAX_EDICTS)
		return NULL;
	ent = &cl_entities[entnum];
	return ent->model && ent->msgtime == cl.mtime[0] ? ent : NULL;
}

int Rag_NumberOf (const entity_t *e)
{
	return e >= cl_entities && e < cl_entities + MAX_EDICTS ? e - cl_entities : CL_Q2NNumber (e);
}

/*
================
ProfileFor

The rig worked out from the model's own frames (gl_autorig.c)
================
*/
static const rprofile_t *ProfileFor (model_t *model, aliashdr_t *hdr)
{
	return AR_Profile (model, hdr);
}

// What stands and moves on its rig the whole time it lives: in Quake II's own
// game, only its own, as how Quake's players move is read from Quake's game
static qboolean RigsLiving (model_t *model)
{
	return !q2n_active || Slides (model);
}

/*
================
Rag_Carried

Which of a model's vertices are something it carries rather than its
body (a byte each, 1 carried): the weapons its rig drops and its muzzle
flash, and the gun of a model holding weapons (gl_held.c)
================
*/
void Rag_Carried (model_t *model, byte *out)
{
	aliashdr_t	*hdr = (aliashdr_t *)Mod_Extradata (model);
	const rprofile_t	*p = ProfileFor (model, hdr);
	const byte	*vp = R_HeldParts (model);
	int			i, v;

	memset (out, 0, hdr->numverts);
	if (vp)
		for (v=0 ; v<hdr->numverts ; v++)
			out[v] = vp[v] != HP_BODY;
	for (i=0 ; p && i<p->numattachments ; i++)
		if (p->attachments[i].drops || p->attachments[i].flash)
			for (v=p->attachments[i].first ; v<p->attachments[i].first + p->attachments[i].count && v<hdr->numverts ; v++)
				out[v] = 1;
}

/*
================
SetupQ3Gun

What Quake III's player held falls as a box its size
================
*/
static void SetupQ3Gun (ragdoll_t *r, int weapon, const q3place_t *hand)
{
	ragweapon_t	*w = &r->weapons[0];
	vec3_t		d;
	float		dist, bestd = 1e30f;
	int			i, k, v;

	for (i=0 ; i<3 ; i++)
	{
		for (k=0 ; k<3 ; k++)
			r->heldplace[i][k] = hand->axis[k][i];
		r->heldplace[i][3] = hand->origin[i];
	}
	memset (w, 0, sizeof(*w));
	if (!R_Q3GunBox (weapon, r->heldplace, w->startpos, w->startrot, w->half))
		return;
	for (v=0 ; v<r->numverts ; v++)
	{	// the part that's nearest has it
		VectorSubtract (r->verts[v], hand->origin, d);
		dist = DotProduct (d, d);
		if (dist < bestd)
		{
			bestd = dist;
			w->hand = rb.follow[v];
		}
	}
	w->body = -1;
	w->release = cl.time + RandomRange (0.12f, 0.6f);
	r->q3gun = weapon;
	r->heldweapon = 0;
	r->numweapons = 1;
}

// What an entity's model falls as: itself, but for Quake III's player, which is
// three models and not one.  NULL if it can't
static model_t *BodyModel (model_t *shown)
{
	if (shown && shown->type == mod_quake3)
		return !strncmp (shown->name, Q3_BODIES, sizeof(Q3_BODIES)-1) ? R_Q3RagModel () : NULL;
	return shown && shown->type == mod_alias ? shown : NULL;
}

static ragdoll_t *Rag_Start (ragevent_t *ev)
{
	static vec3_t	livepose[MAX_RAGVERTS];
	int			entnum = ev->ent;
	model_t		*model = BodyModel (ev->model);
	raghit_t	*hit = &ev->hit;
	entity_t	posed;
	const entity_t	*shown;
	aliashdr_t	*hdr;
	const rprofile_t	*profile;
	ragdoll_t	*r;
	float		blend;
	vec3_t		d, lin, ang, livelin[RAG_MAXPARTS], liveang[RAG_MAXPARTS];
	int			i, pose0, pose1, frame;
	qboolean	fromlive = false, carrystride = false;
	vec3_t		stride[RAG_MAXPARTS], mean;
	q3place_t	hand;
	qboolean	quake3 = model && IS_QUAKE3 (model->name), holds = false;
	float		held[3][4];

	if (!model)
		return NULL;
	hdr = (aliashdr_t *)Mod_Extradata (model);
	profile = ProfileFor (model, hdr);
	if (!profile || hdr->numverts > MAX_RAGVERTS || hdr->numtris > MAX_RAGTRIS)
		return NULL;

	r = Rag_ForEntity (entnum);
	if (r && r->live && r->model == model)
	{
		// dying on its rig: the body goes on from it, as shown, and moving
		// as far as it had moved off the animation; the animation's own
		// motion is the entity's, which the launch gives it
		LiveDrawVerts (r, livepose);
		if (quake3 && (holds = LiveHand (r, livepose, held)))
			for (i=0 ; i<3 ; i++)
			{
				hand.origin[i] = held[i][3];
				for (pose0=0 ; pose0<3 ; pose0++)
					hand.axis[pose0][i] = held[i][pose0];
			}
		carrystride = r->balance.legs && r->driven && ENHANCED (cl_playerinertia) && ENHANCED (r_lerpmodels);
		for (i=0 ; i<r->numparts ; i++)
		{
			PHYS_GetVelocity (r->body[i], livelin[i], liveang[i]);
			VectorSubtract (livelin[i], r->animlin[i], livelin[i]);
			VectorSubtract (liveang[i], r->animang[i], liveang[i]);
			if (carrystride)
			{
				// A flinch can leave a limb chasing an animation target at
				// death. Bound that residual before adding stride and Launch.
				float speed = Length (livelin[i]), spin = Length (liveang[i]);
				if (speed > 160)
					VectorScale (livelin[i], 160 / speed, livelin[i]);
				if (spin > 9)
					VectorScale (liveang[i], 9 / spin, liveang[i]);
				VectorSubtract (r->animlin[i], r->animlin[profile->gibcore], stride[i]);
				VectorScale (stride[i], 0.45f * min (1, 160 / max (1, Length (stride[i]))), stride[i]);
			}
		}
		fromlive = true;
	}
	if (r)
		Rag_Remove (r);		// died again before the old one went, or a rig hands over
	r = Rag_Slot (false);
	if (!r)
	{
		Con_DPrintf ("ragdoll: %s not made, no slot free\n", model->name);
		return NULL;
	}
	memset (r, 0, sizeof(*r));		// inactive until it's built

	// from its rig, unless the hit has it where a body can't start, in a
	// floor; the animation isn't
	if (fromlive)
	{
		memcpy (r->verts, livepose, hdr->numverts * sizeof(vec3_t));
		fromlive = BuildRig (r, model, hdr, profile, entnum, true);
		if (fromlive && holds)
		{
			VectorSubtract (r->verts[0], livepose[0], d);		// raised out of the floor
			VectorAdd (hand.origin, d, hand.origin);
		}
		if (!fromlive)
		{
			carrystride = false;
			memset (r, 0, sizeof(*r));
		}
	}
	if (!fromlive)
	{
		// the body takes over from what's on screen, which smooth
		// animation shows a little behind the server; failing that, from
		// the server
		memset (&posed, 0, sizeof(posed));
		shown = q2n_active || q3n_active ? ShownEntity (entnum) : entnum > 0 && entnum < MAX_EDICTS ? &cl_entities[entnum] : NULL;
		if (shown)
			VectorSubtract (shown->origin, ev->origin, d);
		if (quake3)
		{
			vec3_t	raised;

			if (shown && shown->model && (shown->model->type == mod_quake3 || q3n_active) && Length (d) < 64)
				holds = R_Q3RagPose (entnum, shown->origin, shown->angles, ev->frame, r->verts, &hand);
			else
				holds = R_Q3RagPose (0, ev->origin, ev->angles, ev->frame, r->verts, &hand);
			VectorCopy (r->verts[0], raised);
			if (!BuildRig (r, model, hdr, profile, entnum, true))
				return NULL;
			VectorSubtract (r->verts[0], raised, raised);
			VectorAdd (hand.origin, raised, hand.origin);
		}
		else if (shown && Length (d) < 64 && ShownPose (shown, model, &pose0, &pose1, &blend))
		{
			VectorCopy (shown->origin, posed.origin);
			VectorCopy (shown->angles, posed.angles);
		}
		else
		{
			VectorCopy (ev->origin, posed.origin);
			VectorCopy (ev->angles, posed.angles);
			frame = ev->frame;
			if (frame >= hdr->numframes || frame < 0)
				frame = 0;
			pose0 = pose1 = hdr->frames[frame].firstpose;
			blend = 0;
		}
		if (!quake3)
		{
			CapturePose (&posed, hdr, pose0, pose1, blend, r->verts);
			if (!BuildRig (r, model, hdr, profile, entnum, true))
				return NULL;
		}
	}

	Q_strncpy (r->ownermodel, ev->ownermodel, MAX_QPATH - 1);
	r->skinnum = quake3 ? 0 : ev->skinnum;
	r->playerslot = (entnum >= 1 && entnum <= cl.maxclients && ev->colormapped && !Q2_NAME (model->name) && !quake3) ? entnum - 1 : -1;
	r->wounds = q3n_active ? 0 : R_WoundsTake (entnum, model);
	SetupWeapons (r);
	SetupHeld (r, entnum);
	if (holds && !q3n_active)			// (its own game throws the gun, to be picked up)
		SetupQ3Gun (r, atoi (ev->model->name + sizeof(Q3_BODIES)-1), &hand);
	for (i=0 ; i<r->numparts ; i++)
		r->lastgravity[i] = 1;
	r->swims = ev->swims;
	if (r->swims)
	{
		vec3_t	left = {0, 1, 0}, n;

		// the model's own left, as the trunk has turned it
		MatVec (rb.refrot[profile->trunk], left, n);
		VectorNormalize (n);
		r->sidenormal[0] = DotProduct (n, rb.axes[profile->trunk][0]);
		r->sidenormal[1] = DotProduct (n, rb.axes[profile->trunk][1]);
		r->sidenormal[2] = DotProduct (n, rb.axes[profile->trunk][2]);
	}
	Launch (r, ev->velocity, hit);
	if (carrystride)
	{
		// Remove the center-of-mass motion of the stride. Launch
		// already supplies the body's travel and the killing blow.
		float total = 0;
		VectorClear (mean);
		for (i=0 ; i<r->numparts ; i++)
		{
			float mass = PHYS_GetMass (r->body[i]);
			total += mass;
			VectorMA (mean, mass, stride[i], mean);
		}
		if (total > 0)
			VectorScale (mean, 1 / total, mean);
		for (i=0 ; i<r->numparts ; i++)
		{
			VectorSubtract (stride[i], mean, stride[i]);
			VectorAdd (livelin[i], stride[i], livelin[i]);
		}
	}
	if (fromlive)
		for (i=0 ; i<r->numparts ; i++)
		{
			PHYS_GetVelocity (r->body[i], lin, ang);
			VectorAdd (lin, livelin[i], lin);
			VectorAdd (ang, liveang[i], ang);
			PHYS_SetVelocity (r->body[i], lin, ang);
		}
	Con_DPrintf ("ragdoll: %s, %i parts, %i joints, %i weapons%s%s\n", r->profile->model, r->numparts,
		r->numjoints, r->numweapons, hit->known ? "" : ", no hit", fromlive ? ", from its rig" : "");
	return r;
}

static void Rag_Events (void)
{
	ragevent_t	*ev;
	ragdoll_t	*r;
	int			i, j;
	qboolean	gibbed;

	for (i=0 ; i<numevents ; i++)
	{
		ev = &events[i];
		switch (ev->type)
		{
		case REV_DEATH:
			// a gib in the same frame starts from this pose instead
			gibbed = false;
			for (j=i+1 ; j<numevents ; j++)
				if (events[j].type == REV_GIB && events[j].ent == ev->ent)
					gibbed = true;
			if (!gibbed)
				Rag_Start (ev);
			break;

		case REV_GIB:
			// gibbed as it died: its last pose comes apart
			for (j=i-1 ; j>=0 ; j--)
				if (events[j].type == REV_DEATH && events[j].ent == ev->ent)
					break;
			if (j >= 0)
			{
				r = Rag_Start (&events[j]);
				if (r)
				{
					Rag_Gib (r, &events[j].hit, true, ev->headmodel);
					Q_strncpy (r->ownermodel, ev->headmodel, MAX_QPATH - 1);
				}
				break;
			}
			// a body already down is burst
			r = Rag_ForEntity (ev->ent);
			if (r && !r->gibbed && !r->live)
			{
				Rag_Gib (r, &lasthit[ev->ent], false, NULL);
				Q_strncpy (r->ownermodel, ev->headmodel, MAX_QPATH - 1);
			}
			break;

		case REV_BODYQUE:
			// the body left there before is taken for this one: the old
			// one owns nothing now, and lies on for its time
			r = Rag_ForEntity (ev->ent2);
			if (r && !r->live && ev->ent2 != ev->ent)
				Rag_Release (r);
			r = Rag_ForEntity (ev->ent);
			if (r && !r->live)
				r->entnum = ev->ent2;
			break;

		case REV_RESPAWN:
			r = Rag_ForEntity (ev->ent);
			if (r && r->live)
				Rag_Remove (r);
			else if (r)
				Rag_Release (r);
			break;

		case REV_BLAST:
			if (cl_corpsedamage.value)
				Rag_Blast (ev->start, ev->damage);
			break;

		case REV_SHOT:
			Rag_Shot (ev->start, ev->end, ev->damage, ev->wound, false);
			break;

		case REV_HIT:
			// one it dies of is the death's
			for (j=i+1 ; j<numevents ; j++)
				if ((events[j].type == REV_DEATH || events[j].type == REV_GIB) && events[j].ent == ev->ent)
					break;
			if (j < numevents || !ENHANCED (cl_hitreactions))
				break;
			r = Rag_ForEntity (ev->ent);
			if (!r)
				r = Rag_StartLive (ev->ent);
			if (r && r->live)
				LiveHit (r, &ev->hit, ev->damage);
			break;
		}
	}
	numevents = 0;
}

/*
================
Rag_ProcessEvents

Between the server frame and the client's update (host.c)
================
*/
void Rag_ProcessEvents (void)
{
	if (!numevents)
		return;
	if (!ENHANCED (cl_ragdolls) || cls.state != ca_connected || !cl.worldmodel)
	{
		numevents = 0;
		return;
	}
	Rag_Events ();
}

/*
================
Rag_CheckOwners

A ragdoll lasts as long as the QuakeC corpse it stands in for
================
*/
static void Rag_CheckOwners (void)
{
	ragdoll_t	*r;
	edict_t		*e;
	int			i, j;

	if (!sv.active && !q3n_active)
		return;
	for (i=0 ; i<MAX_RAGDOLLS ; i++)
	{
		r = &ragdolls[i];
		if (r->active && r->entnum < 0 && r->ownerless && cl.time >= r->ownerless)
			Rag_Clear (r);
		// one gibbed apart from its head is gone with its last fragment
		if (r->active && r->headapart)
		{
			for (j=0 ; j<r->numfrags && r->fragexpire[j] < 0 ; j++)
				;
			if (j == r->numfrags)
				Rag_Clear (r);
		}
		if (!r->active || r->entnum < 0 || r->live || q3n_active)		// (Quake III's game says when)
			continue;
		if (q2n_active)
		{	// till its player lives again, a medic raises it or its game takes it away
			if (!Q2N_Dead (r->entnum))
				Rag_Release (r);
			continue;
		}
		if (r->entnum >= sv.num_edicts)
		{
			Rag_Release (r);
			continue;
		}
		e = EDICT_NUM (r->entnum);
		if (e->free || strcmp (PR_GetString (e->v.model), r->ownermodel))
			Rag_Release (r);
	}
}

/*
=============================================================================

CORPSE DAMAGE

Shots shove the part they hit; a blast pushes a body away, and one strong
enough where the body lies (damage less half the distance, 90 or more)
bursts it. Underwater, blast damage accumulates and a rocket crossing
the body can burst it even if the rocket explodes further away.

=============================================================================
*/

/*
================
RayPart

Where a segment first enters any part box of a body, as a fraction
================
*/
static float RayPart (ragdoll_t *r, vec3_t start, vec3_t end, int *partout, float margin)
{
	float	q[4], m[3][3], s[3], d[3], tmin, tmax, t1, t2, best = 2, x;
	vec3_t	pos, delta, dir;
	int		i, k;

	VectorSubtract (end, start, dir);
	for (i=0 ; i<r->numparts ; i++)
	{
		if (r->body[i] < 0)
			continue;
		PHYS_GetTransform (r->body[i], pos, q);
		QuatToMat (q, m);
		VectorSubtract (start, pos, delta);
		for (k=0 ; k<3 ; k++)
		{
			// into the box's frame: its axes are the columns of m
			s[k] = m[0][k]*delta[0] + m[1][k]*delta[1] + m[2][k]*delta[2];
			d[k] = m[0][k]*dir[0] + m[1][k]*dir[1] + m[2][k]*dir[2];
		}
		tmin = 0;
		tmax = 1;
		for (k=0 ; k<3 ; k++)
		{
			float extent = r->half[i][k] + margin;
			if (fabs (d[k]) < 1e-6f)
			{
				if (s[k] < -extent || s[k] > extent)
					break;
				continue;
			}
			t1 = (-extent - s[k]) / d[k];
			t2 = (extent - s[k]) / d[k];
			if (t1 > t2)
			{
				x = t1;
				t1 = t2;
				t2 = x;
			}
			tmin = max (tmin, t1);
			tmax = min (tmax, t2);
			if (tmin > tmax)
				break;
		}
		if (k == 3 && tmin < best)
		{
			best = tmin;
			*partout = i;
		}
	}
	return best;
}

static void WakeBody (ragdoll_t *r)
{
	int		i;

	for (i=0 ; i<r->numparts ; i++)
		if (r->body[i] >= 0)
			PHYS_Wake (r->body[i]);
	r->resting = false;
	r->quiettime = 0;
	r->gentle = false;
}

static qboolean BreaksCorpse (ragdoll_t *r, qboolean underwater, qboolean rocket, float points)
{
	if (r->gibbed)
		return false;
	if (underwater)
	{
		r->waterdamage += points;
		return rocket || r->waterdamage >= 90;
	}
	return !rocket && points >= 90;
}

static void BurstCorpse (ragdoll_t *r, vec3_t origin, vec3_t point, vec3_t dir, float damage)
{
	raghit_t hit = {0};

	hit.known = true;
	hit.damage = damage;
	VectorCopy (origin, hit.point);
	VectorCopy (dir, hit.dir);
	WakeBody (r);
	Rag_Gib (r, &hit, false, NULL);
	if (q3n_active)
	{
		Q3N_Sign (Q3S_BURST, point, dir, 1);
		return;
	}
	S_StartSound (-1, 0, S_PrecacheSound ("player/udeath.wav"), point, 1, 1);
	R_RunParticleEffect (point, dir, 73, 64);
	R_WaterBloodBurst (point, 120);
}

static void Rag_Shot (vec3_t start, vec3_t end, float damage, woundkind_t kind, qboolean rocket)
{
	ragdoll_t	*r, *hitbody = NULL;
	float		f, best = 2, dv;
	vec3_t		dir, point, impulse;
	int			i, part, hitpart = -1;

	for (i=0 ; i<MAX_RAGDOLLS ; i++)
	{
		r = &ragdolls[i];
		if (!r->active || r->live)		// the living get theirs from T_Damage
			continue;
		f = RayPart (r, start, end, &part, 0);
		if (f < best)
		{
			best = f;
			hitbody = r;
			hitpart = part;
		}
	}
	if (!hitbody)
		return;

	VectorSubtract (end, start, dir);
	VectorNormalize (dir);
	VectorSubtract (end, start, point);
	VectorMA (start, best, point, point);
	if (rocket && BreaksCorpse (hitbody, InWater (point), true, damage))
	{
		WoundBody (hitbody, start, end, point, WOUND_SCORCH, damage);
		BurstCorpse (hitbody, start, point, dir, damage);
		return;
	}
	dv = min (damage * 8, 1200);
	VectorScale (dir, PART_MASS * dv, impulse);
	WakeBody (hitbody);
	PHYS_AddImpulse (hitbody->body[hitpart], impulse, point);
	WoundBody (hitbody, start, end, point, kind, damage);
	hitbody->bleedtime = cl.time;
	Con_DPrintf ("ragdoll: shot part %i for %.0f\n", hitpart, damage);
	if (q3n_active)
		Q3N_Sign (Q3S_BLOOD, point, dir, damage);
	else
		R_RunParticleEffect (point, dir, 73, (int)Clamp (2 * damage, 4, 64));
}

static qboolean ClearLine (vec3_t a, vec3_t b)
{
	trace_t	trace;

	memset (&trace, 0, sizeof(trace));
	trace.fraction = 1;
	trace.allsolid = true;
	VectorCopy (b, trace.endpos);
	CL_TraceWorld (a, b, &trace);
	return trace.fraction == 1;
}

static void Rag_Blast (vec3_t origin, float damage)
{
	ragdoll_t	*r;
	vec3_t		centre, pos, d, impulse;
	float		q[4], points, dist;
	int			i, k, n;

	for (i=0 ; i<MAX_RAGDOLLS ; i++)
	{
		r = &ragdolls[i];
		if (!r->active || r->live)
			continue;

		VectorClear (centre);
		n = 0;
		for (k=0 ; k<r->numparts ; k++)
			if (r->body[k] >= 0)
			{
				PHYS_GetTransform (r->body[k], pos, q);
				VectorAdd (centre, pos, centre);
				n++;
			}
		if (!n)
			continue;
		VectorScale (centre, 1.0f / n, centre);
		VectorSubtract (centre, origin, d);
		dist = VectorNormalize (d);
		points = damage - 0.5f * dist;
		if (points <= 0)
			continue;

		// walls shield a body
		if (!ClearLine (origin, centre))
			continue;

		if (BreaksCorpse (r, InWater (centre), false, points))
		{
			VectorMA (centre, 48, d, pos);
			WoundBody (r, origin, pos, centre, WOUND_SCORCH, points);
			BurstCorpse (r, origin, centre, d, damage);
			continue;
		}

		// otherwise each part is pushed by what reaches it, and it's
		// scorched on the side toward it
		WakeBody (r);
		VectorMA (centre, 48, d, pos);
		WoundBody (r, origin, pos, centre, WOUND_SCORCH, points);
		for (k=0 ; k<r->numparts ; k++)
		{
			if (r->body[k] < 0)
				continue;
			PHYS_GetTransform (r->body[k], pos, q);
			VectorSubtract (pos, origin, d);
			dist = VectorNormalize (d);
			points = damage - 0.5f * dist;
			if (points <= 0)
				continue;
			VectorScale (d, PART_MASS * points * 8 * cl_corpseblastpush.value, impulse);
			PHYS_AddImpulse (r->body[k], impulse, pos);
		}
	}
}

/*
================
Rag_Projectiles

Nails and the like pass through corpses in QuakeC; here they shove what
they cross on the way
================
*/
static struct
{
	model_t	*model;
	vec3_t	origin;
} projectiles[MAX_EDICTS];

static float ProjectileDamage (model_t *m)
{
	static char	*names[] = {"progs/spike.mdl", "progs/s_spike.mdl", "progs/w_spike.mdl",
		"progs/k_spike.mdl", "progs/missile.mdl", "progs/lavaball.mdl"};
	static float	damage[] = {9, 18, 9, 9, 40, 40};
	int		i;

	for (i=0 ; i<(int)(sizeof(names) / sizeof(names[0])) ; i++)
		if (!strcmp (m->name, names[i]))
			return damage[i];
	return 0;
}

static void Rag_Projectiles (void)
{
	edict_t	*e;
	model_t	*m;
	int		i;

	if (!sv.active || !cl_corpsedamage.value)
		return;
	for (i=1 ; i<sv.num_edicts && i<MAX_EDICTS ; i++)
	{
		e = EDICT_NUM (i);
		m = NULL;
		if (!e->free && e->v.modelindex > 0 && e->v.modelindex < MAX_MODELS)
			m = sv.models[(int)e->v.modelindex];
		// one that hasn't moved has crossed nothing: a body that comes to it
		// isn't hit by it
		if (m && m->type == mod_alias && projectiles[i].model == m && ProjectileDamage (m) > 0
			&& !VectorCompare (projectiles[i].origin, e->v.origin))
			Rag_Shot (projectiles[i].origin, e->v.origin, ProjectileDamage (m),
				!strcmp (m->name, "progs/spike.mdl") || !strcmp (m->name, "progs/s_spike.mdl") ? WOUND_NAIL : WOUND_BURN,
				!strcmp (m->name, "progs/missile.mdl"));
		projectiles[i].model = m;
		if (m)
			VectorCopy (e->v.origin, projectiles[i].origin);
	}
}

/*
=============================================================================

HIT REACTIONS

A living monster that's hit gets a rig of its own, built from the pose
shown.  Every frame each part is fitted to the animation shown, and each
is steered toward its fit at the speed the animation moves it, as firmly
as its tone allows; joint motors hold the parts' poses on each other.  At
full tone the rig is the animation.  The mesh is drawn as the animation,
carried by however far each part is from its fit, so a rig on its
animation draws exactly what the model would.

A hit shoves the part it lands on and takes away tone, most there and less
further along the body.  Without tone a part goes slack and feels gravity
(the core never entirely, so the body rocks and sags but stays where the
monster is); tone comes back over a fraction of a second, longer after
harder hits, and once the body is back on the animation the rig fades
out.  If the monster dies meanwhile, its ragdoll starts from the rig as
it is.

=============================================================================
*/

#define	LIVE_MOTOR_HZ		12.0f		// joint motors at full tone
#define	LIVE_MOTOR_DAMPING	0.7f
#define	LIVE_FOLLOW			20.0f		// part off its fit: the share made up per second
#define	LIVE_GRIP			60.0f		// how fast a part's speed takes the steering's
#define	LIVE_CORE_HOLD		0.2f		// the core's place is never steered less than this
#define	LIVE_FADE			0.15f		// seconds to fade back into the animation
#define	LIVE_MAX_TIME		3.0f		// after the last hit it fades regardless
#define	LIVE_SETTLED		5.0f		// every part this near its fit counts as back

/*
================
FitTarget

Where a part is in the animation shown: the rotation and offset that best
carry its captured vertices onto the animated ones (Horn's quaternion
method, by power iteration from the last fit)
================
*/
static void FitTarget (ragdoll_t *r, int part)
{
	vec3_t	cf, ct, x, y, d;
	float	S[3][3], N[4][4], v[4], w[4], shift, len, *q = r->targetq[part];
	int		i, j, k, n, iter;

	VectorClear (cf);
	VectorClear (ct);
	n = 0;
	for (i=0 ; i<r->numverts ; i++)
		if (r->influence[i].part[0] == part)
		{
			VectorAdd (cf, r->verts[i], cf);
			VectorAdd (ct, r->animverts[i], ct);
			n++;
		}
	if (!n)
		return;
	VectorScale (cf, 1.0f / n, cf);
	VectorScale (ct, 1.0f / n, ct);

	if (n >= 3)
	{
		memset (S, 0, sizeof(S));
		for (i=0 ; i<r->numverts ; i++)
			if (r->influence[i].part[0] == part)
			{
				VectorSubtract (r->verts[i], cf, x);
				VectorSubtract (r->animverts[i], ct, y);
				for (j=0 ; j<3 ; j++)
					for (k=0 ; k<3 ; k++)
						S[j][k] += x[j] * y[k];
			}

		N[0][0] = S[0][0] + S[1][1] + S[2][2];
		N[0][1] = N[1][0] = S[1][2] - S[2][1];
		N[0][2] = N[2][0] = S[2][0] - S[0][2];
		N[0][3] = N[3][0] = S[0][1] - S[1][0];
		N[1][1] = S[0][0] - S[1][1] - S[2][2];
		N[1][2] = N[2][1] = S[0][1] + S[1][0];
		N[1][3] = N[3][1] = S[2][0] + S[0][2];
		N[2][2] = -S[0][0] + S[1][1] - S[2][2];
		N[2][3] = N[3][2] = S[1][2] + S[2][1];
		N[3][3] = -S[0][0] - S[1][1] + S[2][2];

		// shifted so every eigenvalue is positive and the largest wins;
		// the quaternion here is (w, x, y, z)
		shift = 0;
		for (j=0 ; j<4 ; j++)
			for (k=0 ; k<4 ; k++)
				shift += N[j][k] * N[j][k];
		shift = sqrtf (shift);
		v[0] = q[3];
		v[1] = q[0];
		v[2] = q[1];
		v[3] = q[2];
		for (iter=0 ; iter<24 ; iter++)
		{
			for (j=0 ; j<4 ; j++)
				w[j] = shift * v[j] + N[j][0]*v[0] + N[j][1]*v[1] + N[j][2]*v[2] + N[j][3]*v[3];
			len = sqrtf (w[0]*w[0] + w[1]*w[1] + w[2]*w[2] + w[3]*w[3]);
			if (len < 1e-12f)
				break;
			for (j=0 ; j<4 ; j++)
				v[j] = w[j] / len;
		}
		q[0] = v[1];
		q[1] = v[2];
		q[2] = v[3];
		q[3] = v[0];
	}
	QuatToMat (q, r->targetrot[part]);
	VectorSubtract (r->startpos[part], cf, d);
	MatVec (r->targetrot[part], d, r->targetpos[part]);
	VectorAdd (r->targetpos[part], ct, r->targetpos[part]);
}

/*
=============================================================================

PAIN BY DIRECTION

A monster's pain frames recoil one way whatever hit it.  When a hit's pain
frames begin on a living rig, the rig is steered to the frames turned
toward the hit: they are a guide, which the hit bends.

Each frame is read against the standing one, and the angle found between
the way the frames send the head and the way the hit went.  Where the
frames bend the body, the lean of each part up the spine from the hips
to the head is turned round the vertical by that angle, by more for a
hard hit and less for a light one, each part pivoting where it meets the
one below and the arms coming with what they hang from; the legs stay as
drawn.  Where the frames tip the whole body over, its fall is turned
instead: the root's tilt and its way from where it stood go round the
vertical about the monster's origin, and everything else comes with it
as drawn.  A turned bend is kept inside what its joint was made to allow,
or on each of its axes as far as the frames themselves take it.  The turn
goes out over the last frame, so the frames end as drawn.

=============================================================================
*/

#define	PAIN_WINDOW		0.6			// seconds after a hit its pain frames may begin
#define	PAIN_LONGEST	12.0		// a pain is followed no longer than this
#define	PAIN_FALL		35.0f		// degrees the root tips for the frames to be a fall
#define	PAIN_LEAST		2.0f		// units the head must move for the frames to have a way
#define	PAIN_NEAR		0.75f		// the way's read where the head first goes this much of its furthest
#define	PAIN_FRAMES		64			// frames of a pain read

static vec3_t	standverts[MAX_RAGVERTS];
static vec3_t	painverts[MAX_RAGVERTS];

// a rotation with the same axis, by f times the angle
static void ScaleRot (float m[3][3], float f, float out[3][3])
{
	vec3_t	v;
	float	a, s, q[4];

	RotVec (m, v);
	VectorScale (v, f, v);
	a = Length (v);
	s = a > 1e-6f ? sinf (a * 0.5f) / a : 0.5f;
	q[0] = v[0] * s;
	q[1] = v[1] * s;
	q[2] = v[2] * s;
	q[3] = cosf (a * 0.5f);
	QuatToMat (q, out);
}

// a frame's name without its number, in lower case
static void FramePrefix (const char *name, char *out)
{
	int		n;

	for (n=0 ; n<15 && name[n] ; n++)
		out[n] = (name[n] >= 'A' && name[n] <= 'Z') ? name[n] + 32 : name[n];
	while (n > 0 && out[n-1] >= '0' && out[n-1] <= '9')
		n--;
	out[n] = 0;
}

// The same of a pain frame. Quake II numbers those of one pain in two
// places, after which pain it is: pain101 to pain118, then pain201
static void PainPrefix (const char *name, char *out)
{
	int		n;

	FramePrefix (name, out);
	n = strlen (out);
	if (n < 14 && strspn (name + n, "0123456789") == 3)
	{
		out[n] = name[n];
		out[n+1] = 0;
	}
}

static int FrameOfPose (aliashdr_t *hdr, int pose)
{
	int		f;

	for (f=0 ; f<hdr->numframes ; f++)
		if (pose >= hdr->frames[f].firstpose && pose < hdr->frames[f].firstpose + hdr->frames[f].numposes)
			return f;
	return -1;
}

/*
================
PainFrames

The run of frames a pain frame belongs to: every frame beside it with the
same name but for the number
================
*/
static qboolean PainFrames (aliashdr_t *hdr, int frame, int *first, int *count)
{
	char	name[16], other[16];
	int		a, b;

	if (frame < 0)
		return false;
	PainPrefix (hdr->frames[frame].name, name);
	if (!strstr (name, "pain") && strncmp (name, "flppn", 5))		// a barracuda shark's
		return false;
	for (a=frame ; a>0 ; a--)
	{
		PainPrefix (hdr->frames[a-1].name, other);
		if (strcmp (other, name))
			break;
	}
	for (b=frame+1 ; b<hdr->numframes ; b++)
	{
		PainPrefix (hdr->frames[b].name, other);
		if (strcmp (other, name))
			break;
	}
	if (b - a < 2)
		return false;
	*first = a;
	*count = b - a;
	return true;
}

// the frame the pain is read against
static int StandPose (aliashdr_t *hdr)
{
	static const char	*names[] = {"stand", "hover", "idle", "swim", "wait", "flphor", "walk", "run"};
	char	name[16];
	int		i, f;

	for (i=0 ; i<sizeof(names)/sizeof(names[0]) ; i++)
		for (f=0 ; f<hdr->numframes ; f++)
		{
			FramePrefix (hdr->frames[f].name, name);
			if (!strcmp (name, names[i]))
				return hdr->frames[f].firstpose;
		}
	return 0;
}

// the joint a part hangs from, -1 for the root
static int HangsFrom (const rprofile_t *p, int part)
{
	int		j;

	for (j=0 ; j<p->numjoints ; j++)
		if (p->joints[j].distal == part)
			return j;
	return -1;
}

/*
================
PainChain

The spine: from the root, the part that hangs from nothing, up through
the joints to the head; where each part of it meets the one below; and
the place on it everything else hangs from
================
*/
static void PainChain (ragdoll_t *r, aliashdr_t *hdr)
{
	const rprofile_t	*p = r->profile;
	int		i, j, k, m, n, v, x, steps, root, path[RAG_MAXPARTS];
	qboolean	upper, lower;

	root = 0;
	for (i=0 ; i<r->numparts ; i++)
		if (HangsFrom (p, i) < 0)
		{
			root = i;
			break;
		}

	n = 0;
	x = (p->head >= 0 && p->head < r->numparts) ? p->head : root;
	while (n < RAG_MAXPARTS)
	{
		path[n++] = x;
		if (x == root || (j = HangsFrom (p, x)) < 0)
			break;
		x = p->joints[j].proximal;
	}
	if (path[n-1] != root)
	{
		path[0] = root;
		n = 1;
	}
	for (k=0 ; k<n ; k++)
		r->chain[k] = path[n-1-k];
	r->chainlen = n;

	for (k=1 ; k<n ; k++)
	{
		j = HangsFrom (p, r->chain[k]);
		r->chainjoint[k] = (j >= 0 && p->joints[j].proximal == r->chain[k-1]) ? j : -1;

		r->numseam[k] = 0;
		for (v=0 ; v<r->numverts && r->numseam[k] < PAIN_SEAMVERTS ; v++)
		{
			upper = lower = false;
			for (m=0 ; m<r->influence[v].count ; m++)
			{
				if (r->influence[v].part[m] == r->chain[k])
					upper = true;
				if (r->influence[v].part[m] == r->chain[k-1])
					lower = true;
			}
			if (upper && lower)
				r->seam[k][r->numseam[k]++] = v;
		}
	}

	for (i=0 ; i<r->numparts ; i++)
	{
		r->chainof[i] = 0;
		x = i;
		for (steps=0 ; steps<RAG_MAXPARTS ; steps++)
		{
			for (k=0 ; k<n ; k++)
				if (r->chain[k] == x)
					break;
			if (k < n)
			{
				r->chainof[i] = k;
				break;
			}
			if ((j = HangsFrom (p, x)) < 0)
				break;
			x = p->joints[j].proximal;
		}
	}

	r->standpose = StandPose (hdr);
}

// Quake II's players also flinch crouched, and its prisoners crawling: how
// they are when nothing hurts, for those pains
static int LowPose (aliashdr_t *hdr, int first)
{
	const char	*want;
	char	name[16];
	int		f;

	FramePrefix (hdr->frames[first].name, name);
	want = !strcmp (name, "crpain") ? "crstnd" : !strcmp (name, "cr_pain") ? "crawl" : NULL;
	for (f=0 ; want && f<hdr->numframes ; f++)
	{
		FramePrefix (hdr->frames[f].name, name);
		if (!strcmp (name, want))
			return hdr->frames[f].firstpose;
	}
	return StandPose (hdr);
}

/*
================
PainFit

A part's place in a captured pose, as FitTarget has it in the animation
================
*/
static void PainFit (ragdoll_t *r, vec3_t *to, int part, float rot[3][3], vec3_t pos)
{
	static int	list[MAX_RAGVERTS];
	vec3_t	cf, ct, d;
	int		i, n = 0;

	for (i=0 ; i<r->numverts ; i++)
		if (r->influence[i].part[0] == part)
			list[n++] = i;
	Rag_FitRigid (r->verts, to, list, n, rot, cf, ct);
	VectorSubtract (r->startpos[part], cf, d);
	MatVec (rot, d, pos);
	VectorAdd (pos, ct, pos);
}

// A tail or fin near the floor isn't a foot. Check the current movement
// state so changing to swimming or flight also drops an existing plant.
static qboolean CanPlantFeet (int entnum)
{
	edict_t	*e;

	if (q2n_active)
		return Q2N_Stands (entnum);
	if (q3n_active)
		return Q3N_Stands (entnum);
	if (!sv.active || entnum < 1 || entnum >= sv.num_edicts)
		return false;
	e = EDICT_NUM (entnum);
	if (e->free || ((int)e->v.flags & (FL_FLY | FL_SWIM)))
		return false;
	if (e->v.movetype == MOVETYPE_FLY || e->v.movetype == MOVETYPE_NOCLIP)
		return false;
	return e->v.waterlevel < 2;
}

/*
================
PainStart

The frames read once: whether they tip the body over, and which way they
send the head as it first nears its furthest; from that, how far round
the hit turns them
================
*/
// The player's flinches only lean toward the hit, and Quake II's do: its
// pains already turn and stoop as far as they can and still look right
static qboolean PainLeans (ragdoll_t *r)
{
	return r->balance.legs || Q2_NAME (r->model->name);
}

static void PainStart (ragdoll_t *r, entity_t *ent, aliashdr_t *hdr, int first, int count)
{
	float	srot[3][3], rot[3][3], a[3][3], tilt, most, len, big;
	vec3_t	sroot, shead, root, head, d, way, bendway[PAIN_FRAMES], fallway[PAIN_FRAMES];
	int		f, n, pose, top;
	qboolean	fall = false, walking = CanPlantFeet (r->entnum);

	r->painfirst = -1;
	if (!r->chainlen)
		PainChain (r, hdr);
	// A weapon switch can change the reference stance on the same rig.
	if (r->balance.legs)
	{
		int axe = !Q_strncasecmp (hdr->frames[first].name, "ax", 2);
		pose = r->balance.stand[axe];
		r->standpose = pose >= 0 ? pose : StandPose (hdr);
	}
	if (Q2_NAME (r->model->name))
		r->standpose = LowPose (hdr, first);
	top = r->chain[r->chainlen - 1];

	CapturePose (ent, hdr, r->standpose, r->standpose, 0, standverts);
	PainFit (r, standverts, r->chain[0], srot, sroot);
	PainFit (r, standverts, top, rot, shead);
	most = 0;
	n = min (count, PAIN_FRAMES);
	for (f=0 ; f<n ; f++)
	{
		pose = hdr->frames[first + f].firstpose;
		CapturePose (ent, hdr, pose, pose, 0, painverts);
		PainFit (r, painverts, top, a, head);
		PainFit (r, painverts, r->chain[0], rot, root);
		MatMulTranspose (rot, srot, a);		// the root from standing
		tilt = RAD2DEG (acosf (Clamp (a[2][2], -1, 1)));
		most = max (most, tilt);
		// A standing flinch can twist the root well past the fall angle.
		if (tilt > PAIN_FALL && (!walking || shead[2] - head[2] > 10))
			fall = true;

		// the head on its own, for a fall; from the hips, for a bend
		VectorSubtract (head, shead, fallway[f]);
		fallway[f][2] = 0;
		VectorSubtract (head, root, d);
		VectorAdd (d, sroot, d);
		VectorSubtract (d, shead, bendway[f]);
		bendway[f][2] = 0;
	}

	if (fall && Q2_NAME (r->model->name))
	{
		Con_DPrintf ("pain frames %s: a fall, left as drawn\n", hdr->frames[first].name);
		return;
	}

	// the way: the first frame to come near the furthest any goes, as
	// the frames recoil before they recover
	big = 0;
	for (f=0 ; f<n ; f++)
		big = max (big, Length (fall ? fallway[f] : bendway[f]));
	if (big < PAIN_LEAST)
	{
		Con_DPrintf ("pain frames %s: no way to turn\n", hdr->frames[first].name);
		return;
	}
	for (f=0 ; f<n ; f++)
	{
		len = Length (fall ? fallway[f] : bendway[f]);
		if (len >= PAIN_NEAR * big)
			break;
	}
	VectorCopy (fall ? fallway[f] : bendway[f], way);
	r->painway = atan2f (way[1], way[0]) - DEG2RAD (ent->angles[1]);
	r->painway = atan2f (sinf (r->painway), cosf (r->painway));
	r->painfall = fall;
	r->painscale = fall ? 1 : Clamp (0.5f + r->hitseverity, 0.6f, 1.4f);
	r->painfirst = first;
	r->paincount = count;
	r->painlast = first;
	r->painstart = cl.time;
	Con_DPrintf ("pain frames %s..%i: %s, %.0f degrees from the way it faces, bends x%.2f (root tips %.0f, read at frame %i)\n",
		hdr->frames[first].name, count, fall ? "a fall" : "a bend", RAD2DEG (r->painway), r->painscale, most, f + 1);
}

/*
================
PainFollow

Pain frames beginning after a hit, or going on: how much of the turn
shows, from the frames shown; 0 none.  Every pain frame turns fully but
the last, which is as drawn.
================
*/
static float PainWeight (ragdoll_t *r, int frame)
{
	if (frame < r->painfirst || frame >= r->painfirst + r->paincount)
		return 0;
	return frame < r->painfirst + r->paincount - 1;
}

static float PainFollow (ragdoll_t *r, entity_t *ent, aliashdr_t *hdr)
{
	int		frame0, frame1, first, count;
	float	w0;

	frame0 = FrameOfPose (hdr, r->pose0);
	frame1 = FrameOfPose (hdr, r->pose1);
	if (r->painfirst >= 0 && ((!PainWeight (r, frame0) && !PainWeight (r, frame1))
		|| cl.time - r->painstart > PAIN_LONGEST || !cl_painturn.value))
		r->painfirst = -1;

	if (r->painwaiting)
	{
		if (cl.time - r->lasthittime > PAIN_WINDOW)
			r->painwaiting = false;
		else if (PainFrames (hdr, frame1, &first, &count) && (first != r->painfirst || frame1 < r->painlast))
		{
			r->painwaiting = false;
			PainStart (r, ent, hdr, first, count);
		}
	}
	if (r->painfirst < 0)
		return 0;
	r->painlast = frame1;
	w0 = PainWeight (r, frame0);
	return w0 + (PainWeight (r, frame1) - w0) * r->blend;
}

// where chain[k] meets chain[k-1] in the animation shown
static void SeamPoint (ragdoll_t *r, int k, vec3_t out)
{
	int		i;

	if (!r->numseam[k])
	{
		VectorAdd (r->targetpos[r->chain[k]], r->targetpos[r->chain[k-1]], out);
		VectorScale (out, 0.5f, out);
		return;
	}
	VectorClear (out);
	for (i=0 ; i<r->numseam[k] ; i++)
		VectorAdd (out, r->animverts[r->seam[k][i]], out);
	VectorScale (out, 1.0f / r->numseam[k], out);
}

/*
================
PainSteer

Where each part is steered: its fit, or its fit turned toward the hit by
"w" of the way.  The joints' limits are as the animation has widened
them this frame.
================
*/
static void PainSteer (ragdoll_t *r, entity_t *ent, aliashdr_t *hdr, float w)
{
	float	srot[RAG_MAXPARTS][3][3], A[RAG_MAXPARTS][3][3], turned[RAG_MAXPARTS][3][3];
	float	D[RAG_MAXPARTS][3][3], rz[3][3], L[3][3], t[3][3], b1[3][3], b2[3][3], q[4], drawn[4], c, s;
	vec3_t	spos[RAG_MAXPARTS], o, y, m, d, e, seam;
	int		i, k, j, n, at, below;

	for (i=0 ; i<r->numparts ; i++)
	{
		VectorCopy (r->targetpos[i], r->steerpos[i]);
		memcpy (r->steerrot[i], r->targetrot[i], sizeof(r->steerrot[i]));
	}
	r->painweight = w;
	if (r->painfirst < 0 || w <= 0)
		return;

	// each spine part's rotation from where it stood
	n = r->chainlen;
	CapturePose (ent, hdr, r->standpose, r->standpose, 0, standverts);
	for (k=0 ; k<n ; k++)
	{
		PainFit (r, standverts, r->chain[k], srot[k], spos[k]);
		MatMulTranspose (r->targetrot[r->chain[k]], srot[k], A[k]);
	}
	// from the frames' way, as it faces now, round to the hit's
	c = r->painway + DEG2RAD (ent->angles[1]);
	r->painturn = atan2f (r->hitdir[1] * cosf (c) - r->hitdir[0] * sinf (c), r->hitdir[0] * cosf (c) + r->hitdir[1] * sinf (c));
	c = cosf (r->painturn);
	s = sinf (r->painturn);
	memset (rz, 0, sizeof(rz));
	rz[0][0] = c;	rz[0][1] = -s;
	rz[1][0] = s;	rz[1][1] = c;
	rz[2][2] = 1;

	// the root: a fall's tilt and its way from where it stood turned
	// about the entity's origin; a bend's tilt about its middle
	at = r->chain[0];
	if (r->painfall)
	{
		MatMul (rz, A[0], t);
		MatMulTranspose (t, rz, turned[0]);
		// where it stood, turned back; moved as drawn; turned again
		VectorCopy (ent->origin, o);
		VectorSubtract (spos[0], o, d);
		y[0] = rz[0][0] * d[0] + rz[1][0] * d[1];
		y[1] = rz[0][1] * d[0] + rz[1][1] * d[1];
		y[2] = d[2];
		VectorAdd (y, o, y);
		VectorSubtract (y, spos[0], d);
		MatVec (A[0], d, m);
		VectorAdd (m, r->targetpos[at], m);
		VectorSubtract (m, o, d);
		MatVec (rz, d, e);
		VectorAdd (e, o, r->steerpos[at]);
	}
	else
	{
		ScaleRot (A[0], r->painscale, L);
		MatMul (rz, L, t);
		MatMulTranspose (t, rz, turned[0]);
	}
	MatMulTranspose (turned[0], A[0], D[0]);
	if (PainLeans (r) && !r->painfall)
	{
		// Limit the change from the authored flinch, not the flinch
		// itself. A hit opposite the original bend can otherwise turn
		// the torso through twice the bend angle.
		float angle, limit = DEG2RAD (10 + 14 * r->hitseverity);
		RotVec (D[0], d);
		angle = Length (d);
		if (angle > 0.0001f)
		{
			ScaleRot (D[0], limit * tanhf (angle / limit) / angle, D[0]);
			MatMul (D[0], A[0], turned[0]);
		}
	}

	// up the spine
	for (k=1 ; k<n ; k++)
	{
		at = r->chain[k];
		below = r->chain[k-1];
		if (r->painfall || PainLeans (r))
		{
			// Preserve the player's animated neck angle as the chest
			// turns. The live joint still responds to the impulse.
			MatTransposeMul (A[k-1], A[k], L);
			MatMul (turned[k-1], L, turned[k]);
		}
		else
		{
			// its lean from standing turned, by more or less
			ScaleRot (A[k], r->painscale, L);
			MatMul (rz, L, t);
			MatMulTranspose (t, rz, turned[k]);
		}

		// no further than the joint goes, or the frames take it
		j = r->chainjoint[k];
		if (j >= 0 && r->joint[j] >= 0)
		{
			MatMul (r->targetrot[below], r->startrot[below], b1);
			MatMul (r->targetrot[at], r->startrot[at], b2);
			MatTransposeMul (b1, b2, L);
			MatToQuat (L, drawn);
			MatMul (turned[k-1], srot[k-1], t);
			MatMul (t, r->startrot[below], b1);
			MatMul (turned[k], srot[k], t);
			MatMul (t, r->startrot[at], b2);
			MatTransposeMul (b1, b2, L);
			MatToQuat (L, q);
			if (PHYS_ClampToLimits (r->joint[j], q, drawn))
			{
				QuatToMat (q, L);
				MatMul (b1, L, b2);
				MatMul (srot[k], r->startrot[at], t);
				MatMulTranspose (b2, t, turned[k]);
			}
		}
		MatMulTranspose (turned[k], A[k], D[k]);

		// pivoting where it meets the part below
		SeamPoint (r, k, seam);
		VectorSubtract (seam, r->targetpos[below], d);
		MatVec (D[k-1], d, e);
		VectorAdd (e, r->steerpos[below], e);
		VectorSubtract (r->targetpos[at], seam, d);
		MatVec (D[k], d, y);
		VectorAdd (y, e, r->steerpos[at]);
	}

	// every part turned with its place on the spine, but what stands
	// under a bend
	for (i=0 ; i<r->numparts ; i++)
	{
		k = r->chainof[i];
		at = r->chain[k];
		if (!r->painfall && !k && i != at)
			continue;
		MatMul (D[k], r->targetrot[i], r->steerrot[i]);
		if (i != at)
		{
			VectorSubtract (r->targetpos[i], r->targetpos[at], d);
			MatVec (D[k], d, e);
			VectorAdd (e, r->steerpos[at], r->steerpos[i]);
		}
	}

	if (w < 1)
		for (i=0 ; i<r->numparts ; i++)
		{
			MatMulTranspose (r->steerrot[i], r->targetrot[i], t);
			ScaleRot (t, w, t);
			MatMul (t, r->targetrot[i], r->steerrot[i]);
			for (k=0 ; k<3 ; k++)
				r->steerpos[i][k] = r->targetpos[i][k] + (r->steerpos[i][k] - r->targetpos[i][k]) * w;
		}
}

static void PlayerBalanceInit (ragdoll_t *r, aliashdr_t *hdr);
static void MonsterInit (ragdoll_t *r, aliashdr_t *hdr);
static void Q2MotionInit (ragdoll_t *r, aliashdr_t *hdr);
static void Q2MotionUpper (ragdoll_t *r, aliashdr_t *hdr);

/*
================
LivePose3

Quake III's body as its animation has it now, and what it holds
================
*/
static void LivePose3 (ragdoll_t *r, int entnum, const entity_t *ent)
{
	int		i;

	r->q3holds = R_Q3LivePose (entnum, ent, r->animverts, r->animnormals, &r->q3hand, r->q3yaw, &r->q3shoots);
	r->q3gun = r->q3holds && !q3n_active ? atoi (ent->model->name + sizeof(Q3_BODIES)-1) : 0;
	for (i=0 ; i<r->numgrip ; i++)
		VectorCopy (r->animverts[r->grip[i]], r->gripfrom[i]);
}

// The vertices of the part nearest to what's held: the gun goes as they do
static void SetupGrip (ragdoll_t *r)
{
	vec3_t	d;
	float	dist, best = 1e30f;
	int		v, part = 0;

	for (v=0 ; v<r->numverts ; v++)
	{
		VectorSubtract (r->animverts[v], r->q3hand.origin, d);
		dist = DotProduct (d, d);
		if (dist < best)
		{
			best = dist;
			part = r->influence[v].part[0];
		}
	}
	for (v=0 ; v<r->numverts && r->numgrip < MAX_GRIP ; v++)
		if (r->influence[v].part[0] == part)
		{
			VectorCopy (r->animverts[v], r->gripfrom[r->numgrip]);
			r->grip[r->numgrip++] = v;
		}
}

/*
================
LiveHand

Where the gun is with the hand where it's drawn, as a 3x4
================
*/
static qboolean LiveHand (ragdoll_t *r, vec3_t *drawn, float place[3][4])
{
	vec3_t	to[MAX_GRIP], cf, ct, d, e;
	float	rot[3][3];
	int		list[MAX_GRIP], i, k;

	if (!r->q3holds || r->numgrip < 3)
		return false;
	for (i=0 ; i<r->numgrip ; i++)
	{
		VectorCopy (drawn[r->grip[i]], to[i]);
		list[i] = i;
	}
	Rag_FitRigid (r->gripfrom, to, list, r->numgrip, rot, cf, ct);
	for (k=0 ; k<3 ; k++)
	{
		MatVec (rot, r->q3hand.axis[k], d);
		for (i=0 ; i<3 ; i++)
			place[i][k] = d[i];
	}
	VectorSubtract (r->q3hand.origin, cf, d);
	MatVec (rot, d, e);
	for (i=0 ; i<3 ; i++)
		place[i][3] = e[i] + ct[i];
	return true;
}

/*
================
Rag_StartLive

A rig for a living entity, from the pose it's shown in; only for what was
drawn just now
================
*/
// How a Quake II player moves, from one of their bodies to the next: each of
// their weapons is another, and they've not stopped to change it
static struct
{
	int			ent;
	double		time;
	vec3_t		origin;
	q2pose_t	q2;
} changing;

static void Q2Changes (ragdoll_t *r)
{
	changing.ent = r->entnum;
	changing.time = cl.time;
	VectorCopy (r->lastorigin, changing.origin);
	changing.q2 = r->q2;
}

static void Q2Changed (ragdoll_t *r)
{
	const size_t	from = offsetof (q2pose_t, began);

	if (changing.ent != r->entnum || changing.time != cl.time || changing.q2.feet != r->q2.feet)
		return;
	memcpy ((byte *)&r->q2 + from, (byte *)&changing.q2 + from, sizeof(q2pose_t) - from);
	VectorCopy (changing.origin, r->lastorigin);
}

static ragdoll_t *Rag_StartLive (int entnum)
{
	entity_t	*ent;
	aliashdr_t	*hdr;
	const rprofile_t	*p;
	ragdoll_t	*r;
	model_t		*model;
	int			i, k, pose0 = 0, pose1 = 0;
	float		blend = 0;

	if (!cl.worldmodel || !(ent = ShownEntity (entnum)) || !(model = BodyModel (ent->model)))
		return NULL;
	if (IS_QUAKE3 (model->name) ? cl.time - ent->viewseen > 0.1 : !ShownPose (ent, model, &pose0, &pose1, &blend))
		return NULL;
	hdr = (aliashdr_t *)Mod_Extradata (model);
	p = ProfileFor (model, hdr);
	if (!p || hdr->numverts > MAX_RAGVERTS || hdr->numtris > MAX_RAGTRIS)
		return NULL;
	r = Rag_Slot (true);
	if (!r)
		return NULL;
	memset (r, 0, sizeof(*r));

	if (IS_QUAKE3 (model->name))
	{
		LivePose3 (r, entnum, ent);
		memcpy (r->verts, r->animverts, hdr->numverts * sizeof(vec3_t));
	}
	else
		CapturePose (ent, hdr, pose0, pose1, blend, r->verts);
	if (!BuildRig (r, model, hdr, p, entnum, false))
		return NULL;
	SetupHeld (r, entnum);
	if (r->q3holds)
		SetupGrip (r);

	r->live = true;
	r->skinnum = ent->skinnum;
	r->playerslot = (entnum >= 1 && entnum <= cl.maxclients && ent->colormap != vid.colormap && !Slides (model)) ? entnum - 1 : -1;
	r->recover = 0.4f;
	r->lasthittime = cl.time;
	r->painfirst = -1;
	r->pose0 = pose0;
	r->pose1 = pose1;
	r->blend = blend;
	memcpy (r->animverts, r->verts, r->numverts * sizeof(vec3_t));
	if (entnum <= cl.maxclients && !Q_strcasecmp (r->model->name, "progs/player.mdl")
		&& R_HeldParts (r->model))
		PlayerBalanceInit (r, hdr);
	else if (Slides (r->model))
	{
		Q2MotionInit (r, hdr);
		Q2MotionUpper (r, hdr);
		Q2Changed (r);
	}
	else if (entnum > cl.maxclients)
		MonsterInit (r, hdr);
	for (i=0 ; i<r->numparts ; i++)
	{
		r->tone[i] = 1;
		VectorSet (r->targetq[i], 0, 0, 0);
		r->targetq[i][3] = 1;
		memset (r->targetrot[i], 0, sizeof(r->targetrot[i]));
		for (k=0 ; k<3 ; k++)
			r->targetrot[i][k][k] = 1;
		VectorCopy (r->startpos[i], r->targetpos[i]);
		VectorCopy (r->startpos[i], r->steerpos[i]);
		memcpy (r->steerrot[i], r->targetrot[i], sizeof(r->steerrot[i]));
		PHYS_SetAllowSleeping (r->body[i], 0);
		PHYS_SetGravityFactor (r->body[i], 0);
	}
	for (i=0 ; i<r->numjoints ; i++)
		PHYS_SetMotor (r->joint[i], LIVE_MOTOR_HZ, LIVE_MOTOR_DAMPING);
	Con_DPrintf ("hit reaction: %s, ent %i\n", p->model, entnum);
	return r;
}

static qboolean CanHoldFeet (ragdoll_t *r)
{
	if (!CanPlantFeet (r->entnum))
		return false;
	if (!r->monster.kind || !ENHANCED (cl_monstermotion))
		return true;
	return r->monster.feet && ((int)EDICT_NUM (r->entnum)->v.flags & FL_ONGROUND);
}

// The automatic rigs have no named feet. Look for low parts in the
// standing pose, then test their actual soles at the instant of impact.
static unsigned LivePlant (ragdoll_t *r)
{
	entity_t	*ent = ShownEntity (r->entnum);
	aliashdr_t	*hdr = (aliashdr_t *)Mod_Extradata (r->model);
	int			i, v, low, pose = StandPose (hdr);
	float		bottom = 1e9f;
	unsigned	feet = 0;
	qboolean	monster = r->monster.kind && ENHANCED (cl_monstermotion);
	vec3_t		from, to;
	trace_t		tr;

	entity_t level = {0};
	if (!ent)
		return 0;
	CapturePose (r->balance.legs ? &level : ent, hdr, pose, pose, 0, standverts);
	for (v=0 ; v<r->numverts ; v++)
		bottom = min (bottom, standverts[v][2]);
	for (i=0 ; i<r->numparts ; i++)
	{
		if (i == r->profile->gibcore || i == r->profile->trunk)
			continue;
		low = -1;
		for (v=0 ; v<r->numverts ; v++)
			if (r->influence[v].part[0] == i
				&& (monster ? r->monster.weight[v] == 255 : standverts[v][2] < bottom + 5)
				&& (low < 0 || r->animverts[v][2] < r->animverts[low][2]))
				low = v;
		if (low < 0)
			continue;
		feet |= 1u << i;
		if (r->plant[i] > 0)
			continue;
		VectorCopy (r->animverts[low], from);
		VectorCopy (from, to);
		from[2] += 4;
		to[2] -= 2;
		CL_CameraTrace (from, to, &tr);
		if (tr.startsolid || tr.fraction == 1 || tr.plane.normal[2] < 0.7f)
			continue;
		r->sole[i] = low;
		r->plant[i] = 1;
		for (v=0 ; v<r->numverts ; v++)
			if (r->influence[v].part[0] == i)
			{
				VectorCopy (r->animverts[v], r->plantpose[v]);
				r->plantpose[v][2] += tr.endpos[2] - r->animverts[low][2];
			}
	}
	return feet;
}

// Follow each player's foot toward the hips. Stop before the legs meet
// so a planted leg never stiffens the swinging one through the pelvis.
static void PlayerLegs (ragdoll_t *r, unsigned feet, unsigned *legs, unsigned *support)
{
	const rprofile_t *p = r->profile;
	unsigned	branch, shared = 0;
	int			i, j, at, depth;

	*legs = *support = 0;
	for (i=0 ; i<r->numparts ; i++)
		if (feet & (1u << i))
		{
			branch = 0;
			at = i;
			for (depth=0 ; depth<r->numparts && at != p->gibcore ; depth++)
			{
				branch |= 1u << at;
				j = HangsFrom (p, at);
				if (j < 0)
					break;
				at = p->joints[j].proximal;
			}
			shared |= *legs & branch;
			*legs |= branch;
			if (r->plant[i] >= 0.75f)
				*support |= branch;
		}
	*legs &= ~shared;
	*support &= ~shared;
}

// Find the branch attached directly to the chest.
static int ChestBranch (const rprofile_t *p, int part)
{
	int i, j;

	for (i=0 ; i<p->numjoints ; i++)
	{
		j = HangsFrom (p, part);
		if (j < 0)
			break;
		if (p->joints[j].proximal == p->gibcore)
			return part;
		part = p->joints[j].proximal;
	}
	return -1;
}

// Only use a separate stroke when the axe frees the supporting hand.
static void SwimArm (ragdoll_t *r)
{
	const rprofile_t *p = r->profile;
	const byte *parts = R_HeldParts (r->model);
	swim_t *s = &r->balance.swim;
	int v, i, branch, gun = -1;

	for (v=0 ; v<r->numverts ; v++)
		if (parts[v] == HP_GUN)
		{
			gun = ChestBranch (p, r->influence[v].part[0]);
			break;
		}
	if (gun < 0)
		return;
	for (i=0 ; i<r->numparts ; i++)
	{
		branch = ChestBranch (p, i);
		if (branch < 0 || branch == gun || branch == p->head || branch == r->balance.hips)
			continue;
		if (s->arm && branch != s->shoulder)
		{
			s->arm = 0;
			return;
		}
		s->arm |= 1u << i;
		s->shoulder = branch;
	}
}

static void LimbCenters (ragdoll_t *r, vec3_t *verts, vec3_t centers[12])
{
	flex_t *f = &r->balance.flex;
	int counts[12] = {0}, v, n;

	memset (centers, 0, 12 * sizeof(vec3_t));
	for (v=0 ; v<r->numverts ; v++)
	{
		n = f->node[v] - 1;
		if (n < 0 || (f->bend[v] && f->bend[v] < 255))
			continue;
		VectorAdd (centers[n], verts[v], centers[n]);
		counts[n]++;
	}
	for (n=0 ; n<12 ; n++)
		if (counts[n])
			VectorScale (centers[n], 1.0f / counts[n], centers[n]);
}

// Mark the knees halfway between ankle and belt. In the gun stance
// the hands are in front of the elbows, which sit outside the ribs.
// Leave the weapon, shoulder caps, wrists and boots out of the bend.
static void PlayerJointInit (ragdoll_t *r)
{
	balance_t *b = &r->balance;
	flex_t *f = &b->flex;
	const byte *parts = R_HeldParts (r->model);
	vec3_t centers[12], d;
	int counts[12] = {0}, i, v, part, branch, node, gun = -1;
	float firstside = 0;

	for (v=0 ; v<r->numverts ; v++)
	{
		part = r->influence[v].part[0];
		if (part == b->foot[0])
			firstside += standverts[v][1];
		if (parts[v] == HP_GUN && gun < 0)
			gun = ChestBranch (r->profile, part);
	}
	for (v=0 ; v<r->numverts ; v++)
	{
		float *p = standverts[v];
		if (parts[v] != HP_BODY)
			continue;
		part = r->influence[v].part[0];
		if (part == b->hips && fabsf (p[1]) > 2)
			node = p[1] * firstside > 0 ? 0 : 3;
		else if (b->legs & (1u << part))
		{
			i = b->firstleg & (1u << part) ? 0 : 1;
			if (part == b->foot[i])
			{
				if (p[2] < -21.5f)
					continue;
				node = 3 * i + 2;
			}
			else
			{
				float influence = 1 - fabsf (b->legheight[v] - 110) / 100;
				if (influence <= 0)
					continue;
				node = 3 * i + 1;
				f->bend[v] = 255 * min (1, influence / 0.55f);
				if (f->bend[v] < 255)
				{
					// Follow the knee without biasing its sampled center.
					f->node[v] = node + 1;
					continue;
				}
			}
		}
		else
		{
			branch = ChestBranch (r->profile, part);
			if (branch < 0 || (branch != gun && !(b->swim.arm & (1u << part))))
				continue;
			i = branch == gun ? 2 : 3;
			if (part == branch)
				node = 3 * i;
			else if (p[0] > (i == 2 ? 0 : 7))
				node = 3 * i + 2;
			else if (fabsf (p[1]) > (i == 2 ? 11 : 6) && p[2] < 13)
				node = 3 * i + 1;
			else
				continue;
		}
		f->node[v] = node + 1;
		if (node % 3 == 1)
			f->bend[v] = 255;
		counts[node]++;
	}
	LimbCenters (r, standverts, centers);
	for (i=0 ; i<4 ; i++)
	{
		node = 3 * i;
		if (counts[node] < 2 || counts[node+1] < 2 || counts[node+2] < 2)
			continue;
		VectorSubtract (centers[node+1], centers[node], d);
		f->upper[i] = Length (d);
		VectorSubtract (centers[node+2], centers[node+1], d);
		f->lower[i] = Length (d);
	}
}

// Find the shared hip joint from the standing model, independent of the
// pose the player happened to be in when the rig was created.
static void PlayerBalanceInit (ragdoll_t *r, aliashdr_t *hdr)
{
	balance_t *b = &r->balance;
	int		pose = StandPose (hdr), i, j, v, n = 0;
	unsigned feet = 0, legs, support;
	float	bottom = 1e9f;

	// Identify both soles in model space even when first seen looking straight up.
	entity_t level = {0};
	CapturePose (&level, hdr, pose, pose, 0, standverts);
	for (v=0 ; v<r->numverts ; v++)
		bottom = min (bottom, standverts[v][2]);
	for (v=0 ; v<r->numverts ; v++)
		if (standverts[v][2] < bottom + 5)
			feet |= 1u << r->influence[v].part[0];
	for (i=0 ; i<r->numparts ; i++)
		if (feet & (1u << i))
		{
			if (n == 2)
				return;
			b->foot[n++] = i;
		}
	if (n != 2)
		return;
	PlayerLegs (r, feet, &legs, &support);
	for (i=0 ; i<2 ; i++)
	{
		int at = b->foot[i];
		for (j=0 ; j<r->numparts && (legs & (1u << at)) ; j++)
		{
			int joint = HangsFrom (r->profile, at);
			if (joint < 0)
				return;
			if (!i)
				b->firstleg |= 1u << at;
			at = r->profile->joints[joint].proximal;
		}
		if (j == r->numparts || at == r->profile->gibcore || (i && at != b->hips))
			return;
		b->hips = at;
	}
	b->legs = legs;
	// Stable per player. Never vary distance traveled, aim or fire timing.
	b->cadence = 0.96f + 0.01f * ((r->entnum * 5) % 9);
	b->settle = 1;
	SwimArm (r);
	b->fire.pose = -1;
	for (i=0 ; i<6 ; i++)
		b->fire.run[i] = -1;
	b->stand[0] = b->stand[1] = -1;
	for (i=0 ; i<hdr->numframes ; i++)
	{
		char *name = hdr->frames[i].name;
		if (!Q_strcasecmp (name, "shotatt1"))
			b->fire.pose = hdr->frames[i].firstpose;
		if (!Q_strncasecmp (name, "rockrun", 7) && name[7] >= '1' && name[7] <= '6' && !name[8])
			b->fire.run[name[7]-'1'] = hdr->frames[i].firstpose;
		if (!Q_strcasecmp (hdr->frames[i].name, "stand1"))
			b->stand[0] = hdr->frames[i].firstpose;
		if (!Q_strcasecmp (hdr->frames[i].name, "axstnd1"))
			b->stand[1] = hdr->frames[i].firstpose;
	}
	for (v=0 ; v<r->numverts ; v++)
		if (legs & (1u << r->influence[v].part[0]))
			b->legheight[v] = 255 * Clamp ((standverts[v][2] - bottom - 4) / 20, 0, 1);
		else
			b->legheight[v] = 255;
	PlayerJointInit (r);
}

// The stock attack frames include stationary legs. Continue the last
// visible stride underneath them, then give it back to the run loop.
static void FiringStride (ragdoll_t *r, entity_t *ent, aliashdr_t *hdr, edict_t *e,
	qboolean attack, float dt)
{
	balance_t *b = &r->balance;
	fire_t *f = &b->fire;
	vec3_t d;
	entity_t level;
	float speed, step, amount;
	int i, j, v;

	if (!CanPlantFeet (r->entnum) || !((int)e->v.flags & FL_ONGROUND))
	{
		f->stride = 0;
		return;
	}
	speed = hypotf (e->v.velocity[0], e->v.velocity[1]);
	f->stride = attack ? 1 : max (0, f->stride - dt / 0.12f);
	if (!f->stride)
	{
		for (i=0 ; i<6 ; i++)
			if (r->pose0 == f->run[i])
				f->phase = i + (r->pose0 == r->pose1 ? 0 : r->blend);
		return;
	}
	step = min (speed, 320) * dt / 32;
	if (speed < 280)
	{
		float yaw = DEG2RAD (ent->angles[YAW]);
		if (cosf (yaw) * e->v.velocity[0] + sinf (yaw) * e->v.velocity[1] < -0.35f * speed)
			step = -step;
	}
	f->phase = fmodf (f->phase + step + 6, 6);
	i = (int)f->phase;
	j = (i + 1) % 6;
	if (f->run[i] < 0 || f->run[j] < 0 || b->stand[0] < 0)
		return;
	// Looking up or down must not rotate the feet through the floor.
	level = *ent;
	level.angles[PITCH] = level.angles[ROLL] = 0;
	CapturePose (&level, hdr, f->run[i], f->run[j], f->phase - i, standverts);
	amount = Clamp ((speed - 16) / 112, 0, 1);
	amount *= amount * (3 - 2 * amount);
	if (amount < 1)
		CapturePose (&level, hdr, b->stand[0], b->stand[0], 0, painverts);
	for (v=0 ; v<r->numverts ; v++)
	{
		unsigned part = 1u << r->influence[v].part[0];
		if (!(part & b->legs) && !(part & (1u << b->hips)))
			continue;
		if (amount < 1)
		{
			VectorSubtract (standverts[v], painverts[v], d);
			VectorMA (painverts[v], amount, d, standverts[v]);
		}
		VectorSubtract (standverts[v], r->animverts[v], d);
		VectorMA (r->animverts[v], f->stride, d, r->animverts[v]);
	}
}

// Rotate a point in shotatt1 about the shoulder line. Keep the grip,
// both hands and muzzle on the same rigid transform.
static void AimPoint (vec3_t origin, vec3_t forward, vec3_t side,
	float c, float sn, float pull, vec3_t point, vec3_t out)
{
	float x = point[0] + 5, z = point[2] - 14;
	// Reach forward when aiming down so the grip clears the hip.
	float reach = sn < 0 ? 4 * sn * sn : 0;

	VectorMA (origin, x * c - z * sn - 5 - pull * c + reach, forward, out);
	VectorMA (out, point[1], side, out);
	out[2] += 14 + x * sn + z * c - pull * sn;
}

// Beams are built before the physics step. Use the same current aim
// here as on the lightning gun, whose recoil is in the shoulder only.
qboolean Rag_LightningMuzzle (entity_t *ent, vec3_t point, vec3_t out)
{
	int n = ent - cl_entities;
	ragdoll_t *r = Rag_ForEntity (n);
	edict_t *e;
	float yaw, pitch;
	vec3_t forward, side;

	if (!r || !r->live || !r->kept || !r->balance.legs || r->balance.fire.pose < 0
		|| !ENHANCED (cl_playeraim) || !ENHANCED (r_lerpmodels) || !sv.active
		|| n < 1 || n >= sv.num_edicts || r->painwaiting || r->painfirst >= 0)
		return false;
	e = EDICT_NUM (n);
	if ((int)e->v.weapon != IT_LIGHTNING || (!(ent->effects & EF_MUZZLEFLASH)
		&& !e->v.button0 && r->balance.fire.weight < 1))
		return false;
	yaw = DEG2RAD (e->v.v_angle[YAW]);
	pitch = DEG2RAD (-e->v.v_angle[PITCH]);
	VectorSet (forward, cosf (yaw), sinf (yaw), 0);
	VectorSet (side, -forward[1], forward[0], 0);
	AimPoint (ent->origin, forward, side, cosf (pitch), sinf (pitch), 0, point, out);
	return true;
}

// Linear interpolation between the firing pose and a gun carried
// across the chest can collapse the barrel. Restore its rigid shape
// around the interpolated center while the arms return to the run.
static void RecoverGun (ragdoll_t *r, const byte *parts)
{
	int list[MAX_RAGVERTS], n = 0, v;
	float rot[3][3];
	vec3_t from, to, d, p;

	for (v=0 ; v<r->numverts ; v++)
		if (parts[v] == HP_GUN)
			list[n++] = v;
	if (n < 3)
		return;
	Rag_FitRigid (standverts, r->animverts, list, n, rot, from, to);
	for (v=0 ; v<n ; v++)
	{
		VectorSubtract (standverts[list[v]], from, d);
		MatVec (rot, d, p);
		VectorAdd (to, p, r->animverts[list[v]]);
	}
}

// Use shotatt1's two-handed grip as the reference for all guns. The
// server tilts the whole player by only a third of the view pitch.
// Aim the arms independently about the shoulder line, then let the
// chest absorb the kick slightly later than the hands.
static void PlayerFire (ragdoll_t *r, entity_t *ent, aliashdr_t *hdr, int oldpose, float dt)
{
	balance_t *b = &r->balance;
	fire_t *f = &b->fire;
	edict_t *e;
	entity_t ref;
	const byte *parts;
	char name[16];
	vec3_t forward, side, d, p;
	float pitch, yaw, rise, back, duration, t, kick, body, blend;
	float angle[3], c[3], sn[3], pull[3];
	int i = r->entnum - 1, v, weapon;
	qboolean attack, flash, first;

	if (!r->kept || !ENHANCED (cl_playeraim) || !ENHANCED (r_lerpmodels)
		|| !sv.active || i < 0 || i >= MAX_SCOREBOARD || r->entnum >= sv.num_edicts
		|| f->pose < 0 || dt > 0.1f
		|| ent->frame < 0 || ent->frame >= hdr->numframes)
		goto reset;
	e = EDICT_NUM (r->entnum);
	weapon = (int)e->v.weapon;
	switch (weapon)
	{
	case IT_SHOTGUN:          rise = 5; back = 2.2f; duration = 0.30f; break;
	case IT_SUPER_SHOTGUN:    rise = 9; back = 3.4f; duration = 0.42f; break;
	case IT_NAILGUN:          rise = 2; back = 0.8f; duration = 0.10f; break;
	case IT_SUPER_NAILGUN:    rise = 3; back = 1.2f; duration = 0.10f; break;
	case IT_GRENADE_LAUNCHER: rise = 6; back = 2.6f; duration = 0.35f; break;
	case IT_ROCKET_LAUNCHER:  rise = 8; back = 3.1f; duration = 0.38f; break;
	case IT_LIGHTNING:        rise = 0; back = 0.4f; duration = 0.10f; break;
	default: goto reset;
	}
	FramePrefix (hdr->frames[ent->frame].name, name);
	attack = !strcmp (name, "shotatt") || !strcmp (name, "rockatt")
		|| !strcmp (name, "nailatt") || !strcmp (name, "light");
	if (!attack && ((!ent->runloop && strcmp (name, "stand")) || r->painwaiting || r->painfirst >= 0))
		goto reset;
	flash = attack && (ent->effects & EF_MUZZLEFLASH) != 0;
	first = attack && (oldpose != r->pose1 || !f->weight)
		&& hdr->frames[ent->frame].name[strlen (name)] == '1';
	if (f->weapon != weapon)
	{
		f->weapon = weapon;
		f->weight = f->bias = f->yawbias = 0;
		f->flash = false;
		f->age = 1;
	}
	if (first || (flash && !f->flash))
	{
		unsigned seed = (unsigned)(ent->msgtime * 1000) ^ ((i+1) * 0x9e3779b9u);
		f->age = f->impact = 0;
		f->variation = 0.94f + 0.12f * ((seed ^ (seed >> 8)) & 255) / 255;
		f->bias = f->yawbias = 0;
		if (playeraim[i].weapon == weapon && fabs (sv.time - playeraim[i].time) <= host_frametime + 0.001)
		{
			float elevation = RAD2DEG (asinf (Clamp (playeraim[i].dir[2], -1, 1)));
			float azimuth = RAD2DEG (atan2f (playeraim[i].dir[1], playeraim[i].dir[0]));
			f->bias = remainderf (elevation + e->v.v_angle[PITCH], 360);
			f->yawbias = remainderf (azimuth - e->v.v_angle[YAW], 360);
		}
	}
	else
		f->age += dt;
	f->flash = flash;
	// Keep the flash visible across fast render frames without retriggering recoil.
	f->showflash = attack && f->age < 0.045f;
	FiringStride (r, ent, hdr, e, attack, dt);
	if (attack || f->age < 0.14f)
		f->weight = 1;
	else
		f->weight = max (0, f->weight - dt / 0.14f);
	if (!f->weight)
		return;

	blend = f->weight * f->weight * (3 - 2 * f->weight);
	t = Clamp (f->age / duration, 0, 1);
	kick = t < 0.2f ? t / 0.2f : (1 - t) / 0.8f;
	kick = kick * kick * (3 - 2 * kick) * f->variation;
	// A hit during recoil transfers control back to the physical joints.
	kick *= 1 - f->impact;
	body = sinf (M_PI * t) * f->variation * (1 - f->impact);
	yaw = DEG2RAD (e->v.v_angle[YAW] + f->yawbias * (1 - t));
	pitch = -remainderf (e->v.v_angle[PITCH], 360) + f->bias * (1 - t);
	VectorSet (forward, cosf (yaw), sinf (yaw), 0);
	VectorSet (side, -forward[1], forward[0], 0);
	// Hands, torso and head share a pivot but recover at different rates.
	angle[0] = pitch + rise * kick;
	angle[1] = pitch * 0.35f + rise * body * 0.30f;
	angle[2] = pitch * 0.65f + rise * body * 0.16f;
	pull[0] = weapon == IT_LIGHTNING ? 0 : back * kick;
	pull[1] = back * body * 0.45f;
	pull[2] = back * body * 0.25f;
	for (v=0 ; v<3 ; v++)
	{
		c[v] = cosf (DEG2RAD (angle[v]));
		sn[v] = sinf (DEG2RAD (angle[v]));
	}
	parts = R_HeldParts (r->model);
	memset (&ref, 0, sizeof(ref));
	CapturePose (&ref, hdr, f->pose, f->pose, 0, standverts);
	for (v=0 ; v<r->numverts ; v++)
	{
		int part = r->influence[v].part[0];
		int group = part == r->profile->head ? 2 : part == r->profile->gibcore ? 1 : 0;
		if ((b->legs & (1u << part)) || part == b->hips)
			continue;
		if (parts[v] == HP_FLASH)
		{
			if (!f->showflash)
				continue;
			group = 0;
		}
		AimPoint (ent->origin, forward, side, c[group], sn[group], pull[group], standverts[v], p);
		VectorSubtract (p, r->animverts[v], d);
		VectorMA (r->animverts[v], blend, d, r->animverts[v]);
	}
	if (blend < 1)
		RecoverGun (r, parts);
	// Don't let action inertia move the barrel off the shot.
	if (!f->age)
		b->settle = 1;
	return;

reset:
	f->weight = f->stride = f->age = 0;
	f->weapon = 0;
	f->flash = false;
}

// A bot can brake and push off again between two walk-speed samples.
// Use the local ground velocity to shorten the stride while the server
// still sends run frames. Leave the distance-driven phase running.
static void PlayerStance (ragdoll_t *r, entity_t *ent, aliashdr_t *hdr, float dt)
{
	balance_t *b = &r->balance;
	edict_t *e;
	vec3_t d;
	float speed, t;
	int pose, v;

	if (!ent->runloop || !r->kept || !ENHANCED (r_lerpmodels)
		|| !CanPlantFeet (r->entnum) || dt > 0.1f || r->painwaiting || r->painfirst >= 0
		|| ent->frame < 0 || ent->frame >= hdr->numframes)
	{
		b->stance = 0;
		return;
	}
	e = EDICT_NUM (r->entnum);
	pose = ent->stopping ? ent->standpose : b->stand[!Q_strncasecmp (hdr->frames[ent->frame].name, "ax", 2)];
	if (pose < 0 || !((int)e->v.flags & FL_ONGROUND))
	{
		b->stance = 0;
		return;
	}

	speed = hypotf (e->v.velocity[0], e->v.velocity[1]);
	t = Clamp ((128 - speed) / 112, 0, 1);
	t = t * t * (3 - 2 * t);
	// Give sudden stops and reversals time to blend in both directions.
	b->stance += Clamp (t - b->stance, -dt / 0.10f, dt / 0.08f);
	if (speed >= 280)
		b->stance = 0;
	if (!b->stance)
		return;
	CapturePose (ent, hdr, pose, pose, 0, standverts);
	for (v=0 ; v<r->numverts ; v++)
	{
		VectorSubtract (standverts[v], r->animverts[v], d);
		VectorMA (r->animverts[v], b->stance, d, r->animverts[v]);
	}
}

// The server tilts the entire model to look up or down. Undo that
// rotation below the belt and let the chest take a limited share.
static void PlayerLook (ragdoll_t *r, entity_t *ent, aliashdr_t *hdr, float dt)
{
	balance_t *b = &r->balance;
	edict_t *e;
	float pitch, yaw, amount, c[2], sn[2], x, dx;
	vec3_t forward, d;
	int v, i;

	if (!r->kept || !ENHANCED (cl_playeraim) || !ENHANCED (r_lerpmodels)
		|| !CanPlantFeet (r->entnum) || dt > 0.1f || r->painwaiting || r->painfirst >= 0
		|| ent->frame < 0 || ent->frame >= hdr->numframes
		|| (!ent->runloop && strncmp (hdr->frames[ent->frame].name, "stand", 5)))
		return;
	e = EDICT_NUM (r->entnum);
	pitch = remainderf (ent->angles[PITCH], 360);
	if (!pitch || !((int)e->v.flags & FL_ONGROUND))
		return;
	amount = Clamp ((280 - hypotf (e->v.velocity[0], e->v.velocity[1])) / 80, 0, 1);
	if (!amount)
		return;
	yaw = DEG2RAD (ent->angles[YAW]);
	VectorSet (forward, cosf (yaw), sinf (yaw), 0);
	for (i=0 ; i<2 ; i++)
	{
		float angle = DEG2RAD (amount * (pitch - (i ? Clamp (pitch, -12, 12) : 0)));
		c[i] = cosf (angle);
		sn[i] = sinf (angle);
	}
	for (v=0 ; v<r->numverts ; v++)
	{
		int part = r->influence[v].part[0];
		i = !(b->legs & (1u << part)) && part != b->hips;
		VectorSubtract (r->animverts[v], ent->origin, d);
		x = DotProduct (forward, d);
		dx = x * (c[i] - 1) + d[2] * sn[i];
		VectorMA (r->animverts[v], dx, forward, r->animverts[v]);
		r->animverts[v][2] += d[2] * (c[i] - 1) - x * sn[i];
	}
}

// Swing the free arm around the shoulder in the current axe stance.
static void SwimStroke (ragdoll_t *r, vec3_t forward, vec3_t side, float stroke)
{
	swim_t *s = &r->balance.swim;
	vec3_t pivot = {0, 0, 0}, d;
	int v, count = 0;
	float x, angle, c, sn, sweep;

	for (v=0 ; v<r->numverts ; v++)
		if (r->influence[v].part[0] == s->shoulder)
		{
			VectorAdd (pivot, standverts[v], pivot);
			count++;
		}
	if (!count)
		return;
	VectorScale (pivot, 1.0f / count, pivot);
	angle = DEG2RAD (-25 + (12 + 24 * s->effort) * sinf (stroke));
	c = cosf (angle);
	sn = sinf (angle);
	sweep = (1 + cosf (stroke)) * (1 + s->effort);
	for (v=0 ; v<r->numverts ; v++)
		if (s->arm & (1u << r->influence[v].part[0]))
		{
			VectorSubtract (standverts[v], pivot, d);
			x = DotProduct (d, forward);
			VectorMA (standverts[v], x * (c - 1) + d[2] * sn, forward, standverts[v]);
			standverts[v][2] = pivot[2] + d[2] * c - x * sn;
			VectorMA (standverts[v], sweep * Clamp (-d[2] / 12, 0, 1), side, standverts[v]);
		}
}

// QuakeC still sends run frames underwater. Blend toward the matching
// weapon stance, then pitch about the belt and kick from opposite hips.
// There is no walking cadence to synchronize to while treading water.
static void PlayerSwim (ragdoll_t *r, entity_t *ent, aliashdr_t *hdr, float dt)
{
	static vec3_t legs[MAX_RAGVERTS];
	balance_t	*b = &r->balance;
	swim_t		*s = &b->swim;
	edict_t		*e;
	char		name[16];
	vec3_t		forward, side, d, p;
	float		yaw, k, effort, pitch, roll, kick, flex, bend, rise, dive;
	float		stroke, shoulder, turn, tx, ty;
	float		x, y, z, angle, c, sn, h, cr, sr, weight;
	int			v, pose, depth;
	qboolean	moving, swimming;

	if (!r->kept || !ENHANCED (cl_playerswim) || !ENHANCED (r_lerpmodels)
		|| !sv.active || r->entnum >= sv.num_edicts || dt > 0.1f
		|| ent->frame < 0 || ent->frame >= hdr->numframes)
	{
		s->weight = 0;
		return;
	}
	e = EDICT_NUM (r->entnum);
	depth = e->v.waterlevel;
	swimming = depth >= 2 && e->v.movetype == MOVETYPE_WALK && !((int)e->v.flags & FL_FLY);
	if (!swimming && !s->weight)
		return;
	FramePrefix (hdr->frames[ent->frame].name, name);
	pose = b->stand[!strncmp (name, "ax", 2)];
	if (b->stand[0] < 0 || b->stand[1] < 0 || r->painwaiting || r->painfirst >= 0 || strstr (name, "pain"))
	{
		s->weight = 0;
		return;
	}
	moving = ent->runloop || !strcmp (name, "stand") || !strcmp (name, "axstnd");
	yaw = DEG2RAD (ent->angles[YAW]);
	VectorSet (forward, cosf (yaw), sinf (yaw), 0);
	VectorSet (side, -forward[1], forward[0], 0);
	// Surface strokes stay more upright. Backpedaling and sideways
	// strokes bias the body less than swimming straight ahead.
	pitch = Clamp (DotProduct (forward, e->v.velocity) / 180, -0.4f, 1);
	roll = Clamp (DotProduct (side, e->v.velocity) / 180, -1, 1);
	// Ignore passive sinking in SV_WaterMove. Lead a deliberate dive
	// with the shoulders and straighten up on the way to the surface.
	rise = Clamp (e->v.velocity[2] / 100, 0, 1);
	dive = Clamp ((-e->v.velocity[2] - 50) / 110, 0, 1);
	pitch *= depth == 3 ? 55 : 25;
	if (depth == 3)
		pitch += dive * (42 - 0.5f * pitch);
	pitch += rise * (-8 - 0.65f * pitch);
	// Passive sinking shouldn't speed up the stroke.
	effort = Clamp (hypotf (hypotf (e->v.velocity[0], e->v.velocity[1]),
		max (rise, dive) * 100) / 180, 0, 1);
	k = 1 - expf (-dt * 12);
	if (!s->weight)
	{
		s->effort = s->pitch = s->roll = s->bob = 0;
		// Carry the plunge briefly before settling into a stroke.
		s->entry = Clamp ((-e->v.velocity[2] - 120) / 300, 0, 1);
		s->upper = moving;
		s->yaw = yaw;
		s->trail = 0;
	}
	// Let the feet follow a turn, taking the short way across north.
	turn = remainderf (s->yaw - yaw, 2 * M_PI);
	s->yaw = yaw;
	s->trail = Clamp (s->trail * expf (-dt * 9) + turn, -DEG2RAD (16), DEG2RAD (16));
	s->upper = moving ? s->upper + k * (1 - s->upper) : 0;
	// A water jump can finish its last kick. Release faster onto a
	// solid bank so the boots can find the ground immediately.
	if (swimming)
		s->weight += k * (1 - s->weight);
	else
		s->weight *= expf (-dt * (((int)e->v.flags & FL_ONGROUND) ? 22 : 13));
	if (!swimming && s->weight < 0.01f)
	{
		s->weight = 0;
		return;
	}
	s->entry *= expf (-dt * 6);
	if (!swimming)
	{
		pitch = roll = effort = 0;
		s->entry = 0;
	}
	s->effort += k * (effort - s->effort);
	s->pitch += k * (DEG2RAD (pitch) - s->pitch);
	s->roll += k * (DEG2RAD (15) * roll - s->roll);
	s->phase = fmodf (s->phase + dt * b->cadence * (4 + 8 * s->effort), 4 * M_PI);
	// One shoulder cycle per two kicks. Keep both hands on the gun.
	stroke = 0.5f * s->phase;
	// A small rise follows the pull, strongest when treading at the surface.
	s->bob += k * ((depth == 2 ? 0.85f : 0.4f) * (1 - 0.65f * s->effort)
		* sinf (stroke - M_PI * 0.25f) - s->bob);
	shoulder = DEG2RAD (1 + 2 * s->effort) * sinf (stroke);
	// The heel trails as the thigh swings forward. Flexion peaks
	// a quarter cycle before the thigh reaches its forward limit.
	kick = sinf (s->phase) * DEG2RAD (6 + 9 * s->effort);
	flex = cosf (s->phase) * DEG2RAD (7 + 11 * s->effort);
	cr = cosf (s->roll + shoulder);
	sr = sinf (s->roll + shoulder);
	// The two stances lead with opposite feet. Center both kicks
	// without blending the weapon or hands between stances.
	CapturePose (ent, hdr, b->stand[0], b->stand[1], 0.5f, legs);
	if (moving)
	{
		CapturePose (ent, hdr, pose, pose, 0, standverts);
		if (pose == b->stand[1] && s->arm)
			SwimStroke (r, forward, side, stroke);
	}
	for (v=0 ; v<r->numverts ; v++)
	{
		unsigned part = 1u << r->influence[v].part[0];
		// Keep the actual firing and melee poses above the belt.
		if (!moving && !(part & b->legs))
			continue;
		if (part & b->legs)
		{
			VectorSubtract (legs[v], ent->origin, d);
			weight = s->weight;
			// Put the soles back under a wading player before the
			// shoulders finish straightening.
			if (!swimming && ((int)e->v.flags & FL_ONGROUND))
				weight *= 1 - (1 - s->weight) * (1 - b->legheight[v] / 255.0f);
		}
		else
		{
			VectorSubtract (standverts[v], ent->origin, d);
			weight = s->weight * s->upper;
		}
		x = DotProduct (d, forward);
		y = DotProduct (d, side);
		angle = s->pitch;
		if (part & b->legs)
		{
			h = 1 - b->legheight[v] / 255.0f;
			angle *= s->upper + h * (1 - s->upper);
			angle += min (2 * h, 1) * ((part & b->firstleg ? kick : -kick) + DEG2RAD (4));
			// Only the portion below the knee contributes to heel travel.
			if (h > 0.5f)
			{
				bend = DEG2RAD (20) + (part & b->firstleg ? -flex : flex);
				angle += (h - 0.5f) / h * bend;
			}
		}
		c = cosf (angle);
		sn = sinf (angle);
		z = d[2] * c - x * sn;
		x = x * c + d[2] * sn;
		ty = y * cr + z * sr;
		z = z * cr - y * sr;
		tx = x;
		if (part & b->legs)
		{
			turn = s->trail * (1 - b->legheight[v] / 255.0f);
			c = cosf (turn);
			sn = sinf (turn);
			tx = x * c - ty * sn;
			ty = x * sn + ty * c;
		}
		VectorMA (ent->origin, tx, forward, p);
		VectorMA (p, ty, side, p);
		p[2] += z + (s->bob - 2 * s->entry) * s->upper;
		VectorSubtract (p, r->animverts[v], d);
		VectorMA (r->animverts[v], weight, d, r->animverts[v]);
	}
}

static void PlayerBend (ragdoll_t *r, entity_t *ent, float drop)
{
	balance_t *b = &r->balance;
	float h, bend, yaw;
	vec3_t forward;
	int v;

	yaw = DEG2RAD (ent->angles[YAW]);
	VectorSet (forward, cosf (yaw), sinf (yaw), 0);
	for (v=0 ; v<r->numverts ; v++)
	{
		// Fold forward at the knees, letting the hips sit back.
		// The soles keep their targets even during a running landing.
		h = b->legheight[v] / 255.0f;
		bend = drop * h * (5 * (1 - h) - 0.35f);
		VectorMA (r->animverts[v], bend, forward, r->animverts[v]);
		r->animverts[v][2] -= drop * h;
	}
}

// Record the speed on the way down. A rig created on the ground has
// no descent, and ordinary steps are below the landing threshold.
static void PlayerLanding (ragdoll_t *r, entity_t *ent, float dt)
{
	balance_t	*b = &r->balance;
	edict_t		*e;
	float		t, drop, recovery;

	if (!r->kept || !ENHANCED (cl_playerland) || !ENHANCED (r_lerpmodels)
		|| !CanPlantFeet (r->entnum) || dt > 0.1f || r->painwaiting || r->painfirst >= 0)
	{
		b->descent = b->landing = b->takeoff = b->preload = 0;
		b->grounded = false;
		return;
	}
	e = EDICT_NUM (r->entnum);
	if (!((int)e->v.flags & FL_ONGROUND))
	{
		// React on the first upward frame. No delay to the jump,
		// no push-off for a ledge drop or a rig born in midair.
		if (b->grounded && e->v.velocity[2] > 150)
			b->takeoff = 0.16f;
		b->grounded = false;
		if (b->takeoff > 0)
		{
			b->takeoff = max (0, b->takeoff - dt);
			t = 1 - b->takeoff / 0.16f;
			// Crouch into the first upward sample, then extend.
			PlayerBend (r, ent, (0.9f + sinf (M_PI * t)) * (1 - t));
		}
		b->preload = 0;
		b->descent = -e->v.velocity[2];
		b->landing = 0;
		return;
	}
	b->grounded = true;
	b->groundz = ent->origin[2];
	b->takeoff = 0;
	if (b->descent > 120)
	{
		b->landing = Clamp ((b->descent - 120) * 0.015f, 0, 4);
		b->landtime = 0;
	}
	b->descent = 0;
	if (!b->landing)
	{
		// Some input samples arrive before the server leaves the ground.
		// Never delay the jump or crouch repeatedly for a held button.
		float ready = e->v.button2 && ((int)e->v.flags & FL_JUMPRELEASED) ? 0.9f : 0;
		b->preload += Clamp (ready - b->preload, -dt * 12, dt * 24);
		if (b->preload)
			PlayerBend (r, ent, b->preload);
		return;
	}

	// Settle quickly and stand back up more slowly, without a bounce.
	b->landtime += dt;
	recovery = 0.14f + 0.04f * b->landing;
	if (b->landtime >= recovery)
	{
		b->landing = 0;
		return;
	}
	t = b->landtime / recovery;
	t = t < 0.3f ? t / 0.3f : (1 - t) / 0.7f;
	drop = b->landing * t * t * (3 - 2*t);
	PlayerBend (r, ent, drop);
}

// At low speed let one foot catch up at a time. The upper body
// still follows aim immediately, including across the yaw wrap.
static void PlayerTurn (ragdoll_t *r, entity_t *ent, float dt)
{
	balance_t *b = &r->balance;
	vec3_t d, vel;
	float yaw, delta, amount, lift, h, c, sn, angle;
	int i, v;

	if (!r->kept || !ENHANCED (cl_playerlean) || !ENHANCED (r_lerpmodels)
		|| !CanPlantFeet (r->entnum) || !((int)EDICT_NUM (r->entnum)->v.flags & FL_ONGROUND)
		|| r->painwaiting || r->painfirst >= 0 || dt > 0.1f)
	{
		b->turning = false;
		return;
	}
	VectorCopy (EDICT_NUM (r->entnum)->v.velocity, vel);
	vel[2] = 0;
	amount = Clamp (1 - Length (vel) / 110, 0, 1);
	yaw = DEG2RAD (ent->angles[YAW]);
	delta = remainderf (b->yaw - yaw, 2 * M_PI);
	b->yaw = yaw;
	if (!b->turning || !amount || fabsf (delta) > DEG2RAD (60))
	{
		b->turning = amount > 0;
		b->twist[0] = b->twist[1] = b->step = 0;
		return;
	}
	for (i=0 ; i<2 ; i++)
		b->twist[i] = Clamp (b->twist[i] + delta, -DEG2RAD (24), DEG2RAD (24));
	if (!b->step && (fabsf (b->twist[0]) > DEG2RAD (10) || fabsf (b->twist[1]) > DEG2RAD (10)))
	{
		b->swing = fabsf (b->twist[1]) > fabsf (b->twist[0]);
		b->step = 0.14f;
	}
	lift = 0;
	if (b->step > 0)
	{
		b->twist[b->swing] *= max (0, 1 - dt / b->step);
		b->step = max (0, b->step - dt);
		lift = 1.5f * sinf (M_PI * b->step / 0.14f);
	}
	else
	{
		for (i=0 ; i<2 ; i++)
			b->twist[i] *= expf (-dt * 5);
		if (fabsf (b->twist[0]) + fabsf (b->twist[1]) < 0.001f)
			return;
	}
	for (v=0 ; v<r->numverts ; v++)
	{
		unsigned part = 1u << r->influence[v].part[0];
		if (!(part & b->legs) && !(part & (1u << b->hips)))
			continue;
		i = (part & b->firstleg) ? 0 : 1;
		h = 1 - b->legheight[v] / 255.0f;
		angle = amount * (h * b->twist[i] + (1 - h) * 0.25f * (b->twist[0] + b->twist[1]));
		c = cosf (angle);
		sn = sinf (angle);
		VectorSubtract (r->animverts[v], ent->origin, d);
		r->animverts[v][0] = ent->origin[0] + c * d[0] - sn * d[1];
		r->animverts[v][1] = ent->origin[1] + sn * d[0] + c * d[1];
		if (i == b->swing)
			r->animverts[v][2] += amount * h * lift;
	}
}

// Probe the middle of each boot. Keep the clearance of the animated
// swing above its own tread. Don't reach down over a ledge or pull a
// leg through a wall. The trace also sees moving brush models.
static float FootFloor (float previous, vec3_t center, float base, float dt)
{
	vec3_t from, to;
	trace_t tr;
	float target = 0, k;

	VectorCopy (center, from);
	VectorCopy (center, to);
	from[2] = base + 13;
	to[2] = base - 13;
	CL_CameraTrace (from, to, &tr);
	if (!tr.startsolid && tr.fraction < 1 && tr.plane.normal[2] >= 0.7f)
		target = Clamp (tr.endpos[2] - base, -7, 9);
	if (fabsf (target) < 0.25f)
		target = 0;
	k = 1 - expf (-dt * (target > previous ? 30 : 16));
	return previous + k * (target - previous);
}

// Hold a low boot in world space during weight transfer. Release on
// lift or overreach and wait for a new step before catching it again.
static void FootContact (contact_t *foot, vec3_t center, float height,
	qboolean support, float dt, float scale, vec3_t offset)
{
	vec3_t d;
	float length;

	if (!support || height > 1.5f)
	{
		foot->time = 0;
		foot->released = false;
	}
	else if (!foot->released && height < 0.8f && !foot->time)
	{
		VectorAdd (center, foot->correction, foot->anchor);
		foot->time = 0.16f;
	}
	if (foot->time > 0)
	{
		VectorSubtract (foot->anchor, center, d);
		d[2] = 0;
		length = Length (d);
		foot->time = max (0, foot->time - dt);
		if (length > 4 || !foot->time)
		{
			foot->time = 0;
			foot->released = true;
		}
		else
			VectorCopy (d, foot->correction);
	}
	if (!foot->time)
		VectorScale (foot->correction, expf (-dt * 23), foot->correction);
	VectorMA (offset, scale, foot->correction, offset);
}

// The masks below use the original mesh proportions. Unknown models
// and different layouts continue through the ordinary live rig.
static void MonsterInit (ragdoll_t *r, aliashdr_t *hdr)
{
	static const struct { const char *name; int verts, frames; monsterkind_t kind; } models[] = {
		{"progs/soldier.mdl", 170, 114, MM_WALK},
		{"progs/enforcer.mdl", 222, 102, MM_WALK},
		{"progs/knight.mdl", 108, 97, MM_WALK},
		{"progs/hknight.mdl", 250, 166, MM_WALK},
		{"progs/zombie.mdl", 177, 198, MM_WALK},
		{"progs/shambler.mdl", 144, 94, MM_WALK},
		{"progs/ogre.mdl", 169, 147, MM_OGRE},
		{"progs/dog.mdl", 236, 86, MM_DOG},
		{"progs/demon.mdl", 143, 69, MM_FIEND},
		{"progs/shalrath.mdl", 208, 35, MM_VORE},
		{"progs/tarbaby.mdl", 130, 61, MM_SPAWN},
		{"progs/wizard.mdl", 80, 54, MM_SCRAG},
		{"progs/fish.mdl", 97, 66, MM_FISH}
	};
	monsterpose_t *m = &r->monster;
	entity_t ref = {0};
	unsigned mask = 0;
	int i, v, pose;
	float low = 1e9f;

	for (i=0 ; i<sizeof(models)/sizeof(models[0]) ; i++)
		if (hdr->numverts == models[i].verts && hdr->numframes == models[i].frames
			&& !strcmp (r->model->name, models[i].name))
		{
			m->kind = models[i].kind;
			break;
		}
	if (!m->kind || m->kind == MM_SPAWN || m->kind == MM_SCRAG || m->kind == MM_FISH)
		return;
	pose = StandPose (hdr);
	CapturePose (&ref, hdr, pose, pose, 0, standverts);
	m->feet = m->kind == MM_DOG ? 4 : m->kind == MM_VORE ? 3 : 2;
	for (v=0 ; v<r->numverts ; v++)
		low = min (low, standverts[v][2]);
	for (v=0 ; v<r->numverts ; v++)
	{
		float *p = standverts[v], h = p[2] - low;
		float shin = m->kind == MM_DOG ? 10 : 16;
		// Exclude the Ogre's saw and the Fiend's tail.
		if (h >= shin || (m->kind == MM_OGRE && p[0] < -17)
			|| (m->kind == MM_FIEND && p[0] < -8))
			continue;
		i = p[1] < 0;
		if (m->kind == MM_DOG && p[0] > 1)
			i += 2;
		if (m->kind == MM_VORE && p[0] < -10)
			i = 2;
		m->foot[v] = i;
		m->weight[v] = 255 * Clamp ((shin - h) / (shin - 3), 0, 1);
		if (m->weight[v] == 255)
			mask |= 1u << i;
	}
	if (mask != (1u << m->feet) - 1)
		m->kind = MM_NONE;
}

// Trigger once as an animated sole lowers. Hysteresis keeps a planted
// foot from repeatedly kicking a piece while the pose settles.
static void LitterFoot (ragdoll_t *r, int foot, vec3_t center, float height,
	float base, float speed, qboolean heavy)
{
	unsigned bit = 1u << foot;

	if (height > 1.5f)
		r->litterfeet &= ~bit;
	else if (height < 0.8f && !(r->litterfeet & bit))
	{
		r->litterfeet |= bit;
		if (speed > 24)
			R_LitterStep (center, base, heavy);
	}
}

// Keep the original order of the footfalls. Measure each sole separately
// so a diagonal pair of paws can land while the other two are swinging.
static void MonsterFeet (ragdoll_t *r, entity_t *ent, edict_t *e, float dt)
{
	monsterpose_t *m = &r->monster;
	vec3_t center[4] = {{0}}, offset[4] = {{0}};
	float low[4] = {1e9f,1e9f,1e9f,1e9f}, base = ent->origin[2] + e->v.mins[2];
	int count[4] = {0}, i, v;

	for (v=0 ; v<r->numverts ; v++)
		if (m->weight[v] == 255)
		{
			i = m->foot[v];
			VectorAdd (center[i], r->animverts[v], center[i]);
			low[i] = min (low[i], r->animverts[v][2]);
			count[i]++;
		}
	for (i=0 ; i<m->feet ; i++)
	{
		float height = low[i] - base;
		VectorScale (center[i], 1.0f / count[i], center[i]);
		if (!e->v.groundentity)
			FootContact (&m->contact[i], center[i], height, true, dt, 1, offset[i]);
		else
			memset (&m->contact[i], 0, sizeof(m->contact[i]));
		VectorAdd (center[i], offset[i], center[i]);
		LitterFoot (r, i, center[i], height, base, fabsf (m->speed), e->v.maxs[0] >= 24);
		m->floor[i] = FootFloor (m->floor[i], center[i], base, dt);
		// Close small gaps only. Preserve the lift of the authored stride.
		offset[i][2] = m->floor[i] - Clamp (height, -2, 1) * Clamp ((3 - height) / 2, 0, 1);
	}
	for (v=0 ; v<r->numverts ; v++)
		if (m->weight[v])
			VectorMA (r->animverts[v], m->weight[v] / 255.0f, offset[m->foot[v]], r->animverts[v]);
}

// The original swim frames already contain the traveling tail wave.
// Add steering lag at the tail and follow the climb or dive. A hovering
// Scrag banks with its turn and lets its hanging body trail the head.
static void MonsterSteer (ragdoll_t *r, entity_t *ent, float yaw)
{
	monsterpose_t *m = &r->monster;
	vec3_t side, forward, d;
	float x, y, w;
	int v;

	VectorSet (forward, cosf (yaw), sinf (yaw), 0);
	VectorSet (side, -forward[1], forward[0], 0);
	for (v=0 ; v<r->numverts ; v++)
	{
		VectorSubtract (r->animverts[v], ent->origin, d);
		x = DotProduct (forward, d);
		y = DotProduct (side, d);
		if (m->kind == MM_FISH)
		{
			w = Clamp (-x / 30, 0, 1);
			VectorMA (r->animverts[v], x * m->turn * w, side, r->animverts[v]);
			r->animverts[v][2] += x * m->rise * 0.12f;
		}
		else
		{
			w = Clamp ((18 - d[2]) / 42, 0, 1);
			VectorMA (r->animverts[v], 12 * w * m->turn, side, r->animverts[v]);
			r->animverts[v][2] += y * m->turn * 0.35f - w * m->rise * 2;
		}
	}
}

static qboolean MonsterMoves (ragdoll_t *r, const char *name, int flags)
{
	monsterkind_t kind = r->monster.kind;

	if (kind == MM_FISH)
		return (flags & FL_SWIM) && !strcmp (name, "swim");
	if (kind == MM_SCRAG)
		return (flags & FL_FLY) && (!strcmp (name, "hover") || !strcmp (name, "fly"));
	if (!CanPlantFeet (r->entnum))
		return false;
	if (kind == MM_SPAWN && (!strcmp (name, "jump") || !strcmp (name, "fly")))
		return true;
	if ((kind == MM_DOG || kind == MM_FIEND) && !strcmp (name, "leap"))
		return true;
	return !strcmp (name, "stand") || !strcmp (name, "walk") || !strcmp (name, "run")
		|| !strcmp (name, "runb") || !strcmp (name, "prowl_");
}

static void MonsterMotion (ragdoll_t *r, entity_t *ent, aliashdr_t *hdr, vec3_t travel, float dt)
{
	monsterpose_t *m = &r->monster;
	edict_t *e;
	char name[16];
	float yaw, turn, k, drop = 0, speed, forwardSpeed;
	vec3_t forward, d;
	int v, flags;
	qboolean grounded;

	if (!r->kept || !ENHANCED (cl_monstermotion) || !ENHANCED (r_lerpmodels)
		|| !sv.active || r->entnum >= sv.num_edicts || dt <= 0 || dt > 0.1f
		|| ent->frame < 0 || ent->frame >= hdr->numframes || Length (travel) > 64
		|| r->painwaiting || r->painfirst >= 0)
		goto reset;
	e = EDICT_NUM (r->entnum);
	flags = (int)e->v.flags;
	if (e->free || !(flags & FL_MONSTER) || (flags & FL_CLIENT) || e->v.deadflag || e->v.health <= 0)
		goto reset;
	FramePrefix (hdr->frames[ent->frame].name, name);
	if (!MonsterMoves (r, name, flags))
		goto reset;
	yaw = DEG2RAD (ent->angles[YAW]);
	turn = m->active ? remainderf (m->yaw - yaw, 2 * M_PI) : 0;
	m->yaw = yaw;
	m->active = true;
	k = 1 - expf (-dt * 12);
	m->turn = fabsf (turn) > DEG2RAD (65) ? 0 :
		Clamp (m->turn * (1 - k) + turn * 0.5f, -DEG2RAD (10), DEG2RAD (10));
	m->rise += k * (Clamp (travel[2] / (dt * 150), -1, 1) - m->rise);
	if (m->kind == MM_FISH || m->kind == MM_SCRAG)
	{
		MonsterSteer (r, ent, yaw);
		return;
	}
	grounded = (flags & FL_ONGROUND) != 0;
	if (!grounded)
	{
		r->litterfeet = 0;
		memset (m->contact, 0, sizeof(m->contact));
		memset (m->floor, 0, sizeof(m->floor));
		m->fall = max (m->fall, -e->v.velocity[2]);
		m->grounded = false;
		m->speed = m->cruise = 0;
		m->land = 0;
		if (m->kind != MM_SPAWN)
			return;
	}
	else
	{
		if (!m->grounded && m->fall > 100)
		{
			m->land = Clamp ((m->fall - 100) / 220, 0, 1);
			m->age = 0;
		}
		m->grounded = true;
		m->fall = 0;
		m->age += dt;
		if (m->age < 0.24f)
			drop = m->land * sinf (M_PI * m->age / 0.24f);
		else
			m->land = 0;
		if (m->feet)
			MonsterFeet (r, ent, e, dt);
	}
	VectorSet (forward, cosf (yaw), sinf (yaw), 0);
	// QuakeC walkers move in steps, often with zero edict velocity.
	// Filter observed travel rather than driving lean from each step.
	forwardSpeed = Clamp (DotProduct (forward, travel) / dt, -300, 300);
	m->speed += k * (forwardSpeed - m->speed);
	m->cruise += (1 - expf (-dt * 4)) * (m->speed - m->cruise);
	speed = Clamp ((m->speed - m->cruise) / 90, -1, 1);
	for (v=0 ; v<r->numverts ; v++)
	{
		float h = 1 - m->weight[v] / 255.0f;
		VectorSubtract (r->animverts[v], ent->origin, d);
		if (m->kind == MM_SPAWN)
		{
			float squash = grounded ? 0.14f * drop : -0.06f * fabsf (m->rise);
			r->animverts[v][0] += d[0] * squash * 0.5f;
			r->animverts[v][1] += d[1] * squash * 0.5f;
			r->animverts[v][2] -= (d[2] - (grounded ? e->v.mins[2] : 0)) * squash;
		}
		else
		{
			float twist = 0.35f * m->turn * h;
			r->animverts[v][0] -= d[1] * twist;
			r->animverts[v][1] += d[0] * twist;
			VectorMA (r->animverts[v], h * speed * 0.8f, forward, r->animverts[v]);
			r->animverts[v][2] -= h * drop * 2;
		}
	}
	return;

reset:
	if (m->active)
		r->balance.settle = 0;
	m->active = m->grounded = false;
	m->cruise = m->speed = m->turn = m->rise = m->land = m->fall = 0;
	memset (m->contact, 0, sizeof(m->contact));
	memset (m->floor, 0, sizeof(m->floor));
}

/*
=============================================================================

QUAKE II'S BODIES IN MOTION

id's frames lead, ten a second and smoothed, and say nothing of the ground,
of a turn or of a change of speed.  That's put on them here, on the vertices,
before the rig's parts are fitted: the feet find the floor under each of them
and stay where they're put, stepping round after a turn; the body leans into
a change of speed, trails a turn with its weapon and gives at the knees when
it lands.  What flies banks, and what swims lets its tail follow.

Nothing of it goes by a model's own frames or vertices but where its feet are,
as it stands.  It all comes from how the body travels and turns, so it's the
same for players and bots on any game's maps as in the campaign.  It eases off
for pain, for anything that takes the body off its feet, and with the settings
that Quake's players (cl_playerfeet, cl_playerlean, cl_playerland) and its
monsters (cl_monstermotion) have.

=============================================================================
*/

#define	Q2_ALOFT		0.08f		// seconds for the feet to let go of the ground, or take hold
#define	Q2_EASE			0.12f		// and for all of it to come and go
#define	Q3_FLINCH		14.0f		// how quickly Quake III's come back from a hit

// Toward a place as a spring would go, at any frame rate: its damping is
// 1 where it only just doesn't pass it
static void Spring (float *at, float *speed, float to, float rate, float damping, float dt)
{
	*speed = (*speed + dt * rate * rate * (to - *at)) / (1 + 2 * damping * rate * dt + rate * rate * dt * dt);
	*at += *speed * dt;
}

/*
================
Q2MotionInit

Which vertices are of its feet and legs, from how it stands: the parts that
reach the floor, and what they hang from up to where the legs meet
================
*/
static void Q2MotionInit (ragdoll_t *r, aliashdr_t *hdr)
{
	static const struct { const char *name; q2kind_t kind; int feet; } models[] = {
		{Q2_BODIES, Q2M_WALKS, 2},
		{Q3_RAGDOLL, Q2M_WALKS, 2},
		{Q2_PLAIN "models/monsters/soldier/", Q2M_WALKS, 2},
		{Q2_PLAIN "models/monsters/infantry/", Q2M_WALKS, 2},
		{Q2_PLAIN "models/monsters/gunner/", Q2M_WALKS, 2},
		{Q2_PLAIN "models/monsters/berserk/", Q2M_WALKS, 2},
		{Q2_PLAIN "models/monsters/gladiatr/", Q2M_WALKS, 2},
		{Q2_PLAIN "models/monsters/bitch/", Q2M_WALKS, 2},
		{Q2_PLAIN "models/monsters/medic/", Q2M_WALKS, 2},
		{Q2_PLAIN "models/monsters/brain/", Q2M_WALKS, 2},
		{Q2_PLAIN "models/monsters/tank/", Q2M_WALKS, 2},
		{Q2_PLAIN "models/monsters/insane/", Q2M_WALKS, 2},
		{Q2_PLAIN "models/monsters/mutant/", Q2M_WALKS, 2},
		{Q2_PLAIN "models/monsters/parasite/", Q2M_WALKS, 4},
		{Q2_PLAIN "models/monsters/flyer/", Q2M_FLIES, 0},
		{Q2_PLAIN "models/monsters/float/", Q2M_FLIES, 0},
		{Q2_PLAIN "models/monsters/hover/", Q2M_FLIES, 0},
		{Q2_PLAIN "models/monsters/flipper/", Q2M_SWIMS, 0}
	};
	const rprofile_t	*p = r->profile;
	q2pose_t	*m = &r->q2;
	entity_t	level = {0};
	unsigned	leg[4] = {0}, legs = 0, shared = 0;
	int			i, j, k, n, at, v, pose, foot[4];
	float		low[RAG_MAXPARTS], x[RAG_MAXPARTS], y[RAG_MAXPARTS], count[RAG_MAXPARTS], top = -1e9f, h, c;

	for (i=0 ; i<(int)(sizeof(models)/sizeof(models[0])) ; i++)
		if (!strncmp (r->model->name, models[i].name, strlen (models[i].name)))
			break;
	if (i == sizeof(models)/sizeof(models[0]))
		return;
	m->kind = models[i].kind;
	pose = StandPose (hdr);
	CapturePose (&level, hdr, pose, pose, 0, standverts);
	m->sole = 1e9f;
	for (v=0 ; v<r->numverts ; v++)
	{
		m->sole = min (m->sole, standverts[v][2]);
		top = max (top, standverts[v][2]);
	}
	m->tall = max (top - m->sole, 1);
	m->hips = m->sole + 0.45f * m->tall;
	if (m->kind == Q2M_SWIMS)
	{	// from the middle to the end of the tail
		h = 0;
		for (v=0 ; v<r->numverts ; v++)
			h = min (h, standverts[v][0]);
		for (v=0 ; v<r->numverts ; v++)
			m->upper[v] = 255 * Clamp (standverts[v][0] / min (h, -1), 0, 1);
	}
	if (m->kind != Q2M_WALKS)
		return;

	// the lowest parts, one to each side, or to each corner
	for (i=0 ; i<r->numparts ; i++)
	{
		low[i] = 1e9f;
		x[i] = y[i] = count[i] = 0;
	}
	for (v=0 ; v<r->numverts ; v++)
	{
		k = r->influence[v].part[0];
		low[k] = min (low[k], standverts[v][2]);
		if (standverts[v][2] < m->sole + 0.12f * m->tall)
		{
			x[k] += standverts[v][0];
			y[k] += standverts[v][1];
			count[k]++;
		}
	}
	h = c = 0;
	n = 0;
	for (i=0 ; i<r->numparts ; i++)
		if (count[i])
		{
			h += x[i] / count[i];
			c += y[i] / count[i];
			n++;
		}
	h /= max (n, 1);
	c /= max (n, 1);			// it may stand turned, to one side
	n = models[0].feet;
	for (i=0 ; i<(int)(sizeof(models)/sizeof(models[0])) ; i++)
		if (!strncmp (r->model->name, models[i].name, strlen (models[i].name)))
			n = models[i].feet;
	for (j=0 ; j<n ; j++)
	{
		foot[j] = -1;
		for (i=0 ; i<r->numparts ; i++)
			if (count[i] > 1 && i != p->gibcore && i != p->head && (y[i] / count[i] < c) == (j & 1) && (n == 2 || (x[i] / count[i] > h) == (j >> 1))
				&& (foot[j] < 0 || low[i] < low[foot[j]]))
				foot[j] = i;
		if (foot[j] < 0)
		{
			Con_DPrintf ("motion: %s has no foot %i\n", r->model->name, j);
			return;			// it leans, and no more
		}
	}

	// each leg up to where it meets another, or the trunk
	for (j=0 ; j<n ; j++)
	{
		at = foot[j];
		for (i=0 ; i<r->numparts && at != p->gibcore ; i++)
		{
			leg[j] |= 1u << at;
			k = HangsFrom (p, at);
			if (k < 0)
				break;
			at = p->joints[k].proximal;
		}
		shared |= legs & leg[j];
		legs |= leg[j];
	}
	for (j=0 ; j<n ; j++)
		leg[j] &= ~shared;
	for (i=0 ; i<r->numparts ; i++)
	{	// and whatever hangs from it: toes, plates
		if (legs & (1u << i))
			continue;
		for (at=i, k=0 ; k<r->numparts && at != p->gibcore && HangsFrom (p, at) >= 0 ; k++)
		{
			at = p->joints[HangsFrom (p, at)].proximal;
			for (j=0 ; j<n && !(leg[j] & (1u << at)) ; j++)
				;
			if (j < n)
			{
				leg[j] |= 1u << i;
				break;
			}
			if (shared & (1u << at))
				break;
		}
	}
	for (j=0, legs=0 ; j<n ; j++)
		legs |= leg[j];
	m->pelvis = shared;
	top = m->sole;
	for (v=0 ; v<r->numverts ; v++)
		if (legs & (1u << r->influence[v].part[0]))
			top = max (top, standverts[v][2]);
	m->hips = Clamp (top, m->sole + 0.2f * m->tall, m->sole + 0.6f * m->tall);
	for (v=0 ; v<r->numverts ; v++)
	{
		k = r->influence[v].part[0];
		for (j=0 ; j<n && !(leg[j] & (1u << k)) ; j++)
			;
		if (j == n)
			continue;
		m->leg[v] = j + 1;
		h = 0.06f * m->tall;
		m->low[v] = 255 * Clamp ((m->hips - standverts[v][2]) / max (m->hips - m->sole - h, 1), 0, 1);
		if (k == foot[j] && standverts[v][2] < m->sole + 2 * h)
			m->low[v] = 255;
		m->tread[v] = k == foot[j] && standverts[v][2] < m->sole + h;
	}
	for (j=0 ; j<n ; j++)
	{	// the same angle takes a long stance further
		for (v=0, k=0, h=c=0 ; v<r->numverts ; v++)
			if (m->tread[v] && m->leg[v] == j + 1)
			{
				h += standverts[v][0];
				c += standverts[v][1];
				k++;
			}
		if (!k)
			return;
		m->stance[j] = max (hypotf (h, c) / k, 0.1f * m->tall);
		m->most[j] = Clamp (0.2f * m->tall / m->stance[j], DEG2RAD (6), DEG2RAD (22));
	}
	m->feet = n;
	Con_DPrintf ("motion: %s, %i feet, hips %.0f of %.0f up\n", r->model->name, n, m->hips - m->sole, m->tall);
}

/*
================
Q2MotionUpper

How much of its body's own way above the hips a vertex has.  Then that and
how much of its foot's it has are spread over the mesh, so that where a leg
joins it bends and doesn't tear.
================
*/
static void Q2MotionUpper (ragdoll_t *r, aliashdr_t *hdr)
{
	static float	low[MAX_RAGVERTS], upper[MAX_RAGVERTS], sum[2][MAX_RAGVERTS], count[MAX_RAGVERTS];
	const mtriangle_t	*tris = (mtriangle_t *)((byte *)hdr + hdr->srctris);
	const short	*weld = r->profile->weld;
	q2pose_t	*m = &r->q2;
	float		h = 0.12f * m->tall;
	int			i, j, k, v, a, b;

	if (m->kind != Q2M_WALKS)
		return;
	for (v=0 ; v<r->numverts ; v++)
	{
		k = r->influence[v].part[0];
		low[v] = m->low[v];
		upper[v] = m->leg[v] ? 0 : k != r->profile->trunk && !(m->pelvis & (1u << k)) && m->feet ? 255
			: 255 * Clamp ((standverts[v][2] - m->hips) / h + (m->feet ? 0.5f : 0), 0, 1);
	}
	for (i=0 ; i<6 && m->feet ; i++)
	{
		memset (sum, 0, sizeof(sum));
		memset (count, 0, sizeof(count));
		for (j=0 ; j<r->numtris ; j++)
			for (k=0 ; k<3 ; k++)
			{
				a = tris[j].vertindex[k];
				b = tris[j].vertindex[(k + 1) % 3];
				if (weld)
				{
					a = weld[a];
					b = weld[b];
				}
				sum[0][a] += low[b];	sum[0][b] += low[a];
				sum[1][a] += upper[b];	sum[1][b] += upper[a];
				count[a]++;				count[b]++;
				if (m->leg[a] && !m->leg[b])
					m->leg[b] = m->leg[a];
				else if (m->leg[b] && !m->leg[a])
					m->leg[a] = m->leg[b];
			}
		for (v=0 ; v<r->numverts ; v++)
			if (count[v] && !m->tread[v])
			{
				low[v] = 0.5f * (low[v] + sum[0][v] / count[v]);
				upper[v] = 0.5f * (upper[v] + sum[1][v] / count[v]);
			}
	}
	for (v=0 ; v<r->numverts ; v++)
	{
		a = weld ? weld[v] : v;
		m->leg[v] = low[a] >= 1 ? m->leg[a] : 0;
		m->low[v] = low[a];
		m->upper[v] = upper[a];
	}
}

// CanPlantFeet, and on the ground now: Quake II's own game has said so
// already, but in an arena those who only could stand may be in the air
static qboolean Q2OnGround (int entnum)
{
	return CanPlantFeet (entnum) && (q2n_active || q3n_active || ((int)EDICT_NUM (entnum)->v.flags & FL_ONGROUND));
}

// Off its feet, or somewhere else: none of the last step is left
static void Q2FeetFree (q2pose_t *m)
{
	memset (m->planted, 0, sizeof(m->planted));
	memset (m->held, 0, sizeof(m->held));
	memset (m->floor, 0, sizeof(m->floor));
	memset (m->twist, 0, sizeof(m->twist));
	m->step = m->drop = m->still = 0;
}

// A foot stays where it's put for as long as its frames have it down, though
// it be dragged once they have it much further on; then it catches up
static void Q2Plant (q2pose_t *m, int i, vec3_t center, float height, qboolean down, float share, float dt, vec3_t offset)
{
	float	reach = 0.09f * m->tall, dist;
	vec3_t	d;

	if (!down || height > 0.03f * m->tall)
		m->planted[i] = false;
	else if (!m->planted[i] && height < 0.015f * m->tall)
	{
		VectorAdd (center, m->held[i], m->put[i]);
		m->planted[i] = true;
	}
	if (m->planted[i])
	{
		VectorSubtract (m->put[i], center, d);
		d[2] = 0;
		dist = Length (d);
		if (dist > reach)
		{
			VectorScale (d, reach / dist, d);
			VectorAdd (center, d, m->put[i]);
		}
		VectorCopy (d, m->held[i]);
	}
	else
		VectorScale (m->held[i], expf (-dt * 12), m->held[i]);
	VectorScale (m->held[i], share, offset);
}

/*
================
Q2Feet

Each foot to the floor under it and held where it's put; the body lower where
one has further to go, and the knee bent of the one that hasn't; and, when it
turns without going anywhere, one after another brought round.  "speed" is
as it's smoothed: its game moves it in steps, ten a second.
================
*/
static void Q2Feet (ragdoll_t *r, entity_t *ent, qboolean plant, float speed, float turned, float weight, float dt)
{
	q2pose_t	*m = &r->q2;
	vec3_t		center[4] = {{0}}, offset[4] = {{0}}, forward, d;
	float		sole[4], base = ent->origin[2] + m->sole, yaw = DEG2RAD (ent->angles[YAW]), slow, most, lift[4] = {0}, out[4] = {0}, c, sn, h, bend, down;
	int			count[4] = {0}, i, v;

	if (IS_QUAKE3 (r->model->name))
		yaw = DEG2RAD (r->q3yaw[0]);
	VectorSet (forward, cosf (yaw), sinf (yaw), 0);

	// left behind by a turn, till each has its step
	m->still = Clamp (m->still + (speed < 50 ? dt : -dt) / 0.15f, 0, 1);
	slow = m->still * m->still * (3 - 2 * m->still);
	if (!slow)
	{
		memset (m->twist, 0, sizeof(m->twist));
		m->step = 0;
	}
	most = 0;
	for (i=0 ; i<m->feet ; i++)
	{
		m->twist[i] = Clamp (m->twist[i] - turned, -m->most[i], m->most[i]);
		if (!m->step && fabsf (m->twist[i]) > max (most, 0.4f * m->most[i]))
		{
			most = fabsf (m->twist[i]);
			m->swing = i;
		}
	}
	if (!m->step && most)
		m->step = Q2_STEP;
	if (m->step > 0)
	{
		m->twist[m->swing] *= max (0, 1 - dt / m->step);
		m->step = max (0, m->step - dt);
		lift[m->swing] = 0.045f * m->tall * sinf (M_PI * m->step / Q2_STEP);
	}
	else
		for (i=0 ; i<m->feet ; i++)
			m->twist[i] *= expf (-dt * 4);
	for (v=0 ; v<r->numverts ; v++)
		if (m->tread[v])
		{
			i = m->leg[v] - 1;
			out[i] += hypotf (r->animverts[v][0] - ent->origin[0], r->animverts[v][1] - ent->origin[1]);
			count[i]++;
		}
	for (i=0 ; i<m->feet ; i++)
	{	// one flung out wide would be swept across the floor by it
		if (count[i])
			out[i] = min (1, 1.5f * m->stance[i] * count[i] / max (out[i], 1));
		count[i] = 0;
	}
	for (v=0 ; v<r->numverts ; v++)
		if (m->leg[v])
		{
			i = m->leg[v] - 1;
			h = m->low[v] / 255.0f * weight * slow;
			c = cosf (h * out[i] * m->twist[i]);
			sn = sinf (h * out[i] * m->twist[i]);
			VectorSubtract (r->animverts[v], ent->origin, d);
			r->animverts[v][0] = ent->origin[0] + c * d[0] - sn * d[1];
			r->animverts[v][1] = ent->origin[1] + sn * d[0] + c * d[1];
			r->animverts[v][2] += h * lift[i];
		}

	for (i=0 ; i<4 ; i++)
		sole[i] = 1e9f;
	for (v=0 ; v<r->numverts ; v++)
		if (m->tread[v])
		{
			i = m->leg[v] - 1;
			VectorAdd (center[i], r->animverts[v], center[i]);
			sole[i] = min (sole[i], r->animverts[v][2]);
			count[i]++;
		}
	down = 0;
	for (i=0 ; i<m->feet ; i++)
	{
		if (!count[i])
			return;
		VectorScale (center[i], 1.0f / count[i], center[i]);
		// (a run covers more ground than its stride does)
		Q2Plant (m, i, center[i], sole[i] - base, plant && (!m->step || m->swing != i), Clamp ((240 - speed) / 80, 0, 1), dt, offset[i]);
		VectorAdd (center[i], offset[i], center[i]);
		if (plant)
			m->floor[i] = FootFloor (m->floor[i], center[i], base, dt);
		else
			m->floor[i] *= expf (-dt * 16);
		down = min (down, m->floor[i]);
	}
	m->drop += (1 - expf (-dt * 16)) * (down - m->drop);
	for (v=0 ; v<r->numverts ; v++)
	{
		r->animverts[v][2] += weight * m->drop;
		if (!m->leg[v])
			continue;
		i = m->leg[v] - 1;
		h = m->low[v] / 255.0f;
		bend = m->floor[i] - m->drop;		// how much shorter its leg is than its frames have it
		VectorMA (r->animverts[v], h * weight, offset[i], r->animverts[v]);
		r->animverts[v][2] += h * weight * bend;
		VectorMA (r->animverts[v], h * (1 - h) * weight * 1.6f * max (bend, 0), forward, r->animverts[v]);
	}
}

/*
================
Q2Motion

After the animation's put in animverts, and before the parts are fitted to it
================
*/
static void Q2Motion (ragdoll_t *r, entity_t *ent, aliashdr_t *hdr, vec3_t travel, float dt)
{
	q2pose_t	*m = &r->q2;
	qboolean	player = PlayerBody (r->model), quake3 = IS_QUAKE3 (r->model->name), stands, plant, leans, lands, shoots;
	char		name[16];
	float		yaw, turned, k, most, c, sn, h, s, drop, w, ground, rot[3][3], q[4];
	vec3_t		vel, d, e, want, forward, side, pivot;
	int			i, v;

	if (!m->kind || dt <= 0)
		return;
	// Quake III's torso waits for its view to turn some way and then swings
	// round after it, and its legs after that: its gun trails the swing
	yaw = DEG2RAD (quake3 ? r->q3yaw[1] : ent->angles[YAW]);
	turned = m->began ? remainderf (yaw - m->yaw, 2 * M_PI) : 0;
	m->yaw = yaw;
	if (!m->began || dt > 0.1f || Length (travel) > 64)
	{	// new here, or taken elsewhere
		Q2FeetFree (m);
		VectorClear (m->fast);
		VectorClear (m->slow);
		VectorClear (m->lean);
		VectorClear (m->leanspeed);
		if (m->began)
		{	// (one new here may be so for a hit)
			VectorClear (m->flinch);
			VectorClear (m->flinchspeed);
		}
		m->trail = m->trailspeed = m->land = m->landspeed = m->fall = m->bank = m->bankspeed = m->weight = 0;
		m->grounded = false;
		if (!m->began)
			m->ground = Q2OnGround (r->entnum);
		m->began = true;
		m->fresh = true;
		return;
	}
	VectorScale (travel, 1 / dt, vel);
	if (m->fresh)
	{	// as it goes already, which is no change
		VectorCopy (vel, m->fast);
		VectorCopy (vel, m->slow);
		m->fresh = false;
	}

	// what its frames are of, and whether they're to be left alone
	name[0] = 0;
	if (ent->frame >= 0 && ent->frame < hdr->numframes)
		FramePrefix (hdr->frames[ent->frame].name, name);
	shoots = quake3 ? r->q3shoots : strstr (name, "att") || strstr (name, "fire") || strstr (name, "shoot") || strstr (name, "tak");
	k = r->kept && ENHANCED (r_lerpmodels) && (player || ENHANCED (cl_monstermotion)) && !r->painwaiting && r->painfirst < 0
		&& !strstr (name, "pain") && !strstr (name, "death") && strncmp (name, "cr_", 3) && strcmp (name, "crawl")
		&& strcmp (name, "down") && strcmp (name, "uptodn");
	m->weight = Clamp (m->weight + (k ? dt : -dt) / Q2_EASE, 0, 1);
	w = m->weight * m->weight * (3 - 2 * m->weight);
	leans = !player || ENHANCED (cl_playerlean);
	plant = !player || ENHANCED (cl_playerfeet);
	lands = !player || ENHANCED (cl_playerland);

	// It's seen up to a tenth of a second after its game has moved it, and
	// may be on the ground there before it's seen to be.
	stands = Q2OnGround (r->entnum) && (m->grounded || vel[2] > -100);
	VectorSet (forward, cosf (yaw), sinf (yaw), 0);
	VectorSet (side, -forward[1], forward[0], 0);

	// Its speed as it was a moment ago, and a little longer ago: what's
	// between them is a change, and the unevenness of a stride hardly is.
	for (i=0 ; i<3 ; i++)
	{
		m->fast[i] += (1 - expf (-dt * 17)) * (vel[i] - m->fast[i]);
		m->slow[i] += (1 - expf (-dt * 4)) * (vel[i] - m->slow[i]);
	}
	most = player ? 150 : 110;
	VectorSubtract (m->fast, m->slow, d);
	d[2] = 0;
	VectorClear (want);
	if (leans && k && (stands || m->kind != Q2M_WALKS))
		VectorScale (d, DEG2RAD (m->kind == Q2M_FLIES ? 14 : 8) / max (most, 2 * Length (d)), want);
	for (i=0 ; i<2 ; i++)
	{
		Spring (&m->lean[i], &m->leanspeed[i], want[i], 17, 0.65f, dt);
		Spring (&m->flinch[i], &m->flinchspeed[i], 0, Q3_FLINCH, 0.7f, dt);
	}

	// Its weapon and shoulders come round after its hips.  A shot goes
	// where it's aimed, and so do they.
	if (fabsf (turned) > DEG2RAD (60))
		turned = 0;
	if (leans)
		m->trail -= turned * (shoots ? 0.12f : 0.4f);
	Spring (&m->trail, &m->trailspeed, 0, shoots ? 18 : 11, 0.6f, dt);
	h = DEG2RAD (m->kind == Q2M_SWIMS ? 22 : player ? 8 : 10);
	if (fabsf (m->trail) > h)
	{
		m->trail = Clamp (m->trail, -h, h);
		m->trailspeed = 0;
	}
	m->turn += (1 - expf (-dt * 8)) * (turned / dt - m->turn);
	Spring (&m->bank, &m->bankspeed, m->kind != Q2M_WALKS && leans ? Clamp (-0.16f * m->turn, -DEG2RAD (16), DEG2RAD (16)) : 0, 7, 0.8f, dt);

	// coming down, and what that does to the knees
	if (m->kind == Q2M_WALKS)
	{
		if (!stands)		// the floor cuts the last tenth of a second short
			m->fall = max (-vel[2], m->fall * expf (-dt * 1.5f));
		else if (!m->grounded && m->fall > 80 && lands)
			m->landspeed += Clamp ((m->fall - 80) * 0.0005f, 0, 0.1f) * m->tall * 12 * 2.2f;
		if (stands)
			m->fall = 0;
		m->grounded = stands;
		Spring (&m->land, &m->landspeed, 0, 12, 0.8f, dt);
	}
	m->ground = Clamp (m->ground + (stands ? dt : -dt) / Q2_ALOFT, 0, 1);
	if (!m->ground || !w)
		Q2FeetFree (m);
	if (!w && Length (m->flinch) < 0.001f)
		return;

	ground = w * m->ground;
	if (m->feet && ground)
		Q2Feet (r, ent, plant, hypotf (m->fast[0], m->fast[1]), leans && !quake3 ? turned : 0, ground, dt);	// (Quake III's own legs step round)
	drop = m->feet ? w * Clamp (m->land, -0.02f * m->tall, 0.12f * m->tall) : 0;
	if (drop)
		for (v=0 ; v<r->numverts ; v++)
		{
			h = m->leg[v] ? 1 - m->low[v] / 255.0f : 1;
			r->animverts[v][2] -= h * drop;
			if (m->leg[v])
				VectorMA (r->animverts[v], h * (1 - h) * 3 * drop, forward, r->animverts[v]);
		}

	// The rest of it turns as one about its hips: over them into a change of
	// speed or the give of a landing, and round them after a turn.
	VectorScale (m->lean, w, d);
	VectorAdd (d, m->flinch, d);
	if (drop)
		VectorMA (d, DEG2RAD (45) * drop / m->tall, forward, d);
	if (m->kind != Q2M_WALKS)
		VectorMA (d, w * m->bank, side, d);
	s = Length (d);
	c = w * m->trail;
	if (s < 0.0002f && fabsf (c) < 0.0002f)
		return;
	h = s > 0 ? sinf (s * 0.5f) / s : 0;
	VectorSet (q, -d[1] * h, d[0] * h, 0);
	q[3] = cosf (s * 0.5f);
	QuatToMat (q, rot);
	VectorCopy (ent->origin, pivot);
	if (m->kind == Q2M_WALKS)
		pivot[2] += m->hips + (m->feet ? ground * m->drop : 0) - drop;
	for (v=0 ; v<r->numverts ; v++)
	{
		h = m->kind == Q2M_FLIES ? 1 : m->upper[v] / 255.0f;
		VectorSubtract (r->animverts[v], pivot, d);
		if (h || m->kind == Q2M_SWIMS)
		{
			s = c * h * (r->influence[v].part[0] == r->profile->head && m->kind == Q2M_WALKS ? 0.4f : 1);
			sn = sinf (s);
			s = cosf (s);
			VectorSet (e, d[0] * s - d[1] * sn, d[0] * sn + d[1] * s, d[2]);
			MatVec (rot, e, want);
			if (m->kind == Q2M_SWIMS)
				h = 1;
			for (i=0 ; i<3 ; i++)
				r->animverts[v][i] = pivot[i] + d[i] + (want[i] - d[i]) * h;
		}
	}
}

// Redirect some of the fore/aft stride into the direction of travel.
// Keep the feet apart and move the knees less than the boots.
static void PlayerStride (ragdoll_t *r, entity_t *ent, edict_t *e, float speed, float dt)
{
	balance_t *b = &r->balance;
	vec3_t center[2] = {{0}}, forward, side, d, offset[2];
	float yaw, across = 0, backward = 0, reverse = 0, k, h, reach, width, scale, floor;
	float split, bank, roll;
	float sole[2] = {1e9f, 1e9f}, base = ent->origin[2] + e->v.mins[2];
	qboolean contacts = ENHANCED (cl_playerfeet) && !e->v.groundentity && !b->swim.weight;
	int count[2] = {0}, i, v;

	b->strideyaw = 0;
	scale = Clamp ((280 - speed) / 80, 0, 1) * (1 - b->swim.weight);
	if (!scale || !contacts)
	{
		b->reversing = false;
		memset (b->contact, 0, sizeof(b->contact));
	}
	for (v=0 ; v<r->numverts ; v++)
		for (i=0 ; i<2 ; i++)
			if (r->influence[v].part[0] == b->foot[i])
			{
				sole[i] = min (sole[i], r->animverts[v][2]);
				VectorAdd (center[i], r->animverts[v], center[i]);
				count[i]++;
			}
	if (!count[0] || !count[1])
		return;
	for (i=0 ; i<2 ; i++)
		VectorScale (center[i], 1.0f / count[i], center[i]);
	if (!b->swim.weight)
		for (i=0 ; i<2 ; i++)
			LitterFoot (r, i, center[i], sole[i] - base, base, speed, false);
	if (!scale)
	{
		b->floor[0] = b->floor[1] = b->lateral = b->shorten = 0;
		return;
	}
	yaw = DEG2RAD (ent->angles[YAW]);
	VectorSet (forward, cosf (yaw), sinf (yaw), 0);
	VectorSet (side, -forward[1], forward[0], 0);
	if ((ent->walking || b->fire.stride) && speed > 24 && ENHANCED (cl_playerlean))
	{
		across = DotProduct (side, e->v.velocity) / speed;
		backward = -DotProduct (forward, e->v.velocity) / speed;
		if (backward > 0.35f)
			across = -across;
		backward = Clamp ((backward - 0.35f) / 0.65f, 0, 1);
		if (b->tracking)
			reverse = Clamp (-DotProduct (b->velocity, e->v.velocity) / (speed * 120), 0, 1);
	}
	k = 1 - expf (-dt * 16);
	b->lateral += k * (across - b->lateral);
	// Shorter rearward steps, especially while changing direction.
	b->shorten += k * (max (across * across + 0.32f * backward * backward, reverse) - b->shorten);
	// A reversal can start a new support interval without a visible
	// swing. Re-arm only the lower boot, once per change of direction.
	if (contacts && reverse > 0.25f && !b->reversing)
	{
		i = sole[1] < sole[0];
		b->contact[i].released = false;
		b->reversing = true;
	}
	else if (reverse < 0.05f)
		b->reversing = false;
	VectorSubtract (center[0], center[1], d);
	reach = Clamp (DotProduct (forward, d) * 0.5f, -16, 16);
	// Counter-rotate the shoulders from the actual leading boot.
	// This follows reversed playback and fades during lateral steps.
	split = DotProduct (side, d);
	if (ent->walking && speed > 24)
		b->strideyaw = DEG2RAD (2.4f) * Clamp (reach / 12, -1, 1)
			* Clamp (split / 6, -1, 1) * (1 - b->shorten) * (1 - b->stance);
	for (i=0 ; i<2 ; i++)
	{
		float step = i ? -reach : reach;
		VectorSubtract (center[i], ent->origin, d);
		width = DotProduct (side, d);
		h = Clamp (step * b->lateral * 0.55f, -6, 6);
		if (width * h < 0)
			h *= Clamp ((fabsf (width) - 2) / 6, 0, 1);
		VectorScale (forward, -step * 0.65f * b->shorten, offset[i]);
		VectorMA (offset[i], h, side, offset[i]);
		VectorScale (offset[i], scale * (1 - b->stance), offset[i]);
		if (contacts)
		{
			qboolean support = b->turning && b->step ? b->swing != i : speed >= 2;
			VectorAdd (center[i], offset[i], d);
			FootContact (&b->contact[i], d, sole[i] - base, support, dt, scale, offset[i]);
		}
		VectorAdd (center[i], offset[i], center[i]);
		if (ENHANCED (cl_playerfeet))
			b->floor[i] = FootFloor (b->floor[i], center[i], base, dt);
		else
			b->floor[i] = 0;
	}
	// Let the belt follow a small share of the difference in tread
	// heights. A lifted boot should not tip the pelvis over a stair.
	bank = scale * Clamp ((b->floor[0] - b->floor[1]) * 0.08f, -0.65f, 0.65f)
		* Clamp ((base + 5 - max (sole[0], sole[1])) / 4, 0, 1);
	roll = bank * split / max (64, split * split);
	for (v=0 ; v<r->numverts ; v++)
	{
		unsigned part = 1u << r->influence[v].part[0];
		if (part == (1u << b->hips) && roll)
		{
			VectorSubtract (r->animverts[v], ent->origin, d);
			r->animverts[v][2] += Clamp (DotProduct (side, d) * roll, -0.6f, 0.6f);
		}
		if (!(part & b->legs))
			continue;
		i = (part & b->firstleg) ? 0 : 1;
		h = 1 - b->legheight[v] / 255.0f;
		floor = scale * b->floor[i];
		VectorMA (r->animverts[v], part == b->foot[i] ? 1 : h, offset[i], r->animverts[v]);
		r->animverts[v][2] += h * floor + (i ? -0.5f : 0.5f) * bank * (1 - h);
		// Flex the knee on the higher tread.
		VectorMA (r->animverts[v], h * (1 - h) * max (floor, 0), forward, r->animverts[v]);
	}
}

// Draw the legs up after push-off and extend again on descent.
// Fall speed limits the tuck even when the ground is far away.
static void PlayerAir (ragdoll_t *r, entity_t *ent, float vz, float dt)
{
	balance_t *b = &r->balance;
	vec3_t forward;
	float yaw, tuck, h, side, push;
	int v;

	b->airtime += dt;
	tuck = Clamp ((b->airtime - 0.08f) / 0.17f, 0, 1) * Clamp ((vz + 235) / 165, 0, 1);
	// Let the boots finish pushing off as the hips rise. Limit the
	// stretch by actual clearance, even on very short render frames.
	push = Clamp (ent->origin[2] - b->groundz, 0, 2) * (b->takeoff / 0.16f);
	if (!tuck && !push)
		return;
	tuck = tuck * tuck * (3 - 2 * tuck) * (1 - b->swim.weight);
	yaw = DEG2RAD (ent->angles[YAW]);
	VectorSet (forward, cosf (yaw), sinf (yaw), 0);
	for (v=0 ; v<r->numverts ; v++)
	{
		unsigned part = 1u << r->influence[v].part[0];
		if (!(part & b->legs))
			continue;
		h = 1 - b->legheight[v] / 255.0f;
		side = part & b->firstleg ? 1 : -1;
		VectorMA (r->animverts[v], tuck * h * (15 * (1 - h) - 2 + side), forward, r->animverts[v]);
		r->animverts[v][2] += h * (tuck * (3 + side) - push);
	}
}

// Relative handling weights for the carried pose. Rotate both hands
// and the weapon together. PlayerFire owns the grip from discharge.
static float PlayerLoad (int weapon)
{
	switch (weapon)
	{
	case IT_SHOTGUN: return 0.3f;
	case IT_NAILGUN: return 0.45f;
	case IT_SUPER_SHOTGUN: return 0.6f;
	case IT_SUPER_NAILGUN: return 0.75f;
	case IT_GRENADE_LAUNCHER: return 0.8f;
	case IT_LIGHTNING: return 0.9f;
	case IT_ROCKET_LAUNCHER: return 1;
	default: return 0;
	}
}

// Track sustained activity separately from the breath cycle. The
// player still settles before the first breath after a sprint.
static void PlayerExertion (ragdoll_t *r, float dt)
{
	balance_t *b = &r->balance;
	edict_t *e;
	float effort;

	if (!r->kept || !ENHANCED (cl_playeridle) || !ENHANCED (r_lerpmodels)
		|| !sv.active || r->entnum >= sv.num_edicts || dt > 0.1f)
	{
		b->exertion = 0;
		return;
	}
	e = EDICT_NUM (r->entnum);
	effort = b->swim.weight * b->swim.effort;
	if (CanPlantFeet (r->entnum) && ((int)e->v.flags & FL_ONGROUND))
		effort = Clamp ((hypotf (e->v.velocity[0], e->v.velocity[1]) - 140) / 180, 0, 1);
	b->exertion += (effort - b->exertion) * (1 - expf (-dt * (effort > b->exertion ? 0.6f : 0.22f)));
}

// The head follows the view first. Leave the chest a few degrees
// behind through a turn, then unwind around the spine. Keep both
// hands on the same transform and release completely at discharge.
static void PlayerShoulders (ragdoll_t *r, entity_t *ent, edict_t *e,
	float yaw, float turn, float follow, float speed, float pulse, float dt)
{
	balance_t *b = &r->balance;
	float look, angle[3], c[3], sn[3], ready, k;
	vec3_t pivot, d;
	int i, v;

	if (!b->tracking || !ENHANCED (cl_playerlean) || !follow || fabsf (turn) > DEG2RAD (60))
	{
		b->gaze = b->shoulders = 0;
		return;
	}
	look = remainderf (DEG2RAD (e->v.v_angle[YAW]) - yaw, 2 * M_PI);
	// Ignore quantized network yaw at rest and discontinuous turns.
	if (fabsf (look) < DEG2RAD (1.5f) || fabsf (look) > DEG2RAD (45))
		look = 0;
	k = 1 - expf (-dt * 16);
	b->gaze += (1 - expf (-dt * 28)) * (Clamp (look, -DEG2RAD (5), DEG2RAD (5)) - b->gaze);
	b->shoulders += k * (b->strideyaw - b->shoulders) + 0.35f * turn;
	b->shoulders = Clamp (b->shoulders, -DEG2RAD (5), DEG2RAD (5));
	// Heavy guns stay tucked across the chest. Let the grip relax
	// with an idle breath and return to stock between breaths.
	ready = DEG2RAD (3) * b->load * (Clamp (speed / 140, 0, 1) - pulse * 0.6f);
	angle[0] = b->gaze * follow;
	angle[1] = b->shoulders * follow;
	angle[2] = (b->shoulders + ready) * follow;
	if (fabsf (angle[0]) + fabsf (angle[1]) + fabsf (angle[2]) < 0.0001f)
		return;
	for (i=0 ; i<3 ; i++)
	{
		c[i] = cosf (angle[i]) - 1;
		sn[i] = sinf (angle[i]);
	}
	VectorSet (pivot, ent->origin[0] - 5 * cosf (yaw), ent->origin[1] - 5 * sinf (yaw), ent->origin[2]);
	for (v=0 ; v<r->numverts ; v++)
	{
		int part = r->influence[v].part[0];
		if (part == b->hips || (b->legs & (1u << part)))
			continue;
		i = part == r->profile->head ? 0 : part == r->profile->gibcore ? 1 : 2;
		VectorSubtract (r->animverts[v], pivot, d);
		r->animverts[v][0] += c[i] * d[0] - sn[i] * d[1];
		r->animverts[v][1] += sn[i] * d[0] + c[i] * d[1];
	}
}

// Only modify ordinary locomotion. Firing, pain and swimming own the
// upper body on their first frame, regardless of the previous action.
static void PlayerMotion (ragdoll_t *r, entity_t *ent, aliashdr_t *hdr, float dt)
{
	balance_t *b = &r->balance;
	edict_t *e;
	const char *name;
	vec3_t vel, side, delta;
	float speed, pulse, breath, sway, yaw, h, follow, turn, c, sn, lower, dip = 0;
	int v;

	if (!r->kept || !ENHANCED (r_lerpmodels) || !CanPlantFeet (r->entnum)
		|| dt > 0.1f || r->painwaiting || r->painfirst >= 0
		|| ent->frame < 0 || ent->frame >= hdr->numframes)
		goto reset;
	e = EDICT_NUM (r->entnum);
	name = hdr->frames[ent->frame].name;
	if (strstr (name, "pain"))
		goto reset;
	if (!((int)e->v.flags & FL_ONGROUND))
	{
		r->litterfeet = 0;
		memset (b->contact, 0, sizeof(b->contact));
		b->carried = 0;
		b->exchange = 0;
		if (ENHANCED (cl_playerland))
			PlayerAir (r, ent, e->v.velocity[2], dt);
		b->idle = b->load = b->trail = 0;
		VectorClear (b->drift);
		b->floor[0] = b->floor[1] = b->lateral = b->shorten = 0;
		return;
	}

	b->airtime = 0;
	VectorCopy (e->v.velocity, vel);
	vel[2] = 0;
	speed = Length (vel);
	PlayerStride (r, ent, e, speed, dt);
	// Dip the grip once on a weapon change. A shot takes priority.
	if (b->carried != (int)e->v.weapon)
	{
		b->exchange = b->carried && PlayerLoad ((int)e->v.weapon) ? 0.24f : 0;
		b->carried = (int)e->v.weapon;
	}
	if (b->fire.weight || !ENHANCED (cl_playerinertia) || !ENHANCED (cl_playerlean))
		b->exchange = 0;
	if (b->exchange > 0)
	{
		b->exchange = max (0, b->exchange - dt * b->cadence);
		dip = sinf (M_PI * b->exchange / 0.24f) * (0.65f + PlayerLoad (b->carried));
	}
	if (ent->runloop && speed >= 280)
		b->settle = 1;
	if (b->fire.weight || (!ent->runloop && strncmp (name, "stand", 5) && strncmp (name, "axstnd", 6)))
	{
		b->idle = b->load = b->trail = 0;
		VectorClear (b->drift);
		return;
	}
	// First settle into the authored stance. Leave a quiet interval
	// between breaths and vary its duration slightly between players.
	pulse = 0;
	if (!ENHANCED (cl_playeridle) || ent->runloop || speed >= 4 || b->step > 0 || b->brace)
		b->idle = 0;
	else
	{
		float period = 3.8f + 0.1f * (r->entnum % 5);
		float rate = b->idle < 0.75f ? 1 : 1 + 0.55f * b->exertion;
		b->idle = fmodf (b->idle + dt * rate, period);
		if (b->idle > 0.75f && b->idle < 3.55f)
		{
			float t = b->idle - 0.75f;
			t = t < 1.1f ? t / 1.1f : (2.8f - t) / 1.7f;
			pulse = t * t * (3 - 2 * t);
		}
	}
	breath = (0.20f + 0.18f * b->exertion) * pulse;
	sway = 0.12f * pulse * (r->entnum & 1 ? 1 : -1);
	yaw = DEG2RAD (ent->angles[YAW]);
	VectorSet (side, -sinf (yaw), cosf (yaw), 0);
	// A short follow-through at the head and hands during acceleration.
	// Both grips and the weapon move together.
	VectorClear (delta);
	turn = remainderf (b->gripyaw - yaw, 2 * M_PI);
	b->gripyaw = yaw;
	if (b->tracking && ENHANCED (cl_playerinertia) && ENHANCED (cl_playerlean))
	{
		float mass = PlayerLoad ((int)e->v.weapon);
		b->load += (mass - b->load) * (1 - expf (-dt * 16));
		if (fabsf (turn) > DEG2RAD (60) || !mass)
			b->trail = 0;
		else
			b->trail = Clamp (b->trail * expf (-dt * b->cadence * (22 - 10 * mass)) + turn * 0.24f,
				-DEG2RAD (3), DEG2RAD (3));
		VectorSubtract (b->velocity, vel, delta);
		h = 0.65f / max (160, Length (delta));
		VectorScale (delta, h, delta);
	}
	else
		b->load = b->trail = 0;
	VectorSubtract (delta, b->drift, delta);
	VectorMA (b->drift, 1 - expf (-dt * 14), delta, b->drift);
	follow = Clamp ((280 - speed) / 80, 0, 1) * (1 - b->swim.weight);
	PlayerShoulders (r, ent, e, yaw, turn, follow, speed, pulse, dt);
	turn = b->trail * b->load * follow;
	lower = follow * (dip + 0.55f * b->load * Clamp (speed / 130, 0, 1));
	if (!follow || (!pulse && !lower && fabsf (turn) < 0.0001f && DotProduct (b->drift, b->drift) < 0.000001f))
		return;
	c = cosf (turn);
	sn = sinf (turn);
	for (v=0 ; v<r->numverts ; v++)
	{
		int part = r->influence[v].part[0];
		h = b->legheight[v] / 255.0f;
		VectorMA (r->animverts[v], h * sway, side, r->animverts[v]);
		if ((b->legs & (1u << part)) || part == b->hips)
			continue;
		r->animverts[v][2] += breath;
		if (part == r->profile->head)
			VectorMA (r->animverts[v], follow, b->drift, r->animverts[v]);
		else if (part == r->profile->gibcore)
			r->animverts[v][2] -= 0.3f * lower;
		else
		{
			VectorSubtract (r->animverts[v], ent->origin, delta);
			r->animverts[v][0] += (c - 1) * delta[0] - sn * delta[1];
			r->animverts[v][1] += sn * delta[0] + (c - 1) * delta[1];
			r->animverts[v][2] -= lower;
			VectorMA (r->animverts[v], follow * (0.65f + b->load), b->drift, r->animverts[v]);
		}
	}
	return;

reset:
	memset (b->contact, 0, sizeof(b->contact));
	b->idle = b->airtime = b->load = b->trail = b->exchange = 0;
	b->carried = 0;
	b->floor[0] = b->floor[1] = b->lateral = b->shorten = 0;
	VectorClear (b->drift);
}

// Solve for the middle joint on the circle defined by both segment
// lengths. Keep the authored bend as the main guide, especially near
// extension where the bend plane would otherwise flip.
static void LimbBend (vec3_t *chain, float upper, float lower, vec3_t hint,
	float limit, vec3_t correction)
{
	vec3_t axis, bend, mid;
	float span, along, radius, length;

	VectorClear (correction);
	VectorSubtract (chain[2], chain[0], axis);
	span = VectorNormalize (axis);
	if (span < 1 || upper < 1 || lower < 1)
		return;
	along = Clamp ((upper * upper - lower * lower + span * span) / (2 * span), 0, span);
	radius = sqrtf (max (0, upper * upper - along * along));
	VectorSubtract (chain[1], chain[0], bend);
	VectorAdd (bend, hint, bend);
	VectorMA (bend, -DotProduct (bend, axis), axis, bend);
	if (VectorNormalize (bend) < 0.1f)
		return;
	VectorMA (chain[0], along, axis, mid);
	VectorMA (mid, radius, bend, mid);
	VectorSubtract (mid, chain[1], correction);
	length = Length (correction);
	if (length > limit)
		VectorScale (correction, limit / length, correction);
}

// Apply after the sole and grip targets are known, before fitting the
// physical parts. Keep the full-speed loop and resting stance intact.
static void PlayerJoints (ragdoll_t *r, entity_t *ent, aliashdr_t *hdr, float dt)
{
	balance_t *b = &r->balance;
	flex_t *f = &b->flex;
	edict_t *e;
	vec3_t centers[12], forward, side, hint, goal, d;
	float speed, yaw, walk, arms, fade, load = 0, k;
	int i, v, n;

	if (!r->kept || !ENHANCED (cl_playerjoints) || !ENHANCED (r_lerpmodels)
		|| !CanPlantFeet (r->entnum) || dt > 0.1f || r->painwaiting || r->painfirst >= 0
		|| b->swim.weight || ent->frame < 0 || ent->frame >= hdr->numframes
		|| (!ent->runloop && !b->fire.weight && strncmp (hdr->frames[ent->frame].name, "stand", 5)))
		goto reset;
	e = EDICT_NUM (r->entnum);
	if (!((int)e->v.flags & FL_ONGROUND))
		goto reset;
	speed = hypotf (e->v.velocity[0], e->v.velocity[1]);
	fade = Clamp ((280 - speed) / 80, 0, 1);
	walk = Clamp ((speed - 8) / 95, 0, 1);
	arms = max (walk, b->fire.weight);
	if (!fade)
		goto reset;
	if (!arms && !b->step)
	{
		// Finish the last fraction of a bend after an abrupt stop.
		for (i=0 ; i<4 ; i++)
			if (DotProduct (f->offset[i], f->offset[i]) > 0.0001f)
				break;
		if (i == 4)
			goto reset;
	}
	yaw = DEG2RAD (ent->angles[YAW]);
	VectorSet (forward, cosf (yaw), sinf (yaw), 0);
	VectorSet (side, -forward[1], forward[0], 0);
	// Brief compression while accepting weight. Landings have their
	// own deeper bend. An interrupted contact eases out of the pulse.
	for (i=0 ; i<2 ; i++)
		if (b->contact[i].time > 0)
			load = max (load, sinf (M_PI * b->contact[i].time / 0.16f));
	k = 1 - expf (-dt * 24);
	f->load += k * (load - f->load);
	if (!b->landing && !b->fire.weight && f->load > 0.01f)
		PlayerBend (r, ent, 0.65f * walk * fade * f->load);
	LimbCenters (r, r->animverts, centers);
	for (i=0 ; i<4 ; i++)
	{
		float weight;
		if (i < 2)
		{
			float lift = centers[3*i+2][2] - ent->origin[2] - b->floor[i] + 20;
			weight = walk * (0.45f + 0.55f * Clamp (lift / 6, 0, 1));
			if (b->step && b->swing == i)
				weight = max (weight, 0.55f * sinf (M_PI * b->step / 0.14f));
			VectorScale (forward, 3, hint);
		}
		else
		{
			weight = arms;
			VectorScale (side, i == 2 ? -2 : 2, hint);
			hint[2] = -2;
		}
		LimbBend (&centers[3*i], f->upper[i], f->lower[i], hint, i < 2 ? 1.7f : 1.2f, goal);
		VectorScale (goal, weight, goal);
		VectorSubtract (goal, f->offset[i], d);
		VectorMA (f->offset[i], k, d, f->offset[i]);
	}
	for (v=0 ; v<r->numverts ; v++)
	{
		n = f->node[v];
		if (f->bend[v])
			VectorMA (r->animverts[v], fade * f->bend[v] / 255, f->offset[n/3], r->animverts[v]);
	}
	return;
reset:
	f->load = 0;
	memset (f->offset, 0, sizeof(f->offset));
}

// The supporting foot takes a little of the player's weight during a walk.
// Use only the sideways component so a long stride can't pull the hips
// forward. Both feet level, or both up, leaves the weight centered.
static void PlayerShift (ragdoll_t *r, entity_t *ent, float speed, vec3_t shift)
{
	balance_t *b = &r->balance;
	float	z[2] = {1e9f, 1e9f}, yaw, amount, clearance;
	vec3_t	side, d;
	int		i, v;

	VectorClear (shift);
	if (speed >= 280 || !ent->runloop)
		return;
	for (v=0 ; v<r->numverts ; v++)
		for (i=0 ; i<2 ; i++)
			if (r->influence[v].part[0] == b->foot[i])
				z[i] = min (z[i], r->animverts[v][2]);
	// Compare clearance, not absolute height, on different treads.
	for (i=0 ; i<2 ; i++)
		z[i] -= b->floor[i] * Clamp ((280 - speed) / 80, 0, 1);
	i = z[0] < z[1] ? 0 : 1;
	clearance = z[i] - ent->origin[2] - EDICT_NUM (r->entnum)->v.mins[2];
	yaw = DEG2RAD (ent->angles[YAW]);
	VectorSet (side, -sinf (yaw), cosf (yaw), 0);
	VectorSubtract (r->targetpos[b->foot[i]], ent->origin, d);
	amount = Clamp (DotProduct (side, d) * 0.18f, -1.1f, 1.1f);
	amount *= Clamp (fabsf (z[1] - z[0]) / 6, 0, 1) * Clamp ((280 - speed) / 80, 0, 1);
	amount *= Clamp (1 - clearance / 2, 0, 1);
	VectorScale (side, amount, shift);
}

// A change in velocity produces a brief lean. The shoulders trail the
// hips first, then catch up as the body leans into the change. Steady
// travel gives zero lean, regardless of the direction the player faces.
static qboolean PlayerBalance (ragdoll_t *r, entity_t *ent, aliashdr_t *hdr, float dt)
{
	balance_t *b = &r->balance;
	const char *name;
	vec3_t	vel, delta, shift, lag, d, turned;
	float	rot[3][3], m[3][3], q[4], speed, angle, scale, k, h;
	int		i;

	if (!b->legs)
		return false;
	name = ent->frame >= 0 && ent->frame < hdr->numframes ? hdr->frames[ent->frame].name : "";
	if (!r->kept || b->fire.weight || !ENHANCED (cl_playerlean) || !ENHANCED (r_lerpmodels)
		|| !CanPlantFeet (r->entnum) || !((int)EDICT_NUM (r->entnum)->v.flags & FL_ONGROUND)
		|| (!ent->runloop && strncmp (name, "stand", 5) && strncmp (name, "axstnd", 6))
		|| r->painwaiting || r->painfirst >= 0 || dt > 0.1f)
	{
		b->tracking = false;
		return false;
	}
	VectorCopy (EDICT_NUM (r->entnum)->v.velocity, vel);
	vel[2] = 0;
	if (!b->tracking)
	{
		VectorCopy (vel, b->velocity);
		VectorClear (b->lean);
		VectorClear (b->lag);
		VectorClear (b->shift);
		b->tracking = true;
	}
	speed = Length (vel);
	VectorSubtract (vel, b->velocity, delta);
	VectorMA (b->velocity, 1 - expf (-dt * 9), delta, b->velocity);
	scale = Length (delta);
	if (scale > 200)
		VectorScale (delta, 200 / scale, delta);
	PlayerShift (r, ent, speed, shift);
	k = 1 - expf (-dt * 18);
	h = 1 - expf (-dt * 32);
	for (i=0 ; i<2 ; i++)
	{
		b->lean[i] += k * (delta[i] * (DEG2RAD (4) / 200) - b->lean[i]);
		b->lag[i] += h * (-delta[i] * (0.8f / 200) - b->lag[i]);
		b->shift[i] += k * (shift[i] - b->shift[i]);
	}
	// Keep the original head angle and shoulders at running speed.
	scale = Clamp ((280 - speed) / 80, 0, 1);
	VectorScale (b->lean, scale, d);
	VectorScale (b->lag, scale, lag);
	VectorScale (b->shift, scale, shift);
	// A short counterlean after the pain pose. A moving player can
	// step through the impulse and needs less of a correction.
	if (b->brace && cl_painturn.value && cl.time - r->lasthittime < 1.2)
	{
		b->bracetime += dt;
		if (b->bracetime >= 0.32f)
			b->brace = 0;
		else
		{
			float pulse = sinf (M_PI * b->bracetime / 0.32f);
			float correction = DEG2RAD (4) * b->brace * pulse * pulse / (1 + speed / 160);
			VectorMA (d, -correction, r->hitdir, d);
		}
	}
	else
		b->brace = 0;
	angle = Length (d);
	if (angle < 0.0001f && Length (shift) < 0.005f && Length (lag) < 0.005f)
		return false;

	// Turn the upper body together about the hips. Leave the targets
	// below the pelvis alone, including any existing sole contacts.
	scale = angle > 0 ? sinf (angle * 0.5f) / angle : 0;
	VectorSet (q, -d[1] * scale, d[0] * scale, 0);
	q[3] = cosf (angle * 0.5f);
	QuatToMat (q, rot);
	for (i=0 ; i<r->numparts ; i++)
	{
		if ((b->legs & (1u << i)) || i == b->hips)
			continue;
		VectorSubtract (r->targetpos[i], r->targetpos[b->hips], d);
		MatVec (rot, d, turned);
		VectorAdd (turned, r->targetpos[b->hips], turned);
		VectorAdd (turned, shift, r->steerpos[i]);
		VectorAdd (r->steerpos[i], lag, r->steerpos[i]);
		MatMul (rot, r->targetrot[i], m);
		memcpy (r->steerrot[i], m, sizeof(m));
	}
	VectorAdd (r->targetpos[b->hips], shift, r->steerpos[b->hips]);
	return true;
}

// Release once the animation takes a step. Never catch the same foot
// again on the return swing. A fall must be free to carry both feet.
static void LiveFeet (ragdoll_t *r, float dt)
{
	int		i, v;
	vec3_t	d;
	float	dist, weight;

	if (!CanHoldFeet (r))
	{
		memset (r->plant, 0, sizeof(r->plant));
		return;
	}

	for (i=0 ; i<r->numparts ; i++)
		if (r->plant[i] > 0)
		{
			v = r->sole[i];
			VectorSubtract (r->animverts[v], r->plantpose[v], d);
			dist = Length (d);
			if (r->plant[i] < 1 || dist > 10 || fabsf (d[2]) > 4 || (r->painfirst >= 0 && r->painfall)
				|| (r->painfirst < 0 && cl.time - r->lasthittime > 0.22)
				|| cl.time - r->lasthittime > 1.5)
				r->plant[i] = max (0, r->plant[i] - dt * 10);

			// Limit the pull on the joint as the body moves away.
			weight = r->plant[i] * 6 / max (6, dist);
			VectorMA (r->steerpos[i], -weight, d, r->steerpos[i]);
		}
}

/*
================
LiveHit

How hard a hit is goes by the damage against the most health the thing
has been seen with: a shotgun blast rocks a grunt, a nail barely moves
a shambler.
================
*/
static void LiveHit (ragdoll_t *r, raghit_t *hit, float damage)
{
	const rprofile_t	*p = r->profile;
	float		severity, f, best, drop, dv, q[4];
	float		transfer = 1, local = 1;
	unsigned	feet = 0, legs = 0, support = 0;
	vec3_t		start, end, point, impulse, pos, d;
	int			i, j, part, core = p->gibcore, hops[RAG_MAXPARTS];
	qboolean	changed, located = false;

	if (CanHoldFeet (r))
		feet = LivePlant (r);
	severity = Clamp (2.5f * damage / max (vitality[r->entnum], 20), 0, 1);

	r->balance.brace = 0;
	part = core;
	if (hit->known)
	{
		// the part the shot crosses first, or the one nearest a blast
		VectorMA (hit->point, -96, hit->dir, start);
		VectorMA (hit->point, 96, hit->dir, end);
		located = hit->located && (!Q_strcasecmp (r->model->name, "progs/player.mdl")
			|| PlayerBody (r->model));
		f = RayPart (r, start, end, &part, 0);
		// The fitted boxes leave small gaps at the joints. Only for
		// confirmed player hits, allow a two-unit margin on a miss.
		if (f > 1 && located)
			f = RayPart (r, start, end, &part, 2);
		if (f <= 1)
		{
			VectorSubtract (end, start, d);
			VectorMA (start, f, d, point);
		}
		else if (located)
		{
			// A hull hit well clear of the mesh has no reliable
			// lever arm. Push the center without wrenching a limb.
			PHYS_GetTransform (r->body[core], point, q);
			located = false;
		}
		else
		{
			VectorCopy (hit->point, point);
			best = 1e9;
			for (i=0 ; i<r->numparts ; i++)
			{
				PHYS_GetTransform (r->body[i], pos, q);
				VectorSubtract (pos, point, d);
				if (DotProduct (d, d) < best)
				{
					best = DotProduct (d, d);
					part = i;
				}
			}
		}

		// Keep a limb hit local. A supporting leg passes more of the
		// load to the trunk, while a free leg can move with the blow.
		if (located)
		{
			PlayerLegs (r, feet, &legs, &support);
			if (legs & (1u << part))
			{
				transfer = support & (1u << part) ? 0.75f : 0.4f;
				local = support & (1u << part) ? 0.6f : 0.85f;
			}
			else if (part == p->head)
				local = 0.7f;
			else if (part != core)
				transfer = 0.65f;
		}

		if (r->balance.legs && r->balance.fire.weight)
		{
			// A hit on the grip interrupts more of the kick than a leg hit.
			float response = 1;
			if (!located)
				response = 0.45f;
			else if (legs & (1u << part))
				response = 0.2f;
			else if (part == core || part == p->head || part == r->balance.hips)
				response = 0.65f;
			r->balance.fire.impact = max (r->balance.fire.impact, severity * response);
		}

		// shoved where it lands, and the body a little with it
		dv = 80 + 260 * severity;
		VectorScale (hit->dir, PART_MASS * dv * local, impulse);
		PHYS_AddImpulse (r->body[part], impulse, point);
		VectorScale (hit->dir, PART_MASS * 80 * severity * transfer, impulse);
		PHYS_GetTransform (r->body[core], pos, q);
		if (located && part != core)
		{
			// A shoulder hit turns the chest. Limit the lever arm even
			// for a hit at the hand or foot.
			VectorSubtract (point, pos, d);
			f = min (0.35f, 5 / max (1, Length (d)));
			VectorMA (pos, f, d, pos);
		}
		PHYS_AddImpulse (r->body[core], impulse, pos);

		// and the pain frames it brings on turned its way
		VectorSet (r->hitdir, hit->dir[0], hit->dir[1], 0);
		if (VectorNormalize (r->hitdir) > 0.2f && cl_painturn.value)
		{
			r->hitseverity = severity * transfer;
			if (r->balance.legs && feet && ((int)EDICT_NUM (r->entnum)->v.flags & FL_ONGROUND))
			{
				r->balance.brace = Clamp ((r->hitseverity - 0.4f) / 0.6f, 0, 1);
				r->balance.bracetime = 0;
			}
			if (IS_QUAKE3 (r->model->name))
			{	// no frames of it are to come: bent the way it went, by so much at the most
				f = DEG2RAD (4 + 14 * r->hitseverity) * Q3_FLINCH / 0.46f;
				VectorMA (r->q2.flinchspeed, f, r->hitdir, r->q2.flinchspeed);
				if (Length (r->q2.flinchspeed) > f)
					VectorScale (r->q2.flinchspeed, f / Length (r->q2.flinchspeed), r->q2.flinchspeed);
			}
			else
				r->painwaiting = true;
		}
	}

	// tone goes, most where it landed, less each joint away
	for (i=0 ; i<r->numparts ; i++)
		hops[i] = -1;
	hops[part] = 0;
	do
	{
		changed = false;
		for (j=0 ; j<p->numjoints ; j++)
		{
			int	a = p->joints[j].proximal, b = p->joints[j].distal;

			if (hops[a] >= 0 && hops[b] < 0)
			{
				hops[b] = hops[a] + 1;
				changed = true;
			}
			else if (hops[b] >= 0 && hops[a] < 0)
			{
				hops[a] = hops[b] + 1;
				changed = true;
			}
		}
	} while (changed);
	for (i=0 ; i<r->numparts ; i++)
	{
		drop = severity * (hops[i] == 0 ? 0.85f : hops[i] == 1 ? 0.55f : hops[i] == 2 ? 0.35f : 0.2f);
		if (support & (1u << i))
			drop *= i == part ? 0.65f : 0.35f;
		else if (hops[i] > 1)
			drop *= transfer;
		r->tone[i] = min (r->tone[i], 1 - drop);
		r->hold[i] = max (r->hold[i], cl.time + 0.04 + 0.1 * severity);
	}
	r->recover = max (0.3f + 0.4f * severity, cl.time - r->lasthittime < 0.5 ? r->recover : 0);
	r->lasthittime = cl.time;
	r->fade = 0;
	Con_DPrintf ("hit reaction: part %i, damage %.0f, severity %.2f, %s, transfer %.2f\n",
		part, damage, severity, !located ? "general" : support & (1u << part) ? "stance leg"
		: legs & (1u << part) ? "free leg" : part == p->head ? "head" : part == core ? "trunk" : "limb", transfer);
}

// Only soften a cut between actions. Regular strides, recoil frames and
// the existing blend to standing keep their own timing.
static qboolean PlayerTransition (ragdoll_t *r, aliashdr_t *hdr, int oldpose,
	float dt, vec3_t travel, qboolean *firing)
{
	char	from[16], to[16];
	int		a, b;

	if (!r->balance.legs || !r->kept || !ENHANCED (cl_playerinertia)
		|| !ENHANCED (r_lerpmodels) || dt > 0.1f || Length (travel) > 100)
		return false;
	a = FrameOfPose (hdr, oldpose);
	b = FrameOfPose (hdr, r->pose1);
	if (a < 0 || b < 0)
		return false;
	FramePrefix (hdr->frames[a].name, from);
	FramePrefix (hdr->frames[b].name, to);
	if (!strcmp (from, to))
		return false;
	*firing = !strcmp (to, "shotatt") || !strcmp (to, "rockatt")
		|| !strcmp (to, "nailatt") || !strcmp (to, "light");
	return true;
}

// Leave a bounded part of the pose change for the live motors to finish
// with the body's current velocity. Carry only motion relative to the
// entity, never the distance it ran across the map.
static void CarryPart (ragdoll_t *r, int i, vec3_t travel, qboolean firing,
	float turn[3][3], vec3_t pos)
{
	balance_t	*b = &r->balance;
	vec3_t		d;
	float		dist, angle, share, limit;
	qboolean	foot = i == b->foot[0] || i == b->foot[1];

	// The gun and the arms holding it must be on target at the flash.
	if (firing && !(b->legs & (1u << i)) && i != b->hips && i != r->profile->head)
		return;
	if (r->plant[i] > 0)
		return;

	share = 0.75f * r->tone[i];
	limit = foot || i == r->profile->head ? 1.5f : 3.0f;
	VectorAdd (r->lasttargetpos[i], travel, d);
	VectorSubtract (d, r->targetpos[i], d);
	if (foot)
	{
		// Never delay a landing or drag a trailing toe through the floor.
		d[2] = 0;
		share *= 0.5f;
	}
	dist = Length (d);
	if (dist > 0)
		VectorMA (pos, min (share, limit / dist), d, pos);
	if (foot)
		return;		// keep the sole's angle as drawn
	RotVec (turn, d);
	angle = Length (d);
	if (angle > 0)
		ScaleRot (turn, 1 - min (share, DEG2RAD (5) / angle), turn);
}

// Where a part's joint is in the animation shown, as one of its two sides has it
static void AnchorShown (ragdoll_t *r, int joint, int side, vec3_t out)
{
	vec3_t	d;

	VectorSubtract (r->anchor[joint], r->startpos[side], d);
	MatVec (r->targetrot[side], d, out);
	VectorAdd (out, r->targetpos[side], out);
}

/*
================
FromRoot

A rig's joints in order from its root out, each part after the one it
hangs from: how many
================
*/
static int FromRoot (const rprofile_t *p, int numparts, int *order)
{
	unsigned	placed = 0;
	int			i, n = 0, before;

	for (i=0 ; i<numparts ; i++)
		if (HangsFrom (p, i) < 0)
			placed |= 1u << i;
	do
	{
		before = n;
		for (i=0 ; i<p->numjoints ; i++)
			if (placed & (1u << p->joints[i].proximal) && !(placed & (1u << p->joints[i].distal)))
			{
				placed |= 1u << p->joints[i].distal;
				order[n++] = i;
			}
	} while (n != before);
	return n;
}

/*
================
SteerJoints

Quake II's bodies are pieces, which its animation slides on each other
more than it turns them about any one point: a rig's joints don't.  Each
part is steered as the animation turns it, but where its joint can have
it, or the two would fight and leave it bent.  CloseJoints draws the slide.
================
*/
static void SteerJoints (ragdoll_t *r)
{
	const rprofile_t	*p = r->profile;
	int			order[RAG_MAXPARTS*2], i, n, a, b;
	vec3_t		d, arm, at;

	n = FromRoot (p, r->numparts, order);
	for (i=0 ; i<n ; i++)
	{
		a = p->joints[order[i]].proximal;
		b = p->joints[order[i]].distal;
		VectorSubtract (r->anchor[b], r->startpos[a], d);
		MatVec (r->steerrot[a], d, arm);
		VectorAdd (r->steerpos[a], arm, at);
		VectorSubtract (r->anchor[b], r->startpos[b], d);
		MatVec (r->steerrot[b], d, arm);
		VectorSubtract (at, arm, r->steerpos[b]);
	}
}

/*
================
CloseJoints

Such parts, off the animation, would come away from each other by as much
as it slides them, so each is drawn where it meets the one it hangs from.
On it, they're where it has them.
================
*/
static void CloseJoints (ragdoll_t *r, xform_t *parts)
{
	const rprofile_t	*p = r->profile;
	int			order[RAG_MAXPARTS*2], i, n, a, b;
	vec3_t		here, there, at;

	n = FromRoot (p, r->numparts, order);
	for (i=0 ; i<n ; i++)
	{
		a = p->joints[order[i]].proximal;
		b = p->joints[order[i]].distal;
		AnchorShown (r, b, a, here);
		AnchorShown (r, b, b, there);
		VectorAdd (here, there, at);
		VectorScale (at, 0.5f, at);
		ApplyXform (&parts[a], at, here);
		ApplyXform (&parts[b], at, there);
		VectorSubtract (here, there, here);
		VectorAdd (parts[b].to, here, parts[b].to);
	}
}

// What carries each part of the animation shown to where it's drawn
static void LiveXforms (ragdoll_t *r, xform_t *parts)
{
	float	cur[3][3], moved[3][3], q[4];
	int		i;

	for (i=0 ; i<r->numparts ; i++)
	{
		PHYS_GetTransform (r->body[i], parts[i].to, q);
		QuatToMat (q, cur);
		MatMulTranspose (cur, r->startrot[i], moved);			// since the capture
		MatMulTranspose (moved, r->targetrot[i], parts[i].rot);	// and from the fit
		VectorCopy (r->targetpos[i], parts[i].from);
		parts[i].scale = 1;
		parts[i].ok = true;
	}
	if (Slides (r->model))
		CloseJoints (r, parts);
}

/*
================
LiveDrive

Before the physics step: the targets from the animation shown, each part
steered toward its own, and the joint motors toward the targets' poses on
each other
================
*/
static void LiveDrive (ragdoll_t *r, float dt)
{
	const rprofile_t	*p = r->profile;
	entity_t	*ent;
	aliashdr_t	*hdr;
	float		a[3][3], b[3][3], x[3][3], cur[3][3], q[4], lastq[4], t, k, s;
	vec3_t		pos, lin, ang, want, rv, fflin, ffang, travel;
	int			i, n, oldpose;
	qboolean	snapped, balancing, carry, firing = false;

	// gone, or something else now
	ent = ShownEntity (r->entnum);
	if (!ent || BodyModel (ent->model) != r->model)
	{
		Rag_Remove (r);
		return;
	}
	hdr = (aliashdr_t *)Mod_Extradata (r->model);
	oldpose = r->pose1;
	if (IS_QUAKE3 (r->model->name))
		LivePose3 (r, r->entnum, ent);
	else
	{
		R_AliasLerp (ent, hdr, &r->pose0, &r->pose1, &r->blend);
		CapturePose (ent, hdr, r->pose0, r->pose1, r->blend, r->animverts);
	}
	snapped = r->driven && r->pose1 != oldpose && r->pose0 == r->pose1;
	VectorSubtract (ent->origin, r->lastorigin, travel);
	VectorCopy (ent->origin, r->lastorigin);
	carry = snapped && PlayerTransition (r, hdr, oldpose, dt, travel, &firing);
	// A cut only needs the last part of the recovery blend.
	if (carry)
		r->balance.settle = 0.55f;

	if (r->balance.legs)
	{
		if (Length (travel) > 48)
		{
			memset (r->balance.contact, 0, sizeof(r->balance.contact));
			memset (r->balance.flex.offset, 0, sizeof(r->balance.flex.offset));
			r->balance.flex.load = 0;
			r->balance.tracking = false;
			r->balance.turning = false;
			r->balance.floor[0] = r->balance.floor[1] = 0;
		}
		PlayerStance (r, ent, hdr, dt);
		PlayerLook (r, ent, hdr, dt);
		PlayerSwim (r, ent, hdr, dt);
		PlayerFire (r, ent, hdr, oldpose, dt);
		PlayerLanding (r, ent, dt);
		PlayerTurn (r, ent, dt);
		PlayerExertion (r, dt);
		PlayerMotion (r, ent, hdr, dt);
		PlayerJoints (r, ent, hdr, dt);
	}
	else if (r->monster.kind)
		MonsterMotion (r, ent, hdr, travel, dt);
	else if (r->q2.kind)
		Q2Motion (r, ent, hdr, travel, dt);
	r->skinnum = ent->skinnum;
	if (R_HeldParts (r->model))
		r->held = R_HeldWeapon (ent);		// in hand now, as the player changes weapon
	for (i=0 ; i<r->numparts ; i++)
	{
		VectorCopy (r->targetpos[i], r->lasttargetpos[i]);
		memcpy (r->lasttargetrot[i], r->targetrot[i], sizeof(r->targetrot[i]));
		VectorCopy (r->steerpos[i], r->laststeerpos[i]);
		memcpy (r->laststeerrot[i], r->steerrot[i], sizeof(r->steerrot[i]));
		FitTarget (r, i);
	}

	// Take the existing physical displacement into the new pose. Leave
	// the motor targets exact so the change itself adds no launch speed.
	if (snapped)
		for (i=0 ; i<r->numparts ; i++)
		{
			MatMulTranspose (r->targetrot[i], r->lasttargetrot[i], x);
			PHYS_GetTransform (r->body[i], pos, q);
			QuatToMat (q, cur);
			VectorSubtract (pos, r->lasttargetpos[i], rv);
			MatVec (x, rv, want);
			VectorAdd (want, r->targetpos[i], pos);
			if (carry)
				CarryPart (r, i, travel, firing, x, pos);
			MatMul (x, cur, a);
			MatToQuat (a, q);
			PHYS_SetTransform (r->body[i], pos, q);
			VectorCopy (r->targetpos[i], r->lasttargetpos[i]);
			memcpy (r->lasttargetrot[i], r->targetrot[i], sizeof(r->targetrot[i]));
		}

	// each joint toward the animation's pose of its distal part on its
	// proximal one (body2 = body1 * x), its limits widened to reach it
	for (i=0 ; i<r->numjoints ; i++)
	{
		const rjoint_t	*j = &p->joints[i];

		if (r->joint[i] < 0)
			continue;
		t = min (r->tone[j->proximal], r->tone[j->distal]);
		PHYS_SetMotor (r->joint[i], t > 0.05f ? 2 + (LIVE_MOTOR_HZ - 2) * t * t : 0, LIVE_MOTOR_DAMPING);
		MatMul (r->targetrot[j->proximal], r->startrot[j->proximal], a);
		MatMul (r->targetrot[j->distal], r->startrot[j->distal], b);
		MatTransposeMul (a, b, x);
		MatToQuat (x, q);
		MatMul (r->lasttargetrot[j->proximal], r->startrot[j->proximal], a);
		MatMul (r->lasttargetrot[j->distal], r->startrot[j->distal], b);
		MatTransposeMul (a, b, x);
		MatToQuat (x, lastq);
		PHYS_SetMotorTarget (r->joint[i], q, r->driven ? lastq : NULL, dt, true);
	}

	// pain frames turned toward the hit, inside those limits
	CPU_Begin (CPU_PAIN);
	PainSteer (r, ent, hdr, PainFollow (r, ent, hdr));
	if (Slides (r->model))
		SteerJoints (r);
	LiveFeet (r, dt);
	balancing = PlayerBalance (r, ent, hdr, dt);
	if (balancing || r->painweight > 0)
		for (i=0 ; i<r->numjoints ; i++)
		{
			const rjoint_t	*j = &p->joints[i];

			// The upper body leans as one, so only the joint at the hips turns.
			if (r->joint[i] < 0 || (balancing && j->distal != r->balance.hips))
				continue;
			MatMul (r->steerrot[j->proximal], r->startrot[j->proximal], a);
			MatMul (r->steerrot[j->distal], r->startrot[j->distal], b);
			MatTransposeMul (a, b, x);
			MatToQuat (x, q);
			MatMul (r->laststeerrot[j->proximal], r->startrot[j->proximal], a);
			MatMul (r->laststeerrot[j->distal], r->startrot[j->distal], b);
			MatTransposeMul (a, b, x);
			MatToQuat (x, lastq);
			PHYS_SetMotorTarget (r->joint[i], q, r->driven && !snapped ? lastq : NULL, dt, false);
		}
	CPU_End (CPU_PAIN);
	if (!r->driven || snapped)
		for (i=0 ; i<r->numparts ; i++)
		{
			VectorCopy (r->steerpos[i], r->laststeerpos[i]);
			memcpy (r->laststeerrot[i], r->steerrot[i], sizeof(r->steerrot[i]));
		}

	for (i=0 ; i<r->numparts ; i++)
	{
		// tone comes back, and holds the part up as it does
		if (cl.time >= r->hold[i])
			r->tone[i] = min (1, r->tone[i] + dt / r->recover);
		t = r->tone[i];
		PHYS_SetGravityFactor (r->body[i], 1 - t);

		// at the speed the animation moves it
		VectorClear (fflin);
		VectorClear (ffang);
		if (r->driven && dt > 0)
		{
			VectorSubtract (r->steerpos[i], r->laststeerpos[i], fflin);
			VectorScale (fflin, 1 / dt, fflin);
			MatMulTranspose (r->steerrot[i], r->laststeerrot[i], x);
			RotVec (x, ffang);
			VectorScale (ffang, 1 / dt, ffang);
			if (Length (fflin) > 2000 || Length (ffang) > 60)
			{
				VectorClear (fflin);
				VectorClear (ffang);
			}
		}
		VectorCopy (fflin, r->animlin[i]);
		VectorCopy (ffang, r->animang[i]);

		// and toward where it has it; the core keeps its place, though
		// it may lean
		s = t * t;
		k = 1 - expf (-dt * LIVE_GRIP * (i == p->gibcore ? max (s, LIVE_CORE_HOLD) : s));
		PHYS_GetTransform (r->body[i], pos, q);
		PHYS_GetVelocity (r->body[i], lin, ang);

		VectorSubtract (r->steerpos[i], pos, want);
		VectorScale (want, LIVE_FOLLOW, want);
		VectorAdd (want, fflin, want);
		for (n=0 ; n<3 ; n++)
			lin[n] += (want[n] - lin[n]) * k;

		QuatToMat (q, cur);
		MatMul (r->steerrot[i], r->startrot[i], a);
		MatMulTranspose (a, cur, x);
		RotVec (x, rv);
		VectorScale (rv, LIVE_FOLLOW, want);
		VectorAdd (want, ffang, want);
		k = 1 - expf (-dt * LIVE_GRIP * s);
		for (n=0 ; n<3 ; n++)
			ang[n] += (want[n] - ang[n]) * k;
		PHYS_SetVelocity (r->body[i], lin, ang);
	}
	r->driven = true;
}

// A jointed rig cannot exactly reproduce every vertex pose. At full
// muscle tone return it to this frame's fitted targets after the step,
// including the deliberate lean and foot placement. Keep the bodies
// aligned with what is drawn for the next hit or handoff to a corpse.
static void SettleTargets (ragdoll_t *r, float dt)
{
	balance_t *b = &r->balance;
	float rot[3][3], cur[3][3], delta[3][3], q[4], k;
	vec3_t pos, d, lin, ang;
	int i;

	b->settle = min (1, b->settle + dt / 0.18f);
	k = b->settle * b->settle * (3 - 2 * b->settle);
	for (i=0 ; i<r->numparts ; i++)
	{
		MatMul (r->steerrot[i], r->startrot[i], rot);
		if (k < 1)
		{
			PHYS_GetTransform (r->body[i], pos, q);
			QuatToMat (q, cur);
			MatMulTranspose (cur, rot, delta);
			ScaleRot (delta, 1 - k, delta);
			MatMul (delta, rot, cur);
			MatToQuat (cur, q);
			VectorSubtract (r->steerpos[i], pos, d);
			VectorMA (pos, k, d, pos);
			PHYS_GetVelocity (r->body[i], lin, ang);
			VectorSubtract (r->animlin[i], lin, d);
			VectorMA (lin, k, d, lin);
			VectorSubtract (r->animang[i], ang, d);
			VectorMA (ang, k, d, ang);
			PHYS_SetTransform (r->body[i], pos, q);
			PHYS_SetVelocity (r->body[i], lin, ang);
		}
		else
		{
			MatToQuat (rot, q);
			PHYS_SetTransform (r->body[i], r->steerpos[i], q);
			PHYS_SetVelocity (r->body[i], r->animlin[i], r->animang[i]);
		}
	}
}

/*
================
LiveSettle

After the physics step: back on the animation, or out of time, it fades;
not while pain frames it is turning go on
================
*/
static void LiveSettle (ragdoll_t *r, float dt)
{
	xform_t		parts[RAG_MAXPARTS];
	vec3_t		d;
	float		err = 0;
	int			i;
	qboolean	full = true, pain = r->painfirst >= 0 || r->painwaiting;

	if (r->fade > 0 || (!r->kept && !pain && cl.time - r->lasthittime > LIVE_MAX_TIME))
	{
		r->fade += dt / LIVE_FADE;
		if (r->fade >= 1)
			Rag_Remove (r);
		return;
	}
	// as drawn: Quake II's parts may never be quite where it has them (SteerJoints)
	LiveXforms (r, parts);
	for (i=0 ; i<r->numparts ; i++)
	{
		if (r->tone[i] < 0.999f)
			full = false;
		VectorSubtract (parts[i].to, Slides (r->model) ? r->targetpos[i] : r->steerpos[i], d);
		err = max (err, Length (d));
	}
	if (err > 128)
	{
		Con_DPrintf ("hit reaction lost: %.0f off\n", err);
		Rag_Remove (r);			// lost it: a teleport, a lift it fell off
	}
	else if (r->kept && (r->balance.legs || r->monster.active || Slides (r->model)) && ENHANCED (r_lerpmodels))
	{
		if (full && !pain)
			SettleTargets (r, dt);
		else
			r->balance.settle = 0;
	}
	else if (!r->kept && full && !pain && err < LIVE_SETTLED && cl.time - r->lasthittime > 0.3)
		r->fade = 0.0001f;
}

/*
================
LiveDrawVerts

The mesh as a living rig draws it: the animation, each part carried from
its fit to where its box is, seams shared, faded back into the animation
at the end
================
*/
static void LiveDrawVerts (ragdoll_t *r, vec3_t *out)
{
	xform_t		parts[RAG_MAXPARTS];
	influence_t	*inf;
	float		f;
	vec3_t		sum, p;
	int			i, k, v;

	LiveXforms (r, parts);
	f = Clamp (r->fade, 0, 1);
	for (v=0 ; v<r->numverts ; v++)
	{
		inf = &r->influence[v];
		VectorClear (sum);
		for (k=0 ; k<inf->count ; k++)
		{
			ApplyXform (&parts[inf->part[k]], r->animverts[v], p);
			VectorMA (sum, inf->weight[k], p, sum);
		}
		// A shot may interrupt a hit before muscle tone has recovered.
		// Keep the grip on aim at discharge, releasing it into recoil.
		if (r->balance.fire.weight && r->balance.fire.age < 0.08f)
		{
			int part = inf->part[0];
			if (part != r->profile->head && part != r->balance.hips
				&& !(r->balance.legs & (1u << part)))
			{
				float pin = (1 - r->balance.fire.age / 0.08f) * (1 - r->balance.fire.impact);
				VectorSubtract (r->animverts[v], sum, p);
				VectorMA (sum, pin, p, sum);
			}
		}
		// Hold the sole after skinning so even a rolling shin can't lift
		// the toes. Taper up the shin and let large impulses break free.
		i = inf->part[0];
		if (r->plant[i] > 0)
		{
			float height = r->plantpose[v][2] - r->plantpose[r->sole[i]][2];
			float w = r->plant[i] * Clamp ((16 - height) / 12, 0, 1);
			VectorSubtract (r->plantpose[v], sum, p);
			w *= Clamp ((12 - Length (p)) / 6, 0, 1);
			VectorMA (sum, w, p, sum);
		}
		for (k=0 ; k<3 ; k++)
			out[v][k] = sum[k] + (r->animverts[v][k] - sum[k]) * f;
	}
}

/*
=============================================================================

LIQUIDS

Each part is judged in the liquid it is in, by the same law the liquid's
waves are (liquid.c's LiquidHold): its weight against the
liquid's, and its thickness at the rate the part shears it, on as much
of the part as is in it.  Water lets a body plunge and holds it up on
the air caught in it for a few seconds, bubbling out, then lets it sink,
slowly; slime gives way to a body falling in and grips it as it slows;
lava is far heavier and a thousand times thicker, and stops a body where
it lands, to burn on top.  Slime and lava eat a body joint by joint, the
parts let go shrinking away, until nothing is left; what's left goes
under at the last, quickly in slime and hardly at all in lava.  Lava
chars it from where it lies, glowing in its cracks, under smoke, flame
and sparks; slime stains it, fizzing (gl_liquidfx.c's R_LiquidEating).
A part going into the surface pushes the liquid it keeps out down and
aside, and the liquid flows back round it as fast as its thickness lets
it: water at once, slime over half a second, lava over a second or two,
so what lies still in it lies in a level surface (R_LiquidPress); each
going in splashes as the liquid's thickness lets it.

=============================================================================
*/

#define	BODY_DENSITY	985		// kg a cubic metre: a body, air in its lungs
#define	BODY_AIRY		800		// fallen into water, with air caught in it
#define	BODY_DROWNED	1060	// with none

static float PartScale (ragdoll_t *r, int part);

static qboolean IsLiquid (int contents)
{
	return contents <= CONTENTS_WATER && contents >= CONTENTS_CURRENT_DOWN && contents != CONTENTS_SKY
		&& contents != CONTENTS_ORIGIN && contents != CONTENTS_CLIP;
}

static float EatsAt (int contents)
{
	return contents == CONTENTS_LAVA ? 0.2f : contents == CONTENTS_SLIME ? 0.12f : 0;
}

/*
================
LooseFrom

A burnt joint lets its distal side go: that part and everything beyond it
================
*/
static void LooseFrom (ragdoll_t *r, int part)
{
	int		j;

	if (r->looseat[part] > 0)
		return;
	r->looseat[part] = max (r->burn, 0.001f);
	for (j=0 ; j<r->profile->numjoints ; j++)
		if (r->profile->joints[j].proximal == part)
			LooseFrom (r, r->profile->joints[j].distal);
}

// LiquidHold's water drag has a constant term and a term proportional
// to speed. Weight only the latter by the box's projected area relative
// to its mean over all orientations (one quarter of its surface area).
static float WaterDragSpeed (const vec3_t velocity, const vec3_t half, float m[3][3])
{
	float area[3], mean, projected = 0;
	float speed = sqrtf (DotProduct (velocity, velocity));
	int i;

	if (speed < 0.001f)
		return speed;
	area[0] = half[1] * half[2];
	area[1] = half[0] * half[2];
	area[2] = half[0] * half[1];
	mean = 0.5f * (area[0] + area[1] + area[2]);
	if (mean <= 0)
		return speed;
	for (i = 0; i < 3; i++)
		projected += area[i] * fabsf (velocity[0] * m[0][i]
			+ velocity[1] * m[1][i] + velocity[2] * m[2][i]);
	return Clamp (projected / mean, 0.55f * speed, 1.55f * speed);
}

static void Rag_Liquids (ragdoll_t *r, float dt)
{
	liquidhold_t	h;
	vec3_t		pos, p, up = {0, 0, 1};
	float		q[4], m[3][3], lin[3], ang[3], g, x, t, e, threshold, density, scale, size;
	float		reach[3], top, low, volume, under, splash, splashsize, eatline = 0;
	float		vol[RAG_MAXJOINTS];
	int			i, j, k, order, core = r->profile->gibcore, contents, in, eating = 0, splashin = 0, eatingparts = 0;
	qboolean	coreeaten = false, splashbody = true;
	int			heard;
	vec3_t		splashat;
	vec3_t		bloodat[RAG_MAXPARTS];		// the parts lying in water or slime, which bleed into it
	float		bloodtop[RAG_MAXPARTS];
	int			bloodin[RAG_MAXPARTS], bloodpart[RAG_MAXPARTS], numblood = 0, numslime = 0, present = 0;

	splash = 0;
	splashsize = 0;
	for (i=0 ; i<r->numparts ; i++)
	{
		if (r->body[i] < 0)
			continue;
		present++;
		PHYS_GetTransform (r->body[i], pos, q);
		PHYS_GetVelocity (r->body[i], lin, ang);
		QuatToMat (q, m);
		for (k=0 ; k<3 ; k++)
			reach[k] = fabs (m[k][0]) * r->half[i][0] + fabs (m[k][1]) * r->half[i][1] + fabs (m[k][2]) * r->half[i][2];
		scale = r->burn > 0 ? PartScale (r, i) : 1;
		// as a ball as big as the part, as much of it as is left
		size = scale * cbrtf (48 / M_PI * r->half[i][0] * r->half[i][1] * r->half[i][2]);

		// how far into a liquid it's gone: its middle, or its underside
		contents = ContentsAt (pos);
		low = pos[2] - reach[2] * scale;
		// One hard stop of the trunk, never a flurry of limb contacts.
		if (i == core)
		{
			if (!q3n_active && r->litterfall < -150 && lin[2] > -45 && contents == CONTENTS_EMPTY
				&& cl.time >= r->nextlitter)
			{
				R_LitterLanding (pos, low);
				r->nextlitter = cl.time + 0.6;
			}
			r->litterfall = lin[2];
		}
		in = contents;
		if (!IsLiquid (contents))
		{
			VectorCopy (pos, p);
			p[2] = low;
			in = ContentsAt (p);
		}
		if (!IsLiquid (in))
		{
			in = 0;
			top = -99999;
		}
		else
			top = LiquidTop (IsLiquid (contents) ? pos : p);
		if (in && in != CONTENTS_LAVA)
		{
			VectorCopy (IsLiquid (contents) ? pos : p, bloodat[numblood]);
			bloodtop[numblood] = top;
			bloodin[numblood] = in;
			bloodpart[numblood] = i;
			numslime += in == CONTENTS_SLIME;
			numblood++;
		}
		// going in, it pushes the liquid it keeps out down and aside, and
		// the liquid flows back round it as fast as its thickness lets it:
		// water at once, slime over half a second, lava over a second or
		// two.  What lies still lies in a level surface; what sinks slowly
		// draws a thick liquid down a little after it, and what rises out
		// of it leaves it heaped up a while.  Never deeper than it's in.
		if (top > low && LiquidHold (in, size, BODY_DENSITY, Length (lin), 0, &h))
		{
			under = (top - low) / (2 * reach[2] * scale);
			if (under > 1)
				under = max (0.0f, 1 - (top - low - 2 * reach[2] * scale) / 6) ;
			else
				under = min (under, 1.0f);
			x = log10f (max (h.viscosity / 0.001f, 1.0f)) / 6;	// water 0, slime about 0.6, lava 1
			if (x > 1)
				x = 1;
			volume = 8 * r->half[i][0] * r->half[i][1] * r->half[i][2] * scale * scale * scale * under;
			r->pushed[i] += (volume - r->pushed[i]) * (1 - expf (-dt / (0.05f * powf (30, x))));
			volume -= r->pushed[i];
			t = 2 * scale * sqrtf (reach[0] * reach[1]);	// across, on the surface
			e = min (top - low, 2 * reach[2] * scale) * under * 2 * M_PI * (0.2f * t) * (0.2f * t);
			if (volume > e)
				volume = e;
			if (volume < -e)
				volume = -e;
			if (fabs (volume) > 0.5f && !q3n_active)
			{
				VectorCopy (pos, p);
				p[2] = top;
				R_LiquidPress (p, volume, t, (r - ragdolls) * RAG_MAXPARTS + i);
			}
		}
		else
			r->pushed[i] = 0;

		// going in: the heaviest blow of them, splashing
		if (in && !r->partin[i] && lin[2] < -60 && -lin[2] * size > splash)
		{
			splash = -lin[2] * size;
			splashsize = size;
			splashin = in;
			splashbody = !r->gibbed || r->partfrag[i] == 0;	// whole, or its trunk
			VectorSet (splashat, pos[0], pos[1], top);
		}
		if (in != r->partin[i])
			r->partwet[i] = 0;
		r->partin[i] = in;

		g = 1;
		if (in)
		{
			// the liquid holds it as far as it's in it: as much of its
			// weight as of the liquid it keeps out, and its thickness on as
			// much of it
			// Sample only for buoyancy. Keep crossings and displaced
			// volume tied to the map surface to avoid feedback.
			vec3_t flow;
			float level = top;
			if (!q3n_active && R_LiquidMedium (in) == CONTENTS_WATER && top - low < 2 * reach[2] * scale + 4)
			{
				VectorSet (p, pos[0], pos[1], top);
				level += R_LiquidWaveOffset (p);
			}
			under = fmaxf (0, level - low) / (2 * reach[2] * scale);
			if (under > 1)
				under = 1;

			density = BODY_DENSITY;
			if (in != CONTENTS_SLIME && in != CONTENTS_LAVA)
			{
				density = BODY_DROWNED;
				if (!r->swims && !r->gibbed)
				{	// air caught in the body, then lost, bubbling out of it
					if (!r->waterentry)
						r->waterentry = cl.time;
					t = cl.time - r->waterentry;
					if (t < 3)
						density = BODY_AIRY;
					else if (t < 5)
						density = BODY_AIRY + (BODY_DROWNED - BODY_AIRY) * (t - 3) / 2;
					if (i == core && t > 1 && t < 5.5f && !q3n_active)
					{
						VectorCopy (pos, p);
						p[2] = top;
						R_LiquidEating (p, in, t < 3 ? 0.4f : 1, size, dt);
					}
				}
			}
			VectorClear (flow);
			if (!q3n_active)
				R_LocalCurrent (pos, in, false, flow);
			if (!q3n_active && R_LiquidMedium (contents) == CONTENTS_WATER)
			{
				// The launch already accounts for the blast that broke it.
				if (cl_corpsedamage.value && (!r->gibbed || cl.time - r->gibtime > 0.5)
					&& R_WaterPressure (pos, lin, dt,
					0.55f * cl_corpseblastpush.value * under))
					WakeBody (r);
			}
			// Drag and wake strength depend on motion through the water.
			VectorSubtract (lin, flow, lin);
			if (!q3n_active && i == core && R_LiquidMedium (contents) == CONTENTS_WATER)
				R_SubmergedWake (pos, lin, top, size, dt);
			LiquidHold (in, size, density, R_LiquidMedium (in) == CONTENTS_WATER
				? WaterDragSpeed (lin, r->half[i], m) : Length (lin), Length (ang), &h);
			g = 1 + (h.gravity - 1) * under;
			// eaten from the inside, it's ever less for the liquid to hold:
			// it rides the surface until it's mostly gone, then goes under
			// as fast as the liquid lets it, quickly in slime and hardly at
			// all in lava
			if (EatsAt (in) && r->burn > 0.7f)
				g += (1 - g) * min (1.0f, (r->burn - 0.7f) / 0.2f);
			x = h.drag * under * dt;
			e = expf (-x);
			VectorMA (flow, e, lin, lin);
			VectorScale (ang, expf (-h.spin * under * dt), ang);
			PHYS_SetVelocity (r->body[i], lin, ang);
			// the drag takes the motion each frame after the step, which
			// would let a frame's worth of falling through each frame however
			// thick the liquid: its weight is let through as the drag
			// would, so it sinks as slowly as the liquid lets it
			if (x > 0.001f)
				g /= x * (e / (1 - e) + 0.5f);

			if (EatsAt (in) && !r->consumed)
			{
				VectorCopy (pos, p);
				p[2] = top;
				if (!q3n_active)
					R_LiquidEating (p, in, r->burn, size, dt);
				eatingparts++;
				if (i == core || !eating)
				{
					eating = in;
					eatline = top;
				}
			}
			if (i == core && EatsAt (in))
				coreeaten = true;
		}
		// Let contacts carry a fast slide, then regain grip near rest.
		// Separate thresholds avoid switching back and forth on a slope.
		{
			float slideSpeed = r->wetslide[i] ? 6 : 16;
			int sliding = R_LiquidMedium (in) == CONTENTS_WATER
				&& lin[0]*lin[0] + lin[1]*lin[1] > slideSpeed * slideSpeed;
			if (sliding != r->wetslide[i])
			{
				PHYS_SetWetSliding (r->body[i], sliding);
				r->wetslide[i] = sliding;
			}
		}
		if (fabs (g - r->lastgravity[i]) > 0.02f)
		{
			PHYS_SetGravityFactor (r->body[i], g);
			PHYS_Wake (r->body[i]);
			r->lastgravity[i] = g;
		}
	}

	// every part of it lying in water clouds the water round it red, a
	// share of the whole body's seeping, freshly as it's killed, goes in or
	// is hit there; slime eats it, and the whole body leaks hard from the
	// parts in it (gl_waterblood.c)
	if (numblood)
	{
		if (cl.time - r->wettime > 1)
			r->bleedtime = cl.time;
		r->wettime = cl.time;
	}
	for (i=0 ; i<numblood && !q3n_active ; i++)
	{
		j = bloodpart[i];
		R_WaterBloodBody (bloodat[i], bloodtop[i], bloodin[i],
			1.0f / (bloodin[i] == CONTENTS_SLIME ? numslime : present), dt,
			cl.time - max (max (r->starttime, r->lasthittime), r->bleedtime), BloodPiece (r, j), &r->partwet[j]);
	}

	if (splash > 0 && cl.time - r->lastsplash > 0.15)
	{
		// a body crashes in once, not again as each of its parts goes in
		heard = ENTER_PIECE;
		if (splashbody)
		{
			heard = ENTER_BODY;
			if (cl.time >= r->lastcrash && cl.time - r->lastcrash < 0.75)
				heard = ENTER_QUIET;
			else
				r->lastcrash = cl.time;
		}
		if (!q3n_active)
			R_LiquidEnter (splashat, splashin, splash / splashsize, splashsize, heard);
		else if (heard != ENTER_QUIET)
		{
			VectorSet (pos, 0, 0, -splash / splashsize);
			Q3N_Sign (Q3S_SPLASH, splashat, pos, splashsize);
		}
		r->lastsplash = cl.time;
	}

	// it's eaten while its trunk is in it, or half of it
	if (!eating || r->consumed || (!coreeaten && eatingparts * 2 < r->numparts))
		return;
	r->burnin = eating;
	r->burnline = eatline;

	// eaten: joints let go smallest first, between 20% and 80%
	r->burn += EatsAt (eating) * dt;
	for (j=0 ; j<r->profile->numjoints ; j++)
		vol[j] = r->half[r->profile->joints[j].distal][0] * r->half[r->profile->joints[j].distal][1]
			* r->half[r->profile->joints[j].distal][2];
	for (j=0 ; j<r->profile->numjoints ; j++)
	{
		if (r->joint[j] < 0)
			continue;
		order = 0;
		for (k=0 ; k<r->profile->numjoints ; k++)
			if (vol[k] < vol[j] || (vol[k] == vol[j] && k < j))
				order++;
		threshold = 0.2f + 0.6f * order / max (1, r->profile->numjoints - 1);
		if (r->burn < threshold)
			continue;
		PHYS_DestroyConstraint (r->joint[j]);
		r->joint[j] = -1;
		LooseFrom (r, r->profile->joints[j].distal);
		if (r->body[r->profile->joints[j].distal] >= 0 && !q3n_active)
		{
			PHYS_GetTransform (r->body[r->profile->joints[j].distal], pos, q);
			R_RunParticleEffect (pos, up, 73, 24);
			R_WaterBloodParting (pos);		// gushing where it gave
		}
	}

	if (r->burn >= 1)
	{
		// nothing left; the entry stays so the corpse stays hidden
		for (j=0 ; j<r->profile->numjoints ; j++)
		{
			PHYS_DestroyConstraint (r->joint[j]);
			r->joint[j] = -1;
		}
		for (i=0 ; i<r->numparts ; i++)
		{
			PHYS_DestroyBody (r->body[i]);
			r->body[i] = -1;
		}
		r->consumed = true;
	}
}

/*
================
PartScale

What slime or lava has left of a part: loose pieces shrink away, and what
is still joined goes at the end
================
*/
static float PartScale (ragdoll_t *r, int part)
{
	float	from = r->looseat[part] > 0 ? r->looseat[part] : 0.85f;

	if (r->burn <= from)
		return 1;
	return max (0.0f, 1 - (r->burn - from) / max (1 - from, 0.15f));
}

/*
================
FlankRoll

A swimmer (the rotfish) rolls onto whichever flank is nearer the floor
================
*/
static void FlankRoll (ragdoll_t *r, float dt)
{
	float	q[4], m[3][3], lin[3], ang[3], angle, accel, spin, d;
	vec3_t	side, axis, up = {0, 0, 1}, pos;
	int		trunk = r->profile->trunk, i;

	if (r->gibbed || r->body[trunk] < 0)
		return;
	PHYS_GetTransform (r->body[trunk], pos, q);
	QuatToMat (q, m);
	MatVec (m, r->sidenormal, side);
	d = DotProduct (side, up);
	angle = acosf (Clamp (fabs (d), 0, 1));
	if (angle <= DEG2RAD (8))
		return;
	if (d < 0)
		VectorScale (up, -1, up);
	CrossProduct (side, up, axis);
	if (VectorNormalize (axis) < 1e-4f)
		return;
	PHYS_GetVelocity (r->body[trunk], lin, ang);
	spin = DotProduct (ang, axis);
	accel = Clamp (180 * angle - 28 * spin, -220, 220);
	for (i=0 ; i<r->numparts ; i++)
	{
		if (r->body[i] < 0)
			continue;
		PHYS_GetVelocity (r->body[i], lin, ang);
		VectorMA (ang, accel * dt, axis, ang);
		PHYS_SetVelocity (r->body[i], lin, ang);
	}
}

// A released weapon displaces water but is denser than it. Sample its
// oriented box so a long gun entering muzzle first slows progressively.
static void WeaponWater (ragweapon_t *w, float dt)
{
	vec3_t pos, bottom, lin, ang, flow;
	float q[4], m[3][3], radius, share, size, drag;
	int contents;
	liquidhold_t h;

	PHYS_GetTransform (w->body, pos, q);
	QuatToMat (q, m);
	radius = fabsf (m[2][0]) * w->half[0] + fabsf (m[2][1]) * w->half[1]
		+ fabsf (m[2][2]) * w->half[2];
	radius = fmaxf (radius, 0.25f);
	VectorCopy (pos, bottom);
	bottom[2] -= radius;
	contents = ContentsAt (bottom);
	if (R_LiquidMedium (contents) != CONTENTS_WATER)
	{
		// The bottom can be just inside the bed on a contact.
		contents = ContentsAt (pos);
		if (R_LiquidMedium (contents) != CONTENTS_WATER)
		{
			if (w->wet)
				PHYS_SetGravityFactor (w->body, 1);
			w->wet = false;
			return;
		}
		VectorCopy (pos, bottom);
	}
	PHYS_GetVelocity (w->body, lin, ang);
	if (cl_corpsedamage.value && R_WaterPressure (pos, lin, dt, 0.55f))
		PHYS_Wake (w->body);
	else if (w->wet && !PHYS_IsActive (w->body))
		return;

	share = Clamp ((LiquidTop (bottom) - pos[2] + radius) / (2 * radius), 0, 1);
	size = 2 * cbrtf (w->half[0] * w->half[1] * w->half[2]);
	R_LocalCurrent (bottom, contents, false, flow);
	VectorSubtract (lin, flow, lin);
	LiquidHold (contents, size, 1800, WaterDragSpeed (lin, w->half, m), Length (ang), &h);
	drag = expf (-h.drag * share * dt);
	VectorMA (flow, drag, lin, lin);
	VectorScale (ang, expf (-h.spin * share * dt), ang);
	PHYS_SetGravityFactor (w->body, 1 + (h.gravity - 1) * share);
	PHYS_SetVelocity (w->body, lin, ang);
	w->wet = true;
}

/*
================
Rag_Pieces

Weapons leave their hands when due; weapons and fragments that have had
their time go
================
*/
static void Rag_Pieces (ragdoll_t *r, float dt)
{
	ragweapon_t	*w;
	int			i, j, frag;
	vec3_t		pos;
	float		q[4];

	for (i=0 ; i<r->numweapons ; i++)
	{
		w = &r->weapons[i];
		if (w->gone)
			continue;
		if (w->body < 0 && cl.time >= w->release)
			ReleaseWeapon (r, w);
		else if (w->body >= 0 && cl.time >= w->expire)
		{
			PHYS_DestroyBody (w->body);
			w->body = -1;
			w->gone = true;
		}
		if (w->body >= 0)
			WeaponWater (w, dt);
	}

	if (!r->gibbed)
		return;
	for (frag=0 ; frag<r->numfrags ; frag++)
	{
		if (r->fragexpire[frag] <= 0 || cl.time < r->fragexpire[frag])
			continue;
		r->fragexpire[frag] = -1;		// gone
		for (j=0 ; j<r->profile->numjoints ; j++)
			if (r->partfrag[r->profile->joints[j].distal] == frag)
			{
				PHYS_DestroyConstraint (r->joint[j]);
				r->joint[j] = -1;
			}
		for (i=0 ; i<r->numparts ; i++)
			if (r->partfrag[i] == frag && r->body[i] >= 0)
			{
				PHYS_GetTransform (r->body[i], pos, q);
				if (!q3n_active)
					R_WaterBloodGone (&pos, 1, BloodPiece (r, i), 1);		// its blood in the water goes with it
				PHYS_DestroyBody (r->body[i]);
				r->body[i] = -1;
			}
		// a weapon whose hand has gone goes with it
		for (i=0 ; i<r->numweapons ; i++)
			if (r->weapons[i].body < 0 && r->partfrag[r->weapons[i].hand] == frag)
				r->weapons[i].gone = true;
	}
}

/*
================
Rag_Bleed

A body splashes blood where it strikes something hard: a whole one once
at a time, where its part struck hardest, and a part not again for half a
second.  A gibbed body's fragments splash where each strikes, and pool it
where they come to rest, the head and the trunk more
================
*/
static int FragPart (ragdoll_t *r, int frag)
{
	int	i;

	i = r->profile->head;
	if (i >= 0 && r->partfrag[i] == frag && r->body[i] >= 0)
		return i;
	for (i=0 ; i<r->numparts ; i++)
		if (r->partfrag[i] == frag && r->body[i] >= 0)
			return i;
	return -1;
}

static void Rag_Bleed (ragdoll_t *r, float dt)
{
	int		frag, part, best;
	float	pos[3], q[4], lin[3], ang[3], was, size, hard, hardest, reach;
	vec3_t	d, knock;

	if (ENHANCED (r_blood) <= 0)
		return;
	if (!r->gibbed)
	{
		best = -1;
		hardest = 0;
		for (part=0 ; part<r->numparts ; part++)
		{
			if (r->body[part] < 0)
				continue;
			PHYS_GetVelocity (r->body[part], lin, ang);
			was = Length (r->partvel[part]);
			VectorSubtract (lin, r->partvel[part], d);
			hard = Length (d);
			if (was > 80 && hard > max (was * 0.5f, 120) && hard > hardest
				&& cl.time - r->partknock[part] > 0.5 && cl.time - r->lastknock > 0.25)
			{
				best = part;
				hardest = hard;
				VectorCopy (r->partvel[part], knock);
			}
			VectorCopy (lin, r->partvel[part]);
		}
		if (best >= 0)
		{
			PHYS_GetTransform (r->body[best], pos, q);
			reach = max (r->half[best][0], max (r->half[best][1], r->half[best][2]));
			if (q3n_active)
				Q3N_Sign (Q3S_KNOCK, pos, knock, 0);
			else
				R_MarkKnock (pos, knock, Length (knock) * dt + reach + 8);
			r->partknock[best] = r->lastknock = cl.time;
		}
		return;
	}
	for (frag=0 ; frag<r->numfrags ; frag++)
	{
		if (r->fragexpire[frag] < 0 || (part = FragPart (r, frag)) < 0)
			continue;
		PHYS_GetTransform (r->body[part], pos, q);
		PHYS_GetVelocity (r->body[part], lin, ang);

		// a knock: what it was doing changed hard
		was = Length (r->fragvel[frag]);
		VectorSubtract (lin, r->fragvel[frag], d);
		if (was > 80 && Length (d) > max (was * 0.5f, 120))
		{
			if (q3n_active)
				Q3N_Sign (Q3S_KNOCK, pos, r->fragvel[frag], 1);
			else
				R_MarkKnock (pos, r->fragvel[frag], was * dt + 24);
		}
		VectorCopy (lin, r->fragvel[frag]);

		// at rest: a pool under it
		if (Length (lin) > 2 && PHYS_IsActive (r->body[part]))
			r->fragstill[frag] = 0;
		else if (!r->fragstill[frag])
			r->fragstill[frag] = cl.time;
		else if (!r->fragpooled[frag] && cl.time - r->fragstill[frag] > 0.4)
		{
			r->fragpooled[frag] = true;
			if (part == r->profile->head)
				size = RandomRange (12, 16);
			else if (frag == 0)
				size = RandomRange (14, 20);
			else
				size = RandomRange (4, 7);
			if (q3n_active)
				Q3N_Sign (Q3S_POOL, pos, r->fragvel[frag], size);
			else
				R_MarkPool (pos, size, 48);
		}
	}
}

/*
================
Living

What the server has alive: a monster or a player
================
*/
static qboolean Living (int entnum)
{
	edict_t	*e;

	if (q2n_active)
		return Q2N_Lives (entnum);
	if (q3n_active)
		return Q3N_Lives (entnum);
	if (!sv.active || entnum < 1 || entnum >= sv.num_edicts)
		return false;
	e = EDICT_NUM (entnum);
	if (e->free || e->v.health <= 0 || e->v.deadflag)
		return false;
	return ((int)e->v.flags & (FL_MONSTER | FL_CLIENT)) != 0;
}

/*
================
KeepLiving

The living drawn nearest the view, as many as cl_liverigs, are on their
rigs the whole time: each has one from when it's first drawn, made from
the pose shown.  One that falls out of them, or out of sight, fades back
into its animation as a hit one does, unless it's still reacting.  A rig
already made counts as a little nearer, so two at the edge don't trade
places every frame.  Two are made a frame at most.
================
*/
static void KeepLiving (void)
{
	static int		cand[MAX_EDICTS];
	static float	dist[MAX_EDICTS];
	entity_t	*ent;
	aliashdr_t	*hdr;
	model_t		*model;
	ragdoll_t	*r;
	vec3_t		d;
	int			want, n, i, j, best, started, most = q3n_active ? Q3N_MOST : q2n_active ? Q2G_MAXENTITIES : min (cl.num_entities, MAX_EDICTS);
	float		x;

	for (i=0 ; i<MAX_RAGDOLLS ; i++)
		ragdolls[i].kept = false;
	want = (int)Clamp (cl_liverigs.value, 0, MAX_LIVERIGS - 8);
	if (!want || !ENHANCED (cl_hitreactions))
		return;

	n = 0;
	for (i=1 ; i<most ; i++)
	{
		ent = ShownEntity (i);
		if (!ent || !(model = BodyModel (ent->model)) || (!q2n_active && !q3n_active && model == ent->model && ent->lerpmodel != model)
			|| cl.time - ent->viewseen > 0.1 || !Living (i) || !RigsLiving (model))
			continue;		// in sight lately: drawn in the view, not just posed for a shadow
		// your own body only where it's seen (its shadow poses it too)
		if (q3n_active ? Q3N_Unseen (i) : i == CL_ViewBody () && !chase_active.value && !v_frozenbody && !killcam_on)
			continue;
		r = Rag_ForEntity (i);
		if (r && !r->live)
			continue;
		hdr = (aliashdr_t *)Mod_Extradata (model);
		if (hdr->numverts > MAX_RAGVERTS || hdr->numtris > MAX_RAGTRIS || !ProfileFor (model, hdr))
			continue;
		VectorSubtract (ent->origin, r_refdef.vieworg, d);
		cand[n] = i;
		dist[n] = Length (d) * (r ? 0.8f : 1);
		n++;
	}

	// the nearest first
	started = 0;
	for (j=0 ; j<want && j<n ; j++)
	{
		best = j;
		for (i=j+1 ; i<n ; i++)
			if (dist[i] < dist[best])
				best = i;
		i = cand[j];
		cand[j] = cand[best];
		cand[best] = i;
		x = dist[j];
		dist[j] = dist[best];
		dist[best] = x;

		r = Rag_ForEntity (cand[j]);
		ent = ShownEntity (cand[j]);
		if (r && r->live && r->model != ent->model && r->q2.kind && !strncmp (ent->model->name, Q2_BODIES, sizeof(Q2_BODIES)-1))
		{	// another weapon in hand
			Q2Changes (r);
			Rag_Remove (r);
			r = Rag_StartLive (cand[j]);
		}
		else if (!r && started < 2)
		{
			r = Rag_StartLive (cand[j]);
			started++;
		}
		if (r && r->live && r->fade <= 0)
			r->kept = true;
	}
}

void Rag_Update (float dt)
{
	ragdoll_t	*r;
	int			i, k;
	qboolean	awake;
	float		lin[3], ang[3];

	if (!cl.worldmodel)
		return;
	if (!ENHANCED (cl_ragdolls))
	{
		for (i=0 ; i<MAX_RAGDOLLS ; i++)
			if (ragdolls[i].active && ragdolls[i].entnum < 0)
				Rag_Clear (&ragdolls[i]);		// nothing of it left
			else if (ragdolls[i].active)
				Rag_Remove (&ragdolls[i]);		// the game's corpse shows again
		return;
	}

	Rag_CheckOwners ();
	if (cl.paused || dt <= 0)
		return;
	KeepLiving ();

	for (i=0 ; i<MAX_RAGDOLLS ; i++)
		if (ragdolls[i].active)
			break;
	if (i == MAX_RAGDOLLS)
		return;

	Rag_Projectiles ();
	Rag_UpdateBrushes (dt);
	CPU_Begin (CPU_RIGS);
	for (i=0 ; i<MAX_RAGDOLLS ; i++)
		if (ragdolls[i].active && ragdolls[i].live)
			LiveDrive (&ragdolls[i], dt);
	CPU_End (CPU_RIGS);
	CPU_Begin (CPU_PHYSICS);
	PHYS_SetWorkers ((int)cl_physthreads.value);
	PHYS_Step (dt, sv.active || q3n_active ? sv_gravity.value : 800.0f);
	CPU_End (CPU_PHYSICS);

	for (i=0 ; i<MAX_RAGDOLLS ; i++)
	{
		r = &ragdolls[i];
		if (!r->active)
			continue;
		if (r->live)
		{
			LiveSettle (r, dt);
			continue;
		}

		// out of the bottom of the map, where there's no floor to stop it
		if (r->body[r->profile->gibcore] >= 0)
		{
			vec3_t	pos;
			float	q[4];

			PHYS_GetTransform (r->body[r->profile->gibcore], pos, q);
			if (pos[2] < cl.worldmodel->mins[2] - FALLEN_OUT)
			{
				Con_DPrintf ("ragdoll: %s fell out of the map\n", r->model->name);
				Rag_Clear (r);
				continue;
			}
		}

		Rag_Pieces (r, dt);
		Rag_Bleed (r, dt);
		Rag_Liquids (r, dt);
		if (r->swims && !r->resting)
			FlankRoll (r, dt);

		awake = false;
		for (k=0 ; k<r->numparts ; k++)
			if (r->body[k] >= 0 && PHYS_IsActive (r->body[k]))
				awake = true;
		for (k=0 ; k<r->numweapons ; k++)
			if (r->weapons[k].body >= 0 && PHYS_IsActive (r->weapons[k].body))
				awake = true;

		if (awake)
		{
			r->quiettime = 0;
			r->resting = false;
			// the first real knock ends the soft landing
			if (r->gentle && r->body[0] >= 0)
			{
				PHYS_GetVelocity (r->body[0], lin, ang);
				if (DotProduct (lin, lin) > 400 * 400)
				{
					for (k=0 ; k<r->numparts ; k++)
						if (r->body[k] >= 0)
							PHYS_SetRestitution (r->body[k], 0.1f);
					r->gentle = false;
				}
			}
		}
		else if (!r->quiettime)
			r->quiettime = cl.time;
		else if (cl.time - r->quiettime > REST_TIME)
			r->resting = true;
	}
}

/*
================
Rag_HidesEntity

An entity isn't drawn while a body stands in for it, dead or living on
its rig, nor a gib or head lava or slime has eaten all of (R_PieceGone);
the body draws itself and casts its shadow.  A body gibbed apart from its
head (headapart) leaves QuakeC's thrown head to be seen.  Whose effects in
liquids are the body's: Rag_DeadStandsIn
================
*/
qboolean Rag_HidesEntity (int entnum)
{
	ragdoll_t	*r = Rag_ForEntity (entnum);

	return (r && !r->headapart) || (!q3n_active && R_PieceGone (entnum));
}

/*
================
Rag_DeadStandsIn

A dead body stands in for it, whose parts go into liquids, smoke and are
eaten there, or it's eaten (R_PieceGone); not a living rig, whose entity
keeps the living's own effects in liquids (gl_liquidfx.c)
================
*/
qboolean Rag_DeadStandsIn (int entnum)
{
	ragdoll_t	*r = Rag_ForEntity (entnum);

	return (r && !r->live && !r->headapart) || (!q3n_active && R_PieceGone (entnum));
}

/*
================
Rag_BodyFor

The body standing in for an entity, as the ragdoll review watches it
(gl_ragreview.c): where its parts are and the middle of their bounds,
and whether it's a living rig, gibbed or eaten.  False for none.
================
*/
qboolean Rag_BodyFor (int entnum, ragbody_t *b)
{
	ragdoll_t	*r = Rag_ForEntity (entnum);
	float		q[4], *p;
	int			i, k;

	if (!r)
		return false;
	memset (b, 0, sizeof(*b));
	b->live = r->live;
	b->gibbed = r->gibbed;
	b->consumed = r->consumed;
	for (i=0 ; i<r->numparts ; i++)
	{
		if (r->body[i] < 0)
			continue;
		p = b->part[b->numparts];
		PHYS_GetTransform (r->body[i], p, q);
		for (k=0 ; k<3 ; k++)
		{
			if (!b->numparts || p[k] < b->mins[k])
				b->mins[k] = p[k];
			if (!b->numparts || p[k] > b->maxs[k])
				b->maxs[k] = p[k];
		}
		b->numparts++;
	}
	for (k=0 ; k<3 ; k++)
		b->center[k] = 0.5f * (b->mins[k] + b->maxs[k]);
	return true;
}

/*
================
Rag_ClearFor

The body standing in for an entity taken away at once, the review's
scene being over
================
*/
void Rag_ClearFor (int entnum)
{
	ragdoll_t	*r = Rag_ForEntity (entnum);

	if (r && r->live)
		Rag_Remove (r);
	else if (r)
		Rag_Clear (r);
}

/*
================
Rag_DeathVelocity

The speed a death QuakeC has just reported starts its body with, in
place of the one it died with: the review gives the same launch to scenes
it compares (gl_ragreview.c).  Before the events are applied (host.c).
================
*/
void Rag_DeathVelocity (int entnum, vec3_t velocity)
{
	int		i;

	for (i=0 ; i<numevents ; i++)
		if (events[i].type == REV_DEATH && events[i].ent == entnum)
			VectorCopy (velocity, events[i].velocity);
}

/*
=============================================================================

DRAWING

=============================================================================
*/

static void BodyXform (int body, vec3_t startpos, float startrot[3][3], xform_t *x)
{
	float	cur[3][3], q[4];

	x->ok = body >= 0;
	x->scale = 1;
	if (!x->ok)
		return;
	PHYS_GetTransform (body, x->to, q);
	QuatToMat (q, cur);
	MatMulTranspose (cur, startrot, x->rot);
	VectorCopy (startpos, x->from);
}

/*
================
PoseRagdoll

Where every triangle of a body is this frame, worked out once and drawn
as often as it's needed: in the view, and into the shadows of lights
(gl_shadow.c)
================
*/
typedef struct
{
	int			frame;			// r_framecount it was posed for
	qboolean	anyvisible;
	vec3_t		mins, maxs;
	vec3_t		corners[MAX_RAGTRIS][3];
	vec3_t		facenormals[MAX_RAGTRIS];
	vec3_t		normals[MAX_RAGVERTS];
	byte		visible[MAX_RAGTRIS], smooth[MAX_RAGTRIS];
	xform_t		parts[RAG_MAXPARTS];
	qboolean	heldok;			// the held weapon shows, here
	float		heldplace[3][4];
} ragpose_t;

static ragpose_t	ragposes[MAX_RAGDOLLS];

// the held weapon's place in the captured pose, carried on by x
static void HeldXform (ragpose_t *pose, xform_t *x, float place[3][4])
{
	vec3_t	d;
	int		i, j, k;

	pose->heldok = x->ok;
	if (!x->ok)
		return;
	for (i=0 ; i<3 ; i++)
	{
		for (j=0 ; j<3 ; j++)
		{
			pose->heldplace[i][j] = 0;
			for (k=0 ; k<3 ; k++)
				pose->heldplace[i][j] += x->scale * x->rot[i][k] * place[k][j];
		}
		d[i] = place[i][3] - x->from[i];
	}
	for (i=0 ; i<3 ; i++)
		pose->heldplace[i][3] = x->to[i] + x->scale * DotProduct (x->rot[i], d);
	// room for it in the bounds
	for (k=0 ; k<3 ; k++)
	{
		pose->mins[k] = min (pose->mins[k], pose->heldplace[k][3] - 24);
		pose->maxs[k] = max (pose->maxs[k], pose->heldplace[k][3] + 24);
	}
}

static qboolean HeldHides (ragdoll_t *r, mtriangle_t *tri)
{
	const byte	*vp;

	if (!r->held || !(vp = R_HeldParts (r->model)))
		return false;
	return vp[tri->vertindex[0]] == HP_GUN || vp[tri->vertindex[0]] == HP_FLASH;
}

static int DrawCornerPart (ragdoll_t *r, mtriangle_t *tri, int t, int corner);
static float BodyAlpha (ragdoll_t *r);

static ragpose_t *PoseRagdoll (ragdoll_t *r)
{
	ragpose_t	*pose = &ragposes[r - ragdolls];
	xform_t		*parts = pose->parts, weapons[MAX_RAGWEAPONS];
	aliashdr_t	*hdr;
	mtriangle_t	*tris;
	ragweapon_t	*w;
	influence_t	*inf;
	vec3_t		a, b, sum, p;
	int			i, j, k, v;

	if (pose->frame == r_framecount)
		return pose;
	pose->frame = r_framecount;
	pose->anyvisible = false;
	if (r->consumed)
		return pose;

	hdr = (aliashdr_t *)Mod_Extradata (r->model);
	tris = (mtriangle_t *)((byte *)hdr + hdr->srctris);

	// a living rig: the animation carried by its parts
	if (r->live)
	{
		const byte	*vp = R_HeldParts (r->model);
		vec3_t		flashmove;
		qboolean	flash, hideflash;
		int			kind;

		LiveDrawVerts (r, r->drawverts);

		// a weapon of its own in place of its gun, as the animation would
		// show it (R_HeldLiving), its own gun's flash moved out to its barrel
		pose->heldok = vp && r->held && R_HeldLiving (r->model, r->held, r->pose1, r->drawverts,
			pose->heldplace, flashmove, &flash);
		hideflash = vp && !pose->heldok && R_HeldFlashOff (r->model, r->pose0, r->pose1);
		if (r->balance.fire.weight)
		{
			flash = r->balance.fire.showflash;
			hideflash = !flash;
		}
		if (vp && R_UpWeapons ())
		{	// upQuake's is in its place
			flash = false;
			hideflash = true;
		}

		VectorSet (pose->mins, 1e9, 1e9, 1e9);
		VectorSet (pose->maxs, -1e9, -1e9, -1e9);
		for (v=0 ; v<r->numverts ; v++)
			for (k=0 ; k<3 ; k++)
			{
				pose->mins[k] = min (pose->mins[k], r->drawverts[v][k]);
				pose->maxs[k] = max (pose->maxs[k], r->drawverts[v][k]);
			}
		if (pose->heldok)
			for (k=0 ; k<3 ; k++)
			{
				pose->mins[k] = min (pose->mins[k], pose->heldplace[k][3] - 24);
				pose->maxs[k] = max (pose->maxs[k], pose->heldplace[k][3] + 24);
			}
		memset (pose->normals, 0, r->numverts * sizeof(vec3_t));
		for (i=0 ; i<r->numtris ; i++)
		{
			kind = pose->heldok ? vp[tris[i].vertindex[0]] : HP_BODY;
			pose->visible[i] = kind != HP_GUN && (kind != HP_FLASH || flash);
			if (hideflash && vp[tris[i].vertindex[0]] == HP_FLASH)
				pose->visible[i] = false;
			for (j=0 ; j<3 ; j++)
			{
				VectorCopy (r->drawverts[tris[i].vertindex[j]], pose->corners[i][j]);
				if (kind == HP_FLASH)
					VectorAdd (pose->corners[i][j], flashmove, pose->corners[i][j]);
			}
			VectorSubtract (pose->corners[i][1], pose->corners[i][0], a);
			VectorSubtract (pose->corners[i][2], pose->corners[i][0], b);
			CrossProduct (b, a, sum);		// Quake's triangles wind clockwise
			for (j=0 ; j<3 ; j++)
				VectorAdd (pose->normals[tris[i].vertindex[j]], sum, pose->normals[tris[i].vertindex[j]]);
		}
		pose->anyvisible = true;
		if (IS_QUAKE3 (r->model->name))
		{	// lit by its own normals, turned with its parts: drawn as it would be without a rig
			LiveXforms (r, parts);
			for (v=0 ; v<r->numverts ; v++)
			{
				inf = &r->influence[v];
				VectorClear (sum);
				for (k=0 ; k<inf->count ; k++)
				{
					MatVec (parts[inf->part[k]].rot, r->animnormals[v], p);
					VectorMA (sum, inf->weight[k], p, sum);
				}
				VectorNormalize (sum);
				VectorCopy (sum, pose->normals[v]);
			}
			pose->heldok = LiveHand (r, r->drawverts, pose->heldplace);
			for (k=0 ; k<3 && pose->heldok ; k++)
			{
				pose->mins[k] = min (pose->mins[k], pose->heldplace[k][3] - 40);
				pose->maxs[k] = max (pose->maxs[k], pose->heldplace[k][3] + 40);
			}
		}
		return pose;
	}

	for (i=0 ; i<r->numparts ; i++)
	{
		BodyXform (r->body[i], r->startpos[i], r->startrot[i], &parts[i]);
		if (r->burn > 0)
			parts[i].scale = PartScale (r, i);
	}
	for (i=0 ; i<r->numweapons ; i++)
	{
		w = &r->weapons[i];
		if (w->gone)
			weapons[i].ok = false;
		else if (w->body >= 0)
			BodyXform (w->body, w->startpos, w->startrot, &weapons[i]);
		else
			weapons[i] = parts[w->hand];	// still in the hand
	}

	// an intact body bends at its seams
	if (!r->gibbed)
		for (v=0 ; v<r->numverts ; v++)
		{
			inf = &r->influence[v];
			VectorClear (sum);
			for (k=0 ; k<inf->count ; k++)
				if (parts[inf->part[k]].ok)
				{
					ApplyXform (&parts[inf->part[k]], r->verts[v], p);
					VectorMA (sum, inf->weight[k], p, sum);
				}
			VectorCopy (sum, r->drawverts[v]);
		}

	// every corner from the piece it belongs to
	memset (pose->normals, 0, r->numverts * sizeof(vec3_t));
	VectorSet (pose->mins, 1e9, 1e9, 1e9);
	VectorSet (pose->maxs, -1e9, -1e9, -1e9);
	for (i=0 ; i<r->numtris ; i++)
	{
		xform_t	*x = NULL;

		pose->visible[i] = 0;
		pose->smooth[i] = 0;
		if (HeldHides (r, &tris[i]) || r->triflash[i])
			continue;
		if (r->triweapon[i])
		{
			x = &weapons[r->triweapon[i] - 1];
			if (!x->ok)
				continue;
		}
		else if (r->gibbed && r->fragexpire[r->trifrag[i]] < 0)
			continue;

		for (j=0 ; j<3 ; j++)
		{
			v = tris[i].vertindex[j];
			if (x)
				ApplyXform (x, r->verts[v], pose->corners[i][j]);
			else if (r->gibbed)
			{
				k = DrawCornerPart (r, &tris[i], i, j);
				if (!parts[k].ok)
					break;
				ApplyXform (&parts[k], r->verts[v], pose->corners[i][j]);
			}
			else
				VectorCopy (r->drawverts[v], pose->corners[i][j]);
			for (k=0 ; k<3 ; k++)
			{
				pose->mins[k] = min (pose->mins[k], pose->corners[i][j][k]);
				pose->maxs[k] = max (pose->maxs[k], pose->corners[i][j][k]);
			}
		}
		if (j < 3)
			continue;
		pose->visible[i] = 1;
		pose->anyvisible = true;

		VectorSubtract (pose->corners[i][1], pose->corners[i][0], a);
		VectorSubtract (pose->corners[i][2], pose->corners[i][0], b);
		CrossProduct (b, a, pose->facenormals[i]);		// Quake's triangles wind clockwise
		if (!x && !r->gibbed)
		{
			pose->smooth[i] = 1;
			for (j=0 ; j<3 ; j++)
			{
				v = Welded (r->profile, tris[i].vertindex[j]);
				VectorAdd (pose->normals[v], pose->facenormals[i], pose->normals[v]);
			}
		}
		VectorNormalize (pose->facenormals[i]);
	}
	if (r->profile->weld)
		for (v=0 ; v<r->numverts ; v++)
			VectorCopy (pose->normals[Welded (r->profile, v)], pose->normals[v]);
	pose->heldok = false;
	if ((r->held || r->q3gun) && r->heldweapon >= 0)
		HeldXform (pose, &weapons[r->heldweapon], r->heldplace);
	if (pose->heldok)
		pose->anyvisible = true;
	return pose;
}

/*
================
Rag_Q3Body

One of Quake III's own game's bodies as it is now, for its renderer to draw
(q3game.h): its entity, 0 when it has none, or -1 for no body at all
================
*/
int Rag_Q3Body (int i, rag3body_t *out)
{
	static vec3_t	caps[MAX_RAGDOLLS][MAX_CAPTRIS][3], capnormals[MAX_RAGDOLLS][MAX_CAPTRIS][3];
	static float	capst[MAX_RAGDOLLS][MAX_CAPTRIS][3][2];
	static byte		cappieces[MAX_RAGDOLLS][MAX_CAPTRIS], pieces[MAX_RAGDOLLS][MAX_RAGTRIS];
	static vec3_t	(*normals[MAX_RAGDOLLS])[3];
	q3bodymesh_t	*m = &out->mesh;
	ragdoll_t	*r = &ragdolls[i];
	ragpose_t	*pose;
	ragcap_t	*cap;
	vec3_t		a, b, normal;
	int			j, k, n;

	if (i < 0 || i >= MAX_RAGDOLLS || !r->active)
		return -1;
	memset (out, 0, sizeof(*out));
	out->live = r->live;
	out->start = r->starttime;
	pose = PoseRagdoll (r);
	if (r->consumed || !pose->anyvisible)
		return max (r->entnum, 0);
	out->model = r->model;
	m->numverts = r->numverts;
	m->numtris = r->numtris;
	VectorCopy (pose->mins, m->mins);
	VectorCopy (pose->maxs, m->maxs);
	m->verts = r->drawverts[0];
	m->normals = pose->normals[0];
	if (r->live)
	{
		out->holds = pose->heldok;
		memcpy (out->hand, pose->heldplace, sizeof(out->hand));
		return r->entnum;
	}
	if (!r->gibbed)
	{
		for (j=0 ; j<r->numverts ; j++)
			VectorNormalize (pose->normals[j]);
		return max (r->entnum, 0);
	}
	if (!normals[i] && !(normals[i] = malloc (MAX_RAGTRIS * sizeof(*normals[i]))))
		return -1;
	m->apart = true;
	m->corners = pose->corners[0][0];
	m->cornernormals = normals[i][0][0];
	m->pieces = pieces[i];
	out->pieces = r->numfrags;
	for (j=0 ; j<r->numfrags ; j++)
		VectorCopy (r->fragvel[j], out->moving[j]);
	for (j=0 ; j<r->numtris ; j++)
	{
		pieces[i][j] = pose->visible[j] ? r->trifrag[j] : 255;
		for (k=0 ; k<3 ; k++)
			VectorCopy (pose->facenormals[j], normals[i][j][k]);
	}
	for (j=0, n=0, cap=r->caps ; j<r->numcaps ; j++, cap++)
	{
		if (cap->frag < 0 || cap->frag >= RAG_MAXPARTS || r->fragexpire[cap->frag] < 0)
			continue;
		for (k=0 ; k<3 && pose->parts[cap->part[k]].ok ; k++)
		{
			ApplyXform (&pose->parts[cap->part[k]], cap->pos[k], caps[i][n][k]);
			capst[i][n][k][0] = cap->st[k][0];
			capst[i][n][k][1] = cap->st[k][1];
		}
		if (k < 3)
			continue;
		VectorSubtract (caps[i][n][1], caps[i][n][0], a);
		VectorSubtract (caps[i][n][2], caps[i][n][0], b);
		CrossProduct (b, a, normal);
		VectorNormalize (normal);
		for (k=0 ; k<3 ; k++)
			VectorCopy (normal, capnormals[i][n][k]);
		cappieces[i][n++] = cap->frag;
	}
	m->numcaps = n;
	m->caps = caps[i][0][0];
	m->capst = capst[i][0][0];
	m->capnormals = capnormals[i][0][0];
	m->cappieces = cappieces[i];
	return max (r->entnum, 0);
}

// The level's begun again on the same map
void Rag_Q3Clear (void)
{
	int		i;

	for (i=0 ; i<MAX_RAGDOLLS ; i++)
		if (ragdolls[i].active)
			Rag_Remove (&ragdolls[i]);
	numevents = 0;
	memset (lasthit, 0, sizeof(lasthit));
	memset (vitality, 0, sizeof(vitality));
}

int Rag_Q3Most (void)
{
	return MAX_RAGDOLLS;
}

/*
================
Rag_DrawnVerts

A living entity's mesh as it was drawn just now, in the world, by the
model's own vertices: its rig's, reacting to a hit, or its animation's.
False if it wasn't drawn.
================
*/
qboolean Rag_DrawnVerts (int entnum, model_t *model, vec3_t *out)
{
	entity_t	*ent;
	ragdoll_t	*r;
	int			pose0, pose1;
	float		blend;

	if (entnum <= 0 || entnum >= MAX_EDICTS || !model || model->type != mod_alias)
		return false;
	ent = &cl_entities[entnum];
	if (!ShownPose (ent, model, &pose0, &pose1, &blend))
		return false;
	r = Rag_ForEntity (entnum);
	if (r && r->live && r->model == model && r->numverts)
	{
		PoseRagdoll (r);
		memcpy (out, r->drawverts, r->numverts * sizeof(vec3_t));
		return true;
	}
	CapturePose (ent, (aliashdr_t *)Mod_Extradata (model), pose0, pose1, blend, out);
	return true;
}

/*
================
WoundBody

A hit on a body marks its skin where it meets it, as it lies (gl_wounds.c)
================
*/
static void WoundBody (ragdoll_t *r, vec3_t start, vec3_t end, vec3_t hint, woundkind_t kind, float damage)
{
	ragpose_t	*pose;

	if (q3n_active)
		return;
	pose = PoseRagdoll (r);
	if (pose->anyvisible)
		r->wounds = R_WoundsBody (r->wounds, r->model, r->entnum, pose->corners, pose->visible,
			start, end, hint, kind, damage);
}

/*
================
Rag_DrawCaster

One body as bare triangles, for its shadow: runs of the triangles shown,
straight from where they were posed
================
*/
void Rag_DrawCaster (int i)
{
	ragdoll_t	*r;
	ragpose_t	*pose;
	int			t, first;

	if (i < 0 || i >= MAX_RAGDOLLS || !ENHANCED (cl_ragdolls) || !ragdolls[i].active)
		return;
	r = &ragdolls[i];
	pose = PoseRagdoll (r);
	if (!pose->anyvisible)
		return;
	glEnableClientState (GL_VERTEX_ARRAY);
	glVertexPointer (3, GL_FLOAT, 0, pose->corners);
	for (t=0 ; t<r->numtris ; )
	{
		while (t < r->numtris && !pose->visible[t])
			t++;
		first = t;
		while (t < r->numtris && pose->visible[t])
			t++;
		if (t > first)
			glDrawArrays (GL_TRIANGLES, first*3, (t - first)*3);
	}
	glDisableClientState (GL_VERTEX_ARRAY);
	if (pose->heldok && r->q3gun)
		R_Q3GunPlaced (r->q3gun, pose->heldplace, true);
	else if (pose->heldok)
		R_HeldDrawPlaced (r->held, pose->heldplace, 0, NULL, true);
}

/*
================
Rag_CasterBounds

Where each body is, for choosing which lights cast shadows, and the
entity a living one stands in for (0 for the dead, whose entity may have
gone to something else); false past the last
================
*/
qboolean Rag_CasterBounds (int i, vec3_t mins, vec3_t maxs, int *entnum)
{
	ragpose_t	*pose;

	if (i < 0 || i >= MAX_RAGDOLLS || !ENHANCED (cl_ragdolls))
		return false;
	*entnum = ragdolls[i].active && ragdolls[i].live ? ragdolls[i].entnum : 0;
	if (!ragdolls[i].active || BodyAlpha (&ragdolls[i]) <= 0
		|| (ragdolls[i].live && IS_QUAKE3 (ragdolls[i].model->name) && ragdolls[i].skinnum & 1<<Q3P_INVIS))
	{
		VectorSet (mins, 1, 1, 1);
		VectorSet (maxs, -1, -1, -1);		// empty
		return true;
	}
	pose = PoseRagdoll (&ragdolls[i]);
	if (!pose->anyvisible)
	{
		VectorSet (mins, 1, 1, 1);
		VectorSet (maxs, -1, -1, -1);
		return true;
	}
	VectorCopy (pose->mins, mins);
	VectorCopy (pose->maxs, maxs);
	return true;
}

static int DrawCornerPart (ragdoll_t *r, mtriangle_t *tri, int t, int corner)
{
	int		part = r->influence[tri->vertindex[corner]].part[0];

	return r->partfrag[part] == r->trifrag[t] ? part : r->tripart[t];
}

extern int		playertextures;
extern cvar_t	gl_nocolors;

/*
================
DrawRagdoll

Each piece in the light where it lies: once a body's been cut apart its
pieces may lie rooms apart, and a weapon thrown loose lies where it fell,
so they're lit from the boxes around them, not all from the middle of
everything (which could hang over a slime pit and turn them all green)
================
*/
#define	LIGHT_GROUPS	(RAG_MAXPARTS + MAX_RAGWEAPONS)

typedef struct
{
	qboolean	used;
	vec3_t		mins, maxs;
	float		shadelight;
	vec3_t		tint, enhlight;
	float		cube[18];		// the enhanced light on each side (R_ModelCube)
	qboolean	cubed;
	gridlight_t	grid;			// a Quake III map's own
	qboolean	gridded;
	float		share[SHADOW_SLOTS + 1];
} raglight_t;

// the light a weapon takes: its own once it's thrown loose, else that of
// the hand holding it
static int WeaponGroup (ragdoll_t *r, int w)
{
	int		frag;

	if (r->weapons[w].body >= 0)
		return RAG_MAXPARTS + w;
	frag = r->gibbed ? r->partfrag[r->weapons[w].hand] : 0;
	return frag < RAG_MAXPARTS ? frag : 0;
}

// a triangle's: its weapon's, else its piece's once cut apart, else the body's
static int TriGroup (ragdoll_t *r, int tri)
{
	if (r->triweapon[tri])
		return WeaponGroup (r, r->triweapon[tri] - 1);
	return r->gibbed && r->trifrag[tri] < RAG_MAXPARTS ? r->trifrag[tri] : 0;
}

static void GrowLight (raglight_t *g, vec3_t p)
{
	int		k;

	g->used = true;
	for (k=0 ; k<3 ; k++)
	{
		g->mins[k] = min (g->mins[k], p[k]);
		g->maxs[k] = max (g->maxs[k], p[k]);
	}
}

// the light in a box, as an alias model is lit; key tells the box from
// others'
static void BoxLight (raglight_t *g, uintptr_t key)
{
	extern msurface_t	*lightsurf;
	extern vec3_t		lightspot;
	extern int			lightds, lightdt;
	vec3_t		center, a;
	float		ambient, l;
	int			i;

	VectorAdd (g->mins, g->maxs, center);
	VectorScale (center, 0.5f, center);
	ambient = g->shadelight = R_LightPointBox (g->mins, g->maxs);
	R_LightPointTint (g->tint);
	E_LightPoint (lightsurf, lightds, lightdt, g->enhlight);
	if (PointSolid (center))
		g->cubed = false;
	else
		g->cubed = R_ModelCube (key, center, g->cube);
	g->gridded = R_GridEnhanced () && R_GridLight (key, center, &g->grid);
	for (i=0 ; i<MAX_DLIGHTS && !g->cubed ; i++)		// the cube has them, from where they are
		if (cl_dlights[i].die >= cl.time)
		{
			VectorSubtract (center, cl_dlights[i].origin, a);
			l = cl_dlights[i].radius - Length (a);
			if (l > 0 && (l *= R_FlashSeen (&cl_dlights[i], center)) > 0)
			{
				ambient += l;
				g->shadelight += l;
				l = r_maplights.value * pow (l / 128.0, 2.2);
				g->enhlight[0] += l * cl_dlights[i].color[0];
				g->enhlight[1] += l * cl_dlights[i].color[1];
				g->enhlight[2] += l * cl_dlights[i].color[2];
			}
		}
	if (ambient > 128)
		ambient = 128;
	if (ambient + g->shadelight > 192)
		g->shadelight = 192 - ambient;
	g->shadelight /= 200.0f;
	R_ShadowShares (lightsurf ? lightspot : center, g->enhlight, g->share);
}

// Quake III's: its skins are shaders, and its light its own
static void DrawQ3Pieces (ragdoll_t *r, ragpose_t *pose, const byte *trigroup, const raglight_t *lights)
{
	static vec3_t	normals[MAX_RAGTRIS][3];
	mtriangle_t	*tris;
	aliashdr_t	*hdr = (aliashdr_t *)Mod_Extradata (r->model);
	vec3_t		mid;
	int			i, j, k;

	tris = (mtriangle_t *)((byte *)hdr + hdr->srctris);
	for (i=0 ; i<r->numtris ; i++)
		for (j=0 ; j<3 && pose->visible[i] ; j++)
		{
			VectorCopy (pose->smooth[i] ? pose->normals[tris[i].vertindex[j]] : pose->facenormals[i], normals[i][j]);
			VectorNormalize (normals[i][j]);
		}
	for (k=0 ; k<LIGHT_GROUPS ; k++)
		if (lights[k].used)
		{
			VectorAdd (lights[k].mins, lights[k].maxs, mid);
			VectorScale (mid, 0.5f, mid);
			R_Q3RagDraw (pose->corners, normals, pose->visible, trigroup, k, mid);
		}
	if (pose->heldok)
		R_Q3GunPlaced (r->q3gun, pose->heldplace, false);
}

static void DrawRagdoll (ragdoll_t *r)
{
	static raglight_t	lights[LIGHT_GROUPS];
	static byte		trigroup[MAX_RAGTRIS];
	static vec3_t	capverts[MAX_CAPTRIS][3];
	static byte		capok[MAX_CAPTRIS];
	ragpose_t	*pose = PoseRagdoll (r);
	xform_t		*parts = pose->parts;
	aliashdr_t	*hdr;
	mtriangle_t	*tris;
	stvert_t	*st;
	raglight_t	*g;
	ragcap_t	*cap;
	vec3_t		n, lightdir = {0.577f, 0.0f, 0.816f};
	float		s, t, dots, l;
	int			i, j, k, v, texnum, held = -1;
	qboolean	quake3 = IS_QUAKE3 (r->model->name);

	hdr = (aliashdr_t *)Mod_Extradata (r->model);
	tris = (mtriangle_t *)((byte *)hdr + hdr->srctris);
	st = (stvert_t *)((byte *)hdr + hdr->srcstverts);

	if (r->consumed || !pose->anyvisible)
		return;
	if (R_CullBox (pose->mins, pose->maxs))
		return;

	// the box around each piece, and its light
	for (k=0, g=lights ; k<LIGHT_GROUPS ; k++, g++)
	{
		g->used = false;
		VectorSet (g->mins, 1e9, 1e9, 1e9);
		VectorSet (g->maxs, -1e9, -1e9, -1e9);
	}
	for (i=0 ; i<r->numtris ; i++)
	{
		if (!pose->visible[i])
			continue;
		trigroup[i] = TriGroup (r, i);
		for (j=0 ; j<3 ; j++)
			GrowLight (&lights[trigroup[i]], pose->corners[i][j]);
	}
	for (i=0, cap=r->caps ; r->gibbed && i<r->numcaps ; i++, cap++)
	{
		capok[i] = false;
		if (r->fragexpire[cap->frag] < 0 || cap->frag < 0 || cap->frag >= RAG_MAXPARTS)
			continue;
		for (j=0 ; j<3 && parts[cap->part[j]].ok ; j++)
			ApplyXform (&parts[cap->part[j]], cap->pos[j], capverts[i][j]);
		if (j < 3)
			continue;
		capok[i] = true;
		for (j=0 ; j<3 ; j++)
			GrowLight (&lights[cap->frag], capverts[i][j]);
	}
	if (pose->heldok && r->heldweapon >= 0)
	{
		// the model's own gun is hidden for it: lit where it's placed
		held = WeaponGroup (r, r->heldweapon);
		if (!lights[held].used)
			for (k=0 ; k<3 ; k++)
			{
				lights[held].mins[k] = pose->heldplace[k][3] - 8;
				lights[held].maxs[k] = pose->heldplace[k][3] + 8;
			}
		lights[held].used = true;
	}
	if (quake3)
	{
		DrawQ3Pieces (r, pose, trigroup, lights);
		if (!r->gibbed || !r->numcaps)
			return;
	}
	for (k=0, g=lights ; k<LIGHT_GROUPS ; k++, g++)
		if (g->used)
			BoxLight (g, (uintptr_t)r + k * 16);		// (the caches go by keys 16 apart)
	texnum = hdr->gl_texturenum[r->skinnum < hdr->numskins && r->skinnum >= 0 ? r->skinnum : 0][(int)(cl.time*10) & 3];
	if (r->playerslot >= 0 && !gl_nocolors.value)
		texnum = playertextures + r->playerslot;

	GL_DisableMultitexture ();
	GL_Bind (texnum);
	glShadeModel (GL_SMOOTH);
	glTexEnvf (GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
	GLSL_UseAlias (pose->mins, pose->maxs);
	GLSL_SetModelWet (r->wettime > 0 && !r->burnin && r->playerslot < 0
		&& Q_strcasecmp (r->model->name, "progs/player.mdl") ? 1 - (cl.time - r->wettime) / 4 : 0, 1e6f);
	R_WoundsBind (r->wounds);
	if (r->burnin)
		GLSL_SetModelBurn (r->burn, r->burnline, r->burnin);

	for (k=0, g=lights ; k<LIGHT_GROUPS ; k++, g++)
	{
		if (!g->used || quake3)
			continue;
		GLSL_SetModelLight (g->enhlight, g->cubed ? g->cube : NULL, g->gridded ? &g->grid : NULL);
		GLSL_SetModelShadow (g->share);
		glBegin (GL_TRIANGLES);
		for (i=0 ; i<r->numtris ; i++)
		{
			if (!pose->visible[i] || trigroup[i] != k)
				continue;
			for (j=0 ; j<3 ; j++)
			{
				v = tris[i].vertindex[j];
				s = st[v].s;
				t = st[v].t;
				if (!tris[i].facesfront && st[v].onseam)
					s += hdr->skinwidth / 2;
				if (pose->smooth[i])
				{
					VectorCopy (pose->normals[v], n);
					VectorNormalize (n);
				}
				else
					VectorCopy (pose->facenormals[i], n);
				// Quake's shading runs about 0.7 to 2 across a model
				glNormal3fv (n);
				dots = 1.35f + 0.65f * DotProduct (n, lightdir);
				l = dots * g->shadelight * 0.5f;
				glColor4f (l * g->tint[0], l * g->tint[1], l * g->tint[2], dots * 0.5f);
				glTexCoord2f ((s + 0.5f) / hdr->skinwidth, (t + 0.5f) / hdr->skinheight);
				glVertex3fv (pose->corners[i][j]);
			}
		}
		glEnd ();
	}
	if (held >= 0 && !quake3)
	{
		g = &lights[held];
		GLSL_SetModelLight (g->enhlight, g->cubed ? g->cube : NULL, g->gridded ? &g->grid : NULL);
		GLSL_SetModelShadow (g->share);
		R_HeldDrawPlaced (r->held, pose->heldplace, g->shadelight, g->tint, false);
	}

	// the cut rims, seen from either side
	if (r->gibbed && r->numcaps)
	{
		GLSL_SetModelWounds (0);
		GL_Bind (capstexture);
		for (k=0, g=lights ; k<RAG_MAXPARTS ; k++, g++)
		{
			if (!g->used)
				continue;
			GLSL_SetModelLight (g->enhlight, g->cubed ? g->cube : NULL, g->gridded ? &g->grid : NULL);
			GLSL_SetModelShadow (g->share);
			l = g->shadelight * 0.6f;
			glColor4f (l * g->tint[0], l * g->tint[1], l * g->tint[2], 0.6f);
			glBegin (GL_TRIANGLES);
			for (i=0, cap=r->caps ; i<r->numcaps ; i++, cap++)
			{
				if (!capok[i] || cap->frag != k)
					continue;
				for (j=0 ; j<6 ; j++)
				{
					v = j < 3 ? j : 5 - j;
					glTexCoord2f (cap->st[v][0], cap->st[v][1]);
					glVertex3fv (capverts[i][v]);
				}
			}
			glEnd ();
		}
	}

	GLSL_Disable ();
	glTexEnvf (GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
	glShadeModel (GL_FLAT);
	glColor4f (1, 1, 1, 1);
}

// Quake III's own way: what covers, or later what's seen through
static void DrawLive3 (ragdoll_t *r, entity_t *ent, qboolean later)
{
	ragpose_t	*pose = PoseRagdoll (r);
	qboolean	culled = R_CullBox (pose->mins, pose->maxs);

	if (!culled)
		ent->viewseen = cl.time;
	R_Q3LiveDraw (r->entnum, ent, culled ? NULL : r->drawverts, pose->normals, pose->heldok ? pose->heldplace : NULL, later);
}

/*
================
DrawLiveRig

A living rig drawn as its model would be: the same light, skin and
shading, the vertices where the rig has them
================
*/
static void DrawLiveRig (ragdoll_t *r)
{
	entity_t	*ent = ShownEntity (r->entnum);
	aliashdr_t	*hdr;
	mtriangle_t	*tris;
	stvert_t	*st;
	trivertx_t	*n0, *n1;
	vec3_t		mins, maxs, enhlight, nrm;
	float		s, t, d, l, share[SHADOW_SLOTS + 1];
	int			i, j, k, v, texnum;

	if (!ent)
		return;
	if (IS_QUAKE3 (r->model->name))
	{
		DrawLive3 (r, ent, false);
		return;
	}
	hdr = (aliashdr_t *)Mod_Extradata (r->model);
	tris = (mtriangle_t *)((byte *)hdr + hdr->srctris);
	st = (stvert_t *)((byte *)hdr + hdr->srcstverts);
	n0 = (trivertx_t *)((byte *)hdr + hdr->srcverts) + r->pose0 * hdr->numverts;
	n1 = (trivertx_t *)((byte *)hdr + hdr->srcverts) + r->pose1 * hdr->numverts;

	PoseRagdoll (r);	// fills drawverts
	VectorCopy (ragposes[r - ragdolls].mins, mins);
	VectorCopy (ragposes[r - ragdolls].maxs, maxs);
	if (R_CullBox (mins, maxs))
		return;
	ent->viewseen = cl.time;		// in sight, as its body (KeepLiving)

	R_AliasLighting (ent, enhlight);
	{
		extern vec3_t		lightspot;
		extern msurface_t	*lightsurf;

		R_ShadowShares (lightsurf ? lightspot : ent->origin, enhlight, share);
	}
	texnum = hdr->gl_texturenum[r->skinnum < hdr->numskins && r->skinnum >= 0 ? r->skinnum : 0][(int)(cl.time*10) & 3];
	if (r->playerslot >= 0 && !gl_nocolors.value)
		texnum = playertextures + r->playerslot;

	GL_DisableMultitexture ();
	GL_Bind (texnum);
	glShadeModel (GL_SMOOTH);
	glTexEnvf (GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
	GLSL_UseAlias (mins, maxs);
	R_ModelWet (q2n_active ? 0 : r->entnum, false);		// neither's kept for Quake II's own game
	GLSL_SetModelLight (enhlight, r_modelcubed ? r_modelcube : NULL, r_modelgridded ? &r_modelgrid : NULL);
	GLSL_SetModelShadow (share);
	R_WoundsBind (q2n_active ? 0 : R_WoundsOf (r->entnum, r->model));

	glBegin (GL_TRIANGLES);
	for (i=0 ; i<r->numtris ; i++)
		for (j=0 ; j<3 && ragposes[r - ragdolls].visible[i] ; j++)
		{
			v = tris[i].vertindex[j];
			VectorCopy (ragposes[r - ragdolls].normals[v], nrm);
			VectorNormalize (nrm);
			glNormal3fv (nrm);
			s = st[v].s;
			t = st[v].t;
			if (!tris[i].facesfront && st[v].onseam)
				s += hdr->skinwidth / 2;
			// half scale, as GL_DrawAliasFrame
			d = shadedots[n0[v].lightnormalindex];
			d += (shadedots[n1[v].lightnormalindex] - d) * r->blend;
			l = d * shadelight * 0.5f;
			glColor4f (l * shadetint[0], l * shadetint[1], l * shadetint[2], d * 0.5f);
			glTexCoord2f ((s + 0.5f) / hdr->skinwidth, (t + 0.5f) / hdr->skinheight);
			glVertex3fv (r->drawverts[v]);
		}
	glEnd ();
	if (ragposes[r - ragdolls].heldok)
		R_HeldDrawPlaced (r->held, ragposes[r - ragdolls].heldplace, shadelight, shadetint, false);

	GLSL_Disable ();
	glTexEnvf (GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
	glShadeModel (GL_FLAT);
	glColor4f (1, 1, 1, 1);
}

// what its entity's see-through says, while it stands in for one now: 0
// not drawn, 1 opaque
static float BodyAlpha (ragdoll_t *r)
{
	entity_t	*e;

	e = ShownEntity (r->entnum);
	return e ? R_EntityAlpha (e) : 1;
}

static void DrawBody (ragdoll_t *r)
{
	// your own body, from inside it, only shows in the chase view and
	// the kill cam
	if (r->entnum == CL_ViewBody () && !chase_active.value && !v_frozenbody && !killcam_on)
		return;
	if (r->live)
		DrawLiveRig (r);
	else
		DrawRagdoll (r);
}

void R_DrawRagdolls (void)
{
	int		i;

	if (!ENHANCED (cl_ragdolls))
		return;
	for (i=0 ; i<MAX_RAGDOLLS ; i++)
		if (ragdolls[i].active && BodyAlpha (&ragdolls[i]) >= 1)
			DrawBody (&ragdolls[i]);		// see-through: with its entity's (Rag_DrawEntity)
}

/*
================
Rag_DrawEntity

The body standing in for a see-through entity, drawn among them farthest
first, with its blending (R_DrawTranslucentEntities)
================
*/
void Rag_DrawEntity (int entnum)
{
	ragdoll_t	*r;

	if (!ENHANCED (cl_ragdolls) || !(r = Rag_ForEntity (entnum)))
		return;
	DrawBody (r);
}

void Rag_DrawQ3Later (int entnum)
{
	ragdoll_t	*r;
	entity_t	*ent;

	if (!ENHANCED (cl_ragdolls) || !(r = Rag_ForEntity (entnum)) || !r->live || !IS_QUAKE3 (r->model->name)
		|| !(ent = ShownEntity (entnum)) || R_EntityAlpha (ent) < 1)
		return;
	if (entnum == CL_ViewBody () && !chase_active.value && !v_frozenbody && !killcam_on)
		return;
	DrawLive3 (r, ent, true);
}

// Quake II's light around the powered up, about one on its rig (R_DrawShells)
qboolean Rag_DrawShell (int entnum, float out)
{
	ragdoll_t	*r;
	ragpose_t	*pose;
	mtriangle_t	*tris;
	aliashdr_t	*hdr;
	vec3_t		n;
	int			i, j, v;

	if (!ENHANCED (cl_ragdolls) || !(r = Rag_ForEntity (entnum)) || !r->live)
		return false;
	hdr = (aliashdr_t *)Mod_Extradata (r->model);
	tris = (mtriangle_t *)((byte *)hdr + hdr->srctris);
	pose = PoseRagdoll (r);
	glBegin (GL_TRIANGLES);
	for (i=0 ; i<r->numtris ; i++)
		for (j=0 ; j<3 && pose->visible[i] ; j++)
		{
			v = tris[i].vertindex[j];
			VectorCopy (pose->normals[v], n);
			VectorNormalize (n);
			VectorMA (r->drawverts[v], out, n, n);
			glVertex3fv (n);
		}
	glEnd ();
	return true;
}

/*
=============================================================================

KILL CAM

When you die, the view follows your own body from behind and above,
kept clear of walls, swinging to the side where there's no room behind,
and trailing a little behind the body.

=============================================================================
*/

// Where the camera can stand on the line from "from" toward "want": short
// of any wall, door or lift, and eased off it along its normal so the view
// never grazes it.  Returns how far from "from" that is.
static float CamClear (vec3_t from, vec3_t want, vec3_t out)
{
	trace_t	trace, check;
	vec3_t	d, p;
	float	len;

	CL_CameraTrace (from, want, &trace);
	VectorCopy (trace.endpos, out);

	if (trace.fraction < 1)
	{
		VectorMA (trace.endpos, 10, trace.plane.normal, p);
		CL_CameraTrace (from, p, &check);
		if (check.fraction == 1)
			VectorCopy (p, out);
		else
		{
			// a corner: back off along the line instead
			VectorSubtract (trace.endpos, from, d);
			len = Length (d);
			VectorScale (d, len > 10 ? (len - 10) / len : 0, d);
			VectorAdd (from, d, out);
		}
	}
	VectorSubtract (out, from, d);
	return Length (d);
}

void Rag_KillCam (void)
{
	static vec3_t	campos;
	static double	lastframe;
	ragdoll_t	*r;
	vec3_t		target, from, want, spot, best, d;
	float		q[4], yaw, len, bestlen, full, x;
	int			i, k;

	killcam_on = false;
	if (!ENHANCED (cl_killcam) || !ENHANCED (cl_ragdolls) || cl.stats[STAT_HEALTH] > 0 || !cl.worldmodel)
		return;
	r = Rag_ForEntity (CL_ViewBody ());
	if (!r || r->consumed || r->live)
		return;
	k = r->profile->gibcore;
	if (r->body[k] < 0)
		return;
	PHYS_GetTransform (r->body[k], target, q);

	// measure from a little above the body, which mostly lies on the floor
	VectorCopy (target, from);
	from[2] += 12;
	if (SV_HullPointContents (cl.worldmodel->hulls, 0, from) == CONTENTS_SOLID)
		VectorCopy (target, from);

	// behind, along the way you were facing; failing that, turned aside;
	// failing that, overhead.  Otherwise wherever there's most room.
	full = sqrtf (128*128 + 56*56);
	bestlen = -1;
	VectorCopy (from, best);
	for (i=0 ; i<9 ; i++)
	{
		yaw = DEG2RAD (cl.viewangles[YAW] + ((i + 1) / 2) * 45 * ((i & 1) ? 1 : -1));
		if (i < 8)
			VectorSet (want, target[0] - 128 * cosf (yaw), target[1] - 128 * sinf (yaw), target[2] + 56);
		else
			VectorSet (want, target[0] - 24 * cosf (yaw), target[1] - 24 * sinf (yaw), target[2] + full);
		len = CamClear (from, want, spot);
		if (len > bestlen)
		{
			bestlen = len;
			VectorCopy (spot, best);
		}
		if (len > full - 12)
			break;
	}

	// follow with a little lag, never through a wall; jump there when it's
	// just begun
	if (realtime - lastframe > 0.5)
		VectorCopy (best, campos);
	else
	{
		x = min (1.0f, (float)(realtime - lastframe) * 8);
		for (i=0 ; i<3 ; i++)
			campos[i] += (best[i] - campos[i]) * x;
		VectorSubtract (campos, from, d);
		len = Length (d);
		if (CamClear (from, campos, spot) < len - 1)
			VectorCopy (spot, campos);
	}
	lastframe = realtime;

	VectorCopy (campos, r_refdef.vieworg);
	VectorSubtract (target, campos, d);
	r_refdef.viewangles[YAW] = RAD2DEG (atan2 (d[1], d[0]));
	r_refdef.viewangles[PITCH] = -RAD2DEG (atan2 (d[2], sqrtf (d[0]*d[0] + d[1]*d[1])));
	r_refdef.viewangles[ROLL] = 0;
	killcam_on = true;
}

qboolean Rag_KillCamOn (void)
{
	return killcam_on;
}

/*
=============================================================================

SETUP

=============================================================================
*/

/*
================
BuildMesh

Triangles for the faces of the map or a brush model of it, wound to face the open side; Jolt
only collides with a triangle's front, the side its vertices run
counterclockwise from.  Each polygon's winding comes from all its edges
(Newell), since Quake faces often start with three vertices in a line.
Liquids aren't solid.  The arrays are malloc'd; the caller frees them.
================
*/
static int BuildMesh (model_t *of, float **outverts, int **outtris, int *outnumverts)
{
	int			firstsurf = of->firstmodelsurface, numsurfs = of->nummodelsurfaces;
	model_t		*m = cl.worldmodel;
	msurface_t	*surf;
	float		*verts, *v0, *v1;
	int			*tris, numverts = 0, numtris = 0, numedges = 0, i, j, e, first, flip;
	vec3_t		n, facenormal;
	medge_t		*edge;
	mvertex_t	*vert;

	if (m->brushes && Collide_Format (m->brushes) == COLLIDE_QUAKE3)
	{	// no faces: what stops things there
		cmesh_t		mesh;

		if (!Collide_Mesh (m->brushes, of == m ? 0 : atoi (of->name + 1), Collide_Mask (COLLIDE_QUAKE3, CLIP_CAMERA), &mesh))
			Collide_FreeMesh (&mesh);
		*outverts = mesh.verts;
		*outtris = mesh.tris;
		*outnumverts = mesh.numverts;
		return mesh.numtris;
	}
	for (i=0, surf=m->surfaces+firstsurf ; i<numsurfs ; i++, surf++)
		numedges += surf->numedges;
	verts = malloc ((numedges + 1) * 3 * sizeof(float));
	tris = malloc ((numedges + 1) * 3 * sizeof(int));
	if (!verts || !tris)
	{
		free (verts);
		free (tris);
		*outverts = NULL;
		*outtris = NULL;
		return 0;
	}

	for (i=0, surf=m->surfaces+firstsurf ; i<numsurfs ; i++, surf++)
	{
		if (surf->flags & SURF_DRAWTURB)
			continue;
		first = numverts;
		for (j=0 ; j<surf->numedges ; j++)
		{
			e = m->surfedges[surf->firstedge + j];
			edge = &m->edges[e >= 0 ? e : -e];
			vert = &m->vertexes[e >= 0 ? edge->v[0] : edge->v[1]];
			VectorCopy (vert->position, &verts[numverts*3]);
			numverts++;
		}
		if (surf->numedges < 3)
			continue;

		if (surf->flags & SURF_PLANEBACK)
			VectorScale (surf->plane->normal, -1, facenormal);
		else
			VectorCopy (surf->plane->normal, facenormal);
		VectorClear (n);
		for (j=0 ; j<surf->numedges ; j++)
		{
			v0 = &verts[(first + j)*3];
			v1 = &verts[(first + (j+1) % surf->numedges)*3];
			n[0] += (v0[1] - v1[1]) * (v0[2] + v1[2]);
			n[1] += (v0[2] - v1[2]) * (v0[0] + v1[0]);
			n[2] += (v0[0] - v1[0]) * (v0[1] + v1[1]);
		}
		flip = DotProduct (n, facenormal) < 0;

		for (j=1 ; j<surf->numedges-1 ; j++)
		{
			tris[numtris*3+0] = first;
			tris[numtris*3+1] = flip ? first + j + 1 : first + j;
			tris[numtris*3+2] = flip ? first + j : first + j + 1;
			numtris++;
		}
	}

	*outverts = verts;
	*outtris = tris;
	*outnumverts = numverts;
	return numtris;
}

/*
=============================================================================

DOORS AND LIFTS

Every solid brush entity gets a kinematic body made of its own faces,
moved and turned each frame to where the game has it, so it carries and shoves the
bodies in its way.

=============================================================================
*/

typedef struct
{
	int			body;		// -1 if none
	model_t		*model;		// none, and no body, unless the slot holds a brush
	int			still;		// at rest, its velocity cleared (PHYS_MovePusher)
} ragbrush_t;

static ragbrush_t	brushes[MAX_EDICTS];
static int			numbrushslots;		// past the last slot holding a brush

static void Rag_ClearBrushes (void)
{
	int		i;

	for (i=0 ; i<MAX_EDICTS ; i++)
	{
		brushes[i].body = -1;
		brushes[i].model = NULL;
	}
	numbrushslots = 0;
}

// Quake II's own game has its doors and lifts to itself: by its numbers, as they're drawn
static model_t	*q2brushes[Q2G_MAXENTITIES];
static vec3_t	q2brushat[Q2G_MAXENTITIES], q2brushturn[Q2G_MAXENTITIES];

static void Rag_Q2Brushes (void)
{
	const q2nentity_t	*list;
	float	blend;
	int		i, n, num = Q2N_Entities (&list, &blend);

	memset (q2brushes, 0, sizeof(q2brushes));
	for (i=0 ; i<num ; i++, list++)
	{
		n = list->now.number;
		if (!list->now.solid)
			continue;
		q2brushes[n] = CL_Q2NModel (list->now.model[0]);
		CL_Q2NPlace (list, blend, q2brushat[n], q2brushturn[n]);
	}
}

// A brush model's angles as R_DrawBrushModel turns it, which isn't how an alias model's go
static void BrushTurn (vec3_t angles, float q[4])
{
	vec3_t	forward, right, up;
	float	m[3][3];
	int		i;

	AngleVectors (angles, forward, right, up);
	for (i=0 ; i<3 ; i++)
	{
		m[i][0] = forward[i];
		m[i][1] = -right[i];
		m[i][2] = up[i];
	}
	MatToQuat (m, q);
}

static void Rag_UpdateBrushes (float dt)
{
	ragbrush_t	*b;
	model_t		*model;
	edict_t		*e;
	entity_t	*ent;
	float		*verts, origin[3], angles[3], quat[4];
	int			*tris, numverts, numtris, i, count, end;

	count = sv.active ? sv.num_edicts : cl.num_entities;
	if (q2n_active)
	{
		count = Q2G_MAXENTITIES;
		Rag_Q2Brushes ();
	}
	if (q3n_active)
		count = Q3N_MOST;
	if (count > MAX_EDICTS)
		count = MAX_EDICTS;

	// the slots in use, and those past them still holding a brush to let go
	end = max (count, numbrushslots);
	numbrushslots = 0;
	for (i=1 ; i<end ; i++)
	{
		b = &brushes[i];
		model = NULL;
		if (i < count)
		{
			if (q2n_active)
			{
				model = q2brushes[i];
				VectorCopy (q2brushat[i], origin);
				VectorCopy (q2brushturn[i], angles);
			}
			else if (q3n_active)
				model = Q3N_Brush (i, origin, angles);
			else if (sv.active)
			{
				// the game's own state: right even where the client can't see
				e = EDICT_NUM (i);
				if (!e->free && e->v.solid == SOLID_BSP && e->v.modelindex > 0 && e->v.modelindex < MAX_MODELS)
				{
					model = sv.models[(int)e->v.modelindex];
					VectorCopy (e->v.origin, origin);
					VectorCopy (e->v.angles, angles);
				}
			}
			else
			{
				ent = &cl_entities[i];
				if (ent->model && ent->msgtime == cl.mtime[0])
				{
					model = ent->model;
					VectorCopy (ent->origin, origin);
					VectorCopy (ent->angles, angles);
				}
			}
			if (model && (model->type != mod_brush || model->name[0] != '*'))
				model = NULL;
			if (model)
				BrushTurn (angles, quat);
		}

		if (model != b->model)
		{
			if (b->body >= 0)
				PHYS_DestroyBody (b->body);
			b->body = -1;
			b->model = model;
			if (model)
			{
				numtris = BuildMesh (model, &verts, &tris, &numverts);
				if (numtris)
					b->body = PHYS_CreatePusher (verts, numverts, tris, numtris, origin, quat);
				b->still = false;
				free (verts);
				free (tris);
			}
		}
		if (b->model)
			numbrushslots = i + 1;
		if (b->body >= 0)
			PHYS_MovePusher (b->body, origin, quat, dt, &b->still);
	}
}

/*
================
Rag_NewMap
================
*/
void Rag_NewMap (void)
{
	float	*verts;
	int		*tris, numverts, numtris, i;

	for (i=0 ; i<MAX_RAGDOLLS ; i++)
	{
		ragdolls[i].active = false;
		ragdolls[i].wounds = 0;		// gone with the map's (R_WoundsNewMap)
	}
	numevents = 0;
	memset (lasthit, 0, sizeof(lasthit));
	memset (pellets, 0, sizeof(pellets));
	memset (playeraim, 0, sizeof(playeraim));
	memset (vitality, 0, sizeof(vitality));

	PHYS_Clear ();
	Rag_ClearBrushes ();
	if (!capstexture && !q3n_active)
		Rag_InitCapTexture ();
	if (!cl.worldmodel)
		return;

	// rigs for the map's models worked out now, not at the first death
	for (i=1 ; i<MAX_MODELS && cl.model_precache[i] ; i++)
		if (cl.model_precache[i]->type == mod_alias)
			ProfileFor (cl.model_precache[i], (aliashdr_t *)Mod_Extradata (cl.model_precache[i]));

	for (i=1 ; q2n_active && ENHANCED (cl_ragdolls) && i<255 ; i++)
	{
		model_t	*m = CL_Q2NModel (i);

		if (m && m->type == mod_alias && !strncmp (m->name, Q2_PLAIN "models/monsters/", sizeof(Q2_PLAIN "models/monsters/")-1))
			ProfileFor (m, (aliashdr_t *)Mod_Extradata (m));
	}

	numtris = BuildMesh (cl.worldmodel, &verts, &tris, &numverts);
	if (numtris)
		PHYS_SetWorldMesh (verts, numverts, tris, numtris);
	free (verts);
	free (tris);
}

/*
================
TestGather

"sv_testkill gather [n]": the n nearest living monsters (8 if not said)
stood facing you in rings round you, each where a straight move from you
reaches clear, for a crowd of rigs to hit with "sv_testkill all 1"
================
*/
#define	GATHER_MOST		64

static void TestGather (edict_t *player, int n)
{
	edict_t		*near[GATHER_MOST], *e;
	float		dist[GATHER_MOST], d, radius, yaw;
	vec3_t		delta, spot;
	trace_t		tr;
	int			i, j, count = 0, ring, spots, slot;

	if (n < 1)
		n = 1;
	if (n > GATHER_MOST)
		n = GATHER_MOST;
	for (i=1 ; i<sv.num_edicts ; i++)
	{
		e = EDICT_NUM (i);
		if (e->free || !((int)e->v.flags & FL_MONSTER) || e->v.health <= 0)
			continue;
		VectorSubtract (e->v.origin, player->v.origin, delta);
		d = Length (delta);
		if (count == n && d >= dist[n-1])
			continue;
		if (count < n)
			count++;
		for (j=count-1 ; j>0 && dist[j-1] > d ; j--)
		{
			near[j] = near[j-1];
			dist[j] = dist[j-1];
		}
		near[j] = e;
		dist[j] = d;
	}

	// rings round you, 72 units apart, starting where you look
	for (ring=0, i=0 ; ring<8 && i<count ; ring++)
	{
		radius = 120 + 72 * ring;
		spots = (int)(2 * M_PI * radius / 72);
		for (slot=0 ; slot<spots && i<count ; slot++)
		{
			yaw = player->v.angles[1] + 360.0f * slot / spots;
			e = near[i];
			spot[0] = player->v.origin[0] + radius * cos (yaw * M_PI / 180);
			spot[1] = player->v.origin[1] + radius * sin (yaw * M_PI / 180);
			spot[2] = player->v.origin[2];
			tr = SV_Move (player->v.origin, e->v.mins, e->v.maxs, spot, MOVE_NOMONSTERS, e);
			if (tr.allsolid || tr.startsolid || tr.fraction < 1)
				continue;		// a wall in the way, or the spot's in one
			VectorCopy (spot, e->v.origin);
			e->v.angles[1] = yaw + 180;
			SV_LinkEdict (e, false);
			i++;
		}
	}
	Con_Printf ("sv_testkill: %i of %i gathered\n", i, count);
}

/*
================
Rag_TestKill_f

Developer test: "sv_testkill near [damage]" brings the nearest living
monster in front of you and kills it ("sv_testkill near damage x y z
[yaw]" puts it there, facing you or that way; a damage below 0 only
moves it); "sv_testkill all [damage]" kills
every monster where it stands; "sv_testkill self [damage]" kills you;
"sv_testkill gather [n]" stands the nearest round you (TestGather).
Damage defaults to just enough (no gib).  All go through QuakeC's own
T_Damage.  In Quake II's campaign, "sv_testkill spawn <classname>" stands a
monster before you, "sv_testkill all [damage]" is the same, through id's own
T_Damage, and "sv_testkill bodies damage" is for the dead too.
================
*/
static void Rag_TestKill_f (void)
{
	edict_t		*player, *e, *best = NULL;
	qboolean	all;
	float		d, bestd = 1e9, damage;
	vec3_t		forward, right, up, delta;
	int			i, killed = 0;

	if (q2n_active && Cmd_Argc () > 2 && !strcmp (Cmd_Argv (1), "spawn"))
	{
		Con_Printf ("sv_testkill: %s is number %i\n", Cmd_Argv (2), Q2N_Bring (Cmd_Argv (2)));
		return;
	}
	if (q2n_active && Cmd_Argc () > 1 && (!strcmp (Cmd_Argv (1), "all") || !strcmp (Cmd_Argv (1), "bodies")))
	{
		Con_Printf ("sv_testkill: %i hurt\n", Q2N_Hurt (Cmd_Argc () > 2 ? Q_atoi (Cmd_Argv (2)) : 0, !strcmp (Cmd_Argv (1), "bodies")));
		return;
	}
	if (!sv.active || q2n_active || !pr_hookfunctions[PRHOOK_T_DAMAGE])
	{
		Con_Printf ("sv_testkill needs a local game\n");
		return;
	}
	all = Cmd_Argc () > 1 && !strcmp (Cmd_Argv (1), "all");
	damage = Cmd_Argc () > 2 ? Q_atof (Cmd_Argv (2)) : 0;
	player = EDICT_NUM (1);

	if (Cmd_Argc () > 1 && !strcmp (Cmd_Argv (1), "gather"))
	{
		TestGather (player, Cmd_Argc () > 2 ? Q_atoi (Cmd_Argv (2)) : 8);
		return;
	}

	if (Cmd_Argc () > 1 && !strcmp (Cmd_Argv (1), "self"))
	{
		G_INT (OFS_PARM0) = EDICT_TO_PROG (player);
		G_INT (OFS_PARM1) = EDICT_TO_PROG (sv.edicts);
		G_INT (OFS_PARM2) = EDICT_TO_PROG (sv.edicts);
		G_FLOAT (OFS_PARM3) = damage > 0 ? damage : player->v.health + 10;
		player->v.flags = (int)player->v.flags & ~FL_GODMODE;
		PR_ExecuteProgram (pr_hookfunctions[PRHOOK_T_DAMAGE]);
		Con_Printf ("sv_testkill: you\n");
		return;
	}

	for (i=1 ; i<sv.num_edicts ; i++)
	{
		e = EDICT_NUM (i);
		if (e->free || !((int)e->v.flags & FL_MONSTER) || e->v.health <= 0)
			continue;
		if (all)
		{
			G_INT (OFS_PARM0) = EDICT_TO_PROG (e);
			G_INT (OFS_PARM1) = EDICT_TO_PROG (player);
			G_INT (OFS_PARM2) = EDICT_TO_PROG (player);
			G_FLOAT (OFS_PARM3) = damage > 0 ? damage : e->v.health + 10;
			PR_ExecuteProgram (pr_hookfunctions[PRHOOK_T_DAMAGE]);
			killed++;
			continue;
		}
		VectorSubtract (e->v.origin, player->v.origin, delta);
		d = Length (delta);
		if (d < bestd)
		{
			bestd = d;
			best = e;
		}
	}

	if (!all && best)
	{
		AngleVectors (player->v.angles, forward, right, up);
		forward[2] = 0;
		VectorNormalize (forward);
		if (Cmd_Argc () > 5)
		{
			// "sv_testkill near damage x y z [yaw]": somewhere in particular
			best->v.origin[0] = Q_atof (Cmd_Argv (3));
			best->v.origin[1] = Q_atof (Cmd_Argv (4));
			best->v.origin[2] = Q_atof (Cmd_Argv (5));
		}
		else
			VectorMA (player->v.origin, 112, forward, best->v.origin);
		best->v.angles[1] = Cmd_Argc () > 6 ? Q_atof (Cmd_Argv (6)) : player->v.angles[1] + 180;
		SV_LinkEdict (best, false);
		if (damage < 0)
		{
			Con_Printf ("sv_testkill: placed\n");
			return;
		}
		G_INT (OFS_PARM0) = EDICT_TO_PROG (best);
		G_INT (OFS_PARM1) = EDICT_TO_PROG (player);
		G_INT (OFS_PARM2) = EDICT_TO_PROG (player);
		G_FLOAT (OFS_PARM3) = damage > 0 ? damage : best->v.health + 10;
		PR_ExecuteProgram (pr_hookfunctions[PRHOOK_T_DAMAGE]);
		killed = 1;
	}
	Con_Printf ("sv_testkill: %i killed\n", killed);
}

/*
================
Rag_Test_f

Developer test: "cl_ragtest shot" fires along the view; "cl_ragtest blast
[damage]" explodes just above the nearest body
================
*/
static void Rag_Test_f (void)
{
	vec3_t	forward, right, up, end, pos, best, d;
	float	q[4], damage, x, bestd = 1e9;
	int		i;

	if (Cmd_Argc () < 2)
	{
		Con_Printf ("cl_ragtest shot | blast [damage]\n");
		return;
	}
	if (!strcmp (Cmd_Argv (1), "shot"))
	{
		AngleVectors (r_refdef.viewangles, forward, right, up);
		VectorMA (r_refdef.vieworg, 2048, forward, end);
		Rag_Shot (r_refdef.vieworg, end, Cmd_Argc () > 2 ? Q_atof (Cmd_Argv (2)) : 4, WOUND_PELLET, false);
		return;
	}
	damage = Cmd_Argc () > 2 ? Q_atof (Cmd_Argv (2)) : 120;
	VectorClear (best);
	for (i=0 ; i<MAX_RAGDOLLS ; i++)
		if (ragdolls[i].active && ragdolls[i].body[ragdolls[i].profile->gibcore] >= 0)
		{
			PHYS_GetTransform (ragdolls[i].body[ragdolls[i].profile->gibcore], pos, q);
			VectorSubtract (pos, r_refdef.vieworg, d);
			x = Length (d);
			if (x < bestd)
			{
				bestd = x;
				VectorCopy (pos, best);
			}
		}
	if (bestd < 1e9)
	{
		best[2] += 16;
		Rag_Blast (best, damage);
	}
}

/*
================
PainInfo

A living rig's pain frames: how they're turned, and where its head is
from standing, drawn and in the rig, against the hit's way (0 degrees
along it)
================
*/
static float WayFromHit (ragdoll_t *r, vec3_t d)
{
	return RAD2DEG (atan2f (r->hitdir[0] * d[1] - r->hitdir[1] * d[0], r->hitdir[0] * d[0] + r->hitdir[1] * d[1]));
}

static void PainInfo (ragdoll_t *r)
{
	entity_t	*ent = ShownEntity (r->entnum);
	aliashdr_t	*hdr = (aliashdr_t *)Mod_Extradata (r->model);
	float		rot[3][3], q[4];
	vec3_t		sroot, shead, broot, bhead, drawn, rig, hdrawn, hrig, steer;
	int			root = r->chain[0], top = r->chain[r->chainlen - 1];

	if (!ent)
		return;
	CapturePose (ent, hdr, r->standpose, r->standpose, 0, standverts);
	PainFit (r, standverts, root, rot, sroot);
	PainFit (r, standverts, top, rot, shead);
	PHYS_GetTransform (r->body[root], broot, q);
	PHYS_GetTransform (r->body[top], bhead, q);

	// from standing, and from the hips
	VectorSubtract (r->targetpos[top], shead, drawn);
	VectorSubtract (bhead, shead, rig);
	VectorSubtract (drawn, r->targetpos[root], hdrawn);
	VectorAdd (hdrawn, sroot, hdrawn);
	VectorSubtract (rig, broot, hrig);
	VectorAdd (hrig, sroot, hrig);
	VectorSubtract (r->steerpos[top], r->steerpos[root], steer);
	VectorAdd (steer, sroot, steer);
	VectorSubtract (steer, shead, steer);
	drawn[2] = rig[2] = hdrawn[2] = hrig[2] = steer[2] = 0;

	Con_Printf ("   pain: %s, weight %.2f, turned %.0f, bends x%.2f; head from standing: drawn %.1f at %.0f, rig %.1f at %.0f; from the hips: drawn %.1f at %.0f, steered %.1f at %.0f, rig %.1f at %.0f\n",
		r->painfirst < 0 ? "none" : r->painfall ? "a fall" : "a bend", r->painweight, RAD2DEG (r->painturn), r->painscale,
		Length (drawn), WayFromHit (r, drawn), Length (rig), WayFromHit (r, rig),
		Length (hdrawn), WayFromHit (r, hdrawn), Length (steer), WayFromHit (r, steer), Length (hrig), WayFromHit (r, hrig));
}

static void Rag_Info_f (void)
{
	ragdoll_t	*r;
	float		pos[3], q[4], lin[3], ang[3];
	int			i, k, awake, loose;

	{
		vec3_t	s, e;

		VectorCopy (r_refdef.vieworg, s);
		if (Cmd_Argc () == 4)
			for (i=0 ; i<3 ; i++)
				s[i] = Q_atof (Cmd_Argv (i + 1));
		VectorCopy (s, e);
		e[2] -= 1000;
		for (i=0, k=0 ; i<MAX_EDICTS ; i++)
			k += brushes[i].body >= 0;
		Con_Printf ("physics: %i bodies, %i doors and lifts; ray down from %s hits at %.3f\n",
			PHYS_NumBodies (), k, Cmd_Argc () == 4 ? "there" : "the view", PHYS_RayTest (s, e));
	}
	for (i=0 ; i<MAX_RAGDOLLS ; i++)
	{
		r = &ragdolls[i];
		if (!r->active)
			continue;
		k = r->profile->gibcore;
		if (r->body[k] < 0)
			continue;
		PHYS_GetTransform (r->body[k], pos, q);
		PHYS_GetVelocity (r->body[k], lin, ang);
		for (awake=0, k=0 ; k<r->numparts ; k++)
			awake += r->body[k] >= 0 && PHYS_IsActive (r->body[k]);
		for (loose=0, k=0 ; k<r->numweapons ; k++)
			loose += r->weapons[k].body >= 0;
		Con_Printf ("%2i %s%s ent %i: core %.0f %.0f %.0f (started %.0f %.0f %.0f) speed %.0f, %i/%i awake%s, burn %.2f%s%s\n",
			i, r->live ? "living " : "", r->model->name, r->entnum, pos[0], pos[1], pos[2],
			r->startpos[r->profile->gibcore][0], r->startpos[r->profile->gibcore][1], r->startpos[r->profile->gibcore][2],
			Length (lin), awake, r->numparts, r->resting ? ", resting" : "", r->burn,
			loose ? ", gun loose" : "", r->gibbed ? ", gibbed" : "");
		if (r->live && r->q2.kind)
			Con_Printf ("   motion %.2f, ground %.2f: feet %.1f %.1f %.1f %.1f, body %.1f, landing %.1f, lean %.1f %.1f, trail %.1f, bank %.1f, round %.0f %.0f, flinch %.1f %.1f\n",
				r->q2.weight, r->q2.ground, r->q2.floor[0], r->q2.floor[1], r->q2.floor[2], r->q2.floor[3], r->q2.drop, r->q2.land,
				RAD2DEG (r->q2.lean[0]), RAD2DEG (r->q2.lean[1]), RAD2DEG (r->q2.trail), RAD2DEG (r->q2.bank),
				RAD2DEG (r->q2.twist[0]), RAD2DEG (r->q2.twist[1]), RAD2DEG (r->q2.flinch[0]), RAD2DEG (r->q2.flinch[1]));
		if (r->live && r->chainlen)
			PainInfo (r);
	}
}

void Rag_Init (void)
{
	Cvar_RegisterVariable (&cl_ragdolls);
	Cvar_RegisterVariable (&cl_corpsedamage);
	Cvar_RegisterVariable (&cl_corpseblastpush);
	Cvar_RegisterVariable (&cl_corpsetime);
	Cvar_RegisterVariable (&cl_killcam);
	Cvar_RegisterVariable (&cl_hitreactions);
	Cvar_RegisterVariable (&cl_liverigs);
	Cvar_RegisterVariable (&cl_monstermotion);
	Cvar_RegisterVariable (&cl_playerfeet);
	Cvar_RegisterVariable (&cl_playeraim);
	Cvar_RegisterVariable (&cl_playeridle);
	Cvar_RegisterVariable (&cl_playerlean);
	Cvar_RegisterVariable (&cl_playerinertia);
	Cvar_RegisterVariable (&cl_playerjoints);
	Cvar_RegisterVariable (&cl_playerland);
	Cvar_RegisterVariable (&cl_playerswim);
	Cvar_RegisterVariable (&cl_painturn);
	Cvar_RegisterVariable (&cl_physthreads);
	pr_tracehook = Rag_TraceHook;
	AR_Init ();
	PHYS_Init ();
	pr_functionhook = Rag_FunctionHook;
	Cmd_AddCommand ("sv_testkill", Rag_TestKill_f);
	Cmd_AddCommand ("cl_raginfo", Rag_Info_f);
	Cmd_AddCommand ("cl_ragtest", Rag_Test_f);
}
