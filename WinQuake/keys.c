/*
Copyright (C) 1996-1997 Id Software, Inc.
Copyright (C) 2026 the upQuake developers
Modified by the upQuake developers on 2026-12-03, 2026-12-09, 2026-12-13,
2026-12-27, 2026-12-28, 2026-12-31.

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
#include "quakedef.h"
#include "q2native.h"
#include "gameplay.h"

/*

key up events are sent even if in console mode

*/


#define		MAXCMDLINE	256
char	key_lines[32][MAXCMDLINE];
int		key_linepos;
int		shift_down=false;
int		key_lastpress;

int		edit_line=0;
int		history_line=0;

keydest_t	key_dest;

int		key_count;			// incremented every key event

char	*keybindings[256];
qboolean	consolekeys[256];	// if true, can't be rebound while in console
qboolean	menubound[256];	// if true, can't be rebound while in menu
int		keyshift[256];		// key to map to if shift held down in console
int		key_repeats[256];	// if > 1, it is autorepeating
qboolean	keydown[256];

typedef struct
{
	char	*name;
	int		keynum;
} keyname_t;

keyname_t keynames[] =
{
	{"TAB", K_TAB},
	{"ENTER", K_ENTER},
	{"ESCAPE", K_ESCAPE},
	{"SPACE", K_SPACE},
	{"BACKSPACE", K_BACKSPACE},
	{"UPARROW", K_UPARROW},
	{"DOWNARROW", K_DOWNARROW},
	{"LEFTARROW", K_LEFTARROW},
	{"RIGHTARROW", K_RIGHTARROW},

	{"ALT", K_ALT},
	{"CTRL", K_CTRL},
	{"SHIFT", K_SHIFT},
	
	{"F1", K_F1},
	{"F2", K_F2},
	{"F3", K_F3},
	{"F4", K_F4},
	{"F5", K_F5},
	{"F6", K_F6},
	{"F7", K_F7},
	{"F8", K_F8},
	{"F9", K_F9},
	{"F10", K_F10},
	{"F11", K_F11},
	{"F12", K_F12},

	{"INS", K_INS},
	{"DEL", K_DEL},
	{"PGDN", K_PGDN},
	{"PGUP", K_PGUP},
	{"HOME", K_HOME},
	{"END", K_END},

	{"MOUSE1", K_MOUSE1},
	{"MOUSE2", K_MOUSE2},
	{"MOUSE3", K_MOUSE3},

	{"JOY1", K_JOY1},
	{"JOY2", K_JOY2},
	{"JOY3", K_JOY3},
	{"JOY4", K_JOY4},

	{"AUX1", K_AUX1},
	{"AUX2", K_AUX2},
	{"AUX3", K_AUX3},
	{"AUX4", K_AUX4},
	{"AUX5", K_AUX5},
	{"AUX6", K_AUX6},
	{"AUX7", K_AUX7},
	{"AUX8", K_AUX8},
	{"AUX9", K_AUX9},
	{"AUX10", K_AUX10},
	{"AUX11", K_AUX11},
	{"AUX12", K_AUX12},
	{"AUX13", K_AUX13},
	{"AUX14", K_AUX14},
	{"AUX15", K_AUX15},
	{"AUX16", K_AUX16},
	{"AUX17", K_AUX17},
	{"AUX18", K_AUX18},
	{"AUX19", K_AUX19},
	{"AUX20", K_AUX20},
	{"AUX21", K_AUX21},
	{"AUX22", K_AUX22},
	{"AUX23", K_AUX23},
	{"AUX24", K_AUX24},
	{"AUX25", K_AUX25},
	{"AUX26", K_AUX26},
	{"AUX27", K_AUX27},
	{"AUX28", K_AUX28},
	{"AUX29", K_AUX29},
	{"AUX30", K_AUX30},
	{"AUX31", K_AUX31},
	{"AUX32", K_AUX32},

	{"PAUSE", K_PAUSE},

	{"MWHEELUP", K_MWHEELUP},
	{"MWHEELDOWN", K_MWHEELDOWN},

	{"SEMICOLON", ';'},	// because a raw semicolon seperates commands

	{NULL,0}
};

