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
// q2_film.c -- Quake II's films, read a frame at a time

#include <stdlib.h>
#include <string.h>
#include "q2_film.h"

#define	MAX_PACKED	0x20000

typedef struct q2codes_s
{
	short			next[256][512][2];	// a node's two ways: a byte below 256, else another node
	int				first[256];
	unsigned char	packed[MAX_PACKED];
	unsigned char	raw[4 * (48000 / Q2FILM_RATE + 2)];
} codes_t;

static int Long (const unsigned char *p)
{
	return (int)(p[0] | p[1]<<8 | p[2]<<16 | (unsigned)p[3]<<24);
}

static int Read (q2film_t *film, void *out, int length)
{
	if (length > film->left || fread (out, 1, length, film->file) != (size_t)length)
		return 0;
	film->left -= length;
	return 1;
}

// The rarest not yet joined to another, the lowest numbered of equals
static int Rarest (int *counts, int num)
{
	int		i, best = -1;

	for (i=0 ; i<num ; i++)
		if (counts[i] && (best < 0 || counts[i] < counts[best]))
			best = i;
	return best;
}

static void MakeCode (codes_t *codes, int before, const unsigned char *seen)
{
	int		counts[512] = {0}, num, a, b, joined;

	for (num=0 ; num<256 ; num++)
		counts[num] = seen[num];
	for ( ; num<511 ; num++)
	{
		a = Rarest (counts, num);
		if (a < 0)
			break;
		joined = counts[a];
		counts[a] = 0;
		b = Rarest (counts, num);
		if (b < 0)
			break;
		codes->next[before][num][0] = a;
		codes->next[before][num][1] = b;
		counts[num] = joined + counts[b];
		counts[b] = 0;
	}
	codes->first[before] = num - 1;
}

q2film_t *Q2Film_Open (FILE *file, long length)
{
	q2film_t		*film = calloc (1, sizeof(*film));
	unsigned char	head[20], seen[256];
	int				i;

	if (!file || !film)
	{
		if (file)
			fclose (file);
		free (film);
		return NULL;
	}
	film->file = file;
	film->left = length;
	film->codes = calloc (1, sizeof(codes_t));
	if (!film->codes || !Read (film, head, sizeof(head)))
		goto bad;
	film->width = Long (head);
	film->height = Long (head + 4);
	film->rate = Long (head + 8);
	film->bytes = Long (head + 12);
	film->channels = Long (head + 16);
	if (film->width < 1 || film->width > Q2FILM_MAXSIDE || film->height < 1 || film->height > Q2FILM_MAXSIDE)
		goto bad;
	if (film->rate && (film->rate < 1000 || film->rate > 48000 || film->bytes < 1 || film->bytes > 2 || film->channels < 1 || film->channels > 2))
		goto bad;
	for (i=0 ; i<256 ; i++)
	{
		if (!Read (film, seen, sizeof(seen)))
			goto bad;
		MakeCode (film->codes, i, seen);
	}
	film->pixels = calloc (film->width, film->height);
	film->sound = film->rate ? calloc (film->rate / Q2FILM_RATE + 2, 2 * sizeof(short)) : NULL;
	if (!film->pixels || (film->rate && !film->sound))
		goto bad;
	return film;
bad:
	Q2Film_Close (film);
	return NULL;
}

static int Unpack (q2film_t *film, int length)
{
	const codes_t		*codes = film->codes;
	const unsigned char	*in = codes->packed + 4, *end = codes->packed + length;
	unsigned char		*out = film->pixels;
	int					left = Long (codes->packed), node = codes->first[0], bits = 0, byte = 0;

	if (left != film->width * film->height)
		return 0;
	while (left)
	{
		if (node < 256)
		{	// one before which nothing else came needs no bits
			*out++ = node;
			node = codes->first[node];
			left--;
			continue;
		}
		if (!bits)
		{
			if (in == end)
				return 0;
			byte = *in++;
			bits = 8;
		}
		node = codes->next[*(out > film->pixels ? out - 1 : (const unsigned char *)"")][node][byte & 1];
		byte >>= 1;
		bits--;
	}
	return 1;
}

int Q2Film_Next (q2film_t *film)
{
	unsigned char	word[4], *raw = film->codes->raw;
	int				command, length, i, c, width = film->bytes * film->channels;

	film->samples = 0;
	if (!Read (film, word, 4))
		return 0;
	command = Long (word);
	if (command == 2 || (command == 1 && !Read (film, film->palette, sizeof(film->palette))))
		return 0;
	if (!Read (film, word, 4))
		return 0;
	length = Long (word);
	if (length < 5 || length > MAX_PACKED || !Read (film, film->codes->packed, length) || !Unpack (film, length))
		return 0;
	if (film->rate)
	{
		film->samples = (int)((film->frame + 1LL) * film->rate / Q2FILM_RATE - (long long)film->frame * film->rate / Q2FILM_RATE);
		if (!Read (film, raw, film->samples * width))
			film->samples = 0;		// the last can go without
		for (i=0 ; i<film->samples ; i++)
			for (c=0 ; c<2 ; c++)
			{
				const unsigned char	*p = raw + i*width + (film->channels == 2 ? c * film->bytes : 0);

				film->sound[i*2 + c] = film->bytes == 2 ? (short)(p[0] | p[1]<<8)
					: film->channels == 2 ? (signed char)p[0] * 256 : (p[0] - 128) * 256;
			}
	}
	film->frame++;
	return 1;
}

void Q2Film_Close (q2film_t *film)
{
	if (!film)
		return;
	if (film->file)
		fclose (film->file);
	free (film->codes);
	free (film->pixels);
	free (film->sound);
	free (film);
}
