// Quake II's pictures and models (q2_art.c): generated ones, no game data.
// Given files of Quake II's, checks those instead.
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../q2_art.h"

typedef unsigned char byte;

static byte	file[4096];
static int	size;

static void L (int v) { file[size++] = v; file[size++] = v>>8; file[size++] = v>>16; file[size++] = v>>24; }
static void S (int v) { file[size++] = v; file[size++] = v>>8; }
static void F (float v) { int i; memcpy (&i, &v, 4); L (i); }
static int GetL (const byte *p) { return (int)(p[0] | p[1]<<8 | p[2]<<16 | (unsigned)p[3]<<24); }
static float GetF (const byte *p) { int i = GetL (p); float f; memcpy (&f, &i, 4); return f; }

// 5 by 3 with lines of 6: a run, and a color that has to be written as one
static void MakePicture (void)
{
	int		y;

	memset (file, 0, sizeof(file));
	file[0] = 10; file[1] = 5; file[2] = 1; file[3] = 8;
	file[8] = 4; file[10] = 2;
	file[65] = 1;
	file[66] = 6;
	size = 128;
	for (y=0 ; y<3 ; y++)
	{
		file[size++] = 0xc3; file[size++] = 7 + y;
		file[size++] = 0xc1; file[size++] = 255;
		file[size++] = 9;
		file[size++] = 0;			// the padding
	}
}

// a square of two triangles that share an edge, with a seam at one end of it
static void MakeModel (void)
{
	static const int	xyz[2][3] = {{0, 1, 2}, {0, 2, 3}}, st[2][3] = {{0, 1, 2}, {0, 4, 3}};
	int		i, j;

	memset (file, 0, sizeof(file));
	size = 0;
	L ('I' | 'D'<<8 | 'P'<<16 | '2'<<24); L (8);
	L (64); L (32); L (40 + 4*4);
	L (1); L (4); L (5); L (2); L (0); L (2);
	L (68); L (132); L (152); L (176); L (0); L (0);
	strcpy ((char *)file + size, "models/a/skin.pcx");
	size += 64;
	for (i=0 ; i<5 ; i++)
		{ S (i*10); S (i*5); }
	for (i=0 ; i<2 ; i++)
	{
		for (j=0 ; j<3 ; j++) S (xyz[i][j]);
		for (j=0 ; j<3 ; j++) S (st[i][j]);
	}
	for (i=0 ; i<2 ; i++)
	{	// the second is twice the size, and further along
		F (0.1f * (i+1)); F (0.1f * (i+1)); F (0);
		F (i*50); F (0); F (8);
		memcpy (file + size, i ? "two" : "one", 3);
		size += 16;
		for (j=0 ; j<4 ; j++)
		{
			file[size++] = j == 1 || j == 2 ? 200 : 0;
			file[size++] = j >= 2 ? 200 : 0;
			file[size++] = 0;
			file[size++] = j ? 5 : 200;
		}
	}
}

static void Broken (int (*read) (const byte *data, int length))
{	// each byte wrong in turn, and each length: they may be refused, or read as something else
	byte	*copy;
	int		i, j, whole = size;

	for (i=0 ; i<=whole ; i++)
	{
		copy = malloc (i ? i : 1);
		memcpy (copy, file, i);
		read (copy, i);
		free (copy);
	}
	copy = malloc (whole);
	for (i=0 ; i<whole ; i++)
		for (j=0 ; j<4 ; j++)
		{
			memcpy (copy, file, whole);
			copy[i] = (int[]){0, 127, 128, 255}[j];
			read (copy, whole);
		}
	free (copy);
}

static int ReadPicture (const byte *data, int length)
{
	int		w, h, i, sum = 0;
	byte	*p = Q2Art_Picture (data, length, &w, &h);

	for (i=0 ; p && i<w*h ; i++)
		sum += p[i];
	free (p);
	return p ? sum + 1 : 0;
}

static int ReadModel (const byte *data, int length)
{
	static const byte	skin[8*4];
	static const float	none[3];
	char	name[Q2ART_SKINNAME];
	int		out = 0;
	void	*m;

	Q2Art_SkinName (data, length, name);
	m = Q2Art_Model (data, length, skin, 8, 4, none, 0, &out);
	free (m);
	return out;
}

static int ReadJoined (const byte *data, int length)
{
	static const byte	skin[8*4];
	static const float	none[3];
	q2part_t	parts[2] = {{data, length, skin, 8, 4}, {data, length, skin, 4, 8}};
	int			out = 0;

	free (Q2Art_Join (parts, 2, none, 0, &out));
	return out;
}

static byte *SpritePicture (const char *name, int *width, int *height)
{
	byte	*p;

	if (strncmp (name, "sprites/s_", 10))
		return NULL;
	*width = name[10] == 'a' ? 2 : 3;
	*height = 2;
	p = malloc (6);
	memset (p, name[10], 6);
	return p;
}

static void MakeSprite (void)
{
	size = 0;
	memset (file, 0, sizeof(file));
	L ('I' | 'D'<<8 | 'S'<<16 | '2'<<24); L (2); L (2);
	L (2); L (2); L (1); L (1); strcpy ((char *)file + size, "sprites/s_a.pcx"); size += 64;
	L (3); L (2); L (2); L (0); strcpy ((char *)file + size, "sprites/s_b.pcx"); size += 64;
}

static int ReadSprite (const byte *data, int length)
{
	int		out = 0;

	free (Q2Art_Sprite (data, length, SpritePicture, &out));
	return out;
}

