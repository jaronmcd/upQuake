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
// standin.c -- what the engine needs of Quake's own, where there's only Quake II
//
// The engine begins with Quake's palette, its status bar's pictures, its menus'
// and its game code, none of which Quake II's campaign shows or runs.  With
// Quake II alone a pak of stand-ins is made for them, in the user's folder at
// each start: pictures from Quake II's own where there's one for the purpose,
// clear ones where there isn't, and game code that does nothing.  None of it is
// Quake's.

#include "quakedef.h"
#include "gameplay.h"

#ifdef GLQUAKE

#ifdef _WIN32
#include <process.h>
#define	getpid	_getpid
#else
#include <unistd.h>
#endif

#define	MAX_FILES	128

typedef struct {char name[56]; int offset, length;} entry_t;

static byte		*pak;
static int		paksize, pakroom;
static entry_t	entries[MAX_FILES];
static int		numentries;
static byte		palette[768];

static void Add (const void *data, int length)
{
	if (paksize + length > pakroom)
	{
		pakroom = (paksize + length) * 2;
		pak = realloc (pak, pakroom);
		if (!pak)
			Sys_Error ("Out of memory to start Quake II with");
	}
	if (data)
		memcpy (pak + paksize, data, length);
	else
		memset (pak + paksize, 0, length);
	paksize += length;
}

static void AddLong (int v)
{
	byte	b[4] = {v, v>>8, v>>16, v>>24};

	Add (b, 4);
}

static void AddShort (int v)
{
	byte	b[2] = {v, v>>8};

	Add (b, 2);
}

static void SetLong (int at, int v)
{
	pak[at] = v;
	pak[at + 1] = v>>8;
	pak[at + 2] = v>>16;
	pak[at + 3] = v>>24;
}

static void Begin (const char *name)
{
	Add (NULL, -paksize & 3);
	if (numentries == MAX_FILES)
		Sys_Error ("Too many stand-ins");
	snprintf (entries[numentries].name, sizeof(entries[0].name), "%s", name);
	entries[numentries++].offset = paksize;
}

static void End (void)
{
	entries[numentries - 1].length = paksize - entries[numentries - 1].offset;
}

/*
Rows of sixteen, for what the engine means by each: the first eight from dark to
light and the next six from light, then those that light doesn't change
*/
static void MakePalette (void)
{
	static const byte	rows[15][2][3] =
	{
		{{0,0,0}, {236,236,236}}, {{14,10,6}, {146,116,84}}, {{10,10,16}, {140,140,204}}, {{4,4,0}, {110,110,16}},
		{{6,0,0}, {130,0,0}}, {{20,18,0}, {176,104,34}}, {{34,18,6}, {255,240,30}}, {{12,8,0}, {228,180,150}},
		{{172,140,164}, {12,8,10}}, {{188,116,160}, {14,8,10}}, {{220,196,188}, {14,12,8}}, {{112,132,124}, {8,12,10}},
		{{255,244,28}, {16,10,0}}, {{0,0,255}, {8,8,20}}, {{44,0,0}, {255,224,120}}
	};
	static const byte	last[16][3] =
	{
		{168,124,60}, {184,156,56}, {200,196,56}, {232,228,88}, {128,192,255}, {172,232,255}, {216,255,255}, {104,0,0},
		{140,0,0}, {180,0,0}, {216,0,0}, {255,0,0}, {255,244,148}, {255,248,200}, {255,255,255}, {160,92,84}
	};
	int		i, c;

	for (i=0 ; i<240 ; i++)
		for (c=0 ; c<3 ; c++)
			palette[i*3 + c] = rows[i >> 4][0][c] + (rows[i >> 4][1][c] - rows[i >> 4][0][c]) * (i & 15) / 15;
	memcpy (palette + 720, last, sizeof(last));
}

// 0 and 255 are clear in one place or another
static byte Nearest (int r, int g, int b, int colors)
{
	int		i, off, best = 1, least = 1<<30;

	for (i=1 ; i<colors ; i++)
	{
		int		x = palette[i*3] - r, y = palette[i*3 + 1] - g, z = palette[i*3 + 2] - b;

		off = x*x + y*y + z*z;
		if (off < least)
		{
			least = off;
			best = i;
		}
	}
	return best;
}

