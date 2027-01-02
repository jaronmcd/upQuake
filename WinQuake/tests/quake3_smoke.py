#!/usr/bin/env python3
# Copyright (C) 2026 the upQuake developers
#
# This program is free software; you can redistribute it and/or modify it
# under the terms of the GNU General Public License as published by the Free
# Software Foundation; either version 2 of the License, or (at your option)
# any later version.  It is distributed WITHOUT ANY WARRANTY; see LICENSE.

"""Check in glquake that Quake III's arenas play under Quake's rules: how they
look, their jump pads, falling into the void, matches played to their end and
on to the next, and Quake's, Quake II's and Quake III's maps after each other
in one process, with nothing left of the last. Needs all three games' files."""

import argparse
import concurrent.futures
import math
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile
import time
import zipfile

sys.path.insert (0, str (Path (__file__).resolve ().parent.parent))
import smoke

FAST = "host_maxfps 1000\nhost_framerate 0.0138889\nr_norefresh 1\n"
STEADY = "scr_conspeed 100000\ncon_notifytime 0\ncrosshair 0\nviewsize 120\nr_drawviewmodel 0\nv_idlescale 0\n"
APART = 16		# how far off a pad's middle to start


def wait (frames):
	return "wait\n" * frames


def level_of (quake3, name):
	"""A map's entities, and its brush models' section"""
	for pack in sorted ((quake3 / "baseq3").glob ("*.pk3")):
		with zipfile.ZipFile (pack) as files:
			if f"maps/{name}.bsp" in files.namelist ():
				data = files.read (f"maps/{name}.bsp")
	section = lambda i: data[(at := struct.unpack_from ("<ii", data, 8 + i*8))[0]:sum (at)]
	return [dict (re.findall (r'"(.*?)" "(.*?)"', e)) for e in re.findall (r"\{(.*?)\}", section (0).decode ("latin-1"), re.S)], section (7)


def origin (entity):
	return tuple (map (float, entity["origin"].split ()))


def pads (quake3, name):
	"""Each jump pad of a map: its box, and what it aims at"""
	entities, models = level_of (quake3, name)
	places = {e["targetname"]: origin (e) for e in entities if "targetname" in e and "origin" in e}
	return [(struct.unpack_from ("<6f", models, 40*int (e["model"][1:])), places[e["target"]])
		for e in entities if e["classname"] == "trigger_push"]


# What each of Quake III's pickups is with Quake II's gameplay: the gun that's then held, or what there's more of
BECOMES = {
	"weapon_shotgun": "Super Shotgun", "weapon_machinegun": "Machinegun", "weapon_plasmagun": "Chaingun", "weapon_grenadelauncher": "Grenade Launcher",
	"weapon_rocketlauncher": "Rocket Launcher", "weapon_lightning": "HyperBlaster", "weapon_railgun": "HyperBlaster", "weapon_bfg": "HyperBlaster",
	"ammo_shells": "Shells", "ammo_bullets": "Bullets", "ammo_cells": "Bullets", "ammo_grenades": "Grenades", "ammo_rockets": "Rockets",
	"ammo_lightning": "Cells", "ammo_slugs": "Cells", "ammo_bfg": "Cells", "item_quad": "Quad Damage",
}


def pickups (quake3, name):
	"""One of each kind a map has"""
	found = {}
	for e in level_of (quake3, name)[0]:
		if e["classname"] in BECOMES and "0" == e.get ("notfree", "0") == e.get ("notq3a", "0") and "ffa" in e.get ("gametype", "ffa"):
			found.setdefault (e["classname"], origin (e))
	return sorted (found.items ())


def collect (name, found):
	"""Goes to each in turn, the player begun again with nothing"""
	text = "deathmatch 0\nskill 1\ngameplay quake2\n"
	for kind, (x, y, z) in found:
		text += (f"map q3:{name}\n" + wait (30) + "god\nnotarget\n" + wait (2) + f"echo BEFORE {kind}\ngameplay_info\nsv_setpos {x} {y} {z + 20} 0 0\n"
			+ wait (60) + f"echo AFTER {kind}\ngameplay_info\n")
	return text


