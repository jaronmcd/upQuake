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
// archive.c -- the games' archives: Quake's and Quake II's PAK, Quake III's PK3

#include <stdlib.h>
#include <string.h>
#include "archive.h"

static unsigned Little16 (const unsigned char *p) { return p[0] | p[1] << 8; }
static unsigned Little32 (const unsigned char *p) { return p[0] | p[1] << 8 | p[2] << 16 | (unsigned)p[3] << 24; }
static int Lower (int c) { return c >= 'A' && c <= 'Z' ? c + 'a' - 'A' : c; }

/*
==============================================================================

NAMES

==============================================================================
*/

int Archive_CleanName (const char *in, char *out, int outsize)
{
	int		n = 0, start = 0, c;

	if (*in == '/' || *in == '\\')
		return 0;
	for ( ; ; in++)
	{
		c = (unsigned char)*in;
		if (c == '\\')
			c = '/';
		if (c && c != '/')
		{
			if (c < 32 || c == ':' || n >= outsize - 1)
				return 0;
			out[n++] = c;
			continue;
		}
		// the end of a part
		if (n - start == 2 && out[start] == '.' && out[start+1] == '.')
		{	// Quake II's own pak has models/monsters/tank/../ctank/skin.pcx
			if (!start)
				return 0;
			for (start-- ; start && out[start-1] != '/' ; start--)
				;
			n = start;
		}
		if (n - start == 1 && out[start] == '.')
			n = start;
		if (!c)
			break;
		if (n > start)
		{
			if (n >= outsize - 1)
				return 0;
			out[n++] = '/';
			start = n;
		}
	}
	out[n] = 0;
	return n > start;		// a name that ends in a slash is a directory's
}

static unsigned Hash (const char *name)
{
	unsigned	h = 2166136261u;

	for ( ; *name ; name++)
		h = (h ^ (unsigned)Lower ((unsigned char)*name)) * 16777619u;
	return h;
}

static int SameName (const char *a, const char *b)
{
	while (*a && Lower ((unsigned char)*a) == Lower ((unsigned char)*b))
		a++, b++;
	return !*a && !*b;
}

int Archive_Find (const archive_t *archive, const char *name)
{
	char	clean[ARCHIVE_NAME];
	int		i;

	if (!archive->count || !Archive_CleanName (name, clean, sizeof(clean)))
		return -1;
	for (i = archive->chains[Hash (clean) & (archive->numchains - 1)] ; i >= 0 ; i = archive->files[i].next)
		if (SameName (archive->files[i].name, clean))
			return i;
	return -1;
}

/*
==============================================================================

DIRECTORIES

==============================================================================
*/

static int ReadAt (const archive_t *a, unsigned offset, void *out, unsigned size)
{
	return offset <= a->length && size <= a->length - offset
		&& !fseek (a->file, (long)offset, SEEK_SET) && fread (out, 1, size, a->file) == size;
}

static const char *OpenPak (archive_t *a, const unsigned char *header)
{
	unsigned char	*dir, *in;
	char			name[57];
	archivefile_t	*out;
	int				i, total;

	a->dirofs = Little32 (header + 4);
	a->dirlen = Little32 (header + 8);
	if (a->dirofs > a->length || a->dirlen > a->length - a->dirofs)
		return "its directory is damaged";
	if (a->dirlen / 64 > ARCHIVE_MAX_FILES)
		return "it holds too many files";
	total = a->dirlen / 64;
	dir = malloc (a->dirlen + 1);
	a->files = calloc (total + 1, sizeof(*a->files));
	if (!dir || !a->files || !ReadAt (a, a->dirofs, dir, a->dirlen))
	{
		free (dir);
		return "its directory can't be read";
	}
	for (i=0, in=dir ; i<total ; i++, in+=64)	// bytes left over after the last are let be, as id did
	{
		out = &a->files[a->count];
		memcpy (name, in, 56);
		name[56] = 0;
		out->offset = Little32 (in + 56);
		out->packed = out->size = Little32 (in + 60);
		if (!Archive_CleanName (name, out->name, sizeof(out->name))
			|| (out->size && (out->offset > a->length || out->size > a->length - out->offset)))
			a->skipped++;
		else
			a->count++;
	}
	free (dir);
	return NULL;
}

#define	ZIP_END			0x06054b50
#define	ZIP_CENTRAL		0x02014b50
#define	ZIP_LOCAL		0x04034b50
#define	ZIP_ENDSIZE		22
#define	ZIP_ENCRYPTED	1

