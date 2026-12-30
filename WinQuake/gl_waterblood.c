/*
Copyright (C) 1996-1997 Id Software, Inc.
Copyright (C) 2026 the upQuake developers
Modified by the upQuake developers on 2026-12-29.
Modified 2026-12-17 and 2026-12-20 for current transport.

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
// gl_waterblood.c -- blood in the water
//
// Blood let into water or slime clouds it, spreads through it and fades,
// and every piece of a body lying in it clouds the water round it red for
// as long as it lies there.  At map load the water and slime are cut into
// cells, WATERBLOOD_CELL units on a side; a cell holds water if its middle
// or one of eight points about it does, and two cells side by side are
// joined if the way between them stays in the same liquid, so water either
// side of a wall stays apart.  Joined cells make a body of water, and no
// body holds more than WATERBLOOD_MOSTBODY: new blood thins what's there,
// so a pool a long fight has filled still shows each new hit.
//
// Amounts are in health points of blood.  It comes from:
//  - wounds: Quake's blood particles let into water or slime (SpawnBlood
//    throws twice the damage of them), half their count each, coming out
//    over a second and a half;
//  - a body bursting in it (the gib sound), all round where it burst,
//    billowing out over three seconds;
//  - the pieces of a body (gibs, heads): each carries blood of its own and
//    sheds it while in the liquid, a share a second and a share a unit it
//    moves, so one thrown through water trails it and one lying still
//    clouds round it, thinning as it runs out;
//  - the bodies lying in it: a corpse's parts (gl_ragdoll.c), or the
//    corpse itself where there's no rag doll.  Slime eats a body, and it
//    leaks hard, in a plume rising off it, gushing as each joint gives.
// And whatever lies in it, a piece or a body, never runs dry: it seeps a
// little for as long as it's in the liquid, so the water round it stays red.
// No blood outlives what shed it: when a gib is removed, a piece of a body
// cut up goes, or a body's cleared away (a rag doll's time is up, a corpse
// is removed or the body left for a player is taken for another), the
// blood round it that's nearer it than anything else that bleeds there
// goes in about a second and a half (Forget).  A piece a rag
// doll is drawn for (a head) doesn't bleed; the rag doll does.
// What bleeds in it freshly (killed, gone in or hit there; all the while
// slime eats it) also gives off wisps (gl_liquidfx.c's clouds) that drift
// out from it at its own height, drawn in among it, so it's seen lying in
// its cloud and not under it: the field's cells are bigger than an arm or
// a head.  They thin out over a few seconds, leaving the seeping.
//
// The field steps WATERBLOOD_STEP at a time: each cell gives its neighbours
// a share of what it has more than they do, and everything fades.  Blood is
// a little heavier than water: in water it settles slowly and spreads up
// and down a quarter as fast as along, so it lies in a layer about 25 units
// deep round what bleeds on the bottom, rather than filling the water over
// it.  It goes to the GPU as a 3D texture, blood per cell, sent a brick at a time where
// it changed, and the liquid shader and the view from inside step through
// it along each view ray (LIQUID_BLOOD, gl_shader.c): what's seen through
// it goes dark and red, and the blood's own colour, as lit there, comes up
// over it.  Water and slime only: nothing in lava has anything left.

#include <SDL.h>

#include "quakedef.h"

#undef	min
#undef	max
#define	min(a,b)	((a) < (b) ? (a) : (b))
#define	max(a,b)	((a) > (b) ? (a) : (b))

cvar_t	r_waterblood = {"r_waterblood", "1", true};		// how thick blood looks in water and slime (0: none)

#define	WATERBLOOD_CELL			16
#define	WATERBLOOD_MOST			(1 << 22)	// cells in the field, doubling their size past it
#define	WATERBLOOD_BRICK		16			// cells along a side of what's sent at once
#define	WATERBLOOD_STEP			(1.0f / 15)	// a step of spreading, a little more often than the eye follows
#define	WATERBLOOD_SPREAD		150			// how fast blood spreads through still water, square units a second
#define	WATERBLOOD_FADE			8			// seconds for blood to fade to a third of itself
#define	WATERBLOOD_SINK			3			// how fast blood settles through still water, units a second
#define	WATERBLOOD_UPDOWN		0.25f		// and how much slower than along it, it spreads up and down through it
#define	WATERBLOOD_MOSTBODY		2000		// the most one body of water holds
#define	WATERBLOOD_LEAST		0.003f		// less than this in a cell is gone: past seeing
#define	WATERBLOOD_MOSTSPREADING	12288	// the most cells spreading at once; past it the thinnest fade instead
#define	WATERBLOOD_SATURATION	1.2f		// a cell holding this much, seen across, hides most of what's behind it
#define	WATERBLOOD_BURSTREACH	28			// how far round a body bursting its blood goes at once
#define	WATERBLOOD_MOSTWOUND	100			// what one wound sheds at most: a whole player's health
#define	WATERBLOOD_BODY			120			// what a body bursting sheds at once
#define	WATERBLOOD_GIB			60			// what a piece of a body carries
#define	WATERBLOOD_HEAD			80			// and a head
#define	WATERBLOOD_PIECEBLEED	0.25f		// the share of what a piece has left it sheds a second in the liquid
#define	WATERBLOOD_ENTRY_TIME	1.5f		// seconds to reach the full seep rate after going in
#define	WATERBLOOD_LEASTPIECE	0.5f		// a piece with less has run out
#define	WATERBLOOD_SEEP			0.5f		// what a piece in the liquid seeps a second however long it's lain there
#define	WATERBLOOD_BODYSEEP		1.5f		// and a whole body
#define	WATERBLOOD_EATEN		(WATERBLOOD_BODY * 7)	// what a body slime is eating leaks a second
#define	WATERBLOOD_PARTING		(WATERBLOOD_BODY * 10)	// and gushes as a joint gives
#define	WATERBLOOD_BURSTS		16			// bodies burst lately, remembered for the pieces that fly from them
#define	WATERBLOOD_RELEASES		256			// blood still coming out where it was shed
#define	WATERBLOOD_WOUNDTIME	1.5f		// seconds a wound's blood takes to come out
#define	WATERBLOOD_BURSTTIME	3			// and a burst body's, at the edge of it (a third of that where it burst)
#define	WATERBLOOD_GRAIN		32			// texels along a side of the grain, which tiles
#define	WATERBLOOD_WISPS		6			// wisps curling off a body freshly bleeding in the liquid, a second
#define	WATERBLOOD_WISPTIME		2.5f		// falling to a third in this many seconds from its death, its going in or a hit, and none past four times it
#define	WATERBLOOD_PIECEWISPS	3			// and off a fresh piece, a second, fewer as it runs out
#define	WATERBLOOD_SHADE		0.55f		// how much of the light the blood sends back, of its colour
#define	WATERBLOOD_FORGETREACH	96			// how far round a piece or body that's gone its blood goes with it
#define	WATERBLOOD_MOSTGONE		16			// points of one thing gone it's forgotten round (a rag doll's parts)
#define	WATERBLOOD_FORGETSTEPS	22			// steps it takes going, about a second and a half
#define	WATERBLOOD_FORGETTIME	0.35f		// falling to a third in this many seconds as it goes
#define	WATERBLOOD_BLEEDERS		4096		// the places things bled from lately
#define	WATERBLOOD_LATELY		0.3f		// and how lately, in seconds

static PFNGLTEXIMAGE3DPROC		qglTexImage3D;
static PFNGLTEXSUBIMAGE3DPROC	qglTexSubImage3D;
static qboolean		wb_ok;			// the GL can hold it
static int			wb_most3d;		// the largest 3D texture it can

// the field: its least corner, its cells' size, how many along x, y, z
static vec3_t	wb_origin;
static float	wb_cell;
static int		wb_size[3];
static float	wb_scale;		// blood per cell to blood per WATERBLOOD_CELL cube, which the shader takes

// the cells that hold water: a point in each that is water, its liquid,
// its place in the field, which of its six sides join a neighbour, and its
// body; and each field cell's water cell, -1 for none
static int			wb_numcells;
static vec3_t		*wb_pos;
static signed char	*wb_contents;
static int			*wb_grid;
static byte			*wb_links;
static int			*wb_body;
static int			*wb_cellat;
static int			wb_numbodies;
static float		*wb_bodytotal;

// the blood in them, and which hold any
static float	*wb_amount;
static float	*wb_change;
static int		*wb_active;
static byte		*wb_isactive;
static byte		*wb_going;		// steps left of going with the piece that shed it, 0 for none
static int		wb_numactive;
static float	wb_leastspreading = WATERBLOOD_LEAST;
static float	wb_unstepped;
static double	wb_lasttime = -1;

// what's sent: the bricks that changed, and the texture
static int		wb_bricks[3];
static byte		*wb_brickdirty;
static int		*wb_dirty;
static int		wb_numdirty;
static float	*wb_upload;
static GLuint	wb_tex;
static qboolean	wb_texmade;		// made for this field
static GLuint	wb_grain;		// the blood's grain, which the shader drifts through it
static qboolean	wb_shown;		// last frame's: blood is shown

// the pieces of bodies, by entity: the model that made it one, where it
// was, and the blood it has left
typedef struct
{
	model_t	*model;
	vec3_t	last;
	float	left;
	float	wettime;
	qboolean	hidden;		// a rag doll's drawn for it, which bleeds instead
} wbpiece_t;

static wbpiece_t	wb_pieces[MAX_EDICTS];

// where things bled from lately, and what each was: a piece's or a
// corpse's entity, or a rag doll's or a piece of one cut up (past
// MAX_EDICTS, gl_ragdoll.c)
typedef struct
{
	vec3_t	at;
	double	time;
	int		piece;
} wbbleeder_t;

static wbbleeder_t	wb_bleeders[WATERBLOOD_BLEEDERS];
static int			wb_nextbleeder;

static void Bled (vec3_t p, int piece)
{
	wbbleeder_t	*b;

	b = &wb_bleeders[wb_nextbleeder];
	wb_nextbleeder = (wb_nextbleeder + 1) % WATERBLOOD_BLEEDERS;
	VectorCopy (p, b->at);
	b->time = cl.time;
	b->piece = piece;
}

// bodies burst lately: their pieces come away fresh, carrying blood
typedef struct
{
	vec3_t	org;
	double	time;
} wbburst_t;

static wbburst_t	wb_bursts[WATERBLOOD_BURSTS];
static int			wb_nextburst;

static qboolean BloodContents (int contents)
{
	return contents == CONTENTS_WATER || contents == CONTENTS_SLIME
		|| (contents <= CONTENTS_CURRENT_0 && contents >= CONTENTS_CURRENT_DOWN);
}

static int ContentsAt (vec3_t p)
{
	return Mod_PointInLeaf (p, cl.worldmodel)->contents;
}

// Submerged pieces leave a time-based seep from Pieces or Rag_Liquids.
qboolean R_WaterBloodTakesTrail (vec3_t end)
{
	return ENHANCED (r_liquids) && cl.worldmodel && BloodContents (ContentsAt (end));
}

// the way from a to b stays in this liquid, looked at every quarter
static qboolean LineIn (vec3_t a, vec3_t b, int contents)
{
	vec3_t	p;
	int		i, j;

	for (i=1 ; i<=4 ; i++)
	{
		for (j=0 ; j<3 ; j++)
			p[j] = a[j] + (b[j] - a[j]) * i * 0.25f;
		if (R_LiquidMedium (ContentsAt (p)) != R_LiquidMedium (contents))
			return false;
	}
	return true;
}

static qboolean Shown (void)
{
	return wb_numcells && wb_ok && ENHANCED (r_liquids) && ENHANCED (r_blood) > 0 && ENHANCED (r_waterblood) > 0;
}

/*
===============
FreeField
===============
*/
static void FreeField (void)
{
	free (wb_pos);
	free (wb_contents);
	free (wb_grid);
	free (wb_links);
	free (wb_body);
	free (wb_cellat);
	free (wb_bodytotal);
	free (wb_amount);
	free (wb_change);
	free (wb_active);
	free (wb_isactive);
	free (wb_going);
	free (wb_brickdirty);
	free (wb_dirty);
	free (wb_upload);
	wb_pos = NULL;
	wb_contents = NULL;
	wb_grid = wb_body = wb_cellat = wb_active = wb_dirty = NULL;
	wb_links = wb_isactive = wb_going = wb_brickdirty = NULL;
	wb_bodytotal = wb_amount = wb_change = wb_upload = NULL;
	wb_numcells = wb_numbodies = wb_numactive = wb_numdirty = 0;
	wb_size[0] = wb_size[1] = wb_size[2] = 0;
	wb_leastspreading = WATERBLOOD_LEAST;
	wb_unstepped = 0;
	wb_texmade = false;
}

