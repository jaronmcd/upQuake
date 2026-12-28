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
#define	MAX_FRAMES		256
#define	FRAME_HEADER	40			// scale, translate, name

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

void *Q2Art_Model (const void *md2, int length, const unsigned char *skin, int width, int height,
	const float offset[3], int flags, int *outlength)
{
	md2_t	m;
	short	(*corner)[2] = NULL;		// a vertex of the .mdl: its place, and its place on the skin
	int		*index = NULL, *next = NULL, *head = NULL;
	byte	*out = NULL, *p;
	float	mins[3], maxs[3], scale[3], reach, area;
	int		i, j, k, n, numverts, size;

	if (!Open (&m, md2, length) || width < 1 || width > MAX_WIDTH || height < 1 || height > MAX_HEIGHT)
		return NULL;
	corner = malloc (MAX_VERTS * sizeof(*corner));
	next = malloc (MAX_VERTS * sizeof(*next));
	index = malloc (m.numtris * 3 * sizeof(*index));
	head = malloc (m.numxyz * sizeof(*head));
	if (!corner || !next || !index || !head)
		goto done;

	// Quake's has one place on the skin for each vertex
	for (i=0 ; i<m.numxyz ; i++)
		head[i] = -1;
	numverts = 0;
	for (i=0 ; i<m.numtris*3 ; i++)
	{
		const byte	*t = m.tris + i/3*12 + i%3*2;
		int			xyz = Short (t), st = Short (t + 6);

		if (xyz < 0 || xyz >= m.numxyz || st < 0 || st >= m.numst)
			goto done;
		for (j=head[xyz] ; j>=0 && corner[j][1]!=st ; j=next[j])
			;
		if (j < 0)
		{
			if (numverts == MAX_VERTS)
				goto done;
			j = numverts++;
			corner[j][0] = xyz;
			corner[j][1] = st;
			next[j] = head[xyz];
			head[xyz] = j;
		}
		index[i] = j;
	}

	// and one scale for every frame
	for (k=0 ; k<3 ; k++)
	{
		mins[k] = 1e9;
		maxs[k] = -1e9;
	}
	for (i=0 ; i<m.numframes ; i++)
		for (k=0 ; k<3 ; k++)
		{
			const byte	*f = m.frames + i*m.framesize;
			float		s = Float (f + k*4), base = Float (f + 12 + k*4);

			if (!(fabsf (s) < 100) || !(fabsf (base) < 10000))		// nor a NaN
				goto done;
			for (j=0 ; j<m.numxyz ; j++)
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

	size = 84 + 4 + width*height + numverts*12 + m.numtris*16 + m.numframes*(4 + 24 + numverts*4);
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
	p = PutLong (p, 1);
	p = PutLong (p, width);
	p = PutLong (p, height);
	p = PutLong (p, numverts);
	p = PutLong (p, m.numtris);
	p = PutLong (p, m.numframes);
	p = PutLong (p, 0);				// in step with the others of its kind
	p = PutLong (p, flags);

	// the size of its triangles on the average, as modelgen has it
	area = 0;
	for (i=0 ; i<m.numtris ; i++)
	{
		float	v[3][3], a[3], b[3], c[3];

		for (j=0 ; j<3 ; j++)
			for (k=0 ; k<3 ; k++)
				v[j][k] = Float (m.frames + 12 + k*4)
					+ Float (m.frames + k*4) * m.frames[FRAME_HEADER + corner[index[i*3 + j]][0]*4 + k];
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
	p = PutFloat (p, area / m.numtris);

	p = PutLong (p, 0);				// a single skin
	memcpy (p, skin, width*height);
	p += width*height;
	for (i=0 ; i<numverts ; i++)
	{
		const byte	*st = m.st + corner[i][1]*4;

		p = PutLong (p, 0);
		p = PutLong (p, Short (st) * width / m.skinwidth);
		p = PutLong (p, Short (st + 2) * height / m.skinheight);
	}
	for (i=0 ; i<m.numtris ; i++)
	{
		p = PutLong (p, 1);			// none of it on the back of the skin
		for (j=0 ; j<3 ; j++)
			p = PutLong (p, index[i*3 + j]);
	}
	for (i=0 ; i<m.numframes ; i++)
	{
		const byte	*f = m.frames + i*m.framesize;
		byte		*box;

		p = PutLong (p, 0);			// a single frame
		box = p;
		memset (box, 255, 3);
		memcpy (p + 8, f + 24, 15);
		p += 24;
		for (j=0 ; j<numverts ; j++, p+=4)
		{
			const byte	*v = f + FRAME_HEADER + corner[j][0]*4;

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
