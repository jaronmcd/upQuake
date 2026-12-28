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
// launcher.c -- choosing a game before any game's own files are read

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "launcher.h"
#include "mapinspect.h"

// Drawn for upQuake: 5 across, 7 down, the top row first and the left column in bit 4.
// g, p, q and y hang 2 below the line
static const unsigned char font[95][7] =
{
	{0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00},	// space
	{0x04, 0x04, 0x04, 0x04, 0x04, 0x00, 0x04},	// !
	{0x0a, 0x0a, 0x0a, 0x00, 0x00, 0x00, 0x00},	// "
	{0x0a, 0x0a, 0x1f, 0x0a, 0x1f, 0x0a, 0x0a},	// #
	{0x04, 0x0f, 0x14, 0x0e, 0x05, 0x1e, 0x04},	// $
	{0x18, 0x19, 0x02, 0x04, 0x08, 0x13, 0x03},	// %
	{0x0c, 0x12, 0x14, 0x08, 0x15, 0x12, 0x0d},	// &
	{0x04, 0x04, 0x08, 0x00, 0x00, 0x00, 0x00},	// '
	{0x02, 0x04, 0x08, 0x08, 0x08, 0x04, 0x02},	// (
	{0x08, 0x04, 0x02, 0x02, 0x02, 0x04, 0x08},	// )
	{0x00, 0x04, 0x15, 0x0e, 0x15, 0x04, 0x00},	// *
	{0x00, 0x04, 0x04, 0x1f, 0x04, 0x04, 0x00},	// +
	{0x00, 0x00, 0x00, 0x00, 0x0c, 0x04, 0x08},	// ,
	{0x00, 0x00, 0x00, 0x1f, 0x00, 0x00, 0x00},	// -
	{0x00, 0x00, 0x00, 0x00, 0x00, 0x0c, 0x0c},	// .
	{0x01, 0x01, 0x02, 0x04, 0x08, 0x10, 0x10},	// /
	{0x0e, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0e},	// 0
	{0x04, 0x0c, 0x04, 0x04, 0x04, 0x04, 0x0e},	// 1
	{0x0e, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1f},	// 2
	{0x1f, 0x02, 0x04, 0x02, 0x01, 0x11, 0x0e},	// 3
	{0x02, 0x06, 0x0a, 0x12, 0x1f, 0x02, 0x02},	// 4
	{0x1f, 0x10, 0x1e, 0x01, 0x01, 0x11, 0x0e},	// 5
	{0x06, 0x08, 0x10, 0x1e, 0x11, 0x11, 0x0e},	// 6
	{0x1f, 0x01, 0x02, 0x04, 0x04, 0x04, 0x04},	// 7
	{0x0e, 0x11, 0x11, 0x0e, 0x11, 0x11, 0x0e},	// 8
	{0x0e, 0x11, 0x11, 0x0f, 0x01, 0x02, 0x0c},	// 9
	{0x00, 0x0c, 0x0c, 0x00, 0x0c, 0x0c, 0x00},	// :
	{0x00, 0x0c, 0x0c, 0x00, 0x0c, 0x04, 0x08},	// ;
	{0x02, 0x04, 0x08, 0x10, 0x08, 0x04, 0x02},	// <
	{0x00, 0x00, 0x1f, 0x00, 0x1f, 0x00, 0x00},	// =
	{0x08, 0x04, 0x02, 0x01, 0x02, 0x04, 0x08},	// >
	{0x0e, 0x11, 0x01, 0x02, 0x04, 0x00, 0x04},	// ?
	{0x0e, 0x11, 0x17, 0x15, 0x17, 0x10, 0x0e},	// @
	{0x04, 0x0a, 0x11, 0x11, 0x1f, 0x11, 0x11},	// A
	{0x1e, 0x11, 0x11, 0x1e, 0x11, 0x11, 0x1e},	// B
	{0x0e, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0e},	// C
	{0x1c, 0x12, 0x11, 0x11, 0x11, 0x12, 0x1c},	// D
	{0x1f, 0x10, 0x10, 0x1e, 0x10, 0x10, 0x1f},	// E
	{0x1f, 0x10, 0x10, 0x1e, 0x10, 0x10, 0x10},	// F
	{0x0e, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0f},	// G
	{0x11, 0x11, 0x11, 0x1f, 0x11, 0x11, 0x11},	// H
	{0x0e, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0e},	// I
	{0x07, 0x02, 0x02, 0x02, 0x02, 0x12, 0x0c},	// J
	{0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11},	// K
	{0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1f},	// L
	{0x11, 0x1b, 0x15, 0x15, 0x11, 0x11, 0x11},	// M
	{0x11, 0x11, 0x19, 0x15, 0x13, 0x11, 0x11},	// N
	{0x0e, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0e},	// O
	{0x1e, 0x11, 0x11, 0x1e, 0x10, 0x10, 0x10},	// P
	{0x0e, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0d},	// Q
	{0x1e, 0x11, 0x11, 0x1e, 0x14, 0x12, 0x11},	// R
	{0x0f, 0x10, 0x10, 0x0e, 0x01, 0x01, 0x1e},	// S
	{0x1f, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04},	// T
	{0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0e},	// U
	{0x11, 0x11, 0x11, 0x11, 0x11, 0x0a, 0x04},	// V
	{0x11, 0x11, 0x11, 0x15, 0x15, 0x1b, 0x11},	// W
	{0x11, 0x11, 0x0a, 0x04, 0x0a, 0x11, 0x11},	// X
	{0x11, 0x11, 0x11, 0x0a, 0x04, 0x04, 0x04},	// Y
	{0x1f, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1f},	// Z
	{0x0e, 0x08, 0x08, 0x08, 0x08, 0x08, 0x0e},	// [
	{0x10, 0x10, 0x08, 0x04, 0x02, 0x01, 0x01},	// backslash
	{0x0e, 0x02, 0x02, 0x02, 0x02, 0x02, 0x0e},	// ]
	{0x04, 0x0a, 0x11, 0x00, 0x00, 0x00, 0x00},	// ^
	{0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x1f},	// _
	{0x08, 0x04, 0x02, 0x00, 0x00, 0x00, 0x00},	// `
	{0x00, 0x00, 0x0e, 0x01, 0x0f, 0x11, 0x0f},	// a
	{0x10, 0x10, 0x1e, 0x11, 0x11, 0x11, 0x1e},	// b
	{0x00, 0x00, 0x0e, 0x11, 0x10, 0x11, 0x0e},	// c
	{0x01, 0x01, 0x0f, 0x11, 0x11, 0x11, 0x0f},	// d
	{0x00, 0x00, 0x0e, 0x11, 0x1f, 0x10, 0x0e},	// e
	{0x06, 0x09, 0x08, 0x1c, 0x08, 0x08, 0x08},	// f
	{0x0f, 0x11, 0x11, 0x11, 0x0f, 0x01, 0x0e},	// g
	{0x10, 0x10, 0x16, 0x19, 0x11, 0x11, 0x11},	// h
	{0x04, 0x00, 0x0c, 0x04, 0x04, 0x04, 0x0e},	// i
	{0x02, 0x00, 0x06, 0x02, 0x02, 0x12, 0x0c},	// j
	{0x10, 0x10, 0x12, 0x14, 0x18, 0x14, 0x12},	// k
	{0x0c, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0e},	// l
	{0x00, 0x00, 0x1a, 0x15, 0x15, 0x15, 0x15},	// m
	{0x00, 0x00, 0x16, 0x19, 0x11, 0x11, 0x11},	// n
	{0x00, 0x00, 0x0e, 0x11, 0x11, 0x11, 0x0e},	// o
	{0x1e, 0x11, 0x11, 0x11, 0x1e, 0x10, 0x10},	// p
	{0x0f, 0x11, 0x11, 0x11, 0x0f, 0x01, 0x01},	// q
	{0x00, 0x00, 0x16, 0x19, 0x10, 0x10, 0x10},	// r
	{0x00, 0x00, 0x0f, 0x10, 0x0e, 0x01, 0x1e},	// s
	{0x08, 0x08, 0x1c, 0x08, 0x08, 0x09, 0x06},	// t
	{0x00, 0x00, 0x11, 0x11, 0x11, 0x13, 0x0d},	// u
	{0x00, 0x00, 0x11, 0x11, 0x11, 0x0a, 0x04},	// v
	{0x00, 0x00, 0x11, 0x11, 0x15, 0x15, 0x0a},	// w
	{0x00, 0x00, 0x11, 0x0a, 0x04, 0x0a, 0x11},	// x
	{0x11, 0x11, 0x11, 0x11, 0x0f, 0x01, 0x0e},	// y
	{0x00, 0x00, 0x1f, 0x02, 0x04, 0x08, 0x1f},	// z
	{0x02, 0x04, 0x04, 0x08, 0x04, 0x04, 0x02},	// {
	{0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04},	// |
	{0x08, 0x04, 0x04, 0x02, 0x04, 0x04, 0x08},	// }
	{0x00, 0x00, 0x08, 0x15, 0x02, 0x00, 0x00},	// ~
};