static int Root (int *parent, int c)
{
	while (parent[c] != c)
		c = parent[c] = parent[parent[c]];
	return c;
}

// the field cell next to g on side s (x-, x+, y-, y+, z-, z+), -1 off the field
static int Beside (int g, int s)
{
	int		c[3], axis = s >> 1;

	c[0] = g % wb_size[0];
	c[1] = (g / wb_size[0]) % wb_size[1];
	c[2] = g / (wb_size[0] * wb_size[1]);
	c[axis] += s & 1 ? 1 : -1;
	if (c[axis] < 0 || c[axis] >= wb_size[axis])
		return -1;
	return c[0] + wb_size[0] * (c[1] + wb_size[1] * c[2]);
}

/*
===============
BuildField

The cells that hold water or slime, how they're joined, and the bodies
the joins make
===============
*/
static void BuildField (void)
{
	model_t	*m = cl.worldmodel;
	mleaf_t	*leaf;
	vec3_t	mins, maxs, p, q;
	byte	*maybe;
	int		*parent;
	int		i, j, s, x, y, z, g, n, c, o, lo[3], hi[3], contents, start = SDL_GetTicks ();

	FreeField ();
	if (!wb_ok || !m)
		return;

	mins[0] = mins[1] = mins[2] = 999999;
	maxs[0] = maxs[1] = maxs[2] = -999999;
	n = 0;
	for (i=1, leaf=m->leafs+1 ; i<=m->numleafs ; i++, leaf++)
		if (BloodContents (leaf->contents))
		{
			for (j=0 ; j<3 ; j++)
			{
				mins[j] = fminf (mins[j], leaf->minmaxs[j]);
				maxs[j] = fmaxf (maxs[j], leaf->minmaxs[3+j]);
			}
			n++;
		}
	if (!n)
		return;

	// with an empty cell all round, so blood falls to none at its edges
	wb_cell = WATERBLOOD_CELL;
	for ( ; ; )
	{
		for (j=0 ; j<3 ; j++)
		{
			wb_origin[j] = floorf (mins[j] / wb_cell) * wb_cell - wb_cell;
			wb_size[j] = (int)floorf ((maxs[j] - wb_origin[j]) / wb_cell) + 2;
		}
		if ((double)wb_size[0] * wb_size[1] * wb_size[2] <= WATERBLOOD_MOST
			&& wb_size[0] <= wb_most3d && wb_size[1] <= wb_most3d && wb_size[2] <= wb_most3d)
			break;
		wb_cell *= 2;
	}
	wb_scale = WATERBLOOD_CELL * WATERBLOOD_CELL * WATERBLOOD_CELL / (wb_cell * wb_cell * wb_cell);
	n = wb_size[0] * wb_size[1] * wb_size[2];

	// only the cells some liquid leaf reaches into need looking at
	maybe = calloc (n, 1);
	wb_cellat = malloc (n * sizeof(int));
	if (!maybe || !wb_cellat)
	{
		free (maybe);
		FreeField ();
		return;
	}
	for (i=1, leaf=m->leafs+1 ; i<=m->numleafs ; i++, leaf++)
		if (BloodContents (leaf->contents))
		{
			for (j=0 ; j<3 ; j++)
			{
				lo[j] = max (0, (int)floorf ((leaf->minmaxs[j] - wb_origin[j]) / wb_cell));
				hi[j] = min (wb_size[j] - 1, (int)floorf ((leaf->minmaxs[3+j] - wb_origin[j]) / wb_cell));
			}
			for (z=lo[2] ; z<=hi[2] ; z++)
				for (y=lo[1] ; y<=hi[1] ; y++)
					for (x=lo[0] ; x<=hi[0] ; x++)
						maybe[x + wb_size[0] * (y + wb_size[1] * z)] = 1;
		}

	j = 0;
	for (g=0 ; g<n ; g++)
		j += maybe[g];
	wb_pos = malloc (j * sizeof(vec3_t));
	wb_contents = malloc (j);
	wb_grid = malloc (j * sizeof(int));
	if (!wb_pos || !wb_contents || !wb_grid)
	{
		free (maybe);
		FreeField ();
		return;
	}
	for (g=0 ; g<n ; g++)
	{
		wb_cellat[g] = -1;
		if (!maybe[g])
			continue;
		x = g % wb_size[0];
		y = (g / wb_size[0]) % wb_size[1];
		z = g / (wb_size[0] * wb_size[1]);
		p[0] = wb_origin[0] + (x + 0.5f) * wb_cell;
		p[1] = wb_origin[1] + (y + 0.5f) * wb_cell;
		p[2] = wb_origin[2] + (z + 0.5f) * wb_cell;
		contents = ContentsAt (p);
		if (!BloodContents (contents))
		{
			for (i=0 ; i<8 ; i++)
			{
				q[0] = p[0] + (i & 1 ? 0.25f : -0.25f) * wb_cell;
				q[1] = p[1] + (i & 2 ? 0.25f : -0.25f) * wb_cell;
				q[2] = p[2] + (i & 4 ? 0.25f : -0.25f) * wb_cell;
				contents = ContentsAt (q);
				if (BloodContents (contents))
				{
					VectorCopy (q, p);
					break;
				}
			}
			if (i == 8)
				continue;
		}
		VectorCopy (p, wb_pos[wb_numcells]);
		wb_contents[wb_numcells] = contents;
		wb_grid[wb_numcells] = g;
		wb_cellat[g] = wb_numcells++;
	}
	free (maybe);
	if (!wb_numcells)
	{
		FreeField ();
		return;
	}

	// joined where the way between stays in the same liquid, and the
	// bodies they make
	wb_links = calloc (wb_numcells, 1);
	wb_body = malloc (wb_numcells * sizeof(int));
	parent = malloc (wb_numcells * sizeof(int));
	if (!wb_links || !wb_body || !parent)
	{
		free (parent);
		FreeField ();
		return;
	}
	for (c=0 ; c<wb_numcells ; c++)
		parent[c] = c;
	for (c=0 ; c<wb_numcells ; c++)
		for (s=1 ; s<6 ; s+=2)		// each pair once, from its lower side
		{
			g = Beside (wb_grid[c], s);
			if (g < 0 || (o = wb_cellat[g]) < 0 || R_LiquidMedium (wb_contents[o]) != R_LiquidMedium (wb_contents[c])
				|| !LineIn (wb_pos[c], wb_pos[o], wb_contents[c]))
				continue;
			wb_links[c] |= 1 << s;
			wb_links[o] |= 1 << (s - 1);
			parent[Root (parent, c)] = Root (parent, o);
		}
	wb_numbodies = 0;
	for (c=0 ; c<wb_numcells ; c++)
		wb_body[c] = -1;
	for (c=0 ; c<wb_numcells ; c++)
	{
		o = Root (parent, c);
		if (wb_body[o] < 0)
			wb_body[o] = wb_numbodies++;
		wb_body[c] = wb_body[o];
	}
	free (parent);

	for (j=0 ; j<3 ; j++)
		wb_bricks[j] = (wb_size[j] + WATERBLOOD_BRICK - 1) / WATERBLOOD_BRICK;
	n = wb_bricks[0] * wb_bricks[1] * wb_bricks[2];
	wb_bodytotal = calloc (wb_numbodies, sizeof(float));
	wb_amount = calloc (wb_numcells, sizeof(float));
	wb_change = calloc (wb_numcells, sizeof(float));
	wb_active = malloc (wb_numcells * sizeof(int));
	wb_isactive = calloc (wb_numcells, 1);
	wb_going = calloc (wb_numcells, 1);
	wb_brickdirty = calloc (n, 1);
	wb_dirty = malloc (n * sizeof(int));
	wb_upload = malloc (WATERBLOOD_BRICK * WATERBLOOD_BRICK * WATERBLOOD_BRICK * sizeof(float));
	if (!wb_bodytotal || !wb_amount || !wb_change || !wb_active || !wb_isactive || !wb_going || !wb_brickdirty || !wb_dirty || !wb_upload)
	{
		FreeField ();
		return;
	}

	Con_DPrintf ("Blood in the water: %i cells of %i units in %i bodies, of %i x %i x %i, %i ms\n",
		wb_numcells, (int)wb_cell, wb_numbodies, wb_size[0], wb_size[1], wb_size[2], SDL_GetTicks () - start);
}

