/*
Copyright (C) 1996-1997 Id Software, Inc.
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
// rerelease.c -- the 2021 rerelease's data, when it's what's loaded, and
// where it's installed beside the original's
//
// Its pak keeps its text in localization/loc_english.txt, and its game
// code, maps and finales use the keys ("$qc_got_item", "$map_bar_drawn")
// in place of the text itself, with {0}, {1} or {} where arguments go:
//
//	qc_got_item = "You got {0}\n"
//
// Finding that file is how the rerelease's data is recognised.  Its
// quake.rc and game code also set a few settings of their own, made here
// then, under their own names; with the original data none of this is.
// The game code's engine functions are in pr_cmds.c.

#include "quakedef.h"

typedef struct
{
	char	*key;		// without the $
	char	*text;
} rrtext_t;

static rrtext_t	*texts;
static int		numtexts;
qboolean		rerelease;		// the rerelease's data is loaded

// set by its game code and quake.rc; nothing here reads them
cvar_t	campaign = {"campaign", "0"};		// counts toward achievements, which need it 0 here
cvar_t	sv_cheats = {"sv_cheats", "0"};		// its game code allows a few more cheats with it
cvar_t	scr_usekfont = {"scr_usekfont", "0"};	// its own console font

/*
==================
RR_Credits_f

The rerelease's game code asks for its credits as the game ends, then
disconnects; there are none here, so the main menu opens instead
==================
*/
static void RR_Credits_f (void)
{
	if (cls.state != ca_dedicated)
		Cbuf_AddText ("togglemenu\n");
}

static int TextCompare (const void *a, const void *b)
{
	return strcmp (((rrtext_t *)a)->key, ((rrtext_t *)b)->key);
}

/*
==================
CopyChar

One character of the file's text, which is UTF-8, as Quake's own
characters (plain ASCII); returns how many bytes it took.  It's written
over the file's own copy, behind where it's read, and is never longer.
==================
*/
static const char	latin[] = "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYPsaaaaaaaceeeeiiiidnooooo/ouuuuypy";	// from U+00C0

static int CopyChar (const byte *in, char **out)
{
	unsigned	c;
	int			len;
	char		one[2] = {0, 0};
	const char	*as = one;

	c = in[0];
	if (c < 0x80)
		len = 1;
	else if ((c & 0xe0) == 0xc0 && (in[1] & 0xc0) == 0x80)
	{
		c = ((c & 0x1f) << 6) | (in[1] & 0x3f);
		len = 2;
	}
	else if ((c & 0xf0) == 0xe0 && (in[1] & 0xc0) == 0x80 && (in[2] & 0xc0) == 0x80)
	{
		c = ((c & 0x0f) << 12) | ((in[1] & 0x3f) << 6) | (in[2] & 0x3f);
		len = 3;
	}
	else
	{
		c = '?';
		for (len=1 ; in[len] && (in[len] & 0xc0) == 0x80 ; len++)
			;
	}
	switch (c)
	{
	case 0x2018: case 0x2019:	as = "'";	break;
	case 0x201c: case 0x201d:	as = "\"";	break;
	case 0x2013: case 0x2014:	as = "-";	break;
	case 0x2026:	as = "...";	break;
	case 0x2122:	as = "";	break;		// trademark
	case 0xa0:		as = " ";	break;
	default:
		if (c < 0x80)
			one[0] = c;
		else if (c >= 0xc0 && c <= 0xff)
			one[0] = latin[c - 0xc0];		// accented Latin letters as the plain ones
		else
			one[0] = '?';
	}
	while (*as)
		*(*out)++ = *as++;
	return len;
}

