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
// vid_sdlmode.c -- the window's size, desktop fullscreen and vsync, for both
// SDL drivers, and the Video Options menu that changes them
//
// The settings are saved in config.cfg (vid_width, vid_height,
// vid_fullscreen, vid_vsync) and read from it before the window opens.
// Flags on the command line set them for that launch only, leaving what's
// saved alone: -width and -height (the GL build's window; in the software
// build they're the size of its picture, and -scale its window),
// -fullscreen, -window and -novsync.
//
// The menu makes a new window size or fullscreen at once, then asks
// whether to keep it.  It's saved only when kept; on Escape, after
// CONFIRM_SECONDS without an answer, or when SDL can't make it, the mode
// before it comes back.  Vsync changes at once (a wrong one can't hide the
// menu), and the menu shows what the driver made of it.  A change kept, and
// Alt+Enter's fullscreen, are written to config.cfg at once.

#include <SDL.h>

#include "quakedef.h"

extern SDL_Window	*sdl_window;		// the driver's

cvar_t	vid_width = {"vid_width", "0", true};		// the window out of fullscreen; 0: fitted to the desktop
cvar_t	vid_height = {"vid_height", "0", true};
cvar_t	vid_fullscreen = {"vid_fullscreen", "0", true};	// the desktop's own mode, never a mode change
cvar_t	vid_vsync = {"vid_vsync", "1", true};

#define	CONFIRM_SECONDS	15
#define	MIN_WIDTH		320
#define	MIN_HEIGHT		200
#define	MAX_SIZES		64

typedef struct
{
	int			width, height;		// out of fullscreen, in SDL's window units
	qboolean	fullscreen;
} vidwindow_t;

// the window's size out of fullscreen, followed as it's dragged and kept
// while it's fullscreen
static int		windowedwidth, windowedheight;

static struct
{
	qboolean	asking;
	double		until;				// realtime
	vidwindow_t	before, after;
} confirm;

static struct
{
	qboolean	valid;				// want holds the menu's choice; else it's read from the window
	vidwindow_t	want;
	int			cursor;
	char		note[128];			// SDL's reason, or what became of a change
	int			sizes[MAX_SIZES][2];
	int			numsizes;
} vm;

static void VID_MenuDraw (void);
static void VID_MenuKey (int key);
static void VID_Info_f (void);

/*
================
VID_ReadSaved

The window opens before config.cfg is run, so its settings are read from it
here; it's run as ever later, setting them again to the same.
================
*/
static void VID_ReadSaved (void)
{
	char	*buf, *line, *next, *p;
	char	name[32];

	buf = (char *)COM_LoadTempFile ("config.cfg");
	if (!buf)
		return;
	for (line = buf ; line && *line ; line = next)
	{
		next = strchr (line, '\n');
		if (next)
			*next++ = 0;
		p = COM_Parse (line);
		if (!p || strncmp (com_token, "vid_", 4))
			continue;
		Q_strncpy (name, com_token, sizeof (name) - 1);
		name[sizeof (name) - 1] = 0;
		if (strcmp (name, vid_width.name) && strcmp (name, vid_height.name)
			&& strcmp (name, vid_fullscreen.name) && strcmp (name, vid_vsync.name))
			continue;
		if (COM_Parse (p))
			Cvar_Set (name, com_token);
	}
}

static qboolean VID_FitsDesktop (int display, int width, int height)
{
	SDL_Rect	r;

	if (SDL_GetDisplayUsableBounds (display, &r) < 0)
		return true;		// nothing to go by
	return width <= r.w && height <= r.h;
}

