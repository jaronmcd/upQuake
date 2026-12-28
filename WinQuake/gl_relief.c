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
// gl_relief.c -- relief worked out from each world texture's own texels,
// for the lights the world shader draws per pixel
//
// A texture's brightness, through the palette, is its height: bright
// stands proud.  Where its name says it's stone, metal plates or wood, and
// its texels show the joints between blocks, plates or planks (mortar's
// rows across it and the joints down each course, plates' thin straight
// seams, planks' evenly spaced seams and their ends), the joints sit low
// and each block's, plate's or plank's edge rounds up to its face over a
// few texels, so a light picks out the courses or boards across a whole
// wall.  Anything else keeps its brightness relief alone.
//
// Each texture gets a second texture beside it: the slopes of its
// brightness height and of its joints' between each texel and its
// neighbours, at Quake's mip levels.  The world shader reads the texel
// it's drawing, so the light keeps Quake's texel grid, and tilts the
// normal by it (gl_shader.c).  All the enhanced light is turned by that
// normal alike, by which way the bake's light comes from (gl_enhance.c),
// so the shape is the same whichever lights are drawn per pixel: a wall
// stays as bright, its light moves across it.

#include <ctype.h>
#include <SDL.h>

#include "quakedef.h"

#undef	min
#undef	max
#define	min(a,b)			((a) < (b) ? (a) : (b))
#define	max(a,b)			((a) > (b) ? (a) : (b))
#define	bound(lo,x,hi)		((x) < (lo) ? (lo) : (x) > (hi) ? (hi) : (x))
#define	VectorClear(v)		((v)[0]=(v)[1]=(v)[2]=0)
#define	VectorNegate(a,b)	((b)[0]=-(a)[0],(b)[1]=-(a)[1],(b)[2]=-(a)[2])

cvar_t	r_relief = {"r_relief", "1", true};			// how strongly brightness stands proud (0 off)
cvar_t	r_reliefjoints = {"r_reliefjoints", "1", true};	// how deep joints between blocks, plates and planks sit (0 off)
cvar_t	r_wornedges = {"r_wornedges", "0.5", true};	// how far outside corners are worn round (0 off)
static cvar_t r_rockrelief = {"r_rockrelief", "1", true};
cvar_t	r_reliefround = {"r_reliefround", "1", true};	// how round: joints' edges, and bumps smoothed (0 square, rebuilds)

#define	ROW_JOINT	1
#define	COLUMN_JOINT	2

// edges round into their joints over this many texels at r_reliefround 1:
// blocks' worn ones wider, planks' and plates' crisper
#define	STONE_RAMP	4
#define	CRISP_RAMP	3

#define	MOST_TEXELS	(1024*1024)		// bigger isn't looked into: brightness alone
#define	MAX_BEVELS	6				// worn corners a face keeps, the longest

static GLuint	*reliefs;		// the textures made, to free on the next map
static int		jointed[4];		// textures whose joints were found, by family

// Rock profiles and stone and metal joints, kept for cutting the wall mesh and its worn edges.
typedef struct
{
	texture_t	*tx;
	byte		*depth;		// stone profile before SendSlopes builds the mip levels
	byte		*joints;		// ROW_JOINT | COLUMN_JOINT per texel
	int			width, height;
	qboolean	rock;
	float		*cuts[2];
	int			numcuts[2];
} texturejoints_t;

static texturejoints_t	*texturejoints;
static int				numtexturejoints, maxtexturejoints;
static int		numreliefs, maxreliefs;
static float	builtround = -1;

/*
=============================================================================

WHAT A TEXTURE PICTURES

=============================================================================
*/

typedef struct
{
	int		width, height;
	byte	*bright;		// per texel, through the palette
	float	mean;
	byte	*joints;		// ROW_JOINT | COLUMN_JOINT per texel
} analysis_t;

static float BrightAt (analysis_t *a, int x, int y)
{
	x = ((x % a->width) + a->width) % a->width;
	y = ((y % a->height) + a->height) % a->height;
	return a->bright[y * a->width + x];
}

/*
================
FindSeams

A plate's seams: thin dark lines straight across, or down, the whole
texture.  A painted band thicker than a seam, or more lines than a few
plates have, is decoration, and lines closer than a plate's width are a
pattern: studs or streaks.  Rows when rows, else columns, as "line" says.
================
*/
static qboolean FindSeams (analysis_t *a, qboolean rows, byte *line)
{
	int		count = rows ? a->height : a->width, length = rows ? a->width : a->height;
	int		i, j, darker, seams = 0, start, step, run, k, numruns = 0;
	int		runstart[64], runlen[64], next;
	float	dark = a->mean * 0.8f;

	for (i=0 ; i<count ; i++)
	{
		for (j=0, darker=0 ; j<length ; j++)
			darker += (rows ? BrightAt (a, j, i) : BrightAt (a, i, j)) < dark;
		line[i] = darker >= 0.55f * length;
		seams += line[i];
	}
	if (!seams || seams > 0.25f * count)
		return false;

	// each run of them round the texture as it tiles, from a line that isn't one
	for (start=0 ; line[start] ; start++)
		;
	for (step=1, run=0 ; step<=count ; step++)
	{
		if (line[(start + step) % count])
		{
			run++;
			continue;
		}
		if (run > 3)
			for (k=1 ; k<=run ; k++)
				line[(start + step - k) % count] = 0;	// a painted band
		else if (run > 0 && numruns < 64)
		{
			runstart[numruns] = step - run;
			runlen[numruns++] = run;
		}
		run = 0;
	}
	for (k=0 ; k<numruns ; k++)
	{
		next = k + 1 < numruns ? runstart[k+1] : runstart[0] + count;
		if (next - (runstart[k] + runlen[k]) < 12)
			return false;
	}
	return numruns > 0;
}

static void AnalyzeMetal (analysis_t *a)
{
	byte	rowline[1024], colline[1024];
	qboolean	rows, columns;
	int		x, y;

	if (a->width > 1024 || a->height > 1024)
		return;
	rows = FindSeams (a, true, rowline);
	columns = FindSeams (a, false, colline);
	if (!rows && !columns)
		return;
	a->joints = calloc (a->width * a->height, 1);
	if (!a->joints)
		return;
	for (y=0 ; y<a->height ; y++)
		for (x=0 ; x<a->width ; x++)
			a->joints[y * a->width + x] = (rows && rowline[y] ? ROW_JOINT : 0) | (columns && colline[x] ? COLUMN_JOINT : 0);
}

/*
================
FindPlanks

Evenly spaced seams the length of the texture between planks of one width,
and across each plank its ends.  A seam is a valley, darker than the wood a
texel or two to either side, for nearly the whole of its line; grain
wanders, so it's a valley only here and there, and lines that are valleys
at no even spacing are grain too.  Grain runs along a plank, so an end
across it can be fainter and still be one.
================
*/
static qboolean ValleyAt (analysis_t *a, qboolean columns, int line, int j, float valley)
{
	float	here, before, after;

	if (columns)
	{
		here = BrightAt (a, line, j);
		before = BrightAt (a, line - 1, j) + BrightAt (a, line - 2, j);
		after = BrightAt (a, line + 1, j) + BrightAt (a, line + 2, j);
	}
	else
	{
		here = BrightAt (a, j, line);
		before = BrightAt (a, j, line - 1) + BrightAt (a, j, line - 2);
		after = BrightAt (a, j, line + 1) + BrightAt (a, j, line + 2);
	}
	return here < valley * min (before, after) * 0.5f;
}

static void FindPlanks (analysis_t *a)
{
	float	score[1024], sum, mean, bestmean = 0;
	int		pass, count, length, line, j, p, o, valleys, all;
	int		found = 0, period = 0, offset = 0, across, start;
	qboolean	columns = true, trycolumns;
	byte	seambit, endbit;

	if (a->width > 1024 || a->height > 1024)
		return;
	for (pass=0 ; pass<2 ; pass++)
	{
		trycolumns = pass == 0;
		count = trycolumns ? a->width : a->height;
		length = trycolumns ? a->height : a->width;
		for (line=0 ; line<count ; line++)
		{
			for (j=0, valleys=0 ; j<length ; j++)
				valleys += ValleyAt (a, trycolumns, line, j, 0.88f);
			score[line] = (float)valleys / length;
		}
		// the narrowest planks of one width, at least two to a tile, whose
		// every seam is one
		for (p=8 ; p<=count/2 ; p++)
		{
			if (count % p)
				continue;
			for (o=0 ; o<p ; o++)
			{
				for (line=o, sum=0, all=1 ; line<count && all ; line+=p)
				{
					all = score[line] >= 0.75f;
					sum += score[line];
				}
				mean = sum / (count / p);
				if (all && (!found || p < period || (p == period && mean > bestmean)))
				{
					found = 1;
					columns = trycolumns;
					period = p;
					offset = o;
					bestmean = mean;
				}
			}
		}
	}
	if (!found)
		return;

	count = columns ? a->width : a->height;
	length = columns ? a->height : a->width;
	seambit = columns ? COLUMN_JOINT : ROW_JOINT;
	endbit = columns ? ROW_JOINT : COLUMN_JOINT;
	a->joints = calloc (a->width * a->height, 1);
	if (!a->joints)
		return;
#define	MARK(acr, along, bit)	(a->joints[(columns ? (along) : (acr)) * a->width + (columns ? (acr) : (along))] |= (bit))
	for (line=offset ; line<count ; line+=period)
		for (j=0 ; j<length ; j++)
			MARK (line, j, seambit);
	for (start=offset ; start<offset+count ; start+=period)
		for (j=0 ; j<length ; j++)
		{
			for (across=start+1, valleys=0 ; across<start+period ; across++)
				valleys += ValleyAt (a, !columns, j, across % count, 0.92f);
			if (valleys >= 0.6f * (period - 1))
				for (across=start+1 ; across<start+period ; across++)
					MARK (across % count, j, endbit);
		}
#undef	MARK
}

/*
================
AnalyzeStone

Mortar is darker than the blocks it lies between: a row of it runs dark
nearly all the way across, and a joint between two blocks dark nearly all
the way down their course.  Dark texels scattered about are only the
stone's own colour, and mortar is often only a little darker (0.6 to 0.8
of the mean).  Rock by name is rock: its strata can run in dark rows that
would pass for mortar.
================
*/
static void AnalyzeStone (analysis_t *a, char *name)
{
	int		w = a->width, h = a->height, x, y, count, rowcount = 0;
	int		start, step, courses = 0, jointed = 0, ncourse, k, ncols;
	byte	rows[1024], *joints;
	int		course[1024], cols[1024];
	float	dark = a->mean * 0.8f;

	if (!Q_strncasecmp (name, "rock", 4) || !Q_strncasecmp (name, "uwall", 5))
		return;
	if (w > 1024 || h > 1024)
		return;
	for (y=0 ; y<h ; y++)
	{
		for (x=0, count=0 ; x<w ; x++)
			count += a->bright[y * w + x] < dark;
		rows[y] = count >= 0.55f * w;
		rowcount += rows[y];
	}
	if (!rowcount || rowcount > 0.4f * h)
		return;

	joints = calloc (w * h, 1);
	if (!joints)
		return;
	for (y=0 ; y<h ; y++)
		if (rows[y])
			for (x=0 ; x<w ; x++)
				joints[y * w + x] = ROW_JOINT;

	// the courses between rows of mortar, from one row round to it again
	for (start=0 ; !rows[start] ; start++)
		;
	for (step=1, ncourse=0 ; step<=h ; step++)
	{
		y = (start + step) % h;
		if (!rows[y])
		{
			course[ncourse++] = y;
			if (step < h)
				continue;
		}
		if (ncourse >= 2)
		{
			courses++;
			for (x=0, ncols=0 ; x<w ; x++)
			{
				for (k=0, count=0 ; k<ncourse ; k++)
					count += a->bright[course[k] * w + x] < dark;
				if (count >= 0.6f * ncourse)
					cols[ncols++] = x;
			}
			// a course dark across most of it is shading, not joints
			if (ncols && ncols <= 0.4f * w)
			{
				jointed++;
				for (x=0 ; x<ncols ; x++)
					for (k=0 ; k<ncourse ; k++)
						joints[course[k] * w + cols[x]] |= COLUMN_JOINT;
			}
		}
		ncourse = 0;
	}
	if (courses && jointed * 2 >= courses)
		a->joints = joints;		// masonry
	else
		free (joints);
}

/*
=============================================================================

THE RELIEF TEXTURES

=============================================================================
*/

// Stable across rebuilds, without changing the game's random stream.
static float WearNoise (unsigned edge, unsigned step)
{
	unsigned value = edge * 0x9e3779b9u + step * 0x85ebca6bu + 1u;

	value ^= value >> 16;
	value *= 0x7feb352du;
	value ^= value >> 15;
	return (value & 65535u) / 65535.0f;
}

// Continuous along an edge even when the BSP splits it into pieces.
static float StoneNoise (float x, unsigned seed)
{
	int i = (int)floorf (x);
	float t = x - i;
	t = t * t * (3 - 2 * t);
	return (1 - t) * WearNoise (seed, i) + t * WearNoise (seed, i + 1);
}

// Distance to the mortar in either direction along a row or column.
// The two ramps multiply at a brick corner, rounding it in both axes.
static float BrickRamp (const byte *line, int stride, int length, int pos, int ramp)
{
	int d;
	float t;

	for (d=1 ; d<ramp && d<length ; d++)
		if (line[((pos + d) % length)*stride] || line[((pos + length - d) % length)*stride])
			break;
	t = d < length ? (float)d / ramp : 1;
	return t * sqrtf (3 - 2 * t);
}

// Count an uninterrupted stretch, including blocks crossing a texture seam.
static int BrickSpan (const byte *line, int stride, int length, int start, int mask)
{
	int n;

	for (n=0 ; n<length && !(line[((start+n) % length)*stride] & mask) ; n++)
		;
	return n;
}

// Give each block its own plane, pivoting about its centre. Keep the
// mortar level and keep even the highest corner inside the BSP wall.
// The shader-only fallback takes its slopes from the same tilted plane.
static void StoneHeights (analysis_t *a, int ramp, float *joint, byte *depth)
{
	int w = a->width, h = a->height, row, first, y, x, start, k, i, u;
	int rows = 0, cols = 0, left = 0, v = 0;
	const float maxlean = 0.54f, maxpitch = 0.42f, base = 0.74f, variation = 0.54f;
	// Each tilt spans half its range on either side of the block centre,
	// and its random coefficient is at most 0.5.
	const float peak = base + variation + 0.25f * (maxlean + maxpitch);
	float face = 1, lean = 0, pitch = 0, rim, dark, height;

	// AnalyzeStone only accepts courses separated by horizontal mortar.
	for (row=0 ; row<h && !(a->joints[row*w] & ROW_JOINT) ; row++)
		;
	for (first=row, k=0 ; k<h ; k++)
	{
		y = (first + k) % h;
		if (a->joints[y*w] & ROW_JOINT)
		{
			row = y;
			v = 0;
			rows = 0;
		}
		else if (!rows)
		{
			// A column joint can cross the entire course. Count rows
			// using the horizontal mortar bit alone.
			rows = BrickSpan (a->joints, w, h, y, ROW_JOINT);
		}
		start = BrickSpan (a->joints + y*w, 1, w, 0, COLUMN_JOINT);
		for (x=0 ; x<w ; x++)
		{
			u = (start + x) % w;
			i = y*w + u;
			height = 0.12f;
			if (!a->joints[i])
			{
				if (!x || a->joints[y*w + (u+w-1) % w])
				{
					left = x;
					cols = BrickSpan (a->joints + y*w, 1, w, u, COLUMN_JOINT);
					face = base + variation * WearNoise (row, u);
					lean = cols == w ? 0 : (WearNoise (row, u + w) - 0.5f) * min (maxlean, 0.032f * cols);
					pitch = (WearNoise (row, u + 2*w) - 0.5f) * min (maxpitch, 0.038f * rows);
				}
				dark = bound (0, 1 - a->bright[i] / a->mean, 1);
				rim = BrickRamp (a->joints + y*w, 1, w, u, ramp)
					* BrickRamp (a->joints + u, w, h, y, ramp);
				height = face + lean * ((x-left+0.5f)/cols - 0.5f)
					+ pitch * ((v+0.5f)/rows - 0.5f);
				// One raised brick can invalidate the entire wall in
				// TriangleFitsSolid. Fit the relief behind the wall plane.
				height = 0.12f + (height - 0.30f) * (0.88f / (peak - 0.30f)) * rim * (1 - dark * (1 - rim));
			}
			joint[i] = height;
			if (depth)
				depth[i] = (byte)((1 - height) * 255 + 0.5f);
		}
		if (rows)
			v++;
	}
}

/*
================
JointHeights

How far each texel is from a joint, a step at a time in any of eight
directions, as far as the ramp, eased so an edge rounds off into the joint
and onto the face: 0 in the joint, 1 on the face
================
*/
static void JointHeights (analysis_t *a, int ramp, float *out)
{
	int		n = a->width * a->height, *queue, head, tail = 0, i, x, y, dx, dy, next;
	byte	*dist;
	float	t;

	for (i=0 ; i<n ; i++)
		out[i] = 1;
	dist = malloc (n);
	queue = malloc (n * sizeof(int));
	if (!dist || !queue)
	{
		free (dist);
		free (queue);
		return;
	}
	for (i=0 ; i<n ; i++)
	{
		dist[i] = ramp;
		if (a->joints[i])
		{
			dist[i] = 0;
			queue[tail++] = i;
		}
	}
	for (head=0 ; head<tail ; head++)
	{
		i = queue[head];
		if (dist[i] + 1 >= ramp)
			continue;
		x = i % a->width;
		y = i / a->width;
		for (dy=-1 ; dy<=1 ; dy++)
			for (dx=-1 ; dx<=1 ; dx++)
			{
				next = ((y + dy + a->height) % a->height) * a->width + (x + dx + a->width) % a->width;
				if (dist[next] > dist[i] + 1)
				{
					dist[next] = dist[i] + 1;
					queue[tail++] = next;
				}
			}
	}
	for (i=0 ; i<n ; i++)
	{
		t = (float)min (dist[i], ramp) / ramp;
		out[i] = t * t * (3 - 2 * t);
	}
	free (dist);
	free (queue);
}

// passes of a 3x3 rounding over a height, round the texture as it tiles
static void RoundHeights (float *h, int w, int ht, int passes)
{
	float	*tmp;
	int		x, y, p;

	if (passes <= 0 || !(tmp = malloc (w * ht * sizeof(float))))
		return;
	for (p=0 ; p<passes ; p++)
	{
		for (y=0 ; y<ht ; y++)
			for (x=0 ; x<w ; x++)
				tmp[y*w + x] = 0.25f * h[y*w + (x+w-1)%w] + 0.5f * h[y*w + x] + 0.25f * h[y*w + (x+1)%w];
		for (y=0 ; y<ht ; y++)
			for (x=0 ; x<w ; x++)
				h[y*w + x] = 0.25f * tmp[((y+ht-1)%ht)*w + x] + 0.5f * tmp[y*w + x] + 0.25f * tmp[((y+1)%ht)*w + x];
	}
	free (tmp);
}

/*
================
SendSlopes

Each texel's slope to its neighbours along s and along t, of the
brightness height and of the joints', as Quake's mip levels: each level's
heights the mean of the four they cover, its slopes a texel of its own
apart, so a distant wall keeps the shape of its blocks rather than their
texels' noise.  Signed, 127 flat.
================
*/
static void SendSlopes (float *height, float *joint, int w, int h, byte *data)
{
	int		level, x, y, i, nw, nh;
	float	d[4];

	for (level=0 ; level<MIPLEVELS ; level++)
	{
		if (level)
		{
			nw = max (w >> 1, 1);
			nh = max (h >> 1, 1);
			for (y=0 ; y<nh ; y++)
				for (x=0 ; x<nw ; x++)
				{
					i = (2*y) * w + 2*x;
					height[y*nw + x] = 0.25f * (height[i] + height[i + (w > 1)] + height[i + (h > 1) * w] + height[i + (h > 1) * w + (w > 1)]);
					joint[y*nw + x] = 0.25f * (joint[i] + joint[i + (w > 1)] + joint[i + (h > 1) * w] + joint[i + (h > 1) * w + (w > 1)]);
				}
			w = nw;
			h = nh;
		}
		for (y=0 ; y<h ; y++)
			for (x=0 ; x<w ; x++)
			{
				i = y * w + x;
				d[0] = height[i] - height[y*w + (x+1)%w];
				d[1] = height[i] - height[((y+1)%h)*w + x];
				d[2] = joint[i] - joint[y*w + (x+1)%w];
				d[3] = joint[i] - joint[((y+1)%h)*w + x];
				data[i*4 + 0] = (byte)(127 + bound (-127, d[0] * 127, 127) + 0.5f);
				data[i*4 + 1] = (byte)(127 + bound (-127, d[1] * 127, 127) + 0.5f);
				data[i*4 + 2] = (byte)(127 + bound (-127, d[2] * 127, 127) + 0.5f);
				data[i*4 + 3] = (byte)(127 + bound (-127, d[3] * 127, 127) + 0.5f);
			}
		glTexImage2D (GL_TEXTURE_2D, level, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, data);
	}
}

