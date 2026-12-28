#!/usr/bin/env python3
# Copyright (C) 2026 the upQuake developers
#
# This program is free software; you can redistribute it and/or modify it
# under the terms of the GNU General Public License as published by the Free
# Software Foundation; either version 2 of the License, or (at your option)
# any later version.  It is distributed WITHOUT ANY WARRANTY; see LICENSE.

"""Check the PAK and PK3 reader against generated archives, whole and damaged.

"make check" runs this with the program tests/archive.c makes. Pass archives
after it to read every file in them too."""

import binascii
from pathlib import Path
import random
import struct
import subprocess
import sys
import tempfile
import zipfile

TOOL = str (Path (sys.argv[1]).resolve ())
NAME = b"maps/a.bsp"


def read (*archives, cut=False):
	"""What the tool says of each archive: an error, or (skipped, {name: (size, crc or None)})"""
	command = [TOOL] + (["-damage"] if cut else []) + [str (a) for a in archives]
	run = subprocess.run (command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=100)
	text = run.stdout.decode ("latin-1")
	if run.returncode:
		raise SystemExit (f"exit status {run.returncode}\n{text[-3000:]}")
	results = []
	for line in text.splitlines ():
		word = line.split (" ", 3)
		if word[0] == "error":
			results.append (line[6:])
		elif word[0] == "archive":
			results.append ((int (word[2]), {}))
		elif word[0] == "file":
			results[-1][1][word[3]] = (int (word[1]), None if word[2] == "bad" else int (word[2], 16))
	return results


def expect (files):
	return {name: (len (data), binascii.crc32 (data)) for name, data in files.items ()}


def pak (files, count=None):
	body, directory = b"", b""
	for name, data in files:
		directory += struct.pack ("<56sII", name, 12 + len (body), len (data))
		body += data
	length = len (directory) if count is None else count * 64
	return struct.pack ("<4sII", b"PACK", 12 + len (body), length) + body + directory


def main ():
	rng = random.Random (3)
	noise = bytes (rng.randrange (256) for _ in range (70000))
	files = {
		"empty": b"", "one": b"x", "noise": noise, "zeros": bytes (300000),
		"maps/Text.bsp": b"the quick brown fox " * 9000, "short": b"abcabcabcabc",
		"skewed": bytes (min (255, int (rng.expovariate (0.05))) for _ in range (200000)),
	}
	with tempfile.TemporaryDirectory (prefix="upquake-archive-") as temp:
		temp = Path (temp)

		def write (name, data):
			(temp / name).write_bytes (data)
			return temp / name

		whole = write ("whole.pak", pak ([(n.encode (), d) for n, d in files.items ()]))
		assert read (whole) == [(0, expect (files))]
		for level in range (10):
			path = temp / f"level{level}.pk3"
			with zipfile.ZipFile (path, "w", zipfile.ZIP_DEFLATED, compresslevel=level) as z:
				z.writestr ("dir/", b"")
				for name, data in files.items ():
					z.writestr (name, data)
				z.writestr ("stored", noise, zipfile.ZIP_STORED)
				z.comment = b"PK\5\6 not the end" * 40
			assert read (path) == [(0, expect ({**files, "stored": noise}))], level

		# the retail count, id's own limit, the reader's, and one past it
		for count in (3307, 4096, 65536):
			result, = read (write ("many.pak", pak ([(b"f%d" % i, b"") for i in range (count)])))
			assert result[0] == 0 and len (result[1]) == count
		assert "too many" in read (write ("over.pak", pak ([(b"f%d" % i, b"") for i in range (65537)])))[0]

		# names no lookup should follow, and one that's only untidy
		bad = [b"../up", b"a/../../up", b"/root", b"\\root", b"c:/x", b"", b"dir/", b"tab\t", b"a/.."]
		result, = read (write ("names.pak", pak ([(n, b"?") for n in bad] + [(b".\\maps//.\\a.bsp", b"ok"), (b"tank/../ctank/b", b"up")])))
		assert result == (len (bad), expect ({"maps/a.bsp": b"ok", "ctank/b": b"up"})), result
		path = temp / "names.pk3"
		with zipfile.ZipFile (path, "w") as z:
			for name in ("../up", "/root", "n" * 200, "maps/a.bsp"):
				z.writestr (name, b"ok")
		assert read (path) == [(3, expect ({"maps/a.bsp": b"ok"}))]

		# broken directories
		good = pak ([(NAME, b"data")])
		for ofs, length in ((0xffffffff, 64), (12, 0xffffffc0), (0x7fffffff, 0x7fffffc0), (16, 128)):
			assert "damaged" in read (write ("bad.pak", struct.pack ("<4sII", b"PACK", ofs, length) + good[12:]))[0]
		for ofs, size in ((0xffffffff, 1), (12, 0xffffffff), (len (good), 1)):
			result, = read (write ("range.pak", good[:-8] + struct.pack ("<II", ofs, size)))
			assert result == (1, {})
		for data in (b"", b"PACK", b"PK\3\4", b"PK\3\4" + bytes (60), b"junk" * 9):
			assert isinstance (read (write ("junk", data))[0], str)

		# a size that lies, either way, and one past the reading limit
		small = temp / "small.pk3"
		with zipfile.ZipFile (small, "w", zipfile.ZIP_DEFLATED) as z:
			z.writestr (NAME.decode (), b"data " * 200)
		data = small.read_bytes ()
		at = data.rindex (b"PK\1\2") + 24
		for size in (0, 999, 1001, 0x7fffffff, 0xffffffff):
			result, = read (write ("lie.pk3", data[:at] + struct.pack ("<I", size) + data[at+4:]))
			assert result[1] == {NAME.decode (): (size, None)}, (size, result)
		flags = data.rindex (b"PK\1\2") + 8
		assert read (write ("secret.pk3", data[:flags] + b"\1\0" + data[flags+2:])) == [(1, {})]

		# every byte flipped, and cut short everywhere: no crash, and nothing wrong passes for right
		read (small, cut=True)
		read (write ("small.pak", pak ([(NAME, b"data"), (b"other", b"more data")])), cut=True)

	for path in sys.argv[2:]:
		result, = read (path)
		if isinstance (result, str):
			raise SystemExit (f"{path}: {result}")
		failed = [n for n, (_, crc) in result[1].items () if crc is None]
		print (f"{path}: {len (result[1])} files, {result[0]} skipped, {len (failed)} unreadable {failed[:5]}")
		if zipfile.is_zipfile (path):
			with zipfile.ZipFile (path) as z:
				theirs = {i.filename: (i.file_size, i.CRC) for i in z.infolist () if not i.is_dir ()}
			assert theirs == result[1], "differs from Python's zipfile"
	print ("archive: ok")


if __name__ == "__main__":
	main ()