/*
================
VID_StartupMode

The window the driver is to open: the flags given, else what's saved,
else the driver's default (defwidth x defheight).  flagwidth and flagheight
are a size the command line gave, 0 where it gave none.
================
*/
void VID_StartupMode (vidmode_t *mode, int defwidth, int defheight, int flagwidth, int flagheight)
{
	Cvar_RegisterVariable (&vid_width);
	Cvar_RegisterVariable (&vid_height);
	Cvar_RegisterVariable (&vid_fullscreen);
	Cvar_RegisterVariable (&vid_vsync);
	VID_ReadSaved ();

	if (flagwidth > 0 || flagheight > 0)
	{
		// one alone takes the other from the default's shape
		mode->width = flagwidth > 0 ? flagwidth : flagheight * defwidth / defheight;
		mode->height = flagheight > 0 ? flagheight : flagwidth * defheight / defwidth;
	}
	else if (vid_width.value >= MIN_WIDTH && vid_height.value >= MIN_HEIGHT
		&& VID_FitsDesktop (0, vid_width.value, vid_height.value))
	{
		mode->width = vid_width.value;
		mode->height = vid_height.value;
	}
	else
	{
		mode->width = defwidth;
		mode->height = defheight;
	}
	if (mode->width < MIN_WIDTH)
		mode->width = MIN_WIDTH;
	if (mode->height < MIN_HEIGHT)
		mode->height = MIN_HEIGHT;

	if (COM_CheckParm ("-fullscreen"))
		mode->fullscreen = true;
	else if (COM_CheckParm ("-window"))
		mode->fullscreen = false;
	else
		mode->fullscreen = vid_fullscreen.value != 0;

	mode->vsync = COM_CheckParm ("-novsync") ? false : vid_vsync.value != 0;

	windowedwidth = mode->width;
	windowedheight = mode->height;
}

/*
================
VID_ModeStarted

The window is open: the Options menu gets its Video Options
================
*/
void VID_ModeStarted (void)
{
	vid_menudrawfn = VID_MenuDraw;
	vid_menukeyfn = VID_MenuKey;
	Cmd_AddCommand ("vid_info", VID_Info_f);
}

/*
================
VID_Info_f

vid_info: the window as it is, its display, and what's saved
================
*/
static void VID_Info_f (void)
{
	SDL_Rect	bounds, usable;
	Uint32		flags;
	int			width, height, display;

	if (!sdl_window)
		return;
	flags = SDL_GetWindowFlags (sdl_window);
	SDL_GetWindowSize (sdl_window, &width, &height);
	Con_Printf ("Window %i x %i%s%s; out of fullscreen %i x %i\n", width, height,
		flags & SDL_WINDOW_FULLSCREEN ? ", fullscreen" : "",
		flags & SDL_WINDOW_MAXIMIZED ? ", maximized" : "", windowedwidth, windowedheight);
#ifdef GLQUAKE
	SDL_GL_GetDrawableSize (sdl_window, &width, &height);
	Con_Printf ("Drawn at %i x %i pixels, vsync %s\n", width, height, VID_GetVSync () ? "on" : "off");
#else
	Con_Printf ("Picture %i x %i, vsync %s\n", vid.width, vid.height, VID_GetVSync () ? "on" : "off");
#endif
	display = SDL_GetWindowDisplayIndex (sdl_window);
	if (display >= 0 && SDL_GetDisplayBounds (display, &bounds) == 0
		&& SDL_GetDisplayUsableBounds (display, &usable) == 0)
		Con_Printf ("Display %i: %i x %i, %i x %i usable\n", display, bounds.w, bounds.h, usable.w, usable.h);
	Con_Printf ("Saved: vid_width %s, vid_height %s, vid_fullscreen %s, vid_vsync %s\n",
		vid_width.string, vid_height.string, vid_fullscreen.string, vid_vsync.string);
	if (confirm.asking)
		Con_Printf ("Asking whether to keep it: %.0f seconds left\n", confirm.until - realtime);
}

//=============================================================================

static void VID_GetWindow (vidwindow_t *w)
{
	w->width = windowedwidth;
	w->height = windowedheight;
	w->fullscreen = (SDL_GetWindowFlags (sdl_window) & SDL_WINDOW_FULLSCREEN) != 0;
}

static qboolean VID_SameWindow (vidwindow_t *a, vidwindow_t *b)
{
	return a->width == b->width && a->height == b->height && a->fullscreen == b->fullscreen;
}

static qboolean VID_Failed (char *what)
{
	snprintf (vm.note, sizeof (vm.note), "Couldn't %s: %s", what, SDL_GetError ());
	Con_Printf ("%s\n", vm.note);
	return false;
}

