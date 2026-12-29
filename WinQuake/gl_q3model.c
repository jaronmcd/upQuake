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
gl_q3model.c -- Quake III's models, for what a player of its game sees in any map

After id's renderer/tr_model.c and tr_mesh.c, and cgame/cg_players.c,
cg_weapons.c and cg_ents.c for how a body, a gun and a pickup are put
together, from https://github.com/id-Software/Quake-III-Arena at revision
dbe4ddb10315479fc00086f08e25d968b4b43c49.

What it draws is in the map's own space, turned here, so that a shader's
reflections see the eye where it is.  An entity's model is named for the
thing and not for a file: gameplay.h has the names.
*/

#include "quakedef.h"
#include "gameplay.h"
#include "gl_q3model.h"

/*
==============================================================================

MD3

==============================================================================
*/

typedef struct {short xyz[3]; byte lat, lng;} md3vert_t;

typedef struct
{
	char		name[64];
	q3skin_t	*skin;
	int			numverts, numindexes;
	unsigned	*indexes;
	float		(*st)[2];
	md3vert_t	*verts;				// numverts for each frame
} md3surface_t;

typedef struct {char name[64]; float origin[3], axis[3][3];} md3tag_t;

struct q3md3_s
{
	char			name[MAX_QPATH];
	qboolean		good;
	int				numframes, numtags, numsurfaces;
	vec3_t			mins, maxs;		// the first frame's
	md3tag_t		*tags;			// numtags for each frame
	md3surface_t	*surfaces;
	struct q3md3_s	*next;
};

#define	MD3_FRAME	56
#define	MD3_TAG		112
#define	MD3_SURFACE	108
#define	MD3_SHADER	68

static int Long (const byte *p)
{
	return (int)(p[0] | p[1]<<8 | p[2]<<16 | (unsigned)p[3]<<24);
}

static float Float (const byte *p)
{
	union {int i; float f;} u;

	u.i = Long (p);
	return isfinite (u.f) ? u.f : 0;
}

static qboolean Holds (int length, int at, int num, int size)
{
	return at >= 0 && num >= 0 && at <= length && num <= (length - at) / size;
}

static void *Room (int num, int size)
{
	void	*p = calloc (num ? num : 1, size);

	if (!p)
		Sys_Error ("R_Q3Md3: out of memory");
	return p;
}

static qboolean ReadSurface (md3surface_t *s, const byte *data, int length, int frames)
{
	int			numshaders, tris, shaders, st, verts, i, j;

	if (length < MD3_SURFACE || Long (data + 72) != frames)
		return false;
	memcpy (s->name, data + 4, 63);
	numshaders = Long (data + 76);
	s->numverts = Long (data + 80);
	s->numindexes = Long (data + 84);
	tris = Long (data + 88);
	shaders = Long (data + 92);
	st = Long (data + 96);
	verts = Long (data + 100);
	if (s->numverts <= 0 || s->numverts > 65536 || s->numindexes <= 0 || s->numindexes > 65536
		|| !Holds (length, tris, s->numindexes, 12) || !Holds (length, shaders, numshaders, MD3_SHADER)
		|| !Holds (length, st, s->numverts, 8) || !Holds (length, verts, frames, s->numverts * 8))
		return false;
	s->numindexes *= 3;
	s->indexes = Room (s->numindexes, sizeof(*s->indexes));
	for (i=0 ; i<s->numindexes ; i++)
	{
		s->indexes[i] = Long (data + tris + i*4);
		if (s->indexes[i] >= (unsigned)s->numverts)
			return false;
	}
	s->st = Room (s->numverts, sizeof(*s->st));
	for (i=0 ; i<s->numverts ; i++)
		for (j=0 ; j<2 ; j++)
			s->st[i][j] = Float (data + st + i*8 + j*4);
	s->verts = Room (s->numverts * frames, sizeof(*s->verts));
	for (i=0 ; i<s->numverts*frames ; i++)
	{
		const byte	*v = data + verts + i*8;

		for (j=0 ; j<3 ; j++)
			s->verts[i].xyz[j] = (short)(v[j*2] | v[j*2+1]<<8);
		s->verts[i].lat = v[7];
		s->verts[i].lng = v[6];
	}
	if (numshaders > 0 && data[shaders])
	{
		char	name[65];

		memcpy (name, data + shaders, 64);
		name[64] = 0;
		s->skin = R_Quake3Skin (name, false);
	}
	return true;
}