// One valley per mortar run and a shoulder on each adjacent block.
// Sample far enough onto the face to retain its tilt on the coarse mesh.
static void BrickCuts (const byte *line, int stride, int length, int bit, byte *used)
{
	int i, n, j;

	for (i=0 ; i<length ; i++)
	{
		if (!(line[i*stride] & bit) || (line[((i+length-1) % length)*stride] & bit))
			continue;
		for (n=1 ; n<length && (line[((i+n) % length)*stride] & bit) ; n++)
			;
		used[(i+n/2) % length] = 1;
		j = (i+n) % length;
		n = BrickSpan (line, stride, length, j, bit);
		if (n)
		{
			int inset = min (2, (n-1)/2);
			used[(j+inset) % length] = 1;
			used[(j+n-1-inset) % length] = 1;
		}
	}
}

static void MakeGrooveCuts (texturejoints_t *joints)
{
	int w = joints->width, h = joints->height, x, y, axis, i, n;
	byte *used = calloc (w + h, 1);

	if (!used)
		Sys_Error ("MakeGrooveCuts: out of memory");
	if (joints->depth)
	{
		// Horizontal mortar crosses every column.
		BrickCuts (joints->joints, w, h, ROW_JOINT, used + w);
		for (y=0 ; y<h ; y++)
			BrickCuts (joints->joints + y*w, 1, w, COLUMN_JOINT, used);
	}
	else
	{
		for (y=0 ; y<h ; y++)
			for (x=0 ; x<w ; x++)
			{
				qboolean low = joints->joints[y*w + x] != 0;
				int left = (x + w - 1) % w, above = (y + h - 1) % h;

				if (low != (joints->joints[y*w + left] != 0))
					used[x] = used[left] = 1;
				if (low != (joints->joints[above*w + x] != 0))
					used[w + y] = used[w + above] = 1;
			}
	}
	for (axis=0 ; axis<2 ; axis++)
	{
		byte *marked = axis ? used + w : used;
		int count = axis ? h : w;

		for (i=0, n=0 ; i<count ; i++)
			n += marked[i];
		joints->numcuts[axis] = n;
		joints->cuts[axis] = n ? malloc (n * sizeof(float)) : NULL;
		if (n && !joints->cuts[axis])
			Sys_Error ("MakeGrooveCuts: out of memory");
		for (i=0, n=0 ; i<count ; i++)
			if (marked[i])
				joints->cuts[axis][n++] = i + 0.5f;
	}
	free (used);
}

static qboolean IsRock (texture_t *tx)
{
	return !Q_strncasecmp (tx->name, "rock", 4) && COM_TextureFamily (tx->name) == FAMILY_STONE;
}

// One unevenly spaced cut per cell, repeating with the original artwork.
static void MakeRockCuts (texturejoints_t *geometry)
{
	int axis, i;
	for (axis=0 ; axis<2 ; axis++)
	{
		int period = axis ? geometry->height : geometry->width;
		int count = max (1, period / 16);
		geometry->numcuts[axis] = count;
		geometry->cuts[axis] = malloc (count * sizeof(float));
		if (!geometry->cuts[axis])
			Sys_Error ("MakeRockCuts: out of memory");
		for (i=0 ; i<count ; i++)
			geometry->cuts[axis][i] = (i + 0.2f + 0.6f * WearNoise (axis + 93, i)) * period / count;
	}
}

static void MakeRelief (texture_t *tx)
{
	analysis_t	a;
	family_t	family;
	byte		*pixels, *data;
	const byte	*pal, *palette = Mod_TexturePalette (tx);
	float		*joint, *height, l;
	byte		*depth = NULL;
	int			i, n, ramp;
	GLuint		tex;

	tx->reliefnum = 0;
	if (!tx->width || !tx->height || tx->width * tx->height > MOST_TEXELS || tx->name[0] == '*'
		|| !Q_strncmp (tx->name, "sky", 3) || tx->fence)
		return;		// liquids and sky aren't drawn by the world shader; a fence's key would shape it
	n = tx->width * tx->height;
	memset (&a, 0, sizeof(a));
	a.width = tx->width;
	a.height = tx->height;
	a.bright = malloc (n);
	data = malloc (n * 4);
	if (!a.bright || !data)
	{
		free (a.bright);
		free (data);
		return;
	}

	pixels = (byte *)tx + tx->offsets[0];
	for (i=0 ; i<n ; i++)
	{
		pal = palette + pixels[i] * 3;
		l = 0.3f * pal[0] + 0.59f * pal[1] + 0.11f * pal[2];
		a.bright[i] = (byte)l;
		a.mean += l;
	}
	a.mean /= n;

	family = COM_TextureFamily (tx->name);
	if (a.mean >= 1)
	{
		if (family == FAMILY_STONE)
			AnalyzeStone (&a, tx->name);
		else if (family == FAMILY_METAL)
			AnalyzeMetal (&a);
		else if (family == FAMILY_WOOD)
			FindPlanks (&a);
	}
	joint = malloc (n * sizeof(float));

	// the brightness height (its square root: darks spread wider), rounded
	// so a rivet is a dome rather than a texel's noise; the joints', 1 where
	// there are none
	height = malloc (n * sizeof(float));
	if (!height || !joint)
	{
		free (a.bright);
		free (a.joints);
		free (joint);
		free (height);
		free (data);
		return;
	}
	for (i=0 ; i<n ; i++)
	{
		height[i] = sqrtf (a.bright[i] / 255.0f);
		if (!a.joints)
			joint[i] = 1;
	}
	RoundHeights (height, tx->width, tx->height, bound (0, (int)(r_reliefround.value + 0.5f), 4));

	if (a.joints)
	{
		jointed[family]++;
		ramp = family == FAMILY_STONE ? STONE_RAMP : CRISP_RAMP;
		ramp = bound (1, (int)(ramp * r_reliefround.value + 0.5f), 16);
		if (family == FAMILY_STONE)
		{
			depth = malloc (n);
			StoneHeights (&a, ramp, joint, depth);
		}
		else
			JointHeights (&a, ramp, joint);
	}
	else if (a.mean >= 1 && IsRock (tx))
	{
		float mean = sqrtf (a.mean / 255);
		depth = malloc (n);
		if (depth)
			for (i=0 ; i<n ; i++)
				depth[i] = 255 * bound (0, 0.5f + 1.4f * (mean - height[i]) / mean, 1);
	}

	tex = texture_extension_number++;		// as GLQuake names all its textures
	glBindTexture (GL_TEXTURE_2D, tex);
	glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST_MIPMAP_NEAREST);
	glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
	glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
	glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, MIPLEVELS - 1);
	SendSlopes (height, joint, tx->width, tx->height, data);
	glBindTexture (GL_TEXTURE_2D, 0);
	currenttexture = -1;		// GL_Bind's notion of what's bound
	tx->reliefnum = tex;

	if (numreliefs == maxreliefs)
	{
		maxreliefs = maxreliefs ? maxreliefs * 2 : 256;
		reliefs = realloc (reliefs, maxreliefs * sizeof(GLuint));
	}
	if (reliefs)
		reliefs[numreliefs++] = tex;

	if (depth || (a.joints && (family == FAMILY_STONE || family == FAMILY_METAL)))
	{
		texturejoints_t *geometry;

		if (numtexturejoints == maxtexturejoints)
		{
			maxtexturejoints = maxtexturejoints ? maxtexturejoints * 2 : 64;
			texturejoints = realloc (texturejoints, maxtexturejoints * sizeof(*texturejoints));
			if (!texturejoints)
				Sys_Error ("MakeRelief: out of memory");
		}
		geometry = &texturejoints[numtexturejoints++];
		geometry->tx = tx;
		geometry->joints = a.joints;
		geometry->depth = depth;
		geometry->width = a.width;
		geometry->height = a.height;
		geometry->rock = !a.joints;
		if (geometry->rock)
			MakeRockCuts (geometry);
		else
			MakeGrooveCuts (geometry);
		a.joints = NULL;
	}

	free (a.bright);
	free (a.joints);
	free (joint);
	free (height);
	free (data);
}

/*
=============================================================================

WORN EDGES

An outside corner between two of a brush model's faces is worn round: cut
away and rounded between them, each face trimmed back to where the
rounding meets it.  How far onto each face it reaches is set by the
faces' texture families (stone's widest, wood soft, metal a crisp bevel,
anything else gentle) and wanders along the corner.  Where corners meet,
it runs on as the faces about the point allow (see "Where corners meet");
elsewhere it narrows to nothing at the corner's end, so the faces stay
joined as they were.  Each face draws its half of the rounding from the
same points as the face across, so nothing opens between them.  A face
that isn't drawn (out of the map's sight, or turned away) while the face
across is still draws its halves of its roundings, which may be in sight
(gl_rsurf.c), in its own texture: a rounding looks the same whichever
face's drawing brought it.

A face with worn corners draws a mesh in place of its polygon
(gl_rsurf.c): its own outline with the rounding's edge in place of each
worn corner, and its half of each rounding, every point with its normal
(turning from one face's to the other's across the rounding) and its wear,
which shows paler along the rounding's middle (gl_shader.c).  The
corner's outline and its shadows change with it; collision stays the
BSP's.

=============================================================================
*/

#define	WORN_ARC	2			// steps of the rounding on each face's side of it
#define	WORN_POINTS	(2*WORN_ARC + 1)
#define	WORN_STEP	8.0f		// units between points along a corner
#define	WORN_MOST	1.5f		// the widest its wandering takes it, of its width
#define	MAX_OUTLINE	1024		// points round a face's outline

#define	MAX_CHIPS	64
#define	CHIP_HALF	3.0f		// typical half-width of a stone chip

typedef struct
{
	int		count;
	float	at[MAX_CHIPS];		// along the corner
	float	depth[MAX_CHIPS];	// of the rounding's width, added at its deepest
	float	before[MAX_CHIPS], after[MAX_CHIPS];
} chips_t;

typedef struct
{
	int		a, b;			// its faces: the rounding runs from a's to b's
	int		edge;			// the BSP's
	vec3_t	v0, v1;			// the corner, the BSP edge's first point to its second
	vec3_t	dir;			// v0 to v1
	float	len;
	vec3_t	ina, inb;		// across each face from it, in its plane
	vec3_t	na, nb;			// each face's normal
	float	t;				// how far onto each face the rounding reaches, before it wanders
	float	phase, along;	// offset and direction along the stone edge
	float	halfangle;		// tan of half the angle between the faces, inside: radius over width
	family_t	family;
	qboolean rock, eroded;
	chips_t	*chips;			// marks along the edge, NULL if none
	int		cap[2];			// the cap rounding the end at v0, at v1; -1 none
	float	capped[2];		// how far along from each end the cap takes over
	qboolean	cut[2];		// each end runs on at its width to a plane through it
	vec3_t	cutnormal[2];	// that plane's
	float	endlimit[2];	// how wide it can reach the cutting plane
	int		partner[2];		// the corner whose end meets it there, sharing its points; -1 none
	int		partnerend[2];
	qboolean	partnerflip[2];	// its points across run the other way
	float	endwidth[2], endref[2];	// where it meets a partner, the width both have there, and the wear's
	int		samples;		// points along it, ends included
	float	*point;			// [samples][WORN_POINTS][3]: across the rounding, a's edge first
	float	*normal;		// the same
	float	*wear;			// [samples][WORN_POINTS]
} corner_t;

// Where three worn corners meet at a point only their three planes share
// (a box's corner), or four (a pyramid's top), it's rounded too, by a piece
// of the sphere that touches all the planes, each corner's rounding as wide
// there as the sphere is.
typedef struct
{
	int		vertex;			// the BSP's
	int		planes;			// three or four
	int		face[4];		// one of each plane's, which draws its share
	vec3_t	normal[4];		// theirs
	int		corner[4];		// planes 0 and 1's, 1 and 2's, then 2 and 0's; or 2 and 3's, 3 and 0's
	qboolean	forward[4];	// whether each runs from plane 0, 1, 0 (three), or from its first (four), to the other
	vec3_t	centre;			// inside all the planes, the radius from each
	float	radius;
	vec3_t	chipnormal;		// one fracture plane shared by all sides of a stone tip
	float	chipdist;		// fraction of radius, 1 leaves the sphere intact
} cap_t;

// Each face about a point where corners meet takes its place there from
// the end of one corner's rounding: one of its points, or a run of them.
typedef struct
{
	int		face;
	int		corner, end;	// the corner, and which of its ends is at the point
	int		from, to;		// across that end, in the order the face winds
} jointface_t;

static PFNGLGENBUFFERSPROC			qglGenBuffers;
static PFNGLBINDBUFFERPROC			qglBindBuffer;
static PFNGLBUFFERDATAPROC			qglBufferData;
static PFNGLDELETEBUFFERSPROC		qglDeleteBuffers;
static void (APIENTRY *qglClientActiveTexture) (GLenum unit);
static GLuint		wornbuffers[2];		// every mesh's points, and their triangles, after the world buffer's
static int			wornworld;			// which world buffer's they come after (R_WorldPoints), 0 none

static corner_t		*corners;
static int			numcorners, numchips;
static cap_t		*caps;
static int			numcaps;
static int			*cornerof;		// per BSP edge: its corner, -1 none
static jointface_t	*jointfaces;
static int			numjointfaces, maxjointfaces;
static int			*jointof, *jointcount;	// per BSP vertex: its first jointface and how many; -1, 0 none
static byte			*jointsurf;		// per surface: it takes its place from a corner's end somewhere
static int			*vertfirst, *vertcount;	// per BSP vertex: the faces about it, in vertfaces
static int			(*vertfaces)[2];	// a face, and which of its points the vertex is
static int			(*edgefaces)[2];	// per BSP edge: its faces, -1 none
static wornmesh_t	**meshes;		// per world surface, what it was given
static int			nummeshes;
static float		builtworn = -1;		// r_wornedges as built
static qboolean	builtgrooves;
static float builtrock;

// edges by their two points, either way round: the BSP gives an edge to two
// faces at most, and a third along the same two points gets another
static int PairCompare (const void *a, const void *b)
{
	const int	*x = a, *y = b;

	if (x[0] != y[0])
		return x[0] - y[0];
	return x[1] - y[1];
}

static family_t WearFamily (texture_t *tx)
{
	// The material classifier includes some metal trim for shading.
	if (tx->fence || !Q_strncasecmp (tx->name, "tech", 4))
		return FAMILY_NONE;
	return COM_TextureFamily (tx->name);
}

static float FamilyRadius (family_t family)
{
	switch (family)
	{
	case FAMILY_STONE:	return 4;
	case FAMILY_WOOD:	return 2.5f;
	case FAMILY_METAL:	return 1.5f;
	default:			return 2;
	}
}

static void FaceNormal (msurface_t *s, vec3_t n, float *d)
{
	VectorCopy (s->plane->normal, n);
	*d = s->plane->dist;
	if (s->flags & SURF_PLANEBACK)
	{
		VectorNegate (n, n);
		*d = -*d;
	}
}

// the point a face's k'th edge starts at, as it winds
static float *FaceVertex (model_t *m, msurface_t *s, int k)
{
	int		e = m->surfedges[s->firstedge + (k % s->numedges + s->numedges) % s->numedges];

	return m->vertexes[e >= 0 ? m->edges[e].v[0] : m->edges[-e].v[1]].position;
}

static void FaceCentre (model_t *m, msurface_t *s, vec3_t c)
{
	int		k;

	VectorClear (c);
	for (k=0 ; k<s->numedges ; k++)
		VectorAdd (c, FaceVertex (m, s, k), c);
	VectorScale (c, 1.0f / max (s->numedges, 1), c);
}

// across face s from the corner v0-v1 (along dir), in its plane
static void Inward (model_t *m, msurface_t *s, vec3_t v0, vec3_t dir, vec3_t in)
{
	vec3_t	n, c;
	float	d;

	FaceNormal (s, n, &d);
	CrossProduct (n, dir, in);
	VectorNormalize (in);
	FaceCentre (m, s, c);
	VectorSubtract (c, v0, c);
	if (DotProduct (c, in) < 0)
		VectorNegate (in, in);
}

/*
================
Fits

Whether a rounding reaching up to most across face s from the corner
v0-v1 leaves the face room: the face reaches three times as far from the
corner.  (A rounding's edge that would cross the face's others shows when
its outline is cut into triangles, and is given up then.)
================
*/
static qboolean Fits (model_t *m, msurface_t *s, vec3_t v0, vec3_t in, float most)
{
	int		k;
	vec3_t	d;
	float	reach = 0;

	for (k=0 ; k<s->numedges ; k++)
	{
		VectorSubtract (FaceVertex (m, s, k), v0, d);
		reach = max (reach, DotProduct (d, in));
	}
	return reach >= 3 * most;
}

// its width wandering and chipped, before its ends
static float RawWidth (corner_t *c, float s)
{
	float	w, f, distance;
	int		k;

	if (c->family == FAMILY_STONE)
	{
		float x = c->phase + c->along * s;
		// Broad missing patches span several courses. Reuse the existing
		// rows along the edge, including those on unjointed ledges.
		float loss = StoneNoise (x / 38, 61) - 0.48f;
		w = 0.50f + 3.2f * max (0, loss) + 0.92f * StoneNoise (x / 31, 11) + 0.38f * StoneNoise (x / 7, 17);
		if (c->rock)
			w += builtrock * fabsf (StoneNoise (x / 24, 47) - 0.5f) * 2.4f;
	}
	else if (c->family == FAMILY_WOOD)
		w = 1 + 0.12f * sinf (s * 0.13f + c->phase);
	else
		w = 1;
	for (k=0 ; c->chips && k<c->chips->count ; k++)
	{
		distance = s - c->chips->at[k];
		f = 1 - fabsf (distance) / (distance < 0 ? c->chips->before[k] : c->chips->after[k]);
		if (f > 0)
			w += c->chips->depth[k] * f * f * (3 - 2 * f);
	}
	// Upright stone corners lose whole patches of their exposed edge.
	// Keep the chips at the mortar crossings and vary the loss between them.
	if (c->eroded)
	{
		float x = c->phase + c->along * s;
		float loss = StoneNoise (x / 22, 79);
		w = min (5, 0.75f * w + 4.2f * loss * loss);
	}
	return c->t * w;
}

/*
================
Width

The rounding's width at s along corner c: wandering, chipped where
stone's joints meet it, and at each end narrowing to nothing; or where a
cap rounds the end, keeping the cap's width there; or where it runs on to
a plane, keeping its own, or coming to the width it shares with a corner
it meets there.  ref, if given: the width its wear is measured against.
================
*/
static float Width (corner_t *c, float s, float *ref)
{
	float	w, r, ramp, f, d, endw;
	int		e;

	w = RawWidth (c, s);
	r = c->t;
	ramp = min (2 * c->t * WORN_MOST, c->len * 0.5f);
	for (e=0 ; e<2 ; e++)
	{
		d = e ? c->len - s : s;		// from that end
		if (c->cap[e] >= 0)
		{
			f = bound (0, (d - c->capped[e]) / ramp, 1);
			f = f * f * (3 - 2 * f);
			endw = caps[c->cap[e]].radius / c->halfangle;
			w = endw + (w - endw) * f;
			r = endw + (r - endw) * f;
		}
		else if (c->cut[e])
		{
			// at its width to the end; where another meets it, coming to the
			// width they share there
			endw = c->partner[e] >= 0 ? c->endwidth[e] : min (RawWidth (c, e ? c->len : 0), c->endlimit[e]);
			f = bound (0, d / ramp, 1);
			f = f * f * (3 - 2 * f);
			w = endw + (w - endw) * f;
			r = c->endref[e] + (r - c->endref[e]) * f;
		}
		else
		{
			f = bound (0, d / ramp, 1);
			w *= f * f * (3 - 2 * f);
		}
	}
	if (ref)
		*ref = r;
	return w;
}

