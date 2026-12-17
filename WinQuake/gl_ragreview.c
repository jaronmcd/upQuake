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
// gl_ragreview.c -- the ragdoll review: deaths staged one after another,
// each watched from a seat chosen for it
//
// "cl_ragreview" loads a deathmatch map with room for four and stands a
// subject there: a player in a client slot of its own, or a monster held
// in the pose it stands in.  QuakeC's own T_Damage kills it, from a rocket
// standing where the hit comes from, so the body falls as a real death's
// does.  The scenes are those a rig needs watching: down DM3's stairs
// facing either way, thrown into a wall, blown high in the air, dropped on
// level ground, three bodies and one rocket, a death under water and one
// on a lift, and bodies dropped into water, slime and lava, watched from
// just over the liquid.  Other groups strike one spot from five sides,
// shoot a living subject from four without killing it, or hand you the
// weapons to shoot it yourself (the range).
//
// While it runs the keys are its own (RagRev_Key): Enter or the left button
// shows the scene again, Space or the right button goes on to the next,
// the wheel changes the subject, P holds everything still, F flies the
// camera and gives it back, M lists the scenes to jump to with their keys,
// Escape ends it.  The player watching is a ghost at the camera, so the
// server sends what the camera sees (SV_Ghost).

#include "quakedef.h"
#include "gl_ragdoll.h"
#include "sv_bots.h"

// as expressions, so each goes where a statement or a value does
#undef VectorCopy
#undef VectorAdd
#undef VectorSubtract
#define	VectorCopy(a,b)			((b)[0] = (a)[0], (b)[1] = (a)[1], (b)[2] = (a)[2])
#define	VectorAdd(a,b,c)		((c)[0] = (a)[0] + (b)[0], (c)[1] = (a)[1] + (b)[1], (c)[2] = (a)[2] + (b)[2])
#define	VectorSubtract(a,b,c)	((c)[0] = (a)[0] - (b)[0], (c)[1] = (a)[1] - (b)[1], (c)[2] = (a)[2] - (b)[2])
#define	VectorSet(v,x,y,z)		((v)[0] = (x), (v)[1] = (y), (v)[2] = (z))
#define	VectorClear(v)			VectorSet (v, 0, 0, 0)
#ifndef min
#define	min(a,b)				((a) < (b) ? (a) : (b))
#define	max(a,b)				((a) > (b) ? (a) : (b))
#endif

#define	SUBJECT_SLOT		2		// the player subject's client slot
#define	REVIEW_SLOTS		4		// the watcher, the subject, and the blast's two either side
#define	LIQUID_LIFT			32		// how far over a pool a liquid scene stands its subject
#define	SWIMMER_WATERZ		-233	// DM3's deep pool, under its surface
#define	STAIR_SECONDS		10		// the stairs take longer to come down
#define	KNOCKDOWN_SECONDS	10
#define	KNOCKDOWN_DAMAGE	25
#define	GROUP_SEPARATION	190		// the blast's bodies, apart
#define	GROUP_BLASTAT		3.0		// after they drop
#define	CORPSE_END			5.4		// the corpse's shots are over
#define	PROBE_DISTANCE		120		// the floor scenes, in front of the watcher

extern qboolean	v_frozen;
extern qboolean	keydown[256];
extern cvar_t	crosshair, cl_ragdolls, cl_corpseblastpush;
extern vrect_t	scr_vrect;
float CalcFov (float fov_x, float width, float height);

/*
=============================================================================

WHAT IS REVIEWED

=============================================================================
*/

typedef struct
{
	char	*name;
	char	*function;		// QuakeC's first frame of it; NULL for the subject's own pain
	int		first, count;	// its frames
} rrpain_t;

static const rrpain_t	playerpain[] = {{"pain1"}};
static const rrpain_t	soldierpain[] = {{"pain1", "army_pain1", 40, 6}, {"painb", "army_painb1", 46, 14},
	{"painc", "army_painc1", 60, 13}};
static const rrpain_t	dogpain[] = {{"pain1", "dog_pain1", 26, 6}, {"painb", "dog_painb1", 32, 16}};

typedef struct
{
	char		*name;
	char		*classname;		// its spawn function; NULL for a player
	char		*model;
	float		gibhealth;		// QuakeC gibs it below this
	const rrpain_t	*pains;		// those the live hit scenes can hold it to
	int			numpains;
	int			frame;			// the pose it's held in until hit
	float		focus;			// how high over its origin the hit scenes look
	float		wateryaw;		// turned so the pose it shows clears the pool,
	float		liftyaw;		// the lift's shaft,
	float		rear;			// a wall behind it,
	float		dropyaw;		// and the floor
	qboolean	centeronlift;	// rides the lift alone, in its middle
	qboolean	underwater;		// a swimmer, started under the surface
	qboolean	deathgibs;		// QuakeC can gib it as it dies
	qboolean	gibonly;		// only gibbing kills it for good (the zombie gets up)
} rrsubject_t;

static const rrsubject_t	subjects[] =
{
	{"player",		NULL,					"progs/player.mdl",	-40, playerpain, 1,		0, 64,	0, 0,	32, 0,		false, false, true, false},
	{"soldier",		"monster_army",			"progs/soldier.mdl",	-35, soldierpain, 3,	0, 64,	0, 0,	32, 0,		false, false, true, false},
	{"dog",			"monster_dog",			"progs/dog.mdl",		-35, dogpain, 2,		69, 0,	0, 0,	32, 0,		false, false, true, false},
	{"enforcer",	"monster_enforcer",		"progs/enforcer.mdl",	-35, NULL, 0,			0, 64,	0, 0,	32, 0,		false, false, true, false},
	{"ogre",		"monster_ogre",			"progs/ogre.mdl",		-80, NULL, 0,			0, 64,	0, 0,	32, 0,		false, false, true, false},
	{"knight",		"monster_knight",		"progs/knight.mdl",		-40, NULL, 0,			0, 64,	0, 0,	32, 0,		false, false, true, false},
	{"death-knight", "monster_hell_knight",	"progs/hknight.mdl",	-40, NULL, 0,			0, 64,	0, 0,	32, 0,		false, false, true, false},
	{"scrag",		"monster_wizard",		"progs/wizard.mdl",		-40, NULL, 0,			0, 12,	90, 180, 32, 0,		false, false, true, false},
	{"zombie",		"monster_zombie",		"progs/zombie.mdl",		0, NULL, 0,				0, 64,	0, 0,	32, 0,		false, false, true, true},
	{"fiend",		"monster_demon1",		"progs/demon.mdl",		-80, NULL, 0,			0, 64,	0, 270,	56, 0,		false, false, true, false},
	{"shambler",	"monster_shambler",		"progs/shambler.mdl",	-60, NULL, 0,			0, 52,	0, 45,	32, -90,	true, false, true, false},
	{"vore",		"monster_shalrath",		"progs/shalrath.mdl",	-90, NULL, 0,			23, 32,	0, 0,	32, 0,		true, false, true, false},
	{"rotfish",		"monster_fish",			"progs/fish.mdl",		-40, NULL, 0,			39, 10,	90, 0,	32, 0,		true, true, false, false},
};
#define	NUM_SUBJECTS	(sizeof(subjects) / sizeof(subjects[0]))

// what a staged player holds: its bit in .weapon, and the frame that shows it
typedef struct
{
	char	*name;
	int		bit;
	int		frame;
} rrweapon_t;

static const rrweapon_t	weapons[] =
{
	{"shotgun", 1, 12}, {"supershotgun", 2, 12}, {"nailgun", 4, 12}, {"supernailgun", 8, 12},
	{"grenade", 16, 12}, {"rocket", 32, 12}, {"lightning", 64, 12}, {"axe", 4096, 17}, {"hammer", 128, 6},
};
#define	NUM_WEAPONS	(sizeof(weapons) / sizeof(weapons[0]))

// each scene's, so a jump to it, the scene alone and a repeat agree; the
// shotgun where none is named
static const struct {char *scene, *weapon;}	sceneweapons[] =
{
	{"stairsback", "supershotgun"}, {"gibstairs", "supernailgun"}, {"wall", "nailgun"}, {"gibwall", "grenade"},
	{"airblast", "rocket"}, {"drop", "supernailgun"}, {"corpseblast", "supershotgun"}, {"water", "lightning"},
	{"lift", "axe"}, {"hitside", "nailgun"}, {"hitground", "grenade"}, {"hitabove", "rocket"}, {"hitdiagonal", "axe"},
	{"surfacewater", "lightning"}, {"surfaceslime", "supershotgun"}, {"surfacelava", "rocket"},
	{"slime", "supershotgun"}, {"lava", "rocket"},
};
static char	*sideweapons[2] = {"nailgun", "grenade"};	// the blast's two either side

// the cycles, and the keys that jump to their scenes
static char	*fullscenes[] = {"stairs", "stairsback", "wall", "gibwall", "airblast", "drop", "corpseblast",
	"water", "lift", "surfacewater", "surfaceslime", "surfacelava"};
static char	*hitscenes[] = {"hitfront", "hitside", "hitground", "hitabove", "hitdiagonal"};
static char	*surfacescenes[] = {"surfacewater", "surfaceslime", "surfacelava"};
static char	*reactscenes[] = {"reactfront", "reactback", "reactleft", "reactright"};
static char	scenekeys[] = "1234567890-=";

static char	*rangescenes[] = {"range"};

typedef enum {CY_ONE, CY_FULL, CY_HITS, CY_SURFACES, CY_GIBLIQUIDS, CY_REACTIONS, CY_RANGE} rrcycle_t;

// the groups, in the order Tab goes through them: the scenes watched; the
// range, played, only when asked for, and Tab leaves it for them
static const struct {char *name; rrcycle_t cycle; char *title;}	groups[] =
{
	{"all", CY_FULL, "Land, air and liquids"}, {"hits", CY_HITS, "Blast directions"},
	{"surfaces", CY_SURFACES, "Liquid surfaces"}, {"gibliquids", CY_GIBLIQUIDS, "Gibbed liquid drops"},
	{"reactions", CY_REACTIONS, "Live hit reactions"}, {"range", CY_RANGE, "Weapon range"},
};
#define	NUM_GROUPS	(sizeof(groups) / sizeof(groups[0]))

static const struct {char *scene, *label;}	labels[] =
{
	{"stairs", "Stairs, forward fall"}, {"stairsback", "Stairs, backward fall"}, {"gibstairs", "Stair ledge gibbing"},
	{"knockdown", "Zombie knockdown and recovery"}, {"wall", "Wall"}, {"gibwall", "Wall gibbing"},
	{"airblast", "Outdoor air blast"}, {"drop", "Level ground"}, {"corpseblast", "Three-body rocket blast"},
	{"water", "Underwater"}, {"lift", "Lift"}, {"hitfront", "Front hit"}, {"hitside", "Side hit"},
	{"hitground", "Ground hit"}, {"hitabove", "Hit from above"}, {"hitdiagonal", "Low diagonal hit"},
	{"surfacewater", "Water surface"}, {"surfaceslime", "Slime surface"}, {"surfacelava", "Lava surface"},
	{"slime", "Slime"}, {"lava", "Lava"}, {"reactfront", "Front shot"}, {"reactback", "Back shot"},
	{"reactleft", "Left shot"}, {"reactright", "Right shot"}, {"range", "Weapon range"},
};

// a live hit from one side: where the shot comes from, from the subject
typedef struct
{
	char	*scene;
	vec3_t	from;
} rrreact_t;

static const rrreact_t	reactions[] =
{
	{"reactfront", {0, 96, 0}}, {"reactback", {0, -96, 0}}, {"reactleft", {-96, 0, 0}}, {"reactright", {96, 0, 0}},
};

// where the blast sits from the subject's origin (24 over its feet); the
// ground's is off to one side, so the body leaves the floor turning
static const struct {char *scene; vec3_t offset;}	hitoffsets[] =
{
	{"hitfront", {0, 96, 0}}, {"hitside", {-96, 0, 0}}, {"hitground", {26, 0, -26}},
	{"hitabove", {0, 0, 96}}, {"hitdiagonal", {0, 72, -48}},
};
static vec3_t	airblastoffset = {-84, 0, -28};

// shots into a body once it lies still, in seconds from its death; no
// pellets is a rocket.  Where each comes from is from where the body is
// when its turn comes, so they follow one that slid
typedef struct
{
	float	at;
	int		pellets;
	float	spread;
	vec3_t	from;
} rrshot_t;

static const rrshot_t	corpseshots[] =
{
	{1.2, 2, 0.02, {-132, 28, 44}}, {2.0, 3, 0.02, {124, -36, 52}}, {2.8, 3, 0.02, {20, 140, 48}},
	{3.8, 0, 0, {26, 0, 8}}, {4.8, 0, 0, {-34, -18, 8}},
};
static const rrshot_t	postmortemgib[] = {{3.8, 0, 0, {0, 0, 28}}};

/*
=============================================================================

THE REVIEW'S STATE

=============================================================================
*/

typedef enum {RS_OFF, RS_LOAD, RS_WAIT, RS_STAGED, RS_STRUCK} rrstage_t;

#define	MAX_MESSAGES	4
#define	MAX_THROWN		32
#define	MAX_POSES		8

static struct
{
	rrstage_t	stage;

	// what was asked
	char		ask[32];			// the cycle, or the one scene
	rrcycle_t	cycle;
	char		**scenes;
	int			numscenes;
	int			scene, start;		// in the cycle
	const rrsubject_t	*subject, *nextsubject;
	const rrweapon_t	*weapon;	// every staged player holds it; NULL the scene's own
	char		painname[16];
	int			damage;				// a live hit's
	int			rangehealth;		// the range's target, set up
	float		seconds;			// a scene's, after the death
	float		askedseconds;		// as asked for, every group's
	qboolean	secondsset;
	int			groupstep;			// Tab's: to the next group (1) or the one before (-1)
	char		groupmap[MAX_QPATH];	// the map a group Tab went to is shown on
	qboolean	freecam;
	qboolean	gib, lowview, corpse, removeinflictor, quitafter;
	qboolean	shots;				// screenshots at its moments
	float		sequence;			// seconds between a run of screenshots after the death, 0 none
	int			cycles, done;		// cycles to run (0 for ever), and run; a scene alone, times shown
	qboolean	skipped;			// this cycle had a scene cut short
	float		push;				// cl_corpseblastpush for it, below 0 as it is

	// settings put back after
	char		saved[6][32];		// deathmatch coop teamplay fraglimit timelimit cl_corpseblastpush

	// the map
	char		mapname[MAX_QPATH];
	int			frames;				// server frames since it loaded
	qboolean	humanset;			// where the watcher came in
	vec3_t		human;
	float		humanyaw;
	qboolean	sharedset;			// the floor the paired scenes share
	vec3_t		shared;

	// the scene
	char		scenename[32];
	int			victim;				// its edict, 0 none
	int			inflictor, shooter;
	int			sides[2];			// the blast's two either side
	vec3_t		sidebefore;			// their x before it, as [0] and [1]
	float		sideout[2];			// and how far out each has gone since
	qboolean	blastfired, blastcaptured;
	int			lift;
	float		lifttop;
	vec3_t		target;
	vec3_t		push3;
	float		yaw;
	double		stagetime, actiontime;
	int			requested;			// a scene asked for, -1 none
	qboolean	skip;				// on to the next
	qboolean	gibbench, postmortem, corpsedemo;
	int			corpsestage;
	qboolean	observed;			// the body (or the reaction) has been seen
	qboolean	entered, burned, liftmoved, knocked, recovered, airfloor;
	vec3_t		airstart;
	float		airtravel, airrise;
	int			thrown[MAX_THROWN];	// QuakeC's gibs the death threw, taken away after
	int			numthrown;
	qboolean	preshot, postshot, settledshot;
	int			sequenceframe;

	// the camera
	qboolean	placed;				// the scene has set it
	vec3_t		camorg, camangles;
	vec3_t		stagedorg, stagedangles;
	float		fov, stagedfov;
	vec3_t		camoffset;			// from the body, following it
	vec3_t		lastbody;
	qboolean	held;				// the corpse's shots hold it where it burst
	vec3_t		holdat;
	vec3_t		freeorg;
	double		lastfly;
	struct {char map[MAX_QPATH]; vec3_t org, angles;}	poses[MAX_POSES];	// flown, by map
	int			numposes;
	qboolean	rangeplaced;		// the range's shooter has been put at its seat

	// on the screen
	qboolean	menu;
	struct {char text[96]; double until;}	messages[MAX_MESSAGES];
} rr;

static void Stop (void);

/*
=============================================================================

SMALL HELPERS

=============================================================================
*/

static qboolean Is (char *a, char *b)
{
	return !strcmp (a, b);
}

static qboolean EndsWith (char *s, char *tail)
{
	int		a = strlen (s), b = strlen (tail);

	return a >= b && !strcmp (s + a - b, tail);
}

static qboolean StairScene (char *s)	{return Is (s, "stairs") || Is (s, "stairsback") || Is (s, "gibstairs");}
static qboolean WallScene (char *s)		{return Is (s, "wall") || Is (s, "gibwall");}

static qboolean HitScene (char *s)
{
	int		i;

	for (i=0 ; i<5 ; i++)
		if (Is (s, hitscenes[i]))
			return true;
	return false;
}

static qboolean LiquidScene (char *s)
{
	return Is (s, "slime") || Is (s, "lava") || Is (s, "surfacewater") || Is (s, "surfaceslime") || Is (s, "surfacelava");
}

// one watched from over the surface rather than down onto it
static qboolean SurfaceScene (char *s)
{
	return LiquidScene (s) && !strncmp (s, "surface", 7);
}