static qboolean ReadMd3 (q3md3_t *m, const byte *data, int length)
{
	int		frames, tags, surfaces, i, j, end;

	if (length < 108 || memcmp (data, "IDP3", 4) || Long (data + 4) != 15)
		return false;
	m->numframes = Long (data + 76);
	m->numtags = Long (data + 80);
	m->numsurfaces = Long (data + 84);
	frames = Long (data + 92);
	tags = Long (data + 96);
	surfaces = Long (data + 100);
	if (m->numframes < 1 || m->numframes > 1024 || m->numtags < 0 || m->numtags > 16 || m->numsurfaces < 0 || m->numsurfaces > 32
		|| !Holds (length, frames, m->numframes, MD3_FRAME) || !Holds (length, tags, m->numframes * m->numtags, MD3_TAG)
		|| !Holds (length, surfaces, 0, 1))
		return false;
	for (i=0 ; i<3 ; i++)
	{
		m->mins[i] = Float (data + frames + i*4);
		m->maxs[i] = Float (data + frames + 12 + i*4);
	}
	m->tags = Room (m->numframes * m->numtags, sizeof(*m->tags));
	for (i=0 ; i<m->numframes*m->numtags ; i++)
	{
		const byte	*t = data + tags + i*MD3_TAG;

		memcpy (m->tags[i].name, t, 63);
		for (j=0 ; j<3 ; j++)
			m->tags[i].origin[j] = Float (t + 64 + j*4);
		for (j=0 ; j<9 ; j++)
			m->tags[i].axis[j/3][j%3] = Float (t + 76 + j*4);
	}
	m->surfaces = Room (m->numsurfaces, sizeof(*m->surfaces));
	for (i=0 ; i<m->numsurfaces ; i++)
	{
		if (!Holds (length, surfaces, 1, MD3_SURFACE))
			return false;
		end = Long (data + surfaces + 104);
		if (end < MD3_SURFACE || !Holds (length, surfaces, 1, end) || !ReadSurface (&m->surfaces[i], data + surfaces, end, m->numframes))
			return false;
		surfaces += end;
	}
	return true;
}

q3md3_t *R_Q3Md3 (const char *name)
{
	static q3md3_t	*models;
	q3md3_t	*m;
	byte	*data;
	int		length;

	if (!name || !name[0])
		return NULL;
	for (m=models ; m ; m=m->next)
		if (!strcmp (m->name, name))
			return m->good ? m : NULL;
	m = Room (1, sizeof(*m));		// one that can't be had isn't asked for again
	snprintf (m->name, sizeof(m->name), "%s", name);
	m->next = models;
	models = m;
	data = Quake3_LoadFile (name, &length);
	if (data)
	{
		m->good = ReadMd3 (m, data, length);
		if (!m->good)
			Con_Printf ("%s isn't a model that can be drawn\n", name);
	}
	free (data);
	return m->good ? m : NULL;
}

/*
==============================================================================

PLACES

==============================================================================
*/

void R_Q3Place (const vec3_t origin, const vec3_t angles, q3place_t *out)
{
	vec3_t	right, turn;
	int		i;

	VectorCopy (angles, turn);
	VectorCopy (origin, out->origin);
	AngleVectors (turn, out->axis[0], right, out->axis[2]);
	for (i=0 ; i<3 ; i++)
		out->axis[1][i] = -right[i];
}

void R_Q3Turn (q3place_t *place, float degrees)
{
	float	c = cos (degrees * M_PI / 180), s = sin (degrees * M_PI / 180), y, z;
	int		i;

	for (i=0 ; i<3 ; i++)
	{
		y = place->axis[1][i];
		z = place->axis[2][i];
		place->axis[1][i] = y*c + z*s;
		place->axis[2][i] = z*c - y*s;
	}
}

// By angles of its own, as well
static void TurnBy (q3place_t *place, const vec3_t angles)
{
	q3place_t	by, was = *place;
	int			i, j;

	R_Q3Place (vec3_origin, angles, &by);
	for (i=0 ; i<3 ; i++)
		for (j=0 ; j<3 ; j++)
			place->axis[i][j] = by.axis[i][0]*was.axis[0][j] + by.axis[i][1]*was.axis[1][j] + by.axis[i][2]*was.axis[2][j];
}

static void Scale (q3place_t *place, float scale)
{
	int		i;

	for (i=0 ; i<3 ; i++)
		VectorScale (place->axis[i], scale, place->axis[i]);
}

static void Along (const q3place_t *place, const vec3_t by, vec3_t out)
{
	int		i;

	for (i=0 ; i<3 ; i++)
		out[i] = place->origin[i] + by[0]*place->axis[0][i] + by[1]*place->axis[1][i] + by[2]*place->axis[2][i];
}

qboolean R_Q3Tag (const q3md3_t *m, int frame, int old, float back, const char *name, q3place_t *place)
{
	const md3tag_t	*a, *b;
	q3place_t	was = *place;
	vec3_t		at, axis;
	int			i, j, k;

	for (i=0 ; i<m->numtags && strcmp (m->tags[i].name, name) ; i++)
		;
	if (i == m->numtags)
		return false;
	a = &m->tags[bound (0, frame, m->numframes - 1) * m->numtags + i];
	b = &m->tags[bound (0, old, m->numframes - 1) * m->numtags + i];
	for (j=0 ; j<3 ; j++)
		at[j] = a->origin[j] + (b->origin[j] - a->origin[j]) * back;
	Along (&was, at, place->origin);
	for (i=0 ; i<3 ; i++)
	{
		for (j=0 ; j<3 ; j++)
			axis[j] = a->axis[i][j] + (b->axis[i][j] - a->axis[i][j]) * back;
		VectorNormalize (axis);
		for (k=0 ; k<3 ; k++)
			place->axis[i][k] = axis[0]*was.axis[0][k] + axis[1]*was.axis[1][k] + axis[2]*was.axis[2][k];
	}
	return true;
}

/*
==============================================================================

DRAWING

==============================================================================
*/

typedef struct q3bodyskin_s {char surface[64]; q3skin_t *skin;} bodyskin_t;		// the last has none

typedef enum {PASS_ALL, PASS_SOLID, PASS_LATER} pass_t;

static pass_t	pass;

static const q3look_t *Look (void)
{
	static q3look_t	look;

	VectorCopy (r_origin, look.origin);
	VectorCopy (vpn, look.forward);
	VectorCopy (vright, look.right);
	VectorCopy (vup, look.up);
	return &look;
}

