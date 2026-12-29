#!/usr/bin/env python3
# Copyright (C) 2026 the upQuake developers
#
# This program is free software; you can redistribute it and/or modify it
# under the terms of the GNU General Public License as published by the Free
# Software Foundation; either version 2 of the License, or (at your option)
# any later version.  It is distributed WITHOUT ANY WARRANTY; see LICENSE.

"""Check in glquake that Quake II's player, bots and monsters lean, step and land on living rigs, flinch from what hits them and
fall as ragdolls, and that Quake III's player and bots do the same, on each game's maps and in the campaign: death, gibbing,
respawning, bodies cleared away, doors that turn, and the same game underneath with ragdolls or all enhancements off.
Needs Quake's and Quake II's installations; Quake III's maps and player if it's given."""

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


def arena (level, settings="", game="quake2"):
	"""Die, lie there, come back; be gibbed; then die often, and leave."""
	text = HEAD + settings + f"deathmatch 1\ngameplay {game}\nmap {level}\n" + wait (60) + "give a\nimpulse 7\n" + wait (60) + look ("alive")
	text += "sv_testkill self\n" + wait (3) + look ("dying") + wait (300) + look ("dead")
	text += "+attack\n" + wait (4) + "-attack\n" + wait (10) + look ("back")
	text += "sv_testkill self 10\n" + wait (5) + look ("hurt") + wait (260) + look ("over")
	text += "sv_testkill self 300\n" + wait (4) + look ("gibbed") + wait (120) + "+attack\n" + wait (4) + "-attack\n" + wait (10)
	for _ in range (DEATHS):
		text += "sv_testkill self\n" + wait (150) + "+attack\n" + wait (4) + "-attack\n" + wait (10)
	return text + look ("often") + "map start\n" + wait (30) + look ("left")


def campaign (settings="", game="authentic", chase=True):
	"""Die by the console, restart, then by a rocket at the feet with little health left."""
	# id's game doesn't hear "kill" for the first five seconds
	text = (HEAD if chase else HEAD.replace ("chase_active 1", "chase_active 0")) + settings + f"gameplay {game}\nmap q2:base1\nhost_framerate 0.06\n" + wait (110) + "host_framerate 0.0139\n" + look ("alive") + "kill\n" + wait (3) + look ("dying") + wait (300) + look ("dead")
	text += "restart\n" + wait (110) + look ("back") + "give Rocket Launcher\ngive Rockets\nuse Rocket Launcher\n" + wait (110)
	# hurt by one first, with health to spare, and left to recover from it
	text += "give health 999\nsv_setpos 128 -320 24 80 0\n" + wait (10) + "+attack\n" + wait (6) + "-attack\n" + wait (6) + look ("hurt") + wait (260) + look ("over")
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


# Every kind of monster, by how it goes: as a body, as one that then goes off, or by its own way alone
BODIES = {"soldier_light": "soldier", "soldier": "soldier", "soldier_ss": "soldier", "infantry": "infantry", "gunner": "gunner",
	"berserk": "berserk", "gladiator": "gladiatr", "chick": "bitch", "medic": "medic", "mutant": "mutant", "parasite": "parasite",
	"brain": "brain", "tank": "tank", "tank_commander": "tank", "flipper": "flipper"}
OTHERS = {"hover": "hover", "flyer": None, "floater": None, "supertank": None, "boss2": None, "jorg": None}
KINDS = [*BODIES, *OTHERS]
# What each lives through, hit unawares; and those with no rig, who only have id's own frames of it
HURTS = {"soldier_light": 4, "soldier": 5, "soldier_ss": 6, "infantry": 20, "gunner": 30, "berserk": 40, "gladiator": 60, "chick": 30, "medic": 50,
	"mutant": 50, "parasite": 30, "brain": 50, "tank": 90, "tank_commander": 120, "flipper": 10, "hover": 40, "flyer": 8, "floater": 30,
	"supertank": 150, "boss2": 200, "jorg": 300}
