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
q2game.c -- Quake II's own game, as a library for the engine

The library's side of q2game.h: id's server gave its game these functions,
and here they're made of the few the engine has.  Which things are where, and
what a move meets among them, is kept here, after id's sv_world.c and
cmodel.c; the map itself is the engine's.
*/

#include <setjmp.h>
#include <stddef.h>
#include "thirdparty/quake2/game/g_local.h"
#include "q2game.h"
#include "q2gamelocal.h"
#include "q2quake.h"

game_export_t	*GetGameAPI (game_import_t *import);
void			Pmove (pmove_t *pmove);
extern vec3_t	monster_flash_offset[];

#if defined(_WIN32)
#define	EXPORT	__declspec(dllexport)
#else
#define	EXPORT	__attribute__((visibility("default")))
#endif

#define	DIST_EPSILON	0.03125f
#define	PLAYER			1			// the only one
#define	EDICT_NUM(n)	(&g_edicts[n])
#define	PLANE_ANY		3			// a plane's type past the three along an axis, as id's qfiles.h has them

static const q2ghost_t	*host;
static game_export_t	*ge;
static qboolean			loading;			// a level's being set up: nobody's there to hear it
static qboolean			playing;			// the player's in
static qboolean			connected;			// and has been since the game began

char			strings[MAX_CONFIGSTRINGS][MAX_QPATH];
char			statusbar[4096];			// id lets it run over the strings after it
static char		layout[4096];
static int		inventory[MAX_ITEMS];
byte			portals[MAX_PORTALS];
static q2gentity_t	shown[MAX_EDICTS];
static int			numshown;

/*
==============================================================================

GIVING UP

id's gi.error never returns.  Every way in sets a place to come back to.
==============================================================================
*/

static jmp_buf	giveup;
static char		why[1024];
static qboolean	failed;

void Fail (char *fmt, ...)
{
	va_list	args;

	va_start (args, fmt);
	vsnprintf (why, sizeof(why), fmt, args);
	va_end (args);
	failed = true;
	longjmp (giveup, 1);
}

#define	ENTER	do { if (failed || !ge || setjmp (giveup)) return 0; } while (0)

static const char *Error (void)
{
	return why;
}

/*
==============================================================================

MEMORY, CVARS AND TEXT

==============================================================================
*/

typedef struct block_s
{
	struct block_s	*prev, *next;
	int				tag;
} block_t;

#define	BLOCK_HEADER	((sizeof(block_t) + 15) & ~(size_t)15)

static block_t	blocks = {&blocks, &blocks, 0};

static void *TagMalloc (int size, int tag)
{
	block_t	*b = size >= 0 ? calloc (1, BLOCK_HEADER + size) : NULL;

	if (!b)
		Fail ("out of memory for %i bytes", size);
	b->tag = tag;
	b->next = blocks.next;
	b->prev = &blocks;
	blocks.next->prev = b;
	blocks.next = b;
	return (byte *)b + BLOCK_HEADER;
}

static void TagFree (void *data)
{
	block_t	*b;

	if (!data)
		return;
	b = (block_t *)((byte *)data - BLOCK_HEADER);
	b->prev->next = b->next;
	b->next->prev = b->prev;
	free (b);
}

static void FreeTags (int tag)
{
	block_t	*b, *next;

	for (b=blocks.next ; b!=&blocks ; b=next)
	{
		next = b->next;
		if (!tag || b->tag == tag)
			TagFree ((byte *)b + BLOCK_HEADER);
	}
}

static cvar_t	*cvars;

static char *Copy (const char *text)
{
	char	*s = malloc (strlen (text) + 1);

	if (!s)
		Fail ("out of memory");
	return strcpy (s, text);
}

static void SetValue (cvar_t *v, const char *value)
{
	char	*text;

	if (!strcmp (v->string, value))
		return;
	text = Copy (value);
	free (v->string);
	v->string = text;
	v->value = atof (text);
	v->modified = true;
}

static cvar_t *FindCvar (const char *name)
{
	cvar_t	*v;

	for (v=cvars ; v && strcmp (v->name, name) ; v=v->next)
		;
	return v;
}

static cvar_t *GetCvar (char *name, char *value, int flags)
{
	cvar_t	*v = FindCvar (name);
	char	text[256];

	if (v || !value)
		return v;
	v = calloc (1, sizeof(*v));
	if (!v)
		Fail ("out of memory");
	v->name = Copy (name);
	v->string = Copy (host->Cvar (name, text, sizeof(text)) ? text : value);
	v->value = atof (v->string);
	v->flags = flags;
	v->next = cvars;
	cvars = v;
	return v;
}

static cvar_t *SetCvar (char *name, char *value)
{
	cvar_t	*v = GetCvar (name, value, 0);

	SetValue (v, value);
	host->SetCvar (name, value);
	return v;
}

// What of the engine's it goes by.  Its skill stays as it was begun with.
static void ReadCvars (void)
{
	cvar_t	*v;
	char	text[256];

	for (v=cvars ; v ; v=v->next)
		if (strcmp (v->name, "skill") && host->Cvar (v->name, text, sizeof(text)))
			SetValue (v, text);
}

static void BPrintf (int level, char *fmt, ...)
{
	va_list	args;
	char	text[2048];

	va_start (args, fmt);
	vsnprintf (text, sizeof(text), fmt, args);
	va_end (args);
	host->Print (level, text);
}

static void DPrintf (char *fmt, ...)
{
	va_list	args;
	char	text[2048];

	va_start (args, fmt);
	vsnprintf (text, sizeof(text), fmt, args);
	va_end (args);
	host->Print (-1, text);
}

