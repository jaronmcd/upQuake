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
archive.h -- the games' archives: Quake's and Quake II's PAK, Quake III's PK3

Needs neither quakedef.h nor a renderer.  An archive is only read, and
nothing it says is trusted: names are cleaned, and every range is checked
against the file before it's used.
*/

#ifndef ARCHIVE_H
#define ARCHIVE_H

#include <stdio.h>

#define	ARCHIVE_MAX_FILES	65536	// Quake II's own limit is 4096, its rerelease has 14663
#define	ARCHIVE_NAME		128

typedef struct
{
	char		name[ARCHIVE_NAME];	// cleaned, in the case it's written in
	unsigned	offset;				// a PAK's data; a PK3's local header, which its data follows
	unsigned	packed, size;		// in the archive, and as it's read
	unsigned	crc;				// a PK3's
	int			deflated;
	int			next;				// the next in its hash chain, -1 for none
} archivefile_t;

typedef struct
{
	FILE			*file;
	unsigned		length;
	int				pk3;
	int				count;
	int				skipped;		// entries left out: unsafe names, ranges past the end, or packed in some unknown way
	unsigned		dirofs, dirlen;
	archivefile_t	*files;
	int				*chains, numchains;
} archive_t;

// PAK or PK3 by what's in it. NULL if it can't be read, *error saying why
// (NULL for a file that isn't there).
archive_t	*Archive_Open (const char *path, const char **error);
void		Archive_Close (archive_t *archive);

// The index of a file whatever its name's case, or -1. The first of a name counts.
int			Archive_Find (const archive_t *archive, const char *name);

// The file in memory, a zero after it; free() it. NULL if it's longer than
// max, damaged, or there's no memory for it.
void		*Archive_Read (archive_t *archive, int index, unsigned max, int *length);

// Makes a name safe to look up: forward slashes, no empty, "." or ".." parts.
// 0 for one that's empty, too long, absolute, or climbs out with "..".
int			Archive_CleanName (const char *in, char *out, int outsize);

// Inflates raw deflate data that makes exactly size bytes. 0 if it doesn't.
int			Archive_Inflate (const unsigned char *in, unsigned inlen, unsigned char *out, unsigned size);

#endif