static void AddColormap (void)
{
	int		light, i, c, rgb[3];
	byte	b;

	Begin ("gfx/colormap.lmp");
	for (light=0 ; light<64 ; light++)
		for (i=0 ; i<256 ; i++)
		{
			b = i;
			if (i < 224 && i)
			{
				for (c=0 ; c<3 ; c++)
					{
					rgb[c] = palette[i*3 + c] * (63 - light) / 31;
					if (rgb[c] > 255)
						rgb[c] = 255;
				}
				b = Nearest (rgb[0], rgb[1], rgb[2], 224);
			}
			Add (&b, 1);
		}
	b = 32;
	Add (&b, 1);
	End ();
}

// One of Quake II's at another size, or a clear one if it hasn't it, in the palette above.  Its clear parts are as asked
static void AddPixels (const char *from, int width, int height, int clear)
{
	const byte	*colors = Quake2_Colors ();
	byte		*in, out, nearest[256];
	int			x, y, i, w, h, u, v, r, g, b, seen, num;

	in = from ? Quake2_LoadPicture (va ("q2:pics/%s.pcx", from), &w, &h) : NULL;
	for (i=0 ; in && i<255 ; i++)
		nearest[i] = Nearest (colors[i*3], colors[i*3 + 1], colors[i*3 + 2], 255);
	for (y=0 ; y<height ; y++)
		for (x=0 ; x<width ; x++)
		{
			out = clear;
			if (in && w == width && h == height)
			{
				i = in[y*w + x];
				out = i == 255 ? clear : nearest[i];
			}
			else if (in)
			{	// what falls on it, if most of that's something
				r = g = b = seen = num = 0;
				for (v=y*h/height ; v<=((y + 1)*h - 1)/height && v<h ; v++)
					for (u=x*w/width ; u<=((x + 1)*w - 1)/width && u<w ; u++)
					{
						i = in[v*w + u];
						num++;
						if (i == 255)
							continue;
						seen++;
						r += colors[i*3];
						g += colors[i*3 + 1];
						b += colors[i*3 + 2];
					}
				if (seen*2 > num)
					out = Nearest (r / seen, g / seen, b / seen, 255);
			}
			Add (&out, 1);
		}
	free (in);
}

static void AddPicture (const char *name, const char *from, int width, int height)
{
	Begin (name);
	AddLong (width);
	AddLong (height);
	AddPixels (from, width, height, 255);
	End ();
}

static void AddMenus (void)
{
	static const struct {const char *name, *from; int width, height;} pictures[] =
	{
		{"conback", "conback", 320, 200}, {"loading", "loading", 111, 25}, {"pause", "pause", 101, 25},
		{"qplaque", "m_main_plaque", 32, 140}, {"ttl_main", "m_banner_game", 206, 24}, {"ttl_sgl", "m_banner_game", 206, 24},
		{"ttl_cstm", "m_banner_customize", 206, 24}, {"p_option", "m_banner_options", 206, 24}, {"p_load", "m_banner_load_game", 206, 24},
		{"p_save", "m_banner_save_game", 206, 24}, {"p_multi", "m_banner_multiplayer", 206, 24}, {"vidmodes", "m_banner_video", 206, 24},
		{"menudot1", "m_cursor0", 16, 21}, {"menudot2", "m_cursor2", 16, 21}, {"menudot3", "m_cursor4", 16, 21},
		{"menudot4", "m_cursor6", 16, 21}, {"menudot5", "m_cursor8", 16, 21}, {"menudot6", "m_cursor10", 16, 21},
		{"mainmenu", NULL, 8, 8}, {"sp_menu", NULL, 8, 8}, {"mp_menu", NULL, 8, 8}, {"bigbox", NULL, 72, 72}, {"menuplyr", NULL, 48, 56},
		{"netmen1", NULL, 8, 8}, {"netmen2", NULL, 8, 8}, {"netmen3", NULL, 8, 8}, {"netmen4", NULL, 8, 8}, {"netmen5", NULL, 8, 8},
		{"dim_modm", NULL, 8, 8}, {"dim_drct", NULL, 8, 8}, {"dim_ipx", NULL, 8, 8}, {"dim_tcp", NULL, 8, 8},
		{"help0", "conback", 320, 200}, {"help1", "conback", 320, 200}, {"help2", "conback", 320, 200}, {"help3", "conback", 320, 200},
		{"help4", "conback", 320, 200}, {"help5", "conback", 320, 200},
		{"ranking", NULL, 8, 8}, {"complete", NULL, 8, 8}, {"inter", NULL, 8, 8}, {"finale", NULL, 8, 8}
	};
	static const char	*const boxes[] = {"tl", "ml", "bl", "tm", "mm", "mm2", "bm", "tr", "mr", "br"};
	char	name[56], at;
	byte	b;
	int		i, x, y, width, height;

	for (i=0 ; i<(int)(sizeof(pictures)/sizeof(pictures[0])) ; i++)
	{
		snprintf (name, sizeof(name), "gfx/%s.lmp", pictures[i].name);
		AddPicture (name, pictures[i].from, pictures[i].width, pictures[i].height);
	}
	for (i=0 ; i<(int)(sizeof(boxes)/sizeof(boxes[0])) ; i++)
	{	// a dark box with a line around it
		snprintf (name, sizeof(name), "gfx/box_%s.lmp", boxes[i]);
		Begin (name);
		width = boxes[i][1] == 'm' ? 16 : 8;
		height = 8;
		AddLong (width);
		AddLong (height);
		for (y=0 ; y<height ; y++)
			for (x=0 ; x<width ; x++)
			{
				at = boxes[i][0];
				b = 1;
				if (at == 't' ? y <= 5 : at == 'b' && y >= 2)
					b = at == 't' ? (y == 5 ? 38 : 255) : y == 2 ? 38 : 255;
				at = boxes[i][1];
				if (at == 'l' ? x <= 5 : at == 'r' && x >= 2)
					b = x == (at == 'l' ? 5 : 2) && b != 255 ? 38 : 255;
				Add (&b, 1);
			}
		End ();
	}
}