// the normal partway (f) across a rounding from n0's face to n1's
static void ArcNormal (vec3_t n0, vec3_t n1, float f, vec3_t out)
{
	int		i;

	for (i=0 ; i<3 ; i++)
		out[i] = (1 - f) * n0[i] + f * n1[i];
	VectorNormalize (out);
}

static void AddChip (chips_t *chips, float s, float depth, float before, float after)
{
	int i = chips->count;

	if (i == MAX_CHIPS)
		return;
	chips->at[i] = s;
	chips->depth[i] = depth;
	chips->before[i] = before;
	chips->after[i] = after;
	chips->count++;
}

/*
================
FindChips

Where stone's joints (its mortar) cross the corner v0-v1 on face s: each
a chip, the rounding cut deeper there.  A joint running along the corner
rather than across it is no chip.
================
*/
static void FindChips (msurface_t *s, vec3_t v0, vec3_t dir, float len, int edge, chips_t *chips)
{
	texturejoints_t	*sj = NULL;
	mtexinfo_t		*tex = s->texinfo;
	vec3_t			p;
	float			x, start = -1, ss, tt, at, noise, half;
	int				i, u, v;
	qboolean		hit;

	for (i=0 ; i<numtexturejoints ; i++)
		if (texturejoints[i].tx == tex->texture)
			sj = &texturejoints[i];
	if (!sj || sj->rock)
		return;
	for (x=0.5f ; x<=len + 0.5f ; x+=1)
	{
		hit = false;
		if (x < len)
		{
			VectorMA (v0, x, dir, p);
			ss = DotProduct (p, tex->vecs[0]) + tex->vecs[0][3];
			tt = DotProduct (p, tex->vecs[1]) + tex->vecs[1][3];
			u = ((int)floor (ss) % sj->width + sj->width) % sj->width;
			v = ((int)floor (tt) % sj->height + sj->height) % sj->height;
			hit = sj->joints[v * sj->width + u] != 0;
		}
		if (hit && start < 0)
			start = x;
		else if (!hit && start >= 0)
		{
			// a crossing a few units wide: a chip at its middle, unless one's
			// there already from the face across
			if (x - start <= 4 && chips->count < MAX_CHIPS)
			{
				at = (start + x) * 0.5f - 0.5f;
				for (i=0 ; i<chips->count ; i++)
					if (fabsf (chips->at[i] - at) < CHIP_HALF)
						break;
				if (i == chips->count)
				{
					noise = WearNoise (edge, (unsigned)at);
					half = 1.4f + 2.8f * noise + (noise > 0.84f ? 5.0f : 0);
					AddChip (chips, at, 0.2f + 1.35f * noise * noise,
						half * (0.5f + WearNoise (edge, (unsigned)at + 37)), half);
				}
			}
			start = -1;
		}
	}
}

static void FindNicks (corner_t *c, chips_t *chips)
{
	float step = c->family == FAMILY_METAL ? 96.0f : 26.0f;
	float at, noise;
	unsigned i;

	for (i=0, at=4 + step * WearNoise (c->edge, 0) ; at<c->len - 4 && chips->count<MAX_CHIPS ; i++)
	{
		noise = WearNoise (c->edge, i + 1);
		if (c->family == FAMILY_METAL)
			AddChip (chips, at, 0.35f + 0.3f * noise, 4, 4);
		else
			AddChip (chips, at, 0.4f + 0.4f * noise, 0.8f, 3 + 2 * noise);
		at += step * (0.7f + 0.6f * noise);
	}
}

static int FloatCompare (const void *a, const void *b)
{
	float	x = *(float *)a, y = *(float *)b;

	return x < y ? -1 : x > y;
}

/*
================
AddCorner

The corner along edge i between faces a and b, if both have room for its
rounding: where it is, how wide, and its chips.  Its points come once the
caps are known (CornerPoints).
================
*/
static void AddCorner (model_t *m, int i, int a, int b, family_t family, float scale)
{
	msurface_t	*sa = m->surfaces + a, *sb = m->surfaces + b;
	corner_t	*c = &corners[numcorners];
	chips_t		chips;
	float		most, s, d;

	memset (c, 0, sizeof(*c));
	c->a = a;
	c->b = b;
	c->edge = i;
	c->cap[0] = c->cap[1] = -1;
	VectorCopy (m->vertexes[m->edges[i].v[0]].position, c->v0);
	VectorCopy (m->vertexes[m->edges[i].v[1]].position, c->v1);
	VectorSubtract (c->v1, c->v0, c->dir);
	c->len = VectorNormalize (c->dir);
	Inward (m, sa, c->v0, c->dir, c->ina);
	Inward (m, sb, c->v0, c->dir, c->inb);
	FaceNormal (sa, c->na, &d);
	FaceNormal (sb, c->nb, &d);
	c->halfangle = tan (acos (bound (-1, DotProduct (c->ina, c->inb), 1)) * 0.5f);
	c->family = family;
	c->t = FamilyRadius (family) * builtworn * scale;
	c->phase = fmod (i * 2.39996f, 6.2831853f);

	// room for it on both faces, chips and all; else without the chips
	chips.count = 0;
	if (family == FAMILY_STONE)
	{
		// Give the line a stable direction and offset from the origin.
		// Parallel corners then wear differently at the same height.
		vec3_t offset;
		int axis = fabsf (c->dir[0]) > fabsf (c->dir[1]) ? 0 : 1;
		if (fabsf (c->dir[2]) > fabsf (c->dir[axis]))
			axis = 2;
		c->along = c->dir[axis] < 0 ? -1 : 1;
		d = DotProduct (c->v0, c->dir);
		VectorMA (c->v0, -d, c->dir, offset);
		c->rock = IsRock (sa->texinfo->texture) && IsRock (sb->texinfo->texture);
		c->eroded = !c->rock && fabsf (c->dir[2]) > 0.95f
			&& Fits (m, sa, c->v0, c->ina, 5 * c->t) && Fits (m, sb, c->v0, c->inb, 5 * c->t);
		c->phase = d * c->along + offset[0]*0.73f + offset[1]*1.37f + offset[2]*0.47f;
		FindChips (sa, c->v0, c->dir, c->len, i, &chips);
		FindChips (sb, c->v0, c->dir, c->len, i, &chips);
	}
	else
		FindNicks (c, &chips);
	c->chips = chips.count ? &chips : NULL;
	for (most=0, s=0 ; s<=c->len ; s+=1)
		most = max (most, Width (c, s, NULL));
	if (!Fits (m, sa, c->v0, c->ina, most) || !Fits (m, sb, c->v0, c->inb, most))
	{
		c->chips = NULL;
		for (most=0, s=0 ; s<=c->len ; s+=1)
			most = max (most, Width (c, s, NULL));
		if (!Fits (m, sa, c->v0, c->ina, most) || !Fits (m, sb, c->v0, c->inb, most))
			return;
	}
	if (c->chips)
	{
		c->chips = malloc (sizeof(chips));
		if (!c->chips)
			Sys_Error ("AddCorner: out of memory");
		*c->chips = chips;
		numchips += chips.count;
	}
	cornerof[i] = numcorners++;
}

/*
=============================================================================

Where corners meet

The faces about a point, in order round it, fall into planes (a face the
map compiler split in two is still one plane).  How the roundings that end
there end depends on the planes:

- two, with a worn corner between them both ways round: a corner split
  partway along, which runs straight on through the point;
- three, with a worn corner between each two (a box's corner), or four (a
  pyramid's top): capped by a piece of the sphere that sits inside them all
  (MakeCap);
- three, with one worn corner: it runs on at its width into the third
  plane (a corner standing on a floor or a ramp, or a slab's under its
  top), the plane cutting it, and the third plane's faces take the end of
  the rounding into their outlines;
- three, with two worn corners sharing a plane: they meet in a mitre, each
  cut by the plane halfway between the two planes they don't share (an
  arch's front edge turning down a chamfer, or a door's bottom edges at its
  sharp upright corner);
- four, with two worn corners and a plane between them each way round (a
  saddle: two solids crossing, each ending at the other, as a band round a
  pillar meets the next band set back from it): each runs on into one of
  the planes across from it, as into a third plane, and their ends meet
  along the line those two planes share;
- anything else: each rounding narrows to nothing there.

Every face about the point takes its place there from the end of one of
the roundings, so the faces, the roundings and the cap all meet.  Two
solids touching only at a point have a round of faces each there, and
each its own ending (two boxes' corners touching, a cap each).  Where a
face's place at the point would come too near its next points, the faces
there could cross those about them: the roundings there narrow to nothing
instead (JointsFit).

=============================================================================
*/

#define	MAX_ROUND	32		// faces about a point

static int FaceVertexIndex (model_t *m, msurface_t *s, int k)
{
	int		e = m->surfedges[s->firstedge + (k % s->numedges + s->numedges) % s->numedges];

	return e >= 0 ? m->edges[e].v[0] : m->edges[-e].v[1];
}

// each point's faces and each edge's, once a map
static void FacesAbout (model_t *m)
{
	msurface_t	*s;
	int			i, k, v, e, total;

	vertfirst = calloc (m->numvertexes, sizeof(int));
	vertcount = calloc (m->numvertexes, sizeof(int));
	edgefaces = malloc (m->numedges * sizeof(*edgefaces));
	if (!vertfirst || !vertcount || !edgefaces)
		Sys_Error ("FacesAbout: out of memory");
	for (i=0, s=m->surfaces ; i<m->numsurfaces ; i++, s++)
		for (k=0 ; k<s->numedges ; k++)
			vertcount[FaceVertexIndex (m, s, k)]++;
	for (v=0, total=0 ; v<m->numvertexes ; v++)
	{
		vertfirst[v] = total;
		total += vertcount[v];
		vertcount[v] = 0;
	}
	vertfaces = malloc (max (total, 1) * sizeof(*vertfaces));
	if (!vertfaces)
		Sys_Error ("FacesAbout: out of memory");
	for (i=0 ; i<m->numedges ; i++)
		edgefaces[i][0] = edgefaces[i][1] = -1;
	for (i=0, s=m->surfaces ; i<m->numsurfaces ; i++, s++)
		for (k=0 ; k<s->numedges ; k++)
		{
			v = FaceVertexIndex (m, s, k);
			vertfaces[vertfirst[v] + vertcount[v]][0] = i;
			vertfaces[vertfirst[v] + vertcount[v]][1] = k;
			vertcount[v]++;
			e = abs (m->surfedges[s->firstedge + k]);
			if (edgefaces[e][0] < 0)
				edgefaces[e][0] = i;
			else if (edgefaces[e][1] < 0)
				edgefaces[e][1] = i;
		}
}

static void FreeFacesAbout (void)
{
	free (vertfirst);
	free (vertcount);
	free (vertfaces);
	free (edgefaces);
	vertfirst = vertcount = NULL;
	vertfaces = edgefaces = NULL;
}

/*
================
NextRound

The face after face f (its point k is v) going round v: the other face of
the edge f leaves v along.  Where the map compiler gave that edge to f
alone (the face across has its own along the same line, split
differently), the face of one brush model with f that comes into v along
that line.  -1 if none.  *shared: the edge between them, else -1
================
*/
static int NextRound (model_t *m, int v, int f, int k, int *owner, int *gk, int *shared)
{
	msurface_t	*s = m->surfaces + f, *t;
	int			e = abs (m->surfedges[s->firstedge + k]), g, q, i, in;
	vec3_t		d, d2;

	g = edgefaces[e][0] == f ? edgefaces[e][1] : edgefaces[e][0];
	*shared = g >= 0 ? e : -1;
	VectorSubtract (FaceVertex (m, s, k + 1), m->vertexes[v].position, d);
	VectorNormalize (d);
	for (i=0 ; i<vertcount[v] ; i++)
	{
		q = vertfaces[vertfirst[v] + i][0];
		if (q == f || (g >= 0 && q != g))
			continue;
		t = m->surfaces + q;
		*gk = vertfaces[vertfirst[v] + i][1];
		in = abs (m->surfedges[t->firstedge + (*gk + t->numedges - 1) % t->numedges]);
		if (g >= 0)
			return in == e ? q : -1;
		if (owner[q] != owner[f] || edgefaces[in][1] >= 0)
			continue;
		VectorSubtract (FaceVertex (m, t, *gk + t->numedges - 1), m->vertexes[v].position, d2);
		VectorNormalize (d2);
		if (DotProduct (d, d2) > 0.9999f)
			return q;
	}
	return -1;
}

static qboolean Coplanar (msurface_t *a, msurface_t *b)
{
	vec3_t	na, nb;
	float	da, db;

	FaceNormal (a, na, &da);
	FaceNormal (b, nb, &db);
	return DotProduct (na, nb) > 0.9999f && fabs (da - db) < 0.1f;
}

static float Det3 (float m[3][3])
{
	return m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1])
		- m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0])
		+ m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
}

// Pick a shallow, oblique fracture from the incident stone faces.
// Keep it above every tangent point so the flat outlines stay joined.
static void StoneCap (cap_t *cp, const float *vertex)
{
	int i;
	float limit = 0;
	unsigned seed = (unsigned)(int)floorf (vertex[0]) * 73856093u
		^ (unsigned)(int)floorf (vertex[1]) * 19349663u
		^ (unsigned)(int)floorf (vertex[2]) * 83492791u;

	VectorClear (cp->chipnormal);
	for (i=0 ; i<cp->planes ; i++)
	{
		if (corners[cp->corner[i]].family != FAMILY_STONE)
			return;
		VectorMA (cp->chipnormal, 0.75f + 0.5f * WearNoise (seed, i), cp->normal[i], cp->chipnormal);
	}
	if (!VectorNormalize (cp->chipnormal))
		return;
	for (i=0 ; i<cp->planes ; i++)
		limit = max (limit, DotProduct (cp->normal[i], cp->chipnormal));
	cp->chipdist = 1 - (1 - limit) * (0.45f + 0.48f * WearNoise (seed, 4));
}

// Project radially so the shared edge rows and the inside of the cap
// use the same cut. Ease the normals across its lip.
static void CapPoint (cap_t *cp, vec3_t n, vec3_t p, float *wear)
{
	float reach = cp->radius;
	if (cp->chipdist < 1)
	{
		float d = DotProduct (n, cp->chipnormal);
		if (d > cp->chipdist)
		{
			float f = min (1, (d - cp->chipdist) * 8);
			reach *= cp->chipdist / d;
			VectorMA (cp->centre, reach, n, p);
			ArcNormal (n, cp->chipnormal, f, n);
			*wear *= 1 - 0.75f * f;
			return;
		}
	}
	VectorMA (cp->centre, reach, n, p);
}

/*
================
MakeCap

The cap at v where count (three or four) corners meet, cc[k] between plane
k and the next round, plane k's face to draw its share face[k], each
corner's first face on plane agroup[k]: a sphere inside all the planes, as
round as the roundest of the corners.  Three planes always have a point
that far inside each; four rarely do exactly, and the sphere sits as near
it as it can, if that's near enough.  False if none fits
================
*/
static qboolean MakeCap (model_t *m, int v, int count, int *cc, int *face, int *agroup)
{
	cap_t		*cp = &caps[numcaps];
	corner_t	*c;
	vec3_t		n[4], x, centre;
	float		d[4], radius, det, along[4], a[3][3], b[3], col[3][3];
	int			i, j, k, e;

	// as round as the roundest corner
	radius = 999999;
	for (k=0 ; k<count ; k++)
	{
		FaceNormal (m->surfaces + face[k], n[k], &d[k]);
		radius = min (radius, corners[cc[k]].t * corners[cc[k]].halfangle);
	}
	// its centre that far inside each plane: the least squares, exact for three
	memset (a, 0, sizeof(a));
	memset (b, 0, sizeof(b));
	for (k=0 ; k<count ; k++)
		for (i=0 ; i<3 ; i++)
		{
			for (j=0 ; j<3 ; j++)
				a[i][j] += n[k][i] * n[k][j];
			b[i] += n[k][i] * (d[k] - radius);
		}
	det = Det3 (a);
	if (det < 0.04f)
		return false;		// planes too near parallel for a point to sit inside them all
	for (k=0 ; k<3 ; k++)
	{
		memcpy (col, a, sizeof(col));
		for (i=0 ; i<3 ; i++)
			col[i][k] = b[i];
		centre[k] = Det3 (col) / det;
	}
	for (k=0 ; k<count ; k++)
		if (fabs (DotProduct (n[k], centre) - (d[k] - radius)) > 0.05f * radius)
			return false;
	// four planes may not all touch one sphere: no nearer any than its
	// radius, so it stands out of none
	for (k=0 ; k<count ; k++)
		radius = min (radius, d[k] - DotProduct (n[k], centre));
	VectorSubtract (centre, m->vertexes[v].position, x);
	if (Length (x) > 8 * radius)
		return false;

	// how far along each corner the cap takes over, from this end: room
	// for it, and for a cap at the other end too
	for (k=0 ; k<count ; k++)
	{
		c = corners + cc[k];
		e = m->edges[c->edge].v[0] == v ? 0 : 1;
		VectorSubtract (centre, c->v0, x);
		along[k] = e ? c->len - DotProduct (x, c->dir) : DotProduct (x, c->dir);
		if (along[k] < 0.05f || along[k] > c->len * 0.45f
			|| (c->cap[!e] >= 0 && along[k] + c->capped[!e] > c->len * 0.9f))
			return false;
	}
	cp->vertex = v;
	cp->planes = count;
	for (k=0 ; k<count ; k++)
	{
		cp->corner[k] = cc[k];
		VectorCopy (n[k], cp->normal[k]);
	}
	cp->chipdist = 1;
	StoneCap (cp, m->vertexes[v].position);

	// Let a deep chip reach along the adjoining edges when there is
	// room. Scaling about the common vertex preserves plane tangency.
	if (cp->chipdist < 1 && count == 3)
	{
		float scale = 1 + 1.8f * (1 - cp->chipdist);
		float *tip = m->vertexes[v].position;
		for (k=0 ; k<count ; k++)
		{
			c = corners + cc[k];
			scale = min (scale, 0.45f * c->len / along[k]);
			if (!Fits (m, m->surfaces+c->a, c->v0, c->ina, radius * scale / c->halfangle)
				|| !Fits (m, m->surfaces+c->b, c->v0, c->inb, radius * scale / c->halfangle))
				scale = 1;
		}
		VectorSubtract (centre, tip, x);
		VectorMA (tip, scale, x, centre);
		radius *= scale;
		for (k=0 ; k<count ; k++)
			along[k] *= scale;
	}
	VectorCopy (centre, cp->centre);
	cp->radius = radius;
	for (k=0 ; k<count ; k++)
	{
		cp->face[k] = face[k];
		cp->forward[k] = agroup[k] == (count == 4 ? k : k == 1 ? 1 : 0);
		c = corners + cc[k];
		e = m->edges[c->edge].v[0] == v ? 0 : 1;
		c->cap[e] = numcaps;
		c->capped[e] = along[k];
	}
	numcaps++;
	return true;
}

static void AddJointFace (int face, int corner, int end, int from, int to)
{
	jointface_t	*jf;

	if (numjointfaces == maxjointfaces)
	{
		maxjointfaces = maxjointfaces ? maxjointfaces * 2 : 1024;
		jointfaces = realloc (jointfaces, maxjointfaces * sizeof(*jointfaces));
		if (!jointfaces)
			Sys_Error ("AddJointFace: out of memory");
	}
	jf = &jointfaces[numjointfaces++];
	jf->face = face;
	jf->corner = corner;
	jf->end = end;
	jf->from = from;
	jf->to = to;
	jointsurf[face] = 1;
}

// whether corner c's end can be cut by a plane through it with normal n:
// not too aslant, and not taken so far along it as to leave it no room
static float CutLimit (corner_t *c, vec3_t n)
{
	float d = fabsf (DotProduct (c->dir, n));
	float slope = sqrtf (max (0, 1 - d*d));

	return 0.3f * c->len * d / max (slope, 0.001f);
}

static qboolean Cuttable (corner_t *c, vec3_t n)
{
	return fabsf (DotProduct (c->dir, n)) >= 0.15f && CutLimit (c, n) >= 0.2f * c->t;
}

static void Cut (corner_t *c, int e, vec3_t n)
{
	c->cut[e] = true;
	c->endlimit[e] = CutLimit (c, n);
	c->endref[e] = c->t;
	VectorCopy (n, c->cutnormal[e]);
}

static void Partners (corner_t *c, int ce, corner_t *d, int de, qboolean flip)
{
	c->partner[ce] = d - corners;
	c->partnerend[ce] = de;
	c->partnerflip[ce] = flip;
	d->partner[de] = c - corners;
	d->partnerend[de] = ce;
	d->partnerflip[de] = flip;
}