#define	MAX_ENTRIES		64
#define	MAX_LAUNCHMAPS	2048
#define	ROWS			12
#define	ROWHEIGHT		14
#define	LISTTOP			62

typedef struct
{
	game_t	game;
	char	root[GAMEDATA_PATH], folder[64], title[80];
} entry_t;

enum {PAGE_GAMES, PAGE_MAPS, PAGE_FOLDER};

static struct
{
	int		page, cursor, top;
	entry_t	entries[MAX_ENTRIES];
	int		numentries;
	int		chosen, gamestop;			// the entry whose maps are listed, and the games' scroll
	char	(*maps)[64];
	int		nummaps;
	gamedata_t	*data;
	char	typed[GAMEDATA_PATH];
	char	message[160];
	char	listfile[GAMEDATA_PATH];
} l;

/*
==============================================================================

THE GAMES

==============================================================================
*/

static void Say (const char *format, const char *a, const char *b)
{
	snprintf (l.message, sizeof(l.message), format, a, b);
}

static const char *FolderTitle (const char *folder)
{
	static const char	*titles[][2] =
	{
		{"id1", "Quake"}, {"hipnotic", "Scourge of Armagon"}, {"rogue", "Dissolution of Eternity"},
		{"dopa", "Dimension of the Past"}, {"mg1", "Dimension of the Machine"}, {"mg3", "Dawn of the Machine"},
	};
	int		i;

	for (i=0 ; i<(int)(sizeof(titles) / sizeof(titles[0])) ; i++)
		if (!strcasecmp (folder, titles[i][0]))
			return titles[i][1];
	return folder;
}

