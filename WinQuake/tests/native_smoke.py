#!/usr/bin/env python3
# Copyright (C) 2026 the upQuake developers
#
# This program is free software; you can redistribute it and/or modify it
# under the terms of the GNU General Public License as published by the Free
# Software Foundation; either version 2 of the License, or (at your option)
# any later version.  It is distributed WITHOUT ANY WARRANTY; see LICENSE.

"""Check in glquake that Quake II's campaign plays with its own game: a fight,
a level change and back, saves, death and a restart, and with Quake's player in
it. With --maps, that every level of it plays, saves and loads. Needs both
games' installations."""

import argparse
import concurrent.futures
import math
import os
from pathlib import Path
import re
import struct
import sys
import tempfile

sys.path.insert (0, str (Path (__file__).resolve ().parent.parent))
import smoke

MAPS = """base1 base2 base3 train bunk1 ware1 ware2 jail1 jail2 jail3 jail4 jail5 security mintro mine1 mine2 mine3 mine4
	fact1 fact2 fact3 power1 power2 cool1 waste1 waste2 waste3 biggun hangar1 hangar2 lab command strike space
	city1 city2 city3 boss1 boss2""".split ()
SESSIONS = 6
FAST = "r_norefresh 1\nhost_maxfps 1000\nhost_framerate 0.015\n"
# each frame as long as the last, however slowly they are drawn
STEADY = "host_framerate 0.0138889\n"


def wait (frames):
	return "wait\n" * frames


HEALTH = 80		# what the player has from the fight on


def fight ():
	"""Stand before a soldier till they've hurt the player, shoot them, and go to the next level and back.
	Once hurt, nothing more can hurt them: how much would is a matter of luck.  "kill" still does."""
	return (STEADY + "skill 1\nmap q2:base1\nsave toosoon\n" + wait (100) + "echo BEGUN\ngameplay_info\nsv_setpos -904 780 -24 0 90\n" + wait (170)
		+ f"echo HURT\ngameplay_info\ngod\ngive Health {HEALTH}\ngive Machinegun\ngive Bullets\n" + wait (10) + "use Machinegun\n" + wait (90)
		+ "+attack\n" + wait (30) + "save fight\n" + wait (100) + "-attack\nsv_setpos -1776 1540 0\n" + wait (15)
		+ wait (100) + "echo NEXT\ngameplay_info\nsave next\nsv_setpos 840 2292 -40\n" + wait (15)
		+ wait (100) + "echo BACK\ngameplay_info\nsave back\n" + wait (400) + "kill\n" + wait (60)
		+ "echo DEAD\ngameplay_info\nsave dead\nrestart\n" + wait (100) + "echo AGAIN\ngameplay_info\n")


def quakes ():
	"""Quake's player in it: a fight, a level on, Quake II's player back with only the key, and the save.
	The player can't be hurt: whether they'd live is a matter of luck"""
	return (STEADY + "skill 1\ngameplay quake\nmap q2:base1\n" + wait (100) + "echo QBEGUN\ngameplay_info\ngod\ngive Machinegun\ngive Bullets\ngive Railgun\n"
		+ "give Combat Armor\ngive Blue Key\nsv_setpos -2140 1536 -8\n" + wait (30) + "impulse 4\nsv_setpos -904 780 -24 0 90\n" + wait (60)
		+ "save qlast\n+attack\n" + wait (120) + "save qfight\n" + wait (60) + "-attack\nsv_setpos -1776 1540 0\n" + wait (115)
		+ "echo QNEXT\ngameplay_info\nsave qnext\ngameplay authentic\nrestart\n" + wait (60) + "echo QAGAIN\ngameplay_info\n"
		+ "sv_setpos 840 2292 -40\n" + wait (115) + "echo QBACK\ngameplay_info\nsave qback\nload qfight\n" + wait (60)
		+ "echo QLOADED\ngameplay_info\nsave qkept\n")


