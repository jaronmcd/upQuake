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
q3native.c -- Quake III's own game, run in place of Quake's

The program's side of q3game.h.  Quake III's library brings a server, client
and renderer of its own, so none of Quake's are started: it's given a window,
the keys, the sound card and the folders, and called for each frame until
it's done.  Leaving it ends the process, or starts it again in the launcher.
*/

#include "quakedef.h"
#include "gamedata.h"
#include "q3_image.h"
#include "q3game.h"
#include "upfx.h"
#include "q3native.h"

void Host_Launcher_f (void);

#include <SDL.h>
#ifndef _WIN32
#include <errno.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#ifdef _WIN32
#define	LIBRARY(name)	name ".dll"
#elif defined(__APPLE__)
#define	LIBRARY(name)	name ".dylib"
#else
#define	LIBRARY(name)	name ".so"
#endif

#define	MAX_QUEUED		512			// a power of two
#define	MAX_HELD		256			// Quake III's keys
#define	STICK_DEADZONE	0.18f
#define	TRIGGER_DOWN	(30 * 32767 / 255)

static SDL_Window			*window;
static SDL_GLContext		context;
static qboolean				focused, grabbed, wantgrab;

static q3event_t			queued[MAX_QUEUED];
static unsigned				queuehead, queuetail;
static qboolean				held[MAX_HELD];

static SDL_GameController	*pad;
static SDL_JoystickID		padid;
static qboolean				padtrigger[2];
static int					padaxis[6];

/*
=============================================================================

THE LIBRARIES

=============================================================================
*/

// (windows.h has a LoadModule and a FreeModule of its own)
static void *OpenModule (const char *name)
{
	char	path[MAX_OSPATH], *folder;
	void	*module = NULL;

	folder = SDL_GetBasePath ();
	if (!folder)
		return NULL;
	if (snprintf (path, sizeof(path), "%s%s%s", folder, name, LIBRARY("")) < (int)sizeof(path))
		module = SDL_LoadObject (path);
	SDL_free (folder);
	return module;
}

static void *Symbol (void *module, const char *name)
{
	return (void *)SDL_LoadFunction (module, name);
}

static void CloseModule (void *module)
{
	SDL_UnloadObject (module);
}

/*
=============================================================================

THE PROGRAM

=============================================================================
*/

static void Print (const char *text)
{
	char	clean[1024];
	int		i = 0;

	while (*text)					// without its colors, and however long
	{
		if (text[0] == '^' && text[1] && text[1] != '^')
		{
			text += 2;
			continue;
		}
		clean[i++] = *text++;
		if (i == (int)sizeof(clean) - 1)
		{
			clean[i] = 0;
			Sys_Printf ("%s", clean);
			i = 0;
		}
	}
	clean[i] = 0;
	Sys_Printf ("%s", clean);
	fflush (stdout);
}

static void CloseAll (void)
{
	if (grabbed)
		SDL_SetRelativeMouseMode (SDL_FALSE);
	if (pad)
		SDL_GameControllerClose (pad);
	pad = NULL;
	if (context)
		SDL_GL_DeleteContext (context);
	context = NULL;
	if (window)
		SDL_DestroyWindow (window);
	window = NULL;
	SDL_Quit ();
}

static void Quit (q3quit_t how)
{
	CloseAll ();
	if (how == Q3QUIT_LAUNCHER)
		Host_Launcher_f ();
	Sys_Quit ();
}

static void Error (const char *text)
{
	CloseAll ();
	Sys_Error ("%s", text);
}

static int Milliseconds (void)
{
	return (int)(SDL_GetTicks () & 0x7fffffff);
}

static void Sleep_ (int msec)
{
	SDL_Delay (msec);
}

/*
=============================================================================

EVENTS

=============================================================================
*/

static void Queue (int type, int value, int value2, const char *text)
{
	q3event_t	*e;

	if (queuehead - queuetail >= MAX_QUEUED)
		return;
	e = &queued[queuehead++ & (MAX_QUEUED-1)];
	e->type = type;
	e->value = value;
	e->value2 = value2;
	e->text = text;
}

static void QueueKey (int key, qboolean down)
{
	if (key <= 0 || key >= MAX_HELD || (!down && !held[key]))
		return;
	held[key] = down;
	Queue (Q3E_KEY, key, down, NULL);
}

static void ReleaseKeys (void)
{
	int		i;

	for (i=0 ; i<MAX_HELD ; i++)
		QueueKey (i, false);
}