static int CheckFiles (int count, char **names)
{
	int		i, bad = 0;

	for (i=0 ; i<count ; i++)
	{
		FILE	*f = fopen (names[i], "rb");
		byte	*data = malloc (8<<20);
		int		length = f ? (int)fread (data, 1, 8<<20, f) : 0;

		if (f)
			fclose (f);
		if (!(strstr (names[i], ".pcx") ? ReadPicture (data, length) : ReadModel (data, length)))
		{
			printf ("%s can't be read\n", names[i]);
			bad++;
		}
		free (data);
	}
	printf ("Quake II art: %d of %d files read\n", count - bad, count);
	return bad != 0;
}

int main (int argc, char **argv)
{
	static const byte	row[5] = {7, 7, 7, 255, 9}, skin[8*4] = {3};
	static const float	offset[3] = {1, 2, 3};
	char	name[Q2ART_SKINNAME];
	byte	*p, *m, *verts;
	int		w, h, i, j, k, length;

	if (argc > 1)
		return CheckFiles (argc - 1, argv + 1);

	MakePicture ();
	p = Q2Art_Picture (file, size, &w, &h);
	assert (p && w == 5 && h == 3);
	for (i=0 ; i<15 ; i++)
		assert (p[i] == row[i%5] + (i%5 < 3 ? i/5 : 0));
	free (p);
	Broken (ReadPicture);

	MakeModel ();
	assert (Q2Art_SkinName (file, size, name) && !strcmp (name, "models/a/skin.pcx"));
	m = Q2Art_Model (file, size, skin, 8, 4, offset, 128, &length);
	assert (m && !memcmp (m, "IDPO", 4) && GetL (m + 4) == 6);
	assert (GetL (m + 48) == 1 && GetL (m + 52) == 8 && GetL (m + 56) == 4);
	assert (GetL (m + 60) == 5 && GetL (m + 64) == 2 && GetL (m + 68) == 2 && GetL (m + 76) == 128);
	assert (length == 84 + 4 + 32 + 5*12 + 2*16 + 2*(4 + 24 + 5*4));
	assert (m[88] == 3);
	assert (GetL (m + 120 + 4) == 0 && GetL (m + 120 + 12 + 4) == 10*8/64);
	// each corner where it was, moved by the offset
	for (i=0 ; i<2 ; i++)
	{
		verts = m + 120 + 60 + 32 + i*48 + 28;
		assert (!strcmp ((char *)verts - 16, i ? "two" : "one"));
		for (j=0 ; j<6 ; j++)
		{
			const byte	*from = file + 176 + i*56, *to = verts + 4*GetL (m + 180 + j/3*16 + 4 + j%3*4);
			const byte	*at = from + 40 + 4*file[152 + j/3*12 + j%3*2];

			for (k=0 ; k<3 ; k++)
				assert (fabsf (GetF (from + 12 + k*4) + GetF (from + k*4)*at[k] + offset[k]
					- GetF (m + 20 + k*4) - GetF (m + 8 + k*4)*to[k]) < 0.2f);
			assert (to[3] == (at[3] < 162 ? at[3] : 0));
		}
	}
	free (m);
	Broken (ReadModel);

	{	// two skins, one after the other
		static const byte	both[2*8*4] = {3, [32] = 9};

		assert (Q2Art_SkinNumber (file, size, 0, name) && !strcmp (name, "models/a/skin.pcx") && !Q2Art_SkinNumber (file, size, -1, name)
			&& !Q2Art_SkinNumber (file, size, 1000, name));
		m = Q2Art_Skinned (file, size, both, 2, 8, 4, 0, &length);
		assert (m && GetL (m + 48) == 2 && length == 84 + 2*(4 + 32) + 5*12 + 2*16 + 2*(4 + 24 + 5*4));
		assert (m[88] == 3 && GetL (m + 120) == 0 && m[124] == 9);
		free (m);
		assert (!Q2Art_Skinned (file, size, both, 33, 8, 4, 0, &length));
	}

	{	// two of it: twice the corners, the second's on its own half of the skin
		static const byte	other[4*8] = {5};
		q2part_t	parts[2] = {{file, size, skin, 8, 4}, {file, size, other, 4, 8}};

		m = Q2Art_Join (parts, 2, offset, 0, &length);
		assert (m && GetL (m + 52) == 12 && GetL (m + 56) == 8);
		assert (GetL (m + 60) == 10 && GetL (m + 64) == 4 && GetL (m + 68) == 2);
		assert (length == 84 + 4 + 96 + 10*12 + 4*16 + 2*(4 + 24 + 10*4));
		assert (parts[0].numverts == 5 && parts[1].numverts == 5);
		assert (m[88] == 3 && m[88 + 8] == 5);
		assert (GetL (m + 184 + 12 + 4) == 10*8/64 && GetL (m + 184 + 6*12 + 4) == 8 + 10*4/64);
		assert (GetL (m + 304 + 2*16 + 4) == 5);
		verts = m + 304 + 64 + 28;
		assert (!memcmp (verts, verts + 5*4, 5*4));
		free (m);
		Broken (ReadJoined);
	}

	MakeSprite ();
	m = Q2Art_Sprite (file, size, SpritePicture, &length);
	assert (m && !memcmp (m, "IDSP", 4) && GetL (m + 16) == 3 && GetL (m + 20) == 2 && GetL (m + 24) == 2);
	assert (length == 36 + 20 + 4 + 20 + 6);
	assert (GetL (m + 40) == -1 && GetL (m + 44) == 1 && GetL (m + 48) == 2 && m[56] == 'a');
	assert (GetL (m + 64) == -2 && GetL (m + 68) == 2 && m[80] == 'b');
	free (m);
	Broken (ReadSprite);
	printf ("Quake II art: passed\n");
	return 0;
}
