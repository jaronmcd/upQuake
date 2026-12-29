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
// q2_art.c -- Quake II's pictures and models as the engine takes them

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "q2_art.h"

typedef unsigned char byte;

#define	MAX_WIDTH		640			// as id's reader has them
#define	MAX_HEIGHT		480
#define	MAX_VERTS		4096		// what gl_model.c takes, a corner of a triangle each
#define	MAX_TRIS		4096
#define	MAX_FRAMES		512
#define	FRAME_HEADER	40			// scale, translate, name
#define	MAX_SPRITE		32			// pictures

static int Short (const byte *p)
{
	return (short)(p[0] | p[1]<<8);
}

static int Long (const byte *p)
{
	return (int)(p[0] | p[1]<<8 | p[2]<<16 | (unsigned)p[3]<<24);
}

static float Float (const byte *p)
{
	union {int i; float f;} u;

	u.i = Long (p);
	return u.f;
}

unsigned char *Q2Art_Picture (const void *pcx, int length, int *width, int *height)
{
	const byte	*in = pcx, *end = in + length;
	byte		*out;
	int			w, h, line, x, y, run, value;

	if (length < 129 || in[0] != 10 || in[1] != 5 || in[2] != 1 || in[3] != 8 || in[65] != 1)
		return NULL;
	w = Short (in + 8) - Short (in + 4) + 1;
	h = Short (in + 10) - Short (in + 6) + 1;
	line = Short (in + 66);
	if (w < 1 || w > MAX_WIDTH || h < 1 || h > MAX_HEIGHT || line < w)
		return NULL;
	out = malloc (w * h);
	if (!out)
		return NULL;
	in += 128;
	for (y=0 ; y<h ; y++)
		for (x=0 ; x<line ; )
		{	// a line can be padded, and a run is taken as ending with it
			if (in >= end)
				goto bad;
			value = *in++;
			run = 1;
			if ((value & 0xc0) == 0xc0)
			{
				run = value & 0x3f;
				if (in >= end)
					goto bad;
				value = *in++;
			}
			for ( ; run && x<line ; run--, x++)
				if (x < w)
					out[y*w + x] = value;
		}
	*width = w;
	*height = h;
	return out;
bad:
	free (out);
	return NULL;
}

typedef struct
{
	const byte	*data, *skins, *st, *tris, *frames;
	int			skinwidth, skinheight, framesize;
	int			numskins, numxyz, numst, numtris, numframes;
} md2_t;

static const byte *Part (const byte *data, int length, int offset, int count, int size)
{
	if (offset < 0 || offset > length || count > (length - offset) / size)
		return NULL;
	return data + offset;
}

static int Open (md2_t *m, const void *file, int length)
{
	const byte	*p = file;

	if (length < 68 || memcmp (p, "IDP2", 4) || Long (p + 4) != 8)
		return 0;
	m->data = p;
	m->skinwidth = Long (p + 8);
	m->skinheight = Long (p + 12);
	m->framesize = Long (p + 16);
	m->numskins = Long (p + 20);
	m->numxyz = Long (p + 24);
	m->numst = Long (p + 28);
	m->numtris = Long (p + 32);
	m->numframes = Long (p + 40);
	if (m->skinwidth < 1 || m->skinheight < 1 || m->numskins < 0 || m->numxyz < 1 || m->numxyz > MAX_VERTS
		|| m->numst < 1 || m->numst > MAX_TRIS*3 || m->numtris < 1 || m->numtris > MAX_TRIS
		|| m->numframes < 1 || m->numframes > MAX_FRAMES || m->framesize < FRAME_HEADER + m->numxyz*4)
		return 0;
	m->skins = Part (p, length, Long (p + 44), m->numskins, Q2ART_SKINNAME);
	m->st = Part (p, length, Long (p + 48), m->numst, 4);
	m->tris = Part (p, length, Long (p + 52), m->numtris, 12);
	m->frames = Part (p, length, Long (p + 56), m->numframes, m->framesize);
	return m->skins && m->st && m->tris && m->frames;
}

int Q2Art_SkinName (const void *md2, int length, char name[Q2ART_SKINNAME])
{
	md2_t	m;

	name[0] = 0;
	if (!Open (&m, md2, length))
		return 0;
	if (m.numskins)
	{
		memcpy (name, m.skins, Q2ART_SKINNAME);
		name[Q2ART_SKINNAME-1] = 0;
	}
	return 1;
}

