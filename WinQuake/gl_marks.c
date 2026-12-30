/*
Copyright (C) 1996-1997 Id Software, Inc.
Copyright (C) 2026 the upQuake developers
Modified by the upQuake developers on 2026-12-29 and 2026-12-30.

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
// gl_marks.c -- what a fight leaves on the world: holes where pellets
// strike, pits where nails do, scorches round blasts, the line a lightning
// beam welds as it moves and its cooling to char; blood, spattered from a
// hit, dropped by gibs as they fly, splashed where they and bodies land,
// sprayed round a player hit hard, running down walls and pooling under a
// head at rest; and drops of lava and slime thrown up onto what's near,
// glowing as they land and gone once they've cooled.
//
// They're painted on the texture's own texels, into a layer the world
// shader reads (MARK_UNIT), so they keep Quake's texel grid, are lit as the
// wall under them is, and ride on doors and lifts with the faces they're on.

#include <SDL.h>
#include "quakedef.h"
#include "map_quake3.h"

cvar_t	r_marks = {"r_marks", "1", true};	// weapons' marks; how far a blast's scorch reaches (0: none)
static cvar_t	r_impactmarkscale = {"r_impactmarkscale", "1", true};	// pellet hole size (0.25 to 2)
cvar_t	r_blood = {"r_blood", "1", true};	// blood; how much (0: none)
cvar_t	r_bloodpool = {"r_bloodpool", "1", true};	// how far blood pools spread (0 to 3)
cvar_t	r_bloodshade = {"r_bloodshade", "0", true};	// blood's shade, in steps of Quake's reds: below 0 darker, above lighter
cvar_t	r_blooddry = {"r_blooddry", "30", true};	// seconds blood takes to dry dark (0: stays fresh)
cvar_t	r_bloodtime = {"r_bloodtime", "120", true};	// seconds blood stays, flaking away over the last quarter (0: for ever)
cvar_t	r_weldwidth = {"r_weldwidth", "3", true};	// how wide a lightning weld burns (0: none, to 8)
cvar_t	r_weldglow = {"r_weldglow", "1.5", true};	// how brightly a weld glows while it's hot (0 to 2)
cvar_t	r_weldcool = {"r_weldcool", "2.5", true};	// seconds a weld takes to cool from white-hot

static PFNGLACTIVETEXTUREPROC	qglActiveTexture;

#define	VectorSet(v,x,y,z)	((v)[0]=(x),(v)[1]=(y),(v)[2]=(z))
#define	VectorClear(v)		((v)[0]=(v)[1]=(v)[2]=0)

static float VectorDistanceSquared (vec3_t a, vec3_t b)
{
	vec3_t	d;

	VectorSubtract (a, b, d);
	return DotProduct (d, d);
}

/*
=============================================================================

THE LAYER

A world face that's been marked has a table of the tiles over it: its
texels, counted from its texturemins, in tiles 32 a side, the table 16
tiles a side (512 texels, the most a lightmapped face spans).  Tables and
tiles share one texture: a tile holds four tables, and an entry of a table
is the tile over that part of the face (its column, row and opacity,
alpha 255), or nothing (alpha 0).  A tile's texel is the mark's colour over the texture's,
as much as it covers (alpha 0 to 127), or covering it wholly and glowing,
as a weld does while it's hot (128 to 255).

Weapons' marks, blood and the drops of lava and slime are kept apart here
and put together as they're sent, so either kind can be turned off and
taken away, and drops can go again once they've cooled.  A drop's texel
holds the palette indices of its crust and its glow, which drops it
belongs to and how much it covers; its colour comes from how far those
drops have cooled as the tile is sent.  A lightning weld keeps how deep
each texel is burned and how hot it is apart too, while it's hot, and its
colour comes from those as the tile is sent; once a tile's weld is cold its
char goes into the weapons' marks.  A glow past 1 brightens past the
mark's own colour, as something white-hot does.  The oldest tiles fade
before the atlas fills, with spare tiles for new marks during the fade.

Blood dries: each texel of it keeps when it was let (fresh blood over old
makes it as much fresher as it covers), and as it ages its red darkens,
quickly at first, to under half by r_blooddry; over the last quarter of
r_bloodtime it flakes away, each texel at its own moment, and a tile left
with nothing on it is given up.  A tile is sent again as its blood dries
and as it flakes.

=============================================================================
*/

#define	MARK_SIZE		2048		// the texture, texels a side
#define	MARK_TILE		32			// a tile's texels a side
#define	MARK_TILES		(MARK_SIZE / MARK_TILE)		// tiles a side
#define	MARK_NUMTILES	(MARK_TILES * MARK_TILES)
#define	MARK_TABLE		16			// a table's entries a side
#define	MARK_EXTENT		(MARK_TABLE * MARK_TILE)	// the widest face marked
#define	MARK_FADE_RESERVE	32			// tiles available while old marks fade
#define	MARK_EVICT_TIME		0.5			// seconds for an old tile to fade

#define	TILE_FREE		-1
#define	TILE_TABLES		-2			// four faces' tables

enum {LAYER_MARKS, LAYER_BLOOD, LAYER_SPATTER, NUM_LAYERS};

// a glowing texel's alpha (128 to 255) carries its glow from 0 to this;
// the world shader reads it the same (MARK_GLOW in gl_shader.c)
#define	GLOW_RANGE		2.0f

typedef struct
{
	int			surf;			// the world face it lies over, or TILE_FREE or TILE_TABLES
	byte		cx, cy;			// its entry in that face's table
	byte		quarters;		// TILE_TABLES: a bit for each table in use
	qboolean	dirty;			// to be sent
	short		weld;			// its weld while that's hot, or -1
	double		used;			// when last painted
	double		fadeend;		// 0 while the tile is kept
	double		bloodnext;		// when its blood's to be looked at again, 0 none
	byte		texels[NUM_LAYERS][MARK_TILE*MARK_TILE*4];
	unsigned short	bloodborn[MARK_TILE*MARK_TILE];	// when each texel's blood was let (BloodClock)
} marktile_t;

static marktile_t	*tiles;			// made when first needed
static int			numused;
static int			numfading;
static GLuint		marktex;
static qboolean		mark_ok;		// the unit and the calls for it
static int			*surftable;		// each world face's table: its tile times 4 plus its quarter, -1 none
static short		*surftiles;		// how many tiles each face has
static int			numsurfs;			// the map's own, and on one of Quake III's the sheets after them
static int			worldsurfs;
static int			SurfNumber (const msurface_t *s);
#define	SHEET_SCALE		2				// texels a unit on a sheet
static int			dirtytiles[MARK_NUMTILES], numdirty;
static int			keepsurf = -1;	// the face being painted, whose table stays even with no tile left
static qboolean		shown[NUM_LAYERS] = {true, true, true};	// as last sent
static int			lastframe = -1;
static int			shadesent;		// r_bloodshade, as last sent
static float		drysent, lifesent;	// r_blooddry and r_bloodtime, as last looked at

static void SetDirty (int t)
{
	if (tiles[t].dirty)
		return;
	tiles[t].dirty = true;
	dirtytiles[numdirty++] = t;
}

// how much of the texture a marks texel covers, and how much it glows
static float Cover (int a)
{
	return a >= 128 ? 1 : a / 127.0f;
}

static float Glow (int a)
{
	return a >= 128 ? (a - 128) / 127.0f * GLOW_RANGE : 0;
}

static int GlowAlpha (float glow)
{
	glow /= GLOW_RANGE;
	return 128 + (glow > 1 ? 1 : glow) * 127 + 0.5f;
}

// where entry (cx, cy) of a table is among the tile's texels
static byte *Entry (int table, int cx, int cy)
{
	int		q = table & 3;

	return tiles[table >> 2].texels[LAYER_MARKS]
		+ (((q >> 1) * MARK_TABLE + cy) * MARK_TILE + (q & 1) * MARK_TABLE + cx) * 4;
}

static void SetEntry (int table, int cx, int cy, int tile)
{
	byte	*e = Entry (table, cx, cy);

	if (tile < 0)
		e[0] = e[1] = e[2] = e[3] = 0;
	else
	{
		e[0] = tile % MARK_TILES;
		e[1] = tile / MARK_TILES;
		e[2] = 255;
		e[3] = 255;
	}
	SetDirty (table >> 2);
}

static int GetEntry (int table, int cx, int cy)
{
	byte	*e = Entry (table, cx, cy);

	return e[3] ? e[1] * MARK_TILES + e[0] : -1;
}

static void FreeTable (int surf)
{
	int		table = surftable[surf];
	marktile_t	*k = &tiles[table >> 2];

	k->quarters &= ~(1 << (table & 3));
	if (!k->quarters)
	{
		k->surf = TILE_FREE;
		numused--;
	}
	surftable[surf] = -1;
}

static void DropWeld (marktile_t *k);

static void DropTile (int t)
{
	marktile_t	*k = &tiles[t];
	int			s = k->surf;

	DropWeld (k);
	if (k->fadeend)
	{
		k->fadeend = 0;
		numfading--;
	}
	SetEntry (surftable[s], k->cx, k->cy, -1);
	if (--surftiles[s] == 0 && s != keepsurf)
		FreeTable (s);
	k->surf = TILE_FREE;
	numused--;
}

static void FadeOldTile (void)
{
	int i, oldest = -1;

	for (i=0 ; i<MARK_NUMTILES ; i++)
		if (tiles[i].surf >= 0 && !tiles[i].fadeend && (oldest < 0 || tiles[i].used < tiles[oldest].used))
			oldest = i;
	if (oldest >= 0)
	{
		tiles[oldest].fadeend = cl.time + MARK_EVICT_TIME;
		numfading++;
	}
}

static void SetTileOpacity (marktile_t *k, int opacity)
{
	int table = surftable[k->surf];
	byte *entry = Entry (table, k->cx, k->cy);

	if (entry[2] != opacity)
	{
		entry[2] = opacity;
		SetDirty (table >> 2);
	}
}

static void FadeTiles (void)
{
	int i;
	double remaining;

	for (i=0 ; i<MARK_NUMTILES && numfading ; i++)
		if (tiles[i].surf >= 0 && tiles[i].fadeend)
		{
			remaining = tiles[i].fadeend - cl.time;
			if (remaining <= 0)
				DropTile (i);
			else
				SetTileOpacity (&tiles[i], (int)(255 * fmin (remaining / MARK_EVICT_TIME, 1) + 0.5));
		}
}

// A tile no one has, making room for future marks when the reserve is used.
static int FreeTile (void)
{
	static int	next;
	int			i, t;

	if (numused == MARK_NUMTILES)
	{
		if (!numfading)
			FadeOldTile ();
		return -1;
	}
	if (numused - numfading >= MARK_NUMTILES - MARK_FADE_RESERVE)
		FadeOldTile ();
	for (i=0 ; i<MARK_NUMTILES ; i++)
	{
		t = (next + i) % MARK_NUMTILES;
		if (tiles[t].surf == TILE_FREE)
		{
			next = (t + 1) % MARK_NUMTILES;
			return t;
		}
	}
	return -1;
}

// a table for a face: a free quarter of a tile of tables, or a new one
static int NewTable (void)
{
	marktile_t	*k;
	int			t, q, i;

	for (t=0 ; t<MARK_NUMTILES ; t++)
		if (tiles[t].surf == TILE_TABLES && tiles[t].quarters != 15)
			break;
	if (t == MARK_NUMTILES)
	{
		t = FreeTile ();
		if (t < 0)
			return -1;
		k = &tiles[t];
		k->surf = TILE_TABLES;
		k->quarters = 0;
		k->weld = -1;
		k->used = 1e30;
		memset (k->texels[LAYER_MARKS], 0, sizeof(k->texels[LAYER_MARKS]));
		numused++;
	}
	k = &tiles[t];
	for (q=0 ; q<4 ; q++)
		if (!(k->quarters & (1 << q)))
			break;
	k->quarters |= 1 << q;
	for (i=0 ; i<MARK_TABLE*MARK_TABLE ; i++)
		SetEntry (t * 4 + q, i % MARK_TABLE, i / MARK_TABLE, -1);
	return t * 4 + q;
}

// the tile over a face's texels from (cx, cy) tiles in, made if wanted
static marktile_t *TileFor (int surf, int cx, int cy)
{
	marktile_t	*k;
	int			t;

	if (surftable[surf] < 0)
	{
		surftable[surf] = NewTable ();
		if (surftable[surf] < 0)
			return NULL;
	}
	t = GetEntry (surftable[surf], cx, cy);
	if (t < 0)
	{
		keepsurf = surf;
		t = FreeTile ();
		keepsurf = -1;
		if (t < 0)
		{
			if (!surftiles[surf])
				FreeTable (surf);
			return NULL;
		}
		k = &tiles[t];
		k->surf = surf;
		k->cx = cx;
		k->cy = cy;
		k->weld = -1;
		k->bloodnext = 0;
		k->fadeend = 0;
		memset (k->texels, 0, sizeof(k->texels));
		numused++;
		surftiles[surf]++;
		SetEntry (surftable[surf], cx, cy, t);
	}
	k = &tiles[t];
	if (k->fadeend)
	{
		k->fadeend = 0;
		numfading--;
		SetTileOpacity (k, 255);
	}
	k->used = cl.time;
	SetDirty (t);
	return k;
}

#define	PAINT_OVER	0		// the colour over what's there, as much as it covers
#define	PAINT_SET	1		// in place of what's there

#define	BLOOD_DARKEN	0.55f		// how much of its red blood loses as it dries
#define	BLOOD_STEP		0.5f		// seconds between a tile's sendings while its blood dries
#define	BLOOD_FLAKE		0.25f		// and while it flakes away
#define	BLOOD_OLDEST	4096		// seconds of age kept: the clock's quarters wrap at 16384

// blood's clock, in quarter-seconds of the game's time, and a texel's age by it
static unsigned short BloodClock (void)
{
	return (unsigned short)(int)(cl.time * 4);
}

static float BloodAge (unsigned short clock, unsigned short born)
{
	return (unsigned short)(clock - born) * 0.25f;
}

static float BloodDry (void)
{
	return r_blooddry.value < 0 ? 0 : r_blooddry.value > 600 ? 600 : r_blooddry.value;
}

static float BloodLife (void)
{
	return r_bloodtime.value < 0 ? 0 : r_bloodtime.value > 3600 ? 3600 : r_bloodtime.value;
}

// blood let over a texel of k, fresh by w of it (1 all): its age as much less
static void BloodLet (marktile_t *k, unsigned short *born, float w)
{
	unsigned short	clock = BloodClock ();

	*born = clock - (unsigned short)((unsigned short)(clock - *born) * (1 - w) + 0.5f);
	if (!k->bloodnext || k->bloodnext > cl.time + BLOOD_STEP)
		k->bloodnext = cl.time + BLOOD_STEP;
}

// one texel of a face, i and j from its texturemins: index into Quake's
// palette, how much it covers, how much it glows (weapons' marks only,
// which covers it wholly)
static void PaintTexel (int surf, int i, int j, int layer, int index, float cover, float glow, int mode)
{
	marktile_t	*k;
	byte		*p, *c;
	unsigned short	*born;
	float		old, now, w;
	int			x;

	if (cover <= 0 && glow <= 0)
		return;
	k = TileFor (surf, i / MARK_TILE, j / MARK_TILE);
	if (!k)
		return;
	x = (j % MARK_TILE) * MARK_TILE + i % MARK_TILE;
	p = k->texels[layer] + x * 4;
	born = layer == LAYER_BLOOD ? &k->bloodborn[x] : NULL;
	c = host_basepal + index * 3;
	if (cover > 1)
		cover = 1;
	if (glow > 0 || mode == PAINT_SET)
	{
		p[0] = c[0];
		p[1] = c[1];
		p[2] = c[2];
		if (glow > 0)
			p[3] = GlowAlpha (glow);
		else
			p[3] = layer == LAYER_MARKS ? cover * 127 + 0.5f : cover * 255 + 0.5f;
		if (born)
			BloodLet (k, born, 1);
		return;
	}
	old = layer == LAYER_MARKS ? Cover (p[3]) : p[3] / 255.0f;
	now = old + cover * (1 - old);
	w = cover / now;
	for (x=0 ; x<3 ; x++)
		p[x] = p[x] + (c[x] - p[x]) * w + 0.5f;
	p[3] = layer == LAYER_MARKS ? now * 127 + 0.5f : now * 255 + 0.5f;
	if (born)
		BloodLet (k, born, old > 0 ? w : 1);
}

/*
The drops of lava and slime on the walls.  Each lands glowing, cools over
a few seconds to its crust and then goes, and its texels say which it is,
so a tile is sent again as it cools and its texels cleared once it's gone.
*/
#define	MAX_SPATTERS	254			// a texel's byte names one, 0 for none
#define	SPATTER_TILES	32			// the most tiles one reaches

typedef struct
{
	qboolean	live;
	qboolean	slime;
	float		tint[3];		// slime's glow takes its colour
	double		born;
	float		life;			// seconds it glows
	float		glow;			// now, 0 to GLOW_RANGE
	float		fade;			// 1, falling to 0 as it goes
	float		sentglow, sentfade;
	int			tiles[SPATTER_TILES];
	int			numtiles;
} spatter_t;

static spatter_t	spatters[MAX_SPATTERS];
static int			paintowner;		// the drops being painted, + 1

/*
A lightning weld while it's hot: how deep each texel of a tile is burned,
and how hot it is, 1 white-hot.  Its colour comes from them as the tile is
sent, so the tile is sent again as it cools; once all of it is cold its
char goes into the weapons' marks and the block is given up.  When the
blocks run out, the one painted longest ago is charred at once.
*/
#define	MAX_WELDBLOCKS	512
#define	WELD_COLD		0.04f		// so dim as it cools that it's gone
#define	WELD_HOTSHARE	0.45f		// how much of a stroke's reach glows, in from its edge

typedef struct
{
	int		tile;			// the tile it's for, -1 none
	double	used;			// when last painted
	float	burnt[MARK_TILE*MARK_TILE];		// 0 to 1
	float	heat[MARK_TILE*MARK_TILE];		// 1 white-hot, 0 cold
} weldblock_t;

static weldblock_t	*weldblocks;	// made with the tiles

// from cold to white-hot: the palette's fire colours, which it keeps in any light
static const byte	weldramp[] = {224, 225, 226, 227, 228, 229, 230, 231, 232, 233, 234, 235, 236, 237, 238, 239, 252, 253, 254};
#define	WELD_RAMP		(int)(sizeof(weldramp) / sizeof(weldramp[0]))

