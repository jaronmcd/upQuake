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
// upfx.c -- upQuake's own weapon effects: see upfx.h

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "upfx.h"

#ifndef M_PI
#define	M_PI	3.14159265358979323846
#endif

typedef float	v3[3];

#define	MOST_SHELLS		48
#define	MOST_BITS		2400
#define	MOST_FLASHES	48
#define	MOST_BEAMS		48
#define	MOST_VERTS		120000
#define	BALL_VERTS		642
#define	BALL_TRIS		1280
#define	REACH_VERTS		162			// these are traced for, and make a rougher ball, by themselves
#define	ROUGH_TRIS		320
#define	SMALL_VERTS		42			// and these a small one
#define	SMALL_TRIS		80

typedef struct
{
	int		on, look, wet, rough;
	double	start;
	float	life, size, seed;
	v3		at;
	float	reach[REACH_VERTS];		// as far as each way is clear
} shell_t;

typedef enum {BIT_SPARK, BIT_CHUNK, BIT_SMOKE, BIT_BUBBLE, BIT_EMBER} bitkind_t;

typedef struct
{
	int		on, kind, look, still, fades;		// fades: in, too, as a blast's smoke comes after its fire
	double	start;
	float	life, size, seed, spin;
	v3		at, vel, axis, light;
} bit_t;

typedef struct {int on, look, key; double start; float size, turn; v3 at, way;} flash_t;
typedef struct {int on, look, key, rail; double start, seen; v3 from, to;} beam_t_;

static shell_t	shells[MOST_SHELLS];
static bit_t	bits[MOST_BITS];
static flash_t	flashes[MOST_FLASHES];
static beam_t_	beams[MOST_BEAMS];
static int		dirty;
static double	now;
static float	pull;
static unsigned	seed = 4242;

static v3		ball[BALL_VERTS];
static short	fine[BALL_TRIS][3], rough[ROUGH_TRIS][3], small[SMALL_TRIS][3];
static short	between[BALL_VERTS][2];		// the two each was put halfway between
static int		balled;

static upvert_t	verts[MOST_VERTS], *put;
static int		numput, room;

/*
==============================================================================

SUMS

==============================================================================
*/

static float Any (void)
{
	seed = seed * 1664525u + 1013904223u;
	return (seed >> 8) * (1.0f / 16777216);
}

static float Either (void)
{
	return Any () * 2 - 1;
}

static float Dot (const float *a, const float *b)
{
	return a[0]*b[0] + a[1]*b[1] + a[2]*b[2];
}

static void Along (const float *a, float s, const float *b, float *out)
{
	out[0] = a[0] + b[0]*s;
	out[1] = a[1] + b[1]*s;
	out[2] = a[2] + b[2]*s;
}

static void Cross (const float *a, const float *b, float *out)
{
	out[0] = a[1]*b[2] - a[2]*b[1];
	out[1] = a[2]*b[0] - a[0]*b[2];
	out[2] = a[0]*b[1] - a[1]*b[0];
}

static float Unit (float *v)
{
	float	l = sqrtf (Dot (v, v));

	if (l > 0)
	{
		v[0] /= l;
		v[1] /= l;
		v[2] /= l;
	}
	return l;
}

static float Clamp (float a, float x, float b)
{
	return x < a ? a : x > b ? b : x;
}

static float Ease (float a, float b, float x)
{
	x = Clamp (0, (x - a) / (b - a), 1);
	return x * x * (3 - 2 * x);
}

static void AnyWay (float *out)
{
	do
	{
		out[0] = Either ();
		out[1] = Either ();
		out[2] = Either ();
	} while (Dot (out, out) > 1 || Unit (out) < 0.01f);
}

static void Sides (const float *way, float *a, float *b)
{
	v3	up = {0, 0, 1};

	if (fabsf (way[2]) > 0.9f)
	{
		up[0] = 1;
		up[2] = 0;
	}
	Cross (way, up, a);
	Unit (a);
	Cross (a, way, b);
}

// smooth and lumpy, about -1 to 1
static float Lumps (const float *d, float s, float t)
{
	return 0.5f * sinf (d[0]*3.1f + s + t) * cosf (d[1]*3.7f - s*1.7f + t*0.6f)
		+ 0.35f * sinf (d[2]*6.3f + s*2.3f - t*1.3f) * cosf (d[0]*5.9f + s*0.7f)
		+ 0.25f * sinf (d[1]*11.3f + s*3.1f + t*2.1f) * cosf (d[2]*10.1f - s);
}

static int Middle (int a, int b, int *num)
{
	v3	m;
	int	i;

	Along (ball[a], 1, ball[b], m);
	Unit (m);
	for (i=0 ; i<*num ; i++)
		if (Dot (ball[i], m) > 0.99999f)
			return i;
	memcpy (ball[*num], m, sizeof(m));
	between[*num][0] = a;
	between[*num][1] = b;
	return (*num)++;
}

static int Halve (const short (*from)[3], int numfrom, short (*to)[3], int *num)
{
	int		i, a, b, c, n = 0;

	for (i=0 ; i<numfrom ; i++)
	{
		const short	*t = from[i];
		short		four[4][3];

		a = Middle (t[0], t[1], num);
		b = Middle (t[1], t[2], num);
		c = Middle (t[2], t[0], num);
		four[0][0] = t[0]; four[0][1] = a; four[0][2] = c;
		four[1][0] = t[1]; four[1][1] = b; four[1][2] = a;
		four[2][0] = t[2]; four[2][1] = c; four[2][2] = b;
		four[3][0] = a; four[3][1] = b; four[3][2] = c;
		memcpy (to[n], four, sizeof(four));
		n += 4;
	}
	return n;
}