static const char *OpenPk3 (archive_t *a)
{
	unsigned char	*tail, *dir, *in, *end;
	unsigned		taillen, namelen, extra, method, i, total = 0;
	int				found = 0;
	archivefile_t	*out;
	char			name[ARCHIVE_NAME];

	// the end record, which a comment of up to 64K can follow
	taillen = a->length < ZIP_ENDSIZE + 65535 ? a->length : ZIP_ENDSIZE + 65535;
	tail = malloc (taillen + 1);
	if (!tail || !ReadAt (a, a->length - taillen, tail, taillen))
	{
		free (tail);
		return "it can't be read";
	}
	for (i = taillen < ZIP_ENDSIZE ? 0 : taillen - ZIP_ENDSIZE + 1 ; i-- > 0 ; )
	{
		in = tail + i;
		if (Little32 (in) != ZIP_END || Little16 (in + 20) != taillen - i - ZIP_ENDSIZE)
			continue;
		total = Little16 (in + 10);
		a->dirlen = Little32 (in + 12);
		a->dirofs = Little32 (in + 16);
		// one disk, and the directory whole before the end record
		found = !Little16 (in + 4) && !Little16 (in + 6) && Little16 (in + 8) == total
			&& a->dirofs <= a->length - taillen + i && a->dirlen <= a->length - taillen + i - a->dirofs;
		break;
	}
	free (tail);
	if (!found)
		return "its directory is damaged";

	dir = malloc (a->dirlen + 1);
	a->files = calloc (total + 1, sizeof(*a->files));
	if (!dir || !a->files || !ReadAt (a, a->dirofs, dir, a->dirlen))
	{
		free (dir);
		return "its directory can't be read";
	}
	end = dir + a->dirlen;
	for (i=0, in=dir ; i<total ; i++, in += 46 + namelen + extra)
	{
		if (end - in < 46 || Little32 (in) != ZIP_CENTRAL)
			break;
		namelen = Little16 (in + 28);
		extra = Little16 (in + 30) + Little16 (in + 32);
		if ((unsigned)(end - in) - 46 < namelen + extra)
			break;
		if (namelen && (in[46 + namelen - 1] == '/' || in[46 + namelen - 1] == '\\'))
			continue;		// a directory
		out = &a->files[a->count];
		method = Little16 (in + 10);
		out->deflated = method == 8;
		out->crc = Little32 (in + 16);
		out->packed = Little32 (in + 20);
		out->size = Little32 (in + 24);
		out->offset = Little32 (in + 42);
		if (namelen < sizeof(name))
		{
			memcpy (name, in + 46, namelen);
			name[namelen] = 0;
		}
		if (namelen >= sizeof(name) || memchr (name, 0, namelen) || !Archive_CleanName (name, out->name, sizeof(out->name))
			|| (method && method != 8) || (!method && out->packed != out->size) || (Little16 (in + 8) & ZIP_ENCRYPTED)
			|| out->offset >= a->dirofs || out->packed > a->dirofs - out->offset)
			a->skipped++;
		else
			a->count++;
	}
	free (dir);
	return i < total ? "its directory is damaged" : NULL;
}

archive_t *Archive_Open (const char *path, const char **error)
{
	archive_t		*a;
	unsigned char	header[12];
	const char		*problem;
	long			length;
	unsigned		h;
	int				i;

	*error = NULL;
	a = calloc (1, sizeof(*a));
	if (!a)
	{
		*error = "there's no memory for it";
		return NULL;
	}
	a->file = fopen (path, "rb");
	if (!a->file)
	{
		free (a);
		return NULL;
	}
	length = !fseek (a->file, 0, SEEK_END) ? ftell (a->file) : -1;
	if (length < 0 || length > 0x7fffffffL)
		problem = "it's past 2 gigabytes, or can't be read";
	else
	{
		a->length = (unsigned)length;
		if (!ReadAt (a, 0, header, sizeof(header)))
			problem = "it isn't a PAK or PK3";
		else if (!memcmp (header, "PACK", 4))
			problem = OpenPak (a, header);
		else if (Little32 (header) == ZIP_LOCAL)
		{
			a->pk3 = 1;
			problem = OpenPk3 (a);
		}
		else
			problem = "it isn't a PAK or PK3";
	}
	if (!problem)
	{
		for (a->numchains = 16 ; a->numchains < a->count ; a->numchains *= 2)
			;
		a->chains = malloc (a->numchains * sizeof(*a->chains));
		if (!a->chains)
			problem = "there's no memory for it";
	}
	if (problem)
	{
		*error = problem;
		Archive_Close (a);
		return NULL;
	}
	for (i=0 ; i<a->numchains ; i++)
		a->chains[i] = -1;
	for (i = a->count - 1 ; i >= 0 ; i--)		// backwards, so the first of a name is found first
	{
		h = Hash (a->files[i].name) & (a->numchains - 1);
		a->files[i].next = a->chains[h];
		a->chains[h] = i;
	}
	return a;
}

