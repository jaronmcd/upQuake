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
q3_shader.h -- Quake III's shader scripts: what each surface is drawn with

A shader is a list of stages, each a picture blended over the last, with its
color and its place on the surface changing by time.  What one asks for and
isn't done here is named in it, for mapinfo.  Needs neither quakedef.h nor a
renderer.
*/

#ifndef Q3_SHADER_H
#define Q3_SHADER_H

#include <stddef.h>

#define	Q3_NAME			64
#define	Q3_STAGES		8
#define	Q3_FRAMES		8
#define	Q3_TCMODS		4
#define	Q3_DEFORMS		3

typedef enum {Q3F_NONE, Q3F_SIN, Q3F_SQUARE, Q3F_TRIANGLE, Q3F_SAWTOOTH, Q3F_INVERSESAWTOOTH, Q3F_NOISE} q3func_t;

typedef struct
{
	q3func_t	func;
	float		base, amplitude, phase, frequency;
} q3wave_t;

typedef enum {Q3MAP_IMAGE, Q3MAP_LIGHTMAP, Q3MAP_WHITE} q3maptype_t;
typedef enum {Q3B_ONE, Q3B_ZERO, Q3B_DST_COLOR, Q3B_ONE_MINUS_DST_COLOR, Q3B_SRC_COLOR, Q3B_ONE_MINUS_SRC_COLOR,
	Q3B_SRC_ALPHA, Q3B_ONE_MINUS_SRC_ALPHA, Q3B_DST_ALPHA, Q3B_ONE_MINUS_DST_ALPHA, Q3B_SRC_ALPHA_SATURATE} q3blend_t;
typedef enum {Q3ALPHA_ANY, Q3ALPHA_GT0, Q3ALPHA_LT128, Q3ALPHA_GE128} q3alphatest_t;
typedef enum {Q3RGB_IDENTITY, Q3RGB_VERTEX, Q3RGB_ONE_MINUS_VERTEX, Q3RGB_WAVE, Q3RGB_CONST,
	Q3RGB_LIGHTING, Q3RGB_ENTITY, Q3RGB_ONE_MINUS_ENTITY} q3rgbgen_t;
typedef enum {Q3A_IDENTITY, Q3A_VERTEX, Q3A_ONE_MINUS_VERTEX, Q3A_WAVE, Q3A_CONST, Q3A_SPECULAR,
	Q3A_ENTITY, Q3A_ONE_MINUS_ENTITY, Q3A_PORTAL} q3alphagen_t;
typedef enum {Q3TC_BASE, Q3TC_LIGHTMAP, Q3TC_ENVIRONMENT, Q3TC_VECTOR} q3tcgen_t;
typedef enum {Q3TM_SCROLL, Q3TM_SCALE, Q3TM_ROTATE, Q3TM_STRETCH, Q3TM_TURB, Q3TM_TRANSFORM} q3tcmod_t;
typedef enum {Q3D_WAVE, Q3D_BULGE, Q3D_MOVE, Q3D_AUTOSPRITE, Q3D_AUTOSPRITE2} q3deform_t;
typedef enum {Q3CULL_FRONT, Q3CULL_BACK, Q3CULL_NONE} q3cull_t;		// which side isn't drawn: Q3CULL_FRONT is a wall's

typedef struct
{
	q3tcmod_t	type;
	float		v[6];			// what each is told, in the script's order
	q3wave_t	wave;			// stretch and turb
} q3tcmods_t;

typedef struct
{
	q3deform_t	type;
	float		spread, move[3], bulge[3];
	q3wave_t	wave;
} q3deforms_t;

typedef struct
{
	q3maptype_t	map;
	char		frames[Q3_FRAMES][Q3_NAME];
	int			numframes;
	float		fps;
	int			clamp;
	int			blends;			// 0: it covers what's there
	q3blend_t	src, dst;
	q3alphatest_t	alphatest;
	int			depthwrite, depthequal;
	q3rgbgen_t	rgbgen;
	q3wave_t	rgbwave;
	float		color[3];
	q3alphagen_t	alphagen;
	q3wave_t	alphawave;
	float		alpha;			// ...or, of Q3A_PORTAL, how far off nothing's seen through it
	q3tcgen_t	tcgen;
	float		vectors[2][3];
	q3tcmods_t	tcmods[Q3_TCMODS];
	int			numtcmods;
} q3stage_t;

#define	Q3_PORTALRANGE	256		// how far off one's still seen through, unless it says

// what's drawn after what
#define	Q3SORT_PORTAL		1
#define	Q3SORT_OPAQUE		3
#define	Q3SORT_DECAL		4
#define	Q3SORT_SEETHROUGH	5
#define	Q3SORT_BLEND		9

typedef struct
{
	char		name[Q3_NAME];
	int			scripted;		// 0: only a picture of that name
	int			sky, nodraw, nomipmaps, offset;
	int			portal;			// it shows another place, or what's before it, under its stages
	float		cloudheight;
	char		farbox[Q3_NAME];	// "" for none
	q3cull_t	cull;
	float		sort;
	q3deforms_t	deforms[Q3_DEFORMS];
	int			numdeforms;
	q3stage_t	stages[Q3_STAGES];
	int			numstages;
	float		light;			// what the map's compiler lit it with: how strongly it glows,
	char		lightimage[Q3_NAME];	// ...the picture whose color that has, "" for its own,
	float		sun[3], sundir[3];		// ...and a sky's sun, and the way to it
	float		fogcolor[3], fogopaque;	// a body of fog: how far into it nothing's seen, 0 for none
	char		undone[Q3_NAME];	// the first thing it asks for that isn't done, or ""
} q3shader_t;

// Reads text for the shader of that name, by any case, into out.  0 if it isn't there.
int Q3Shader_Find (const char *text, const char *name, q3shader_t *out);
// What a surface with no script is drawn with: its picture by its lightmap, or by its corners' light
void Q3Shader_Plain (const char *name, int lightmapped, q3shader_t *out);
// A wave's value: 0 to 1 and back, or so.  Seconds.
float Q3Shader_Wave (const q3wave_t *wave, float time);
// Where the stage's tcMods put st at a time: a point of the surface, for turb
void Q3Shader_Move (const q3stage_t *stage, float time, const float point[3], float st[2]);

#endif