// the liquid a scene wants, by its name; DM3's water scene's is water too
static int LiquidContents (char *s)
{
	return EndsWith (s, "slime") ? CONTENTS_SLIME : EndsWith (s, "lava") ? CONTENTS_LAVA : CONTENTS_WATER;
}

static const rrreact_t *Reaction (char *s)
{
	int		i;

	for (i=0 ; i<4 ; i++)
		if (Is (s, reactions[i].scene))
			return &reactions[i];
	return NULL;
}

static void HitOffset (char *s, vec3_t out)
{
	int		i;

	VectorCopy (hitoffsets[4].offset, out);
	for (i=0 ; i<5 ; i++)
		if (Is (s, hitoffsets[i].scene))
			VectorCopy (hitoffsets[i].offset, out);
}

// where each liquid is best watched: by the area of each kind across id's
// maps, e3m1 has by far the most slime and e3m6 the most lava, and DM3's
// pool is the water the other scenes already use
static char *SceneMap (char *s)
{
	return EndsWith (s, "slime") ? "e3m1" : EndsWith (s, "lava") ? "e3m6" : "dm3";
}

static char *SurfaceSceneFor (char *map)
{
	return Is (map, "e3m1") ? "surfaceslime" : Is (map, "e3m6") ? "surfacelava" : "surfacewater";
}

static char *Label (char *s)
{
	int		i;

	for (i=0 ; i<sizeof(labels)/sizeof(labels[0]) ; i++)
		if (Is (s, labels[i].scene))
			return labels[i].label;
	return s;
}

static qboolean KnownScene (char *s)
{
	int		i;

	for (i=0 ; i<12 ; i++)
		if (Is (s, fullscenes[i]))
			return true;
	return HitScene (s) || LiquidScene (s) || Reaction (s) || Is (s, "gibstairs") || Is (s, "gibwall")
		|| Is (s, "knockdown") || Is (s, "range");
}

// those that run on any map: the rest name DM3's own places
static qboolean AnyMapScene (char *s)
{
	return HitScene (s) || LiquidScene (s) || Reaction (s) || Is (s, "range");
}

static qboolean IsRange (void)
{
	return rr.stage != RS_OFF && Is (rr.scenename, "range");
}

static const rrpain_t *FindPain (const rrsubject_t *s, char *name);

// the group Tab goes to from this one, either way: never the range, and
// the live hits only for a subject with the pain they hold; a scene alone
// goes into the groups at the full cycle (or the live hits, back)
static int NextGroup (int dir)
{
	int		i, g = dir > 0 ? NUM_GROUPS - 1 : 0, step;

	for (i=0 ; i<NUM_GROUPS ; i++)
		if (groups[i].cycle == rr.cycle)
			g = i;
	for (step=1 ; step<=NUM_GROUPS ; step++)
	{
		i = (g + dir*step + NUM_GROUPS*2) % NUM_GROUPS;
		if (groups[i].cycle != CY_RANGE && (groups[i].cycle != CY_REACTIONS || FindPain (rr.subject, rr.painname)))
			return i;
	}
	return g;
}

static char *GroupTitle (void)
{
	int		i;

	for (i=0 ; i<NUM_GROUPS ; i++)
		if (groups[i].cycle == rr.cycle)
			return groups[i].title;
	return "";
}

static void UseCycle (rrcycle_t c)
{
	rr.cycle = c;
	switch (c)
	{
	case CY_FULL:		rr.scenes = fullscenes;		rr.numscenes = 12;	break;
	case CY_HITS:		rr.scenes = hitscenes;		rr.numscenes = 5;	break;
	case CY_SURFACES:
	case CY_GIBLIQUIDS:	rr.scenes = surfacescenes;	rr.numscenes = 3;	break;
	case CY_REACTIONS:	rr.scenes = reactscenes;	rr.numscenes = 4;	break;
	case CY_RANGE:		rr.scenes = rangescenes;	rr.numscenes = 1;	break;
	default:			rr.scenes = NULL;			rr.numscenes = 1;	break;
	}
}

static qboolean MapCycle (void)
{
	return rr.cycle == CY_FULL || rr.cycle == CY_SURFACES || rr.cycle == CY_GIBLIQUIDS;
}

static const rrsubject_t *FindSubject (char *name)
{
	int		i;

	for (i=0 ; i<NUM_SUBJECTS ; i++)
		if (!Q_strcasecmp (name, subjects[i].name))
			return &subjects[i];
	return NULL;
}

static const rrpain_t *FindPain (const rrsubject_t *s, char *name)
{
	int		i;

	for (i=0 ; i<s->numpains ; i++)
		if (!Q_strcasecmp (name, s->pains[i].name))
			return &s->pains[i];
	return NULL;
}

static const rrweapon_t *FindWeapon (char *name)
{
	int		i;

	for (i=0 ; i<NUM_WEAPONS ; i++)
		if (!Q_strcasecmp (name, weapons[i].name))
			return &weapons[i];
	return NULL;
}

static const rrweapon_t *SceneWeapon (char *scene)
{
	int		i;

	for (i=0 ; i<sizeof(sceneweapons)/sizeof(sceneweapons[0]) ; i++)
		if (Is (scene, sceneweapons[i].scene))
			return FindWeapon (sceneweapons[i].weapon);
	return &weapons[0];
}

// the next subject the wheel gives, one way or the other: one with the
// live hit's pain, when that's held, and none that only gibs where a whole
// corpse is wanted
static const rrsubject_t *CycleSubject (const rrsubject_t *from, int dir, qboolean gibonly)
{
	int		start = from - subjects, step;
	const rrsubject_t	*s;

	for (step=1 ; step<NUM_SUBJECTS ; step++)
	{
		s = &subjects[(start + (dir < 0 ? -step : step) + NUM_SUBJECTS*2) % NUM_SUBJECTS];
		if (!gibonly && s->gibonly)
			continue;
		if (rr.cycle == CY_REACTIONS || Reaction (rr.scenename))
			if (!FindPain (s, rr.painname))
				continue;
		return s;
	}
	return from;
}

static char *SceneAt (int i)
{
	char	*s = rr.scenes[i];

	// the zombie gets back up: its place for the three bodies is its knockdown
	if (rr.subject->gibonly && Is (s, "corpseblast"))
		return "knockdown";
	return s;
}

static void Message (char *fmt, ...)
{
	va_list		args;
	int			i, slot = 0;

	for (i=1 ; i<MAX_MESSAGES ; i++)
		if (rr.messages[i].until < rr.messages[slot].until)
			slot = i;
	va_start (args, fmt);
	vsnprintf (rr.messages[slot].text, sizeof(rr.messages[slot].text), fmt, args);
	va_end (args);
	rr.messages[slot].until = realtime + 2;
}

static void Fail (char *fmt, ...)
{
	va_list		args;
	char		text[256];

	va_start (args, fmt);
	vsnprintf (text, sizeof(text), fmt, args);
	va_end (args);
	Con_Printf ("cl_ragreview: %s\n", text);
	// it stops where it is, the game left open with the console showing
	// why: quitting would take the reason with it
	rr.quitafter = false;
	Stop ();
	if (cls.state == ca_connected)
		key_dest = key_console;
}

static string_t Str (char *s)
{
	return PR_SetEngineString (s);
}

static float Clampf (float x, float lo, float hi)
{
	return x < lo ? lo : x > hi ? hi : x;
}

// a point's way, through the world and its doors and lifts
static trace_t Line (vec3_t a, vec3_t b)
{
	return SV_Move (a, vec3_origin, vec3_origin, b, MOVE_NOMONSTERS, NULL);
}

static qboolean Clear (vec3_t a, vec3_t b)
{
	trace_t	tr = Line (a, b);

	return !tr.startsolid && !tr.allsolid && tr.fraction >= 1;
}

// how far along it is clear
static float Reaches (vec3_t a, vec3_t b)
{
	trace_t	tr = Line (a, b);
	vec3_t	d;

	if (tr.startsolid || tr.allsolid)
		return 0;
	VectorSubtract (b, a, d);
	return tr.fraction * Length (d);
}

static trace_t Box (vec3_t a, vec3_t mins, vec3_t maxs, vec3_t b)
{
	return SV_Move (a, mins, maxs, b, MOVE_NOMONSTERS, NULL);
}

static qboolean BoxClear (vec3_t a, vec3_t mins, vec3_t maxs, vec3_t b)
{
	trace_t	tr = Box (a, mins, maxs, b);

	return !tr.startsolid && !tr.allsolid && tr.fraction >= 1;
}

// a box let down onto a floor it can stand on
static qboolean OnFloor (trace_t *tr)
{
	return !tr->startsolid && !tr->allsolid && tr->fraction < 1 && tr->plane.normal[2] >= 0.7;
}

// whether the first face a line meets is the sky's: a sky over open
// ground can be solid behind its face, with no sky contents anywhere
static qboolean SkyOnLine (vec3_t a, vec3_t b)
{
	const char	*name = BotSV_FaceOnLine (a, b);

	return name && !Q_strncasecmp ((char *)name, "sky", 3);
}

static void Offset (vec3_t a, float x, float y, float z, vec3_t out)
{
	out[0] = a[0] + x;
	out[1] = a[1] + y;
	out[2] = a[2] + z;
}

// Quake's view angles from one point toward another: pitch grows downward
static void LookAt (vec3_t from, vec3_t to, vec3_t angles)
{
	vec3_t	d;

	VectorSubtract (to, from, d);
	angles[PITCH] = -atan2 (d[2], sqrt (d[0]*d[0] + d[1]*d[1])) * 180 / M_PI;
	angles[YAW] = atan2 (d[1], d[0]) * 180 / M_PI;
	angles[ROLL] = 0;
}

// a direction's yaw; straight up or down is 0, where C's atan2 of the
// zeros' signs would turn the water's and the lift's subjects round
static float Yaw (vec3_t d)
{
	return d[0] == 0 && d[1] == 0 ? 0 : atan2 (d[1], d[0]) * 180 / M_PI;
}

static float AngleDelta (float a, float b)
{
	float	d = fmod (b - a, 360);

	if (d > 180)
		d -= 360;
	if (d < -180)
		d += 360;
	return d;
}

static void Flat (vec3_t v, vec3_t out)
{
	out[0] = v[0];
	out[1] = v[1];
	out[2] = 0;
	VectorNormalize (out);
}

/*
=============================================================================

QUAKEC'S PART

Everything that hurts goes through id's own code: T_Damage, FireBullets
and T_MissileTouch, so what a scene shows is what a fight does.

=============================================================================
*/

static void Damage (edict_t *targ, edict_t *inflictor, edict_t *attacker, float damage)
{
	pr_global_struct->time = sv.time;
	pr_global_struct->self = EDICT_TO_PROG (attacker);
	G_INT (OFS_PARM0) = EDICT_TO_PROG (targ);
	G_INT (OFS_PARM1) = EDICT_TO_PROG (inflictor);
	G_INT (OFS_PARM2) = EDICT_TO_PROG (attacker);
	G_FLOAT (OFS_PARM3) = damage;
	PR_ExecuteProgram (pr_hookfunctions[PRHOOK_T_DAMAGE]);
}

static qboolean Call (edict_t *self, char *name)
{
	dfunction_t	*f = ED_FindFunction (name);

	if (!f)
		return false;
	pr_global_struct->time = sv.time;
	pr_global_struct->self = EDICT_TO_PROG (self);
	pr_global_struct->other = EDICT_TO_PROG (sv.edicts);
	PR_ExecuteProgram (f - pr_functions);
	return true;
}

/*
================
Shot

A shot at a body from where the step says: a rocket going off there
(T_MissileTouch's own blast), or pellets from FireBullets, fired by a
shooter with no body aimed into it.  Its muzzle is the shooter's origin
moved 10 along the aim, at absmin_z and size_z * 0.7 up, so a box of no
size puts it just where this asks.  A living monster hit keeps the
shooter as its enemy, so that one is kept until the scene ends.
================
*/
static int Shot (vec3_t body, const rrshot_t *step, edict_t *owner, qboolean keep)
{
	edict_t		*e;
	dfunction_t	*f;
	vec3_t		from, along;

	VectorAdd (body, step->from, from);
	if (!step->pellets)
	{
		f = ED_FindFunction ("T_MissileTouch");
		if (!f)
			return 0;
		e = ED_Alloc ();
		e->v.classname = Str ("missile");
		VectorCopy (from, e->v.origin);
		VectorSet (e->v.velocity, 0, 0, -1000);
		e->v.owner = EDICT_TO_PROG (owner);
		pr_global_struct->time = sv.time;
		pr_global_struct->self = EDICT_TO_PROG (e);
		pr_global_struct->other = EDICT_TO_PROG (sv.edicts);
		PR_ExecuteProgram (f - pr_functions);
		Con_Printf ("ragreview: rocket at %.0f %.0f %.0f\n", from[0], from[1], from[2]);
		return 0;
	}
	f = ED_FindFunction ("FireBullets");
	VectorSubtract (body, from, along);
	if (!f || VectorNormalize (along) == 0)
		return 0;
	e = ED_Alloc ();
	e->v.classname = Str ("review_shooter");
	VectorCopy (from, e->v.origin);
	VectorCopy (from, e->v.absmin);
	VectorClear (e->v.size);
	e->v.v_angle[PITCH] = -asin (Clampf (along[2], -1, 1)) * 180 / M_PI;	// makevectors' pitch grows downward
	e->v.v_angle[YAW] = atan2 (along[1], along[0]) * 180 / M_PI;
	G_FLOAT (OFS_PARM0) = step->pellets;
	VectorCopy (along, G_VECTOR (OFS_PARM1));
	VectorSet (G_VECTOR (OFS_PARM2), step->spread, step->spread, 0);
	pr_global_struct->time = sv.time;
	pr_global_struct->self = EDICT_TO_PROG (e);
	PR_ExecuteProgram (f - pr_functions);
	Con_Printf ("ragreview: %i pellets from %.0f %.0f %.0f\n", step->pellets, from[0], from[1], from[2]);
	if (keep)
		return NUM_FOR_EDICT (e);
	ED_Free (e);
	return 0;
}

static void FreeEdict (int *n)
{
	edict_t	*e;

	if (*n > svs.maxclients && *n < sv.num_edicts)
	{
		e = EDICT_NUM (*n);
		if (!e->free)
			ED_Free (e);
	}
	*n = 0;
}

static void PrecacheModel (char *name)
{
	int		i;

	for (i=0 ; i<MAX_MODELS ; i++)
	{
		if (!sv.model_precache[i])
		{
			sv.model_precache[i] = name;
			sv.models[i] = Mod_ForName (name, true);
			return;
		}
		if (!strcmp (sv.model_precache[i], name))
			return;
	}
}

static int ModelIndex (char *name)
{
	int		i;

	for (i=1 ; i<MAX_MODELS && sv.model_precache[i] ; i++)
		if (!strcmp (sv.model_precache[i], name))
			return i;
	return 0;
}

/*
================
SpawnMonster

A monster by its own spawn function.  A deathmatch map's monsters take
themselves away as they spawn, and their spawn functions are what
precache them, which QuakeC allows only while a map loads: both are let
through for this.  The map's load has precached them all (RagRev_MapLoading),
so nothing new is precached after it.
================
*/
static edict_t *SpawnMonster (const rrsubject_t *s)
{
	dfunction_t		*f = ED_FindFunction (s->classname);
	server_state_t	state = sv.state;
	float			dm = pr_global_struct->deathmatch, total = pr_global_struct->total_monsters;
	edict_t			*e;

	if (!f)
		return NULL;
	e = ED_Alloc ();
	e->v.classname = Str (s->classname);
	sv.state = ss_loading;
	pr_global_struct->deathmatch = 0;
	pr_global_struct->time = sv.time;
	pr_global_struct->self = EDICT_TO_PROG (e);
	PR_ExecuteProgram (f - pr_functions);
	sv.state = state;
	pr_global_struct->deathmatch = dm;
	pr_global_struct->total_monsters = total;
	if (e->free || strcmp (PR_GetString (e->v.model), s->model))
	{
		if (!e->free)
			ED_Free (e);
		return NULL;
	}
	return e;
}

/*
================
StageMonster

One stood for a scene: held in its pose, thinking nothing until hit, and
hurt as soon as it is
================
*/
static edict_t *StageMonster (const rrsubject_t *s)
{
	edict_t	*e = SpawnMonster (s);

	if (!e)
	{
		Fail ("cannot stage %s with the %s rig", s->classname, s->model);
		return NULL;
	}
	e->v.frame = s->frame;
	e->v.nextthink = 0;
	e->v.takedamage = DAMAGE_AIM;
	e->v.flags = (int)e->v.flags | FL_MONSTER | (s->underwater ? FL_SWIM : 0);
	// Staging skips the delayed QuakeC think that sets the flight flag.
	if (Is (s->name, "scrag"))
		e->v.flags = (int)e->v.flags | FL_FLY;
	return e;
}

/*
================
PlayerSlot

A player subject in a client slot of its own, connected as a bot is but
thinking nothing, and on its feet: put back in as a respawn puts a
player, without the body a respawn leaves
================
*/
static edict_t *PlayerSlot (int slot, char *name, int colors)
{
	client_t	*cl = svs.clients + slot - 1;
	char		error[128];
	edict_t		*e;

	if (slot > svs.maxclients)
	{
		Fail ("no client slot %i for the review's players", slot);
		return NULL;
	}
	if (cl->active && !cl->bot)
	{
		Fail ("client slot %i is a player's", slot);
		return NULL;
	}
	if (!cl->active || !cl->spawned)
	{
		if (!BotSV_ConnectBot (slot, name, colors, error, sizeof(error)))
		{
			Fail ("%s", error);
			return NULL;
		}
		return cl->edict;
	}
	e = cl->edict;
	pr_global_struct->time = sv.time;
	pr_global_struct->self = EDICT_TO_PROG (e);
	PR_ExecuteProgram (pr_global_struct->SetNewParms);
	pr_global_struct->self = EDICT_TO_PROG (e);
	PR_ExecuteProgram (pr_global_struct->PutClientInServer);
	return e;
}