// id's movement code calls it by name
void Com_DPrintf (char *fmt, ...)
{
	va_list	args;
	char	text[2048];

	va_start (args, fmt);
	vsnprintf (text, sizeof(text), fmt, args);
	va_end (args);
	host->Print (-1, text);
}

static void CPrintf (edict_t *ent, int level, char *fmt, ...)
{
	va_list	args;
	char	text[2048];

	va_start (args, fmt);
	vsnprintf (text, sizeof(text), fmt, args);
	va_end (args);
	host->Print (level, text);
}

static void CenterPrintf (edict_t *ent, char *fmt, ...)
{
	va_list	args;
	char	text[2048];

	va_start (args, fmt);
	vsnprintf (text, sizeof(text), fmt, args);
	va_end (args);
	host->CenterPrint (text);
}

static int			cmd_argc;
static const char	*const *cmd_argv;
static const char	*cmd_args = "";

static int Argc (void)
{
	return cmd_argc;
}

static char *Argv (int n)
{
	return n >= 0 && n < cmd_argc ? (char *)cmd_argv[n] : "";
}

static char *Args (void)
{
	return (char *)cmd_args;
}

static void AddCommandString (char *text)
{
	host->Command (text);
}

static void DebugGraph (float value, int color)
{
}

/*
==============================================================================

CONFIG STRINGS

==============================================================================
*/

static const char *String (int index)
{
	if (index < 0 || index >= MAX_CONFIGSTRINGS)
		return "";
	return index == CS_STATUSBAR ? statusbar : strings[index];
}

static void ConfigString (int index, char *text)
{
	char	*to;
	size_t	size;

	if (index < 0 || index >= MAX_CONFIGSTRINGS)
		Fail ("bad config string %i", index);
	if (!text)
		text = "";
	to = index == CS_STATUSBAR ? statusbar : strings[index];
	size = index == CS_STATUSBAR ? sizeof(statusbar) : sizeof(strings[0]);
	if (!strcmp (to, text))
		return;
	snprintf (to, size, "%s", text);
	host->ConfigString (index, to);
}

static int Index (int first, int max, const char *name)
{
	int		i;

	if (!name || !name[0])
		return 0;
	for (i=1 ; i<max && strings[first+i][0] ; i++)
		if (!strcmp (strings[first+i], name))
			return i;
	if (i == max)
		Fail ("too many names, at %s", name);
	ConfigString (first + i, (char *)name);
	return i;
}

static int ModelIndex (char *name)
{
	return Index (CS_MODELS, MAX_MODELS, name);
}

static int SoundIndex (char *name)
{
	return Index (CS_SOUNDS, MAX_SOUNDS, name);
}

static int ImageIndex (char *name)
{
	return Index (CS_IMAGES, MAX_IMAGES, name);
}

/*
==============================================================================

THE WORLD

==============================================================================
*/

static link_t	solids, triggers;

#define	EDICT_FROM_AREA(l)	((edict_t *)((byte *)(l) - offsetof (edict_t, area)))

static void ClearWorld (void)
{
	solids.prev = solids.next = &solids;
	triggers.prev = triggers.next = &triggers;
}

static void Unlink (edict_t *ent)
{
	if (!ent->area.prev)
		return;
	ent->area.next->prev = ent->area.prev;
	ent->area.prev->next = ent->area.next;
	ent->area.prev = ent->area.next = NULL;
}

// The map's model for a brush entity, whose index is one past it: the world's is 1
static int BrushModel (const edict_t *ent)
{
	int		model = ent->s.modelindex - 1;

	if (model < 0 || model >= host->NumModels ())
		Fail ("%s has no brush model", ent->classname ? ent->classname : "an entity");
	return model;
}

static void Link (edict_t *ent)
{
	link_t	*list;
	float	reach;
	int		i, areas[2];

	Unlink (ent);
	if (ent == ge->edicts || !ent->inuse)
		return;
	VectorSubtract (ent->maxs, ent->mins, ent->size);
	ent->s.solid = ent->solid == SOLID_BSP ? 31 : 0;
	if (ent->solid == SOLID_BSP && (ent->s.angles[0] || ent->s.angles[1] || ent->s.angles[2]))
	{	// room to turn
		reach = 0;
		for (i=0 ; i<3 ; i++)
		{
			reach = fmaxf (reach, fabsf (ent->mins[i]));
			reach = fmaxf (reach, fabsf (ent->maxs[i]));
		}
		for (i=0 ; i<3 ; i++)
		{
			ent->absmin[i] = ent->s.origin[i] - reach;
			ent->absmax[i] = ent->s.origin[i] + reach;
		}
	}
	else
	{
		VectorAdd (ent->s.origin, ent->mins, ent->absmin);
		VectorAdd (ent->s.origin, ent->maxs, ent->absmax);
	}
	for (i=0 ; i<3 ; i++)
	{	// moves stop just short of what they meet
		ent->absmin[i] -= 1;
		ent->absmax[i] += 1;
	}
	host->BoxAreas (ent->absmin, ent->absmax, areas);
	ent->areanum = areas[0];
	ent->areanum2 = areas[1];
	if (!ent->linkcount)
		VectorCopy (ent->s.origin, ent->s.old_origin);
	ent->linkcount++;
	if (ent->solid == SOLID_NOT)
		return;
	list = ent->solid == SOLID_TRIGGER ? &triggers : &solids;
	ent->area.next = list;
	ent->area.prev = list->prev;
	list->prev->next = &ent->area;
	list->prev = &ent->area;
}

static void SetModel (edict_t *ent, char *name)
{
	int		model;

	if (!name)
		Fail ("a model with no name");
	ent->s.modelindex = ModelIndex (name);
	if (name[0] != '*')
		return;
	model = atoi (name + 1);
	if (model < 1 || model >= host->NumModels ())
		Fail ("the map has no model %s", name);
	host->ModelBounds (model, ent->mins, ent->maxs);
	Link (ent);
}