void Archive_Close (archive_t *archive)
{
	if (!archive)
		return;
	if (archive->file)
		fclose (archive->file);
	free (archive->files);
	free (archive->chains);
	free (archive);
}

/*
==============================================================================

INFLATE (RFC 1951)

==============================================================================
*/

#define	FASTBITS	10
#define	MAXBITS		15

typedef struct
{
	const unsigned char	*in, *end;
	unsigned			bits;
	int					numbits;
	int					over;			// bits read past the end
} bits_t;

typedef struct
{
	unsigned short	count[MAXBITS+1], symbol[288];
	unsigned short	fast[1 << FASTBITS];	// length << 9 | symbol, 0 for a code longer than FASTBITS
} huffman_t;

static void Need (bits_t *b, int n)
{
	while (b->numbits < n)
	{
		if (b->in < b->end)
			b->bits |= (unsigned)*b->in++ << b->numbits;
		else
			b->over += 8;		// zeros: the caller finds out from Overrun
		b->numbits += 8;
	}
}

static int Overrun (const bits_t *b)
{
	return b->over > b->numbits;		// more than what's still unused
}

static unsigned Bits (bits_t *b, int n)
{
	unsigned	v;

	if (!n)
		return 0;
	Need (b, n);
	v = b->bits & ((1u << n) - 1);
	b->bits >>= n;
	b->numbits -= n;
	return v;
}

// 0 for lengths no set of codes can have
static int BuildHuffman (huffman_t *h, const unsigned char *lengths, int num)
{
	unsigned short	offsets[MAXBITS+2], next[MAXBITS+2];
	int				i, len, left = 1, code, reversed, bit;

	memset (h, 0, sizeof(*h));
	for (i=0 ; i<num ; i++)
		h->count[lengths[i]]++;
	h->count[0] = 0;
	offsets[1] = next[1] = 0;
	for (len=1 ; len<=MAXBITS ; len++)
	{
		left = left * 2 - h->count[len];
		if (left < 0)
			return 0;
		offsets[len+1] = offsets[len] + h->count[len];
		next[len+1] = (next[len] + h->count[len]) << 1;
	}
	for (i=0 ; i<num ; i++)
	{
		len = lengths[i];
		if (!len)
			continue;
		h->symbol[offsets[len]++] = i;
		code = next[len]++;
		if (len > FASTBITS)
			continue;
		for (reversed=0, bit=0 ; bit<len ; bit++)
			reversed |= (code >> bit & 1) << (len - 1 - bit);
		for ( ; reversed < 1 << FASTBITS ; reversed += 1 << len)
			h->fast[reversed] = len << 9 | i;
	}
	return 1;
}

static int Decode (bits_t *b, const huffman_t *h)
{
	int		entry, len, code = 0, first = 0, index = 0;

	Need (b, MAXBITS);
	entry = h->fast[b->bits & ((1 << FASTBITS) - 1)];
	if (entry)
	{
		len = entry >> 9;
		b->bits >>= len;
		b->numbits -= len;
		return entry & 511;
	}
	for (len=1 ; len<=MAXBITS ; len++)
	{
		code |= b->bits >> (len - 1) & 1;
		if (code - first < h->count[len])
		{
			b->bits >>= len;
			b->numbits -= len;
			return h->symbol[index + code - first];
		}
		index += h->count[len];
		first = (first + h->count[len]) << 1;
		code <<= 1;
	}
	return -1;
}

static int ReadCodes (bits_t *b, huffman_t *literals, huffman_t *distances)
{
	static const unsigned char	order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
	unsigned char	lengths[288 + 32];
	int				numliterals, numdistances, numlengths, i, symbol, repeat, value;

	numliterals = Bits (b, 5) + 257;
	numdistances = Bits (b, 5) + 1;
	numlengths = Bits (b, 4) + 4;
	if (numliterals > 286 || numdistances > 30)
		return 0;
	memset (lengths, 0, sizeof(lengths));
	for (i=0 ; i<numlengths ; i++)
		lengths[order[i]] = Bits (b, 3);
	if (!BuildHuffman (literals, lengths, 19))
		return 0;
	for (i=0 ; i<numliterals + numdistances ; )
	{
		symbol = Decode (b, literals);
		if (symbol < 0 || Overrun (b))
			return 0;
		if (symbol < 16)
		{
			lengths[i++] = symbol;
			continue;
		}
		value = 0;
		if (symbol == 16)
		{
			if (!i)
				return 0;
			value = lengths[i-1];
			repeat = 3 + Bits (b, 2);
		}
		else if (symbol == 17)
			repeat = 3 + Bits (b, 3);
		else
			repeat = 11 + Bits (b, 7);
		if (repeat > numliterals + numdistances - i)
			return 0;
		while (repeat--)
			lengths[i++] = value;
	}
	return lengths[256] && BuildHuffman (literals, lengths, numliterals)
		&& BuildHuffman (distances, lengths + numliterals, numdistances);
}

