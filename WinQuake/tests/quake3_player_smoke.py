#!/usr/bin/env python3
# Copyright (C) 2026 the upQuake developers
#
# This program is free software; you can redistribute it and/or modify it
# under the terms of the GNU General Public License as published by the Free
# Software Foundation; either version 2 of the License, or (at your option)
# any later version.  It is distributed WITHOUT ANY WARRANTY; see LICENSE.

"""Check in glquake that a player of Quake III's game can play the arenas of
all three games, and Quake's campaign: its pickups, weapons, saved games, and
bots to fight. Also that maps of each game in turn each play as their own.
Needs all three games' installations."""

import argparse
import concurrent.futures
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile
import zipfile

sys.path.insert (0, str (Path (__file__).resolve ().parent.parent))
import smoke

GUNS = ("Gauntlet", "Machinegun", "Shotgun", "Grenade Launcher", "Rocket Launcher", "Lightning Gun", "Railgun", "Plasma Gun", "BFG10K")

# What each game's pickups are: what there's more of, or what's then active or carried
QUAKES = {
	"weapon_supershotgun": "Shotgun", "weapon_nailgun": "Plasma Gun", "weapon_supernailgun": "Railgun", "weapon_grenadelauncher": "Grenade Launcher",
	"weapon_rocketlauncher": "Rocket Launcher", "weapon_lightning": "Lightning Gun", "item_artifact_super_damage": "Quad Damage",
}
QUAKE2S = {
	"weapon_supershotgun": "Shotgun", "weapon_rocketlauncher": "Rocket Launcher", "weapon_railgun": "Railgun", "weapon_grenadelauncher": "Grenade Launcher",
	"item_quad": "Quad Damage",
}
QUAKE3S = {
	"weapon_shotgun": "Shotgun", "weapon_machinegun": "Machinegun", "weapon_plasmagun": "Plasma Gun", "weapon_grenadelauncher": "Grenade Launcher",
	"weapon_rocketlauncher": "Rocket Launcher", "weapon_lightning": "Lightning Gun", "weapon_railgun": "Railgun", "weapon_bfg": "BFG10K",
	"ammo_shells": "Shotgun", "ammo_bullets": "Machinegun", "ammo_cells": "Plasma Gun", "ammo_grenades": "Grenade Launcher",
	"ammo_rockets": "Rocket Launcher", "ammo_lightning": "Lightning Gun", "ammo_slugs": "Railgun", "ammo_bfg": "BFG10K",
	"item_quad": "Quad Damage", "item_enviro": "Battle Suit", "item_haste": "Speed", "item_invis": "Invisibility", "item_regen": "Regeneration",
	"item_flight": "Flight", "holdable_medkit": "Medkit", "holdable_teleporter": "Personal Teleporter",
}


def wait (frames):
	return "wait\n" * frames


def in_pak (path, name):
	with path.open ("rb") as f:
		at, size = struct.unpack ("<4xii", f.read (12))
		f.seek (at)
		listing = f.read (size)
		for i in range (0, size, 64):
			if listing[i:i+56].split (b"\0")[0].decode ("latin-1").lower () == name:
				at, size = struct.unpack ("<ii", listing[i+56:i+64])
				f.seek (at)
				return f.read (size)
	return None


def entities (args, level):
	"""A level's, from the last of its game's files that has it"""
	game, _, name = level.rpartition (":")
	name = f"maps/{name}.bsp"
	root = {"": args.data, "q2": args.quake2, "q3": args.quake3}[game]
	want = {"": "id1", "q2": "baseq2", "q3": "baseq3"}[game]
	folder = next (d for d in root.iterdir () if d.name.lower () == want)
	data = None
	for path in sorted (folder.iterdir (), key=lambda p: p.name.lower ()):
		if path.suffix.lower () == ".pk3":
			with zipfile.ZipFile (path) as z:
				data = z.read (name) if name in z.namelist () else data
		elif path.suffix.lower () == ".pak":
			data = in_pak (path, name) or data
	at, size = struct.unpack_from ("<ii", data, 8 if game else 4)
	return [dict (re.findall (r'"([^"]*)"\s+"([^"]*)"', e)) for e in re.findall (r"\{(.*?)\}", data[at:at+size].decode ("latin-1"), re.S)]