// the faces of plane g about the point, in order round it, take their
// places there from the arc across corner ac's end ae, af to at, with the
// point pk of corner pc's end pe before it or after it.  More than one
// face, they part at the point: it lies within the plane's own faces,
// where the edges between them leave, and the arc out past them (parted
// at the arc's middle, a face would reach round the point into the
// next's place and fold back out over the air)
static void ShareRun (int n, int *rf, int *group, int g, int ac, int ae, int af, int at,
	int pc, int pe, int pk, qboolean before)
{
	int		j, count, seen;

	for (j=0, count=0 ; j<n ; j++)
		count += group[j] == g;
	for (j=0, seen=0 ; j<n ; j++)
	{
		if (group[j] != g)
			continue;
		if (!before && seen == 0)
			AddJointFace (rf[j], ac, ae, af, at);
		AddJointFace (rf[j], pc, pe, pk, pk);
		if (before && seen == count - 1)
			AddJointFace (rf[j], ac, ae, af, at);
		seen++;
	}
}

/*
================
Joint

The faces round point v, in order (each the next face where the one
before leaves v, edge[i] between face i and the next, -1 where they share
none): how the corners among them end there, and where each face takes
its place there from
================
*/
static void Joint (model_t *m, int v, int n, int *face, int *edge, int *owner)
{
	int			rf[MAX_ROUND], group[MAX_ROUND], bc[MAX_ROUND], i, j, start, groups, worn;
	int			g, f1, f2, k, end1, end2, seen, count, cc[4], rep[4], agroup[4];
	int			q, opt, best, qc, qd, gc, gd;
	qboolean	bound[MAX_ROUND];
	corner_t	*c, *d, *x;
	vec3_t		cutn, n1, n2, gn[4], mc, md;
	float		dist, score, bestscore, *wc, *wd;

#define	GROUPOF(face, out)	for (out=-1, i=0 ; i<n ; i++) if (rf[i] == (face)) out = group[i]
#define	SIDE(c, g, out)		do { int ga_; GROUPOF ((c)->a, ga_); out = ga_ == (g) ? 0 : WORN_POINTS - 1; } while (0)
#define	ENDAT(c)			(m->edges[(c)->edge].v[0] == v ? 0 : 1)

	for (i=0 ; i<n ; i++)
		if (m->surfaces[face[i]].flags & (SURF_DRAWSKY | SURF_DRAWTURB | SURF_DRAWGLASS | SURF_UNDERWATER)
			|| owner[face[i]] != owner[face[0]])
			return;		// one keeps its polygon, or isn't of the same brush model

	// the planes, from the first face after a corner or a bend.  Two faces
	// in one plane that don't share their edge (each split along it where
	// the other isn't) are kept apart: where they meet can't move off its
	// line without opening a crack at the other's points along it
	for (i=0 ; i<n ; i++)
		bound[i] = edge[i] < 0 || cornerof[edge[i]] >= 0
			|| !Coplanar (m->surfaces + face[i], m->surfaces + face[(i + 1) % n]);
	for (start=0 ; start<n && !bound[(start + n - 1) % n] ; start++)
		;
	if (start == n)
		return;
	for (i=0, groups=0, worn=0 ; i<n ; i++)
	{
		j = (start + i) % n;
		rf[i] = face[j];
		group[i] = groups;
		if (bound[j])
		{
			bc[groups] = edge[j] >= 0 ? cornerof[edge[j]] : -1;		// between this plane and the next
			worn += bc[groups] >= 0;
			groups++;
		}
	}

	if (groups == 2 && worn == 2)
	{
		// a corner split partway: straight on
		c = corners + bc[0];
		d = corners + bc[1];
		if (fabs (DotProduct (c->dir, d->dir)) < 0.999f)
			return;
		end1 = ENDAT (c);
		end2 = ENDAT (d);
		Cut (c, end1, c->dir);
		Cut (d, end2, c->dir);
		SIDE (c, 0, f1);
		SIDE (d, 0, f2);
		Partners (c, end1, d, end2, f1 != f2);
		for (j=0 ; j<n ; j++)
		{
			SIDE (c, group[j], k);
			AddJointFace (rf[j], bc[0], end1, k, k);
		}
	}
	else if ((groups == 3 || groups == 4) && worn == groups)
	{
		// a box's corner, or a pyramid's top: capped
		for (g=0 ; g<groups ; g++)
		{
			cc[g] = bc[g];
			for (j=0 ; j<n ; j++)
				if (group[j] == g)
					rep[g] = rf[j];		// the last of the plane's: beside its corner
			GROUPOF (corners[cc[g]].a, agroup[g]);
		}
		if (!MakeCap (m, v, groups, cc, rep, agroup))
			return;
		for (j=0 ; j<n ; j++)
		{
			c = corners + bc[group[j]];
			SIDE (c, group[j], k);
			AddJointFace (rf[j], bc[group[j]], ENDAT (c), k, k);
		}
	}
	else if (groups == 3 && worn == 1)
	{
		// a corner running into a plane: cut by it
		for (g=0 ; bc[g] < 0 ; g++)
			;
		c = corners + bc[g];
		for (j=0 ; group[j] != (g + 2) % 3 ; j++)
			;
		FaceNormal (m->surfaces + rf[j], cutn, &dist);
		if (!Cuttable (c, cutn))
			return;
		end1 = ENDAT (c);
		Cut (c, end1, cutn);
		SIDE (c, g, f1);
		SIDE (c, (g + 1) % 3, f2);
		for (j=0, count=0 ; j<n ; j++)
			count += group[j] == (g + 2) % 3;
		for (j=0, seen=0 ; j<n ; j++)
		{
			if (group[j] == g)
				AddJointFace (rf[j], bc[g], end1, f1, f1);
			else if (group[j] == (g + 1) % 3)
				AddJointFace (rf[j], bc[g], end1, f2, f2);
			else
			{
				// the third plane's faces, round from the corner's second
				// plane to its first, share the end of its rounding
				AddJointFace (rf[j], bc[g], end1, seen ? WORN_ARC : f2, seen == count - 1 ? f1 : WORN_ARC);
				seen++;
			}
		}
	}
	else if (groups == 3 && worn == 2)
	{
		// two corners meeting about a third edge: mitred.  g: the plane
		// after that edge, whose corner (with the plane they share) is c;
		// the other, d
		for (g=0 ; bc[g] >= 0 ; g++)
			;
		g = (g + 1) % 3;
		c = corners + bc[g];
		d = corners + bc[(g + 1) % 3];
		for (j=0 ; group[j] != g ; j++)
			;
		FaceNormal (m->surfaces + rf[j], n1, &dist);
		for (j=0 ; group[j] != (g + 2) % 3 ; j++)
			;
		FaceNormal (m->surfaces + rf[j], n2, &dist);
		if (DotProduct (n1, n2) < -0.9f || DotProduct (n1, n2) > 0.9999f)
			return;
		VectorSubtract (n1, n2, cutn);		// halfway between the planes they don't share
		VectorNormalize (cutn);
		if (!Cuttable (c, cutn) || !Cuttable (d, cutn))
			return;
		end1 = ENDAT (c);
		end2 = ENDAT (d);
		Cut (c, end1, cutn);
		Cut (d, end2, cutn);
		SIDE (c, (g + 1) % 3, f1);
		SIDE (d, (g + 1) % 3, f2);
		Partners (c, end1, d, end2, f1 != f2);
		for (j=0 ; j<n ; j++)
		{
			if (group[j] == (g + 2) % 3)
			{
				SIDE (d, group[j], k);
				AddJointFace (rf[j], bc[(g + 1) % 3], end2, k, k);
			}
			else
			{
				SIDE (c, group[j], k);
				AddJointFace (rf[j], bc[g], end1, k, k);
			}
		}
	}
	else if (groups == 4 && worn == 2 && (bc[0] >= 0) == (bc[2] >= 0))
	{
		// two corners with a plane between them each way round: a saddle
		// (two solids crossing, each ending at the other).  Each runs on
		// into one of the planes across from it, and their ends meet along
		// the line those two planes share, through the point.  c is between
		// planes q and q+1, d between q+2 and q+3; c is cut by plane qc and
		// d by qd: the planes after each one's second (q+2 and q), or
		// those before each one's first (q+3 and q+1), whichever suits
		q = bc[0] >= 0 ? 0 : 1;
		c = corners + bc[q];
		d = corners + bc[(q + 2) % 4];
		for (g=0 ; g<4 ; g++)
		{
			for (j=0 ; group[j] != g ; j++)
				;
			FaceNormal (m->surfaces + rf[j], gn[g], &dist);
		}
		best = -1;
		bestscore = 0;
		for (opt=0 ; opt<2 ; opt++)
		{
			qc = (q + (opt ? 3 : 2)) % 4;
			qd = (q + (opt ? 1 : 0)) % 4;
			if (fabs (DotProduct (gn[qc], gn[qd])) > 0.9f || !Cuttable (c, gn[qc]) || !Cuttable (d, gn[qd]))
				continue;
			// where each one's edge on the other's cutting plane is cut: on
			// the line, either side of the point
			GROUPOF (c->a, gc);
			GROUPOF (d->a, gd);
			wc = gc == qd ? c->ina : c->inb;
			wd = gd == qc ? d->ina : d->inb;
			VectorMA (wc, -DotProduct (gn[qc], wc) / DotProduct (gn[qc], c->dir), c->dir, mc);
			VectorMA (wd, -DotProduct (gn[qd], wd) / DotProduct (gn[qd], d->dir), d->dir, md);
			if (DotProduct (mc, md) >= 0)
				continue;
			score = min (fabs (DotProduct (c->dir, gn[qc])), fabs (DotProduct (d->dir, gn[qd])));
			if (score > bestscore)
			{
				best = opt;
				bestscore = score;
			}
		}
		if (best < 0)
			return;
		qc = (q + (best ? 3 : 2)) % 4;
		qd = (q + (best ? 1 : 0)) % 4;
		end1 = ENDAT (c);
		end2 = ENDAT (d);
		Cut (c, end1, gn[qc]);
		Cut (d, end2, gn[qd]);
		// the planes each side of a corner that don't cut the other take
		// its point; those that do, the other's arc and their own point,
		// in order round
		for (g=0 ; g<4 ; g++)
		{
			if (g == qc || g == qd)
				continue;
			x = g == q || g == (q + 1) % 4 ? c : d;
			SIDE (x, g, k);
			for (j=0 ; j<n ; j++)
				if (group[j] == g)
					AddJointFace (rf[j], x - corners, x == c ? end1 : end2, k, k);
		}
		SIDE (d, (q + 3) % 4, f1);
		SIDE (d, (q + 2) % 4, f2);
		SIDE (c, qd, k);
		ShareRun (n, rf, group, qd, bc[(q + 2) % 4], end2, f1, f2, bc[q], end1, k, best == 1);
		SIDE (c, (q + 1) % 4, f1);
		SIDE (c, q, f2);
		SIDE (d, qc, k);
		ShareRun (n, rf, group, qc, bc[q], end1, f1, f2, bc[(q + 2) % 4], end2, k, best == 1);
	}
#undef	GROUPOF
#undef	SIDE
#undef	ENDAT
}

/*
================
FindJoints

Round each point where corners end, how they end there
================
*/
static void FindJoints (model_t *m, int *owner, byte *refusedjoint)
{
	int			*ends, v, i, e, n, f, k, g, gk, shared, q, face[MAX_ROUND], edge[MAX_ROUND];
	byte		*seen;
	corner_t	*c;

	numcaps = 0;
	numjointfaces = 0;
	memset (jointsurf, 0, m->numsurfaces);
	ends = calloc (m->numvertexes, sizeof(int));
	seen = calloc (max (vertfirst[m->numvertexes - 1] + vertcount[m->numvertexes - 1], 1), 1);
	if (!ends || !seen)
		Sys_Error ("FindJoints: out of memory");
	for (v=0 ; v<m->numvertexes ; v++)
	{
		jointof[v] = -1;
		jointcount[v] = 0;
	}
	for (i=0, c=corners ; i<numcorners ; i++, c++)
		for (e=0 ; e<2 ; e++)
		{
			c->cap[e] = -1;
			c->cut[e] = false;
			c->partner[e] = -1;
			ends[m->edges[c->edge].v[e]]++;
		}

	for (v=0 ; v<m->numvertexes ; v++)
	{
		if (!ends[v] || refusedjoint[v])
			continue;
		jointof[v] = numjointfaces;
		for (q=0 ; q<vertcount[v] ; q++)
		{
			if (seen[vertfirst[v] + q])
				continue;
			f = vertfaces[vertfirst[v] + q][0];
			k = vertfaces[vertfirst[v] + q][1];
			g = -1;
			for (n=0 ; n<MAX_ROUND ; )
			{
				face[n] = f;
				for (i=0 ; i<vertcount[v] ; i++)
					if (vertfaces[vertfirst[v] + i][0] == f)
						seen[vertfirst[v] + i] = 1;
				g = NextRound (m, v, f, k, owner, &gk, &shared);
				edge[n++] = shared;
				if (g < 0 || g == face[0])
					break;
				f = g;
				k = gk;
			}
			if (g >= 0 && g == face[0])
				Joint (m, v, n, face, edge, owner);
		}
		jointcount[v] = numjointfaces - jointof[v];
		if (!jointcount[v])
			jointof[v] = -1;
	}
	free (ends);
	free (seen);
}

/*
================
JointsFit

Whether each face about each point where corners meet takes its place
there close to the point: well short of the face's points either side of
it, where the faces about those may have their own; and, for the world's
own faces, within its solid (a corner run on into a plane that's only a
ledge thinning to an edge there would stand out past it).  Those that
don't are refused, and the corners there end as before.  The number refused
================
*/
static int JointsFit (model_t *m, byte *refusedjoint)
{
	int			v, i, j, k, refused = 0, contents;
	jointface_t	*jf;
	msurface_t	*s;
	corner_t	*c;
	vec3_t		d;
	float		room, *p;
	qboolean	world;

	for (v=0 ; v<m->numvertexes ; v++)
		for (i=0 ; jointof[v] >= 0 && i<jointcount[v] ; i++)
		{
			jf = &jointfaces[jointof[v] + i];
			s = m->surfaces + jf->face;
			for (k=0 ; k<s->numedges && FaceVertexIndex (m, s, k) != v ; k++)
				;
			VectorSubtract (FaceVertex (m, s, k - 1), m->vertexes[v].position, d);
			room = Length (d);
			VectorSubtract (FaceVertex (m, s, k + 1), m->vertexes[v].position, d);
			room = 0.75f * min (room, Length (d));
			c = corners + jf->corner;
			world = jf->face >= m->firstmodelsurface && jf->face < m->firstmodelsurface + m->nummodelsurfaces;
			for (j=jf->from ; ; j+=jf->to < jf->from ? -1 : 1)
			{
				p = c->point + ((jf->end ? c->samples - 1 : 0) * WORN_POINTS + j) * 3;
				VectorSubtract (p, m->vertexes[v].position, d);
				if (Length (d) > room)
				{
					refusedjoint[v] = 1;
					break;
				}
				if (world)
				{
					VectorMA (p, -0.05f, c->normal + ((jf->end ? c->samples - 1 : 0) * WORN_POINTS + j) * 3, d);
					contents = Mod_PointInLeaf (d, m)->contents;
					if (contents != CONTENTS_SOLID && contents != CONTENTS_SKY)
					{
						refusedjoint[v] = 1;
						break;
					}
				}
				if (j == jf->to)
					break;
			}
			if (refusedjoint[v])
			{
				refused++;
				break;
			}
		}
	return refused;
}

// where two corners meet and share their points, the width both have there
static void JointWidths (void)
{
	int			i, e, de;
	corner_t	*c, *d;
	float		w;

	for (i=0, c=corners ; i<numcorners ; i++, c++)
		for (e=0 ; e<2 ; e++)
		{
			if (c->partner[e] <= i)
				continue;
			d = corners + c->partner[e];
			de = c->partnerend[e];
			w = 0.5f * (RawWidth (c, e ? c->len : 0) + RawWidth (d, de ? d->len : 0));
			c->endwidth[e] = d->endwidth[de] = min (w, min (c->endlimit[e], d->endlimit[de]));
			c->endref[e] = d->endref[de] = 0.5f * (c->t + d->t);
		}
}

/*
================
CornerRow

The points across corner c's rounding at s along it, from e on the
corner.  Across a corner whose faces meet at angle phi inside the solid, a
rounding of radius r touches each face t = r / tan (phi/2) from the
corner; t is what's set, so the cut on each face is as wide whatever the
angle.  At a capped end (capend), the points are the cap's edge: on the
sphere, each face's exactly where the next corner's on that face is too.
================
*/
static void CornerRow (corner_t *c, float s, vec3_t e, int capend, float *p, float *n, float *wear)
{
	vec3_t	centre;
	float	w, r, ref, f, bevel = 0, *at, skew = 0, polish = 1;
	vec3_t	line, arc, normal;
	int		k;
	cap_t	*cp;

	w = Width (c, s, &ref);
	r = w * c->halfangle;
	VectorMA (e, w, c->ina, centre);
	VectorMA (centre, -r, c->na, centre);
	if (c->family == FAMILY_STONE && capend < 0)
	{
		float x = c->phase + c->along * s;
		float start = c->cap[0] >= 0 ? c->capped[0] : 0;
		float end = c->len - (c->cap[1] >= 0 ? c->capped[1] : 0);
		float fade = bound (0, min (s - start, end - s) / 8, 1);
		skew = fade * (StoneNoise (x / 15, 29) - 0.5f) * 0.85f;
		// A deep break exposes a flatter facet through the rounded edge.
		bevel = fade * bound (0, (w / ref - 1.25f) * 0.56f, 0.86f);
		if (bevel > 0)
			ArcNormal (c->na, c->nb, 0.5f, normal);
		polish = 1 - fade * (0.94f - 0.88f * StoneNoise (x / 9, 41));
	}
	if (c->family == FAMILY_METAL && capend < 0)
	{
		bevel = 1;
		if (c->cap[0] >= 0)
			bevel = min (bevel, bound (0, (s - c->capped[0]) / 8, 1));
		if (c->cap[1] >= 0)
			bevel = min (bevel, bound (0, (c->len - c->capped[1] - s) / 8, 1));
		ArcNormal (c->na, c->nb, 0.5f, normal);
	}
	for (k=0 ; k<WORN_POINTS ; k++, p+=3, n+=3)
	{
		f = (float)k / (WORN_POINTS - 1);
		ArcNormal (c->na, c->nb, f, n);
		wear[k] = polish * (1 - fabs (2 * f - 1)) * bound (0, w / ref, 1);
		if (capend >= 0)
		{
			cp = &caps[c->cap[capend]];
			CapPoint (cp, n, p, &wear[k]);
			// its ends on the faces, where a sphere not touching them all
			// falls short of one (the planes through the capped point, for
			// the corners about it to put their ends in the same place)
			at = capend ? c->v1 : c->v0;
			if (k == 0)
				VectorMA (p, -(DotProduct (p, c->na) - DotProduct (at, c->na)), c->na, p);
			else if (k == WORN_POINTS - 1)
				VectorMA (p, -(DotProduct (p, c->nb) - DotProduct (at, c->nb)), c->nb, p);
		}
		else if (w <= 0)
		{
			VectorCopy (e, p);			// narrowed to nothing: the corner itself
		}
		else if (k == 0)
		{
			VectorMA (e, w, c->ina, p);	// exactly on each face
		}
		else if (k == WORN_POINTS - 1)
		{
			VectorMA (e, w, c->inb, p);
		}
		else
		{
			VectorMA (centre, r, n, p);
			if (bevel > 0)
			{
				VectorMA (e, w * (1 - f), c->ina, line);
				VectorMA (line, w * f, c->inb, line);
				VectorSubtract (line, p, arc);
				VectorMA (p, bevel, arc, p);
				VectorSubtract (normal, n, arc);
				VectorMA (n, bevel, arc, n);
				VectorNormalize (n);
			}
		}
		// Compress one side of the arc along its face. Transform the
		// normal by the inverse transpose. Shared end rows stay circular.
		if (skew != 0 && w > 0)
		{
			float *axis = skew > 0 ? c->ina : c->inb;
			float *across = skew > 0 ? c->nb : c->na;
			float dot = DotProduct (axis, across), amount = fabsf (skew);
			VectorSubtract (p, e, arc);
			VectorMA (p, -amount * DotProduct (arc, across) / dot, axis, p);
			VectorMA (n, amount * DotProduct (n, axis) / ((1 - amount) * dot), across, n);
			VectorNormalize (n);
		}
	}
}