// twenty even sides, halved three times
static void MakeBall (void)
{
	static const short	twenty[20][3] = {{0,11,5},{0,5,1},{0,1,7},{0,7,10},{0,10,11},{1,5,9},{5,11,4},{11,10,2},{10,7,6},{7,1,8},
		{3,9,4},{3,4,2},{3,2,6},{3,6,8},{3,8,9},{4,9,5},{2,4,11},{6,2,10},{8,6,7},{9,8,1}};
	const float	g = 1.618034f;
	const float	corners[12][3] = {{-1,g,0},{1,g,0},{-1,-g,0},{1,-g,0},{0,-1,g},{0,1,g},{0,-1,-g},{0,1,-g},{g,0,-1},{g,0,1},{-g,0,-1},{-g,0,1}};
	int		i, num = 12;

	memcpy (ball, corners, sizeof(corners));
	for (i=0 ; i<12 ; i++)
		Unit (ball[i]);
	Halve (twenty, 20, small, &num);
	Halve ((const short (*)[3])small, SMALL_TRIS, rough, &num);
	Halve ((const short (*)[3])rough, ROUGH_TRIS, fine, &num);
	balled = 1;
}

/*
==============================================================================

COLORS

What burns goes from white through its own color to dark, by how hot it is.

==============================================================================
*/

static const float	ramps[UP_LOOKS][5][3] =		// cold to hot
{
	{{0.10f,0.09f,0.08f}, {0.38f,0.10f,0.03f}, {0.88f,0.34f,0.06f}, {1,0.72f,0.24f}, {1,0.97f,0.80f}},	// UP_FIRE
	{{0.03f,0.04f,0.12f}, {0.08f,0.14f,0.50f}, {0.20f,0.38f,0.95f}, {0.50f,0.72f,1}, {0.92f,0.97f,1}},	// UP_PLASMA
	{{0.03f,0.09f,0.03f}, {0.05f,0.32f,0.06f}, {0.18f,0.80f,0.16f}, {0.55f,1,0.42f}, {0.93f,1,0.86f}},	// UP_GREEN
	{{0.06f,0.08f,0.14f}, {0.18f,0.28f,0.60f}, {0.42f,0.62f,1}, {0.72f,0.86f,1}, {1,1,1}},				// UP_BOLT
	{{0.10f,0.08f,0.05f}, {0.42f,0.20f,0.03f}, {0.95f,0.55f,0.08f}, {1,0.82f,0.32f}, {1,1,0.82f}},		// UP_BLASTER
	{{0.12f,0.11f,0.10f}, {0.40f,0.16f,0.05f}, {0.92f,0.50f,0.14f}, {1,0.82f,0.46f}, {1,0.98f,0.88f}},	// UP_METAL
};

static void Heat (int look, float hot, float *rgb)
{
	int		i, k;

	hot = Clamp (0, hot, 1) * 4;
	i = hot >= 4 ? 3 : (int)hot;
	for (k=0 ; k<3 ; k++)
		rgb[k] = ramps[look][i][k] + (ramps[look][i + 1][k] - ramps[look][i][k]) * (hot - i);
}

static void Corner (const float *at, const float *rgb, float alpha)
{
	upvert_t	*v = &put[numput++];
	int			k;

	memcpy (v->at, at, sizeof(v->at));
	for (k=0 ; k<3 ; k++)
		v->color[k] = (unsigned char)(255 * Clamp (0, rgb[k], 1));
	v->color[3] = (unsigned char)(255 * Clamp (0, alpha, 1));
}

static int Room (int tris)
{
	return numput + tris * 3 <= room;
}

/*
==============================================================================

WHAT'S MADE

==============================================================================
*/

void UpFx_Clear (void)
{
	now = 0;
	if (!dirty)
		return;		// called every frame while the effects are off
	dirty = 0;
	memset (shells, 0, sizeof(shells));
	memset (bits, 0, sizeof(bits));
	memset (flashes, 0, sizeof(flashes));
	memset (beams, 0, sizeof(beams));
}

static int Live (const bit_t *b)
{
	return b->on && now < b->start + b->life;
}

static bit_t *NewBit (int kind, int look, const float *at, float size, float life)
{
	static int	next;
	bit_t		*b;
	int			i;

	for (i=0 ; i<MOST_BITS ; i++)
	{
		b = &bits[next];
		next = (next + 1) % MOST_BITS;
		if (!Live (b))
			break;
	}
	if (i == MOST_BITS)
		return NULL;
	dirty = 1;
	memset (b, 0, sizeof(*b));
	b->on = 1;
	b->kind = kind;
	b->look = look;
	b->start = now;
	b->size = size;
	b->life = life;
	b->seed = Any () * 40;
	b->spin = Either () * 14;
	AnyWay (b->axis);
	memcpy (b->at, at, sizeof(b->at));
	return b;
}

// 1 with little going on, down to a third with much: the small things go first
static float Share (void)
{
	int		i, n = 0;

	for (i=0 ; i<MOST_BITS ; i++)
		n += Live (&bits[i]);
	return Clamp (0.33f, 1.4f - 1.4f * n / MOST_BITS, 1);
}

