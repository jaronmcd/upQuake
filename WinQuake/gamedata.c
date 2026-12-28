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
// gamedata.c -- where the three games are installed, and reading their files

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include "archive.h"
#include "gamedata.h"

static const struct
{
	const char	*key, *alias, *title, *folder, *suffix;
	const char	*installs[6];		// what its folder is usually called
} games[NUM_GAMES] =
{
	{"quake", "q1", "Quake", "id1", ".pak", {"Quake", "Quake 1", "Quake1"}},
	{"quake2", "q2", "Quake II", "baseq2", ".pak", {"Quake 2", "Quake2", "Quake II"}},
	{"quake3", "q3", "Quake III Arena", "baseq3", ".pk3", {"Quake 3 Arena", "Quake3", "Quake III Arena", "Quake 3", "Quake III"}},
};

const char *Game_Key (game_t game) { return games[game].key; }
const char *Game_Title (game_t game) { return games[game].title; }
const char *Game_Folder (game_t game) { return games[game].folder; }

int Game_Named (const char *name)
{
	int		i;

	for (i=0 ; i<NUM_GAMES ; i++)
		if (!strcasecmp (name, games[i].key) || !strcasecmp (name, games[i].alias))
			return i;
	return -1;
}

static int EndsIn (const char *name, const char *suffix)
{
	size_t	n = strlen (name), s = strlen (suffix);

	return n > s && !strcasecmp (name + n - s, suffix);
}

/*
==============================================================================

INSTALLATIONS

==============================================================================
*/

int GameData_FindPath (const char *dir, const char *name, char *path, int size)
{
	char			part[256];
	struct stat		st;
	DIR				*d;
	struct dirent	*de;
	int				n, at, found;

	if (snprintf (path, size, "%s/%s", dir, name) >= size)
		return 0;
	if (!stat (path, &st))
		return 1;
#ifndef _WIN32
	at = snprintf (path, size, "%s", dir);
	while (*name)
	{
		n = strcspn (name, "/");
		if (n >= (int)sizeof(part) || at + n + 2 > size)
			return 0;
		memcpy (part, name, n);
		part[n] = 0;
		d = opendir (path);
		if (!d)
			return 0;
		found = 0;
		while (!found && (de = readdir (d)) != NULL)
			if (!strcasecmp (de->d_name, part))
			{
				snprintf (path + at, size - at, "/%s", de->d_name);
				found = 1;
			}
		closedir (d);
		if (!found)
			return 0;
		at += n + 1;
		name += n + (name[n] == '/');
	}
	return !stat (path, &st);
#else
	(void)part, (void)d, (void)de, (void)n, (void)at, (void)found;
	return 0;
#endif
}

static int HoldsGame (game_t game, const char *path)
{
	DIR				*dir = opendir (path);
	struct dirent	*de;
	int				holds = 0;

	if (!dir)
		return 0;
	while (!holds && (de = readdir (dir)) != NULL)
		holds = EndsIn (de->d_name, games[game].suffix) || !strcasecmp (de->d_name, "maps")
			|| (game == GAME_QUAKE && !strcasecmp (de->d_name, "progs.dat"));
	closedir (dir);
	return holds;
}

// 2 for one in the rerelease's folder
static int FindFolder (game_t game, const char *root, const char *folder, char *path, int size)
{
	char	inside[300];

	if (!*root || !*folder || strlen (folder) > 255 || strpbrk (folder, "/\\:") || strchr (".-+", folder[0]))
		return 0;		// a dash or plus would be read as a switch or command
	if (GameData_FindPath (root, folder, path, size) && HoldsGame (game, path))
		return 1;
	if (game != GAME_QUAKE)
		return 0;
	snprintf (inside, sizeof(inside), "rerelease/%s", folder);
	return GameData_FindPath (root, inside, path, size) && HoldsGame (game, path) ? 2 : 0;
}

int GameData_Find (game_t game, const char *root, const char *folder, char *path, int size)
{
	char	where[GAMEDATA_PATH];

	if (!FindFolder (game, root, folder ? folder : games[game].folder, where, sizeof(where)))
		return 0;
	if (path)
		snprintf (path, size, "%s", where);
	return 1;
}

