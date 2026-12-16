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
// sys_win64.c -- the SDL2 build's system layer on 64-bit Windows
//
// The Windows twin of sys_linux.c: files, time and the main loop, with
// SDL doing the windowing, input and sound as it does on Linux.  id's
// sys_win.c is the original DirectX one, which this build doesn't use.
// The x86 assembly isn't built for 64 bits, so there's no code to make
// writable (Sys_MakeCodeWriteable) here.

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <io.h>
#include <fcntl.h>
#include <direct.h>
#include <sys/stat.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include <SDL.h>

#include "quakedef.h"

qboolean	isDedicated;

static int	nostdout = 0;

static char	*basedir = ".";

// =======================================================================
// General routines
// =======================================================================

void Sys_Printf (char *fmt, ...)
{
	va_list		argptr;
	char		text[4096];		// Con_Printf passes up to MAXPRINTMSG
	unsigned char		*p;

	va_start (argptr,fmt);
	vsnprintf (text, sizeof(text),fmt,argptr);
	va_end (argptr);

	if (nostdout)
		return;

	for (p = (unsigned char *)text; *p; p++) {
		*p &= 0x7f;
		if ((*p > 128 || *p < 32) && *p != 10 && *p != 13 && *p != 9)
			printf("[%02x]", *p);
		else
			putc(*p, stdout);
	}
	fflush (stdout);	// Windows doesn't buffer by line, as Linux does
}

/*
================
Sys_AttachConsole

A windowed program starts without a console.  Started from one, it prints
to it as the Linux build does, unless its output was already sent to a
file or a pipe.
================
*/
static void Sys_AttachConsole (void)
{
	if (GetFileType (GetStdHandle (STD_OUTPUT_HANDLE)) != FILE_TYPE_UNKNOWN)
		return;
	if (!AttachConsole (ATTACH_PARENT_PROCESS))
		return;
	freopen ("CONOUT$", "w", stdout);
	freopen ("CONOUT$", "w", stderr);
}

void Sys_Quit (void)
{
	Host_Shutdown();
	fflush(stdout);
	exit(0);
}

/*
================
AddArgument

One argument onto a command line, quoted as the C runtime splits it back
up: backslashes stand for themselves except before a quote, where they're
doubled and the quote escaped
================
*/
static void AddArgument (char *line, size_t size, const char *arg)
{
	size_t		n = strlen (line);
	int			slashes = 0, i;
	qboolean	quote = !*arg || strpbrk (arg, " \t\"") != NULL;

#define	PUT(c)	if (n < size - 1) line[n++] = (c)
	if (n)
		PUT (' ');
	if (quote)
		PUT ('"');
	for ( ; *arg ; arg++)
	{
		if (*arg == '\\')
		{
			slashes++;
			PUT ('\\');
			continue;
		}
		if (*arg == '"')
		{
			for (i=0 ; i<=slashes ; i++)
				PUT ('\\');
		}
		slashes = 0;
		PUT (*arg);
	}
	if (quote)
	{
		for (i=0 ; i<slashes ; i++)
			PUT ('\\');
		PUT ('"');
	}
#undef PUT
	line[n] = 0;
}

void Sys_Restart (char **argv)
{
	char				exe[MAX_PATH], line[8192];
	STARTUPINFOA		si;
	PROCESS_INFORMATION	pi;
	BOOL				started;

	if (!GetModuleFileNameA (NULL, exe, sizeof(exe)))
		Q_strcpy (exe, argv[0]);
	line[0] = 0;
	AddArgument (line, sizeof(line), exe);
	for (argv++ ; *argv ; argv++)
		AddArgument (line, sizeof(line), *argv);

	Host_Shutdown ();
	fflush (stdout);
	memset (&si, 0, sizeof(si));
	si.cb = sizeof(si);
	started = CreateProcessA (exe, line, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi);
	if (!started)
	{
		fprintf (stderr, "Error: couldn't start %s again\n", exe);
		SDL_ShowSimpleMessageBox (SDL_MESSAGEBOX_ERROR, "Quake Error", "Quake couldn't start again in the game folder chosen", NULL);
		exit (1);
	}
	CloseHandle (pi.hThread);
	CloseHandle (pi.hProcess);
	exit (0);
}

void Sys_Init(void)
{
}