// the characters id's fields and console edit by
static void QueueControl (SDL_Keysym *key)
{
	if (key->sym == SDLK_BACKSPACE)
		Queue (Q3E_CHAR, 8, 0, NULL);
	else if ((key->mod & KMOD_CTRL) && key->sym >= 'a' && key->sym <= 'z')
		Queue (Q3E_CHAR, key->sym - 'a' + 1, 0, NULL);
}

// UTF-8 to Latin-1, which is all id's fonts have
static void QueueText (const char *text)
{
	const byte	*in;

	for (in = (const byte *)text ; *in ; in++)
	{
		if (*in < 0x80)
			Queue (Q3E_CHAR, *in, 0, NULL);
		else if ((*in == 0xc2 || *in == 0xc3) && (in[1] & 0xc0) == 0x80)
		{
			Queue (Q3E_CHAR, ((*in & 3) << 6) | (in[1] & 0x3f), 0, NULL);
			in++;
		}
	}
}

static void OpenPad (void)
{
	int		i;

	for (i=0 ; !pad && i<SDL_NumJoysticks () ; i++)
	{
		if (!SDL_IsGameController (i) || (pad = SDL_GameControllerOpen (i)) == NULL)
			continue;
		padid = SDL_JoystickInstanceID (SDL_GameControllerGetJoystick (pad));
	}
}

static void ClosePad (void)
{
	if (!pad)
		return;
	SDL_GameControllerClose (pad);
	pad = NULL;
	ReleaseKeys ();
}

// a stick's two axes, from its dead zone's edge
static void ReadStick (SDL_GameControllerAxis x, SDL_GameControllerAxis y, int *outx, int *outy)
{
	float	fx, fy, length, scale;

	*outx = *outy = 0;
	if (!pad || !focused)
		return;
	fx = SDL_GameControllerGetAxis (pad, x) / 32767.0f;
	fy = SDL_GameControllerGetAxis (pad, y) / 32767.0f;
	length = sqrtf (fx*fx + fy*fy);
	if (length <= STICK_DEADZONE)
		return;
	scale = 127 * (fminf (1, length) - STICK_DEADZONE) / ((1 - STICK_DEADZONE) * length);
	*outx = (int)rintf (fx * scale);
	*outy = (int)rintf (fy * scale);
}

static void QueueSticks (void)
{
	int		now[6], i;			// id's side, forward, up, roll, yaw and pitch

	ReadStick (SDL_CONTROLLER_AXIS_LEFTX, SDL_CONTROLLER_AXIS_LEFTY, &now[0], &now[1]);
	ReadStick (SDL_CONTROLLER_AXIS_RIGHTX, SDL_CONTROLLER_AXIS_RIGHTY, &now[4], &now[5]);
	now[1] = -now[1];
	now[2] = now[3] = 0;
	for (i=0 ; i<6 ; i++)
	{
		if (now[i] != padaxis[i])
			Queue (Q3E_AXIS, i, now[i], NULL);
		padaxis[i] = now[i];
	}
}

#ifndef _WIN32
// commands from a program that started this one with a pipe to it
static void ReadPipe (void)
{
	static char	line[4096], ready[4096];
	static int	length, checked;
	struct stat	st;
	char		c;

	if (!checked)
		checked = fstat (0, &st) == 0 && S_ISFIFO(st.st_mode) ? 1 : -1;
	while (checked > 0)
	{
		if (read (0, &c, 1) != 1)
			break;
		if (c != '\n')
		{
			if (length < (int)sizeof(line) - 1)
				line[length++] = c;
			continue;
		}
		line[length] = 0;
		length = 0;
		strcpy (ready, line);
		Queue (Q3E_COMMAND, 0, 0, ready);
		break;				// one to a frame's look, as there's room for one
	}
}
#endif

static void UpdateGrab (void)
{
	qboolean	want = wantgrab && focused;

	if (want == grabbed || !window)
		return;
	SDL_SetRelativeMouseMode (want ? SDL_TRUE : SDL_FALSE);
	SDL_ShowCursor (want ? SDL_DISABLE : SDL_ENABLE);
	grabbed = want;
}

static void GrabMouse (int want)
{
	wantgrab = want != 0;
	UpdateGrab ();
}

