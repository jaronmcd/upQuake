#!/usr/bin/env python3
# Copyright (C) 2026 the upQuake developers
#
# This program is free software; you can redistribute it and/or modify it
# under the terms of the GNU General Public License as published by the Free
# Software Foundation; either version 2 of the License, or (at your option)
# any later version.  It is distributed WITHOUT ANY WARRANTY; see LICENSE.

"""Check in glquake that each choice of gameplay plays on Quake and Quake II
maps, alone and with bots, and that Quake II's plays Quake's mission packs, in
the editions that are there. Needs both games' installations."""

import argparse
import concurrent.futures
import os
from pathlib import Path
import re
import sys
import tempfile

sys.path.insert (0, str (Path (__file__).resolve ().parent.parent))
import smoke


def wait (frames):
	return "wait\n" * frames


# each frame as long as the last, however slowly they are drawn: for what must happen at a certain moment
STEADY = "host_framerate 0.0138889\n"


def alone ():
	text = "deathmatch 0\nmap q2:q2dm1\n" + wait (40) + "echo Q2MAP\ngameplay_info\ngive a\n"
	for weapon in (9, 7, 3, 8, 4, 5, 6, 2, 14, 15, 1):
		text += f"impulse {weapon}\n" + wait (30) + "+attack\n+jump\n" + wait (20) + "-attack\n-jump\n"
	text += wait (30) + "kill\n" + wait (30) + "map start\n" + wait (40) + "echo Q1MAP\ngameplay_info\nsave kept\n" + wait (5)
	text += "gameplay quake\nmap q2:q2dm1\n" + wait (40) + "echo CHOSEN\ngameplay_info\nsave classic\n"
	text += "gameplay authentic\nload classic\n" + wait (40) + "echo RESTORED\nstatus\ngameplay_info\n"
	text += "map q2:q2dm1\n" + wait (40) + "echo AUTOMATIC\ngameplay_info\n"
	return text


def saved ():
	"""What's carried and running comes back, over another choice of gameplay, with a BFG's shot in the air."""
	text = "deathmatch 0\n" + STEADY + "map q2:q2dm1\n" + wait (40) + "give a\ngive p\n" + wait (5)
	for impulse in (16, 19, 20, 21, 15):		# quad, rebreather, silencer, power armor, the BFG
		text += f"impulse {impulse}\n" + wait (5)
	text += wait (100) + "+attack\n" + wait (86) + "-attack\necho BEFORE\ngameplay_info\nsave held\n" + wait (20)
	text += "impulse 17\nimpulse 1\n" + wait (60) + "gameplay quake\nload held\n" + wait (12) + "echo AFTER\ngameplay_info\nsave again\n"
	for name in BAD_SAVES:
		text += f"echo TRYING {name}\nload {name}\n" + wait (3)
	return text + "echo STILL\ngameplay_info\n"


SWITCHES = 7		# a switch takes 24 frames, and up to 10 more after the last: the first are called off before it, the last after


def odd_moments ():
	"""Saves with a weapon switch called off, before the game has begun, flying, and straight after a load.
	By a steady clock, so that each is called off as far into it every time."""
	text = "deathmatch 0\n" + STEADY + "map q2:q2dm1\nsave toosoon\n" + wait (40) + "god\ngive a\ngive p\n" + wait (20)
	for i in range (SWITCHES):		# called off a little later each time
		text += "impulse 10\n" + wait (3 + i*6) + f"impulse 12\nsave off{i}\n" + wait (40) + f"save late{i}\n"
	for i in range (SWITCHES):
		text += f"load off{i}\n" + wait (3) + f"load late{i}\n" + wait (3)
	text += wait (10) + "echo KEPT switching\ngameplay_info\n" + wait (100)		# saved as it went back to the Blaster: it still does
	text += "noclip\n" + wait (10) + "save flying\n"
	text += "load flying\n" + wait (20) + "save flown\nload flying\nsave atonce\n" + wait (20)
	for name in ("flying", "flown", "atonce"):
		text += f"load {name}\n" + wait (20) + f"echo KEPT {name}\ngameplay_info\n"
	return text + "load flying\nwait\nchangelevel q2:q2dm8\n" + wait (40) + "echo KEPT onward\ngameplay_info\n"


