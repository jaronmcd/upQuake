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
// Whether a bot swimming as Quake II's or Quake III's player gets out of a
// pool: id's own movement (q2_pmove.c, bg_pmove.c) under the input the bots
// give it, in a pool with one bank, however full it is. No game data.
#include "QuakeBotWaterJump.h"
#include <cassert>
#include <cstdio>
extern "C" {
#include "../q2_pmove.h"
#include "../q3player.h"
const q3player_t *Q3Player_Open (void);
}

const FVector FVector::ZeroVector(0,0,0);

static double	Lip,Surface;		// the bank is where x>0, up to Lip
static const double	Bottom=-256.0;

static int Contents (void *, const float p[3])
{
	if (p[2] < Bottom || (p[0] > 0 && p[2] < Lip))
		return Q2_CONTENTS_SOLID;
	return p[2] < Surface ? Q2_CONTENTS_WATER : 0;
}

// A box moving into the space x>0, z<Lip, or the bottom
static void Trace (void *, const float start[3], const float mins[3], const float maxs[3], const float end[3], pmtrace_t *out)
{
	const double	X=-maxs[0],Z=Lip-mins[2],Floor=Bottom-mins[2];		// what the origin can't pass
	const double	dx=end[0]-start[0],dz=end[2]-start[2];
	double			best=1;

	*out = {};
	out->fraction = 1;
	out->ent = -1;
	out->startsolid = out->allsolid = (start[0] > X && start[2] < Z) || start[2] < Floor;
	const auto hit = [&](double f, double nx, double nz) {
		if (f < best)
		{
			best = f;
			out->normal[0] = nx; out->normal[1] = 0; out->normal[2] = nz;
		}
	};
	if (dz < 0 && start[2] >= Floor && end[2] < Floor)
		hit (FMath::Max ((start[2] - Floor - 0.03125) / -dz, 0.0), 0, 1);
	if (dx > 0 && start[0] <= X && end[0] > X)
	{
		const double f=(X-start[0])/dx;
		if (start[2]+dz*f < Z)
			hit (FMath::Max (f - 0.03125/dx, 0.0), -1, 0);
	}
	if (dz < 0 && start[2] >= Z && end[2] < Z)
	{
		const double f=(Z-start[2])/dz;
		if (start[0]+dx*f > X)
			hit (FMath::Max (f + 0.03125/dz, 0.0), 0, 1);
	}
	out->fraction = best;
	for (int i=0 ; i<3 ; i++)
		out->endpos[i] = start[i] + best * (end[i] - start[i]);
	if (best < 1 || out->startsolid)
	{
		out->contents = Q2_CONTENTS_SOLID;
		out->ent = 0;
	}
}

static void Trace3 (void *context, const float start[3], const float mins[3], const float maxs[3], const float end[3], q3ptrace_t *out)
{
	pmtrace_t	t;

	Trace (context, start, mins, maxs, end, &t);
	*out = {};
	out->allsolid = t.allsolid;
	out->startsolid = t.startsolid;
	out->fraction = t.fraction;
	for (int i=0 ; i<3 ; i++)
	{
		out->endpos[i] = t.endpos[i];
		out->normal[i] = t.normal[i];
	}
	out->contents = t.contents;
	out->ent = t.ent < 0 ? Q3_NOBODY : Q3_WORLD;
}

// Seconds until it stands on the bank, or -1. Hold is how far under the bank it waits
static double Climb (int game, double hold, double depth, double away, double frame)
{
	static const q3player_t	*const three = Q3Player_Open ();
	const FVector		target(40, 0, Lip + 24);
	FQuakeBotWaterJump	rules = FQuakeBotWaterJump::Get (game);
	FVector				at(-away, 0, Surface - depth);
	pmove_t				pm = {};
	q3pstate_t			state = {};
	int					water = 3;
	bool				ground = false;

	rules.Hold = hold;
	pm.origin[0] = int (at.X * 8);
	pm.origin[2] = int (at.Z * 8);
	pm.frametime = frame;
	pm.gravity = state.gravity = 800;
	pm.snapinitial = 1;
	pm.trace = Trace;
	pm.pointcontents = Contents;
	state.origin[0] = at.X;
	state.origin[2] = at.Z;
	state.speed = 320;
	state.health = state.maxhealth = 100;
	state.ground = Q3_NOBODY;
	for (int i=1 ; i*frame<6 ; i++)
	{
		float	ahead, up;

		rules.Steer (at, target, water, true, ahead, up);
		if (game == 2)
		{
			pm.forwardmove = ahead;
			pm.upmove = up;
			Quake2_Pmove (&pm);
			pm.snapinitial = 0;
			at = FVector(pm.origin[0]*0.125, pm.origin[1]*0.125, pm.origin[2]*0.125);
			water = pm.waterlevel;
			ground = pm.groundentity == 0;
		}
		else
		{
			q3move_t	move = {};

			move.state = &state;
			move.time = int (i * frame * 1000);
			move.forward = FMath::Min (int (ahead * 127 / 200), 127);
			move.up = int (up * 127 / 200);
			move.trace = Trace3;
			move.contents = Contents;
			three->Move (&move);
			at = FVector(state.origin[0], state.origin[1], state.origin[2]);
			water = move.waterlevel;
			ground = state.ground == Q3_WORLD;
		}
		if (ground && !water && at.Z > Lip + 20)
			return i * frame;
	}
	return -1;
}