static void Throw (bit_t *b, const float *away, float spread, float speed)
{
	v3		d;

	AnyWay (d);
	d[0] = away[0] + d[0]*spread;
	d[1] = away[1] + d[1]*spread;
	d[2] = away[2] + d[2]*spread;
	Unit (d);
	if (Dot (d, away) < 0.05f && Dot (away, away) > 0)
		Along (d, 0.1f - Dot (d, away), away, d);
	b->vel[0] = d[0]*speed;
	b->vel[1] = d[1]*speed;
	b->vel[2] = d[2]*speed;
}

void UpFx_Blast (const upworld_t *w, uplook_t look, const float *at, const float *away, float size)
{
	shell_t	*s = &shells[0];
	bit_t	*b;
	v3		from, end, n;
	float	share = Share (), far;
	int		i, count, crowd = 0;

	if (!balled)
		MakeBall ();
	for (i=0 ; i<MOST_SHELLS ; i++)
	{
		if (!shells[i].on)
		{
			s = &shells[i];
			break;
		}
		if (shells[i].start < s->start)
			s = &shells[i];
	}
	for (i=0 ; i<MOST_SHELLS ; i++)
		crowd += shells[i].on;
	memset (s, 0, sizeof(*s));
	size = Clamp (0.2f, size, 2);
	// off the wall it struck, as far as there's room
	Along (at, 14 * size, away, end);
	Along (at, 14 * size * 0.9f * w->Trace (at, end, n), away, from);
	dirty = 1;
	s->on = 1;
	s->look = look;
	s->wet = w->Wet (from);
	s->start = now;
	s->life = s->wet ? 0.45f : 0.75f;
	s->size = 40 * size;
	s->seed = Any () * 40;
	memcpy (s->at, from, sizeof(s->at));
	s->rough = crowd > 6;
	for (i=0 ; i<MOST_BITS ; i++)
	{	// what it burns up: the smoke that brought it here
		Along (bits[i].at, -1, from, end);
		if (bits[i].on && bits[i].kind == BIT_SMOKE && Dot (end, end) < s->size * s->size * 1.7f)
			bits[i].on = 0;
	}
	for (i=0 ; i<REACH_VERTS ; i++)
	{
		far = s->size * 1.5f;
		Along (from, far, ball[i], end);
		s->reach[i] = far * w->Trace (from, end, n) - 1.5f;
		if (s->reach[i] < 0.5f)
			s->reach[i] = 0.5f;
	}

	if (s->wet)
	{
		count = (int)(26 * size * share);
		for (i=0 ; i<count && (b = NewBit (BIT_BUBBLE, look, from, 0.5f + Any () * 1.3f, 0.7f + Any () * 0.9f)) ; i++)
			Throw (b, away, 1.6f, 60 + Any () * 170);
		return;
	}
	count = (int)(44 * size * share);
	for (i=0 ; i<count && (b = NewBit (BIT_SPARK, look, from, 0.5f + Any () * 0.4f, 0.35f + Any () * 0.6f)) ; i++)
		Throw (b, away, 1.25f, 140 + Any () * 380);
	count = (int)(150 * size * share * share);
	for (i=0 ; i<count && (b = NewBit (BIT_EMBER, look, from, 0.7f + Any () * 0.7f, 0.35f + Any () * 0.65f)) ; i++)
		Throw (b, away, 1.8f, 40 + Any () * 330);
	count = (int)(16 * size * share);
	for (i=0 ; i<count && (b = NewBit (BIT_CHUNK, look, from, 0.8f + Any () * 1.7f, 0.8f + Any () * 0.8f)) ; i++)
	{
		Throw (b, away, 1.1f, 90 + Any () * 230);
		b->vel[2] += 60;
		w->Light (from, b->light);
	}
	count = (int)(7 * size * share + 0.5f);
	for (i=0 ; i<count && (b = NewBit (BIT_SMOKE, look, from, (9 + Any () * 9) * size, 0.9f + Any () * 0.7f)) ; i++)
	{
		Throw (b, away, 1.4f, 20 + Any () * 60);
		b->fades = 1;
		b->vel[2] += 14;
		w->Light (from, b->light);
	}
}

void UpFx_Impact (const upworld_t *w, uplook_t look, const float *at, const float *away, float size)
{
	bit_t	*b;
	v3		from;
	float	share = Share ();
	int		i, count, wet;

	Along (at, 1, away, from);
	wet = w->Wet (from);
	size = Clamp (0.5f, size, 4);
	count = (int)ceilf ((look == UP_METAL ? 3 : 7) * sqrtf (size) * share);
	for (i=0 ; !wet && i<count && (b = NewBit (BIT_SPARK, look, from, 0.22f + Any () * 0.22f, 0.12f + Any () * 0.28f)) ; i++)
		Throw (b, away, 0.9f, 70 + Any () * 190);
	count = look == UP_METAL ? (int)ceilf (3 * sqrtf (size) * share) : 0;
	for (i=0 ; i<count && (b = NewBit (wet ? BIT_BUBBLE : BIT_CHUNK, look, from, 0.25f + Any () * 0.45f, 0.4f + Any () * 0.4f)) ; i++)
	{
		Throw (b, away, 0.8f, 50 + Any () * 90);
		b->vel[2] += 25;
		w->Light (from, b->light);
	}
	if (!wet && (b = NewBit (BIT_SMOKE, look, from, 2.2f + 0.8f * size, 0.3f + Any () * 0.25f)))
	{
		Throw (b, away, 0.3f, 14 + Any () * 12);
		w->Light (from, b->light);
	}
}