/*
=============================================================================

THE FIELD

=============================================================================
*/

static void Dirty (int c)
{
	int		g, b;

	g = wb_grid[c];
	b = (g % wb_size[0]) / WATERBLOOD_BRICK + wb_bricks[0] * (((g / wb_size[0]) % wb_size[1]) / WATERBLOOD_BRICK
		+ wb_bricks[1] * ((g / (wb_size[0] * wb_size[1])) / WATERBLOOD_BRICK));
	if (wb_brickdirty[b])
		return;
	wb_brickdirty[b] = 1;
	wb_dirty[wb_numdirty++] = b;
}

static void Activate (int c)
{
	if (wb_isactive[c])
		return;
	wb_isactive[c] = 1;
	wb_active[wb_numactive++] = c;
}

// the water cell a point is in: its own, or the nearest beside it it can
// reach through the liquid; -1 if none
static int CellFor (vec3_t p, int contents)
{
	int		g, j, s, c, best = -1;
	float	d, nearest = 1e9;
	vec3_t	v;

	for (j=0 ; j<3 ; j++)
		if (p[j] < wb_origin[j] || p[j] >= wb_origin[j] + wb_size[j] * wb_cell)
			return -1;
	g = (int)((p[0] - wb_origin[0]) / wb_cell) + wb_size[0] * ((int)((p[1] - wb_origin[1]) / wb_cell)
		+ wb_size[1] * (int)((p[2] - wb_origin[2]) / wb_cell));
	c = wb_cellat[g];
	if (c >= 0 && R_LiquidMedium (wb_contents[c]) == R_LiquidMedium (contents))
		return c;
	for (s=0 ; s<6 ; s++)
	{
		j = Beside (g, s);
		if (j < 0 || (c = wb_cellat[j]) < 0 || R_LiquidMedium (wb_contents[c]) != R_LiquidMedium (contents))
			continue;
		VectorSubtract (wb_pos[c], p, v);
		d = DotProduct (v, v);
		if (d < nearest && LineIn (p, wb_pos[c], contents))
		{
			nearest = d;
			best = c;
		}
	}
	return best;
}

// Use the existing water connectivity even when blood is turned off.
// A missing link can be a wall between two otherwise wet cells.
static int FlowNeighbour (int cell, int side)
{
	int stride = side < 2 ? 1 : wb_size[0];
	if (!(wb_links[cell] & (1 << side)))
		return -1;
	return wb_cellat[wb_grid[cell] + ((side & 1) ? stride : -stride)];
}

// How close is the bank? Look up to four columns along the flow.
// At a corner, prefer the side with a clear route past the obstruction.
static float BankNear (int cell, int side, float *turn)
{
	int i, lateral = side < 2 ? 2 : 0;
	*turn = 0;
	for (i = 0; i < 4; i++)
	{
		int next = FlowNeighbour (cell, side);
		if (next < 0)
		{
			int a = FlowNeighbour (cell, lateral);
			int b = FlowNeighbour (cell, lateral + 1);
			*turn = (b >= 0 && FlowNeighbour (b, side) >= 0)
				- (a >= 0 && FlowNeighbour (a, side) >= 0);
			return 1 - 0.25f * i;
		}
		cell = next;
	}
	return 0;
}

static void StopAtBank (int cell, vec3_t flow)
{
	int axis;
	for (axis = 0; axis < 2; axis++)
		if (!(wb_links[cell] & (1 << (2 * axis + (flow[axis] > 0)))))
			flow[axis] = 0;
}

static void CellFlow (int cell, vec3_t flow)
{
	float base[2] = {flow[0], flow[1]};
	int axis;

	flow[0] = flow[1] = 0;
	for (axis = 0; axis < 2; axis++)
	{
		float ahead, behind, bend, edge, carry;
		int side;
		if (!base[axis])
			continue;
		side = 2 * axis + (base[axis] > 0);
		ahead = BankNear (cell, side, &bend);
		behind = BankNear (cell, side ^ 1, &edge);
		// The lee is quiet against a long wall. At a free edge, part
		// of the stream curls back before joining the main flow.
		carry = (1 - ahead) * (1 - 0.9f * behind);
		if (edge && behind == 0.75f)
			carry = -0.18f * (1 - ahead);
		flow[axis] += base[axis] * carry;
		flow[1-axis] += fabsf (base[axis]) * (0.65f * ahead * bend
			+ edge * behind * (behind > 0.75f ? 0.35f : -0.35f));
	}
	StopAtBank (cell, flow);
}

// Blend only through connected faces. Keep vertical currents unchanged.
void R_LocalCurrent (vec3_t pos, int contents, qboolean ambient, vec3_t flow)
{
	vec3_t base, other;
	int c, axis;

	if (ambient)
		R_WaterCurrent (contents, flow);
	else if (!R_MapCurrent (contents, flow))
		return;
	if (!wb_numcells || (!flow[0] && !flow[1]))
		return;
	c = CellFor (pos, contents);
	if (c < 0)
		return;
	VectorCopy (flow, base);
	CellFlow (c, flow);
	for (axis = 0; axis < 2; axis++)
	{
		float offset = (pos[axis] - wb_pos[c][axis]) / wb_cell;
		int next = FlowNeighbour (c, 2 * axis + (offset > 0));
		if (next < 0 || !offset)
			continue;
		VectorCopy (base, other);
		CellFlow (next, other);
		VectorSubtract (other, flow, other);
		VectorMA (flow, fminf (0.5f, fabsf (offset)), other, flow);
	}
	StopAtBank (c, flow);
}