static void AddEntry (const char *folder, void *context)
{
	const entry_t	*like = context;
	entry_t			*e;
	int				i;

	for (i=0 ; i<l.numentries ; i++)
		if (l.entries[i].game == like->game && !strcmp (l.entries[i].root, like->root) && !strcasecmp (l.entries[i].folder, folder))
			return;
	if (l.numentries == MAX_ENTRIES || strlen (folder) >= sizeof(e->folder))
		return;
	e = &l.entries[l.numentries++];
	*e = *like;
	snprintf (e->folder, sizeof(e->folder), "%s", folder);
	snprintf (e->title, sizeof(e->title), "%s%s", like->game == GAME_QUAKE ? FolderTitle (folder) : Game_Title (like->game), like->title);
}

static int CompareEntries (const void *a, const void *b)
{
	return strcasecmp (((const entry_t *)a)->title, ((const entry_t *)b)->title);
}

// One folder has one name, however it was come by. Left as it is if it isn't there.
static void FullPath (char *path, int size)
{
	char	*full;

#ifdef _WIN32
	full = _fullpath (NULL, path, 0);
#else
	full = realpath (path, NULL);
#endif
	if (full && (int)strlen (full) < size)
		strcpy (path, full);
	free (full);
}

void Launcher_AddRoot (game_t game, const char *from)
{
	entry_t	like;
	char	root[GAMEDATA_PATH], inner[GAMEDATA_PATH], path[GAMEDATA_PATH];
	int		first;

	if (snprintf (root, sizeof(root), "%s", from) >= (int)sizeof(root))
		return;
	FullPath (root, sizeof(root));
	if (!GameData_Find (game, root, NULL, path, sizeof(path)))
		return;
	memset (&like, 0, sizeof(like));
	like.game = game;
	snprintf (like.root, sizeof(like.root), "%s", root);
	if (game == GAME_QUAKE)
	{
		GameData_Unmount (l.data);
		l.data = GameData_Mount (game, root, NULL);
		if (l.data)
		{	// what tells the rerelease's data is its text
			int		length;
			void	*text = GameData_Load (l.data, "localization/loc_english.txt", &length);

			if (text)
				strcpy (like.title, " (2021)");
			free (text);
		}
		GameData_Unmount (l.data);
		l.data = NULL;
	}
	AddEntry (Game_Folder (game), &like);
	if (game != GAME_QUAKE)
		return;		// their expansions come later
	first = l.numentries;
	GameData_Folders (game, root, AddEntry, &like);
	qsort (l.entries + first, l.numentries - first, sizeof(entry_t), CompareEntries);
	if (snprintf (inner, sizeof(inner), "%s/rerelease", root) < (int)sizeof(inner)
		&& GameData_Find (game, inner, NULL, path, sizeof(path)))
		Launcher_AddRoot (game, inner);
}