void UpFx_Flash (uplook_t look, int key, const float *at, const float *way, float size)
{
	flash_t	*f = &flashes[0];
	int		i;

	for (i=0 ; i<MOST_FLASHES ; i++)
	{
		if (flashes[i].on && flashes[i].key == key)
		{
			f = &flashes[i];
			break;
		}
		if (!flashes[i].on || (f->on && flashes[i].start < f->start))
			f = &flashes[i];
	}
	if (!f->on || f->key != key || now - f->start > 0.05)
	{
		f->start = now;
		f->turn = Any () * 6.28f;
	}
	dirty = 1;
	f->on = 1;
	f->look = look;
	f->key = key;
	f->size = size;
	memcpy (f->at, at, sizeof(f->at));
	memcpy (f->way, way, sizeof(f->way));
	Unit (f->way);
}

void UpFx_Trail (const upworld_t *w, uplook_t look, const float *from, const float *to, float size)
{
	bit_t	*b;
	v3		way, at, back;
	float	length, d, apart = look == UP_FIRE ? 9 : 14, share = Share ();
	int		wet;

	Along (to, -1, from, way);
	length = Unit (way);
	if (length <= 0 || length > 500)
		return;				// it's jumped
	for (d=Any () * apart ; d<length ; d+=apart / share)
	{
		Along (from, d, way, at);
		at[0] += Either ();
		at[1] += Either ();
		at[2] += Either ();
		wet = w->Wet (at);
		back[0] = -way[0];
		back[1] = -way[1];
		back[2] = -way[2];
		if (wet)
		{
			if ((b = NewBit (BIT_BUBBLE, look, at, 0.4f + Any () * 0.7f, 0.6f + Any () * 0.6f)))
				Throw (b, back, 0.8f, 20 + Any () * 20);
			continue;
		}
		if (look == UP_FIRE && (b = NewBit (BIT_SMOKE, look, at, (3 + Any () * 2) * size, 0.5f + Any () * 0.4f)))
		{
			Throw (b, back, 0.5f, 10 + Any () * 14);
			b->vel[2] += 8;
			w->Light (at, b->light);
		}
		if ((look != UP_FIRE || Any () < 0.6f * size) && (b = NewBit (BIT_SPARK, look, at, 0.3f * size, 0.12f + Any () * 0.22f)))
			Throw (b, back, 0.5f, 60 + Any () * 60);
	}
}

static beam_t_ *Beam (int look, int key, const float *from, const float *to, int rail)
{
	beam_t_	*b = &beams[0];
	int		i;

	for (i=0 ; i<MOST_BEAMS ; i++)
	{
		if (!rail && beams[i].on && !beams[i].rail && beams[i].key == key)
		{
			b = &beams[i];
			break;
		}
		if (!beams[i].on || (b->on && beams[i].seen < b->seen))
			b = &beams[i];
	}
	if (rail || !b->on || b->rail || b->key != key)
		b->start = now;
	dirty = 1;
	b->on = 1;
	b->look = look;
	b->key = key;
	b->rail = rail;
	b->seen = now;
	memcpy (b->from, from, sizeof(b->from));
	memcpy (b->to, to, sizeof(b->to));
	return b;
}

void UpFx_Beam (uplook_t look, int key, const float *from, const float *to)
{
	Beam (look, key, from, to, 0);
}

void UpFx_Rail (uplook_t look, const float *from, const float *to)
{
	Beam (look, 0, from, to, 1);
}

/*
==============================================================================

AS TIME GOES

==============================================================================
*/

static void Move (const upworld_t *w, bit_t *b, float step)
{
	static const float	weight[5] = {0.8f, 1, -0.02f, -0.12f, 0.25f}, drag[5] = {0.9f, 0.4f, 2.4f, 3.2f, 1.6f};
	v3		to, n;
	float	f, slow = 1 - drag[b->kind] * step;
	int		k;

	if (b->still)
		return;
	b->vel[2] -= pull * weight[b->kind] * step;
	for (k=0 ; k<3 ; k++)
		b->vel[k] *= slow > 0 ? slow : 0;
	Along (b->at, step, b->vel, to);
	f = w->Trace (b->at, to, n);
	if (f >= 1)
	{
		if (b->kind == BIT_BUBBLE && !w->Wet (to))
			b->on = 0;			// up at the surface
		else if ((b->kind == BIT_SPARK || b->kind == BIT_EMBER) && w->Wet (to))
			b->on = 0;
		memcpy (b->at, to, sizeof(to));
		return;
	}
	for (k=0 ; k<3 ; k++)
		b->at[k] += (to[k] - b->at[k]) * f + n[k] * 0.2f;
	if (b->kind == BIT_SMOKE || b->kind == BIT_BUBBLE)
	{	// along the wall
		Along (b->vel, -Dot (b->vel, n), n, b->vel);
		return;
	}
	Along (b->vel, -1.45f * Dot (b->vel, n), n, b->vel);
	for (k=0 ; k<3 ; k++)
		b->vel[k] *= 0.7f;
	b->spin *= 0.6f;
	if (n[2] > 0.7f && Dot (b->vel, b->vel) < 900)
		b->still = 1;
}