def on_quake ():
	"""Quake II's gameplay on Quake's own maps, with no Quake II map played first: half a minute of dry land, a save, the next levels."""
	text = "deathmatch 0\nskill 1\ngameplay quake2\nhost_framerate 0.05\nmap e1m1\n" + wait (40) + "echo KIT\ngameplay_info\n"
	text += "+forward\n" + wait (600) + "-forward\necho DRY\nhost_framerate 0\ngive r 7\ngive 7\ngive p\n" + wait (5) + "impulse 7\n" + wait (100)
	text += "save level\ngameplay quake\nload level\n" + wait (40) + "echo LOADED\ngameplay_info\ngameplay quake2\n"
	text += "changelevel e1m2\n" + wait (40) + "echo NEXT\ngameplay_info\n"
	return text + "gameplay authentic\nmap e1m1\n" + wait (40) + "echo OWN\ngameplay_info\n"


def saved_again ():
	"""The next time upQuake runs: that save before any Quake II map, then one that breaks once its map is up."""
	return ("deathmatch 0\n" + STEADY + "map start\n" + wait (20) + "save plain\nload held\n" + wait (20) + "echo FRESH\ngameplay_info\nload lost\n" + wait (40) + "echo LOST\ngameplay_info\nload halfway\n" + wait (60) + "echo HALFWAY\ngameplay_info\nload broken\n" + wait (5)
		+ "load plain\n" + wait (20) + "echo PLAIN\ngameplay_info\nsave plainer\n")


SAVE_HEAD = "6\nThe_Edge\n" + "0\n" * 16 + "1\nq2:q2dm1\n5\n"
BAD_SAVES = {
	"newer": (SAVE_HEAD + "quake2 99\nendquake2\n", "saved as version 99"),
	"unknown": (SAVE_HEAD + "quake2 1\nhas gun slingshot\nendquake2\n", "slingshot"),
	"short": (SAVE_HEAD + "quake2 1\nfield alive 1\n", "damaged"),
	"empty": (SAVE_HEAD + "quake2 1\nendquake2\n", "damaged"),
}


def in_pack (places, then, fresh, more):
	"""Quake II's gameplay in a mission pack: one of each thing that's its own, a save, a level that keeps it all and one that starts an episode."""
	level = None
	text = "deathmatch 0\nskill 1\ngameplay quake2\n"
	for i, (where, x, y, z, _) in enumerate (places):
		if where != level:
			text += f"map {where}\n" + wait (40) + "god\nnotarget\necho PLACE start\ngameplay_info\n"
			level = where
		text += f"sv_setpos {x} {y} {z}\n" + wait (10) + f"echo PLACE {i}\ngameplay_info\nedict 1\n"
	text += "give a\ngive p\n" + wait (5) + "save pack\ngameplay quake\nload pack\n" + wait (40) + "echo PLACE loaded\ngameplay_info\ngameplay quake2\n"
	for where in (then, fresh):
		text += f"changelevel {where}\n" + wait (40) + f"echo PLACE {where}\ngameplay_info\n"
	return text + more + "echo PLACE done\n"


# where a thing is, and what of Quake II's it is.  The last of Scourge of Armagon's is a secret, which the rerelease tells of.
HIPNOTIC = (("hip1m1", 1248, 368, -262, (" 10 Slugs", "^items +8388609")), ("hip1m1", 584, -616, -358, (" 5 Grenades", )),
	("hip1m1", 640, -648, -358, (" 10 Cells", " 12 Slugs")), ("hip1m1", -48, -1072, -390, ("1 Rebreather", )),
	("hip1m2", 176, 1088, -326, ("1 Power Shield", )), ("hip1m2", 864, -1248, 282, ()))