int Launcher_Identify (char *path, int size)
{
	char	try[GAMEDATA_PATH];
	int		up, game, n;

	n = strlen (path);
	while (n > 1 && (path[n-1] == '/' || path[n-1] == '\\' || isspace ((unsigned char)path[n-1])))
		path[--n] = 0;
	snprintf (try, sizeof(try), "%s", path);
	for (up=0 ; up<2 ; up++)
	{
		for (game=0 ; game<NUM_GAMES ; game++)
			if (GameData_Find (game, try, NULL, NULL, 0))
			{
				snprintf (path, size, "%s", try);
				return game;
			}
		n = strlen (try);		// maybe it's id1 itself
		while (n && try[n-1] != '/' && try[n-1] != '\\')
			n--;
		if (n < 2)
			break;
		try[n-1] = 0;
	}
	return -1;
}

static void ReadList (const char *listfile, void (*found) (game_t game, const char *root, void *context), void *context)
{
	FILE	*f = fopen (listfile, "r");
	char	line[GAMEDATA_PATH + 32], *space;
	int		game;

	if (!f)
		return;
	while (fgets (line, sizeof(line), f))
	{
		line[strcspn (line, "\r\n")] = 0;
		space = strchr (line, ' ');
		if (!space)
			continue;
		*space = 0;
		game = Game_Named (line);
		if (game >= 0)
			found (game, space + 1, context);
	}
	fclose (f);
}

static void AddListed (game_t game, const char *root, void *context)
{
	(void)context;
	Launcher_AddRoot (game, root);
}

typedef struct { game_t game; char *root; int size; } wanted_t;

static void KeepListed (game_t game, const char *root, void *context)
{
	wanted_t	*w = context;

	if (game == w->game && GameData_Find (game, root, NULL, NULL, 0))
		snprintf (w->root, w->size, "%s", root);
}

void Launcher_ListedRoot (const char *listfile, game_t game, char *root, int size)
{
	wanted_t	w = {game, root, size};

	root[0] = 0;
	ReadList (listfile, KeepListed, &w);
}

static void AddFolder (const char *folder)
{
	char	path[GAMEDATA_PATH];
	int		game, before = l.numentries, i;
	FILE	*f;

	if (snprintf (path, sizeof(path), "%s", folder) >= (int)sizeof(path))
		return;
	FullPath (path, sizeof(path));		// it's remembered for a start from anywhere
	game = Launcher_Identify (path, sizeof(path));
	if (game < 0)
	{
		Say ("No id1, baseq2 or baseq3 with game data in %s", folder, "");
		return;
	}
	Launcher_AddRoot (game, path);
	l.page = PAGE_GAMES;
	if (l.numentries == before)
	{
		Say ("%s there is listed already", Game_Title (game), "");
		return;
	}
	l.cursor = before;
	f = fopen (l.listfile, "a");
	i = f ? fprintf (f, "%s %s\n", Game_Key (game), path) : -1;
	if (f && fclose (f))
		i = -1;
	if (i < 0)
		Say ("Added %s, but it couldn't be remembered in %s", Game_Title (game), l.listfile);
	else
		Say ("Added %s", Game_Title (game), "");
}

static void AddMap (const char *name, void *context)
{
	char	*end;

	(void)context;
	name += strlen ("maps/");
	if (l.nummaps == MAX_LAUNCHMAPS || strlen (name) >= sizeof(l.maps[0]) || !strncasecmp (name, "b_", 2) || strpbrk (name, "/\""))
		return;		// b_ are Quake's boxes of ammunition
	strcpy (l.maps[l.nummaps], name);
	end = strrchr (l.maps[l.nummaps++], '.');
	*end = 0;
}

static int CompareMaps (const void *a, const void *b)
{
	return strcasecmp (a, b);
}

static void OpenMaps (int entry)
{
	entry_t	*e = &l.entries[entry];

	GameData_Unmount (l.data);
	l.data = GameData_Mount (e->game, e->root, e->folder);
	if (!l.data || (!l.maps && !(l.maps = malloc (MAX_LAUNCHMAPS * sizeof(l.maps[0])))))
	{
		Say ("%s's files can't be read", e->title, "");
		return;
	}
	l.nummaps = 0;
	GameData_List (l.data, "maps/", ".bsp", AddMap, NULL);
	qsort (l.maps, l.nummaps, sizeof(l.maps[0]), CompareMaps);
	l.chosen = entry;
	l.gamestop = l.top;
	l.page = PAGE_MAPS;
	l.cursor = l.top = 0;
	if (!l.nummaps)
		Say ("%s has no maps", e->title, "");
}