void UpFx_Run (const upworld_t *w, double time)
{
	float	step = (float)(time - now);
	int		i;

	if (step <= 0 && step > -1)
		return;				// a game's clock is put back a little now and then
	if (step < 0)
		UpFx_Clear ();		// another level's
	if (step < 0 || step > 2)
		step = 0;
	now = time;
	pull = w->gravity;
	if (step > 0.1f)
		step = 0.1f;
	for (i=0 ; i<MOST_SHELLS ; i++)
		if (shells[i].on && now >= shells[i].start + shells[i].life)
			shells[i].on = 0;
	for (i=0 ; i<MOST_FLASHES ; i++)
		if (flashes[i].on && now >= flashes[i].start + 0.07)
			flashes[i].on = 0;
	for (i=0 ; i<MOST_BEAMS ; i++)
		if (beams[i].on && now >= beams[i].seen + (beams[i].rail ? 0.7 : 0.1))
			beams[i].on = 0;
	for (i=0 ; i<MOST_BITS ; i++)
	{
		if (!bits[i].on)
			continue;
		if (now >= bits[i].start + bits[i].life)
			bits[i].on = 0;
		else if (step > 0)
			Move (w, &bits[i], step);
	}
}

/*
==============================================================================

WHAT'S SHOWN

==============================================================================
*/

// A ball of something thick: thinnest at its edge, where there's least of it to see through
static void Ball (const v3 *at, const v3 *rgb, const float *alpha, const short (*tris)[3], int num)
{
	int		i, j;

	if (!Room (num))
		return;
	for (i=0 ; i<num ; i++)
		for (j=0 ; j<3 ; j++)
			Corner (at[tris[i][j]], rgb[tris[i][j]], alpha[tris[i][j]]);
}


/*
A blast's fire, or the bubble it makes in water.  It's shaded by the way its
surface really faces, squashed on a wall or not, so its edge is always soft.
Fire comes apart as it cools, the coldest of it first
*/
static void ShowLayer (const shell_t *s, const float *eye, float scale, float hotter)
{
	static v3		at[BALL_VERTS], rgb[BALL_VERTS], normals[BALL_VERTS];
	static float	alpha[BALL_VERTS], reach[BALL_VERTS], lumps[BALL_VERTS];
	float	t = Clamp (0, (float)(now - s->start) / s->life, 1), grown, r, hot, edge, far;
	int		i, k, num = s->rough ? REACH_VERTS : BALL_VERTS, numtris = s->rough ? ROUGH_TRIS : BALL_TRIS;
	const short	(*tris)[3] = s->rough ? (const short (*)[3])rough : (const short (*)[3])fine;
	v3		look, e1, e2, n;

	grown = 1 - powf (1 - t, 3.2f);
	if (s->wet)
		grown = t < 0.6f ? sinf (t / 0.6f * (float)M_PI * 0.5f) : 1 - (t - 0.6f) * 0.9f;		// it falls in on itself
	memcpy (reach, s->reach, sizeof(s->reach));
	for (i=REACH_VERTS ; i<num ; i++)
		reach[i] = reach[between[i][0]] < reach[between[i][1]] ? reach[between[i][0]] : reach[between[i][1]];
	for (i=0 ; i<num ; i++)
	{
		lumps[i] = Lumps (ball[i], s->seed + scale * 3, t * 3);
		r = s->size * scale * (0.16f + 0.84f * grown) * (1 + (s->wet ? 0.10f : 0.32f) * lumps[i]);
		if (r > reach[i])
			r = reach[i];
		Along (s->at, r, ball[i], at[i]);
		if (!s->wet && r < reach[i])
			at[i][2] += (reach[i] - r < 10 ? reach[i] - r : 10) * t * t;
	}
	memset (normals, 0, sizeof(normals));
	for (i=0 ; i<numtris ; i++)
	{
		Along (at[tris[i][1]], -1, at[tris[i][0]], e1);
		Along (at[tris[i][2]], -1, at[tris[i][0]], e2);
		Cross (e1, e2, n);
		for (k=0 ; k<3 ; k++)
			Along (normals[tris[i][k]], 1, n, normals[tris[i][k]]);
	}
	for (i=0 ; i<num ; i++)
	{
		Unit (normals[i]);
		Along (eye, -1, at[i], look);
		far = Unit (look);
		edge = Clamp (0, fabsf (Dot (look, normals[i])), 1) * Clamp (0, (far - 6) / 20, 1);	// not a wall of it in one's eyes
		if (s->wet)
		{
			static const float	water[3] = {0.55f, 0.78f, 0.88f};

			hot = Clamp (0, 1 - t * 2.4f, 1);
			Heat (s->look, hot, rgb[i]);
			for (k=0 ; k<3 ; k++)
				rgb[i][k] = rgb[i][k] * hot + water[k] * (1 - hot);
			alpha[i] = (0.12f + 0.75f * edge * (1 - edge) + 0.4f * hot * edge) * (1 - Ease (0.5f, 1, t));
			continue;
		}
		hot = 1.05f + hotter - 1.35f * t + 0.5f * lumps[i];
		Heat (s->look, hot, rgb[i]);
		alpha[i] = Ease (0.08f, 0.85f, edge) * Ease (-0.55f, 0.1f, lumps[i] + 1.15f - 2.1f * t) * (1 - Ease (0.55f, 1, t));
	}
	Ball (at, rgb, alpha, tris, numtris);
}

