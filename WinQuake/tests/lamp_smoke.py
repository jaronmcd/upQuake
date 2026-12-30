#!/usr/bin/env python3
"""Stand a bot in the light on Quake II's and III's maps and check the shadows it casts from the map's own lamps and sun:
that there are some, that they only ever take light away, and that the original look has none. Then hold one over another
player, and over an item, and check that they're in its shadow. And that Quake III's items, its players without rigs, and
its rockets and grenades cast their own, and a BFG's ball, which is only light, none. On Quake III's maps a shadow keeps
the light from all round. And that Quake II's and III's are baked, once, to about the map's own light, and Quake III's go
back to exactly that with the enhancements off. And that the light of Quake III's lamps that blink goes up and down with
them, on walls and players, but not with r_lamppulse 0. Needs all three games' files.
"""

import argparse
import concurrent.futures
import math
import re
import subprocess
import tempfile
from pathlib import Path

import flash_smoke
import lighting_baseline as lighting

# and which of its starts, and the fewest samples its shadows darken: less where the bake has most of the light.  q3dm17's is the sun's
MAPS = (("q2:q2dm1", 1, 100), ("q3:q3dm1", 2, 400), ("q3:q3dm17", 2, 400))
# Quake II's maps are baked: about as bright as the map's own light, and in half of its places within this many doublings
BAKED = ("q2:base1", "q2:q2dm1", "q2:q2dm8", "q2:mine1")
APART = 1.0
# Quake III's, in the background, with some lit mostly by fog or sky whose color isn't in the game's files
BAKED3 = ("q3:q3dm1", "q3:q3dm17", "q3:q3tourney2", "q3:q3ctf2")
# who stands in that new light: one of a map's starts, by each game's players
STOOD = (("q3:q3ctf3", "quake3", 1), ("q3:q3ctf3", "quake", 1), ("q3:q3ctf3", "quake2", 1))
# beside a lamp that blinks, looking at it: where from, pitch and yaw, how much of the picture has to change, and whether a player's there to be lit
PULSED = (("q3:q3dm12", (103, 314, 86, 6, 18), 0.1, False), ("q3:q3dm7", (82, -740, -176, 25, 209), 0.03, False), ("q3:q3dm7", (30, -760, -198, 5, 209), 0.2, True))
# who's under a bot: a player at one of the map's starts, or an item, in each way that models are drawn
UNDER = (("q2:q2dm8", "quake", 1), ("q2:q2dm8", "quake3", 2), ("dm6", "quake3", 1), ("q3:q3dm1", "quake", 0), ("q3:q3dm1", "quake3", 0),
	("q3:q3dm1", "quake2", (672, 1288, 16)), ("q3:q3dm17", "quake3", (288, 672, 344)))		# its large health, and its rocket launcher
# what casts with nobody else there: an item, and a player that gl_ragdoll.c doesn't have
ALONE = (("q3:q3dm17", "quake3", (288, 672, 344)), ("q3:q3dm17", "quake3", 0), ("q2:q2dm8", "quake3", 3))
# fired from one of the starts: the weapon, for how long it flies, and the fewest samples of the map its shadow darkens
FIRED = (("q3:q3dm17", 0, "rocket", 8, 70), ("q3:q3dm17", 0, "grenade", 12, 300), ("q3:q3dm17", 0, "BFG", 3, 0), ("q2:q2dm2", 1, "grenade", 14, 3000))
# where a lamp's worked out to give more than the map has: a start, and how much of the light its darkest part has to keep
DEEP = (("q3:q3dm8", 0), ("q3:q3dm7", 3), ("q3:q3dm14", 3))
KEPT = 0.35
IMPULSE = {"grenade": 4, "rocket": 5, "BFG": 9}
wait = flash_smoke.wait
ARRIVE = "addbot\n" + wait (40)		# back when it's wanted
START = "developer 0\nskill 0\ncrosshair 0\ncon_notifytime 0\nhost_framerate 0.0138889\nfraglimit 0\ntimelimit 0\n"
LOOK = "r_enhanced 1\nr_contactshadows 0\nr_flashshadows 0\nr_lightinfo 0\n"		# which waits for the light worked out in the background


def match (name, gameplay):
	"""A bot comes once it knows its way about, and shoots the player: there's no "god" in a deathmatch.
	So it's sent away again, and the player brought back if it has killed them"""
	return START + f"gameplay {gameplay}\nbotmatch 1 {name}\n" + wait (900) + "removebot\n" + wait (130) + "+attack\n" + wait (5) + "-attack\n" + \
		wait (30) + LOOK