static float Hash (int x, int y, int k);

static float WeldWidth (void)
{
	float	w = ENHANCED (r_weldwidth);

	return w < 0 ? 0 : w > 8 ? 8 : w;
}

static float WeldGlow (void)
{
	float	g = ENHANCED (r_weldglow);

	return g < 0 ? 0 : g > GLOW_RANGE ? GLOW_RANGE : g;
}

// seconds from white-hot to cold
static float WeldCool (void)
{
	return r_weldcool.value < 0.01f ? 0.01f : r_weldcool.value;
}

// how rough a face's texel is where a weld burns it, 0 to 1
static float WeldGrain (int surf, int i, int j)
{
	if (surf >= worldsurfs)
	{	// a sheet's texels are finer
		i /= SHEET_SCALE;
		j /= SHEET_SCALE;
	}
	return Hash (i, j, surf * 7 + 0x5bd1e995);
}

// the char a weld leaves in a texel burned this deep: black where it's
// burned deepest and only a stain of brown at its edge, which is as rough
// as what it's burned into; -1 for none
static int WeldChar (float burnt, float rough, float *cover)
{
	int		step;

	if (burnt < 0.12f + 0.25f * rough)
		return -1;
	step = rough * 2.99f;
	*cover = 0.45f + 0.52f * (burnt < 0.6f ? burnt / 0.6f : 1);
	return burnt > 0.6f ? step : burnt > 0.35f ? 3 + step : 16 + step;
}

static void DropWeld (marktile_t *k)
{
	if (k->weld < 0)
		return;
	weldblocks[k->weld].tile = -1;
	k->weld = -1;
}

// a tile's weld, cold or the oldest given up: its char into the weapons'
// marks, where it stays
static void BakeWeld (weldblock_t *b)
{
	marktile_t	*k = &tiles[b->tile];
	float		cover;
	int			n, i, j, index;

	for (n=0 ; n<MARK_TILE*MARK_TILE ; n++)
	{
		if (b->burnt[n] <= 0)
			continue;
		i = k->cx * MARK_TILE + n % MARK_TILE;
		j = k->cy * MARK_TILE + n / MARK_TILE;
		index = WeldChar (b->burnt[n], WeldGrain (k->surf, i, j), &cover);
		if (index >= 0)
			PaintTexel (k->surf, i, j, LAYER_MARKS, index, cover, 0, PAINT_OVER);
	}
	SetDirty (b->tile);
	DropWeld (k);
}

// a weld for a tile: a free block, or the one painted longest ago charred
static qboolean NewWeld (marktile_t *k)
{
	weldblock_t	*b, *oldest = NULL;
	int			i;

	for (i=0, b=weldblocks ; i<MAX_WELDBLOCKS ; i++, b++)
	{
		if (b->tile < 0)
			break;
		if (!oldest || b->used < oldest->used)
			oldest = b;
	}
	if (i == MAX_WELDBLOCKS)
	{
		if (!oldest)
			return false;
		b = oldest;
		BakeWeld (b);
		i = b - weldblocks;
	}
	b->tile = k - tiles;
	b->used = cl.time;
	memset (b->burnt, 0, sizeof(b->burnt));
	memset (b->heat, 0, sizeof(b->heat));
	k->weld = i;
	return true;
}

// blood's shade: how many of Quake's reds to step its colour along
static int BloodShade (void)
{
	int		shade = (int)floor (r_bloodshade.value + 0.5f);

	return shade < -6 ? -6 : shade > 6 ? 6 : shade;
}

// a layer's texel over what the layers under it make: colour, how much is
// covered, how much glows (a glowing texel covers wholly)
static void Over (float *rgb, float *cover, float *glow, const float *c, float cov, float glw)
{
	float	now, w;
	int		x;

	if (glw > 0)
	{
		for (x=0 ; x<3 ; x++)
			rgb[x] = c[x];
		*cover = 1;
		*glow = glw;
		return;
	}
	if (cov <= 0)
		return;
	now = *cover + cov - *cover * cov;
	w = cov / now;
	for (x=0 ; x<3 ; x++)
		rgb[x] += (c[x] - rgb[x]) * w;
	*glow *= 1 - cov;
	*cover = now;
}

// a tile as the shader reads it: blood over the weapons' marks and drops
// of lava and slime over both, those shown
static byte *Composite (marktile_t *k, byte *out)
{
	byte		*m, *b, *d, *o, *stain, *hot, *p;
	spatter_t	*sp;
	weldblock_t	*wb;
	float		rgb[3], c[3], cover, glow, g, wc, dry = BloodDry (), a;
	unsigned short	clock = BloodClock ();
	int			i, x, shade, index;

	shade = BloodShade () * 8;		// Quake's reds are 8 apart, in red alone
	m = k->texels[LAYER_MARKS];
	b = k->texels[LAYER_BLOOD];
	d = k->texels[LAYER_SPATTER];
	wb = shown[LAYER_MARKS] && k->weld >= 0 ? &weldblocks[k->weld] : NULL;
	o = out;
	for (i=0 ; i<MARK_TILE*MARK_TILE ; i++, m+=4, b+=4, d+=4, o+=4)
	{
		rgb[0] = rgb[1] = rgb[2] = 0;
		cover = glow = 0;
		if (shown[LAYER_MARKS] && m[3])
		{
			for (x=0 ; x<3 ; x++)
				rgb[x] = m[x];
			cover = Cover (m[3]);
			glow = Glow (m[3]);
		}
		if (wb && wb->burnt[i] > 0)
		{	// a weld: its char, and while it's hot the fire's colours over it
			index = WeldChar (wb->burnt[i], WeldGrain (k->surf, k->cx * MARK_TILE + i % MARK_TILE,
				k->cy * MARK_TILE + i / MARK_TILE), &wc);
			if (index >= 0 && wb->heat[i] > 0 && WeldGlow () > 0)
			{
				x = wb->heat[i] * WELD_RAMP;
				p = host_basepal + weldramp[x < WELD_RAMP ? x : WELD_RAMP - 1] * 3;
				for (x=0 ; x<3 ; x++)
					c[x] = p[x];
				Over (rgb, &cover, &glow, c, 1, WeldGlow ());
			}
			else if (index >= 0)
			{
				p = host_basepal + index * 3;
				for (x=0 ; x<3 ; x++)
					c[x] = p[x];
				Over (rgb, &cover, &glow, c, wc, 0);
			}
		}
		if (shown[LAYER_BLOOD] && b[3])
		{
			c[0] = b[0] + shade;
			c[0] = c[0] < 7 ? 7 : c[0] > 127 ? 127 : c[0];
			if (dry > 0)
			{	// drying, quickly at first
				a = BloodAge (clock, k->bloodborn[i]) / dry;
				a = a >= 1 ? 0 : 1 - a;
				c[0] *= 1 - BLOOD_DARKEN * (1 - a * a);
			}
			c[1] = b[1];
			c[2] = b[2];
			Over (rgb, &cover, &glow, c, b[3] / 255.0f, 0);
		}
		if (shown[LAYER_MARKS] && d[2] && spatters[d[2] - 1].live)
		{	// cooling from its glow to its crust
			sp = &spatters[d[2] - 1];
			stain = host_basepal + d[0] * 3;
			hot = host_basepal + d[1] * 3;
			g = sp->glow < 1 ? sp->glow : 1;
			for (x=0 ; x<3 ; x++)
				c[x] = stain[x] + (hot[x] * (sp->slime ? sp->tint[x] : 1) - stain[x]) * g;
			Over (rgb, &cover, &glow, c, d[3] / 255.0f * sp->fade, sp->glow > 0.02f ? sp->glow * sp->fade : 0);
		}
		if (cover <= 0)
		{
			o[0] = o[1] = o[2] = o[3] = 0;
			continue;
		}
		for (x=0 ; x<3 ; x++)
			o[x] = rgb[x] + 0.5f;
		o[3] = glow > 0 ? GlowAlpha (glow) : cover * 127 + 0.5f;
	}
	return out;
}

static void SendTiles (void)
{
	byte	out[MARK_TILE*MARK_TILE*4];
	marktile_t	*k;
	GLint	active;
	int		i, t;

	if (!numdirty)
		return;
	glGetIntegerv (GL_ACTIVE_TEXTURE, &active);
	qglActiveTexture (GL_TEXTURE0 + MARK_UNIT);
	glBindTexture (GL_TEXTURE_2D, marktex);
	for (i=0 ; i<numdirty ; i++)
	{
		t = dirtytiles[i];
		k = &tiles[t];
		k->dirty = false;
		if (k->surf == TILE_FREE)
			continue;
		glTexSubImage2D (GL_TEXTURE_2D, 0, (t % MARK_TILES) * MARK_TILE, (t / MARK_TILES) * MARK_TILE,
			MARK_TILE, MARK_TILE, GL_RGBA, GL_UNSIGNED_BYTE,
			k->surf == TILE_TABLES ? k->texels[LAYER_MARKS] : Composite (k, out));
	}
	numdirty = 0;
	qglActiveTexture (active);
}