def pickups (args, level, becomes):
	"""One of each kind"""
	found = {}
	for e in entities (args, level):
		if e.get ("classname") in becomes and "0" == e.get ("notfree", "0") == e.get ("notq3a", "0") and "ffa" in e.get ("gametype", "ffa"):
			found.setdefault (e["classname"], [float (v) for v in e["origin"].split ()])
	return sorted (found.items ())


def collect (level, found):
	text = "deathmatch 0\nskill 1\ngameplay quake3\n"
	for kind, (x, y, z) in found:
		if ":" not in level and kind.startswith ("item_health"):
			x, y = x + 16, y + 16
		text += (f"map {level}\n" + wait (30) + "god\nnotarget\n" + wait (2) + f"echo BEFORE {kind}\ngameplay_info\nsv_setpos {x} {y} {z + 24} 0 0\n"
			+ wait (60) + f"echo AFTER {kind}\ngameplay_info\n")
	return text


def check_collect (found, becomes):
	def check (output):
		for kind, _ in found:
			what = becomes[kind]
			before = output.partition (f"BEFORE {kind}\n")[2].partition ("AFTER")[0]
			after = output.partition (f"AFTER {kind}\n")[2].partition ("BEFORE")[0]
			if "Playing Quake III's gameplay" not in before:
				return "it wasn't Quake III's gameplay"
			if what in GUNS:
				amount = [int (n[1]) if (n := re.search (rf"{what} (\d+)", text)) else 0 for text in (before, after)]
				good = amount[1] > amount[0] and (kind.startswith ("ammo") or f"no {what}" not in after)
			else:
				good = what in after and what not in before
			if not good:
				return f"{kind} was no {what}: {after.strip ()}"
		return None
	return check


def carried ():
	"""Each weapon fired, and a save of it all, over another choice of gameplay, with a rocket in the air"""
	text = "deathmatch 0\nmap q3:q3dm1\ngameplay quake3\nmap q3:q3dm1\n" + wait (60) + "god\ngive a\n" + wait (3)
	for i, gun in enumerate (GUNS):
		text += f"impulse {i + 1}\n" + wait (50) + f"echo GUN {gun}\n+attack\n" + wait (12) + "-attack\n" + wait (110) + "gameplay_info\n"
	text += "impulse 5\ngive p\n" + wait (60) + "+attack\nwait\nwait\n-attack\nsave held\n" + wait (20) + "echo BEFORE\ngameplay_info\n"
	text += "impulse 2\n" + wait (60) + "gameplay quake\nload held\n" + wait (20) + "echo AFTER\ngameplay_info\nsave again\n"
	for name in BAD_SAVES:
		text += f"echo TRYING {name}\nload {name}\n" + wait (3)
	text += "echo STILL\ngameplay_info\n"
	return text


SAVE_HEAD = "8\nArena_Gate\n" + "0\n" * 16 + "1\nq3:q3dm1\n5\n"
BAD_SAVES = {"newer": SAVE_HEAD + "quake3 99\nendquake3\n", "short": SAVE_HEAD + "quake3 1\nfield alive 1\n", "empty": SAVE_HEAD + "quake3 1\nendquake3\n"}


def check_carried (output):
	at = [output.find (mark) for mark in ("BEFORE", "AFTER", "TRYING", "STILL", "FINISHED")]
	if -1 in at:
		return "the commands didn't all run"
	before, after, refused, still = (output[a:b] for a, b in zip (at, at[1:]))
	for gun in GUNS:
		part = output.partition (f"GUN {gun}\n")[2].partition ("GUN")[0]
		if f"Weapon: {gun}\n" not in part:
			return f"the {gun} wasn't taken up"
		left = re.search (rf"{gun} (\d+)", part)
		if gun != "Gauntlet" and (not left or int (left[1]) >= 200):
			return f"the {gun} wasn't fired"
	for has in ("Playing Quake III's gameplay", "Weapon: Rocket Launcher", "Medkit", "Quad Damage", "Regeneration"):
		for name, block in (("before", before), ("after", after)):
			if has not in block:
				return f'"{has}" was missing {name} the load'
	old, new = (re.search (r"^Carried:.*$", block, re.M) for block in (before, after))
	if not old or not new or old.group () != new.group ():
		return "what was carried came back different"
	if output.count ("missile") < 2:
		return "the rocket isn't in the saves"
	for name in BAD_SAVES:
		if "Can't load it" not in refused.partition (f"TRYING {name}")[2].partition ("TRYING")[0]:
			return f"{name}.sav wasn't refused with a reason"
	if "Weapon: Rocket Launcher" not in still:
		return "a bad saved game ended the one being played"
	return None