static const struct
{
	int	key;
	char	*binding;
	char	*classic;
} key_defaults[] =
{
	{'w', "+forward"},
	{'a', "+moveleft", "+lookup"},
	{'s', "+back"},
	{'d', "+moveright", "+moveup"},
	{'y', "toggleenhanced"},	// the one letter none of the games' own configs use
	{K_JOY1, "+jump"},
	{K_JOY2, "+movedown"},
	{K_AUX5, "impulse 12"},
	{K_AUX6, "impulse 10"},
	{K_AUX7, "+showscores"},
	{K_AUX8, "togglemenu"},
	{K_AUX9, "+speed"},
	{K_AUX12, "+attack"}
};

static int key_default_config_depth;
static int key_saved_config_depth;

/*
==============================================================================

			LINE TYPING INTO THE CONSOLE

==============================================================================
*/


/*
==============================================================================

			THE CONSOLE'S HISTORY, KEPT BETWEEN SESSIONS

The lines typed, oldest first, one a line, in console_history.txt beside
config.cfg.  It's written as each line is entered, before its command runs,
so even a quit is remembered.

==============================================================================
*/

static char	key_historyfile[MAX_OSPATH];

// whether a line is worth keeping: something other than spaces, nothing
// that can't be typed
static qboolean Key_HistoryLine (char *line)
{
	qboolean	seen;

	for (seen = false ; *line ; line++)
	{
		if (*line < 32 || *line == 127)
			return false;
		if (*line != ' ')
			seen = true;
	}
	return seen;
}

static void Key_LoadHistory (void)
{
	FILE	*f;
	char	line[MAXCMDLINE+2];
	int		n, len, c;

	sprintf (key_historyfile, "%s/console_history.txt", com_writedir);
	f = fopen (key_historyfile, "rb");
	if (!f)
		return;
	for (n = 0 ; fgets (line, sizeof(line), f) ; )
	{
		len = strlen (line);
		if (len && line[len-1] != '\n' && !feof (f))
		{	// longer than a line can be typed: skip it
			while ((c = fgetc (f)) != EOF && c != '\n')
				;
			continue;
		}
		while (len && (line[len-1] == '\n' || line[len-1] == '\r'))
			line[--len] = 0;
		if (len > MAXCMDLINE-2 || !Key_HistoryLine (line))
			continue;
		if (n && !strcmp (key_lines[(n-1)&31]+1, line))
			continue;
		key_lines[n&31][0] = ']';
		strcpy (key_lines[n&31]+1, line);
		n++;
	}
	fclose (f);

	// the line after the newest is the one typed into; the oldest kept
	// gives way to it once all 32 are used
	edit_line = history_line = n & 31;
	key_lines[edit_line][0] = ']';
	key_lines[edit_line][1] = 0;
}

static void Key_SaveHistory (void)
{
	FILE	*f;
	char	temp[MAX_OSPATH+8];
	int		i, line;

	if (!key_historyfile[0])
		return;
	sprintf (temp, "%s.tmp", key_historyfile);
	f = fopen (temp, "wb");
	if (!f)
		return;
	for (i=1 ; i<32 ; i++)
	{
		line = (edit_line + i) & 31;
		if (key_lines[line][1])
			fprintf (f, "%s\n", key_lines[line]+1);
	}
	if (fclose (f))
	{
		remove (temp);
		return;
	}
#ifdef _WIN32
	remove (key_historyfile);	// rename won't replace a file there
#endif
	if (rename (temp, key_historyfile))
		remove (temp);
}

/*
==============================================================================

			COMPLETION

==============================================================================
*/

static char	**key_matches;
static int	key_nummatches, key_maxmatches;

