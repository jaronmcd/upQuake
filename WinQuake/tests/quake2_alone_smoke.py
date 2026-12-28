#!/usr/bin/env python3
# Copyright (C) 2026 the upQuake developers
#
# This program is free software; you can redistribute it and/or modify it
# under the terms of the GNU General Public License as published by the Free
# Software Foundation; either version 2 of the License, or (at your option)
# any later version.  It is distributed WITHOUT ANY WARRANTY; see LICENSE.

"""Check that glquake starts from Quake II's folder alone, with no Quake there:
its menu, two levels of a campaign, the films around them, saves and settings.
What it plays is generated here, so it needs neither game. Given an
installation of Quake II's with --quake2, starts from that too."""

import argparse
import os
from pathlib import Path
import struct
import sys
import tempfile

sys.path.insert (0, str (Path (__file__).resolve ().parent.parent))
import smoke

SIZE = 256


def pcx (width, height, color):
	"""One color's picture, with a palette whose colors aren't grey"""
	head = struct.pack ("<4B6H", 10, 5, 1, 8, 0, 0, width - 1, height - 1, width, height) + bytes (48) + struct.pack ("<BBHH", 0, 1, width, 1) + bytes (58)
	row = b"".join (bytes ((0xc0 | min (63, width - x), color)) for x in range (0, width, 63))
	return head + row * height + b"\x0c" + bytes ((i * step) & 255 for i in range (256) for step in (1, 3, 5))


def wal (name):
	mips = [64 >> i for i in range (4)]
	at = [100 + sum (m * m for m in mips[:i]) for i in range (4)]
	return struct.pack ("<32s2I4I32s3I", name, 64, 64, *at, b"", 0, 0, 0) + b"".join (bytes ((x ^ y) & 31 for x in range (m) for y in range (m)) for m in mips)


def film ():
	"""Two frames of two colors, silent"""
	codes = bytes (int (i & 255 in (3, 9)) for i in range (65536))
	frame = struct.pack ("<II", 4 + 8, 64) + b"\x5a" * 8
	return struct.pack ("<5I", 8, 8, 0, 0, 0) + codes + struct.pack ("<I", 1) + bytes (range (256)) * 3 + frame + struct.pack ("<I", 0) + frame + struct.pack ("<I", 2)


