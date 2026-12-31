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
#include "QuakeBotAim.h"
// Whether strafe jumps go as the bots reckon them: id's own Quake III movement
// (bg_pmove.c) over a flat floor, under the keys the bots press. No game data.
#include "QuakeBotStrafe.h"
#include <cassert>
#include <cstdio>
extern "C" {
#include "../q3player.h"
const q3player_t *Q3Player_Open (void);
}

const FVector FVector::ZeroVector(0,0,0);

static int Contents (void *, const float *) { return 0; }

// The floor's at 0
static void Trace (void *, const float start[3], const float mins[3], const float *, const float end[3], q3ptrace_t *out)
{
	const float	from=start[2]+mins[2],to=end[2]+mins[2];

	*out = {};
	out->fraction = 1;
	out->ent = Q3_NOBODY;
	out->startsolid = out->allsolid = from < 0;
	if (from >= 0 && to < 0)
	{
		out->fraction = FMath::Max ((from - 0.03125f) / (from - to), 0.f);
		out->normal[2] = 1;
		out->ent = Q3_WORLD;
		out->contents = Q3C_SOLID;
	}
	for (int i=0 ; i<3 ; i++)
		out->endpos[i] = start[i] + out->fraction * (end[i] - start[i]);
}

// The keys that go Wish's way under a view, as a bot's do (AsTheirKeys)
static void Keys (const FVector &Wish, double view, int &forward, int &right)
{
	const double	yaw=FMath::DegreesToRadians (view);
	const double	f=Wish.X*FMath::Cos (yaw)+Wish.Y*FMath::Sin (yaw),r=Wish.X*FMath::Sin (yaw)-Wish.Y*FMath::Cos (yaw);
	const double	most=FMath::Max (FMath::Abs (f), FMath::Abs (r));

	forward = int (f * 127 / most);
	right = int (r * 127 / most);
}

int main ()
{
	const q3player_t	*three = Q3Player_Open ();
	const FVector		aim(100000, 0, 24);

	for (int msec : {2, 4, 8, 14, 20, 33})
		for (double slack : {0.0, 6.0, 12.0})
			for (double view : {0.0, 25.0, -70.0, 160.0})
			{
				const double			dt=msec*.001,round=FMath::DegreesToRadians (slack);
				q3pstate_t				state = {};
				FQuakeBotStrafe			real;
				FQuakeBotStrafeFlight	reckoned;
				FVector					at(0,0,24.03125),speed(320,0,0);
				double					worst=0,off=0,after[4]={},thought=-1;
				int						hops=0,time=0,forward=0,right=0;
				bool					jump=false,flying=false;

				state.origin[2] = 24.03125f;
				state.velocity[0] = 320;
				state.speed = 320;
				state.gravity = 800;
				state.health = state.maxhealth = 100;
				state.ground = Q3_WORLD;
				for (int i=0 ; ; i++)
				{
					const bool	ground = state.ground == Q3_WORLD;
					q3move_t	move = {};

					assert (i < 4000);
					if (ground && flying)
					{	// down: against where it was to be
						after[hops++] = speed.Size2D ();
						worst = FMath::Max (worst, FVector::Dist2D (at, reckoned.Place));
						flying = false;
						if (hops == 4)
							break;
					}
					// the bot decides 72 times a second at most, and holds its keys between
					if (i*dt - thought >= FQuakeBotStrafeFlight::Think)
					{
						thought = i*dt;
						jump = ground;
						if (jump)
						{
							reckoned = FQuakeBotStrafeFlight ();
							reckoned.Strafe = real;
							reckoned.Place = at;
							reckoned.Velocity = FVector(speed.X, speed.Y, 0);
							flying = true;
						}
						Keys (real.Wish (speed, aim - at, dt, round), view, forward, right);
					}
					move.state = &state;
					move.time = time += msec;
					move.angles[1] = view;
					move.forward = forward;
					move.right = right;
					move.up = jump ? 127 : 0;
					move.trace = Trace;
					move.contents = Contents;
					three->Move (&move);
					at = FVector(state.origin[0], state.origin[1], state.origin[2]);
					speed = FVector(state.velocity[0], state.velocity[1], state.velocity[2]);
					off = FMath::Max (off, FMath::Abs (at.Y));
					if (flying)
						reckoned.Step (aim, dt, 800, round);
				}
				if (view == 0)
					printf ("Strafe jumps at %d ms a frame, %g degrees round: %.0f %.0f %.0f %.0f units a second, %.1f from the reckoned landing, %.0f aside\n",
						msec, slack, after[0], after[1], after[2], after[3], worst, off);
				assert (worst < 24);			// the landing's checks leave this much
				// Speeds' rounding to whole numbers takes much of it at 500 frames a second.
				assert (msec < 4 || off < 48);
				assert (after[0] > 340 && after[3] > after[0] + 40);
			}
	// It keeps steering all the way to the highest and lowest landings it may choose
	for (double rise : {-FQuakeBotStrafe::Rise, 0.0, FQuakeBotStrafe::Rise})
	{
		const FVector	start(0,0,24),landing(300,0,24+rise);

		assert (!FQuakeBotStrafe::IsOffCourse (start, start, aim, landing));
		assert (!FQuakeBotStrafe::IsOffCourse (landing, start, aim, landing));
		assert (FQuakeBotStrafe::IsOffCourse (FVector(150,0,FMath::Min (24.0, 24+rise)-33), start, aim, landing));
		assert (FQuakeBotStrafe::IsOffCourse (FVector(150,90,60), start, aim, landing));
		assert (FQuakeBotStrafe::IsOffCourse (FVector(370,0,60), start, aim, landing));
	}

	// A corner isn't past until it's reached, however sharp
	const FVector	before(0,0,24),corner(400,0,24);
	for (const FVector &next : {FVector(400,300,24), FVector(200,300,24), FVector(100,20,24)})
		assert (!FQuakeBotStrafe::IsPast (FVector(278,5,24), before, corner, next));
	assert (FQuakeBotStrafe::IsPast (FVector(430,10,24), before, corner, FVector(400,300,24)));
	assert (FQuakeBotStrafe::IsPast (FVector(430,-10,24), before, corner, FVector(800,0,24)));

	puts ("Strafe jumps through Quake III's own movement: ok");
	return 0;
}