int GameData_Search (game_t game, const char *from, char *root, int size)
{
	static const char	*around[] = {"", "/..", "/../.."};		// Quake/rerelease and a game's own folder are one deeper
	char	dir[GAMEDATA_PATH], path[GAMEDATA_PATH];
	int		i, j;

	if (!*from)
		return 0;
	for (i=0 ; i<3 ; i++)
	{
		if (snprintf (dir, sizeof(dir), "%s%s", from, around[i]) >= (int)sizeof(dir))
			return 0;
		if (GameData_Find (game, dir, NULL, NULL, 0))
			return snprintf (root, size, "%s", dir) < size;
		for (j=0 ; j<6 && games[game].installs[j] ; j++)
			if (GameData_FindPath (dir, games[game].installs[j], path, sizeof(path)) && GameData_Find (game, path, NULL, NULL, 0))
				return snprintf (root, size, "%s", path) < size;
	}
	return 0;
}

void GameData_Folders (game_t game, const char *root, void (*found) (const char *name, void *context), void *context)
{
	DIR				*dir = opendir (root);
	struct dirent	*de;
	char			path[GAMEDATA_PATH];

	if (!dir)
		return;
	while ((de = readdir (dir)) != NULL)
		if (strcasecmp (de->d_name, games[game].folder) && FindFolder (game, root, de->d_name, path, sizeof(path)) == 1)
			found (de->d_name, context);
	closedir (dir);
}

/*
==============================================================================

FILES

==============================================================================
*/

typedef struct layer_s
{
	struct layer_s	*next;
	archive_t		*archive;
	char			path[GAMEDATA_PATH];	// a folder, if there's no archive
} layer_t;

struct gamedata_s
{
	game_t	game;
	layer_t	*layers;		// the first is looked in first
};

static int AddLayer (gamedata_t *data, const char *path, int folder)
{
	layer_t		*layer = calloc (1, sizeof(*layer));
	const char	*error;

	if (!layer)
		return 0;
	snprintf (layer->path, sizeof(layer->path), "%s", path);
	if (!folder)
	{
		layer->archive = Archive_Open (path, &error);
		if (!layer->archive)
		{
			if (error)
				fprintf (stderr, "%s can't be used: %s\n", path, error);
			free (layer);
			return 0;
		}
	}
	layer->next = data->layers;
	data->layers = layer;
	return 1;
}

static int CompareNames (const void *a, const void *b)
{
	return strcasecmp (*(char *const *)a, *(char *const *)b);
}

// As each game has it: archives before loose files, and the last archive first
static void AddFolder (gamedata_t *data, const char *dir)
{
	char			path[GAMEDATA_PATH], name[32];
	char			**names = NULL, **more;
	DIR				*d;
	struct dirent	*de;
	int				i, count = 0;

	AddLayer (data, dir, 1);
	if (data->game != GAME_QUAKE3)
	{
		for (i=0 ; data->game == GAME_QUAKE || i < 10 ; i++)
		{
			snprintf (name, sizeof(name), "pak%i.pak", i);
			if (GameData_FindPath (dir, name, path, sizeof(path)))
				AddLayer (data, path, 0);
			else if (data->game == GAME_QUAKE)
				break;
		}
		return;
	}
	d = opendir (dir);
	if (!d)
		return;
	while ((de = readdir (d)) != NULL)
	{
		if (!EndsIn (de->d_name, ".pk3"))
			continue;
		more = realloc (names, (count + 1) * sizeof(*names));
		if (!more)
			break;
		names = more;
		names[count] = strdup (de->d_name);
		if (!names[count])
			break;
		count++;
	}
	closedir (d);
	if (count)
		qsort (names, count, sizeof(*names), CompareNames);
	for (i=0 ; i<count ; i++)
	{
		if (snprintf (path, sizeof(path), "%s/%s", dir, names[i]) < (int)sizeof(path))
			AddLayer (data, path, 0);
		free (names[i]);
	}
	free (names);
}

