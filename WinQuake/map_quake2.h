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
map_quake2.h -- a Quake II map as one of Quake's, and what's in it

The renderer, the client and the server's own lists all read Quake's maps.
A Quake II map says the same things in other places, so it's written out
again as a BSP2: its faces, tree, leafs and visibility, its WAL textures as
miptexes, its lightmaps as Quake's with the color beside them as a .lit has
it, and those of its entities that Quake's code has a
like for.  Its collision isn't
among them: that's the map's own brushes, in world.

What the map asks for is counted on the way, for mapinfo.  Needs neither
quakedef.h nor a renderer.
*/

#ifndef MAP_QUAKE2_H
#define MAP_QUAKE2_H

#include <stddef.h>
#include "collide.h"

#define	Q2_TRANSLATION	1			// goes up when a map comes out different to walk around: bots forget what they learned
#define	Q2_CLASSES		96		// more kinds of entity than any map of id's has

typedef enum
{
	Q2ENT_USED,				// it does what it did, or Quake's nearest to it
	Q2ENT_STILL,			// a mover, solid and drawn where it starts, that doesn't move
	Q2ENT_LEFT				// left out
} q2use_t;

typedef struct
{
	char	name[32];
	int		count;
	q2use_t	use;
} q2class_t;

typedef struct
{
	int		faces, leafs, clusters, models, textures;
	int		lit, sky, liquid;		// faces of each kind
	int		hidden;					// that Quake II doesn't draw either
	int		glass;					// seen through, and no liquid
	int		flowing;				// that should slide along: drawn still
	int		switched;				// lit by lights the map turns on and off: drawn as if all were on
	int		animated;				// textures
	int		portals;				// between areas: taken as open
	int		ladders;				// too tall for Quake's jump
	int		missing;				// textures
	char	firstmissing[40];
	char	skybox[32];
	char	nextmap[52];
	q2class_t	classes[Q2_CLASSES];
	int		numclasses;
} q2report_t;

typedef struct
{
	void			*bsp;			// a whole BSP2
	int				bsplen;
	unsigned char	*rgb;			// three bytes for each of its light's one
	int				rgblen;
	int				numtextures;
	int				*next;			// by texture: the next frame of its animation, -1 for none
	cworld_t		*world;
	q2report_t		report;
} q2map_t;

#define	Q2_ANIM_TENTHS	5			// how long each frame of an animation shows

// flags in the texinfo, beside Quake's TEX_SPECIAL
#define	TEX_THIRD		2			// a third as solid as a wall
#define	TEX_TWOTHIRDS	4

// Reads one of the game's files: malloc'd, or NULL
typedef void *(*q2load_t) (void *context, const char *name, int *length);

// 0, and why in error, for a map that's damaged or asks for what isn't there
// or can't be drawn yet.  The report's as full as it got.  Free it either way.
int Quake2_Convert (const void *data, size_t size, q2load_t load, void *context, q2map_t *out, char *error, size_t errorsize);
int Quake2_ArenaName (const char *name, size_t length);
char *Quake2_Entities (const q2map_t *map);		// a copy of what's in the BSP2: malloc'd
void Quake2_Free (q2map_t *map);

#endif