static void Key_AddMatch (char *name)
{
	if (key_nummatches == key_maxmatches)
	{
		key_maxmatches = key_maxmatches ? key_maxmatches * 2 : 64;
		key_matches = realloc (key_matches, key_maxmatches * sizeof(*key_matches));
		if (!key_matches)
			Sys_Error ("Key_AddMatch: out of memory");
	}
	key_matches[key_nummatches++] = name;
}

static int Key_MatchOrder (const void *a, const void *b)
{
	return Q_strcasecmp (*(char **)a, *(char **)b);
}

#define	KEY_LOWER(c)	((c) >= 'A' && (c) <= 'Z' ? (c) + 'a' - 'A' : (c))

/*
====================
Key_Complete

Tab, on a line of one word: the commands, aliases and variables it begins.
One is completed, a space after it; more are listed, and the line goes as
far as they all agree.
====================
*/
static void Key_Complete (void)
{
	char	*partial, *first, *line;
	int		i, j, n, len;

	line = key_lines[edit_line]+1;
	for (partial = line ; *partial == ' ' ; partial++)
		;
	if (!*partial || strchr (partial, ' '))
		return;

	key_nummatches = 0;
	Cmd_CompleteList (partial, Key_AddMatch);
	Cvar_CompleteList (partial, Key_AddMatch);
	if (!key_nummatches)
		return;
	qsort (key_matches, key_nummatches, sizeof(*key_matches), Key_MatchOrder);
	for (i = n = 0 ; i < key_nummatches ; i++)
		if (!n || Q_strcasecmp (key_matches[n-1], key_matches[i]))
			key_matches[n++] = key_matches[i];

	first = key_matches[0];
	len = strlen (first);
	if (n == 1)
	{
		if (len > MAXCMDLINE-3)
			return;
		strcpy (line, first);
		key_linepos = len + 1;
		key_lines[edit_line][key_linepos++] = ' ';
		key_lines[edit_line][key_linepos] = 0;
		return;
	}

	for (i=1 ; i<n ; i++)
		for (j=0 ; j<len ; j++)
			if (KEY_LOWER(first[j]) != KEY_LOWER(key_matches[i][j]))
			{
				len = j;
				break;
			}
	for (i=0 ; i<n ; i++)
		Con_Printf ("%s\n", key_matches[i]);
	if (len > MAXCMDLINE-2)
		len = MAXCMDLINE-2;
	memcpy (line, first, len);
	key_linepos = len + 1;
	key_lines[edit_line][key_linepos] = 0;
}

/*
====================
Key_Paste

Ctrl-V or Shift-Insert: the clipboard's first line, typed in
====================
*/
static void Key_Paste (void)
{
	char	text[MAXCMDLINE*4], *s;
	int		c;

	IN_GetClipboard (text, sizeof(text));
	s = text;
	if (key_linepos == 1)	// space only counts after something
		while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n')
			s++;
	for ( ; *s && *s != '\r' && *s != '\n' ; s++)
	{
		c = *s == '\t' ? ' ' : (byte)*s;
		if (c < 32 || c >= 127 || key_linepos >= MAXCMDLINE-1)
			continue;
		key_lines[edit_line][key_linepos++] = c;
		key_lines[edit_line][key_linepos] = 0;
	}
}