// a player subject gone, and nothing of it left lying
static void DropSlot (int slot)
{
	client_t	*cl = svs.clients + slot - 1;
	edict_t		*e;

	if (slot < 2 || slot > svs.maxclients || !cl->active || !cl->bot)
		return;
	e = cl->edict;
	Rag_ClearFor (slot);
	BotSV_DropBot (slot);
	e->v.modelindex = 0;
	e->v.model = 0;
	e->v.solid = SOLID_NOT;
	SV_UnlinkEdict (e);
}

static qboolean Alive (int n)
{
	edict_t	*e;

	if (n < 1 || n >= sv.num_edicts)
		return false;
	e = EDICT_NUM (n);
	return !e->free && e->v.health > 0 && !e->v.deadflag;
}

static qboolean IsMonster (void)
{
	return rr.subject->classname != NULL;
}

/*
================
HoldWeapon

A staged player's weapon, held in the frame that shows it, until the hit
(QuakeC's own stand frames would put it back).  Mjolnir is the mission
pack's, whose CheckPowerups swaps the model for the one holding it.
================
*/
static void HoldWeapon (edict_t *e, const rrweapon_t *w)
{
	e->v.weapon = w->bit;
	e->v.frame = w->frame;
	if (w->bit == 128 && ModelIndex ("progs/playham.mdl"))
		Call (e, "CheckPowerups");
}

/*
=============================================================================

THE LIQUIDS' POOLS

The level surfaces of each liquid gathered into pools: faces of a kind,
at one height, that touch.

=============================================================================
*/

#define	MAX_POOL_FACES	2048
#define	MAX_FACE_CORNERS	32

typedef struct
{
	msurface_t	*s;
	int			contents;
	float		z, area;
	vec3_t		mid;
	float		mins[2], maxs[2];
	int			numcorners;
	float		xy[MAX_FACE_CORNERS*2];
	int			up;			// union-find
} poolface_t;

static poolface_t	poolfaces[MAX_POOL_FACES];
static int			numpoolfaces;

static int PoolRoot (int i)
{
	while (poolfaces[i].up != i)
		i = poolfaces[i].up = poolfaces[poolfaces[i].up].up;
	return i;
}

static qboolean CornerTouches (poolface_t *f, float x, float y)
{
	int		i;
	float	*a, *b, dx, dy, t, ex, ey;

	for (i=0 ; i<f->numcorners ; i++)
	{
		a = f->xy + i*2;
		b = f->xy + ((i + 1) % f->numcorners)*2;
		dx = b[0] - a[0];
		dy = b[1] - a[1];
		t = dx*dx + dy*dy;
		t = t > 0 ? ((x - a[0])*dx + (y - a[1])*dy) / t : 0;
		t = Clampf (t, 0, 1);
		ex = a[0] + dx*t - x;
		ey = a[1] + dy*t - y;
		if (ex*ex + ey*ey < 0.25)
			return true;
	}
	return false;
}

static qboolean FaceHolds (poolface_t *f, float x, float y)
{
	int		i, j;
	qboolean	in = false;
	float	*a, *b;

	for (i=0, j=f->numcorners-1 ; i<f->numcorners ; j=i++)
	{
		a = f->xy + i*2;
		b = f->xy + j*2;
		if ((a[1] > y) != (b[1] > y) && x < (b[0] - a[0]) * (y - a[1]) / (b[1] - a[1]) + a[0])
			in = !in;
	}
	return in;
}

static void GatherPoolFaces (void)
{
	model_t		*m = sv.worldmodel;
	msurface_t	*s;
	poolface_t	*f;
	char		*name;
	float		*v, *a, *b;
	vec3_t		normal;
	int			i, k, e, n;

	numpoolfaces = 0;
	for (i=0 ; i<m->nummodelsurfaces && numpoolfaces<MAX_POOL_FACES ; i++)
	{
		s = m->surfaces + m->firstmodelsurface + i;
		name = s->texinfo->texture->name;
		if (!(s->flags & SURF_DRAWTURB) || name[0] != '*' || strstr (name, "tele"))
			continue;
		VectorCopy (s->plane->normal, normal);
		if (s->flags & SURF_PLANEBACK)
			VectorScale (normal, -1, normal);
		if (normal[2] < 0.99)
			continue;		// the surface seen from above
		f = &poolfaces[numpoolfaces];
		f->s = s;
		f->contents = strstr (name, "lava") ? CONTENTS_LAVA : strstr (name, "slime") ? CONTENTS_SLIME : CONTENTS_WATER;
		n = s->numedges < MAX_FACE_CORNERS ? s->numedges : MAX_FACE_CORNERS;
		f->area = 0;
		f->mins[0] = f->mins[1] = 1e9;
		f->maxs[0] = f->maxs[1] = -1e9;
		for (k=0 ; k<n ; k++)
		{
			e = m->surfedges[s->firstedge + k];
			v = m->vertexes[e >= 0 ? m->edges[e].v[0] : m->edges[-e].v[1]].position;
			f->xy[k*2] = v[0];
			f->xy[k*2+1] = v[1];
			f->z = v[2];
			f->mins[0] = min (f->mins[0], v[0]);
			f->mins[1] = min (f->mins[1], v[1]);
			f->maxs[0] = max (f->maxs[0], v[0]);
			f->maxs[1] = max (f->maxs[1], v[1]);
		}
		f->numcorners = n;
		VectorClear (f->mid);
		for (k=0 ; k<n ; k++)
		{
			a = f->xy + k*2;
			b = f->xy + ((k + 1) % n)*2;
			f->area += 0.5f * (a[0]*b[1] - b[0]*a[1]);
			f->mid[0] += a[0];
			f->mid[1] += a[1];
		}
		f->area = fabs (f->area);
		f->mid[0] /= n;
		f->mid[1] /= n;
		f->mid[2] = f->z;
		f->up = numpoolfaces++;
	}
	// those that touch, at one height, are one pool
	for (i=0 ; i<numpoolfaces ; i++)
		for (k=i+1 ; k<numpoolfaces ; k++)
		{
			poolface_t	*p = &poolfaces[i], *q = &poolfaces[k];
			int			c;
			qboolean	touch = false;

			if (p->contents != q->contents || fabs (p->z - q->z) > 1)
				continue;
			if (p->mins[0] > q->maxs[0] + 1 || q->mins[0] > p->maxs[0] + 1
				|| p->mins[1] > q->maxs[1] + 1 || q->mins[1] > p->maxs[1] + 1)
				continue;
			for (c=0 ; c<p->numcorners && !touch ; c++)
				touch = CornerTouches (q, p->xy[c*2], p->xy[c*2+1]);
			for (c=0 ; c<q->numcorners && !touch ; c++)
				touch = CornerTouches (p, q->xy[c*2], q->xy[c*2+1]);
			if (touch)
				poolfaces[PoolRoot (i)].up = PoolRoot (k);
		}
}

// how far the liquid of one pool reaches from a point on its surface, one
// way: walked out just under it, as the surface itself reads as the air
// over it.  Liquid all the way out is no edge found (0): e3m1's slime is
// wider than the walk
static float Shore (vec3_t top, vec3_t out, int wanted)
{
	vec3_t	p;
	float	step, along = 0;

	for (step=16 ; step<=1024 ; step+=16)
	{
		VectorMA (top, step, out, p);
		p[2] -= 4;
		if (SV_PointContents (p) != wanted)
			return along;
		along = step;
	}
	return 0;
}

// a place to stand a body over a pool: in the air, liquid under it, room
// for it and open air over it, and not inside a door or a lift
static qboolean OverPool (vec3_t at, vec3_t mins, vec3_t maxs, int wanted, char **why)
{
	vec3_t	p, q;
	trace_t	tr;

	VectorCopy (at, p);
	p[2] -= LIQUID_LIFT + 4;
	if (SV_PointContents (at) != CONTENTS_EMPTY)
		return *why = "the place staged is not in air", false;
	if (SV_PointContents (p) != wanted)
		return *why = "nothing of that liquid under it", false;
	Offset (at, 0, 0, 0.125, q);
	if (!BoxClear (at, mins, maxs, q))
		return *why = "no room for a body there", false;
	Offset (at, 0, 0, 96, q);
	if (!BoxClear (at, mins, maxs, q))
		return *why = "roofed over", false;		// DM3's sealed water windows
	Offset (at, 0, 0, 28, q);
	tr = Line (at, q);
	if (tr.startsolid || tr.allsolid)
		return *why = "inside a brush entity", false;
	return true;
}

/*
================
FindPool

Where a liquid scene stands its subject: over the middle of the widest
pool of its liquid that's open, deep enough to go into, and not under a
roof (DM3's sealed water windows have surfaces nobody can stand over).
The surface scenes move it in toward the nearest edge, far enough out
that the body goes into open liquid, near enough that the edge is in
the same picture: what a liquid does where it meets the world is half of
what it looks like.
================
*/
static qboolean FindPool (vec3_t mins, vec3_t maxs, vec3_t out)
{
	int		wanted = LiquidContents (rr.scenename);
	int		i, k, n;
	float	widest = 0, narrow, area, deep, along, shore = 0;
	float	bmin[2], bmax[2];
	vec3_t	mid, at, top, towards, cand, down = {0, 0, -1};
	vec3_t	outs[4] = {{1,0,0}, {-1,0,0}, {0,1,0}, {0,-1,0}};
	qboolean	found = false, inside;
	char	*why;

	GatherPoolFaces ();
	for (i=0 ; i<numpoolfaces ; i++)
	{
		if (PoolRoot (i) != i || poolfaces[i].contents != wanted)
			continue;
		VectorClear (mid);
		area = 0;
		bmin[0] = bmin[1] = 1e9;
		bmax[0] = bmax[1] = -1e9;
		for (k=0, n=0 ; k<numpoolfaces ; k++)
		{
			if (PoolRoot (k) != i)
				continue;
			VectorMA (mid, poolfaces[k].area, poolfaces[k].mid, mid);
			area += poolfaces[k].area;
			bmin[0] = min (bmin[0], poolfaces[k].mins[0]);
			bmin[1] = min (bmin[1], poolfaces[k].mins[1]);
			bmax[0] = max (bmax[0], poolfaces[k].maxs[0]);
			bmax[1] = max (bmax[1], poolfaces[k].maxs[1]);
			n++;
		}
		if (area <= 0)
			continue;
		VectorScale (mid, 1 / area, mid);
		for (k=0, inside=false ; k<numpoolfaces && !inside ; k++)
			inside = PoolRoot (k) == i && FaceHolds (&poolfaces[k], mid[0], mid[1]);
		if (!inside)
			continue;
		narrow = min (bmax[0] - bmin[0], bmax[1] - bmin[1]);
		if (narrow < 64 || narrow <= widest)
			continue;		// narrower than a body, or not the widest yet
		Offset (mid, 0, 0, LIQUID_LIFT, at);
		at[2] = poolfaces[i].z + LIQUID_LIFT;
		if (!OverPool (at, mins, maxs, wanted, &why))
		{
			Con_DPrintf ("ragreview: pool at %.0f %.0f %.0f passed over: %s\n", at[0], at[1], at[2], why);
			continue;
		}
		// deep enough to go into: a floor of lava an inch deep is no scene
		Offset (at, 0, 0, -LIQUID_LIFT, top);
		deep = Shore (top, down, wanted);
		if (deep < 32)
		{
			Con_DPrintf ("ragreview: pool at %.0f %.0f %.0f passed over: only %.0f deep\n", at[0], at[1], at[2], deep);
			continue;
		}
		widest = narrow;
		VectorCopy (at, out);
		found = true;
	}
	if (!found)
	{
		Fail ("this map has no open %s for the %s scene", wanted == CONTENTS_SLIME ? "slime" : wanted == CONTENTS_LAVA ? "lava" : "water", rr.scenename);
		return false;
	}
	if (SurfaceScene (rr.scenename))
	{
		Offset (out, 0, 0, -LIQUID_LIFT, top);
		VectorClear (towards);
		for (k=0 ; k<4 ; k++)
		{
			along = Shore (top, outs[k], wanted);
			// room for the body to go in clear of the edge, and no further
			// out than the drop can be brought back in
			if (along < 96 || (shore > 0 && along >= shore))
				continue;
			shore = along;
			VectorCopy (outs[k], towards);
		}
		if (shore > 0)
		{
			VectorMA (out, shore - 72, towards, cand);
			if (OverPool (cand, mins, maxs, wanted, &why))
				VectorCopy (cand, out);
			else
				shore = 0;
		}
	}
	Con_Printf ("ragreview: %s over %.0f %.0f %.0f, %.0f wide, edge %.0f\n", rr.scenename, out[0], out[1], out[2], widest, shore);
	return true;
}

/*
=============================================================================

STAGING

=============================================================================
*/

/*
================
Probe

The floor scenes stand their subject in front of where the watcher came
in, facing them, turning from their heading until there's floor
================
*/
static qboolean Probe (edict_t *v)
{
	static const float	turns[] = {0, 30, -30, 60, -60, 90, -90, 120, -120, 150, -150, 180};
	vec3_t	ahead, from, below;
	trace_t	tr;
	float	yaw;
	int		i;

	for (i=0 ; i<12 ; i++)
	{
		yaw = (rr.humanyaw + turns[i]) * M_PI / 180;
		Offset (rr.human, cos (yaw) * PROBE_DISTANCE, sin (yaw) * PROBE_DISTANCE, 0, ahead);
		if (!BoxClear (rr.human, v->v.mins, v->v.maxs, ahead))
			continue;
		Offset (ahead, 0, 0, 16, from);
		Offset (ahead, 0, 0, -128, below);
		tr = Box (from, v->v.mins, v->v.maxs, below);
		if (!OnFloor (&tr))
			continue;
		VectorCopy (tr.endpos, v->v.origin);
		VectorClear (v->v.velocity);
		SV_LinkEdict (v, false);
		rr.yaw = anglemod (rr.humanyaw + turns[i] + 180);
		return true;
	}
	Fail ("no clear floor in front of where the watcher came in");
	return false;
}

static int FindLift (vec3_t lmins, vec3_t lmaxs)
{
	edict_t	*e;
	char	*name;
	float	narrow, widest = 0, seen = 0;
	int		i, plats = 0, best = 0;

	for (i=1 ; i<sv.num_edicts ; i++)
	{
		e = EDICT_NUM (i);
		if (e->free)
			continue;
		// id's func_plat calls itself "plat" as it spawns; the rerelease's
		// keeps the map's own name
		name = PR_GetString (e->v.classname);
		if (strcmp (name, "plat") && strcmp (name, "func_plat"))
			continue;
		plats++;
		narrow = min (e->v.absmax[0] - e->v.absmin[0], e->v.absmax[1] - e->v.absmin[1]);
		seen = max (seen, narrow);
		if (narrow < 48 || narrow <= widest || e->v.absmax[2] <= e->v.absmin[2])
			continue;
		widest = narrow;
		best = i;
		VectorCopy (e->v.absmin, lmins);
		VectorCopy (e->v.absmax, lmaxs);
	}
	if (!best)
		Fail ("no lift for the review: %i plats on this map, the widest %.0f across against the 48 wanted", plats, seen);
	return best;
}

static void ClearScene (void)
{
	rr.victim = rr.inflictor = rr.shooter = 0;
	rr.sides[0] = rr.sides[1] = 0;
	rr.sideout[0] = rr.sideout[1] = 0;
	rr.blastfired = rr.blastcaptured = false;
	rr.lift = 0;
	rr.lifttop = 0;
	rr.stagetime = rr.actiontime = 0;
	rr.corpsestage = 0;
	rr.observed = rr.entered = rr.burned = rr.liftmoved = rr.knocked = rr.recovered = rr.airfloor = false;
	rr.airtravel = rr.airrise = 0;
	rr.numthrown = 0;
	rr.held = false;
	rr.preshot = rr.postshot = rr.settledshot = false;
	rr.sequenceframe = 0;
}

/*
================
SceneGibs

Whether this scene's death gibs: asked of it, or of every scene, or the
subject only dies by gibbing.  One QuakeC can't gib as it dies (the
rotfish) is blown apart once it lies still instead.
================
*/
static void SceneGibs (void)
{
	qboolean	knock = Is (rr.scenename, "knockdown");
	qboolean	group = Is (rr.scenename, "corpseblast");
	qboolean	asked;

	asked = !knock && (rr.subject->gibonly || rr.cycle == CY_GIBLIQUIDS || Is (rr.scenename, "gibstairs")
		|| Is (rr.scenename, "gibwall") || rr.gib);
	rr.gibbench = asked && rr.subject->deathgibs;
	rr.postmortem = asked && !rr.gibbench && !group;
	rr.corpsedemo = !group && (rr.postmortem || rr.corpse);
}

static float SceneSeconds (void)
{
	float	t = rr.seconds;

	if (StairScene (rr.scenename))
		t = max (t, STAIR_SECONDS);
	if (Is (rr.scenename, "knockdown"))
		t = max (t, KNOCKDOWN_SECONDS);
	if (rr.cycle == CY_FULL && SurfaceScene (rr.scenename))
		t = max (t, LiquidContents (rr.scenename) == CONTENTS_SLIME ? 20 : 12);
	// the corpse's shots and the three bodies' blast are a sequence, not a
	// moment: a scene over before the blast shows the shoves and none of
	// their point
	if (Is (rr.scenename, "corpseblast"))
		t = max (t, 7);
	if (rr.corpsedemo)
		t = max (t, CORPSE_END + 1.5);
	return t;
}

