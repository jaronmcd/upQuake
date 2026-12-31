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
// Quake II's double jump as the bots do it, through id's own movement
// (q2_pmove.c): off a box beside a ledge, at every frame rate. No game data.
#include "QuakeBotDoubleJump.h"
#include <cassert>
#include <cstdio>

const FVector FVector::ZeroVector(0,0,0);

// A floor at 0, a box from x=0 up to its height, and a ledge behind it
struct place_t { double box,ledge,deep; };

static double Height (const place_t &p, double x)
{
	return x < 0 ? 0 : x < p.deep ? p.box : p.ledge;
}

static FQuakeBotDoubleJump::FWorld World (const place_t &p)
{
	FQuakeBotDoubleJump::FWorld	world;

	world.Sweep = [&p](const FVector &a, const FVector &b, const FVector &mins, const FVector &maxs, FQuakeBotDoubleJump::FHit &out) {
		const FVector	d=b-a;
		const auto		solid=[&](double x, double z) { return z + mins.Z < Height (p, x + maxs.X); };
		double			best=1;
		FVector			normal(0,0,0);

		out.bStartSolid = out.bAllSolid = solid (a.X, a.Z);
		if (!out.bStartSolid)
		{
			for (double wall : {0.0, p.deep})		// their sides
				if (d.X > 0 && a.X + maxs.X <= wall && b.X + maxs.X > wall)
				{
					const double f=(wall - maxs.X - a.X)/d.X;
					if (f < best && a.Z + d.Z*f + mins.Z < Height (p, wall))
					{
						best = FMath::Max (f - 0.03125/d.X, 0.0);
						normal = FVector(-1,0,0);
					}
				}
			for (double top : {0.0, p.box, p.ledge})	// and tops
				if (d.Z < 0 && a.Z + mins.Z >= top && b.Z + mins.Z < top)
				{
					const double f=(a.Z + mins.Z - top)/-d.Z;
					if (f < best && Height (p, a.X + d.X*f + maxs.X) == top)
					{
						best = FMath::Max (f + 0.03125/d.Z, 0.0);
						normal = FVector(0,0,1);
					}
				}
		}
		else
			best = 0;
		out.Fraction = best;
		out.End = a + d*best;
		out.Normal = normal;
		return true;
	};
	world.Open = [&p](const FVector &at, bool &empty) { empty = at.Z >= Height (p, at.X); return true; };
	return world;
}

// How many places to jump from land it
static int Ways (const place_t &p)
{
	const FQuakeBotDoubleJump::FWorld	world = World (p);
	int									ways=0,runs=0;

	for (int early=8 ; early<=104 ; early+=8)
	{
		FQuakeBotDoubleJump::FPlan	plan;
		bool						lands;
		FBox						bounds(ForceInit);

		plan.Runup = FVector(-200,0,24.125);
		plan.Takeoff = FVector(-16-early,0,24.125);
		plan.Step = FVector(p.deep/2,0,p.box+24.125);
		plan.End = FVector(p.deep+40,0,p.ledge+24.125);
		assert (FQuakeBotDoubleJump::Check (world, plan, lands, bounds, runs));
		ways += lands;
	}
	return ways;
}

int main ()
{
	int		highest=0;

	for (double box : {24.0, 32.0, 40.0, 48.0, 56.0})
		for (double deep : {32.0, 64.0})
			for (int ledge=80 ; ledge<=200 ; ledge+=8)
				if (Ways ({box, double (ledge), deep}))
					highest = FMath::Max (highest, ledge);
	// One jump from the floor gets 63 up, and the ledges here are all higher.
	for (double box : {32.0, 40.0, 48.0})
		for (int ledge : {80, 96, 112})
			assert (Ways ({box, double (ledge), 64.0}));
	assert (highest >= 136 && highest <= 160);
	// Nothing to stand on for the second one
	assert (!Ways ({0.0, 80.0, 64.0}));
	printf ("Quake II double jumps passed, up to %d\n", highest);
	return 0;
}