static int BoxEdicts (vec3_t mins, vec3_t maxs, edict_t **list, int max, int type)
{
	link_t	*first = type == AREA_TRIGGERS ? &triggers : &solids, *l;
	int		num = 0;

	for (l=first->next ; l!=first && num<max ; l=l->next)
	{
		edict_t	*e = EDICT_FROM_AREA (l);

		if (e->absmin[0] > maxs[0] || e->absmin[1] > maxs[1] || e->absmin[2] > maxs[2]
			|| e->absmax[0] < mins[0] || e->absmax[1] < mins[1] || e->absmax[2] < mins[2])
			continue;
		list[num++] = e;
	}
	return num;
}

// The game keeps a surface only to ask what it is
static csurface_t *Surface (int flags)
{
	static csurface_t	surfaces[64];
	static int			count = 1;			// the first is a thing's, and has no name
	int		i;

	if (!flags)
		return &surfaces[0];
	for (i=1 ; i<count ; i++)
		if (surfaces[i].flags == flags)
			return &surfaces[i];
	if (count == sizeof(surfaces)/sizeof(surfaces[0]))
		return &surfaces[0];
	surfaces[i].flags = flags;
	strcpy (surfaces[i].name, flags & SURF_SKY ? "sky" : "wall");
	count++;
	return &surfaces[i];
}

static void FromHost (const q2gtrace_t *in, trace_t *out)
{
	int		i;

	memset (out, 0, sizeof(*out));
	out->allsolid = in->allsolid;
	out->startsolid = in->startsolid;
	out->fraction = in->fraction;
	VectorCopy (in->endpos, out->endpos);
	VectorCopy (in->normal, out->plane.normal);
	out->plane.dist = DotProduct (in->endpos, in->normal);
	out->plane.type = PLANE_ANY + 2;
	for (i=0 ; i<3 ; i++)
	{
		if (in->normal[i] == 1)
			out->plane.type = i;
		if (in->normal[i] < 0)
			out->plane.signbits |= 1<<i;
	}
	out->contents = in->contents;
	out->surface = Surface (in->surfaceflags);
}

// A thing's box is a brush of six sides to id's CM_ClipBoxToBrush, and this is that
static void TraceBox (const edict_t *ent, const vec3_t start, const vec3_t mins, const vec3_t maxs, const vec3_t end,
	int mask, trace_t *out)
{
	float	enter = -1, leave = 1, d1, d2, dist, f;
	int		i, axis, sign, hit = -1;
	qboolean	startout = false, getout = false, still = VectorCompare ((vec_t *)start, (vec_t *)end);

	memset (out, 0, sizeof(*out));
	out->fraction = 1;
	out->surface = Surface (0);
	VectorCopy (end, out->endpos);
	if (!(mask & CONTENTS_MONSTER))
		return;
	for (i=0 ; i<6 ; i++)
	{
		axis = i >> 1;
		sign = i & 1 ? -1 : 1;
		dist = sign > 0 ? ent->s.origin[axis] + ent->maxs[axis] - mins[axis] : maxs[axis] - ent->s.origin[axis] - ent->mins[axis];
		d1 = sign * start[axis] - dist;
		d2 = sign * end[axis] - dist;
		if (still)
		{
			if (d1 > 0)
				return;
			continue;
		}
		if (d2 > 0)
			getout = true;
		if (d1 > 0)
			startout = true;
		if (d1 > 0 && d2 >= d1)
			return;
		if (d1 <= 0 && d2 <= 0)
			continue;
		if (d1 > d2)
		{
			f = (d1 - DIST_EPSILON) / (d1 - d2);
			if (f > enter)
			{
				enter = f;
				hit = i;
			}
		}
		else
		{
			f = (d1 + DIST_EPSILON) / (d1 - d2);
			if (f < leave)
				leave = f;
		}
	}
	if (still)
	{
		out->startsolid = out->allsolid = true;
		out->fraction = 0;
		out->contents = CONTENTS_MONSTER;
		return;
	}
	if (!startout)
	{
		out->startsolid = true;
		out->allsolid = !getout;
		return;
	}
	if (enter >= leave || hit < 0 || enter <= -1 || enter >= 1)
		return;
	out->fraction = enter < 0 ? 0 : enter;
	for (i=0 ; i<3 ; i++)
		out->endpos[i] = start[i] + out->fraction * (end[i] - start[i]);
	out->plane.normal[hit >> 1] = hit & 1 ? -1 : 1;
	out->plane.type = hit & 1 ? PLANE_ANY + (hit >> 1) : hit >> 1;
	out->plane.signbits = hit & 1 ? 1 << (hit >> 1) : 0;
	out->plane.dist = DotProduct (out->endpos, out->plane.normal);
	out->contents = CONTENTS_MONSTER;
}