/*
================
PlaceCamera

The seat the scene is watched from, and where it looks
================
*/
static qboolean PlaceCamera (edict_t *v, vec3_t offset, qboolean hit, float *stairsfov, vec3_t stairsfocus,
	qboolean *overhead)
{
	char		*sc = rr.scenename;
	const rrreact_t	*react = Reaction (Is (sc, "range") ? "reactfront" : sc);
	vec3_t		focus, side, cam, cand, middle, dir, blast, top, towards;
	vec3_t		outs[4] = {{1,0,0}, {-1,0,0}, {0,1,0}, {0,-1,0}};
	vec3_t		diag[8] = {{1,0,0}, {-1,0,0}, {0,1,0}, {0,-1,0}, {0.707,0.707,0}, {0.707,-0.707,0},
		{-0.707,0.707,0}, {-0.707,-0.707,0}};
	qboolean	found = false;
	float		*target = rr.target, *push = rr.push3;
	int			i, j, pass;

	Offset (target, 0, 0, 10, focus);
	VectorSet (side, -push[1], push[0], 0);
	*overhead = false;
	if (Is (sc, "water"))
	{
		VectorSet (cam, 1184, -320, -288);
		found = Clear (focus, cam);
	}
	else if (Is (sc, "airblast"))
	{
		// from the south side of the ravine, which has room at this
		// offset all the way down to its floor
		Offset (target, -30, -144, 36, cam);
		found = Clear (focus, cam);
	}
	else if (StairScene (sc))
	{
		vec3_t		bottom, probe, below, head, foot, across, dirs[8], reach, tohead, tofoot, axis;
		float		drop, run, wanted, seat, best = 0, standoff, room, widest, vertical, along;
		trace_t		tr;

		// walk the steps down to their foot, then sit where the top and
		// the landing past the last step are both in sight
		VectorCopy (target, bottom);
		for (along=24 ; along<=640 ; along+=24)
		{
			VectorMA (target, along, push, probe);
			probe[2] += 40;
			Offset (probe, 0, 0, -768, below);
			tr = Box (probe, v->v.mins, v->v.maxs, below);
			if (!OnFloor (&tr) || tr.endpos[2] > bottom[2] + 16)
				break;		// the foot, not the floor going back up
			if (tr.endpos[2] < bottom[2] || VectorCompare (bottom, target))
				VectorCopy (tr.endpos, bottom);
		}
		drop = max (target[2] - bottom[2], 64);
		run = max (sqrt ((target[0]-bottom[0])*(target[0]-bottom[0]) + (target[1]-bottom[1])*(target[1]-bottom[1])), 64);
		Offset (target, 0, 0, 36, head);
		VectorMA (bottom, 36, push, foot);
		foot[2] -= 16;
		VectorAdd (head, foot, stairsfocus);
		VectorScale (stairsfocus, 0.5, stairsfocus);
		// room to hold the flight across a 16:9 frame at 80 degrees; where
		// the map gives less, the view widens to what was reachable
		wanted = max ((drop * 0.5 + 48) / 0.4727, (run * 0.5 + 48) / 0.8391);
		seat = bottom[2] + 30;		// near the foot: a seat high over it looks straight down
		VectorSet (across, -push[1], push[0], 0);
		// side-on reads a staircase best; a narrow stairwell leaves only
		// the views along it
		VectorCopy (across, dirs[0]);
		VectorScale (across, -1, dirs[1]);
		VectorSubtract (across, push, dirs[2]);
		VectorAdd (across, push, dirs[3]);
		VectorScale (dirs[3], -1, dirs[3]);
		VectorAdd (across, push, dirs[4]);
		VectorSubtract (push, across, dirs[5]);
		VectorScale (push, -1, dirs[6]);
		VectorCopy (push, dirs[7]);
		for (i=0 ; i<8 ; i++)
		{
			VectorNormalize (dirs[i]);
			VectorSet (reach, stairsfocus[0] + dirs[i][0]*wanted, stairsfocus[1] + dirs[i][1]*wanted, seat);
			room = Reaches (stairsfocus, reach);
			standoff = min (wanted, room - 16);
			if (standoff <= best || standoff < wanted * 0.45)
				continue;
			VectorSet (cand, stairsfocus[0] + dirs[i][0]*standoff, stairsfocus[1] + dirs[i][1]*standoff, seat);
			VectorSubtract (cand, head, tohead);
			VectorSubtract (cand, foot, tofoot);
			if (Reaches (head, cand) < Length (tohead) - 0.5 || Reaches (foot, cand) < Length (tofoot) - 0.5)
				continue;
			best = standoff;
			VectorCopy (cand, cam);
			found = true;
		}
		if (found)
		{
			// the foot is much nearer than the top: aim halfway between them
			VectorSubtract (head, cam, tohead);
			VectorSubtract (foot, cam, tofoot);
			VectorNormalize (tohead);
			VectorNormalize (tofoot);
			VectorAdd (tohead, tofoot, axis);
			VectorNormalize (axis);
			VectorMA (cam, 128, axis, stairsfocus);
			widest = acos (Clampf (DotProduct (axis, tohead), -1, 1));
			vertical = min (widest * 1.15, 52 * M_PI / 180);
			*stairsfov = Clampf (2 * atan (tan (vertical) * 16 / 9) * 180 / M_PI, 70, 108);
		}
		Con_Printf ("ragreview: stairs from %.0f %.0f %.0f to %.0f %.0f %.0f, seat %.0f back, fov %.0f\n",
			target[0], target[1], target[2], bottom[0], bottom[1], bottom[2], best, *stairsfov);
	}
	else if (LiquidScene (sc))
	{
		if (SurfaceScene (sc))
		{
			// low over the liquid, or looking down on it, across the drop
			// to the pool's edge beyond it.  Over the liquid first, as most
			// pools are walled right to their surface; then out on the
			// shore, for one that can be watched from its side
			int		wanted = LiquidContents (sc), numseats = 0;
			float	nearest = 0, along, standoff, share, shares[2] = {0.7, 0.45};
			vec3_t	seats[16];
			qboolean	low = rr.lowview;

			Offset (target, 0, 0, -LIQUID_LIFT, top);
			VectorClear (towards);
			for (i=0 ; i<4 ; i++)
			{
				along = Shore (top, outs[i], wanted);
				if (along <= 0 || (nearest > 0 && along >= nearest))
					continue;
				nearest = along;
				VectorCopy (outs[i], towards);
			}
			for (standoff=96 ; standoff<=160 ; standoff+=32)
			{
				VectorMA (top, -standoff, towards, seats[numseats]);
				seats[numseats++][2] += low ? standoff * 0.28 : standoff;
			}
			if (nearest > 0)
				for (standoff=64 ; standoff<=112 ; standoff+=48)
				{
					VectorMA (top, nearest + standoff, towards, seats[numseats]);
					seats[numseats++][2] += low ? 40 : nearest + standoff;
				}
			for (standoff=112 ; standoff<=144 ; standoff+=32)
				for (j=0 ; j<2 ; j++)
				{
					share = shares[j];
					VectorMA (top, -standoff, towards, seats[numseats]);
					seats[numseats++][2] += standoff * (low ? 0.2 : share);
				}
			for (i=0 ; i<numseats && !found ; i++)
				if (SV_PointContents (seats[i]) == CONTENTS_EMPTY && Clear (top, seats[i]))
				{
					VectorCopy (seats[i], cam);
					found = true;
				}
			Con_Printf ("ragreview: surface seen from %s, edge %.0f away\n", found ? "its seat" : "above", nearest);
		}
		Offset (target, 0, 0, 16, middle);
		for (i=0 ; i<4 && !found ; i++)
		{
			float	reach = i == 0 ? 256 : i == 1 ? 192 : i == 2 ? 144 : 104;

			for (j=0 ; j<4 && !found ; j++)
			{
				VectorMA (middle, reach, outs[j], cand);
				cand[2] += reach * 0.35;
				if (Clear (middle, cand))
				{
					VectorCopy (cand, cam);
					found = true;
				}
			}
		}
		if (!found)
		{
			Offset (target, 0, 0, 28, cand);
			if (Clear (target, cand))
			{
				VectorCopy (cand, cam);
				found = true;
			}
		}
	}
	else if (react)
	{
		// a close three-quarter view; a player hit from behind shows the
		// back of the skin, where the wound is
		float	nearby = !IsMonster () && react->from[1] < 0 ? -116 : 116;
		float	offs[4][3] = {{96, nearby, 28}, {-96, nearby, 28}, {96, -nearby, 28}, {-96, -nearby, 28}};

		for (i=0 ; i<4 && !found ; i++)
		{
			Offset (focus, offs[i][0], offs[i][1], offs[i][2], cand);
			if (Clear (focus, cand))
			{
				VectorCopy (cand, cam);
				found = true;
			}
		}
	}
	else if (hit)
	{
		// from the side at head height: a blast at the feet throws the body
		// higher than any level shot, so as far back as the room allows,
		// off the blast's own side first
		static const float	reaches[] = {288, 224, 176, 136, 104, 80};

		Offset (target, 0, 0, 64, middle);
		VectorCopy (offset, blast);
		VectorNormalize (blast);
		for (i=0 ; i<6 && !found ; i++)
			for (pass=0 ; pass<2 && !found ; pass++)
				for (j=0 ; j<8 && !found ; j++)
				{
					if (pass == 0 && DotProduct (diag[j], blast) > 0.5)
						continue;
					VectorMA (middle, reaches[i], diag[j], cand);
					cand[2] += reaches[i] * 0.14;
					if (Clear (middle, cand))
					{
						VectorCopy (cand, cam);
						found = true;
					}
				}
		if (!found)
		{
			Offset (target, 0, 0, 28, cand);
			if (Clear (target, cand))
			{
				VectorCopy (cand, cam);
				found = *overhead = true;
			}
		}
	}
	else if (Is (sc, "lift"))
	{
		// off the shaft, on the middle of the travel
		Offset (target, 0, 0, 48, middle);
		for (i=0 ; i<4 && !found ; i++)
		{
			VectorMA (middle, 208, outs[i], cand);
			cand[2] += 56;
			if (Clear (middle, cand))
			{
				VectorCopy (cand, cam);
				found = true;
			}
		}
	}
	if (Is (sc, "corpseblast"))
	{
		static const float	ys[2] = {-350, -285};

		for (i=0 ; i<2 && !found ; i++)
		{
			qboolean	clear = true;

			Offset (target, 0, ys[i], 120, cand);
			for (j=-1 ; j<=1 && clear ; j++)
			{
				Offset (target, j * GROUP_SEPARATION, 0, 0, middle);
				clear = Clear (middle, cand);
			}
			if (clear)
			{
				VectorCopy (cand, cam);
				found = true;
			}
		}
	}
	if (!found && !Is (sc, "water") && !StairScene (sc) && !Is (sc, "airblast") && !Is (sc, "lift") && !hit
		&& !react && !Is (sc, "corpseblast") && !LiquidScene (sc))
	{
		// side on, so travel toward the wall or along the floor reads
		vec3_t	dirs[4];

		if (WallScene (sc))
		{
			VectorScale (push, -1, dirs[0]);
			VectorCopy (side, dirs[1]);
			VectorScale (side, -1, dirs[2]);
			VectorCopy (push, dirs[3]);
		}
		else
		{
			VectorCopy (side, dirs[0]);
			VectorScale (side, -1, dirs[1]);
			VectorScale (push, -1, dirs[2]);
			VectorCopy (push, dirs[3]);
		}
		for (i=0 ; i<4 && !found ; i++)
		{
			VectorMA (target, 150, dirs[i], cand);
			cand[2] += 55;
			if (Clear (focus, cand))
			{
				VectorCopy (cand, cam);
				found = true;
			}
		}
	}
	if (!found)
	{
		Fail ("no clear seat to watch the %s scene from", sc);
		return false;
	}
	VectorCopy (cam, rr.stagedorg);
	(void)dir;
	return true;
}

// where this subject stands on the floor the paired scenes share; false
// if its hull doesn't fit there
static qboolean SharedFloor (edict_t *v, vec3_t out)
{
	vec3_t	above, below;
	trace_t	tr;

	Offset (rr.shared, 0, 0, 16, above);
	Offset (rr.shared, 0, 0, -48, below);
	tr = Box (above, v->v.mins, v->v.maxs, below);
	if (!OnFloor (&tr))
		return false;
	VectorCopy (tr.endpos, out);
	return true;
}

