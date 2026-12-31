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
map_convert.h -- what making a Quake II map or a Quake III one into Quake's has in common

Only map_quake2.c and map_quake3.c include this.  Reading what may be damaged,
writing into what grows, the entities' text, and finding room for a pickup.
*/

#ifndef MAP_CONVERT_H
#define MAP_CONVERT_H

#include <ctype.h>
#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "collide.h"
#include "map_report.h"

typedef unsigned char byte;

// BSP2's, in Quake's
enum {O_ENTITIES, O_PLANES, O_TEXTURES, O_VERTEXES, O_VISIBILITY, O_NODES, O_TEXINFO, O_FACES, O_LIGHTING,
	O_CLIPNODES, O_LEAFS, O_MARKSURFACES, O_EDGES, O_SURFEDGES, O_MODELS, NUM_OUTPUT};

typedef struct
{
	byte	*data;
	size_t	size, room;
	int		failed;
} buf_t;

static inline int Int (const byte *p)
{
	return (int)(p[0] | (unsigned)p[1]<<8 | (unsigned)p[2]<<16 | (unsigned)p[3]<<24);
}

static inline int UShort (const byte *p)
{
	return p[0] | p[1]<<8;
}

static inline int Short (const byte *p)
{
	return (short)UShort (p);
}

static inline float Float (const byte *p)
{
	int		i = Int (p);
	float	f;

	memcpy (&f, &i, 4);
	return f;
}

static inline void Put (buf_t *b, const void *data, size_t size)
{
	size_t	room;
	byte	*grown;

	if (b->failed || !size)
		return;
	if (size > b->room - b->size)
	{
		room = b->room * 2 + size + 1024;
		grown = realloc (b->data, room);
		if (!grown)
		{
			b->failed = 1;
			return;
		}
		b->data = grown;
		b->room = room;
	}
	if (data)
		memcpy (b->data + b->size, data, size);
	else
		memset (b->data + b->size, 0, size);
	b->size += size;
}

static inline void PutInt (buf_t *b, int v)
{
	byte	out[4] = {v & 255, (v >> 8) & 255, (v >> 16) & 255, (v >> 24) & 255};

	Put (b, out, 4);
}

static inline void PutFloat (buf_t *b, float f)
{
	int		i;

	memcpy (&i, &f, 4);
	PutInt (b, i);
}

static inline void PutText (buf_t *b, const char *text)
{
	Put (b, text, strlen (text));
}

static inline int Within (int first, int count, int total)
{
	return first >= 0 && count >= 0 && first <= total && count <= total - first;
}

/*
==============================================================================

ENTITIES

==============================================================================
*/

#define	MAX_VALUE		256
#define	MAX_ENTITIES	8192
#define	SKILLS			0xf00		// the flags for who sees it are the same in Quake and Quake II

// each points to "" where there's none
typedef struct
{
	const char	*classname, *model, *origin, *angle, *angles, *message, *sky, *nextmap, *noise, *target, *targetname, *killtarget,
				*team, *height, *lip, *speed, *wait, *delay, *dmg, *health, *count, *sounds, *spawnflags,
				*notfree, *notq3a, *gametype, *gridsize,	// Quake III's
				*roll, *light, *_light, *_color, *_cone, *style, *radius;	// lights'
	int			flags;
	int			linked;				// a door's group, or the next corner on a train's way: -1 for none
} entity_t;

#define	KEY(name)	{#name, offsetof (entity_t, name)}
static const struct {const char *key; size_t at;} keys[] = {
	KEY(classname), KEY(model), KEY(origin), KEY(angle), KEY(angles), KEY(message), KEY(sky), KEY(nextmap), KEY(noise), KEY(target),
	KEY(targetname), KEY(killtarget), KEY(team), KEY(height), KEY(lip), KEY(speed), KEY(wait), KEY(delay),
	KEY(dmg), KEY(health), KEY(count), KEY(sounds), KEY(spawnflags),
	KEY(notfree), KEY(notq3a), KEY(gametype), KEY(gridsize),
	KEY(roll), KEY(light), KEY(_light), KEY(_color), KEY(_cone), KEY(style), KEY(radius),
};
#define	NUM_KEYS	(sizeof(keys) / sizeof(keys[0]))

typedef struct
{
	entity_t	*e;
	int			num;
	char		*text;				// what they point to
} entities_t;