static launchstate_t Start (const entry_t *e, const char *map, launchchoice_t *choice)
{
	memset (choice, 0, sizeof(*choice));
	choice->game = e->game;
	strcpy (choice->root, e->root);
	strcpy (choice->folder, e->folder);
	strcpy (choice->map, map);
	return LAUNCHER_START;
}

static launchstate_t StartMap (const char *map, launchchoice_t *choice)
{
	mapinfo_t	info;
	mapstatus_t	status = MAP_MISSING;
	char		file[80];
	void		*bsp;
	int			length;

	snprintf (file, sizeof(file), "maps/%s.bsp", map);
	bsp = GameData_Load (l.data, file, &length);
	if (bsp)
		status = Map_InspectMemory (bsp, length, &info);
	free (bsp);
	if (status == MAP_UNSUPPORTED && ((l.entries[l.chosen].game == GAME_QUAKE2 && info.format == MAPFORMAT_QUAKE2)
		|| (l.entries[l.chosen].game == GAME_QUAKE3 && info.format == MAPFORMAT_QUAKE3)))
		return Start (&l.entries[l.chosen], map, choice);		// if it can't be played, why is said by who's asked to
	if (status == MAP_PLAYABLE && info.entitylen && l.entries[l.chosen].game == GAME_QUAKE)
		return Start (&l.entries[l.chosen], map, choice);
	if (status == MAP_UNSUPPORTED)
		Say ("%s is a %s map, which upQuake can't play yet", map, Map_FormatName (info.format));
	else if (status == MAP_UNRECOGNIZED)
		Say ("%s isn't in a map format upQuake knows", map, "");
	else
		Say ("%s is damaged or incomplete", map, "");
	return LAUNCHER_OPEN;
}

/*
==============================================================================

INPUT

==============================================================================
*/

static int NumRows (void)
{
	return l.page == PAGE_GAMES ? l.numentries + 1 : l.page == PAGE_MAPS ? l.nummaps : 0;
}

static void MoveTo (int row)
{
	int		rows = NumRows ();

	if (row >= rows)
		row = rows - 1;
	if (row < 0)
		row = 0;
	l.cursor = row;
	if (l.top > row)
		l.top = row;
	if (l.top < row - ROWS + 1)
		l.top = row - ROWS + 1;
}

static launchstate_t Choose (int maps, launchchoice_t *choice)
{
	l.message[0] = 0;
	if (l.page == PAGE_FOLDER)
	{
		if (l.typed[0])
			AddFolder (l.typed);
		if (l.page == PAGE_GAMES)
			MoveTo (l.cursor);
		return LAUNCHER_OPEN;
	}
	if (l.page == PAGE_MAPS)
		return l.nummaps && !maps ? StartMap (l.maps[l.cursor], choice) : LAUNCHER_OPEN;
	if (l.cursor == l.numentries)
	{
		l.page = PAGE_FOLDER;
		l.typed[0] = 0;
		return LAUNCHER_OPEN;
	}
	if (!maps && l.entries[l.cursor].game == GAME_QUAKE)
		return Start (&l.entries[l.cursor], "", choice);
	OpenMaps (l.cursor);
	return LAUNCHER_OPEN;
}

static launchstate_t Back (void)
{
	l.message[0] = 0;
	if (l.page == PAGE_GAMES)
		return LAUNCHER_QUIT;
	if (l.page == PAGE_MAPS)
	{
		GameData_Unmount (l.data);
		l.data = NULL;
		l.top = l.gamestop;
		l.cursor = l.chosen;
	}
	l.page = PAGE_GAMES;
	MoveTo (l.cursor);
	return LAUNCHER_OPEN;
}

static void Type (const char *text)
{
	size_t	n = strlen (l.typed);

	while (*text && *text != '\r' && *text != '\n' && n < sizeof(l.typed) - 1)
		l.typed[n++] = *text++;
	l.typed[n] = 0;
}