static q3vert_t *Corners (int num)
{
	static q3vert_t	*corners;
	static int		room;

	if (num > room)
	{
		corners = realloc (corners, num * sizeof(*corners));
		if (!corners)
			Sys_Error ("R_Q3DrawMd3: out of memory");
		room = num;
	}
	return corners;
}

static void Normal (const md3vert_t *v, vec3_t out)
{
	static float	sines[256];
	int		i;

	if (!sines[64])
		for (i=0 ; i<256 ; i++)
			sines[i] = sin (i * M_PI / 128);
	out[0] = sines[(v->lat + 64) & 255] * sines[v->lng];
	out[1] = sines[v->lat] * sines[v->lng];
	out[2] = sines[(v->lng + 64) & 255];
}

void R_Q3Light (vec3_t at, q3paint_t *paint)
{
	static const vec3_t	above = {0.35, 0.25, 0.9};
	vec3_t		tint, off;
	dlight_t	*dl;
	float		light, more, length;
	int			i, j;

	light = R_LightPoint (at) / 200.0;
	R_LightPointTint (tint);
	for (j=0 ; j<3 ; j++)
	{
		paint->ambient[j] = light * tint[j] * 0.55;
		paint->directed[j] = light * tint[j] * 0.65;
	}
	VectorCopy (above, paint->towards);
	for (i=0, dl=cl_dlights ; i<MAX_DLIGHTS ; i++, dl++)
	{
		if (dl->die < cl.time || !dl->radius)
			continue;
		VectorSubtract (dl->origin, at, off);
		length = Length (off);
		more = (dl->radius - length) / 200;
		if (more > 0)
			for (j=0 ; j<3 ; j++)
				paint->ambient[j] += more * (dl->color[0] || dl->color[1] || dl->color[2] ? dl->color[j] : 1);
	}
	VectorNormalize (paint->towards);
}

static byte Shade (float f)
{
	return f >= 1 ? 255 : f <= 0 ? 0 : (byte)(f * 255);
}

void R_Q3DrawMd3 (const q3md3_t *m, int frame, int old, float back, const q3place_t *place, const q3paint_t *paint)
{
	const md3surface_t	*s;
	const bodyskin_t	*b;
	const md3vert_t		*to, *from;
	const q3skin_t		*skin;
	q3vert_t	*out;
	vec3_t		at, na, nb;
	float		facing;
	int			i, j, k;

	if (!m)
		return;
	frame = bound (0, frame, m->numframes - 1);
	old = bound (0, old, m->numframes - 1);
	for (i=0, s=m->surfaces ; i<m->numsurfaces ; i++, s++)
	{
		skin = paint->skin ? paint->skin : s->skin;
		for (b=paint->skin ? NULL : paint->skins ; b && b->skin ; b++)
			if (!strcmp (b->surface, s->name))
			{
				skin = b->skin;
				break;
			}
		if (!skin || (pass != PASS_ALL && R_Quake3SkinCovers (skin) != (pass == PASS_SOLID)))
			continue;
		out = Corners (s->numverts);
		memset (out, 0, s->numverts * sizeof(*out));
		to = s->verts + frame * s->numverts;
		from = s->verts + old * s->numverts;
		for (j=0 ; j<s->numverts ; j++, to++, from++, out++)
		{
			for (k=0 ; k<3 ; k++)
				at[k] = (to->xyz[k] + (from->xyz[k] - to->xyz[k]) * back) / 64;
			Along (place, at, out->xyz);
			Normal (to, na);
			if (back)
			{
				Normal (from, nb);
				for (k=0 ; k<3 ; k++)
					na[k] += (nb[k] - na[k]) * back;
			}
			for (k=0 ; k<3 ; k++)
				out->normal[k] = na[0]*place->axis[0][k] + na[1]*place->axis[1][k] + na[2]*place->axis[2][k];
			VectorNormalize (out->normal);
			facing = DotProduct (out->normal, paint->towards);
			if (facing < 0)
				facing = 0;
			for (k=0 ; k<3 ; k++)
				out->color[k] = Shade (paint->ambient[k] + paint->directed[k] * facing);
			out->color[3] = 255;
			out->st[0] = s->st[j][0];
			out->st[1] = s->st[j][1];
		}
		R_Quake3DrawMesh (skin, Corners (0), s->numverts, s->indexes, s->numindexes, Look (), paint->entity, paint->began);
	}
}

static const unsigned	square[6] = {0, 1, 2, 0, 2, 3};

void R_Q3Sprite (const q3skin_t *skin, const vec3_t at, float radius, float turn, const byte *color, double began)
{
	q3vert_t	v[4];
	float		c = cos (turn * M_PI / 180) * radius, s = sin (turn * M_PI / 180) * radius, x, y;
	int			i, k;

	memset (v, 0, sizeof(v));
	for (i=0 ; i<4 ; i++)
	{
		x = i == 0 || i == 3 ? -1 : 1;
		y = i < 2 ? 1 : -1;
		for (k=0 ; k<3 ; k++)
		{
			v[i].xyz[k] = at[k] + vright[k] * (x*c - y*s) + vup[k] * (x*s + y*c);
			v[i].normal[k] = -vpn[k];
		}
		v[i].st[0] = x > 0;
		v[i].st[1] = y < 0;
		memcpy (v[i].color, color, 4);
	}
	R_Quake3DrawMesh (skin, v, 4, square, 6, Look (), color, began);
}

