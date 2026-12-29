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
q2gamelocal.h -- what q2game.c and q2save.c share, inside the library
*/

#ifndef Q2GAMELOCAL_H
#define Q2GAMELOCAL_H

#define	MAX_PORTALS		1024

extern char		strings[MAX_CONFIGSTRINGS][MAX_QPATH];
extern char		statusbar[4096];
extern byte		portals[MAX_PORTALS];

void	Fail (char *fmt, ...);			// doesn't return
void	NamedSound (edict_t *ent, int channel, const char *name, float attenuation);	// without a number, of which there are few
const q3player_t	*Quake3Player (void);
const q3pair_t		*Quake3Pair (const char *classname);

const char	*Save_WriteGame (void);			// good till the next
const char	*Save_WriteLevel (qboolean player);
const char	*Save_Check (const char *text, const char *map, int nummodels, qboolean player);	// what's wrong with it, or NULL
void	Save_ReadGame (const char *text);
void	Save_ReadLevel (const char *text);
void	Save_Free (void);

#endif