static void PumpEvents (void)
{
	SDL_Event	event;
	int			trigger;
	qboolean	down;

	while (queuehead - queuetail < MAX_QUEUED / 2 && SDL_PollEvent (&event))
	{
		switch (event.type)
		{
		case SDL_KEYDOWN:
			if (event.key.keysym.sym == SDLK_RETURN && (event.key.keysym.mod & KMOD_ALT))
			{
				if (!event.key.repeat)
					Queue (Q3E_COMMAND, 0, 0, "toggle r_fullscreen; vid_restart");
				break;
			}
			QueueKey (Q3N_Key (event.key.keysym.scancode, event.key.keysym.sym), true);
			QueueControl (&event.key.keysym);
			break;

		case SDL_KEYUP:
			QueueKey (Q3N_Key (event.key.keysym.scancode, event.key.keysym.sym), false);
			break;

		case SDL_TEXTINPUT:
			QueueText (event.text.text);
			break;

		case SDL_MOUSEMOTION:
			if (grabbed)
				Queue (Q3E_MOUSE, event.motion.xrel, event.motion.yrel, NULL);
			break;

		case SDL_MOUSEBUTTONDOWN:
		case SDL_MOUSEBUTTONUP:
			QueueKey (Q3N_MouseButton (event.button.button), event.type == SDL_MOUSEBUTTONDOWN);
			break;

		case SDL_MOUSEWHEEL:
			if (event.wheel.y)
			{
				down = (event.wheel.y > 0) != (event.wheel.direction == SDL_MOUSEWHEEL_FLIPPED);
				QueueKey (Q3N_Wheel (down), true);
				QueueKey (Q3N_Wheel (down), false);
			}
			break;

		case SDL_CONTROLLERDEVICEADDED:
			OpenPad ();
			break;

		case SDL_CONTROLLERDEVICEREMOVED:
			if (pad && event.cdevice.which == padid)
			{
				ClosePad ();
				OpenPad ();
			}
			break;

		case SDL_CONTROLLERBUTTONDOWN:
		case SDL_CONTROLLERBUTTONUP:
			if (pad && event.cbutton.which == padid && event.cbutton.button < SDL_CONTROLLER_BUTTON_MAX
				&& (focused || event.type == SDL_CONTROLLERBUTTONUP))
				QueueKey (Q3N_PadButton (event.cbutton.button), event.type == SDL_CONTROLLERBUTTONDOWN);
			break;

		case SDL_CONTROLLERAXISMOTION:
			if (!pad || event.caxis.which != padid || (event.caxis.axis != SDL_CONTROLLER_AXIS_TRIGGERLEFT
				&& event.caxis.axis != SDL_CONTROLLER_AXIS_TRIGGERRIGHT))
				break;
			trigger = event.caxis.axis == SDL_CONTROLLER_AXIS_TRIGGERRIGHT;
			down = event.caxis.value > TRIGGER_DOWN && focused;
			if (padtrigger[trigger] != down)
				QueueKey (Q3N_PadButton (SDL_CONTROLLER_BUTTON_MAX + trigger), down);
			padtrigger[trigger] = down;
			break;

		case SDL_WINDOWEVENT:
			if (event.window.event == SDL_WINDOWEVENT_FOCUS_GAINED)
				focused = true;
			else if (event.window.event == SDL_WINDOWEVENT_FOCUS_LOST)
			{
				focused = false;
				ReleaseKeys ();
			}
			UpdateGrab ();
			break;

		case SDL_QUIT:
			Queue (Q3E_COMMAND, 0, 0, "quit");
			break;
		}
	}
	QueueSticks ();
#ifndef _WIN32
	ReadPipe ();
#endif
}

static int Event (q3event_t *event)
{
	if (queuehead == queuetail)
		PumpEvents ();
	if (queuehead == queuetail)
		return 0;
	*event = queued[queuetail++ & (MAX_QUEUED-1)];
	return 1;
}

static int Clipboard (char *text, int size)
{
	char	*clip = SDL_GetClipboardText ();

	text[0] = 0;
	if (clip)
		snprintf (text, size, "%s", clip);
	SDL_free (clip);
	return text[0] != 0;
}

/*
=============================================================================

THE WINDOW

=============================================================================
*/

static int ParmInt (char *parm)
{
	int		i = COM_CheckParm (parm);

	return i && i < com_argc-1 ? Q_atoi (com_argv[i+1]) : 0;
}

static void DefaultSize (int *width, int *height)
{
	SDL_DisplayMode	desktop;

	*width = 1280;
	*height = 960;
	if (SDL_GetDesktopDisplayMode (0, &desktop) < 0)
		return;
	if (*height > desktop.h * 9 / 10)
	{
		*height = desktop.h * 9 / 10;
		*width = *height * 4 / 3;
	}
	if (*width > desktop.w * 9 / 10)
	{
		*width = desktop.w * 9 / 10;
		*height = *width * 3 / 4;
	}
}