static trace_t Trace (vec3_t start, vec3_t mins, vec3_t maxs, vec3_t end, edict_t *pass, int mask)
{
	static edict_t	*near[MAX_EDICTS];
	trace_t		best, t;
	q2gtrace_t	from;
	vec3_t		lo, hi;
	int			i, num;

	if (!mins)
		mins = vec3_origin;
	if (!maxs)
		maxs = vec3_origin;
	host->Trace (0, NULL, NULL, start, mins, maxs, end, mask, &from);
	FromHost (&from, &best);
	best.ent = ge->edicts;
	if (best.fraction == 0)
		return best;
	for (i=0 ; i<3 ; i++)
	{
		lo[i] = (end[i] > start[i] ? start[i] : end[i]) + mins[i] - 1;
		hi[i] = (end[i] > start[i] ? end[i] : start[i]) + maxs[i] + 1;
	}
	num = BoxEdicts (lo, hi, near, MAX_EDICTS, AREA_SOLID);
	for (i=0 ; i<num ; i++)
	{
		edict_t	*touch = near[i];

		if (touch->solid == SOLID_NOT || touch == pass)
			continue;
		if (best.allsolid)
			return best;
		if (pass && (touch->owner == pass || pass->owner == touch))
			continue;
		if (!(mask & CONTENTS_DEADMONSTER) && touch->svflags & SVF_DEADMONSTER)
			continue;
		if (touch->solid == SOLID_BSP)
		{
			host->Trace (BrushModel (touch), touch->s.origin, touch->s.angles, start, mins, maxs, end, mask, &from);
			FromHost (&from, &t);
		}
		else
			TraceBox (touch, start, mins, maxs, end, mask, &t);
		if (t.allsolid || t.startsolid || t.fraction < best.fraction)
		{
			t.ent = touch;
			if (best.startsolid)
				t.startsolid = true;
			best = t;
		}
	}
	return best;
}

static int PointContents (vec3_t p)
{
	static edict_t	*near[MAX_EDICTS];
	int		i, k, num, contents = host->Contents (0, NULL, NULL, p);

	num = BoxEdicts (p, p, near, MAX_EDICTS, AREA_SOLID);
	for (i=0 ; i<num ; i++)
	{
		if (near[i]->solid == SOLID_BSP)
		{
			contents |= host->Contents (BrushModel (near[i]), near[i]->s.origin, near[i]->s.angles, p);
			continue;
		}
		for (k=0 ; k<3 ; k++)
			if (p[k] > near[i]->s.origin[k] + near[i]->maxs[k] || p[k] < near[i]->s.origin[k] + near[i]->mins[k])
				break;
		if (k == 3)
			contents |= CONTENTS_MONSTER;
	}
	return contents;
}

static qboolean InPVS (vec3_t a, vec3_t b)
{
	return host->Visible (a, b, 0) != 0;
}

static qboolean InPHS (vec3_t a, vec3_t b)
{
	return host->Visible (a, b, 1) != 0;
}

static void SetAreaPortalState (int portal, qboolean open)
{
	if (portal < 0 || portal >= MAX_PORTALS)
		Fail ("bad area portal %i", portal);
	portals[portal] = open;
	host->SetPortal (portal, open);
}

static qboolean AreasConnected (int a, int b)
{
	return host->AreasConnected (a, b) != 0;
}

/*
==============================================================================

SOUNDS AND MESSAGES

What id's server sent over the network goes to the engine as it is.
==============================================================================
*/

typedef enum {PART_NUM, PART_POS, PART_DIR, PART_TEXT} part_t;

static struct {part_t kind; int num; vec3_t v;}	parts[64];
static int		numparts;
static char		parttext[2048];

static void Ears (vec3_t out)
{
	edict_t	*ent = EDICT_NUM (PLAYER);

	VectorCopy (ent->s.origin, out);
	out[2] += ent->viewheight;
}

static void PlaySound (const vec3_t origin, edict_t *ent, int channel, const char *name, float volume, float attenuation, float delay)
{
	vec3_t	at, ears;
	int		i;

	if (!ent || loading || !playing || !name[0])
		return;
	if (origin)
		VectorCopy (origin, at);
	else if (ent->solid == SOLID_BSP)
		for (i=0 ; i<3 ; i++)
			at[i] = ent->s.origin[i] + 0.5f * (ent->mins[i] + ent->maxs[i]);
	else
		VectorCopy (ent->s.origin, at);
	if (ent != EDICT_NUM (PLAYER) && attenuation != ATTN_NONE && !(channel & CHAN_NO_PHS_ADD))
	{
		Ears (ears);
		if (!host->Visible (ears, at, 1))
			return;
	}
	host->Sound (ent - g_edicts, at, channel & 7, name, volume, attenuation, delay);
}

static void PositionedSound (vec3_t origin, edict_t *ent, int channel, int sound, float volume, float attenuation, float delay)
{
	if (sound > 0 && sound < MAX_SOUNDS)
		PlaySound (origin, ent, channel, strings[CS_SOUNDS+sound], volume, attenuation, delay);
}

void NamedSound (edict_t *ent, int channel, const char *name, float attenuation)
{
	PlaySound (NULL, ent, channel, name, 1, attenuation, 0);
}

static void Blow (q2gdeath_t *d, edict_t *self, edict_t *inflictor, edict_t *attacker, int damage, vec3_t point)
{
	vec3_t		from;
	int			i;

	memset (d, 0, sizeof(*d));
	d->number = self - g_edicts;
	d->damage = damage;
	d->skin = self->s.skinnum;
	VectorCopy (self->velocity, d->velocity);
	for (i=0 ; i<3 ; i++)
		d->point[i] = self->s.origin[i] + (self->mins[i] + self->maxs[i]) * 0.5;
	// what isn't anywhere pushes no way: the world, what hurts by being touched, themselves
	if (inflictor && inflictor != self && inflictor != world && inflictor->solid != SOLID_BSP && inflictor->solid != SOLID_TRIGGER)
	{
		VectorCopy (inflictor->s.origin, from);
		if (inflictor == attacker)
		{	// a shot, or a blow
			from[2] += inflictor->viewheight;
			VectorCopy (point, d->point);
		}
		VectorSubtract (d->point, from, d->dir);
		d->known = VectorNormalize (d->dir) > 0;
	}
}

// Only told, by these two: nothing of the game's own changes for it
void TellDeath (edict_t *self, edict_t *inflictor, edict_t *attacker, int damage, vec3_t point)
{
	q2gdeath_t	d;

	Blow (&d, self, inflictor, attacker, damage, point);
	d.died = !self->deadflag;
	d.gibbed = self->health < -40;
	d.head = gi.modelindex ("models/objects/gibs/skull/tris.md2");
	if (d.died || d.gibbed)
		host->Death (&d);
}