FIELDS = ("alive kept want view airtime hurttime drown second railhits lastkill s.time s.bobcycle s.flags s.flagtime s.weapontime s.ground "
	"s.legstimer s.legsanim s.torsotimer s.torsoanim s.movementdir s.weapon s.weaponstate s.weapons s.viewheight").split ()
# Quake III's part of it is good, and then an edict isn't: found out when its map is already in
HALFWAY = {"halfway": SAVE_HEAD + "quake3 1\n" + "".join (f"field {name} 0\n" for name in FIELDS) + "endquake3\n" + "m\n" * 64
	+ '{\n}\n{\n"classname" "worldspawn"\n"think" "no_such_function"\n}\n'}


def halfway ():
	"""A saved game that fails once its map is in, and then a good one of Quake's"""
	return ("deathmatch 0\ngameplay authentic\nmap e1m1\n" + wait (60) + "save good\nload good\n" + wait (30) + "save once\necho TRYING\nload halfway\n" + wait (10)
		+ "echo THEN\nload good\n" + wait (30) + "save twice\ngameplay_info\n")


def check_halfway (output):
	tried, _, then = output.partition ("TRYING\n")[2].partition ("THEN\n")
	if "ED_ParseEdict: parse error" not in tried:
		return "the bad saved game didn't fail where it should have"
	if "Playing Quake's gameplay" not in then:
		return "Quake's saved game wasn't played after it"
	once, twice = (re.findall (r'"modelindex" "([^"]*)"', output.partition (f"SAVE {name}\n")[2].partition (f"END {name}\n")[0]) for name in ("once", "twice"))
	if len (once) < 50 or once != twice:
		return f"what's in Quake's saved game lost its models: {len (once)} had them, {len (twice)} do"
	return None


def died ():
	"""Quake III's player dies by their own rocket with ragdolls on: Quake's body has no part in it"""
	text = "developer 1\ncl_ragdolls 1\ndeathmatch 0\n"
	for n, (gameplay, launcher) in enumerate ((("quake3", 5), ("quake", 7))):
		text += (f"gameplay {gameplay}\nmap dm4\n" + wait (60) + f"give a\ngive {launcher}\ngive r 50\nimpulse {launcher}\n+lookdown\n" + wait (90) + f"-lookdown\ngive h 1\necho DYING{n}\n"
			+ "+attack\n" + wait (10) + "-attack\n" + wait (60) + f"gameplay_info\necho DIED{n}\n")
	return text


def check_died (output):
	theirs, quakes = (output.partition (f"DYING{n}\n")[2].partition (f"DIED{n}\n")[0] for n in (0, 1))
	if "ragdoll: progs/player.mdl" not in quakes:
		return "Quake's own player left no ragdoll, so this shows nothing"
	if "ragdoll: progs/player.mdl" in theirs:
		return "Quake's player's ragdoll was left by Quake III's"
	return None


ROTATION = (("e1m1", "Quake's"), ("q2:q2dm1", "Quake II's"), ("q3:q3dm1", "Quake III's"), ("e1m1", "Quake's"))


def rotation ():
	"""A map of each game, each played as its own, and Quake's again"""
	text = "deathmatch 0\nskill 1\ngameplay authentic\nmap e1m1\n"
	for i, (level, _) in enumerate (ROTATION):
		text += (f"changelevel {level}\n" if i else "") + wait (60) + f"echo LEVEL {i}\ngameplay_info\nsave at{i}\n" + wait (10)
		text += "god\ngive a\ngive r 50\n" + wait (3) + "+attack\n" + wait (10) + "-attack\n"
	return text


