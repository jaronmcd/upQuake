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
// liquid.h -- each liquid's own law, for whatever moves in it (liquid.c)

#define	LIQUID_METRES	0.0254		// in a unit, for the liquids' own laws
#define	LIQUID_KINDS	3			// water, slime, lava

typedef struct
{
	float	rest, thin;		// Pa s: still, and sheared as hard as it goes
	float	corner;			// s: past its inverse in shear rate it thins
	float	a, n;			// how sharply it turns to thinning; how far (1: not at all)
	float	density;		// kg a cubic metre
} liquidflow_t;

extern const liquidflow_t	liquidflows[LIQUID_KINDS];

// what a liquid does to what's in it
typedef struct
{
	float	gravity;		// what's left of its weight (below 0: lifted)
	float	drag, spin;		// how much of its motion and its turning the liquid takes, a second
	float	reynolds;		// how far its own way the liquid goes, against its thickness
	float	viscosity;		// how thick it is, sheared so, in Pa s
} liquidhold_t;

double		LiquidViscosity (const liquidflow_t *f, double shear);
qboolean	LiquidHold (int contents, float size, float density, float speed, float turn, liquidhold_t *h);