def arenas ():
	"""And Quake III's, with a rocket in the air in the save.  Nor can that player be hurt, but by "kill\""""
	return (STEADY + "skill 1\ngameplay quake3\nmap q2:base1\n" + wait (100) + "echo ABEGUN\ngameplay_info\nsave anew\ngod\ngive Machinegun\ngive Railgun\n"
		+ "give Combat Armor\ngive Rocket Launcher\ngive Blue Key\ngive Adrenaline\ngive Quad Damage\nsv_setpos -904 780 -24 0 270\n" + wait (60)
		+ "+attack\n" + wait (3) + "-attack\nsave arocket\nimpulse 2\n" + wait (60) + "sv_setpos -904 780 -24 0 90\n" + wait (60)
		+ "+attack\n" + wait (180) + "save afight\n-attack\nimpulse 24\n" + wait (60) + "sv_setpos -1776 1540 0\n" + wait (115)
		+ "echo ANEXT\ngameplay_info\nsave anext\ngameplay authentic\nrestart\n" + wait (60) + "echo AAGAIN\ngameplay_info\nsave aagain\n"
		+ "sv_setpos 840 2292 -40\n" + wait (115) + "echo ABACK\ngameplay_info\nsave aback\nload arocket\n" + wait (60)
		+ "echo ALOADED\ngameplay_info\nsave akept\n" + wait (400) + "kill\n" + wait (110) + "+attack\n" + wait (20) + "-attack\n" + wait (100)
		+ "echo ARESTARTED\ngameplay_info\nsave aagain2\n")


BROKEN3 = {
	"gun": (lambda t: re.sub (r"(?m)^quake3.want \d+", "quake3.want 77", t, count=1), "holds a weapon there isn't"),
	**{f"thing{i}": (lambda t, field=field, n=n: re.sub (rf"(?m)^{field} \d+", f"{field} {n}", t, count=1), "holds a thing there isn't")
		for i, (field, n) in enumerate ((field, n) for field in ("pers.q3holdable", "quake3.s.holdable") for n in (-4, 1, 200))},	# 1 is armor
	"doing": (lambda t: re.sub (r"(?m)^(quake3.s.time \d+)", r"\1\nquake3.s.weaponstate 12", re.sub (r"(?m)^quake3.s.weaponstate.*\n", "", t), count=1), "does what there isn't"),
	"whose": (lambda t: t.replace ("gameplay quake3\n", "gameplay quake4\n", 1), "doesn't know quake4's gameplay"),
}


# Ways through that a level may need: where from, facing, for how many frames, and which way and how far that must take them
PASSAGES = {
	"a ladder": ("cool1", (-1936, -240, -1238, -30, 270), "+forward", 220, 2, 360),
	"a crawl space": ("base1", (-392, -564, -79, 0, 90), "+movedown\n+forward", 210, 1, 200),
	"a current": ("waste2", (-1812, -868, -162, 0, 0), "", 60, 1, -100),
	"water that rises": ("city1", (-1632, -160, -303, 0, 0), "", 100, 2, 70),
}


def passages ():
	text = "skill 0\ngameplay quake3\n"
	for name, (level, where, keys, frames, _, _) in PASSAGES.items ():
		text += (f"map q2:{level}\n" + wait (40) + f"god\nnotarget\nsv_setpos {' '.join (map (str, where))}\n" + keys + "\n" + wait (frames)
			+ f"-forward\n-movedown\necho WENT {name}\ngameplay_info\n")
	return text


def check_passages (output, saves):
	for name, (level, where, _, _, axis, far) in PASSAGES.items ():
		part = output.partition (f"WENT {name} ")[2][:300]
		at = re.search (r"at (-?\d+) (-?\d+) (-?\d+),", part)
		if not at or f"Quake III's player, in q2:{level}" not in part:
			return f"nobody was there to go through {name}"
		went = int (at[axis + 1]) - where[axis]
		if went / far < 1:
			return f"{name} took them {went} units, not {far}"
	return None


def arenas_again ():
	text = STEADY + "gameplay authentic\nload afight\n" + wait (60)
	for name in BROKEN3:
		text += f"echo TRYING {name}\nload {name}\n" + wait (3)
	return text + "echo ASTILL\ngameplay_info\nsave astill\n"