/*
==================
RR_Init

Looks for the rerelease's text, and if it's there, makes its settings.
Lines are key = "text", with \n and \" in the text; a key followed by
<platforms> is another platform's wording, and left out.
==================
*/
void RR_Init (void)
{
	FILE	*f;
	int		len, n;
	byte	*data, *p, *keystart, *keyend;
	char	*out;
	rrtext_t	*t;

	len = COM_FOpenFile ("localization/loc_english.txt", &f);
	if (len < 0 || !f)
		return;
	data = malloc (len + 1);
	if (!data)
		Sys_Error ("RR_Init: out of memory");
	n = fread (data, 1, len, f);
	fclose (f);
	data[n] = 0;

	// at most one text a line
	for (n=1, p=data ; *p ; p++)
		if (*p == '\n')
			n++;
	texts = malloc (n * sizeof(*texts));
	if (!texts)
		Sys_Error ("RR_Init: out of memory");

	for (p=data ; *p ; )
	{
		while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')
			p++;
		keystart = p;
		while ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || *p == '_')
			p++;
		keyend = p;
		while (*p == ' ' || *p == '\t')
			p++;
		if (keyend == keystart || *p != '=')
		{
			while (*p && *p != '\n')		// a comment, a platform's wording, or nothing
				p++;
			continue;
		}
		p++;
		while (*p == ' ' || *p == '\t')
			p++;
		if (*p != '"')
		{
			while (*p && *p != '\n')
				p++;
			continue;
		}
		p++;

		// the text, worked into place over the file's own copy (it's never
		// longer), the key after it
		t = &texts[numtexts++];
		t->text = out = (char *)p;
		while (*p && *p != '"' && *p != '\n')
		{
			if (*p == '\\' && p[1] == 'n')
			{
				*out++ = '\n';
				p += 2;
			}
			else if (*p == '\\' && p[1])
			{
				*out++ = p[1];
				p += 2;
			}
			else
				p += CopyChar (p, &out);
		}
		if (*p == '"')
		{
			p++;
			*out = 0;
			while (*p && *p != '\n')
				p++;
		}
		else
		{
			if (*p == '\n')		// no closing quote: the text ends with the line
				p++;
			*out = 0;
		}
		*keyend = 0;
		t->key = (char *)keystart;
	}
	qsort (texts, numtexts, sizeof(*texts), TextCompare);

	rerelease = true;
	Con_Printf ("The 2021 rerelease's data: %i texts\n", numtexts);
	Cvar_RegisterVariable (&campaign);
	Cvar_RegisterVariable (&sv_cheats);
	Cvar_RegisterVariable (&scr_usekfont);
	Cmd_AddCommand ("menu_credits", RR_Credits_f);
}

/*
==================
RR_Text

s's text, if it's a key ("$name") the rerelease's text has, else s
==================
*/
char *RR_Text (char *s)
{
	rrtext_t	look, *found;

	if (!numtexts || !s || s[0] != '$')
		return s;
	look.key = s + 1;
	found = bsearch (&look, texts, numtexts, sizeof(*texts), TextCompare);
	return found ? found->text : s;
}

/*
==================
RR_Format

format's text (if it's a key) with args in place of its {0}, {1}, ... and
{} (the next one), each the text of a key too, into out
==================
*/
void RR_Format (char *format, char **args, int numargs, char *out, int size)
{
	char	*s, *a, *end = out + size - 1;
	int		next = 0, i;

	for (s = RR_Text (format) ; *s && out < end ; )
	{
		if (s[0] == '{' && (s[1] == '}' || (s[1] >= '0' && s[1] <= '9' && s[2] == '}')))
		{
			i = s[1] == '}' ? next++ : s[1] - '0';
			s += s[1] == '}' ? 2 : 3;
			if (i < numargs)
				for (a = RR_Text (args[i]) ; *a && out < end ; )
					*out++ = *a++;
			continue;
		}
		*out++ = *s++;
	}
	*out = 0;
}

/*
==============================================================================

ITS INSTALLATION

With the original data loaded, the rerelease may still be installed beside
it: Steam puts it in the Quake folder's rerelease/id1.  The few of its
files nothing else has, the bots' navigation, are read from its pak there
without it joining the search path, so the game's data stays the
original's.  A folder is taken for it only if its pak0.pak has that
navigation.

==============================================================================
*/

static char		rr_install[MAX_OSPATH];
static qboolean	rr_searched;

static qboolean RR_TryInstall (char *dir)
{
	char	pak[MAX_OSPATH];
	int		length;

	if (rr_install[0])
		return true;
	if (snprintf (pak, sizeof(pak), "%s/pak0.pak", dir) >= (int)sizeof(pak)
	|| !COM_FixPathCase (pak)
	|| COM_PakFind (pak, "bots/navigation/", &length) < 0)
		return false;
	*strrchr (pak, '/') = 0;
	Q_strcpy (rr_install, pak);
	return true;
}