int Archive_Inflate (const unsigned char *in, unsigned inlen, unsigned char *out, unsigned size)
{
	static const unsigned short	lengthbase[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
		35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
	static const unsigned char	lengthbits[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
		3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
	static const unsigned short	distbase[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385,
		513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
	static const unsigned char	distbits[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7,
		8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
	bits_t			b;
	huffman_t		literals, distances;
	unsigned char	lengths[288];
	unsigned		at = 0, length, distance;
	int				last, type, symbol;

	memset (&b, 0, sizeof(b));
	b.in = in;
	b.end = in + inlen;
	do
	{
		last = Bits (&b, 1);
		type = Bits (&b, 2);
		if (type == 3 || Overrun (&b))
			return 0;
		if (type == 0)
		{
			Bits (&b, b.numbits & 7);
			length = Bits (&b, 16);
			if (Bits (&b, 16) != (length ^ 0xffff) || length > size - at)
				return 0;
			for ( ; length ; length--)
				out[at++] = Bits (&b, 8);
			if (Overrun (&b))
				return 0;
			continue;
		}
		if (type == 1)
		{
			memset (lengths, 8, 144);
			memset (lengths + 144, 9, 112);
			memset (lengths + 256, 7, 24);
			memset (lengths + 280, 8, 8);
			BuildHuffman (&literals, lengths, 288);
			memset (lengths, 5, 30);
			BuildHuffman (&distances, lengths, 30);
		}
		else if (!ReadCodes (&b, &literals, &distances))
			return 0;
		for ( ; ; )
		{
			symbol = Decode (&b, &literals);
			if (symbol < 0 || Overrun (&b))
				return 0;
			if (symbol < 256)
			{
				if (at >= size)
					return 0;
				out[at++] = symbol;
				continue;
			}
			if (symbol == 256)
				break;
			symbol -= 257;
			if (symbol >= 29)
				return 0;
			length = lengthbase[symbol] + Bits (&b, lengthbits[symbol]);
			symbol = Decode (&b, &distances);
			if (symbol < 0 || symbol >= 30)
				return 0;
			distance = distbase[symbol] + Bits (&b, distbits[symbol]);
			if (Overrun (&b) || distance > at || length > size - at)
				return 0;
			for ( ; length ; length--, at++)
				out[at] = out[at - distance];
		}
	} while (!last);
	return at == size;
}

static unsigned Crc32 (const unsigned char *data, unsigned length)
{
	static const unsigned	table[16] = {
		0x00000000, 0x1db71064, 0x3b6e20c8, 0x26d930ac, 0x76dc4190, 0x6b6b51f4, 0x4db26158, 0x5005713c,
		0xedb88320, 0xf00f9344, 0xd6d6a3e8, 0xcb61b38c, 0x9b64c2b0, 0x86d3d2d4, 0xa00ae278, 0xbdbdf21c};
	unsigned	crc = 0xffffffffu;

	for ( ; length ; length--)
	{
		crc ^= *data++;
		crc = crc >> 4 ^ table[crc & 15];
		crc = crc >> 4 ^ table[crc & 15];
	}
	return ~crc;
}

void *Archive_Read (archive_t *archive, int index, unsigned max, int *length)
{
	const archivefile_t	*f;
	unsigned char		local[30], *out, *packed;
	unsigned			offset;
	int					ok;

	*length = 0;
	if (index < 0 || index >= archive->count)
		return NULL;
	f = &archive->files[index];
	if (f->size > max || f->size > 0x7ffffffeu)
		return NULL;
	offset = f->offset;
	if (archive->pk3)
	{	// the local header's name and extra field have lengths of their own
		if (!ReadAt (archive, offset, local, sizeof(local)) || Little32 (local) != ZIP_LOCAL)
			return NULL;
		offset += sizeof(local) + Little16 (local + 26) + Little16 (local + 28);
		if (offset > archive->dirofs || f->packed > archive->dirofs - offset)
			return NULL;
	}
	out = malloc ((size_t)f->size + 1);
	if (!out)
		return NULL;
	if (!f->deflated)
		ok = !f->size || ReadAt (archive, offset, out, f->size);
	else
	{
		packed = malloc ((size_t)f->packed + 1);
		ok = packed && ReadAt (archive, offset, packed, f->packed)
			&& Archive_Inflate (packed, f->packed, out, f->size);
		free (packed);
	}
	if (!ok || (archive->pk3 && Crc32 (out, f->size) != f->crc))
	{
		free (out);
		return NULL;
	}
	out[f->size] = 0;
	*length = (int)f->size;
	return out;
}
