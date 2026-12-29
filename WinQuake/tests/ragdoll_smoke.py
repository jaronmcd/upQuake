#!/usr/bin/env python3
# Copyright (C) 2026 the upQuake developers
#
# This program is free software; you can redistribute it and/or modify it
# under the terms of the GNU General Public License as published by the Free
# Software Foundation; either version 2 of the License, or (at your option)
# any later version.  It is distributed WITHOUT ANY WARRANTY; see LICENSE.

"""Check in glquake that Quake II's player and bots fall as ragdolls on each
game's maps and in the campaign: death, gibbing, respawning, bodies cleared
away, doors that turn, and the same game underneath with ragdolls or all enhancements off.
Needs Quake's and Quake II's installations; Quake III's maps if it's given."""

import argparse
import concurrent.futures
import os
from pathlib import Path
import re
import sys
import tempfile

sys.path.insert (0, str (Path (__file__).resolve ().parent.parent))
import smoke

HEAD = "developer 1\nskill 1\nhost_framerate 0.0139\nchase_active 1\n"
DEATHS = 8


def wait (frames):
	return "wait\n" * frames


def look (name):
	return f"echo LOOK {name}\ncl_raginfo\ngameplay_info\nedict 1\necho LOOKED\n"


def arena (level, settings=""):
	"""Die, lie there, come back; be gibbed; then die often, and leave."""
	text = HEAD + settings + f"deathmatch 1\ngameplay quake2\nmap {level}\n" + wait (60) + "give a\nimpulse 7\n" + wait (60) + look ("alive")
	text += "sv_testkill self\n" + wait (3) + look ("dying") + wait (300) + look ("dead")
	text += "+attack\n" + wait (4) + "-attack\n" + wait (10) + look ("back")
	text += "sv_testkill self 300\n" + wait (4) + look ("gibbed") + wait (120) + "+attack\n" + wait (4) + "-attack\n" + wait (10)
	for _ in range (DEATHS):
		text += "sv_testkill self\n" + wait (150) + "+attack\n" + wait (4) + "-attack\n" + wait (10)
	return text + look ("often") + "map start\n" + wait (30) + look ("left")


def campaign (settings=""):
	"""Die by the console, restart, then by a rocket at the feet with little health left."""
	# id's game doesn't hear "kill" for the first five seconds
	text = HEAD + settings + "map q2:base1\nhost_framerate 0.06\n" + wait (110) + "host_framerate 0.0139\n" + look ("alive") + "kill\n" + wait (3) + look ("dying") + wait (300) + look ("dead")
	text += "restart\n" + wait (110) + look ("back") + "give Rocket Launcher\ngive Rockets\nuse Rocket Launcher\n" + wait (110)
	text += "give health 1\nsv_setpos 128 -320 24 80 0\n" + wait (10) + "+attack\n" + wait (12) + "-attack\n" + wait (20) + look ("gibbed")
	return text + "restart\n" + wait (110) + look ("again")


# base2's drawbridge, which stands up till its lever's pulled, and two hatches that a button swings up: from above, straight down
BRIDGE = {"near": (450, -930, 40), "middle": (450, -850, 40), "far": (450, -800, 40)}
HATCHES = {"one": (-888, 50, -90), "other": (-888, 140, -90)}


def probe (moment, places):
	return "".join (f"echo PROBE {moment} {name}\ncl_raginfo {x} {y} {z}\n" for name, (x, y, z) in places.items ())


def turning ():
	"""Where bodies would find the bridge and the hatches: as the level begins, and once they've turned.  They're only there for a body."""
	begin, die = "host_framerate 0.06\n" + wait (110) + "notarget\n", "kill\nhost_framerate 0.0139\n"
	text = HEAD + "map q2:base2\n" + begin + die + wait (20) + probe ("before", BRIDGE) + probe ("before", HATCHES) + "restart\n" + begin
	text += "sv_setpos 200 -800 10 0 0\n" + wait (4) + "+forward\n" + wait (12) + "-forward\n" + die + wait (60) + probe ("during", BRIDGE)
	text += wait (240) + probe ("after", BRIDGE) + "restart\n" + begin + "sv_setpos -870 264 -112 0 180\n+forward\n" + wait (8) + "-forward\n" + die
	return text + wait (300) + probe ("after", HATCHES)


def match (level):
	return f"developer 1\ngameplay quake2\nfraglimit 0\ntimelimit 0\nbotmatch 5 {level}\n" + wait (720) + "host_framerate 0.03\n" + \
		wait (1500) + look ("match")


