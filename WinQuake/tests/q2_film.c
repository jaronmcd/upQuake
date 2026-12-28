// Quake II's films (q2_film.c): a generated one, whole, cut short everywhere
// and damaged.  Given files of Quake II's, checks those instead.
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../q2_film.h"

#define	WIDE	8
#define	HIGH	4
#define	FRAMES	3

static unsigned char	file[80000];
static int				size;

static void L (int v) { file[size++] = v; file[size++] = v>>8; file[size++] = v>>16; file[size++] = v>>24; }

// Every pixel is a 3 or a 9, which take a bit each whatever's before them
static int Pixel (int frame, int i) { return (i * 7 + frame) % 5 < 2 ? 9 : 3; }

static void Make (void)
{
	int		i, frame;

	L (WIDE); L (HIGH); L (14000); L (2); L (2);
	for (i=0 ; i<256*256 ; i++)
		file[size++] = (i & 255) == 3 || (i & 255) == 9;
	for (frame=0 ; frame<FRAMES ; frame++)
	{
		L (frame ? 0 : 1);
		if (!frame)
			for (i=0 ; i<768 ; i++)
				file[size++] = i;
		L (4 + WIDE*HIGH/8);
		L (WIDE*HIGH);
		for (i=0 ; i<WIDE*HIGH ; i++)
		{
			if (!(i & 7))
				file[size++] = 0;
			if (Pixel (frame, i) == 9)
				file[size - 1] |= 1 << (i & 7);
		}
		for (i=0 ; i<1000 ; i++)
			L ((i & 0xffff) | (unsigned)(-i & 0xffff) << 16);
	}
	L (2);
}

static q2film_t *Open (int length)
{
	FILE	*f = tmpfile ();

	assert (f && fwrite (file, 1, length, f) == (size_t)length);
	rewind (f);
	return Q2Film_Open (f, length);
}

static void Whole (void)
{
	q2film_t	*film = Open (size);
	int			frame, i;

	assert (film && film->width == WIDE && film->height == HIGH && film->rate == 14000);
	for (frame=0 ; frame<FRAMES ; frame++)
	{
		assert (Q2Film_Next (film) && film->frame == frame + 1 && film->samples == 1000);
		assert (film->palette[5] == 5);
		for (i=0 ; i<WIDE*HIGH ; i++)
			assert (film->pixels[i] == Pixel (frame, i));
		for (i=0 ; i<1000 ; i++)
			assert (film->sound[i*2] == i && film->sound[i*2 + 1] == -i);
	}
	assert (!Q2Film_Next (film));
	Q2Film_Close (film);
	Q2Film_Close (NULL);
}

static int Play (int length)
{
	q2film_t	*film = Open (length);
	int			frames = 0;

	while (film && frames < 100 && Q2Film_Next (film))
		frames++;
	Q2Film_Close (film);
	return frames;
}

static void Damaged (void)
{
	static unsigned char	kept[sizeof(file)];
	int		i, k, frames;

	for (i=0 ; i<20 + 65536 ; i+=4093)
		assert (!Play (i));
	for (i=20 + 65536 ; i<size ; i+=97)
	{
		frames = Play (i);
		assert (frames <= FRAMES);
	}
	memcpy (kept, file, sizeof(file));
	srand (1);
	for (i=0 ; i<400 ; i++)
	{
		for (k=0 ; k<3 ; k++)		// its head, its codes, and its frames
			file[k == 0 ? rand () % 20 : k == 1 ? 20 + rand () % 65536 : 20 + 65536 + rand () % (size - 20 - 65536)] = rand () >> 4;
		if (i & 1)
			memcpy (file, kept, 20);		// or all it'd find is its size
		Play (size);
		memcpy (file, kept, sizeof(file));
	}
}

int main (int argc, char **argv)
{
	int		i;

	for (i=1 ; i<argc ; i++)
	{
		FILE		*f = fopen (argv[i], "rb");
		q2film_t	*film;
		long		length;

		assert (f);
		fseek (f, 0, SEEK_END);
		length = ftell (f);
		rewind (f);
		film = Q2Film_Open (f, length);
		assert (film);
		while (Q2Film_Next (film))
			;
		printf ("%s: %i frames of %i by %i, sound at %i, %li bytes left\n", argv[i], film->frame, film->width, film->height, film->rate, film->left);
		Q2Film_Close (film);
	}
	if (argc > 1)
		return 0;
	Make ();
	Whole ();
	Damaged ();
	printf ("Quake II films: ok\n");
	return 0;
}