static launchstate_t Key (SDL_Keycode key, int mod, launchchoice_t *choice)
{
	char	*text;
	size_t	n;

	switch (key)
	{
	case SDLK_ESCAPE:
		return Back ();
	case SDLK_RETURN:
	case SDLK_KP_ENTER:
		return Choose (0, choice);
	}
	if (l.page == PAGE_FOLDER)
	{
		if (key == SDLK_BACKSPACE)
		{	// a whole character, however many bytes it takes
			for (n = strlen (l.typed) ; n && (l.typed[n-1] & 0xc0) == 0x80 ; n--)
				;
			l.typed[n ? n-1 : 0] = 0;
		}
		else if (key == SDLK_v && (mod & (KMOD_CTRL | KMOD_GUI)) && (text = SDL_GetClipboardText ()) != NULL)
		{
			Type (text);
			SDL_free (text);
		}
		return LAUNCHER_OPEN;
	}
	switch (key)
	{
	case SDLK_UP:		MoveTo (l.cursor - 1); break;
	case SDLK_DOWN:		MoveTo (l.cursor + 1); break;
	case SDLK_PAGEUP:	MoveTo (l.cursor - ROWS); break;
	case SDLK_PAGEDOWN:	MoveTo (l.cursor + ROWS); break;
	case SDLK_HOME:		MoveTo (0); break;
	case SDLK_END:		MoveTo (NumRows () - 1); break;
	case SDLK_RIGHT:	return Choose (1, choice);
	case SDLK_LEFT:		return l.page == PAGE_GAMES ? LAUNCHER_OPEN : Back ();
	default:
		if (l.page == PAGE_MAPS && key > 32 && key < 127)
		{	// to the next map that starts with it
			int		i;

			for (i=1 ; i<=l.nummaps ; i++)
				if (tolower ((unsigned char)l.maps[(l.cursor + i) % l.nummaps][0]) == key)
				{
					MoveTo ((l.cursor + i) % l.nummaps);
					break;
				}
		}
	}
	return LAUNCHER_OPEN;
}

// Mouse positions are in the picture's own pixels
launchstate_t Launcher_Event (const SDL_Event *event, launchchoice_t *choice)
{
	int		row;

	switch (event->type)
	{
	case SDL_QUIT:
		return LAUNCHER_QUIT;
	case SDL_KEYDOWN:
		return Key (event->key.keysym.sym, event->key.keysym.mod, choice);
	case SDL_TEXTINPUT:
		if (l.page == PAGE_FOLDER)
			Type (event->text.text);
		break;
	case SDL_DROPFILE:
		l.message[0] = 0;
		AddFolder (event->drop.file);
		MoveTo (l.cursor);
		break;
	case SDL_MOUSEMOTION:
	case SDL_MOUSEBUTTONDOWN:
		row = event->type == SDL_MOUSEMOTION ? event->motion.y : event->button.y;
		if (event->type == SDL_MOUSEBUTTONDOWN && event->button.button == SDL_BUTTON_RIGHT)
			return Back ();
		if (row < LISTTOP || row >= LISTTOP + ROWS * ROWHEIGHT)
			break;
		row = (row - LISTTOP) / ROWHEIGHT + l.top;
		if (row >= NumRows ())
			break;
		l.cursor = row;
		if (event->type == SDL_MOUSEBUTTONDOWN && event->button.button == SDL_BUTTON_LEFT)
			return Choose (0, choice);
		break;
	case SDL_MOUSEWHEEL:
		MoveTo (l.cursor - event->wheel.y);
		break;
	case SDL_CONTROLLERBUTTONDOWN:
		switch (event->cbutton.button)
		{
		case SDL_CONTROLLER_BUTTON_DPAD_UP:		return Key (SDLK_UP, 0, choice);
		case SDL_CONTROLLER_BUTTON_DPAD_DOWN:	return Key (SDLK_DOWN, 0, choice);
		case SDL_CONTROLLER_BUTTON_DPAD_RIGHT:	return Key (SDLK_RIGHT, 0, choice);
		case SDL_CONTROLLER_BUTTON_DPAD_LEFT:	return Key (SDLK_LEFT, 0, choice);
		case SDL_CONTROLLER_BUTTON_A:			return Choose (0, choice);
		case SDL_CONTROLLER_BUTTON_B:			return Back ();
		}
		break;
	}
	return LAUNCHER_OPEN;
}

/*
==============================================================================

THE PICTURE

==============================================================================
*/

#define	BACK	0x14110f
#define	BAR		0x4a2512
#define	ACCENT	0xe8813a
#define	BRIGHT	0xf2e9dc
#define	PLAIN	0xb9aea0
#define	DIM		0x7a7066