/*
==================
RR_TrySteam

The Quake folder in a Steam installation, and in each of the libraries it
keeps games in (steamapps/libraryfolders.vdf: "path"  "<folder>", with
Windows' backslashes doubled)
==================
*/
static void RR_TrySteam (char *root)
{
	char	path[MAX_OSPATH], library[MAX_OSPATH], *data, *p;
	FILE	*f;
	int		len, n;

	if (rr_install[0])
		return;
	snprintf (path, sizeof(path), "%s/steamapps/common/Quake/rerelease/id1", root);
	if (RR_TryInstall (path))
		return;
	snprintf (path, sizeof(path), "%s/steamapps/libraryfolders.vdf", root);
	f = fopen (path, "rb");
	if (!f)
		return;
	data = malloc (65536);
	len = data ? fread (data, 1, 65535, f) : 0;
	fclose (f);
	if (!data)
		return;
	data[len] = 0;
	for (p = data ; (p = strstr (p, "\"path\"")) ; )
	{
		for (p += 6 ; *p && *p != '"' ; p++)
			;
		if (!*p)
			break;
		for (p++, n = 0 ; *p && *p != '"' ; p++)
		{
			if (*p == '\\' && p[1])
				p++;
			if (n < (int)sizeof(library) - 1)
				library[n++] = *p;
		}
		library[n] = 0;
		snprintf (path, sizeof(path), "%s/steamapps/common/Quake/rerelease/id1", library);
		if (RR_TryInstall (path))
			break;
	}
	free (data);
}

/*
==================
RR_InstallDir

Find the rerelease's id1 folder, starting with an explicit -rerelease path
to id1, rerelease or the Quake install. Then look under the active base
directory and in the usual Steam locations.
==================
*/
char *RR_InstallDir (void)
{
	char	path[MAX_OSPATH], *home;
	int		i;

	if (rr_searched)
		return rr_install[0] ? rr_install : NULL;
	rr_searched = true;

	i = COM_CheckParm ("-rerelease");
	if (i && i < com_argc-1)
	{
		RR_TryInstall (com_argv[i+1]);
		snprintf (path, sizeof(path), "%s/rerelease/id1", com_argv[i+1]);
		RR_TryInstall (path);
		snprintf (path, sizeof(path), "%s/id1", com_argv[i+1]);
		RR_TryInstall (path);
	}
	snprintf (path, sizeof(path), "%s/rerelease/id1", com_basedir);
	RR_TryInstall (path);
#ifdef _WIN32
	if ((home = getenv ("ProgramFiles(x86)")))
	{
		snprintf (path, sizeof(path), "%s/Steam", home);
		RR_TrySteam (path);
	}
	if ((home = getenv ("ProgramFiles")))
	{
		snprintf (path, sizeof(path), "%s/Steam", home);
		RR_TrySteam (path);
	}
#else
	if ((home = getenv ("HOME")))
	{
		snprintf (path, sizeof(path), "%s/.local/share/Steam", home);
		RR_TrySteam (path);
		snprintf (path, sizeof(path), "%s/.steam/steam", home);
		RR_TrySteam (path);
		snprintf (path, sizeof(path), "%s/.var/app/com.valvesoftware.Steam/.local/share/Steam", home);
		RR_TrySteam (path);
		snprintf (path, sizeof(path), "%s/Library/Application Support/Steam", home);
		RR_TrySteam (path);
	}
#endif
	if (rr_install[0])
		Con_DPrintf ("The rerelease is installed in %s\n", rr_install);
	return rr_install[0] ? rr_install : NULL;
}

/*
==================
RR_LoadInstallFile

A file from the rerelease's paks where it's installed, else NULL; free() it
==================
*/
void *RR_LoadInstallFile (char *name, int *length)
{
	char	pak[MAX_OSPATH], *dir;
	FILE	*f;
	byte	*buf;
	int		i, pos, len;

	if (!(dir = RR_InstallDir ()))
		return NULL;
	for (i=9, pos=-1 ; i>=0 && pos<0 ; i--)
	{
		snprintf (pak, sizeof(pak), "%s/pak%i.pak", dir, i);
		if (COM_FixPathCase (pak))
			pos = COM_PakFind (pak, name, &len);
	}
	if (pos < 0 || !(f = fopen (pak, "rb")))
		return NULL;
	buf = malloc (len + 1);
	if (!buf || fseek (f, pos, SEEK_SET) || fread (buf, 1, len, f) != (size_t)len)
	{
		free (buf);
		fclose (f);
		return NULL;
	}
	fclose (f);
	buf[len] = 0;
	*length = len;
	return buf;
}