void gib_die (edict_t *self, edict_t *inflictor, edict_t *attacker, int damage, vec3_t point);

void makron_die (edict_t *self, edict_t *inflictor, edict_t *attacker, int damage, vec3_t point);

// Whose pains and death are scenes of their own: Makron, who leaves his legs behind, and has no classname when Jorg
// throws him off; Jorg with him on his shoulders, who are two models; and one who hangs on a cross
static qboolean Scripted (const edict_t *self)
{
	return !self->client && (self->die == makron_die || self->s.modelindex2
		|| (!strcmp (self->classname, "misc_insane") && self->spawnflags & 8));
}

// Every monster has its own way to die, and its own idea of when it's blown apart.  What it did says which it was.
void DieTold (edict_t *self, edict_t *inflictor, edict_t *attacker, int damage, vec3_t point)
{
	q2gdeath_t	d;
	qboolean	monster = self->svflags & SVF_MONSTER, lived = self->deadflag != DEAD_DEAD, whole = self->die != gib_die,
		scripted = Scripted (self);		// before it's changed

	if (monster)
		Blow (&d, self, inflictor, attacker, damage, point);
	self->die (self, inflictor, attacker, damage, point);
	if (!monster || !self->inuse || self->deadflag != DEAD_DEAD)
		return;				// or it was a flyer, and went off
	d.gibbed = whole && self->die == gib_die;
	if (d.gibbed)
		d.head = self->s.modelindex;
	else
	{
		if (!lived || self->takedamage == DAMAGE_NO)
			return;			// the largest shake themselves to pieces where they stand
		if (scripted)
			return;
		d.skin = self->s.skinnum;
	}
	d.died = lived;
	host->Death (&d);
}

// The same of what they live through
void TellHit (edict_t *self, edict_t *inflictor, vec3_t dir, vec3_t point, int damage, int dflags)
{
	q2ghit_t	h;

	if (self->deadflag || (!self->client && !(self->svflags & SVF_MONSTER)))
		return;
	if (Scripted (self))
		return;
	memset (&h, 0, sizeof(h));
	h.number = self - g_edicts;
	h.damage = damage;
	h.health = self->health + damage;
	VectorCopy (dir, h.dir);
	VectorCopy (point, h.point);
	h.known = inflictor != world && VectorNormalize (h.dir) > 0;	// a fall is the world's
	h.direct = h.known && !(dflags & DAMAGE_RADIUS);
	host->Hit (&h);
}

static int Dead (int number)
{
	return number > 0 && number < globals.num_edicts && g_edicts[number].inuse && g_edicts[number].deadflag == DEAD_DEAD;
}

static int Stands (int number)
{
	const edict_t	*ent = &g_edicts[number];

	return number > 0 && number < globals.num_edicts && ent->inuse && ent->groundentity && !(ent->flags & (FL_FLY|FL_SWIM)) && ent->waterlevel < 2;
}

static int Lives (int number)
{
	const edict_t	*ent = &g_edicts[number];

	return number > 0 && number < globals.num_edicts && ent->inuse && (ent->client || ent->svflags & SVF_MONSTER)
		&& ent->health > 0 && !ent->deadflag && !Scripted (ent);
}

const q3player_t *Quake3Player (void)
{
	return host->Quake3 ();
}

const q3pair_t *Quake3Pair (const char *classname)
{
	return host->Quake3Pair (classname, 0);
}

static void Sound (edict_t *ent, int channel, int sound, float volume, float attenuation, float delay)
{
	PositionedSound (NULL, ent, channel, sound, volume, attenuation, delay);
}

static void AddPart (part_t kind, int num, const float *v)
{
	if (numparts == sizeof(parts)/sizeof(parts[0]) && parts[0].num != svc_inventory)
		Fail ("a message too long");
	if (parts[0].num == svc_inventory && numparts)
	{
		if (numparts <= MAX_ITEMS)
			inventory[numparts - 1] = num;
		numparts++;
		return;
	}
	parts[numparts].kind = kind;
	parts[numparts].num = num;
	if (v)
		VectorCopy (v, parts[numparts].v);
	numparts++;
}

static void WriteNumber (int c)
{
	AddPart (PART_NUM, c, NULL);
}

static void WriteFloat (float f)
{
	AddPart (PART_NUM, (int)f, NULL);
}

static void WriteString (char *s)
{
	snprintf (parttext, sizeof(parttext), "%s", s ? s : "");
	AddPart (PART_TEXT, 0, NULL);
}

static void WritePosition (vec3_t p)
{
	AddPart (PART_POS, 0, p);
}

static void WriteDir (vec3_t d)
{
	AddPart (PART_DIR, 0, d ? d : vec3_origin);
}

static void Send (void)
{
	q2geffect_t	e;
	edict_t		*ent;
	int			i, kind = numparts ? parts[0].num : 0, count = numparts;

	numparts = 0;
	parts[0].num = 0;
	if (kind == svc_layout)
		snprintf (layout, sizeof(layout), "%s", count > 1 ? parttext : "");
	if (loading || !playing)
		return;
	if ((kind == svc_muzzleflash || kind == svc_muzzleflash2) && count == 3)
	{
		if (parts[1].num < 1 || parts[1].num >= globals.num_edicts)
			return;
		ent = EDICT_NUM (parts[1].num);
		i = parts[2].num & 255;
		host->Flash (parts[1].num, i, kind == svc_muzzleflash2, ent->s.origin,
			parts[1].num == PLAYER ? ent->client->v_angle : ent->s.angles,
			kind == svc_muzzleflash2 && i <= MZ2_WIDOW2_BEAM_SWEEP_11 ? monster_flash_offset[i] : vec3_origin);
	}
	else if (kind == svc_temp_entity && count > 1)
	{
		memset (&e, 0, sizeof(e));
		e.type = parts[1].num;
		for (i=2 ; i<count ; i++)
		{
			if (parts[i].kind == PART_POS && e.numpos < 4)
			{
				VectorCopy (parts[i].v, e.pos[e.numpos]);
				e.numpos++;
			}
			else if (parts[i].kind == PART_DIR)
				VectorCopy (parts[i].v, e.dir);
			else if (parts[i].kind == PART_NUM && e.numnum < 8)
				e.num[e.numnum++] = parts[i].num;
		}
		host->Effect (&e);
	}
}