// the tiles and the texture, when the first mark is made
static qboolean MakeLayer (void)
{
	GLint	active;
	int		i;

	if (tiles)
		return true;
	if (!mark_ok || !surftable)
		return false;
	tiles = malloc (MARK_NUMTILES * sizeof(marktile_t));
	if (!tiles)
	{
		Con_Printf ("No weapon marks or blood: out of memory\n");
		mark_ok = false;
		return false;
	}
	weldblocks = malloc (MAX_WELDBLOCKS * sizeof(weldblock_t));
	if (!weldblocks)
	{
		free (tiles);
		tiles = NULL;
		Con_Printf ("No weapon marks or blood: out of memory\n");
		mark_ok = false;
		return false;
	}
	for (i=0 ; i<MAX_WELDBLOCKS ; i++)
		weldblocks[i].tile = -1;
	for (i=0 ; i<MARK_NUMTILES ; i++)
	{
		tiles[i].surf = TILE_FREE;
		tiles[i].dirty = false;
		tiles[i].weld = -1;
	}
	numused = numdirty = numfading = 0;

	// GLQuake names its textures by counting: a name from glGenTextures
	// could be given to a map's texture later
	marktex = texture_extension_number++;
	glGetIntegerv (GL_ACTIVE_TEXTURE, &active);
	qglActiveTexture (GL_TEXTURE0 + MARK_UNIT);
	glBindTexture (GL_TEXTURE_2D, marktex);
	glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	glTexImage2D (GL_TEXTURE_2D, 0, GL_RGBA8, MARK_SIZE, MARK_SIZE, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
	qglActiveTexture (active);
	return true;
}

/*
===============
R_SurfaceMarks

For the world shader: where the table of a face about to be drawn lies in
the layer (texels), and the face's texturemins; false for none
===============
*/
qboolean R_SurfaceMarks (msurface_t *s, float *at)
{
	int		i, t;

	if (!tiles || !cl.worldmodel || (ENHANCED (r_marks) <= 0 && ENHANCED (r_blood) <= 0)
		|| s < cl.worldmodel->surfaces || s >= cl.worldmodel->surfaces + worldsurfs)
		return false;
	i = s - cl.worldmodel->surfaces;
	t = surftable[i];
	if (t < 0)
		return false;
	at[0] = (t >> 2) % MARK_TILES * MARK_TILE + (t & 1) * MARK_TABLE;
	at[1] = (t >> 2) / MARK_TILES * MARK_TILE + ((t >> 1) & 1) * MARK_TABLE;
	at[2] = s->texturemins[0];
	at[3] = s->texturemins[1];
	return true;
}

/*
=============================================================================

WHERE A MARK GOES

The faces near a mark's centre: the world's, from its nodes, and those of
the brush entities about (doors, lifts), in their own frame.  A mark made
where something struck goes on the face nearest it, and on any face in line
with that one, so it isn't cut off where two meet; a blast's scorch on
every face it reaches that's in sight of it.

=============================================================================
*/

enum
{
	MARK_WELD = MARK_PUBLIC,	// a stroke of lightning's, hot
	MARK_SPLAT,					// a drop of blood, or a gib's splash
	MARK_WASH,
	MARK_POOL,					// blood pooled under something at rest
	MARK_DRIP,					// blood running down a wall
	MARK_SPRAY,					// a fine spray of blood round a player hit hard
	MARK_SPATTER				// drops of lava or slime, glowing
};

typedef struct
{
	int		kind;
	vec3_t	org;		// its centre
	vec3_t	dir;		// a splat: the way the blood flew
	vec3_t	hint;		// the face it's on faces about this way; 0 0 0 any
	float	reach;		// how far from its centre it goes
	float	size;		// a spray or spatter: how much of its shape shows, 0 to 1
	vec3_t	other;		// a weld: the other end of its stroke (org is the end on the face it's on)
	float	previous;	// pool radius already painted
	float	burn;		// a weld: how far from its line it burns
	float	depth;		// weld depth, or final pool radius
	int		seed;
} mark_t;

typedef struct
{
	entity_t	*ent;		// NULL for the world
	mark_t		m;			// the mark in its frame
} target_t;

typedef struct
{
	msurface_t	*s;
	int			target;
	float		pd;			// how far in front of the face the mark's centre is
	vec3_t		n;			// the face's normal and distance, as it faces
	float		dist;
	vec3_t		o, a, b;	// a texel's (s, t) to where it is: o + s a + t b
	vec3_t		sgrad, tgrad;	// how s and t change along the face
} candidate_t;

#define	MAX_TARGETS		16
#define	MAX_CANDIDATES	256

static target_t		targets[MAX_TARGETS];
static int			numtargets;
static candidate_t	cands[MAX_CANDIDATES];
static int			numcands;

static unsigned	randseed = 0x9e3779b9;

// numbers of its own, so the server's random() (C's rand () in a game run
// here) goes as it would
static float Rand (void)
{
	randseed ^= randseed << 13;
	randseed ^= randseed >> 17;
	randseed ^= randseed << 5;
	return (randseed >> 8) * (1.0f / 16777216.0f);
}

static float Crand (void)
{
	return Rand () * 2 - 1;
}

static float Hash (int x, int y, int k)
{
	unsigned	h = (unsigned)x * 374761393u + (unsigned)y * 668265263u + (unsigned)k * 2246822519u;

	h = (h ^ (h >> 13)) * 1274126177u;
	return ((h ^ (h >> 16)) & 0xffffff) * (1.0f / 16777216.0f);
}

// smooth noise, a unit between its values
static float Noise (float x, float y, int k)
{
	int		ix = (int)floor (x), iy = (int)floor (y);
	float	fx = x - ix, fy = y - iy, a, b, c, d;

	fx = fx * fx * (3 - 2 * fx);
	fy = fy * fy * (3 - 2 * fy);
	a = Hash (ix, iy, k);
	b = Hash (ix + 1, iy, k);
	c = Hash (ix, iy + 1, k);
	d = Hash (ix + 1, iy + 1, k);
	return a + (b - a) * fx + (c - a) * fy + (a - b - c + d) * fx * fy;
}

// a point or a direction into an entity's frame, as R_DrawBrushModel has
// it
static void IntoEntity (entity_t *e, vec3_t v, vec3_t out, qboolean point)
{
	vec3_t	t, forward, right, up;

	if (point)
	{
		VectorSubtract (v, e->origin, t);
	}
	else
	{
		VectorCopy (v, t);
	}
	if (e->angles[0] || e->angles[1] || e->angles[2])
	{
		AngleVectors (e->angles, forward, right, up);
		out[0] = DotProduct (t, forward);
		out[1] = -DotProduct (t, right);
		out[2] = DotProduct (t, up);
	}
	else
	{
		VectorCopy (t, out);
	}
}

/*
A Quake III map has no faces of Quake's to mark.  What's struck there gets a
sheet: a face made up for one flat piece of what's drawn, SHEET_UNITS a side at
most, with two texels a unit.  Its tiles are the layer's like any other's.
What the map's own triangles leave of a sheet is drawn over them
(R_DrawSheets).  A curve's triangles are each a piece of their own.
*/
#define	MAX_SHEETS		4096
#define	SHEET_UNITS		(MARK_EXTENT / SHEET_SCALE)
#define	SHEET_HINT		0.7f			// a curve's triangles don't face quite as what stops a shot there

typedef struct
{
	msurface_t	surf;					// first, so that a face's place tells whose it is
	mtexinfo_t	tex;
	mplane_t	plane;
	int			model;					// 0 the world
	int			(*tris)[3];				// corners in the scene's
	int			numtris;
	vec3_t		mins, maxs;
	int			asked;					// by the last mark to
} sheet_t;

static sheet_t	*sheets;
static int		numsheets, sheetasked;
static byte		sheetgrey;

static sheet_t *SheetOf (const msurface_t *s)
{
	return sheets && (const byte *)s >= (const byte *)sheets && (const byte *)s < (const byte *)(sheets + MAX_SHEETS) ? (sheet_t *)s : NULL;
}

static int SurfNumber (const msurface_t *s)
{
	sheet_t	*sh = SheetOf (s);

	return sh ? worldsurfs + (int)(sh - sheets) : (int)(s - cl.worldmodel->surfaces);
}

static void FreeSheets (void)
{
	int		i;

	for (i=0 ; i<numsheets ; i++)
		free (sheets[i].tris);
	numsheets = sheetasked = 0;
}

// a triangle's plane, facing as its corners do; false for one with no width
static qboolean TrianglePlane (const q3scene_t *scene, const int *v, vec3_t n, float *dist)
{
	const q3vert_t	*a = &scene->verts[v[0]], *b = &scene->verts[v[1]], *c = &scene->verts[v[2]];
	vec3_t	e1, e2;
	float	facing;

	VectorSubtract (b->xyz, a->xyz, e1);
	VectorSubtract (c->xyz, a->xyz, e2);
	CrossProduct (e1, e2, n);
	if (VectorNormalize (n) < 0.01f)
		return false;
	facing = DotProduct (n, a->normal) + DotProduct (n, b->normal) + DotProduct (n, c->normal);
	if (facing < 0)
		VectorScale (n, -1, n);
	*dist = DotProduct (n, a->xyz);
	return true;
}

static void SheetAxes (const vec3_t n, vec3_t s, vec3_t t)
{
	vec3_t	up = {0, 0, 1}, way;

	if (fabs (n[2]) > 0.9f)
		VectorSet (up, 1, 0, 0);
	VectorCopy (n, way);
	CrossProduct (up, way, s);
	VectorNormalize (s);
	CrossProduct (way, s, t);
}

// whether a triangle's own bounds along a sheet's axes meet one of its cells
static qboolean InCell (const q3scene_t *scene, const int *v, const vec3_t s, const vec3_t t, int cs, int ct)
{
	float	lo[2] = {1e30f, 1e30f}, hi[2] = {-1e30f, -1e30f}, at[2];
	int		i, k;

	for (i=0 ; i<3 ; i++)
	{
		at[0] = DotProduct (scene->verts[v[i]].xyz, s);
		at[1] = DotProduct (scene->verts[v[i]].xyz, t);
		for (k=0 ; k<2 ; k++)
		{
			lo[k] = fminf (lo[k], at[k]);
			hi[k] = fmaxf (hi[k], at[k]);
		}
	}
	return hi[0] > cs * SHEET_UNITS && lo[0] < (cs + 1) * SHEET_UNITS && hi[1] > ct * SHEET_UNITS && lo[1] < (ct + 1) * SHEET_UNITS;
}

static qboolean Markable (const q3scene_t *scene, int surface)
{
	return scene->surfaces[surface].fog < 0 && scene->surfaces[surface].face < 0 && R_Quake3Solid (surface);
}

static sheet_t *FindSheet (const q3scene_t *scene, int model, vec3_t n, float dist, vec3_t s, vec3_t t, int cs, int ct)
{
	const q3surface_t	*f;
	sheet_t	*sh, built;
	vec3_t	on;
	float	d;
	int		i, j, k, slot, v[3], room = 0, (*more)[3];

	for (i=0, sh=sheets ; i<numsheets ; i++, sh++)
		if (sh->model == model && fabs (sh->plane.dist - dist) < 0.06f && sh->surf.texturemins[0] == cs * MARK_EXTENT
			&& sh->surf.texturemins[1] == ct * MARK_EXTENT && DotProduct (sh->plane.normal, n) > 0.99999f)
			return sh;
	if (abs (cs) > 60 || abs (ct) > 60)	// a face's texturemins are shorts
		return NULL;
	slot = numsheets;
	if (slot == MAX_SHEETS)
	{	// Reuse a sheet whose marks have faded, unless this mark is about to paint it.
		for (slot=0 ; slot<numsheets ; slot++)
		{
			if (surftable[worldsurfs + slot] >= 0)
				continue;
			for (j=0 ; j<numcands && cands[j].s != &sheets[slot].surf ; j++)
				;
			if (j == numcands)
				break;
		}
		if (slot == numsheets)
			return NULL;
	}
	sh = &built;
	memset (sh, 0, sizeof(*sh));
	VectorSet (sh->mins, 1e30f, 1e30f, 1e30f);
	VectorSet (sh->maxs, -1e30f, -1e30f, -1e30f);
	for (i=0, f=scene->surfaces+scene->models[model][0] ; i<scene->models[model][1] ; i++, f++)
	{
		if (!Markable (scene, f - scene->surfaces))
			continue;
		for (k=0 ; k<3 ; k++)
			on[k] = n[k] > 0 ? f->maxs[k] : f->mins[k];
		if (DotProduct (on, n) < dist - 0.1f)
			continue;
		for (k=0 ; k<3 ; k++)
			on[k] = n[k] > 0 ? f->mins[k] : f->maxs[k];
		if (DotProduct (on, n) > dist + 0.1f)
			continue;
		for (j=0 ; j+2<f->numindexes ; j+=3)
		{
			for (k=0 ; k<3 ; k++)
				v[k] = f->firstvert + scene->indexes[f->firstindex + j + k];
			for (k=0 ; k<3 && fabs (DotProduct (scene->verts[v[k]].xyz, n) - dist) < 0.1f ; k++)
				;
			if (k < 3 || !TrianglePlane (scene, v, on, &d) || DotProduct (on, n) < 0.9999f || !InCell (scene, v, s, t, cs, ct))
				continue;
			if (sh->numtris == room)
			{
				more = realloc (sh->tris, (room = room ? room * 2 : 4) * sizeof(*more));
				if (!more)
				{
					free (sh->tris);
					return NULL;
				}
				sh->tris = more;
			}
			for (k=0 ; k<3 ; k++)
			{
				sh->tris[sh->numtris][k] = v[k];
				sh->mins[0] = fminf (sh->mins[0], scene->verts[v[k]].xyz[0]);
				sh->mins[1] = fminf (sh->mins[1], scene->verts[v[k]].xyz[1]);
				sh->mins[2] = fminf (sh->mins[2], scene->verts[v[k]].xyz[2]);
				sh->maxs[0] = fmaxf (sh->maxs[0], scene->verts[v[k]].xyz[0]);
				sh->maxs[1] = fmaxf (sh->maxs[1], scene->verts[v[k]].xyz[1]);
				sh->maxs[2] = fmaxf (sh->maxs[2], scene->verts[v[k]].xyz[2]);
			}
			sh->numtris++;
		}
	}
	if (!sh->numtris)
		return NULL;
	sh = &sheets[slot];
	if (slot < numsheets)
		free (sh->tris);
	else
		numsheets++;
	*sh = built;
	sh->model = model;
	VectorCopy (n, sh->plane.normal);
	sh->plane.dist = dist;
	VectorScale (s, SHEET_SCALE, sh->tex.vecs[0]);
	VectorScale (t, SHEET_SCALE, sh->tex.vecs[1]);
	sh->surf.plane = &sh->plane;
	sh->surf.texinfo = &sh->tex;
	sh->surf.texturemins[0] = cs * MARK_EXTENT;
	sh->surf.texturemins[1] = ct * MARK_EXTENT;
	sh->surf.extents[0] = sh->surf.extents[1] = MARK_EXTENT;
	sh->surf.light.grey = &sheetgrey;
	return sh;
}

// the nearest point of a triangle to one on its plane; how far
static float NearestOnTriangle (const float *const v[3], const vec3_t n, const vec3_t q, vec3_t out)
{
	vec3_t	ab, x, e;
	float	t, d, best = 1e30f;
	int		i, k, inside = 0;

	for (i=0 ; i<3 ; i++)
	{
		VectorSubtract (v[(i + 1) % 3], v[i], ab);
		VectorSubtract (q, v[i], x);
		CrossProduct (ab, x, e);
		inside |= DotProduct (e, n) >= 0 ? 1 : 2;
		t = DotProduct (x, ab) / (DotProduct (ab, ab) + 1e-6f);
		t = t < 0 ? 0 : t > 1 ? 1 : t;
		for (k=0 ; k<3 ; k++)
			e[k] = v[i][k] + t * ab[k];
		VectorSubtract (e, q, x);
		d = DotProduct (x, x);
		if (d < best)
		{
			best = d;
			VectorCopy (e, out);
		}
	}
	if (inside != 3)
	{
		VectorCopy (q, out);
		return 0;
	}
	return sqrtf (best);
}

// a face as a mark sees it, false if it can't take one: sky, liquids,
// those without a lightmap and any too wide for a table
static qboolean Candidate (msurface_t *s, int target, candidate_t *c)
{
	mtexinfo_t	*tex = s->texinfo;
	mark_t		*m = &targets[target].m;
	vec3_t		sv, tv, c0, c1, c2;
	float		det;

	if ((s->flags & (SURF_DRAWSKY | SURF_DRAWTURB | SURF_DRAWGLASS)) || (tex->flags & TEX_SPECIAL) || !s->light.grey
		|| s->extents[0] <= 0 || s->extents[1] <= 0 || s->extents[0] > MARK_EXTENT || s->extents[1] > MARK_EXTENT)
		return false;
	VectorCopy (s->plane->normal, c->n);
	c->dist = s->plane->dist;
	if (s->flags & SURF_PLANEBACK)
	{
		VectorScale (c->n, -1, c->n);
		c->dist = -c->dist;
	}
	c->pd = DotProduct (m->org, c->n) - c->dist;
	if (c->pd < -1 || c->pd > (m->kind == MARK_WELD ? 1 : m->reach))
		return false;
	if ((m->hint[0] || m->hint[1] || m->hint[2]) && DotProduct (c->n, m->hint) < (SheetOf (s) ? SHEET_HINT : 0.9f))
		return false;

	// a texel's place: solve for the point on the face with that s and t
	VectorCopy (tex->vecs[0], sv);
	VectorCopy (tex->vecs[1], tv);
	CrossProduct (tv, c->n, c0);
	CrossProduct (c->n, sv, c1);
	CrossProduct (sv, tv, c2);
	det = DotProduct (sv, c0);
	if (fabs (det) < 1e-6f)
		return false;
	VectorScale (c0, 1 / det, c->a);
	VectorScale (c1, 1 / det, c->b);
	VectorScale (c2, c->dist / det, c->o);
	VectorMA (c->o, -tex->vecs[0][3], c->a, c->o);
	VectorMA (c->o, -tex->vecs[1][3], c->b, c->o);
	VectorMA (sv, -DotProduct (sv, c->n), c->n, c->sgrad);
	VectorMA (tv, -DotProduct (tv, c->n), c->n, c->tgrad);
	c->s = s;
	c->target = target;
	return true;
}

static void AddCandidate (msurface_t *s, int target)
{
	if (numcands < MAX_CANDIDATES && Candidate (s, target, &cands[numcands]))
		numcands++;
}

// the world's faces whose planes pass within r of p
static void GatherWorld (mnode_t *node, vec3_t p, float r)
{
	msurface_t	*s;
	float		d;
	int			i;

	while (node->contents >= 0)
	{
		d = DotProduct (p, node->plane->normal) - node->plane->dist;
		if (d > r)
			node = node->children[0];
		else if (d < -r)
			node = node->children[1];
		else
		{
			s = cl.worldmodel->surfaces + node->firstsurface;
			for (i=0 ; i<node->numsurfaces ; i++, s++)
				AddCandidate (s, 0);
			GatherWorld (node->children[0], p, r);
			node = node->children[1];
		}
	}
}

// the sheets over what a mark of a Quake III map's model reaches, made as they're wanted
static void GatherSheets (int model, int target)
{
	const q3scene_t		*scene = cl.worldmodel->quake3;
	const q3surface_t	*f;
	mark_t			*m = &targets[target].m;
	const float		*corners[3];
	sheet_t	*sh;
	vec3_t	n, s, t, q, on;
	float	r = m->reach + 1, dist, pd, ds, dt;
	int		i, j, k, v[3], cs, ct;

	if (!sheets || model < 0 || model >= scene->nummodels)
		return;
	sheetasked++;
	for (i=0, f=scene->surfaces+scene->models[model][0] ; i<scene->models[model][1] ; i++, f++)
	{
		for (k=0 ; k<3 ; k++)
			if (m->org[k] < f->mins[k] - r || m->org[k] > f->maxs[k] + r)
				break;
		if (k < 3 || !Markable (scene, f - scene->surfaces))
			continue;
		for (j=0 ; j+2<f->numindexes ; j+=3)
		{
			for (k=0 ; k<3 ; k++)
			{
				v[k] = f->firstvert + scene->indexes[f->firstindex + j + k];
				corners[k] = scene->verts[v[k]].xyz;
			}
			if (!TrianglePlane (scene, v, n, &dist))
				continue;
			pd = DotProduct (m->org, n) - dist;
			if (pd < -1 || pd > r || ((m->hint[0] || m->hint[1] || m->hint[2]) && DotProduct (n, m->hint) < SHEET_HINT))
				continue;
			VectorMA (m->org, -pd, n, q);
			if (NearestOnTriangle (corners, n, q, on) > r)
				continue;
			SheetAxes (n, s, t);
			ds = DotProduct (q, s);
			dt = DotProduct (q, t);
			for (cs=floorf ((ds - r) / SHEET_UNITS) ; cs<=floorf ((ds + r) / SHEET_UNITS) ; cs++)
				for (ct=floorf ((dt - r) / SHEET_UNITS) ; ct<=floorf ((dt + r) / SHEET_UNITS) ; ct++)
				{
					if (!InCell (scene, v, s, t, cs, ct))
						continue;
					sh = FindSheet (scene, model, n, dist, s, t, cs, ct);
					if (!sh || sh->asked == sheetasked)
						continue;
					sh->asked = sheetasked;
					AddCandidate (&sh->surf, target);
				}
		}
	}
}

// the faces near a mark: the world's, and those of the brush entities whose
// bounds it reaches
static void Gather (mark_t *m)
{
	entity_t	*e;
	model_t		*mod;
	msurface_t	*s;
	vec3_t		d;
	float		r;
	int			i, k;

	numtargets = 1;
	numcands = 0;
	targets[0].ent = NULL;
	targets[0].m = *m;
	if (cl.worldmodel->quake3)
		GatherSheets (0, 0);
	else
		GatherWorld (cl.worldmodel->nodes, m->org, m->reach + 1);

	for (i=1, e=cl_entities+1 ; i<cl.num_entities && numtargets<MAX_TARGETS ; i++, e++)
	{
		mod = e->model;
		if (!mod || mod->type != mod_brush || mod->name[0] != '*' || e->msgtime != cl.mtime[0])
			continue;
		VectorSubtract (m->org, e->origin, d);
		r = m->reach + 2;
		for (k=0 ; k<3 ; k++)
			if (d[k] < mod->mins[k] - r || d[k] > mod->maxs[k] + r)
				break;
		if (k < 3 && !(e->angles[0] || e->angles[1] || e->angles[2]))
			continue;
		if (k < 3 && Length (d) > mod->radius + r)
			continue;
		targets[numtargets].ent = e;
		targets[numtargets].m = *m;
		IntoEntity (e, m->org, targets[numtargets].m.org, true);
		IntoEntity (e, m->other, targets[numtargets].m.other, true);
		IntoEntity (e, m->dir, targets[numtargets].m.dir, false);
		IntoEntity (e, m->hint, targets[numtargets].m.hint, false);
		s = mod->surfaces + mod->firstmodelsurface;
		for (k=0 ; k<mod->nummodelsurfaces ; k++, s++)
			AddCandidate (s, numtargets);
		if (cl.worldmodel->quake3)
			GatherSheets (atoi (mod->name + 1), numtargets);
		numtargets++;
	}
}

// the nearest point of a face's polygon to p, on its plane; how far
static float NearestOnFace (candidate_t *c, vec3_t p, vec3_t out)
{
	glpoly_t	*poly = c->s->polys;
	float		*a, *b, t, d, best;
	vec3_t		q, e, x, ab;
	int			i, inside;
	sheet_t		*sh = SheetOf (c->s);
	const float	*corners[3];

	VectorMA (p, -c->pd, c->n, q);
	if (sh)
	{
		best = 1e30f;
		for (i=0 ; i<sh->numtris ; i++)
		{
			for (inside=0 ; inside<3 ; inside++)
				corners[inside] = cl.worldmodel->quake3->verts[sh->tris[i][inside]].xyz;
			d = NearestOnTriangle (corners, c->n, q, x);
			if (d < best)
			{
				best = d;
				VectorCopy (x, out);
			}
		}
		return sqrt (best * best + c->pd * c->pd);
	}
	if (!poly || poly->numverts < 3)
	{
		VectorCopy (q, out);
		return fabs (c->pd);
	}
	inside = 0;
	best = 1e30f;
	for (i=0 ; i<poly->numverts ; i++)
	{
		a = poly->verts[i];
		b = poly->verts[(i + 1) % poly->numverts];
		VectorSubtract (b, a, ab);
		VectorSubtract (q, a, x);
		CrossProduct (ab, x, e);
		inside |= DotProduct (e, c->n) >= 0 ? 1 : 2;
		t = DotProduct (x, ab) / (DotProduct (ab, ab) + 1e-6f);
		t = t < 0 ? 0 : t > 1 ? 1 : t;
		VectorMA (a, t, ab, x);
		d = VectorDistanceSquared (x, q);
		if (d < best)
		{
			best = d;
			VectorCopy (x, out);
		}
	}
	if (inside != 3)
	{
		VectorCopy (q, out);
		return fabs (c->pd);
	}
	return sqrt (best + c->pd * c->pd);
}

// whether nothing solid stands between a and b, in the world
static qboolean Clear (vec3_t a, vec3_t b)
{
	trace_t	trace;

	memset (&trace, 0, sizeof(trace));
	trace.fraction = 1;
	trace.allsolid = true;
	VectorCopy (b, trace.endpos);
	CL_TraceWorld (a, b, &trace);
	return trace.fraction == 1 && !trace.allsolid && !trace.startsolid;
}

/*
=============================================================================

WHAT A MARK LOOKS LIKE

Each texel takes the mark at its centre, in Quake's palette: soot and
char in its darkest greys and browns, blood in its reds, a weld's heat
along its fire.

=============================================================================
*/

/*
A spray's or a spatter's drops, laid out from its seed before it's painted:
a few close round its middle that show however small it is, and more out
to its edge that show as it's bigger.
*/
typedef struct
{
	float	x, y;			// its middle, from the mark's, along the face's axes
	float	ax, ay;			// the way it's drawn out
	float	len, wid;		// half its length that way and across
	float	share;			// how much of the shape must show for it to
	byte	index;			// a spray's red; a spatter's crust
} drop_t;

#define	MAX_DROPS		32
#define	SPRAY_REACH		28		// how far out a spray's drops go
#define	SPATTER_REACH	26		// and a spatter's

static drop_t	shapedrops[MAX_DROPS];
static int		numshapedrops;
static unsigned	shapeseed;

static float ShapeRand (void)
{
	shapeseed ^= shapeseed << 13;
	shapeseed ^= shapeseed >> 17;
	shapeseed ^= shapeseed << 5;
	return (shapeseed >> 8) * (1.0f / 16777216.0f);
}

// a player's wound: a fine spray, its first six drops apart round it
static void SprayShape (int seed)
{
	drop_t	*d;
	float	towards, out, angle;
	int		k;

	shapeseed = seed * 2654435761u + 1;
	towards = ShapeRand () * 2 * M_PI;
	numshapedrops = 20 + (int)(ShapeRand () * 13);
	for (k=0, d=shapedrops ; k<numshapedrops ; k++, d++)
	{
		if (k < 6)
		{
			out = 3 + k * 2;
			angle = towards + k * M_PI / 3;
			d->share = 0.01f;
		}
		else
		{
			out = sqrt (ShapeRand ()) * SPRAY_REACH;
			angle = towards + (ShapeRand () - ShapeRand ()) * M_PI;
			d->share = 0.025f + ShapeRand () * 0.125f;
		}
		d->ax = cos (angle);
		d->ay = sin (angle);
		d->x = d->ax * out;
		d->y = d->ay * out;
		d->len = 1.25f + ShapeRand () * 0.5f;
		d->wid = 0.95f + ShapeRand () * 0.3f;
		d->index = 69 + (int)(ShapeRand () * 5);
	}
}

// lava or slime thrown onto a wall: round drops, each a blob where it
// landed, not a streak
static void SpatterShape (int seed, qboolean slime)
{
	drop_t	*d;
	float	out, angle;
	int		k;

	shapeseed = seed * 2654435761u + 7;
	numshapedrops = 16 + (int)(ShapeRand () * 11);
	for (k=0, d=shapedrops ; k<numshapedrops ; k++, d++)
	{
		if (k < 5)
		{
			out = 2 + k * 2.5f;
			angle = k * 2 * M_PI / 5 + (ShapeRand () - 0.5f) * 0.8f;
			d->len = 0.8f + ShapeRand () * 1.4f;
			d->share = 0.01f;
		}
		else
		{
			out = sqrt (ShapeRand ()) * SPATTER_REACH;
			angle = ShapeRand () * 2 * M_PI;
			d->len = 0.8f + ShapeRand () * 0.8f;
			d->share = 0.025f + ShapeRand () * 0.125f;
		}
		d->x = cos (angle) * out;
		d->y = sin (angle) * out;
		d->ax = 1;
		d->ay = 0;
		d->wid = d->len;
		d->index = slime ? 51 + (int)(ShapeRand () * 5) : 1 + (int)(ShapeRand () * 4);	// lava's crust dark, slime's dried green
	}
}

// how far into the nearest drop of the shape that shows a point is: 1 at
// a middle, 0 at an edge, below 0 outside them all
static float InDrop (float u, float v, float showing, drop_t **which)
{
	drop_t	*d, *best = NULL;
	float	ou, ov, f, w, r, in = -1;
	int		k;

	for (k=0, d=shapedrops ; k<numshapedrops ; k++, d++)
	{
		if (d->share > showing)
			continue;
		ou = u - d->x;
		ov = v - d->y;
		f = (ou * d->ax + ov * d->ay) / d->len;
		w = (ou * d->ay - ov * d->ax) / d->wid;
		r = f * f + w * w;
		if (r <= 1 && 1 - sqrt (r) > in)
		{
			in = 1 - sqrt (r);
			best = d;
		}
	}
	*which = best;
	return in;
}

// a texel of a drop of lava or slime, in its own layer
static void PaintSpatterTexel (int surf, int i, int j, int stain, int glow, float cover)
{
	spatter_t	*sp = &spatters[paintowner - 1];
	marktile_t	*k;
	byte		*p;
	int			t, n;

	k = TileFor (surf, i / MARK_TILE, j / MARK_TILE);
	if (!k)
		return;
	t = k - tiles;
	for (n=0 ; n<sp->numtiles && sp->tiles[n] != t ; n++)
		;
	if (n == sp->numtiles)
	{
		if (n == SPATTER_TILES)
			return;		// it couldn't be cleared again
		sp->tiles[sp->numtiles++] = t;
	}
	p = k->texels[LAYER_SPATTER] + ((j % MARK_TILE) * MARK_TILE + i % MARK_TILE) * 4;
	p[0] = stain;
	p[1] = glow;
	p[2] = paintowner;
	p[3] = cover * 255 + 0.5f;
}

/*
A texel a weld's stroke reaches: burned deeper the nearer it is to the
stroke's line, and a little more or less as the face is rough there, so
its edge is ragged; white-hot in from its edge, unless it's hotter still
*/
static void WeldTexel (candidate_t *c, mark_t *m, vec3_t q, int surf, int i, int j, vec3_t w)
{
	marktile_t	*k;
	weldblock_t	*b;
	vec3_t		o, along, x;
	float		len2, f, share, fall, heat;
	int			n;

	VectorMA (m->other, -(DotProduct (m->other, c->n) - c->dist), c->n, o);
	VectorSubtract (o, q, along);
	VectorSubtract (w, q, x);
	len2 = DotProduct (along, along);
	f = len2 > 0 ? DotProduct (x, along) / len2 : 0;
	f = f < 0 ? 0 : f > 1 ? 1 : f;
	VectorMA (x, -f, along, x);
	share = (Length (x) + (WeldGrain (surf, i, j) - 0.5f) * 1.5f) / m->burn;
	if (share >= 1)
		return;
	k = TileFor (surf, i / MARK_TILE, j / MARK_TILE);
	if (!k || (k->weld < 0 && !NewWeld (k)))
		return;
	b = &weldblocks[k->weld];
	b->used = cl.time;
	n = (j % MARK_TILE) * MARK_TILE + i % MARK_TILE;
	fall = 1 - (share > 0 ? share : 0);
	b->burnt[n] += m->depth * fall * fall;
	if (b->burnt[n] > 1)
		b->burnt[n] = 1;
	if (share < WELD_HOTSHARE)
	{
		f = (share > 0 ? share : 0) / WELD_HOTSHARE;
		heat = 1 - f * f;
		if (heat > b->heat[n])
			b->heat[n] = heat;
	}
}

// A wash can only thin existing blood. Never allocate a tile for water
// or refresh the age of a stain, scorch or weld.
static void ThinBlood (int surf, int i, int j, float amount)
{
	int t, x;
	byte *alpha;

	if (surftable[surf] < 0)
		return;
	t = GetEntry (surftable[surf], i / MARK_TILE, j / MARK_TILE);
	if (t < 0)
		return;
	x = (j % MARK_TILE) * MARK_TILE + i % MARK_TILE;
	alpha = &tiles[t].texels[LAYER_BLOOD][4*x + 3];
	if (*alpha && amount > 0)
	{
		*alpha = *alpha * (1 - amount);
		SetDirty (t);
	}
}

static void MarkTexel (candidate_t *c, mark_t *m, vec3_t q, vec3_t e1, vec3_t e2, int i, int j, vec3_t w)
{
	int		surf = SurfNumber (c->s);
	vec3_t	off, d3;
	float	u, v, d, f, edge, cover, h, facing, x, y, stretch;
	int		index;
	drop_t	*drop;

	VectorSubtract (w, q, off);
	u = DotProduct (off, e1);
	v = DotProduct (off, e2);
	d = sqrt (u * u + v * v);
	h = Hash (i, j, m->seed);

	switch (m->kind)
	{
	case MARK_HOLE:		// a pellet's: a black hole, a dark rim, chips round it
		if (d < 0.8f * m->size)
			PaintTexel (surf, i, j, LAYER_MARKS, 0, 0.95f, 0, PAINT_OVER);
		else if (d < 1.7f * m->size)
			PaintTexel (surf, i, j, LAYER_MARKS, 2, 0.6f * (0.6f + 0.4f * h), 0, PAINT_OVER);
		else if (d < 2.5f * m->size && h > 0.65f)
			PaintTexel (surf, i, j, LAYER_MARKS, 4, 0.35f, 0, PAINT_OVER);
		break;

	case MARK_PIT:		// a nail's: smaller and shallower
	case MARK_BIGPIT:
		f = m->kind == MARK_BIGPIT ? 1.25f : 1;
		if (d < 0.7f * f)
			PaintTexel (surf, i, j, LAYER_MARKS, 1, 0.9f, 0, PAINT_OVER);
		else if (d < 1.4f * f)
			PaintTexel (surf, i, j, LAYER_MARKS, 3, 0.45f * h, 0, PAINT_OVER);
		break;

	case MARK_ACID:		// a scrag's spit: a dark green stain
		edge = m->size * (0.7f + 0.4f * Noise (u * 0.7f, v * 0.7f, m->seed));
		if (d < edge)
			PaintTexel (surf, i, j, LAYER_MARKS, 186 + (int)(h * 3), 0.55f * (1 - d / edge) + 0.25f, 0, PAINT_OVER);
		break;

	case MARK_SCORCH:	// a blast's soot: charred in the middle, thinning out in patches
	case MARK_BURN:		// a death knight's spike: the same, small
	case MARK_TAR:		// a tarbaby's: a dark stain
		VectorSubtract (m->org, w, d3);
		x = VectorNormalize (d3);
		edge = m->reach * (0.7f + 0.3f * Noise (u * 0.1f, v * 0.1f, m->seed));
		f = 1 - x / edge;
		if (f <= 0)
			break;
		// a face the blast meets edge on takes less of it
		facing = DotProduct (d3, c->n);
		facing = 0.55f + 0.45f * (facing < 0 ? 0 : facing);
		f *= 0.75f + 0.5f * Noise (u * 0.3f, v * 0.3f, m->seed + 1);
		cover = (f * 2 > 1 ? 1 : f * 2) * facing * 0.95f;
		if (m->kind == MARK_SCORCH && ENHANCED (r_blood) > 0)
			ThinBlood (surf, i, j, cover * 0.8f);
		if (m->kind == MARK_TAR)
			index = 154 + (int)(h * 3);
		else if (f > 0.55f || SheetOf (c->s))	// smoothed, a step in it would show
			index = 0;
		else
			index = h > 0.8f ? 97 : 1 + (h > 0.4f);		// soot, burnt brown here and there
		PaintTexel (surf, i, j, LAYER_MARKS, index, cover, 0, PAINT_OVER);
		break;

	case MARK_WELD:		// a stroke of lightning's
		WeldTexel (c, m, q, surf, i, j, w);
		break;

	case MARK_SPLAT:	// a drop of blood, drawn out the way it flew
		VectorMA (m->dir, -DotProduct (m->dir, c->n), c->n, d3);
		f = VectorNormalize (d3);
		x = d;
		y = 0;
		if (f > 0.2f)
		{
			stretch = 1 / (fabs (DotProduct (m->dir, c->n)) > 0.33f ? fabs (DotProduct (m->dir, c->n)) : 0.33f);
			x = DotProduct (off, d3);
			y = sqrt (d * d - x * x > 0 ? d * d - x * x : 0);
			x /= stretch;
			d = sqrt (x * x + y * y);
		}
		edge = m->size * (0.75f + 0.35f * Noise (u * 0.8f, v * 0.8f, m->seed));
		if (d < edge)
			PaintTexel (surf, i, j, LAYER_BLOOD, 69 + (int)(h * 6), 0.88f, 0, PAINT_OVER);
		break;

	case MARK_WASH:
		if (d < m->size)
			ThinBlood (surf, i, j, 0.35f * (1 - d / m->size));
		break;

	case MARK_POOL:		// blood spread under something at rest, darker deep in
		// Advance the rim without filling washed or scorched texels back in.
		f = 0.78f + 0.3f * Noise (u * 0.15f, v * 0.15f, m->seed);
		if (d >= m->previous * f && d < m->size * f)
			PaintTexel (surf, i, j, LAYER_BLOOD, d < m->depth * f * 0.6f ? 69 + (int)(h * 3) : 71 + (int)(h * 4), 0.93f, 0, PAINT_OVER);
		break;

	case MARK_DRIP:		// a thread of blood running down
		if (d < m->size)
			PaintTexel (surf, i, j, LAYER_BLOOD, 70 + (int)(h * 4), 0.75f, 0, PAINT_OVER);
		break;

	case MARK_SPRAY:	// a wound's fine spray, more of its drops the harder the hit
		if (InDrop (u, v, m->size, &drop) >= 0)
			PaintTexel (surf, i, j, LAYER_BLOOD, drop->index + (h > 0.7f) - (h < 0.3f), 0.68f, 0, PAINT_OVER);
		break;

	case MARK_SPATTER:	// lava's or slime's drops: hottest in each middle
		f = InDrop (u, v, m->size, &drop);
		if (f < 0)
			break;
		if (spatters[paintowner - 1].slime)	// a bright grey slime's colour tints
			index = 12 + (int)(f * 3 + 0.5f);
		else				// lava: the palette's fire
			index = 229 + (int)(f * 9 + 0.5f);
		PaintSpatterTexel (surf, i, j, drop->index + (h > 0.5f), index > 239 ? 239 : index, 0.75f);
		break;
	}
}

// the texels of a face a mark reaches: q is its centre on the face
static void PaintFace (candidate_t *c, mark_t *m, vec3_t q)
{
	msurface_t	*s = c->s;
	mtexinfo_t	*tex = s->texinfo;
	float		sq, tq, so, to, rs, rt, st, tt;
	vec3_t		e1, e2, w, o;
	int			i, j, i0, i1, j0, j1;

	sq = so = DotProduct (q, tex->vecs[0]) + tex->vecs[0][3];
	tq = to = DotProduct (q, tex->vecs[1]) + tex->vecs[1][3];
	rs = m->reach * Length (c->sgrad) + 1;
	rt = m->reach * Length (c->tgrad) + 1;
	if (m->kind == MARK_WELD)
	{	// a weld's stroke, from one end to the other, as far as it burns
		VectorMA (m->other, -(DotProduct (m->other, c->n) - c->dist), c->n, o);
		so = DotProduct (o, tex->vecs[0]) + tex->vecs[0][3];
		to = DotProduct (o, tex->vecs[1]) + tex->vecs[1][3];
		rs = m->burn * Length (c->sgrad) + 1;
		rt = m->burn * Length (c->tgrad) + 1;
	}
	i0 = (int)floor ((sq < so ? sq : so) - rs) - s->texturemins[0];
	i1 = (int)floor ((sq > so ? sq : so) + rs) - s->texturemins[0];
	j0 = (int)floor ((tq < to ? tq : to) - rt) - s->texturemins[1];
	j1 = (int)floor ((tq > to ? tq : to) + rt) - s->texturemins[1];
	if (i0 < 0)
		i0 = 0;
	if (j0 < 0)
		j0 = 0;
	if (i1 >= s->extents[0])
		i1 = s->extents[0] - 1;
	if (j1 >= s->extents[1])
		j1 = s->extents[1] - 1;
	if (i0 > i1 || j0 > j1)
		return;

	// the face's own axes, for the marks' shapes
	VectorCopy (c->sgrad, e1);
	if (VectorNormalize (e1) < 1e-6f)
		return;
	CrossProduct (c->n, e1, e2);

	for (j=j0 ; j<=j1 ; j++)
	{
		tt = s->texturemins[1] + j + 0.5f;
		for (i=i0 ; i<=i1 ; i++)
		{
			st = s->texturemins[0] + i + 0.5f;
			VectorMA (c->o, st, c->a, w);
			VectorMA (w, tt, c->b, w);
			MarkTexel (c, m, q, e1, e2, i, j, w);
		}
	}
}

#define	FIND_ON		0		// the face it's on, and those in line with it
#define	FIND_AROUND	1		// every face it reaches in sight of it

/*
===============
PaintMark

A mark, in the world's frame; false if it found no face to go on
===============
*/
static qboolean PaintMark (mark_t *m, int find)
{
	candidate_t	*c, *best;
	target_t	*t;
	vec3_t		q, at, from, to;
	float		d, bestd;
	int			i;

	if (!cl.worldmodel || !MakeLayer ())
		return false;
	Gather (m);
	if (!numcands)
		return false;

	if (find == FIND_AROUND)
	{
		for (i=0, c=cands ; i<numcands ; i++, c++)
		{
			t = &targets[c->target];
			d = NearestOnFace (c, t->m.org, at);
			if (d > t->m.reach)
				continue;
			if (!t->ent)
			{	// in sight of the centre: walls between keep the rooms beyond clean
				VectorMA (at, 0.25f, c->n, to);
				VectorCopy (t->m.org, from);
				if (!Clear (from, to))
					continue;
			}
			VectorMA (t->m.org, -c->pd, c->n, q);
			PaintFace (c, &t->m, q);
		}
		return true;
	}

	// the face it's on: the nearest whose polygon its centre lies over
	best = NULL;
	bestd = 1e30f;
	for (i=0, c=cands ; i<numcands ; i++, c++)
	{
		t = &targets[c->target];
		d = NearestOnFace (c, t->m.org, at);
		VectorMA (t->m.org, -c->pd, c->n, q);
		if (VectorDistanceSquared (at, q) > 1)
			continue;
		if (fabs (c->pd) < bestd)
		{
			bestd = fabs (c->pd);
			best = c;
		}
	}
	if (!best)
		return false;
	for (i=0, c=cands ; i<numcands ; i++, c++)
	{
		if (c->target != best->target || (SheetOf (c->s) ? DotProduct (c->n, best->n) < 0.8f || fabs (c->pd - best->pd) > 2
			: DotProduct (c->n, best->n) < 0.999f || fabs (c->dist - best->dist) > 0.25f))
			continue;
		t = &targets[c->target];
		VectorMA (t->m.org, -c->pd, c->n, q);
		PaintFace (c, &t->m, q);
	}
	return true;
}

static void NewMark (mark_t *m, int kind, vec3_t org, float reach, float size)
{
	memset (m, 0, sizeof(*m));
	m->kind = kind;
	VectorCopy (org, m->org);
	m->reach = reach;
	m->size = size;
	m->seed = (int)(Rand () * 65536);
}

static qboolean InLiquid (vec3_t p)
{
	int		c = SV_HullPointContents (cl.worldmodel->hulls, 0, p);

	return c <= CONTENTS_WATER && c >= CONTENTS_LAVA;
}

static qboolean Solid (vec3_t p)
{
	return SV_HullPointContents (cl.worldmodel->hulls, 0, p) == CONTENTS_SOLID;
}

/*
=============================================================================

WEAPONS

=============================================================================
*/

/*
A pellet's or the axe's strike on a wall, as QuakeC traced it in a game
run here (R_MarkTrace): the way it went, and the point 4 units back along
it that QuakeC sends for its puff (TE_GUNSHOT)
*/
#define	MAX_STRIKES		64
#define	STRIKE_BACK		4		// how far back from the wall QuakeC sends it

typedef struct
{
	vec3_t		sent, dir;
	double		time;			// realtime; 0 matched already
	float		times;			// by which a powerup made it more
} strike_t;

static strike_t	strikes[MAX_STRIKES];
static int		nextstrike;

void R_MarkTrace (vec3_t start, vec3_t end, float times)
{
	strike_t	*s = &strikes[nextstrike];
	vec3_t		dir;

	VectorSubtract (end, start, dir);
	if (VectorNormalize (dir) == 0)
		return;
	nextstrike = (nextstrike + 1) % MAX_STRIKES;
	VectorCopy (dir, s->dir);
	VectorMA (end, -STRIKE_BACK, dir, s->sent);
	s->time = realtime;
	s->times = times;
}

/*
===============
Struck

Where the shot whose puff QuakeC sent at sent struck the wall, and the
wall's facing there: 4 units on along the way it went (as its trace had
it in a game run here, else from whoever's muzzle flashed), on the face
that way meets.  False if the way can't be told (the axe's, watched), or
meets no face there.  times: by which the shooter's Quad made it more
===============
*/
static qboolean Struck (vec3_t sent, vec3_t at, vec3_t normal, float *times)
{
	strike_t	*s;
	entity_t	*by;
	trace_t		trace;
	vec3_t		from, dir, end;
	float		d;
	int			i;

	VectorCopy (sent, from);
	for (i=0, s=strikes ; i<MAX_STRIKES ; i++, s++)
		if (s->time && realtime - s->time < 0.5 && VectorDistanceSquared (s->sent, sent) < 0.25f * 0.25f)
			break;
	if (i < MAX_STRIKES)
	{
		VectorCopy (s->sent, from);
		VectorCopy (s->dir, dir);
		*times = s->times;
		s->time = 0;
	}
	else if ((by = R_ShotFrom (sent, end)) != NULL)
	{
		*times = R_HasQuad (by - cl_entities) ? 4 : 1;
		VectorSubtract (sent, end, dir);
		if (VectorNormalize (dir) < 1)
			return false;
	}
	else
		return false;
	VectorMA (from, 2 * STRIKE_BACK, dir, end);
	if (!R_TraceSolid (from, end, &trace) || trace.fraction >= 1)
		return false;
	// 4 units on, on the face the way meets: along a face, a way off by a
	// little meets it far from where the shot did, but this stays close
	VectorMA (from, STRIKE_BACK, dir, at);
	d = DotProduct (at, trace.plane.normal) - DotProduct (trace.endpos, trace.plane.normal);
	if (fabs (d) > 1)
		return false;	// not the way it went
	VectorMA (at, -d, trace.plane.normal, at);
	VectorCopy (trace.plane.normal, normal);
	return true;
}

/*
===============
R_MarkShot

Where a shot struck a wall: a pellet's puff (TE_GUNSHOT, sent 4 units back
from the wall along the shot, so it's followed on to where it struck), a
nail's or a spike's.  What a shot digs out goes as its energy, so how wide
a mark is goes as the cube root of its damage, as super nails' pits are to
nails'
===============
*/
void R_MarkShot (vec3_t sent, int kind, float power)
{
	mark_t	m;
	vec3_t	org, at, normal;
	float	scale, wide, times = 1;

	if (ENHANCED (r_marks) <= 0 || !cl.worldmodel || InLiquid (sent))
		return;
	VectorCopy (sent, org);
	if (kind == MARK_HOLE && Struck (sent, at, normal, &times))
		VectorMA (at, 0.25f, normal, org);	// just off it, over the face it struck
	wide = cbrtf (power * times);
	switch (kind)
	{
	case MARK_HOLE:
		scale = fminf (2.0f, fmaxf (0.25f, r_impactmarkscale.value));
		NewMark (&m, kind, org, 6 * fmaxf (1, wide), scale * wide);
		break;
	case MARK_ACID:
		NewMark (&m, kind, org, 6, 3);
		break;
	case MARK_BURN:
		NewMark (&m, kind, org, 6, 1);
		m.reach = 5 * wide;
		break;
	default:
		NewMark (&m, kind, org, 4, 1);
		break;
	}
	if (kind == MARK_BURN)
		PaintMark (&m, FIND_AROUND);
	else
		PaintMark (&m, FIND_ON);
}

/*
===============
R_MarkBlast

A rocket's or grenade's explosion (or a tarbaby's): soot on every face it
reaches in sight of it, as far as r_marks says, and as the cube root of
its power, as a blast's reach goes
===============
*/
void R_MarkBlast (vec3_t org, int kind, float power)
{
	mark_t	m;
	float	scale = ENHANCED (r_marks);

	if (scale <= 0 || !cl.worldmodel || InLiquid (org))
		return;
	if (scale > 2)
		scale = 2;
	NewMark (&m, kind, org, (kind == MARK_TAR ? 28 : 44) * scale * cbrtf (power), 1);
	PaintMark (&m, FIND_AROUND);
}

/*
===============
R_MarkBeam

A lightning beam from start to end, sent each time it strikes, ten times a
second: where it ends on a wall it welds a stroke from where it last ended
there to where it ends now, so a beam swept along a wall leaves one
unbroken line, white-hot where it has just been and cooling to char.  The
faster it's swept, the thinner the line, as each strike spends the same
heat.  Round a corner, each face has the line for as far as it goes.  Each
strike spits a few sparks back along the beam; with r_particles, a shower
of them off the wall, marks or none (BeamShower).
===============
*/
#define	BEAM_GAP		0.25	// seconds: strikes further apart aren't one line
#define	BEAM_LONGEST	256		// units: nor are those further apart
#define	BEAM_SLOW		24		// a stroke this long or shorter burns deepest
#define	BEAM_SPARKS		3		// Quake's way, back along the beam
#define	BEAM_SHOWER		16		// with r_particles, the fewest a strike throws, and up to as many again

typedef struct
{
	vec3_t		end;		// where it last ended, on a face
	vec3_t		n;			// that face's normal
	entity_t	*ent;		// whose face, NULL for the world's
	double		time;		// 0 for none
} beamend_t;

static beamend_t	beamends[MAX_EDICTS];
static double		weldclock;		// since the welds last cooled

extern particle_t	*active_particles, *free_particles;

// a direction out of an entity's frame, as IntoEntity's turned back
static void OutOfEntity (entity_t *e, vec3_t v, vec3_t out)
{
	vec3_t	forward, right, up;
	int		k;

	if (!e || !(e->angles[0] || e->angles[1] || e->angles[2]))
	{
		VectorCopy (v, out);
		return;
	}
	AngleVectors (e->angles, forward, right, up);
	for (k=0 ; k<3 ; k++)
		out[k] = forward[k] * v[0] - right[k] * v[1] + up[k] * v[2];
}

// the face a beam ends on, facing back along it: where on it, its normal
// and whose it is; false for none, sky, or one under a liquid
static qboolean BeamFace (vec3_t end, vec3_t along, vec3_t at, vec3_t n, entity_t **ent)
{
	mark_t		m;
	candidate_t	*c, *best;
	target_t	*t;
	vec3_t		on, q;
	float		bestd;
	int			i;

	if (!MakeLayer ())
		return false;
	memset (&m, 0, sizeof(m));
	m.kind = MARK_WELD;
	VectorCopy (end, m.org);
	VectorCopy (along, m.dir);
	m.reach = 2;
	Gather (&m);
	best = NULL;
	bestd = 1e30f;
	for (i=0, c=cands ; i<numcands ; i++, c++)
	{
		t = &targets[c->target];
		if (DotProduct (c->n, t->m.dir) >= 0)
			continue;
		NearestOnFace (c, t->m.org, on);
		VectorMA (t->m.org, -c->pd, c->n, q);
		if (VectorDistanceSquared (on, q) > 1 || fabs (c->pd) >= bestd)
			continue;
		bestd = fabs (c->pd);
		best = c;
	}
	if (!best)
		return false;
	*ent = targets[best->target].ent;
	OutOfEntity (*ent, best->n, n);
	VectorMA (end, -best->pd, n, at);
	VectorMA (at, 2, n, q);
	return !InLiquid (q);
}

// a stroke of a weld from one point to another on a face, whose normal is n
static void Stroke (vec3_t from, vec3_t to, vec3_t n, float width)
{
	mark_t	m;
	vec3_t	d;
	float	len;

	VectorSubtract (to, from, d);
	VectorMA (d, -DotProduct (d, n), n, d);
	len = Length (d);
	NewMark (&m, MARK_WELD, from, len + 2 * width + 1, 1);
	VectorCopy (to, m.other);
	VectorCopy (n, m.hint);
	m.burn = 2 * width;
	m.depth = BEAM_SLOW / (len > 1 ? len : 1);
	if (m.depth < 0.5f)
		m.depth = 0.5f;
	if (m.depth > 1)
		m.depth = 1;
	PaintMark (&m, FIND_ON);
}

// a few of the palette's fire colours, spat back along the beam: as
// Quake's own puffs, with numbers of the marks' own
static void Sparks (vec3_t org, vec3_t along)
{
	particle_t	*p;
	int			i, k;

	for (i=0 ; i<BEAM_SPARKS && free_particles ; i++)
	{
		p = free_particles;
		free_particles = p->next;
		p->next = active_particles;
		active_particles = p;
		p->die = cl.time + 0.1 * (int)(Rand () * 5);
		p->color = 232 + (int)(Rand () * 8);
		p->type = pt_slowgrav;
		for (k=0 ; k<3 ; k++)
		{
			p->org[k] = org[k] + (int)(Rand () * 16) - 8;
			p->vel[k] = -along[k] * 5 * 15;
		}
	}
}

// with r_particles, a strike's shower of sparks off the wall where the beam
// ends: 16 to 32, thrown out of it and on the way the beam glances off,
// most of them up a little, at 140 to 440 units a second, white-hot and
// cooling through the fire's colours as they fly, falling and bouncing for
// a third of a second to a second (gl_part.c's embers); none off the sky or
// under a liquid, nor where the beam ends in the air
static void BeamShower (vec3_t end, vec3_t along)
{
	trace_t		trace;
	particle_t	*p;
	msurface_t	*s;
	vec3_t		a, b, n, out, at, d;
	float		speed, into;
	int			i, k, count;

	VectorMA (end, -4, along, a);
	VectorMA (end, 8, along, b);
	if (!R_TraceSolid (a, b, &trace) || trace.fraction >= 1 || trace.startsolid)
		return;
	if (((s = R_FaceOnLine (a, b)) && (s->flags & SURF_DRAWSKY)) || CL_WallKind (a, b) == WALL_SKY)
		return;
	VectorCopy (trace.plane.normal, n);
	VectorMA (trace.endpos, 1.5f, n, at);
	if (InLiquid (at))
		return;
	VectorMA (along, -2 * DotProduct (along, n), n, out);
	count = BEAM_SHOWER + (int)(Rand () * (BEAM_SHOWER + 1));
	for (i=0 ; i<count ; i++)
	{
		if (!(p = R_PartNew ()))
			break;
		for (k=0 ; k<3 ; k++)
			d[k] = out[k] * 0.5f + n[k] * 0.6f + Crand () * 0.55f;
		d[2] += 0.15f;
		into = DotProduct (d, n);
		if (into < 0.1f)
			VectorMA (d, 0.1f - into, n, d);
		VectorNormalize (d);
		speed = 140 + 300 * Rand ();
		for (k=0 ; k<3 ; k++)
		{
			p->org[k] = at[k] + Crand () * 1.5f;
			p->vel[k] = d[k] * speed;
		}
		p->color = 254;
		p->type = pt_slowgrav;
		p->style = ps_ember;
		p->die = cl.time + 0.35f + 0.6f * Rand ();
	}
}

void R_MarkBeam (int ent, vec3_t start, vec3_t end, model_t *model)
{
	beamend_t	*last = &beamends[(unsigned)ent % MAX_EDICTS];
	entity_t	*on;
	vec3_t		along, at, n, p;
	float		width, amount = ENHANCED (r_marks);

	if (!cl.worldmodel || !model || !strstr (model->name, "bolt"))
		return;
	VectorSubtract (end, start, along);
	if (VectorNormalize (along) == 0)
	{
		last->time = 0;
		return;
	}
	if (R_PartEnhanced ())
		BeamShower (end, along);
	if (amount <= 0 || !BeamFace (end, along, at, n, &on))
	{
		last->time = 0;
		return;
	}
	width = WeldWidth () * (amount < 1 ? amount : 1);
	if (width > 0)
	{
		if (last->time > 0 && cl.time >= last->time && cl.time - last->time < BEAM_GAP
			&& last->ent == on && VectorDistanceSquared (last->end, at) < BEAM_LONGEST * BEAM_LONGEST)
		{
			if (DotProduct (last->n, n) > 0.999f)
				Stroke (at, last->end, n, width);
			else
			{	// round a corner: each face has the line as far as it goes, and they meet where that ends
				VectorMA (at, -DotProduct (at, last->n) + DotProduct (last->end, last->n), last->n, p);
				Stroke (last->end, p, last->n, width);
				VectorMA (last->end, -DotProduct (last->end, n) + DotProduct (at, n), n, p);
				Stroke (at, p, n, width);
			}
		}
		else
			Stroke (at, at, n, width);
	}
	VectorCopy (at, last->end);
	VectorCopy (n, last->n);
	last->ent = on;
	last->time = cl.time;
	if (!R_PartEnhanced ())
		Sparks (end, along);
}

// the welds cooling, a step at a time: most of the way soon, as what's
// white-hot doesn't stay so for long; those gone cold are charred
static void CoolWelds (float dt)
{
	weldblock_t	*b;
	float		keep;
	qboolean	hot;
	int			i, n;

	weldclock += dt;
	if (weldclock < 1 / 30.0)
		return;
	keep = exp (-3 * weldclock / WeldCool ());
	weldclock = 0;
	for (i=0, b=weldblocks ; i<MAX_WELDBLOCKS ; i++, b++)
	{
		if (b->tile < 0)
			continue;
		hot = false;
		for (n=0 ; n<MARK_TILE*MARK_TILE ; n++)
		{
			if (b->heat[n] <= 0)
				continue;
			b->heat[n] *= keep;
			if (b->heat[n] < WELD_COLD)
				b->heat[n] = 0;
			else
				hot = true;
		}
		if (hot)
			SetDirty (b->tile);
		else
			BakeWeld (b);
	}
}

/*
=============================================================================

BLOOD

=============================================================================
*/

#define	MAX_DRIPS		128
#define	MAX_POOLS		64

typedef struct
{
	vec3_t	org;			// on the wall
	vec3_t	n;				// the wall's normal
	vec3_t	down;			// downhill along it
	vec3_t	painted;		// where it was last painted
	float	speed;			// units a second
	float	left;			// units it has to run
	int		seed;
} drip_t;

typedef struct
{
	vec3_t	org;			// on the floor
	vec3_t	n;
	double	born;
	double	painted;
	float	radius;
	float	size;			// how far it spreads in the end
	int		seed;
} pool_t;

static drip_t	drips[MAX_DRIPS];
static int		numdrips;
static pool_t	pools[MAX_POOLS];
static int		numpools;

#define	MAX_BLOODSEEN	16
static vec3_t	bloodseen[MAX_BLOODSEEN];	// where blood was let this frame
static int		numbloodseen;

static float BloodScale (void)
{
	float	b = ENHANCED (r_blood);

	return b > 2 ? 2 : b;
}

// a trace through the world: where it stops, and the face's normal
static qboolean Hit (vec3_t a, vec3_t b, vec3_t at, vec3_t n)
{
	trace_t	trace;

	memset (&trace, 0, sizeof(trace));
	trace.fraction = 1;
	trace.allsolid = true;
	VectorCopy (b, trace.endpos);
	CL_TraceWorld (a, b, &trace);
	if (trace.fraction >= 1 || trace.startsolid || trace.allsolid)
		return false;
	VectorCopy (trace.endpos, at);
	VectorCopy (trace.plane.normal, n);
	return true;
}

void R_WashBlood (vec3_t from, vec3_t to)
{
	mark_t m;
	vec3_t at, n;
	if (!numused || BloodScale () <= 0 || !Hit (from, to, at, n))
		return;
	NewMark (&m, MARK_WASH, at, 5, 4);
	VectorCopy (n, m.hint);
	VectorMA (at, 0.25f, n, m.org);
	PaintMark (&m, FIND_ON);
}

static void StartDrip (vec3_t org, vec3_t n, float amount)
{
	drip_t	*d;
	vec3_t	down = {0, 0, -1};

	if (numdrips == MAX_DRIPS || fabs (n[2]) > 0.7f)
		return;
	d = &drips[numdrips];
	VectorMA (down, -DotProduct (down, n), n, d->down);
	if (VectorNormalize (d->down) < 0.3f)
		return;
	VectorCopy (n, d->n);
	VectorMA (org, 0.25f, n, d->org);
	VectorCopy (d->org, d->painted);
	d->speed = 10 + 20 * amount * Rand ();
	d->left = (8 + 40 * Rand ()) * amount;
	d->seed = (int)(Rand () * 65536);
	numdrips++;
}

// a drop of blood that struck a face at org, flying along dir
static void Splat (vec3_t org, vec3_t n, vec3_t dir, float size, qboolean drips)
{
	mark_t	m;

	if (InLiquid (org))
		return;
	NewMark (&m, MARK_SPLAT, org, size * 3.2f + 1, size);
	VectorCopy (dir, m.dir);
	VectorCopy (n, m.hint);
	VectorMA (org, 0.25f, n, m.org);
	if (PaintMark (&m, FIND_ON) && drips && Rand () < 0.35f * BloodScale ())
		StartDrip (org, n, size / 3);
}

/*
===============
R_MarkBlood

Blood let from a hit (SpawnBlood's, colour 73), or a body bursting: drops
flung about it, more the more there is, splashing where they land
===============
*/
void R_MarkBlood (vec3_t org, vec3_t dir, int count)
{
	vec3_t	d, end, at, n, way;
	float	scale = BloodScale (), reach, size;
	int		i, drops;

	if (numbloodseen < MAX_BLOODSEEN)
	{
		VectorCopy (org, bloodseen[numbloodseen]);
		numbloodseen++;
	}
	if (scale <= 0 || !cl.worldmodel || InLiquid (org))
		return;
	VectorCopy (dir, way);
	VectorNormalize (way);
	drops = count * scale / 2;
	if (drops < 2)
		drops = 2;
	if (drops > 40)
		drops = 40;
	reach = 32 + count * 1.5f;
	if (reach > 128)
		reach = 128;
	for (i=0 ; i<drops ; i++)
	{
		d[0] = Crand () + way[0] * 0.6f;
		d[1] = Crand () + way[1] * 0.6f;
		d[2] = Crand () - 0.6f + way[2] * 0.6f;
		if (VectorNormalize (d) < 0.01f)
			continue;
		VectorMA (org, reach * (0.4f + 0.6f * Rand ()), d, end);
		if (!Hit (org, end, at, n))
			continue;
		size = 0.6f + 1.4f * Rand () + count / 64.0f;
		Splat (at, n, d, size > 3 ? 3 : size, count >= 16);
	}
}

/*
===============
R_MarkBloodTrail

A gib's or a bleeding body's trail from start to end: now and then a drop
falls from it to the floor
===============
*/
void R_MarkBloodTrail (vec3_t start, vec3_t end, qboolean slight)
{
	vec3_t	d, p, below, at, n;
	float	len, scale = BloodScale ();

	if (scale <= 0 || !cl.worldmodel)
		return;
	VectorSubtract (end, start, d);
	len = Length (d);
	if (len < 0.5f || Rand () > len / (slight ? 64 : 28) * scale)
		return;
	VectorMA (start, Rand (), d, p);
	if (InLiquid (p))
		return;
	VectorCopy (p, below);
	below[2] -= 512;
	if (!Hit (p, below, at, n))
		return;
	VectorSet (d, Crand () * 0.2f, Crand () * 0.2f, -1);
	Splat (at, n, d, 0.6f + 0.8f * Rand (), false);
}

/*
===============
R_MarkPool

Blood pooling on the floor under org (no further below it than depth),
spreading to size
===============
*/
void R_MarkPool (vec3_t org, float size, float depth)
{
	pool_t	*p;
	vec3_t	from, below, at, n;

	if (numpools == MAX_POOLS || !cl.worldmodel || BloodScale () <= 0)
		return;
	VectorCopy (org, from);
	from[2] += 4;		// a gib's origin lies on the floor
	VectorCopy (org, below);
	below[2] -= depth;
	if (!Hit (from, below, at, n) || n[2] < 0.7f || InLiquid (at))
		return;
	p = &pools[numpools++];
	VectorCopy (at, p->org);
	VectorCopy (n, p->n);
	p->born = cl.time;
	p->painted = 0;
	p->radius = 0;
	p->size = size * sqrt (BloodScale ()) * (r_bloodpool.value < 0 ? 0 : r_bloodpool.value > 3 ? 3 : r_bloodpool.value);
	if (p->size < 1)
	{	// none to speak of
		numpools--;
		return;
	}
	p->seed = (int)(Rand () * 65536);
}

/*
===============
R_MarkKnock

Something bloody at org, flying at vel, struck what's within reach along its
way: a splash where it struck
===============
*/
void R_MarkKnock (vec3_t org, vec3_t vel, float reach)
{
	vec3_t	dir, end, at, n;
	float	was;

	if (!cl.worldmodel || BloodScale () <= 0)
		return;
	VectorCopy (vel, dir);
	was = VectorNormalize (dir);
	VectorMA (org, reach, dir, end);
	if (!Hit (org, end, at, n))
		return;
	Splat (at, n, dir, 1.5f + (was > 525 ? 3.5f : was / 150), true);
	R_MarkBlood (at, n, 8);
}

/*
===============
R_MarkGib

A gib or a head (a model leaving a blood trail), once a frame: where it
bounces it splashes, and once it lies still blood pools under it
===============
*/
typedef struct
{
	model_t	*model;
	vec3_t	org, vel;
	double	time, still;
	int		updates;
	qboolean	pooled;
} gibstate_t;

static gibstate_t	gibs[MAX_EDICTS];

void R_MarkGib (int entnum, entity_t *ent)
{
	gibstate_t	*g;
	vec3_t		vel, dir;
	float		dt, speed, was;

	if (entnum <= 0 || entnum >= MAX_EDICTS || !cl.worldmodel || BloodScale () <= 0)
		return;
	g = &gibs[entnum];
	dt = cl.time - g->time;
	if (g->model != ent->model || dt > 0.5 || dt < 0)
	{	// a new one
		memset (g, 0, sizeof(*g));
		g->model = ent->model;
		VectorCopy (ent->origin, g->org);
		g->time = cl.time;
		return;
	}
	if (dt < 0.001f)
		return;
	VectorSubtract (ent->origin, g->org, vel);
	VectorScale (vel, 1 / dt, vel);
	speed = Length (vel);
	was = Length (g->vel);

	// thrown off a body bursting: a spray where it starts
	if (++g->updates == 2 && speed > 120)
		R_MarkBlood (g->org, vel, 16);

	// a bounce: what it was doing changed hard
	if (g->updates > 2 && was > 80)
	{
		VectorSubtract (vel, g->vel, dir);
		if (Length (dir) > (was * 0.5f > 120 ? was * 0.5f : 120))
			R_MarkKnock (g->org, g->vel, was * dt + 16);
	}

	// at rest: a pool, a head's bigger
	if (speed < 2)
	{
		if (!g->still)
			g->still = cl.time;
		else if (!g->pooled && cl.time - g->still > 0.4 && !Rag_HidesEntity (entnum))
		{
			g->pooled = true;
			R_MarkPool (ent->origin, strstr (ent->model->name, "/h_") ? 12 + 4 * Rand () : 4 + 3 * Rand (), 24);
		}
	}
	else
		g->still = 0;

	VectorCopy (ent->origin, g->org);
	VectorCopy (vel, g->vel);
	g->time = cl.time;
}

static void SpreadPools (void)
{
	mark_t	m;
	pool_t	*p;
	float	age;
	int		i;

	for (i=0 ; i<numpools ; )
	{
		p = &pools[i];
		age = cl.time - p->born;
		if (cl.time - p->painted >= 0.15)
		{
			NewMark (&m, MARK_POOL, p->org, 0, p->size * (1 - exp (-age / 2.5f)));
			m.seed = p->seed;
			m.previous = p->radius;
			m.depth = p->size;
			m.reach = m.size * 1.1f + 1;
			VectorCopy (p->n, m.hint);
			VectorMA (p->org, 0.25f, p->n, m.org);
			if (PaintMark (&m, FIND_ON))
				p->radius = m.size;
			p->painted = cl.time;
		}
		if (age > 10)
		{
			*p = pools[--numpools];
			continue;
		}
		i++;
	}
}

static void RunDrips (float dt)
{
	mark_t	m;
	drip_t	*d;
	vec3_t	p;
	int		i;

	for (i=0 ; i<numdrips ; )
	{
		d = &drips[i];
		VectorMA (d->org, d->speed * dt, d->down, d->org);
		d->left -= d->speed * dt;
		d->speed *= exp (-0.5f * dt);
		if (VectorDistanceSquared (d->org, d->painted) >= 0.25f)
		{
			NewMark (&m, MARK_DRIP, d->org, 1.5f, 0.6f);
			m.seed = d->seed;
			VectorCopy (d->n, m.hint);
			PaintMark (&m, FIND_ON);
			VectorCopy (d->org, d->painted);
		}

		// it stops when it's run out, slowed to nothing, met the floor or
		// run off the wall
		VectorMA (d->org, -1.5f, d->n, p);
		if (d->left <= 0 || d->speed < 1.5f || !Solid (p) || InLiquid (d->org))
		{
			*d = drips[--numdrips];
			continue;
		}
		VectorMA (d->org, 1.5f, d->down, p);
		if (Solid (p))
		{	// a little gathered where it stopped
			NewMark (&m, MARK_DRIP, d->org, 2.5f, 1.2f);
			m.seed = d->seed;
			VectorCopy (d->n, m.hint);
			PaintMark (&m, FIND_ON);
			*d = drips[--numdrips];
			continue;
		}
		i++;
	}
}

/*
=============================================================================

PLAYERS HIT HARD

In a game run here, a player who loses a lot at once to something that
cuts sprays fine drops of blood onto the walls about them, away from what
hit them (toward the nearest wall when that says nothing), and a few onto
the floor.  Not every time, and not again for half a second.  The world's
own damage (lava, slime, drowning, a fall) doesn't cut, and a hit that let
blood of its own (a shotgun's pellets) has marked already.

=============================================================================
*/

#define	HURT_LEAST		20		// health and armour lost at once
#define	HURT_WORST		100
#define	HURT_CHANCE		0.7f
#define	HURT_APART		0.5f	// seconds between one player's sprays
#define	HURT_LENGTH		96		// how far its drops fly
#define	HURT_LINES		3

typedef struct
{
	qboolean	seen;
	float		health, armor;
	double		time;
} wound_t;

static wound_t	wounds[MAX_SCOREBOARD + 1];

static void SprayAt (vec3_t at, vec3_t n, float reach)
{
	mark_t	m;
	vec3_t	p;

	VectorMA (at, 1, n, p);
	if (reach <= 0 || InLiquid (p))
		return;
	NewMark (&m, MARK_SPRAY, at, SPRAY_REACH + 2, reach > 1 ? 1 : reach);
	VectorCopy (n, m.hint);
	VectorMA (at, 0.25f, n, m.org);
	SprayShape (m.seed);
	PaintMark (&m, FIND_ON);
}

static void Spray (vec3_t center, vec3_t away, float lost)
{
	static vec3_t	axes[4] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}};
	vec3_t	dir, end, at, n;
	float	hurt, flat, len, nearest, d, bp, by, pitch, yaw, reach, blood = BloodScale ();
	int		i, lines;

	hurt = (lost - HURT_LEAST) / (HURT_WORST - HURT_LEAST);
	hurt = hurt < 0 ? 0 : hurt > 1 ? 1 : hurt;
	len = Length (away);
	flat = sqrt (away[0] * away[0] + away[1] * away[1]);
	if (len < 1 || flat < len * 0.25f)
	{	// straight up or down from a blast: toward the nearest wall
		nearest = HURT_LENGTH;
		VectorClear (away);
		for (i=0 ; i<4 ; i++)
		{
			VectorMA (center, HURT_LENGTH, axes[i], end);
			if (Hit (center, end, at, n) && VectorDistanceSquared (at, center) < nearest * nearest)
			{
				nearest = sqrt (VectorDistanceSquared (at, center));
				VectorCopy (axes[i], away);
			}
		}
		if (!away[0] && !away[1])
		{
			yaw = Rand () * 2 * M_PI;
			VectorSet (away, cos (yaw), sin (yaw), 0);
		}
		flat = sqrt (away[0] * away[0] + away[1] * away[1]);
	}
	by = atan2 (away[1], away[0]);
	bp = atan2 (away[2], flat);
	bp = bp < -M_PI / 6 ? -M_PI / 6 : bp > M_PI / 12 ? M_PI / 12 : bp;

	lines = (HURT_LINES + 3 * hurt) * blood + 0.5f;
	for (i=0 ; i<lines ; i++)
	{	// a spray that falls as it goes
		pitch = bp + (Rand () * 40 - 30) * M_PI / 180;
		yaw = by + Crand () * M_PI / 6;
		VectorSet (dir, cos (pitch) * cos (yaw), cos (pitch) * sin (yaw), sin (pitch));
		VectorMA (center, HURT_LENGTH * (0.7f + 0.3f * Rand ()), dir, end);
		if (!Hit (center, end, at, n) || fabs (n[2]) >= 0.7f)
			continue;
		d = 1 - sqrt (VectorDistanceSquared (at, center)) / HURT_LENGTH;
		d = d < 0 ? 0 : d;
		reach = (0.07f + 0.08f * hurt) * (0.6f + 0.4f * d) * (0.75f + 0.5f * Rand ()) * blood;
		SprayAt (at, n, reach);
	}
	for (i=0 ; i<2 ; i++)
	{	// and a few drops onto the floor nearby
		yaw = by + Crand () * M_PI * 80 / 180;
		VectorSet (dir, cos (yaw), sin (yaw), 0);
		VectorMA (center, 12 + 36 * Rand (), dir, end);
		end[2] -= HURT_LENGTH;
		if (!Hit (center, end, at, n) || n[2] < 0.7f)
			continue;
		SprayAt (at, n, (0.06f + 0.05f * hurt) * (0.75f + 0.5f * Rand ()) * blood);
	}
}

