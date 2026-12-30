#!/usr/bin/env python3
"""Fire a gun past a bot on a map of each game and check its flash: that it lights the place, that what stands
in it takes light away and never adds any, that r_maplights sets how bright it is on Quake III's,
with shadows or without, that it bounces off the walls (r_flashbounce) and only adds light by
that, and that the original look has none of it. Maps with every surface claimed by all their models, as
no sound one has, must run too. Shared lightmap texels must keep the map's own light. Needs all three games' files.
"""

import argparse
import concurrent.futures
import math
import struct
import subprocess
import tempfile
import zipfile
from pathlib import Path

import lighting_baseline as lighting

MAPS = (("dm6", 0), ("q2:q2dm1", 0), ("q3:q3dm1", 2))	# and which of its starts
BOUNCE = 100		# times as much as walls give back: a gun's flash is small, and most of it dark walls keep
SHOWN = 305		# of the 360 lines: above the status bar


def wait (n):
	return "wait\n" * n


def commands (name, start, args):
	x, y, z, _, yaw = lighting.starts (name, lighting.find_map (name, args))[start]
	at = (x + 80 * math.cos (math.radians (yaw)), y + 80 * math.sin (math.radians (yaw)))
	text = f"developer 0\nskill 0\ncrosshair 0\ncon_notifytime 0\nhost_framerate 0.0138889\nr_enhanced 1\ngameplay quake\nfraglimit 0\ntimelimit 0\nbotmatch 1 {name}\n"
	text += wait (400) + "r_bounceinfo\nr_lightinfo 0\nr_flashbounce 0\n" + "god\nimpulse 9\n" + wait (20) + "impulse 3\nchase_back 70\nchase_up 50\nchase_right 70\nchase_active 1\n"
	text += f"sv_botplace 1 {x:g} {y:g} {z:g} {yaw:g}\n" + wait (60) + "pause\n" + wait (2)
	# the same moment each time, before and in the flash
	text += "r_enhanced 1\nr_flashshadows 1\n" + wait (3) + f"screenshot\npause\n+attack\nsv_botplace 2 {at[0]:g} {at[1]:g} {z:g} {yaw + 180:g}\n" + wait (3)
	text += "pause\n" + wait (3) + "screenshot\nr_flashshadows 0\n" + wait (3) + "screenshot\n"
	text += "r_maplights 0\n" + wait (3) + "screenshot\nr_flashshadows 1\n" + wait (3) + "screenshot\nr_flashshadows 0\nr_maplights 0.5\nr_enhanced 0\n" + wait (3) + "screenshot\n"
	text += f"r_flashshadows 1\nr_flashbounce {BOUNCE}\n" + wait (3) + "screenshot\n"
	text += "r_enhanced 1\n" + wait (3) + "screenshot\nr_flashbounce 0\n" + wait (3) + "screenshot\n"
	return text + "pause\n-attack\necho FINISHED\ntoggleconsole\nquit\n"


def pixels (picture):
	"""The view of a TGA, blue, green, red"""
	width, height, bits = struct.unpack_from ("<HHB", picture, 12)
	size, start = bits // 8, 18 + picture[0]
	assert size == 3 and picture[2] == 2
	first = 0 if picture[17] & 32 else height - SHOWN
	return picture[start + first * width * 3 : start + (first + SHOWN) * width * 3]


def check (name, pictures):
	if len (pictures) != 9:
		return f"{len (pictures)} pictures of 9"
	before, shaded, plain, unlit, unlit_shaded, classic, classic_on, bounced, unbounced = map (pixels, pictures)
	flash = [sum (plain[c::3]) - sum (before[c::3]) for c in range (3)]
	if sum (flash) < 0.2 * len (plain) / 3:
		return f"the flash didn't light the place: {flash}"
	taken = [a - b for a, b in zip (plain, shaded)]
	if sum (t > 6 for t in taken) < 300:
		return "nothing was in its shadow"
	added = sum (t < -6 for t in taken)
	if added > 0.02 * len (taken):
		return f"shadows added light to {added} of {len (taken)}"
	if name.startswith ("q3:"):		# the baked maps, Quake's and Quake II's, keep Quake's flashes under the enhanced light
		for picture, how in ((unlit, "without shadows"), (unlit_shaded, "with shadows")):
			left = sum (picture) - sum (before)
			if left > 0.15 * sum (flash):
				return f"r_maplights 0 left {left / sum (flash):.0%} of the flash {how}"
	if sum (abs (a - b) > 1 for a, b in zip (classic, classic_on)) > 0.01 * len (classic):	# water moves while paused
		return "the setting changed the original look"
	gained = [a - b for a, b in zip (bounced, unbounced)]
	if sum (g > 4 for g in gained) < 0.005 * len (gained):
		return "its light didn't bounce"
	lost = sum (g < -4 for g in gained)
	if lost > 0.002 * len (gained):
		return f"bouncing took light from {lost} of {len (gained)}"
	return None