/*
====================
Key_Console

Interactive line editing and console scrollback
====================
*/
void Key_Console (int key)
{
	key_lines[edit_line][key_linepos] = 0;	// a backspace leaves the rest behind it

	if (key == K_ENTER)
	{
		Cbuf_AddText (key_lines[edit_line]+1);	// skip the >
		Cbuf_AddText ("\n");
		Con_Printf ("%s\n",key_lines[edit_line]);
		// kept, unless it's blank or the line kept last time
		if (Key_HistoryLine (key_lines[edit_line]+1)
			&& strcmp (key_lines[edit_line]+1, key_lines[(edit_line - 1) & 31]+1))
		{
			edit_line = (edit_line + 1) & 31;
			key_lines[edit_line][1] = 0;
			Key_SaveHistory ();
		}
		history_line = edit_line;
		key_lines[edit_line][0] = ']';
		key_lines[edit_line][1] = 0;
		key_linepos = 1;
		if (cls.state == ca_disconnected)
			SCR_UpdateScreen ();	// force an update, because the command
									// may take some time
		return;
	}

	if (key == K_TAB)
	{	// command completion
		Key_Complete ();
		return;
	}

	if (((key == 'v' || key == 'V') && keydown[K_CTRL]) || (key == K_INS && shift_down))
	{
		Key_Paste ();
		return;
	}
	
	if (key == K_BACKSPACE || key == K_LEFTARROW)
	{
		if (key_linepos > 1)
			key_linepos--;
		return;
	}

	if (key == K_UPARROW)
	{
		do
		{
			history_line = (history_line - 1) & 31;
		} while (history_line != edit_line
				&& !key_lines[history_line][1]);
		if (history_line == edit_line)
			history_line = (edit_line+1)&31;
		Q_strcpy(key_lines[edit_line], key_lines[history_line]);
		key_linepos = Q_strlen(key_lines[edit_line]);
		return;
	}

	if (key == K_DOWNARROW)
	{
		if (history_line == edit_line) return;
		do
		{
			history_line = (history_line + 1) & 31;
		}
		while (history_line != edit_line
			&& !key_lines[history_line][1]);
		if (history_line == edit_line)
		{
			key_lines[edit_line][0] = ']';
			key_linepos = 1;
		}
		else
		{
			Q_strcpy(key_lines[edit_line], key_lines[history_line]);
			key_linepos = Q_strlen(key_lines[edit_line]);
		}
		return;
	}

	if (key == K_PGUP || key==K_MWHEELUP)
	{
		con_backscroll += 2;
		if (con_backscroll > con_totallines - (vid.height>>3) - 1)
			con_backscroll = con_totallines - (vid.height>>3) - 1;
		return;
	}

	if (key == K_PGDN || key==K_MWHEELDOWN)
	{
		con_backscroll -= 2;
		if (con_backscroll < 0)
			con_backscroll = 0;
		return;
	}

	if (key == K_HOME)
	{
		con_backscroll = con_totallines - (vid.height>>3) - 1;
		return;
	}

	if (key == K_END)
	{
		con_backscroll = 0;
		return;
	}
	
	if (key < 32 || key > 127)
		return;	// non printable
		
	if (key_linepos < MAXCMDLINE-1)
	{
		key_lines[edit_line][key_linepos] = key;
		key_linepos++;
		key_lines[edit_line][key_linepos] = 0;
	}

}

//============================================================================

char chat_buffer[32];
qboolean team_message = false;

void Key_Message (int key)
{
	static int chat_bufferlen = 0;

	if (key == K_ENTER)
	{
		if (team_message)
			Cbuf_AddText ("say_team \"");
		else
			Cbuf_AddText ("say \"");
		Cbuf_AddText(chat_buffer);
		Cbuf_AddText("\"\n");

		key_dest = key_game;
		chat_bufferlen = 0;
		chat_buffer[0] = 0;
		return;
	}

	if (key == K_ESCAPE)
	{
		key_dest = key_game;
		chat_bufferlen = 0;
		chat_buffer[0] = 0;
		return;
	}

	if (key < 32 || key > 127)
		return;	// non printable

	if (key == K_BACKSPACE)
	{
		if (chat_bufferlen)
		{
			chat_bufferlen--;
			chat_buffer[chat_bufferlen] = 0;
		}
		return;
	}

	if (chat_bufferlen == 31)
		return; // all full

	chat_buffer[chat_bufferlen++] = key;
	chat_buffer[chat_bufferlen] = 0;
}

//============================================================================