static void Fill (SDL_Surface *out, int x, int y, int w, int h, unsigned rgb)
{
	SDL_Rect	r = {x, y, w, h};

	SDL_FillRect (out, &r, SDL_MapRGB (out->format, rgb >> 16, rgb >> 8 & 255, rgb & 255));
}

static int Text (SDL_Surface *out, int x, int y, int scale, unsigned rgb, const char *text)
{
	const unsigned char	*glyph;
	int					c, row, col, hang;

	for ( ; *text ; text++)
	{
		c = (unsigned char)*text;
		if ((c & 0xc0) == 0x80)
			continue;		// the rest of a character the font hasn't
		if (x + 5 * scale > out->w)
			break;
		glyph = font[c < 32 || c > 126 ? '?' - 32 : c - 32];
		hang = strchr ("gpqy", c) ? 2 : 0;
		for (row=0 ; row<7 ; row++)
			for (col=0 ; col<5 ; col++)
				if (glyph[row] & 16 >> col)
					Fill (out, x + col * scale, y + (row + hang) * scale, scale, scale, rgb);
		x += 6 * scale;
	}
	return x;
}

void Launcher_Draw (SDL_Surface *out)
{
	int			i, row, y, rows = NumRows (), shown;
	unsigned	color;
	const char	*help;

	Fill (out, 0, 0, out->w, out->h, BACK);
	for (i=0 ; i<9 ; i++)		// an arrow up, on a step
		Fill (out, 24 - i, 14 + i, 2 * i + 2, 1, ACCENT);
	Fill (out, 22, 23, 6, 8, ACCENT);
	Fill (out, 16, 33, 18, 2, PLAIN);
	Text (out, 44, 15, 3, BRIGHT, "upQuake");
	Fill (out, 16, 44, out->w - 32, 1, BAR);
	if (l.page == PAGE_GAMES)
		Text (out, 16, 50, 1, DIM, "Choose a game");
	else if (l.page == PAGE_MAPS)
		Text (out, Text (out, 16, 50, 1, ACCENT, l.entries[l.chosen].title), 50, 1, DIM, "  maps");
	else
		Text (out, 16, 50, 1, DIM, "The folder that holds id1, baseq2 or baseq3");

	for (row=0 ; row<ROWS && l.top + row < rows ; row++)
	{
		i = l.top + row;
		y = LISTTOP + row * ROWHEIGHT;
		if (i == l.cursor)
		{
			Fill (out, 12, y, out->w - 24, ROWHEIGHT - 1, BAR);
			Fill (out, 12, y, 2, ROWHEIGHT - 1, ACCENT);
		}
		color = i == l.cursor ? BRIGHT : PLAIN;
		if (l.page == PAGE_MAPS)
			Text (out, 20, y + 3, 1, color, l.maps[i]);
		else if (i == l.numentries)
			Text (out, 20, y + 3, 1, color, "Add a game's folder...");
		else
		{
			const char	*root = l.entries[i].root;
			int			x = Text (out, 20, y + 3, 1, color, l.entries[i].title);

			x = x < 236 ? 236 : x + 12;
			// a long path's end says more than its start
			shown = (out->w - 24 - x) / 6;
			if (shown > 3)
			{
				if ((int)strlen (root) > shown)
				{
					x = Text (out, x, y + 3, 1, DIM, "..");
					root += strlen (root) - (shown - 2);
				}
				Text (out, x, y + 3, 1, DIM, root);
			}
		}
	}
	if (rows > ROWS)
		Fill (out, out->w - 10, LISTTOP + l.top * (ROWS * ROWHEIGHT) / rows, 2, ROWS * ROWS * ROWHEIGHT / rows + 1, DIM);
	if (l.page == PAGE_FOLDER)
	{
		const char	*typed = l.typed;

		shown = (out->w - 48) / 6 - 1;
		if ((int)strlen (typed) > shown)
			typed += strlen (typed) - shown;
		Fill (out, 16, LISTTOP + 4, out->w - 32, 15, BAR);
		Fill (out, Text (out, 20, LISTTOP + 8, 1, BRIGHT, typed), LISTTOP + 7, 5, 9, ACCENT);
	}

	Text (out, 16, 238, 1, ACCENT, l.message);
	help = l.page == PAGE_FOLDER ? "Type or paste its path, or drop it here.  Enter adds it.  Esc goes back"
		: l.page == PAGE_MAPS ? "Enter plays the map.  Left or Esc goes back"
		: l.cursor < l.numentries && l.entries[l.cursor].game != GAME_QUAKE ? "Not playable yet.  Enter lists its maps.  Esc quits"
		: l.cursor < l.numentries ? "Enter starts.  Right lists the maps.  Esc quits" : "Enter adds a folder.  Esc quits";
	Text (out, 16, 254, 1, DIM, help);
}