static void Multicast (vec3_t origin, multicast_t to)
{
	vec3_t	ears;

	if (playing && !loading && to != MULTICAST_ALL && to != MULTICAST_ALL_R)
	{
		Ears (ears);
		if (!host->Visible (ears, origin, to == MULTICAST_PHS || to == MULTICAST_PHS_R))
		{
			numparts = 0;
			parts[0].num = 0;
			return;
		}
	}
	Send ();
}

static void Unicast (edict_t *ent, qboolean reliable)
{
	Send ();
}

/*
==============================================================================

WHAT THE ENGINE ASKS

==============================================================================
*/

static void Snapshot (void)
{
	edict_t		*ent;
	q2gentity_t	*s;
	int			i;

	numshown = 0;
	for (i=1 ; i<globals.num_edicts ; i++)
	{
		ent = EDICT_NUM (i);
		if (ent->inuse && !(ent->svflags & SVF_NOCLIENT)
			&& (ent->s.modelindex || ent->s.effects || ent->s.sound || ent->s.event))
		{
			s = &shown[numshown++];
			s->number = i;
			VectorCopy (ent->s.origin, s->origin);
			VectorCopy (ent->s.angles, s->angles);
			VectorCopy (ent->s.old_origin, s->oldorigin);
			VectorCopy (ent->absmin, s->absmin);
			VectorCopy (ent->absmax, s->absmax);
			s->model[0] = ent->s.modelindex;
			s->model[1] = ent->s.modelindex2;
			s->model[2] = ent->s.modelindex3;
			s->model[3] = ent->s.modelindex4;
			s->frame = ent->s.frame;
			s->skin = ent->s.skinnum;
			s->effects = ent->s.effects;
			s->renderfx = ent->s.renderfx;
			s->sound = ent->s.sound;
			s->event = ent->s.event;
			s->solid = ent->solid == SOLID_BSP;
			s->areas[0] = ent->areanum;
			s->areas[1] = ent->areanum2;
		}
		ent->s.event = 0;			// each is for one frame
	}
}

static int Entities (const q2gentity_t **out)
{
	*out = shown;
	return numshown;
}

// The engine has the player's view turned for it, where id's client was told by how much
static void Turned (float turned[3])
{
	gclient_t	*client = EDICT_NUM (PLAYER)->client;
	int			i;

	for (i=0 ; i<3 ; i++)
	{
		turned[i] = client ? SHORT2ANGLE (client->ps.pmove.delta_angles[i]) : 0;
		if (client)
		{
			client->ps.pmove.delta_angles[i] = 0;
			client->resp.cmd_angles[i] += turned[i];
		}
	}
}

static void View (q2gview_t *out)
{
	edict_t			*ent;
	player_state_t	*ps;
	int				i, num;

	memset (out, 0, sizeof(*out));
	out->fov = 90;
	if (failed || !ge || !playing)
		return;
	ent = EDICT_NUM (PLAYER);
	ps = &ent->client->ps;
	VectorCopy (ent->s.origin, out->origin);
	VectorCopy (ent->velocity, out->velocity);
	VectorCopy (ent->mins, out->mins);
	VectorCopy (ent->maxs, out->maxs);
	out->viewheight = ent->viewheight;
	out->health = ent->health;
	out->dead = ent->deadflag != DEAD_NO;
	out->onground = ent->groundentity != NULL;
	out->waterlevel = ent->waterlevel;
	out->noclip = ent->movetype == MOVETYPE_NOCLIP;
	out->movetype = ps->pmove.pm_type;
	VectorCopy (ps->viewangles, out->viewangles);
	VectorCopy (ps->viewoffset, out->viewoffset);
	VectorCopy (ps->kick_angles, out->kick);
	VectorCopy (ps->gunangles, out->gunangles);
	VectorCopy (ps->gunoffset, out->gunoffset);
	out->gunmodel = ps->gunindex;
	out->gunframe = ps->gunframe;
	for (i=0 ; i<4 ; i++)
		out->blend[i] = ps->blend[i];
	out->fov = ps->fov;
	out->flags = ps->rdflags;
	out->intermission = level.intermissiontime != 0;
	for (i=0 ; i<Q2G_STATS ; i++)
		out->stats[i] = ps->stats[i];
	out->body = ent->s.frame;
	if (quake_player || quake3_player)
	{
		const int	*have = ent->client->pers.inventory;

		out->player = quake_player ? Q2G_PLAYER_QUAKE : Q2G_PLAYER_QUAKE3;
		i = ArmorIndex (ent);
		out->armor = i ? have[i] : 0;
		VectorCopy (ent->client->damage_from, out->hurtfrom);
		out->picked = ent->client->pickup_msg_time;
		for (i=1, num=0 ; i<game.num_items && num<(int)(sizeof(out->keys)/sizeof(out->keys[0])) ; i++)
			if (have[i] && itemlist[i].flags & IT_KEY && itemlist[i].icon)
				out->keys[num++] = ImageIndex (itemlist[i].icon);
	}
	if (quake_player)
	{
		const int	*have = ent->client->pers.inventory;

		out->items = Quake_Items (ent);
		out->weapon = Quake_GunBit (ent);
		out->ammo[0] = have[ITEM_INDEX(FindItem ("Shells"))];
		out->ammo[1] = have[ITEM_INDEX(FindItem ("Bullets"))];
		out->ammo[2] = have[ITEM_INDEX(FindItem ("Rockets"))];
		out->ammo[3] = have[ITEM_INDEX(FindItem ("Cells"))];
		out->flashes = ent->client->quake_flashes;
	}
	else if (quake3_player)
		Quake3_View (ent, &out->quake3);
}