/*
================
Place

The subject stood where the scene wants it, the hit made ready, and the
seat chosen
================
*/
static qboolean Place (edict_t *v)
{
	char		*sc = rr.scenename;
	const rrsubject_t	*s = rr.subject;
	const rrreact_t	*react = Reaction (Is (sc, "range") ? "reactfront" : sc);
	qboolean	knock = Is (sc, "knockdown");
	qboolean	stairs = StairScene (sc), stairfall = stairs && !Is (sc, "gibstairs");
	qboolean	wall = WallScene (sc), air = Is (sc, "airblast"), group = Is (sc, "corpseblast");
	qboolean	hit = react || HitScene (sc), monster = IsMonster (), overhead;
	vec3_t		mins, maxs, target, offset, push, above, below, center, end, camfocus, facing;
	vec3_t		outs[4] = {{1,0,0}, {-1,0,0}, {0,1,0}, {0,-1,0}};
	float		walldistance = 0, stairsfov = 80, fov;
	vec3_t		stairsfocus;
	trace_t		tr;
	edict_t		*e;
	int			i, k;

	VectorCopy (v->v.mins, mins);
	VectorCopy (v->v.maxs, maxs);
	VectorCopy (v->v.origin, target);
	if (rr.sharedset && (rr.cycle == CY_HITS || HitScene (sc) || wall || react || Is (sc, "range")) && !react
		&& !SharedFloor (v, target))
		return Fail ("the subject does not fit the floor the scenes share"), false;
	if (react || knock)
	{
		vec3_t	anchor, cands[8];
		int		n = 0;
		qboolean	found = false, clear;

		VectorCopy (rr.sharedset ? rr.shared : target, anchor);
		// DM3's ravine has clear approaches on all four sides, the dog's
		// big hull too; a hallway can hide one of the shooters
		if (Is (rr.mapname, "dm3"))
		{
			VectorSet (cands[n], 1392, 960, -200); n++;
			VectorSet (cands[n], 1472, 936, -200); n++;
		}
		Offset (anchor, 0, 0, 16, cands[n]); n++;
		Offset (anchor, 128, 0, 16, cands[n]); n++;
		Offset (anchor, -128, 0, 16, cands[n]); n++;
		Offset (anchor, 0, 128, 16, cands[n]); n++;
		Offset (anchor, 0, -128, 16, cands[n]); n++;
		for (i=0 ; i<n && !found ; i++)
		{
			Offset (cands[i], 0, 0, -256, below);
			tr = Box (cands[i], mins, maxs, below);
			if (!OnFloor (&tr))
				continue;
			VectorAdd (mins, maxs, center);
			VectorMA (tr.endpos, 0.5, center, center);
			for (k=0, clear=true ; k<4 && clear ; k++)
			{
				VectorAdd (center, reactions[k].from, end);
				clear = Clear (center, end);
			}
			if (clear)
			{
				VectorCopy (tr.endpos, target);
				found = true;
			}
		}
		if (!found)
			return Fail ("no clear floor for the staged hit"), false;
	}
	else if (Is (sc, "water"))
	{
		// DM3's deep pool, watched from under its surface; a swimmer starts
		// under it too, for its own death
		VectorSet (target, 1088, -320, s->underwater ? SWIMMER_WATERZ : -185);
		VectorSet (end, 1184, -320, -288);
		if (SV_PointContents (target) != (s->underwater ? CONTENTS_WATER : CONTENTS_EMPTY)
			|| SV_PointContents (end) != CONTENTS_WATER)
			return Fail ("the water scene's pool is not DM3's"), false;
		Offset (target, 0, 0, 0.125, end);
		if (!BoxClear (target, mins, maxs, end))
			return Fail ("the subject does not fit in DM3's pool"), false;
	}
	else if (air)
	{
		// DM3's outdoor ravine: a long run east under the sky, the subject
		// well over its floor, with room for the rise and the long fall
		VectorSet (target, 800, 936, -40);
		Offset (target, 864, 0, 0, end);
		Offset (target, 0, 0, 512, above);
		Offset (end, 0, 0, 512, below);
		if (!SkyOnLine (target, above) || !SkyOnLine (end, below))
			return Fail ("the air blast needs the open sky of DM3's ravine"), false;
		if (!BoxClear (target, mins, maxs, end))
			return Fail ("the air blast's flight is in the way of something"), false;
	}
	else if (group)
	{
		// DM3's ravine floor has room for three, and their blast clear
		// along the row
		static const float	middles[2][3] = {{1392, 960, -200}, {1472, 936, -200}};
		trace_t		floors[3];
		vec3_t		foot, drop, from, to;
		qboolean	found = false, flat;
		int			j;

		for (i=0 ; i<2 && !found ; i++)
		{
			for (j=0, flat=true ; j<3 && flat ; j++)
			{
				Offset ((float *)middles[i], (j - 1) * GROUP_SEPARATION, 0, 0, above);
				Offset (above, 0, 0, -256, below);
				floors[j] = Box (above, mins, maxs, below);
				if (!OnFloor (&floors[j]))
				{
					flat = false;
					break;
				}
				// a standing hull bridges a pool's lip: the floor under the
				// feet, for the thinner parts
				Offset (floors[j].endpos, 0, 0, mins[2], foot);
				Offset (foot, 0, 0, 8, above);
				Offset (foot, 0, 0, -8, below);
				if (SV_PointContents (above) != CONTENTS_EMPTY || SV_PointContents (below) != CONTENTS_SOLID)
					flat = false;
			}
			if (!flat || fabs (floors[0].endpos[2] - floors[1].endpos[2]) > 2 || fabs (floors[1].endpos[2] - floors[2].endpos[2]) > 2)
				continue;
			Offset (floors[1].endpos, 0, 0, 32, drop);
			Offset (drop, -GROUP_SEPARATION, 0, 0, from);
			Offset (drop, GROUP_SEPARATION, 0, 0, to);
			if (!BoxClear (from, mins, maxs, to))
				continue;
			VectorCopy (drop, target);
			found = true;
		}
		if (!found)
			return Fail ("no clear flat row for the three bodies in DM3"), false;
	}
	else if (stairs)
	{
		// from under the overhang, so the dog's big hull reaches the lip too
		VectorSet (above, -940, stairfall ? 314 : 336, 184);
		VectorSet (below, -940, stairfall ? 314 : 336, 20);
		tr = Box (above, mins, maxs, below);
		if (!OnFloor (&tr))
			return Fail ("the subject does not fit on DM3's stairs"), false;
		Offset (tr.endpos, 0, 0, 0.125, target);
	}
	else if (LiquidScene (sc))
	{
		if (!FindPool (mins, maxs, target))
			return false;
	}
	else if (Is (sc, "lift"))
	{
		vec3_t		lmins, lmaxs, companion;
		qboolean	widerx;

		rr.lift = FindLift (lmins, lmaxs);
		if (!rr.lift)
			return false;
		rr.lifttop = lmaxs[2];
		VectorSet (target, (lmins[0] + lmaxs[0]) / 2, (lmins[1] + lmaxs[1]) / 2, lmaxs[2] - mins[2] + 0.125);
		widerx = lmaxs[0] - lmins[0] >= lmaxs[1] - lmins[1];
		if (monster && !s->centeronlift)
			Offset (target, widerx ? -14 : 0, widerx ? 0 : -14, 0, target);
		Offset (target, 0, 0, 0.125, end);
		if (!BoxClear (target, mins, maxs, end) && monster && maxs[0] - mins[0] > 32)
		{
			// the shaft clears only Quake's small hull: the rider takes
			// it until the body takes over
			mins[0] = mins[1] = -16;
			maxs[0] = maxs[1] = 16;
			VectorCopy (mins, v->v.mins);
			VectorCopy (maxs, v->v.maxs);
			VectorSubtract (maxs, mins, v->v.size);
		}
		if (!BoxClear (target, mins, maxs, end))
			return Fail ("the subject does not fit on the lift"), false;
		VectorCopy (target, companion);
		Con_Printf ("ragreview: lift %i from %.0f %.0f %.0f to %.0f %.0f %.0f\n", rr.lift,
			lmins[0], lmins[1], lmins[2], lmaxs[0], lmaxs[1], lmaxs[2]);
	}

	// where the hit comes from: id throws a body away from the blast's middle
	VectorClear (offset);
	if (react)
		VectorCopy (react->from, offset);
	else if (air)
		VectorCopy (airblastoffset, offset);
	else if (hit)
		HitOffset (sc, offset);
	if (hit || air)
	{
		VectorScale (offset, -1, push);
		VectorNormalize (push);
	}
	else if (Is (sc, "water"))
		VectorSet (push, 0, 0, 1);
	else if (Is (sc, "lift") || (rr.gibbench && SurfaceScene (sc)))
		VectorSet (push, 0, 0, -1);		// onto the lift, into the liquid
	else
		VectorSet (push, 0, -1, 0);
	if (wall)
	{
		// the nearest wall, with room behind the subject for the pose it shows
		float		best = 1e9, d;
		qboolean	found = false;

		for (i=0 ; i<4 ; i++)
		{
			VectorMA (target, 240, outs[i], end);
			tr = Line (target, end);
			d = tr.fraction * 240;
			if (!tr.startsolid && !tr.allsolid && tr.fraction < 1 && d >= s->rear && d < best && fabs (tr.plane.normal[2]) < 0.3)
			{
				best = d;
				VectorCopy (outs[i], push);
				walldistance = d;
				found = true;
			}
		}
		if (!found)
			return Fail ("no wall near enough for the wall scene"), false;
	}
	VectorCopy (target, rr.target);
	VectorCopy (push, rr.push3);

	VectorCopy (target, v->v.origin);
	VectorClear (v->v.velocity);
	SV_LinkEdict (v, false);
	if (react && !monster)
	{
		v->v.health = 100;
		v->v.armorvalue = v->v.armortype = 0;
	}
	// QuakeC's knockback goes by the hit's damage: the stair pair starts
	// at 51 so the same finish is a 56-point hit
	if (!hit && (Is (sc, "drop") || stairs || Is (sc, "water") || Is (sc, "lift") || LiquidScene (sc)))
		v->v.health = stairfall ? 51 : 5;
	if (stairfall)
		v->v.armorvalue = v->v.armortype = 0;

	// the hit comes from a rocket standing there: a real inflictor has a
	// model, and the high hit on the stairs comes from uphill
	if (!group && !react && !Is (sc, "range"))
	{
		e = ED_Alloc ();
		e->v.classname = Str ("review_rocket");
		if (hit || air)
			VectorAdd (target, offset, e->v.origin);
		else
			VectorMA (target, -96, push, e->v.origin);
		if (stairs)
			e->v.origin[2] += 28;
		if (ModelIndex ("progs/missile.mdl"))
		{
			e->v.model = Str ("progs/missile.mdl");
			e->v.modelindex = ModelIndex ("progs/missile.mdl");
		}
		SV_LinkEdict (e, false);
		rr.inflictor = NUM_FOR_EDICT (e);
	}

	if (rr.lift && monster)
	{
		// the lift's trigger answers players: a monster rides it, and the
		// lift is set going as its own QuakeC would
		eval_t	*state = GetEdictFieldValue (EDICT_NUM (rr.lift), "state");

		v->v.groundentity = EDICT_TO_PROG (EDICT_NUM (rr.lift));
		v->v.flags = (int)v->v.flags | FL_ONGROUND;
		if (state && (state->_float == 0 || state->_float == 1))
			Call (EDICT_NUM (rr.lift), state->_float == 0 ? "plat_go_down" : "plat_go_up");
	}

	if (!PlaceCamera (v, offset, hit, &stairsfov, stairsfocus, &overhead))
		return false;
	// where it looks
	if (react)
		Offset (target, 0, 0, 10, camfocus);
	else if (stairs)
		VectorCopy (stairsfocus, camfocus);
	else if (group)
		Offset (target, 0, 0, -30, camfocus);
	else if (Is (sc, "lift"))
		Offset (target, 0, 0, 48, camfocus);
	else if (hit)
		Offset (target, 0, 0, overhead ? 0 : s->focus, camfocus);
	else if (SurfaceScene (sc))
		Offset (target, 0, 0, -LIQUID_LIFT, camfocus);
	else if (LiquidScene (sc))
		Offset (target, 0, 0, -24, camfocus);
	else
		Offset (target, 0, 0, 10, camfocus);
	LookAt (rr.stagedorg, camfocus, rr.stagedangles);
	fov = stairs ? stairsfov : group ? 86 : (air || SurfaceScene (sc)) ? 75 : 65;
	rr.stagedfov = fov;

	// the stair pair shares a hit and a seat, the subject turned round
	// for the backward fall
	if (stairs && !Is (sc, "stairsback"))
		VectorCopy (push, facing);
	else
		VectorScale (push, -1, facing);
	rr.yaw = hit ? 90 : Yaw (facing);
	if (Is (sc, "water"))
		rr.yaw += s->wateryaw;
	if (Is (sc, "lift"))
		rr.yaw += s->liftyaw;
	if (Is (sc, "drop"))
		rr.yaw += s->dropyaw;
	rr.yaw = anglemod (rr.yaw);
	v->v.angles[YAW] = v->v.v_angle[YAW] = rr.yaw;
	v->v.angles[PITCH] = v->v.v_angle[PITCH] = 0;
	SV_LinkEdict (v, false);

	Con_Printf ("ragreview: staged %s, %s at %.0f %.0f %.0f facing %.0f, pushed %.2f %.2f %.2f, wall %.0f, seat %.0f %.0f %.0f\n",
		sc, s->name, target[0], target[1], target[2], rr.yaw, push[0], push[1], push[2], walldistance,
		rr.stagedorg[0], rr.stagedorg[1], rr.stagedorg[2]);
	return true;
}

/*
================
StageSides

The three bodies' two either side of the subject, as it is: two more
monsters, or two more players in slots of their own
================
*/
static qboolean StageSides (void)
{
	static char	*names[2] = {"Blast Left", "Blast Right"};
	static int	colors[2] = {0x4d, 0xd4};
	vec3_t		at, up;
	edict_t		*e;
	int			i;

	for (i=0 ; i<2 ; i++)
	{
		Offset (rr.target, (i ? 1 : -1) * GROUP_SEPARATION, 0, 0, at);
		if (IsMonster ())
		{
			e = StageMonster (rr.subject);
			if (!e)
				return false;
		}
		else
		{
			e = PlayerSlot (svs.maxclients - 1 + i, names[i], colors[i]);
			if (!e)
				return false;
		}
		rr.sides[i] = NUM_FOR_EDICT (e);
		Offset (at, 0, 0, 0.125, up);
		if (!BoxClear (at, e->v.mins, e->v.maxs, up))
			return Fail ("the blast's side subject has no room"), false;
		VectorCopy (at, e->v.origin);
		VectorClear (e->v.velocity);
		e->v.angles[YAW] = e->v.v_angle[YAW] = rr.yaw;
		SV_LinkEdict (e, false);
	}
	return true;
}

static void SavePose (void)
{
	int		i;

	if (!rr.freecam || !rr.mapname[0])
		return;
	for (i=0 ; i<rr.numposes && !Is (rr.poses[i].map, rr.mapname) ; i++)
		;
	if (i == MAX_POSES)
		return;
	if (i == rr.numposes)
		rr.numposes++;
	Q_strncpy (rr.poses[i].map, rr.mapname, MAX_QPATH - 1);
	VectorCopy (rr.freeorg, rr.poses[i].org);
	VectorCopy (cl.viewangles, rr.poses[i].angles);
}

static void Ghost (void);

/*
================
Stage

A scene set up: its subject stood, the hit made ready, its seat chosen
================
*/
static qboolean Stage (void)
{
	edict_t		*player = svs.clients[0].edict, *v;
	char		*sc = rr.scenename;
	qboolean	monster = IsMonster (), shared, firstplace = !rr.placed;
	qboolean	needprobe;
	const rrreact_t	*react = Reaction (sc);
	vec3_t		spot;
	int			i;

	ClearScene ();
	SceneGibs ();
	// where the watcher came in: the floor scenes are in front of it
	if (!rr.humanset)
	{
		VectorCopy (player->v.origin, rr.human);
		rr.humanyaw = player->v.v_angle[YAW];
		rr.humanset = true;
	}
	if (monster)
	{
		DropSlot (SUBJECT_SLOT);
		v = StageMonster (rr.subject);
	}
	else
		v = PlayerSlot (SUBJECT_SLOT, "Review subject", 0);
	if (!v)
		return false;
	rr.victim = NUM_FOR_EDICT (v);

	// the paired scenes share one floor, whichever way the watcher looks;
	// a subject the wheel brings in too big for it (the dog where the
	// player stood) finds one of its own, which the scenes after it share
	shared = rr.cycle == CY_HITS || HitScene (sc) || Is (sc, "range") || react || WallScene (sc);
	needprobe = ((!react && !Is (sc, "range")) || !Is (rr.mapname, "dm3"))
		&& (!monster || shared || HitScene (sc) || Is (sc, "drop"));
	if (needprobe && !(shared && rr.sharedset && SharedFloor (v, spot)))
	{
		if (!Probe (v))
			return false;
		if (shared)
		{
			VectorCopy (v->v.origin, rr.shared);
			rr.sharedset = true;
		}
	}
	if (!Place (v))
		return false;
	if (Is (sc, "corpseblast") && !StageSides ())
		return false;

	// the camera: the scene's seat, or where it was flown
	VectorCopy (rr.stagedorg, rr.camorg);
	VectorCopy (rr.stagedangles, rr.camangles);
	rr.fov = rr.stagedfov;
	if (rr.freecam && firstplace)
	{
		VectorCopy (rr.stagedorg, rr.freeorg);
		VectorCopy (rr.stagedangles, cl.viewangles);
		for (i=0 ; i<rr.numposes ; i++)
			if (Is (rr.poses[i].map, rr.mapname))
			{
				VectorCopy (rr.poses[i].org, rr.freeorg);
				VectorCopy (rr.poses[i].angles, cl.viewangles);
			}
	}
	rr.placed = true;

	if (Is (sc, "range"))
	{
		// the watcher is the shooter: flying, armed, out of harm, and the
		// first time at the seat the scene chose, looking at the target
		v->v.health = rr.rangehealth;
		v->v.armorvalue = v->v.armortype = 0;
		player->v.movetype = MOVETYPE_NOCLIP;
		player->v.solid = SOLID_NOT;
		player->v.takedamage = DAMAGE_NO;
		player->v.flags = (int)player->v.flags | FL_NOTARGET;
		if (!rr.rangeplaced)
		{
			VectorSubtract (rr.stagedorg, player->v.view_ofs, player->v.origin);
			VectorClear (player->v.velocity);
			VectorCopy (rr.stagedangles, player->v.angles);
			player->v.fixangle = 1;
			SV_LinkEdict (player, false);
			player->v.items = 4096 + 127;		// the axe and the seven guns
			player->v.weapon = 1;
			rr.rangeplaced = true;
		}
		player->v.ammo_shells = player->v.ammo_nails = player->v.ammo_rockets = player->v.ammo_cells = 200;
		Call (player, "W_SetCurrentAmmo");
	}
	else
		Ghost ();

	rr.stagetime = sv.time;
	rr.stage = RS_STAGED;
	if (Reaction (sc) || (Is (sc, "range") && 0))
		Message ("%s / %s / %s / %i damage", rr.subject->name, sc, rr.painname, rr.damage);
	else
		Message ("Ragdoll review: %s / %s", rr.subject->name, sc);
	return true;
}

/*
=============================================================================

THE HIT

=============================================================================
*/

// what a death leaves: QuakeC's gibs, and a player's backpack
static qboolean Thrown (edict_t *e)
{
	model_t	*m;

	if (e->free || e->v.modelindex <= 0 || e->v.modelindex >= MAX_MODELS)
		return false;
	m = sv.models[(int)e->v.modelindex];
	return m && ((m->flags & EF_GIB) || !strcmp (m->name, "progs/backpack.mdl"));
}

// noted as the death makes them, and taken away when the scene is
static void NoteThrown (byte *wasfree, int before)
{
	int		i;

	for (i=svs.maxclients+1 ; i<sv.num_edicts && rr.numthrown < MAX_THROWN ; i++)
		if ((i >= before || wasfree[i]) && Thrown (EDICT_NUM (i)))
			rr.thrown[rr.numthrown++] = i;
}

/*
================
Lethal

The death: just enough for the corpse to stay whole, or past QuakeC's gib
threshold for the gib scenes, allowing for armour as T_Damage does; or the
zombie's knockdown, which it gets up from
================
*/
static void Lethal (edict_t *v)
{
	static byte	wasfree[MAX_EDICTS];
	edict_t		*player = svs.clients[0].edict;
	float		gib = rr.subject->gibhealth, deepest, shallowest, saved, left;
	int			amount, damage = 0, before = sv.num_edicts, i;
	qboolean	knock = Is (rr.scenename, "knockdown");
	vec3_t		launch;
	edict_t		*inflictor = rr.inflictor ? EDICT_NUM (rr.inflictor) : player;

	deepest = rr.gibbench ? gib - 80 : max (gib + 1, -25);
	shallowest = rr.gibbench ? gib - 20 : max (deepest, -5);
	if (knock)
		damage = v->v.health > KNOCKDOWN_DAMAGE ? KNOCKDOWN_DAMAGE : 0;
	else
		for (amount=1 ; amount<=3000 ; amount++)
		{
			saved = min (v->v.armorvalue, ceil (v->v.armortype * amount));
			left = v->v.health - ceil (amount - saved);
			if (left <= shallowest && left >= deepest)
			{
				damage = amount;
				break;
			}
		}
	if (!damage)
	{
		Fail ("no damage leaves %s between %.0f and %.0f health", rr.subject->name, deepest, shallowest);
		return;
	}
	for (i=0 ; i<before ; i++)
		wasfree[i] = EDICT_NUM (i)->free;
	Damage (v, inflictor, player, damage);
	NoteThrown (wasfree, before);

	// the stair pair the same launch either way; QuakeC gives a monster
	// none of T_Damage's kick, so the air blast gives it its flight
	if ((StairScene (rr.scenename) && !rr.gibbench) || (Is (rr.scenename, "airblast") && IsMonster ()))
	{
		if (StairScene (rr.scenename))
			VectorSet (launch, 0, -248, -68);
		else
		{
			VectorScale (airblastoffset, -1, launch);
			VectorNormalize (launch);
			VectorScale (launch, 600, launch);
		}
		VectorCopy (launch, v->v.velocity);
		Rag_DeathVelocity (rr.victim, launch);
	}
	Con_Printf ("ragreview: %s hit for %i, health now %.0f\n", rr.scenename, damage, v->v.health);

	// the rocket goes off as one does, and is gone with it: whether its
	// way still reaches the launch is what's being watched
	if (rr.inflictor && (Is (rr.scenename, "airblast") || rr.removeinflictor))
	{
		if (Is (rr.scenename, "airblast"))
		{
			MSG_WriteByte (&sv.datagram, svc_temp_entity);
			MSG_WriteByte (&sv.datagram, TE_EXPLOSION);
			for (i=0 ; i<3 ; i++)
				MSG_WriteCoord (&sv.datagram, inflictor->v.origin[i], sv.protocolflags);
		}
		FreeEdict (&rr.inflictor);
	}
}

