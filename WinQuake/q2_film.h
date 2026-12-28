/*
Copyright (C) 1997-2001 Id Software, Inc.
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
q2_film.h -- Quake II's films, read a frame at a time

A .cin is 14 frames a second of palette indices, each byte packed by a
Huffman code of its own for every byte that can come before it, with the
sound for that fourteenth of a second after.  Needs neither quakedef.h nor a
renderer, and trusts nothing in the file.
*/

#ifndef Q2_FILM_H
#define Q2_FILM_H

#include <stdio.h>

#define	Q2FILM_RATE			14
#define	Q2FILM_MAXSIDE		640

typedef struct
{
	int				width, height;
	int				rate, bytes, channels;	// its sound's.  rate 0 for a silent one
	int				frame;					// how many have been read
	unsigned char	*pixels;				// the last one's
	unsigned char	palette[768];			// that goes for it
	short			*sound;					// its sound, in stereo
	int				samples;				// pairs of them
	struct q2codes_s	*codes;
	FILE			*file;
	long			left;					// bytes of the file
} q2film_t;

// Takes the file as it stands, length bytes long, and closes it when it's done or no film.  NULL if it's none.
q2film_t	*Q2Film_Open (FILE *file, long length);
int			Q2Film_Next (q2film_t *film);		// 0 at the end, or where it's damaged
void		Q2Film_Close (q2film_t *film);

#endif