RIGID = ("supertank", "boss2", "jorg")
GROUPS = 4
SQUARE = "map q2:base1\n" + wait (40) + "god\nnotarget\nsv_testkill all 9999\nsv_setpos -904 780 -24 25 90\n" + wait (10)


def monsters (kinds, settings=""):
	"""Stand one of each before the player, kill it, and shoot what's left to pieces"""
	text = HEAD.replace ("chase_active 1", "chase_active 0") + settings + SQUARE
	for kind in kinds:
		text += f"echo KIND {kind}\nsv_testkill spawn monster_{kind}\n" + wait (20) + "sv_testkill all\n" + wait (3) + f"echo LOOK {kind}1\ncl_raginfo\necho LOOKED\n"
		text += wait (150) + f"echo LOOK {kind}2\ncl_raginfo\necho LOOKED\n"
		text += wait (50) + f"echo LOOK {kind}later\ncl_raginfo\necho LOOKED\nsv_testkill bodies 9999\n" + wait (4) + f"echo LOOK {kind}3\ncl_raginfo\necho LOOKED\n"
	return text


def flinches (kinds, settings=""):
	"""Hurt one of each, leave it to recover, then hurt it again and kill it as it flinches"""
	text = HEAD.replace ("chase_active 1", "chase_active 0") + settings + SQUARE
	for kind in kinds:
		text += f"echo KIND {kind}\nsv_testkill spawn monster_{kind}\n" + wait (20) + f"sv_testkill all {HURTS[kind]}\n" + wait (6)
		text += f"echo LOOK {kind}1\ncl_raginfo\necho LOOKED\n" + wait (270) + f"echo LOOK {kind}2\ncl_raginfo\necho LOOKED\n"
		text += f"sv_testkill all {HURTS[kind]}\n" + wait (6) + "sv_testkill all\n" + wait (6) + f"echo LOOK {kind}3\ncl_raginfo\necho LOOKED\n"
		text += "sv_testkill bodies 9999\n" + wait (10)		# or a medic may raise them
	return text


def thrown (settings=""):
	"""Kill Jorg, then hurt and kill the Makron he throws off, who isn't a monster_makron by name; and shoot what's left of him"""
	text = HEAD.replace ("chase_active 1", "chase_active 0") + settings + SQUARE + "sv_testkill spawn monster_jorg\n" + wait (20) + "sv_testkill all\n" + wait (520)
	text += "echo LOOK thrown\ncl_raginfo\necho LOOKED\nsv_testkill all 200\n" + wait (6) + "echo LOOK hurt\ncl_raginfo\necho LOOKED\n" + wait (270)
	text += "sv_testkill all\n" + wait (4) + "echo LOOK dying\ncl_raginfo\necho LOOKED\n" + wait (150) + "echo LOOK dead\ncl_raginfo\necho LOOKED\n"
	return text + "sv_testkill all\nsv_testkill bodies 9999\n" + wait (4) + "echo LOOK burst\ncl_raginfo\necho LOOKED\n"


MOVED = re.compile (r"motion ([\d.]+), ground ([\d.]+): feet (\S+) (\S+) \S+ \S+, body (\S+), landing (\S+), lean (\S+) (\S+), trail (\S+), bank (\S+), round (\S+) (\S+), flinch (\S+) (\S+)")


def moving (settings="", monsters="", game="authentic"):
	"""The campaign's player turns where they stand, stops, sets off, jumps and comes down; then a berserk and a flyer give chase"""
	def looks (name, times, apart):
		return "".join (wait (apart) + f"echo LOOK {name}{i}\ncl_raginfo\necho LOOKED\n" for i in range (times))
	text = HEAD + settings + f"gameplay {game}\nmap q2:base1\n" + wait (60) + "notarget\n+left\n" + looks ("turning", 6, 5) + "-left\n" + wait (90) + looks ("stood", 1, 1)
	text += "+forward\n" + looks ("off", 8, 4) + "-forward\n" + wait (60) + "+jump\n" + wait (4) + "-jump\n" + looks ("landing", 20, 4)
	for kind in ("berserk", "flyer") if game == "authentic" else ():
		text += SQUARE.replace ("-24 25 90", "-24 0 90") + "chase_active 0\n" + monsters + f"sv_testkill spawn monster_{kind}\n" + wait (30) + "notarget\n+attack\n" + wait (2)
		text += "-attack\nsv_setpos -960 880 -24 5 30\n" + looks (kind, 25, 6)
	return text