static int Missed (int game, double hold, int *tries, double *slowest)
{
	int		missed = 0;

	*tries = 0;
	*slowest = 0;
	// how far the water is under the bank, as far as its game lets anyone out
	for (double low=0.25 ; low<=FQuakeBotWaterJump::Get (game).Highest () - 0.5 ; low+=.5)
		for (double depth : {8.0, 40.0, 70.0, 100.0})
			for (double away : {17.0, 25.0, 40.0, 60.0, 90.0, 130.0, 200.0})
				for (double frame : {1/72.0, 0.02, 1/30.0})
				{
					Surface = Lip - low;
					const double t=Climb (game, hold, depth, away, frame);
					++*tries;
					if (t < 0) missed++;
					*slowest = FMath::Max (*slowest, t);
				}
	return missed;
}

// How high the throw out of the water goes, in open air: id's, or as the bots reckon it
static double Lift (int game, double frame, bool reckoned)
{
	const FQuakeBotWaterJump	rules = FQuakeBotWaterJump::Get (game);
	pmove_t		pm = {};
	q3pstate_t	state = {};
	double		z = 0, speed = rules.Up;

	Surface = Bottom;
	pm.origin[0] = -1000 * 8;
	pm.velocity[2] = int (rules.Up * 8);
	pm.pm_flags = PMF_TIME_WATERJUMP;
	pm.pm_time = 255;
	pm.frametime = frame;
	pm.gravity = state.gravity = 800;
	pm.trace = Trace;
	pm.pointcontents = Contents;
	state.origin[0] = -1000;
	state.velocity[2] = rules.Up;
	state.flags = 256;				// id's PMF_TIME_WATERJUMP
	state.flagtime = 2000;
	state.speed = 320;
	state.health = state.maxhealth = 100;
	state.ground = Q3_NOBODY;
	for (int i=1 ; speed>0 ; i++)
	{
		if (reckoned)
		{
			speed -= rules.Before * frame;
			z += speed * frame;
			speed -= rules.After * frame;
		}
		else if (game == 2)
		{
			Quake2_Pmove (&pm);
			z = pm.origin[2] * 0.125;
			speed = pm.velocity[2] * 0.125;
		}
		else
		{
			q3move_t	move = {};

			move.state = &state;
			move.time = int (i * frame * 1000);
			move.trace = Trace3;
			move.contents = Contents;
			Q3Player_Open ()->Move (&move);
			z = state.origin[2];
			speed = state.velocity[2];
		}
	}
	return z;
}

int main (int argc, char **argv)
{
	int		tries;
	double	slowest;

	if (argc > 1)
	{	// to choose Hold by
		for (int hold=30 ; hold<=46 ; hold++)
			printf ("%d: %d missed as Quake II's player, %d as Quake III's\n", hold, Missed (2, hold, &tries, &slowest), Missed (3, hold, &tries, &slowest));
		return 0;
	}
	for (int game : {2, 3})
	{
		const int missed=Missed (game, FQuakeBotWaterJump::Get (game).Hold, &tries, &slowest);
		printf ("Bots out of the water as Quake %s's player: %d of %d, in %.1f seconds at most\n", game == 2 ? "II" : "III", tries - missed, tries, slowest);
		assert (!missed);
		for (double frame : {1/72.0, 0.02, 1/30.0})
		{
			const double real=Lift (game, frame, false), reckoned=Lift (game, frame, true);
			printf ("Thrown %.1f up at %.0f frames a second, reckoned %.1f\n", real, 1 / frame, reckoned);
			// Quake II drops what is under an eighth, each frame: some 2 units by the top
			assert (FMath::Abs (real - reckoned) < 3);
		}
	}
}