def commands (name, start, least, args):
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
		return text + f"viewsize 120\nchase_back 260\nchase_up 70\nchase_right 0\nchase_active 1\nsv_botplace 1 {x:g} {y:g} {z:g} {yaw:g}\n" + wait (60) + THREE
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


def deep (name, start, args):
	x, y, z, _, yaw = lighting.starts (name, lighting.find_map (name, args))[start]
	text = START + f"gameplay quake3\ndeathmatch 0\nmap {name}\n" + wait (60) + LOOK + "god\nshowpause 0\nr_drawviewmodel 0\n"
	return text + f"chase_back 130\nchase_up 5\nchase_right 0\nchase_active 1\nsv_setpos {x:g} {y:g} {z + 2:g} 35 {yaw:g}\n" + wait (60) + THREE


def check_deep (pictures):
	if len (pictures) != 3:
		return f"{len (pictures)} pictures of 3"
	shaded, plain, empty = map (flash_smoke.pixels, pictures)
	kept = sorted (b / a for a, b, none in zip (plain, shaded, empty) if a > 40 and a - b > 4 and abs (a - none) <= 3)
	if len (kept) < 300:
		return f"no shadow: {len (kept)} samples darker"
	return None if kept[len (kept) // 20] >= KEPT else f"its darkest part keeps only {kept[len (kept) // 20]:.0%} of the light"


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


def baked (name, args):
	return START + f"r_enhanced 1\ngameplay quake\nmap {name}\n" + wait (60) + "r_lightinfo 0\necho FINISHED\ntoggleconsole\nquit\n"


def check_baked (log):
	if log.count ("Enhanced lighting: ") != 1:
		return f"baked {log.count ('Enhanced lighting: ')} times"
	found = re.search (r"own light: mean (\S+) (\S+) (\S+); the bake's: (\S+) (\S+) (\S+); (\S+) doublings", log)
	if not found:
		return "it didn't say how its light compares"
	light = [float (v) for v in found.groups ()]
	if not all (math.isfinite (v) for v in light):
		return "non-finite lighting measurement"
	own, ours = (0.3 * light[i] + 0.59 * light[i+1] + 0.11 * light[i+2] for i in (0, 3))
	if own <= 0:
		return "no original light to compare against"
	if not 0.6 < ours / own < 1.7:
		return f"{ours / own:.2f} times as bright as the map's own"
	return f"{light[6]} doublings from the map's own" if light[6] > APART else None


def baked3 (name, args):
	x, y, z, _, yaw = lighting.starts (name, lighting.find_map (name, args))[0]
	text = START + f"r_enhanced 0\ndeveloper 1\ngameplay quake\nmap {name}\n" + wait (60) + "god\nnotarget\nnoclip\nshowpause 0\nr_drawviewmodel 0\nr_dynshadows 0\nr_contactshadows 0\n"
	text += f"sv_setpos {x:g} {y:g} {z + 22:g} 5 {yaw:g}\n" + wait (60) + "pause\n" + wait (10) + "screenshot\n"
	for look in ("r_enhanced 1\nr_bakedquake3 0\nr_lightinfo 0", "r_bakedquake3 1", "r_bakedquake3 0", "r_enhanced 0"):
		text += look + "\n" + wait (10) + "screenshot\n"
	return text + "pause\necho FINISHED\ntoggleconsole\nquit\n"


def check_baked3 (log, pictures):
	if len (pictures) != 5:
		return f"{len (pictures)} pictures of 5"
	if log.count ("ms in the background, brightness") != 1:
		return f"baked {log.count ('ms in the background, brightness')} times"
	found = re.search (r"flat walls: the map's own light: mean (\S+) (\S+) (\S+); the new: (\S+) (\S+) (\S+); (\S+) doublings", log)
	if not found:
		return "it didn't say how its light compares"
	light = [float (v) for v in found.groups ()]
	if not all (math.isfinite (v) for v in light):
		return "non-finite lighting measurement"
	for color, own, ours in zip (("red", "green", "blue"), light, light[3:]):
		if not 0.6 < ours / max (own, 0.001) < 1.7:
			return f"{ours / max (own, 0.001):.2f} times as {color} as the map's own"
	if light[6] > APART:
		return f"{light[6]} doublings from the map's own"
	found = re.search (r"models: .*? (\S+) doublings apart, .*?; (\S+) degrees apart", log)
	if not found:
		return "it didn't say how its models' light compares"
	if not (float (found[1]) <= APART and float (found[2]) <= 45):
		return f"its models' light is {found[1]} doublings and {found[2]} degrees from the map's own"
	classic, new, own, again, back = map (flash_smoke.pixels, pictures)
	apart = lambda a, b: sum (abs (p - q) > 3 for p, q in zip (a, b)) / len (a)
	if apart (new, own) < 0.1 or apart (new, again) > 0.002:
		return "r_bakedquake3 doesn't choose between the two"
	return None if apart (classic, back) == 0 else "the original look didn't come back"


def stood (name, gameplay, start, args):
	x, y, z, _, yaw = lighting.starts (name, lighting.find_map (name, args))[start]
	text = START + f"gameplay {gameplay}\ndeathmatch 0\nmap {name}\n" + wait (60) + LOOK + "god\nnotarget\nshowpause 0\nr_dynshadows 0\nr_drawviewmodel 0\n"
	text += f"chase_back 70\nchase_up 10\nchase_right 0\nchase_active 1\nsv_setpos {x:g} {y:g} {z + 2:g} 10 {yaw:g}\n" + wait (60) + "pause\n"
	for look in ("r_enhanced 0", "r_enhanced 1\nr_bakedquake3 1", "r_bakedquake3 0", "r_drawentities 0", "r_drawentities 1\nr_enhanced 0"):
		text += look + "\n" + wait (10) + "screenshot\n"
	return text + "pause\necho FINISHED\ntoggleconsole\nquit\n"


def check_stood (pictures):
	if len (pictures) != 5:
		return f"{len (pictures)} pictures of 5"
	classic, own, new, empty, back = map (flash_smoke.pixels, pictures)
	body = [(a, b) for a, b, none in zip (own, new, empty) if abs (b - none) > 6]
	if len (body) < 3000:
		return f"only {len (body)} samples of a model"
	changed = sum (abs (a - b) > 3 for a, b in body)
	if changed < 0.2 * len (body):
		return f"it isn't lit by the new light: {changed} of {len (body)} samples differ"
	bright, was = (sum (v[k] for v in body) for k in (1, 0))
	if not was:
		return "the model was black in the map's own light"
	if not 0.5 < bright / was < 2:
		return f"{bright / was:.2f} times as bright as by the map's own"
	return None if classic == back else "the original look didn't come back"


MOMENTS = 6		# of a blink, which none of these takes as long as


def pulsed (name, spot, least, player, args):
	x, y, z, pitch, yaw = spot
	text = START + f"r_enhanced 1\ngameplay quake\nmap {name}\n" + wait (60) + "god\nnotarget\nnoclip\nshowpause 0\nr_drawviewmodel 0\nr_dynshadows 0\nr_contactshadows 0\n"
	text += "chase_back 70\nchase_up 10\nchase_right 0\nchase_active 1\n" if player else ""
	text += f"sv_setpos {x:g} {y:g} {z:g} {pitch:g} {yaw:g}\n" + wait (40) + "r_lightinfo 0\n" + wait (120)
	for i in range (MOMENTS):
		text += "pause\n" + wait (4) + "r_lamppulse 0\n" + wait (4)		# (which has a player's light catch up with the walls')
		for look in ("r_lamppulse 1", "r_lamppulse 0") + (("r_drawentities 0",) if player else ()):
			text += look + "\n" + wait (4) + "screenshot\n"
		# the mix changed and put back, still paused, is as it was, players and all
		text += "r_drawentities 1\nr_lamppulse 1\n" + wait (4) + "r_bakedquake3 1\n" + wait (4) + "r_bakedquake3 0.4\n" + wait (4) + "screenshot\n"
		if i == MOMENTS - 1:		# with the map's own light it does nothing, nor in the original look
			for look in ("r_bakedquake3 1\nr_lamppulse 0", "r_lamppulse 1", "r_enhanced 0", "r_lamppulse 0"):
				text += look + "\n" + wait (4) + "screenshot\n"
		text += "pause\n" + wait (9)
	return text + "echo FINISHED\ntoggleconsole\nquit\n"


def check_pulsed (pictures, least, player):
	each = 4 if player else 3
	if len (pictures) != MOMENTS * each + 4:
		return f"{len (pictures)} pictures of {MOMENTS * each + 4}"
	pictures = list (map (flash_smoke.pixels, pictures))
	own, own_pulsed, classic, classic_pulsed = pictures[-4:]
	if own != own_pulsed:
		return "it changed the map's own light"
	if classic != classic_pulsed:
		return "it changed the original look"
	up = down = 0
	for i in range (MOMENTS):
		now, steady, back = pictures[i*each], pictures[i*each + 1], pictures[i*each + each - 1]
		if sum (abs (a - b) > 1 for a, b in zip (now, back)) > 0.0005 * len (now):
			return f"its light isn't what it was once the mix is put back: {sum (abs (a - b) > 1 for a, b in zip (now, back))} samples differ"
		of = [b - s for b, s, none in zip (now, steady, pictures[i*each + 2]) if abs (s - none) > 6] if player else [b - s for b, s in zip (now, steady)]
		if player and len (of) < 3000:
			return f"only {len (of)} samples of a model"
		up = max (up, sum (v > 3 for v in of) / len (of))
		down = max (down, sum (v < -3 for v in of) / len (of))
	if up < least or down < least:
		return f"its light doesn't go with it: {up:.1%} brighter at most, {down:.1%} darker"
	return None


def check (pictures, least):
	if len (pictures) != 4:
		return f"{len (pictures)} pictures of 4"
	shaded, plain, classic, classic_on = map (flash_smoke.pixels, pictures)
	taken = [a - b for a, b in zip (plain, shaded)]
	if sum (t > 4 for t in taken) < least:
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
		with concurrent.futures.ThreadPoolExecutor (8) as pool:
			run = lambda at, commands: lighting.run (exe, args, (at[0], "enhanced"), commands (*at, args), clock)[1]
			played = pool.map (lambda at: run (at, commands), MAPS)
			beneath = pool.map (lambda at: run (at, under), UNDER)
			by_itself = pool.map (lambda at: run (at, alone), ALONE)
			flying = pool.map (lambda at: run (at, fired), FIRED)
			lit = pool.map (lambda name: lighting.run (exe, args, (name, "enhanced"), baked (name, args), clock)[0], BAKED)
			lit3 = pool.map (lambda name: lighting.run (exe, args, (name, "enhanced"), baked3 (name, args), clock)[:2], BAKED3)
			standing = pool.map (lambda at: run (at, stood), STOOD)
			dark = pool.map (lambda at: run (at, deep), DEEP)
			blinking = pool.map (lambda at: run (at, pulsed), PULSED)
			played, beneath, by_itself, flying, dark = list (played), list (beneath), list (by_itself), list (flying), list (dark)
			lit, lit3, standing, blinking = list (lit), list (lit3), list (standing), list (blinking)
	results = [(f"shadows from the lamps of {name}", check (pictures, least)) for (name, _, least), pictures in zip (MAPS, played)]
	results += [(f"the bake of {name}", check_baked (log)) for name, log in zip (BAKED, lit)]
	results += [(f"the bake of {name}", check_baked3 (*got)) for name, got in zip (BAKED3, lit3)]
	results += [(f"a player of {gameplay}'s in the new light of {name}", check_stood (pictures)) for (name, gameplay, _), pictures in zip (STOOD, standing)]
	results += [(f"shadows on {'a player' if isinstance (where, int) else 'an item'} of {gameplay}'s in {name}", check_under (pictures))
		for (name, gameplay, where), pictures in zip (UNDER, beneath)]
	results += [(f"{'a player' if isinstance (where, int) else 'an item'} of {gameplay}'s casts in {name}", check_alone (pictures))
		for (name, gameplay, where), pictures in zip (ALONE, by_itself)]
	results += [(f"a {weapon}'s {'shadow' if least else 'light, and no shadow,'} in {name}", check_fired (pictures, least))
		for (name, _, weapon, _, least), pictures in zip (FIRED, flying)]
	results += [(f"a shadow in {name} keeps the light from all round", check_deep (pictures)) for (name, _), pictures in zip (DEEP, dark)]
	results += [(f"the light of a lamp that blinks {'on a player ' if player else ''}in {name}", check_pulsed (pictures, least, player))
		for (name, _, least, player), pictures in zip (PULSED, blinking)]
	for what, problem in results:
		print (f"{'FAIL' if problem else 'PASS'} {what}" + (f": {problem}" if problem else ""))
		failed |= bool (problem)
	raise SystemExit (failed)


if __name__ == "__main__":
	main ()