/*
================
GroupDrop

The three bodies dropped as they stand, each its own inflictor so no hit
pushes it sideways: 7 from 5 leaves a whole corpse, given the same small
fall in place of PlayerDie's random hop
================
*/
static void GroupDrop (void)
{
	edict_t	*player = svs.clients[0].edict, *e;
	int		ents[3] = {rr.victim, rr.sides[0], rr.sides[1]}, i;
	vec3_t	fall = {0, 0, -25};

	for (i=0 ; i<3 ; i++)
	{
		if (!Alive (ents[i]))
		{
			Fail ("the three bodies' subject %i is not ready to drop", ents[i]);
			return;
		}
		e = EDICT_NUM (ents[i]);
		e->v.health = 5;
		e->v.armorvalue = e->v.armortype = 0;
		VectorClear (e->v.velocity);
		Damage (e, e, player, 7);
		VectorCopy (fall, e->v.velocity);
		Rag_DeathVelocity (ents[i], fall);
	}
}

/*
================
React

A live hit that doesn't kill, its pain held to the sequence asked for:
QuakeC's own pain function swapped for that sequence's first frame for the
one hit, and put back before the next frame
================
*/
static void React (edict_t *v)
{
	const rrreact_t	*react = Reaction (rr.scenename);
	const rrpain_t	*pain = FindPain (rr.subject, rr.painname);
	eval_t		*thpain = GetEdictFieldValue (v, "th_pain");
	dfunction_t	*f = NULL;
	func_t		original = 0;
	rrshot_t	step;
	vec3_t		center;
	float		before = v->v.health;

	if (!pain || before <= rr.damage)
	{
		Fail ("the live hit needs a pain the subject has, and more health than the hit takes");
		return;
	}
	if (pain->function)
	{
		f = ED_FindFunction (pain->function);
		if (!f || !thpain)
		{
			Fail ("cannot hold %s to %s", rr.subject->name, pain->name);
			return;
		}
		original = thpain->function;
		thpain->function = f - pr_functions;
	}
	// through the torso: a player's hull middle is at the belt, and its
	// pellets spread enough to see the wounds apart
	VectorAdd (v->v.absmin, v->v.absmax, center);
	VectorScale (center, 0.5, center);
	if (!IsMonster ())
		center[2] += 14;
	step.at = 0;
	step.pellets = rr.damage / 4;
	step.spread = IsMonster () ? 0 : 0.045;
	VectorCopy (react->from, step.from);
	rr.shooter = Shot (center, &step, v, IsMonster ());
	if (pain->function)
		thpain->function = original;
	Con_Printf ("ragreview: %s took %.0f of %i, frame %.0f%s\n", rr.subject->name, before - v->v.health, rr.damage,
		v->v.frame, pain->function && v->v.frame != pain->first ? " (not the pain asked for)" : "");
}

static void Strike (void)
{
	edict_t	*v = EDICT_NUM (rr.victim);

	if (Is (rr.scenename, "corpseblast"))
		GroupDrop ();
	else if (!Alive (rr.victim))
	{
		// something killed it first: stage it again
		Con_Printf ("ragreview: %s died before its hit; staging it again\n", rr.scenename);
		rr.requested = rr.scene;
		return;
	}
	else if (Reaction (rr.scenename))
		React (v);
	else
		Lethal (v);
	if (rr.stage == RS_OFF)
		return;
	rr.actiontime = sv.time;
	rr.stage = RS_STRUCK;
}

/*
=============================================================================

WATCHING

=============================================================================
*/

/*
================
Observe

The body, once it's there: the seat is kept from it as it moves
================
*/
static void Observe (void)
{
	ragbody_t	b;

	if (rr.stage != RS_STRUCK || !rr.victim || Reaction (rr.scenename) || Is (rr.scenename, "knockdown"))
		return;
	if (!Rag_BodyFor (rr.victim, &b) || b.live || !b.numparts)
		return;
	VectorCopy (b.center, rr.lastbody);
	if (rr.observed)
		return;
	rr.observed = true;
	VectorSubtract (rr.stagedorg, b.center, rr.camoffset);
	VectorCopy (b.center, rr.airstart);
	Con_Printf ("ragreview: %s died, %s, body at %.0f %.0f %.0f\n", rr.scenename, b.gibbed ? "gibbed" : "whole",
		b.center[0], b.center[1], b.center[2]);
}

static void Finish (qboolean cut);

static void Shoot (char *what)
{
	Cbuf_InsertText ("screenshot\n");	// ahead of whatever a script has waiting
	Con_Printf ("ragreview: screenshot of %s, %s\n", rr.scenename, what);
}

/*
================
Watch

After the hit, each server frame: the corpse's shots, the three bodies'
blast, what the scene must have shown, and its end
================
*/
static void Watch (void)
{
	ragbody_t	b;
	qboolean	have = Rag_BodyFor (rr.victim, &b);
	float		since = sv.time - rr.actiontime, seconds = SceneSeconds ();
	qboolean	cycle = rr.cycle != CY_ONE || rr.cycles;	// a scene alone shown a number of times goes on as a cycle's does
	edict_t		*v = EDICT_NUM (rr.victim);
	vec3_t		p;
	int			i, k, wanted;

	if (Reaction (rr.scenename))
	{
		if (!rr.observed && have && b.live)
		{
			rr.observed = true;
			Con_Printf ("ragreview: %s reacts to the %s, health %.0f\n", rr.subject->name, rr.scenename, v->v.health);
		}
		if (cycle && since >= seconds)
			Finish (false);
		return;
	}
	if (Is (rr.scenename, "knockdown"))
	{
		// it falls (frame 172, not solid) and gets up (before frame 162, solid again)
		if (!rr.knocked && v->v.frame == 172 && v->v.solid == SOLID_NOT)
		{
			rr.knocked = true;
			Con_Printf ("ragreview: knocked down at %.2f\n", since);
			if (rr.shots)
				Shoot ("knocked down");
		}
		if (rr.knocked && !rr.recovered && v->v.frame < 162 && v->v.solid == SOLID_SLIDEBOX)
		{
			rr.recovered = true;
			Con_Printf ("ragreview: back up at %.2f\n", since);
			if (rr.shots)
				Shoot ("back up");
		}
		if (since >= seconds)
		{
			if (!rr.recovered)
				Con_Printf ("ragreview: the zombie did not get back up\n");
			if (cycle)
				Finish (false);
		}
		return;
	}

	Observe ();
	if (!have || b.consumed || !b.numparts)
	{
		wanted = LiquidContents (rr.scenename);
		if (LiquidScene (rr.scenename) && wanted != CONTENTS_WATER && rr.entered && !rr.burned)
		{
			rr.burned = true;
			Con_Printf ("ragreview: %s took the body %.1f seconds after it died\n", rr.scenename, since);
		}
	}
	if (rr.observed && Is (rr.scenename, "airblast") && have && b.numparts && !rr.airfloor)
	{
		trace_t	tr;

		rr.airtravel = max (rr.airtravel, sqrt ((b.center[0]-rr.airstart[0])*(b.center[0]-rr.airstart[0])
			+ (b.center[1]-rr.airstart[1])*(b.center[1]-rr.airstart[1])));
		rr.airrise = max (rr.airrise, b.center[2] - rr.airstart[2]);
		Offset (b.center, 0, 0, -((b.maxs[2] - b.mins[2]) / 2 + 16), p);
		tr = Line (b.center, p);
		if (!tr.startsolid && !tr.allsolid && tr.fraction < 1 && tr.plane.normal[2] > 0.5)
		{
			rr.airfloor = true;
			Con_Printf ("ragreview: the air blast carried it %.0f along and %.0f up, down after %.2f\n",
				rr.airtravel, rr.airrise, since);
		}
	}

	// a burst body's bounds are the middle of parts flying apart: the
	// corpse's shots hold the view where it came apart, their aim still
	// following the parts
	if (rr.corpsedemo && !rr.held && have && b.gibbed)
	{
		rr.held = true;
		VectorCopy (b.center, rr.holdat);
	}
	if (rr.corpsedemo && rr.observed)
	{
		const rrshot_t	*steps = rr.postmortem ? postmortemgib : corpseshots;
		int				numsteps = rr.postmortem ? 1 : 5;

		if (rr.corpsestage < numsteps && since >= steps[rr.corpsestage].at)
			Shot (rr.lastbody, &steps[rr.corpsestage++], v, false);
	}

	if (Is (rr.scenename, "corpseblast"))
	{
		ragbody_t	side[2], mid;
		static const float	signs[2] = {-1, 1};

		if (rr.blastfired)
		{
			for (i=0 ; i<2 ; i++)
				if (Rag_BodyFor (rr.sides[i], &side[i]) && !side[i].gibbed)
					rr.sideout[i] = max (rr.sideout[i], (side[i].center[0] - rr.sidebefore[i]) * signs[i]);
		}
		else if (since >= GROUP_BLASTAT)
		{
			rrshot_t	step = {0, 0, 0, {0, 28, 8}};
			vec3_t		blastat;

			if (!Rag_BodyFor (rr.victim, &mid) || mid.gibbed || !Rag_BodyFor (rr.sides[0], &side[0]) || side[0].gibbed
				|| !Rag_BodyFor (rr.sides[1], &side[1]) || side[1].gibbed
				|| side[0].center[0] >= mid.center[0] || side[1].center[0] <= mid.center[0])
			{
				Fail ("the three bodies' blast needs a whole corpse either side of a whole one");
				return;
			}
			// the drops drift a little as they settle: the blast near the
			// middle body, halfway between the outer two
			rr.sidebefore[0] = side[0].center[0];
			rr.sidebefore[1] = side[1].center[0];
			VectorAdd (mid.center, step.from, blastat);
			blastat[0] = (side[0].center[0] + side[1].center[0]) / 2;
			VectorSubtract (blastat, mid.center, step.from);
			Con_Printf ("ragreview: the blast at %.0f %.0f %.0f, %.0f and %.0f from the outer two\n",
				blastat[0], blastat[1], blastat[2], blastat[0] - side[0].center[0], side[1].center[0] - blastat[0]);
			Shot (mid.center, &step, svs.clients[0].edict, false);
			rr.blastfired = rr.blastcaptured = true;
		}
	}

	wanted = LiquidContents (rr.scenename);
	if ((Is (rr.scenename, "water") || LiquidScene (rr.scenename)) && !rr.entered && have && b.numparts)
	{
		// a narrow pool can hold part of a body while its middle is outside
		qboolean	in = SV_PointContents (b.center) == wanted;

		for (k=0 ; k<b.numparts && !in ; k++)
			in = SV_PointContents (b.part[k]) == wanted;
		if (in)
		{
			rr.entered = true;
			Con_Printf ("ragreview: into the %s %.2f after it died\n", rr.scenename, since);
		}
	}
	if (rr.lift && !rr.liftmoved && rr.lift < sv.num_edicts && fabs (EDICT_NUM (rr.lift)->v.absmax[2] - rr.lifttop) > 4)
	{
		rr.liftmoved = true;
		Con_Printf ("ragreview: the lift moved, %.2f after the death\n", since);
	}

	if (cycle && since >= seconds)
	{
		if ((Is (rr.scenename, "water") || LiquidScene (rr.scenename)) && !rr.entered)
			Con_Printf ("ragreview: the body never went into the %s\n", rr.scenename);
		if (Is (rr.scenename, "lift") && !rr.liftmoved)
			Con_Printf ("ragreview: the lift never moved\n");
		if (Is (rr.scenename, "airblast") && (!rr.airfloor || (!rr.subject->gibonly && rr.airtravel < 400)))
			Con_Printf ("ragreview: the air blast fell short: %.0f along%s\n", rr.airtravel, rr.airfloor ? "" : ", never down");
		if (rr.postmortem && !rr.held)
			Con_Printf ("ragreview: the blast after death did not gib the body\n");
		Finish (false);
	}
}

/*
================
Finish

The scene over, shown through or cut short, and the next one chosen
================
*/
static void Finish (qboolean cut)
{
	qboolean	group = Is (rr.scenename, "corpseblast");
	ragbody_t	b;
	int			i;

	if (cut)
		rr.skipped = true;
	for (i=0 ; i<rr.numthrown ; i++)
		if (Thrown (EDICT_NUM (rr.thrown[i])))
			ED_Free (EDICT_NUM (rr.thrown[i]));
	rr.numthrown = 0;
	if (group)
	{
		if (!cut && rr.blastcaptured)
		{
			float	least = 6 * min (cl_corpseblastpush.value, 1);
			qboolean	burst = Rag_BodyFor (rr.victim, &b) && b.gibbed;

			Con_Printf ("ragreview: the blast %s the middle body, the outer two out %.1f and %.1f%s\n",
				burst ? "burst" : "did not burst", rr.sideout[0], rr.sideout[1],
				rr.sideout[0] < least || rr.sideout[1] < least ? " (short)" : "");
		}
		for (i=0 ; i<2 ; i++)
		{
			if (!rr.sides[i])
				continue;
			if (IsMonster ())
			{
				Rag_ClearFor (rr.sides[i]);
				FreeEdict (&rr.sides[i]);
			}
			else
				DropSlot (rr.sides[i]);
			rr.sides[i] = 0;
		}
	}
	if (rr.victim && IsMonster ())
	{
		Rag_ClearFor (rr.victim);
		FreeEdict (&rr.victim);
	}
	else if (rr.victim && (cut || StairScene (rr.scenename) || group || SurfaceScene (rr.scenename)))
		Rag_ClearFor (rr.victim);
	if (rr.nextsubject)
	{
		if (!IsMonster () && rr.nextsubject->classname)
			DropSlot (SUBJECT_SLOT);
		rr.subject = rr.nextsubject;
		rr.nextsubject = NULL;
	}
	FreeEdict (&rr.inflictor);
	FreeEdict (&rr.shooter);
	if (!cut)
		Con_Printf ("ragreview: %s shown, %.1f seconds after the hit\n", rr.scenename, sv.time - rr.actiontime);

	if (rr.requested >= 0 && rr.requested < rr.numscenes)
		rr.scene = rr.requested;
	else if (rr.cycle != CY_ONE)
	{
		rr.scene = (rr.scene + 1) % rr.numscenes;
		if (rr.scene == rr.start)
		{
			if (!rr.skipped)
			{
				rr.done++;
				Con_Printf ("ragreview: cycle %i shown through\n", rr.done);
				if (rr.cycles && rr.done >= rr.cycles)
				{
					rr.requested = -1;
					rr.skip = false;
					Stop ();
					return;
				}
			}
			rr.skipped = false;
		}
	}
	else if (rr.cycles && !cut)
	{
		rr.done++;
		Con_Printf ("ragreview: %s shown %i of %i times\n", rr.scenename, rr.done, rr.cycles);
		if (rr.done >= rr.cycles)
		{
			rr.requested = -1;
			rr.skip = false;
			Stop ();
			return;
		}
	}
	rr.requested = -1;
	rr.skip = false;
	ClearScene ();
	rr.stage = RS_WAIT;
}

/*
=============================================================================

THE WATCHER

=============================================================================
*/

// the watcher as the camera's eyes: nothing of them shows, nothing touches
// them, and the server sends what's around the camera
static void Ghost (void)
{
	edict_t	*e = svs.clients[0].edict;
	vec3_t	eye;

	SV_Ghost (e);
	if (!rr.placed)
		return;
	VectorCopy (rr.freecam ? rr.freeorg : rr.camorg, eye);
	VectorSubtract (eye, e->v.view_ofs, e->v.origin);
	VectorClear (e->v.velocity);
	SV_LinkEdict (e, false);
}

static void Load (char *map)
{
	char	text[256];

	SavePose ();
	if (sv.active && svs.maxclients >= REVIEW_SLOTS)
		snprintf (text, sizeof(text), "map %s\n", map);
	else
		snprintf (text, sizeof(text), "disconnect\nmaxplayers %i\nmap %s\n", REVIEW_SLOTS, map);
	Cvar_Set ("deathmatch", "1");
	Cvar_Set ("coop", "0");
	Cbuf_InsertText (text);		// before what a script goes on to do, as exec's
	rr.stage = RS_LOAD;
	Con_Printf ("ragreview: %s next, on %s\n", rr.scenename, map);
}

/*
================
RagRev_MapLoading

As the server loads a map for the review (SV_SpawnServer): every
subject's spawn function run once and its monster taken away again, which
precaches it, with the rocket the hits come from
================
*/
void RagRev_MapLoading (void)
{
	edict_t	*e;
	int		i;

	if (rr.stage == RS_OFF)
		return;
	PrecacheModel ("progs/missile.mdl");
	for (i=0 ; i<NUM_SUBJECTS ; i++)
		if (subjects[i].classname)
		{
			e = SpawnMonster (&subjects[i]);
			if (e)
				ED_Free (e);
			else
				Con_Printf ("ragreview: no %s in this game's QuakeC\n", subjects[i].classname);
		}
	Q_strncpy (rr.mapname, sv.name, sizeof(rr.mapname) - 1);
	rr.frames = 0;
	rr.humanset = rr.sharedset = false;
	rr.placed = rr.rangeplaced = false;
	ClearScene ();
	rr.stage = RS_WAIT;
}

/*
================
RagRev_BeforePhysics

The watcher as a ghost while QuakeC runs, and its buttons not its own:
the review's keys have them (the range's shooter keeps theirs)
================
*/
void RagRev_BeforePhysics (void)
{
	edict_t	*e;

	if (rr.stage == RS_OFF || rr.stage == RS_LOAD || !sv.active || !svs.clients[0].active)
		return;
	e = svs.clients[0].edict;
	if (IsRange ())
		return;
	e->v.button0 = e->v.button1 = e->v.button2 = 0;
	e->v.impulse = 0;
	if (rr.placed)
		SV_Ghost (e);
}