// From one end to the other, s of its picture long
void R_Q3Ribbon (const q3skin_t *skin, const vec3_t from, const vec3_t to, const vec3_t side, float width, float s, const byte *color)
{
	q3vert_t	v[4];
	int			i, k;

	memset (v, 0, sizeof(v));
	for (i=0 ; i<4 ; i++)
	{
		for (k=0 ; k<3 ; k++)
		{
			v[i].xyz[k] = (i < 2 ? from : to)[k] + side[k] * (i == 0 || i == 3 ? width : -width);
			v[i].normal[k] = -vpn[k];
		}
		v[i].st[0] = i < 2 ? 0 : s;
		v[i].st[1] = i == 1 || i == 2;
		memcpy (v[i].color, color, 4);
	}
	R_Quake3DrawMesh (skin, v, 4, square, 6, Look (), color, 0);
}

/*
==============================================================================

THE BODY'S FILES

==============================================================================
*/

#define	BODY		"models/players/sarge/"

static struct {int first, num, loop; float fps; qboolean back;} anims[NUM_Q3ANIMS];
static q3md3_t		*lower, *upper, *head;
static bodyskin_t	skins[3][16];

static void ReadSkins (bodyskin_t *out, const char *name)
{
	int		num = 0, length;
	char	*text = Quake3_LoadFile (name, &length), *line, *next, *comma;

	for (line=text ; line && num < 15 ; line=next)
	{
		next = strpbrk (line, "\r\n");
		if (next)
			*next++ = 0;
		comma = strchr (line, ',');
		if (!comma || !comma[1])
			continue;
		*comma++ = 0;
		while (*comma == ' ')
			comma++;
		snprintf (out[num].surface, sizeof(out[num].surface), "%s", line);
		out[num++].skin = R_Quake3Skin (comma, false);
	}
	free (text);
}

static qboolean Body (void)
{
	static qboolean	asked;
	char	*text, *at;
	int		i, skip = 0, length;

	if (asked)
		return lower && upper && head;
	asked = true;
	text = Quake3_LoadFile (BODY "animation.cfg", &length);
	for (i=0, at=text ; at && i<Q3A_LEGS_TURN+1 ; )
	{
		at = COM_Parse (at);
		if (!at || com_token[0] < '0' || com_token[0] > '9')
			continue;
		anims[i].first = atoi (com_token);
		if (!(at = COM_Parse (at)))
			break;
		anims[i].num = max (1, atoi (com_token));
		if (!(at = COM_Parse (at)))
			break;
		anims[i].loop = bound (0, atoi (com_token), anims[i].num);
		if (!(at = COM_Parse (at)))
			break;
		anims[i].fps = atof (com_token) > 0 ? atof (com_token) : 1;
		if (i == Q3A_LEGS_WALKCR)		// the legs' file has none of the arms' own
			skip = anims[i].first - anims[Q3A_TORSO_GESTURE].first;
		if (i >= Q3A_LEGS_WALKCR)
			anims[i].first -= skip;
		i++;
	}
	free (text);
	for ( ; i<NUM_Q3ANIMS ; i++)
	{
		anims[i].num = 1;
		anims[i].fps = 1;
	}
	anims[Q3A_LEGS_BACKCR] = anims[Q3A_LEGS_WALKCR];
	anims[Q3A_LEGS_BACKWALK] = anims[Q3A_LEGS_WALK];
	anims[Q3A_LEGS_BACKCR].back = anims[Q3A_LEGS_BACKWALK].back = true;
	lower = R_Q3Md3 (BODY "lower.md3");
	upper = R_Q3Md3 (BODY "upper.md3");
	head = R_Q3Md3 (BODY "head.md3");
	ReadSkins (skins[0], BODY "lower_default.skin");
	ReadSkins (skins[1], BODY "upper_default.skin");
	ReadSkins (skins[2], BODY "head_default.skin");
	return lower && upper && head;
}

static int FrameAt (int anim, int n)
{
	if (n >= anims[anim].num)
		n = anims[anim].loop ? anims[anim].num - anims[anim].loop + (n - anims[anim].num) % anims[anim].loop : anims[anim].num - 1;
	return anims[anim].first + (anims[anim].back ? anims[anim].num - 1 - n : n);
}

void R_Q3Animate (q3lerp_t *l, int anim)
{
	int		which = anim & ~Q3A_TOGGLE, n;
	double	t;

	if (which < 0 || which >= NUM_Q3ANIMS)
		which = 0;
	if (l->anim != anim || cl.time < l->start)
	{
		l->from = l->start ? l->frame : FrameAt (which, 0);
		l->anim = anim;
		l->start = cl.time;
	}
	t = (cl.time - l->start) * anims[which].fps;
	n = t < 100000 ? (int)t : 0;
	l->back = 1 - (t - n);
	l->back = bound (0, l->back, 1);
	l->old = n ? FrameAt (which, n - 1) : l->from;
	l->frame = FrameAt (which, n);
}

/*
==============================================================================

GUNS

==============================================================================
*/

static const struct {const char *file; float light[3];} guns[NUM_Q3WEAPONS] =
{
	{NULL, {0, 0, 0}}, {"gauntlet/gauntlet", {0.6, 0.6, 1}}, {"machinegun/machinegun", {1, 1, 0}}, {"shotgun/shotgun", {1, 1, 0}},
	{"grenadel/grenadel", {1, 0.7, 0}}, {"rocketl/rocketl", {1, 0.75, 0}}, {"lightning/lightning", {0.6, 0.6, 1}},
	{"railgun/railgun", {1, 0.5, 0}}, {"plasma/plasma", {0.6, 0.6, 1}}, {"bfg/bfg", {1, 0.7, 1}},
};