// how far along corner c from p to the plane its end e is cut by
static float CutAlong (corner_t *c, int e, float *p)
{
	vec3_t	d;
	float	*end = e ? c->v1 : c->v0;

	VectorSubtract (end, p, d);
	return DotProduct (d, c->cutnormal[e]) / DotProduct (c->dir, c->cutnormal[e]);
}

/*
================
CornerPoints

The points across corner c's rounding, along it: evenly, and about each
chip.  A cut end's points run on along the corner to the plane that cuts
it, and the points along it stop short of where those reach.
================
*/
static void CornerPoints (corner_t *c)
{
	vec3_t	e;
	float	along[512 + 3 * MAX_CHIPS + 2], row[WORN_POINTS * 3], rown[WORN_POINTS * 3], roww[WORN_POINTS];
	float	start, end, reach[2], lo, hi, d, s, *p, *at;
	int		j, k, samples, base, ends;

	start = c->cap[0] >= 0 ? c->capped[0] : 0;
	end = c->cap[1] >= 0 ? c->len - c->capped[1] : c->len;
	for (k=0 ; k<2 ; k++)
	{
		reach[k] = 0;
		if (!c->cut[k])
			continue;
		CornerRow (c, k ? c->len : 0, k ? c->v1 : c->v0, -1, row, rown, roww);
		for (j=0 ; j<WORN_POINTS ; j++)
		{
			d = CutAlong (c, k, row + j*3);
			reach[k] = max (reach[k], k ? -d : d);
		}
		reach[k] += 0.5f;
	}
	lo = start + reach[0];
	hi = end - reach[1];

	base = min (512, max (2, (int)ceil ((end - start) / WORN_STEP)));
	samples = 0;
	for (j=0 ; j<=base ; j++)
		along[samples++] = start + (end - start) * j / base;
	for (k=0 ; c->chips && k<c->chips->count ; k++)
		for (j=-1 ; j<=1 ; j++)
		{
			s = c->chips->at[k] + j * (j < 0 ? c->chips->before[k] : c->chips->after[k]);
			if (s > start && s < end)
				along[samples++] = s;
		}
	qsort (along, samples, sizeof(float), FloatCompare);
	for (j=1, k=1 ; j<samples ; j++)
		if (along[j] - along[k-1] > 0.25f && along[j] < end - 0.25f && along[j] > lo && along[j] < hi)
			along[k++] = along[j];
	along[0] = start;
	along[k++] = end;
	samples = k;

	c->samples = samples;
	c->point = malloc (samples * WORN_POINTS * 3 * sizeof(float));
	c->normal = malloc (samples * WORN_POINTS * 3 * sizeof(float));
	c->wear = malloc (samples * WORN_POINTS * sizeof(float));
	if (!c->point || !c->normal || !c->wear)
		Sys_Error ("CornerPoints: out of memory");

	for (j=0 ; j<samples ; j++)
	{
		s = along[j];
		ends = j == 0 ? 0 : j == samples - 1 ? 1 : -1;
		if (ends >= 0 && c->cap[ends] < 0)
		{
			at = ends ? c->v1 : c->v0;
			VectorCopy (at, e);		// exactly the corner's end
		}
		else
			VectorMA (c->v0, s, c->dir, e);
		p = c->point + j*WORN_POINTS*3;
		CornerRow (c, s, e, ends >= 0 && c->cap[ends] >= 0 ? ends : -1, p, c->normal + j*WORN_POINTS*3, c->wear + j*WORN_POINTS);
		if (ends >= 0 && c->cut[ends])
			for (k=0 ; k<WORN_POINTS ; k++)
				VectorMA (p + k*3, CutAlong (c, ends, p + k*3), c->dir, p + k*3);
	}
}

// where two corners meet, the points both end in: halfway between where
// each would end alone (the same, where they meet square)
static void JoinRows (void)
{
	int			i, e, k, x;
	corner_t	*c, *d;
	float		*p, *q;

	for (i=0, c=corners ; i<numcorners ; i++, c++)
		for (e=0 ; e<2 ; e++)
		{
			if (c->partner[e] <= i)
				continue;
			d = corners + c->partner[e];
			for (k=0 ; k<WORN_POINTS ; k++)
			{
				p = c->point + ((e ? c->samples - 1 : 0) * WORN_POINTS + k) * 3;
				q = d->point + ((c->partnerend[e] ? d->samples - 1 : 0) * WORN_POINTS
					+ (c->partnerflip[e] ? WORN_POINTS - 1 - k : k)) * 3;
				for (x=0 ; x<3 ; x++)
					p[x] = q[x] = 0.5f * (p[x] + q[x]);
			}
		}
}

static qboolean TriangleFitsSolid (model_t *m, float *points, float *normals, int stride, int a, int b, int c)
{
	vec3_t mid, n, ab, ac, cross;
	int i, contents;

	for (i=0 ; i<3 ; i++)
	{
		mid[i] = (points[a*stride + i] + points[b*stride + i] + points[c*stride + i]) / 3;
		n[i] = normals[a*stride + i] + normals[b*stride + i] + normals[c*stride + i];
		ab[i] = points[b*stride + i] - points[a*stride + i];
		ac[i] = points[c*stride + i] - points[a*stride + i];
	}
	CrossProduct (ab, ac, cross);
	if (DotProduct (cross, cross) < 0.0004f)
		return true;
	VectorNormalize (n);
	VectorMA (mid, -0.01f, n, mid);
	contents = Mod_PointInLeaf (mid, m)->contents;
	return contents == CONTENTS_SOLID || contents == CONTENTS_SKY;
}

static qboolean CornerFits (model_t *m, corner_t *c)
{
	int row, i, a, b;

	for (row=0 ; row<c->samples - 1 ; row++)
		for (i=0 ; i<WORN_POINTS - 1 ; i++)
		{
			a = row * WORN_POINTS + i;
			b = a + WORN_POINTS;
			if (!TriangleFitsSolid (m, c->point, c->normal, 3, a, a + 1, b + 1)
				|| !TriangleFitsSolid (m, c->point, c->normal, 3, a, b + 1, b))
				return false;
		}
	return true;
}

/*
=============================================================================

A face's mesh

=============================================================================
*/

typedef struct
{
	float	*verts;
	int		numverts, maxverts;
	unsigned short	*tris;
	int		numtris, maxtris;
} meshbuild_t;

// Check the flat triangles left between the bevels as well as the
// recessed wall. A valid bevel alone need not leave a supported outline.
static qboolean FaceFitsSolid (model_t *m, meshbuild_t *mesh)
{
	int t;
	for (t=0 ; t<mesh->numtris ; t++)
		if (!TriangleFitsSolid (m, mesh->verts, mesh->verts + 8, WORN_VERTEX,
			mesh->tris[3*t], mesh->tris[3*t + 1], mesh->tris[3*t + 2]))
			return false;
	return true;
}

static int AddVertexAt (meshbuild_t *mb, msurface_t *s, const float *p, const float *n, float wear, float ss, float tt)
{
	mtexinfo_t	*tex = s->texinfo;
	float		*v;

	if (mb->numverts == mb->maxverts)
	{
		mb->maxverts = mb->maxverts ? mb->maxverts * 2 : 64;
		mb->verts = realloc (mb->verts, mb->maxverts * WORN_VERTEX * sizeof(float));
		if (!mb->verts)
			Sys_Error ("AddVertex: out of memory");
	}
	v = mb->verts + mb->numverts * WORN_VERTEX;
	VectorCopy (p, v);
	v[3] = ss / tex->texture->width;
	v[4] = tt / tex->texture->height;
	// as BuildSurfaceDisplayList places the lightmap, kept to the face's own:
	// where corners meet, a face's outline can reach a little past its
	// polygon, and the lightmap beside its own is another face's
	v[5] = (bound (0, ss - s->texturemins[0], s->extents[0]) + s->light_s * 16 + 8) / (LIGHTMAP_SIZE * 16);
	v[6] = (bound (0, tt - s->texturemins[1], s->extents[1]) + s->light_t * 16 + 8) / (LIGHTMAP_SIZE * 16);
	v[7] = wear;
	VectorCopy (n, (v + 8));
	return mb->numverts++;
}

static int AddVertex (meshbuild_t *mb, msurface_t *s, float *p, float *n, float wear)
{
	mtexinfo_t *tex = s->texinfo;

	return AddVertexAt (mb, s, p, n, wear, DotProduct (p, tex->vecs[0]) + tex->vecs[0][3],
		DotProduct (p, tex->vecs[1]) + tex->vecs[1][3]);
}

// a triangle facing as the face's polygon does (front-facing toward n), if
// it isn't flat
static void AddTriangleWithLimit (meshbuild_t *mb, int i0, int i1, int i2, float *n, float winding, float limit)
{
	float	*a = mb->verts + i0 * WORN_VERTEX, *b = mb->verts + i1 * WORN_VERTEX, *c = mb->verts + i2 * WORN_VERTEX;
	vec3_t	ab, ac, x;
	float	area;
	int		swap;

	VectorSubtract (b, a, ab);
	VectorSubtract (c, a, ac);
	CrossProduct (ab, ac, x);
	area = DotProduct (x, n);
	if (fabsf (area) <= limit)
		return;
	if ((area > 0) != (winding > 0))
	{
		swap = i1;
		i1 = i2;
		i2 = swap;
	}
	if (mb->numtris == mb->maxtris)
	{
		mb->maxtris = mb->maxtris ? mb->maxtris * 2 : 64;
		mb->tris = realloc (mb->tris, mb->maxtris * 3 * sizeof(unsigned short));
		if (!mb->tris)
			Sys_Error ("AddTriangle: out of memory");
	}
	mb->tris[mb->numtris*3] = i0;
	mb->tris[mb->numtris*3+1] = i1;
	mb->tris[mb->numtris*3+2] = i2;
	mb->numtris++;
}

static void AddTriangle (meshbuild_t *mb, int i0, int i1, int i2, float *n, float winding)
{
	AddTriangleWithLimit (mb, i0, i1, i2, n, winding, 1e-4f);
}

static float Cross2 (float *o, float *a, float *b)
{
	return (a[0] - o[0]) * (b[1] - o[1]) - (a[1] - o[1]) * (b[0] - o[0]);
}

/*
================
Triangulate

The outline (indices into the mesh, uv its points in the face's plane),
cut into triangles by clipping ears; false if it can't be (it crosses
itself)
================
*/
static qboolean Triangulate (meshbuild_t *mb, int *outline, float (*uv)[2], int count, float *n, float winding)
{
	int		ring[MAX_OUTLINE], left, i, j, prev, next, guard;
	float	area = 0, sign, *a, *b, *c;
	qboolean	ear;

	for (i=0 ; i<count ; i++)
	{
		ring[i] = i;
		area += uv[i][0] * uv[(i + 1) % count][1] - uv[(i + 1) % count][0] * uv[i][1];
	}
	sign = area > 0 ? 1 : -1;
	left = count;
	for (i=0, guard=0 ; left > 3 && guard < count * count ; guard++)
	{
		prev = (i + left - 1) % left;
		next = (i + 1) % left;
		a = uv[ring[prev]];
		b = uv[ring[i]];
		c = uv[ring[next]];
		ear = Cross2 (a, b, c) * sign > 1e-6f;
		for (j=0 ; ear && j<left ; j++)
		{
			if (j == prev || j == i || j == next)
				continue;
			if (Cross2 (a, b, uv[ring[j]]) * sign >= 0 && Cross2 (b, c, uv[ring[j]]) * sign >= 0
				&& Cross2 (c, a, uv[ring[j]]) * sign >= 0)
				ear = false;
		}
		if (ear)
		{
			AddTriangle (mb, outline[ring[prev]], outline[ring[i]], outline[ring[next]], n, winding);
			for (j=i ; j<left-1 ; j++)
				ring[j] = ring[j+1];
			left--;
			i = i % left;
			continue;
		}
		if (Cross2 (a, b, c) * sign <= 1e-6f && fabs (Cross2 (a, b, c)) <= 1e-6f)
		{
			// in a straight line with its neighbours: needs no triangle
			for (j=i ; j<left-1 ; j++)
				ring[j] = ring[j+1];
			left--;
			i = i % left;
			continue;
		}
		i = (i + 1) % left;
	}
	if (left > 3)
		return false;
	if (left == 3)
		AddTriangle (mb, outline[ring[0]], outline[ring[1]], outline[ring[2]], n, winding);
	return true;
}

#define MAX_GROOVE_CUTS 256
#define MAX_GROOVE_VERTS 28000
#define MAX_GROOVE_SURFACE_TRIS 4096
#define MAX_GROOVE_MAP_TRIS (1 << 18)	// at most 3 MiB of extra GPU indices

typedef struct
{
	int remaining, limited;
} groovebudget_t;

typedef struct
{
	double uv[2];
} groovevert_t;

typedef struct
{
	double uv[2];
	const float *xyz;
} grooveedge_t;

typedef struct
{
	double origin[3], step[2][3];
	qboolean floorplate;
} grooveplane_t;

typedef enum { RELIEF_CLIFF, RELIEF_FLOOR, RELIEF_WALL } reliefpass_t;

static texturejoints_t *SurfaceJoints (msurface_t *s, reliefpass_t pass)
{
	int i;
	family_t family;
	float z = s->plane->normal[2];

	if (s->flags & (SURF_DRAWSKY | SURF_DRAWTURB | SURF_DRAWGLASS | SURF_UNDERWATER))
		return NULL;
	if (s->flags & SURF_PLANEBACK)
		z = -z;
	if ((pass == RELIEF_FLOOR && z < 0.99f)
		|| (pass == RELIEF_CLIFF && fabsf (z) >= 0.92f)
		|| (pass == RELIEF_WALL && fabsf (z) >= 0.5f))
		return NULL;
	family = WearFamily (s->texinfo->texture);
	if (family != FAMILY_METAL && (family != FAMILY_STONE || pass == RELIEF_FLOOR))
		return NULL;
	for (i=0 ; i<numtexturejoints ; i++)
		if (texturejoints[i].tx == s->texinfo->texture && texturejoints[i].rock == (pass == RELIEF_CLIFF))
			return &texturejoints[i];
	return NULL;
}

// Metal seams run the length of the tile. Sample the lip on either
// side and add a few rows along long strips for the changing depth.
static int PlateCuts (const texturejoints_t *joints, int axis, float *cuts)
{
	int period = axis ? joints->height : joints->width;
	int stride = axis ? joints->width : 1;
	int bit = axis ? ROW_JOINT : COLUMN_JOINT;
	int i, n = 0;
	for (i=0 ; i<period ; i++)
	{
		int left = (i + period - 1) % period, right = (i + 1) % period;
		if (!(joints->joints[i*stride] & bit))
		{
			if (joints->joints[left*stride] & bit)
				cuts[n++] = i + 1.0f;
			else if (joints->joints[right*stride] & bit)
				cuts[n++] = i;
		}
		else if (!(joints->joints[left*stride] & joints->joints[right*stride] & bit))
			cuts[n++] = i + 0.5f;
	}
	if (!n)
		for (i=0 ; i<period ; i+=32)
			cuts[n++] = i + 0.5f;
	return n;
}

static int GrooveCuts (texturejoints_t *joints, int axis, double low, double high, double *cut, qboolean floorplate)
{
	int i, period = axis ? joints->height : joints->width;
	int cycle, first = (int) floor (low / period), last = (int) floor (high / period);
	int count = 1;
	double at;

	// AnalyzeMetal bounds both axes to 1024 texels.
	float plates[1024];
	int n = floorplate ? PlateCuts (joints, axis, plates) : joints->numcuts[axis];
	const float *lines = floorplate ? plates : joints->cuts[axis];

	cut[0] = low;
	for (cycle=first ; cycle<=last ; cycle++)
		for (i=0 ; i<n ; i++)
		{
			at = (double) cycle * period + lines[i];
			if (at <= low + 0.00001 || at >= high - 0.00001)
				continue;
			if (count == MAX_GROOVE_CUTS - 1)
				return 0;
			cut[count++] = at;
		}
	cut[count++] = high;
	return count;
}

// Clip a convex polygon by one grid line. Intersect in the same direction
// when either triangle on a shared edge is visited first.
static int GrooveClip (const groovevert_t *in, int count, groovevert_t *out, int axis, double cut, qboolean keepabove)
{
	const groovevert_t *a, *b, *lo, *hi;
	groovevert_t *p;
	int i, n = 0;
	double f;

	for (i=0 ; i<count ; i++)
	{
		a = &in[i ? i - 1 : count - 1];
		b = &in[i];
		if ((a->uv[axis] < cut && b->uv[axis] > cut) || (a->uv[axis] > cut && b->uv[axis] < cut))
		{
			lo = a->uv[axis] < b->uv[axis] ? a : b;
			hi = lo == a ? b : a;
			p = &out[n++];
			f = (cut - lo->uv[axis]) / (hi->uv[axis] - lo->uv[axis]);
			p->uv[axis] = cut;
			p->uv[1 - axis] = lo->uv[1 - axis] + f * (hi->uv[1 - axis] - lo->uv[1 - axis]);
		}
		if (keepabove ? b->uv[axis] >= cut : b->uv[axis] <= cut)
			out[n++] = *b;
	}
	return n;
}

// Leave the polygon's perimeter at its original height. Its neighboring
// walls and worn bevels share that edge.
static float GroovePosition (const double uv[2], const grooveedge_t *outline, int count,
	const grooveplane_t *plane, float fade, vec3_t xyz)
{
	double u, v, x, y, along, minspan = 0, limit = fade * fade, length, distance;
	int i, j, from = 0, to = 0, k;
	const float *a, *b;

	for (i=0, j=count - 1 ; i<count ; j=i++)
	{
		u = outline[i].uv[0] - outline[j].uv[0];
		v = outline[i].uv[1] - outline[j].uv[1];
		x = uv[0] - outline[j].uv[0];
		y = uv[1] - outline[j].uv[1];
		length = u*u + v*v;
		along = length > 0 ? (u*x + v*y) / length : 0;
		along = bound (0, along, 1);
		x -= u * along;
		y -= v * along;
		distance = x*x + y*y;
		if (distance < limit)
		{
			limit = distance;
			minspan = along;
			from = j;
			to = i;
		}
	}
	if (limit <= 0.00000001)
	{
		a = outline[from].xyz;
		b = outline[to].xyz;
		for (k=0 ; k<3 ; k++)
			xyz[k] = minspan < 1e-6 ? a[k] : minspan > 1 - 1e-6 ? b[k] : a[k] + minspan * ((double) b[k] - a[k]);
		return 0;
	}
	for (k=0 ; k<3 ; k++)
		xyz[k] = plane->origin[k] + uv[0] * plane->step[0][k] + uv[1] * plane->step[1][k];
	return (float) sqrt (limit / (fade * fade));
}

static float ProfileDepth (const texturejoints_t *joints, int x, int y, float fx, float fy)
{
	int w = joints->width, nx = (x+1) % w, ny = (y+1) % joints->height;
	const byte *z = joints->depth;
	float a = (1-fx)*z[y*w+x] + fx*z[y*w+nx];
	float b = (1-fx)*z[ny*w+x] + fx*z[ny*w+nx];

	return ((1-fy)*a + fy*b) / 255.0f;
}

// Two oblique fracture directions in world space break up the texture repeat.
// The dark streaks in the rock carry most of the depth.
static float RockDepth (const texturejoints_t *joints, double u, double v, vec3_t p)
{
	int w = joints->width, h = joints->height;
	int x = (int) floor (u), y = (int) floor (v);
	float fx = u - x, fy = v - y;
	float a = (0.61f*p[0] + 0.43f*p[1] + p[2]) / 79;
	float b = (p[0] - 0.87f*p[1] - 0.35f*p[2]) / 57;
	float ridge = min (fabsf (a - floorf (a) - 0.5f), fabsf (b - floorf (b) - 0.5f));
	x = (x % w + w) % w;
	y = (y % h + h) % h;
	return builtrock * (3.8f * ProfileDepth (joints, x, y, fx, fy) + 4 * ridge);
}

