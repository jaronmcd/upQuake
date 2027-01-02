#!/usr/bin/env python3
"""Look at the fog Quake III's maps are made with, the sun's shafts on them, the mist over Quake II's and III's pools, and
the light gathered under III's water, lamps' and flashes' light in both games' water, the light along lightning, and the
glow round lamps, and what its mirrors and portals show. Each has to be there. Fog is in
the original look too, and only ever draws the map toward its own color; a map without any has none. Shafts only add light. The original look has none of the rest. From
inside, Quake III's water is its own color. Its surface, slime's and lava's are drawn as Quake's are unless that's turned off. Needs all three games' files.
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
MIST, CAUSTICS, LAMPS = ("r_poolmist",) + POOLS, ("r_caustics",) + POOLS, ("r_waterlight",) + POOLS
PIXELS = ("r_enhanced 1\nr_waterpixels 1\nr_lamppulse 0\nr_waterlight 0\nfreeze",
	"r_waterpixels 4", "toggleenhanced", "r_waterpixels 1")
RESOLUTION = (PIXELS[0] + "\nr_waterpixels 0", "r_waterpixels 1", "r_waterpixels 2", "r_waterpixels 4")
WATERLIGHTMAP = ("r_enhanced 1\nr_lamppulse 0\nr_waterlight 1\nr_watertexture 0.3\nr_murk 1\nr_liquids 1\nr_caustics 1\nfreeze",
	"r_watertexture 0", "r_liquids 0")
WATERPULSE = ("r_enhanced 1\nr_lamppulse 0\nr_waterlight 1.5\nfreeze", "r_lamppulse 1", "r_lamppulse 0")
# Freeze the view of the floor. Halving the focus strength as the swell
# doubles keeps the fine ripples identical except for the surface warp.
SWELL = ("r_enhanced 1\nr_waterwarp 0\nr_waterwaves 1\nr_caustics 1\nfreeze",
	"r_waterwaves 2\nr_caustics 0.5", "r_caustics 0", "r_waterwaves 1")
FOCUS = ("r_enhanced 1\nr_waterquality 3\nr_waterwarp 0\nr_lamppulse 0\nr_waterlight 1.5\nr_caustics 1.5\nfreeze",
	"r_caustics 0")
SURFACE = ("r_liquids",) + POOLS
COVER = ("r_dynshadows",) + POOLS
FLARES = ("r_lightflares",) + POOLS
PORTALS = ("r_enhanced 1\nr_reflections 0", "r_reflections 2", "r_reflections 1", "r_enhanced 0")
# in two runs, the water first drawn once its light has come, and before: by then it's the same
LATE = ("r_liquids 0", "r_liquids 1")
# in two runs, without mist and with: by the map's own light, then by the new alone, which is dimmer over that pool
MISTLIGHT = ("r_bakedquake3 1", "r_bakedquake3 0")
# in two runs as well, without light in the water and with: before a shot and at it
FLASH = ("r_enhanced 1", "+attack\nwait\nwait\n-attack")
BOLT = ("r_enhanced 1", "+attack\n" + "wait\n" * 6 + "-attack")		# the same, by the pulse lightning sends through it from over it
VIEWS = {
	"over q3ctf1's fog": ("q3:q3ctf1", (768, -230, 74, 0, 270), FOG),
	"in q3dm9's fog": ("q3:q3dm9", (104, 880, -56, 0, 270), FOG),
	"q3dm17, which has none": ("q3:q3dm17", (288, 672, 400, 20, 0), FOG),
	"q3dm7's shafts": ("q3:q3dm7", None, SHAFTS),
	"q3dm8's shafts": ("q3:q3dm8", None, SHAFTS),
	"q2dm2's mist": ("q2:q2dm2", (128, -192, 52, 25, 0), MIST),
	"q3dm12's mist": ("q3:q3dm12", (224, -1450, -190, 30, 90), MIST),
	"q3tourney4's, over slime": ("q3:q3tourney4", (0, -250, 110, 25, 90), MIST),
	"e1m4 water pixels": ("e1m4", (720, 1500, 540, 60, 90), PIXELS),
	"q2dm5 water pixels": ("q2:q2dm5", (-944, 900, 60, 40, 90), PIXELS),
	"q3dm12 water pixels": ("q3:q3dm12", (224, -1450, -190, 30, 90), PIXELS),
	"q3dm12 water pixels at the drain": ("q3:q3dm12", (140, -463, -178, 22, 279), RESOLUTION),
	"q3dm12 water lighting at the drain": ("q3:q3dm12", (244, -904, -158, 22, 98), WATERLIGHTMAP),
	"q3dm12 water after a lamp pulse": ("q3:q3dm12", (276, -647, -234, 21, 119), WATERPULSE),
	"q3dm12's caustics": ("q3:q3dm12", (224, -1450, -190, 30, 90), CAUSTICS),
	"q3dm12's caustics under the ledge": ("q3:q3dm12", (212, -2095, -292, 78, 270), FOCUS),
	"q3ctf2's caustics": ("q3:q3ctf2", (200, -100, 150, 25, 120), CAUSTICS),
	"q2dm5's caustics follow the swell": ("q2:q2dm5", (-944, 900, -100, 65, 90), SWELL),
	"lamps in q2dm5's water": ("q2:q2dm5", (-944, 900, -100, 0, 90), LAMPS),
	"lamps in q3dm8's water": ("q3:q3dm8", (500, 1080, -60, 25, 0), LAMPS),
	"a shot in q2dm5's water": ("q2:q2dm5", (-944, 900, -100, 0, 90), FLASH),
	"a shot in q3dm8's water": ("q3:q3dm8", (500, 1080, -60, 25, 0), FLASH),
	"lightning into q2dm5's water": ("q2:q2dm5", (-944, 900, 60, 40, 90), BOLT),
	"lightning into q3dm8's water": ("q3:q3dm8", (500, 1080, 30, 30, 90), BOLT),
	"q3dm12's surface": ("q3:q3dm12", (224, -1450, -190, 30, 90), SURFACE),
	"q3ctf2's surface": ("q3:q3ctf2", (200, -100, 150, 25, 120), SURFACE),
	"q3dm12's surface from below": ("q3:q3dm12", (224, -1450, -330, -30, 90), SURFACE),
	"q3dm7's lava": ("q3:q3dm7", (64, -960, -330, 25, 60), SURFACE),
	"q3dm7's bridge over lava": ("q3:q3dm7", (110, -789, -276, 25, 0), COVER),
	"q3dm15's lava": ("q3:q3dm15", (-64, -2112, -234, 25, 60), SURFACE),
	"lightning along q3dm7's hall": ("q3:q3dm7", (1260, -760, -100, 0, 270), BOLT),
	"q3dm7's lamps": ("q3:q3dm7", (1260, -760, -100, -10, 270), FLARES),
	"q3dm12's lamps": ("q3:q3dm12", (100, -1750, 400, 10, 180), FLARES),
	"base1's lamps": ("q2:base1", None, FLARES),
	"start's fires": ("start", None, FLARES),
	"q3dm0's mirror": ("q3:q3dm0", (-1152, -1240, 30, 0, 270), PORTALS),
	"q3dm8's mirror in a ceiling": ("q3:q3dm8", (1088, -60, 120, -50, 270), PORTALS),
	"q3dm7's portal": ("q3:q3dm7", (1078, -932, -400, 0, 90), PORTALS),
	"q3dm11's portal": ("q3:q3dm11", (60, -128, -80, 0, 0), PORTALS),
	"q3dm11's slime": ("q3:q3dm11", (752, -588, 74, 35, 90), SURFACE),
	"q3ctf2's surface, there before its light": ("q3:q3ctf2", (200, -100, 150, 25, 120), LATE),
	"q3dm12's mist, as its light changes": ("q3:q3dm12", (224, -1450, -190, 30, 90), MISTLIGHT),
	"under q3dm12's water": ("q3:q3dm12", (224, -1450, -330, 30, 90), ("r_enhanced 1",)),
}
TOWARD = {"q3:q3dm7": (-24, 220), "q3:q3dm8": (-27, 165)}		# the sun, from the first start
COLOR = {"over q3ctf1's fog": (0.78, 0.729, 0.729), "in q3dm9's fog": (0.1, 0.11, 0.55)}		# blue, green, red


def late (name, at, first):
	"""Its lamps held steady, as they're elsewhere in their pulse once the two runs have waited differently"""
	return START + f"r_enhanced 1\nr_lamppulse 0\nr_caustics 0\nr_waterlight 0\nr_liquids {first}\ngameplay quake\nmap {name}\n" + wait (60) + (
		"god\nnotarget\nnoclip\nsv_setpos " + " ".join (f"{v:g}" for v in at) + "\n" + wait (40) + "r_lightinfo 0\n" + wait (250)
		+ "r_liquids 1\n" + wait (60) + "screenshot\necho FINISHED\ntoggleconsole\nquit\n")