// The next word or quoted value: 0 at the end, or where one's never closed
static inline int Token (const char **at, const char *end, char out[MAX_VALUE])
{
	const char	*p = *at;
	int			n = 0, quoted;

	while (p < end && *p && (byte)*p <= ' ')
		p++;
	if (p == end || !*p)
		return 0;
	quoted = *p == '"';
	if (quoted)
		p++;
	while (p < end && *p && (quoted ? *p != '"' : (byte)*p > ' '))
	{
		if (n < MAX_VALUE - 1)
			out[n++] = *p;
		p++;
		if (!quoted && (out[0] == '{' || out[0] == '}'))
			break;
	}
	out[n] = 0;
	if (quoted)
	{
		if (p == end || !*p)
			return 0;
		p++;
	}
	*at = p;
	return 1;
}

static inline const char **Field (entity_t *e, int key)
{
	return (const char **)((char *)e + keys[key].at);
}

// 1 for an entity, 0 at the end, -1 for what isn't one.  Values go to text, which moves on.
static inline int NextEntity (const char **at, const char *end, entity_t *e, char **text)
{
	char	key[MAX_VALUE], value[MAX_VALUE];
	size_t	i;

	memset (e, 0, sizeof(*e));
	for (i=0 ; i<NUM_KEYS ; i++)
		*Field (e, i) = "";
	e->linked = -1;
	if (!Token (at, end, key))
	{
		while (*at < end && **at && (byte)**at <= ' ')
			(*at)++;
		return *at == end || !**at ? 0 : -1;
	}
	if (strcmp (key, "{"))
		return -1;
	for ( ; ; )
	{
		if (!Token (at, end, key))
			return -1;
		if (!strcmp (key, "}"))
		{
			e->flags = (int)strtol (e->spawnflags, NULL, 10);
			return 1;
		}
		if (!Token (at, end, value))
			return -1;
		for (i=0 ; i<NUM_KEYS ; i++)
			if (!strcmp (key, keys[i].key))
			{
				*Field (e, i) = strcpy (*text, value);
				*text += strlen (value) + 1;
			}
	}
}

// NULL, or what's wrong with them.  What's in list is the caller's to free either way.
static inline const char *ReadEntities (const char *at, size_t length, entities_t *list)
{
	const char	*end = at + length;
	char		*text;
	int			status;

	list->e = malloc (MAX_ENTITIES * sizeof(entity_t));
	text = list->text = malloc (length + 2);	// a value's end takes no more room than its quotes did
	if (!list->e || !text)
		return "not enough memory";
	while ((status = NextEntity (&at, end, &list->e[list->num], &text)) > 0)
		if (++list->num == MAX_ENTITIES)
			return "too many entities";
	if (status < 0)
		return "broken entities";
	if (!list->num || strcmp (list->e[0].classname, "worldspawn"))
		return "no worldspawn";
	return NULL;
}

static inline int Vector (const char *text, float out[3])
{
	int		i;

	out[0] = out[1] = out[2] = 0;
	if (sscanf (text, "%f %f %f", &out[0], &out[1], &out[2]) != 3)
		return 0;
	for (i=0 ; i<3 ; i++)
		if (!(fabsf (out[i]) < 65536))
			return 0;
	return 1;
}

// Quake II reads 0 as none given, as Quake does
static inline float Number (const char *text, float none)
{
	float	f = atof (text);

	return f && fabsf (f) < 1e6 ? f : none;
}

// Whoever Quake's find would come to first, or -1
static inline int Named (const entities_t *list, const char *name)
{
	int		i;

	if (name[0])
		for (i=0 ; i<list->num ; i++)
			if (!strcmp (list->e[i].targetname, name))
				return i;
	return -1;
}

static inline int Killed (const entities_t *list, const entity_t *e)
{
	int		i;

	if (e->targetname[0])
		for (i=0 ; i<list->num ; i++)
			if (!strcmp (list->e[i].killtarget, e->targetname))
				return 1;
	return 0;
}

static inline int IsCorner (const entity_t *e)
{
	float	origin[3];

	return !strcmp (e->classname, "path_corner") && e->targetname[0] && Vector (e->origin, origin);
}

/*
Which corner each corner goes on to.  Quake's trains can't jump from one to
the next, nor stop for good where there's none.
*/
static inline void LinkCorners (entities_t *list)
{
	int		i, next;

	for (i=0 ; i<list->num ; i++)
	{
		if (!IsCorner (&list->e[i]) || Killed (list, &list->e[i]))
			continue;
		next = Named (list, list->e[i].target);
		if (next >= 0 && IsCorner (&list->e[next]) && !(list->e[next].flags & 1))
			list->e[i].linked = next;
	}
}