def check_rotation (output):
	loads = []
	for i, (level, says) in enumerate (ROTATION):
		part = output.partition (f"LEVEL {i}\n")[2].partition ("LEVEL")[0]
		if f"Playing {says} gameplay" not in part:
			return f"{level} didn't play as {says}"
		save = output.partition (f"SAVE at{i}\n")[2].partition (f"END at{i}\n")[0]
		if not save:
			return f"{level} wasn't saved"
		player = re.search (r'\{\n(?:"[^\n]*\n)*?"classname" "player"\n(?:"[^\n]*\n)*\}', save)
		loads.append (player.group () if player else "")
	if "Weapon: Blaster" not in output.partition ("LEVEL 1")[2].partition ("LEVEL")[0]:
		return "The Edge didn't begin with a blaster"
	arena = output.partition ("LEVEL 2")[2].partition ("LEVEL")[0]
	if "Weapon: Machinegun" not in arena or "Carried: Machinegun 100, nothing to use" not in arena:
		return "the arena didn't begin with a machinegun"
	for name in ("q2:", "q3:"):
		if name in loads[3]:
			return f"something of {name} was left on Quake's own map"
	if '"weaponmodel" "progs/v_shot.mdl"' not in loads[3] or '"ammo_rockets"' in loads[3] or '"ammo_shells" "25' not in loads[3]:
		return "Quake's own map didn't begin with Quake's shotgun and no more"
	return None


def campaign ():
	"""Quake's campaign: stairs, a fight, a level on, a restart, and a load and restart"""
	return ("deathmatch 0\nskill 1\ngameplay quake3\nmap start\n" + wait (60) + "sv_setpos 544 700 -20 0 90\n" + wait (20) + "+forward\n" + wait (100)
		+ "-forward\necho CLIMBED\nsv_setpos\n" + wait (5) + "map e1m1\n" + wait (60) + "echo CAMPAIGN\ngameplay_info\ngod\n+attack\n" + wait (60)
		+ "-attack\ngive 5\ngive r 20\n" + wait (3) + "changelevel e1m2\n" + wait (60) + "echo NEXT\ngameplay_info\nsave anext\n"
		+ "impulse 2\n" + wait (60) + "god\n+attack\n" + wait (60) + "-attack\nrestart\n" + wait (60) + "echo AGAIN\ngameplay_info\n"
		+ "load anext\n" + wait (20) + "restart\n" + wait (60) + "echo LOADED\ngameplay_info\n")


def check_campaign (output):
	climbed = re.search (r"CLIMBED\nsv_setpos (-?\d+) (-?\d+)", output)
	if not climbed or int (climbed[2]) < 900:
		return f"they didn't get up the stairs: {climbed and climbed.group ()}"
	def told (name, until):
		return output.partition (f"\n{name}\n")[2].partition (f"\n{until}\n")[0]
	first, after, again, loaded = told ("CAMPAIGN", "NEXT"), told ("NEXT", "AGAIN"), told ("AGAIN", "LOADED"), told ("LOADED", "FINISHED")
	for part in (first, after, again, loaded):
		if "Playing Quake III's gameplay" not in part:
			return "a level with monsters wasn't played with Quake III's gameplay"
	if "Carried: Machinegun 100, nothing" not in first:
		return "the campaign didn't begin with a machinegun"
	kits = [re.search (r"^Carried:.*$", part, re.M) for part in (after, again, loaded)]
	if not all (kits) or "Rocket Launcher" not in kits[0].group ():
		return "the rocket launcher wasn't brought to the next level"
	if len ({kit.group () for kit in kits}) != 1:
		return f"a restart, or one after a load, didn't begin with what was brought: {[kit.group () for kit in kits]}"
	return None


def reborn ():
	return ("deathmatch 1\ngameplay quake3\nmap dm4\n" + wait (60) + "+attack\n" + wait (60) + "-attack\necho SHOT\ngameplay_info\nkill\n" + wait (60)
		+ "echo REBORN\ngameplay_info\n")


def check_reborn (output):
	shot = re.search (r"Machinegun (\d+), nothing", output.partition ("SHOT")[2].partition ("REBORN")[0])
	if not shot or int (shot[1]) >= 100:
		return "Quake's deathmatch map wasn't played with a machinegun"
	if "Machinegun 100, nothing" not in output.partition ("REBORN")[2]:
		return "a new life didn't begin as the first did"
	return None


def fight (level):
	return (f"gameplay quake3\nfraglimit 0\ntimelimit 0\nbotmatch 5 {level}\n" + wait (720) + "host_framerate 0.03\n"
		"+left\n+forward\n+attack\n" + wait (1500) + "echo MATCH\ngameplay_info\n")