def check_moving (player=True, monster=True, body="q2:players/male/"):
	def check (output):
		if "FINISHED" not in output:
			return "the commands didn't all run"
		if "hit reaction lost" in output:
			return "a rig lost its own"
		def most (name, model, *which):
			found = []
			for text in re.findall (rf"LOOK {name}\d+ \n(.*?)LOOKED", output, re.S):
				found += [m.groups () for m in MOVED.finditer (text[text.find (f"living {model}"):] if f"living {model}" in text else "")][:1]
			return max ((abs (float (m[i])) for m in found for i in which), default=-1)
		marine, berserk, flyer = body, "q2:=models/monsters/berserk/", "q2:=models/monsters/flyer/"
		# what, the least there should be of it if it's on, and whether it is
		wanted = {"trailing a turn": (most ("turning", marine, 8), 2, player), "feet left by it": (most ("turning", marine, 10, 11), 4, player),
			"leaning as it sets off": (most ("off", marine, 6, 7), 2.5, player), "giving as it lands": (most ("landing", marine, 5), 0.4, player),
			"a berserk's lean": (most ("berserk", berserk, 0) and most ("berserk", berserk, 6, 7), 1, monster),
			"a flyer's bank": (most ("flyer", flyer, 0) and most ("flyer", flyer, 9), 1, monster)}
		if body == SARGE:		# whose own legs step round after a turn, and who has no monsters here
			wanted = {what: (had, least, on and what != "feet left by it") for what, (had, least, on) in wanted.items () if not what.startswith ("a ")}
		for what, (had, least, on) in wanted.items ():
			if had < 0 or (had < least if on else had > 0.05):
				return f"{what} was {had}: {wanted}"
		over = max (most ("stood", marine, i) for i in (6, 7, 8, 10, 11))
		return f"standing still, they hadn't come to rest: {over}" if over > 1 else None
	return check


JUMPS = 4


def jumping (level, settings="", game="quake2"):
	"""An arena's player jumps where they stand, and comes down, at different moments"""
	text = HEAD + settings + f"deathmatch 1\ngameplay {game}\nmap {level}\n" + wait (90)
	for jump in range (JUMPS):
		text += f"echo LOOK ready{jump}\ncl_raginfo\necho LOOKED\n+jump\n" + wait (4) + "-jump\n"
		text += "".join (wait (2) + f"echo LOOK jump{jump}_{i}\ncl_raginfo\necho LOOKED\n" for i in range (45)) + wait (40 + 3 * jump)
	return text


def check_jumping (lands=True, body="q2:players/"):
	def check (output):
		if "FINISHED" not in output:
			return "the commands didn't all run"
		def seen (name):
			found = []
			for text in re.findall (rf"LOOK {name} \n(.*?)LOOKED", output, re.S):
				mine = re.search (rf"living {body}\S* ent 1: .*\n\s*(motion .*)", text)
				found += [MOVED.search (mine[1])] if mine else []
			return [(float (m[2]), float (m[6])) for m in found if m]
		for jump in range (JUMPS):
			ready, went = seen (f"ready{jump}"), seen (rf"jump{jump}_\d+")
			if not ready or ready[0][0] < 1 or len (went) < 40:
				return f"jump {jump} didn't begin from the ground on a rig: {ready}, {len (went)} moments"
			ground, landing = [g for g, _ in went], max (abs (x) for _, x in went)
			if min (ground) > 0 or ground[-1] < 1:
				return f"in jump {jump} the feet's hold on the ground was {ground}"
			if landing < 0.4 if lands else landing > 0.05:
				return f"jump {jump} landed with {landing}"
		return None
	return check