def commands (name, at, settings, args):
	if not at and name in TOWARD:
		x, y, z, _, _ = lighting.starts (name, lighting.find_map (name, args))[0]
		at = (x, y, z) + TOWARD[name]
	text = START + f"gameplay quake\nmap {name}\n" + wait (100) + "god\nnotarget\nnoclip\n" + ("sv_setpos " + " ".join (f"{v:g}" for v in at) + "\n" if at else "") + wait (40) + "pause\n"
	if "attack" in settings[-1]:
		weapon = "8" if "r_beamlight" in settings[0] else "7"
		text += settings[0] + "\nr_weaponfx 1\nr_lightinfo 0\nr_waterlightinfo wait\nr_splashes 0\npause\nimpulse 9\n" + wait (10)
		text += f"impulse {weapon}\n" + wait (70) + "screenshot\n" + settings[1] + "\n" + wait (2) + "screenshot\npause\n"
	else:
		for setting in settings:
			text += setting + "\n"
			if "r_enhanced 1" in setting:
				text += "r_lightinfo 0\n"		# waits for the light worked out in the background
			if "r_waterlight" in setting:
				text += "r_waterlightinfo wait\n"
			# Restore the steady light immediately after the volume upload.
			# Both water faces update their 17-wide RGB patches that frame.
			text += wait (1 if settings is WATERPULSE and setting == settings[1] else 40) + "screenshot\n"
	return text + "pause\necho FINISHED\ntoggleconsole\nquit\n"