int Q2Art_SkinNumber (const void *md2, int length, int which, char name[Q2ART_SKINNAME])
{
	md2_t	m;

	name[0] = 0;
	if (!Open (&m, md2, length) || which < 0 || which >= m.numskins)
		return 0;
	memcpy (name, m.skins + which*Q2ART_SKINNAME, Q2ART_SKINNAME);
	name[Q2ART_SKINNAME-1] = 0;
	return 1;
}

static byte *PutLong (byte *p, int value)
{
	p[0] = value;
	p[1] = value >> 8;
	p[2] = value >> 16;
	p[3] = value >> 24;
	return p + 4;
}

static byte *PutFloat (byte *p, float value)
{
	union {int i; float f;} u;

	u.f = value;
	return PutLong (p, u.i);
}

typedef struct {short part, xyz, st;} corner_t;		// a vertex of the .mdl: whose, its place, and its place on the skin

// A frame of a part's: one with fewer than the first stays at its last
static const byte *Frame (const md2_t *m, int frame)
{
	return m->frames + (frame < m->numframes ? frame : m->numframes - 1) * m->framesize;
}

static void *Join (q2part_t *parts, int numparts, int numskins, const float offset[3], int flags, int *outlength)
{
	md2_t	m[Q2ART_PARTS];
	int		left[Q2ART_PARTS];			// where its skin is in the one they share
	corner_t	*corner = NULL;
	int		*index = NULL, *next = NULL, *head = NULL;
	byte	*out = NULL, *p;
	float	mins[3], maxs[3], scale[3], reach, area;
	int		i, j, k, n, numverts, numtris = 0, numframes, tri, size, width = 0, height = 0;

	if (numparts < 1 || numparts > Q2ART_PARTS || numskins < 1 || numskins > Q2ART_SKINS)
		return NULL;
	for (n=0 ; n<numparts ; n++)
	{
		if (!Open (&m[n], parts[n].md2, parts[n].length) || parts[n].width < 1 || parts[n].width > MAX_WIDTH
			|| parts[n].height < 1 || parts[n].height > MAX_HEIGHT)
			return NULL;
		left[n] = width;
		width += parts[n].width;
		if (height < parts[n].height)
			height = parts[n].height;
		numtris += m[n].numtris;
	}
	if (numtris > MAX_TRIS)
		return NULL;
	numframes = m[0].numframes;
	corner = malloc (MAX_VERTS * sizeof(*corner));
	next = malloc (MAX_VERTS * sizeof(*next));
	index = malloc (numtris * 3 * sizeof(*index));
	head = malloc (MAX_VERTS * sizeof(*head));
	if (!corner || !next || !index || !head)
		goto done;

	// Quake's has one place on the skin for each vertex
	numverts = 0;
	for (n=0, tri=0 ; n<numparts ; tri+=m[n].numtris, n++)
	{
		for (i=0 ; i<m[n].numxyz ; i++)
			head[i] = -1;
		for (i=0 ; i<m[n].numtris*3 ; i++)
		{
			const byte	*t = m[n].tris + i/3*12 + i%3*2;
			int			xyz = Short (t), st = Short (t + 6);

			if (xyz < 0 || xyz >= m[n].numxyz || st < 0 || st >= m[n].numst)
				goto done;
			for (j=head[xyz] ; j>=0 && corner[j].st!=st ; j=next[j])
				;
			if (j < 0)
			{
				if (numverts == MAX_VERTS)
					goto done;
				j = numverts++;
				corner[j].part = n;
				corner[j].xyz = xyz;
				corner[j].st = st;
				next[j] = head[xyz];
				head[xyz] = j;
			}
			index[tri*3 + i] = j;
		}
		parts[n].numverts = numverts;
		for (i=0 ; i<n ; i++)
			parts[n].numverts -= parts[i].numverts;
	}

	// and one scale for every frame
	for (k=0 ; k<3 ; k++)
	{
		mins[k] = 1e9;
		maxs[k] = -1e9;
	}
	for (n=0 ; n<numparts ; n++)
		for (i=0 ; i<numframes ; i++)
			for (k=0 ; k<3 ; k++)
			{
				const byte	*f = Frame (&m[n], i);
				float		s = Float (f + k*4), base = Float (f + 12 + k*4);

				if (!(fabsf (s) < 100) || !(fabsf (base) < 10000))		// nor a NaN
					goto done;
				for (j=0 ; j<m[n].numxyz ; j++)
				{
					float	v = base + s * f[FRAME_HEADER + j*4 + k];

					mins[k] = fminf (mins[k], v);
					maxs[k] = fmaxf (maxs[k], v);
				}
			}
	for (k=0, reach=0 ; k<3 ; k++)
	{
		float	far = fmaxf (fabsf (mins[k] + offset[k]), fabsf (maxs[k] + offset[k]));

		scale[k] = (maxs[k] - mins[k]) / 255;
		reach += far * far;
	}

	size = 84 + (4 + width*height)*numskins + numverts*12 + numtris*16 + numframes*(4 + 24 + numverts*4);
	out = p = calloc (1, size);
	if (!out)
		goto done;
	memcpy (p, "IDPO", 4);
	p = PutLong (p + 4, 6);
	for (k=0 ; k<3 ; k++)
		p = PutFloat (p, scale[k]);
	for (k=0 ; k<3 ; k++)
		p = PutFloat (p, mins[k] + offset[k]);
	p = PutFloat (p, sqrtf (reach));
	p += 12;						// where its eyes are: nothing reads it
	p = PutLong (p, numskins);
	p = PutLong (p, width);
	p = PutLong (p, height);
	p = PutLong (p, numverts);
	p = PutLong (p, numtris);
	p = PutLong (p, numframes);
	p = PutLong (p, 0);				// in step with the others of its kind
	p = PutLong (p, flags);

	// the size of its triangles on the average, as modelgen has it
	area = 0;
	for (i=0 ; i<numtris ; i++)
	{
		float	v[3][3], a[3], b[3], c[3];

		for (j=0 ; j<3 ; j++)
		{
			const corner_t	*at = &corner[index[i*3 + j]];
			const byte		*f = m[at->part].frames;

			for (k=0 ; k<3 ; k++)
				v[j][k] = Float (f + 12 + k*4) + Float (f + k*4) * f[FRAME_HEADER + at->xyz*4 + k];
		}
		for (k=0 ; k<3 ; k++)
		{
			a[k] = v[1][k] - v[0][k];
			b[k] = v[2][k] - v[0][k];
		}
		c[0] = a[1]*b[2] - a[2]*b[1];
		c[1] = a[2]*b[0] - a[0]*b[2];
		c[2] = a[0]*b[1] - a[1]*b[0];
		area += sqrtf (c[0]*c[0] + c[1]*c[1] + c[2]*c[2]) / 2;
	}
	p = PutFloat (p, area / numtris);

	for (j=0 ; j<numskins ; j++)
	{
		p = PutLong (p, 0);			// a single skin
		for (n=0 ; n<numparts ; n++)
			for (i=0 ; i<parts[n].height ; i++)
				memcpy (p + i*width + left[n], parts[n].skin + (j*parts[n].height + i)*parts[n].width, parts[n].width);
		p += width*height;
	}
	for (i=0 ; i<numverts ; i++)
	{
		const md2_t	*from = &m[corner[i].part];
		const byte	*st = from->st + corner[i].st*4;

		n = corner[i].part;
		p = PutLong (p, 0);
		p = PutLong (p, left[n] + Short (st) * parts[n].width / from->skinwidth);
		p = PutLong (p, Short (st + 2) * parts[n].height / from->skinheight);
	}
	for (i=0 ; i<numtris ; i++)
	{
		p = PutLong (p, 1);			// none of it on the back of the skin
		for (j=0 ; j<3 ; j++)
			p = PutLong (p, index[i*3 + j]);
	}
	for (i=0 ; i<numframes ; i++)
	{
		byte	*box;

		p = PutLong (p, 0);			// a single frame
		box = p;
		memset (box, 255, 3);
		memcpy (p + 8, Frame (&m[0], i) + 24, 15);
		p += 24;
		for (j=0 ; j<numverts ; j++, p+=4)
		{
			const byte	*f = Frame (&m[corner[j].part], i);
			const byte	*v = f + FRAME_HEADER + corner[j].xyz*4;

			for (k=0 ; k<3 ; k++)
			{
				float	at = Float (f + 12 + k*4) + Float (f + k*4) * v[k];

				n = scale[k] > 0 ? (int)((at - mins[k]) / scale[k] + 0.5f) : 0;
				p[k] = n < 0 ? 0 : n > 255 ? 255 : n;
				if (p[k] < box[k])
					box[k] = p[k];
				if (p[k] > box[4 + k])
					box[4 + k] = p[k];
			}
			p[3] = v[3] < 162 ? v[3] : 0;		// the two games share their table of these
		}
	}
	*outlength = size;
done:
	free (corner);
	free (next);
	free (index);
	free (head);
	return out;
}