def struck (settings=""):
	"""Quake III's player is hurt twice, and left to recover from each; then killed as they flinch"""
	text = HEAD + settings + "deathmatch 1\ngameplay quake3\nmap q3:q3dm1\n" + wait (90) + look ("alive")
	for name, damage in (("light", 8), ("hard", 60)):
		text += f"sv_testkill self {damage}\n" + "".join (wait (3) + look (f"{name}{i}") for i in range (12)) + wait (160) + look (f"{name}over")
	return text + "sv_testkill self 10\n" + wait (5) + "sv_testkill self\n" + wait (3) + look ("dying") + wait (300) + look ("dead")


def check_struck (kept=True, turned=True):
	"""No frames of theirs show pain: they bend the way the hit went, further for a harder one.  A rig is theirs all along, or with cl_liverigs 0 only then"""
	def check (output):
		problem = finished (output, ("alive", "light0", "lightover", "hard0", "hardover", "dying", "dead")) or fallen (output, "dead", SARGE)
		if problem:
			return problem
		if "hit reaction lost" in output:
			return "a rig lost its own"
		if "from its rig" not in output:
			return "they didn't fall from their rig"
		def bent (name):
			found = MOVED.search (looked (output, name))
			return max (abs (float (found[13])), abs (float (found[14]))) if found else None
		for name in ("alive", "lightover", "hardover"):
			if bool (living (output, name)) != kept:
				return f"{name}, on rigs were {living (output, name)}"
			if kept and bent (name) > 0.2:
				return f"{name}, they were still bent by {bent (name)}"
		light, hard = (max (bent (f"{name}{i}") or 0 for i in range (12)) for name in ("light", "hard"))
		if not (2 < light < hard < 20 if turned else light == hard == 0):
			return f"a light hit bent them by {light}, and a hard one by {hard}"
		return None
	return check


def raised ():
	"""A medic among four dead soldiers; and a saved game with a body in it"""
	text = HEAD.replace ("chase_active 1", "chase_active 0") + SQUARE
	for x in (-960, -930, -880, -850):
		text += f"sv_setpos {x} 780 -24 25 90\n" + wait (3) + "sv_testkill spawn monster_soldier\n" + wait (20)
	text += "sv_testkill all\n" + wait (150) + "echo LOOK dead\ncl_raginfo\necho LOOKED\nsave bodies\nsv_setpos -904 700 -24 25 90\n" + wait (3)
	text += "sv_testkill spawn monster_medic\nhost_framerate 0.03\n" + wait (1500) + "echo LOOK raised\ncl_raginfo\necho LOOKED\nsv_testkill all 9999\n" + wait (5)
	return text + "load bodies\n" + wait (40) + "echo LOOK loaded\ncl_raginfo\necho LOOKED\n"


def match (level, game="quake2"):
	return f"developer 1\ngameplay {game}\nfraglimit 0\ntimelimit 0\nbotmatch 5 {level}\n" + wait (720) + "host_framerate 0.03\n" + \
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


def living (output, name):
	"""The living there on rigs, as (model, whose)"""
	return [(m[2], int (m[3])) for m in BODY.finditer (looked (output, name)) if m[1]]


MARINE, SARGE = "q2:players/male/", "q3:ragdoll"


def fallen (output, name, player=MARINE):
	"""What's wrong with how the player lies"""
	found = bodies (output, name, 1)
	if len (found) != 1:
		return f"{len (found)} bodies for the player"
	model, below, speed, rest = found[0]
	if not model.startswith (player):
		return f"the body was {model}"
	if not 5 < below < 60 or speed > 20:
		return f"the body was {below} units down, going {speed}"
	return None if "gun loose" in rest else "the gun stayed in the hand"


