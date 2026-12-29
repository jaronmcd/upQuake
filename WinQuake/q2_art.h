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

A PCX becomes rows of palette indices; an MD2, or two that move together,
becomes an .mdl in memory with one skin; an SP2 becomes an .spr.  Needs neither quakedef.h nor a renderer.  The files are
whatever is in the player's folder, so nothing in them is trusted.
*/

#ifndef Q2_ART_H
#define Q2_ART_H

#define	Q2ART_SKINNAME	64
#define	Q2ART_SKINS		32		// as many as Quake's takes

// width*height indices into Quake II's palette, 255 the clear one; free() it.  NULL if it's no such picture.
unsigned char	*Q2Art_Picture (const void *pcx, int length, int *width, int *height);

// The file its first skin is in, "" if it names none.  0 if it's no model.
int				Q2Art_SkinName (const void *md2, int length, char name[Q2ART_SKINNAME]);

// The rest of them, from 0.  0 if it has no such skin.
int				Q2Art_SkinNumber (const void *md2, int length, int which, char name[Q2ART_SKINNAME]);

// An IDPO .mdl with that skin, moved by offset, with flags as its own; free() it.
void			*Q2Art_Model (const void *md2, int length, const unsigned char *skin, int width, int height,
					const float offset[3], int flags, int *outlength);
// With several, one after another in skins, all of that size
void			*Q2Art_Skinned (const void *md2, int length, const unsigned char *skins, int numskins, int width, int height,
					int flags, int *outlength);

// The same of several that share their frames, such as a body and its gun: their skins go side by side
// too, and their vertices one part's after another: numverts, filled in, is how many are each one's
#define	Q2ART_PARTS		2
typedef struct {const void *md2; int length; const unsigned char *skin; int width, height, numverts;} q2part_t;
void			*Q2Art_Join (q2part_t *parts, int numparts, const float offset[3], int flags, int *outlength);

// An IDSP .spr of the pictures it names, asked of the caller, which are freed here; free() it.
void			*Q2Art_Sprite (const void *sp2, int length, unsigned char *(*picture) (const char *name, int *width, int *height),
					int *outlength);

#endif