static inline int TrainRuns (const entities_t *list, const entity_t *e)
{
	int		i, at = Named (list, e->target);

	for (i=0 ; i<=list->num && at >= 0 ; i++)
		at = list->e[at].linked;
	return at >= 0;			// round and round
}

// a map's own models: both games start each with its bounds
typedef struct
{
	const byte	*data;
	int			size, count;
} models_t;

static inline const byte *ModelRecord (const models_t *models, int i)
{
	return models->data + (size_t)i * models->size;
}

static inline int BrushModel (const models_t *models, const entity_t *e)
{
	char	*end;
	long	model;

	// Quake looks up the exact precached name, including the '*'.
	if (e->model[0] != '*' || e->model[1] < '1' || e->model[1] > '9')
		return 0;
	model = strtol (e->model + 1, &end, 10);
	if (*end)
		return 0;

	return model > 0 && model < models->count ? model : 0;
}

/*
Quake's doors that touch open as one, and it ends the game over a group whose
doors don't each touch all the others.  A group that's all worked from
elsewhere needn't be one: each has the name that's called.  -2 for doors that
can't be Quake's.
*/
static inline void LinkDoors (const models_t *models, entities_t *list)
{
	const byte	*a, *b;
	int			*doors, *group;
	int			i, j, axis, num = 0, first, size, named, touches;

	doors = malloc (list->num * 2 * sizeof(int));
	if (!doors)
		return;				// and they all stand still
	group = doors + list->num;
	for (i=0 ; i<list->num ; i++)
		if (!strcmp (list->e[i].classname, "func_door") && BrushModel (models, &list->e[i]))
		{
			list->e[i].linked = -2;
			doors[num++] = i;
		}
	for (first=0 ; first<num ; first++)
	{
		if (list->e[doors[first]].linked != -2)
			continue;
		size = 1;
		group[0] = doors[first];
		list->e[group[0]].linked = first;
		named = touches = 0;
		for (i=0 ; i<size ; i++)
		{
			named += list->e[group[i]].targetname[0] != 0;
			a = ModelRecord (models, BrushModel (models, &list->e[group[i]]));
			for (j=0 ; j<num ; j++)
			{
				if (doors[j] == group[i])
					continue;
				b = ModelRecord (models, BrushModel (models, &list->e[doors[j]]));
				for (axis=0 ; axis<3 ; axis++)		// each a unit wider all round than the file says
					if (Float (a + axis*4) - 1 > Float (b + 12 + axis*4) + 1 || Float (b + axis*4) - 1 > Float (a + 12 + axis*4) + 1)
						break;
				if (axis < 3)
					continue;
				touches++;
				if (list->e[doors[j]].linked == -2)
				{
					list->e[doors[j]].linked = first;
					group[size++] = doors[j];
				}
			}
		}
		if (named != size && (named || touches != size * (size - 1)))
			for (i=0 ; i<size ; i++)
				list->e[group[i]].linked = -1;
	}
	free (doors);
}

static inline void Count (mapclasses_t *seen, const char *name, mapuse_t use)
{
	mapclass_t	*k;
	int			i;

	for (i=0, k=seen->kinds ; i<seen->num ; i++, k++)
		if (k->use == use && !strncmp (k->name, name, sizeof(k->name) - 1))
			break;
	if (i == seen->num)
	{
		if (i == MAP_CLASSES)
			return;
		snprintf (k->name, sizeof(k->name), "%.31s", name);
		k->use = use;
		seen->num++;
	}
	k->count++;
}

static inline void PutPair (buf_t *b, const char *key, const char *value)
{
	if (!value[0])
		return;
	PutText (b, "\"");
	PutText (b, key);
	PutText (b, "\" \"");
	PutText (b, value);
	PutText (b, "\"\n");
}

static inline void PutNumber (buf_t *b, const char *key, float f)
{
	char	text[32];

	snprintf (text, sizeof(text), "%g", f);
	PutPair (b, key, text);
}

static inline void PutVector (buf_t *b, const char *key, const float v[3])
{
	char	text[96];

	snprintf (text, sizeof(text), "%g %g %g", v[0], v[1], v[2]);
	PutPair (b, key, text);
}

// Opens one: whoever does closes it
static inline void PutClass (buf_t *b, const char *name, int flags)
{
	PutText (b, "{\n");
	PutPair (b, "classname", name);
	if (flags)
		PutNumber (b, "spawnflags", flags);
}

