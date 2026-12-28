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
// mapinspect.c -- what a map file is, before anything loads it

#include <string.h>
#include "mapinspect.h"

#define	MAX_SECTIONS	19

typedef struct
{
	mapformat_t	format;
	const char	*name;
	const char	*magic;			// the first four bytes, NULL where they're the version
	int			version;		// 0 where the magic says it all
	int			sections;
	int			entities;		// which section holds the entity text
	int			playable;
	const unsigned char	*records;	// each section's record size, NULL for a format not checked yet
} mapreader_t;

// The sections the loaders can't do without are the ones with a size here.
// Textures vary in size, so theirs is 1. Entities, visibility and lighting
// are 0: a brush model may have no entities, and a map may be unlit or
// never have been through vis.
//	ent  plane tex vert vis node texinfo face light clip leaf mark edge surfedge model
static const unsigned char	bsp29records[] = {0, 20, 1, 12, 0, 24, 40, 20, 0, 8, 28, 2, 4, 4, 64};
static const unsigned char	bsp2records[] = {0, 20, 1, 12, 0, 44, 40, 28, 0, 12, 44, 4, 8, 4, 64};
static const unsigned char	psb2records[] = {0, 20, 1, 12, 0, 32, 40, 28, 0, 12, 32, 4, 8, 4, 64};

static const mapreader_t readers[] =
{
	{MAPFORMAT_BSP29, "Quake", NULL, 29, 15, 0, 1, bsp29records},
	{MAPFORMAT_BSP2, "Quake BSP2", "BSP2", 0, 15, 0, 1, bsp2records},
	{MAPFORMAT_2PSB, "Quake 2PSB", "2PSB", 0, 15, 0, 1, psb2records},
	{MAPFORMAT_QUAKE2, "Quake II", "IBSP", 38, 19, 0, 0, NULL},
	{MAPFORMAT_QUAKE3, "Quake III Arena", "IBSP", 46, 17, 0, 0, NULL}
};
#define	NUM_READERS	((int)(sizeof(readers) / sizeof(readers[0])))

static unsigned Little (const unsigned char *p)
{
	return p[0] | p[1] << 8 | p[2] << 16 | (unsigned)p[3] << 24;
}

const char *Map_FormatName (mapformat_t format)
{
	int		i;

	for (i=0 ; i<NUM_READERS ; i++)
		if (readers[i].format == format)
			return readers[i].name;
	return "unknown";
}

mapstatus_t Map_Inspect (mapread_t read, void *context, unsigned length, mapinfo_t *info)
{
	unsigned char		start[8], sections[MAX_SECTIONS * 8];
	const mapreader_t	*reader = NULL;
	unsigned			offset, size, first, header;
	int					i, known = 0;

	memset (info, 0, sizeof(*info));
	if (length < 4 || !read (context, 0, start, 4))
		return MAP_MALFORMED;

	for (i=0 ; i<NUM_READERS && !reader ; i++)
	{
		if (!readers[i].magic)
		{
			if (Little (start) == (unsigned)readers[i].version)
				reader = &readers[i];
		}
		else if (!memcmp (start, readers[i].magic, 4))
		{
			if (readers[i].version && !known)
			{
				if (length < 8 || !read (context, 4, start + 4, 4))
					return MAP_MALFORMED;
				info->version = (int)Little (start + 4);
				known = 1;
			}
			if (info->version == readers[i].version)
				reader = &readers[i];
		}
	}
	if (!reader)
		return MAP_UNRECOGNIZED;
	info->format = reader->format;
	info->version = reader->version;

	first = reader->magic && reader->version ? 8 : 4;
	header = first + reader->sections * 8;
	if (length < header || !read (context, first, sections, reader->sections * 8))
		return MAP_MALFORMED;
	for (i=0 ; i<reader->sections ; i++)
	{
		offset = Little (sections + i*8);
		size = Little (sections + i*8 + 4);
		if (reader->records && reader->records[i] && (!size || size % reader->records[i]))
			return MAP_MALFORMED;
		if (!size)
			continue;		// wherever an empty section says it is
		if (offset < header || offset > length || size > length - offset)
			return MAP_MALFORMED;
	}
	info->entitylen = Little (sections + reader->entities*8 + 4);
	info->entityofs = info->entitylen ? Little (sections + reader->entities*8) : 0;
	return reader->playable ? MAP_PLAYABLE : MAP_UNSUPPORTED;
}

static int ReadMemory (void *context, unsigned offset, void *out, unsigned size)
{
	memcpy (out, (const unsigned char *)context + offset, size);
	return 1;
}

mapstatus_t Map_InspectMemory (const void *data, unsigned length, mapinfo_t *info)
{
	return Map_Inspect (ReadMemory, (void *)data, length, info);
}

typedef struct
{
	FILE	*file;
	long	start;
} mapstream_t;

static int ReadStream (void *context, unsigned offset, void *out, unsigned size)
{
	mapstream_t	*stream = context;

	return !fseek (stream->file, stream->start + (long)offset, SEEK_SET)
		&& fread (out, 1, size, stream->file) == size;
}

mapstatus_t Map_InspectStream (FILE *file, unsigned length, mapinfo_t *info)
{
	mapstream_t	stream;
	mapstatus_t	status;

	stream.file = file;
	stream.start = ftell (file);
	if (stream.start < 0)
	{
		memset (info, 0, sizeof(*info));
		return MAP_MALFORMED;
	}
	status = Map_Inspect (ReadStream, &stream, length, info);
	if (fseek (file, stream.start, SEEK_SET))
		return MAP_MALFORMED;
	return status;
}
