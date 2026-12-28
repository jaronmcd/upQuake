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
launcher.h -- choosing a game before any game's own files are read

A window of its own with its own font, the same in both programs, so it
works with none of the games installed.
*/

#ifndef LAUNCHER_H
#define LAUNCHER_H

#include <SDL.h>
#include "gamedata.h"

typedef struct
{
	game_t	game;
	char	root[GAMEDATA_PATH];	// what the game's folders are in
	char	folder[64];
	char	map[64];				// "" to start at the game's own menu
} launchchoice_t;

#define	LAUNCHER_WIDTH	480
#define	LAUNCHER_HEIGHT	270

typedef enum {LAUNCHER_OPEN, LAUNCHER_START, LAUNCHER_QUIT} launchstate_t;

// listfile keeps the folders the player adds. Games are looked for in and beside from.
void			Launcher_Open (const char *from, const char *listfile, const char *message);
void			Launcher_AddRoot (game_t game, const char *root);	// nothing if the game isn't there
launchstate_t	Launcher_Event (const SDL_Event *event, launchchoice_t *choice);
void			Launcher_Draw (SDL_Surface *out);		// LAUNCHER_WIDTH by LAUNCHER_HEIGHT, 32 bits
void			Launcher_Close (void);

// The window, from open to closed. 0 if the player quit it or there's no window to be had.
int				Launcher_Run (launchchoice_t *choice, const char **error);

// A folder's game: of the three, the one it holds or is part of. Its root is written over path. -1 for none.
int				Launcher_Identify (char *path, int size);
// The last folder listed for a game, "" for none
void			Launcher_ListedRoot (const char *listfile, game_t game, char *root, int size);

#endif
