#!/usr/bin/env python3
"""Stand a bot in the light on Quake II's and III's maps and check the shadows it casts from the map's own lamps and sun:
that there are some, that they only ever take light away, and that the original look has none. Then hold one over another
player, and over an item, and check that they're in its shadow. And that Quake III's items, its players without rigs, and
its rockets and grenades cast their own, and a BFG's ball, which is only light, none. Needs all three games' files.
"""

import argparse
import concurrent.futures
import math
import subprocess
import tempfile
from pathlib import Path

import flash_smoke
import lighting_baseline as lighting

MAPS = (("q2:q2dm8", 3), ("q3:q3dm1", 2), ("q3:q3dm17", 2))		# and which of its starts.  q3dm17's is the sun's
# who's under a bot: a player at one of the map's starts, or an item, in each way that models are drawn
UNDER = (("q2:q2dm8", "quake", 1), ("q2:q2dm8", "quake3", 2), ("q3:q3dm1", "quake", 0), ("q3:q3dm1", "quake3", 0),
	("q3:q3dm1", "quake2", (672, 1288, 16)), ("q3:q3dm17", "quake3", (288, 672, 344)))		# its large health, and its rocket launcher
# what casts with nobody else there: an item, and a player that gl_ragdoll.c doesn't have
ALONE = (("q3:q3dm17", "quake3", (288, 672, 344)), ("q3:q3dm17", "quake3", 0), ("q2:q2dm8", "quake3", 3))
# fired from one of the starts: the weapon, for how long it flies, and the fewest samples of the map its shadow darkens
FIRED = (("q3:q3dm17", 0, "rocket", 8, 70), ("q3:q3dm17", 0, "grenade", 12, 300), ("q3:q3dm17", 0, "BFG", 3, 0), ("q2:q2dm2", 1, "grenade", 14, 3000))
IMPULSE = {"grenade": 4, "rocket": 5, "BFG": 9}
wait = flash_smoke.wait
ARRIVE = "addbot\n" + wait (40)		# back when it's wanted
START = "developer 0\nskill 0\ncrosshair 0\ncon_notifytime 0\nhost_framerate 0.0138889\nfraglimit 0\ntimelimit 0\n"
LOOK = "r_enhanced 1\nr_contactshadows 0\nr_flashshadows 0\n"


def match (name, gameplay):
	"""A bot comes once it knows its way about, and shoots the player: there's no "god" in a deathmatch.
	So it's sent away again, and the player brought back if it has killed them"""
	return START + f"gameplay {gameplay}\nbotmatch 1 {name}\n" + wait (900) + "removebot\n" + wait (130) + "+attack\n" + wait (5) + "-attack\n" + \
		wait (30) + LOOK


def commands (name, start, args):
	x, y, z, _, yaw = lighting.starts (name, lighting.find_map (name, args))[start]
	at = (x + 80 * math.cos (math.radians (yaw)), y + 80 * math.sin (math.radians (yaw)))
	text = match (name, "quake") + "chase_back 70\nchase_up 50\nchase_right 70\nchase_active 1\n"
	text += f"sv_botplace 1 {x:g} {y:g} {z:g} {yaw:g}\n" + wait (60) + ARRIVE + f"sv_botplace 2 {at[0]:g} {at[1]:g} {z:g} {yaw + 180:g}\n" + wait (14)
	# the same moment each time; what's chosen stays a while, and fades
	text += "pause\n" + wait (40) + "screenshot\nr_shadowlights 0\n" + wait (60) + "screenshot\nr_enhanced 0\n" + wait (3)
	return text + "screenshot\nr_shadowlights 8\n" + wait (40) + "screenshot\npause\necho FINISHED\ntoggleconsole\nquit\n"