BROKEN = {
	"function": (lambda t: re.sub (r"(?m)^think \w+", "think no_such_function", t, count=1), "no function called no_such_function"),
	"move": (lambda t: re.sub (r"(?m)^(monsterinfo.currentmove) \w+", r"\1 no_such_move", t, count=1), "no move called no_such_move"),
	"field": (lambda t: re.sub (r"(?m)^nextthink ", "nextthought ", t, count=1), "nothing called nextthought"),
	"newer": (lambda t: t.replace ("quake2level 1\n", "quake2level 9\n", 1), "it's version 9"),
	"short": (lambda t: t[:t.rfind ("\n", 0, len (t)//2) + 1], "it stops short"),
	"another": (lambda t: re.sub (r"(?m)^mapname .*", 'mapname "base2"', t, count=1), "its level is base2, not base1"),
	"models": (lambda t: t.replace ('"*1"', '"*2"', 1), "another version of the map base1"),
	"worldmodel": (lambda t: t.replace ('string 33 "maps/base1.bsp"', 'string 33 "other.md2"', 1), "the world model for base1 should be maps/base1.bsp"),
	"nameless": (lambda t: re.sub (r"(?m)^s.sound \d+", "s.sound 255", t, count=1), "s.sound is number 255, which has no name"),
	"thoughtless": (lambda t: re.sub (r"(?m)^think \w+\n", "", t), "is to think and has no thought"),
	"movetype": (lambda t: re.sub (r"(?m)^movetype 5$", "movetype 99", t, count=1), "nothing moves in way 99"),
	"aimless": (lambda t: re.sub (r"(?m)^monsterinfo.run \w+\n", "", t), "a monster doesn't know what to do"),
	"entity": (lambda t: re.sub (r"(?m)^owner \d+", "owner 5000", t, count=1), "5000 isn't a number it can be"),
}


# The same for the save as a whole: from the first level, or the second with the first left behind
BROKENWHOLE = {
	"mapname": ("fight", lambda t: t.replace ("map base1\n", "map base2\n", 1), "its level is base1, not base2"),
	"arena": ("fight", lambda t: t.replace ("map base1\n", "map q2dm1\n", 1), "q2dm1 isn't a level of the campaign"),
	"nomap": ("fight", lambda t: t.replace ("map base1\n", "map nowhere\n", 1), "nowhere can't be played"),
	"place": ("next", lambda t: re.sub (r"(?m)^spot .*", "spot nowhere", t, count=1), "has no place called nowhere"),
	"left": ("next", lambda t: re.sub (r"(?m)^(left \d+) base1$", r"\1 base3", t, count=1), "its level is base1, not base3"),
	"nolevel": ("fight", lambda t: t[:-len ("end\n")], "it's damaged"),
}


def summed (text):
	"""That save with its sum put right"""
	body, mark, _ = text.rpartition ("sum ")
	total = 2166136261
	for byte in body.encode ("latin-1"):
		total = (total ^ byte) * 16777619 & 0xffffffff
	return f"{body}{mark}{total:08x}\nend\n" if mark else text


def unsummed (text):
	"""What the sum's of: all past the version and the comment"""
	head = re.match (r"[^\n]*\n[^\n]*\n", text)[0]
	return head, text[len (head):]


def broken (text, change, part="level"):
	"""That save with one thing wrong in its level, or another part of it, the sizes and the sum put right again"""
	head, text = unsummed (text)
	parts = re.split (r"(?m)^((?:game|level|entry|left) \d+(?: \w+)?\n)", text)
	for i in range (1, len (parts), 2):
		kind, _, *name = parts[i].split ()
		if kind == part:
			tail = change (parts[i+1])
			parts[i+1] = tail
			parts[i] = " ".join ([kind, str (len (tail.encode ("latin-1"))), *name]) + "\n"
	return head + summed ("".join (parts))


def brokenwhole (text, change):
	head, text = unsummed (text)
	changed = change (text)
	return head + (summed (changed) if changed.endswith ("\nend\n") else changed)


MODELS, NUMBERED = 32, r"(?m)^(s\.modelindex[234]?) (\d+)$"


def names (level):
	"""The models a level's save has, by number"""
	return {int (n) - MODELS: name for n, name in re.findall (r'(?m)^string (\d+) "(.*)"$', level) if MODELS < int (n) < MODELS + 256}


def otherorder (level):
	"""The same level from a version that numbered its models the other way around"""
	mine = sorted (n for n, name in names (level).items () if name[0] != "*" and not name.startswith ("maps/"))
	other = dict (zip (mine, reversed (mine)))
	level = re.sub (r'(?m)^string (\d+) ', lambda m: f"string {other.get (int (m[1]) - MODELS, int (m[1]) - MODELS) + MODELS} ", level)
	return re.sub (NUMBERED, lambda m: f"{m[1]} {other.get (int (m[2]), int (m[2]))}", level)


def worn (save):
	"""Which models are to be seen in a save's level, but for what comes and goes"""
	level = re.split (r"(?m)^(?:level|entry) \d+\n", save)[1]
	called = names (level)
	return {called.get (int (n), n) for _, n in re.findall (NUMBERED, level) if n != "0"}


def loads ():
	text = STEADY + "gameplay quake\nload fight\n" + wait (100) + "echo LOADED\ngameplay_info\nsave fight2\n"		# can't be hurt, as in the save
	for name in [*BROKEN, *BROKENWHOLE, "sum"]:
		text += f"echo TRYING {name}\nload {name}\n" + wait (3)
	return (text + "echo STILL\ngameplay_info\nsave still\nload otherorder\n" + wait (60) + "echo REORDERED\ngameplay_info\nsave reordered\nload unsummed\n"
		+ wait (60) + "echo OLDER\ngameplay_info\ngameplay authentic\nload next\n" + wait (60) + "sv_setpos 840 2292 -40\n" + wait (15)
		+ wait (100) + "echo RETURNED\ngameplay_info\nsave returned\nmap start\n" + wait (40) + "load mapname\nload models\n" + wait (20) + "echo QUAKE\ngameplay_info\n"
		+ "map q2:q2dm1\n" + wait (40) + "echo ARENA\ngameplay_info\n")


def tour (maps):
	text = FAST
	for name in maps:
		text += (f"map q2:{name}\n" + wait (40) + "give all\ngod\n+attack\n" + wait (300) + f"-attack\nsave {name}\nload {name}\n" + wait (100)
			+ f"echo TOUR {name}\ngameplay_info\nsave {name}\n")
	return text


UNITS = [("base1", "bunk1"), ("bunk1", "jail1"), ("jail1", "mintro"), ("mintro", "fact1"), ("fact1", "power1"), ("power1", "biggun"),
	("biggun", "hangar1"), ("hangar1", "city1"), ("city1", "boss1"), ("boss1", None)]
WALKS = [UNITS[0:2], UNITS[2:3], UNITS[3:5], UNITS[5:6], UNITS[6:8], UNITS[8:10]]
# nothing but both bosses' deaths opens it
CLOSED = {("boss1", "boss2")}


def levels (quake2):
	"""The entities of each of the campaign's levels, with their brush models' bounds"""
	found = {}
	with open (quake2 / "baseq2" / "pak0.pak", "rb") as pak:
		_, at, size = struct.unpack ("<4sii", pak.read (12))
		pak.seek (at)
		directory = pak.read (size)
		for i in range (0, size, 64):
			name, at, length = struct.unpack_from ("<56sii", directory, i)
			name = name.split (b"\0")[0].decode ("latin-1").lower ()
			if not name.startswith ("maps/") or name[5:-4] not in MAPS:
				continue
			pak.seek (at)
			data = pak.read (length)
			lump = lambda n: data[(start := struct.unpack_from ("<ii", data, 8 + 8*n))[0]:start[0] + start[1]]
			models = lump (13)
			entities = [dict (re.findall (r'"([^"]*)" "([^"]*)"', text)) for text in re.findall (r"\{([^}]*)\}", lump (0).decode ("latin-1"))]
			for entity in entities:
				if entity.get ("model", "")[:1] == "*":
					box = struct.unpack_from ("<6f", models, 48 * int (entity["model"][1:]))
					entity["box"] = (box[:3], box[3:])
			found[name[5:-4]] = entities
	return found


def ways (entities):
	"""Each way out: what it asks for, and what the player touches for it"""
	out = []
	for exit in entities:
		if exit.get ("classname") != "target_changelevel":
			continue
		names = [exit.get ("targetname")]
		first = None
		while names and not first:
			by = [e for e in entities if e.get ("target") in names and not int (e.get ("spawnflags", 0)) & 256]		# not in easy
			first = next ((e for e in by if "box" in e or e["classname"] == "func_timer"), None)
			names = [e["targetname"] for e in by if "targetname" in e]
		if first:
			asked = "fact3$secret1" if exit["map"] == "fact3" else exit["map"]		# as id's game mends it
			out.append ((asked, first))
	return out


def touch (entity):
	"""Stands the player in a trigger, or by a button and into it"""
	if "box" not in entity:
		return ""
	low, high = entity["box"]
	at = [(a + b) / 2 for a, b in zip (low, high)]
	yaw = float (entity.get ("angle", 0))
	if entity["classname"] == "func_button":
		way = (math.cos (math.radians (yaw)), math.sin (math.radians (yaw)), 0) if yaw >= 0 else (0, 0, 1 if yaw == -1 else -1)
		for i in range (3):
			at[i] -= way[i] * ((high[i] - low[i]) / 2 + (20 if i < 2 else 34 if way[2] > 0 else 26))
	else:
		at[2] = low[2] + 25
	return (f"sv_setpos {at[0]:.0f} {at[1]:.0f} {at[2]:.0f} 0 {max (yaw, 0):.0f}\n+forward\n" + wait (20) + "-forward\n")


def route (maps, unit):
	"""Through every way out of a unit's levels, and lastly out of it"""
	start, after = unit
	left = {(name, i) for name in maps for i, way in enumerate (maps[name]) if "*" not in way[0] and ".cin" not in way[0]}
	last = lambda way: "*" in way[0] or ".cin" in way[0]
	at, steps = start, []
	reach = {start}
	while True:
		grown = reach | {leads (way[0])[0] for name in reach for way in maps[name] if not last (way)}
		if grown == reach:
			break
		reach = grown
	left = {step for step in left if step[0] in reach}

	def path (done):
		seen, queue = {at}, [(at, [])]
		while queue:
			name, sofar = queue.pop (0)
			for i, way in enumerate (maps[name]):
				if done (name, i, way):
					return sofar + [(name, way)]
				to = leads (way[0])[0]
				if not last (way) and to not in seen:
					seen.add (to)
					queue.append ((to, sofar + [(name, way)]))
		return None
	while True:
		part = path (lambda name, i, way: (name, i) in left)
		if not part:
			break
		steps += part
		for name, way in part:
			left.discard ((name, maps[name].index (way)))
		at = leads (part[-1][1][0])[0]
	return steps + path (lambda name, i, way: last (way))


def leads (text):
	"""The level and the place in it that an exit asks for"""
	name, _, spot = text.split ("+")[-1].lstrip ("*").partition ("$")
	return name, spot


def walk (maps, units):
	text, steps = FAST + f"skill 0\nmap q2:{units[0][0]}\n" + wait (60) + "god\n", []
	for unit in units:
		steps += route (maps, unit)
	for i, (name, (asked, by)) in enumerate (steps):
		text += "notarget\n" * (i == 0)
		if (name, leads (asked)[0]) in CLOSED:
			text += f"changelevel q2:{leads (asked)[0]}\n"
		else:
			text += touch (by) + wait ({"trigger_multiple": 60, "func_timer": 2200}.get (by["classname"], 480))
		if "*" in asked or ".cin" in asked:			# what's been done is shown till a button's pressed
			text += wait (360) + "+attack\n" + wait (20) + "-attack\n"
			text += (f"echo FILM {i}\nfilm\n" + wait (5)) * (asked.count (".cin") + asked.count (".pcx"))
		text += wait (40) + f"echo STEP {i}\ngameplay_info\n"
		if i % 5 == 4:
			text += f"save step\nload step\n" + wait (60) + f"echo LOADED {i}\ngameplay_info\n"
	return text, steps


def check_walk (maps, entities, steps):
	def check (output, saves):
		wrong = []
		for i, (name, (asked, _)) in enumerate (steps):
			said = output.partition (f"STEP {i} \n")[2][:300]
			to, spot = leads (asked)
			if asked.startswith ("end.cin"):
				if "You've finished Quake II's campaign" not in output:
					wrong.append (f"{name}: the campaign didn't end")
				continue
			if not re.search (f"in q2:{to}(, from {re.escape (spot)})?\n", said):
				wrong.append (f"{name} -> {asked}: {said.splitlines ()[:1]}")
				continue
			found = re.search (r"at (-?[\d.]+) (-?[\d.]+) (-?[\d.]+)", said)
			starts = [e for e in entities[to] if e["classname"] == "info_player_start" and e.get ("targetname", "").lower () == spot.lower ()]
			if starts and found and not any (math.dist ([float (v) for v in start["origin"].split ()][:2],
					[float (v) for v in found.groups ()][:2]) < 200 for start in starts):
				wrong.append (f"{name} -> {asked}: arrived at {found[0]}")
		print (f"     {len (steps)} level changes")
		if "Can't" in output or "FINISHED" not in output:
			wrong.append ("something couldn't be done")
		return "; ".join (wrong) or None
	return check


def run (exe, args, packs, commands, second=None):
	with tempfile.TemporaryDirectory (prefix="upquake-native-") as temp:
		base = Path (temp)
		folder = base / "id1"
		smoke.stage (folder, packs)
		user = base / "user" / "quake" / "id1"
		env = dict (os.environ, SDL_AUDIODRIVER="dummy")
		if not (smoke.WINDOWS or smoke.MACOS):
			env["SDL_VIDEODRIVER"] = smoke.RENDERERS["glquake"]
		command = [str (exe), "-basedir", temp, "-quake2dir", str (args.quake2.resolve ()),
			*(["-quake3dir", str (args.quake3.resolve ())] if args.quake3 else []), "-userdir", str (base / "user"),
			"-noudp", "-nojoy", "-window", "-novsync", "-width", "480", "-height", "270", "+exec", "smoke.cfg"]
		head, tail = "debugmode 0\nhost_maxfps 72\n", "echo FINISHED\ntoggleconsole\nquit\n"
		problem, output = smoke.run_script (command, base, folder, env, head + commands + tail, args.timeout)
		if second and not problem and (user / "arocket.sav").exists ():
			text = (user / "arocket.sav").read_bytes ().decode ("latin-1")
			for name, (change, _) in BROKEN3.items ():
				(user / f"{name}.sav").write_bytes ((brokenwhole (text, change) if name == "whose" else broken (text, change, "game")).encode ("latin-1"))
			problem, more = smoke.run_script (command, base, folder, env, head + second + tail, args.timeout)
			output += "\nSECOND SESSION \n" + more
		elif second and not problem and (user / "fight.sav").exists () and not (user / "next.sav").exists ():
			refused = re.findall (r"^Can't save.*", output.partition ("HURT")[2], re.M)
			problem = "the next level wasn't saved: " + (refused[0] if refused else "and nothing said why")
		elif second and not problem and (user / "fight.sav").exists ():
			text = (user / "fight.sav").read_bytes ().decode ("latin-1")
			kept = {name: (user / f"{name}.sav").read_bytes ().decode ("latin-1") for name in ("fight", "next")}
			made = {name: broken (text, change) for name, (change, _) in BROKEN.items ()}
			made.update ((name, brokenwhole (kept[which], change)) for name, (which, change, _) in BROKENWHOLE.items ())
			made["sum"] = text.replace ("\nskill 1\n", "\nskill 2\n", 1)
			made["otherorder"] = broken (text, otherorder)
			made["unsummed"] = re.sub (r"(?m)^sum \w+\n", "", text)
			for name, changed in made.items ():
				(user / f"{name}.sav").write_bytes (changed.encode ("latin-1"))
			problem, more = smoke.run_script (command, base, folder, env, head + second + tail, args.timeout)
			output += "\nSECOND SESSION \n" + more
		saves = {path.stem: path.read_bytes ().decode ("latin-1") for path in user.glob ("*.sav")}
		return problem, output, saves


def said (output, *marks):
	"""What's said after each mark, up to the next"""
	at = [output.find (mark + " \n") for mark in marks]
	if -1 in at:
		return None
	return [output[a:b] for a, b in zip (at, at[1:] + [len (output)])]


def health (text):
	found = re.search (r"^health (-?\d+), at", text, re.M)
	return int (found[1]) if found else None


def check_campaign (output, saves):
	blocks = said (output, "BEGUN", "HURT", "NEXT", "BACK", "DEAD", "AGAIN", "SECOND SESSION",
		"LOADED", "STILL", "REORDERED", "OLDER", "RETURNED", "QUAKE", "ARENA")
	if not blocks or output.count ("FINISHED") < 2:
		return "the commands didn't all run"
	begun, hurt, onward, back, dead, again, _, loaded, still, reordered, older, returned, quake, arena = blocks
	for name, block in (("base1", begun), ("base2, from base1", onward), ("base1, from base2", back), ("base1, from base2", again),
			("base1", loaded), ("base1", still), ("base1", reordered), ("base1", older), ("base1, from base2", returned)):
		if f"Quake II's own game, in q2:{name}\n" not in block:
			return f"it wasn't Quake II's own game in {name}"
	if health (begun) != 100 or not 0 < health (hurt) < 100:
		return "the soldier did the player no harm"
	if [health (block) for block in (onward, back, again, returned)] != [HEALTH] * 4:
		return "the player's health didn't last from level to level"
	if health (dead) > 0:
		return "the player didn't die"
	if "toosoon" in saves or "dead" in saves:
		return "a game was saved with nobody alive in it"
	for name in ("fight", "fight2", "still", "reordered", "next", "back", "returned"):
		if name not in saves:
			return f"{name} wasn't saved"
		if not re.search (r'^pers.weapon "Machinegun"$', saves[name], re.M):
			return f"the player's gun was lost: {name}"
	for name in ("back", "returned"):
		if not re.search (r"^killed_monsters [1-9]", saves[name].partition ("\nlevel ")[2], re.M):
			return f"the soldier came back to life: {name}"
	if "monsterinfo.currentmove soldier_move_" not in saves["fight"]:
		return "no soldier was moving in the save"
	if worn (saves["reordered"]) != worn (saves["fight"]):
		return f"models changed with their order: {sorted (worn (saves['reordered']) ^ worn (saves['fight']))}"
	frame = [int (re.search (r"(?m)^framenum (\d+)$", saves[name])[1]) for name in ("fight2", "still")]
	if frame[1] <= frame[0]:
		return "a bad save took the game being played back"
	for name, why in [*((name, why) for name, (*_, why) in {**BROKEN, **BROKENWHOLE}.items ()), ("sum", "it's damaged")]:
		if why not in output.partition (f"TRYING {name}")[2].partition ("TRYING")[0].partition ("STILL")[0]:
			return f"a bad save wasn't refused for what's wrong with it: {name}"
	if "Playing Quake's gameplay" not in quake or "Playing Quake II's gameplay" not in arena:
		return "another map was played as the campaign's"
	return None


def check_quakes (output, saves):
	blocks = said (output, "QBEGUN", "QNEXT", "QAGAIN", "QBACK", "QLOADED")
	if not blocks or "FINISHED" not in output:
		return "the commands didn't all run"
	for block, quake, level in zip (blocks, (True, True, True, False, True), ("base1", "base2", "base2", "base1", "base1")):
		if f"Quake II's own game{' with Quake\'s player' if quake else ''}, in q2:{level}" not in block:
			return f"the wrong player was in {level}: {block[:200]}"
	for name, quake in (("qlast", True), ("qfight", True), ("qnext", True), ("qback", False), ("qkept", True)):
		if name not in saves:
			return f"{name} wasn't saved"
		if ("\ngameplay quake\n" in saves[name]) != quake:
			return f"{name} doesn't say who its player is"
		carried = dict ((item, int (n)) for n, item in re.findall (r'(?m)^pers.inventory (\d+) "(.*)"$', saves[name].partition ("\nentry ")[0]))
		if carried.get ("Blue Key") != 1:
			return f"the key was lost: {name}"
		if quake and (not 0 < carried.get ("Combat Armor", 0) <= 150 or carried.get ("Machinegun") != 1 or carried.get ("Rockets") != 5
				or carried.get ("Cells") != 15 or carried.get ("HyperBlaster") != 1 or "Railgun" in carried or "Grenades" in carried):
			return f"Quake's player doesn't have what it was given: {name} {carried}"
		if not quake and sorted (carried) != ["Blaster", "Blue Key"]:
			return f"Quake II's player came with Quake's things: {carried}"
	if saves["qfight"].count ("Quake_SpikeTouch") < 1:
		return "no nail was in the air"
	if not re.search (r"^killed_monsters [1-9]", saves["qnext"].partition ("\nleft ")[2], re.M):
		return "the nails did the soldier no harm"
	return None


def check_arenas (output, saves):
	blocks = said (output, "ABEGUN", "ANEXT", "AAGAIN", "ABACK", "ALOADED", "ARESTARTED", "SECOND SESSION", "ASTILL")
	if not blocks or output.count ("FINISHED") < 2:
		return "the commands didn't all run"
	for i, level in enumerate (("base1", "base2", "base2", "base1", "base1", "base1", None, "base1")):
		if level and f"Quake II's own game{' with Quake III\'s player' if i != 3 else ''}, in q2:{level}" not in blocks[i]:
			return f"the wrong player was in {level}: {blocks[i][:200]}"
	have = {}
	for name in ("anew", "arocket", "afight", "anext", "aagain", "aback", "akept", "aagain2", "astill"):
		if name not in saves:
			return f"{name} wasn't saved"
		text = saves[name].partition ("\nentry ")[0]
		if ("\ngameplay quake3\n" in text) != (name != "aback"):
			return f"{name} doesn't say who its player is"
		have[name] = {key: [int (n) for n in values.split ()] for key, values in re.findall (r"(?m)^pers\.q3(\w+)((?: -?\d+)+)$", text)}
		have[name].update ((item, int (n)) for n, item in re.findall (r'(?m)^pers.inventory (\d+) "(.*)"$', text))
	if have["anew"]["weapons"] != [0b110] or have["anew"]["ammo"][:3] != [0, -1, 100]:
		return f"a new game didn't begin with a gauntlet and a machinegun: {have['anew']}"
	if have["arocket"]["weapons"] != [0b10100110] or have["arocket"]["ammo"][5] != 9 or not have["arocket"].get ("holdable"):
		return f"Quake III's player doesn't have what they were given: {have['arocket']}"
	for name in ("arocket", "afight", "anext", "aagain", "akept"):
		if have[name].get ("Blue Key") != 1 or have[name].get ("Jacket Armor") != 50:
			return f"the key or the armor was lost: {name} {have[name]}"
	if saves["arocket"].count ("Quake3_MissileTouch") != 1:
		return "no rocket was in the air"
	if not have["afight"]["ammo"][2] < have["arocket"]["ammo"][2]:
		return "the machinegun wasn't fired"
	if have["anext"]["ammo"] != have["aagain"]["ammo"] or have["anext"]["weapons"] != have["aagain"]["weapons"]:
		return "a restart didn't begin with what was brought"
	if have["anext"].get ("holdable") or not re.search (r"^killed_monsters [1-9]", saves["anext"].partition ("\nleft ")[2], re.M):
		return "the machinegun did the soldier no harm, or the medkit wasn't used"
	if sorted (key for key in have["aback"] if key[0].isupper ()) != ["Blaster", "Blue Key"]:
		return f"Quake II's player came with Quake III's things: {have['aback']}"
	if have["akept"]["weapons"] != have["arocket"]["weapons"] or have["aagain2"]["weapons"] != [0b110]:
		return "a load, or a new life, didn't have the weapons it should"
	for name, (_, why) in BROKEN3.items ():
		if why not in output.partition (f"TRYING {name}")[2].partition ("TRYING")[0].partition ("ASTILL")[0]:
			return f"a bad save wasn't refused for what's wrong with it: {name}"
	return None


def check_tour (maps):
	def check (output, saves):
		for name in maps:
			if f", in q2:{name}\n" not in output.partition (f"TOUR {name} ")[2][:200]:
				return f"{name} didn't play"
			if name not in saves:
				return f"{name} wasn't saved"
		return None if "FINISHED" in output and "Can't" not in output else "something couldn't be done"
	return check


def main ():
	parser = argparse.ArgumentParser (description=__doc__)
	parser.add_argument ("--data", type=Path, required=True, help="Quake installation, with id1/pak0.pak")
	parser.add_argument ("--quake2", type=Path, required=True, help="Quake II installation, with baseq2/pak0.pak")
	parser.add_argument ("--build-dir", type=Path, default=smoke.HERE / "build")
	parser.add_argument ("--maps", action="store_true", help="play a little of every level too")
	parser.add_argument ("--walk", action="store_true", help="go through every way out of every level too")
	parser.add_argument ("--quake-player", action="store_true", help="with Quake's player in those levels")
	parser.add_argument ("--quake3", type=Path, help="Quake III Arena installation, for its player in this campaign")
	parser.add_argument ("--quake3-player", action="store_true", help="with Quake III's player in those levels")
	parser.add_argument ("--timeout", type=float, default=90)
	args = parser.parse_args ()
	packs = smoke.content (args.data.resolve ())
	if not packs:
		parser.error ("no id1/pak0.pak there")
	exe = args.build_dir.resolve () / ("glquake" + (".exe" if smoke.WINDOWS else ""))
	games = [("the campaign's first levels, and saves", fight (), check_campaign, loads ()),
		("Quake's player in them", quakes (), check_quakes, None)]
	if args.quake3_player and not args.quake3:
		parser.error ("--quake3-player needs --quake3")
	if args.quake3:
		games.append (("Quake III's player in them", arenas (), check_arenas, arenas_again ()))
		games.append (("the ways its levels need of them", passages (), check_passages, None))
	first = "gameplay quake3\n" if args.quake3_player else "gameplay quake\n" if args.quake_player else ""
	if args.maps:
		games += [(f"levels, part {i + 1}", first + tour (MAPS[i::SESSIONS]), check_tour (MAPS[i::SESSIONS]), None) for i in range (SESSIONS)]
	if args.walk:
		entities = levels (args.quake2.resolve ())
		maps = {name: ways (entities[name]) for name in entities}
		for units in WALKS:
			text, steps = walk (maps, units)
			games.append ((f"the ways out from {units[0][0]}", first + text, check_walk (maps, entities, steps), None))
	with concurrent.futures.ThreadPoolExecutor (SESSIONS + 1) as pool:
		played = list (pool.map (lambda game: run (exe, args, packs["id1"], game[1], game[3]), games))
	failed = False
	for (name, _, check, _), (problem, output, saves) in zip (games, played):
		problem = problem or check (output, saves)
		print (f"{'FAIL' if problem else 'PASS'} {name}" + (f": {problem}" if problem else ""))
		if problem:
			print ("\n".join (line for line in output.split ("\n") if not re.match ("PackFile|FindFile|meshing", line))[-6000:])
			failed = True
	raise SystemExit (failed)


if __name__ == "__main__":
	main ()
