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
map_report.h -- what became of the entities of another game's map, for mapinfo

map_quake2.c and map_quake3.c fill it in.
*/

#ifndef MAP_REPORT_H
#define MAP_REPORT_H

#define	MAP_CLASSES		96		// more kinds of entity than any map of id's has

typedef enum
{
	MAPENT_USED,				// it does what it did, or Quake's nearest to it
	MAPENT_STILL,			// a mover, solid and drawn where it starts, that doesn't move
	MAPENT_LEFT				// left out
} mapuse_t;

typedef struct
{
	char	name[32];
	int		count;
	mapuse_t	use;
} mapclass_t;

typedef struct
{
	mapclass_t	kinds[MAP_CLASSES];
	int			num;
} mapclasses_t;

#endif