/*
===================
Key_StringToKeynum

Returns a key number to be used to index keybindings[] by looking at
the given string.  Single ascii characters return themselves, while
the K_* names are matched up.
===================
*/
int Key_StringToKeynum (char *str)
{
	keyname_t	*kn;
	
	if (!str || !str[0])
		return -1;
	if (!str[1])
		return str[0];

	for (kn=keynames ; kn->name ; kn++)
	{
		if (!Q_strcasecmp(str,kn->name))
			return kn->keynum;
	}
	return -1;
}

/*
===================
Key_KeynumToString

Returns a string (either a single ascii char, or a K_* name) for the
given keynum.
FIXME: handle quote special (general escape sequence?)
===================
*/
char *Key_KeynumToString (int keynum)
{
	keyname_t	*kn;	
	static	char	tinystr[2];
	
	if (keynum == -1)
		return "<KEY NOT FOUND>";
	if (keynum > 32 && keynum < 127)
	{	// printable ascii
		tinystr[0] = keynum;
		tinystr[1] = 0;
		return tinystr;
	}
	
	for (kn=keynames ; kn->name ; kn++)
		if (keynum == kn->keynum)
			return kn->name;

	return "<UNKNOWN KEYNUM>";
}


/*
===================
Key_SetBinding
===================
*/
void Key_SetBinding (int keynum, char *binding)
{
	char	*new;
	int		l;
			
	if (keynum == -1)
		return;

// free old bindings
	if (keybindings[keynum])
	{
		Z_Free (keybindings[keynum]);
		keybindings[keynum] = NULL;
	}

	if (!binding)
		return;
			
// allocate memory for new binding
	l = Q_strlen (binding);	
	new = Z_Malloc (l+1);
	Q_strcpy (new, binding);
	new[l] = 0;
	keybindings[keynum] = new;	
}

/*
===================
Key_Unbind_f
===================
*/
void Key_Unbind_f (void)
{
	int		b;

	if (Cmd_Argc() != 2)
	{
		Con_Printf ("unbind <key> : remove commands from a key\n");
		return;
	}
	
	b = Key_StringToKeynum (Cmd_Argv(1));
	if (b==-1)
	{
		Con_Printf ("\"%s\" isn't a valid key\n", Cmd_Argv(1));
		return;
	}

	Key_SetBinding (b, "");
}

void Key_Unbindall_f (void)
{
	int		i;
	qboolean	refill, legacy = key_default_config_depth > 0;

	for (i=0 ; i<256 ; i++)
	{
		// Only the stock defaults and old saved configs leave these slots open.
		refill = Key_IsControllerKey (i) || i == K_MWHEELUP || i == K_MWHEELDOWN || i == 'p';
		if (keybindings[i] && keybindings[i][0])
			Key_SetBinding (i, legacy && refill ? NULL : "");
		else if (!keybindings[i] && refill && !legacy)
			Key_SetBinding (i, "");
	}
	if (!legacy)
		for (i=0 ; i<(int)(sizeof(key_defaults) / sizeof(key_defaults[0])) ; i++)
			if (!keybindings[key_defaults[i].key])
				Key_SetBinding (key_defaults[i].key, "");

	// Even upQuake v1 configs can predate Y. A later bind or unbind still wins.
	if (legacy || key_saved_config_depth)
		Key_SetBinding ('y', NULL);
}


/*
===================
Key_Bind_f
===================
*/
void Key_Bind_f (void)
{
	int			i, c, b;
	char		cmd[1024];
	
	c = Cmd_Argc();

	if (c != 2 && c != 3)
	{
		Con_Printf ("bind <key> [command] : attach a command to a key\n");
		return;
	}
	b = Key_StringToKeynum (Cmd_Argv(1));
	if (b==-1)
	{
		Con_Printf ("\"%s\" isn't a valid key\n", Cmd_Argv(1));
		return;
	}

	if (c == 2)
	{
		if (keybindings[b])
			Con_Printf ("\"%s\" = \"%s\"\n", Cmd_Argv(1), keybindings[b] );
		else
			Con_Printf ("\"%s\" is not bound\n", Cmd_Argv(1) );
		return;
	}
	
// copy the rest of the command line
	cmd[0] = 0;		// start out with a null string
	for (i=2 ; i< c ; i++)
	{
		if (i > 2)
			strcat (cmd, " ");
		strcat (cmd, Cmd_Argv(i));
	}

	Key_SetBinding (b, cmd);
}