static const char *CreateWindow_ (q3window_t *w)
{
	int		width, height;
	Uint32	flags = SDL_WINDOW_OPENGL | SDL_WINDOW_ALLOW_HIGHDPI;

	// what the command line says goes for this start alone
	width = ParmInt ("-width");
	height = ParmInt ("-height");
	if (width >= 320 || height >= 200)
	{
		w->width = width >= 320 ? width : height * 4 / 3;
		w->height = height >= 200 ? height : width * 3 / 4;
	}
	else if (!w->width)
		DefaultSize (&w->width, &w->height);
	if (COM_CheckParm ("-fullscreen"))
		w->fullscreen = true;
	else if (COM_CheckParm ("-window"))
		w->fullscreen = false;

	SDL_GL_SetAttribute (SDL_GL_RED_SIZE, 8);
	SDL_GL_SetAttribute (SDL_GL_GREEN_SIZE, 8);
	SDL_GL_SetAttribute (SDL_GL_BLUE_SIZE, 8);
	SDL_GL_SetAttribute (SDL_GL_DEPTH_SIZE, 24);
	SDL_GL_SetAttribute (SDL_GL_STENCIL_SIZE, 8);
	SDL_GL_SetAttribute (SDL_GL_DOUBLEBUFFER, 1);
	if (w->fullscreen)
		flags |= SDL_WINDOW_FULLSCREEN_DESKTOP;
	window = SDL_CreateWindow ("Quake III Arena", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
		w->width, w->height, flags);
	if (!window)
		return SDL_GetError ();
	context = SDL_GL_CreateContext (window);
	if (!context)
		return SDL_GetError ();
	SDL_GL_MakeCurrent (window, context);
	focused = (SDL_GetWindowFlags (window) & SDL_WINDOW_INPUT_FOCUS) != 0;
	SDL_StartTextInput ();
	OpenPad ();
	return NULL;
}

static void ChangeWindow (q3window_t *w)
{
	qboolean	full = (SDL_GetWindowFlags (window) & SDL_WINDOW_FULLSCREEN) != 0;
	int			width, height, display;

	if (full && !w->fullscreen)
		SDL_SetWindowFullscreen (window, 0);
	SDL_GetWindowSize (window, &width, &height);
	if (w->width && !w->fullscreen && (width != w->width || height != w->height))
	{
		display = SDL_GetWindowDisplayIndex (window);
		if (display < 0)
			display = 0;
		SDL_SetWindowSize (window, w->width, w->height);
		SDL_SetWindowPosition (window, SDL_WINDOWPOS_CENTERED_DISPLAY (display), SDL_WINDOWPOS_CENTERED_DISPLAY (display));
	}
	if (!full && w->fullscreen)
		SDL_SetWindowFullscreen (window, SDL_WINDOW_FULLSCREEN_DESKTOP);
	SDL_PumpEvents ();			// the size it's given is known only after
}

static const char *OpenWindow_ (q3window_t *w)
{
	SDL_DisplayMode	mode;
	const char		*why;

	if (window)
		ChangeWindow (w);
	else if ((why = CreateWindow_ (w)) != NULL)
		return why;
	SDL_GL_GetDrawableSize (window, &w->width, &w->height);
	if (w->width < 1 || w->height < 1)
		return "it has no size";
	w->fullscreen = (SDL_GetWindowFlags (window) & SDL_WINDOW_FULLSCREEN) != 0;
	SDL_GL_GetAttribute (SDL_GL_BUFFER_SIZE, &w->colorbits);
	SDL_GL_GetAttribute (SDL_GL_DEPTH_SIZE, &w->depthbits);
	SDL_GL_GetAttribute (SDL_GL_STENCIL_SIZE, &w->stencilbits);
	w->refresh = SDL_GetWindowDisplayMode (window, &mode) == 0 ? mode.refresh_rate : 0;
	return NULL;
}

static void *GLFunction (const char *name)
{
	return SDL_GL_GetProcAddress (name);
}

static void SwapInterval_ (int interval)
{
	SDL_GL_SetSwapInterval (COM_CheckParm ("-novsync") ? 0 : interval != 0);
}

static void Swap (void)
{
	SDL_GL_SwapWindow (window);
}

/*
=============================================================================

SOUND

snd_sdl.c's ring, mixed into by Quake III in place of Quake

=============================================================================
*/

static int OpenSound (q3sound_t *sound)
{
	if (COM_CheckParm ("-nosound") || !SNDDMA_Init ())
		return 0;
	sound->channels = shm->channels;
	sound->samples = shm->samples;
	sound->bits = shm->samplebits;
	sound->speed = shm->speed;
	sound->buffer = shm->buffer;
	return 1;
}

static int SoundPosition (void)
{
	return SNDDMA_GetDMAPos ();
}