static float GrooveDepth (texturejoints_t *joints, const double uv[2], float slope[2])
{
	int w = joints->width, h = joints->height;
	double u = uv[0] - 0.5, v = uv[1] - 0.5;
	int x = (int) floor (u), y = (int) floor (v);
	float fx = u - x, fy = v - y, a, b, c, d;
	int nx, ny;

	x = (x % w + w) % w;
	y = (y % h + h) % h;
	nx = (x + 1) % w;
	ny = (y + 1) % h;
	if (joints->depth)
	{
		// At a texel centre either adjacent cell could own the vertex.
		// Blend their slopes so the bottom of a joint stays centred.
		slope[0] = 0.5f * (ProfileDepth (joints, nx, y, fx, fy) - ProfileDepth (joints, (x+w-1)%w, y, fx, fy));
		slope[1] = 0.5f * (ProfileDepth (joints, x, ny, fx, fy) - ProfileDepth (joints, x, (y+h-1)%h, fx, fy));
		return ProfileDepth (joints, x, y, fx, fy);
	}
	else
	{
		a = joints->joints[y*w + x] != 0;
		b = joints->joints[y*w + nx] != 0;
		c = joints->joints[ny*w + x] != 0;
		d = joints->joints[ny*w + nx] != 0;
	}
	slope[0] = (b - a)*(1 - fy) + (d - c)*fy;
	slope[1] = (c - a)*(1 - fx) + (d - b)*fx;
	return a + (b - a)*fx + slope[1]*fy;
}

// A shallow crown rolls down into the painted seam over two texels.
// Sample both sides of a joint so the normal at its bottom stays level.
static float PlateDepth (texturejoints_t *joints, const double uv[2], const vec3_t p, float slope[2])
{
	float grain = StoneNoise ((p[0] + 0.63f*p[1]) / 31, 103);
	float wear = StoneNoise ((p[1] - 0.47f*p[0]) / 17, 107);
	float lip = 0.65f + 0.85f * wear;
	float seam = 0;
	int axis;

	for (axis=0 ; axis<2 ; axis++)
	{
		int n = axis ? joints->height : joints->width;
		int stride = axis ? joints->width : 1;
		int bit = axis ? ROW_JOINT : COLUMN_JOINT;
		double x = uv[axis] - 0.5;
		int i = (int)floor (x), k;
		float left = 2, right = 2;
		for (k=-1 ; k<=2 ; k++)
			if (joints->joints[((i+k)%n+n)%n * stride] & bit)
			{
				float d = i + k - x;
				if (d <= 0)
					left = min (left, -d);
				if (d >= 0)
					right = min (right, d);
			}
		float t = 1 - 0.5f * min (left, right);
		float roll = t*t*(3 - 2*t);
		slope[axis] = (right - left) * (-0.14f * lip) * (1 - seam);
		if (axis)
			slope[0] *= 1 - roll;
		seam += (1 - seam) * roll;
	}
	return 0.1f + 0.45f * grain + lip * seam;
}

// Leave a ragged rim at real walls. A compiler split in an open floor
// has air on both sides, so it gets no buildup.
static float PlateRim (model_t *m, vec3_t p)
{
	float width = 4 + 6 * StoneNoise ((p[0] - p[1]) / 12, 113);
	vec3_t probe;
	int axis, sign;
	for (axis=0 ; axis<2 ; axis++)
		for (sign=-1 ; sign<=1 ; sign+=2)
		{
			VectorCopy (p, probe);
			probe[2] += 2;
			probe[axis] += sign * width;
			if (Mod_PointInLeaf (probe, m)->contents == CONTENTS_SOLID)
				return 0.25f;
		}
	return 1;
}

#define GROOVE_BUCKETS 2048

typedef struct
{
	int head[GROOVE_BUCKETS];
	int next[MAX_GROOVE_VERTS];
} groovehash_t;

static unsigned GrooveBucket (int u, int v)
{
	return ((unsigned)u * 0x9e3779b9u ^ (unsigned)v * 0x85ebca6bu) & (GROOVE_BUCKETS - 1);
}

static int AddGrooveVertex (meshbuild_t *mb, model_t *m, msurface_t *s, vec3_t normal, vec3_t tangent[2],
	texturejoints_t *joints, const groovevert_t *point, const grooveedge_t *outline, int count,
	const grooveplane_t *plane, groovehash_t *hash, qboolean *recessed)
{
	vec3_t base, xyz, n;
	double uv[2];
	float slope[2], depth, margin, *st;
	int k, i, j, u, v, next, index;
	unsigned bucket;

	// Reuse the vertex where the neighboring cell has already made it.
	memcpy (uv, point->uv, sizeof(uv));
	u = (int) floor (uv[0] * 64);
	v = (int) floor (uv[1] * 64);
	for (i=-1 ; i<=1 ; i++)
		for (j=-1 ; j<=1 ; j++)
			for (next=hash->head[GrooveBucket (u + i, v + j)] ; next ; next=hash->next[next - 1])
			{
				st = mb->verts + (next - 1)*WORN_VERTEX + 3;
				if (fabs (st[0]*joints->width - uv[0]) <= 0.00024
					&& fabs (st[1]*joints->height - uv[1]) <= 0.00024)
					return next - 1;
			}
	margin = GroovePosition (uv, outline, count, plane, joints->rock ? 12 : 1.5f, base);
	if (plane->floorplate)
	{
		if (margin > 0)
			margin *= PlateRim (m, base);
		depth = PlateDepth (joints, uv, base, slope) * margin;
	}
	else if (joints->rock)
	{
		// Sample the tilt at the scale of the facets. Fine grain stays in the shader.
		double x = uv[0] - 0.5, y = uv[1] - 0.5;
		depth = RockDepth (joints, x, y, base) * margin;
		for (i=0 ; i<2 ; i++)
		{
			vec3_t lo, hi;
			int dx = i ? 0 : 7, dy = i ? 7 : 0;
			for (j=0 ; j<3 ; j++)
			{
				lo[j] = base[j] - 7 * plane->step[i][j];
				hi[j] = base[j] + 7 * plane->step[i][j];
			}
			slope[i] = (RockDepth (joints, x+dx, y+dy, hi) - RockDepth (joints, x-dx, y-dy, lo)) / 14;
		}
	}
	else
		depth = GrooveDepth (joints, uv, slope) * margin;
	VectorCopy (base, xyz);
	VectorCopy (normal, n);
	for (k=0 ; depth > 0.0625f && k<4 ; k++)
	{
		VectorMA (base, -depth, normal, xyz);
		if (Mod_PointInLeaf (xyz, m)->contents == CONTENTS_SOLID)
			break;
		depth *= 0.5f;
	}
	qboolean displaced = k < 4 && depth > 0.0625f;
	if (displaced)
		*recessed = true;
	else
	{
		VectorCopy (base, xyz);
	}
	// Keep the tilt where a block meets the original wall plane.
	if (displaced || (joints->depth && !k))
	{
		VectorMA (n, margin * slope[0], tangent[0], n);
		VectorMA (n, margin * slope[1], tangent[1], n);
		VectorNormalize (n);
	}
	index = AddVertexAt (mb, s, xyz, n, 0, uv[0], uv[1]);
	bucket = GrooveBucket (u, v);
	hash->next[index] = hash->head[bucket];
	hash->head[bucket] = index + 1;
	return index;
}

typedef struct
{
	unsigned short a, b;
} grooveedgeindex_t;

static int GrooveEdgeOrder (const void *a, const void *b)
{
	return memcmp (a, b, sizeof(grooveedgeindex_t));
}

static qboolean GrooveOnEdge (const float *point, const float *start, vec3_t dir, float length)
{
	vec3_t d;
	float t;

	VectorSubtract (point, start, d);
	t = DotProduct (d, dir);
	VectorMA (d, -t, dir, d);
	return t >= -0.001f && t <= length + 0.001f && DotProduct (d, d) <= 1e-6f;
}

// Refining the wall may split its perimeter into several collinear edges.
// Any unpaired edge inside the wall means the triangulation did not close.
static qboolean GrooveContourFits (const meshbuild_t *mesh, const grooveedge_t *outline, int count)
{
	grooveedgeindex_t *edges;
	const float *a, *b;
	float covered[MAX_OUTLINE] = {0}, lengths[MAX_OUTLINE];
	vec3_t dirs[MAX_OUTLINE], d;
	int i, j, k, n = mesh->numtris * 3, from, to;
	qboolean fits = true;

	edges = malloc (n * sizeof(*edges));
	if (!edges)
		Sys_Error ("GrooveContourFits: out of memory");
	for (i=0 ; i<count ; i++)
	{
		VectorSubtract (outline[(i + 1) % count].xyz, outline[i].xyz, dirs[i]);
		lengths[i] = VectorNormalize (dirs[i]);
	}
	for (i=0 ; i<n ; i++)
	{
		from = mesh->tris[i];
		to = mesh->tris[i % 3 == 2 ? i - 2 : i + 1];
		edges[i].a = min (from, to);
		edges[i].b = max (from, to);
	}
	qsort (edges, n, sizeof(*edges), GrooveEdgeOrder);
	for (i=0 ; fits && i<n ; i=j)
	{
		for (j=i+1 ; j<n && !GrooveEdgeOrder (edges + i, edges + j) ; j++)
			;
		if (!((j - i) & 1))
			continue;
		a = mesh->verts + edges[i].a * WORN_VERTEX;
		b = mesh->verts + edges[i].b * WORN_VERTEX;
		for (k=0 ; k<count ; k++)
			if (lengths[k] > 0
				&& GrooveOnEdge (a, outline[k].xyz, dirs[k], lengths[k])
				&& GrooveOnEdge (b, outline[k].xyz, dirs[k], lengths[k]))
				break;
		if (k == count)
		{
			fits = false;
			break;
		}
		VectorSubtract (b, a, d);
		covered[k] += Length (d);
	}
	for (i=0 ; fits && i<count ; i++)
		if (fabsf (covered[i] - lengths[i]) > 0.002f)
			fits = false;
	free (edges);
	return fits;
}

static qboolean RecessSurface (meshbuild_t *mb, model_t *m, msurface_t *s, texturejoints_t *joints,
	const int *outline, int count, vec3_t normal, float winding, groovebudget_t *budget)
{
	meshbuild_t mesh = {0};
	double cuts[2][MAX_GROOVE_CUTS], low[2] = {1e20, 1e20}, high[2] = {-1e20, -1e20};
	double ss, tt, st, det, off[2];
	grooveedge_t boundary[MAX_OUTLINE];
	grooveplane_t plane;
	groovehash_t *hash;
	groovevert_t triangle[3], buf[2][8], strip[8];
	vec3_t tangent[2];
	int num[2], i, j, k, t, x, y, n, rows, index[8], extra;
	int maxtris = mb->numtris + min (budget->remaining, MAX_GROOVE_SURFACE_TRIS);
	const float *p;
	qboolean recessed = false;

	for (j=0 ; j<2 ; j++)
		VectorMA (s->texinfo->vecs[j], -DotProduct (s->texinfo->vecs[j], normal), normal, tangent[j]);
	for (i=0 ; i<count ; i++)
	{
		p = boundary[i].xyz = mb->verts + outline[i] * WORN_VERTEX;
		for (j=0 ; j<2 ; j++)
		{
			boundary[i].uv[j] = DotProduct (p, s->texinfo->vecs[j]) + s->texinfo->vecs[j][3];
			low[j] = min (low[j], boundary[i].uv[j]);
			high[j] = max (high[j], boundary[i].uv[j]);
		}
	}
	ss = DotProduct (tangent[0], tangent[0]);
	tt = DotProduct (tangent[1], tangent[1]);
	st = DotProduct (tangent[0], tangent[1]);
	det = ss*tt - st*st;
	if (det < 1e-12)
		return false;
	for (j=0 ; j<2 ; j++)
		off[j] = boundary[0].uv[j];
	for (k=0 ; k<3 ; k++)
	{
		plane.step[0][k] = (tangent[0][k]*tt - tangent[1][k]*st) / det;
		plane.step[1][k] = (tangent[1][k]*ss - tangent[0][k]*st) / det;
		plane.origin[k] = boundary[0].xyz[k] - off[0]*plane.step[0][k] - off[1]*plane.step[1][k];
	}
	plane.floorplate = normal[2] >= 0.99f;
	for (j=0 ; j<2 ; j++)
		num[j] = GrooveCuts (joints, j, low[j], high[j], cuts[j], plane.floorplate);
	if (!num[0] || !num[1] || num[0] * num[1] > 8192)
		return false;
	hash = calloc (1, sizeof(*hash));
	if (!hash)
		Sys_Error ("RecessSurface: out of memory");

	for (t=0 ; t<mb->numtris ; t++)
	{
		for (k=0 ; k<3 ; k++)
		{
			i = mb->tris[t*3 + k];
			memcpy (triangle[k].uv, boundary[i].uv, sizeof(triangle[k].uv));
		}
		for (y=1 ; y<num[1] ; y++)
		{
			n = GrooveClip (triangle, 3, buf[0], 1, cuts[1][y - 1], true);
			rows = GrooveClip (buf[0], n, strip, 1, cuts[1][y], false);
			if (rows < 3)
				continue;
			for (x=1 ; x<num[0] ; x++)
			{
				n = GrooveClip (strip, rows, buf[0], 0, cuts[0][x - 1], true);
				n = GrooveClip (buf[0], n, buf[1], 0, cuts[0][x], false);
				if (n < 3)
					continue;
				if (mesh.numverts + n > MAX_GROOVE_VERTS)
					goto done;
				for (k=0 ; k<n ; k++)
					index[k] = AddGrooveVertex (&mesh, m, s, normal, tangent, joints, &buf[1][k], boundary, count,
						&plane, hash, &recessed);
				for (k=2 ; k<n ; k++)
					AddTriangleWithLimit (&mesh, index[0], index[k - 1], index[k], normal, winding, 1e-9f);
				if (mesh.numtris > maxtris)
				{
					budget->limited++;
					goto done;
				}
			}
		}
	}
	if (recessed && mesh.numtris && FaceFitsSolid (m, &mesh) && GrooveContourFits (&mesh, boundary, count))
	{
		extra = max (0, mesh.numtris - mb->numtris);
		budget->remaining -= extra;
		free (hash);
		free (mb->verts);
		free (mb->tris);
		*mb = mesh;
		return true;
	}
done:
	free (hash);
	free (mesh.verts);
	free (mesh.tris);
	return false;
}

// the point, normal and wear k across corner x's rounding at its end at vertex v
static void CornerEnd (model_t *m, corner_t *x, int v, int k, float **p, float **n, float *wear)
{
	int		j = m->edges[x->edge].v[0] == v ? 0 : x->samples - 1;

	*p = x->point + (j*WORN_POINTS + k) * 3;
	*n = x->normal + (j*WORN_POINTS + k) * 3;
	*wear = x->wear[j*WORN_POINTS + k];
}

// how much of each of a four-sided cap's planes' normals at (u, t) across it
static void QuadWeights (float u, float t, float *w)
{
	w[0] = (1 - u) * (1 - t);
	w[1] = u * (1 - t);
	w[2] = u * t;
	w[3] = (1 - u) * t;
}

/*
================
CapQuad

Face f's share of a cap where four corners meet (a pyramid's top): a grid
over the piece of sphere, its edges the ends of its four corners'
roundings, point for point
================
*/
static void CapQuad (meshbuild_t *mb, model_t *m, int f, cap_t *cp, float winding)
{
	static const int	cell[2][3][2] = {{{0, 0}, {1, 0}, {1, 1}}, {{0, 0}, {1, 1}, {0, 1}}};
	msurface_t	*s = m->surfaces + f;
	int			idx[WORN_POINTS][WORN_POINTS], i, j, k, g, q, me, owner, edge;
	float		w[4], u, t, *p, *nrm, wear, top, next;
	vec3_t		n, pt, tn;

	for (me=0 ; me<4 && cp->face[me] != f ; me++)
		;
	for (i=0 ; i<WORN_POINTS ; i++)
		for (j=0 ; j<WORN_POINTS ; j++)
		{
			// its edges: corner 0 from plane 0 to 1 along i, 1 from 1 to 2
			// along j, 2 from 3 to 2 along i, 3 from 0 to 3 along j
			edge = j == 0 ? 0 : i == WORN_POINTS - 1 ? 1 : j == WORN_POINTS - 1 ? 2 : i == 0 ? 3 : -1;
			if (edge >= 0)
			{
				k = edge == 0 ? i : edge == 1 ? j : edge == 2 ? WORN_POINTS - 1 - i : WORN_POINTS - 1 - j;
				if (!cp->forward[edge])
					k = WORN_POINTS - 1 - k;
				CornerEnd (m, corners + cp->corner[edge], cp->vertex, k, &p, &nrm, &wear);
			}
			else
			{
				QuadWeights ((float)i / (WORN_POINTS - 1), (float)j / (WORN_POINTS - 1), w);
				for (k=0 ; k<3 ; k++)
					n[k] = w[0] * cp->normal[0][k] + w[1] * cp->normal[1][k] + w[2] * cp->normal[2][k] + w[3] * cp->normal[3][k];
				VectorNormalize (n);
				// worn most in its middle, as a rounding is along its own
				for (g=0, top=next=0 ; g<4 ; g++)
				{
					if (w[g] > top)
					{
						next = top;
						top = w[g];
					}
					else if (w[g] > next)
						next = w[g];
				}
				wear = 1 - (top - next);
				CapPoint (cp, n, pt, &wear);
				p = pt;
				nrm = n;
			}
			idx[i][j] = AddVertex (mb, s, p, nrm, wear);
		}

	for (i=0 ; i<WORN_POINTS-1 ; i++)
		for (j=0 ; j<WORN_POINTS-1 ; j++)
			for (q=0 ; q<2 ; q++)
			{
				// whose: the plane nearest its middle
				u = (i + (cell[q][0][0] + cell[q][1][0] + cell[q][2][0]) / 3.0f) / (WORN_POINTS - 1);
				t = (j + (cell[q][0][1] + cell[q][1][1] + cell[q][2][1]) / 3.0f) / (WORN_POINTS - 1);
				QuadWeights (u, t, w);
				for (owner=0, g=1 ; g<4 ; g++)
					if (w[g] > w[owner])
						owner = g;
				if (owner != me)
					continue;
				VectorClear (tn);
				for (k=0 ; k<3 ; k++)
					VectorAdd (tn, (mb->verts + idx[i + cell[q][k][0]][j + cell[q][k][1]] * WORN_VERTEX + 8), tn);
				AddTriangle (mb, idx[i + cell[q][0][0]][j + cell[q][0][1]], idx[i + cell[q][1][0]][j + cell[q][1][1]],
					idx[i + cell[q][2][0]][j + cell[q][2][1]], tn, winding);
			}
}

/*
================
CapTriangles

Face f's share of cap cp (the part of it nearest the face): a grid over
the piece of sphere, its edges the ends of its three corners' roundings,
point for point; or of four, CapQuad's
================
*/
static void CapTriangles (meshbuild_t *mb, model_t *m, int f, cap_t *cp, float winding)
{
	msurface_t	*s = m->surfaces + f;
	corner_t	*x;
	int			idx[WORN_POINTS][WORN_POINTS], i, j, k, me, tri[2][3][2], t, q, owner;
	float		w[3], *p, *nrm, wear, sorted;
	vec3_t		n, pt, tn;

	if (cp->planes == 4)
	{
		CapQuad (mb, m, f, cp, winding);
		return;
	}
	for (me=0 ; me<3 && cp->face[me] != f ; me++)
		;
	for (i=0 ; i<WORN_POINTS ; i++)
		for (j=0 ; i+j<WORN_POINTS ; j++)
		{
			if (j == 0)
			{
				// face 0 to 1's edge
				x = corners + cp->corner[0];
				k = cp->forward[0] ? i : WORN_POINTS - 1 - i;
				CornerEnd (m, x, cp->vertex, k, &p, &nrm, &wear);
			}
			else if (i == 0)
			{
				// face 0 to 2's
				x = corners + cp->corner[2];
				k = cp->forward[2] ? j : WORN_POINTS - 1 - j;
				CornerEnd (m, x, cp->vertex, k, &p, &nrm, &wear);
			}
			else if (i + j == WORN_POINTS - 1)
			{
				// face 1 to 2's
				x = corners + cp->corner[1];
				k = cp->forward[1] ? j : WORN_POINTS - 1 - j;
				CornerEnd (m, x, cp->vertex, k, &p, &nrm, &wear);
			}
			else
			{
				w[1] = (float)i / (WORN_POINTS - 1);
				w[2] = (float)j / (WORN_POINTS - 1);
				w[0] = 1 - w[1] - w[2];
				for (k=0 ; k<3 ; k++)
					n[k] = w[0] * cp->normal[0][k] + w[1] * cp->normal[1][k] + w[2] * cp->normal[2][k];
				VectorNormalize (n);
				// worn most in its middle, as a rounding is along its own
				sorted = max (w[0], max (w[1], w[2]));
				wear = 1 - (sorted - (w[0] + w[1] + w[2] - sorted - min (w[0], min (w[1], w[2]))));
				CapPoint (cp, n, pt, &wear);
				p = pt;
				nrm = n;
			}
			idx[i][j] = AddVertex (mb, s, p, nrm, wear);
		}

	for (i=0 ; i<WORN_POINTS-1 ; i++)
		for (j=0 ; i+j<WORN_POINTS-1 ; j++)
		{
			tri[0][0][0] = i;		tri[0][0][1] = j;
			tri[0][1][0] = i + 1;	tri[0][1][1] = j;
			tri[0][2][0] = i;		tri[0][2][1] = j + 1;
			tri[1][0][0] = i + 1;	tri[1][0][1] = j;
			tri[1][1][0] = i + 1;	tri[1][1][1] = j + 1;
			tri[1][2][0] = i;		tri[1][2][1] = j + 1;
			for (t=0 ; t<2 ; t++)
			{
				if (t == 1 && i + j >= WORN_POINTS - 2)
					break;
				// whose: the face nearest its middle
				w[1] = (tri[t][0][0] + tri[t][1][0] + tri[t][2][0]) / (3.0f * (WORN_POINTS - 1));
				w[2] = (tri[t][0][1] + tri[t][1][1] + tri[t][2][1]) / (3.0f * (WORN_POINTS - 1));
				w[0] = 1 - w[1] - w[2];
				owner = w[0] >= w[1] && w[0] >= w[2] ? 0 : w[1] >= w[2] ? 1 : 2;
				if (owner != me)
					continue;
				VectorClear (tn);
				for (q=0 ; q<3 ; q++)
					VectorAdd (tn, (mb->verts + idx[tri[t][q][0]][tri[t][q][1]] * WORN_VERTEX + 8), tn);
				AddTriangle (mb, idx[tri[t][0][0]][tri[t][0][1]], idx[tri[t][1][0]][tri[t][1][1]],
					idx[tri[t][2][0]][tri[t][2][1]], tn, winding);
			}
		}
}

