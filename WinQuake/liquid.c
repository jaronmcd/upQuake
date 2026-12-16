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
// liquid.c -- each liquid's own law, for whatever moves in it
//
// Water, slime and lava each thin as they're sheared by their
// Carreau-Yasuda law: water hardly at all, slime a gel that gives way to
// what strikes it hard, lava a thousand times thicker again.  The same law
// slows the waves of each body (gl_liquidsim.c) and holds back what moves
// in it: the client's ragdolls, nails and shells, and the server's thrown
// things (sv_phys.c), so a grenade plunges into water and sinks, and lava
// holds a gib at its surface.

#include "quakedef.h"

const liquidflow_t	liquidflows[LIQUID_KINDS] =
{
	{0.001,	0.001,	1,		2,	1,		1000},	// water
	{10,	0.01,	1,		2,	0.3,	1100},	// slime
	{1000,	100,	0.05,	2,	0.6,	2600},	// lava
};

double LiquidViscosity (const liquidflow_t *f, double shear)
{
	return f->thin + (f->rest - f->thin) * pow (1 + pow (f->corner * shear, f->a), (f->n - 1) / f->a);
}

/*
===============
LiquidHold

What a liquid (by its contents) does to something in it size units
across (taken as a ball as big), density kg a cubic metre, moving speed
units a second and turning turn radians a second: what's left of its
weight (below 0, the liquid lifts it), and how much of its motion and of
its turning the liquid takes a second.  How thick the liquid is comes
from the same law that slows its waves, at the rate the thing shears it:
so slime grips what's slow and gives way to what's fast, lava stops what
falls on it where it lands, and water lets anything through, slowing it
only for the liquid it pushes aside.  False where there's no liquid.
===============
*/
#define	HOLD_FORM	0.8		// how much a thing's breadth holds it back, pushing through (its drag coefficient)
#define	HOLD_LEAST	1.5		// a second: the waves it makes, and all that isn't worked out

qboolean LiquidHold (int contents, float size, float density, float speed, float turn, liquidhold_t *h)
{
	const liquidflow_t	*f;
	double				d, v, mu, ratio;

	if (contents == CONTENTS_WATER || (contents <= CONTENTS_CURRENT_0 && contents >= CONTENTS_CURRENT_DOWN))
		f = &liquidflows[0];
	else if (contents == CONTENTS_SLIME)
		f = &liquidflows[1];
	else if (contents == CONTENTS_LAVA)
		f = &liquidflows[2];
	else
		return false;
	d = fmax (size, 0.25) * LIQUID_METRES;
	v = speed * LIQUID_METRES;
	ratio = f->density / density;
	mu = LiquidViscosity (f, v / d + turn);
	h->gravity = 1 - ratio;
	// Stokes' drag on a ball (3 pi mu d v) over its mass, and the drag of
	// the liquid it pushes out of its way (half rho v squared over its
	// section, by how much its breadth holds it back)
	h->drag = HOLD_LEAST + 18 * mu / (density * d * d) + 0.75 * HOLD_FORM * ratio * v / d;
	// and turning: Stokes' torque on a ball (pi mu d cubed w) over its
	// moment, and the liquid it churns
	h->spin = HOLD_LEAST + 60 * mu / (density * d * d) + 0.25 * ratio * turn;
	h->reynolds = f->density * v * d / mu;
	h->viscosity = mu;
	return true;
}
