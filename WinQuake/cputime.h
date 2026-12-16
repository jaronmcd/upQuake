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
// cputime.h -- how long the CPU takes over each part of the frame (host_cputime)

// The parts timed.  Each counts only its own time: a part inside another
// (the bots inside the server, the music inside the sound) is taken out of
// that one's, so the parts and "other" add up to the frame.
typedef enum
{
	CPU_SERVER,		// the server's frame: QuakeC, its physics, its messages
	CPU_BOTS,		// the bots deciding what to do (Bot_Frame)
	CPU_CLIENT,		// reading what the server sent
	CPU_RIGS,		// live rigs driven toward their frames (LiveDrive)
	CPU_PAIN,		// their pain frames turned toward the hit (PainFollow, PainSteer), inside the rigs
	CPU_PHYSICS,	// Jolt's step, waiting on its workers included
	CPU_RAGDOLLS,	// the rest of the ragdolls' update, and the deaths QuakeC reported
	CPU_RENDER,		// the frame drawn: sent to OpenGL, or drawn in software
	CPU_SHADOWS,	// the lights' and the sun's shadow maps drawn (R_ShadowFrame), inside the drawing
	CPU_WORLD,		// the world's surfaces sent (R_DrawWorld), inside the drawing
	CPU_BOUNCE,		// the dynamic lights' light bounced (R_BounceFrame), inside the drawing
	CPU_PRESENT,	// the frame handed to the display: waiting on the GPU or vsync shows here
	CPU_SOUND,		// sounds placed, heard through the world and mixed
	CPU_MUSIC,		// music decoded and resampled, for the mix
	CPU_SECTIONS
} cpusection_t;

extern cvar_t	host_cputime;

double	CPU_Now (void);					// seconds, from a high-resolution counter
void	CPU_FrameBegin (void);
void	CPU_FrameEnd (void);
void	CPU_Begin (cpusection_t s);
void	CPU_End (cpusection_t s);
void	CPU_Once (const char *what, double start);	// with host_cputime, how long since start, printed
void	CPU_Aside (void);				// this frame did something timed on its own: kept out of the frames' times