/*
================
SwitchGroup

Tab's group, from its first scene, as the group would start: the liquid
drops from the liquid where the review is, the rest on DM3, whose places
they name
================
*/
static void SwitchGroup (void)
{
	int		g = NextGroup (rr.groupstep), i;
	char	*first = NULL;

	rr.groupstep = 0;
	rr.requested = -1;		// a scene key's, from the old group's list
	rr.skip = false;
	if (IsRange ())
		Cbuf_AddText ("-attack\n");		// the shooter's, if held
	UseCycle (groups[g].cycle);
	if (rr.secondsset)
		rr.seconds = rr.askedseconds;
	else
		rr.seconds = rr.cycle == CY_SURFACES ? 20 : rr.cycle == CY_GIBLIQUIDS ? 12 : rr.corpse ? 9 : 5;
	if (rr.cycle == CY_SURFACES || rr.cycle == CY_GIBLIQUIDS)
		first = SurfaceSceneFor (rr.mapname);
	if (rr.cycle == CY_FULL && rr.subject->gibonly)
		first = "corpseblast";		// its knockdown
	if (rr.cycle == CY_FULL && rr.subject->underwater)
		first = "water";
	rr.scene = 0;
	for (i=0 ; first && i<rr.numscenes ; i++)
		if (Is (first, rr.scenes[i]))
			rr.scene = i;
	rr.start = rr.scene;
	rr.done = 0;
	rr.skipped = false;
	rr.menu = false;
	rr.rangeplaced = false;
	Q_strncpy (rr.scenename, SceneAt (rr.scene), sizeof(rr.scenename) - 1);
	Q_strncpy (rr.groupmap, "dm3", sizeof(rr.groupmap) - 1);
	Message ("Ragdoll review: %s", groups[g].title);
	Con_Printf ("ragreview: %s, from %s\n", groups[g].title, rr.scenename);
}

/*
================
RagRev_ServerFrame

After QuakeC's frame, before it's sent (Host_ServerFrame): the scene staged,
struck and watched, so what its hits make reaches the client in this
frame's message
================
*/
void RagRev_ServerFrame (void)
{
	edict_t		*player, *v;
	char		*map;
	float		angles[3] = {0, 0, 0};
	int			i;

	if (rr.stage == RS_OFF || rr.stage == RS_LOAD || !sv.active)
		return;
	if (!svs.clients[0].active || !svs.clients[0].spawned || cls.signon != SIGNONS)
		return;		// the watcher isn't in yet
	if (++rr.frames < 10)
		return;
	player = svs.clients[0].edict;

	// asked for: another scene, the next, this one again, another subject
	// or another group
	if ((rr.stage == RS_STAGED || rr.stage == RS_STRUCK) && (rr.requested >= 0 || rr.skip || rr.groupstep))
		Finish (true);
	if (rr.stage == RS_OFF)
		return;
	if (rr.stage == RS_WAIT && rr.groupstep)
		SwitchGroup ();

	if (rr.stage == RS_WAIT)
	{
		if (rr.cycle != CY_ONE)
			Q_strncpy (rr.scenename, SceneAt (rr.scene), sizeof(rr.scenename) - 1);
		map = MapCycle () ? SceneMap (rr.scenename) : rr.groupmap[0] ? rr.groupmap : NULL;
		if (map && !Is (map, rr.mapname))
		{
			Load (map);
			return;
		}
		if (!Stage ())
			return;
	}

	if (rr.stage == RS_STAGED)
	{
		v = EDICT_NUM (rr.victim);
		// a staged player holds the scene's weapon until the hit, and faces its way
		if (!IsMonster ())
		{
			HoldWeapon (v, rr.weapon ? rr.weapon : SceneWeapon (rr.scenename));
			angles[YAW] = rr.yaw;
			BotSV_StageCommand (rr.victim, angles, 0, 0, 0, 0, 0, 0);
			for (i=0 ; i<2 ; i++)
				if (rr.sides[i])
				{
					HoldWeapon (EDICT_NUM (rr.sides[i]), rr.weapon ? rr.weapon : FindWeapon (sideweapons[i]));
					BotSV_StageCommand (rr.sides[i], angles, 0, 0, 0, 0, 0, 0);
				}
		}
		// the land scenes show the living subject for a while; the air and
		// the liquids strike before it falls, drowns or burns
		if (!IsRange () && sv.time - rr.stagetime >= (Is (rr.scenename, "corpseblast") || Is (rr.scenename, "airblast")
			|| Is (rr.scenename, "water") || LiquidScene (rr.scenename) ? 0.08 : 2.0))
			Strike ();
	}
	else if (rr.stage == RS_STRUCK)
	{
		if (!IsMonster ())
		{
			angles[YAW] = rr.yaw;
			BotSV_StageCommand (rr.victim, angles, 0, 0, 0, 0, 0, 0);
		}
		Watch ();
	}
	if (rr.stage == RS_OFF)
		return;

	if (IsRange ())
	{
		player->v.movetype = MOVETYPE_NOCLIP;
		player->v.solid = SOLID_NOT;
		player->v.takedamage = DAMAGE_NO;
		player->v.flags = (int)player->v.flags | FL_NOTARGET;
	}
	else
		Ghost ();
}

/*
=============================================================================

THE CAMERA

=============================================================================
*/

/*
================
Follow

The scene's seat kept from the body as it moves, where the way there is
clear: never through a wall, and with room to see it from.  A pillar in
the way takes the camera round it, the least jump first.  The stairs and
the pool hold their seat and turn to follow; the stairs only once the
body drops low in the picture.
================
*/
static void Follow (void)
{
	static vec3_t	diag[8] = {{1,0,0}, {-1,0,0}, {0,1,0}, {0,-1,0}, {0.707,0.707,0}, {0.707,-0.707,0},
		{-0.707,0.707,0}, {-0.707,-0.707,0}};
	vec3_t		focus, desired, sight, preferred, cand, d, look;
	qboolean	stairs = StairScene (rr.scenename), move, clear;
	ragbody_t	b;
	trace_t		tr;
	float		best = 1e18, dist, rate;
	int			i;

	if (!rr.observed || Reaction (rr.scenename) || Is (rr.scenename, "corpseblast"))
		return;		// a live hit has no body to follow: its seat holds
	VectorCopy (rr.held ? rr.holdat : rr.lastbody, focus);
	VectorAdd (focus, rr.camoffset, desired);
	move = !Is (rr.scenename, "water") && !stairs && !(SurfaceScene (rr.scenename) && rr.lowview);
	Offset (focus, 0, 0, 16, sight);
	tr = Line (sight, desired);
	VectorCopy (desired, preferred);
	VectorSubtract (tr.endpos, sight, d);
	clear = !tr.startsolid && !tr.allsolid && (tr.fraction >= 1 || Length (d) >= 100);
	if (clear && tr.fraction < 1)
		VectorMA (tr.endpos, 2, tr.plane.normal, preferred);
	if (move && clear)
		clear = Clear (rr.camorg, preferred);
	if (move && clear)
		VectorCopy (preferred, rr.camorg);
	else if (move && !tr.startsolid && !tr.allsolid)
	{
		for (i=0 ; i<8 ; i++)
		{
			VectorMA (focus, 150, diag[i], cand);
			cand[2] += 55;
			if (!Clear (sight, cand) || !Clear (rr.camorg, cand))
				continue;
			VectorSubtract (cand, rr.camorg, d);
			dist = DotProduct (d, d);
			if (dist < best)
			{
				best = dist;
				VectorCopy (cand, preferred);
			}
		}
		if (best < 1e18)
			VectorCopy (preferred, rr.camorg);
	}
	VectorSubtract (focus, rr.camorg, d);
	if (DotProduct (d, d) <= 1)
		return;
	LookAt (rr.camorg, focus, look);
	if (!stairs)
	{
		VectorCopy (look, rr.camangles);
		return;
	}
	if (look[PITCH] > rr.camangles[PITCH] + 14 && !(Rag_BodyFor (rr.victim, &b) && b.gibbed))
	{
		look[PITCH] -= 8;
		rate = Clampf (host_frametime * 7, 0, 1);
		rr.camangles[PITCH] += AngleDelta (rr.camangles[PITCH], look[PITCH]) * rate;
		rr.camangles[YAW] += AngleDelta (rr.camangles[YAW], look[YAW]) * rate;
	}
}

// flown with the movement keys and the mouse, by real time so it flies
// while everything is held still
static void Fly (void)
{
	vec3_t	ahead, right, up;
	float	dt = realtime - rr.lastfly, speed = keydown[K_SHIFT] ? cl_movespeedkey.value : 1;
	float	forward, side, rise;

	rr.lastfly = realtime;
	dt = Clampf (dt, 0, 0.05);
	if (key_dest != key_game)
		return;
	forward = (keydown['w'] - keydown['s']) * cl_forwardspeed.value * speed;
	side = (keydown['d'] - keydown['a']) * cl_sidespeed.value * speed;
	rise = (keydown['e'] - keydown['q']) * cl_upspeed.value * speed;
	AngleVectors (cl.viewangles, ahead, right, up);
	VectorMA (rr.freeorg, forward * dt, ahead, rr.freeorg);
	VectorMA (rr.freeorg, side * dt, right, rr.freeorg);
	rr.freeorg[2] += rise * dt;
}

/*
================
Shots

Screenshots at a scene's moments: the living subject before the hit, just
after it, and once the body lies still; or a run of them after the death
================
*/
static void Shots (void)
{
	float	since = sv.time - rr.actiontime;
	qboolean	react = Reaction (rr.scenename) != NULL;

	if (!rr.shots && !rr.sequence)
		return;
	if (rr.shots && !rr.preshot && rr.stage == RS_STAGED
		&& sv.time - rr.stagetime >= (Is (rr.scenename, "water") || LiquidScene (rr.scenename) ? 0.01 : 1.3))
	{
		rr.preshot = true;
		Shoot ("before the hit");
	}
	if (rr.stage != RS_STRUCK)
		return;
	if (react)
	{
		if (rr.shots && !rr.postshot && since >= (IsMonster () ? 0.08 : 0.15))
		{
			rr.postshot = true;
			Shoot ("the reaction");
		}
		if (rr.shots && !IsMonster () && !rr.settledshot && since >= 0.8)
		{
			rr.settledshot = true;
			Shoot ("the wounds");
		}
		return;
	}
	if (rr.sequence && rr.sequenceframe <= 10 && since >= rr.sequenceframe * rr.sequence)
	{
		char	what[32];

		snprintf (what, sizeof(what), "frame %i at %.2f", rr.sequenceframe, since);
		Shoot (what);
		rr.sequenceframe++;
	}
	if (rr.shots && !rr.sequence && !rr.postshot && since >= 0.3)
	{
		rr.postshot = true;
		Shoot ("just after the hit");
	}
	if (rr.shots && !rr.sequence && !rr.settledshot && since >= (rr.corpsedemo ? CORPSE_END : 2.5))
	{
		rr.settledshot = true;
		Shoot ("settled");
	}
}

/*
================
RagRev_View

The scene's seat, or the one flown, in place of the watcher's own view
(V_RenderView)
================
*/
void RagRev_View (void)
{
	if (rr.stage == RS_OFF || IsRange () || !rr.placed || !sv.active || cls.signon != SIGNONS)
		return;
	if (key_dest == key_game && !con_forcedup)
		scr_con_current = 0;	// the console a map's load leaves down, out of the picture
	Observe ();
	if (rr.freecam)
		Fly ();
	else if (!v_frozen)
		Follow ();
	VectorCopy (rr.freecam ? rr.freeorg : rr.camorg, r_refdef.vieworg);
	VectorCopy (rr.freecam ? cl.viewangles : rr.camangles, r_refdef.viewangles);
	r_refdef.fov_x = rr.fov;
	r_refdef.fov_y = CalcFov (rr.fov, r_refdef.vrect.width, r_refdef.vrect.height);
	if (!v_frozen)
		Shots ();
}

/*
================
RagRev_HidesHud

The review's camera has the whole screen, with nothing over it; the
range is played, and keeps its status bar
================
*/
qboolean RagRev_HidesHud (void)
{
	return rr.stage != RS_OFF && rr.placed && !IsRange () && sv.active;
}

// running: the console's lines are kept off its pictures
qboolean RagRev_Running (void)
{
	return rr.stage != RS_OFF;
}

/*
================
RagRev_Move

The range's shooter flies with the review's keys, whatever they're bound
to (CL_SendCmd)
================
*/
void RagRev_Move (usercmd_t *cmd)
{
	float	speed = keydown[K_SHIFT] ? cl_movespeedkey.value : 1;

	if (!IsRange () || key_dest != key_game)
		return;
	cmd->forwardmove += (keydown['w'] - keydown['s']) * cl_forwardspeed.value * speed;
	cmd->sidemove += (keydown['d'] - keydown['a']) * cl_sidespeed.value * speed;
	cmd->upmove += (keydown['e'] - keydown['q']) * cl_upspeed.value * speed;
}

/*
=============================================================================

THE KEYS

=============================================================================
*/

static void Pause (qboolean on)
{
	if (on == v_frozen)
		return;
	v_frozen = on;
	rr.lastfly = realtime;
	Con_Printf ("ragreview: %s\n", on ? "paused" : "going on");
}

static void Repeat (void)
{
	if (rr.stage == RS_STAGED || rr.stage == RS_STRUCK)
		if (rr.requested < 0)
			rr.requested = rr.scene;
}

static void ChangeSubject (int dir)
{
	const rrsubject_t	*next;

	if (rr.stage != RS_STAGED && rr.stage != RS_STRUCK)
		return;
	if (rr.cycle == CY_ONE && Is (rr.scenename, "knockdown"))
		return;
	next = CycleSubject (rr.nextsubject ? rr.nextsubject : rr.subject, dir,
		rr.cycle == CY_FULL || !Is (rr.scenename, "corpseblast"));
	if (next == rr.subject && !rr.nextsubject)
		return;
	rr.nextsubject = next;
	Con_Printf ("ragreview: subject %s\n", next->name);
	Repeat ();
}

static void SetHealth (float health)
{
	edict_t	*v;

	if (!rr.victim || !Alive (rr.victim))
		return;
	v = EDICT_NUM (rr.victim);
	v->v.health = health;
}

/*
================
RagRev_Key

The keys the review has while it runs, down and up; true for those it
takes (Key_Event)
================
*/
qboolean RagRev_Key (int key, qboolean down)
{
	qboolean	range = IsRange (), cycle;
	int			i;

	if (rr.stage == RS_OFF || key_dest != key_game)
		return false;
	cycle = rr.cycle != CY_ONE;
	// the movement keys fly the camera or the range's shooter
	if (key == 'w' || key == 'a' || key == 's' || key == 'd' || key == 'q' || key == 'e')
		return true;
	if (range && key == K_MOUSE1)
	{
		Cbuf_AddText (down ? "+attack\n" : "-attack\n");
		return true;
	}
	if (!down)
		return key == K_ESCAPE || key == K_TAB || key == K_ENTER || key == K_MOUSE1 || key == K_MOUSE2 || key == K_MWHEELUP
			|| key == K_MWHEELDOWN || key == K_SPACE || key == 'n' || key == 'm' || key == 'p' || key == 'f'
			|| key == 'r' || key == 'g' || key == '[' || key == ']' || strchr (scenekeys, key);

	if (key == K_ESCAPE)
	{
		Stop ();
		return true;
	}
	if (key == K_MWHEELUP || key == K_MWHEELDOWN)
	{
		Pause (false);
		ChangeSubject (key == K_MWHEELUP ? 1 : -1);
		return true;
	}
	if (key == K_TAB)
	{
		// the next group, Shift the one before, where this scene ends
		Pause (false);
		rr.groupstep = keydown[K_SHIFT] ? -1 : 1;
		Message ("Ragdoll review: %s next", groups[NextGroup (rr.groupstep)].title);
		return true;
	}
	if (range)
	{
		if (key == K_ENTER || key == 'r')
		{
			Repeat ();
			return true;
		}
		if (key == '[' || key == ']')
		{
			rr.rangehealth = (int)Clampf (rr.rangehealth + (key == ']' ? 10 : -10), 1, 999);
			SetHealth (rr.rangehealth);
			return true;
		}
		if (key == 'g')
		{
			SetHealth (1);
			return true;
		}
		if (key >= '1' && key <= '8')
		{
			Cbuf_AddText (va ("impulse %c\n", key));
			return true;
		}
		return false;
	}
	if (key == K_ENTER || key == K_MOUSE1)
	{
		Pause (false);
		rr.menu = false;
		Repeat ();
		return true;
	}
	if (key == 'p')
	{
		Pause (!v_frozen);
		return true;
	}
	if (key == 'f')
	{
		rr.freecam = !rr.freecam;
		if (rr.freecam)
		{
			VectorCopy (rr.camorg, rr.freeorg);
			VectorCopy (rr.camangles, cl.viewangles);
			rr.lastfly = realtime;
		}
		else
		{
			VectorCopy (rr.stagedorg, rr.camorg);
			VectorCopy (rr.stagedangles, rr.camangles);
			if (rr.observed)
				VectorSubtract (rr.stagedorg, rr.held ? rr.holdat : rr.lastbody, rr.camoffset);
		}
		rr.fov = rr.stagedfov;
		Message (rr.freecam ? "Free camera" : "Scene camera");
		Con_Printf ("ragreview: %s camera\n", rr.freecam ? "free" : "scene");
		return true;
	}
	if (key == K_MOUSE2)
		Pause (false);
	if (!cycle)
		return key == K_MOUSE2 || key == K_SPACE || key == 'n' || key == 'm' || strchr (scenekeys, key);
	if (key == K_SPACE || key == 'n' || key == K_MOUSE2)
	{
		// the rest of a scene given up: cut short, it's neither judged nor counted
		if (!rr.skip && (rr.stage == RS_STAGED || rr.stage == RS_STRUCK))
		{
			rr.menu = false;
			rr.skip = true;
			Message ("Ragdoll review: next");
			Con_Printf ("ragreview: %s cut short\n", rr.scenename);
		}
		return true;
	}
	if (key == 'm')
	{
		rr.menu = !rr.menu;
		return true;
	}
	for (i=0 ; i<rr.numscenes ; i++)
		if (key == scenekeys[i])
		{
			rr.menu = false;
			rr.requested = i;
			Message ("Ragdoll review: %s next", SceneAt (i));
			return true;
		}
	return strchr (scenekeys, key) != NULL;
}