static const char *Layout (void)
{
	return layout;
}

static const int *Inventory (void)
{
	return inventory;
}

static int Command (int argc, const char *const *argv, const char *args)
{
	ENTER;
	if (!playing)
		return 1;
	if (quake3_player && Quake3_Command (EDICT_NUM (PLAYER), argc, argv, args))
		return 1;
	cmd_argc = argc;
	cmd_argv = argv;
	cmd_args = args;
	ge->ClientCommand (EDICT_NUM (PLAYER));
	cmd_argc = 0;
	return 1;
}

static int Player (int whose)
{
	ENTER;
	Quake_Choose (whose);
	return 1;
}

static int Place (const float origin[3])
{
	edict_t	*ent = EDICT_NUM(1);

	ENTER;
	VectorCopy (origin, ent->s.origin);
	VectorCopy (origin, ent->s.old_origin);
	VectorClear (ent->velocity);
	Link (ent);
	return 1;
}

void ED_CallSpawn (edict_t *ent);

static int Bring (const char *classname)
{
	edict_t	*ent, *player = EDICT_NUM(1);
	vec3_t	angles = {0, 0, 0}, forward, to;
	trace_t	tr;

	ENTER;
	if (!playing)
		return 0;
	ent = G_Spawn ();
	ent->classname = G_CopyString ((char *)classname);
	angles[YAW] = player->client->v_angle[YAW];
	AngleVectors (angles, forward, NULL, NULL);
	VectorMA (player->s.origin, 140, forward, to);
	tr = gi.trace (player->s.origin, NULL, NULL, to, player, MASK_SOLID);
	VectorMA (tr.endpos, tr.fraction < 1 ? -40 : 0, forward, ent->s.origin);
	ent->s.origin[2] += 8;
	ent->s.angles[YAW] = angles[YAW] + 180;
	ED_CallSpawn (ent);
	return ent->inuse && ent->svflags & SVF_MONSTER ? ent - g_edicts : 0;
}

static int Hurt (int damage, int bodies)
{
	edict_t	*ent, *player = EDICT_NUM(1);
	vec3_t	dir;
	int		i, need, count = 0, num = globals.num_edicts;

	ENTER;
	if (!playing)
		return 0;
	for (i=2 ; i<num ; i++)
	{
		ent = EDICT_NUM (i);
		if (!ent->inuse || !(ent->svflags & SVF_MONSTER) || !ent->takedamage || (ent->deadflag && !bodies))
			continue;
		VectorSubtract (ent->s.origin, player->s.origin, dir);
		VectorNormalize (dir);
		need = damage > 0 ? damage : ent->health < 1 ? 1 : ent->enemy ? ent->health : (ent->health + 1) / 2;	// it's double unawares
		T_Damage (ent, player, player, dir, ent->s.origin, vec3_origin, need, 60,
			DAMAGE_NO_ARMOR, MOD_UNKNOWN);
		count++;
	}
	return count;
}

static int Think (const q2gcmd_t *cmd, float turned[3])
{
	usercmd_t	u;
	int			i;

	ENTER;
	VectorClear (turned);
	if (!playing)
		return 1;
	memset (&u, 0, sizeof(u));
	u.msec = cmd->msec < 0 ? 0 : cmd->msec > 250 ? 250 : cmd->msec;
	u.buttons = (cmd->attack ? BUTTON_ATTACK : 0) | (cmd->use ? BUTTON_USE : 0) | (cmd->any ? BUTTON_ANY : 0);
	for (i=0 ; i<3 ; i++)
		u.angles[i] = ANGLE2SHORT (cmd->angles[i]);
	u.forwardmove = cmd->forwardmove;
	u.sidemove = cmd->sidemove;
	u.upmove = cmd->upmove;
	u.lightlevel = cmd->lightlevel;
	ge->ClientThink (EDICT_NUM (PLAYER), &u);
	Turned (turned);
	return 1;
}

static int Frame (float turned[3])
{
	ENTER;
	VectorClear (turned);
	ReadCvars ();
	ge->RunFrame ();
	Snapshot ();
	if (playing)
		Turned (turned);
	return 1;
}

/*
==============================================================================

LEVELS

==============================================================================
*/

// Beside id's own file of a level goes what id's server kept of it

static int Spawn (const char *map, const char *entities, const char *spawnpoint, const char *was, int left)
{
	int		i;
	char	*text;

	ENTER;
	ReadCvars ();
	loading = true;
	playing = false;
	memset (strings, 0, sizeof(strings));
	memset (portals, 0, sizeof(portals));
	memset (inventory, 0, sizeof(inventory));
	statusbar[0] = layout[0] = 0;
	numparts = numshown = 0;
	ClearWorld ();
	ConfigString (CS_NAME, (char *)map);
	snprintf (strings[CS_MODELS+1], sizeof(strings[0]), "maps/%s.bsp", map);
	for (i=1 ; i<host->NumModels () ; i++)
	{
		if (i + 1 >= MAX_MODELS)
			Fail ("the map has too many models");
		snprintf (strings[CS_MODELS+1+i], sizeof(strings[0]), "*%i", i);
	}
	text = TagMalloc (strlen (entities) + 1, TAG_GAME);		// the game's to write in, for all it says
	strcpy (text, entities);
	ge->SpawnEntities ((char *)map, text, (char *)(spawnpoint ? spawnpoint : ""));
	TagFree (text);
	ge->RunFrame ();
	ge->RunFrame ();
	if (was)
	{
		ClearWorld ();
		Save_ReadLevel (was);
		for (i=0 ; i<MAX_PORTALS ; i++)
			host->SetPortal (i, portals[i]);
		for (i=0 ; i<MAX_CONFIGSTRINGS ; i++)
			host->ConfigString (i, String (i));
		for (i=0 ; i<100 && left ; i++)			// it went on without them for ten seconds
			ge->RunFrame ();
	}
	Snapshot ();
	loading = false;
	return 1;
}

