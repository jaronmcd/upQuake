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
// gl_flare.c -- a glow in the eye round lamps
//
// Quake III's maps say where a flare belongs: its compiler puts one on each
// lamp of a material that asks for it, with its color and the way it faces.
// Some have none, and are left so.  Quake II's list the glowing faces that lit
// them, and Quake's own have fires and the bright texels of their walls
// (gl_enhance.c).  Lights whose maps only say where they are have none, as
// there'd be nothing there for it to come from.
//
// It's faint and only a little larger than the lamp, more so from far off,
// and gone up close, from the side, and in a map's fog.  Whether it's in
// sight is asked of the walls, a few each frame, and fades either way; what
// moves in front of it hides it as it does the lamp.  It lights nothing.

#include "quakedef.h"
#include "map_quake3.h"

#undef	min
#undef	max
#define	min(a,b)	((a) < (b) ? (a) : (b))
#define	max(a,b)	((a) > (b) ? (a) : (b))

#define	bound(a,b,c)	((a) >= (c) ? (a) : (b) < (a) ? (a) : (b) > (c) ? (c) : (b))

cvar_t	r_lightflares = {"r_lightflares", "1", true};	// how bright the glow round lamps is (0: none, to 2)

#define	MAX_FLARES		2048
#define	FLARES_SHOWN	64			// the strongest in view
#define	FLARE_LOOKS		12			// walls asked after a frame
#define	FLARE_JOIN		40			// those this near each other, facing one way, are one lamp's
#define	FLARE_AREA		1024		// of a glowing face, for all of a flare
#define	FLARE_LARGEST	(192*192)	// past which it's no lamp, but a wall that glows
#define	FLARE_SIZE		15
#define	FLARE_BRIGHT	0.2f
#define	FLARE_NEAR		56			// it's gone at
#define	FLARE_FULL		180			// and all there from
#define	FLARE_FADE		1300		// till here
#define	FLARE_FAR		1900
#define	FLARE_OUT		14			// from what it's on: many lamps are set into a ceiling
#define	FLARE_PULL		10			// toward the eye, to clear the lamp it's on
#define	FLARE_COMES		8			// a second, of all of it
#define	FLARE_TEXELS	64

typedef struct
{
	vec3_t	origin, dir;			// dir: 0 for all round
	vec3_t	color;					// as light adds up, times area
	float	area;
	int		style;
	float	level;					// how much of it has faded in
	qboolean	seen;
} flare_t;

static flare_t	flares[MAX_FLARES];
static int		numflares, looked;
static GLuint	flaretexture;
static double	flaretime;

void R_FlaresClear (void)
{
	numflares = looked = 0;
}

/*
================
R_AddFlare

A lamp there, facing dir (0 for all round), of a glowing area.  Its color is
as light adds up
================
*/
void R_AddFlare (vec3_t origin, vec3_t dir, vec3_t color, float area, int style)
{
	flare_t	*f;
	vec3_t	d;
	int		i, k;

	if (area <= 0 || max (color[0], max (color[1], color[2])) <= 0)
		return;
	for (i=0, f=flares ; i<numflares ; i++, f++)
	{
		VectorSubtract (origin, f->origin, d);
		if (f->style == style && DotProduct (d, d) < FLARE_JOIN * FLARE_JOIN && (DotProduct (f->dir, dir) > 0.9f || (VectorCompare (f->dir, vec3_origin) && VectorCompare (dir, vec3_origin))))
			break;
	}
	if (i == numflares)
	{
		if (numflares == MAX_FLARES)
			return;
		numflares++;
		memset (f, 0, sizeof(*f));
		VectorCopy (origin, f->origin);
		VectorCopy (dir, f->dir);
		f->style = style;
	}
	f->area += area;
	for (k=0 ; k<3 ; k++)
	{
		f->origin[k] += (origin[k] - f->origin[k]) * area / f->area;
		f->color[k] += color[k] * area;
	}
}

