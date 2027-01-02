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
map_quake3.h -- a Quake III map as one of Quake's, and what's in it

Its tree, visibility and entities are written out as a BSP2, as Quake II's
are (map_quake2.h), for the server, the client and the renderer to find
their way by.  Quake III's curves, meshes, colored lightmaps and shaders
aren't anything Quake's faces can say, so what's drawn is a scene beside it.
Only the tops of its water and slime are faces too, for gl_liquid.c to find
and draw as Quake's own.  Its collision is its own brushes and curves, in world.

What the map asks for is counted on the way, for mapinfo.  Needs neither
quakedef.h nor a renderer.
*/

#ifndef MAP_QUAKE3_H
#define MAP_QUAKE3_H

#include <stddef.h>
#include "collide.h"
#include "map_report.h"
#include "maplight.h"
#include "q3_shader.h"

#define	Q3_TRANSLATION	1			// goes up when a map comes out different to walk around: bots forget what they learned
#define	Q3_LIGHTMAP		128			// texels each way
#define	Q3_LIGHTMAP_SHOWS	2		// how far past a wall's own color its light can go, as in Quake III
#define	Q3_GRAVITY		800			// sv_gravity's own, which its pads were set for too

typedef struct
{
	int		surfaces, patches, meshes, flares;
	int		vertexes, triangles;	// drawn, the curves cut up
	int		leafs, clusters, models, lightmaps, shaders;
	int		sky, fogs;				// surfaces of it; bodies of it
	int		pads;
	int		badlight;				// 1: its grid's the wrong size, and models are lit evenly
	int		missing;				// pictures
	char	firstmissing[Q3_NAME];
	int		undone;					// shaders that ask for more than is done
	char	firstundone[Q3_NAME*2 + 8];
	mapclasses_t	entities;
} q3report_t;

typedef struct
{
	float	xyz[3], normal[3], st[2], light[2];
	unsigned char	color[4];
} q3vert_t;

// Planar coordinates in 64-unit tiles, or normalized lightmap coordinates.
void Quake3_FaceAxes (const q3vert_t *v, int count, const float n[3], int lightmap, float vecs[2][4]);

typedef struct
{
	int		shader;
	int		lightmap;				// -1 for none
	int		firstvert, numverts;
	int		firstindex, numindexes;	// from its first vertex
	float	mins[3], maxs[3];
	int		fog;					// the body of it that it's in, -1 for none
	int		face;					// the BSP2's face that's the same water or slime, -1 for none
} q3surface_t;

#define	Q3FOG_PLANES	16

// A brush of fog: thicker the farther into it, from its surface if one of its sides is
typedef struct
{
	float	color[3], opaque;		// how far off nothing's seen in it: 0 for one that isn't drawn
	float	mins[3], maxs[3];
	float	planes[Q3FOG_PLANES][4];	// facing out
	int		numplanes;
	int		surface;				// the plane it's seen through from out of it, -1 for none
} q3fog_t;

// A brush of the world's water, slime or lava
typedef struct
{
	int		contents;				// Quake's: -3 water, -4 slime, -5 lava
	int		shader;
	float	mins[3], maxs[3];
	float	(*planes)[4];			// facing out: in what Quake3_FreeScene frees with the first's
	int		numplanes;
} q3liquid_t;

// Where its compiler put a flare: on a lamp
typedef struct
{
	float	origin[3], dir[3];
	float	color[3];				// 0 to 1, as it's shown
} q3flare_t;

// A surface that shows what a camera sees, or what's before it as a mirror does
typedef struct
{
	int		surface;
	float	origin[3], normal[3];	// on it, and out of it
	int		mirror;
	float	camera[3], dir[3];		// where it looks from, the mirror's own origin if it is one; and which way
	float	roll;					// degrees round that
	float	turns;					// how many a second, or 0
	int		sways;					// a little each way
	float	range;					// how far off nothing's seen through it: 0 for however far
} q3portal_t;

typedef struct q3scene_s
{
	q3vert_t	*verts;
	int			numverts;
	unsigned	*indexes;
	int			numindexes;
	q3surface_t	*surfaces;
	int			numsurfaces;
	int			(*models)[2];		// each one's first surface, and how many
	int			nummodels;
	int			(*leafs)[2];		// by the BSP2's: where each one's are in leafsurfaces, and how many
	int			numleafs;
	int			*leafsurfaces;
	int			numleafsurfaces;
	q3shader_t	*shaders;
	int			numshaders;
	unsigned char	*lightmaps;		// three bytes a texel, a page after another: 255 is Q3_LIGHTMAP_SHOWS times a wall's own color
	int			numlightmaps;
	unsigned char	*grid;			// light by place: three bytes all round, three from one way, that way's pitch and yaw
	int			gridsize[3];		// 0 for none
	float		gridorigin[3], gridstep[3];
	maplamp_t	*lamps;				// what lit it: a glowing surface's texture is its shader, and its color's still to come
	int			numlamps;
	float		sun[3], sundir[3];
	q3fog_t		*fogs;
	int			numfogs;
	q3liquid_t	*liquids;
	int			numliquids;
	q3flare_t	*flares;
	int			numflares;
	q3portal_t	*portals;
	int			numportals;
} q3scene_t;

typedef struct
{
	void		*bsp;				// a whole BSP2
	int			bsplen;
	cworld_t	*world;
	q3scene_t	*scene;				// Quake3_FreeScene's
	q3report_t	report;
} q3map_t;

// Where the game's files come from
typedef struct
{
	void	*(*load) (void *context, const char *name, int *length);	// malloc'd, or NULL; a zero after it
	void	(*list) (void *context, const char *prefix, const char *suffix, void (*found) (const char *name, void *to), void *to);
	void	*context;
} q3files_t;

// 0, and why in error, for a map that's damaged or can't be Quake's.  The
// report's as full as it got.  Free it either way.  A picture that isn't
// there is only counted: Quake III plays on without it too.  With files NULL
// it's only made to walk around in: nothing's drawn, and there's no scene.
int Quake3_Convert (const void *data, size_t size, const q3files_t *files, q3map_t *out, char *error, size_t errorsize);
char *Quake3_Entities (const q3map_t *map);		// a copy of what's in the BSP2: malloc'd
void Quake3_Free (q3map_t *map);				// its scene too, unless that's been taken
void Quake3_FreeScene (q3scene_t *scene);

// A shader's picture, whichever kind of file it is: malloc'd, or NULL
void *Quake3_LoadImage (const q3files_t *files, const char *name, int *length);
// The light at a point: from all round, and from dir more.  0 to 255 each.
void Quake3_Light (const q3scene_t *scene, const float p[3], float ambient[3], float directed[3], float dir[3]);
// The same without some of the eight places it's mixed from, a bit for each, unless that leaves none
void Quake3_LightPast (const q3scene_t *scene, const float p[3], int hidden, float ambient[3], float directed[3], float dir[3]);
// Where those places are and which have light, a bit for each.  cell tells these eight from any others: -1 with no grid.
int Quake3_LightCorners (const q3scene_t *scene, const float p[3], float corners[8][3], int *cell);
/*
The velocity that takes what's at from to its highest at target, as a pad's
does.  0 for a target that isn't above it.
*/
int Quake3_Launch (const float from[3], const float target[3], float gravity, float velocity[3]);

#endif