/*
A few of the blood's own particles fall to the floor: every eighth of a
hit's puff and of a gib's trail, as many as MAX_FALLING at once.  Each is
traced as it falls, and where it first lands on a floor or a wall it
leaves a wound's fine spray, small; a ceiling, the sky or a liquid only
stops it.  A shot's blood throws a few on the way the shot went instead,
unseen, onto what's behind whoever it hit (R_BloodShot).  With
r_particles they're seen, as many as the hit was hard, and blasts and
blows throw them too (SprayDrops).
*/
#define	MAX_FALLING		32
#define	MAX_SPRAYING	128		// with r_particles, the drops flying at once
#define	SPRAY_DROPS		24		// the most one hit throws
#define	FALL_EVERY		8
#define	FALL_SECONDS	2
#define	FALL_MARK		0.08f	// the spray each leaves, as a wound's reach
#define	SHOT_DROPS		12		// the most a shot throws
#define	NAIL_SPEED		1000	// QuakeC's nails'

static unsigned	fallserial;

// how many fall now, or MAX_FALLING when none may start
int R_BloodFalling (void)
{
	particle_t	*p;
	int			n = 0;

	if (!cl.worldmodel || BloodScale () <= 0)
		return MAX_FALLING;
	for (p=active_particles ; p ; p=p->next)
		n += (p->type == pt_blooddrop || p->type == pt_bloodtrace) && p->die >= cl.time;
	return n;
}