def finished (output, names):
	if "FINISHED" not in output:
		return "the commands didn't all run"
	lost = [name for name in names if not looked (output, name)]
	return f"it never got to {lost}" if lost else None


def check_arena (output, player=MARINE):
	problem = finished (output, ("alive", "dying", "dead", "back", "hurt", "over", "gibbed", "often", "left"))
	if problem:
		return problem
	for name in ("alive", "hurt", "over"):
		if [n for model, n in living (output, name) if model.startswith (player)] != [1]:
			return f"{name}, on rigs were {living (output, name)}"
	if bodies (output, "alive"):
		return "a body before anyone died"
	if len (bodies (output, "dying", 1)) != 1:
		return "no body on dying"
	problem = fallen (output, "dead", player)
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


def check_campaign (output, player=MARINE, rigs=True):
	problem = finished (output, ("alive", "dying", "dead", "back", "gibbed", "again")) or fallen (output, "dead", player)
	if problem:
		return problem
	if len (bodies (output, "dying", 1)) != 1:
		return "no body on dying"
	for name in ("alive", "back", "hurt", "over", "again"):
		if bodies (output, name):
			return f"a body while {name}"
		if (1 in [n for _, n in living (output, name)]) != rigs:
			return f"{name}, on rigs were {living (output, name)}"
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


def check_monsters (kinds):
	def check (output):
		problem = finished (output, [f"{kind}{i}" for kind in kinds for i in (1, 2, "later", 3)])
		if problem:
			return problem
		for kind in kinds:
			number = re.search (rf"monster_{kind} is number ([1-9]\d*)", output)
			if not number:
				return f"there was no {kind}"
			dying, dead, burst = (bodies (output, f"{kind}{i}", int (number[1])) for i in (1, 2, 3))
			name = f"q2:=models/monsters/{BODIES.get (kind) or OTHERS.get (kind)}/tris.md2"
			if kind in OTHERS:
				if [b[0] for b in dying] != ([name] if OTHERS[kind] else []) or dead or burst:
					return f"{kind} should go its own way: {dying}, {dead}, {burst}"
				continue
			if [b[0] for b in dying + dead + burst] != [name] * 3:
				return f"{kind} wasn't a body throughout: {dying}, {dead}, {burst}"
			# one may topple over late, just as it's looked at; but not both times
			later = bodies (output, f"{kind}later", int (number[1]))
			if not -15 < dead[0][1] < 100 or not later or min (dead[0][2], later[0][2]) > 20:
				return f"{kind} lay badly: {dead}, {later}"
			if "gibbed" in dead[0][3] or "gibbed" not in burst[0][3]:
				return f"{kind} should burst only once it's shot again: {dead}, {burst}"
			if ("gun loose" in burst[0][3]) != kind.startswith ("soldier"):
				return f"only a soldier has a gun to drop: {burst}"
		return None
	return check


def check_flinches (kinds, kept=True):
	"""A rig is theirs for as long as they live, or with cl_liverigs 0 only while they flinch"""
	def check (output):
		problem = finished (output, [f"{kind}{i}" for kind in kinds for i in (1, 2, 3)])
		if problem:
			return problem
		if "hit reaction lost" in output:
			return "a rig lost its monster"
		for kind in kinds:
			said = output.partition (f"KIND {kind} ")[2].partition ("KIND ")[0]
			number = re.search (rf"monster_{kind} is number ([1-9]\d*)", said)
			if not number:
				return f"there was no {kind}"
			hurt, over = (living (output, f"{kind}{i}") for i in (1, 2))
			rig = [] if kind in RIGID else [int (number[1])]
			if [n for _, n in hurt] != rig or [n for _, n in over] != (rig if kept else []):
				return f"{kind} hurt was on {hurt}, and later on {over}"
			# (but a barracuda out of water, whose own frames may have it in the floor by then)
			if kind in BODIES and kind != "flipper" and (said.count ("from its rig") != 1 or len (bodies (output, f"{kind}3", int (number[1]))) != 1):
				return f"{kind} didn't fall from how it flinched"
			if len (re.findall (r"^hit reaction: part", said, re.M)) != (0 if kind in RIGID else 2):
				return f"{kind} was hurt twice, and flinched {re.findall (r'^hit reaction: part.*', said, re.M)}"
		return None
	return check