def run (exe, args, packs, commands):
	with tempfile.TemporaryDirectory (prefix="upquake-ragdoll-") as temp:
		base = Path (temp)
		smoke.stage (base / "id1", packs["id1"])
		command = [str (exe), "-basedir", temp, "-quake2dir", str (args.quake2.resolve ()), "-userdir", str (base / "user"), "-noudp",
			"-nojoy", "-window", "-novsync", "-width", "320", "-height", "200"]
		if args.quake3:
			command += ["-quake3dir", str (args.quake3.resolve ())]
		env = dict (os.environ, SDL_AUDIODRIVER="dummy")
		if not (smoke.WINDOWS or smoke.MACOS):
			env["SDL_VIDEODRIVER"] = smoke.RENDERERS["glquake"]
		return smoke.run_script (command + ["+exec", "smoke.cfg"], base, base / "id1", env,
			"debugmode 0\nhost_maxfps 72\n" + commands + "echo FINISHED\ntoggleconsole\nquit\n", args.timeout)


def looked (output, name):
	return output.partition (f"LOOK {name} ")[2].partition ("LOOKED")[0]


BODY = re.compile (r"^ *\d+ (living )?(\S+) ent (-?\d+): core (-?\d+) (-?\d+) (-?\d+) \(started (-?\d+) (-?\d+) (-?\d+)\) speed (\d+)(.*)$", re.M)


def bodies (output, name, ent=None):
	"""The dead there, as (model, how far below where it began, speed, the rest)"""
	return [(m[2], int (m[9]) - int (m[6]), int (m[10]), m[11]) for m in BODY.finditer (looked (output, name))
		if not m[1] and (ent is None or int (m[3]) == ent)]


def fallen (output, name):
	"""What's wrong with how the player lies"""
	found = bodies (output, name, 1)
	if len (found) != 1:
		return f"{len (found)} bodies for the player"
	model, below, speed, rest = found[0]
	if not model.startswith ("q2:players/male/"):
		return f"the body was {model}"
	if not 5 < below < 60 or speed > 20:
		return f"the body was {below} units down, going {speed}"
	return None if "gun loose" in rest else "the gun stayed in the hand"


def finished (output, names):
	if "FINISHED" not in output:
		return "the commands didn't all run"
	lost = [name for name in names if not looked (output, name)]
	return f"it never got to {lost}" if lost else None


def check_arena (output):
	problem = finished (output, ("alive", "dying", "dead", "back", "gibbed", "often", "left"))
	if problem:
		return problem
	if bodies (output, "alive"):
		return "a body before anyone died"
	if len (bodies (output, "dying", 1)) != 1:
		return "no body on dying"
	problem = fallen (output, "dead")
	if problem:
		return problem
	if bodies (output, "back", 1):
		return "the player came back as a body"
	if not any ("gibbed" in b[3] for b in bodies (output, "gibbed", 1)) or "gibbed into" not in output:
		return "300 points of damage didn't gib"
	if bodies (output, "often", 1):
		return "the player kept a body"
	if not 0 < len (bodies (output, "often")) <= DEATHS + 2:
		return f"{len (bodies (output, 'often'))} bodies after dying often"
	if bodies (output, "left"):
		return "bodies followed to the next map"
	return None


def check_campaign (output):
	problem = finished (output, ("alive", "dying", "dead", "back", "gibbed", "again")) or fallen (output, "dead")
	if problem:
		return problem
	if len (bodies (output, "dying", 1)) != 1:
		return "no body on dying"
	for name in ("alive", "back", "again"):
		if bodies (output, name):
			return f"a body while {name}"
	return None if any ("gibbed" in b[3] for b in bodies (output, "gibbed", 1)) else "the rocket didn't gib"


def check_turning (output):
	if "FINISHED" not in output:
		return "the commands didn't all run"
	heights = {}
	for moment, name, fraction in re.findall (r"PROBE (\w+) (\w+) \n.*?there hits at ([\d.]+)", output):
		z = {**BRIDGE, **HATCHES}[name][2]
		heights[moment, name] = z - 1000 * float (fraction)
	for name in BRIDGE:
		if not heights.get (("before", name), 0) < -100:
			return f"a body would find the raised bridge lying down: {heights}"
		if not abs (heights.get (("after", name), 0) + 16) < 3:
			return f"a body would fall through the lowered bridge: {heights}"
	if all (heights.get (("during", name)) in (heights["before", name], heights["after", name]) for name in BRIDGE):
		return f"the bridge didn't turn on its way: {heights}"
	for name in HATCHES:
		if not abs (heights.get (("before", name), 0) + 152) < 3 or not heights.get (("after", name), 0) < -300:
			return f"a body wouldn't find the hatches as they are: {heights}"
	return None