gamedata_t *GameData_Mount (game_t game, const char *root, const char *folder)
{
	gamedata_t	*data;
	char		path[GAMEDATA_PATH], base[GAMEDATA_PATH], inner[GAMEDATA_PATH];
	int			where;

	if (!FindFolder (game, root, games[game].folder, base, sizeof(base)))
		return NULL;
	where = 0;
	if (folder && strcasecmp (folder, games[game].folder))
	{
		where = FindFolder (game, root, folder, path, sizeof(path));
		if (!where)
			return NULL;
	}
	data = calloc (1, sizeof(*data));
	if (!data)
		return NULL;
	data->game = game;
	AddFolder (data, base);
	if (where == 2 && GameData_FindPath (root, "rerelease/id1", inner, sizeof(inner)) && strcmp (inner, base))
		AddFolder (data, inner);		// what the rerelease's own expansions build on
	if (where)
		AddFolder (data, path);
	return data;
}

void GameData_Unmount (gamedata_t *data)
{
	layer_t	*layer;

	if (!data)
		return;
	while ((layer = data->layers) != NULL)
	{
		data->layers = layer->next;
		Archive_Close (layer->archive);
		free (layer);
	}
	free (data);
}

static void *LoadLoose (const char *path, int *length)
{
	FILE		*f;
	struct stat	st;
	char		*out = NULL;

	if (stat (path, &st) || !S_ISREG (st.st_mode) || st.st_size > GAMEDATA_FILE)
		return NULL;
	f = fopen (path, "rb");
	if (!f)
		return NULL;
	out = malloc ((size_t)st.st_size + 1);
	if (out && fread (out, 1, st.st_size, f) == (size_t)st.st_size)
	{
		out[st.st_size] = 0;
		*length = (int)st.st_size;
	}
	else
	{
		free (out);
		out = NULL;
	}
	fclose (f);
	return out;
}

void *GameData_Load (gamedata_t *data, const char *name, int *length)
{
	layer_t	*layer;
	char	clean[ARCHIVE_NAME], path[GAMEDATA_PATH];
	int		i;

	*length = 0;
	if (!Archive_CleanName (name, clean, sizeof(clean)))
		return NULL;
	for (layer = data->layers ; layer ; layer = layer->next)
	{
		if (layer->archive)
		{
			i = Archive_Find (layer->archive, clean);
			if (i >= 0)
				return Archive_Read (layer->archive, i, GAMEDATA_FILE, length);
		}
		else if (GameData_FindPath (layer->path, clean, path, sizeof(path)))
			return LoadLoose (path, length);
	}
	return NULL;
}

FILE *GameData_Open (gamedata_t *data, const char *name, int *length)
{
	layer_t			*layer;
	archivefile_t	*file;
	struct stat		st;
	FILE			*f;
	char			clean[ARCHIVE_NAME], path[GAMEDATA_PATH];
	int				i;

	*length = 0;
	if (!Archive_CleanName (name, clean, sizeof(clean)))
		return NULL;
	for (layer = data->layers ; layer ; layer = layer->next)
	{
		if (!layer->archive)
		{
			if (!GameData_FindPath (layer->path, clean, path, sizeof(path)))
				continue;
			if (stat (path, &st) || !S_ISREG (st.st_mode) || st.st_size > 0x7fffffff)
				return NULL;
			f = fopen (path, "rb");
			if (f)
				*length = (int)st.st_size;
			return f;
		}
		i = Archive_Find (layer->archive, clean);
		if (i < 0)
			continue;
		file = &layer->archive->files[i];
		if (layer->archive->pk3 || file->size > 0x7fffffff)
			return NULL;
		f = fopen (layer->path, "rb");
		if (f && fseek (f, file->offset, SEEK_SET))
		{
			fclose (f);
			f = NULL;
		}
		if (f)
			*length = (int)file->size;
		return f;
	}
	return NULL;
}

static int ListedBefore (gamedata_t *data, layer_t *upto, const char *name)
{
	layer_t	*layer;
	char	path[GAMEDATA_PATH];

	for (layer = data->layers ; layer != upto ; layer = layer->next)
		if (layer->archive ? Archive_Find (layer->archive, name) >= 0 : GameData_FindPath (layer->path, name, path, sizeof(path)))
			return 1;
	return 0;
}

