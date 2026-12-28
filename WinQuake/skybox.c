// Copyright (C) 2026 the upQuake developers
// SPDX-License-Identifier: GPL-2.0-or-later

#include "quakedef.h"
#include <limits.h>

static cvar_t r_skybox = {"r_skybox", "1", true};
static char skybox_name[MAX_QPATH];
static qboolean skybox_drawn;

qboolean Sky_BoxActive (void)
{
	// another game's map has no clouds of Quake's to fall back on
	return skybox_drawn && (r_skybox.value || (cl.worldmodel && cl.worldmodel->brushes));
}

// a TGA picture (uncompressed or run-length, 24 or 32 bits) as RGBA, top
// row first, malloc'd; NULL if it isn't found or isn't one of those
byte *Sky_LoadFace (const char *name, int face, int *width, int *height)
{
	static const char *suffix[6] = {"rt", "lf", "bk", "ft", "up", "dn"};
	char path[MAX_QPATH + 16];
	FILE	*f;
	const char	*base;
	game_t	game;
	byte	*file, *in, *end, *out, *rgba, pixel[4];
	int		size, w, h, x, y, bytes, count;
	qboolean	rle, raw;

	base = MapSource_Split (name, &game);
	if (game != GAME_QUAKE)
	{	// of the game the map's from
		snprintf (path, sizeof(path), "env/%s%s.tga", base, suffix[face]);
		file = MapSource_Load (path, &size);
		if (!file || size < 18)
		{
			free (file);
			return NULL;
		}
	}
	else
	{
		snprintf (path, sizeof(path), "gfx/env/%s%s.tga", name, suffix[face]);
		size = COM_FOpenFile (path, &f);
		if (size < 0 || !f)
			return NULL;
		file = malloc (size);
		if (!file || size < 18 || fread (file, 1, size, f) != (size_t)size)
		{
			fclose (f);
			free (file);
			return NULL;
		}
		fclose (f);
	}
	w = file[12] | file[13] << 8;
	h = file[14] | file[15] << 8;
	bytes = file[16] / 8;
	rle = file[2] == 10;
	if (file[0] > size - 18 || file[1] || (file[2] != 2 && !rle) || (bytes != 3 && bytes != 4) || w <= 0 || h <= 0
		|| w > INT_MAX / (4*h) || !(rgba = malloc ((size_t)w * h * 4)))
	{
		free (file);
		return NULL;
	}
	in = file + 18 + file[0];
	end = file + size;
	count = 0;
	raw = true;
	for (y=0 ; y<h ; y++)
	{
		// bottom row first, unless the descriptor says top
		out = rgba + (((file[17] & 0x20) ? y : h - 1 - y) * w
			+ ((file[17] & 0x10) ? w - 1 : 0)) * 4;
		for (x=0 ; x<w ; x++)
		{
			if (rle && !count)
			{	// a packet: a count, then that many pixels or one for all
				if (in >= end)
					goto bad;
				raw = !(*in & 128);
				count = (*in++ & 127) + 1;
				if (!raw)
				{
					if (end - in < bytes)
						goto bad;
					memcpy (pixel, in, bytes);
					in += bytes;
				}
			}
			if (raw)
			{
				if (end - in < bytes)
					goto bad;
				memcpy (pixel, in, bytes);
				in += bytes;
			}
			if (rle)
				count--;
			out[0] = pixel[2];
			out[1] = pixel[1];
			out[2] = pixel[0];
			out[3] = 255;
			if (x + 1 < w)
				out += (file[17] & 0x10) ? -4 : 4;
		}
	}
	free (file);
	*width = w;
	*height = h;
	return rgba;

bad:
	free (file);
	free (rgba);
	return NULL;
}

// Load the requested skybox unless it is already loaded.
void Sky_SetBox (char *name)
{
	if (!strcmp (name, skybox_name) && (skybox_drawn || !name[0]))
		return;
	snprintf (skybox_name, sizeof(skybox_name), "%s", name);
	skybox_drawn = Sky_LoadBox (name);
	if (name[0] && !skybox_drawn)
		Con_Printf ("Couldn't load skybox %s\n", name);
}

// the skybox the new map names: none if it names none
void Sky_NewMap (void)
{
	char	key[128], *data, name[MAX_QPATH];
	int		n;

	name[0] = 0;
	data = cl.worldmodel ? cl.worldmodel->entities : NULL;
	if (data)
		data = COM_Parse (data);
	if (data && com_token[0] == '{')
		while (1)
		{
			data = COM_Parse (data);
			if (!data || com_token[0] == '}')
				break;
			snprintf (key, sizeof(key), "%s", com_token);
			for (n = strlen (key) ; n && key[n-1] == ' ' ; n--)
				key[n-1] = 0;
			data = COM_Parse (data);
			if (!data)
				break;
			if (!strcmp (key, "sky") || !strcmp (key, "_sky") || !strcmp (key, "skyname") || !strcmp (key, "qlsky"))
				snprintf (name, sizeof(name), "%s", com_token);
		}
	Sky_SetBox (name);
}

// "sky": the skybox drawn; "sky <name>" another, "sky \"\"" none
static void Sky_f (void)
{
	if (Cmd_Argc () < 2)
		Con_Printf ("skybox: \"%s\"%s\n", skybox_name, skybox_name[0] && !skybox_drawn ? " (not found)" : "");
	else
		Sky_SetBox (Cmd_Argv (1));
}

void Sky_Init (void)
{
	Cvar_RegisterVariable (&r_skybox);
	Cmd_AddCommand ("sky", Sky_f);
}