// where face f (s) takes its place at its point k from a corner's end, if
// it does
static jointface_t *JointFace (model_t *m, msurface_t *s, int f, int k)
{
	int		v = FaceVertexIndex (m, s, k), i;

	for (i=0 ; jointof[v] >= 0 && i<jointcount[v] ; i++)
		if (jointfaces[jointof[v] + i].face == f)
			return &jointfaces[jointof[v] + i];
	return NULL;
}

/*
================
FaceMesh

Face f's outline, each worn corner's edge with the rounding's edge in its
place, cut into triangles; then its half of each rounding.  NULL if its
outline can't be cut.
================
*/
static wornmesh_t *FaceMesh (model_t *m, int f, texturejoints_t *joints, qboolean allowwearonly, groovebudget_t *budget)
{
	msurface_t	*s = m->surfaces + f;
	meshbuild_t	mb;
	corner_t	*c;
	int			outline[MAX_OUTLINE], count, k, e, j, jj, kk, first, last, step, base, row0, row1, firstrounding, v, q;
	float		uv[MAX_OUTLINE][2], winding, d, *p;
	vec3_t		n, u, w, x, ab, ac;
	wornmesh_t	*mesh;
	jointface_t	*jf;
	qboolean	recessed;

	memset (&mb, 0, sizeof(mb));
	FaceNormal (s, n, &d);

	// which way the polygon winds about its normal, for the triangles to
	// match: summed over all of it, as its first points may lie in a line
	VectorClear (x);
	for (k=0 ; k<s->numedges ; k++)
	{
		VectorSubtract (FaceVertex (m, s, k), FaceVertex (m, s, 0), ab);
		VectorSubtract (FaceVertex (m, s, (k + 1) % s->numedges), FaceVertex (m, s, 0), ac);
		CrossProduct (ab, ac, u);
		VectorAdd (x, u, x);
	}
	winding = DotProduct (x, n);
	VectorSubtract (FaceVertex (m, s, 1), FaceVertex (m, s, 0), u);
	VectorNormalize (u);
	CrossProduct (n, u, w);

	// the outline
	count = 0;
	for (k=0 ; k<s->numedges && count < MAX_OUTLINE ; k++)
	{
		// the corner of the face; or where corners meet, its place there from
		// the ends of the roundings (a cap's edge, the end of one run on to a
		// plane, or at a saddle the other's end and its own): a point of one,
		// or runs of them, in order round
		v = FaceVertexIndex (m, s, k);
		for (q=0, jf=NULL ; jointof[v] >= 0 && q<jointcount[v] ; q++)
		{
			if (jointfaces[jointof[v] + q].face != f)
				continue;
			jf = &jointfaces[jointof[v] + q];
			c = &corners[jf->corner];
			for (j=jf->from ; count < MAX_OUTLINE ; j+=jf->to < jf->from ? -1 : 1)
			{
				p = c->point + ((jf->end ? c->samples - 1 : 0) * WORN_POINTS + j) * 3;
				outline[count] = AddVertex (&mb, s, p, n, 0);
				uv[count][0] = DotProduct (p, u);
				uv[count][1] = DotProduct (p, w);
				count++;
				if (j == jf->to)
					break;
			}
		}
		if (!jf && count < MAX_OUTLINE)
		{
			p = FaceVertex (m, s, k);
			outline[count] = AddVertex (&mb, s, p, n, 0);
			uv[count][0] = DotProduct (p, u);
			uv[count][1] = DotProduct (p, w);
			count++;
		}
		e = m->surfedges[s->firstedge + k];
		if (cornerof[abs (e)] < 0)
			continue;
		c = &corners[cornerof[abs (e)]];
		kk = c->a == f ? 0 : WORN_POINTS - 1;		// the rounding's edge on this face
		// the corner runs v0 to v1 the way the face winds when e is forward
		for (j=1 ; j<c->samples-1 && count < MAX_OUTLINE ; j++)
		{
			jj = e >= 0 ? j : c->samples - 1 - j;
			p = c->point + (jj*WORN_POINTS + kk) * 3;
			outline[count] = AddVertex (&mb, s, p, n, 0);
			uv[count][0] = DotProduct (p, u);
			uv[count][1] = DotProduct (p, w);
			count++;
		}
	}
	if (count >= MAX_OUTLINE || !Triangulate (&mb, outline, uv, count, n, winding)
		|| (allowwearonly && !FaceFitsSolid (m, &mb)))
	{
		free (mb.verts);
		free (mb.tris);
		return NULL;
	}

	recessed = joints && RecessSurface (&mb, m, s, joints, outline, count, n, winding, budget);
	if (!recessed && !allowwearonly)
	{
		free (mb.verts);
		free (mb.tris);
		return NULL;
	}

	// its half of each rounding, rows of points across it
	firstrounding = mb.numtris;
	for (k=0 ; k<s->numedges ; k++)
	{
		e = abs (m->surfedges[s->firstedge + k]);
		if (cornerof[e] < 0)
			continue;
		c = &corners[cornerof[e]];
		first = c->a == f ? 0 : WORN_ARC;
		last = first + WORN_ARC;
		base = mb.numverts;
		for (j=0 ; j<c->samples ; j++)
			for (kk=first ; kk<=last ; kk++)
				AddVertex (&mb, s, c->point + (j*WORN_POINTS + kk) * 3, c->normal + (j*WORN_POINTS + kk) * 3,
					c->wear[j*WORN_POINTS + kk]);
		step = WORN_ARC + 1;
		for (j=0 ; j<c->samples-1 ; j++)
			for (kk=0 ; kk<WORN_ARC ; kk++)
			{
				row0 = base + j*step + kk;
				row1 = base + (j+1)*step + kk;
				p = c->normal + (j*WORN_POINTS + first + kk) * 3;
				AddTriangle (&mb, row0, row0 + 1, row1 + 1, p, winding);
				AddTriangle (&mb, row0, row1 + 1, row1, p, winding);
			}
	}
	// and its share of each cap at its points: found by the corner it takes
	// its place from there, as two solids touching at a point have a cap each
	for (k=0 ; k<s->numedges ; k++)
	{
		jf = JointFace (m, s, f, k);
		if (jf && corners[jf->corner].cap[jf->end] >= 0)
			CapTriangles (&mb, m, f, &caps[corners[jf->corner].cap[jf->end]], winding);
	}

	mesh = malloc (sizeof(*mesh));
	if (!mesh)
		Sys_Error ("FaceMesh: out of memory");
	mesh->numverts = mb.numverts;
	mesh->numtris = mb.numtris;
	mesh->verts = mb.verts;
	mesh->tris = mb.tris;
	mesh->firstrounding = firstrounding;
	mesh->recessed = recessed;
	mesh->drawnframe = -1;

	// the faces across its corners, which owe their halves when it's drawn
	// and they aren't
	mesh->numpartners = 0;
	mesh->partners = malloc ((s->numedges + 1) * sizeof(*mesh->partners));
	if (!mesh->partners)
		Sys_Error ("FaceMesh: out of memory");
	for (k=0 ; k<s->numedges ; k++)
	{
		e = abs (m->surfedges[s->firstedge + k]);
		if (cornerof[e] >= 0)
			mesh->partners[mesh->numpartners++] = m->surfaces + (corners[cornerof[e]].a == f ? corners[cornerof[e]].b : corners[cornerof[e]].a);
	}
	return mesh;
}

static void FreeFaceMesh (wornmesh_t *mesh)
{
	if (!mesh)
		return;
	free (mesh->verts);
	free (mesh->tris);
	free (mesh->partners);
	free (mesh);
}

int		r_worngen;		// counts the meshes made or let go, for what's kept of them (gl_texel.c)

static void FreeWorn (void)
{
	int		i;

	r_worngen++;
	for (i=0 ; i<numcorners ; i++)
	{
		free (corners[i].point);
		free (corners[i].normal);
		free (corners[i].wear);
		free (corners[i].chips);
	}
	free (corners);
	corners = NULL;
	numcorners = 0;
	free (cornerof);
	cornerof = NULL;
	free (caps);
	caps = NULL;
	numcaps = 0;
	free (jointfaces);
	jointfaces = NULL;
	numjointfaces = maxjointfaces = 0;
	free (jointof);
	free (jointcount);
	free (jointsurf);
	jointof = jointcount = NULL;
	jointsurf = NULL;
	for (i=0 ; i<nummeshes ; i++)
		FreeFaceMesh (meshes[i]);
	free (meshes);
	meshes = NULL;
	nummeshes = 0;
	if (wornbuffers[0])
		qglDeleteBuffers (2, wornbuffers);
	wornbuffers[0] = wornbuffers[1] = 0;
	wornworld = 0;
}

/*
================
SendWorn

Every mesh into one buffer of points and one of triangles, on the GPU,
after the world buffer's own (its polygons, laid out the same), so the
world pass draws both from one buffer
================
*/
static void SendWorn (void)
{
	int		i, j, verts = 0, indices = 0, worldverts, worldindices, world;
	float	*v, *wv;
	GLuint	*t, *wt;

	r_worngen++;
	for (i=0 ; i<nummeshes ; i++)
		if (meshes[i])
		{
			verts += meshes[i]->numverts;
			indices += meshes[i]->numtris * 3;
		}
	if (!indices)
		return;
	world = R_WorldPoints (&wv, &worldverts, &wt, &worldindices);
	if (!world)
		worldverts = worldindices = 0;
	v = malloc ((worldverts + verts) * WORN_VERTEX * sizeof(float));
	t = malloc ((worldindices + indices) * sizeof(GLuint));
	if (!v || !t)
		Sys_Error ("SendWorn: out of memory");
	if (worldindices)
	{
		memcpy (v, wv, worldverts * WORN_VERTEX * sizeof(float));
		memcpy (t, wt, worldindices * sizeof(GLuint));
	}
	verts = worldverts;
	indices = worldindices;
	for (i=0 ; i<nummeshes ; i++)
	{
		if (!meshes[i])
			continue;
		memcpy (v + verts * WORN_VERTEX, meshes[i]->verts, meshes[i]->numverts * WORN_VERTEX * sizeof(float));
		meshes[i]->firstindex = indices;
		for (j=0 ; j<meshes[i]->numtris*3 ; j++)
			t[indices++] = verts + meshes[i]->tris[j];
		verts += meshes[i]->numverts;
	}
	qglGenBuffers (2, wornbuffers);
	qglBindBuffer (GL_ARRAY_BUFFER, wornbuffers[0]);
	qglBufferData (GL_ARRAY_BUFFER, verts * WORN_VERTEX * sizeof(float), v, GL_STATIC_DRAW);
	qglBindBuffer (GL_ARRAY_BUFFER, 0);
	qglBindBuffer (GL_ELEMENT_ARRAY_BUFFER, wornbuffers[1]);
	qglBufferData (GL_ELEMENT_ARRAY_BUFFER, indices * sizeof(GLuint), t, GL_STATIC_DRAW);
	qglBindBuffer (GL_ELEMENT_ARRAY_BUFFER, 0);
	free (v);
	free (t);
	wornworld = world;
}

/*
================
R_WornBegin

Meshes about to be drawn: their buffers and where in each point to find
what, once for all of them.  Shaded, for the world shader: texture and
lightmap places with the wear, and normals; else, for shadow casters, the
points alone.  The buffer begins with the world's polygons (SendWorn),
and with no worn corners the world buffer is bound for the world shader:
true where the world's polygons can be drawn from what's bound.  Polygons
drawn as they always were in between are unaffected.
================
*/
static qboolean	wornshaded, wornbegun;

qboolean R_WornBegin (qboolean shaded)
{
	int			stride = WORN_VERTEX * sizeof(float);
	qboolean	world;

	if (wornbuffers[0])
	{
		qglBindBuffer (GL_ARRAY_BUFFER, wornbuffers[0]);
		qglBindBuffer (GL_ELEMENT_ARRAY_BUFFER, wornbuffers[1]);
		world = wornworld && wornworld == R_WorldBufferGen ();
	}
	else if (shaded && R_BindWorldBuffer ())
		world = true;		// no worn corners: the world's polygons alone
	else
		return false;
	wornbegun = true;
	wornshaded = shaded;
	glEnableClientState (GL_VERTEX_ARRAY);
	glVertexPointer (3, GL_FLOAT, stride, (void *)0);
	if (shaded)
	{
		glEnableClientState (GL_NORMAL_ARRAY);
		glNormalPointer (GL_FLOAT, stride, (void *)(8 * sizeof(float)));
		qglClientActiveTexture (GL_TEXTURE0);
		glEnableClientState (GL_TEXTURE_COORD_ARRAY);
		glTexCoordPointer (2, GL_FLOAT, stride, (void *)(3 * sizeof(float)));
		qglClientActiveTexture (GL_TEXTURE1);
		glEnableClientState (GL_TEXTURE_COORD_ARRAY);
		glTexCoordPointer (3, GL_FLOAT, stride, (void *)(5 * sizeof(float)));		// and the wear
		qglClientActiveTexture (GL_TEXTURE0);
	}
	return world;
}

void R_WornEnd (void)
{
	if (!wornbegun)
		return;
	wornbegun = false;
	if (wornshaded)
	{
		qglClientActiveTexture (GL_TEXTURE1);
		glDisableClientState (GL_TEXTURE_COORD_ARRAY);
		qglClientActiveTexture (GL_TEXTURE0);
		glDisableClientState (GL_TEXTURE_COORD_ARRAY);
		glDisableClientState (GL_NORMAL_ARRAY);
	}
	glDisableClientState (GL_VERTEX_ARRAY);
	qglBindBuffer (GL_ARRAY_BUFFER, 0);
	qglBindBuffer (GL_ELEMENT_ARRAY_BUFFER, 0);
}

/*
================
R_DrawWornMesh

The mesh a world surface draws in place of its polygon, between
R_WornBegin and R_WornEnd; or only its halves of its roundings and its
shares of caps (roundings)
================
*/
/*
================
R_WornRange

Where a surface's mesh lies in the buffer R_WornBegin binds, so that many
can go in one call: its first index and how many; false where there's
nothing of it to draw.  Roundings: only its halves of its roundings and
its shares of caps
================
*/
qboolean R_WornRange (msurface_t *s, qboolean roundings, int *first, int *count)
{
	wornmesh_t	*w = s->worn;
	int			from = roundings ? w->firstrounding : 0;

	if (!wornbuffers[0] || w->numtris <= from)
		return false;
	*first = w->firstindex + from * 3;
	*count = (w->numtris - from) * 3;
	return true;
}

void R_DrawWornMesh (msurface_t *s, qboolean roundings)
{
	wornmesh_t	*w = s->worn;
	int			first = roundings ? w->firstrounding : 0;

	if (!wornbegun || w->numtris <= first)
		return;
	glDrawElements (GL_TRIANGLES, (w->numtris - first) * 3, GL_UNSIGNED_INT,
		(void *)((w->firstindex + first * 3) * sizeof(GLuint)));
}

/*
================
R_WornCheck_f

Whether the world's triangles close up, worn corners and all: each edge of
each face's triangles (its mesh's, or its polygon's) taken with the edges
it's split into where other faces' points lie along it, every piece should
be used an even number of times.  What's left is open; a few maps have an
opening or two of their own.  And whether any of them stands out of the
solid, as a fin or a flap would.  "r_worncheck list" lists them
================
*/
typedef struct
{
	float	a[3], b[3];		// its ends, the lesser first
} checkedge_t;

static int CheckEdgeCompare (const void *x, const void *y)
{
	return memcmp (x, y, sizeof(checkedge_t));
}

static void CheckEdge (checkedge_t *e, float *a, float *b)
{
	if (memcmp (a, b, 3 * sizeof(float)) > 0)
	{
		float	*x = a;

		a = b;
		b = x;
	}
	memcpy (e->a, a, sizeof(e->a));
	memcpy (e->b, b, sizeof(e->b));
}

// the edges used an odd number of times, sorted, to the front; how many
static int OddEdges (checkedge_t *e, int count)
{
	int		i, j, odd = 0;

	qsort (e, count, sizeof(checkedge_t), CheckEdgeCompare);
	for (i=0 ; i<count ; i=j)
	{
		for (j=i+1 ; j<count && !memcmp (e + i, e + j, sizeof(checkedge_t)) ; j++)
			;
		if ((j - i) & 1)
			e[odd++] = e[i];
	}
	return odd;
}

#define MAX_CHECKCUTS 512

typedef struct
{
	float *point;
	float key;
} checkpoint_t;

static int CheckPointCompare (const void *a, const void *b)
{
	float x = ((const checkpoint_t *)a)->key, y = ((const checkpoint_t *)b)->key;

	return x < y ? -1 : x > y;
}

static int FirstCheckPoint (const checkpoint_t *points, int count, float low)
{
	int first = 0, middle;

	while (first < count)
	{
		middle = first + (count - first) / 2;
		if (points[middle].key < low)
			first = middle + 1;
		else
			count = middle;
	}
	return first;
}

static qboolean CheckPointNear (vec3_t a, vec3_t b)
{
	vec3_t d;

	VectorSubtract (a, b, d);
	return DotProduct (d, d) <= 1e-6f;
}

// Tiny roundoff in the perpendicular direction at a shared, split edge
// does not leave a visible opening. Compare both ends before pairing it.
static int PairNearCheckEdges (checkedge_t *edges, int count)
{
	int i, j;
	byte *used;
	int open = 0;

	used = calloc (max (1, count), 1);
	if (!used)
		Sys_Error ("PairNearCheckEdges: out of memory");
	for (i=0 ; i<count ; i++)
	{
		if (used[i] || CheckPointNear (edges[i].a, edges[i].b))
			continue;
		for (j=i+1 ; j<count ; j++)
			if (!used[j] && ((CheckPointNear (edges[i].a, edges[j].a) && CheckPointNear (edges[i].b, edges[j].b))
				|| (CheckPointNear (edges[i].a, edges[j].b) && CheckPointNear (edges[i].b, edges[j].a))))
				break;
		if (j < count)
			used[j] = 1;
		else
			edges[open++] = edges[i];
	}
	free (used);
	return open;
}