def room (entities):
	"""A level that's one room"""
	faces, edges, sides, brushes, vertices, planes = [], [(0, 0)], [], [], [], []
	surfedges = []
	for axis in range (3):		# planes 2n and 2n+1 face either way
		for dist in (0, SIZE):
			normal = [0.0] * 3
			normal[axis] = 1.0
			planes += [struct.pack ("<4fi", *normal, dist, axis), struct.pack ("<4fi", *(-n for n in normal), -dist, axis)]
	for axis in range (3):		# two more a side, for the walls' backs
		for dist in (-16, SIZE + 16):
			normal = [0.0] * 3
			normal[axis] = 1.0
			planes += [struct.pack ("<4fi", *normal, dist, axis), struct.pack ("<4fi", *(-n for n in normal), -dist, axis)]
	for axis in range (3):
		for far in (0, 1):
			u, v = (axis + 1) % 3, (axis + 2) % 3
			corners = [(0, 0), (0, SIZE), (SIZE, SIZE), (SIZE, 0)]		# clockwise from the front
			if far:
				corners.reverse ()
			first = len (vertices)
			for a, b in corners:
				at = [0.0] * 3
				at[axis], at[u], at[v] = far * SIZE, a, b
				vertices.append (struct.pack ("<3f", *at))
			start = len (surfedges)
			for i in range (4):
				surfedges.append (len (edges))
				edges.append ((first + i, first + (i + 1) % 4))
			faces.append (struct.pack ("<HhihH4Bi", axis * 4 + far * 2, far, start, 4, axis, 0, 255, 255, 255, -1))
			brushes.append (struct.pack ("<3i", len (sides), 6, 1))
			for other in range (3):
				if other != axis:
					pair = (12 + other * 4 + 1, 12 + other * 4 + 2)
				elif far:
					pair = (axis * 4 + 3, 12 + axis * 4 + 2)
				else:
					pair = (12 + axis * 4 + 1, axis * 4)
				sides += [struct.pack ("<Hh", side, axis) for side in pair]
	nodes, box = [], (-16,) * 3 + (SIZE + 16,) * 3
	for i in range (6):
		inside = i + 1 if i < 5 else -2		# leaf 1; leaf 0 is solid
		children = (-1, inside) if i & 1 else (inside, -1)
		nodes.append (struct.pack ("<3i6h2H", i * 2, *children, *box, i, 1))
	texture = [struct.pack ("<8f2i32si", *(1.0 if k == (a + 1) % 3 else 0.0 for k in range (3)), 0, *(1.0 if k == (a + 2) % 3 else 0.0 for k in range (3)), 0,
		0, 0, b"test/wall", -1) for a in range (3)]
	leafs = [struct.pack ("<i2h6h4H", 1, -1, 0, *(0,) * 6, 0, 0, 0, 6), struct.pack ("<i2h6h4H", 0, 0, 1, *(0,) * 3, *(SIZE,) * 3, 0, 6, 0, 0)]
	model = struct.pack ("<9f3i", *(-16.0,) * 3, *(SIZE + 16.0,) * 3, 0, 0, 0, 0, 0, 6)
	lumps = [entities.encode () + b"\0", b"".join (planes), b"".join (vertices), struct.pack ("<3i", 1, 12, 13) + b"\1\1", b"".join (nodes), b"".join (texture),
		b"".join (faces), b"", b"".join (leafs), struct.pack ("<6H", *range (6)), struct.pack ("<6H", *range (6)),
		b"".join (struct.pack ("<2H", *edge) for edge in edges), b"".join (struct.pack ("<i", edge) for edge in surfedges), model,
		b"".join (brushes), b"".join (sides), b"", struct.pack ("<4i", 0, 0, 0, 0), b""]
	head, body = b"IBSP" + struct.pack ("<i", 38), b""
	for lump in lumps:
		head += struct.pack ("<2i", 160 + len (body), len (lump))
		body += lump + bytes (-len (lump) & 3)
	return head + bytes (160 - len (head)) + body


def make (folder):
	"""A baseq2 of two levels, the second reached through a film and ending the campaign"""
	start = '{{\n"classname" "worldspawn" "message" "{0}"\n}}\n{{\n"classname" "info_player_start" "origin" "128 128 40"{1}\n}}\n'
	leave = '{{\n"classname" "target_changelevel" "targetname" "out" "map" "{0}"\n}}\n{{\n"classname" "func_timer" "origin" "8 8 8" "spawnflags" "1" "wait" "{1}" "target" "out"\n}}\n'
	files = {"maps/base1.bsp": room (start.format ("Room one", "") + leave.format ("eou1_.cin+*base2$there", 6)),
		"maps/base2.bsp": room (start.format ("Room two", ' "targetname" "there"') + leave.format ("end.cin+victory.pcx", 6)),
		"pics/colormap.pcx": pcx (256, 320, 7), "pics/conchars.pcx": pcx (128, 128, 9), "textures/test/wall.wal": wal (b"test/wall"),
		"video/ntro.cin": film (), "video/eou1_.cin": film (), "video/end.cin": film (), "pics/victory.pcx": pcx (320, 240, 11)}
	head, body = b"", b""
	for name, data in files.items ():
		head += struct.pack ("<56s2i", name.encode (), 12 + len (body), len (data))
		body += data
	folder.mkdir (parents=True)
	(folder / "pak0.pak").write_bytes (b"PACK" + struct.pack ("<2i", 12 + len (body), len (head)) + body + head)


