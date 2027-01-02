#!/usr/bin/env python3
"""Look at maps of Quake's and Quake II's from where players come in, with the enhanced look off and on: where the map's own
light leaves it black, enhanced lighting mustn't fill it in, and over all it mustn't be much darker or brighter. (Quake III's
are checked by quake3_smoke.py.) Needs both games' files.
"""

import argparse
import concurrent.futures
import os
import struct
import tempfile
from pathlib import Path

import lighting_baseline as lighting
import smoke

MAPS = ("e1m1", "e1m3", "dm3", "dm4", "q2:q2dm1", "q2:q2dm8", "q2:fact1")
BLACK = 6			# of 255
FILLED = 12
MOST = 0.02			# of what's black
TIMES = (0.75, 1.25)	# as bright over all


def brightness (picture):
	"""Of each pixel of a TGA, without what's written over its top and bottom"""
	width, height, bits = struct.unpack_from ("<HHB", picture, 12)
	assert bits == 24 and picture[2] == 2
	row, start = width * 3, 18 + picture[0]
	shown = picture[start + height // 8 * row : start + height * 7 // 8 * row]
	return [(b * 11 + g * 59 + r * 30) // 100 for b, g, r in zip (shown[::3], shown[1::3], shown[2::3])]


def look (name, args):
	spots = lighting.starts (name, lighting.find_map (name, args))
	text = ("debugmode 0\nhost_maxfps 72\nhost_framerate 0.0139\ncrosshair 0\nr_drawviewmodel 0\nr_drawentities 0\nscr_showfps 0\nviewsize 120\n"
		"gameplay quake\ndeathmatch 1\n" + f"map {name}\n" + "wait\n" * 100 + "god\nnotarget\nnoclip\n")
	for enhanced in (0, 1):
		text += f"r_enhanced {enhanced}\n" + "wait\n" * 40
		for x, y, z, _, yaw in spots:
			text += f"sv_setpos {x:g} {y:g} {z + 22:g} 0 {yaw:g}\n" + "wait\n" * 6 + "screenshot\nwait\n"
	with tempfile.TemporaryDirectory (prefix="upquake-dark-") as folder:
		base = Path (folder)
		smoke.stage (base / "id1", smoke.content (args.data)["id1"])
		command = [str (args.build_dir.resolve () / ("glquake" + (".exe" if smoke.WINDOWS else ""))), "-basedir", folder, "-quake2dir", str (args.quake2),
			"-userdir", str (base / "user"), "-noudp", "-nojoy", "-window", "-novsync", "-width", "640", "-height", "360", "+exec", "smoke.cfg"]
		problem, output = smoke.run_script (command, base, base / "id1", dict (os.environ, SDL_AUDIODRIVER="dummy", SDL_VIDEODRIVER=smoke.RENDERERS["glquake"]), text + "echo FINISHED\ntoggleconsole\nquit\n", args.timeout)
		pictures = [brightness (p.read_bytes ()) for p in sorted (base.rglob ("quake*.tga"))]
	if problem:
		return problem
	if len (pictures) != 2 * len (spots):
		return f"{len (pictures)} pictures of {2 * len (spots)}"
	return compare (pictures[:len (spots)], pictures[len (spots):])


def compare (classic, enhanced):
	black = filled = 0
	sums = [0, 0]
	for a, b in zip (classic, enhanced):
		for p, q in zip (a, b):
			sums[0] += p
			sums[1] += q
			if p < BLACK:
				black += 1
				filled += q > FILLED
	if black < 1000:
		return f"only {black} samples of it are black"
	told = f"{filled / black:.1%} of what's black is filled in, and it's {sums[1] / sums[0]:.2f} times as bright"
	print (told)
	return None if filled <= MOST * black and TIMES[0] < sums[1] / sums[0] < TIMES[1] else told


def main ():
	parser = argparse.ArgumentParser (description=__doc__)
	parser.add_argument ("--data", type=Path, required=True)
	parser.add_argument ("--quake2", type=Path, required=True)
	parser.add_argument ("--build-dir", type=Path, default=Path (__file__).resolve ().parent.parent / "build")
	parser.add_argument ("--timeout", type=float, default=90)
	parser.add_argument ("--jobs", type=int, default=4, help="games at once: they share the graphics card")
	args = parser.parse_args ()
	failed = 0
	with concurrent.futures.ThreadPoolExecutor (args.jobs) as pool:
		for name, problem in zip (MAPS, pool.map (lambda name: look (name, args), MAPS)):
			print (f"{'FAIL' if problem else 'PASS'} the dark of {name}" + (f": {problem}" if problem else ""), flush=True)
			failed += bool (problem)
	raise SystemExit (failed > 0)


if __name__ == "__main__":
	main ()