static int Begin (const char *name)
{
	edict_t	*ent;
	char	info[MAX_INFO_STRING];

	ENTER;
	ent = EDICT_NUM (PLAYER);
	snprintf (info, sizeof(info), "\\name\\%.15s\\skin\\male/grunt\\hand\\0\\fov\\90\\ip\\loopback", name);
	if (!connected)
	{
		if (!ge->ClientConnect (ent, info))
			Fail ("the game turned the player away");
		connected = true;
	}
	else
	{	// a level come back to has nobody connected, but connecting would take all they carry
		ent->client->pers.connected = true;
		ge->ClientUserinfoChanged (ent, info);
	}
	playing = true;
	ge->ClientBegin (ent);
	Snapshot ();
	return 1;
}

// Writing changes nothing, so one that can't be done is no reason to stop
static const char *WriteOne (int player)
{
	if (failed || !ge)
		return NULL;
	if (setjmp (giveup))
	{
		failed = false;
		return NULL;
	}
	return Save_WriteLevel (player);
}

static const char *WriteAll (void)
{
	if (failed || !ge)
		return NULL;
	if (setjmp (giveup))
	{
		failed = false;
		return NULL;
	}
	return Save_WriteGame ();
}

static int ReadAll (const char *text)
{
	ENTER;
	playing = connected = false;
	Save_ReadGame (text);
	return 1;
}

static const char *Check (const char *text, const char *map, int nummodels, int player)
{
	return Save_Check (text, map, nummodels, player);
}

/*
==============================================================================

THE GAME

==============================================================================
*/

static void Stop (void)
{
	cvar_t	*v, *next;

	Save_Free ();
	FreeTags (0);
	for (v=cvars ; v ; v=next)
	{
		next = v->next;
		free (v->name);
		free (v->string);
		free (v);
	}
	cvars = NULL;
	ge = NULL;
	playing = connected = failed = false;
	numparts = numshown = 0;
	parts[0].num = 0;
	layout[0] = 0;
	ClearWorld ();
}

static int Start (void)
{
	game_import_t	import;

	Stop ();
	why[0] = 0;
	memset (&import, 0, sizeof(import));
	import.bprintf = BPrintf;
	import.dprintf = DPrintf;
	import.cprintf = CPrintf;
	import.centerprintf = CenterPrintf;
	import.sound = Sound;
	import.positioned_sound = PositionedSound;
	import.configstring = ConfigString;
	import.error = Fail;
	import.modelindex = ModelIndex;
	import.soundindex = SoundIndex;
	import.imageindex = ImageIndex;
	import.setmodel = SetModel;
	import.trace = Trace;
	import.pointcontents = PointContents;
	import.inPVS = InPVS;
	import.inPHS = InPHS;
	import.SetAreaPortalState = SetAreaPortalState;
	import.AreasConnected = AreasConnected;
	import.linkentity = Link;
	import.unlinkentity = Unlink;
	import.BoxEdicts = BoxEdicts;
	import.Pmove = Pmove;
	import.multicast = Multicast;
	import.unicast = Unicast;
	import.WriteChar = WriteNumber;
	import.WriteByte = WriteNumber;
	import.WriteShort = WriteNumber;
	import.WriteLong = WriteNumber;
	import.WriteFloat = WriteFloat;
	import.WriteString = WriteString;
	import.WritePosition = WritePosition;
	import.WriteDir = WriteDir;
	import.WriteAngle = WriteFloat;
	import.TagMalloc = TagMalloc;
	import.TagFree = TagFree;
	import.FreeTags = FreeTags;
	import.cvar = GetCvar;
	import.cvar_set = SetCvar;
	import.cvar_forceset = SetCvar;
	import.argc = Argc;
	import.argv = Argv;
	import.args = Args;
	import.AddCommandString = AddCommandString;
	import.DebugGraph = DebugGraph;

	// the last game's are zeroed, as a library just loaded has them
	memset (&game, 0, sizeof(game));
	memset (&level, 0, sizeof(level));
	memset (&st, 0, sizeof(st));
	ge = GetGameAPI (&import);
	ENTER;
	if (ge->apiversion != GAME_API_VERSION)
		Fail ("it's a game of another version");
	GetCvar ("maxclients", "1", 0);
	GetCvar ("maxentities", "1024", 0);
	ge->Init ();
	return 1;
}

EXPORT const q2game_t *Q2Game_Open (const q2ghost_t *from);

EXPORT const q2game_t *Q2Game_Open (const q2ghost_t *from)
{
	static const q2game_t	table = {
		Q2GAME_VERSION, sizeof(q2game_t),
		Start, Stop, Player, Spawn, Begin, Think, Frame, Command, Place, Bring, Hurt, View, Entities, Dead, Stands, Lives, String, Layout, Inventory,
		WriteOne, WriteAll, ReadAll, Check, Error
	};

	if (!from || from->version != Q2GAME_VERSION || from->size != (int)sizeof(*from))
		return NULL;
	host = from;
	ClearWorld ();
	return &table;
}