ROGUE = (("ctf1", 293, 717, 501, (r"\b[1-9]\d* Bullets", )), ("ctf1", 2380, 856, -14, (r"\b[1-9]\d* Cells", )),
	("ctf1", 2194, 888, 103, (r"\b[1-9]\d* Grenades", )), ("ctf1", 1144, 1056, 391, (r"\b[3-9]\d+ Cells", r"^ammo_cells1 +[3-9]\d")),
	("ctf1", 368, 1528, 526, ("1 Power Shield", )), ("ctf1", -1384, 1510, 224, (r"^gravity +0\.[23]", )))
# gremlins, which take what's in hand when they feel like it
GREMLINS = ((-1232, 2448, 472), (-1104, 2448, 472), (-872, 1160, 96), (1272, 2048, 40), (1016, 2368, 40))
THEFT = ("map hip2m3\n" + wait (40) + "god\ngive a\nimpulse 9\n" + wait (60) + "echo PLACE unrobbed\ngameplay_info\nhost_framerate 0.03\n"
	+ "".join ("".join (f"sv_setpos {x + dx} {y + dy} {z + 4}\n" + wait (2) for dx, dy in ((40, 0), (0, 40), (-40, 0), (0, -40))) + wait (400)
		for x, y, z in GREMLINS) + "host_framerate 0\necho PLACE robbed\ngameplay_info\n")


LOOKS = 8


def with_bots (gameplay, level="q2:q2dm1"):
	# they find their way round the map in real time, before the clock runs fast
	return f"gameplay {gameplay}\nfraglimit 0\ntimelimit 0\nbotmatch 5 {level}\n" + wait (720) + "host_framerate 0.03\n" + \
		"+left\n+forward\n+attack\n" + wait (1200) + "echo MATCH\n" + \
		("gameplay_info\necho LOOKED\n" + wait (40)) * LOOKS


def run (exe, args, packs, commands, saves, keep, pack=None):
	with tempfile.TemporaryDirectory (prefix="upquake-gameplay-") as temp:
		base = Path (temp)
		folder = base / "id1"
		smoke.stage (folder, packs["id1"])
		if pack:
			folder = base / pack
			smoke.stage (folder, packs[pack])
		user = base / "user" / "quake" / "id1"
		if saves:
			user.mkdir (parents=True)
		for name, (text, _) in saves.items ():
			(user / f"{name}.sav").write_text (text, encoding="ascii")
		env = dict (os.environ, SDL_AUDIODRIVER="dummy")
		if not (smoke.WINDOWS or smoke.MACOS):
			env["SDL_VIDEODRIVER"] = smoke.RENDERERS["glquake"]
		command = [str (exe), "-basedir", temp, "-quake2dir", str (args.quake2.resolve ()), "-userdir", str (base / "user"),
			"-noudp", "-nojoy", "-window", "-novsync", "-width", "480", "-height", "270"] + (["-" + pack] if pack else []) + ["+exec", "smoke.cfg"]
		commands = "debugmode 0\nhost_maxfps 72\n" + commands + "echo FINISHED\ntoggleconsole\nquit\n"
		problem, output = smoke.run_script (command, base, folder, env, commands, args.timeout)
		if "held" in keep and not problem and (user / "held.sav").exists ():
			text = (user / "held.sav").read_text (encoding="latin-1")
			(user / "broken.sav").write_text (re.sub (r'"think" "\w+"', '"think" "no_such_function"', text, count=1), encoding="latin-1")
			# what a weapon switch that was called off once saved
			(user / "lost.sav").write_text (text.replace ("has weapon bfg", "has weapon none"), encoding="latin-1")
			(user / "halfway.sav").write_text (re.sub (r"(field gunframe) \d+", r"\1 57", re.sub (r"(field state) \d+", r"\1 2", text)), encoding="latin-1")
			commands = "debugmode 0\nhost_maxfps 72\n" + saved_again () + "echo FINISHED\ntoggleconsole\nquit\n"
			problem, more = smoke.run_script (command, base, folder, env, commands, args.timeout)
			output += "\nSECOND SESSION\n" + more
		for name in keep:
			path = user / f"{name}.sav"
			output += f"\nSAVE {name}\n" + (path.read_text (encoding="latin-1") if path.exists () else "") + f"\nEND {name}\n"
		return problem, output