/*
The status bar's pictures, of which only what isn't in the bar is seen
*/
static int	numlumps;
static struct {char name[16]; int offset, length, type;}	lumps[160];

static void AddLump (const char *name, const char *from, int width, int height, int type)
{
	int		file = entries[numentries - 1].offset;

	if (numlumps == sizeof(lumps)/sizeof(lumps[0]))
		Sys_Error ("Too many stand-ins");
	Add (NULL, -paksize & 3);
	memset (&lumps[numlumps], 0, sizeof(lumps[0]));
	snprintf (lumps[numlumps].name, sizeof(lumps[0].name), "%s", name);
	lumps[numlumps].offset = paksize - file;
	lumps[numlumps].type = type;
	if (type == TYP_QPIC)
	{
		AddLong (width);
		AddLong (height);
	}
	AddPixels (from, width, height, type == TYP_QPIC ? 255 : 0);
	lumps[numlumps].length = paksize - file - lumps[numlumps].offset;
	numlumps++;
}

static void AddWad (void)
{
	static const char	*const names[] = {"num_minus", "anum_minus", "num_colon", "num_slash", "sb_shells", "sb_nails", "sb_rocket",
		"sb_cells", "sb_armor1", "sb_armor2", "sb_armor3", "sb_key1", "sb_key2", "sb_invis", "sb_invuln", "sb_suit", "sb_quad",
		"sb_sigil1", "sb_sigil2", "sb_sigil3", "sb_sigil4", "face1", "face_p1", "face2", "face_p2", "face3", "face_p3", "face4",
		"face_p4", "face5", "face_p5", "face_invis", "face_invul2", "face_inv2", "face_quad", "sbar", "ibar", "scorebar"};
	static const char	*const guns[] = {"shotgun", "sshotgun", "nailgun", "snailgun", "rlaunch", "srlaunch", "lightng"};
	int		i, k, start;

	Begin ("gfx.wad");
	start = paksize;
	Add ("WAD2", 4);
	AddLong (0);
	AddLong (0);
	AddLump ("conchars", "conchars", 128, 128, TYP_MIPTEX);
	AddLump ("backtile", "backtile", 64, 64, TYP_QPIC);
	AddLump ("disc", NULL, 24, 24, TYP_QPIC);
	AddLump ("ram", NULL, 32, 32, TYP_QPIC);
	AddLump ("net", "net", 32, 32, TYP_QPIC);
	AddLump ("turtle", "turtle", 32, 32, TYP_QPIC);
	for (i=0 ; i<(int)(sizeof(names)/sizeof(names[0])) ; i++)
		AddLump (names[i], NULL, 8, 8, TYP_QPIC);
	for (i=0 ; i<10 ; i++)
	{
		AddLump (va ("num_%i", i), NULL, 8, 8, TYP_QPIC);
		AddLump (va ("anum_%i", i), NULL, 8, 8, TYP_QPIC);
	}
	for (i=0 ; i<7 ; i++)
		for (k=0 ; k<7 ; k++)
			AddLump (k < 2 ? va ("inv%s_%s", k ? "2" : "", guns[i]) : va ("inva%i_%s", k - 1, guns[i]), NULL, 8, 8, TYP_QPIC);
	Add (NULL, -paksize & 3);
	SetLong (start + 4, numlumps);
	SetLong (start + 8, paksize - start);
	for (i=0 ; i<numlumps ; i++)
	{
		byte	kind[4] = {lumps[i].type};

		AddLong (lumps[i].offset);
		AddLong (lumps[i].length);
		AddLong (lumps[i].length);
		Add (kind, 4);
		Add (lumps[i].name, 16);
	}
	End ();
}