// Move existing blood outward one connected cell. Accumulate transfers
// before applying them so a pulse cannot move the same blood twice.
void R_WaterBloodBlast (vec3_t org, float energy)
{
	int i, c, o, side, axis, source, before = wb_numactive;
	float reach = energy > 2 ? 144 : 96 * cbrtf (energy);
	vec3_t d;

	if (!before || !Shown () || !cl.worldmodel)
		return;
	source = CellFor (org, CONTENTS_WATER);
	if (source < 0)
		return;
	for (i=0 ; i<before ; i++)
	{
		float distance, amount, sum = 0;
		c = wb_active[i];
		if (wb_body[c] != wb_body[source])
			continue;
		VectorSubtract (wb_pos[c], org, d);
		distance = Length (d);
		if (distance >= reach || !LineIn (org, wb_pos[c], CONTENTS_WATER))
			continue;
		for (axis=0 ; axis<3 ; axis++)
			if (wb_links[c] & (1 << (axis*2 + (d[axis] > 0))))
				sum += fabsf (d[axis]);
		amount = wb_amount[c] * (1 - distance / reach) * (energy > 2 ? 0.65f : 0.45f * fminf (1, sqrtf (energy)));
		for (side=0 ; side<6 ; side++)
		{
			float flow;
			axis = side / 2;
			if (!(wb_links[c] & (1 << side)))
				continue;
			if (sum > 0 && (side & 1) != (d[axis] > 0))
				continue;
			flow = sum > 0 ? amount * fabsf (d[axis]) / sum : amount / 6;
			if (flow <= 0)
				continue;
			o = wb_cellat[Beside (wb_grid[c], side)];
			wb_change[c] -= flow;
			wb_change[o] += flow;
			Activate (o);
		}
	}
	for (i=0 ; i<wb_numactive ; i++)
	{
		c = wb_active[i];
		if (!wb_change[c])
			continue;
		wb_amount[c] += wb_change[c];
		wb_change[c] = 0;
		Dirty (c);
	}
}

// How strongly the blood colors a particle at this point, from zero to one.
float R_WaterBloodDensity (vec3_t p)
{
	int c, contents;

	if (!wb_numactive || !cl.worldmodel || !Shown ())
		return 0;
	contents = ContentsAt (p);
	if (!BloodContents (contents) || (c = CellFor (p, contents)) < 0)
		return 0;
	return -expm1f (-wb_amount[c] * wb_scale * ENHANCED (r_waterblood) / WATERBLOOD_SATURATION);
}

/*
===============
Add

Blood shed at a point, half into the cell there and half into those joined
to it; false if it isn't in water or slime the field knows of
===============
*/
static qboolean Add (vec3_t p, float amount)
{
	float	thinned, each;
	int		c, b, s, i, n, links, g, contents;

	if (!(amount > 0))
		return false;
	contents = ContentsAt (p);
	if (!BloodContents (contents) || (c = CellFor (p, contents)) < 0)
		return false;
	if (amount > WATERBLOOD_MOSTBODY)
		amount = WATERBLOOD_MOSTBODY;

	// a body that's full thins out what it holds to make room
	b = wb_body[c];
	if (wb_bodytotal[b] + amount > WATERBLOOD_MOSTBODY)
	{
		thinned = (WATERBLOOD_MOSTBODY - amount) / wb_bodytotal[b];
		for (i=0 ; i<wb_numactive ; i++)
			if (wb_body[wb_active[i]] == b)
			{
				wb_amount[wb_active[i]] *= thinned;
				Dirty (wb_active[i]);
			}
		wb_bodytotal[b] = WATERBLOOD_MOSTBODY - amount;
	}
	wb_bodytotal[b] += amount;

	links = wb_links[c];
	n = 0;
	for (s=0 ; s<6 ; s++)
		n += (links >> s) & 1;
	each = n ? amount * 0.5f / n : 0;
	wb_amount[c] += n ? amount * 0.5f : amount;
	Activate (c);
	Dirty (c);
	for (s=0 ; s<6 ; s++)
		if (links & (1 << s))
		{
			g = wb_cellat[Beside (wb_grid[c], s)];
			wb_amount[g] += each;
			Activate (g);
			Dirty (g);
		}
	return true;
}

/*
===============
Prune

What's too thin to see goes; and past WATERBLOOD_MOSTSPREADING cells
holding blood, only what's at least the quarter octave that keeps to it
spreads
===============
*/
static void Prune (void)
{
	int		i, c, band, spreading, lowest, counts[64];

	memset (wb_bodytotal, 0, wb_numbodies * sizeof(float));
	for (i=wb_numactive-1 ; i>=0 ; i--)
	{
		c = wb_active[i];
		if (wb_amount[c] >= WATERBLOOD_LEAST)
		{
			wb_bodytotal[wb_body[c]] += wb_amount[c];
			continue;
		}
		wb_amount[c] = 0;
		wb_isactive[c] = 0;
		wb_going[c] = 0;
		Dirty (c);
		wb_active[i] = wb_active[--wb_numactive];
	}

	wb_leastspreading = WATERBLOOD_LEAST;
	if (wb_numactive <= WATERBLOOD_MOSTSPREADING)
		return;
	memset (counts, 0, sizeof(counts));
	for (i=0 ; i<wb_numactive ; i++)
	{
		band = (int)floorf (4 * log2f (wb_amount[wb_active[i]] / WATERBLOOD_LEAST));
		counts[band < 0 ? 0 : band > 63 ? 63 : band]++;
	}
	spreading = 0;
	lowest = 64;
	while (lowest > 1 && spreading + counts[lowest-1] <= WATERBLOOD_MOSTSPREADING)
		spreading += counts[--lowest];
	wb_leastspreading = WATERBLOOD_LEAST * powf (2, lowest / 4.0f);
}

/*
===============
Step

The blood spreads, each cell giving those joined to it a share of what it
has more than they do, and fades
===============
*/
static void Step (float seconds)
{
	float	rate, each, here, there, flow, kept, faded, gone;
	vec3_t	current;
	int		stride[3] = {1, wb_size[0], wb_size[0] * wb_size[1]};
	int		steps, go, i, before, c, o, s, links;

	if (!wb_numactive)
		return;
	rate = WATERBLOOD_SPREAD / (wb_cell * wb_cell);
	// a cell never gives away more than half of what it has in one go
	steps = (int)ceilf (rate * seconds * 6 / 0.45f);
	steps = steps < 1 ? 1 : steps > 64 ? 64 : steps;
	each = seconds / steps;
	for (go=0 ; go<steps ; go++)
	{
		before = wb_numactive;
		for (i=0 ; i<before ; i++)
		{
			c = wb_active[i];
			here = wb_amount[c];
			if (here < wb_leastspreading)
				continue;
			links = wb_links[c];
			for (s=0 ; s<6 ; s++)
			{
				if (!(links & (1 << s)))
					continue;
				o = wb_cellat[Beside (wb_grid[c], s)];
				there = wb_amount[o];
				if (there >= here)
					continue;		// each pair from its higher side only
				flow = rate * each * (here - there);
				// heavier than water, it lies in a layer and spreads along
				// it more than up and down
				if (s >= 4 && wb_contents[c] != CONTENTS_SLIME)
					flow *= WATERBLOOD_UPDOWN;
				wb_change[c] -= flow;
				wb_change[o] += flow;
				Activate (o);
			}
		}
		for (i=0 ; i<wb_numactive ; i++)
		{
			c = wb_active[i];
			wb_amount[c] += wb_change[c];
			wb_change[c] = 0;
		}
	}
	// Advect in the existing settling pass. Each link only transfers
	// to another connected water cell. The fixed step and 24-unit/s
	// current keep the total fraction well below one cell per step.
	before = wb_numactive;
	for (i=0 ; i<before ; i++)
	{
		c = wb_active[i];
		if (wb_contents[c] == CONTENTS_SLIME)
			continue;
		R_WaterCurrent (wb_contents[c], current);
		CellFlow (c, current);
		current[2] -= WATERBLOOD_SINK;
		VectorScale (current, seconds / wb_cell, current);
		for (s=0 ; s<3 ; s++)
		{
			int side = 2*s + (current[s] > 0);
			if (current[s] == 0 || !(wb_links[c] & (1 << side)))
				continue;
			// The link check already guarantees the neighbour exists.
			o = wb_cellat[wb_grid[c] + (current[s] > 0 ? stride[s] : -stride[s])];
			flow = wb_amount[c] * fabsf (current[s]);
			wb_change[c] -= flow;
			wb_change[o] += flow;
			Activate (o);
		}
	}
	for (i=0 ; i<wb_numactive ; i++)
	{
		c = wb_active[i];
		wb_amount[c] += wb_change[c];
		wb_change[c] = 0;
	}

	kept = expf (-seconds / WATERBLOOD_FADE);
	faded = kept * expf (-seconds * 3);		// what's stopped spreading goes in about a second
	gone = expf (-seconds / WATERBLOOD_FORGETTIME);
	for (i=0 ; i<wb_numactive ; i++)
	{
		c = wb_active[i];
		wb_amount[c] *= wb_amount[c] < wb_leastspreading ? faded : kept;
		if (wb_going[c])
		{
			wb_amount[c] *= gone;
			wb_going[c]--;
		}
		Dirty (c);
	}
	Prune ();
}

