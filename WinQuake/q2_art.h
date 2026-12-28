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
q2_art.h -- Quake II's pictures and models as the engine takes them

A PCX becomes rows of palette indices; an MD2 becomes an .mdl in memory
with one skin.  Needs neither quakedef.h nor a renderer.  The files are
whatever is in the player's folder, so nothing in them is trusted.
*/

#ifndef Q2_ART_H
#define Q2_ART_H

#define	Q2ART_SKINNAME	64

// width*height indices into Quake II's palette, 255 the clear one; free() it.  NULL if it's no such picture.
unsigned char	*Q2Art_Picture (const void *pcx, int length, int *width, int *height);

// The file its first skin is in, "" if it names none.  0 if it's no model.
int				Q2Art_SkinName (const void *md2, int length, char name[Q2ART_SKINNAME]);

// An IDPO .mdl with that skin, moved by offset, with flags as its own; free() it.
void			*Q2Art_Model (const void *md2, int length, const unsigned char *skin, int width, int height,
					const float offset[3], int flags, int *outlength);

#endif