def check_alone (output):
	at = [output.find (mark) for mark in ("Q2MAP", "Q1MAP", "CHOSEN", "RESTORED", "AUTOMATIC", "FINISHED")]
	if -1 in at:
		return "the commands didn't all run"
	quake2, quake, chosen, restored, automatic = (output[a:b] for a, b in zip (at, at[1:]))
	if "Playing Quake II's gameplay" not in quake2:
		return "a Quake II map didn't play as Quake II"
	if "Out of item" in quake2:
		return "a weapon given wasn't there"
	if "Playing Quake's gameplay" not in quake:
		return "a Quake map didn't play as Quake"
	if "Loading game from" not in chosen or "map:     q2:q2dm1" not in restored or "Playing Quake's gameplay" not in restored:
		return "the saved Quake rules on The Edge weren't restored"
	if "Playing Quake II's gameplay" not in automatic:
		return "a saved game overrode the next map's gameplay"
	if "Playing Quake's gameplay" not in chosen:
		return '"gameplay quake" wasn\'t kept to'
	return None


def models (output, name):
	"""Which number each model has in a save."""
	save = output.partition (f"SAVE {name}\n")[2].partition (f"END {name}\n")[0]
	return {(re.search (r'^"model" "(.*)"', ent, re.M) or [None, ""])[1]: number[1] for ent in save.split ("{")
		if (number := re.search (r'^"modelindex" "(.*)"', ent, re.M))}


def check_saved (output):
	output, _, second = output.partition ("SECOND SESSION")
	saves = second[second.find ("SAVE held\n"):]
	fresh, _, plain = second.partition ("PLAIN")
	if "Weapon: BFG10K" not in fresh.partition ("FRESH")[2]:
		return "a save didn't load before any Quake II map had been played"
	if "Weapon: Blaster" not in fresh.partition ("LOST")[2].partition ("HALFWAY")[0] or "Weapon: BFG10K" not in fresh.partition ("HALFWAY")[2]:
		return "a save made as a switch was called off wasn't put right"
	if "no_such_function" not in fresh:
		return "a save that breaks once its map is up wasn't tried"
	old, new = models (saves, "plain"), models (saves, "plainer")
	both = old.keys () & new.keys ()		# lava balls come and go
	if "Playing Quake's gameplay" not in plain or "progs/player.mdl" not in both or any (old[name] != new[name] for name in both):
		return "Quake's save came back wrong after a broken one of Quake II's"
	output += saves
	at = [output.find (mark) for mark in ("BEFORE", "AFTER", "TRYING", "STILL", "FINISHED")]
	if -1 in at:
		return "the commands didn't all run"
	before, after, refused, still = (output[a:b] for a, b in zip (at, at[1:]))
	for has in ("Playing Quake II's gameplay", "Weapon: BFG10K", "power armor on", "Quad Damage 2", "Rebreather 2"):
		for name, block in (("before", before), ("after", after)):
			if has not in block:
				return f'"{has}" was missing {name} the load'
	for name in ("Quad Damage", "Rebreather"):
		old, new = (int (re.search (name + r" (\d+)", block.partition ("Active:")[2])[1]) for block in (before, after))
		if not old - 1 <= new <= old:
			return f"{name} had {old} seconds left at the save, and {new} after the load"
	for line in (r"^Ammo:.*150 Cells.*$", r"^Held:.*$"):
		old, new = (re.search (line, block, re.M) for block in (before, after))
		if not old or not new or old.group () != new.group ():
			return "what was carried came back different"
	if "Quad Damage," in after or "1 Invulnerability" not in after:
		return "a powerup that was used came back, or one that wasn't didn't"
	for name in ("held", "again"):
		save = output.partition (f"SAVE {name}\n")[2].partition (f"END {name}\n")[0]
		if not re.search (r"^missile \d+ bfg_blast ", save, re.M):
			return f"the BFG's shot isn't in {name}.sav"
	for name, (_, says) in BAD_SAVES.items ():
		answer = refused.partition (f"TRYING {name}")[2].partition ("TRYING")[0]
		if "Can't load it" not in answer or says not in answer:
			return f"{name}.sav wasn't refused with a reason"
	if "Weapon: BFG10K" not in still:
		return "a bad saved game ended the one being played"
	return None