// What it's worked by and what it works, and which way it faces
static inline void PutLinks (buf_t *b, const entity_t *e)
{
	float	angles[3];

	PutPair (b, "target", e->target);
	PutPair (b, "targetname", e->targetname);
	PutPair (b, "killtarget", e->killtarget);
	PutPair (b, "message", e->message);
	if (Number (e->delay, 0) > 0)
		PutNumber (b, "delay", Number (e->delay, 0));
	if (Vector (e->angles, angles))
		PutVector (b, "angles", angles);
	else if (Number (e->angle, 0))
		PutNumber (b, "angle", Number (e->angle, 0));
}

static inline void PutFacing (buf_t *b, const char *key, const entity_t *e)
{
	float	angles[3];

	if (!Vector (e->angles, angles))
	{
		angles[0] = angles[2] = 0;
		angles[1] = Number (e->angle, 0);
	}
	PutVector (b, key, angles);
}

/*
Room for one of Quake's pickups, which are larger, as near as can be to where
the map's own was: its box from mins, 32 wide and 56 high, whose middle is meant
to be over origin.  Comes back as Quake's origin.  One that floats stays there.
*/
static inline int FitPickup (const cworld_t *world, const float mins[3], float origin[3], int floats)
{
	cquery_t	line, box;
	ctrace_t	trace;
	int			away, x, y, up, i;

	memset (&line, 0, sizeof(line));
	line.mask = box.mask = Collide_Mask (Collide_Format (world), CLIP_PROJECTILE);
	memcpy (line.start, origin, sizeof(line.start));
	memcpy (box.mins, mins, sizeof(box.mins));
	for (i=0 ; i<3 ; i++)
		box.maxs[i] = mins[i] + (i < 2 ? 32 : 56);
	for (away=0 ; away<=24 ; away+=4)
		for (up=0 ; up<=16 ; up+=8)
			for (x=-1 ; x<=1 ; x++)
				for (y=-1 ; y<=1 ; y++)
				{
					if (!away && (x || y))
						continue;
					line.end[0] = line.start[0] + x*away;
					line.end[1] = line.start[1] + y*away;
					line.end[2] = line.start[2];
					box.start[0] = line.end[0] - (mins[0] + 16);
					box.start[1] = line.end[1] - (mins[1] + 16);
					box.start[2] = line.end[2] - 15 - mins[2] + up;		// from as low as its own reached
					memcpy (box.end, box.start, sizeof(box.end));
					box.start[2] += 6;									// Quake lifts it, then lets it fall
					if (!Collide_TraceWorld (world, &line, &trace) || trace.startsolid || trace.fraction < 1)
						continue;
					if (!Collide_TraceWorld (world, &box, &trace) || trace.startsolid)
						continue;
					memcpy (origin, box.end, sizeof(box.end));
					if (floats)
						return 1;
					// Quake takes away what has no floor within 256.  In the others it falls the whole way.
					box.end[2] -= 65536;
					if (Collide_TraceWorld (world, &box, &trace) && trace.fraction < 1 && origin[2] - trace.endpos[2] > 200)
						origin[2] = trace.endpos[2] + 1;
					return 1;
				}
	return 0;
}

/*
==============================================================================

THE WHOLE MAP

==============================================================================
*/

// The lumps as a whole BSP2: malloc'd, in *out.  0 if there wasn't the memory for it or for one of them.
static inline int PutFile (const buf_t lumps[NUM_OUTPUT], void **out, int *length)
{
	buf_t	file = {0};
	size_t	at = 4 + NUM_OUTPUT*8;
	int		i;

	Put (&file, "BSP2", 4);
	for (i=0 ; i<NUM_OUTPUT ; i++)
	{
		if (lumps[i].failed || lumps[i].size > 0x7fffffff - at - 4)
			file.failed = 1;
		PutInt (&file, (int)at);
		PutInt (&file, (int)lumps[i].size);
		at += (lumps[i].size + 3) & ~(size_t)3;
	}
	for (i=0 ; i<NUM_OUTPUT ; i++)
	{
		Put (&file, lumps[i].data, lumps[i].size);
		Put (&file, NULL, (4 - (lumps[i].size & 3)) & 3);
	}
	*out = file.data;
	*length = (int)file.size;
	return !file.failed;
}

// The entities of what PutFile made: malloc'd
static inline char *CopyEntities (const byte *bsp)
{
	int		length = Int (bsp + 8 + O_ENTITIES*8);
	char	*text = malloc (length);

	if (text)
		memcpy (text, bsp + Int (bsp + 4 + O_ENTITIES*8), length);		// closed already
	return text;
}

#endif