typedef struct
{
	model_t		*model;
	double		seen, flash, spun;			// when it was last drawn, fired, and its barrel began or stopped
	int			weapon;						// that fired
	q3lerp_t	legs, torso;
	float		legsyaw, torsoyaw, torsopitch, barrel;
	qboolean	legsturn, torsoturn, torsotilt, spinning;
	vec3_t		muzzle, was;
	double		muzzled, wastime;
	vec3_t		velocity;
} actor_t;

static actor_t	actors[MAX_EDICTS], ownactor;

void R_Q3NewMap (void)
{
	memset (actors, 0, sizeof(actors));
	memset (&ownactor, 0, sizeof(ownactor));
}

void R_Q3Flash (int entnum, int weapon)
{
	if (entnum <= 0 || entnum >= MAX_EDICTS || weapon <= 0 || weapon >= NUM_Q3WEAPONS)
		return;
	actors[entnum].flash = cl.time;
	actors[entnum].weapon = weapon;
}

qboolean R_Q3Muzzle (int entnum, vec3_t out)
{
	const actor_t	*a = entnum == cl.viewentity && !chase_active.value ? &ownactor : entnum > 0 && entnum < MAX_EDICTS ? &actors[entnum] : NULL;

	if (!a || !a->muzzled || cl.time < a->muzzled || cl.time - a->muzzled > 0.1)
		return false;
	VectorCopy (a->muzzle, out);
	return true;
}

void R_Q3FlashLight (int weapon, const vec3_t at, int key)
{
	dlight_t	*dl;

	if (weapon <= 0 || weapon >= NUM_Q3WEAPONS)
		return;
	dl = CL_AllocDlight (key);
	VectorCopy (at, dl->origin);
	dl->radius = 200 + (rand () & 31);
	dl->die = cl.time + 0.05;
	VectorCopy (guns[weapon].light, dl->color);
}

static q3md3_t *GunPart (int weapon, const char *part)
{
	return R_Q3Md3 (va ("models/weapons2/%s%s.md3", guns[weapon].file, part));
}

// On what holds it, whose tag_weapon place is
static void DrawGun (int weapon, q3place_t place, q3paint_t *paint, actor_t *a, int entnum, qboolean firing, int powers)
{
	static const char	*const over[2][2] = {{"powerups/quadWeapon", "powerups/battleWeapon"}, {"powerups/regen", "powerups/invisibility"}};
	q3md3_t		*gun, *part;
	q3place_t	at;
	q3paint_t	flash;
	double		since;
	int			i;

	if (weapon <= 0 || weapon >= NUM_Q3WEAPONS || !(gun = GunPart (weapon, "")))
		return;
	part = GunPart (weapon, "_barrel");
	at = place;
	if (part && R_Q3Tag (gun, 0, 0, 0, "tag_barrel", &at))
	{	// 0.9 degrees each thousandth of a second, and a second to stop in
		float	angle;

		since = cl.time - a->spun;
		angle = a->barrel + (a->spinning ? since * 900 : min (since, 1) * 450 * (2 - min (since, 1)));
		if (a->spinning != firing)
		{
			a->barrel = fmod (angle, 360);
			a->spun = cl.time;
			a->spinning = firing;
		}
		R_Q3Turn (&at, angle);
	}
	else
		part = NULL;
	if (powers & 1<<Q3P_INVIS)
		paint->skin = R_Quake3Skin (over[1][1], false);
	R_Q3DrawMd3 (gun, 0, 0, 0, &place, paint);
	R_Q3DrawMd3 (part, 0, 0, 0, &at, paint);
	for (i=0 ; i<2 && !(powers & 1<<Q3P_INVIS) ; i++)
		if (powers & 1<<(i ? Q3P_BATTLESUIT : Q3P_QUAD))
		{
			paint->skin = R_Quake3Skin (over[0][i], false);
			R_Q3DrawMd3 (gun, 0, 0, 0, &place, paint);
			R_Q3DrawMd3 (part, 0, 0, 0, &at, paint);
		}
	paint->skin = NULL;

	at = place;
	if (!R_Q3Tag (gun, 0, 0, 0, "tag_flash", &at))
		return;
	VectorCopy (at.origin, a->muzzle);
	a->muzzled = cl.time;
	since = cl.time - actors[entnum].flash;
	if (!(firing && (weapon == Q3W_LIGHTNING || weapon == Q3W_GAUNTLET))
		&& (!actors[entnum].flash || actors[entnum].weapon != weapon || since < 0 || since > max (Q3_FLASHTIME, host_frametime)))
		return;
	flash = *paint;
	flash.entity[0] = weapon == Q3W_RAILGUN ? 0 : 255;
	flash.entity[1] = weapon == Q3W_RAILGUN ? 0 : 255;
	R_Q3Turn (&at, (rand () % 200) / 10.0 - 10);
	R_Q3DrawMd3 (GunPart (weapon, "_flash"), 0, 0, 0, &at, &flash);
}

static void Begin (q3paint_t *paint, vec3_t at)
{
	memset (paint, 0, sizeof(*paint));
	memset (paint->entity, 255, sizeof(paint->entity));
	R_Q3Light (at, paint);
}