/*
================
VID_SetWindow

Makes the window so.  False, with SDL's reason in the note, where it can't.
A window's size changed while it's fullscreen is the one it comes back to.
================
*/
static qboolean VID_SetWindow (vidwindow_t *w)
{
	Uint32	flags;
	int		width, height, display;

	flags = SDL_GetWindowFlags (sdl_window);
	if ((flags & SDL_WINDOW_FULLSCREEN) && !w->fullscreen)
	{
		if (SDL_SetWindowFullscreen (sdl_window, 0) < 0)
			return VID_Failed ("leave fullscreen");
		flags = SDL_GetWindowFlags (sdl_window);
	}
	if (flags & SDL_WINDOW_MAXIMIZED)
		SDL_RestoreWindow (sdl_window);

	SDL_GetWindowSize (sdl_window, &width, &height);
	if ((flags & SDL_WINDOW_FULLSCREEN)
		? (w->width != windowedwidth || w->height != windowedheight)
		: (w->width != width || w->height != height))
	{
		SDL_SetWindowSize (sdl_window, w->width, w->height);
		if (!(flags & SDL_WINDOW_FULLSCREEN))
		{
			display = SDL_GetWindowDisplayIndex (sdl_window);
			if (display < 0)
				display = 0;
			SDL_SetWindowPosition (sdl_window, SDL_WINDOWPOS_CENTERED_DISPLAY (display),
				SDL_WINDOWPOS_CENTERED_DISPLAY (display));
		}
	}
	windowedwidth = w->width;
	windowedheight = w->height;

	if (w->fullscreen && !(flags & SDL_WINDOW_FULLSCREEN))
	{
		if (SDL_SetWindowFullscreen (sdl_window, SDL_WINDOW_FULLSCREEN_DESKTOP) < 0)
			return VID_Failed ("go fullscreen");
	}
	return true;
}

static void VID_SaveWindow (vidwindow_t *w)
{
	Cvar_Set (vid_width.name, va ("%i", w->width));
	Cvar_Set (vid_height.name, va ("%i", w->height));
	Cvar_Set (vid_fullscreen.name, w->fullscreen ? "1" : "0");
	Host_WriteConfiguration ();
}

static void VID_Keep (void)
{
	confirm.asking = false;
	VID_SaveWindow (&confirm.after);
	snprintf (vm.note, sizeof (vm.note), "Kept and saved.");
	vm.valid = false;
}

static void VID_GoBack (char *why)
{
	char	failed[sizeof (vm.note)];

	confirm.asking = false;
	vm.note[0] = 0;
	if (!VID_SetWindow (&confirm.before))
		Q_strcpy (failed, vm.note);
	else
		failed[0] = 0;
	snprintf (vm.note, sizeof (vm.note), "%s: back to %i x %i%s.%s%s", why,
		confirm.before.width, confirm.before.height,
		confirm.before.fullscreen ? ", fullscreen" : "", *failed ? " " : "", failed);
	Con_Printf ("%s\n", vm.note);
	vm.valid = false;
}

/*
================
VID_ModeFrame

Every frame: follows the window's size out of fullscreen, and goes back to
the mode before a change nobody kept in time, whether the menu's still up or
not.
================
*/
void VID_ModeFrame (void)
{
	int		width, height;

	if (!sdl_window)
		return;
	if (!(SDL_GetWindowFlags (sdl_window)
		& (SDL_WINDOW_FULLSCREEN | SDL_WINDOW_MAXIMIZED | SDL_WINDOW_MINIMIZED)))
	{
		SDL_GetWindowSize (sdl_window, &width, &height);
		if (width >= MIN_WIDTH && height >= MIN_HEIGHT)
		{
			windowedwidth = width;
			windowedheight = height;
		}
	}
	if (confirm.asking && realtime >= confirm.until)
		VID_GoBack (va ("Not kept in %i seconds", CONFIRM_SECONDS));
}

/*
================
VID_ToggleFullscreen

Alt+Enter: kept at once, as the same keys undo it
================
*/
void VID_ToggleFullscreen (void)
{
	vidwindow_t	w;

	if (!sdl_window || confirm.asking)
		return;
	VID_GetWindow (&w);
	w.fullscreen = !w.fullscreen;
	if (!VID_SetWindow (&w))
		return;
	Cvar_Set (vid_fullscreen.name, w.fullscreen ? "1" : "0");
	Host_WriteConfiguration ();
	vm.valid = false;
}

//=============================================================================
/* VIDEO OPTIONS MENU */

enum {VM_SIZE, VM_FULLSCREEN, VM_VSYNC, VM_APPLY, VM_ROWS};

static void VID_AddSize (int width, int height)
{
	int		i, j;

	for (i=0 ; i<vm.numsizes ; i++)
	{
		if (vm.sizes[i][0] == width && vm.sizes[i][1] == height)
			return;
		if (vm.sizes[i][0] > width || (vm.sizes[i][0] == width && vm.sizes[i][1] > height))
			break;
	}
	if (vm.numsizes == MAX_SIZES)
		return;
	for (j=vm.numsizes ; j>i ; j--)
	{
		vm.sizes[j][0] = vm.sizes[j-1][0];
		vm.sizes[j][1] = vm.sizes[j-1][1];
	}
	vm.sizes[i][0] = width;
	vm.sizes[i][1] = height;
	vm.numsizes++;
}

