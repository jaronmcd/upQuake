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
#include "upfx.h"
#include "gl_q3model.h"
#include "gl_ragdoll.h"

/*
==============================================================================

MD3

==============================================================================
*/

typedef struct {short xyz[3]; byte lat, lng;} md3vert_t;

#define ROCKET_MD3	"models/ammo/rocket/rocket.md3"

typedef struct
{
	char		name[64];
	q3skin_t	*skin;
	qboolean	exhaust;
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

static qboolean	bare;		// what's read is for its shape only (R_Q3BareMd3)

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
	if (numshaders > 0 && data[shaders] && !bare)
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
		if (!strcmp (m->name, ROCKET_MD3))
		{
			md3surface_t	*s = &m->surfaces[i];

			s->exhaust = !strcmp (s->name, "flash") || !strcmp (s->name, "flare");
		}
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

q3md3_t *R_Q3BareMd3 (const char *name, const byte *data, int length)
{
	q3md3_t	*m = Room (1, sizeof(*m));

	snprintf (m->name, sizeof(m->name), "%s", name);
	bare = true;
	m->good = ReadMd3 (m, data, length);
	bare = false;
	return m->good ? m : NULL;		// (what a bad one has been given isn't much)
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

// what a side facing this way has of a cube's light: linear, 1 being all of its own color
static void CubeSide (const float *cube, const vec3_t way, float scale, float *out)
{
	int		i, k;

	VectorCopy (vec3_origin, out);
	for (i=0 ; i<3 ; i++)
		for (k=0 ; k<3 ; k++)
			out[k] += way[i] * way[i] * cube[(i*2 + (way[i] * scale < 0))*3 + k];
}

// the light on each side of a cube as id's models want it: some from all
// round, and the rest from the side that has most
static void FromCube (const float *cube, q3paint_t *paint)
{
	vec3_t	bright, dark;
	int		i, k;

	for (i=0 ; i<3 ; i++)
		for (k=0, paint->towards[i]=0 ; k<3 ; k++)
			paint->towards[i] += cube[i*6 + k] - cube[i*6 + 3 + k];
	if (VectorNormalize (paint->towards) < 0.001f)
	{	// as much from everywhere
		VectorCopy (vec3_origin, paint->towards);
		paint->towards[2] = 1;
	}
	CubeSide (cube, paint->towards, 1, bright);
	CubeSide (cube, paint->towards, -1, dark);
	for (k=0 ; k<3 ; k++)
	{
		paint->ambient[k] = powf (fminf (fmaxf (dark[k], 0), 1), 1 / 2.2f);
		paint->directed[k] = fmaxf (powf (fminf (fmaxf (bright[k], 0), 1), 1 / 2.2f) - paint->ambient[k], 0);
	}
}

void R_Q3Light (uintptr_t key, vec3_t at, q3paint_t *paint)
{
	static const vec3_t	above = {0.35, 0.25, 0.9};
	gridlight_t	grid;
	vec3_t		tint, off;
	dlight_t	*dl;
	float		light, more, length, cube[18];
	int			i, j;

	if (R_GridLight (key, at, &grid))
	{	// as it is in Quake III
		VectorCopy (grid.ambient, paint->ambient);
		VectorCopy (grid.directed, paint->directed);
		VectorCopy (grid.towards, paint->towards);
		paint->lamp = grid.lamp;
		return;
	}
	if (R_ModelCube (key, at, cube))
	{	// Quake's baked light, from the side it comes from, as its own models have it
		FromCube (cube, paint);
		paint->lamp = key != (uintptr_t)&cl.viewent && r_maplights.value > 0 ? powf (r_maplights.value, 1 / 2.2f) / 128 : 0;
		return;
	}
	light = R_LightPoint (at) / 200.0;
	R_LightPointTint (tint);
	for (j=0 ; j<3 ; j++)
	{
		paint->ambient[j] = light * tint[j] * 0.55;
		paint->directed[j] = light * tint[j] * 0.65;
	}
	VectorCopy (above, paint->towards);
	paint->lamp = E_Active () && key != (uintptr_t)&cl.viewent ? 1 / 200.0f : 0;
	for (i=0, dl=cl_dlights ; i<MAX_DLIGHTS ; i++, dl++)
	{
		if (dl->die < cl.time || !dl->radius)
			continue;
		VectorSubtract (dl->origin, at, off);
		length = Length (off);
		more = (dl->radius - length) / 200;
		if (more > 0 && (more *= R_ModelFlash (key, dl, at)) > 0)
			for (j=0 ; j<3 ; j++)
				paint->ambient[j] += more * (dl->color[0] || dl->color[1] || dl->color[2] ? dl->color[j] : 1);
	}
	VectorNormalize (paint->towards);
}

static byte Shade (float f)
{
	return f >= 1 ? 255 : f <= 0 ? 0 : (byte)(f * 255);
}

static const q3skin_t *SkinOf (const md3surface_t *s, const q3paint_t *paint)
{
	const bodyskin_t	*b;

	// A missing shader would otherwise make the exhaust solid and cast shadows.
	if (s->exhaust && R_UpWeapons ())
		return NULL;
	if (paint->skin)
		return paint->skin;
	for (b=paint->skins ; b && b->skin ; b++)
		if (!strcmp (b->surface, s->name))
			return b->skin;
	return s->skin;
}

static void Lit (q3vert_t *v, const q3paint_t *paint)
{
	float	facing = DotProduct (v->normal, paint->towards);
	int		k;

	if (facing < 0)
		facing = 0;
	for (k=0 ; k<3 ; k++)
		v->color[k] = Shade (paint->ambient[k] + paint->directed[k] * facing);
	v->color[3] = 255;
}

void R_Q3DrawMd3 (const q3md3_t *m, int frame, int old, float back, const q3place_t *place, const q3paint_t *paint)
{
	const md3surface_t	*s;
	const md3vert_t		*to, *from;
	const q3skin_t		*skin;
	q3vert_t	*out;
	vec3_t		at, na, nb;
	int			i, j, k;

	if (!m)
		return;
	frame = bound (0, frame, m->numframes - 1);
	old = bound (0, old, m->numframes - 1);
	for (i=0, s=m->surfaces ; i<m->numsurfaces ; i++, s++)
	{
		skin = SkinOf (s, paint);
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
			Lit (out, paint);
			out->st[0] = s->st[j][0];
			out->st[1] = s->st[j][1];
		}
		R_Quake3DrawMesh (skin, Corners (0), s->numverts, s->indexes, s->numindexes, Look (), paint->entity, paint->began, paint);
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
	R_Quake3DrawMesh (skin, v, 4, square, 6, Look (), color, began, NULL);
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
	R_Quake3DrawMesh (skin, v, 4, square, 6, Look (), color, 0, NULL);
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

// How far round its barrel is: 0.9 degrees each thousandth of a second, and a second to stop in
static float BarrelAngle (const actor_t *a)
{
	double	since = cl.time - a->spun;

	return a->barrel + (a->spinning ? since * 900 : min (since, 1) * 450 * (2 - min (since, 1)));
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
	{
		float	angle = BarrelAngle (a);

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
	if (R_UpWeapons () && weapon != Q3W_GAUNTLET)
	{
		UpFx_Flash (weapon == Q3W_RAILGUN || weapon == Q3W_PLASMAGUN ? UP_PLASMA : weapon == Q3W_LIGHTNING ? UP_BOLT : weapon == Q3W_BFG ? UP_GREEN : UP_FIRE,
			entnum, at.origin, at.axis[0], weapon == Q3W_LIGHTNING ? 0.5f : weapon == Q3W_SHOTGUN ? 1.2f : 0.9f);
		return;
	}
	flash = *paint;
	flash.entity[0] = weapon == Q3W_RAILGUN ? 0 : 255;
	flash.entity[1] = weapon == Q3W_RAILGUN ? 0 : 255;
	R_Q3Turn (&at, (rand () % 200) / 10.0 - 10);
	R_Q3DrawMd3 (GunPart (weapon, "_flash"), 0, 0, 0, &at, &flash);
}

static void Begin (q3paint_t *paint, uintptr_t key, vec3_t at)
{
	memset (paint, 0, sizeof(*paint));
	memset (paint->entity, 255, sizeof(paint->entity));
	R_Q3Light (key, at, paint);
}

static actor_t *Act (int num, const entity_t *e);
static qboolean Firing (const actor_t *a, int weapon);

void R_Q3DrawGun (entity_t *gun)
{
	const char	*name = gun->model->name;
	actor_t		*a;
	qboolean	firing;
	int			num = CL_ViewBody ();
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
	if (num != cl.viewentity)
	{	// The spectator gets the player's gun but not their private stats.
		// Use the same animation, flashes and skins as in third person.
		if (num <= 0 || num >= cl.num_entities || !cl_entities[num].model || cl_entities[num].model->type != mod_quake3)
			return;
		a = Act (num, &cl_entities[num]);
		firing = Firing (a, weapon);
		powers = cl_entities[num].skinnum;
	}
	else
	{
		a = &ownactor;
		R_Q3Animate (&a->torso, cl.stats[STAT_Q3TORSO] & 255);
		firing = cl.stats[STAT_Q3FIRING] != 0;
		for (i=1 ; i<NUM_Q3POWERUPS ; i++)
			if (cl.stats[STAT_Q3POWERUP + i - 1])
				powers |= 1<<i;
	}
	for (i=0 ; i<2 ; i++)
	{	// the hands' own frames go with the arms'
		n = i ? a->torso.old : a->torso.frame;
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
	Begin (&paint, (uintptr_t)gun, gun->origin);
	for (i=0 ; i<3 ; i++)
		paint.ambient[i] = max (paint.ambient[i], 0.15f);
	pass = PASS_ALL;
	R_Q3DrawMd3 (hand, frame[0], frame[1], a->torso.back, &place, &paint);
	if (R_Q3Tag (hand, frame[0], frame[1], a->torso.back, "tag_weapon", &place))
		DrawGun (weapon, place, &paint, a, num, firing, powers);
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

// The legs, and the torso and head on their tags
static qboolean BodyPlaces (const actor_t *a, const vec3_t origin, const vec3_t angles, qboolean dead, q3place_t place[3])
{
	vec3_t	turn, by, forward, right, up;
	float	pitch, speed;

	pitch = dead ? 0 : -angles[PITCH] * 3;		// Quake shows a third of it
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
		turn[YAW] = angles[YAW];
	R_Q3Place (origin, turn, &place[0]);
	place[1] = place[0];
	if (!R_Q3Tag (lower, a->legs.frame, a->legs.old, a->legs.back, "tag_torso", &place[1]))
		return false;
	if (!dead)
	{
		by[YAW] = Apart (a->torsoyaw, a->legsyaw);
		by[PITCH] = a->torsopitch - turn[PITCH];
		by[ROLL] = -turn[ROLL];
		TurnBy (&place[1], by);
	}
	place[2] = place[1];
	if (!R_Q3Tag (upper, a->torso.frame, a->torso.old, a->torso.back, "tag_head", &place[2]))
		return false;
	if (!dead)
	{
		by[YAW] = Apart (angles[YAW], a->torsoyaw);
		by[PITCH] = pitch - a->torsopitch;
		by[ROLL] = 0;
		TurnBy (&place[2], by);
	}
	return true;
}

static qboolean Dead (const entity_t *e)
{
	return (e->frame & 255 & ~Q3A_TOGGLE) <= Q3A_DEAD3;
}

// What it does now.  Asked again at the same time, it's as it was
static actor_t *Act (int num, const entity_t *e)
{
	static actor_t	nobody;
	int			legsanim = e->frame & 255, torsoanim = e->frame >> 8 & 255, i;
	int			which = legsanim & ~Q3A_TOGGLE;
	actor_t		*a;
	qboolean	dead = Dead (e);
	vec3_t		turn, forward, right, up;
	float		pitch, move = 0;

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
	return a;
}

#define	NUM_LAYERS	5

// Themselves, and then what's over them: whether it's to be drawn, and with what
static qboolean Layer (int i, int powers, q3paint_t *paint)
{
	static const char	*const over[NUM_LAYERS] = {NULL, "powerups/quad", "powerups/battleSuit", "powerups/invisibility", "powerups/regen"};
	static const int	which[NUM_LAYERS] = {0, Q3P_QUAD, Q3P_BATTLESUIT, Q3P_INVIS, Q3P_REGEN};

	if (!i ? powers & 1<<Q3P_INVIS : !(powers & 1<<which[i]) || (powers & 1<<Q3P_INVIS && which[i] != Q3P_INVIS)
		|| (which[i] == Q3P_REGEN && (int)(cl.time * 10) % 10))
		return false;
	paint->skin = i ? R_Quake3Skin (over[i], false) : NULL;
	return true;
}

static qboolean Firing (const actor_t *a, int weapon)
{
	return a->flash && a->weapon == weapon && cl.time - a->flash < 0.15;
}

static void DrawBody (entity_t *e, int weapon)
{
	int			num = e - cl_entities, i;
	actor_t		*a;
	qboolean	dead = Dead (e);
	q3place_t	place[3], hand;
	q3paint_t	paint;
	vec3_t		mins, maxs;

	if (!Body ())
		return;
	if (num <= 0 || num >= MAX_EDICTS)
		num = 0;
	a = Act (num, e);
	for (i=0 ; i<3 ; i++)
	{
		mins[i] = e->origin[i] - e->model->radius;
		maxs[i] = e->origin[i] + e->model->radius;
	}
	if (!R_CullBox (mins, maxs))
		e->viewseen = cl.time;

	Begin (&paint, (uintptr_t)e, e->origin);
	if (!BodyPlaces (a, e->origin, e->angles, dead, place))
		return;
	for (i=0 ; i<NUM_LAYERS ; i++)
	{
		if (!Layer (i, e->skinnum, &paint))
			continue;
		paint.skins = skins[0];
		R_Q3DrawMd3 (lower, a->legs.frame, a->legs.old, a->legs.back, &place[0], &paint);
		paint.skins = skins[1];
		R_Q3DrawMd3 (upper, a->torso.frame, a->torso.old, a->torso.back, &place[1], &paint);
		paint.skins = skins[2];
		R_Q3DrawMd3 (head, 0, 0, 0, &place[2], &paint);
	}
	paint.skin = NULL;
	paint.skins = NULL;
	hand = place[1];
	if (!dead && R_Q3Tag (upper, a->torso.frame, a->torso.old, a->torso.back, "tag_weapon", &hand))
		DrawGun (weapon, hand, &paint, a, num, Firing (a, weapon), e->skinnum);
}

/*
==============================================================================

RAGDOLLS

gl_ragdoll.c's bodies are .mdls.  Here the three of a body are made into one,
posed on their tags in frames enough for gl_autorig.c to see what bends: the
skin is a blank, as a body's drawn here, with its own shaders.  Its vertices
and triangles are the legs' surfaces, then the torso's, then the head's.
==============================================================================
*/

#define	RAG_VERTS		1280		// as many as gl_ragdoll.c takes
#define	RAG_TRIS		1024
#define	RAG_SKIN		4

static const struct {byte legs, torso; float at; float yaw, pitch;} ragframes[] =
{	// how far through each animation, and how far the torso's turned on the legs
	{Q3A_LEGS_IDLE, Q3A_TORSO_STAND, 0, 0, 0},			// the first is what a rig's measured on
	{Q3A_DEATH1, Q3A_DEATH1, 0.2, 0, 0}, {Q3A_DEATH1, Q3A_DEATH1, 0.4, 0, 0}, {Q3A_DEATH1, Q3A_DEATH1, 0.6, 0, 0},
	{Q3A_DEATH1, Q3A_DEATH1, 0.8, 0, 0}, {Q3A_DEATH1, Q3A_DEATH1, 1, 0, 0},
	{Q3A_DEATH2, Q3A_DEATH2, 0.2, 0, 0}, {Q3A_DEATH2, Q3A_DEATH2, 0.4, 0, 0}, {Q3A_DEATH2, Q3A_DEATH2, 0.6, 0, 0},
	{Q3A_DEATH2, Q3A_DEATH2, 0.8, 0, 0}, {Q3A_DEATH2, Q3A_DEATH2, 1, 0, 0},
	{Q3A_DEATH3, Q3A_DEATH3, 0.2, 0, 0}, {Q3A_DEATH3, Q3A_DEATH3, 0.4, 0, 0}, {Q3A_DEATH3, Q3A_DEATH3, 0.6, 0, 0},
	{Q3A_DEATH3, Q3A_DEATH3, 0.8, 0, 0}, {Q3A_DEATH3, Q3A_DEATH3, 1, 0, 0},
	{Q3A_LEGS_RUN, Q3A_TORSO_STAND, 0, 30, 0}, {Q3A_LEGS_RUN, Q3A_TORSO_STAND, 0.3, -30, 0}, {Q3A_LEGS_RUN, Q3A_TORSO_STAND, 0.7, 0, 25},
	{Q3A_LEGS_WALKCR, Q3A_TORSO_STAND, 0, 0, 0}, {Q3A_LEGS_WALKCR, Q3A_TORSO_STAND, 0.5, 0, -25},
	{Q3A_LEGS_SWIM, Q3A_TORSO_STAND, 0.2, 0, 0}, {Q3A_LEGS_SWIM, Q3A_TORSO_STAND, 0.7, 0, 0},
	{Q3A_LEGS_JUMP, Q3A_TORSO_STAND, 0.5, 0, 0}, {Q3A_LEGS_LAND, Q3A_TORSO_STAND, 0.5, 0, 0},
	{Q3A_LEGS_IDLE, Q3A_TORSO_GESTURE, 0.3, 0, 0}, {Q3A_LEGS_IDLE, Q3A_TORSO_GESTURE, 0.6, 0, 0},
	{Q3A_LEGS_IDLE, Q3A_TORSO_ATTACK, 0.4, 0, 0}, {Q3A_LEGS_IDLE, Q3A_TORSO_DROP, 0.5, 0, 0}, {Q3A_LEGS_IDLE, Q3A_TORSO_DROP, 1, 0, 0},
};

#define	NUM_RAGFRAMES	((int)(sizeof(ragframes) / sizeof(ragframes[0])))

// It's read with the first model of a player's.  Asking before there's a Quake III to read would settle that there's none
static qboolean HaveBody (void)
{
	return lower && upper && head;
}

static q3md3_t *BodyPart (int part)
{
	return part == 0 ? lower : part == 1 ? upper : head;
}

static void BodySize (int *numverts, int *numtris)
{
	const q3md3_t	*m;
	int		part, i;

	*numverts = *numtris = 0;
	for (part=0 ; part<3 ; part++)
		for (i=0, m=BodyPart (part) ; i<m->numsurfaces ; i++)
		{
			*numverts += m->surfaces[i].numverts;
			*numtris += m->surfaces[i].numindexes / 3;
		}
}

static void BodyVerts (const actor_t *a, const q3place_t place[3], vec3_t *out, vec3_t *normals)
{
	const md3vert_t	*to, *from;
	const q3md3_t	*m;
	const q3lerp_t	*l;
	const md3surface_t	*s;
	vec3_t	at, na, nb;
	int		part, i, j, k;

	for (part=0 ; part<3 ; part++)
	{
		m = BodyPart (part);
		l = part == 0 ? &a->legs : &a->torso;
		for (i=0, s=m->surfaces ; i<m->numsurfaces ; i++, s++)
		{
			to = s->verts + (part == 2 ? 0 : bound (0, l->frame, m->numframes - 1)) * s->numverts;
			from = s->verts + (part == 2 ? 0 : bound (0, l->old, m->numframes - 1)) * s->numverts;
			for (j=0 ; j<s->numverts ; j++, to++, from++)
			{
				for (k=0 ; k<3 ; k++)
					at[k] = (to->xyz[k] + (from->xyz[k] - to->xyz[k]) * l->back) / 64;
				Along (&place[part], at, *out++);
				if (!normals)
					continue;
				Normal (to, na);
				Normal (from, nb);
				for (k=0 ; k<3 ; k++)
					na[k] += (nb[k] - na[k]) * l->back;
				for (k=0 ; k<3 ; k++)
					(*normals)[k] = na[0]*place[part].axis[0][k] + na[1]*place[part].axis[1][k] + na[2]*place[part].axis[2][k];
				VectorNormalize (*normals++);
			}
		}
	}
}

void R_Q3UseBody (q3md3_t *const parts[3], const int *first, const int *num, int count)
{
	int		i;

	lower = parts[0];
	upper = parts[1];
	head = parts[2];
	memset (anims, 0, sizeof(anims));
	for (i=0 ; i<NUM_Q3ANIMS ; i++)
	{
		anims[i].num = 1;
		anims[i].fps = 1;
		if (i >= count)
			continue;
		anims[i].first = first[i];
		anims[i].num = max (1, num[i]);
	}
}

void R_Q3BodyVerts (const int frame[3][2], const float back[3], const q3place_t place[3], vec3_t *verts, vec3_t *normals)
{
	actor_t	a;

	memset (&a, 0, sizeof(a));
	a.legs.frame = frame[0][0];
	a.legs.old = frame[0][1];
	a.legs.back = back[0];
	a.torso.frame = frame[1][0];
	a.torso.old = frame[1][1];
	a.torso.back = back[1];
	BodyVerts (&a, place, verts, normals);
}

void R_Q3BodyFirsts (int verts[3], int tris[3])
{
	int		part, i, v = 0, t = 0;

	for (part=0 ; part<3 ; part++)
	{
		verts[part] = v;
		tris[part] = t;
		for (i=0 ; i<BodyPart (part)->numsurfaces ; i++)
		{
			v += BodyPart (part)->surfaces[i].numverts;
			t += BodyPart (part)->surfaces[i].numindexes / 3;
		}
	}
}

void *R_Q3RagMdl (void)
{
	vec3_t		*verts, mins = {1e9, 1e9, 1e9}, maxs = {-1e9, -1e9, -1e9}, angles;
	actor_t		a;
	q3place_t	place[3];
	mdl_t		*mdl;
	byte		*p, *out = NULL;
	float		scale[3], reach = 0;
	int			numverts, numtris, size, f, i, j, k, part, base;

	if (!HaveBody ())
		return NULL;
	BodySize (&numverts, &numtris);
	if (!numverts || !numtris || numverts > RAG_VERTS || numtris > RAG_TRIS)
		return NULL;
	verts = Room (numverts * NUM_RAGFRAMES, sizeof(*verts));
	for (f=0 ; f<NUM_RAGFRAMES ; f++)
	{
		memset (&a, 0, sizeof(a));
		a.legs.frame = a.legs.old = FrameAt (ragframes[f].legs, ragframes[f].at * (anims[ragframes[f].legs].num - 1) + 0.5);
		a.torso.frame = a.torso.old = FrameAt (ragframes[f].torso, ragframes[f].at * (anims[ragframes[f].torso].num - 1) + 0.5);
		a.torsoyaw = ragframes[f].yaw;
		a.torsopitch = ragframes[f].pitch;
		VectorCopy (vec3_origin, angles);
		angles[YAW] = ragframes[f].yaw * 2;
		angles[PITCH] = -ragframes[f].pitch * 2 / 3;
		if (!BodyPlaces (&a, vec3_origin, angles, ragframes[f].legs <= Q3A_DEAD3, place))
			goto done;
		BodyVerts (&a, place, verts + f * numverts, NULL);
	}
	for (i=0 ; i<numverts*NUM_RAGFRAMES ; i++)
		for (k=0 ; k<3 ; k++)
		{
			mins[k] = min (mins[k], verts[i][k]);
			maxs[k] = max (maxs[k], verts[i][k]);
		}
	for (k=0 ; k<3 ; k++)
	{
		scale[k] = max ((maxs[k] - mins[k]) / 255, 1e-4f);
		reach += max (mins[k]*mins[k], maxs[k]*maxs[k]);
	}

	size = sizeof(mdl_t) + sizeof(daliasskintype_t) + RAG_SKIN*RAG_SKIN + numverts * sizeof(stvert_t) + numtris * sizeof(dtriangle_t)
		+ NUM_RAGFRAMES * (sizeof(daliasframetype_t) + sizeof(daliasframe_t) + numverts * sizeof(trivertx_t));
	out = Room (1, size);
	mdl = (mdl_t *)out;
	mdl->ident = LittleLong (IDPOLYHEADER);
	mdl->version = LittleLong (ALIAS_VERSION);
	for (k=0 ; k<3 ; k++)
	{
		mdl->scale[k] = LittleFloat (scale[k]);
		mdl->scale_origin[k] = LittleFloat (mins[k]);
	}
	mdl->boundingradius = LittleFloat (sqrt (reach));
	mdl->numskins = LittleLong (1);
	mdl->skinwidth = mdl->skinheight = LittleLong (RAG_SKIN);
	mdl->numverts = LittleLong (numverts);
	mdl->numtris = LittleLong (numtris);
	mdl->numframes = LittleLong (NUM_RAGFRAMES);
	mdl->size = LittleFloat (1);
	p = out + sizeof(mdl_t) + sizeof(daliasskintype_t) + RAG_SKIN*RAG_SKIN + numverts * sizeof(stvert_t);
	for (part=0, base=0 ; part<3 ; part++)
		for (i=0 ; i<BodyPart (part)->numsurfaces ; i++)
		{
			const md3surface_t	*s = &BodyPart (part)->surfaces[i];

			for (j=0 ; j<s->numindexes ; j+=3, p+=sizeof(dtriangle_t))
			{
				((dtriangle_t *)p)->facesfront = LittleLong (1);
				for (k=0 ; k<3 ; k++)
					((dtriangle_t *)p)->vertindex[k] = LittleLong (base + (int)s->indexes[j + k]);
			}
			base += s->numverts;
		}
	for (f=0 ; f<NUM_RAGFRAMES ; f++)
	{
		daliasframe_t	*frame = (daliasframe_t *)(p + sizeof(daliasframetype_t));
		trivertx_t		*v = (trivertx_t *)(frame + 1);

		snprintf (frame->name, sizeof(frame->name), "pose%i", f + 1);
		memset (frame->bboxmin.v, 255, 3);
		for (i=0 ; i<numverts ; i++, v++)
			for (k=0 ; k<3 ; k++)
			{
				v->v[k] = bound (0, (int)((verts[f*numverts + i][k] - mins[k]) / scale[k] + 0.5f), 255);
				frame->bboxmin.v[k] = min (frame->bboxmin.v[k], v->v[k]);
				frame->bboxmax.v[k] = max (frame->bboxmax.v[k], v->v[k]);
			}
		p = (byte *)v;
	}
done:
	free (verts);
	return out;
}

struct model_s *R_Q3RagModel (void)
{
	model_t	*m = HaveBody () ? Mod_ForName (Q3_RAGDOLL, false) : NULL;

	return m && m->type == mod_alias ? m : NULL;
}

/*
================
R_Q3RagPose

Every vertex of a body, in the map, as it was last drawn; or if it hasn't
been lately, standing as frame says.  What it holds a gun by is in hand:
false if that can't be told.
================
*/
qboolean R_Q3RagPose (int entnum, const vec3_t origin, const vec3_t angles, int frame, vec3_t *verts, q3place_t *hand)
{
	const actor_t	*a = entnum > 0 && entnum < MAX_EDICTS ? &actors[entnum] : NULL;
	actor_t		standing;
	q3place_t	place[3];
	int			legs = frame & 255 & ~Q3A_TOGGLE, torso = frame >> 8 & 255 & ~Q3A_TOGGLE;

	if (q3n_active)
		return Q3N_Pose (entnum, verts, NULL, hand, NULL, NULL);
	if (!HaveBody ())
		return false;
	if (!a || !a->seen || cl.time < a->seen || cl.time - a->seen > 0.1 || (a->legs.anim & ~Q3A_TOGGLE) <= Q3A_DEAD3)
	{
		memset (&standing, 0, sizeof(standing));
		standing.legsyaw = standing.torsoyaw = angles[YAW];
		if (legs <= Q3A_DEAD3 || legs >= NUM_Q3ANIMS)
			legs = Q3A_LEGS_IDLE;
		if (torso <= Q3A_DEAD3 || torso >= NUM_Q3ANIMS)
			torso = Q3A_TORSO_STAND;
		standing.legs.frame = standing.legs.old = FrameAt (legs, 0);
		standing.torso.frame = standing.torso.old = FrameAt (torso, 0);
		a = &standing;
	}
	if (!BodyPlaces (a, origin, angles, false, place))
		return false;
	BodyVerts (a, place, verts, NULL);
	*hand = place[1];
	return R_Q3Tag (upper, a->torso.frame, a->torso.old, a->torso.back, "tag_weapon", hand);
}

/*
================
R_Q3RagDraw

Those of a body's triangles that are of this group, in the light at a point
================
*/
void R_Q3RagDraw (vec3_t (*corners)[3], vec3_t (*normals)[3], const byte *shown, const byte *groups, int group, vec3_t at)
{
	static unsigned	indexes[RAG_TRIS*3];
	const md3surface_t	*s;
	const q3skin_t	*skin;
	q3paint_t	paint;
	q3vert_t	*out;
	int			part, i, j, k, tri, num;

	if (!HaveBody ())
		return;
	if (!indexes[1])
		for (i=0 ; i<RAG_TRIS*3 ; i++)
			indexes[i] = i;
	Begin (&paint, (uintptr_t)corners + group * 16, at);
	for (part=0, tri=0 ; part<3 ; part++)
	{
		paint.skins = skins[part];
		for (i=0, s=BodyPart (part)->surfaces ; i<BodyPart (part)->numsurfaces ; i++, s++)
		{
			out = Corners (s->numindexes);
			memset (out, 0, s->numindexes * sizeof(*out));
			for (j=0, num=0 ; j<s->numindexes ; j+=3, tri++)
			{
				if (!shown[tri] || groups[tri] != group)
					continue;
				for (k=0 ; k<3 ; k++, num++)
				{
					VectorCopy (corners[tri][k], out[num].xyz);
					VectorCopy (normals[tri][k], out[num].normal);
					Lit (&out[num], &paint);
					out[num].st[0] = s->st[s->indexes[j + k]][0];
					out[num].st[1] = s->st[s->indexes[j + k]][1];
				}
			}
			skin = SkinOf (s, &paint);
			if (skin && num)
				R_Quake3DrawMesh (skin, out, num, indexes, num, Look (), paint.entity, paint.began, &paint);
		}
	}
}

/*
A gun out of anyone's hands.  Its place is a 3x4, as gl_held.c's are.
*/
static void GunPlace (float from[3][4], q3place_t *out)
{
	int		i, k;

	for (i=0 ; i<3 ; i++)
	{
		out->origin[i] = from[i][3];
		for (k=0 ; k<3 ; k++)
			out->axis[k][i] = from[i][k];
	}
}

/*
================
R_Q3LivePose

The living as they are now, for a rig to follow: R_Q3RagPose's, going on as it
would if it were drawn, with its normals and which way its legs and torso face
================
*/
qboolean R_Q3LivePose (int entnum, const entity_t *e, vec3_t *verts, vec3_t *normals, q3place_t *hand, float yaw[2], qboolean *shoots)
{
	const actor_t	*a;
	q3place_t	place[3];
	int			torso;

	if (q3n_active)
		return Q3N_Pose (entnum, verts, normals, hand, yaw, shoots);
	if (!HaveBody () || entnum <= 0 || entnum >= MAX_EDICTS)
		return false;
	a = Act (entnum, e);
	if (!BodyPlaces (a, e->origin, e->angles, Dead (e), place))
		return false;
	BodyVerts (a, place, verts, normals);
	yaw[0] = a->legsyaw;
	yaw[1] = a->torsoyaw;
	torso = a->torso.anim & ~Q3A_TOGGLE;
	*shoots = torso == Q3A_TORSO_ATTACK || torso == Q3A_TORSO_ATTACK2;
	*hand = place[1];
	return R_Q3Tag (upper, a->torso.frame, a->torso.old, a->torso.back, "tag_weapon", hand);
}

/*
================
R_Q3LiveDraw

And drawn where the rig has it, as DrawBody would.  Without verts it's out of
sight, and only where its gun ends is wanted.
================
*/
void R_Q3LiveDraw (int entnum, entity_t *e, vec3_t *verts, vec3_t *normals, float hand[3][4], qboolean later)
{
	const md3surface_t	*s;
	const q3skin_t	*skin;
	q3place_t	place;
	q3paint_t	paint;
	q3vert_t	*out;
	int			layer, part, i, j, base, weapon = atoi (e->model->name + strlen (Q3_BODIES));

	if (!HaveBody () || entnum <= 0 || entnum >= MAX_EDICTS)
		return;
	pass = later ? PASS_LATER : PASS_SOLID;
	Begin (&paint, (uintptr_t)e, e->origin);
	for (layer=0 ; layer<NUM_LAYERS && verts ; layer++)
	{
		if (!Layer (layer, e->skinnum, &paint))
			continue;
		for (part=0, base=0 ; part<3 ; part++)
		{
			paint.skins = skins[part];
			for (i=0, s=BodyPart (part)->surfaces ; i<BodyPart (part)->numsurfaces ; base+=s->numverts, i++, s++)
			{
				skin = SkinOf (s, &paint);
				if (!skin || R_Quake3SkinCovers (skin) == later)
					continue;
				out = Corners (s->numverts);
				memset (out, 0, s->numverts * sizeof(*out));
				for (j=0 ; j<s->numverts ; j++, out++)
				{
					VectorCopy (verts[base + j], out->xyz);
					VectorCopy (normals[base + j], out->normal);
					Lit (out, &paint);
					out->st[0] = s->st[j][0];
					out->st[1] = s->st[j][1];
				}
				R_Quake3DrawMesh (skin, Corners (0), s->numverts, s->indexes, s->numindexes, Look (), paint.entity, paint.began, &paint);
			}
		}
	}
	paint.skin = NULL;
	paint.skins = NULL;
	if (hand)
	{
		GunPlace (hand, &place);
		DrawGun (weapon, place, &paint, &actors[entnum], entnum, Firing (&actors[entnum], weapon), e->skinnum);
	}
	pass = PASS_ALL;
}

qboolean R_Q3GunBox (int weapon, float place[3][4], vec3_t center, float rot[3][3], vec3_t half)
{
	const q3md3_t	*gun = weapon > 0 && weapon < NUM_Q3WEAPONS ? GunPart (weapon, "") : NULL, *barrel;
	q3place_t	at;
	vec3_t		mins, maxs, mid;
	int			i, k;

	if (!gun)
		return false;
	VectorCopy (gun->mins, mins);
	VectorCopy (gun->maxs, maxs);
	barrel = GunPart (weapon, "_barrel");
	memset (&at, 0, sizeof(at));
	at.axis[0][0] = at.axis[1][1] = at.axis[2][2] = 1;
	if (barrel && R_Q3Tag (gun, 0, 0, 0, "tag_barrel", &at))
		for (i=0 ; i<8 ; i++)
		{	// each corner of its own box, where the gun has it
			for (k=0 ; k<3 ; k++)
				mid[k] = i & 1<<k ? barrel->maxs[k] : barrel->mins[k];
			Along (&at, mid, half);
			for (k=0 ; k<3 ; k++)
			{
				mins[k] = min (mins[k], half[k]);
				maxs[k] = max (maxs[k], half[k]);
			}
		}
	for (k=0 ; k<3 ; k++)
	{
		mid[k] = (mins[k] + maxs[k]) * 0.5f;
		half[k] = max ((maxs[k] - mins[k]) * 0.5f, 1);
	}
	GunPlace (place, &at);
	Along (&at, mid, center);
	for (i=0 ; i<3 ; i++)
		for (k=0 ; k<3 ; k++)
			rot[i][k] = place[i][k];
	return true;
}

static void CastMd3 (const q3md3_t *m, const q3place_t *place)
{
	const md3surface_t	*s;
	vec3_t	at, out;
	int		i, j, k;

	glBegin (GL_TRIANGLES);
	for (i=0, s=m->surfaces ; i<m->numsurfaces ; i++, s++)
		for (j=0 ; j<s->numindexes ; j++)
		{
			for (k=0 ; k<3 ; k++)
				at[k] = s->verts[s->indexes[j]].xyz[k] / 64.0f;
			Along (place, at, out);
			glVertex3fv (out);
		}
	glEnd ();
}

void R_Q3GunPlaced (int weapon, float place[3][4], qboolean caster)
{
	q3md3_t		*parts[2];
	q3place_t	at[2];
	q3paint_t	paint;
	int			i;

	if (weapon <= 0 || weapon >= NUM_Q3WEAPONS || !(parts[0] = GunPart (weapon, "")))
		return;
	GunPlace (place, &at[0]);
	at[1] = at[0];
	parts[1] = GunPart (weapon, "_barrel");
	if (parts[1] && !R_Q3Tag (parts[0], 0, 0, 0, "tag_barrel", &at[1]))
		parts[1] = NULL;
	if (!caster)
		Begin (&paint, (uintptr_t)place, at[0].origin);
	for (i=0 ; i<2 && parts[i] ; i++)
		if (caster)
			CastMd3 (parts[i], &at[i]);
		else
			R_Q3DrawMd3 (parts[i], 0, 0, 0, &at[i], &paint);
}

/*
==============================================================================

THINGS

==============================================================================
*/

// Its models, NULL for none, and where each is now.  lit: where its light is taken
static const q3pitem_t *ItemPlaces (const entity_t *e, const char *name, q3md3_t *models[2], q3place_t places[2], vec3_t lit)
{
	const q3pitem_t	*item;
	q3md3_t		*m;
	q3place_t	place;
	vec3_t		turn, mid;
	int			i, num = e - cl_entities;

	models[0] = models[1] = NULL;
	if (!name[0] || name[1] != ':' || !(i = Quake3_ItemNamed (name + 2)))
		return NULL;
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
	VectorCopy (place.origin, lit);
	place.origin[2] += 4 + cos ((cl.time + 1) * (5 + num * 0.01)) * 4;
	m = models[0] = R_Q3Md3 (item->models[0]);
	if (m && item->kind == Q3I_WEAPON)
	{	// its origin's in the hand: it's turned about its middle, and bigger than it's held
		for (i=0 ; i<3 ; i++)
			mid[i] = -0.5 * (m->mins[i] + m->maxs[i]);
		Along (&place, mid, place.origin);
		place.origin[2] += 8;
		Scale (&place, 1.5);
	}
	places[0] = place;
	if ((item->kind == Q3I_HEALTH || item->kind == Q3I_POWERUP) && item->models[1])
	{
		turn[YAW] = 0;
		if (item->kind == Q3I_POWERUP)
		{
			place.origin[2] += 12;
			turn[YAW] = fmod (cl.time, 1.024) * -360 / 1.024;
		}
		VectorCopy (place.origin, mid);
		R_Q3Place (mid, turn, &places[1]);
		models[1] = R_Q3Md3 (item->models[1]);
	}
	return item;
}

static void DrawItem (entity_t *e, const char *name)
{
	const q3pitem_t	*item;
	q3md3_t		*models[2];
	q3place_t	places[2];
	q3paint_t	paint;
	vec3_t		lit;
	int			i;

	item = ItemPlaces (e, name, models, places, lit);
	if (!item)
		return;
	Begin (&paint, (uintptr_t)e, lit);
	if (item->kind == Q3I_WEAPON || item->kind == Q3I_ARMOR)
		for (i=0 ; i<3 ; i++)
			paint.ambient[i] = max (paint.ambient[i], 0.15f);
	for (i=0 ; i<2 ; i++)
		R_Q3DrawMd3 (models[i], 0, 0, 0, &places[i], &paint);
}

// Its model and where that is now, NULL for what has none
static q3md3_t *MissilePlace (const entity_t *e, int weapon, q3place_t *place)
{
	static const char	*const models[NUM_Q3WEAPONS] = {[Q3W_GRENADELAUNCHER] = "models/ammo/grenade1.md3",
		[Q3W_ROCKETLAUNCHER] = ROCKET_MD3, [Q3W_BFG] = "models/weaphits/bfg.md3"};
	vec3_t		turn;

	if (weapon <= 0 || weapon >= NUM_Q3WEAPONS || !models[weapon])
		return NULL;
	VectorCopy (e->angles, turn);
	turn[PITCH] = -turn[PITCH];
	R_Q3Place (e->origin, turn, place);
	R_Q3Turn (place, weapon == Q3W_GRENADELAUNCHER ? fmod (cl.time * 250, 360) : cl.time * 1000);
	return R_Q3Md3 (models[weapon]);
}

static void DrawMissile (entity_t *e, int weapon)
{
	static const byte	white[4] = {255, 255, 255, 255};
	q3place_t	place;
	q3paint_t	paint;
	q3md3_t		*m;

	if (weapon == Q3W_PLASMAGUN)
	{
		if (pass == PASS_LATER)
			R_Q3Sprite (R_Quake3Skin ("sprites/plasma1", false), e->origin, 16, 0, white, 0);
		return;
	}
	m = MissilePlace (e, weapon, &place);
	if (!m)
		return;
	Begin (&paint, (uintptr_t)e, e->origin);
	R_Q3DrawMd3 (m, 0, 0, 0, &place, &paint);
	if (weapon == Q3W_ROCKETLAUNCHER && pass == PASS_LATER && R_UpWeapons ())
	{
		vec3_t	tail;

		VectorMA (place.origin, -5.5f, place.axis[0], tail);
		R_DrawExhaust (tail);
	}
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

/*
==============================================================================

THEIR SHADOWS

What's in the map, but for the bodies gl_ragdoll.c has, as bare triangles for
a light's cube (gl_shadow.c), where they'll be drawn.  Each is in several
cubes' faces, so what it's made of is found once a frame and kept.  Most of it
is rigid, and drawn from its file's own vertices: only what's between two
frames is worked out.
==============================================================================
*/

#define	MAX_POSED		256
#define	POSED_PARTS		5			// legs, torso, head, a gun and its barrel

typedef struct
{
	const q3md3_t		*md3;
	const bodyskin_t	*skins;
	float	matrix[16];
	int		frame;
	int		first;				// of bentpoints, surface after surface, or -1 for the file's own
} posedpart_t;

typedef struct
{
	const entity_t	*e;
	int			num;
	posedpart_t	parts[POSED_PARTS];
	vec3_t		mins, maxs;
} posed_t;

static posed_t	posed[MAX_POSED];
static vec3_t	*bentpoints;
static int		numposed, numbent, maxbent, posedframe = -1;
static double	posedtime;

static void PosedBound (posed_t *p, const q3place_t *place, const vec3_t at)
{
	vec3_t	out;
	int		i;

	Along (place, at, out);
	for (i=0 ; i<3 ; i++)
	{
		p->mins[i] = min (p->mins[i], out[i]);
		p->maxs[i] = max (p->maxs[i], out[i]);
	}
}

// Whether light stops at any of it: a BFG's ball is only light itself
static qboolean Solid (const q3md3_t *m, const bodyskin_t *skins)
{
	const q3skin_t	*skin;
	q3paint_t	paint;
	int			i;

	memset (&paint, 0, sizeof(paint));
	paint.skins = skins;
	for (i=0 ; i<m->numsurfaces ; i++)
	{
		skin = SkinOf (&m->surfaces[i], &paint);
		if (skin && R_Quake3SkinCasts (skin))
			return true;
	}
	return false;
}

static void PosePart (posed_t *p, const q3md3_t *m, int frame, int old, float back, const q3place_t *place, const bodyskin_t *skins)
{
	const md3surface_t	*s;
	const md3vert_t		*to, *from;
	posedpart_t	*part;
	vec3_t		corner;
	float		*out;
	int			i, j, k, verts = 0;

	if (!m || p->num == POSED_PARTS || !Solid (m, skins))
		return;
	part = &p->parts[p->num++];
	frame = bound (0, frame, m->numframes - 1);
	old = bound (0, old, m->numframes - 1);
	part->md3 = m;
	part->skins = skins;
	part->frame = frame;
	part->first = -1;
	memset (part->matrix, 0, sizeof(part->matrix));
	for (i=0 ; i<3 ; i++)
	{
		for (k=0 ; k<3 ; k++)
			part->matrix[i*4 + k] = place->axis[i][k] / 64;		// as an .md3 has its vertices
		part->matrix[12 + i] = place->origin[i];
	}
	part->matrix[15] = 1;
	if (!frame && (!back || !old))
	{	// the box it came with is that frame's
		for (i=0 ; i<8 ; i++)
		{
			for (k=0 ; k<3 ; k++)
				corner[k] = i & 1<<k ? m->maxs[k] : m->mins[k];
			PosedBound (p, place, corner);
		}
		return;
	}
	for (i=0 ; i<m->numsurfaces ; i++)
		verts += m->surfaces[i].numverts;
	if (numbent + verts > maxbent)
	{
		maxbent = (numbent + verts) * 2;
		bentpoints = realloc (bentpoints, maxbent * sizeof(*bentpoints));
		if (!bentpoints)
			Sys_Error ("PosePart: out of memory");
	}
	part->first = numbent;
	for (i=0, s=m->surfaces ; i<m->numsurfaces ; i++, s++)
	{
		to = s->verts + frame * s->numverts;
		from = s->verts + old * s->numverts;
		for (j=0 ; j<s->numverts ; j++, to++, from++)
		{
			out = bentpoints[numbent++];
			for (k=0 ; k<3 ; k++)
			{
				out[k] = to->xyz[k] + (from->xyz[k] - to->xyz[k]) * back;
				corner[k] = out[k] / 64;
			}
			PosedBound (p, place, corner);
		}
	}
}

static void PoseBody (posed_t *p, const entity_t *e, int weapon)
{
	const actor_t	*a;
	q3md3_t		*gun, *barrel;
	q3place_t	place[3], hand;
	qboolean	dead = Dead (e);
	int			num = e - cl_entities;

	if (!Body () || e->skinnum & 1<<Q3P_INVIS)
		return;
	a = Act (num, e);
	if (!BodyPlaces (a, e->origin, e->angles, dead, place))
		return;
	PosePart (p, lower, a->legs.frame, a->legs.old, a->legs.back, &place[0], skins[0]);
	PosePart (p, upper, a->torso.frame, a->torso.old, a->torso.back, &place[1], skins[1]);
	PosePart (p, head, 0, 0, 0, &place[2], skins[2]);
	hand = place[1];
	if (dead || weapon <= 0 || weapon >= NUM_Q3WEAPONS || !(gun = GunPart (weapon, ""))
		|| !R_Q3Tag (upper, a->torso.frame, a->torso.old, a->torso.back, "tag_weapon", &hand))
		return;
	PosePart (p, gun, 0, 0, 0, &hand, NULL);
	barrel = GunPart (weapon, "_barrel");
	if (barrel && R_Q3Tag (gun, 0, 0, 0, "tag_barrel", &hand))
	{
		R_Q3Turn (&hand, BarrelAngle (a));
		PosePart (p, barrel, 0, 0, 0, &hand, NULL);
	}
}

// As it is this frame, NULL if there are too many
static const posed_t *Posed (const entity_t *e)
{
	const char	*name = e->model->name;
	q3md3_t		*models[2], *m;
	q3place_t	places[2];
	vec3_t		lit;
	posed_t		*p;
	int			i;

	if (posedframe != r_framecount || posedtime != cl.time)
	{
		posedframe = r_framecount;
		posedtime = cl.time;
		numposed = numbent = 0;
	}
	for (i=0, p=posed ; i<numposed ; i++, p++)
		if (p->e == e)
			return p;
	if (numposed == MAX_POSED)
		return NULL;
	numposed++;
	p->e = e;
	p->num = 0;
	for (i=0 ; i<3 ; i++)
	{
		p->mins[i] = 1e9;
		p->maxs[i] = -1e9;
	}
	if (!strncmp (name, Q3_ITEMS, strlen (Q3_ITEMS)))
	{
		if (ItemPlaces (e, name + strlen (Q3_ITEMS), models, places, lit))
			for (i=0 ; i<2 ; i++)
				PosePart (p, models[i], 0, 0, 0, &places[i], NULL);
	}
	else if (!strncmp (name, Q3_BODIES, strlen (Q3_BODIES)))
		PoseBody (p, e, atoi (name + strlen (Q3_BODIES)));
	else if (!strncmp (name, Q3_MISSILES, strlen (Q3_MISSILES)))
	{
		m = MissilePlace (e, atoi (name + strlen (Q3_MISSILES)), &places[0]);
		PosePart (p, m, 0, 0, 0, &places[0], NULL);
	}
	return p;
}

qboolean R_Q3CasterBounds (const entity_t *e, vec3_t mins, vec3_t maxs)
{
	const posed_t	*p = Posed (e);

	if (!p || !p->num)
		return false;
	VectorCopy (p->mins, mins);
	VectorCopy (p->maxs, maxs);
	return true;
}

// Only what light stops at
void R_Q3DrawCaster (const entity_t *e)
{
	const posed_t	*p = Posed (e);
	const posedpart_t	*part;
	const md3surface_t	*s;
	const q3skin_t	*skin;
	q3paint_t	paint;
	int			i, j, first;

	if (!p || !p->num)
		return;
	memset (&paint, 0, sizeof(paint));
	glEnableClientState (GL_VERTEX_ARRAY);
	for (i=0, part=p->parts ; i<p->num ; i++, part++)
	{
		paint.skins = part->skins;
		glPushMatrix ();
		glMultMatrixf (part->matrix);
		for (j=0, first=part->first, s=part->md3->surfaces ; j<part->md3->numsurfaces ; first+=s->numverts, j++, s++)
		{
			skin = SkinOf (s, &paint);
			if (!skin || !R_Quake3SkinCasts (skin))
				continue;
			if (part->first >= 0)
				glVertexPointer (3, GL_FLOAT, 0, bentpoints[first]);
			else
				glVertexPointer (3, GL_SHORT, sizeof(md3vert_t), s->verts[part->frame * s->numverts].xyz);
			glDrawElements (GL_TRIANGLES, s->numindexes, GL_UNSIGNED_INT, s->indexes);
		}
		glPopMatrix ();
	}
	glDisableClientState (GL_VERTEX_ARRAY);
}

void R_Q3DrawLater (void)
{
	int		i;

	if (!r_drawentities.value)
		return;
	for (i=0 ; i<cl_numvisedicts ; i++)
		if (cl_visedicts[i]->model->type != mod_quake3)
			continue;
		else if (!Rag_HidesEntity (Rag_NumberOf (cl_visedicts[i])))
			R_Q3DrawEntity (cl_visedicts[i], true);
		else
			Rag_DrawQ3Later (Rag_NumberOf (cl_visedicts[i]));
}

// Reads what it needs now, and not when it's first seen
qboolean R_Q3LoadModel (model_t *mod)
{
	const char	*name = mod->name;
	model_t		*body;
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
		body = R_Q3RagModel ();
		if (body)
			AR_Profile (body, (aliashdr_t *)Mod_Extradata (body));	// its rig too, and not as the first one falls
	}
	return true;
}
