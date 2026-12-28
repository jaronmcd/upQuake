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
mapinspect.h -- what a map file is, before anything loads it

Reads only a map's header.  Needs neither quakedef.h nor a renderer, so the
menu, the server, both model loaders, the bots and the tests share it.
*/

#ifndef MAPINSPECT_H
#define MAPINSPECT_H

#include <stdio.h>

typedef enum
{
	MAPFORMAT_UNKNOWN,
	MAPFORMAT_BSP29,		// Quake
	MAPFORMAT_BSP2,			// Quake, past the original's limits
	MAPFORMAT_2PSB,			// BSP2's first form
	MAPFORMAT_QUAKE2,		// IBSP 38
	MAPFORMAT_QUAKE3		// IBSP 46
} mapformat_t;

typedef enum
{
	MAP_PLAYABLE,
	MAP_UNSUPPORTED,		// recognized, but nothing here loads it yet
	MAP_UNRECOGNIZED,		// no format or version known here
	MAP_MALFORMED,			// cut short, or a section is missing, broken or outside it
	MAP_MISSING				// no such file: never from Map_Inspect itself
} mapstatus_t;

typedef struct
{
	mapformat_t	format;
	int			version;				// as the header has it, 0 where the magic says it all
	unsigned	entityofs, entitylen;	// the entity text, from the map's start; 0 long for none
} mapinfo_t;

// Reads size bytes at an offset from the map's start: 0 if it can't read them all.
typedef int (*mapread_t) (void *context, unsigned offset, void *out, unsigned size);

// Never reads past length. The entity range is set only for a map that's
// playable or unsupported.
mapstatus_t	Map_Inspect (mapread_t read, void *context, unsigned length, mapinfo_t *info);
mapstatus_t	Map_InspectMemory (const void *data, unsigned length, mapinfo_t *info);
// A map that starts where the file is now, as one inside an archive does.
// The file is left there again.
mapstatus_t	Map_InspectStream (FILE *file, unsigned length, mapinfo_t *info);

const char	*Map_FormatName (mapformat_t format);

#endif