def under (name, gameplay, where, args):
	text = match (name, gameplay)
	if isinstance (where, int):
		x, y, z, _, yaw = lighting.starts (name, lighting.find_map (name, args))[where]
		text += f"chase_back 90\nchase_up 30\nchase_right 40\nchase_active 1\nsv_botplace 1 {x:g} {y:g} {z:g} {yaw:g}\n" + wait (60) + ARRIVE
		text += f"sv_botplace 2 {x:g} {y:g} {z + 75:g} {yaw + 180:g}\n" + wait (6)
	else:		# from near it, the bot over it out of the picture
		x, y, z = where
		text += wait (2600)		# whatever the bot took on its first visit is back in 35 seconds
		text += f"r_drawviewmodel 0\nsv_botplace 1 {x - 80:g} {y:g} {z + 10:g} 0\n" + wait (40) + "+lookdown\n" + wait (8) + "-lookdown\n" + ARRIVE
		text += f"sv_botplace 2 {x:g} {y:g} {z + 100:g} 0\n" + wait (5)
	return text + THREE


# the shadows, none, and no models: what differs between the last two is models
THREE = "pause\n" + wait (40) + "screenshot\nr_shadowlights 0\n" + wait (60) + "screenshot\nr_drawentities 0\n" + wait (3) + \
	"screenshot\npause\necho FINISHED\ntoggleconsole\nquit\n"


def alone (name, gameplay, where, args):
	text = START + f"gameplay {gameplay}\ndeathmatch 1\nmap {name}\n" + wait (100) + LOOK + "cl_ragdolls 0\nr_drawviewmodel 0\n"
	if isinstance (where, int):
		x, y, z, _, yaw = lighting.starts (name, lighting.find_map (name, args))[where]
		return text + f"chase_back 150\nchase_up 90\nchase_right 0\nchase_active 1\nsv_botplace 1 {x:g} {y:g} {z:g} {yaw:g}\n" + wait (60) + THREE
	x, y, z = where
	return text + f"sv_botplace 1 {x - 90:g} {y:g} {z + 10:g} 0\n" + wait (40) + "+lookdown\n" + wait (14) + "-lookdown\n" + THREE


def fired (name, start, weapon, flight, least, args):
	"""Seen from beside its way, which it's then all but stopped on; on Quake II's map from where it was fired, at the floor:
	with so many faint lamps, only what's near the floor has a shadow to speak of"""
	x, y, z, _, yaw = lighting.starts (name, lighting.find_map (name, args))[start]
	ahead, aside = math.cos (math.radians (yaw)), math.sin (math.radians (yaw))
	down = name.startswith ("q2:")
	text = START + f"gameplay quake3\ndeathmatch 0\nmap {name}\n" + wait (100) + LOOK + "god\ngive a\ngive r 50\ngive c 100\nr_drawviewmodel 0\nshowpause 0\n"
	text += f"impulse {IMPULSE[weapon]}\nsv_botplace 1 {x:g} {y:g} {z:g} {yaw:g}\n" + wait (90) + ("+lookdown\n" + wait (26) + "-lookdown\n" if down else "")
	text += "+attack\n" + wait (3) + "-attack\n" + wait (flight) + "host_framerate 0.001\n"
	if not down:
		text += f"sv_botplace 1 {x + ahead * 130 + aside * 110:g} {y + aside * 130 - ahead * 110:g} {z:g} {yaw + 90:g}\n"
	return text + wait (12) + THREE


def check_fired (pictures, least):
	if len (pictures) != 3:
		return f"{len (pictures)} pictures of 3"
	shaded, plain, empty = map (flash_smoke.pixels, pictures)
	if sum (abs (a - b) > 3 for a, b in zip (plain, empty)) < 1000:
		return "it isn't in the picture"
	taken = [a - b for a, b, none in zip (plain, shaded, empty) if abs (a - none) <= 3]
	darker, added = sum (t > 4 for t in taken), sum (t < -4 for t in taken)
	if not least and darker > 10:
		return f"it has a shadow: {darker} samples of the map darker"
	if darker < least:
		return f"no shadow: {darker} samples of the map darker"
	return f"shadows added light to {added} of {len (taken)}" if added > 0.002 * len (taken) else None


