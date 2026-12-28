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
gamedata.h -- where the three games are installed, and reading their files

Apart from Quake's own search path (common.c), whose registration checks
and mods know nothing of these files.  Needs neither quakedef.h nor a
renderer.  Nothing here writes.
*/

#ifndef GAMEDATA_H
#define GAMEDATA_H

#include <stdio.h>

typedef enum {GAME_QUAKE, GAME_QUAKE2, GAME_QUAKE3, NUM_GAMES} game_t;

#define	GAMEDATA_PATH	1024
#define	GAMEDATA_FILE	(128u << 20)	// the longest file read: retail's longest is 47 megabytes

const char	*Game_Key (game_t game);		// quake, quake2, quake3
const char	*Game_Title (game_t game);
const char	*Game_Folder (game_t game);		// id1, baseq2, baseq3
int			Game_Named (const char *name);	// by its key, or q1, q2, q3; -1 for none

// dir/name, by whatever case each part of name has there. 0 if it isn't there.
int			GameData_FindPath (const char *dir, const char *name, char *path, int size);
// Whether root holds the game, its own folder or the one named; where that is
// goes in path if there's one. Quake's is looked for in the 2021 rerelease's
// folder inside root too.
int			GameData_Find (game_t game, const char *root, const char *folder, char *path, int size);
// The game's installation in, beside or above a folder, by the names it's usually given
int			GameData_Search (game_t game, const char *from, char *root, int size);
// The other folders in root that hold a game
void		GameData_Folders (game_t game, const char *root, void (*found) (const char *name, void *context), void *context);

typedef struct gamedata_s gamedata_t;

gamedata_t	*GameData_Mount (game_t game, const char *root, const char *folder);	// folder NULL for its own
void		GameData_Unmount (gamedata_t *data);
// The file in memory, a zero after it; free() it. NULL if there's none or it can't be read.
void		*GameData_Load (gamedata_t *data, const char *name, int *length);
// The same as a stream at its start, for what's too long to load. NULL if there's none or it's compressed.
FILE		*GameData_Open (gamedata_t *data, const char *name, int *length);
int			GameData_Quake2Palette (gamedata_t *data, unsigned char *out); // 768 bytes, or NULL to validate only
// As COM_ListFiles: names in prefix, a folder such as "maps/", ending in suffix
void		GameData_List (gamedata_t *data, const char *prefix, const char *suffix,
				void (*found) (const char *name, void *context), void *context);

/*
The map being played can come from another game: "q2:q2dm1". That game's
files are mounted for that map only, beside Quake's.
*/
const char	*MapSource_Split (const char *name, game_t *game);	// the map's own name; GAME_QUAKE for a plain one
void		MapSource_SetRoot (game_t game, const char *root);
const char	*MapSource_Root (game_t game);			// "" if it isn't known
void		*MapSource_LoadMap (const char *name, int *length);	// to look at before the switch: leaves the current map's mount be
int			MapSource_Begin (const char *name);		// 0 if its game or palette can't be had
void		MapSource_End (void);
void		*MapSource_Load (const char *name, int *length);		// from the current map's game; NULL for Quake's own
void		MapSource_List (const char *prefix, const char *suffix, void (*found) (const char *name, void *context), void *context);
int			MapSource_Holds (game_t game);			// whether its files are the ones mounted
const unsigned char *MapSource_Palette (void);		// 768 bytes, Quake II's for WAL textures; else NULL

#endif
