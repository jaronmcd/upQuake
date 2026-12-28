// Generated map headers: no game data. Run with "make check" from WinQuake.
#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include "../mapinspect.h"

#define TEXT	"{ \"classname\" \"worldspawn\" }"

typedef struct { const char *magic; int version, sections; mapformat_t format; mapstatus_t status; } format_t;

static const format_t formats[] = {
	{NULL, 29, 15, MAPFORMAT_BSP29, MAP_PLAYABLE},
	{"BSP2", 0, 15, MAPFORMAT_BSP2, MAP_PLAYABLE},
	{"2PSB", 0, 15, MAPFORMAT_2PSB, MAP_PLAYABLE},
	{"IBSP", 38, 19, MAPFORMAT_QUAKE2, MAP_UNSUPPORTED},
	{"IBSP", 46, 17, MAPFORMAT_QUAKE3, MAP_UNSUPPORTED}
};

static void Put (unsigned char *p, unsigned v)
{
	for (int i=0 ; i<4 ; i++)
		p[i] = v >> (i*8);
}

// Each section's record in Quake's three formats. 0 for those a map can lack.
static const unsigned records[3][15] = {
	{0, 20, 1, 12, 0, 24, 40, 20, 0, 8, 28, 2, 4, 4, 64},
	{0, 20, 1, 12, 0, 44, 40, 28, 0, 12, 44, 4, 8, 4, 64},
	{0, 20, 1, 12, 0, 32, 40, 28, 0, 12, 32, 4, 8, 4, 64}
};
#define	VISIBILITY	4

static const unsigned *Records (const format_t *f)
{
	for (unsigned i=0 ; i<sizeof(records)/sizeof(records[0]) ; i++)
		if (f->format == formats[i].format)
			return records[i];
	return NULL;
}

static unsigned First (const format_t *f) { return f->magic && f->version ? 8 : 4; }
static unsigned Header (const format_t *f) { return First (f) + f->sections * 8; }

// A header, one record for each section that needs any, then the entity text.
static unsigned char *Make (const format_t *f, unsigned *length)
{
	const unsigned	*size = Records (f);
	unsigned		at = Header (f);
	unsigned char	*map = calloc (1, at + 1024 + sizeof(TEXT));

	assert (map);
	if (f->magic)
		memcpy (map, f->magic, 4);
	if (f->version)
		Put (map + (f->magic ? 4 : 0), f->version);
	for (int i=0 ; size && i<f->sections ; i++)
		if (size[i])
		{
			Put (map + First (f) + i*8, at);
			Put (map + First (f) + i*8 + 4, size[i]);
			at += size[i];
		}
	assert (at <= Header (f) + 1024);
	Put (map + First (f), at);
	Put (map + First (f) + 4, sizeof(TEXT));
	memcpy (map + at, TEXT, sizeof(TEXT));
	*length = at + sizeof(TEXT);
	return map;
}

// Memory and stream must agree. The copy is exactly as long as the map says,
// so an address sanitizer sees any read past it.
static mapstatus_t Inspect (const unsigned char *map, unsigned length, mapinfo_t *info)
{
	unsigned char	*exact = malloc (length ? length : 1);
	mapinfo_t		streamed;
	mapstatus_t		status;
	FILE			*file = tmpfile ();

	assert (exact && file);
	memcpy (exact, map, length);
	status = Map_InspectMemory (exact, length, info);
	assert (fwrite (map, 1, length, file) == length);
	rewind (file);
	assert (Map_InspectStream (file, length, &streamed) == status);
	assert (!memcmp (&streamed, info, sizeof(streamed)));
	fclose (file);
	free (exact);
	return status;
}