def check_alone (pictures):
	if len (pictures) != 3:
		return f"{len (pictures)} pictures of 3"
	shaded, plain, empty = map (flash_smoke.pixels, pictures)
	taken = [a - b for a, b, none in zip (plain, shaded, empty) if abs (a - none) <= 3]
	if sum (t > 4 for t in taken) < 300:
		return f"no shadow: {sum (t > 4 for t in taken)} samples of the map darker"
	added = sum (t < -4 for t in taken)
	return f"shadows added light to {added} of {len (taken)}" if added > 0.002 * len (taken) else None


def check_under (pictures):
	if len (pictures) != 3:
		return f"{len (pictures)} pictures of 3"
	shaded, plain, empty = map (flash_smoke.pixels, pictures)
	taken = [a - b for a, b, none in zip (plain, shaded, empty) if abs (a - none) > 3]
	if len (taken) < 1000:
		return f"only {len (taken)} samples of a model"
	if sum (t > 4 for t in taken) < 50:
		return f"no shadow on it: {sum (t > 4 for t in taken)} samples darker"
	added = sum (t < -4 for t in taken)
	return f"shadows added light to {added} of {len (taken)}" if added > 0.002 * len (taken) else None


def check (pictures):
	if len (pictures) != 4:
		return f"{len (pictures)} pictures of 4"
	shaded, plain, classic, classic_on = map (flash_smoke.pixels, pictures)
	taken = [a - b for a, b in zip (plain, shaded)]
	if sum (t > 4 for t in taken) < 400:
		return f"no shadow: {sum (t > 4 for t in taken)} samples darker"
	added = sum (t < -4 for t in taken)
	if added > 0.002 * len (taken):
		return f"shadows added light to {added} of {len (taken)}"
	if sum (abs (a - b) > 1 for a, b in zip (classic, classic_on)) > 0.002 * len (classic):
		return "they changed the original look"
	return None


def main ():
	parser = argparse.ArgumentParser (description=__doc__)
	parser.add_argument ("--data", type=Path, required=True)
	parser.add_argument ("--quake2", type=Path, required=True)
	parser.add_argument ("--quake3", type=Path, required=True)
	parser.add_argument ("--build-dir", type=Path, default=Path (__file__).resolve ().parent.parent / "build")
	parser.add_argument ("--timeout", type=float, default=90)
	args = parser.parse_args ()
	exe, failed = args.build_dir.resolve () / "glquake", False
	with tempfile.TemporaryDirectory (prefix="upquake-lamps-") as temp:
		clock = Path (temp) / "clock.so"		# the same time passes each frame
		subprocess.run (["cc", "-shared", "-fPIC", "-O1", "-o", str (clock), "-xc", "-", "-ldl"], input=lighting.CLOCK.encode (), check=True)
		with concurrent.futures.ThreadPoolExecutor () as pool:
			run = lambda at, commands: lighting.run (exe, args, (at[0], "enhanced"), commands (*at, args), clock)[1]
			played = pool.map (lambda at: run (at, commands), MAPS)
			beneath = pool.map (lambda at: run (at, under), UNDER)
			by_itself = pool.map (lambda at: run (at, alone), ALONE)
			flying = pool.map (lambda at: run (at, fired), FIRED)
			played, beneath, by_itself, flying = list (played), list (beneath), list (by_itself), list (flying)
	results = [(f"shadows from the lamps of {name}", check (pictures)) for (name, _), pictures in zip (MAPS, played)]
	results += [(f"shadows on {'a player' if isinstance (where, int) else 'an item'} of {gameplay}'s in {name}", check_under (pictures))
		for (name, gameplay, where), pictures in zip (UNDER, beneath)]
	results += [(f"{'a player' if isinstance (where, int) else 'an item'} of {gameplay}'s casts in {name}", check_alone (pictures))
		for (name, gameplay, where), pictures in zip (ALONE, by_itself)]
	results += [(f"a {weapon}'s {'shadow' if least else 'light, and no shadow,'} in {name}", check_fired (pictures, least))
		for (name, _, weapon, _, least), pictures in zip (FIRED, flying)]
	for what, problem in results:
		print (f"{'FAIL' if problem else 'PASS'} {what}" + (f": {problem}" if problem else ""))
		failed |= bool (problem)
	raise SystemExit (failed)


if __name__ == "__main__":
	main ()