static void CloseSound (void)
{
	SNDDMA_Shutdown ();
	shm = NULL;
}

static void FreeImage (unsigned char *image)
{
	free (image);
}

/*
=============================================================================

THE GAME

=============================================================================
*/

static void AppendArg (char *line, int size, const char *arg)
{
	int			length = strlen (line);
	qboolean	quote = strchr (arg, ' ') && !strchr (arg, '"') && arg[0] != '+';

	snprintf (line + length, size - length, quote ? "%s\"%s\"" : "%s%s", length ? " " : "", arg);
}

const char *Q3N_Run (const char *root)
{
	static q3host_t	host;
	static char		folder[MAX_OSPATH], user[MAX_OSPATH], commands[4096];
	static char		why[MAX_OSPATH + 80];
	const char		*needed[] = {"q3qagame", "q3cgame", "q3ui"};
	const q3game_t	*game;
	q3gopen_t		entry;
	void			*library;
	int				i;
	qboolean		command = false;

	for (i=0 ; i<3 ; i++)		// missed now, not when a match starts
	{
		library = OpenModule (needed[i]);
		if (!library)
		{
			snprintf (why, sizeof(why), "Quake III needs %s%s beside the program", needed[i], LIBRARY(""));
			return why;
		}
		SDL_UnloadObject (library);
	}
	library = OpenModule ("q3arena");
	if (!library)
	{
		snprintf (why, sizeof(why), "Quake III needs %s beside the program", LIBRARY("q3arena"));
		return why;
	}
	entry = (q3gopen_t)Symbol (library, Q3GAME_ENTRY);

	Q_strncpy (folder, (char *)root, sizeof(folder) - 1);
	snprintf (user, sizeof(user), "%s/quake3", COM_UserRoot ());
	COM_CreatePath (va("%s/%s/", user, Game_Folder (GAME_QUAKE3)));

	host.version = Q3GAME_VERSION;
	host.size = sizeof(host);
	host.root = folder;
	host.user = user;
	host.Print = Print;
	host.Quit = Quit;
	host.Error = Error;
	host.Milliseconds = Milliseconds;
	host.Sleep = Sleep_;
	host.FindPath = GameData_FindPath;
	host.LoadModule = OpenModule;
	host.Symbol = Symbol;
	host.FreeModule = CloseModule;
	host.Event = Event;
	host.GrabMouse = GrabMouse;
	host.Clipboard = Clipboard;
	host.OpenWindow = OpenWindow_;
	host.GLFunction = GLFunction;
	host.SwapInterval = SwapInterval_;
	host.Swap = Swap;
	host.OpenSound = OpenSound;
	host.SoundPosition = SoundPosition;
	host.CloseSound = CloseSound;
	host.DecodeImage = Q3Image_Decode;
	host.FreeImage = FreeImage;
	host.Relight = Q3N_Relight;
	host.Relit = Q3N_Relit;
	host.WaterFaces = Q3N_WaterFaces;
	host.DrawWater = Q3N_DrawWater;
	host.FollowLamps = Q3N_FollowLamps;
	host.FollowGrid = Q3N_FollowGrid;
	host.BodyShape = Q3N_BodyShape;
	host.BodyEvent = Q3N_BodyEvent;
	host.Bodies = Q3N_Bodies;
	host.BodyMesh = Q3N_BodyMesh;
	host.UpFx = &upfx_calls;
	Q3N_BodiesInit ();

	game = entry ? entry (&host) : NULL;
	if (!game || game->version != Q3GAME_VERSION || game->size != (int)sizeof(*game))
	{
		SDL_UnloadObject (library);
		snprintf (why, sizeof(why), "%s is from another version of this program", LIBRARY("q3arena"));
		return why;
	}

	// + begins a command and - ends it, as for Quake
	for (i=1 ; i<com_argc ; i++)
	{
		if (!com_argv[i])
			continue;
		if (com_argv[i][0] == '+')
			command = true;
		else if (com_argv[i][0] == '-' && !(com_argv[i][1] >= '0' && com_argv[i][1] <= '9'))
			command = false;
		if (command)
			AppendArg (commands, sizeof(commands), com_argv[i]);
	}

	Sys_Printf ("Playing Quake III Arena from %s. Settings and saves are in %s\n", folder, user);
	if (SDL_Init (SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER) < 0 && SDL_Init (SDL_INIT_VIDEO) < 0)
	{
		snprintf (why, sizeof(why), "Quake III can't open a window: %s", SDL_GetError ());
		return why;
	}
	game->Start (commands);
	while (1)
		game->Frame ();
}
