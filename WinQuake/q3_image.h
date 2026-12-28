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
q3_image.h -- Quake III's pictures: JPEG and Targa, by stb_image
*/

#ifndef Q3_IMAGE_H
#define Q3_IMAGE_H

#define	Q3_MAXSIDE	4096

// RGBA, top row first; free() it.  NULL if it's neither, damaged, or too big.
unsigned char *Q3Image_Decode (const void *file, int length, int *width, int *height);

#endif