def changed (a, b, by=4):
	"""How many samples are brighter in b, and darker"""
	return sum (y - x > by for x, y in zip (a, b)), sum (x - y > by for x, y in zip (a, b))


def check (what, settings, pictures):
	if settings is WATERPULSE:
		if len (pictures) != 3:
			return f"{len (pictures)} pictures of 3"
		steady, pulse, restored = map (flash_smoke.pixels, pictures)
		lit, left = sum (changed (steady, pulse)), sum (changed (steady, restored))
		if lit < 100 or left > 0.002 * len (steady):
			return f"{lit} samples changed during the pulse, {left} still different afterwards"
		return None
	if settings is FOCUS:
		if len (pictures) != 2:
			return f"{len (pictures)} pictures of 2"
		# Subtract the unlit frame so the concrete texture doesn't count
		# as fine lines. Look across the shadow and into the lit floor.
		lit, plain = map (flash_smoke.pixels, pictures)
		def contrast (left, right):
			values = []
			for row in range (flash_smoke.SHOWN-190, flash_smoke.SHOWN-95):
				start = (row * lighting.SIZE[0] + left) * 3
				values.extend (abs (lit[i] - plain[i]) for i in range (start+1, start+3*(right-left), 3))
			return sum (values) / len (values)
		shadow, edge, floor = contrast (125, 155), contrast (185, 205), contrast (300, 530)
		if not (shadow < edge < 0.6 * floor and 3 < floor < 18):
			return f"caustic contrast in shadow {shadow:.2f}, edge {edge:.2f}, floor {floor:.2f}"
		return None
	if settings is WATERLIGHTMAP:
		if len (pictures) != 3:
			return f"{len (pictures)} pictures of 3"
		# The channel floor above the drain is much brighter than the left
		# wall. Depth tinting can dim it, but the contrast should survive
		# even when the moving texture is turned down.
		def patch (image, x, y):
			total = 0
			for row in range (flash_smoke.SHOWN-y-50, flash_smoke.SHOWN-y):
				start = (row * lighting.SIZE[0] + x) * 3
				total += sum (image[start:start+64*3])
			return total / (64 * 50 * 3)
		images = list (map (flash_smoke.pixels, pictures))
		original = patch (images[2], 299, 185)
		for image in images[:2]:
			floor, wall = patch (image, 299, 185), patch (image, 104, 235)
			if not (0.65 * original < floor < 1.2 * original and floor > 1.3 * wall):
				return f"channel floor {floor:.1f}, wall {wall:.1f}, original floor {original:.1f}"
		return None
	if settings is MISTLIGHT:
		if len (pictures) != 4:
			return f"{len (pictures)} pictures of 4"
		clear, clearnew, misty, mistynew = map (flash_smoke.pixels, pictures)
		own, new = (sum (y - x for x, y in zip (*pair)) for pair in ((clear, misty), (clearnew, mistynew)))
		return None if 0 < new and abs (new - own) > 0.05 * own else f"it kept the light it first had: it adds {new} by the new light, {own} by the map's"
	if settings is LATE:
		if len (pictures) != 2:
			return f"{len (pictures)} pictures of 2"
		found = sum (changed (*map (flash_smoke.pixels, pictures), 2))
		return f"it kept the light it first had: {found} samples differ" if found else None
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
	if settings is RESOLUTION:
		# At this distance the 256x256 texture's individual texels mostly
		# filter out. A fixed 64x64 grid already looks coarse at setting 1.
		fine, medium, coarse = [sum (abs (x - y) for x, y in zip (a, frame)) for frame in (b, c, d)]
		if not (fine < medium < coarse and 5 * fine < coarse):
			return f"water pixels 1, 2, 4 differ from filtered by {fine}, {medium}, {coarse}"
		return None
	if settings is PIXELS:
		moved, control = sum (changed (a, b, 1)), sum (changed (c, d, 1))
		if control > 0.002 * len (c):
			return f"water pixels changed classic mode: {control} samples"
		return None if moved > 1000 else f"water pixels barely changed enhanced mode: {moved} samples"
	if settings is SWELL:
		moved, control = sum (changed (a, b)), sum (changed (c, d))
		if control > 0.002 * len (c):
			return f"the floor changed with caustics off: {control} samples"
		return None if moved > 5000 else f"the swell left the caustics in place: {moved} samples changed"
	if settings is COVER:
		# Looking along the pool with the deck above the frame. Compare the
		# red channel below the deck and on either side in the same animation frame.
		def red (image, x, top, bottom):
			total = 0
			for row in range (flash_smoke.SHOWN-bottom, flash_smoke.SHOWN-top):
				start = (row * lighting.SIZE[0] + x) * 3
				total += sum (image[start+2:start+30*3:3])
			return total
		for x, top, bottom, low, high in (
			(230, 190, 240, 0.97, 1.03), (310, 190, 240, 0.6, 0.9), (400, 190, 240, 0.97, 1.03),
			(310, 149, 155, 0.7, 0.97),		# stone at the far edge of the pool
		):
			before, after = (red (image, x, top, bottom) for image in (a, b))
			if not low * before < after < high * before:
				return f"unexpected brightness at ({x}, {top}): {before} to {after}"
		if sum (changed (c, d, 1)) > 0.002 * len (c):
			return "the bridge shadow changed the original look"
		return None
	if settings is BOLT:
		more, less = changed (b, d)		# (by its light the pattern on the bottom is sharper too, so a little darker between its lines)
		return None if sum (changed (a, c, 1)) < 0.002 * len (a) and sum (changed (b, d, 1)) > 5000 and more > 300 and more > 3 * less else f"no pulse: {more} samples brighter, {less} darker"
	if settings is PORTALS:
		for shown, look in ((b, "whole"), (c, "at half its size"), (d, "in the original look")):
			if changed (a, shown, 8)[0] < 0.02 * len (a):
				return f"it shows nothing {look}: {changed (a, shown, 8)[0]} samples brighter than black"
		return None if sum (changed (b, c, 24)) < 0.05 * len (a) else f"it shows something else at half its size: {sum (changed (b, c, 24))} samples differ"
	if settings is FLASH:
		still, shot = (sum (max (y - x, 0) for x, y in zip (*pair)) for pair in ((a, c), (b, d)))
		return None if shot > 1.2 * still and shot > 100000 else f"it lights the water no more than the lamps do: {shot}, {still} before"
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
	if settings is SURFACE:
		more += less
	if settings is FLARES:		# faint, and only light
		more, less = changed (a, b, 1)
		most = max (y - x for x, y in zip (a, b))
		if more < 300 or less or most > 90 or more > 0.2 * len (a):
			return f"{more} samples brighter by at most {most}, {less} darker"
		more = 20000
	if more < (5000 if settings is CAUSTICS else 20000):
		return f"nothing there: {more} samples brighter"
	if settings is SURFACE and what.endswith ("slime"):		# as shallow as it is, no floor shows through it
		was, now = (sum (p[1::3]) - sum (p[2::3]) for p in (a, b))
		if not 0.6 * was < now < 1.6 * was:
			return f"it isn't as green as id's: {now} against {was}"
	if settings is SHAFTS and less > 0.002 * len (a):
		return f"shafts took light from {less} samples"
	if sum (changed (c, d, 1)) > 0.002 * len (c):
		return f"the original look has it: {sum (changed (c, d, 1))} samples differ"
	return None


