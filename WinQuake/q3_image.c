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
// q3_image.c -- Quake III's pictures

#include <stdlib.h>
#include "q3_image.h"

#define	STB_IMAGE_IMPLEMENTATION
#define	STB_IMAGE_STATIC
#define	STBI_ONLY_JPEG
#define	STBI_ONLY_TGA
#define	STBI_NO_STDIO
#define	STBI_NO_LINEAR
#define	STBI_NO_HDR
#define	STBI_NO_FAILURE_STRINGS
#define	STBI_MAX_DIMENSIONS	Q3_MAXSIDE
#if defined(__GNUC__)		// about what's left out of it, and only known at this file's end
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-value"
#endif
#include "thirdparty/stb/stb_image.h"

unsigned char *Q3Image_Decode (const void *file, int length, int *width, int *height)
{
	int		channels;

	*width = *height = 0;
	if (!file || length <= 0)
		return NULL;
	return stbi_load_from_memory (file, length, width, height, &channels, 4);
}