// a particle of blood just made: every eighth falls, while few enough do
void R_BloodFall (particle_t *p, int *falling)
{
	if (++fallserial % FALL_EVERY || *falling >= MAX_FALLING
		|| SV_HullPointContents (cl.worldmodel->hulls, 0, p->org) != CONTENTS_EMPTY)
		return;
	p->type = pt_blooddrop;
	p->die = cl.time + FALL_SECONDS;
	if (R_PartEnhanced ())
		p->style = ps_drop;
	(*falling)++;
}

/*
===============
R_BloodLands

A drop's fall from one place to the next this frame: true once it's done,
landed or gone into a liquid
===============
*/
qboolean R_BloodLands (vec3_t from, vec3_t to)
{
	trace_t	trace;
	vec3_t	mid;
	float	scale = BloodScale ();

	if (!cl.worldmodel || scale <= 0 || !R_TraceSolid (from, to, &trace))
		return true;
	VectorAdd (from, trace.endpos, mid);
	VectorScale (mid, 0.5f, mid);
	if (InLiquid (from) || InLiquid (mid) || InLiquid (trace.endpos))
		return true;
	if (trace.fraction >= 1)
		return false;
	if (trace.plane.normal[2] > -0.7f)
		SprayAt (trace.endpos, trace.plane.normal, FALL_MARK * scale);
	return true;
}