def check_thrown (output):
	names = ("thrown", "hurt", "dying", "dead", "burst")
	problem = finished (output, names)
	if problem:
		return problem
	# after the square's own monsters: Jorg, him twice, and then nobody
	if [int (n) for n in re.findall (r"sv_testkill: (\d+) hurt", output)][1:5] != [1, 1, 1, 0]:
		return f"Jorg threw nobody to hurt and kill: {hurt (output)}"
	if "hit reaction" in output.partition ("LOOK thrown")[2]:
		return "the Makron Jorg threw flinched on a rig"
	for name in names:
		if bodies (output, name) or living (output, name):
			return f"the Makron Jorg threw was a ragdoll too, {name}: {bodies (output, name)}, {living (output, name)}"
	return None


def check_still (output):
	if "FINISHED" not in output:
		return "the commands didn't all run"
	return "they flinched" if "hit reaction" in output or "from its rig" in output else None


def check_raised (output):
	problem = finished (output, ("dead", "raised", "loaded"))
	if problem:
		return problem
	if len (bodies (output, "dead")) != 4:
		return f"{len (bodies (output, 'dead'))} bodies of four soldiers"
	if len (bodies (output, "raised")) >= 4:
		return "the medic raised nobody, or their bodies stayed"
	return "a body came back with the saved game" if bodies (output, "loaded") else None


def hurt (output):
	return re.findall (r"sv_testkill: \d+ hurt", output)


def check_monsters_off (output):
	if "FINISHED" not in output:
		return "the commands didn't all run"
	return "there was a ragdoll" if "ragdoll:" in output or "hit reaction" in output else None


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
	return "there was a ragdoll" if "ragdoll:" in output or "hit reaction" in output or any (bodies (output, name) for name in names) else None


OBITUARY = re.compile (r"^(?!You |\S+ is (?:played|stuck))\w+ (?:was|ate|almost dodged|chewed|rides|accepts|eats|is|tried|blew|becomes|cratered|sank|visits"
	r"|burst|fell|can't|discharges|suicides|died|gulped|sleeps|turned|melted|couldn't"
	r"|tries to put|mows down|checks his|gets a frag|loses another|became one|joins the|sucks it)\b.*$", re.M)


