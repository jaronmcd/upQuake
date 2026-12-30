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

#ifndef MAPLIGHT_H
#define MAPLIGHT_H

#define	MAPLIGHT_STYLES		4		// most a face can have (bspfile.h's MAXLIGHTMAPS)
#define	MAPLIGHT_NOSTYLE	255
#define	MAPLIGHT_PLAYED		64		// styles the game can animate, from 0: a light of any other is steady
#define	MAPLIGHT_NORMAL		256		// a scale that leaves samples as they are

// What the light came from, where the map says: not to be added to the
// samples, which have it, but to tell which way it reaches a place
typedef struct
{
	float			origin[3];
	float			dir[3];		// the way it faces: 0 for all round
	float			color[3];	// at its source, 255 being all of a surface's own color
	float			area;		// a glowing face's: it fades by the square of the distance.  0 for a lamp, whose light goes down by 1 each unit
	float			cone;		// the cosine of a spotlight's edge, or -1
	int				texture;	// a glowing face's, whose color it takes: -1 for none
	unsigned char	style;
	unsigned char	kind;	// LAMP_: what a glowing face is of
} maplamp_t;

#define	LAMP_PLAIN	0
#define	LAMP_SKY	1
#define	LAMP_LIQUID	2

typedef struct
{
	unsigned char	*grey;		// every face's samples, NULL if the map has no light: all of it is then fully bright
	unsigned char	*color;		// three bytes for each of them, NULL if it has no color (a .lit, or Quake II's own)
	int				count;		// samples
	maplamp_t		*lamps;		// NULL if it doesn't say
	int				numlamps;
	float			sun[3], sundir[3];	// its light on what faces it, in the samples' measure, and the way to it: 0 for none
} maplight_t;

// A face's samples are 16 texels apart, a row at a time, all of its first
// style's and then the next's.  Each style has a scale, MAPLIGHT_NORMAL as
// compiled, that whoever asks keeps up to date
typedef struct
{
	unsigned char	*grey;		// in the map's, NULL if the face is unlit
	unsigned char	*color;		// likewise, NULL without
	short			width, height;
	unsigned char	styles[MAPLIGHT_STYLES];	// MAPLIGHT_NOSTYLE after the last
} facelight_t;

void	MapLight_SetFace (const maplight_t *map, int offset, const unsigned char *styles, const short *extents, facelight_t *face);
int		MapLight_StyleScale (const char *map, int length, double time);
int		MapLight_Scales (const facelight_t *face, const int *stylescales, int *scales);
void	MapLight_Add (const facelight_t *face, const int *scales, unsigned *grey, unsigned *color);
void	MapLight_Lamp (const maplamp_t *lamp, const float *p, const float *normal, float *way, float *color);
int		MapLight_At (const facelight_t *face, const int *scales, int s, int t, int *color);

#endif
