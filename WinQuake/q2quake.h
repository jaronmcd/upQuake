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
q2quake.h -- Quake's player and Quake III's in Quake II's own game, what its code asks of them
*/

#ifndef Q2QUAKE_H
#define Q2QUAKE_H

#include "q2game.h"

extern qboolean	quake_player;			// Quake's, and not Quake II's
extern qboolean	quake3_player;			// or Quake III's

void	Quake_Choose (int whose);		// a Q2G_PLAYER_, between levels: its items' rules, and what's carried if that changes
void	Quake_Begins (gclient_t *client);	// what a new one has
void	Quake_Falling (edict_t *ent);
char	*Quake_ItemName (gitem_t *item);
int		Quake_Items (edict_t *ent);		// as Quake numbers them, for its status bar
int		Quake_GunBit (edict_t *ent);

/*
q2quake3.c
*/
void	Quake3_Rules (void);					// its items' rules, over id's
void	Quake3_Begins (gclient_t *client);
qboolean	Quake3_Think (edict_t *ent, usercmd_t *ucmd);	// moves them.  False if they don't as Quake III's would: a ghost, or dead.
int		Quake3_Hurt (edict_t *ent, int damage, int knockback, int dflags, int mod);	// what's left of it for armor
qboolean	Quake3_Command (edict_t *ent, int argc, const char *const *argv, const char *args);	// false if it's the game's
void	Quake3_View (edict_t *ent, q2g3view_t *out);
const char	*Quake3_Wrong (const gclient_t *client);		// with one that's been saved, or NULL

#endif