def check_match (output, player=MARINE):
	problem = finished (output, ("match",))
	if problem:
		return problem
	if "Native bots failed" in output or "Native bots stopped" in output:
		return "the bots gave up"
	fell = re.findall (rf"^ragdoll: {player}\S*, \d+ parts", output, re.M)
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
	if args.quake3:
		for level in ("dm4", "q2:q2dm1", "q3:q3dm1"):
			games[f"Quake III's deaths on {level}"] = (arena (level, game="quake3"), lambda output: check_arena (output, SARGE))
			games[f"Quake III's jumping on {level}"] = (jumping (level, game="quake3"), check_jumping (body=SARGE))
		games["Quake III's jumping with cl_playerland 0"] = (jumping ("dm4", "cl_playerland 0\n", "quake3"), check_jumping (False, SARGE))
		games["Quake III's moving"] = (moving (game="quake3"), check_moving (body=SARGE))
		games["Quake III's moving with a player's settings 0"] = (moving ("cl_playerlean 0\ncl_playerfeet 0\ncl_playerland 0\n", game="quake3"), check_moving (player=False, body=SARGE))
		games["Quake III's flinches"] = (struck (), check_struck ())
		games["Quake III's flinches with cl_liverigs 0"] = (struck ("cl_liverigs 0\n"), check_struck (kept=False))
		games["Quake III's flinches with cl_painturn 0"] = (struck ("cl_painturn 0\n"), check_struck (turned=False))
		games["Quake III's flinches with cl_hitreactions 0"] = (struck ("cl_hitreactions 0\n"), check_still)
		games["Quake III's bots on q3:q3dm1"] = (match ("q3:q3dm1", "quake3"), lambda output: check_match (output, SARGE))
		games["Quake III's player in the campaign"] = (campaign (game="quake3"), lambda output: check_campaign (output, SARGE))
		games["Quake III's player in the campaign, in first person"] = (campaign (game="quake3", chase=False), lambda output: check_campaign (output, SARGE, rigs=False))
	games["the campaign"] = (campaign (), check_campaign)
	games["the campaign, in first person"] = (campaign (chase=False), lambda output: check_campaign (output, rigs=False))
	games["doors that turn"] = (turning (), check_turning)
	for i in range (GROUPS):
		games[f"monsters, part {i + 1}"] = (monsters (KINDS[i::GROUPS]), check_monsters (KINDS[i::GROUPS]))
		games[f"no ragdolls, monsters, part {i + 1}"] = (monsters (KINDS[i::GROUPS], "cl_ragdolls 0\n"), check_monsters_off)
		games[f"flinches, part {i + 1}"] = (flinches (KINDS[i::GROUPS]), check_flinches (KINDS[i::GROUPS]))
	games["flinches with cl_liverigs 0"] = (flinches (("soldier", "tank", "flyer", "brain"), "cl_liverigs 0\n"), check_flinches (("soldier", "tank", "flyer", "brain"), False))
	games["moving"] = (moving (), check_moving ())
	for level in ["dm4", "q2:q2dm1"] + (["q3:q3dm1"] if args.quake3 else []):
		games[f"jumping on {level}"] = (jumping (level), check_jumping ())
	games["jumping with cl_playerland 0"] = (jumping ("dm4", "cl_playerland 0\n"), check_jumping (False))
	games["moving with a player's settings 0"] = (moving ("cl_playerlean 0\ncl_playerfeet 0\ncl_playerland 0\n"), check_moving (player=False))
	games["moving with cl_monstermotion 0"] = (moving ("cl_monstermotion 0\n"), check_moving (monster=False))
	for name in ("cl_hitreactions", "cl_ragdolls", "r_enhanced"):
		games[f"flinches with {name} 0"] = (flinches (("soldier", "tank", "flyer"), f"{name} 0\n"), check_still)
	games["the Makron Jorg throws"] = (thrown (), check_thrown)
	games["monsters raised, and saved"] = (raised (), check_raised)
	for name, setting in (("ragdolls", "cl_ragdolls 0\n"), ("enhancements", "r_enhanced 0\n")):
		games[f"no {name}, on dm4"] = (arena ("dm4", setting), check_off)
		games[f"no {name}, in the campaign"] = (campaign (setting), check_off)
		if args.quake3:
			games[f"no {name}, Quake III's on dm4"] = (arena ("dm4", setting, "quake3"), check_off)
	with concurrent.futures.ThreadPoolExecutor (min (10, os.cpu_count () or 1)) as pool:
		played = dict (zip (games, pool.map (lambda game: run (exe, args, packs, game[0]), games.values ())))

	failed = False
	for name, (_, check) in games.items ():
		problem, output = played[name]
		problem = problem or check (output)
		if not problem and "monsters, part" in name and name.startswith ("no "):		# as many were there to be hurt each time
			on = hurt (played[name.replace ("no ragdolls, ", "")][1])
			problem = None if hurt (output) == on and on else f"those hurt were {hurt (output)}, and with ragdolls {on}"
		elif not problem and name.startswith ("no "):		# and the same game with them as without
			on = "Quake III's deaths on dm4" if "Quake III" in name else "deaths on dm4" if "dm4" in name else "the campaign"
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