def check_fight (output):
	if "MATCH" not in output or "FINISHED" not in output:
		return "the commands didn't all run"
	if "Native bots failed" in output or "Native bots stopped" in output:
		return "the bots gave up"
	if "Playing Quake III's gameplay" not in output.partition ("MATCH")[2]:
		return "it wasn't Quake III's gameplay"
	if not re.search (r"^\w+ (was|ate|almost dodged|chewed|rides|accepts|eats|is|tried|blew|becomes|cratered|sank)\b", output, re.M):
		return "nobody hurt anybody"
	held = re.findall (r"^\w+: ([A-Z][\w ]*)$", output.partition ("MATCH")[2].partition ("\nWeapon:")[0], re.M)
	if len (held) < 3 or not set (held) <= {"Gauntlet", "Machinegun", "Shotgun", "Grenade Launcher", "Rocket Launcher",
			"Lightning Gun", "Railgun", "Plasma Gun", "BFG10K"}:
		return f"bots held {held}"
	if not set (held) - {"Gauntlet", "Machinegun"}:
		return "no bot picked up a weapon"
	return None


def served (exe, args, packs):
	"""A server that plays Quake III's gameplay on Quake's map: one with its files plays it whatever they'd choose, one without is refused"""
	def start (base, name, quake3, more, commands):
		folder = base / name
		folder.mkdir ()
		smoke.stage (folder / "id1", packs)
		(folder / "id1" / "smoke.cfg").write_text ("stopdemo\nhost_maxfps 72\n" + commands, encoding="ascii")
		env = dict (os.environ, SDL_AUDIODRIVER="dummy")
		if not (smoke.WINDOWS or smoke.MACOS):
			env["SDL_VIDEODRIVER"] = smoke.RENDERERS["glquake"]
		log = (folder / "log").open ("wb")
		return subprocess.Popen ([str (exe), "-basedir", str (folder), "-userdir", str (folder / "user"), *(["-quake3dir", str (args.quake3.resolve ())] if quake3 else []),
			"-ip", "127.0.0.1", "-nojoy", "-novsync", *more, "+exec", "smoke.cfg"], cwd=folder, env=env, stdin=subprocess.DEVNULL, stdout=log, stderr=log)

	window = ["-window", "-width", "480", "-height", "270", "-port"]
	with tempfile.TemporaryDirectory (prefix="upquake-served-", ignore_cleanup_errors=True) as temp:
		base = Path (temp)
		server = start (base, "server", True, ["-dedicated", "2", "-port", str (args.port)], "deathmatch 1\ngameplay quake3\nmap dm4\n")
		text = ""
		try:
			for i, (name, quake3) in enumerate ((("with", True), ("without", False))):
				client = start (base, name, quake3, window + [str (args.port + 1 + i)], f"gameplay quake\nconnect 127.0.0.1:{args.port}\n" + wait (720)
					+ "gameplay_info\n+attack\n" + wait (40) + "-attack\ntoggleconsole\nquit\n")
				try:
					client.wait (args.timeout)
				except subprocess.TimeoutExpired:
					client.kill ()
					client.wait ()
				text += f"CLIENT {name}\n" + (base / name / "log").read_text (encoding="latin-1")
			if server.poll () is not None:
				text += "SERVER ENDED\n"
		finally:
			server.kill ()
			server.wait ()
		return None, text + (base / "server" / "log").read_text (encoding="latin-1")


def check_served (output):
	having, _, lacking = output.partition ("CLIENT without")
	if "SERVER ENDED" in output:
		return "the server ended"
	if "The server plays Quake III's gameplay" not in having or "Playing Quake III's gameplay" not in having:
		return "a client wasn't told of the server's choice, or didn't play it"
	if "needs Quake III Arena's own files" not in lacking:
		return "a client without the files wasn't refused with a reason"
	return None