void R_Q3DrawGun (entity_t *gun)
{
	const char	*name = gun->model->name;
	q3md3_t		*hand;
	q3place_t	place;
	q3paint_t	paint;
	vec3_t		angles;
	int			weapon, i, frame[2], n, powers = 0;

	if (strncmp (name, Q3_BODIES, strlen (Q3_BODIES)) || !Body ())
		return;
	weapon = atoi (name + strlen (Q3_BODIES));
	if (weapon <= 0 || weapon >= NUM_Q3WEAPONS)
		return;
	hand = GunPart (weapon, "_hand");
	if (!hand)
		hand = R_Q3Md3 ("models/weapons2/shotgun/shotgun_hand.md3");
	if (!hand)
		return;
	R_Q3Animate (&ownactor.torso, cl.stats[STAT_Q3TORSO] & 255);
	for (i=0 ; i<2 ; i++)
	{	// the hands' own frames go with the arms'
		n = i ? ownactor.torso.old : ownactor.torso.frame;
		frame[i] = 0;
		if (n >= anims[Q3A_TORSO_DROP].first && n < anims[Q3A_TORSO_DROP].first + 9)
			frame[i] = n - anims[Q3A_TORSO_DROP].first + 6;
		else if (n >= anims[Q3A_TORSO_ATTACK].first && n < anims[Q3A_TORSO_ATTACK].first + 6)
			frame[i] = n - anims[Q3A_TORSO_ATTACK].first + 1;
		else if (n >= anims[Q3A_TORSO_ATTACK2].first && n < anims[Q3A_TORSO_ATTACK2].first + 6)
			frame[i] = n - anims[Q3A_TORSO_ATTACK2].first + 1;
	}
	VectorCopy (gun->angles, angles);
	angles[PITCH] = -angles[PITCH];
	R_Q3Place (gun->origin, angles, &place);
	Begin (&paint, gun->origin);
	for (i=0 ; i<3 ; i++)
		paint.ambient[i] = max (paint.ambient[i], 0.15f);
	for (i=1 ; i<NUM_Q3POWERUPS ; i++)
		if (cl.stats[STAT_Q3POWERUP + i - 1])
			powers |= 1<<i;
	pass = PASS_ALL;
	R_Q3DrawMd3 (hand, frame[0], frame[1], ownactor.torso.back, &place, &paint);
	if (R_Q3Tag (hand, frame[0], frame[1], ownactor.torso.back, "tag_weapon", &place))
		DrawGun (weapon, place, &paint, &ownactor, cl.viewentity, cl.stats[STAT_Q3FIRING] != 0, powers);
}

/*
==============================================================================

WHAT'S IN THE MAP

==============================================================================
*/

static float Apart (float a, float b)
{
	a = fmod (a - b, 360);
	return a > 180 ? a - 360 : a < -180 ? a + 360 : a;
}

static void Swing (float to, float tolerance, float clamp, float speed, float *angle, qboolean *swinging)
{
	float	swing = Apart (to, *angle), move;

	if (fabs (swing) > tolerance)
		*swinging = true;
	if (!*swinging)
		return;
	move = host_frametime * 1000 * speed * (fabs (swing) < tolerance * 0.5 ? 0.5 : fabs (swing) < tolerance ? 1 : 2);
	if (move >= fabs (swing))
	{
		move = fabs (swing);
		*swinging = false;
	}
	*angle += swing < 0 ? -move : move;
	swing = Apart (to, *angle);
	if (swing > clamp)
		*angle = to - (clamp - 1);
	else if (swing < -clamp)
		*angle = to + (clamp - 1);
}

