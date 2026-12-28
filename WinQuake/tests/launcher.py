#!/usr/bin/env python3
# Copyright (C) 2026 the upQuake developers
#
# This program is free software; you can redistribute it and/or modify it
# under the terms of the GNU General Public License as published by the Free
# Software Foundation; either version 2 of the License, or (at your option)
# any later version.  It is distributed WITHOUT ANY WARRANTY; see LICENSE.

"""Work the launcher against generated installations, with and without Quake.

"make check-launcher" runs this with the program tests/launcher.c makes."""

import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

sys.path.insert (0, str (Path (__file__).parent))
from archive import pak
from gamedata import pk3, put, same
from map_rejection_smoke import ENTITIES, make_map

TOOL = str (Path (sys.argv[1]).resolve ())


def quake_map ():
	"""One the inspector passes: every section the entities' or a zone whose length suits any of the others' records"""
	header, zone = 4 + 15 * 8, 6720
	table = struct.pack ("<ii", header + zone, len (ENTITIES)) + struct.pack ("<ii", header, zone) * 14
	return struct.pack ("<i", 29) + table + bytes (zone) + ENTITIES


def main ():
	with tempfile.TemporaryDirectory (prefix="upquake-launcher-") as temp:
		temp = Path (temp).resolve ()
		q1, q2, q3 = temp / "a/Quake", temp / "b/other", temp / "c/arena"
		listfile = temp / "launcher.cfg"

		def play (near, *words):
			env = dict (os.environ, ASAN_OPTIONS="detect_leaks=0")		# SDL's and the system's own
			run = subprocess.run ([TOOL, str (near), str (listfile), *map (str, words)], env=env, stdout=subprocess.PIPE, timeout=60, check=True)
			return run.stdout.decode ().strip ()

		good = quake_map ()
		put (q1 / "id1/pak0.pak", pak ([(b"maps/start.bsp", good), (b"maps/bad.bsp", good[:40]), (b"maps/b_bh10.bsp", good)]))
		put (q1 / "hipnotic/pak0.pak", pak ([(b"maps/hip1m1.bsp", good)]))
		put (q1 / "rerelease/id1/pak0.pak", pak ([(b"localization/loc_english.txt", b"x"), (b"maps/start.bsp", good)]))
		put (q2 / "baseq2/pak0.pak", pak ([(b"maps/q2dm1.bsp", make_map (b"IBSP\x26\0\0\0", 19))]))
		pk3 (q3 / "baseq3/pak0.pk3", {"maps/q3dm17.bsp": make_map (b"IBSP\x2e\0\0\0", 17)})
		(temp / "empty").mkdir ()

		same (play (q1), "open")
		same (play (q1, "esc"), "quit")
		same (play (q1, "enter"), f"start quake|{q1}|id1|")
		same (play (q1 / "id1", "enter"), f"start quake|{q1}|id1|")
		same (play (q1, "down", "enter"), f"start quake|{q1}|hipnotic|")
		same (play (q1, "click:2"), f"start quake|{q1}/rerelease|id1|".replace ("/", os.sep) if os.name == "nt" else f"start quake|{q1}/rerelease|id1|")
		# maps: a damaged one stays put, the ammunition boxes aren't listed, a mission pack lists id1's too
		same (play (q1, "right", "enter"), "open")
		same (play (q1, "right", "down", "enter"), f"start quake|{q1}|id1|start")
		same (play (q1, "right", "end", "enter"), f"start quake|{q1}|id1|start")
		same (play (q1, "down", "right", "h", "enter"), f"start quake|{q1}|hipnotic|hip1m1")
		same (play (q1, "right", "esc", "enter"), f"start quake|{q1}|id1|")

		# no Quake: it opens, takes the other games and remembers them.  They're started by
		# themselves, from the beginning or at a map
		empty = temp / "empty"
		same (play (empty, "enter", "enter", "esc", "esc"), "quit")
		same (play (empty, f"drop:{empty}"), "open")
		assert not listfile.exists ()
		same (play (empty, f"drop:{q2 / 'baseq2'}", "enter"), f"start quake2|{q2}|baseq2|")
		same (play (empty, "right", "enter"), f"start quake2|{q2}|baseq2|q2dm1")
		same (play (empty, f"drop:{q3}", f"drop:{q3}", "enter"), f"start quake3|{q3}|baseq3|")
		same (play (empty, "down", "right", "enter"), f"start quake3|{q3}|baseq3|q3dm17")
		same (listfile.read_text ().splitlines (), [f"quake2 {q2}", f"quake3 {q3}"])
		same (play (empty, "end", "enter", *[f"type:{str (q1)[i:i+20]}" for i in range (0, len (str (q1)), 20)], "type:xy", "back", "back", "enter", "enter"),
			f"start quake|{q1}|id1|")
		# what's gone since, or damaged, is passed over
		listfile.write_text (f"quake {temp / 'gone'}\nnonsense\nquake9 x\n\nquake {q1}\n" + "x" * 5000)
		same (play (empty, "enter"), f"start quake|{q1}|id1|")
	print ("launcher: ok")


if __name__ == "__main__":
	main ()