def check_off (output):
	"""It's as the game has it: no body, and on an arena its own frames of dying"""
	names = re.findall (r"LOOK (\w+)", output)
	problem = finished (output, names)
	if problem:
		return problem
	if "deadflag" not in looked (output, "dying") or "deadflag" not in looked (output, "dead"):
		return "the player didn't die"
	frames = [re.findall (r"^frame +(\S+)", looked (output, name), re.M) for name in ("dying", "dead")]
	if "Playing Quake II's gameplay" in output and frames[0] == frames[1]:
		return f"the player stayed at frame {frames[0]}"
	return "there was a ragdoll" if "ragdoll:" in output or any (bodies (output, name) for name in names) else None


OBITUARY = re.compile (r"^(?!You |\S+ is played)\w+ (?:was|ate|almost dodged|chewed|rides|accepts|eats|is|tried|blew|becomes|cratered|sank|visits"
	r"|burst|fell|can't|discharges|suicides|died|gulped|sleeps|turned|melted|couldn't)\b.*$", re.M)


def check_match (output):
	problem = finished (output, ("match",))
	if problem:
		return problem
	if "Native bots failed" in output or "Native bots stopped" in output:
		return "the bots gave up"
	fell = re.findall (r"^ragdoll: q2:players/male/\S+, \d+ parts", output, re.M)
	died = OBITUARY.findall (output)
	if not died:
		return "nobody died"
	return None if len (fell) == len (died) else f"{len (died)} died and {len (fell)} fell as ragdolls: {died}"


STATE = re.compile (r"^(health \S+, at .*|(?:origin|velocity|angles|mins|maxs|solid|movetype|takedamage|health|deadflag|frame|modelindex|flags|frags|view_ofs) .*)$", re.M)


def state (output, names, hops):
	"""What the game itself has of the player at each moment.  Quake throws its dying up, and picks how they fall, by chance;
	and Quake II's levels make things of their own by chance."""
	chance = {"dying": ("origin", "velocity", "flags", "frame"), "dead": ("frame", )} if hops else {}
	return {name: [re.sub (r"\d+ entities, ", "", line) for line in STATE.findall (looked (output, name))
		if not line.startswith (chance.get (name, ("-", )))] for name in names}


def main ():
	parser = argparse.ArgumentParser (description=__doc__)
	parser.add_argument ("--data", type=Path, required=True, help="Quake installation, with id1/pak0.pak")
	parser.add_argument ("--quake2", type=Path, required=True, help="Quake II installation, with baseq2/pak0.pak")
	parser.add_argument ("--quake3", type=Path, help="Quake III Arena installation, with baseq3/pak0.pk3")
	parser.add_argument ("--build-dir", type=Path, default=smoke.HERE / "build")
	parser.add_argument ("--timeout", type=float, default=120)
	args = parser.parse_args ()
	packs = smoke.content (args.data.resolve ())
	if not packs:
		parser.error ("no id1/pak0.pak there")
	exe = args.build_dir.resolve () / ("glquake" + (".exe" if smoke.WINDOWS else ""))
	games = {}
	for level in ["dm4", "q2:q2dm1"] + (["q3:q3dm1"] if args.quake3 else []):
		games[f"deaths on {level}"] = (arena (level), check_arena)
		games[f"bots on {level}"] = (match (level), check_match)
	games["the campaign"] = (campaign (), check_campaign)
	games["doors that turn"] = (turning (), check_turning)
	for name, setting in (("ragdolls", "cl_ragdolls 0\n"), ("enhancements", "r_enhanced 0\n")):
		games[f"no {name}, on dm4"] = (arena ("dm4", setting), check_off)
		games[f"no {name}, in the campaign"] = (campaign (setting), check_off)
	with concurrent.futures.ThreadPoolExecutor (min (6, os.cpu_count () or 1)) as pool:
		played = dict (zip (games, pool.map (lambda game: run (exe, args, packs, game[0]), games.values ())))

	failed = False
	for name, (_, check) in games.items ():
		problem, output = played[name]
		problem = problem or check (output)
		if not problem and name.startswith ("no "):		# and the same game with them as without
			on = "deaths on dm4" if "dm4" in name else "the campaign"
			moments = ("alive", "dying", "dead")
			a, b = (state (text, moments, "dm4" in name) for text in (played[on][1], output))
			for moment in moments:
				if not a[moment] or a[moment] != b[moment]:
					problem = problem or f"{moment}, the game had {b[moment]}, and with ragdolls {a[moment]}"
		print (f"{'FAIL' if problem else 'PASS'} {name}" + (f": {problem}" if problem else ""))
		if problem:
			print (output[-6000:])
			failed = True
	raise SystemExit (failed)


if __name__ == "__main__":
	main ()