// the nail that just struck at org: one gone in this message, seen in the
// last near it; the way from there to org
static qboolean NailAt (vec3_t org, vec3_t along, int *num)
{
	entity_t	*e;
	vec3_t		to, move;
	float		d, best = 96 * 96;
	int			i;
	qboolean	found = false;

	for (i=1, e=cl_entities+1 ; i<cl.num_entities ; i++, e++)
	{
		if (!e->model || e->msgtime != cl.mtime[1] || cl.mtime[1] == cl.mtime[0]
			|| (strcmp (e->model->name, "progs/spike.mdl") && strcmp (e->model->name, "progs/s_spike.mdl")))
			continue;
		VectorSubtract (org, e->msg_origins[0], to);
		d = DotProduct (to, to);
		if (d > best || d < 4)
			continue;
		VectorSubtract (e->msg_origins[0], e->msg_origins[1], move);
		if (DotProduct (move, move) > 1 && DotProduct (move, to) < 0.5f * sqrt (DotProduct (move, move) * d))
			continue;	// not flying toward it
		best = d;
		VectorCopy (to, along);
		*num = i;
		found = true;
	}
	if (found)
		VectorNormalize (along);
	return found;
}

/*
===============
SprayDrops

Drops of blood seen flying (r_particles) from org along along at about
speed, scattered across it by spread of that (four times as wide along
fan, if given, as a blow's spray fans out along its swing); back of them
thrown back the other way, slower and wider, as what splashes back off a
hit.  Lit by the colormap row row where they start, they fall, darkening
(gl_part.c), and mark where they land (R_BloodLands)
===============
*/
static void SprayDrops (vec3_t org, vec3_t along, float speed, float spread, vec3_t fan, int drops, int back, int row)
{
	particle_t	*p;
	vec3_t		side, up;
	float		angle, radius, a, b, f;
	int			i, k;

	if (drops > SPRAY_DROPS)
		drops = SPRAY_DROPS;
	k = MAX_SPRAYING - R_BloodFalling ();
	if (drops > k)
		drops = k;
	if (fan)
	{	// across the way it goes
		VectorMA (fan, -DotProduct (fan, along), along, side);
		if (VectorNormalize (side) < 0.1f)
			fan = NULL;
	}
	if (!fan)
		PerpendicularVector (side, along);
	CrossProduct (along, side, up);
	for (i=0 ; i<drops ; i++)
	{
		if (!(p = R_PartNew ()))
			break;
		angle = Rand () * 2 * M_PI;
		radius = sqrt (Rand ()) * speed * spread;
		a = cos (angle) * radius * (fan ? 4 : 1);
		b = sin (angle) * radius;
		f = speed * (0.65f + 0.35f * Rand ());
		if (i < back)
		{
			f *= -0.35f;
			a *= 1.5f;
			b *= 1.5f;
		}
		for (k=0 ; k<3 ; k++)
			p->vel[k] = along[k] * f + side[k] * a + up[k] * b;
		VectorCopy (org, p->org);
		p->color = 72 + (int)(Rand () * 8);
		p->type = pt_bloodtrace;
		p->style = ps_drop;
		p->die = cl.time + FALL_SECONDS;
		R_PartLight (p, row);
	}
}

// a puff of blood where a blast or a blow struck, blown along along: as
// Quake's own (QuakeC sends none for these), hanging a moment
static void Mist (vec3_t org, vec3_t along, int count, int row)
{
	particle_t	*p;
	int			i, k;

	for (i=0 ; i<count ; i++)
	{
		if (!(p = R_PartNew ()))
			break;
		for (k=0 ; k<3 ; k++)
		{
			p->org[k] = org[k] + Crand () * 6;
			p->vel[k] = along[k] * (20 + 40 * Rand ()) + Crand () * 20;
		}
		p->color = 72 + (int)(Rand () * 8);
		p->type = pt_slowgrav;
		p->style = ps_mist;
		p->die = cl.time + 0.15f + 0.35f * Rand ();
		R_PartLight (p, row);
	}
}