void *Q2Art_Join (q2part_t *parts, int numparts, const float offset[3], int flags, int *outlength)
{
	return Join (parts, numparts, 1, offset, flags, outlength);
}

void *Q2Art_Skinned (const void *md2, int length, const unsigned char *skins, int numskins, int width, int height,
	int flags, int *outlength)
{
	static const float	none[3];
	q2part_t	part;

	part.md2 = md2;
	part.length = length;
	part.skin = skins;
	part.width = width;
	part.height = height;
	return Join (&part, 1, numskins, none, flags, outlength);
}

void *Q2Art_Model (const void *md2, int length, const unsigned char *skin, int width, int height,
	const float offset[3], int flags, int *outlength)
{
	q2part_t	part;

	part.md2 = md2;
	part.length = length;
	part.skin = skin;
	part.width = width;
	part.height = height;
	return Q2Art_Join (&part, 1, offset, flags, outlength);
}

/*
id's sprite is a list of pictures, each with its middle counted from its
bottom left corner; Quake's has the pictures in it.
*/
void *Q2Art_Sprite (const void *sp2, int length, unsigned char *(*picture) (const char *name, int *width, int *height),
	int *outlength)
{
	const byte	*in = sp2;
	byte		*pics[MAX_SPRITE], *out = NULL, *p;
	char		name[Q2ART_SKINNAME];
	int			w[MAX_SPRITE], h[MAX_SPRITE];
	int			i, x, y, num, wide = 1, high = 1, size = 36;

	if (length < 12 || memcmp (in, "IDS2", 4) || Long (in + 4) != 2)
		return NULL;
	num = Long (in + 8);
	if (num < 1 || num > MAX_SPRITE || length < 12 + num*80)
		return NULL;
	memset (pics, 0, sizeof(pics));
	for (i=0 ; i<num ; i++)
	{
		memcpy (name, in + 12 + i*80 + 16, sizeof(name));
		name[sizeof(name)-1] = 0;
		pics[i] = picture (name, &w[i], &h[i]);
		if (!pics[i])
			goto done;
		if (w[i] < 1 || w[i] > MAX_WIDTH || h[i] < 1 || h[i] > MAX_HEIGHT)
			goto done;
		wide = w[i] > wide ? w[i] : wide;
		high = h[i] > high ? h[i] : high;
		size += 20 + w[i]*h[i];
	}
	out = p = calloc (1, size);
	if (!out)
		goto done;
	memcpy (p, "IDSP", 4);
	p = PutLong (p + 4, 1);
	p = PutLong (p, 2);				// always faces you
	p = PutFloat (p, sqrtf (wide*wide + high*high) / 2);
	p = PutLong (p, wide);
	p = PutLong (p, high);
	p = PutLong (p, num);
	p = PutLong (p, 0);
	p = PutLong (p, 0);
	for (i=0 ; i<num ; i++)
	{
		x = Long (in + 12 + i*80 + 8);
		y = Long (in + 12 + i*80 + 12);
		if (x < -MAX_WIDTH || x > MAX_WIDTH || y < -MAX_HEIGHT || y > MAX_HEIGHT)
			x = y = 0;
		p = PutLong (p, 0);
		p = PutLong (p, -x);
		p = PutLong (p, h[i] - y);
		p = PutLong (p, w[i]);
		p = PutLong (p, h[i]);
		memcpy (p, pics[i], w[i]*h[i]);
		p += w[i]*h[i];
	}
	*outlength = size;
done:
	for (i=0 ; i<num ; i++)
		free (pics[i]);
	return out;
}