/*
=============================================================================

ON THE SCREEN

=============================================================================
*/

static void DrawLine (int x, int y, char *text, qboolean bright)
{
	char	line[128];
	int		i;

	for (i=0 ; text[i] && i<sizeof(line)-1 ; i++)
		line[i] = bright ? text[i] | 128 : text[i];
	line[i] = 0;
	Draw_String (x, y, line);
}

/*
================
RagRev_Draw

What the review says over its picture: the scene and subject as each
begins, the camera's mode, the menu of scenes, and the range's line
================
*/
void RagRev_Draw (void)
{
	char	text[160];
	int		i, y = 8, active = -1;
	char	*title;
	edict_t	*v;

	if (rr.stage == RS_OFF || !sv.active)
		return;
	if (IsRange () && rr.victim && rr.victim < sv.num_edicts)
	{
		v = EDICT_NUM (rr.victim);
		snprintf (text, sizeof(text), "%s   %s   Setup %i HP   [ / ] change health   G set 1 HP   R reset   Wheel select",
			rr.subject->name, v->v.health > 0 ? va ("%.0f HP", v->v.health) : "down", rr.rangehealth);
		DrawLine (8, y, text, false);
		y += 10;
		if (!crosshair.value)
			Draw_Character (scr_vrect.x + scr_vrect.width/2, scr_vrect.y + scr_vrect.height/2, '+');
	}
	for (i=0 ; i<MAX_MESSAGES ; i++)
		if (rr.messages[i].until > realtime)
		{
			DrawLine (8, y, rr.messages[i].text, false);
			y += 10;
		}
	if (!rr.menu || rr.cycle == CY_ONE)
		return;
	title = GroupTitle ();
	y += 6;
	DrawLine (8, y, title, true);
	y += 12;
	for (i=0 ; i<rr.numscenes ; i++)
	{
		if (Is (rr.scenename, SceneAt (i)))
			active = i;
		snprintf (text, sizeof(text), "%c. %s", scenekeys[i], Label (SceneAt (i)));
		DrawLine (16, y, text, i == active);
		y += 10;
	}
	snprintf (text, sizeof(text), "Tab. %s", groups[NextGroup (1)].title);
	DrawLine (16, y + 4, text, false);
}

/*
=============================================================================

STARTING AND STOPPING

=============================================================================
*/

// the settings the review changes, put back as they were after
static char	*savednames[6] = {"deathmatch", "coop", "teamplay", "fraglimit", "timelimit", "cl_corpseblastpush"};

static void Stop (void)
{
	edict_t	*e;
	int		i;

	if (rr.stage == RS_OFF)
		return;
	if (sv.active)
	{
		for (i=0 ; i<2 ; i++)
			if (rr.sides[i] && IsMonster ())
			{
				Rag_ClearFor (rr.sides[i]);
				FreeEdict (&rr.sides[i]);
			}
		if (rr.victim && IsMonster ())
		{
			Rag_ClearFor (rr.victim);
			FreeEdict (&rr.victim);
		}
		for (i=2 ; i<=svs.maxclients ; i++)
			DropSlot (i);
		FreeEdict (&rr.inflictor);
		FreeEdict (&rr.shooter);
		// the watcher back in the game, as a respawn puts a player
		if (svs.clients[0].active && svs.clients[0].spawned && rr.placed)
		{
			e = svs.clients[0].edict;
			pr_global_struct->time = sv.time;
			pr_global_struct->self = EDICT_TO_PROG (e);
			PR_ExecuteProgram (pr_global_struct->SetNewParms);
			pr_global_struct->self = EDICT_TO_PROG (e);
			PR_ExecuteProgram (pr_global_struct->PutClientInServer);
		}
		if (IsRange ())
			Cbuf_AddText ("-attack\n");
	}
	for (i=0 ; i<6 ; i++)
		if (i < 5 || rr.push >= 0)
			Cvar_Set (savednames[i], rr.saved[i]);
	v_frozen = false;
	rr.stage = RS_OFF;
	rr.menu = false;
	vid.recalc_refdef = true;
	Con_Printf ("Ragdoll review ended\n");
	if (rr.quitafter)
	{
		CL_Disconnect ();
		Host_ShutdownServer (false);
		Sys_Quit ();
	}
}

static void Usage (void)
{
	Con_Printf ("cl_ragreview <scene or group> [subject <name>] [start <scene>] [free] [seconds <5-30>]\n"
		"  [gib] [lowview] [corpse] [weapon <name>] [pain <pain1|painb|painc>] [damage <4|12|24>]\n"
		"  [health <1-999>] [push <0-2>] [removeinflictor] [map <name>] [cycles <n>] [shots]\n"
		"  [sequence [seconds]] [quit]\n"
		"cl_ragreview stop\n"
		"groups: all hits surfaces gibliquids reactions range\n"
		"scenes: stairs stairsback gibstairs wall gibwall airblast drop corpseblast water lift\n"
		"  slime lava surfacewater surfaceslime surfacelava knockdown\n"
		"  hitfront hitside hitground hitabove hitdiagonal reactfront reactback reactleft reactright\n"
		"subjects: player soldier dog enforcer ogre knight death-knight scrag zombie fiend shambler vore rotfish\n");
}

/*
================
RagRev_Review_f

cl_ragreview [scene or group] [options]: see Usage.  The groups: "all",
the land, air and liquid scenes in turn (the liquids each on its own map);
"hits", one floor struck from five sides; "surfaces" and "gibliquids",
the liquid drops alone, whole and gibbed; "reactions", a live hit from
four sides; "range", the subject stood for you to shoot.  Any scene alone
shows it until Enter shows it again, or with cycles, goes on to show it
again by itself that many times and then ends.
================
*/
static void RagRev_Review_f (void)
{
	char		*ask, *arg, *startscene = NULL, *map = NULL;
	const rrsubject_t	*subject = &subjects[0];
	const rrweapon_t	*weapon = NULL;
	qboolean	painset = false, damageset = false, healthset = false, secondsset = false;
	float		seconds = 5, push = -1, sequence = 0;
	int			damage = 12, health = 100, cycles = 0, i;
	char		pain[16] = "pain1";
	qboolean	freecam = false, gib = false, lowview = false, corpse = false, removeinflictor = false;
	qboolean	shots = false, quitafter = false, reactreview;

	if (Cmd_Argc () < 2)
	{
		Usage ();
		return;
	}
	ask = Cmd_Argv (1);
	if (Is (ask, "stop"))
	{
		Stop ();
		return;
	}
	if (cls.state == ca_dedicated)
	{
		Con_Printf ("cl_ragreview: not on a dedicated server\n");
		return;
	}
	if (!ENHANCED (cl_ragdolls))
	{
		Con_Printf ("cl_ragreview: the review watches ragdolls: needs cl_ragdolls 1 (and r_enhanced 1)\n");
		return;
	}
	if (Bot_MatchActive ())
	{
		Con_Printf ("cl_ragreview: not during a botmatch\n");
		return;
	}
	if (!Is (ask, "all") && !Is (ask, "hits") && !Is (ask, "surfaces") && !Is (ask, "gibliquids")
		&& !Is (ask, "reactions") && !KnownScene (ask))
	{
		Con_Printf ("cl_ragreview: no scene or group \"%s\"\n", ask);
		Usage ();
		return;
	}
	for (i=2 ; i<Cmd_Argc () ; i++)
	{
		arg = Cmd_Argv (i);
		if (Is (arg, "subject") && i+1 < Cmd_Argc ())
		{
			subject = FindSubject (Cmd_Argv (++i));
			if (!subject)
			{
				Con_Printf ("cl_ragreview: no subject \"%s\"\n", Cmd_Argv (i));
				return;
			}
		}
		else if (Is (arg, "start") && i+1 < Cmd_Argc ())
			startscene = Cmd_Argv (++i);
		else if (Is (arg, "free"))
			freecam = true;
		else if (Is (arg, "seconds") && i+1 < Cmd_Argc ())
		{
			seconds = Q_atof (Cmd_Argv (++i));
			secondsset = true;
		}
		else if (Is (arg, "gib"))
			gib = true;
		else if (Is (arg, "lowview"))
			lowview = true;
		else if (Is (arg, "corpse"))
			corpse = true;
		else if (Is (arg, "weapon") && i+1 < Cmd_Argc ())
		{
			weapon = FindWeapon (Cmd_Argv (++i));
			if (!weapon)
			{
				Con_Printf ("cl_ragreview: the weapon is one of shotgun supershotgun nailgun supernailgun grenade rocket lightning axe hammer\n");
				return;
			}
		}
		else if (Is (arg, "pain") && i+1 < Cmd_Argc ())
		{
			Q_strncpy (pain, Cmd_Argv (++i), sizeof(pain) - 1);
			painset = true;
		}
		else if (Is (arg, "damage") && i+1 < Cmd_Argc ())
		{
			damage = Q_atoi (Cmd_Argv (++i));
			damageset = true;
		}
		else if (Is (arg, "health") && i+1 < Cmd_Argc ())
		{
			health = Q_atoi (Cmd_Argv (++i));
			healthset = true;
		}
		else if (Is (arg, "push") && i+1 < Cmd_Argc ())
			push = Q_atof (Cmd_Argv (++i));
		else if (Is (arg, "removeinflictor"))
			removeinflictor = true;
		else if (Is (arg, "map") && i+1 < Cmd_Argc ())
			map = Cmd_Argv (++i);
		else if (Is (arg, "cycles") && i+1 < Cmd_Argc ())
			cycles = Q_atoi (Cmd_Argv (++i));
		else if (Is (arg, "shots"))
			shots = true;
		else if (Is (arg, "sequence"))
		{
			sequence = 0.2;
			if (i+1 < Cmd_Argc () && Q_atof (Cmd_Argv (i+1)) > 0)
				sequence = Clampf (Q_atof (Cmd_Argv (++i)), 0.05, 4);
		}
		else if (Is (arg, "quit"))
			quitafter = true;
		else
		{
			Con_Printf ("cl_ragreview: what is \"%s\"?\n", arg);
			Usage ();
			return;
		}
	}

	// what goes with what, as the scenes need
	reactreview = Is (ask, "reactions") || Reaction (ask);
	if (startscene && !Is (ask, "all"))
		return Con_Printf ("cl_ragreview: start is for the all cycle\n"), (void)0;
	if (startscene)
	{
		for (i=0 ; i<12 && !Is (startscene, fullscenes[i]) ; i++)
			;
		if (i == 12 && !Is (startscene, "knockdown"))
			return Con_Printf ("cl_ragreview: %s is not in the all cycle\n", startscene), (void)0;
	}
	if ((Is (ask, "knockdown") || (startscene && Is (startscene, "knockdown"))) && !subject->gibonly)
		return Con_Printf ("cl_ragreview: the knockdown is the zombie's\n"), (void)0;
	if (subject->gibonly && Is (ask, "corpseblast"))
		return Con_Printf ("cl_ragreview: the three bodies need subjects that leave whole corpses\n"), (void)0;
	if (weapon && subject->classname)
		return Con_Printf ("cl_ragreview: weapon is for the player\n"), (void)0;
	if (healthset && !Is (ask, "range"))
		return Con_Printf ("cl_ragreview: health is for the range\n"), (void)0;
	if ((painset || damageset) && !reactreview)
		return Con_Printf ("cl_ragreview: pain and damage are for the live hits\n"), (void)0;
	if (reactreview && !FindPain (subject, pain))
		return Con_Printf ("cl_ragreview: %s has no %s for the live hits\n", subject->name, pain), (void)0;
	if (damage != 4 && damage != 12 && damage != 24)
		return Con_Printf ("cl_ragreview: damage is 4, 12 or 24\n"), (void)0;
	if (health < 1 || health > 999)
		return Con_Printf ("cl_ragreview: health is 1 to 999\n"), (void)0;
	if (secondsset && (seconds < 5 || seconds > 30))
		return Con_Printf ("cl_ragreview: seconds is 5 to 30\n"), (void)0;
	if (push >= 0 && push > 2)
		return Con_Printf ("cl_ragreview: push is 0 to 2\n"), (void)0;

	Stop ();
	memset (&rr, 0, sizeof(rr));
	Q_strncpy (rr.ask, ask, sizeof(rr.ask) - 1);
	rr.subject = subject;
	rr.weapon = weapon;
	Q_strncpy (rr.painname, pain, sizeof(rr.painname) - 1);
	rr.damage = damage;
	rr.rangehealth = health;
	rr.freecam = freecam && !Is (ask, "range");
	rr.gib = gib;
	rr.lowview = lowview;
	rr.corpse = corpse;
	rr.removeinflictor = removeinflictor;
	rr.shots = shots;
	rr.sequence = sequence;
	rr.cycles = cycles;
	rr.quitafter = quitafter;
	rr.requested = -1;
	rr.push = push;

	// a liquid takes its time with a body: lava about six seconds, slime
	// about fifteen, and watching that is the scene; a cycle holds every
	// scene as long as the longest
	if (corpse && !secondsset)
		seconds = 9;
	if (!secondsset && (Is (ask, "surfaces") || Is (ask, "gibliquids") || SurfaceScene (ask)))
		seconds = Is (ask, "gibliquids") ? 12 : (Is (ask, "surfaces") || EndsWith (ask, "slime")) ? 20 : 12;
	rr.seconds = seconds;
	rr.askedseconds = seconds;
	rr.secondsset = secondsset;

	UseCycle (Is (ask, "all") ? CY_FULL : Is (ask, "hits") ? CY_HITS : Is (ask, "surfaces") ? CY_SURFACES
		: Is (ask, "gibliquids") ? CY_GIBLIQUIDS : Is (ask, "reactions") ? CY_REACTIONS : Is (ask, "range") ? CY_RANGE
		: CY_ONE);

	// the map: a liquid's own, or DM3, whose places the other scenes name
	if (!map)
	{
		arg = startscene ? startscene : ask;
		map = Is (arg, "surfaces") || Is (arg, "gibliquids") ? "dm3" : EndsWith (arg, "slime") ? "e3m1"
			: EndsWith (arg, "lava") ? "e3m6" : "dm3";
	}
	if (rr.cycle == CY_ONE && !AnyMapScene (ask) && !Is (map, "dm3"))
		return Con_Printf ("cl_ragreview: the %s scene is DM3's\n", ask), (void)0;

	// the first scene
	rr.scene = 0;
	if (rr.cycle == CY_ONE)
		Q_strncpy (rr.scenename, ask, sizeof(rr.scenename) - 1);
	else
	{
		arg = startscene;
		if (rr.cycle == CY_SURFACES || rr.cycle == CY_GIBLIQUIDS)
			arg = SurfaceSceneFor (map);
		if (rr.cycle == CY_FULL && !startscene && subject->gibonly)
			arg = "corpseblast";		// its knockdown
		if (rr.cycle == CY_FULL && !startscene && subject->underwater)
			arg = "water";
		if (arg && Is (arg, "knockdown"))
			arg = "corpseblast";
		for (i=0 ; arg && i<rr.numscenes ; i++)
			if (Is (arg, rr.scenes[i]))
				rr.scene = i;
		Q_strncpy (rr.scenename, SceneAt (rr.scene), sizeof(rr.scenename) - 1);
	}
	rr.start = rr.scene;

	for (i=0 ; i<6 ; i++)
		Q_strncpy (rr.saved[i], Cvar_VariableString (savednames[i]), sizeof(rr.saved[i]) - 1);
	Cvar_Set ("teamplay", "0");
	Cvar_Set ("fraglimit", "0");
	Cvar_Set ("timelimit", "0");
	if (push >= 0)
		Cvar_SetValue ("cl_corpseblastpush", push);

	Con_Printf ("Ragdoll review: %s, the %s, from %s on %s\n", ask, subject->name, rr.scenename, map);
	if (rr.cycle == CY_RANGE)
		Con_Printf ("WASD flies, E rises, Q descends; the mouse aims, the left button fires, 1-8 choose the weapon;\n"
			"[ and ] change the health by 10, G sets 1 HP, R or Enter resets, the wheel changes subject,\n"
			"Tab goes to the scenes watched, Escape ends it\n");
	else if (rr.cycle != CY_ONE)
		Con_Printf ("Enter or the left button repeats, Space or the right button goes on, the wheel changes subject,\n"
			"Tab goes to the next group (Shift+Tab back), P pauses, F flies the camera, M lists the scenes, Escape ends it\n");
	else
		Con_Printf ("Enter or the left button repeats, the wheel changes subject, Tab goes to the groups, P pauses,\n"
			"F flies the camera, Escape ends it\n");
	rr.stage = RS_LOAD;		// what the map's load looks for
	Load (map);
}

void RagRev_Init (void)
{
	Cmd_AddCommand ("cl_ragreview", RagRev_Review_f);
}