/*
============
Key_WriteBindings

Writes the current bindings and explicit clears.
============
*/
void Key_WriteBindings (FILE *f)
{
	int		i;

	fputs (KEY_CONFIG_HEADER "\nunbindall\n", f);
	for (i=0 ; i<256 ; i++)
	{
		if (!keybindings[i])
			continue;
		if (keybindings[i][0])
			fprintf (f, "bind \"%s\" \"%s\"\n", Key_KeynumToString (i), keybindings[i]);
		else
			fprintf (f, "unbind \"%s\"\n", Key_KeynumToString (i));
	}
}


/*
===================
Key_Init
===================
*/
/*
===================
Key_DefaultKeys_f

Apply keyboard movement and pad defaults after default.cfg.
Upgrade the original A and D pair from older configs before autoexec.cfg.
Between begin and base or upgrade, old configs leave missing defaults open.
Saved and end mark upQuake configs, which record explicit unbinds.
Run again at startup to fill in unused keys. Reset Defaults can restore
explicitly cleared bindings.
===================
*/
void Key_DefaultKeys_f (void)
{
	int		i, key;
	char		*binding;
	qboolean	reset = !Q_strcasecmp (Cmd_Argv (1), "reset");
	qboolean	base = !Q_strcasecmp (Cmd_Argv (1), "base");
	qboolean	upgrade = !Q_strcasecmp (Cmd_Argv (1), "upgrade");

	if (!Q_strcasecmp (Cmd_Argv (1), "begin"))
	{
		key_default_config_depth++;
		return;
	}
	if (!Q_strcasecmp (Cmd_Argv (1), "saved"))
	{
		key_saved_config_depth++;
		return;
	}
	if (!Q_strcasecmp (Cmd_Argv (1), "end"))
	{
		if (key_saved_config_depth)
			key_saved_config_depth--;
		return;
	}
	if ((base || upgrade) && key_default_config_depth)
		key_default_config_depth--;

	if (upgrade)
	{
		if (keybindings['a'] && !Q_strcasecmp (keybindings['a'], "+lookup")
			&& keybindings['d'] && !Q_strcasecmp (keybindings['d'], "+moveup"))
		{
			Key_SetBinding ('a', "+moveleft");
			Key_SetBinding ('d', "+moveright");
		}
		return;
	}

	for (i=0 ; i<(int)(sizeof(key_defaults) / sizeof(key_defaults[0])) ; i++)
	{
		key = key_defaults[i].key;
		binding = keybindings[key];
		if (!binding || ((base || reset) && !binding[0])
			|| (base && key_defaults[i].classic && !Q_strcasecmp (binding, key_defaults[i].classic)))
			Key_SetBinding (key, key_defaults[i].binding);
	}

	if (base)
		return;

	if (!keybindings[K_MWHEELUP] || (reset && !keybindings[K_MWHEELUP][0]))
		Key_SetBinding (K_MWHEELUP, "impulse 10");
	if (!keybindings[K_MWHEELDOWN] || (reset && !keybindings[K_MWHEELDOWN][0]))
		Key_SetBinding (K_MWHEELDOWN, "impulse 12");
	if (keybindings['p'] && (!reset || keybindings['p'][0]))
		return;
	for (i=0 ; i<256 ; i++)
		if (keybindings[i] && !Q_strcasecmp (keybindings[i], "botpaths"))
			return;
	Key_SetBinding ('p', "botpaths");
}