// the sizes offered: the usual ones that fit on the window's display, the
// software picture's whole multiples, the window's own and the one chosen
static void VID_BuildSizes (void)
{
	static const short	usual[][2] = {
		{640, 480}, {800, 600}, {1024, 768}, {1152, 864}, {1280, 720}, {1280, 800},
		{1280, 960}, {1280, 1024}, {1366, 768}, {1440, 900}, {1600, 900}, {1600, 1200},
		{1680, 1050}, {1920, 1080}, {1920, 1200}, {2560, 1080}, {2560, 1440},
		{2560, 1600}, {3440, 1440}, {3840, 2160}
	};
	int		i, display;

	display = SDL_GetWindowDisplayIndex (sdl_window);
	if (display < 0)
		display = 0;
	vm.numsizes = 0;
	for (i=0 ; i<(int)(sizeof (usual) / sizeof (usual[0])) ; i++)
		if (VID_FitsDesktop (display, usual[i][0], usual[i][1]))
			VID_AddSize (usual[i][0], usual[i][1]);
#ifndef GLQUAKE
	for (i=1 ; VID_FitsDesktop (display, vid.width * i, vid.height * i) && i <= 8 ; i++)
		VID_AddSize (vid.width * i, vid.height * i);
#endif
	VID_AddSize (windowedwidth, windowedheight);
	VID_AddSize (vm.want.width, vm.want.height);
}

static void VID_MenuWant (void)
{
	if (vm.valid)
		return;
	VID_GetWindow (&vm.want);
	vm.valid = true;
}

static void VID_MenuSize (int dir)
{
	int		i;

	VID_BuildSizes ();
	for (i=0 ; i<vm.numsizes ; i++)
		if (vm.sizes[i][0] == vm.want.width && vm.sizes[i][1] == vm.want.height)
			break;
	i += dir;
	if (i < 0 || i >= vm.numsizes)
		return;
	vm.want.width = vm.sizes[i][0];
	vm.want.height = vm.sizes[i][1];
}

static void VID_MenuVSync (void)
{
	int		want, got;

	want = !VID_GetVSync ();
	vm.note[0] = 0;
	if (!VID_SetVSync (want))
		snprintf (vm.note, sizeof (vm.note), "%s", SDL_GetError ());
	got = VID_GetVSync ();
	if (got == want)
	{
		vm.note[0] = 0;
		Cvar_Set (vid_vsync.name, want ? "1" : "0");
		Host_WriteConfiguration ();
		return;
	}
	snprintf (vm.note, sizeof (vm.note), "The driver keeps vsync %s%s%s",
		got ? "on" : "off", vm.note[0] ? ": " : ".", va ("%s", vm.note));
	Con_Printf ("%s\n", vm.note);
}

static void VID_MenuApply (void)
{
	vidwindow_t	now;
	char		failed[sizeof (vm.note)];

	VID_GetWindow (&now);
	vm.note[0] = 0;
	if (VID_SameWindow (&now, &vm.want))
		return;
	if (!VID_SetWindow (&vm.want))
	{
		Q_strcpy (failed, vm.note);
		VID_SetWindow (&now);
		Q_strcpy (vm.note, failed);
		vm.valid = false;
		return;
	}
	// a new size for while it's fullscreen changes nothing seen: nothing to ask
	if (now.fullscreen && vm.want.fullscreen)
	{
		VID_SaveWindow (&vm.want);
		snprintf (vm.note, sizeof (vm.note), "Saved, for out of fullscreen.");
		vm.valid = false;
		return;
	}
	confirm.asking = true;
	confirm.before = now;
	confirm.after = vm.want;
	confirm.until = realtime + CONFIRM_SECONDS;
}

// the menu's lines of text start right of the plaque, NOTE_CHARS wide
#define	NOTE_X		56
#define	NOTE_CHARS	((320 - NOTE_X) / 8)