void GameData_List (gamedata_t *data, const char *prefix, const char *suffix,
	void (*found) (const char *name, void *context), void *context)
{
	layer_t			*layer;
	DIR				*dir;
	struct dirent	*de;
	char			path[GAMEDATA_PATH], name[ARCHIVE_NAME];
	const char		*file;
	int				i, n = strlen (prefix);

	for (layer = data->layers ; layer ; layer = layer->next)
	{
		if (layer->archive)
		{
			for (i=0 ; i<layer->archive->count ; i++)
			{
				file = layer->archive->files[i].name;
				if (!strncasecmp (file, prefix, n) && EndsIn (file + n, suffix)
					&& Archive_Find (layer->archive, file) == i && !ListedBefore (data, layer, file))
					found (file, context);
			}
			continue;
		}
		if (!GameData_FindPath (layer->path, prefix, path, sizeof(path)) || !(dir = opendir (path)))
			continue;
		while ((de = readdir (dir)) != NULL)
			if (EndsIn (de->d_name, suffix)
				&& snprintf (name, sizeof(name), "%s%s", prefix, de->d_name) < (int)sizeof(name)
				&& !ListedBefore (data, layer, name))
				found (name, context);
		closedir (dir);
	}
}

/*
==============================================================================

THE MAP'S GAME

==============================================================================
*/

static char				roots[NUM_GAMES][GAMEDATA_PATH];
static gamedata_t		*source;			// the current map's, NULL for Quake's own
static unsigned char	palette[768];
static int				haspalette;

const char *MapSource_Split (const char *name, game_t *game)
{
	char		key[16];
	const char	*colon = strchr (name, ':');
	int			named;

	*game = GAME_QUAKE;
	if (!colon || colon - name >= (int)sizeof(key))
		return name;
	memcpy (key, name, colon - name);
	key[colon - name] = 0;
	named = Game_Named (key);
	if (named < 0)
		return name;
	*game = named;
	return colon + 1;
}

void MapSource_SetRoot (game_t game, const char *root)
{
	snprintf (roots[game], sizeof(roots[game]), "%s", root);
}

const char *MapSource_Root (game_t game)
{
	return roots[game];
}

void *MapSource_LoadMap (const char *name, int *length)
{
	game_t		game;
	const char	*map = MapSource_Split (name, &game);
	gamedata_t	*data;
	char		file[ARCHIVE_NAME];
	void		*out;

	*length = 0;
	if (game == GAME_QUAKE || !*map || snprintf (file, sizeof(file), "maps/%s.bsp", map) >= (int)sizeof(file))
		return NULL;
	data = source && source->game == game ? source : GameData_Mount (game, roots[game], NULL);
	if (!data)
		return NULL;
	out = GameData_Load (data, file, length);
	if (data != source)
		GameData_Unmount (data);
	return out;
}

// Quake II's colors: the 256 that end pics/colormap.pcx
int GameData_Quake2Palette (gamedata_t *data, unsigned char *out)
{
	unsigned char	*pcx;
	int				length, valid;

	pcx = GameData_Load (data, "pics/colormap.pcx", &length);
	valid = pcx && length >= 128 + 769 && pcx[0] == 10 && pcx[length - 769] == 12;
	if (valid && out)
		memcpy (out, pcx + length - 768, 768);
	free (pcx);
	return valid;
}

int MapSource_Begin (const char *name)
{
	game_t	game;

	MapSource_End ();
	MapSource_Split (name, &game);
	if (game == GAME_QUAKE)
		return 1;
	source = GameData_Mount (game, roots[game], NULL);
	if (source && game == GAME_QUAKE2)
		haspalette = GameData_Quake2Palette (source, palette);
	if (source && (game != GAME_QUAKE2 || haspalette))
		return 1;
	MapSource_End ();
	return 0;
}

void MapSource_End (void)
{
	GameData_Unmount (source);
	source = NULL;
	haspalette = 0;
}

void *MapSource_Load (const char *name, int *length)
{
	*length = 0;
	return source ? GameData_Load (source, name, length) : NULL;
}

void MapSource_List (const char *prefix, const char *suffix, void (*found) (const char *name, void *context), void *context)
{
	if (source)
		GameData_List (source, prefix, suffix, found, context);
}

int MapSource_Holds (game_t game)
{
	return source && source->game == game;
}

const unsigned char *MapSource_Palette (void)
{
	return haspalette ? palette : NULL;
}