// the player whose axe struck at org (it flashes nothing): the nearest in
// reach facing it (QuakeC traces 64 units from 16 over their origin), so
// its blood flies the way the blow went, fanned along its swing; 0 if none
static int AxeFrom (vec3_t org, vec3_t start, vec3_t swing)
{
	entity_t	*e;
	vec3_t		to;
	float		d, best = 100 * 100, yaw;
	int			i, found = 0;

	for (i=1 ; i<=cl.maxclients && i<cl.num_entities ; i++)
	{
		e = &cl_entities[i];
		if (!e->model || e->msgtime != cl.mtime[0])
			continue;
		VectorSubtract (org, e->origin, to);
		d = DotProduct (to, to);
		yaw = e->angles[YAW] * M_PI / 180;
		if (d >= best || to[0] * cos (yaw) + to[1] * sin (yaw) < 0.3f * sqrt (d))
			continue;
		best = d;
		found = i;
	}
	if (!found)
		return 0;
	e = &cl_entities[found];
	VectorCopy (e->origin, start);
	start[2] += 16;
	yaw = e->angles[YAW] * M_PI / 180;
	VectorSet (swing, sin (yaw), -cos (yaw), 0);
	return found;
}

/*
===============
R_BloodShot

Blood let by a shot, QuakeC's SpawnBlood at org of count particles: a
shotgun pellet's (8), the way from whoever's muzzle flashed, or a nail's
(18, or a super nail's 36), the way it flew, or as its muzzle faced if it
was never seen; with r_particles, the axe's (40) too, the way from whoever
swung it.  Drops thrown on along it, faster the closer a pellet was fired,
mark what's behind where they land; drift is how its puff drifts that
way, and none of the puff falls.  With r_particles the drops are seen, as
many as the hit was hard (QuakeC's count is twice its damage; the Quad
does four times that), from 4 for a pellet to 14 for the axe, a quarter of
them splashing back toward whoever struck, and faster the harder; the
axe's fan out along its swing.  Without it, the drops unseen are as many
as the hit was hard too.  quad is whether the shot was fired with the
Quad, once its shooter is known.  False if it's not a shot's, or the way
can't be told.
===============
*/
qboolean R_BloodShot (vec3_t org, int count, vec3_t drift, qboolean *quadout)
{
	entity_t	*from;
	particle_t	*p;
	vec3_t		along, start, launch, side, up, swing;
	float		speed, spread, portion, scatter, angle, radius, f, damage;
	int			drops, falling, i, k, num;
	qboolean	enhanced = R_PartEnhanced (), quad = false, fan = false;

	if (!cl.worldmodel || BloodScale () <= 0 || SV_HullPointContents (cl.worldmodel->hulls, 0, org) != CONTENTS_EMPTY)
		return false;
	if (count == 8)
	{
		if (!(from = R_ShotFrom (org, start)))
			return false;
		quad = R_HasQuad (from - cl_entities);
		VectorSubtract (org, start, along);
		f = (VectorNormalize (along) - 32) / (600 - 32);
		f = f < 0 ? 0 : f > 1 ? 1 : f;
		speed = 520 + (245 - 520) * f;
		spread = 0.24f;
		portion = 0.35f;
	}
	else if (count == 18 || count == 36)
	{
		if (NailAt (org, along, &num))
			quad = R_QuadShot (num, &cl_entities[num]);
		else
		{	// fired and struck between two messages: the way the one whose
			// muzzle flashed faced, rising or falling to where it struck
			if (!(from = R_ShotFrom (org, start)))
				return false;
			quad = R_HasQuad (from - cl_entities);
			angle = from->msg_angles[0][YAW] * M_PI / 180;
			VectorSet (along, cos (angle), sin (angle), 0);
			VectorSubtract (org, start, side);
			f = DotProduct (side, along);
			if (f > 1)
				along[2] = side[2] / f;
			VectorNormalize (along);
		}
		speed = NAIL_SPEED * 0.32f;
		speed = speed < 170 ? 170 : speed > 460 ? 460 : speed;
		spread = 0.2f;
		portion = 0.18f;
	}
	else if (count == 40)
	{
		if (!(num = AxeFrom (org, start, swing)))
			return false;
		*quadout = R_HasQuad (num);
		if (!enhanced)
			return false;
		quad = *quadout;
		VectorSubtract (org, start, along);
		VectorNormalize (along);
		speed = 220;
		spread = 0.25f;
		portion = 0;
		fan = true;
	}
	else
		return false;
	*quadout = quad;
	VectorScale (along, speed, launch);
	VectorScale (launch, 0.035f, drift);

	if (enhanced)
	{
		damage = count * 0.5f * (quad ? 4 : 1);
		f = 0.85f + 0.15f * sqrt (damage / 4);
		drops = (2 + 0.6f * damage) * BloodScale () + 0.5f;
		SprayDrops (org, along, speed * (f > 1.5f ? 1.5f : f), spread, fan ? swing : NULL, drops, drops / 4, R_PartRow (org));
		return true;
	}

	drops = count * (quad ? 4 : 1) * portion * BloodScale () + 0.5f;
	drops = drops < 1 ? 1 : drops > SHOT_DROPS ? SHOT_DROPS : drops;
	falling = R_BloodFalling ();
	if (drops > MAX_FALLING - falling)
		drops = MAX_FALLING - falling;
	scatter = speed * spread;
	PerpendicularVector (side, along);
	CrossProduct (along, side, up);
	for (i=0 ; i<drops && free_particles ; i++)
	{
		p = free_particles;
		free_particles = p->next;
		p->next = active_particles;
		active_particles = p;
		angle = Rand () * 2 * M_PI;
		radius = sqrt (Rand ()) * scatter;
		f = 0.65f + 0.35f * Rand ();
		for (k=0 ; k<3 ; k++)
			p->vel[k] = launch[k] * f + (side[k] * cos (angle) + up[k] * sin (angle)) * radius;
		VectorCopy (org, p->org);
		p->color = 72 + (int)(Rand () * 8);
		p->ramp = 0;
		p->type = pt_bloodtrace;
		p->die = cl.time + FALL_SECONDS;
	}
	return true;
}

/*
===============
R_BloodLoose

Blood whose way can't be told (not a shot's, nor the axe's: a monster's
laser, a thrown gib's blow), with r_particles: drops along QuakeC's own
way for it, as many and as fast as its count says the hit was hard, or
up if it gave none
===============
*/
void R_BloodLoose (vec3_t org, vec3_t dir, int count)
{
	vec3_t	along;
	float	damage = count * 0.5f, speed;

	if (!R_PartEnhanced () || !cl.worldmodel || BloodScale () <= 0
		|| SV_HullPointContents (cl.worldmodel->hulls, 0, org) != CONTENTS_EMPTY)
		return;
	VectorCopy (dir, along);
	if (VectorNormalize (along) < 0.01f)
		VectorSet (along, 0, 0, 1);
	speed = 100 + 8 * damage;
	SprayDrops (org, along, speed > 400 ? 400 : speed, 0.6f, NULL, (1 + 0.4f * damage) * BloodScale () + 0.5f, 0,
		R_PartRow (org));
}

// where a blast or a blow at a body of that radius about center, from
// from, lets its blood out: its side toward it, or its middle if that's
// in a wall; false if neither is in the open air
static qboolean StruckAt (vec3_t from, vec3_t center, float radius, vec3_t along, vec3_t at)
{
	VectorSubtract (center, from, along);
	if (VectorNormalize (along) < 0.01f)
		VectorSet (along, 0, 0, 1);
	VectorMA (center, -0.6f * radius, along, at);
	if (SV_HullPointContents (cl.worldmodel->hulls, 0, at) != CONTENTS_EMPTY)
		VectorCopy (center, at);
	return SV_HullPointContents (cl.worldmodel->hulls, 0, at) == CONTENTS_EMPTY;
}

/*
===============
BloodBlast

A blast at from hurting a body of that radius about center by damage
(QuakeC sends no blood for it), with r_particles: drops thrown out of it
away from the blast and up, as many and as fast as the damage. A submerged
body also sheds blood at its center, including the player in first person.
===============
*/
static void BloodBlast (vec3_t from, vec3_t center, float radius, float damage, qboolean spray)
{
	vec3_t	along, at;
	float	speed;
	int		row;

	R_WaterBloodInjury (center, damage);
	if (!spray || !R_PartEnhanced () || !cl.worldmodel || BloodScale () <= 0 || damage <= 0
		|| !StruckAt (from, center, radius, along, at))
		return;
	row = R_PartRow (at);
	Mist (at, along, (damage * 0.4f > 40 ? 40 : damage * 0.4f) * BloodScale (), row);
	along[2] += 0.35f;
	VectorNormalize (along);
	speed = 140 + 2.5f * damage;
	SprayDrops (at, along, speed > 480 ? 480 : speed, 0.55f, NULL, (3 + 0.15f * damage) * BloodScale () + 0.5f, 0, row);
}

/*
===============
Blow

A monster's blow from from (claws, teeth, a blade: QuakeC sends no blood
for most) hurting a body of that radius about center by damage: drops
thrown on the way the blow went, fanned along its swing, a quarter back
at whoever struck, and a puff of it
===============
*/
static void Blow (vec3_t from, vec3_t center, float radius, vec3_t swing, float damage)
{
	vec3_t	along, at;
	float	speed;
	int		row, drops;

	if (!StruckAt (from, center, radius, along, at))
		return;
	row = R_PartRow (at);
	Mist (at, along, (damage * 0.5f > 24 ? 24 : damage * 0.5f) * BloodScale (), row);
	speed = 120 + 6 * damage;
	drops = (2 + 0.5f * damage) * BloodScale () + 0.5f;
	SprayDrops (at, along, speed > 360 ? 360 : speed, 0.35f, swing, drops, drops / 4, row);
}

/*
===============
R_BloodHook

QuakeC's T_Damage (targ, inflictor, attacker, damage) as it begins, in a
game run here (gl_ragdoll.c's Rag_FunctionHook). Blasts and slime damage
shed blood into liquid. With r_particles, blasts, rockets and monster
blows also throw drops into the air around a visible victim.
===============
*/
void R_BloodHook (prhook_t hook)
{
	edict_t	*targ, *inflictor, *attacker;
	char	*caller;
	vec3_t	center, from, f, right, u;
	float	damage, radius;
	int		i;
	qboolean spray;

	if (hook != PRHOOK_T_DAMAGE || !sv.active || cls.state != ca_connected || !cl.worldmodel
		|| BloodScale () <= 0)
		return;
	targ = G_EDICT (OFS_PARM0);
	inflictor = G_EDICT (OFS_PARM1);
	attacker = G_EDICT (OFS_PARM2);
	damage = G_FLOAT (OFS_PARM3);
	if (damage <= 0 || targ->v.health <= 0 || !targ->v.takedamage
		|| !((int)targ->v.flags & (FL_MONSTER | FL_CLIENT)) || ((int)targ->v.flags & FL_GODMODE)
		|| ((int)targ->v.items & IT_INVULNERABILITY)
		|| (teamplay.value == 1 && targ->v.team > 0 && targ->v.team == attacker->v.team))
		return;
	caller = pr_xfunction ? PR_GetString (pr_xfunction->s_name) : "";
	for (i=0 ; i<3 ; i++)
		center[i] = targ->v.origin[i] + 0.5f * (targ->v.mins[i] + targ->v.maxs[i]);
	if (inflictor == sv.edicts)
	{
		if (attacker == sv.edicts && ((int)targ->v.flags & FL_CLIENT) && targ->v.watertype == CONTENTS_SLIME)
		{
			VectorCopy (center, from);
			from[2] = targ->v.origin[2] + targ->v.mins[2] + 1;
			R_WaterBloodSlime (from, center, damage);
		}
		return;
	}
	spray = NUM_FOR_EDICT (targ) != cl.viewentity || chase_active.value;
	radius = 0.5f * (targ->v.absmax[0] - targ->v.absmin[0]);
	if (!strcmp (caller, "T_RadiusDamage") || !strcmp (PR_GetString (inflictor->v.model), "progs/missile.mdl"))
		BloodBlast (inflictor->v.origin, center, radius, damage, spray);
	else if (spray && R_PartEnhanced () && inflictor == attacker && ((int)attacker->v.flags & FL_MONSTER)
		&& strcmp (caller, "ApplyMultiDamage") && strcmp (caller, "LightningDamage"))
	{
		VectorAdd (attacker->v.origin, attacker->v.view_ofs, from);
		AngleVectors (attacker->v.angles, f, right, u);
		Blow (from, center, radius, right, damage);
	}
}

/*
===============
R_BloodBlastAt

An explosion at org in a game only watched (a server elsewhere, a demo),
without the server's damage hook. Estimate the damage as QuakeC's
T_RadiusDamage does it, 120 less half the distance to a body's middle
(four times that from the Quad), for each body of Quake's own monsters
and players in the open from it.
===============
*/
static const char	*bleeders[] =
{
	"progs/player.mdl", "progs/soldier.mdl", "progs/dog.mdl", "progs/ogre.mdl", "progs/knight.mdl",
	"progs/hknight.mdl", "progs/demon.mdl", "progs/shambler.mdl", "progs/shalrath.mdl",
	"progs/zombie.mdl", "progs/wizard.mdl", "progs/enforcer.mdl", "progs/fish.mdl", NULL
};

void R_BloodBlastAt (vec3_t org, qboolean quad)
{
	entity_t	*e;
	trace_t		trace;
	vec3_t		center, d;
	float		damage;
	int			i, k;

	if (sv.active || !cl.worldmodel || BloodScale () <= 0
		|| (!R_PartEnhanced () && !ENHANCED (r_waterblood)))
		return;
	for (i=1, e=cl_entities+1 ; i<cl.num_entities ; i++, e++)
	{
		if (!e->model || e->model->type != mod_alias || e->msgtime != cl.mtime[0] || Rag_HidesEntity (i)
			|| (i == cl.viewentity && cl.stats[STAT_HEALTH] <= 0))
			continue;
		for (k=0 ; bleeders[k] && strcmp (bleeders[k], e->model->name) ; k++)
			;
		if (!bleeders[k])
			continue;
		VectorCopy (e->origin, center);
		center[2] += 0.5f * (e->model->mins[2] + e->model->maxs[2]);
		VectorSubtract (center, org, d);
		damage = (120 - 0.5f * Length (d)) * (quad ? 4 : 1);
		if (damage <= 0 || (R_TraceSolid (org, center, &trace) && trace.fraction < 1))
			continue;
		BloodBlast (org, center, 16, damage, i != cl.viewentity || chase_active.value);
	}
}

// one of Quake's own monsters or players whose body is about org, in this
// message, even one the hit just killed (its rig's already taken it); not
// one's own seen from inside it
static qboolean BleederAt (vec3_t org)
{
	entity_t	*e;
	vec3_t		d;
	int			i, k;

	for (i=1, e=cl_entities+1 ; i<cl.num_entities ; i++, e++)
	{
		if (!e->model || e->model->type != mod_alias || e->msgtime != cl.mtime[0]
			|| (i == cl.viewentity && !chase_active.value))
			continue;
		VectorSubtract (org, e->msg_origins[0], d);
		if (fabs (d[0]) > 40 || fabs (d[1]) > 40 || d[2] < -32 || d[2] > 72)
			continue;
		for (k=0 ; bleeders[k] && strcmp (bleeders[k], e->model->name) ; k++)
			;
		if (bleeders[k])
			return true;
	}
	return false;
}

/*
===============
R_BloodBeam

The lightning striking a body: QuakeC's LightningDamage sends a puff of
the palette's fire (colour 225) of count four times the damage where the
beam meets anything that can be hurt, and Quake shows only that.  With
r_particles one of Quake's own monsters or players bleeds too, as a
shot's hit does: as many drops and as fast as the damage (four times it
from the Quad, told by whoever the beam is from), thrown on along the
beam, a quarter back toward whoever fired it, with a puff of it; a
shootable button or box doesn't.  The beam is the one through org, set
in the message before
===============
*/
void R_BloodBeam (vec3_t org, int count)
{
	beam_t	*b, *best = NULL;
	vec3_t	along, d;
	float	damage, speed, f, len, t, dist, bestd = 32 * 32;
	int		i, drops, row;

	if (!R_PartEnhanced () || !cl.worldmodel || BloodScale () <= 0 || count <= 0
		|| SV_HullPointContents (cl.worldmodel->hulls, 0, org) != CONTENTS_EMPTY || !BleederAt (org))
		return;
	for (i=0, b=cl_beams ; i<MAX_BEAMS ; i++, b++)
	{
		if (!b->model || b->endtime < cl.time || !strstr (b->model->name, "bolt"))
			continue;
		VectorSubtract (b->end, b->start, along);
		len = VectorNormalize (along);
		VectorSubtract (org, b->start, d);
		t = DotProduct (d, along);
		t = t < 0 ? 0 : t > len ? len : t;
		VectorMA (d, -t, along, d);
		dist = DotProduct (d, d);
		if (dist < bestd)
		{
			bestd = dist;
			best = b;
		}
	}
	if (!best)
		return;
	VectorSubtract (best->end, best->start, along);
	if (VectorNormalize (along) < 0.01f)
		return;
	if (numbloodseen < MAX_BLOODSEEN)
	{	// a player's hurt with blood seen (MarkPlayers)
		VectorCopy (org, bloodseen[numbloodseen]);
		numbloodseen++;
	}
	damage = count * 0.25f * (R_HasQuad (best->entity) ? 4 : 1);
	f = 0.85f + 0.15f * sqrt (damage / 4);
	speed = 220 * (f > 1.5f ? 1.5f : f);
	drops = (2 + 0.6f * damage) * BloodScale () + 0.5f;
	row = R_PartRow (org);
	Mist (org, along, (damage * 0.5f > 24 ? 24 : damage * 0.5f) * BloodScale (), row);
	SprayDrops (org, along, speed, 0.45f, NULL, drops, drops / 4, row);
}