// a note, broken at spaces into lines that fit
static void VID_PrintNote (int y, char *text)
{
	char	line[NOTE_CHARS + 1];
	int		len, cut, lines;

	for (lines = 0 ; *text && lines < 4 ; lines++, y += 8)
	{
		len = strlen (text);
		cut = len;
		if (cut > NOTE_CHARS)
		{
			for (cut = NOTE_CHARS ; cut > 0 && text[cut] != ' ' ; cut--)
				;
			if (!cut)
				cut = NOTE_CHARS;
		}
		memcpy (line, text, cut);
		line[cut] = 0;
		M_PrintWhite (NOTE_X, y, line);
		text += cut;
		while (*text == ' ')
			text++;
	}
}

static void VID_MenuRow (int row, int y, char *label)
{
	M_Print (192 - 8 * strlen (label), y, label);
	if (row == vm.cursor)
		M_DrawCharacter (200, y, 12+((int)(realtime*4)&1));
}

static void VID_MenuDraw (void)
{
	vidwindow_t	now;
	qpic_t		*p;
	int			secs;

	VID_MenuWant ();
	VID_GetWindow (&now);

	M_DrawTransPic (16, 4, Draw_CachePic ("gfx/qplaque.lmp") );
	p = Draw_CachePic ("gfx/p_option.lmp");
	M_DrawPic ( (320-p->width)/2, 4, p);

	VID_MenuRow (VM_SIZE, 32, "Window size");
	M_Print (220, 32, va ("%i x %i", vm.want.width, vm.want.height));
	VID_MenuRow (VM_FULLSCREEN, 40, "Fullscreen");
	M_DrawCheckbox (220, 40, vm.want.fullscreen);
	VID_MenuRow (VM_VSYNC, 48, "Vertical sync");
	M_DrawCheckbox (220, 48, VID_GetVSync ());
	VID_MenuRow (VM_APPLY, 56, "Apply");
	if (!VID_SameWindow (&now, &vm.want))
		M_PrintWhite (220, 56, "changed");

#ifdef GLQUAKE
	{
		int		width, height;

		SDL_GL_GetDrawableSize (sdl_window, &width, &height);
		M_Print (NOTE_X, 72, va ("Drawn at %i x %i pixels", width, height));
	}
#else
	M_Print (NOTE_X, 72, va ("Picture %i x %i", vid.width, vid.height));
#endif
	if (vm.want.fullscreen)
		M_Print (NOTE_X, 80, "Size: for out of fullscreen");
	VID_PrintNote (96, vm.note);

	if (confirm.asking)
	{
		secs = (int)ceil (confirm.until - realtime);
		if (secs < 0)
			secs = 0;
		M_DrawTextBox (NOTE_X, 132, 30, 3);
		M_PrintWhite (NOTE_X + 8, 140, "Keep this video mode?");
		M_Print (NOTE_X + 8, 148, va ("Going back in %i second%s", secs, secs == 1 ? "" : "s"));
		M_Print (NOTE_X + 8, 156, "Enter: keep   Escape: go back");
	}
}

static void VID_MenuKey (int key)
{
	int		dir;

	if (confirm.asking)
	{
		switch (key)
		{
		case K_ENTER:
		case 'y':
		case 'Y':
			S_LocalSound ("misc/menu1.wav");
			VID_Keep ();
			break;
		case K_ESCAPE:
		case 'n':
		case 'N':
			S_LocalSound ("misc/menu1.wav");
			VID_GoBack ("Not kept");
			break;
		}
		return;
	}

	VID_MenuWant ();
	switch (key)
	{
	case K_ESCAPE:
		vm.valid = false;
		vm.note[0] = 0;
		M_Menu_Options_f ();
		return;

	case K_UPARROW:
	case K_DOWNARROW:
		S_LocalSound ("misc/menu1.wav");
		vm.cursor = (vm.cursor + (key == K_UPARROW ? -1 : 1) + VM_ROWS) % VM_ROWS;
		return;

	case K_LEFTARROW:
	case K_RIGHTARROW:
	case K_ENTER:
		dir = key == K_LEFTARROW ? -1 : 1;
		switch (vm.cursor)
		{
		case VM_SIZE:
			S_LocalSound ("misc/menu3.wav");
			VID_MenuSize (dir);
			break;
		case VM_FULLSCREEN:
			S_LocalSound ("misc/menu3.wav");
			vm.want.fullscreen = !vm.want.fullscreen;
			break;
		case VM_VSYNC:
			S_LocalSound ("misc/menu3.wav");
			VID_MenuVSync ();
			break;
		case VM_APPLY:
			if (key != K_ENTER)
				break;
			S_LocalSound ("misc/menu1.wav");
			VID_MenuApply ();
			break;
		}
		return;
	}
}