/*
================
Sys_Error

A windowed program has no console to print to, so the error also goes up in
a message box, once the shutdown has taken the game's window away.
================
*/
void Sys_Error (char *error, ...)
{
	va_list     argptr;
	char        string[1024];

	va_start (argptr,error);
	vsnprintf (string, sizeof(string),error,argptr);
	va_end (argptr);
	fprintf(stderr, "Error: %s\n", string);

	Host_Shutdown ();
	// a dedicated server has nobody at its screen to dismiss a box
	if (cls.state != ca_dedicated)
		SDL_ShowSimpleMessageBox (SDL_MESSAGEBOX_ERROR, "Quake Error", string, NULL);
	exit (1);
}

/*
============
Sys_FileTime

returns -1 if not present
============
*/
int	Sys_FileTime (char *path)
{
	struct	stat	buf;

	if (stat (path,&buf) == -1)
		return -1;

	return buf.st_mtime;
}

void Sys_mkdir (char *path)
{
	_mkdir (path);
}

// Every file is opened in binary mode: Windows' text mode would turn the
// pak files' byte pairs 13 10 into 10 and stop reading at a 26.

int Sys_FileOpenRead (char *path, int *handle)
{
	int	h;
	struct stat	fileinfo;

	h = open (path, O_RDONLY | O_BINARY, 0666);
	*handle = h;
	if (h == -1)
		return -1;

	if (fstat (h,&fileinfo) == -1)
		Sys_Error ("Error fstating %s", path);

	return fileinfo.st_size;
}

int Sys_FileOpenWrite (char *path)
{
	int     handle;

	handle = open (path, O_RDWR | O_CREAT | O_TRUNC | O_BINARY, 0666);

	if (handle == -1)
		Sys_Error ("Error opening %s: %s", path,strerror(errno));

	return handle;
}

int Sys_FileWrite (int handle, void *src, int count)
{
	return write (handle, src, count);
}

void Sys_FileClose (int handle)
{
	close (handle);
}

void Sys_FileSeek (int handle, int position)
{
	lseek (handle, position, SEEK_SET);
}

int Sys_FileRead (int handle, void *dest, int count)
{
	return read (handle, dest, count);
}

double Sys_FloatTime (void)
{
	static Uint64	base;
	static double	scale;
	Uint64			now;

	now = SDL_GetPerformanceCounter ();
	if (!base)
	{
		base = now;
		scale = 1.0 / SDL_GetPerformanceFrequency ();
	}

	return (now - base) * scale;
}

// a windowed program has no console to type into, so there's no
// dedicated server console here
char *Sys_ConsoleInput(void)
{
	return NULL;
}

void Sys_HighFPPrecision (void)
{
}

void Sys_LowFPPrecision (void)
{
}

int main (int argc, char *argv[])
{
	double		time, oldtime, newtime;
	quakeparms_t parms;
	extern int vcrFile;
	extern int recording;
	int j;

	Sys_AttachConsole ();

	// draw at the display's real resolution, not one Windows scales up
	SDL_SetHint (SDL_HINT_WINDOWS_DPI_AWARENESS, "permonitorv2");

	memset(&parms, 0, sizeof(parms));

	COM_InitArgv(argc, argv);
	parms.argc = com_argc;
	parms.argv = com_argv;

// 64-bit structures are larger, and modern maps want more room anyway
	parms.memsize = 256*1024*1024;	// BSP2 maps and their thousands of entities

	j = COM_CheckParm("-mem");
	if (j && j < com_argc-1)
		parms.memsize = (int) (Q_atof(com_argv[j+1]) * 1024 * 1024);
	parms.membase = malloc (parms.memsize);
	if (!parms.membase)
		Sys_Error ("Couldn't allocate %d bytes of memory", parms.memsize);

	parms.basedir = basedir;

	Host_Init(&parms);

	Sys_Init();

	if (COM_CheckParm("-nostdout"))
		nostdout = 1;
	else
		printf ("Windows Quake -- Version %0.3f\n", VERSION);

	oldtime = Sys_FloatTime () - 0.1;
	while (1)
	{
// find time spent rendering last frame
		newtime = Sys_FloatTime ();
		time = newtime - oldtime;

		if (cls.state == ca_dedicated)
		{   // play vcrfiles at max speed
			if (time < sys_ticrate.value && (vcrFile == -1 || recording) )
			{
				SDL_Delay (1);
				continue;       // not time to run a server only tic yet
			}
			time = sys_ticrate.value;
		}

		if (time > sys_ticrate.value*2)
			oldtime = newtime;
		else
			oldtime += time;

		j = host_framecount;
		Host_Frame (time);

		// Host_Frame returns without running a frame when it's too soon
		// for the next one; sleep instead of spinning a core
		if (host_framecount == j)
			SDL_Delay (1);
	}
}