static void DrawBody (entity_t *e, int weapon)
{
	static actor_t	nobody;
	int			num = e - cl_entities, legsanim = e->frame & 255, torsoanim = e->frame >> 8 & 255, powers = e->skinnum, i;
	int			which = legsanim & ~Q3A_TOGGLE;
	actor_t		*a;
	qboolean	dead = which <= Q3A_DEAD3;
	q3place_t	legs, torso, top, hand;
	q3paint_t	paint;
	vec3_t		turn, by, forward, right, up;
	float		pitch, move = 0, speed;

	if (!Body ())
		return;
	if (num <= 0 || num >= MAX_EDICTS)
		num = 0;
	a = num ? &actors[num] : &nobody;
	if (!num || !a->seen || cl.time < a->seen || cl.time - a->seen > 1)
	{	// just come: there's nothing for it to have been doing
		memset (&a->legs, 0, sizeof(a->legs));
		memset (&a->torso, 0, sizeof(a->torso));
		a->legsyaw = a->torsoyaw = e->angles[YAW];
		a->torsopitch = 0;
		VectorCopy (e->origin, a->was);
		VectorCopy (vec3_origin, a->velocity);
		a->wastime = cl.time;
	}
	R_Q3Animate (&a->legs, legsanim);
	R_Q3Animate (&a->torso, torsoanim);
	if (cl.time - a->wastime >= 0.05)
	{
		for (i=0 ; i<3 ; i++)
			a->velocity[i] = (e->origin[i] - a->was[i]) / (cl.time - a->wastime);
		if (Length (a->velocity) > 1500)
			VectorCopy (vec3_origin, a->velocity);		// they've been put somewhere else
		VectorCopy (e->origin, a->was);
		a->wastime = cl.time;
	}
	if (cl.time != a->seen)
	{
		VectorCopy (vec3_origin, turn);
		turn[YAW] = e->angles[YAW];
		AngleVectors (turn, forward, right, up);
		if (!dead && sqrt (a->velocity[0]*a->velocity[0] + a->velocity[1]*a->velocity[1]) > 20)
		{	// the way they go, but for straight to a side, which is as good as ahead
			float	x = DotProduct (a->velocity, forward), y = -DotProduct (a->velocity, right);

			if (fabs (y) > fabs (x) * 0.414)
				move = fabs (x) > fabs (y) * 0.414 ? (x > 0 ? 22 : -22) * (y > 0 ? 1 : -1) : y > 0 ? 45 : -45;
		}
		if (which != Q3A_LEGS_IDLE || (torsoanim & ~Q3A_TOGGLE) != Q3A_TORSO_STAND)
			a->legsturn = a->torsoturn = a->torsotilt = true;
		Swing (e->angles[YAW] + move * 0.25, 25, 90, 0.3, &a->torsoyaw, &a->torsoturn);
		Swing (e->angles[YAW] + move, 40, 90, 0.3, &a->legsyaw, &a->legsturn);
		pitch = dead ? 0 : -e->angles[PITCH] * 3;		// Quake shows a third of it
		pitch = bound (-89, pitch, 89);
		Swing (pitch * 0.75, 15, 30, 0.1, &a->torsopitch, &a->torsotilt);
	}
	a->seen = cl.time;
	pitch = dead ? 0 : -e->angles[PITCH] * 3;
	pitch = bound (-89, pitch, 89);

	VectorCopy (vec3_origin, turn);
	turn[YAW] = a->legsyaw;
	if (!dead)
	{	// a lean the way they go
		VectorCopy (a->velocity, by);
		speed = VectorNormalize (by) * 0.05;
		AngleVectors (turn, forward, right, up);
		turn[ROLL] += speed * DotProduct (by, right);
		turn[PITCH] += speed * DotProduct (by, forward);
	}
	else
		turn[YAW] = e->angles[YAW];
	R_Q3Place (e->origin, turn, &legs);
	Begin (&paint, e->origin);
	torso = legs;
	if (!R_Q3Tag (lower, a->legs.frame, a->legs.old, a->legs.back, "tag_torso", &torso))
		return;
	VectorCopy (vec3_origin, by);
	if (!dead)
	{
		by[YAW] = Apart (a->torsoyaw, a->legsyaw);
		by[PITCH] = a->torsopitch - turn[PITCH];
		by[ROLL] = -turn[ROLL];
		TurnBy (&torso, by);
	}
	top = torso;
	if (!R_Q3Tag (upper, a->torso.frame, a->torso.old, a->torso.back, "tag_head", &top))
		return;
	if (!dead)
	{
		by[YAW] = Apart (e->angles[YAW], a->torsoyaw);
		by[PITCH] = pitch - a->torsopitch;
		by[ROLL] = 0;
		TurnBy (&top, by);
	}
	for (i=-1 ; i<4 ; i++)
	{	// themselves, and then what's over them
		static const char	*const over[4] = {"powerups/quad", "powerups/battleSuit", "powerups/invisibility", "powerups/regen"};
		static const int	which[4] = {Q3P_QUAD, Q3P_BATTLESUIT, Q3P_INVIS, Q3P_REGEN};

		if (i < 0 ? powers & 1<<Q3P_INVIS : !(powers & 1<<which[i]) || (powers & 1<<Q3P_INVIS && which[i] != Q3P_INVIS)
			|| (which[i] == Q3P_REGEN && (int)(cl.time * 10) % 10))
			continue;
		paint.skin = i < 0 ? NULL : R_Quake3Skin (over[i], false);
		paint.skins = skins[0];
		R_Q3DrawMd3 (lower, a->legs.frame, a->legs.old, a->legs.back, &legs, &paint);
		paint.skins = skins[1];
		R_Q3DrawMd3 (upper, a->torso.frame, a->torso.old, a->torso.back, &torso, &paint);
		paint.skins = skins[2];
		R_Q3DrawMd3 (head, 0, 0, 0, &top, &paint);
	}
	paint.skin = NULL;
	paint.skins = NULL;
	hand = torso;
	if (!dead && R_Q3Tag (upper, a->torso.frame, a->torso.old, a->torso.back, "tag_weapon", &hand))
		DrawGun (weapon, hand, &paint, a, num, a->flash && a->weapon == weapon && cl.time - a->flash < 0.15, powers);
}

