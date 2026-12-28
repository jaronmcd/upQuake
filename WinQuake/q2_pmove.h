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
/*
q2_pmove.h -- Quake II's player movement, whatever the level's game

The names and the state are those of q_shared.h.  What the player moves
through is asked of the caller, in Quake II's own contents and surface flags,
so this needs neither quakedef.h nor a renderer.
*/

#ifndef Q2_PMOVE_H
#define Q2_PMOVE_H

// contents and surface flags the movement asks about
#define	Q2_CONTENTS_SOLID		1
#define	Q2_CONTENTS_LAVA		8
#define	Q2_CONTENTS_SLIME		16
#define	Q2_CONTENTS_WATER		32
#define	Q2_CONTENTS_CURRENT_0	0x40000
#define	Q2_CONTENTS_CURRENT_90	0x80000
#define	Q2_CONTENTS_CURRENT_180	0x100000
#define	Q2_CONTENTS_CURRENT_270	0x200000
#define	Q2_CONTENTS_CURRENT_UP	0x400000
#define	Q2_CONTENTS_CURRENT_DOWN	0x800000
#define	Q2_CONTENTS_LADDER		0x20000000
#define	Q2_MASK_WATER			(Q2_CONTENTS_WATER|Q2_CONTENTS_LAVA|Q2_CONTENTS_SLIME)
#define	Q2_MASK_CURRENT			(Q2_CONTENTS_CURRENT_0|Q2_CONTENTS_CURRENT_90|Q2_CONTENTS_CURRENT_180 \
								|Q2_CONTENTS_CURRENT_270|Q2_CONTENTS_CURRENT_UP|Q2_CONTENTS_CURRENT_DOWN)
#define	Q2_SURF_SLICK			2

// pm_flags
#define	PMF_DUCKED			1
#define	PMF_JUMP_HELD		2
#define	PMF_ON_GROUND		4
#define	PMF_TIME_WATERJUMP	8		// pm_time is waterjump
#define	PMF_TIME_LAND		16		// pm_time is time before rejump

typedef struct
{
	int		allsolid, startsolid;
	float	fraction;
	float	endpos[3];
	float	normal[3];
	int		contents, surfaceflags;		// of what was hit, 0 where the level has no such thing
	int		ent;						// what was hit, -1 for nothing: the world is 0
} pmtrace_t;

#define	PM_MAXTOUCH		32

typedef struct
{
// state, kept from one move to the next
	int		origin[3], velocity[3];		// in eighths, as Quake II sends them
	int		pm_flags;
	int		pm_time;					// each unit is 8 milliseconds
	float	pm_left;					// milliseconds not yet counted in pm_time

// command
	float	frametime;					// seconds
	float	viewangles[3];
	float	forwardmove, sidemove, upmove;
	float	gravity;
	int		snapinitial;				// if the state was changed outside

// results
	int		numtouch;
	int		touchents[PM_MAXTOUCH];
	float	viewheight;
	float	mins[3], maxs[3];
	int		groundentity;				// -1 for none
	int		watertype, waterlevel;
	int		jumped;						// it left the ground by jumping

// what's there
	void	*context;
	void	(*trace) (void *context, const float start[3], const float mins[3], const float maxs[3], const float end[3], pmtrace_t *out);
	int		(*pointcontents) (void *context, const float point[3]);
} pmove_t;

void Quake2_Pmove (pmove_t *pmove);

#endif