static void ShowShell (const shell_t *s, const float *eye)
{
	ShowLayer (s, eye, 1, 0);
	if (!s->wet)
		ShowLayer (s, eye, 0.62f, 0.25f);
}

static void ShowSmoke (const bit_t *b, const float *eye)
{
	v3		at[SMALL_VERTS], rgb[SMALL_VERTS], look, tint;
	float	alpha[SMALL_VERTS], t = (float)(now - b->start) / b->life, r, edge, hot = b->look == UP_METAL ? 0 : 0.55f - t * 1.6f;
	int		i, k;

	if (hot > 0)
		Heat (b->look, hot, tint);
	for (i=0 ; i<SMALL_VERTS ; i++)
	{
		r = b->size * (0.45f + 0.75f * sqrtf (t)) * (1 + 0.3f * Lumps (ball[i], b->seed, t));
		Along (b->at, r, ball[i], at[i]);
		Along (eye, -1, at[i], look);
		Unit (look);
		edge = fabsf (Dot (look, ball[i]));
		for (k=0 ; k<3 ; k++)
		{
			rgb[i][k] = (0.10f + 0.36f * b->light[k]) * (0.8f + 0.2f * ball[i][2]);
			if (hot > 0)
				rgb[i][k] += (tint[k] - rgb[i][k]) * hot * 1.6f;
		}
		alpha[i] = 0.38f * edge * edge * (1 - t) * (b->fades ? Ease (0.12f, 0.5f, t) : 1);
	}
	Ball (at, rgb, alpha, (const short (*)[3])small, SMALL_TRIS);
}

static void ShowBubble (const bit_t *b, const float *eye)
{
	v3		at[SMALL_VERTS], rgb[SMALL_VERTS], look;
	float	alpha[SMALL_VERTS], t = (float)(now - b->start) / b->life;
	int		i;

	for (i=0 ; i<12 ; i++)
	{
		Along (b->at, b->size, ball[i], at[i]);
		Along (eye, -1, at[i], look);
		Unit (look);
		rgb[i][0] = 0.62f + 0.3f * ball[i][2];
		rgb[i][1] = 0.80f + 0.2f * ball[i][2];
		rgb[i][2] = 0.90f;
		alpha[i] = (0.25f + 0.5f * (1 - fabsf (Dot (look, ball[i])))) * (t < 0.7f ? 1 : (1 - t) / 0.3f);
	}
	if (Room (20))
	{
		static const short	twenty[20][3] = {{0,11,5},{0,5,1},{0,1,7},{0,7,10},{0,10,11},{1,5,9},{5,11,4},{11,10,2},{10,7,6},{7,1,8},
			{3,9,4},{3,4,2},{3,2,6},{3,6,8},{3,8,9},{4,9,5},{2,4,11},{6,2,10},{8,6,7},{9,8,1}};

		Ball (at, rgb, alpha, twenty, 20);
	}
}

static void ShowChunk (const bit_t *b)
{
	static const signed char	corners[5][3] = {{1,1,-1}, {-1,1,0}, {-1,-1,-1}, {1,-1,0}, {0,0,1}};
	static const signed char	sides[6][3] = {{0,1,4}, {1,2,4}, {2,3,4}, {3,0,4}, {0,2,1}, {0,3,2}};
	float	t = (float)(now - b->start), turn = b->seed + b->spin * t, c = cosf (turn), s = sinf (turn), left = b->life - t, glow, d, shade;
	v3		at[5], p, x, n, e1, e2, rgb, hot;
	int		i, k;

	if (!Room (6))
		return;
	for (i=0 ; i<5 ; i++)
	{	// round its axis
		for (k=0 ; k<3 ; k++)
			p[k] = corners[i][k] * b->size * (1 + 0.35f * sinf (b->seed * (i*3 + k + 1)));
		Cross (b->axis, p, x);
		d = Dot (b->axis, p) * (1 - c);
		for (k=0 ; k<3 ; k++)
			at[i][k] = b->at[k] + p[k]*c + x[k]*s + b->axis[k]*d;
	}
	glow = b->look == UP_METAL ? 0 : Clamp (0, 1 - t * 1.8f, 1);
	Heat (b->look, 0.35f + 0.5f * glow, hot);
	for (i=0 ; i<6 ; i++)
	{
		Along (at[sides[i][1]], -1, at[sides[i][0]], e1);
		Along (at[sides[i][2]], -1, at[sides[i][0]], e2);
		Cross (e1, e2, n);
		Unit (n);
		shade = 0.65f + 0.35f * n[2];
		for (k=0 ; k<3 ; k++)
			rgb[k] = (0.06f + 0.42f * b->light[k]) * shade * (1 - glow) + hot[k] * glow;
		for (k=0 ; k<3 ; k++)
			Corner (at[sides[i][k]], rgb, left < 0.2f ? left / 0.2f : 1);
	}
}

// Bright along its middle and nothing at its edges: two crossed blades, so it's the same from any side
static void Streak (const float *from, const float *to, float widefrom, float wide, const float *a, const float *b, float bright, float tail)
{
	static const float	none[3] = {0, 0, 0};
	v3		way, side[2], out[2];
	float	dim[3], lit[3];
	int		i, j, k;

	Along (to, -1, from, way);
	if (Unit (way) <= 0 || !Room (8))
		return;
	Sides (way, side[0], side[1]);
	for (k=0 ; k<3 ; k++)
	{
		dim[k] = a[k] * bright * tail;
		lit[k] = b[k] * bright;
	}
	for (i=0 ; i<2 ; i++)
		for (j=-1 ; j<=1 ; j+=2)
		{
			Along (from, widefrom * j, side[i], out[0]);
			Along (to, wide * j, side[i], out[1]);
			Corner (from, dim, 1);
			Corner (to, lit, 1);
			Corner (out[0], none, 1);
			Corner (out[0], none, 1);
			Corner (to, lit, 1);
			Corner (out[1], none, 1);
		}
}