def check_collect (found, output):
	amount = lambda what, text: sum (int (n) for n in re.findall (rf"(\d+) {what}\b|{what} (\d+)", text) for n in n if n)
	for kind, _ in found:
		what = BECOMES[kind]
		before = output.partition (f"BEFORE {kind}")[2].partition ("AFTER")[0]
		after = output.partition (f"AFTER {kind}")[2].partition ("BEFORE")[0]
		if "Playing Quake II's gameplay" not in before:
			return "it wasn't Quake II's gameplay"
		if f"Weapon: {what}" not in after if kind.startswith ("weapon") else amount (what, after) <= amount (what, before):
			return f"{kind} was no {what}: {after.strip ()}"
	return None


STARTS = ((0, 0), (APART, 0), (-APART, 0), (0, APART), (0, -APART))


def jumps (found, starts=STARTS):
	"""Stands a player on each, in its middle and off it, and says where they go"""
	text = "god\nnotarget\n" + FAST
	for box, _ in found:
		for x, y in starts:
			text += (f"echo JUMP\nsv_setpos {(box[0] + box[3])/2 + x} {(box[1] + box[4])/2 + y} {box[5] + 26} 0 0\n"
				+ (wait (3) + "sv_setpos\n") * 60)
	return text


def check_jumps (found, output, starts=STARTS):
	parts = output.split ("JUMP")[1:]
	if len (parts) != len (found) * len (starts):
		return "the commands didn't all run"
	missed = []
	for i, part in enumerate (parts):
		box, target = found[i // len (starts)]
		height = target[2] + box[5] + 26 - (box[2] + box[5]) / 2		# they start above its middle, and stay that much above
		path = [tuple (map (int, p)) for p in re.findall (r"sv_setpos (-?\d+) (-?\d+) (-?\d+)", part)]
		off = min (math.dist (p, (*target[:2], height)) for p in path)
		if off > APART + 48:
			missed.append (f"{[round (v) for v in target]} by {off:.0f} from {starts[i % len (starts)]}")
	# a start nearer the ledge it goes over can catch on it, as it does in Quake III
	middles = [m for m in missed if m.endswith ("(0, 0)")]
	if middles or len (missed) > len (parts) // 10:
		return "pads missed: " + "; ".join (missed)
	return None


def picture (path):
	"""A screenshot's pixels"""
	data = path.read_bytes ()
	return data[18 + data[0]:]


def seen (pixels):
	step = pixels[::97]
	return len (set (step)) > 40 and 10 < sum (step) / len (step) < 200


def run (exe, args, packs, commands, look, until):
	"""What went wrong, if the engine did, and what it printed"""
	with tempfile.TemporaryDirectory (prefix="upquake-quake3-") as temp:
		base = Path (temp)
		smoke.stage (base / "id1", packs)
		env = dict (os.environ, SDL_AUDIODRIVER="dummy", SDL_VIDEODRIVER=smoke.RENDERERS["glquake"])
		command = [str (exe), "-basedir", temp, "-quake2dir", str (args.quake2.resolve ()), "-quake3dir", str (args.quake3.resolve ()),
			"-userdir", str (base / "user"), "-noudp", "-nojoy", "-window", "-novsync", "-width", "480", "-height", "270", "+exec", "smoke.cfg"]
		commands = "debugmode 0\nhost_maxfps 72\n" + commands
		if until:
			problem, output = watch (command, base, env, commands, until, args.timeout)
		else:
			problem, output = smoke.run_script (command, base, base / "id1", env, commands + "echo FINISHED\ntoggleconsole\nquit\n", args.timeout)
			problem = problem or (None if re.search (r"^FINISHED", output, re.M) else "the commands didn't all run")
		pictures = [picture (p) for p in sorted (base.rglob ("*.tga"))]
		return problem or look (output, pictures), output


def watch (command, base, env, commands, until, timeout):
	"""Runs till that's been printed.  QuakeC's own commands wait for all of a
	script's, so what it's to do by itself can't have any after it."""
	(base / "id1" / "smoke.cfg").write_text (commands, encoding="ascii")
	printed = base / "printed"
	end = time.monotonic () + timeout
	with open (printed, "wb") as to:
		game = subprocess.Popen (command, cwd=base, env=env, stdin=subprocess.DEVNULL, stdout=to, stderr=subprocess.STDOUT)
		try:
			while True:
				ended = game.poll ()
				output = printed.read_bytes ().decode ("utf-8", errors="replace")
				if re.search (until, output, re.S):
					return None, output
				if ended is not None:
					return f"exit status {ended}", output
				if time.monotonic () > end:
					return f"it hadn't got there after {timeout:g} seconds", output
				time.sleep (0.25)
		finally:
			game.kill ()
			game.wait ()


def shown (level):
	return f"map {level}\n" + wait (30) + "screenshot\n" + wait (2) + f"echo AT {level}\nedictcount\nstatus\n"


ROUND = ("dm4", "q2:q2dm1", "q3:q3dm17", "q3:q3dm6")


def rotate ():
	"""Each by itself first, then all of them around again, twice"""
	settings = STEADY + "host_framerate 0.0138889\nskill 1\n"
	return settings + "".join (shown (level) for level in ROUND * 3) + "vid_restart\n" + wait (5) + shown ("dm4")


def check_rotate (output, pictures):
	levels = [*(ROUND * 3), "dm4"]
	parts = re.split (r"^AT .*\n", output, flags=re.M)[1:]
	if len (parts) != len (levels) or len (pictures) != len (levels):
		return f"{len (parts)} levels and {len (pictures)} pictures of {len (levels)}"
	for i, level in enumerate (levels):
		first = i % len (ROUND)
		if not re.search (rf"map: +{re.escape (level)}\s", parts[i]):
			return f"{level} wasn't being played"
		counts = [re.findall (r"^(num_edicts|active|view|touch|step) *: *(\d+)", parts[j], re.M) for j in (first, i)]
		if not counts[0] or counts[0] != counts[1]:
			return f"{level} came back with other entities: {counts}"
		if not seen (pictures[i]):
			return f"nothing's to be seen on {level}"
		if len (pictures[i]) != len (pictures[first]):
			return "the pictures aren't one size"
		off = sum (abs (a - b) > 24 for a, b in zip (pictures[i][::7], pictures[first][::7])) / (len (pictures[i]) / 7)
		if off > 0.02:
			return f"{level} looked different the time after: {off:.1%} of it"
	return None


# and how many seconds the bots may need to find the way around each
AROUND = (("dm4", 3), ("q2:q2dm1", 22), ("q3:q3dm17", 10)) * 2 + (("dm4", 3),)


def around ():
	"""The same with bots, whose routes are each map's own"""
	return ("developer 1\nsv_botmemory 0\nhost_maxfps 100\nr_norefresh 1\nalias second \"" + "wait;" * 100 + "\"\n"
		+ "".join (f"botmatch 4 {level} spectate\n" + "second\n" * seconds + f"echo AT {level}\nstatus\n" for level, seconds in AROUND))


def check_around (output, _):
	parts = re.split (r"^AT .*\n", output, flags=re.M)
	routes = []
	for i, (level, _) in enumerate (AROUND):
		if not re.search (rf"map: +{re.escape (level)}\s", parts[i+1]) or parts[i+1].partition ("SpawnServer")[0].count ("\n   bot") != 4:
			return f"four bots weren't on {level}"
		if "Native bots failed" in parts[i] or "Native bots stopped" in parts[i]:
			return f"the bots gave up on {level}"
		routes.append (re.findall (rf"^Generated .*{re.escape (level)}: .*|^Generated jump-pad links: .*", parts[i], re.M))
		if level != "dm4" and not routes[i]:
			return f"no routes were made for {level}"
		if i >= 3 and routes[i] != routes[i - 3]:
			return f"{level}'s routes weren't what they were: {routes[i - 3]} then {routes[i]}"
	return None


def void ():
	return ("coop 1\nmap q3:q3dm17\n" + wait (30) + FAST + "echo FALLING\nsv_setpos 1000 1500 300 0 0\n" + wait (400) + "+attack\n" + wait (5) + "-attack\n"
		+ wait (60) + "echo AGAIN\nsv_setpos\n" + wait (3))


def check_void (output, _):
	_, falling, rest = output.partition ("FALLING")
	falling, _, again = rest.partition ("AGAIN")
	place = re.search (r"sv_setpos (-?\d+) (-?\d+) (-?\d+)", again)
	if not re.search (r"^player (died|tried|was|fell)", falling, re.M):
		return "nobody died in the void"
	if not place or int (place[3]) < 0:
		return "they didn't come back to life"
	return None


def match (level, limits):
	return "developer 1\nsv_botmemory 0\n" + FAST + limits + f"botmatch 6 {level} spectate\n"


THREE = r"(?:SpawnServer: q3:.*){3}"		# to its end, and the next to its end


def check_match (output, _):
	if "Native bots failed" in output or "Native bots stopped" in output:
		return "the bots gave up"
	played = re.split (r"^SpawnServer: ", output, flags=re.M)[1:3]
	if played[0].split ()[0] == played[1].split ()[0]:
		return "the same arena again"
	return None


TONED = ("q3dm7", "q3dm15", "q3dm6")

def tones ():
	return "".join (f"map q3:{level}\n" + wait (60) + "".join (f"r_bakedquake3 {mix}\nr_lightinfo 0\n" + wait (5) + "r_lightinfo 0\n" for mix in ("0.4", "0"))
		for level in TONED)


def check_tones (output, _):
	"""The enhanced light has its dark as dark as the map's own, and its bright as bright: it isn't washed out"""
	found = [list (map (int, line)) for line in re.findall (r"^darkest tenth.* own (\d+) (\d+) (\d+); as drawn (\d+) (\d+) (\d+)", output, re.M)]
	if len (found) != 4 * len (TONED):
		return f"told of {len (found)} lights"
	for line in found[1::2]:		# the first is from before the mix it's asked for
		if any (abs (own - drawn) > 4 + own * 0.06 for own, drawn in zip (line, line[3:])):
			return f"it's {line[3:]} where the map's own light is {line[:3]}"
	if sum (line[5] > 255 for line in found[1::2]) < 4:		# on q3dm7 and q3dm6, at both mixes
		return "its brightest stop at a wall's own color"
	black = [tuple (map (float, line)) for line in re.findall (r"^where the map's own is under \d+: mean (\S+); as drawn (\S+)", output, re.M)]
	if len (black) != len (found):
		return f"told of {len (black)} blacks"
	for own, drawn in black[1::4]:		# at the mix of 0.4: at 0 there's none of the map's own to hold them
		if drawn > own + 2.5:
			return f"where the map's own light is black, at {own}, it's {drawn}"


def channel ():
	"""With ambient swell off, only the rocket should set the channel moving."""
	return (STEADY + FAST + "r_enhanced 1\nr_waterwaves 0\nr_lamppulse 0\nr_waterlight 0\nr_caustics 0\nr_poolmist 0\nr_splashes 1\n"
		"gameplay quake\ndeathmatch 0\nmap q3:q3dm12\n" + wait (40) + "notarget\ngod\nnoclip\nsv_setpos 192 -490 -90 43 270\nimpulse 9\n"
		+ wait (10) + "impulse 7\n" + wait (30) + "r_norefresh 0\nr_lightinfo 0\n" + wait (7) + "screenshot\n"
		+ wait (12) + "screenshot\n+attack\n" + wait (5) + "-attack\n" + wait (110) + "screenshot\n" + wait (12) + "screenshot\n")


def check_channel (output, pictures):
	# Count motion over the pool in the 480x270 bottom-up captures.
	# The flash has faded by the time we take the second pair.
	if len (pictures) != 4:
		return f"got {len (pictures)} channel pictures"
	def motion (left, right):
		return sum (abs (left[i] - right[i]) > 5 for y in range (25, 160)
			for i in range ((480*y + 190)*3, (480*y + 290)*3))
	still, waves = motion (*pictures[:2]), motion (*pictures[2:])
	# A map's scrolling ripple layers must not drift over the simulated
	# surface when ambient swell is off. Allow minor rendering noise.
	if still > 500:
		return f"the channel moved before the rocket hit it ({still} samples)"
	if waves < still + 5000:
		return f"the water stayed still after a rocket hit it ({still} samples moving before, {waves} after)"


def lava ():
	"""An eight-unit layer of lava inside a leaf classified as air."""
	return (FAST + "gameplay quake\ndeathmatch 0\nmap q3:q3dm7\n" + wait (45) + "notarget\nsv_setpos 64 -960 -370 0 0\n"
		+ wait (24) + "edict 1\n" + wait (250) + "edict 1\n")


def check_lava (output, _):
	players = output.split ("EDICT 1:")[1:]
	if len (players) != 2 or not re.search (r"^watertype\s+-5\.0", players[0], re.M):
		return "the player's feet missed the lava"
	if not re.search (r"^deadflag\s+[1-9]", players[1], re.M):
		return "the player survived standing in lava"


def main ():
	parser = argparse.ArgumentParser (description=__doc__)
	parser.add_argument ("--data", type=Path, required=True, help="Quake installation, with id1/pak0.pak")
	parser.add_argument ("--quake2", type=Path, required=True, help="Quake II installation, with baseq2/pak0.pak")
	parser.add_argument ("--quake3", type=Path, required=True, help="Quake III installation, with baseq3/pak0.pk3")
	parser.add_argument ("--build-dir", type=Path, default=smoke.HERE / "build")
	parser.add_argument ("--timeout", type=float, default=150)
	args = parser.parse_args ()
	packs = smoke.content (args.data.resolve ())
	if not packs:
		parser.error ("no id1/pak0.pak there")
	exe = args.build_dir.resolve () / ("glquake" + (".exe" if smoke.WINDOWS else ""))
	games = [("maps around", rotate (), check_rotate, None), ("maps around with bots", around (), check_around, None), ("the void", void (), check_void, None),
		("waves in q3dm12's channel", channel (), check_channel, None), ("shallow lava in q3dm7", lava (), check_lava, None),
		("enhanced light as dark as the map's own", tones (), check_tones, None),
		("matches to a frag limit", match ("q3:q3dm17", "fraglimit 3\ntimelimit 0\n"), check_match, THREE),
		("matches to a time limit", match ("q3:q3dm6", "fraglimit 0\ntimelimit 1\n"), check_match, THREE)]
	for level in ("q3dm17", "q3dm6"):
		found = pads (args.quake3.resolve (), level)
		for half in (found[::2], found[1::2]):
			games.append ((f"{level}'s pads", f"map q3:{level}\n" + wait (30) + jumps (half), lambda output, _, half=half: check_jumps (half, output), None))
		things = pickups (args.quake3.resolve (), level)
		games.append ((f"{level}'s pickups as Quake II's", collect (level, things), lambda output, _, things=things: check_collect (things, output), None))
		games.append ((f"{level}'s pads with Quake II's movement", f"gameplay quake2\nmap q3:{level}\n" + wait (30) + jumps (found, STARTS[:1]),
			lambda output, _, found=found: check_jumps (found, output, STARTS[:1]), None))
		games.append ((f"{level}'s pads with Quake III's movement", f"gameplay quake3\nmap q3:{level}\n" + wait (30) + jumps (found, STARTS[:1]),
			lambda output, _, found=found: check_jumps (found, output, STARTS[:1]), None))
	failed = False
	with concurrent.futures.ThreadPoolExecutor (4) as pool:
		played = list (pool.map (lambda game: run (exe, args, packs["id1"], *game[1:]), games))
	for (name, *_), (problem, output) in zip (games, played):
		print (f"{'FAIL' if problem else 'PASS'} {name}" + (f": {problem}" if problem else ""))
		if problem:
			print (output[-3000:])
			failed = True
	raise SystemExit (failed)


if __name__ == "__main__":
	main ()