static void DrawItem (entity_t *e, const char *name)
{
	const q3pitem_t	*item;
	q3md3_t		*m;
	q3place_t	place;
	q3paint_t	paint;
	vec3_t		turn, mid;
	int			i, num = e - cl_entities;

	if (!name[0] || name[1] != ':' || !(i = Quake3_ItemNamed (name + 2)))
		return;
	item = Quake3_Item (i);
	if (num <= 0 || num >= MAX_EDICTS)
		num = 0;
	VectorCopy (vec3_origin, turn);
	turn[YAW] = fmod (cl.time, 2.048) * 360 / 2.048;
	if (item->kind == Q3I_HEALTH)
		turn[YAW] = fmod (cl.time, 1.024) * 360 / 1.024;
	R_Q3Place (e->origin, turn, &place);
	if (name[0] == '0')
	{
		place.origin[0] += 16;
		place.origin[1] += 16;
	}
	place.origin[2] += name[0] == '2' ? -9 : 15;
	Begin (&paint, place.origin);
	place.origin[2] += 4 + cos ((cl.time + 1) * (5 + num * 0.01)) * 4;
	m = R_Q3Md3 (item->models[0]);
	if (m && item->kind == Q3I_WEAPON)
	{	// its origin's in the hand: it's turned about its middle, and bigger than it's held
		for (i=0 ; i<3 ; i++)
			mid[i] = -0.5 * (m->mins[i] + m->maxs[i]);
		Along (&place, mid, place.origin);
		place.origin[2] += 8;
		Scale (&place, 1.5);
	}
	if (item->kind == Q3I_WEAPON || item->kind == Q3I_ARMOR)
		for (i=0 ; i<3 ; i++)
			paint.ambient[i] = max (paint.ambient[i], 0.15f);
	R_Q3DrawMd3 (m, 0, 0, 0, &place, &paint);
	if ((item->kind == Q3I_HEALTH || item->kind == Q3I_POWERUP) && item->models[1])
	{
		turn[YAW] = 0;
		if (item->kind == Q3I_POWERUP)
		{
			place.origin[2] += 12;
			turn[YAW] = fmod (cl.time, 1.024) * -360 / 1.024;
		}
		VectorCopy (place.origin, mid);
		R_Q3Place (mid, turn, &place);
		R_Q3DrawMd3 (R_Q3Md3 (item->models[1]), 0, 0, 0, &place, &paint);
	}
}

static void DrawMissile (entity_t *e, int weapon)
{
	static const char	*const models[NUM_Q3WEAPONS] = {[Q3W_GRENADELAUNCHER] = "models/ammo/grenade1.md3",
		[Q3W_ROCKETLAUNCHER] = "models/ammo/rocket/rocket.md3", [Q3W_BFG] = "models/weaphits/bfg.md3"};
	static const byte	white[4] = {255, 255, 255, 255};
	q3place_t	place;
	q3paint_t	paint;
	vec3_t		turn;

	if (weapon == Q3W_PLASMAGUN)
	{
		if (pass == PASS_LATER)
			R_Q3Sprite (R_Quake3Skin ("sprites/plasma1", false), e->origin, 16, 0, white, 0);
		return;
	}
	if (weapon <= 0 || weapon >= NUM_Q3WEAPONS || !models[weapon])
		return;
	VectorCopy (e->angles, turn);
	turn[PITCH] = -turn[PITCH];
	R_Q3Place (e->origin, turn, &place);
	R_Q3Turn (&place, weapon == Q3W_GRENADELAUNCHER ? fmod (cl.time * 250, 360) : cl.time * 1000);
	Begin (&paint, e->origin);
	R_Q3DrawMd3 (R_Q3Md3 (models[weapon]), 0, 0, 0, &place, &paint);
}

void R_Q3DrawEntity (entity_t *e, qboolean later)
{
	const char	*name = e->model->name;

	pass = later ? PASS_LATER : PASS_SOLID;
	if (!strncmp (name, Q3_ITEMS, strlen (Q3_ITEMS)))
		DrawItem (e, name + strlen (Q3_ITEMS));
	else if (!strncmp (name, Q3_BODIES, strlen (Q3_BODIES)))
		DrawBody (e, atoi (name + strlen (Q3_BODIES)));
	else if (!strncmp (name, Q3_MISSILES, strlen (Q3_MISSILES)))
		DrawMissile (e, atoi (name + strlen (Q3_MISSILES)));
	pass = PASS_ALL;
}

void R_Q3DrawLater (void)
{
	int		i;

	if (!r_drawentities.value)
		return;
	for (i=0 ; i<cl_numvisedicts ; i++)
		if (cl_visedicts[i]->model->type == mod_quake3)
			R_Q3DrawEntity (cl_visedicts[i], true);
}

// Reads what it needs now, and not when it's first seen
qboolean R_Q3LoadModel (model_t *mod)
{
	const char	*name = mod->name;
	int			i, weapon;

	mod->needload = false;		// until the next map
	mod->type = mod_quake3;
	mod->flags = 0;
	mod->numframes = 1;
	mod->synctype = ST_SYNC;
	for (i=0 ; i<3 ; i++)
	{
		mod->mins[i] = i < 2 ? -24 : -32;
		mod->maxs[i] = i < 2 ? 24 : 40;
	}
	mod->radius = 64;
	if (cls.state == ca_dedicated)
		return true;			// it's never drawn
	if (!sv.active && Gameplay_Lacks ("quake3"))
	{
		mod->needload = true;
		return false;			// a server's, and there's nothing here to show it with
	}
	if (!strncmp (name, Q3_ITEMS, strlen (Q3_ITEMS)))
	{
		const q3pitem_t	*item = strlen (name) > strlen (Q3_ITEMS) + 2 ? Quake3_Item (Quake3_ItemNamed (name + strlen (Q3_ITEMS) + 2)) : NULL;

		if (item)
			for (i=0 ; i<2 ; i++)
				R_Q3Md3 (item->models[i]);
	}
	else if (!strncmp (name, Q3_BODIES, strlen (Q3_BODIES)))
	{
		Body ();
		weapon = atoi (name + strlen (Q3_BODIES));
		if (weapon > 0 && weapon < NUM_Q3WEAPONS)
		{
			GunPart (weapon, "");
			GunPart (weapon, "_barrel");
			GunPart (weapon, "_hand");
			GunPart (weapon, "_flash");
		}
	}
	return true;
}