void Key_Init (void)
{
	int		i;

	for (i=0 ; i<32 ; i++)
	{
		key_lines[i][0] = ']';
		key_lines[i][1] = 0;
	}
	key_linepos = 1;
	
//
// init ascii characters in console mode
//
	for (i=32 ; i<128 ; i++)
		consolekeys[i] = true;
	consolekeys[K_ENTER] = true;
	consolekeys[K_TAB] = true;
	consolekeys[K_LEFTARROW] = true;
	consolekeys[K_RIGHTARROW] = true;
	consolekeys[K_UPARROW] = true;
	consolekeys[K_DOWNARROW] = true;
	consolekeys[K_BACKSPACE] = true;
	consolekeys[K_PGUP] = true;
	consolekeys[K_PGDN] = true;
	consolekeys[K_SHIFT] = true;
	consolekeys[K_MWHEELUP] = true;
	consolekeys[K_MWHEELDOWN] = true;
	consolekeys[K_CTRL] = true;		// for Ctrl-V, not its binding
	consolekeys[K_INS] = true;		// Shift-Insert
	consolekeys['`'] = false;
	consolekeys['~'] = false;

	for (i=0 ; i<256 ; i++)
		keyshift[i] = i;
	for (i='a' ; i<='z' ; i++)
		keyshift[i] = i - 'a' + 'A';
	keyshift['1'] = '!';
	keyshift['2'] = '@';
	keyshift['3'] = '#';
	keyshift['4'] = '$';
	keyshift['5'] = '%';
	keyshift['6'] = '^';
	keyshift['7'] = '&';
	keyshift['8'] = '*';
	keyshift['9'] = '(';
	keyshift['0'] = ')';
	keyshift['-'] = '_';
	keyshift['='] = '+';
	keyshift[','] = '<';
	keyshift['.'] = '>';
	keyshift['/'] = '?';
	keyshift[';'] = ':';
	keyshift['\''] = '"';
	keyshift['['] = '{';
	keyshift[']'] = '}';
	keyshift['`'] = '~';
	keyshift['\\'] = '|';

	menubound[K_ESCAPE] = true;
	for (i=0 ; i<12 ; i++)
		menubound[K_F1+i] = true;

//
// register our functions
//
	Cmd_AddCommand ("defaultkeys", Key_DefaultKeys_f);
	Cmd_AddCommand ("bind",Key_Bind_f);
	Cmd_AddCommand ("unbind",Key_Unbind_f);
	Cmd_AddCommand ("unbindall",Key_Unbindall_f);

	Key_LoadHistory ();		// the lines typed in earlier sessions
}

qboolean Key_IsControllerKey (int key)
{
	return (key >= K_JOY1 && key <= K_JOY4)
		|| (key >= K_AUX5 && key <= K_AUX12)
		|| (key >= K_AUX29 && key <= K_AUX32);
}