static void ShowSpark (const bit_t *b)
{
	float	t = (float)(now - b->start) / b->life, speed;
	v3		way, tail, rgb, cool;

	memcpy (way, b->vel, sizeof(way));
	speed = Unit (way);
	Along (b->at, -Clamp (1, speed * 0.028f, 13), way, tail);
	if (speed <= 0)
		tail[2] -= 1;
	Heat (b->look, 1 - 0.65f * t, rgb);
	Heat (b->look, 0.7f - 0.6f * t, cool);
	Streak (tail, b->at, b->size * 0.35f, b->size, cool, rgb, 1 - t * t, 0.15f);
}

// the square of one color that Quake's own explosion is of
static void ShowEmber (const bit_t *b, const float *eye)
{
	static const int corners[6] = {0, 1, 2, 0, 2, 3};
	float	t = (float)(now - b->start) / b->life;
	v3		way, x, y, rgb, at[4];
	int		i;

	Along (b->at, -1, eye, way);
	if (Unit (way) < 8 || !Room (2))
		return;
	Sides (way, x, y);
	Heat (b->look, (float)(int)((1 - t) * 7) / 8 + 0.12f, rgb);		// in steps, as a palette goes
	for (i=0 ; i<4 ; i++)
	{
		Along (b->at, i == 1 || i == 2 ? b->size : -b->size, x, at[i]);
		Along (at[i], i > 1 ? b->size : -b->size, y, at[i]);
	}
	for (i=0 ; i<6 ; i++)
		Corner (at[corners[i]], rgb, t < 0.75f ? 1 : (1 - t) * 4);
}

// Tongues of fire out of a barrel, the middle one longest
static void ShowFlash (const flash_t *f)
{
	float	t = (float)(now - f->start) / 0.07f, a, length, bright = 1 - t * 0.8f;
	v3		x, y, way, tip, rgb, cool;
	int		i, k;

	Sides (f->way, x, y);
	Heat (f->look, 1, rgb);
	Heat (f->look, 0.55f, cool);
	for (i=0 ; i<7 ; i++)
	{
		a = f->turn + (i - 1) * (float)M_PI / 3;
		for (k=0 ; k<3 ; k++)
			way[k] = f->way[k] + (i ? 0.75f * (x[k]*cosf (a) + y[k]*sinf (a)) : 0);
		Unit (way);
		length = f->size * (i ? 6.5f + 2.5f * sinf (f->turn * 7 + i * 2.4f) : 15) * (0.7f + 0.5f * t);
		Along (f->at, length, way, tip);
		Streak (tip, f->at, f->size * 0.6f, f->size * (i ? 1.7f : 2.6f), cool, rgb, bright, 0.1f);
	}
}

static float Near (const float *at, const float *eye)
{
	v3		d;

	Along (at, -1, eye, d);
	return Clamp (0.1f, sqrtf (Dot (d, d)) / 160, 1);
}

static void ShowBolt (const beam_t_ *b, const float *eye)
{
	v3		way, x, y, last, at, core, glow, fork, end;
	float	length, d, amp, jig = (float)floor (now * 24) * 1.7f + b->key * 3.3f, p, step;
	int		i, k, n, strand;
	float	near, next;

	Along (b->to, -1, b->from, way);
	length = Unit (way);
	if (length <= 0)
		return;
	Sides (way, x, y);
	Heat (b->look, 1, core);
	Heat (b->look, 0.5f, glow);
	n = (int)Clamp (3, length / 22, 40);
	step = length / n;
	for (strand=0 ; strand<3 ; strand++)
	{
		memcpy (last, b->from, sizeof(last));
		for (i=1 ; i<=n ; i++)
		{
			d = i * step;
			amp = (strand ? 4.5f : 1.8f) * sinf ((float)M_PI * i / n);
			p = jig * (1 + strand * 0.37f) + i * 2.1f + strand * 9;
			Along (b->from, d, way, at);
			for (k=0 ; k<3 ; k++)
				at[k] += amp * (x[k] * sinf (p * 3.1f) + y[k] * cosf (p * 4.7f));
			// thin where it's right by one's eyes, as when they're whose gun it is
			near = Near (last, eye);
			next = Near (at, eye);
			Streak (last, at, near * (strand ? 0.6f : 1.5f), next * (strand ? 0.6f : 1.5f), strand ? glow : core, strand ? glow : core, strand ? 0.8f : 1, 1);
			if (!strand)
				Streak (last, at, 3.6f * near, 3.6f * next, glow, glow, 0.3f, 1);
			if (!strand && i % 5 == 2 && i < n)
			{	// a fork that dies out
				for (k=0 ; k<3 ; k++)
					end[k] = at[k] + way[k] * 13 + 9 * (x[k] * sinf (p * 5.3f) + y[k] * cosf (p * 6.1f));
				memcpy (fork, at, sizeof(fork));
				Streak (end, fork, 0.2f * next, 0.6f * next, glow, core, 0.7f, 0.1f);
			}
			memcpy (last, at, sizeof(last));
		}
	}
}