/*
Game code whose every function returns at once.  Quake II's own runs in the
server's place, and this only has what the server looks for.
*/
static void AddProgs (void)
{
	static const char	*const functions[] = {"main", "StartFrame", "PlayerPreThink", "PlayerPostThink", "ClientKill", "ClientConnect",
		"PutClientInServer", "ClientDisconnect", "SetNewParms", "SetChangeParms", "worldspawn", "info_player_start"};
#define	NUM_FUNCTIONS	((int)(sizeof(functions)/sizeof(functions[0])))
#define	FIELD(type, name)	{#name, type, (int)(offsetof (entvars_t, name) / 4)}
	static const struct {const char *name; int type, offset;} fields[] =
	{
		FIELD(ev_float, modelindex), FIELD(ev_vector, origin), FIELD(ev_vector, angles), FIELD(ev_string, classname), FIELD(ev_string, model),
		FIELD(ev_float, movetype), FIELD(ev_float, solid), FIELD(ev_float, frame), FIELD(ev_float, skin), FIELD(ev_float, effects),
		FIELD(ev_float, health), FIELD(ev_float, items), FIELD(ev_float, spawnflags), FIELD(ev_string, target),
		FIELD(ev_string, targetname), FIELD(ev_string, message), FIELD(ev_float, sounds), FIELD(ev_string, netname), FIELD(ev_float, flags)
	};
#define	NUM_FIELDS		((int)(sizeof(fields)/sizeof(fields[0])))
	static globalvars_t	globals;
	func_t	*first = &globals.main;
	char	strings[1024] = "";
	int		names[NUM_FUNCTIONS + NUM_FIELDS], size = 1, start, header, i;

	for (i=0 ; i<NUM_FUNCTIONS + NUM_FIELDS ; i++)
	{
		const char	*name = i < NUM_FUNCTIONS ? functions[i] : fields[i - NUM_FUNCTIONS].name;

		names[i] = size;
		strcpy (strings + size, name);
		size += strlen (name) + 1;
	}
	for (i=0 ; i<10 ; i++)
		first[i] = i + 1;

	Begin ("progs.dat");
	start = paksize;
	Add (NULL, sizeof(dprograms_t));
	header = start;
#define	SECTION(which)	SetLong (header + (int)offsetof (dprograms_t, ofs_##which), paksize - start), \
							SetLong (header + (int)offsetof (dprograms_t, num##which), n)
	SetLong (header + (int)offsetof (dprograms_t, version), PROG_VERSION);
	SetLong (header + (int)offsetof (dprograms_t, crc), PROGHEADER_CRC);
	SetLong (header + (int)offsetof (dprograms_t, entityfields), sizeof(entvars_t) / 4);
	{
		int		n = 2;

		SECTION(statements);		// both the end of a function
		Add (NULL, 2 * 8);
		n = 1;
		SECTION(globaldefs);
		Add (NULL, 8);
		n = NUM_FIELDS + 1;
		SECTION(fielddefs);
		Add (NULL, 8);
		for (i=0 ; i<NUM_FIELDS ; i++)
		{
			AddShort (fields[i].type);
			AddShort (fields[i].offset);
			AddLong (names[NUM_FUNCTIONS + i]);
		}
		n = NUM_FUNCTIONS + 1;
		SECTION(functions);
		Add (NULL, sizeof(dfunction_t));
		for (i=0 ; i<NUM_FUNCTIONS ; i++)
		{
			int		at = paksize;

			Add (NULL, sizeof(dfunction_t));
			SetLong (at + (int)offsetof (dfunction_t, first_statement), 1);
			SetLong (at + (int)offsetof (dfunction_t, parm_start), sizeof(globals) / 4);
			SetLong (at + (int)offsetof (dfunction_t, s_name), names[i]);
		}
		n = size;
		SECTION(strings);
		Add (strings, size);
		Add (NULL, -paksize & 3);
		n = sizeof(globals) / 4 + 8;
		SECTION(globals);
		for (i=0 ; i<(int)sizeof(globals) / 4 ; i++)
			AddLong (((int *)&globals)[i]);
		Add (NULL, 8 * 4);
	}
	End ();
}

static void AddText (const char *name, const char *text)
{
	Begin (name);
	Add (text, strlen (text));
	End ();
}

static void AddSound (const char *name, const char *from)
{
	static const byte	silence[] = {'R','I','F','F', 38,0,0,0, 'W','A','V','E', 'f','m','t',' ', 16,0,0,0, 1,0, 1,0,
		0x11,0x2b,0,0, 0x11,0x2b,0,0, 1,0, 8,0, 'd','a','t','a', 2,0,0,0, 128,128};
	int		length;
	void	*file = from ? Quake2_LoadFile (from, &length) : NULL;

	Begin (name);
	if (file)
		Add (file, length);
	else
		Add (silence, sizeof(silence));
	End ();
	free (file);
}

static void AddSounds (void)
{
	static const char	*const quiet[] = {"ambience/water1", "ambience/wind2", "wizard/hit", "hknight/hit", "weapons/tink1", "weapons/ric1",
		"weapons/ric2", "weapons/ric3", "weapons/r_exp3"};
	int		i;

	for (i=1 ; i<=3 ; i++)
	{
		char	name[56];

		snprintf (name, sizeof(name), "sound/misc/menu%i.wav", i);
		AddSound (name, name);
	}
	for (i=0 ; i<(int)(sizeof(quiet)/sizeof(quiet[0])) ; i++)
	{
		char	name[56];

		snprintf (name, sizeof(name), "sound/%s.wav", quiet[i]);
		AddSound (name, NULL);
	}
}

/*
Writes the pak and says where.  NULL if Quake II's files can't be read, or it
can't be written.
*/
const char *StandIn_Make (void)
{
	static char	path[MAX_OSPATH];
	char		temp[MAX_OSPATH + 16];
	FILE		*f;
	int			i, directory;
	qboolean	ok;

	if (!Quake2_Colors ())
		return NULL;
	MakePalette ();
	Add ("PACK", 4);
	AddLong (0);
	AddLong (0);
	Begin ("gfx/palette.lmp");
	Add (palette, sizeof(palette));
	End ();
	AddColormap ();
	AddMenus ();
	AddWad ();
	AddProgs ();
	AddSounds ();
	AddText ("quake.rc", "exec default.cfg\nexec config.cfg\nexec autoexec.cfg\nstuffcmds\nmenu_first\n");
	Add (NULL, -paksize & 3);
	directory = paksize;
	for (i=0 ; i<numentries ; i++)
	{
		Add (entries[i].name, sizeof(entries[0].name));
		AddLong (entries[i].offset);
		AddLong (entries[i].length);
	}
	SetLong (4, directory);
	SetLong (8, paksize - directory);

	snprintf (path, sizeof(path), "%s/quake2/standin.pak", COM_UserRoot ());
	snprintf (temp, sizeof(temp), "%s.%i", path, (int)getpid ());
	COM_CreatePath (path);
	f = fopen (temp, "wb");
	ok = f && fwrite (pak, 1, paksize, f) == (size_t)paksize;
	if (f && fclose (f))
		ok = false;
#ifdef _WIN32
	if (ok)
		remove (path);			// a rename doesn't replace one there
#endif
	if (ok && rename (temp, path))
		ok = Sys_FileTime (path) != -1;		// another program of ours has it open, made the same
	remove (temp);
	free (pak);
	pak = NULL;
	paksize = pakroom = numentries = numlumps = 0;
	return ok ? path : NULL;
}

#endif
