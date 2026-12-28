#!/usr/bin/env python3
# Copyright (C) 2026 the upQuake developers
#
# This program is free software; you can redistribute it and/or modify it
# under the terms of the GNU General Public License as published by the Free
# Software Foundation; either version 2 of the License, or (at your option)
# any later version.  It is distributed WITHOUT ANY WARRANTY; see LICENSE.

"""Check that each game's files are found and read apart, from generated installations.

"make check" runs this with the program tests/gamedata.c makes."""

import os
from pathlib import Path
import subprocess
import sys
import tempfile
import zipfile

sys.path.insert (0, str (Path (__file__).parent))
from archive import pak

TOOL = str (Path (sys.argv[1]).resolve ())
WINDOWS = os.name == "nt"


def ask (*words):
	run = subprocess.run ([TOOL, *map (str, words)], stdout=subprocess.PIPE, timeout=60, check=True)
	return run.stdout.decode ("latin-1").replace ("\r", "").splitlines ()


def put (path, data):
	path.parent.mkdir (parents=True, exist_ok=True)
	path.write_bytes (data)


def pk3 (path, files):
	path.parent.mkdir (parents=True, exist_ok=True)
	with zipfile.ZipFile (path, "w", zipfile.ZIP_DEFLATED) as z:
		for name, data in files.items ():
			z.writestr (name, data)


def same (got, wanted):
	assert got == wanted, f"\n{got}\n{wanted}"


def main ():
	with tempfile.TemporaryDirectory (prefix="upquake-games-") as temp:
		common = Path (temp) / "common"
		q1, q2, q3 = common / "Quake", common / "Quake 2", common / "Quake 3 Arena"
		pcx = bytes ([10]) + bytes (200) + bytes ([12]) + bytes (767) + bytes ([77])
		put (q1 / "Id1/PAK0.PAK", pak ([(b"shared.txt", b"one"), (b"maps/start.bsp", b"m1")]))
		put (q1 / "hipnotic/pak0.pak", pak ([(b"shared.txt", b"hipnotic")]))
		put (q1 / "rerelease/id1/pak0.pak", pak ([(b"shared.txt", b"2021"), (b"only2021", b"yes")]))
		put (q1 / "rerelease/mg1/pak0.pak", pak ([(b"mg", b"yes")]))
		put (q1 / "docs/readme.txt", b"no game")
		put (q2 / "baseq2/pak0.pak", pak ([(b"shared.txt", b"two"), (b"pics/colormap.pcx", pcx), (b"maps/q2dm1.bsp", b"edge")]))
		put (q2 / "baseq2/pak1.pak", pak ([(b"PICS/Patched.txt", b"patched")]))
		put (q2 / "baseq2/pak3.pak", b"not a pak at all")
		put (q2 / "baseq2/shared.txt", b"loose")
		put (q2 / "baseq2/Maps/Extra.bsp", b"extra")
		pk3 (q3 / "baseq3/pak0.pk3", {"shared.txt": b"three" * 100, "maps/q3dm17.bsp": b"space"})
		pk3 (q3 / "baseq3/PAK1.pk3", {"shared.txt": b"four" * 100})
		(common / "secret.txt").write_bytes (b"secret")

		same (ask ("files", "q1", q1, "-", "shared.txt", "../../secret.txt"),
			["shared.txt=one", "../../secret.txt=-", "listed maps/start.bsp"])
		assert ask ("files", "q1", q1, "hipnotic", "shared.txt")[0] == "shared.txt=hipnotic"
		# the rerelease's own expansions build on its id1, over the original's
		assert ask ("files", "q1", q1, "mg1", "shared.txt", "mg", "maps/start.bsp")[:3] == ["shared.txt=2021", "mg=yes", "maps/start.bsp=m1"]
		for folder in ("missing", "docs", "..", "../Quake 2/baseq2", "+quit"):
			assert ask ("files", "q1", q1, folder) == ["none"], folder
		result = ask ("files", "q2", q2, "-", "shared.txt", "pics/PATCHED.txt", "maps/extra.bsp")
		assert result[:3] == ["shared.txt=two", "pics/PATCHED.txt=patched", "maps/extra.bsp=extra"], result
		assert [r.lower () for r in result[3:]] == ["listed maps/q2dm1.bsp", "listed maps/extra.bsp"], result
		assert ask ("files", "q3", q3, "-", "shared.txt")[0] == "shared.txt=" + "four" * 100
		assert ask ("files", "q3", q2, "-") == ask ("files", "q2", q1, "-") == ["none"]

		for near in (q1, q1 / "rerelease", common):
			for game, root in (("q2", q2), ("q3", q3)):
				assert Path (ask ("search", game, near)[0]).resolve () == root.resolve (), (near, game)
		assert sorted (ask ("search", "q1", q1)[1:]) == ["listed hipnotic"]

		# one process, through maps of all three, then back
		names = ["q2:q2dm1", "start", "quake3:q3dm17", "q2:none", "e1m1:x"]
		three = "shared.txt=" + "four" * 100
		assert ask ("maps", q2, q3, *names) == [
			"q2:q2dm1=edge", "begin 1", "shared.txt=two", "palette 77",
			"start=-", "begin 1", "shared.txt=-", "palette -1",
			"quake3:q3dm17=space", "begin 1", three, "palette -1",
			"q2:none=-", "begin 1", "shared.txt=two", "palette 77",
			"e1m1:x=-", "begin 1", "shared.txt=-", "palette -1", "shared.txt=-"]
		# no palette, or no game: not begun, and nothing left mounted
		put (q2 / "baseq2/pak0.pak", pak ([(b"pics/colormap.pcx", b"short")]))
		assert ask ("maps", q2, common, "q2:q2dm1", "q3:q3dm17") == [
			"q2:q2dm1=-", "begin 0", "shared.txt=-", "palette -1", "q3:q3dm17=-", "begin 0", "shared.txt=-", "palette -1", "shared.txt=-"]
	print ("gamedata: ok")


if __name__ == "__main__":
	main ()
