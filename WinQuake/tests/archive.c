// Lists and reads archives for tests/archive.py, or damages one every way it can.
#include <stdlib.h>
#include <string.h>
#include "../archive.h"

#define	LIMIT	(256u << 20)

static unsigned Crc (const unsigned char *p, int n)
{
	unsigned c = ~0u;

	while (n--)
	{
		c ^= *p++;
		for (int i=0 ; i<8 ; i++)
			c = c >> 1 ^ (c & 1 ? 0xedb88320u : 0);
	}
	return ~c;
}

static void List (const char *path)
{
	const char	*error;
	archive_t	*a = Archive_Open (path, &error);
	int			length;

	if (!a)
	{
		printf ("error %s\n", error ? error : "missing");
		return;
	}
	printf ("archive %d %d\n", a->count, a->skipped);
	for (int i=0 ; i<a->count ; i++)
	{
		unsigned char *data = Archive_Read (a, i, LIMIT, &length);

		if (Archive_Find (a, a->files[i].name) < 0)
			exit (3);
		if (data)
			printf ("file %u %08x %s\n", a->files[i].size, Crc (data, length), a->files[i].name);
		else
			printf ("file %u bad %s\n", a->files[i].size, a->files[i].name);
		free (data);
	}
	Archive_Close (a);
}

static void Quiet (const char *path)
{
	const char	*error;
	archive_t	*a = Archive_Open (path, &error);
	int			length;

	if (!a)
		return;
	for (int i=0 ; i<a->count ; i++)
		free (Archive_Read (a, i, 1 << 20, &length));
	Archive_Close (a);
}

static void Rewrite (const char *path, const unsigned char *data, int length)
{
	FILE *f = fopen (path, "wb");

	if (!f || fwrite (data, 1, length, f) != (size_t)length || fclose (f))
		exit (4);
}

static void Damage (const char *path)
{
	static unsigned char	data[65536];
	FILE					*f = fopen (path, "rb");
	int						length = f ? (int)fread (data, 1, sizeof(data), f) : 0;

	if (!length)
		exit (4);
	fclose (f);
	for (int i=0 ; i<length ; i++)
	{
		for (int flip=1 ; flip<256 ; flip = flip * 2 + 1)
		{
			data[i] ^= flip;
			Rewrite (path, data, length);
			Quiet (path);
			data[i] ^= flip;
		}
		Rewrite (path, data, i);
		Quiet (path);
	}
}

int main (int argc, char **argv)
{
	int damage = argc > 1 && !strcmp (argv[1], "-damage");

	for (int i=1+damage ; i<argc ; i++)
		if (damage)
			Damage (argv[i]);
		else
			List (argv[i]);
	return 0;
}