def run (exe, args, packs, commands, saves, keep, options=()):
	with tempfile.TemporaryDirectory (prefix="upquake-quake3-") as temp:
		base = Path (temp)
		folder = base / "id1"
		smoke.stage (folder, packs)
		user = base / "user" / "quake" / "id1"
		if saves:
			user.mkdir (parents=True)
		for name, text in saves.items ():
			(user / f"{name}.sav").write_text (text, encoding="ascii")
		env = dict (os.environ, SDL_AUDIODRIVER="dummy")
		if not (smoke.WINDOWS or smoke.MACOS):
			env["SDL_VIDEODRIVER"] = smoke.RENDERERS["glquake"]
		command = [str (exe), "-basedir", temp, "-quake2dir", str (args.quake2.resolve ()), "-quake3dir", str (args.quake3.resolve ()),
			"-userdir", str (base / "user"), "-noudp", "-nojoy", "-window", "-novsync", "-width", "480", "-height", "270", *options, "+exec", "smoke.cfg"]
		commands = "debugmode 0\nhost_maxfps 72\n" + commands + "echo FINISHED\ntoggleconsole\nquit\n"
		problem, output = smoke.run_script (command, base, folder, env, commands, args.timeout)
		output = re.sub (r" +$", "", output, flags=re.M)		# "echo" leaves one
		for name in keep:
			path = user / f"{name}.sav"
			output += f"\nSAVE {name}\n" + (path.read_text (encoding="latin-1") if path.exists () else "") + f"\nEND {name}\n"
		return problem, output


def main ():
	parser = argparse.ArgumentParser (description=__doc__)
	parser.add_argument ("--data", type=Path, required=True, help="Quake installation, with id1/pak0.pak")
	parser.add_argument ("--quake2", type=Path, required=True, help="Quake II installation, with baseq2/pak0.pak")
	parser.add_argument ("--quake3", type=Path, required=True, help="Quake III Arena installation, with baseq3/pak0.pk3")
	parser.add_argument ("--build-dir", type=Path, default=smoke.HERE / "build")
	parser.add_argument ("--timeout", type=float, default=90)
	parser.add_argument ("--jobs", type=int, default=4, help="how many to run at once")
	parser.add_argument ("--log", type=Path, help="a folder to keep each one's output in")
	parser.add_argument ("--port", type=int, default=27960, help="the first of three on this computer to play over")
	args = parser.parse_args ()
	packs = smoke.content (args.data.resolve ())
	if not packs:
		parser.error ("no id1/pak0.pak there")
	exe = args.build_dir.resolve () / ("glquake" + (".exe" if smoke.WINDOWS else ""))
	games = [("weapons and saved games", carried (), check_carried, BAD_SAVES, ("held", "again")),
		("a map of each game in turn", rotation (), check_rotation, {}, tuple (f"at{i}" for i in range (len (ROTATION)))),
		("a saved game that fails halfway", halfway (), check_halfway, HALFWAY, ("once", "twice")),
		("a body left behind", died (), check_died, {}, ()),
		("Quake's campaign", campaign (), check_campaign, {}, ()),
		("a new life", reborn (), check_reborn, {}, ())]
	for level, becomes in (("dm4", QUAKES), ("dm6", QUAKES), ("q2:q2dm1", QUAKE2S), ("q3:q3dm7", QUAKE3S), ("q3:q3dm12", QUAKE3S), ("q3:q3dm18", QUAKE3S), ("q3:q3tourney6", QUAKE3S)):
		found = pickups (args, level, becomes)
		games.append ((f"pickups on {level}: {len (found)}", collect (level, found), check_collect (found, becomes), {}, ()))
	for level in ("dm4", "q2:q2dm1", "q3:q3dm7"):
		games.append ((f"bots on {level}", fight (level), check_fight, {}, ()))
	games.append (("a server's choice", None, check_served, {}, ()))
	failed = False
	with concurrent.futures.ThreadPoolExecutor (args.jobs) as pool:
		played = pool.map (lambda game: run (exe, args, packs["id1"], game[1], game[3], game[4]) if game[1] else served (exe, args, packs["id1"]), games)
		for (name, _, check, _, _), (problem, output) in zip (games, played):
			problem = problem or check (output.partition ("\nSAVE ")[0] if name.startswith ("pickups") else output)
			if args.log:
				(args.log / (re.sub (r"\W+", "_", name) + ".log")).write_text (output, encoding="latin-1", errors="replace")
			print (f"{'FAIL' if problem else 'PASS'} {name}" + (f": {problem}" if problem else ""), flush=True)
			if problem:
				print (output[-3000:])
				failed = True
	raise SystemExit (failed)


if __name__ == "__main__":
	main ()