static void R_WornCheck_f (void)
{
	model_t			*m = cl.worldmodel;
	msurface_t		*s;
	wornmesh_t		*w;
	checkedge_t		*e, *pieces;
	checkpoint_t	*points[3];
	int				count, odd, numpieces, maxpieces, i, j, k, t, cuts, list, axis;
	float			*p[3], *from, *to, *cutat[MAX_CHECKCUTS], along[MAX_CHECKCUTS], f, len, total, low, high, epsilon;
	vec3_t			ab, ap, off, mid, nrm, n;

	if (!m)
		return;
	list = Cmd_Argc () > 1 && !Q_strcmp (Cmd_Argv (1), "list");
	for (i=0, count=0, s=m->surfaces ; i<m->numsurfaces ; i++, s++)
		count += s->worn ? s->worn->numtris * 3 : max (s->numedges - 2, 0) * 3;
	e = malloc (max (count, 1) * sizeof(checkedge_t));
	if (!e)
		Sys_Error ("R_WornCheck_f: out of memory");
	for (i=0, count=0, s=m->surfaces ; i<m->numsurfaces ; i++, s++)
	{
		w = s->worn;
		for (t=0 ; t<(w ? w->numtris : s->numedges - 2) ; t++)
		{
			for (k=0 ; k<3 ; k++)
				p[k] = w ? w->verts + w->tris[t*3+k] * WORN_VERTEX : FaceVertex (m, s, k ? t + k : 0);
			for (k=0 ; k<3 ; k++)
				CheckEdge (e + count++, p[k], p[(k + 1) % 3]);
		}
	}
	odd = OddEdges (e, count);

	// Search endpoints only over each edge's range on its longest axis.
	for (axis=0 ; axis<3 ; axis++)
	{
		points[axis] = malloc (max (1, 2*odd) * sizeof(checkpoint_t));
		if (!points[axis])
			Sys_Error ("R_WornCheck_f: out of memory");
		for (i=0 ; i<2*odd ; i++)
		{
			to = i & 1 ? e[i/2].b : e[i/2].a;
			points[axis][i].point = to;
			points[axis][i].key = to[axis];
		}
		qsort (points[axis], 2*odd, sizeof(checkpoint_t), CheckPointCompare);
	}
	maxpieces = odd * 4 + 64;
	pieces = malloc (maxpieces * sizeof(checkedge_t));
	if (!pieces)
		Sys_Error ("R_WornCheck_f: out of memory");
	for (i=0, numpieces=0 ; i<odd ; i++)
	{
		VectorSubtract (e[i].b, e[i].a, ab);
		len = DotProduct (ab, ab);
		epsilon = len > 0 ? 0.001f / sqrtf (len) : 1;
		for (axis=0, k=1 ; k<3 ; k++)
			if (fabsf (ab[k]) > fabsf (ab[axis]))
				axis = k;
		low = min (e[i].a[axis], e[i].b[axis]) - 0.01f;
		high = max (e[i].a[axis], e[i].b[axis]) + 0.01f;
		for (j=FirstCheckPoint (points[axis], 2*odd, low), cuts=0 ;
			j<2*odd && points[axis][j].key <= high && cuts<MAX_CHECKCUTS && len>0 ; j++)
		{
			to = points[axis][j].point;
			VectorSubtract (to, e[i].a, ap);
			f = DotProduct (ap, ab) / len;
			VectorMA (ap, -f, ab, off);
			if (f <= epsilon || f >= 1 - epsilon || DotProduct (off, off) > 1e-6f)
				continue;
			for (k=cuts ; k>0 && along[k-1] > f ; k--)
			{
				along[k] = along[k-1];
				cutat[k] = cutat[k-1];
			}
			if (k > 0 && along[k-1] == f)
			{
				// the same point twice: undo
				for ( ; k<cuts ; k++)
				{
					along[k] = along[k+1];
					cutat[k] = cutat[k+1];
				}
				continue;
			}
			along[k] = f;
			cutat[k] = to;
			cuts++;
		}
		for (k=0, from=e[i].a ; k<=cuts ; k++)
		{
			to = k < cuts ? cutat[k] : e[i].b;
			if (numpieces == maxpieces)
			{
				maxpieces *= 2;
				pieces = realloc (pieces, maxpieces * sizeof(checkedge_t));
				if (!pieces)
					Sys_Error ("R_WornCheck_f: out of memory");
			}
			CheckEdge (pieces + numpieces++, from, to);
			from = to;
		}
	}
	odd = PairNearCheckEdges (pieces, OddEdges (pieces, numpieces));
	for (i=0, total=0 ; i<odd ; i++)
	{
		VectorSubtract (pieces[i].b, pieces[i].a, ab);
		total += Length (ab);
		if (list && i < 100)
			Con_Printf ("%.2f %.2f %.2f to %.2f %.2f %.2f\n", pieces[i].a[0], pieces[i].a[1], pieces[i].a[2],
				pieces[i].b[0], pieces[i].b[1], pieces[i].b[2]);
	}
	Con_Printf ("The world's triangles: %i edges, %i open, %.1f units long\n", count, odd, total);
	free (e);
	free (pieces);
	for (axis=0 ; axis<3 ; axis++)
		free (points[axis]);

	// and none stands out of the solid: just behind each triangle of the
	// world's own faces lies the solid it was cut from (in front of one cut
	// in, the map still has solid, so only behind is looked at).  Only just
	// behind: some of id's ledges thin to an edge, and a sliver along one
	// would find the air under it
	for (i=0, count=0, total=0, s=m->surfaces + m->firstmodelsurface ; i<m->nummodelsurfaces ; i++, s++)
	{
		if (s->flags & (SURF_DRAWSKY | SURF_DRAWTURB | SURF_DRAWGLASS))
			continue;
		w = s->worn;
		FaceNormal (s, n, &f);
		for (t=0 ; t<(w ? w->numtris : s->numedges - 2) ; t++)
		{
			VectorClear (mid);
			VectorClear (nrm);
			for (k=0 ; k<3 ; k++)
			{
				p[k] = w ? w->verts + w->tris[t*3+k] * WORN_VERTEX : FaceVertex (m, s, k ? t + k : 0);
				VectorMA (mid, 1.0f / 3, p[k], mid);
				VectorAdd (nrm, (w ? p[k] + 8 : n), nrm);
			}
			VectorSubtract (p[1], p[0], ab);
			VectorSubtract (p[2], p[0], ap);
			CrossProduct (ab, ap, off);
			f = 0.5f * Length (off);
			if (f < 0.01f)
				continue;		// a point or a line
			VectorNormalize (nrm);
			VectorMA (mid, -0.01f, nrm, off);
			j = Mod_PointInLeaf (off, m)->contents;
			if (j == CONTENTS_SOLID || j == CONTENTS_SKY)
				continue;
			total += f;
			if (list && count < 100)
				Con_Printf ("out of the solid: %.2f %.2f %.2f\n", mid[0], mid[1], mid[2]);
			count++;
		}
	}
	Con_Printf ("%i triangles out of the solid, %.1f square units\n", count, total);
}

/*
================
BuildWorn

Each edge two faces of one brush model share whole, where the corner
between them stands out (neither face's middle in front of the other's
plane, not flat and not a blade), is rounded, if both faces have room;
then each face with a rounded corner gets its mesh.  A face whose outline
can't be cut gives up its corners, and the faces across from them are
made again without.
================
*/
static void BuildWorn (qboolean newmap)
{
	model_t		*m = cl.worldmodel;
	msurface_t	*s, *sa, *sb;
	family_t	family;
	texturejoints_t *grooves;
	groovebudget_t groovebudget;
	wornmesh_t *recessed;
	int			*first, *second, *owner, *pairs, i, j, k, e, a, b, pass, failed, meshed, two, joints, v;
	vec3_t		na, nb, ca, cb, d;
	float		da, db, cosine, *scales;
	byte		*refused, *refusedjoint;

	// the old map's meshes were its surfaces'; this one's are let go
	if (!newmap && m)
		for (i=0 ; i<nummeshes && i<m->numsurfaces ; i++)
			m->surfaces[i].worn = NULL;
	FreeWorn ();
	builtworn = ENHANCED (r_wornedges);
	builtrock = bound (0, ENHANCED (r_rockrelief), 2);
	builtgrooves = ENHANCED (r_reliefjoints) > 0;
	if (!m || !m->numedges || (builtworn <= 0 && !builtgrooves && !builtrock))
		return;

	first = malloc (m->numedges * sizeof(int));
	second = malloc (m->numedges * sizeof(int));
	owner = malloc (m->numsurfaces * sizeof(int));
	refused = calloc (m->numedges, 1);
	scales = malloc (m->numedges * sizeof(float));
	cornerof = malloc (m->numedges * sizeof(int));
	corners = calloc (m->numedges, sizeof(corner_t));
	caps = malloc (m->numedges * sizeof(cap_t));		// three corners' ends at least each
	meshes = calloc (m->numsurfaces, sizeof(wornmesh_t *));
	jointof = malloc (m->numvertexes * sizeof(int));
	jointcount = malloc (m->numvertexes * sizeof(int));
	jointsurf = malloc (m->numsurfaces);
	refusedjoint = calloc (m->numvertexes, 1);
	if (!first || !second || !owner || !refused || !scales || !cornerof || !corners || !meshes || !caps
		|| !jointof || !jointcount || !jointsurf || !refusedjoint)
		Sys_Error ("BuildWorn: out of memory");
	nummeshes = m->numsurfaces;

	// which brush model each face is of: corners are only worn within one
	for (i=0 ; i<m->numsurfaces ; i++)
		owner[i] = -1;
	for (i=m->firstmodelsurface ; i<m->firstmodelsurface + m->nummodelsurfaces ; i++)
		owner[i] = 0;
	for (j=1 ; j<m->numsubmodels ; j++)
		for (i=0 ; i<m->submodels[j].numfaces ; i++)
			if (m->submodels[j].firstface + i < m->numsurfaces)
				owner[m->submodels[j].firstface + i] = j;

	for (i=0 ; i<m->numedges ; i++)
	{
		first[i] = second[i] = -1;
		scales[i] = 1;
	}
	for (i=0, s=m->surfaces ; i<m->numsurfaces ; i++, s++)
		for (k=0 ; k<s->numedges ; k++)
		{
			e = abs (m->surfedges[s->firstedge + k]);
			if (s->flags & (SURF_DRAWSKY | SURF_DRAWTURB | SURF_DRAWGLASS | SURF_UNDERWATER))
				second[e] = -2;		// a face that keeps its polygon: leave it
			else if (first[e] < 0)
				first[e] = i;
			else if (second[e] == -1)
				second[e] = i;
			else
				second[e] = -2;		// three or more: leave it
		}

	// faces along each edge's two points, whichever edge they were given:
	// where more than two meet along a line, each pair given an edge of
	// their own is a corner of its own (two solids touching along it, each
	// rounded apart from the other); but a face alone on its edge there, or
	// one keeping its polygon, would be cut into by both: it's left sharp
	pairs = malloc (m->numedges * 3 * sizeof(int));
	if (!pairs)
		Sys_Error ("BuildWorn: out of memory");
	for (i=0 ; i<m->numedges ; i++)
	{
		pairs[i*3] = min (m->edges[i].v[0], m->edges[i].v[1]);
		pairs[i*3+1] = max (m->edges[i].v[0], m->edges[i].v[1]);
		pairs[i*3+2] = i;
	}
	qsort (pairs, m->numedges, 3 * sizeof(int), PairCompare);
	for (i=0 ; i<m->numedges ; i=j)
	{
		for (j=i, k=0, two=0 ; j<m->numedges && pairs[j*3] == pairs[i*3] && pairs[j*3+1] == pairs[i*3+1] ; j++)
		{
			e = pairs[j*3+2];
			k += (first[e] >= 0) + (second[e] >= 0) + 2 * (second[e] == -2);
			two += first[e] >= 0 && second[e] >= 0;
		}
		if (k > 2 && two * 2 < k)
			for (j=i ; j<m->numedges && pairs[j*3] == pairs[i*3] && pairs[j*3+1] == pairs[i*3+1] ; j++)
				second[pairs[j*3+2]] = -2;
	}
	free (pairs);

	FacesAbout (m);
	for (pass=0 ; ; pass++)
	{
		// Refusals apply to both faces on the next pass. If repair keeps
		// spreading, keep the BSP outlines for this map.
		if (pass == 16)
		{
			memset (refused, 1, m->numedges);
			Con_DPrintf ("Worn edges: using the original outlines after repeated mesh repairs\n");
		}
		numchips = 0;
		for (i=0 ; i<numcorners ; i++)
		{
			free (corners[i].point);
			free (corners[i].normal);
			free (corners[i].wear);
			free (corners[i].chips);
		}
		numcorners = 0;
		for (i=0 ; i<m->numedges ; i++)
			cornerof[i] = -1;

		for (i=0 ; i<m->numedges ; i++)
		{
			a = first[i];
			b = second[i];
			if (builtworn <= 0 || a < 0 || b < 0 || owner[a] || owner[b] || refused[i])
				continue;
			sa = m->surfaces + a;
			sb = m->surfaces + b;
			family = WearFamily (sa->texinfo->texture);
			if (family == FAMILY_NONE || family != WearFamily (sb->texinfo->texture))
				continue;
			FaceNormal (sa, na, &da);
			FaceNormal (sb, nb, &db);
			cosine = DotProduct (na, nb);
			if (cosine > 0.985f || cosine < -0.9f)
				continue;		// flat, or a blade
			FaceCentre (m, sa, ca);
			FaceCentre (m, sb, cb);
			if (DotProduct (cb, na) - da > -0.25f || DotProduct (ca, nb) - db > -0.25f)
				continue;		// an inside corner
			VectorSubtract (m->vertexes[m->edges[i].v[1]].position, m->vertexes[m->edges[i].v[0]].position, d);
			if (Length (d) < 8)
				continue;
			AddCorner (m, i, a, b, family, scales[i]);
		}

		// how they end where they meet, then every corner's points
		FindJoints (m, owner, refusedjoint);
		JointWidths ();
		for (i=0 ; i<numcorners ; i++)
			CornerPoints (&corners[i]);
		JoinRows ();
		if (JointsFit (m, refusedjoint))
			continue;		// made again, those ending as before

		// A thin ledge can have room on both faces yet no solid behind
		// part of the bevel. Retry it at a narrower width.
		for (i=0, failed=0 ; i<numcorners ; i++)
			if (!CornerFits (m, &corners[i]))
			{
				e = corners[i].edge;
				scales[e] *= 0.6f;
				if (scales[e] < 0.2f)
					refused[e] = 1;
				failed++;
			}
		if (failed)
			continue;

		// the meshes; a face that can't be cut refuses its corners, and all
		// are made again
		failed = 0;
		for (i=0 ; i<m->numsurfaces ; i++)
		{
			FreeFaceMesh (meshes[i]);
			meshes[i] = NULL;
			m->surfaces[i].worn = NULL;
		}
		for (i=0, s=m->surfaces ; i<m->numsurfaces ; i++, s++)
		{
			for (k=0 ; k<s->numedges ; k++)
				if (cornerof[abs (m->surfedges[s->firstedge + k])] >= 0)
					break;
			if (k == s->numedges && !jointsurf[i])
				continue;
			meshes[i] = FaceMesh (m, i, NULL, true, NULL);
			if (meshes[i])
				continue;
			// the points where its corners meet others end them as before;
			// failing that, its corners are given up
			for (k=0, j=0 ; k<s->numedges ; k++)
				if (JointFace (m, s, i, k))
				{
					refusedjoint[FaceVertexIndex (m, s, k)] = 1;
					j++;
				}
			for (k=0 ; !j && k<s->numedges ; k++)
				refused[abs (m->surfedges[s->firstedge + k])] = 1;
			failed++;
		}
		if (!failed)
			break;
	}

	// Fit the grooves after the shared outlines have settled.
	// Cap cliffs and plates independently. Walls get all unused space.
	groovebudget.limited = 0;
	int remaining = MAX_GROOVE_MAP_TRIS;
	for (pass=RELIEF_CLIFF ; pass<=RELIEF_WALL ; pass++)
	{
		if (pass == RELIEF_CLIFF ? !builtrock : !builtgrooves)
			continue;
		int share = pass == RELIEF_WALL ? remaining : MAX_GROOVE_MAP_TRIS / 4;
		groovebudget.remaining = share;
		for (i=0, s=m->surfaces ; i<m->numsurfaces ; i++, s++)
		{
			grooves = owner[i] ? NULL : SurfaceJoints (s, pass);
			if (!grooves)
				continue;
			if (!groovebudget.remaining)
			{
				groovebudget.limited++;
				continue;
			}
			recessed = FaceMesh (m, i, grooves, false, &groovebudget);
			if (recessed)
			{
				FreeFaceMesh (meshes[i]);
				meshes[i] = recessed;
			}
		}
		remaining -= share - groovebudget.remaining;
		if (pass != RELIEF_WALL && groovebudget.remaining < share)
			Con_DPrintf ("%s relief: %i added triangles\n", pass == RELIEF_CLIFF ? "Rock" : "Floor",
				share - groovebudget.remaining);
	}

	meshed = 0;
	for (i=0 ; i<m->numsurfaces ; i++)
		if (meshes[i])
		{
			m->surfaces[i].worn = meshes[i];
			meshed++;
		}
	SendWorn ();
	for (v=0, joints=0 ; v<m->numvertexes ; v++)
		for (i=0 ; jointof[v] >= 0 && i<jointcount[v] ; i++)
			if (corners[jointfaces[jointof[v] + i].corner].cap[jointfaces[jointof[v] + i].end] < 0)
			{
				joints++;
				break;
			}
	for (i=0, k=0 ; i<m->numsurfaces ; i++)
		k += meshes[i] && meshes[i]->recessed;
	Con_DPrintf ("Worn edges: %i corners, %i chips or nicks, %i caps, %i points where they run on, %i faces, %i recessed walls\n",
		numcorners, numchips, numcaps, joints, meshed, k);
	if (builtgrooves || builtrock)
		Con_DPrintf ("Wall recesses: %i added triangles, %i candidates skipped at the geometry limit\n",
			MAX_GROOVE_MAP_TRIS - remaining, groovebudget.limited);
	FreeFacesAbout ();
	free (refusedjoint);

	free (first);
	free (second);
	free (owner);
	free (refused);
	free (scales);
}



/*
================
R_WornFrame

The corners made again when how worn they are changes (or enhancements
go off or on)
================
*/
static void R_WornFrame (qboolean changed)
{
	if (cl.worldmodel && ((changed && (builtgrooves || builtrock))
		|| bound (0, ENHANCED (r_rockrelief), 2) != builtrock
		|| ENHANCED (r_wornedges) != builtworn || (ENHANCED (r_reliefjoints) > 0) != builtgrooves))
	{
		BuildWorn (false);
		R_ShadowNewMap ();
	}
}

/*
================
MakeReliefs

Every brush model's textures, the world's and the instanced ones
================
*/
static void MakeReliefs (void)
{
	model_t	*m;
	int		i, j;

	for (i=0 ; i<numtexturejoints ; i++)
	{
		free (texturejoints[i].depth);
		free (texturejoints[i].joints);
		free (texturejoints[i].cuts[0]);
		free (texturejoints[i].cuts[1]);
	}
	numtexturejoints = 0;
	if (numreliefs)
		glDeleteTextures (numreliefs, reliefs);
	numreliefs = 0;
	memset (jointed, 0, sizeof(jointed));
	builtround = r_reliefround.value;
	for (j=1 ; j<MAX_MODELS ; j++)
	{
		m = cl.model_precache[j];
		if (!m)
			break;
		if (m->type != mod_brush || m->name[0] == '*')
			continue;		// submodels share the world's textures
		for (i=0 ; i<m->numtextures ; i++)
			if (m->textures[i])
				MakeRelief (m->textures[i]);
	}
	Con_DPrintf ("Relief: %i textures; joints in %i of stone, %i of metal, %i of wood\n",
		numreliefs, jointed[FAMILY_STONE], jointed[FAMILY_METAL], jointed[FAMILY_WOOD]);
}

// a new map's reliefs and worn corners
void R_ReliefNewMap (void)
{
	MakeReliefs ();
	BuildWorn (true);
}

// each frame: a change of roundness rebuilds them
void R_ReliefFrame (void)
{
	qboolean changed = cl.worldmodel && r_reliefround.value != builtround;
	if (changed)
		MakeReliefs ();
	R_WornFrame (changed);
}

void R_ReliefInit (void)
{
	qglGenBuffers = SDL_GL_GetProcAddress ("glGenBuffers");
	qglBindBuffer = SDL_GL_GetProcAddress ("glBindBuffer");
	qglBufferData = SDL_GL_GetProcAddress ("glBufferData");
	qglDeleteBuffers = SDL_GL_GetProcAddress ("glDeleteBuffers");
	qglClientActiveTexture = SDL_GL_GetProcAddress ("glClientActiveTexture");
	if (!qglGenBuffers || !qglBindBuffer || !qglBufferData || !qglDeleteBuffers || !qglClientActiveTexture)
		Sys_Error ("OpenGL 2.0 is required (missing buffer objects)");
	Cvar_RegisterVariable (&r_relief);
	Cvar_RegisterVariable (&r_reliefjoints);
	Cvar_RegisterVariable (&r_reliefround);
	Cvar_RegisterVariable (&r_rockrelief);
	Cvar_RegisterVariable (&r_wornedges);
	Cmd_AddCommand ("r_worncheck", R_WornCheck_f);
}