// blood still coming out where it was shed, so that a cloud billows out
// over a second or two rather than being there at once
typedef struct
{
	vec3_t	at;
	float	left, rate;
} wbrelease_t;

static wbrelease_t	wb_releases[WATERBLOOD_RELEASES];

// amount (after r_blood) let out at p over seconds; false if p isn't in
// water or slime the field holds
static qboolean Release (vec3_t p, float amount, float seconds)
{
	wbrelease_t	*r;
	int		i, contents;

	if (!(amount > 0))
		return false;
	contents = ContentsAt (p);
	if (!BloodContents (contents) || CellFor (p, contents) < 0)
		return false;
	for (i=0, r=wb_releases ; i<WATERBLOOD_RELEASES ; i++, r++)
		if (r->left <= 0)
			break;
	if (i == WATERBLOOD_RELEASES)
		return Add (p, amount);		// all at once, as there's no room to hold it back
	VectorCopy (p, r->at);
	r->left = amount;
	r->rate = amount / seconds;
	return true;
}

// what's coming out, over seconds
static void Releases (float seconds)
{
	wbrelease_t	*r;
	float	give;
	int		i;

	for (i=0, r=wb_releases ; i<WATERBLOOD_RELEASES ; i++, r++)
	{
		if (r->left <= 0)
			continue;
		give = min (r->left, r->rate * seconds);
		Add (r->at, give);
		r->left -= give;
		if (r->left < 1e-4f)
			r->left = 0;
	}
}

static void Clear (void)
{
	int		i;

	for (i=0 ; i<wb_numactive ; i++)
	{
		wb_amount[wb_active[i]] = 0;
		wb_isactive[wb_active[i]] = 0;
		wb_going[wb_active[i]] = 0;
		Dirty (wb_active[i]);
	}
	wb_numactive = 0;
	if (wb_numbodies)
		memset (wb_bodytotal, 0, wb_numbodies * sizeof(float));
	wb_leastspreading = WATERBLOOD_LEAST;
	wb_unstepped = 0;
	memset (wb_releases, 0, sizeof(wb_releases));
}