static void TestFormat (const format_t *f)
{
	unsigned		length, i;
	unsigned char	*map = Make (f, &length), *section;
	mapinfo_t		info;
	const unsigned	bad[][2] = {
		{0, 1},							// over the header
		{0xfffffff0u, 0x20},			// the sum wraps
		{0x7fffffff, 0x7fffffff},
		{0x80000000u, 1},				// negative, to a signed reader
		{0, 0xffffffffu}
	};

	assert (Inspect (map, length, &info) == f->status);
	assert (info.format == f->format && info.version == f->version);
	assert (info.entityofs == length - sizeof(TEXT) && info.entitylen == sizeof(TEXT));

	// cut short anywhere, down to nothing
	for (i=0 ; i<length ; i++)
		assert (Inspect (map, i, &info) == MAP_MALFORMED && !info.entitylen);

	// a section no format needs, so only where it lies is wrong
	section = map + First (f) + VISIBILITY*8;
	for (i=0 ; i<sizeof(bad)/sizeof(bad[0]) ; i++)
	{
		Put (section, bad[i][0]);
		Put (section + 4, bad[i][1]);
		assert (Inspect (map, length, &info) == MAP_MALFORMED && !info.entitylen);
	}
	Put (section, length);				// one byte past the end
	Put (section + 4, 1);
	assert (Inspect (map, length, &info) == MAP_MALFORMED);
	Put (section, length - 1);			// and the last byte itself
	assert (Inspect (map, length, &info) == f->status);
	Put (section, 0xffffffffu);			// an empty section can say anything
	Put (section + 4, 0);
	assert (Inspect (map, length, &info) == f->status);

	Put (map + First (f) + 4, 0);		// no entity text at all
	assert (Inspect (map, length, &info) == f->status && !info.entityofs && !info.entitylen);
	free (map);
}

// A playable map has every section its loader reads, in whole records.
static void TestGeometry (const format_t *f)
{
	const unsigned	*size = Records (f);
	unsigned		length;
	unsigned char	*map = Make (f, &length), *section;
	mapinfo_t		info;

	if (!size)
	{
		free (map);
		return;
	}
	for (int i=1 ; i<f->sections ; i++)
	{
		section = map + First (f) + i*8;
		if (!size[i])
			continue;
		Put (section + 4, 0);
		assert (Inspect (map, length, &info) == MAP_MALFORMED && !info.entitylen);
		if (size[i] > 1)
		{
			Put (section + 4, size[i] - 1);
			assert (Inspect (map, length, &info) == MAP_MALFORMED);
			Put (section + 4, size[i] + 1);
			assert (Inspect (map, length, &info) == MAP_MALFORMED);
		}
		Put (section + 4, size[i]);
		assert (Inspect (map, length, &info) == f->status);
	}
	memset (map + First (f) + 8, 0, (f->sections - 1) * 8);		// entities and nothing else
	assert (Inspect (map, length, &info) == MAP_MALFORMED);
	free (map);
}

static void TestArchive (const format_t *f)
{
	unsigned		length;
	unsigned char	*map = Make (f, &length);
	char			text[sizeof(TEXT)];
	mapinfo_t		info;
	FILE			*file = tmpfile ();

	assert (file);
	for (int i=0 ; i<1237 ; i++)
		fputc (0xa5, file);
	fwrite (map, 1, length, file);
	for (int i=0 ; i<4096 ; i++)
		fputc (0x5a, file);
	fseek (file, 1237, SEEK_SET);
	assert (Map_InspectStream (file, length, &info) == f->status);
	assert (ftell (file) == 1237);
	assert (!fseek (file, info.entityofs, SEEK_CUR));
	assert (fread (text, 1, info.entitylen, file) == sizeof(TEXT) && !strcmp (text, TEXT));
	// what follows in the archive isn't the map's
	fseek (file, 1237, SEEK_SET);
	assert (Map_InspectStream (file, length - 1, &info) == MAP_MALFORMED);
	// the archive itself is cut short of the map
	fseek (file, -8, SEEK_END);
	assert (Map_InspectStream (file, length, &info) != f->status);
	fclose (file);
	free (map);
}

static void TestUnknown (void)
{
	static const format_t	odd[] = {
		{NULL, 28, 15}, {NULL, 30, 15}, {"IBSP", 37, 19}, {"IBSP", 47, 17}, {"IBSP", 29, 15},
		{"QBSP", 38, 19}, {"RBSP", 1, 17}, {"IDPO", 6, 15}
	};
	mapinfo_t	info;

	for (unsigned i=0 ; i<sizeof(odd)/sizeof(odd[0]) ; i++)
	{
		unsigned		length;
		unsigned char	*map = Make (&odd[i], &length);

		assert (Inspect (map, length, &info) == MAP_UNRECOGNIZED);
		assert (info.format == MAPFORMAT_UNKNOWN && !info.entitylen);
		free (map);
	}
}

int main (void)
{
	for (unsigned i=0 ; i<sizeof(formats)/sizeof(formats[0]) ; i++)
	{
		TestFormat (&formats[i]);
		TestGeometry (&formats[i]);
		TestArchive (&formats[i]);
	}
	TestUnknown ();
	puts ("mapinspect: ok");
	return 0;
}