SCRIPT = ("debugmode 0\nhost_maxfps 1000\nhost_framerate 0.015\necho MENU\nmenu_campaign\n" + "wait\n" * 5 + "menu_main\n" + "wait\n" * 5 + "togglemenu\n"
	+ "map start\nmap q2:q2dm1\ncampaign 1\n" + "wait\n" * 5 + "film\n" + "wait\n" * 100 + "echo ONE\ngameplay_info\nsave one\n")
OUT = ("wait\n" * 1000 + "+attack\n" + "wait\n" * 20 + "-attack\nfilm\n" + "wait\n" * 100 + "echo TWO\ngameplay_info\n" + "wait\n" * 1000
	+ "+attack\n" + "wait\n" * 20 + "-attack\nfilm\nwait\nfilm\n" + "wait\n" * 20 + "echo OVER\ngameplay_info\nload one\n" + "wait\n" * 50 + "echo BACK\ngameplay_info\n")
AGAIN = "debugmode 0\nload one\n" + "wait\n" * 60 + "echo AGAIN\ngameplay_info\n"
END = "echo FINISHED\ntoggleconsole\nquit\n"


def check (exe, game, timeout, whole):
	with tempfile.TemporaryDirectory (prefix="upquake alone ") as temp:
		base = Path (temp)
		if whole:
			game = base / "game"
			make (game / "baseq2")
		saves = base / "user" / "quake2" / "baseq2"
		saves.mkdir (parents=True)
		env = dict (os.environ, SDL_AUDIODRIVER="dummy")
		if not (smoke.WINDOWS or smoke.MACOS):
			env["SDL_VIDEODRIVER"] = smoke.RENDERERS["glquake"]
		command = [str (exe), "-basedir", str (game), "-userdir", str (base / "user"), "-noudp", "-nojoy", "-window", "-novsync",
			"-width", "480", "-height", "270", "+exec", "smoke.cfg"]
		problem, output = smoke.run_script (command, base, saves, env, SCRIPT + (OUT if whole else "") + END, timeout)
		if not problem:
			problem, more = smoke.run_script (command, base, saves, env, AGAIN + END, timeout)
			output += more
		wanted = ["Playing Quake II by itself", "There's no Quake here to find start in", "q2:q2dm1 isn't a level of the campaign"]
		wanted += [f"{mark} \nQuake II's own game, in q2:{name}\n" for mark, name in [("ONE", "base1"), ("AGAIN", "base1")]
			+ ([("TWO", "base2, from there"), ("BACK", "base1")] if whole else [])]
		if whole:
			wanted += ["You've finished Quake II's campaign", "OVER \nQuake II's campaign isn't being played"]
		problem = problem or next ((f"it didn't say {text!r}" for text in wanted if text not in output), None)
		if not problem and not (saves / "config.cfg").is_file ():
			problem = "its settings weren't kept"
		if not problem and output.count ("FINISHED") != 2:
			problem = "it didn't finish"
		return problem, output


def main ():
	parser = argparse.ArgumentParser (description=__doc__)
	parser.add_argument ("--quake2", type=Path, help="Quake II installation, with baseq2/pak0.pak")
	parser.add_argument ("--build-dir", type=Path, default=smoke.HERE / "build")
	parser.add_argument ("--timeout", type=float, default=90)
	args = parser.parse_args ()
	exe = args.build_dir.resolve () / ("glquake" + (".exe" if smoke.WINDOWS else ""))
	failed = False
	for name, game in [("a generated Quake II", None)] + ([("the installed Quake II", args.quake2.resolve ())] if args.quake2 else []):
		problem, output = check (exe, game, args.timeout, not game)
		print (f"{'FAIL' if problem else 'PASS'} glquake from {name} alone" + (f": {problem}" if problem else ""))
		if problem:
			print ("\n".join (line for line in output.split ("\n") if not line.startswith (("PackFile", "FindFile")))[-16000:])
			failed = True
	raise SystemExit (failed)


if __name__ == "__main__":
	main ()