/*
===================
Key_Event

Called by the system between frames for both key up and key down events
Should NOT be called during an interrupt!
===================
*/
static void Key_EventInternal (int key, qboolean down, qboolean controller)
{
	char	*kb;
	char	cmd[1024];

	keydown[key] = down;

	if (!down)
		key_repeats[key] = 0;

	if (!controller || down)
		key_lastpress = key;
	if (controller && down && key_count < 0)
	{
		// The blocking confirmation screen reads key_lastpress directly.
		if (key == K_JOY1)
			key_lastpress = 'y';
		else if (key == K_JOY2 || key == K_AUX8)
			key_lastpress = K_ESCAPE;
	}
	key_count++;
	if (key_count <= 0)
	{
		return;		// just catching keys for Con_NotifyBox
	}

// update auto-repeat status
	if (down)
	{
		key_repeats[key]++;
		if (key != K_BACKSPACE && key != K_PAUSE && key_repeats[key] > 1)
		{
			return;	// ignore most autorepeats
		}
			
		if (CL_FilmKey ())
			return;
		if (CL_SpectateKey (key))
			return;		// spectating a botmatch: F6, F7 and the wheel are the spectator's
#ifdef GLQUAKE
		if (RagRev_Key (key, true))
			return;		// the ragdoll review's keys while it runs
#endif
		
		if (key >= 200 && !controller && !keybindings[key])
			Con_Printf ("%s is unbound, hit F4 to set.\n", Key_KeynumToString (key) );
	}

	if (key == K_SHIFT)
		shift_down = down;

//
// handle escape specialy, so the user can never unbind it
//
	if (key == K_ESCAPE)
	{
		if (!down)
			return;
		switch (key_dest)
		{
		case key_message:
			Key_Message (key);
			break;
		case key_menu:
			M_Keydown (key, controller);
			break;
		case key_game:
		case key_console:
			M_ToggleMenu_f ();
			break;
		default:
			Sys_Error ("Bad key_dest");
		}
		return;
	}

//
// key up events only generate commands if the game key binding is
// a button command (leading + sign).  These will occur even in console mode,
// to keep the character from continuing an action started before a console
// switch.  Button commands include the kenum as a parameter, so multiple
// downs can be matched with ups
//
	if (!down)
	{
#ifdef GLQUAKE
		RagRev_Key (key, false);	// its own releases; a binding's are let go as well
#endif
		kb = keybindings[key];
		if (kb && kb[0] == '+')
		{
			sprintf (cmd, "-%s %i\n", kb+1, key);
			Cbuf_AddText (cmd);
		}
		if (keyshift[key] != key)
		{
			kb = keybindings[keyshift[key]];
			if (kb && kb[0] == '+')
			{
				sprintf (cmd, "-%s %i\n", kb+1, key);
				Cbuf_AddText (cmd);
			}
		}
		return;
	}

//
// during demo playback, most keys bring up the main menu
//
	if (cls.demoplayback && down && consolekeys[key] && key_dest == key_game
		&& (!keybindings[key] || Q_strcasecmp (keybindings[key], "toggleenhanced")))
	{
		M_ToggleMenu_f ();
		return;
	}

//
// if not a consolekey, send to the interpreter no matter what mode is
//
	if ( (key_dest == key_menu && menubound[key] && !M_BindingCapture ())
	|| (key_dest == key_console && !consolekeys[key])
	|| (key_dest == key_game && ( !con_forcedup || !consolekeys[key] ) ) )
	{
		kb = keybindings[key];
		if (down && key_dest == key_game && CL_Q2KeyImpulse (key, kb))
			Cbuf_AddText (va ("impulse %i\n", CL_Q2KeyImpulse (key, kb)));
		else if (kb)
		{
			if (kb[0] == '+')
			{	// button commands add keynum as a parm
				sprintf (cmd, "%s %i\n", kb, key);
				Cbuf_AddText (cmd);
			}
			else
			{
				Cbuf_AddText (kb);
				Cbuf_AddText ("\n");
			}
		}
		return;
	}

	if (!down)
		return;		// other systems only care about key down events

	if (shift_down)
	{
		key = keyshift[key];
	}

	switch (key_dest)
	{
	case key_message:
		Key_Message (key);
		break;
	case key_menu:
		M_Keydown (key, controller);
		break;

	case key_game:
	case key_console:
		Key_Console (key);
		break;
	default:
		Sys_Error ("Bad key_dest");
	}
}

void Key_Event (int key, qboolean down)
{
	Key_EventInternal (key, down, false);
}

void Key_ControllerEvent (int key, qboolean down)
{
	Key_EventInternal (key, down, true);
}

/*
===================
Key_ClearStates
===================
*/
void Key_ClearStates (void)
{
	int		i;

	for (i=0 ; i<256 ; i++)
	{
		keydown[i] = false;
		key_repeats[i] = 0;
	}
}