static void MarkPlayers (void)
{
	edict_t	*ent, *from;
	wound_t	*w;
	vec3_t	center, away, at;
	float	lost, armorlost;
	int		i, j;

	for (i=1 ; i<=MAX_SCOREBOARD ; i++)
	{
		w = &wounds[i];
		if (!sv.active || i > svs.maxclients || (ent = EDICT_NUM (i))->free || ent->v.health <= 0)
		{
			w->seen = false;
			continue;
		}
		if (!w->seen)
		{
			w->seen = true;
			w->health = ent->v.health;
			w->armor = ent->v.armorvalue;
			w->time = -1;
			continue;
		}
		lost = w->health - ent->v.health;
		armorlost = w->armor - ent->v.armorvalue;
		w->health = ent->v.health;
		w->armor = ent->v.armorvalue;
		// followed with blood off too, so turning it on brings no old hits
		if (BloodScale () <= 0 || lost <= 0 || lost + (armorlost > 0 ? armorlost : 0) < HURT_LEAST
			|| (sv.time >= w->time && sv.time - w->time < HURT_APART) || !ent->v.dmg_inflictor)
			continue;
		for (j=0 ; j<numbloodseen ; j++)
		{
			VectorSubtract (bloodseen[j], ent->v.origin, at);
			if (at[0] > ent->v.mins[0] - 16 && at[0] < ent->v.maxs[0] + 16 && at[1] > ent->v.mins[1] - 16
				&& at[1] < ent->v.maxs[1] + 16 && at[2] > ent->v.mins[2] - 16 && at[2] < ent->v.maxs[2] + 16)
				break;
		}
		if (j < numbloodseen)
			continue;
		w->time = sv.time;
		if (Rand () >= HURT_CHANCE)
			continue;
		for (j=0 ; j<3 ; j++)
			center[j] = ent->v.origin[j] + 0.5f * (ent->v.mins[j] + ent->v.maxs[j]);
		VectorClear (away);
		from = PROG_TO_EDICT (ent->v.dmg_inflictor);
		if (from != ent && !from->free)
			for (j=0 ; j<3 ; j++)	// a nail's gone by now, and says nothing
				away[j] = center[j] - from->v.origin[j] - 0.5f * (from->v.mins[j] + from->v.maxs[j]);
		Spray (center, away, lost + (armorlost > 0 ? armorlost : 0));
	}
	numbloodseen = 0;
}

/*
=============================================================================

LAVA AND SLIME THROWN UP

What goes into lava or slime through its top throws drops of it out and
up, and those that land on a wall or ledge close over it glow there, lava
in the palette's fire and slime a bright grey its own colour tints, then
cool to their crust and go.  A rocket's throws about eight; the most that
fly in a frame are three of those.

=============================================================================
*/

#define	SPATTER_DROPS		8		// for a rocket's splash
#define	SPATTER_FRAME		24		// the most that fly in a frame
#define	SPATTER_FLIGHT		72		// how far a rocket's fly
#define	SPATTER_LIFT		4
#define	SPATTER_HEIGHT		56		// the highest over the surface they land
#define	SPATTER_GLOW		2.0f	// as they land
#define	SPATTER_LAVA		5.0f	// seconds they glow
#define	SPATTER_SLIME		6.0f
#define	SPATTER_GOING		0.5f	// seconds they take to go

static int	spatterframe = -1, spatterbudget;

static void ClearSpatter (int n)
{
	spatter_t	*sp = &spatters[n];
	marktile_t	*k;
	byte		*p;
	int			i, j;

	for (i=0 ; i<sp->numtiles && tiles ; i++)
	{
		k = &tiles[sp->tiles[i]];
		if (k->surf < 0)
			continue;
		p = k->texels[LAYER_SPATTER];
		for (j=0 ; j<MARK_TILE*MARK_TILE ; j++, p+=4)
			if (p[2] == n + 1)
				p[0] = p[1] = p[2] = p[3] = 0;
		SetDirty (sp->tiles[i]);
	}
	sp->live = false;
	sp->numtiles = 0;
}

static int NewSpatter (void)
{
	int		i, oldest = 0;

	for (i=0 ; i<MAX_SPATTERS ; i++)
	{
		if (!spatters[i].live)
			return i;
		if (spatters[i].born < spatters[oldest].born)
			oldest = i;
	}
	ClearSpatter (oldest);
	return oldest;
}

/*
===============
R_MarkSpatter

Something went into lava or slime (contents) through its top at surface:
size is the splash's, 1 for a rocket's; color the liquid's
===============
*/
void R_MarkSpatter (vec3_t surface, int contents, float size, float *color)
{
	spatter_t	*sp;
	mark_t		m;
	vec3_t		from, dir, end, at, n;
	float		flight, pitch, yaw, reach, most;
	int			i, k, count;

	if (ENHANCED (r_marks) <= 0 || !cl.worldmodel || size <= 0 || (contents != CONTENTS_LAVA && contents != CONTENTS_SLIME))
		return;
	if (spatterframe != host_framecount)
	{
		spatterframe = host_framecount;
		spatterbudget = SPATTER_FRAME;
	}
	count = SPATTER_DROPS * size + 0.5f;
	count = count < 1 ? 1 : count > spatterbudget ? spatterbudget : count;
	spatterbudget -= count;
	VectorCopy (surface, from);
	from[2] += SPATTER_LIFT;
	flight = SPATTER_FLIGHT * (0.6f + 0.4f * size > 1.5f ? 1.5f : 0.6f + 0.4f * size);
	for (i=0 ; i<count ; i++)
	{	// out and up, as a splash's drops fly
		pitch = (8 + 32 * Rand ()) * M_PI / 180;
		yaw = Rand () * 2 * M_PI;
		VectorSet (dir, cos (pitch) * cos (yaw), cos (pitch) * sin (yaw), sin (pitch));
		VectorMA (from, flight * (0.6f + 0.4f * Rand ()), dir, end);
		// on a wall or a ledge close over the surface: not a ceiling, nor far up
		if (!Hit (from, end, at, n) || n[2] < -0.7f || at[2] < surface[2] - 1 || at[2] > surface[2] + SPATTER_HEIGHT)
			continue;
		VectorMA (at, 1, n, end);
		if (InLiquid (end))
			continue;
		reach = (0.06f + 0.08f * Rand ()) * (size + 0.3f > 1.5f ? 1.5f : size + 0.3f);

		k = NewSpatter ();
		sp = &spatters[k];
		memset (sp, 0, sizeof(*sp));
		sp->live = true;
		sp->slime = contents == CONTENTS_SLIME;
		most = color[0] > color[1] ? color[0] : color[1];
		most = most > color[2] ? most : color[2];
		VectorScale (color, 1 / (most > 0.01f ? most : 0.01f), sp->tint);
		sp->born = cl.time;
		sp->life = sp->slime ? SPATTER_SLIME : SPATTER_LAVA;
		sp->glow = sp->sentglow = SPATTER_GLOW;
		sp->fade = sp->sentfade = 1;

		NewMark (&m, MARK_SPATTER, at, SPATTER_REACH + 2.5f, reach);
		VectorCopy (n, m.hint);
		VectorMA (at, 0.25f, n, m.org);
		SpatterShape (m.seed, sp->slime);
		paintowner = k + 1;
		if (!PaintMark (&m, FIND_ON) || !sp->numtiles)
			ClearSpatter (k);
		paintowner = 0;
	}
}

// as they cool, the tiles they're on are sent again; gone, cleared
static void RunSpatters (void)
{
	spatter_t	*sp;
	float		age;
	int			i, j;

	for (i=0, sp=spatters ; i<MAX_SPATTERS ; i++, sp++)
	{
		if (!sp->live)
			continue;
		age = cl.time - sp->born;
		age = age < 0 ? 0 : age;
		if (age < sp->life)
		{
			sp->glow = SPATTER_GLOW * exp (-3 * age / sp->life);
			sp->fade = 1;
		}
		else
		{
			sp->glow = 0;
			sp->fade = 1 - (age - sp->life) / SPATTER_GOING;
		}
		if (sp->fade <= 0)
		{
			ClearSpatter (i);
			continue;
		}
		if (fabs (sp->glow - sp->sentglow) > 0.015f || fabs (sp->fade - sp->sentfade) > 0.03f
			|| (sp->glow > 0.02f) != (sp->sentglow > 0.02f))
		{
			sp->sentglow = sp->glow;
			sp->sentfade = sp->fade;
			for (j=0 ; j<sp->numtiles ; j++)
				if (tiles[sp->tiles[j]].surf >= 0)
					SetDirty (sp->tiles[j]);
		}
	}
}

/*
=============================================================================

EACH FRAME

=============================================================================
*/

// nothing on a tile at all
static qboolean TileEmpty (marktile_t *k)
{
	int		i;

	if (k->weld >= 0)
		return false;
	for (i=3 ; i<MARK_TILE*MARK_TILE*4 ; i+=4)
		if (k->texels[LAYER_MARKS][i] || k->texels[LAYER_BLOOD][i] || k->texels[LAYER_SPATTER][i])
			return false;
	return true;
}

// how old a texel of blood is when it's gone, of its life: over the last
// quarter, each at its own moment
static float BloodGone (marktile_t *k, int i, float life)
{
	return life * (0.75f + 0.25f * Hash (k->cx * MARK_TILE + i % MARK_TILE, k->cy * MARK_TILE + i / MARK_TILE,
		k->surf * 3 + 1));
}

// each tile's blood looked at when it's due: sent again while it dries,
// and as it flakes away, and a tile left with nothing given up
static void AgeBlood (qboolean all)
{
	marktile_t	*k;
	unsigned short	clock = BloodClock ();
	float		dry = BloodDry (), life = BloodLife (), age, gone, wait;
	byte		*b;
	int			t, i, n;
	qboolean	drying, changed;

	for (t=0, k=tiles ; t<MARK_NUMTILES ; t++, k++)
	{
		if (k->surf < 0 || !k->bloodnext || (cl.time < k->bloodnext && !all))
			continue;
		b = k->texels[LAYER_BLOOD];
		wait = BLOOD_OLDEST / 2;
		drying = changed = all;
		for (i=n=0 ; i<MARK_TILE*MARK_TILE ; i++)
		{
			if (!b[i*4+3])
				continue;
			age = BloodAge (clock, k->bloodborn[i]);
			if (age > BLOOD_OLDEST)
			{	// kept from wrapping round to fresh
				k->bloodborn[i] = clock - BLOOD_OLDEST * 4;
				age = BLOOD_OLDEST;
			}
			if (life > 0)
			{
				gone = BloodGone (k, i, life);
				if (age >= gone)
				{
					b[i*4] = b[i*4+1] = b[i*4+2] = b[i*4+3] = 0;
					changed = true;
					continue;
				}
				if (gone - age < wait)
					wait = gone - age;
			}
			if (age < dry)
				drying = true;
			n++;
		}
		if (drying && wait > BLOOD_STEP)
			wait = BLOOD_STEP;
		if (changed || drying)
			SetDirty (t);
		if (n)
			k->bloodnext = cl.time + (wait > BLOOD_FLAKE ? wait : BLOOD_FLAKE);
		else
		{
			k->bloodnext = 0;
			if (TileEmpty (k))
				DropTile (t);
		}
	}
}

/*
===============
R_MarksFrame

Once a frame, before the world's drawn: players hit hard spray, welds
cool, pools spread, drips run, lava and slime cool, and the tiles painted
are sent
===============
*/
void R_MarksFrame (void)
{
	static double	lasttime;
	float			dt;
	qboolean		now[NUM_LAYERS];
	int				i;

	if (host_framecount == lastframe || !cl.worldmodel)
		return;
	lastframe = host_framecount;

	dt = cl.time - lasttime;
	lasttime = cl.time;
	MarkPlayers ();		// even before the first mark, to follow their health
	if (!tiles)
		return;
	if (dt > 0 && dt < 0.5)
	{
		CoolWelds (dt);
		SpreadPools ();
		RunDrips (dt);
	}
	RunSpatters ();
	FadeTiles ();
	// blood drying and flaking away, all of it again when how changes
	AgeBlood (BloodDry () != drysent || BloodLife () != lifesent);
	drysent = BloodDry ();
	lifesent = BloodLife ();

	// a kind turned off or on again, or blood's shade changed: every tile
	// sent again
	now[LAYER_MARKS] = now[LAYER_SPATTER] = r_marks.value > 0;
	now[LAYER_BLOOD] = r_blood.value > 0;
	if (now[LAYER_MARKS] != shown[LAYER_MARKS] || now[LAYER_BLOOD] != shown[LAYER_BLOOD] || BloodShade () != shadesent)
	{
		shown[LAYER_MARKS] = shown[LAYER_SPATTER] = now[LAYER_MARKS];
		shown[LAYER_BLOOD] = now[LAYER_BLOOD];
		shadesent = BloodShade ();
		for (i=0 ; i<MARK_NUMTILES ; i++)
			if (tiles[i].surf >= 0)
				SetDirty (i);
	}
	SendTiles ();
}

/*
===============
R_DrawSheets

The marks and blood on a Quake III map, or one of its movers: over what's
drawn of it, by as much as they darken or tint it, so its light and shadows
are theirs too, and then what glows of them
===============
*/
void R_DrawSheets (int model)
{
	const q3scene_t	*scene = cl.worldmodel->quake3;
	const float		*p;
	sheet_t	*sh;
	float	at[4];
	int		i, j, k, t, pass, drawn;

	if (!tiles || !scene || !numsheets || !r_enhanced.value || (ENHANCED (r_marks) <= 0 && ENHANCED (r_blood) <= 0) || !GLSL_BeginSheets (marktex))
		return;
	for (pass=0 ; pass<2 ; pass++)
	{
		GLSL_SheetPass (pass);
		for (i=drawn=0, sh=sheets ; i<numsheets ; i++, sh++)
		{
			t = surftable[worldsurfs + i];
			if (sh->model != model || t < 0 || (!model && R_CullBox (sh->mins, sh->maxs)))
				continue;
			at[0] = (t >> 2) % MARK_TILES * MARK_TILE + (t & 1) * MARK_TABLE;
			at[1] = (t >> 2) / MARK_TILES * MARK_TILE + ((t >> 1) & 1) * MARK_TABLE;
			at[2] = sh->surf.texturemins[0];
			at[3] = sh->surf.texturemins[1];
			GLSL_Sheet (at);
			drawn++;
			glBegin (GL_TRIANGLES);
			for (j=0 ; j<sh->numtris ; j++)
				for (k=0 ; k<3 ; k++)
				{
					p = scene->verts[sh->tris[j][k]].xyz;
					glTexCoord2f (DotProduct (p, sh->tex.vecs[0]) - at[2], DotProduct (p, sh->tex.vecs[1]) - at[3]);
					glVertex3fv (p);
				}
			glEnd ();
		}
		if (!drawn)
			break;
	}
	GLSL_EndSheets ();
}

/*
===============
R_MarkInfo_f
===============
*/
static void R_MarkInfo_f (void)
{
	int		i, faces = 0, tables = 0, hot = 0, welds = 0;

	if (!tiles)
	{
		Con_Printf ("no marks yet\n");
		return;
	}
	for (i=0 ; i<numsurfs ; i++)
		faces += surftable[i] >= 0;
	for (i=0 ; i<MARK_NUMTILES ; i++)
		tables += tiles[i].surf == TILE_TABLES;
	for (i=0 ; i<MAX_SPATTERS ; i++)
		hot += spatters[i].live;
	for (i=0 ; i<MAX_WELDBLOCKS ; i++)
		welds += weldblocks[i].tile >= 0;
	Con_Printf ("marks: %i of %i tiles (%i of tables), %i faces; %i tiles of welds hot, %i pools spreading, %i drips running, %i drops of lava or slime\n",
		numused, MARK_NUMTILES, tables, faces, welds, numpools, numdrips, hot);
}

/*
===============
R_MarksNewMap
===============
*/
void R_MarksNewMap (void)
{
	int		i;

	free (surftable);
	free (surftiles);
	FreeSheets ();
	numsurfs = worldsurfs = cl.worldmodel ? cl.worldmodel->numsurfaces : 0;
	if (cl.worldmodel && cl.worldmodel->quake3)
	{
		if (!sheets)
			sheets = malloc (MAX_SHEETS * sizeof(*sheets));
		if (sheets)
			numsurfs += MAX_SHEETS;
	}
	surftable = malloc ((numsurfs + 1) * sizeof(int));
	surftiles = calloc (numsurfs + 1, sizeof(short));
	if (!surftable || !surftiles)
		Sys_Error ("R_MarksNewMap: out of memory");
	for (i=0 ; i<numsurfs ; i++)
		surftable[i] = -1;
	if (tiles)
	{
		for (i=0 ; i<MARK_NUMTILES ; i++)
		{
			tiles[i].surf = TILE_FREE;
			tiles[i].dirty = false;
			tiles[i].weld = -1;
		}
		for (i=0 ; i<MAX_WELDBLOCKS ; i++)
			weldblocks[i].tile = -1;
	}
	numused = numdirty = numfading = 0;
	numdrips = numpools = 0;
	weldclock = 0;
	numbloodseen = 0;
	memset (strikes, 0, sizeof(strikes));
	memset (gibs, 0, sizeof(gibs));
	memset (spatters, 0, sizeof(spatters));
	memset (wounds, 0, sizeof(wounds));
	memset (beamends, 0, sizeof(beamends));

	// the layer's made once, about 7 ms of the CPU's on 48 MB: here in the
	// load rather than in the frame of the game's first shot or blood
	if (ENHANCED (r_marks) > 0 || ENHANCED (r_blood) > 0)
		MakeLayer ();
}

/*
===============
R_MarksInit
===============
*/
void R_MarksInit (void)
{
	GLint	units = 0;

	Cvar_RegisterVariable (&r_marks);
	Cvar_RegisterVariable (&r_impactmarkscale);
	Cvar_RegisterVariable (&r_blood);
	Cvar_RegisterVariable (&r_bloodpool);
	Cvar_RegisterVariable (&r_bloodshade);
	Cvar_RegisterVariable (&r_blooddry);
	Cvar_RegisterVariable (&r_bloodtime);
	Cvar_RegisterVariable (&r_weldwidth);
	Cvar_RegisterVariable (&r_weldglow);
	Cvar_RegisterVariable (&r_weldcool);
	Cmd_AddCommand ("r_markinfo", R_MarkInfo_f);

	qglActiveTexture = SDL_GL_GetProcAddress ("glActiveTexture");
	glGetIntegerv (GL_MAX_TEXTURE_IMAGE_UNITS, &units);
	mark_ok = qglActiveTexture && units > MARK_UNIT;
	if (!mark_ok)
		Con_Printf ("No weapon marks or blood: %i texture units, %i wanted\n", units, MARK_UNIT + 1);
}
