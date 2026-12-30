#!/usr/bin/env python3
"""Look at the fog Quake III's maps are made with, the sun's shafts on them, the mist over Quake II's and III's pools, and
the light gathered under III's water. Each has to be there. Fog is in the original look too, and only ever draws the map
toward its own color; a map without any has none. Shafts only add light. The original look has none of the rest. From
inside, Quake III's water is its own color. Needs all three games' files.
"""

import argparse
import concurrent.futures
import subprocess
import tempfile
from pathlib import Path

import flash_smoke
import lighting_baseline as lighting

wait = flash_smoke.wait
START = ("developer 0\nskill 0\ncrosshair 0\ncon_notifytime 0\nhost_framerate 0.0138889\nfraglimit 0\ntimelimit 0\nr_drawviewmodel 0\n"
	"deathmatch 0\nshowpause 0\nr_contactshadows 0\n")

# the map, where from and which way (pitch, yaw), and what's set before each picture
FOG = ("r_enhanced 0\nr_fogvolumes 0", "r_fogvolumes 1", "r_enhanced 1", "r_fogvolumes 0")
SHAFTS = ("r_enhanced 1\nr_sunshafts 0", "r_sunshafts 1", "r_enhanced 0", "r_sunshafts 0")
# in two runs, without it and with: water moves from one picture to the next, but the same in each run
POOLS = ("r_enhanced 1", "r_enhanced 0")
MIST, CAUSTICS = ("r_poolmist",) + POOLS, ("r_caustics",) + POOLS
VIEWS = {
	"over q3ctf1's fog": ("q3:q3ctf1", (768, -230, 74, 0, 270), FOG),
	"in q3dm9's fog": ("q3:q3dm9", (104, 880, -56, 0, 270), FOG),
	"q3dm17, which has none": ("q3:q3dm17", (288, 672, 400, 20, 0), FOG),
	"q3dm7's shafts": ("q3:q3dm7", None, SHAFTS),
	"q3dm8's shafts": ("q3:q3dm8", None, SHAFTS),
	"q2dm2's mist": ("q2:q2dm2", (128, -192, 52, 25, 0), MIST),
	"q3dm12's mist": ("q3:q3dm12", (224, -1450, -190, 30, 90), MIST),
	"q3tourney4's, over slime": ("q3:q3tourney4", (0, -250, 110, 25, 90), MIST),
	"q3dm12's caustics": ("q3:q3dm12", (224, -1450, -190, 30, 90), CAUSTICS),
	"q3ctf2's caustics": ("q3:q3ctf2", (300, -280, 190, 30, 90), CAUSTICS),
	"under q3dm12's water": ("q3:q3dm12", (224, -1450, -330, 30, 90), ("r_enhanced 1",)),
}
TOWARD = {"q3:q3dm7": (-24, 220), "q3:q3dm8": (-27, 165)}		# the sun, from the first start
COLOR = {"over q3ctf1's fog": (0.78, 0.729, 0.729), "in q3dm9's fog": (0.1, 0.11, 0.55)}		# blue, green, red


def commands (name, at, settings, args):
	if not at:
		x, y, z, _, _ = lighting.starts (name, lighting.find_map (name, args))[0]
		at = (x, y, z) + TOWARD[name]
	text = START + f"gameplay quake\nmap {name}\n" + wait (100) + "god\nnotarget\nnoclip\nsv_setpos " + " ".join (f"{v:g}" for v in at) + "\n" + wait (40) + "pause\n"
	for setting in settings:
		text += setting + "\n" + wait (40) + "screenshot\n"
	return text + "pause\necho FINISHED\ntoggleconsole\nquit\n"


def changed (a, b, by=4):
	"""How many samples are brighter in b, and darker"""
	return sum (y - x > by for x, y in zip (a, b)), sum (x - y > by for x, y in zip (a, b))


def check (what, settings, pictures):
	if len (settings) == 1:
		if len (pictures) != 1:
			return "no picture"
		seen = flash_smoke.pixels (pictures[0])
		blue, red = (sum (seen[c::3]) for c in (0, 2))
		return None if blue > red else f"its murk isn't the water's own blue: {blue} of that, {red} of red"
	if settings[1:] == POOLS and len (pictures) == 4:
		pictures = [pictures[i] for i in (0, 2, 3, 1)]		# as the others are: without, with, then the original look
	if len (pictures) != 4:
		return f"{len (pictures)} pictures of 4"
	a, b, c, d = map (flash_smoke.pixels, pictures)
	if settings is FOG:
		if what not in COLOR:
			found = sum (changed (a, b)) + sum (changed (c, d))
			return f"{found} samples differ with fog" if found else None
		for clear, fogged, look in ((a, b, "original"), (d, c, "enhanced")):
			if sum (changed (clear, fogged)) < 30000:
				return f"no fog in the {look} look: {sum (changed (clear, fogged))} samples differ"
			# each is between what was there and the fog's own color
			wrong = sum (not min (x, COLOR[what][i % 3] * 255) - 8 <= y <= max (x, COLOR[what][i % 3] * 255) + 8 for i, (x, y) in enumerate (zip (clear, fogged)))
			if wrong > 0.002 * len (clear):
				return f"{wrong} samples of the {look} look aren't between the map's color and the fog's"
		return None
	more, less = changed (a, b)
	if more < (5000 if settings is CAUSTICS else 20000):
		return f"nothing there: {more} samples brighter"
	if settings is SHAFTS and less > 0.002 * len (a):
		return f"shafts took light from {less} samples"
	if sum (changed (c, d, 1)) > 0.002 * len (c):
		return f"the original look has it: {sum (changed (c, d, 1))} samples differ"
	return None


def look (exe, args, clock, view):
	name, at, settings = view
	runs = [(f"{settings[0]} {on}\n{settings[1]}", settings[2]) for on in (0, 1)] if settings[1:] == POOLS else [settings]
	return [p for s in runs for p in lighting.run (exe, args, (name, "enhanced"), commands (name, at, s, args), clock)[1]]


def main ():
	parser = argparse.ArgumentParser (description=__doc__)
	parser.add_argument ("--data", type=Path, required=True)
	parser.add_argument ("--quake2", type=Path, required=True)
	parser.add_argument ("--quake3", type=Path, required=True)
	parser.add_argument ("--build-dir", type=Path, default=Path (__file__).resolve ().parent.parent / "build")
	parser.add_argument ("--timeout", type=float, default=90)
	args = parser.parse_args ()
	exe, failed = args.build_dir.resolve () / "glquake", False
	with tempfile.TemporaryDirectory (prefix="upquake-environment-") as temp:
		clock = Path (temp) / "clock.so"		# the same time passes each frame
		subprocess.run (["cc", "-shared", "-fPIC", "-O1", "-o", str (clock), "-xc", "-", "-ldl"], input=lighting.CLOCK.encode (), check=True)
		with concurrent.futures.ThreadPoolExecutor () as pool:
			seen = list (pool.map (lambda v: look (exe, args, clock, v), VIEWS.values ()))
	for (what, (_, _, settings)), pictures in zip (VIEWS.items (), seen):
		problem = check (what, settings, pictures)
		print (f"{'FAIL' if problem else 'PASS'} {what}" + (f": {problem}" if problem else ""))
		failed |= bool (problem)
	raise SystemExit (failed)


if __name__ == "__main__":
	main ()