def check_on_quake (output):
	at = [output.find (mark) for mark in ("KIT", "DRY", "LOADED", "NEXT", "OWN", "FINISHED")]
	if -1 in at:
		return "the commands didn't all run"
	kit, _, loaded, onward, own = (output[a:b] for a, b in zip (at, at[1:]))
	if "Weapon: Shotgun" not in kit or "25 Shells" not in kit:
		return "the player didn't begin with a shotgun"
	if re.search (r"^player (sank|melted|does|was|killed)", output, re.M):
		return "the player died in an empty room"
	for name, block in (("a load", loaded), ("a level change", onward)):
		if "Weapon: Rocket Launcher" not in block or " 7 Rockets" not in block or "1 Power Shield" not in block:
			return f"what was carried didn't last through {name}"
	if "Playing Quake's gameplay" not in own:
		return "a Quake map didn't play as Quake"
	return None


def check_pack (places, then, fresh, robbed):
	def check (output):
		if "FINISHED" not in output or "Host_Error" in output:
			return "the commands didn't all run"
		blocks = {}
		for block in output.split ("\nPLACE ")[1:]:
			blocks[block.split (None, 1)[0]] = block
		for i, (where, _, _, _, gives) in enumerate (places):
			for has in gives:
				if not re.search (has, blocks[str (i)], re.M):
					return f'"{has}" was missing in {where}, at place {i}'
		for name in ("loaded", then):
			if "Playing Quake II's" not in blocks[name] or "50 Slugs" not in blocks[name] or "1 Rebreather" not in blocks[name]:
				return f"what was carried was lost: {name}"
		if "Weapon: Shotgun" not in blocks[fresh] or "25 Shells 0 Bullets 0 Cells 0 Grenades 0 Rockets 0 Slugs" not in blocks[fresh]:
			return "an episode didn't begin afresh"
		if robbed and ("Weapon: Railgun" not in blocks["unrobbed"] or "That was your Railgun" not in output or " 50 Slugs" in blocks["robbed"]):
			return "a gremlin didn't get the railgun"
		return None
	return check


def check_odd (output):
	if "FINISHED" not in output:
		return "the commands didn't all run"
	if "Can't save before the game has begun" not in output:
		return "a game was saved with nobody in it"
	if output.count ("Loading game from") != 2*SWITCHES + 6 or "Can't load it" in output:
		return "a game that was saved couldn't be loaded"
	if "Weapon: Shotgun" not in output.partition ("KEPT switching")[2].partition ("KEPT")[0]:
		return "no save was made with the other gun up"
	for name in ("flying", "flown", "atonce", "onward"):
		kept = output.partition (f"KEPT {name}")[2].partition ("KEPT")[0]
		if "200 Cells" not in kept or "1 Power Shield" not in kept or "Weapon: Blaster" not in kept:
			return f"what was carried was lost: {name}"
	return None


QUAKE2_GUNS = {"Blaster", "Shotgun", "Super Shotgun", "Machinegun", "Chaingun", "Grenades", "Grenade Launcher",
	"Rocket Launcher", "HyperBlaster", "Railgun", "BFG10K"}