// after the map's lamps are known (gl_enhance.c), which gives those of its own and Quake II's
void R_FlaresNewMap (void)
{
	const q3scene_t	*scene = cl.worldmodel->quake3;
	const q3flare_t	*q;
	vec3_t			color, dir;
	int				i, k;

	R_FlaresClear ();
	if (!scene)
		return;
	for (i=0, q=scene->flares ; i<scene->numflares ; i++, q++)
	{
		for (k=0 ; k<3 ; k++)
		{
			color[k] = powf (bound (0, q->color[k], 1), 2.2f);
			dir[k] = q->dir[k];
		}
		if (!R_FogVolumeAt (q->origin))		// it says which it's in, but wrongly in some of id's
			R_AddFlare ((float *)q->origin, dir, color, FLARE_AREA, 0);
	}
}

static void MakeTexture (void)
{
	static byte	texels[FLARE_TEXELS][FLARE_TEXELS][3];
	float		x, y, r;
	int			i, j;

	for (i=0 ; i<FLARE_TEXELS ; i++)
		for (j=0 ; j<FLARE_TEXELS ; j++)
		{
			x = (j + 0.5f) / (FLARE_TEXELS / 2) - 1;
			y = (i + 0.5f) / (FLARE_TEXELS / 2) - 1;
			r = min (sqrtf (x*x + y*y), 1);
			// bright in the middle, with a wide faint skirt that ends at the edge
			r = (0.65f * expf (-r * r * 14) + 0.35f * (1 - r) * (1 - r)) * (1 - r * r);
			texels[i][j][0] = texels[i][j][1] = texels[i][j][2] = r * 255;
		}
	flaretexture = texture_extension_number++;	// GLQuake names all its textures by counting
	glBindTexture (GL_TEXTURE_2D, flaretexture);
	glTexImage2D (GL_TEXTURE_2D, 0, GL_RGB, FLARE_TEXELS, FLARE_TEXELS, 0, GL_RGB, GL_UNSIGNED_BYTE, texels);
	glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
	glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP);
	glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP);
	currenttexture = -1;
}