/*
===============
Upload

The bricks that changed, sent; the texture made the first time there's
blood to show
===============
*/
static void Upload (void)
{
	float	*dst;
	unsigned short	*zero;
	int		i, b, bx, by, bz, x, y, z, w, h, d, c, g;

	if (!wb_numdirty)
		return;
	if (!wb_texmade)
	{
		if (!wb_numactive)
		{	// nothing there yet, and nothing sent
			for (i=0 ; i<wb_numdirty ; i++)
				wb_brickdirty[wb_dirty[i]] = 0;
			wb_numdirty = 0;
			return;
		}
		zero = calloc ((size_t)wb_size[0] * wb_size[1] * wb_size[2], sizeof(unsigned short));
		if (!zero)
			return;
		if (!wb_tex)
			wb_tex = texture_extension_number++;		// GLQuake names its textures by counting
		glBindTexture (GL_TEXTURE_3D, wb_tex);
		glPixelStorei (GL_UNPACK_ALIGNMENT, 1);
		qglTexImage3D (GL_TEXTURE_3D, 0, GL_R16F, wb_size[0], wb_size[1], wb_size[2], 0, GL_RED, GL_HALF_FLOAT, zero);
		glPixelStorei (GL_UNPACK_ALIGNMENT, 4);
		glTexParameteri (GL_TEXTURE_3D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
		glTexParameteri (GL_TEXTURE_3D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
		glTexParameteri (GL_TEXTURE_3D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
		glTexParameteri (GL_TEXTURE_3D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
		glTexParameteri (GL_TEXTURE_3D, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
		free (zero);
		wb_texmade = true;
	}

	glBindTexture (GL_TEXTURE_3D, wb_tex);
	for (i=0 ; i<wb_numdirty ; i++)
	{
		b = wb_dirty[i];
		wb_brickdirty[b] = 0;
		bx = b % wb_bricks[0] * WATERBLOOD_BRICK;
		by = (b / wb_bricks[0]) % wb_bricks[1] * WATERBLOOD_BRICK;
		bz = b / (wb_bricks[0] * wb_bricks[1]) * WATERBLOOD_BRICK;
		w = min (WATERBLOOD_BRICK, wb_size[0] - bx);
		h = min (WATERBLOOD_BRICK, wb_size[1] - by);
		d = min (WATERBLOOD_BRICK, wb_size[2] - bz);
		dst = wb_upload;
		for (z=bz ; z<bz+d ; z++)
			for (y=by ; y<by+h ; y++)
				for (x=bx ; x<bx+w ; x++)
				{
					g = x + wb_size[0] * (y + wb_size[1] * z);
					c = wb_cellat[g];
					*dst++ = c < 0 ? 0 : wb_amount[c] * wb_scale;
				}
		qglTexSubImage3D (GL_TEXTURE_3D, 0, bx, by, bz, w, h, d, GL_RED, GL_FLOAT, wb_upload);
	}
	glBindTexture (GL_TEXTURE_3D, 0);
	wb_numdirty = 0;
}

/*
=============================================================================

WHERE IT COMES FROM

=============================================================================
*/

// how much blood there is, by r_blood
static float Amount (void)
{
	return Shown () ? ENHANCED (r_blood) : 0;
}

// now and then, rate times a second over seconds (more for more blood and
// thicker r_waterblood), a wisp of blood size across curls off what bleeds
// at p
static void Wisp (vec3_t p, float rate, float seconds, float size)
{
	if (rate > 0 && Amount () > 0 && (rand () & 0x7fff) < rate * seconds * Amount () * ENHANCED (r_waterblood) * 0x8000)
		R_LiquidBloodWisp (p, size);
}

// how many wisps a second a body gives off, age seconds after it began to
// bleed into the liquid: a cloud as it's killed, goes in or is hit there,
// thinning to none, while the seeping keeps the water round it red
static float BodyWisps (float age)
{
	if (age < 0)
		age = 0;
	if (age > WATERBLOOD_WISPTIME * 4)
		return 0;
	return WATERBLOOD_WISPS * expf (-age / WATERBLOOD_WISPTIME);
}

// Integrate the bleed rate as it ramps up during the first moments in water.
static float SeepTime (float *wettime, float seconds)
{
	float	ramp = min (seconds, WATERBLOOD_ENTRY_TIME - *wettime);
	float	time = seconds - ramp + ramp * (*wettime + 0.5f * ramp) / WATERBLOOD_ENTRY_TIME;

	*wettime += ramp;
	return time;
}

/*
===============
R_WaterBloodShed

Blood shed at a point, in health points before r_blood; false if it isn't
in water or slime, or blood in it isn't shown
===============
*/
qboolean R_WaterBloodShed (vec3_t p, float amount)
{
	return Add (p, amount * Amount ());
}

/*
===============
R_WaterBloodBurst

A body's blood all round where it burst, out along the faces and corners
of a cube about it as far as the liquid goes that way, coming out over a
second where it burst and three out there, so the cloud billows out
===============
*/
qboolean R_WaterBloodBurst (vec3_t org, float amount)
{
	vec3_t	points[15], way, p;
	float	reach;
	int		x, y, z, n = 0, i, contents;
	qboolean	added = false;

	amount *= Amount ();
	contents = ContentsAt (org);
	if (amount <= 0 || !BloodContents (contents))
		return false;
	VectorCopy (org, points[0]);	// a macro: n once a copy
	n = 1;
	for (z=-1 ; z<=1 ; z++)
		for (y=-1 ; y<=1 ; y++)
			for (x=-1 ; x<=1 ; x++)
			{
				i = abs (x) + abs (y) + abs (z);
				if (i != 1 && i != 3)
					continue;
				way[0] = x;
				way[1] = y;
				way[2] = z;
				VectorNormalize (way);
				for (reach=WATERBLOOD_BURSTREACH ; reach>WATERBLOOD_BURSTREACH*0.4f ; reach*=0.5f)
				{
					VectorMA (org, reach, way, p);
					if (LineIn (org, p, contents))
					{
						VectorCopy (p, points[n]);
						n++;
						break;
					}
				}
			}
	for (i=0 ; i<n ; i++)
		added |= Release (points[i], amount / n, i ? WATERBLOOD_BURSTTIME : WATERBLOOD_BURSTTIME / 3.0f);
	return added;
}

/*
===============
R_WaterBloodWound

Quake's blood particles, count of them, thrown at a point: SpawnBlood
throws twice the damage, so half that is shed where it's water or slime,
coming out over a second and a half
===============
*/
void R_WaterBloodWound (vec3_t org, int count)
{
	R_WaterBloodInjury (org, count * 0.5f);
}

void R_WaterBloodInjury (vec3_t org, float damage)
{
	Release (org, min (damage, WATERBLOOD_MOSTWOUND) * Amount (), WATERBLOOD_WOUNDTIME);
}

// Use the part of the player between their feet and torso that is in slime.
void R_WaterBloodSlime (vec3_t feet, vec3_t center, float damage)
{
	vec3_t low, high, midpoint;
	int i;

	if (damage <= 0 || Amount () <= 0 || !cl.worldmodel || ContentsAt (feet) != CONTENTS_SLIME)
		return;
	VectorCopy (feet, low);
	VectorCopy (center, high);
	if (ContentsAt (high) != CONTENTS_SLIME)
		for (i=0 ; i<5 ; i++)
		{
			VectorAdd (low, high, midpoint);
			VectorScale (midpoint, 0.5f, midpoint);
			if (ContentsAt (midpoint) == CONTENTS_SLIME)
			{
				VectorCopy (midpoint, low);
			}
			else
			{
				VectorCopy (midpoint, high);
			}
		}
	else
		VectorCopy (high, low);
	VectorAdd (feet, low, midpoint);
	VectorScale (midpoint, 0.5f, midpoint);
	R_WaterBloodInjury (midpoint, damage);
}

/*
===============
R_WaterBloodSound

A body bursting (its pieces thrown, with Quake's gib sounds): its blood all
round where it burst, and the pieces flying from it come away fresh
===============
*/
void R_WaterBloodSound (sfx_t *sfx, vec3_t org)
{
	wbburst_t	*b;

	if (!sfx || (strcmp (sfx->name, "player/udeath.wav") && strcmp (sfx->name, "player/gib.wav")
		&& strcmp (sfx->name, "zombie/z_gib.wav")))
		return;
	b = &wb_bursts[wb_nextburst];
	wb_nextburst = (wb_nextburst + 1) % WATERBLOOD_BURSTS;
	VectorCopy (org, b->org);
	b->time = cl.time;
	R_WaterBloodBurst (org, WATERBLOOD_BODY);
}

/*
===============
R_WaterBloodBody

A part of a body lying in a liquid (gl_ragdoll.c), at pos, under the
surface at top, share being its part of the body's, age seconds since it
began to bleed there (died, went in or was hit), piece which of the
bodies' pieces it is (R_WaterBloodGone): in water it seeps, with
wisps off it while it's fresh; in slime, which eats it, it leaks hard, in
a short column rising toward the surface, most of it at the body and
thinning higher up, which the slime carries on from there, and wisps come
off it all the while
===============
*/
void R_WaterBloodBody (vec3_t pos, float top, int contents, float share, float dt, float age, int piece, float *wettime)
{
	vec3_t	up;
	float	leak, along;
	int		i;

	if (!BloodContents (contents) || dt <= 0)
		return;
	Bled (pos, piece);
	if (contents != CONTENTS_SLIME)
	{
		dt = SeepTime (wettime, dt);
		Wisp (pos, BodyWisps (age) * share, dt, 5);
		R_WaterBloodShed (pos, WATERBLOOD_BODYSEEP * share * dt);
		return;
	}
	Wisp (pos, WATERBLOOD_WISPS * share, dt, 5);
	leak = WATERBLOOD_EATEN * share * dt;
	VectorCopy (pos, up);
	for (i=0 ; i<5 ; i++)
	{
		along = i / 5.0f;
		up[2] = pos[2] + max (top - pos[2], 0) * along;
		R_WaterBloodShed (up, leak * (1 - along * 0.6f) / 5);
	}
}

/*
===============
R_WaterBloodParting

A joint slime has eaten through gives: what the whole body leaks in a
second and a half, all at once where it gave
===============
*/
void R_WaterBloodParting (vec3_t pos)
{
	if (ContentsAt (pos) == CONTENTS_SLIME)
		R_WaterBloodBurst (pos, WATERBLOOD_PARTING);
}

/*
===============
BleedPiece

A piece seeps along the submerged portion of its path. The time spent
submerged controls the amount; the path samples place it in the liquid.
===============
*/
static void BleedPiece (wbpiece_t *piece, vec3_t to, float seconds)
{
	vec3_t	d, wet[16];
	float	seep[16], dt, total = 0, shed, each;
	int		steps, i, j, n = 0;

	VectorSubtract (to, piece->last, d);
	steps = (int)ceilf (Length (d) / 8);
	steps = steps < 1 ? 1 : steps > 16 ? 16 : steps;
	dt = seconds / steps;
	for (i=1 ; i<=steps ; i++)
	{
		for (j=0 ; j<3 ; j++)
			wet[n][j] = piece->last[j] + d[j] * i / steps;
		if (BloodContents (ContentsAt (wet[n])))
		{
			seep[n] = SeepTime (&piece->wettime, dt);
			total += seep[n];
			n++;
		}
		else
			piece->wettime = 0;
	}
	if (total <= 0)
		return;
	if (piece->left >= WATERBLOOD_LEASTPIECE)
		Wisp (wet[n-1], WATERBLOOD_PIECEWISPS * min (piece->left / WATERBLOOD_GIB, 1), total, 4);
	shed = piece->left * -expm1f (-WATERBLOOD_PIECEBLEED * total);
	for (i=0 ; i<n ; i++)
	{
		each = shed * seep[i] / total;
		if (R_WaterBloodShed (wet[i], each + WATERBLOOD_SEEP * seep[i]))
			piece->left -= each;
	}
}

// a piece that's new here: fresh from a body burst lately and near, or
// one that was there before it came in sight, which has shed what it had
static qboolean Fresh (vec3_t org)
{
	vec3_t	d;
	int		i;

	for (i=0 ; i<WATERBLOOD_BURSTS ; i++)
	{
		// cl.time can be put back a little after a message is read
		if (wb_bursts[i].time <= 0 || fabs (cl.time - wb_bursts[i].time) > 0.5)
			continue;
		VectorSubtract (org, wb_bursts[i].org, d);
		if (DotProduct (d, d) < 128 * 128)
			return true;
	}
	return false;
}

// whether a piece no longer sent is gone, not just out of sight: on a
// server of our own, if it's been removed or is no piece now; on another's,
// which sends what can be seen from about where the view is, if where it
// was can be
static qboolean Removed (int i, vec3_t last)
{
	edict_t	*e;
	model_t	*m;
	mleaf_t	*view, *leaf;
	byte	*pvs;
	int		n;

	if (sv.active)
	{
		if (i >= sv.num_edicts)
			return true;
		e = EDICT_NUM (i);
		if (e->free || e->v.modelindex <= 0 || e->v.modelindex >= MAX_MODELS)
			return true;
		m = sv.models[(int)e->v.modelindex];
		return !m || !(m->flags & (EF_GIB | EF_ZOMGIB));
	}
	view = Mod_PointInLeaf (r_refdef.vieworg, cl.worldmodel);
	leaf = Mod_PointInLeaf (last, cl.worldmodel);
	pvs = Mod_LeafPVS (view, cl.worldmodel);
	n = leaf - cl.worldmodel->leafs - 1;
	return n >= 0 && (pvs[n>>3] & (1 << (n&7)));
}

/*
===============
Forget

A piece or body is gone (a gib's entity, a piece of a body cut up, a rag
doll or a corpse), last at the numg points g, which bled as the ids from
first on, count of them; the blood round it goes with it, as far as
WATERBLOOD_FORGETREACH from its nearest point through the body of water
that point is in: what's nearer it than anything else that has bled
there lately, a body or another piece, which keeps what's round it.  It
goes in about a second and a half; what it trailed further off fades as
ever.
===============
*/
static void Forget (vec3_t *g, int numg, int first, int count)
{
	static vec3_t	others[WATERBLOOD_BLEEDERS];
	wbbleeder_t	*b;
	vec3_t		d;
	float		dist, best;
	int			i, j, k, c, near, contents, forgot = 0, numothers = 0;
	int			body[WATERBLOOD_MOSTGONE];

	if (numg > WATERBLOOD_MOSTGONE)
		numg = WATERBLOOD_MOSTGONE;
	if (numg <= 0)
		return;
	for (k=0 ; k<numg ; k++)
	{
		body[k] = -1;
		contents = ContentsAt (g[k]);
		if (BloodContents (contents) && (c = CellFor (g[k], contents)) >= 0)
			body[k] = wb_body[c];
	}

	// what else has bled lately near enough to keep any of it
	for (j=0, b=wb_bleeders ; j<WATERBLOOD_BLEEDERS ; j++, b++)
	{
		if ((b->piece >= first && b->piece < first + count) || b->time <= 0 || fabs (cl.time - b->time) > WATERBLOOD_LATELY)
			continue;
		for (k=0 ; k<numg ; k++)
		{
			VectorSubtract (b->at, g[k], d);
			if (DotProduct (d, d) < 4 * WATERBLOOD_FORGETREACH * WATERBLOOD_FORGETREACH)
				break;
		}
		if (k < numg)
			VectorCopy (b->at, others[numothers++]);
	}

	for (i=0 ; i<wb_numactive ; i++)
	{
		c = wb_active[i];
		near = -1;
		best = WATERBLOOD_FORGETREACH * WATERBLOOD_FORGETREACH;
		for (k=0 ; k<numg ; k++)
		{
			if (body[k] >= 0 && wb_body[c] != body[k])
				continue;
			VectorSubtract (wb_pos[c], g[k], d);
			dist = DotProduct (d, d);
			if (dist <= best)
			{
				best = dist;
				near = k;
			}
		}
		if (near < 0)
			continue;
		for (j=0 ; j<numothers ; j++)
		{
			VectorSubtract (wb_pos[c], others[j], d);
			if (DotProduct (d, d) < best)
				break;
		}
		if (j < numothers)
			continue;
		wb_going[c] = WATERBLOOD_FORGETSTEPS;
		forgot++;
	}
	if (forgot)
		Con_DPrintf ("blood in the water: %s gone at %.0f %.0f %.0f, %i cells of its blood going\n",
			numg > 1 ? "a body" : "a piece", g[0][0], g[0][1], g[0][2], forgot);
}

/*
===============
R_WaterBloodGone

A rag doll, or a piece of one cut up, that's gone (gl_ragdoll.c), its
parts last at the numpos points pos, bleeding as the ids from first on,
count of them: its blood goes with it
===============
*/
void R_WaterBloodGone (vec3_t *pos, int numpos, int first, int count)
{
	if (Shown ())
		Forget (pos, numpos, first, count);
}

/*
===============
Pieces

The pieces of bodies in sight (models that trail blood): each sheds what
it carries while it's in the liquid, and seeps for as long as it lies
there.  A respawning player's head is copied to a body where it lies, and
goes on bleeding there.  The blood of one that's gone goes with it.
===============
*/
static void Pieces (float seconds)
{
	entity_t	*ent;
	wbpiece_t	*pc, gone[32];
	int			i, j, numgone = 0, goneat[32];
	qboolean	handed[32];
	vec3_t		d;

	// only slots under cl.num_entities can hold a piece: it only grows in a
	// map, and the pieces are forgotten with it (R_WaterBloodNewMap)
	for (i=1 ; i<cl.num_entities ; i++)
	{
		pc = &wb_pieces[i];
		ent = &cl_entities[i];
		if (ent->model && ent->msgtime == cl.mtime[0] && (ent->model->flags & (EF_GIB | EF_ZOMGIB)))
			continue;
		if (pc->model && numgone < 32)
		{
			handed[numgone] = false;
			goneat[numgone] = i;
			gone[numgone++] = *pc;
		}
		pc->model = NULL;
	}

	for (i=1 ; i<cl.num_entities ; i++)
	{
		ent = &cl_entities[i];
		if (!ent->model || ent->msgtime != cl.mtime[0] || !(ent->model->flags & (EF_GIB | EF_ZOMGIB)))
			continue;
		pc = &wb_pieces[i];
		if (pc->model != ent->model)
		{
			pc->model = ent->model;
			VectorCopy (ent->origin, pc->last);
			pc->left = 0;
			pc->wettime = 0;
			for (j=0 ; j<numgone ; j++)
			{
				VectorSubtract (gone[j].last, ent->origin, d);
				if (!handed[j] && DotProduct (d, d) < 4)
				{
					pc->left = gone[j].left;
					pc->wettime = gone[j].wettime;
					handed[j] = true;
					break;
				}
			}
			if (j == numgone && Fresh (ent->origin))
				pc->left = strstr (ent->model->name, "/h_") ? WATERBLOOD_HEAD : WATERBLOOD_GIB;
		}
		pc->hidden = Rag_HidesEntity (i);
		if (!pc->hidden)
		{
			BleedPiece (pc, ent->origin, seconds);
			if (BloodContents (ContentsAt (ent->origin)))
				Bled (ent->origin, i);
		}
		VectorCopy (ent->origin, pc->last);
	}

	for (j=0 ; j<numgone ; j++)
		if (!handed[j] && !gone[j].hidden && Removed (goneat[j], gone[j].last))
			Forget (&gone[j].last, 1, goneat[j], 1);
}

/*
===============
Corpses

The bodies lying where there's no rag doll for them, on a server of our
own: a dead monster or player, or a body left for one that's come back,
seeping at points down its middle that are in the liquid.  One that's
gone takes its blood with it: removed, or no corpse now, unless it burst
(its head bleeds on) or a body was left for it where it lay; or a body
left for a player, taken for another, from where it lay before.
===============
*/
// each corpse's: when it last lay in the liquid, when it began to bleed
// there (went in, or a body left for a player was moved), where it was
// last frame, and where it bled from
static struct
{
	double	wet, since;
	vec3_t	at;
	vec3_t	bled[3];
	int		numbled;
} wb_corpses[MAX_EDICTS];

static model_t *EdictModel (edict_t *e)
{
	if (e->free || e->v.modelindex <= 0 || e->v.modelindex >= MAX_MODELS)
		return NULL;
	return sv.models[(int)e->v.modelindex];
}

static qboolean IsCorpse (edict_t *e)
{
	model_t	*m;

	m = EdictModel (e);
	if (!m || m->type != mod_alias || (m->flags & (EF_GIB | EF_ZOMGIB)))
		return false;
	return (((int)e->v.flags & (FL_MONSTER | FL_CLIENT)) && e->v.health <= 0)
		|| !strcmp (pr_strings + e->v.classname, "bodyque");
}

static void Corpses (float seconds)
{
	static int	gone[MAX_EDICTS], lying[MAX_EDICTS];
	edict_t	*e;
	model_t	*m;
	vec3_t	p[3], d;
	int		i, j, k, n, numgone = 0, numlying = 0;
	qboolean	moved;

	if (!sv.active || seconds <= 0)
		return;
	for (i=1 ; i<sv.num_edicts && i<MAX_EDICTS ; i++)
	{
		e = EDICT_NUM (i);
		if (!IsCorpse (e))
		{
			m = EdictModel (e);
			if (wb_corpses[i].numbled && !(m && (m->flags & (EF_GIB | EF_ZOMGIB))))
				gone[numgone++] = i;
			else
				wb_corpses[i].numbled = 0;
			continue;
		}
		lying[numlying++] = i;
		VectorSubtract (e->v.origin, wb_corpses[i].at, d);
		moved = Length (d) > 32;
		VectorCopy (e->v.origin, wb_corpses[i].at);
		if (moved && wb_corpses[i].numbled)
			Forget (wb_corpses[i].bled, wb_corpses[i].numbled, i, 1);		// the body it was there is gone
		if (moved || Rag_HidesEntity (i))
			wb_corpses[i].numbled = 0;
		if (Rag_HidesEntity (i))
			continue;		// its rag doll's parts seep instead
		n = 0;
		for (j=0 ; j<3 ; j++)
		{
			VectorCopy (e->v.origin, p[n]);
			p[n][2] += e->v.mins[2] * (0.2f + 0.3f * j);
			if (BloodContents (ContentsAt (p[n])))
				n++;
		}
		if (!n)
			continue;
		if (cl.time - wb_corpses[i].wet > 1 || moved)
			wb_corpses[i].since = cl.time;
		wb_corpses[i].wet = cl.time;
		wb_corpses[i].numbled = n;
		for (j=0 ; j<n ; j++)
		{
			VectorCopy (p[j], wb_corpses[i].bled[j]);
			Bled (p[j], i);
			R_WaterBloodShed (p[j], WATERBLOOD_BODYSEEP * seconds / 3);
			Wisp (p[j], BodyWisps (cl.time - wb_corpses[i].since) / 3, seconds, 5);
		}
	}

	for (j=0 ; j<numgone ; j++)
	{
		i = gone[j];
		for (k=0 ; k<numlying ; k++)
		{
			VectorSubtract (EDICT_NUM (lying[k])->v.origin, wb_corpses[i].at, d);
			if (DotProduct (d, d) < 4 * 4)
				break;
		}
		if (k < numlying)
			wb_corpses[lying[k]].since = wb_corpses[i].since;		// a body left where it lay bleeds on
		else
			Forget (wb_corpses[i].bled, wb_corpses[i].numbled, i, 1);
		wb_corpses[i].numbled = 0;
	}
}

/*
===============
R_WaterBloodFrame

Once a frame, before the liquids are drawn: what the pieces and bodies
shed, the field stepped on, and what changed sent
===============
*/
void R_WaterBloodFrame (void)
{
	float	seconds;
	qboolean	shown;

	shown = Shown ();
	if (!shown)
	{
		if (wb_shown && wb_numactive)
		{
			Clear ();
			Upload ();
		}
		wb_shown = false;
		wb_lasttime = cl.time;
		return;
	}
	wb_shown = true;

	seconds = wb_lasttime >= 0 && cl.time > wb_lasttime ? cl.time - wb_lasttime : 0;
	if (seconds > 0.25f)
		seconds = 0.25f;
	wb_lasttime = cl.time;

	Releases (seconds);
	Pieces (seconds);
	Corpses (seconds);

	if (!wb_numactive)
		wb_unstepped = 0;
	else
	{
		wb_unstepped += seconds;
		while (wb_unstepped >= WATERBLOOD_STEP)
		{
			Step (WATERBLOOD_STEP);
			wb_unstepped -= WATERBLOOD_STEP;
		}
	}
	Upload ();
}

/*
===============
R_WaterBloodField

Where the field lies, for the shaders: its least corner, one over its size,
and how thick a cell's worth of blood is per unit; its texture, 0 when
there's no blood to show
===============
*/
GLuint R_WaterBloodField (float *from, float *per, float *thick)
{
	int		j;

	if (!wb_shown || !wb_numactive || !wb_texmade)
		return 0;
	for (j=0 ; j<3 ; j++)
	{
		from[j] = wb_origin[j];
		per[j] = 1.0f / (wb_size[j] * wb_cell);
	}
	*thick = ENHANCED (r_waterblood) / (WATERBLOOD_SATURATION * WATERBLOOD_CELL);
	return wb_tex;
}

/*
===============
R_WaterBloodColor

The blood's colour, Quake's (its blood particles'), lit as much as light:
a dark red, as most of the light going into it stays there
===============
*/
void R_WaterBloodColor (float light, float *color)
{
	int		j;

	for (j=0 ; j<3 ; j++)
		color[j] = host_basepal[73*3+j] / 255.0f * light * WATERBLOOD_SHADE;
}

/*
===============
MakeGrain

The blood's grain: smooth noise over three sizes, tiling, which the shader
drifts slowly through the blood so it hangs in wisps rather than as a
smooth ball, about its own amount on average
===============
*/
static float GrainLattice (int x, int y, int z, int period, int seed)
{
	unsigned	h;

	x = (x % period + period) % period;
	y = (y % period + period) % period;
	z = (z % period + period) % period;
	h = (unsigned)(x * 73856093) ^ (unsigned)(y * 19349663) ^ (unsigned)(z * 83492791) ^ (unsigned)(seed * 2654435761u);
	h ^= h >> 13;
	h *= 0x5bd1e995;
	h ^= h >> 15;
	return (h & 0xffff) / 65535.0f;
}

static float GrainSmooth (float f)
{
	return f * f * (3 - 2 * f);
}

static float GrainNoise (float x, float y, float z, int period, int seed)
{
	int		i = (int)floorf (x), j = (int)floorf (y), k = (int)floorf (z), a, b, c;
	float	u = GrainSmooth (x - i), v = GrainSmooth (y - j), w = GrainSmooth (z - k), sum = 0;

	for (c=0 ; c<2 ; c++)
		for (b=0 ; b<2 ; b++)
			for (a=0 ; a<2 ; a++)
				sum += GrainLattice (i + a, j + b, k + c, period, seed)
					* (a ? u : 1 - u) * (b ? v : 1 - v) * (c ? w : 1 - w);
	return sum;
}

static void MakeGrain (void)
{
	byte	*texels;
	float	n;
	int		x, y, z, g = WATERBLOOD_GRAIN;

	texels = malloc (g * g * g);
	if (!texels)
		return;
	for (z=0 ; z<g ; z++)
		for (y=0 ; y<g ; y++)
			for (x=0 ; x<g ; x++)
			{
				n = 0.5f * GrainNoise (x / 8.0f, y / 8.0f, z / 8.0f, g / 8, 1)
					+ 0.3f * GrainNoise (x / 4.0f, y / 4.0f, z / 4.0f, g / 4, 2)
					+ 0.2f * GrainNoise (x / 2.0f, y / 2.0f, z / 2.0f, g / 2, 3);
				n = (n - 0.5f) * 2.2f + 0.5f;		// the wisps apart, the gaps between clear
				texels[x + g * (y + g * z)] = (byte)(255 * (n < 0 ? 0 : n > 1 ? 1 : n));
			}
	wb_grain = texture_extension_number++;
	glBindTexture (GL_TEXTURE_3D, wb_grain);
	glPixelStorei (GL_UNPACK_ALIGNMENT, 1);
	qglTexImage3D (GL_TEXTURE_3D, 0, GL_R8, g, g, g, 0, GL_RED, GL_UNSIGNED_BYTE, texels);
	glPixelStorei (GL_UNPACK_ALIGNMENT, 4);
	glTexParameteri (GL_TEXTURE_3D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
	glTexParameteri (GL_TEXTURE_3D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	glTexParameteri (GL_TEXTURE_3D, GL_TEXTURE_WRAP_S, GL_REPEAT);
	glTexParameteri (GL_TEXTURE_3D, GL_TEXTURE_WRAP_T, GL_REPEAT);
	glTexParameteri (GL_TEXTURE_3D, GL_TEXTURE_WRAP_R, GL_REPEAT);
	glBindTexture (GL_TEXTURE_3D, 0);
	free (texels);
}

GLuint R_WaterBloodGrain (void)
{
	return wb_grain;
}

// the pieces in sight with blood still to give
static int Bleeding (void)
{
	int		i, n = 0;

	for (i=1 ; i<MAX_EDICTS ; i++)
		if (wb_pieces[i].model && !wb_pieces[i].hidden && wb_pieces[i].left >= WATERBLOOD_LEASTPIECE)
			n++;
	return n;
}

/*
===============
R_WaterBloodInfo_f

How the field came out, the blood in it, and at the view
===============
*/
static void R_WaterBloodInfo_f (void)
{
	vec3_t	p;
	float	total = 0, most = 0, coming;
	int		i, j, c, g, z, contents;

	Con_Printf ("%i cells of water and slime, of %i units, in %i bodies; %s\n", wb_numcells, (int)wb_cell, wb_numbodies,
		Shown () ? "blood is shown" : "no blood shown");
	for (i=0 ; i<wb_numactive ; i++)
	{
		total += wb_amount[wb_active[i]];
		most = max (most, wb_amount[wb_active[i]]);
	}
	for (i=0, coming=0 ; i<WATERBLOOD_RELEASES ; i++)
		coming += wb_releases[i].left;
	Con_Printf ("%i cells hold %.1f of blood, the most %.2f, %.1f still coming out; %i pieces bleeding, at %.2f\n", wb_numactive, total, most, coming, Bleeding (), cl.time);
	VectorCopy (r_refdef.vieworg, p);
	contents = cl.worldmodel ? ContentsAt (p) : 0;
	if (!wb_numcells || !BloodContents (contents) || (c = CellFor (p, contents)) < 0)
		Con_Printf ("the view is in no water or slime the field holds\n");
	else
		Con_Printf ("the view's cell holds %.3f, in body %i of %.1f\n", wb_amount[c], wb_body[c], wb_bodytotal[wb_body[c]]);

	// and the column of cells under it, from the bottom up
	if (!wb_numcells)
		return;
	for (j=0 ; j<2 ; j++)
		if (p[j] < wb_origin[j] || p[j] >= wb_origin[j] + wb_size[j] * wb_cell)
			return;
	g = (int)((p[0] - wb_origin[0]) / wb_cell) + wb_size[0] * (int)((p[1] - wb_origin[1]) / wb_cell);
	Con_Printf ("under the view, from the bottom up:");
	for (z=0 ; z<wb_size[2] ; z++)
	{
		c = wb_cellat[g + wb_size[0] * wb_size[1] * z];
		if (c >= 0)
			Con_Printf (" %.0f:%.3f", wb_origin[2] + (z + 0.5f) * wb_cell, wb_amount[c]);
	}
	Con_Printf ("\n");
}

// blood shed where the view is, for trying it
static void R_WaterBloodTest_f (void)
{
	float	amount = Cmd_Argc () > 1 ? atof (Cmd_Argv (1)) : WATERBLOOD_BODY;

	if (!R_WaterBloodShed (r_refdef.vieworg, amount))
		Con_Printf ("no water or slime here, or no blood shown\n");
}

void R_WaterBloodNewMap (void)
{
	BuildField ();
	memset (wb_pieces, 0, sizeof(wb_pieces));
	memset (wb_bursts, 0, sizeof(wb_bursts));
	memset (wb_corpses, 0, sizeof(wb_corpses));
	memset (wb_releases, 0, sizeof(wb_releases));
	memset (wb_bleeders, 0, sizeof(wb_bleeders));
	wb_lasttime = -1;
	wb_shown = false;
}

void R_WaterBloodInit (void)
{
	Cvar_RegisterVariable (&r_waterblood);
	Cmd_AddCommand ("r_waterbloodinfo", R_WaterBloodInfo_f);
	Cmd_AddCommand ("r_waterbloodtest", R_WaterBloodTest_f);

	qglTexImage3D = SDL_GL_GetProcAddress ("glTexImage3D");
	qglTexSubImage3D = SDL_GL_GetProcAddress ("glTexSubImage3D");
	wb_most3d = 256;
	glGetIntegerv (GL_MAX_3D_TEXTURE_SIZE, &wb_most3d);
	if (wb_most3d > 2048)
		wb_most3d = 2048;
	// half-float textures are core from OpenGL 3.0
	wb_ok = qglTexImage3D && qglTexSubImage3D && wb_most3d >= 64
		&& (atoi (gl_version) >= 3 || strstr (gl_extensions, "GL_ARB_texture_float"));
	if (!wb_ok)
		Con_Printf ("No blood in the water: no 3D float textures\n");
	else
		MakeGrain ();
}