def check_bots (says):
	def check (output):
		if "MATCH" not in output or "FINISHED" not in output:
			return "the commands didn't all run"
		if "Native bots failed" in output or "Native bots stopped" in output:
			return "the bots gave up"
		if f"Playing {says} gameplay" not in output:
			return f"it wasn't {says} gameplay"
		if not re.search (r"^\w+ (was|ate|almost dodged|chewed|rides|accepts|eats|is|tried|blew|becomes|cratered|sank)\b", output, re.M):
			return "nobody hurt anybody"
		# each living bot's weapon is listed when it's the other game's, then the player's if they're alive
		looks = output.partition ("MATCH")[2].split ("\nLOOKED")[:-1]
		if len (looks) != LOOKS:
			return "the bots weren't all looked at"
		found = [bot for look in looks for bot in re.findall (r"^(\w+): ([A-Z][\w ]*)$", look.partition ("\nWeapon:")[0], re.M)]
		held = sorted ({gun for _, gun in found})
		if says == "Quake's":
			return f"bots held {held}" if held else None
		if not set (held) <= QUAKE2_GUNS:
			return f"bots held {held}"
		seen = {name for name, _ in found}
		if len (seen) < 3:		# the dead aren't listed, but they aren't dead for long
			return f"only {len (seen)} bots were ever seen alive"
		return None if set (held) - {"Blaster"} else "no bot picked up a weapon"
	return check


def main ():
	parser = argparse.ArgumentParser (description=__doc__)
	parser.add_argument ("--data", type=Path, required=True, help="Quake installation, with id1/pak0.pak")
	parser.add_argument ("--quake2", type=Path, required=True, help="Quake II installation, with baseq2/pak0.pak")
	parser.add_argument ("--build-dir", type=Path, default=smoke.HERE / "build")
	parser.add_argument ("--timeout", type=float, default=90)
	args = parser.parse_args ()
	packs = smoke.content (args.data.resolve ())
	if not packs:
		parser.error ("no id1/pak0.pak there")
	nested = next ((p for p in args.data.resolve ().iterdir () if p.is_dir () and p.name.lower () == "rerelease"), None)
	exe = args.build_dir.resolve () / ("glquake" + (".exe" if smoke.WINDOWS else ""))
	failed = False
	games = [("alone", alone (), check_alone, {}, ()),
		("saved games", saved (), check_saved, BAD_SAVES, ("held", "again", "plain", "plainer")),
		("Quake's maps", on_quake (), check_on_quake, {}, ()),
		("saves at odd moments", odd_moments (), check_odd, {}, ()),
		("bots, each map as its own game", with_bots ("authentic"), check_bots ("Quake II's"), {}, ()),
		("bots, Quake II on Quake's map", with_bots ("quake2", "dm4"), check_bots ("Quake II's"), {}, ()),
		("bots, Quake everywhere", with_bots ("quake"), check_bots ("Quake's"), {}, ())]
	games = [game + (packs, None) for game in games]
	for edition, found in (("", packs), (", rerelease", smoke.content (nested) if nested else {})):
		if "hipnotic" in found:
			games.append (("Scourge of Armagon" + edition, in_pack (HIPNOTIC, "hip1m3", "hip2m1", THEFT),
				check_pack (HIPNOTIC, "hip1m3", "hip2m1", True), {}, (), found, "hipnotic"))
			games.append (("bots in Scourge of Armagon" + edition, with_bots ("quake2", "hipdm1"), check_bots ("Quake II's"), {}, (), found, "hipnotic"))
		if "rogue" in found:
			games.append (("Dissolution of Eternity" + edition, in_pack (ROGUE, "r1m2", "r2m1", ""),
				check_pack (ROGUE, "r1m2", "r2m1", False), {}, (), found, "rogue"))
			games.append (("bots in Dissolution of Eternity" + edition, with_bots ("quake2", "ctf1"), check_bots ("Quake II's"), {}, (), found, "rogue"))
	with concurrent.futures.ThreadPoolExecutor () as pool:		# they mostly wait
		played = list (pool.map (lambda game: run (exe, args, game[5], game[1], game[3], game[4], game[6]), games))
	for (name, _, check, *_), (problem, output) in zip (games, played):
		problem = problem or check (output)
		print (f"{'FAIL' if problem else 'PASS'} {name}" + (f": {problem}" if problem else ""))
		if problem:
			print (output[-6000:])
			failed = True
	raise SystemExit (failed)


if __name__ == "__main__":
	main ()