def claimed (bsp, models, size, first, surfaces, each):
	"""A map whose models all have all of its surfaces.  models and surfaces: which of its lumps"""
	bsp = bytearray (bsp)
	at, length = struct.unpack_from ("<2i", bsp, 8 + models * 8)
	total = struct.unpack_from ("<i", bsp, 8 + surfaces * 8 + 4)[0] // each
	for i in range (at, at + length, size):
		struct.pack_into ("<2i", bsp, i + first, 0, total)
	return bytes (bsp)


def shared (bsp):
	"""Make all lightmapped surfaces use the same texel."""
	bsp = bytearray (bsp)
	verts, size = struct.unpack_from ("<2i", bsp, 8 + 10 * 8)
	for i in range (verts, verts + size, 44):
		struct.pack_into ("<2f", bsp, i + 20, 0.5 / 128, 0.5 / 128)
	faces, size = struct.unpack_from ("<2i", bsp, 8 + 13 * 8)
	for i in range (faces, faces + size, 104):
		if struct.unpack_from ("<i", bsp, i + 28)[0] >= 0:
			struct.pack_into ("<i", bsp, i + 28, 0)
	return bytes (bsp)


def damaged (exe, args, temp):
	"""Run one of each game's, from copies of its folder that only link to the files: never to one of the
	names written here, which would write to the game's own"""
	own = ("pak9.pak", "zzclaimed.pk3")
	made = argparse.Namespace (**vars (args))
	for game, base in (("quake2", "baseq2"), ("quake3", "baseq3")):
		(temp / game / base).mkdir (parents=True)
		for path in (getattr (args, game) / base).resolve ().iterdir ():
			if path.name.lower () not in own:
				(temp / game / base / path.name).symlink_to (path)
		setattr (made, game, temp / game)
	bsp = claimed (lighting.find_map ("q2:base1", args), 13, 48, 40, 6, 20)
	entry = b"maps/claimed.bsp".ljust (56, b"\0") + struct.pack ("<2i", 12, len (bsp))
	with open (temp / "quake2/baseq2" / own[0], "xb") as pak:		# x: only ever a new file
		pak.write (b"PACK" + struct.pack ("<2i", 12 + len (bsp), 64) + bsp + entry)
	with zipfile.ZipFile (temp / "quake3/baseq3" / own[1], "x") as z:
		bsp = lighting.find_map ("q3:q3dm1", args)
		z.writestr ("maps/claimed.bsp", claimed (bsp, 7, 40, 24, 13, 104))
		z.writestr ("maps/shared.bsp", shared (bsp))
	failed = False
	for name in ("q2:claimed", "q3:claimed", "q3:shared"):
		text = f"developer 1\nr_enhanced 1\ngameplay quake\nmap {name}\n" + wait (60) + "r_bounceinfo\nr_lightinfo 0\necho FINISHED\ntoggleconsole\nquit\n"
		try:
			log = lighting.run (exe, made, (name, "enhanced"), text, None)[0]
			expected = "Enhanced lighting: " if name.startswith ("q2:") else "surfaces keep the map's own"
			problem = None if expected in log else "its light was never worked out"
			if name == "q3:shared" and ("flat walls:" in log or "curves:" in log):
				problem = "baked over a shared texel"
		except (Exception, SystemExit) as e:
			problem = str (e)[:300]
		what = "shared lightmap" if name == "q3:shared" else "surfaces claimed over and over"
		print (f"{'FAIL' if problem else 'PASS'} {what}, {name}" + (f": {problem}" if problem else ""))
		failed |= bool (problem)
	return failed


def main ():
	parser = argparse.ArgumentParser (description=__doc__)
	parser.add_argument ("--data", type=Path, required=True)
	parser.add_argument ("--quake2", type=Path, required=True)
	parser.add_argument ("--quake3", type=Path, required=True)
	parser.add_argument ("--build-dir", type=Path, default=Path (__file__).resolve ().parent.parent / "build")
	parser.add_argument ("--timeout", type=float, default=90)
	args = parser.parse_args ()
	exe, failed = args.build_dir.resolve () / "glquake", False
	with tempfile.TemporaryDirectory (prefix="upquake-flash-") as temp:
		clock = Path (temp) / "clock.so"		# the same time passes each frame
		subprocess.run (["cc", "-shared", "-fPIC", "-O1", "-o", str (clock), "-xc", "-", "-ldl"], input=lighting.CLOCK.encode (), check=True)
		with concurrent.futures.ThreadPoolExecutor () as pool:
			played = list (pool.map (lambda at: lighting.run (exe, args, (at[0], "enhanced"), commands (*at, args), clock)[1], MAPS))
		failed |= damaged (exe, args, Path (temp))
	for (name, _), pictures in zip (MAPS, played):
		problem = check (name, pictures)
		print (f"{'FAIL' if problem else 'PASS'} a flash on {name}" + (f": {problem}" if problem else ""))
		failed |= bool (problem)
	raise SystemExit (failed)


if __name__ == "__main__":
	main ()
