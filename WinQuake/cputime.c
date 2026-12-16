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
// cputime.c -- how long the CPU takes over each part of the frame
//
// With host_cputime, each frame's work (from when the host decides to run
// it, so not the time it waits to keep to host_maxfps) is timed as a
// whole and in its parts (cputime.h), on the main thread, and every 300
// frames the average and the worst of each is printed, with how many
// frames took more than twice the average: the slow frames, which are
// what the frame rate alone hides.  Each part counts only its own time,
// what's inside it taken out, so the parts and "other" add up to the
// frame.  Work done by other threads shows only as the time the main
// thread waits for it (Jolt's step, the bake).  Set above 1, host_cputime
// is how many frames go into each print instead (as few as 10), to follow
// a moment's burst rather than seconds of play.
//
// r_gputime is its partner on the GPU's side: it gives the GPU's time over
// each pass of the drawing, and how far into the frame the CPU has sent
// each.  Things done once, a map loading or the light being baked, print
// their own times as they happen (CPU_Once), and the frame they're done in
// is kept out of the frames' times (CPU_Aside), or it would be the worst
// of them every time.

#include <SDL.h>
#include "quakedef.h"

cvar_t	host_cputime = {"host_cputime", "0"};

#define	CPU_AVERAGE		300		// frames
#define	CPU_DEPTH		16		// parts inside parts

static const char	*cpunames[CPU_SECTIONS] =
{
	"server", "bots", "client", "rigs", "pain", "physics", "ragdolls", "render", "shadows", "world", "bounce", "present", "sound", "music"
};

static struct
{
	int		section;
	double	start;
	double	inside;		// the time of the parts inside it, so far
} cpustack[CPU_DEPTH];
static int		cpudepth;

static qboolean	cpuinframe;
static double	cpuframestart;
static double	cpuframe[CPU_SECTIONS];		// this frame's time in each part

static int		cpucount;
static double	cpusum[CPU_SECTIONS + 1], cpuworst[CPU_SECTIONS + 1];	// the last: other
static double	cpuframes[CPU_AVERAGE];
static double	cpuframesum, cpuframeworst;
static int CPU_Window (void);
static qboolean	cpuaside;		// this frame did something timed on its own
static int		cpuasides;		// frames kept out since the last print

double CPU_Now (void)
{
	static double	scale;

	if (!scale)
		scale = 1.0 / SDL_GetPerformanceFrequency ();
	return SDL_GetPerformanceCounter () * scale;
}

static void CPU_Reset (void)
{
	cpucount = cpuasides = 0;
	cpuframesum = cpuframeworst = 0;
	memset (cpusum, 0, sizeof(cpusum));
	memset (cpuworst, 0, sizeof(cpuworst));
}

/*
================
CPU_FrameBegin

The host is running a frame.  A frame the server aborted (longjmp to
host_abortserver) never reaches CPU_FrameEnd, and is dropped here.
================
*/
void CPU_FrameBegin (void)
{
	cpudepth = 0;
	cpuaside = false;
	cpuinframe = host_cputime.value != 0;
	if (!cpuinframe)
	{
		if (cpucount)
			CPU_Reset ();		// turned off part way: start afresh when it's on again
		return;
	}
	memset (cpuframe, 0, sizeof(cpuframe));
	cpuframestart = CPU_Now ();
}

void CPU_Begin (cpusection_t s)
{
	if (!cpuinframe || cpudepth == CPU_DEPTH)
		return;
	cpustack[cpudepth].section = s;
	cpustack[cpudepth].inside = 0;
	cpustack[cpudepth].start = CPU_Now ();
	cpudepth++;
}

void CPU_End (cpusection_t s)
{
	double	t;

	if (!cpuinframe || !cpudepth || cpustack[cpudepth-1].section != s)
		return;		// turned on part way through it, or its CPU_Begin found the stack full
	cpudepth--;
	t = CPU_Now () - cpustack[cpudepth].start;
	cpuframe[s] += t - cpustack[cpudepth].inside;
	if (cpudepth)
		cpustack[cpudepth-1].inside += t;
}

/*
================
CPU_FrameEnd

The frame's done: its times added in, and every CPU_AVERAGE frames printed
================
*/
void CPU_FrameEnd (void)
{
	double	total, other, average;
	char	line[1024];
	int		i, slow;

	if (!cpuinframe)
		return;
	cpuinframe = false;
	if (cpuaside)
	{
		cpuasides++;
		return;
	}

	total = CPU_Now () - cpuframestart;
	other = total;
	for (i=0 ; i<CPU_SECTIONS ; i++)
	{
		cpusum[i] += cpuframe[i];
		if (cpuframe[i] > cpuworst[i])
			cpuworst[i] = cpuframe[i];
		other -= cpuframe[i];
	}
	cpusum[CPU_SECTIONS] += other;
	if (other > cpuworst[CPU_SECTIONS])
		cpuworst[CPU_SECTIONS] = other;
	cpuframes[cpucount++] = total;
	cpuframesum += total;
	if (total > cpuframeworst)
		cpuframeworst = total;

	if (cpucount < CPU_Window ())
		return;

	average = cpuframesum / cpucount;
	slow = 0;
	for (i=0 ; i<cpucount ; i++)
		if (cpuframes[i] > 2 * average)
			slow++;
	Con_Printf ("CPU ms over %i frames: %.3f average, %.3f worst, %i slow (over twice the average)%s\n",
		cpucount, average * 1000, cpuframeworst * 1000, slow,
		cpuasides ? va (", %i kept out (timed on their own)", cpuasides) : "");

	// each part that took any time: its average, and its worst in a frame
	line[0] = 0;
	for (i=0 ; i<=CPU_SECTIONS ; i++)
	{
		if (cpuworst[i] <= 0)
			continue;
		Q_strcat (line, va ("%s%s %.3f (%.3f)", line[0] ? ", " : "", i < CPU_SECTIONS ? cpunames[i] : "other",
			cpusum[i] / cpucount * 1000, cpuworst[i] * 1000));
	}
	Con_Printf ("  average (worst): %s\n", line);
	CPU_Reset ();
}

/*
================
CPU_Once

Something done once, as it finishes: how long since start (CPU_Now)
================
*/
void CPU_Once (const char *what, double start)
{
	if (!host_cputime.value)
		return;
	Con_Printf ("CPU ms, %s: %.1f\n", what, (CPU_Now () - start) * 1000);
	CPU_Aside ();
}

/*
================
CPU_Aside

This frame did something timed on its own (CPU_Once, the bake): it's kept
out of the frames' times
================
*/
void CPU_Aside (void)
{
	if (cpuinframe)
		cpuaside = true;
}

/*
================
CPU_Window

How many frames go into each print: CPU_AVERAGE, or host_cputime's value
where that's above 1 (10 at least, CPU_AVERAGE at most)
================
*/
static int CPU_Window (void)
{
	if (host_cputime.value <= 1)
		return CPU_AVERAGE;
	if (host_cputime.value < 10)
		return 10;
	return host_cputime.value < CPU_AVERAGE ? (int)host_cputime.value : CPU_AVERAGE;
}
