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

*/
// maplight.h -- the light a map's compiler put on its faces, as the loader describes it to whatever draws or asks after it
// maplight.c -- see maplight.h; both renderers, the enhanced light and the bots read a map's light with these

#include <math.h>
#include <stddef.h>
#include <string.h>
#include "maplight.h"

/*
================
MapLight_SetFace

A face's light, from where the map says it starts (-1 for none) and its
extents in texels.  Styles whose samples run past the end of the map's are
left out
================
*/
void MapLight_SetFace (const maplight_t *map, int offset, const unsigned char *styles, const short *extents, facelight_t *face)
{
	int		i, size;

	face->width = (extents[0] >> 4) + 1;
	face->height = (extents[1] >> 4) + 1;
	memcpy (face->styles, styles, MAPLIGHT_STYLES);
	face->grey = face->color = NULL;
	if (!map->grey || offset < 0 || offset >= map->count)
		return;
	size = face->width * face->height;
	for (i=0 ; i<MAPLIGHT_STYLES && face->styles[i] != MAPLIGHT_NOSTYLE ; i++)
		if ((i + 1LL) * size > map->count - offset)
		{
			memset (face->styles + i, MAPLIGHT_NOSTYLE, MAPLIGHT_STYLES - i);
			break;
		}
	face->grey = map->grey + offset;
	if (map->color)
		face->color = map->color + offset * (size_t)3;
}

/*
================
MapLight_StyleScale

What a light style scales its samples by at a time: a letter for each tenth
of a second, 'a' dark and 'm' about as compiled.  One with no letters is
as compiled
================
*/
int MapLight_StyleScale (const char *map, int length, double time)
{
	if (!length)
		return MAPLIGHT_NORMAL;
	return (map[(int)(time * 10) % length] - 'a') * 22;
}

// each of a face's styles' scale now, from a table of all 256 styles'; how many it has
int MapLight_Scales (const facelight_t *face, const int *stylescales, int *scales)
{
	int		i;

	for (i=0 ; i<MAPLIGHT_STYLES && face->styles[i] != MAPLIGHT_NOSTYLE ; i++)
		scales[i] = stylescales[face->styles[i]];
	return i;
}

/*
================
MapLight_Add

Adds a face's light to 8.8 sums, one for each sample and, unless color is
NULL, three more.  Without color of its own it adds the same to all three
================
*/
void MapLight_Add (const facelight_t *face, const int *scales, unsigned *grey, unsigned *color)
{
	const unsigned char	*in = face->grey, *rgb = face->color;
	int			i, style, size = face->width * face->height;
	unsigned	scale, v;

	if (!in)
		return;
	for (style=0 ; style<MAPLIGHT_STYLES && face->styles[style] != MAPLIGHT_NOSTYLE ; style++)
	{
		scale = scales[style];
		for (i=0 ; i<size ; i++)
			grey[i] += in[i] * scale;
		if (color && rgb)
		{
			for (i=0 ; i<size*3 ; i++)
				color[i] += rgb[i] * scale;
			rgb += size*3;
		}
		else if (color)
			for (i=0 ; i<size ; i++)
			{
				v = in[i] * scale;
				color[i*3] += v;
				color[i*3+1] += v;
				color[i*3+2] += v;
			}
		in += size;
	}
}

/*
================
MapLight_At

A face's light at texels s, t from its corner, 0 to 255 and beyond where
styles add up; color, unless NULL, gets its 8.8 sums.  0 for an unlit face
================
*/
int MapLight_At (const facelight_t *face, const int *scales, int s, int t, int *color)
{
	int		style, c, at, size = face->width * face->height, sum = 0;

	if (color)
		color[0] = color[1] = color[2] = 0;
	if (!face->grey)
		return 0;
	s = s < 0 ? 0 : s >> 4 >= face->width ? face->width - 1 : s >> 4;
	t = t < 0 ? 0 : t >> 4 >= face->height ? face->height - 1 : t >> 4;
	at = t * face->width + s;
	for (style=0 ; style<MAPLIGHT_STYLES && face->styles[style] != MAPLIGHT_NOSTYLE ; style++, at+=size)
	{
		sum += face->grey[at] * scales[style];
		if (color)
			for (c=0 ; c<3 ; c++)
				color[c] += (face->color ? face->color[at*3 + c] : face->grey[at]) * scales[style];
	}
	return sum >> 8;
}

/*
================
MapLight_Lamp

What a lamp gives a face at p turned to normal, or one turned to the lamp
if that's NULL, with nothing between them, and the way to it from there.
By Quake II's own light tool: 255 is all of the face's color
================
*/
void MapLight_Lamp (const maplamp_t *lamp, const float *p, const float *normal, float *way, float *color)
{
	float	square = 0, dist, amount, from = 1;
	int		i;

	color[0] = color[1] = color[2] = 0;
	for (i=0 ; i<3 ; i++)
	{
		way[i] = lamp->origin[i] - p[i];
		square += way[i] * way[i];
	}
	dist = sqrtf (square);
	for (i=0 ; i<3 && dist > 0 ; i++)
		way[i] /= dist;
	if (lamp->dir[0] || lamp->dir[1] || lamp->dir[2])
		from = -(way[0]*lamp->dir[0] + way[1]*lamp->dir[1] + way[2]*lamp->dir[2]);
	if (from <= 0.001f || from <= lamp->cone)
		return;
	amount = normal ? way[0]*normal[0] + way[1]*normal[1] + way[2]*normal[2] : 1;
	if (amount <= 0)
		return;
	if (lamp->area > 0)		// up against it, no more than from as far off as it's wide
		amount *= from * lamp->area / (square > lamp->area ? square : lamp->area);
	for (i=0 ; i<3 ; i++)
		color[i] = lamp->area > 0 ? lamp->color[i] * amount : lamp->color[i];
	if (lamp->area > 0)
		return;
	// a lamp's brightest color goes down by 1 a unit, the rest with it
	from = color[0] > color[1] ? color[0] : color[1];
	from = color[2] > from ? color[2] : from;
	for (i=0 ; i<3 ; i++)
		color[i] = from > dist ? color[i] * (from - dist) / from * amount : 0;
}
