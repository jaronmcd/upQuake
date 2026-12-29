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
// tests/maplight.c -- a face's light out of the map's: its styles, its color and its edges (make check)

#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../maplight.h"

int main (void)
{
	static unsigned char	grey[64], color[64 * 3];
	unsigned char	two[4] = {0, 5, 255, 255}, four[4] = {0, 1, 2, 3};
	short			extents[2] = {32, 16};		// 3 by 2 samples
	maplight_t		map = {grey, color, 64}, plain = {grey, NULL, 64}, none = {0};
	facelight_t		face;
	int				i, c, table[256], scales[4], rgb[3], one = MAPLIGHT_NORMAL;
	unsigned		sum[6], sums[18];

	for (i=0 ; i<64 ; i++)
	{
		grey[i] = i * 4;
		for (c=0 ; c<3 ; c++)
			color[i*3 + c] = i + c * 50;
	}
	for (i=0 ; i<256 ; i++)
		table[i] = 256;
	table[5] = 128;

	// two styles, each at its own scale, summed over the face and at a place on it
	MapLight_SetFace (&map, 10, two, extents, &face);
	assert (face.width == 3 && face.height == 2 && face.grey == grey + 10 && face.color == color + 30);
	assert (MapLight_Scales (&face, table, scales) == 2 && scales[0] == 256 && scales[1] == 128);
	for (i=0 ; i<6 ; i++)
		sum[i] = 7;
	memset (sums, 0, sizeof(sums));
	MapLight_Add (&face, scales, sum, sums);
	for (i=0 ; i<6 ; i++)
	{
		assert (sum[i] == 7u + grey[10+i] * 256 + grey[16+i] * 128);
		assert (MapLight_At (&face, scales, i % 3 * 16 + 15, i / 3 * 16, rgb) == (int)(sum[i] - 7) >> 8);
		for (c=0 ; c<3 ; c++)
			assert (sums[i*3+c] == color[(10+i)*3+c] * 256u + color[(16+i)*3+c] * 128u && rgb[c] == (int)sums[i*3+c]);
	}

	// off its edges is its nearest sample, never another face's
	assert (MapLight_At (&face, scales, -40, -1, NULL) == MapLight_At (&face, scales, 0, 0, NULL));
	assert (MapLight_At (&face, scales, 9000, 9000, NULL) == MapLight_At (&face, scales, 32, 16, NULL));

	// no color: grey in all three
	MapLight_SetFace (&plain, 0, two, extents, &face);
	assert (!face.color);
	memset (sum, 0, sizeof(sum));
	memset (sums, 0, sizeof(sums));
	MapLight_Add (&face, scales, sum, sums);
	for (i=0 ; i<18 ; i++)
		assert (sums[i] == sum[i/3]);
	MapLight_Add (&face, scales, sum, NULL);

	// the last face in the map, one whose last style isn't all there, and ones with no light
	MapLight_SetFace (&map, 52, two, extents, &face);
	assert (face.styles[1] == 5);
	MapLight_SetFace (&map, 53, two, extents, &face);
	assert (face.grey && face.styles[0] == 0 && face.styles[1] == 255);
	MapLight_SetFace (&map, 60, four, extents, &face);
	assert (face.styles[0] == 255 && !MapLight_At (&face, &one, 0, 0, NULL));
	for (i=0 ; i<3 ; i++)
	{
		MapLight_SetFace (i == 2 ? &none : &map, i == 0 ? -1 : i == 1 ? 64 : 0, four, extents, &face);
		assert (!face.grey && !face.color && !MapLight_At (&face, scales, 0, 0, rgb) && !rgb[0]);
		sum[0] = 3;
		MapLight_Add (&face, scales, sum, NULL);
		assert (sum[0] == 3);
	}

	// styles: ten letters a second, round and round
	assert (MapLight_StyleScale ("", 0, 5) == 256 && MapLight_StyleScale ("m", 1, 5) == 264);
	assert (MapLight_StyleScale ("az", 2, 0.05) == 0 && MapLight_StyleScale ("az", 2, 0.15) == 550 && MapLight_StyleScale ("az", 2, 0.25) == 0);
	// a lamp's light goes down by 1 a unit, a glowing face's by the square, each by how it's faced
	{
		maplamp_t	lamp = {{0, 0, 100}, {0, 0, 0}, {200, 100, 0}, 0, -1, -1, 0};
		float		at[3] = {0, 0, 0}, up[3] = {0, 0, 1}, down[3] = {0, 0, -1}, way[3], light[3];

		MapLight_Lamp (&lamp, at, up, way, light);
		assert (way[2] == 1 && light[0] == 100 && light[1] == 50 && !light[2]);
		MapLight_Lamp (&lamp, at, down, way, light);
		assert (!light[0]);
		MapLight_Lamp (&lamp, at, NULL, way, light);
		assert (light[0] == 100);
		lamp.dir[2] = 1;			// the other way
		MapLight_Lamp (&lamp, at, up, way, light);
		assert (!light[0]);
		lamp.dir[2] = -1;
		lamp.cone = 0.9f;
		at[0] = 90;					// outside its cone
		MapLight_Lamp (&lamp, at, NULL, way, light);
		assert (!light[0]);
		lamp.cone = -1;
		lamp.area = 100;
		at[0] = 0;
		MapLight_Lamp (&lamp, at, up, way, light);
		assert (light[0] > 1.99f && light[0] < 2.01f);
		at[2] = 100;				// right at it: nothing, but no fault either
		MapLight_Lamp (&lamp, at, up, way, light);
		assert (light[0] == 0);
	}
	puts ("maplight: all well");
	return 0;
}