static void ShowRail (const beam_t_ *b, const float *eye)
{
	v3		way, x, y, last, at, core, glow;
	float	length, d, t = (float)(now - b->start) / 0.7f, r, step, left = 1 - t;
	int		i, k, n;

	Along (b->to, -1, b->from, way);
	length = Unit (way);
	if (length <= 0)
		return;
	Sides (way, x, y);
	Heat (b->look, 1 - 0.4f * t, core);
	Heat (b->look, 0.6f - 0.2f * t, glow);
	memcpy (last, b->from, sizeof(last));
	for (i=0 ; i<8 ; i++)
	{	// more of it where it's near, for it to widen from there
		d = length < 640 ? length * (i + 1) / 8 : i < 6 ? 80 * (i + 1) : i == 6 ? (480 + length) / 2 : length;
		Along (b->from, d, way, at);
		Streak (last, at, (1.4f * left + 0.2f) * Near (last, eye), (1.4f * left + 0.2f) * Near (at, eye), core, core, left * left, 1);
		memcpy (last, at, sizeof(last));
	}
	r = 2.2f + 4 * t;
	step = Clamp (5, length / 220, 60);
	n = (int)(length / step);
	for (i=0 ; i<=n ; i++)
	{	// wound round it, and opening
		d = i * step;
		Along (b->from, d, way, at);
		for (k=0 ; k<3 ; k++)
			at[k] += r * (x[k] * cosf (d * 0.16f) + y[k] * sinf (d * 0.16f));
		if (i)
			Streak (last, at, 0.7f * Near (last, eye), 0.7f * Near (at, eye), glow, glow, left, 1);
		memcpy (last, at, sizeof(last));
	}
}

typedef struct {float far; short shell, bit;} order_t;

static int Further (const void *a, const void *b)
{
	float	x = ((const order_t *)a)->far, y = ((const order_t *)b)->far;

	return x < y ? 1 : x > y ? -1 : 0;
}

// Whether it's for this pass.  What crosses the surface goes with what's beyond it.
static int Side (const upworld_t *w, upside_t side, int eyewet, const float *from, const float *to)
{
	int		beyond;

	if (side == UP_BOTH)
		return 1;
	beyond = w->Wet (from) != eyewet || (from != to && w->Wet (to) != eyewet);
	return beyond == (side == UP_BEYOND);
}

int UpFx_Build (const upworld_t *w, const float *eye, upside_t side, const upvert_t **out, int *laid)
{
	static order_t	order[MOST_SHELLS + MOST_BITS];
	v3		d;
	int		i, n = 0, eyewet = side != UP_BOTH && w->Wet (eye);

	if (!balled)
		MakeBall ();
	put = verts;
	numput = 0;
	room = MOST_VERTS * 2 / 3;
	for (i=0 ; i<MOST_SHELLS ; i++)
		if (shells[i].on && (side == UP_BOTH || (shells[i].wet != eyewet) == (side == UP_BEYOND)))
		{
			Along (shells[i].at, -1, eye, d);
			order[n].far = Dot (d, d);
			order[n].shell = i;
			order[n++].bit = -1;
		}
	for (i=0 ; i<MOST_BITS ; i++)
		if (Live (&bits[i]) && bits[i].kind != BIT_SPARK && Side (w, side, eyewet, bits[i].at, bits[i].at))
		{
			Along (bits[i].at, -1, eye, d);
			order[n].far = Dot (d, d);
			order[n++].bit = i;
		}
	qsort (order, n, sizeof(order[0]), Further);
	for (i=0 ; i<n ; i++)
	{
		if (order[i].bit < 0)
			ShowShell (&shells[order[i].shell], eye);
		else if (bits[order[i].bit].kind == BIT_SMOKE)
		{
			if (order[i].far > bits[order[i].bit].size * bits[order[i].bit].size * 2.5f)		// not from inside it
				ShowSmoke (&bits[order[i].bit], eye);
		}
		else if (bits[order[i].bit].kind == BIT_BUBBLE)
			ShowBubble (&bits[order[i].bit], eye);
		else if (bits[order[i].bit].kind == BIT_EMBER)
			ShowEmber (&bits[order[i].bit], eye);
		else
			ShowChunk (&bits[order[i].bit]);
	}
	*laid = numput;
	room = MOST_VERTS;
	for (i=0 ; i<MOST_BEAMS ; i++)
		if (beams[i].on && Side (w, side, eyewet, beams[i].from, beams[i].to))
		{
			if (beams[i].rail)
				ShowRail (&beams[i], eye);
			else
				ShowBolt (&beams[i], eye);
		}
	for (i=0 ; i<MOST_FLASHES ; i++)
		if (flashes[i].on && Side (w, side, eyewet, flashes[i].at, flashes[i].at))
			ShowFlash (&flashes[i]);
	for (i=0 ; i<MOST_BITS ; i++)
		if (Live (&bits[i]) && bits[i].kind == BIT_SPARK && Side (w, side, eyewet, bits[i].at, bits[i].at))
			ShowSpark (&bits[i]);
	*out = verts;
	return numput;
}

const upfxcalls_t	upfx_calls = {UpFx_Clear, UpFx_Blast, UpFx_Impact, UpFx_Flash, UpFx_Trail, UpFx_Beam, UpFx_Rail, UpFx_Run, UpFx_Build};