def look (exe, args, clock, view):
	name, at, settings = view
	if settings is LATE:
		return [lighting.run (exe, args, (name, "enhanced"), late (name, at, first), clock)[1][0] for first in (0, 1)]
	if settings is MISTLIGHT:
		runs = [(f"r_poolmist {on}\nr_lamppulse 0\nr_enhanced 1\n{settings[0]}", settings[1]) for on in (0, 2)]
	elif settings is COVER:
		runs = [(f"viewsize 120\nr_lamppulse 0\nr_drawentities 0\n{settings[0]} {on}\n{settings[1]}", settings[2]) for on in (0, 1)]
	elif settings[1:] == POOLS:
		runs = [(f"{settings[0]} {on}\n{settings[1]}", settings[2]) for on in (0, 1)]
	elif settings in (FLASH, BOLT):
		control = "r_beamlight" if settings is BOLT else "r_waterlight"
		runs = [(f"{control} {on}\n{settings[0]}", settings[1]) for on in (0, 1)]
	else:
		runs = [settings]
	return [p for s in runs for p in lighting.run (exe, args, (name, "enhanced"), commands (name, at, s, args), clock)[1]]


def main ():
	parser = argparse.ArgumentParser (description=__doc__)
	parser.add_argument ("--data", type=Path, required=True)
	parser.add_argument ("--quake2", type=Path, required=True)
	parser.add_argument ("--quake3", type=Path, required=True)
	parser.add_argument ("--build-dir", type=Path, default=Path (__file__).resolve ().parent.parent / "build")
	parser.add_argument ("--timeout", type=float, default=90)
	parser.add_argument ("--jobs", type=int, default=4, help="games at once: they share the graphics card")
	parser.add_argument ("--only", default="", help="just the views with this in their names")
	args = parser.parse_args ()
	views = {what: view for what, view in VIEWS.items () if args.only in what}
	if not views:
		parser.error (f"no view matches {args.only!r}")
	exe, failed = args.build_dir.resolve () / "glquake", False
	with tempfile.TemporaryDirectory (prefix="upquake-environment-") as temp:
		clock = Path (temp) / "clock.so"		# the same time passes each frame
		subprocess.run (["cc", "-shared", "-fPIC", "-O1", "-o", str (clock), "-xc", "-", "-ldl"], input=lighting.CLOCK.encode (), check=True)
		with concurrent.futures.ThreadPoolExecutor (args.jobs) as pool:
			seen = list (pool.map (lambda v: look (exe, args, clock, v), views.values ()))
	for (what, (_, _, settings)), pictures in zip (views.items (), seen):
		problem = check (what, settings, pictures)
		print (f"{'FAIL' if problem else 'PASS'} {what}" + (f": {problem}" if problem else ""))
		failed |= bool (problem)
	raise SystemExit (failed)


if __name__ == "__main__":
	main ()