static void BeginFlares (void)
{
	static const float	black[4] = {0, 0, 0, 1};

	GLSL_Disable ();
	GL_DisableMultitexture ();
	if (!flaretexture)
		MakeTexture ();
	glPushAttrib (GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_ENABLE_BIT | GL_CURRENT_BIT | GL_FOG_BIT | GL_TEXTURE_BIT);
	glDisable (GL_ALPHA_TEST);
	glEnable (GL_TEXTURE_2D);
	GL_Bind (flaretexture);
	glFogfv (GL_FOG_COLOR, black);		// it adds less through fog, not the fog's color
	glTexEnvf (GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
	glEnable (GL_BLEND);
	glBlendFunc (GL_ONE, GL_ONE);
	glDepthMask (0);
	glDisable (GL_CULL_FACE);
	glBegin (GL_QUADS);
}

static void FlareQuad (const vec3_t at, float size)
{
	int	j;

	for (j=0 ; j<4 ; j++)
	{
		float	x = j == 1 || j == 2 ? size : -size, y = j >= 2 ? size : -size;

		glTexCoord2f (x > 0, y > 0);
		glVertex3f (at[0] + vright[0]*x + vup[0]*y, at[1] + vright[1]*x + vup[1]*y, at[2] + vright[2]*x + vup[2]*y);
	}
}

static void EndFlares (void)
{
	glEnd ();
	glPopAttrib ();
	currenttexture = -1;
}

// A hot core and a softer glow. Limit the apparent size at launch.
void R_DrawExhaust (const vec3_t at)
{
	vec3_t	d;
	float	depth, size, light;
	const q3fog_t	*fog;

	VectorSubtract (at, r_origin, d);
	depth = DotProduct (d, vpn);
	if (depth <= 4)
		return;
	size = min (depth * 0.15f, 14);
	light = min ((depth - 4) / 24, 1);
	fog = R_FogVolumeAt (at);
	if (fog)
		light *= R_FogVolumeLeft (fog, at);

	BeginFlares ();
	glColor3f (light, 0.28f * light, 0.05f * light);
	FlareQuad (at, size);
	glColor3f (light, 0.93f * light, 0.65f * light);
	FlareQuad (at, size * 0.42f);
	EndFlares ();
}

// how bright a flare would be from here with nothing in the way, and how far off it is
static float Strength (const flare_t *f, vec3_t way, float *dist)
{
	float	bright, facing;

	VectorSubtract (r_origin, f->origin, way);
	if (DotProduct (way, vpn) > 0)
		return 0;
	*dist = VectorNormalize (way);
	if (*dist <= FLARE_NEAR || *dist >= FLARE_FAR || f->area > FLARE_LARGEST)
		return 0;
	bright = sqrtf (min (f->area / FLARE_AREA, 1));
	bright *= min ((*dist - FLARE_NEAR) / (FLARE_FULL - FLARE_NEAR), 1) * min ((FLARE_FAR - *dist) / (FLARE_FAR - FLARE_FADE), 1);
	if (f->dir[0] || f->dir[1] || f->dir[2])
	{
		facing = DotProduct (way, f->dir);
		if (facing <= 0)
			return 0;
		bright *= min (facing * 1.5f, 1);
	}
	if (f->style > 0 && f->style < MAX_LIGHTSTYLES)
		bright *= min (d_lightstylevalue[f->style] / 264.0f, 1.5f);
	else if (f->style)			// a panel that blinks
		bright *= min (enh_stylescale[f->style], 1.5f);
	return bright;
}

static qboolean InSight (flare_t *f, vec3_t way)
{
	trace_t	trace;
	vec3_t	at;

	VectorMA (f->origin, FLARE_OUT, f->dir, at);
	VectorMA (at, 3, way, at);
	memset (&trace, 0, sizeof(trace));
	trace.fraction = 1;
	CL_TraceWorld (r_origin, at, &trace);
	return trace.fraction == 1;
}

static int CompareShown (const void *a, const void *b)
{
	float	x = *(const float *)a, y = *(const float *)b;

	return x > y ? -1 : x < y;
}

/*
================
R_DrawFlares

Over the scene and its liquids, before the gun
================
*/
void R_DrawFlares (void)
{
	static struct
	{
		float	bright, dist;
		int		index;
		vec3_t	way;
	} shown[MAX_FLARES];
	flare_t	*f;
	vec3_t	at, color;
	float	most, size, step, much = ENHANCED (r_lightflares);
	int		i, j, k, num = 0, looks = 0;

	step = bound (0, realtime - flaretime, 0.1f) * FLARE_COMES;
	flaretime = realtime;
	if (much <= 0 || !numflares)
		return;
	much = min (much, 2) * FLARE_BRIGHT;
	for (i=0, f=flares ; i<numflares ; i++, f++)
	{
		shown[num].bright = Strength (f, shown[num].way, &shown[num].dist);
		if (shown[num].bright <= 0)
		{
			f->level = 0;
			f->seen = false;
			continue;
		}
		shown[num++].index = i;
	}
	if (!num)
		return;
	qsort (shown, num, sizeof(shown[0]), CompareShown);
	for (i=FLARES_SHOWN ; i<num ; i++)
		flares[shown[i].index].level = 0;
	num = min (num, FLARES_SHOWN);
	for (i=0 ; i<num && looks<FLARE_LOOKS ; i++, looks++)
	{
		j = (looked + i) % num;
		flares[shown[j].index].seen = InSight (&flares[shown[j].index], shown[j].way);
	}
	looked = (looked + looks) % num;

	BeginFlares ();
	for (i=0 ; i<num ; i++)
	{
		f = &flares[shown[i].index];
		f->level = f->seen ? min (f->level + step, 1) : max (f->level - step, 0);
		if (f->level <= 0)
			continue;
		most = max (f->color[0], max (f->color[1], f->color[2]));
		for (k=0 ; k<3 ; k++)
			color[k] = powf (f->color[k] / most, 1 / 2.2f) * shown[i].bright * f->level * much;
		VectorMA (f->origin, FLARE_OUT, f->dir, at);
		VectorMA (at, min (FLARE_PULL, shown[i].dist * 0.5f), shown[i].way, at);
		size = FLARE_SIZE * (1 + sqrtf (min (f->area / FLARE_AREA, 4)) * 0.5f) * (1 + shown[i].dist / 700);
		glColor3fv (color);
		FlareQuad (at, size);
	}
	EndFlares ();
}

void R_FlaresInit (void)
{
	Cvar_RegisterVariable (&r_lightflares);
}