/*
==============================================================================

THE WINDOW

==============================================================================
*/

void Launcher_Open (const char *from, const char *listfile, const char *message)
{
	char	root[GAMEDATA_PATH];
	int		game;

	memset (&l, 0, sizeof(l));
	snprintf (l.listfile, sizeof(l.listfile), "%s", listfile);
	for (game=0 ; game<NUM_GAMES ; game++)
		if (GameData_Search (game, from, root, sizeof(root)))
			Launcher_AddRoot (game, root);
	ReadList (listfile, AddListed, NULL);
	Say ("%s", message ? message : l.numentries ? "" : "No games found yet: add the folder one is installed in", "");
}

void Launcher_Close (void)
{
	GameData_Unmount (l.data);
	free (l.maps);
	memset (&l, 0, sizeof(l));
}

int Launcher_Run (launchchoice_t *choice, const char **error)
{
	SDL_Window		*window = NULL;
	SDL_Surface		*picture = NULL, *screen;
	SDL_Event		event;
	SDL_Rect		to;
	launchstate_t	state = LAUNCHER_OPEN;
	int				i, scale;
	static char		problem[256];		// SDL's own goes with SDL

	*error = NULL;
	if (SDL_Init (SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER) < 0 && SDL_Init (SDL_INIT_VIDEO) < 0)
	{
		snprintf (problem, sizeof(problem), "%s", SDL_GetError ());
		*error = problem;
		return 0;
	}
	window = SDL_CreateWindow ("upQuake", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
		LAUNCHER_WIDTH * 2, LAUNCHER_HEIGHT * 2, SDL_WINDOW_RESIZABLE);
	picture = SDL_CreateRGBSurface (0, LAUNCHER_WIDTH, LAUNCHER_HEIGHT, 32, 0xff0000, 0xff00, 0xff, 0);
	if (!window || !picture)
	{
		snprintf (problem, sizeof(problem), "%s", SDL_GetError ());
		*error = problem;
		state = LAUNCHER_QUIT;
	}
	else
		SDL_SetWindowMinimumSize (window, LAUNCHER_WIDTH, LAUNCHER_HEIGHT);
	for (i=0 ; i<SDL_NumJoysticks () ; i++)
		if (SDL_IsGameController (i))
			SDL_GameControllerOpen (i);		// closed with SDL
	SDL_StartTextInput ();
	while (state == LAUNCHER_OPEN)
	{
		screen = SDL_GetWindowSurface (window);
		if (screen)
		{	// whole pixels, centered
			scale = screen->w / LAUNCHER_WIDTH < screen->h / LAUNCHER_HEIGHT ? screen->w / LAUNCHER_WIDTH : screen->h / LAUNCHER_HEIGHT;
			if (scale < 1)
				scale = 1;
			to.w = LAUNCHER_WIDTH * scale;
			to.h = LAUNCHER_HEIGHT * scale;
			to.x = (screen->w - to.w) / 2;
			to.y = (screen->h - to.h) / 2;
			Launcher_Draw (picture);
			Fill (screen, 0, 0, screen->w, screen->h, BACK);
			SDL_BlitScaled (picture, NULL, screen, &to);
			SDL_UpdateWindowSurface (window);
		}
		else
			to.x = to.y = 0, scale = 2;
		if (!SDL_WaitEvent (&event))
		{
			snprintf (problem, sizeof(problem), "%s", SDL_GetError ());
			*error = problem;
			break;
		}
		do
		{
			if (event.type == SDL_MOUSEMOTION)
				event.motion.y = event.motion.y < to.y ? -1 : (event.motion.y - to.y) / scale;
			else if (event.type == SDL_MOUSEBUTTONDOWN)
				event.button.y = event.button.y < to.y ? -1 : (event.button.y - to.y) / scale;
			else if (event.type == SDL_CONTROLLERDEVICEADDED)
				SDL_GameControllerOpen (event.cdevice.which);
			state = Launcher_Event (&event, choice);
			if (event.type == SDL_DROPFILE)
				SDL_free (event.drop.file);
		} while (state == LAUNCHER_OPEN && SDL_PollEvent (&event));
	}
	SDL_StopTextInput ();
	SDL_FreeSurface (picture);
	if (window)
		SDL_DestroyWindow (window);
	SDL_Quit ();
	return state == LAUNCHER_START;
}
