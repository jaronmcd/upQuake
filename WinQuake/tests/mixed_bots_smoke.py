#!/usr/bin/env python3
# Copyright (C) 2026 the upQuake developers
#
# This program is free software; you can redistribute it and/or modify it
# under the terms of the GNU General Public License as published by the Free
# Software Foundation; either version 2 of the License, or (at your option)
# any later version.  It is distributed WITHOUT ANY WARRANTY; see LICENSE.

"""Check in glquake that bots of all three games play one match together: that
each moves, arms and finds its way as its own game has it, on maps of each
game, whatever this computer's player plays; that each of them gets somewhere
and fights; that they stay who they are from map to map; what a hit by a
player of one game does to a player of another, including a rocket whose
owner dies or switches weapons before impact; that a wounded bot gets off
a shelf on The Edge; that Quake II's and III's rocket jump onto what they
meant to; that they notice what an opponent shows and control a map's
items as their own game's players do; that they fire at where
someone in the air comes down, and push someone beside a drop over it; that
they take what only their game has; and that a match without sv_botgameplay
is as it was.
Needs all three games' installations."""

import argparse
import concurrent.futures
import os
from pathlib import Path
import re
import struct
import subprocess
import tempfile
import time

import quake3_player_smoke as player
import quake3_smoke
from quake3_player_smoke import wait
import smoke

TITLES = ("Quake's", "Quake II's", "Quake III's")
GUNS = {
	"Quake II's": {"Blaster", "Shotgun", "Super Shotgun", "Machinegun", "Chaingun", "Grenade Launcher", "Rocket Launcher",
		"HyperBlaster", "Railgun", "BFG10K", "Grenades"},
	"Quake III's": set (player.GUNS),
}
DEATH = r"^(.+?) (?:was|ate|almost dodged|chewed|rides|accepts|eats)\b(.*)$"
LOOK = "gameplay_info\nbotstatus\n"


def fight (level, mine, bots, minutes=3, drawn=False, skill=1):
	"""host_framerate makes a frame as long however fast they come, so they needn't wait for the clock once the bots are in"""
	text = (f"developer 1\nskill {skill}\ngameplay {mine}\nsv_botgameplay \"{bots}\"\nfraglimit 0\ntimelimit 0\nbotmatch 6 {level}\n" + wait (1500)
		+ f"r_norefresh {int (not drawn)}\nhost_maxfps 0\nhost_framerate 0.03\n+left\n+forward\n+attack\n")
	for i in range (minutes * 5):
		text += wait (400) + f"echo LOOK {i}\n" + LOOK
	return text


def looks (output):
	"""Each time it was asked: the map, what this computer's player and each bot plays, what each holds, and how each has done"""
	for part in re.split (r"^LOOK .*\n", output, flags=re.M)[1:]:
		mine = re.search (r"^Playing (.*) gameplay$", part, re.M)
		level = re.search (r"^(\S+): \d+ bots, \d+ in play", part, re.M)
		plays = dict (re.findall (r"^(.+?) plays (.*)$", part, re.M))
		holds = dict (re.findall (r"^(\S+): ([A-Z][\w ]*)$", part, re.M))
		status = [(name, int (game), int (kills), int (deaths), int (arrived)) for name, game, kills, deaths, arrived in
			re.findall (r"^ *\d+ (.+?) +Q(\d) .*? health +(\d+)/(\d+) +arrived (\d+),", part, re.M)]
		yield level and level[1], mine and mine[1], plays, holds, status


def problem_of (output, level, mine, order, need=True, far=True):
	"""level is the map, or a list of one for each look. A mixed order is dealt once per match."""
	if "FINISHED" not in output:
		return "the commands didn't all run"
	for bad in ("Native bots failed", "Native bots stopped", "could not start", "Bot scout walked as"):
		if bad in output:
			return "the bots said: " + re.search (f".*{bad}.*", output)[0]
	seen = list (looks (output))
	if not seen:
		return "nobody looked"
	names, did = None, {}
	for i, (where, whose, plays, holds, status) in enumerate (seen):
		want = level if isinstance (level, str) else level[i]
		if where != want:
			return f"look {i} was at {where}, not {want}"
		if whose != mine:
			return f"this computer's player had {whose} gameplay"
		if len (status) != 6:
			return f"{len (status)} bots of 6 were in play"
		if order is None:
			games = [bot[1] for bot in status]
			if any (sorted (games[i:i+3]) != [1, 2, 3] for i in (0, 3)):
				return f"unbalanced mix: {games}"
			order = tuple (TITLES[game-1] for game in games)
		if names and names != [bot[0] for bot in status]:
			return f"{', '.join (names)} became {', '.join (bot[0] for bot in status)}"
		names = [bot[0] for bot in status]
		for slot, (name, game, kills, deaths, arrived) in enumerate (status):
			want = order[slot % len (order)]
			if game != TITLES.index (want) + 1 or plays.get (name, want if set (order) == {mine} else None) != want:
				return f"{name} played {plays.get (name)}, not {want}"
			if name in holds and holds[name] not in GUNS.get (want, ()):
				return f"{name}, who plays {want}, held a {holds[name]}"
			before = did.get (name, (0, 0, 0))
			did[name] = tuple (max (pair) for pair in zip (before, (kills, deaths, arrived)))
	if not need:
		return None
	took = set (re.findall (r"^(.+?) took weapon_", output, re.M))
	slots = [order[i % len (order)] for i in range (6)]
	# one can be kept from it, by whoever it's running from; not two, nor all who play one game
	nowhere = [slot for slot, name in enumerate (names) if did[name][2] < 1]
	reached = {game for i, game in enumerate (slots) if i not in nowhere}
	if far and (len (nowhere) > 1 or reached != set (slots)):
		return f"{', '.join (names[slot] for slot in nowhere)} got nowhere"
	for slot, name in enumerate (names):
		kills, deaths, arrived = did[name]
		if not kills and not deaths and not arrived:
			return f"{name}, who plays {slots[slot]}, did nothing"
	for want in set (order) & set (GUNS):
		if not any (name in took for slot, name in enumerate (names) if slots[slot] == want):
			return f"no bot of {want} picked up a weapon"
	if not any (dead in names and any (re.search (rf"(?<!\S){re.escape (name)}(?!\w)", how) for name in names if name != dead)
			for dead, how in re.findall (DEATH, output, re.M)):
		return "no bot killed another"
	return None


def weapon_drop (mine, bot, weapon):
	"""Hold both players away from map pickups while navigation finishes."""
	shooter = "sv_botplace 1 -850 0 940 0\n"
	target = "sv_botplace 2 850 0 960 0\n"
	text = (f"developer 1\nsv_botmemory 0\ngameplay {mine}\nsv_botgameplay {bot}\nfraglimit 0\ntimelimit 0\n"
		+ ("sv_weapondrops 1\n" if weapon else "") + "botmatch 1 q3:q3dm17\n" + wait (50)
		+ "r_norefresh 1\n" + (shooter + target + "wait\n") * 650 + "host_maxfps 0\nhost_framerate 0.03\n"
		+ (shooter + target + "wait\n") * 4 + "sv_bothit 1 2 50 kill\nlootweapon\n"
		+ "sv_botplace 1 850 0 960 0\nwait\nwait\necho CLAIM\nlootweapon\n")
	if not weapon:
		return text
	hold = shooter + "wait\n"
	text += ("lootweapon q2:bfg\n" + f"lootweapon {weapon}\n" + hold * 20 + "+attack\n" + hold * 16
		+ "-attack\necho FIRED\nlootweapon\n")
	if mine == "quake2":
		text += ("sv_botgive 1 4\nsv_botgive 1 b 20\nlootweapon variantnext\n" + hold * 40
			+ "echo NATIVE\nlootweapon\nlootweapon 4\n" + hold * 4 + "echo AGAIN\nlootweapon\n"
			+ "+attack\n" + hold * 95 + "-attack\necho EMPTY\nlootweapon\n")
	return text + "sv_bothit 1 1 50 kill\nwait\necho DEAD\nlootweapon\n"


def check_weapon_drop (output, weapon):
	before, _, after = output.partition ("CLAIM\n")
	if "1 frags" not in before or "No captured weapons." not in before:
		return "kill missing or awarded a gun without a touch"
	if not weapon:
		if "Captured " in output or "No captured weapons." not in after:
			return "weapon drops enabled by default"
		return None
	initial, _, fired = after.partition ("FIRED\n")
	if output.count (f"Captured {weapon}.") != 1 or "Weapon unavailable." not in initial:
		return "wrong pickup or unowned weapon selectable"
	native = "q2:blaster" if weapon == "q3:mg" else "q3:mg"
	if not re.search (rf"^\* \d  {native} ", initial, re.M):
		return "pickup changed the selected weapon"
	start = {"q3:mg": "30", "q1:shotgun": "10", "q2:blaster": "unlimited"}[weapon]
	if not re.search (rf"^  \d  {weapon} +{start}$", initial, re.M):
		return "wrong captured ammo"
	shot = re.search (rf"^\* \d  {weapon} +(\w+)$", fired, re.M)
	if not shot or (start != "unlimited" and not 0 < int (shot[1]) < int (start)):
		return "captured gun did not equip or spend its own ammo"
	if weapon == "q3:mg":
		if not re.search (r"^\* 4  q2:mg +20$", fired.partition ("NATIVE\n")[2], re.M):
			return "could not switch to native variant"
		if not re.search (rf"^\* 4  q3:mg +{shot[1]}$", fired.partition ("AGAIN\n")[2], re.M):
			return "lost the captured variant or shared its ammo"
		if "No captured weapons." not in fired.partition ("EMPTY\n")[2].partition ("DEAD\n")[0]:
			return "empty gun still available"
	if "No captured weapons." not in output.partition ("DEAD\n")[2]:
		return "kept a captured weapon after death"
	return None


def bot_weapon_drop ():
	"""A Quake bot claims the player's railgun with three slugs left."""
	hold = "sv_botplace 1 -850 0 940 0\nsv_botplace 2 850 0 960 180\nwait\n"
	return ("developer 1\nskill 2\nsv_botmemory 0\ngameplay quake2\nsv_botgameplay quake\nfraglimit 0\ntimelimit 0\n"
		"sv_weapondrops 1\nbotmatch 1 q3:q3dm17\n" + wait (50) + "r_norefresh 1\n" + hold * 650
		+ "host_maxfps 0\nhost_framerate 0.03\nsv_botgive 1 h 500\nsv_botgive 1 9\nsv_botgive 1 l 3\nimpulse 9\n"
		+ hold * 49 + "gameplay_info\nsv_bothit 2 1 50 kill\nsv_botplace 2 -850 0 940 0\nwait\nwait\n"
		+ "sv_botplace 2 850 0 960 180\nwait\n" * 28 + "+attack\n" + wait (6) + "-attack\nsv_botgive 1 h 500\n"
		+ (hold * 9 + "gameplay_info\n") * 18 + "botstatus\n")


def check_bot_weapon_drop (output):
	if "Bot 2 captured q2:railgun" not in output or "HIT Q1 on Q2" not in output:
		return "bot missed the railgun"
	ammo = re.findall (r"equipped captured q2:railgun \((\d+)\)", output)
	if "2" not in ammo or any (int (count) > 3 for count in ammo):
		return f"bot did not fire from the victim's supply: {ammo}"
	return None


def camera_weapons ():
	"""Only Quake players. Shoot across q3dm17 and change games while the rocket flies."""
	hold = "sv_botplace 1 -850 0 940 0\nsv_botplace 2 850 0 960 0\nwait\n"
	text = ("developer 1\nname Pilot\nsv_botmemory 0\ngameplay quake\nsv_botgameplay same\nfraglimit 0\ntimelimit 0\n"
		"cl_spectatecamera 1\nbotmatch 1 q3:q3dm17 armed\n" + wait (50) + "r_norefresh 1\n" + wait (550)
		+ "host_maxfps 0\nhost_framerate 0.03\n" + wait (8)
		+ "camweapon\nsv_bothit 1 2 1020\n" + hold * 10)
	for choice in ("7", "7", "variantnext", "variantprev", "q3:rocket", "next", "prev"):
		text += f"camweapon {choice}\n" + hold * 3 + "edict 1\n"
	text += ("+attack\n" + hold * 5 + "-attack\ncamweapon q2:railgun\n" + hold * 38 + "echo FLIGHT\nedict 1\nbotstatus\n"
		+ hold * 40 + "echo LANDED\nbotstatus\nspectate_camera follow\n" + wait (10)
		+ "spectate_camera free\n" + wait (8) + "edict 1\nchangelevel dm4\n" + wait (60)
		+ "edict 1\ncamweapon 7\n" + wait (6) + "edict 1\nspectate free\n" + wait (8)
		+ "echo DISARMED\nedict 1\nspectate 0\n" + wait (8) + "echo JOINED\nedict 1\n")
	return text


def check_camera_weapons (output):
	models = re.findall (r"^weaponmodel +(\S+)", output, re.M)
	q1, q2, q3 = "progs/v_rock2.mdl", "q2:models/weapons/v_rocket/tris.md2", "q3:body:5"
	rail = "q2:models/weapons/v_rail/tris.md2"
	if len (re.findall (r"^\d +q[123]:", output, re.M)) != 28:
		return "missing camera weapons"
	if models != [q1, q2, q3, q2, q3, "progs/v_light.mdl", q3, rail, rail, rail, q3, "progs/v_shot.mdl"]:
		return f"unexpected camera weapons or spawn loadout: {models}"
	if "weaponmodel" in output.partition ("DISARMED\n")[2].partition ("JOINED\n")[0]:
		return "disarming left the view weapon up"
	if not re.search (r"^ +2 .+ +Q1 .* 80 health ", output.partition ("FLIGHT\n")[2].partition ("LANDED\n")[0], re.M):
		return "the target didn't survive to mid-flight"
	if "ate Pilot's rocket" not in output.partition ("FLIGHT\n")[2].partition ("LANDED\n")[0]:
		return "the camera's rocket didn't reach the bot"
	return None


def spectate ():
	"""Space from free flight to first person, then wheel through the roster."""
	return ("developer 1\nsv_botprofiles 0\nskill 3\ngameplay quake2\nsv_botgameplay mixed\nfraglimit 0\ntimelimit 0\n"
		"cl_spectatecamera 3\nbotmatch 15 q2:q2dm1 spectate\n" + wait (60) + "r_norefresh 1\n" + wait (1500)
		+ "botstatus\nr_norefresh 0\nr_drawviewmodel 1\n" + wait (5)
		+ "+jump\nwait\n-jump\n" + wait (5) + ("spectate_next 1\n" + wait (5)) * 15
		+ "spectate_next -1\n" + wait (5))


def check_spectate (output):
	games = dict (re.findall (r"^ *\d+ (.+?) +Q([123]) +-?\d+ frags? ", output, re.M))
	order = list (games.values ())
	if len (order) != 15 or any (sorted (order[i:i+3]) != list ("123") for i in range (0, 15, 3)):
		return f"didn't get five balanced groups of three: {order}"
	# Profiles off gives each game its own fixed order. The installed Arena
	# roster supplies both names and style, even on another game's map.
	for game, roster in enumerate (("Thresh Unholy Reload Sujoy Romero",
			"RailJunkie FragModem NullRoute GibSocket VoodooRush", "Xaero Orbb Slash Sorlag Daemia"), 1):
		if [name for name in games if games[name] == str (game)] != roster.split ():
			return f"wrong Q{game} lineup: {games}"
	for name, response in (("Xaero", "0.95"), ("Orbb", "0.75")):
		if not re.search (rf"^ +\d+ {name} +Q3 .* steering {re.escape (response)}/", output, re.M):
			return f"{name} didn't get its Arena steering response"
	_, eyes, watched = output.partition ("Spectator camera: through their eyes\n")
	if not eyes or "FINISHED" not in watched:
		return "didn't finish switching players in first person"
	if {games.get (name) for name in re.findall (r"^.* watches (.+)$", watched, re.M)} != set ("123"):
		return "didn't watch a bot of each game in first person"
	return None


TOUR = ("dm4", "q2:q2dm1", "q3:q3dm17", "dm4")

def tour ():
	"""From a map of one game to the next, in one match, and then one without"""
	text = f"gameplay quake\nsv_botgameplay mixed\nfraglimit 0\ntimelimit 0\nbotmatch 6 {TOUR[0]}\n" + wait (1200) + f"echo LOOK {TOUR[0]}\n" + LOOK
	for level in TOUR[1:]:
		text += f"changelevel {level}\n" + wait (1300) + f"echo LOOK {level}\n" + LOOK
	return text + "sv_botgameplay same\nbotmatch 6 dm4\n" + wait (900) + "echo SAME\n" + LOOK


def check_tour (output):
	mixed, _, same = output.partition ("SAME\n")
	if len (list (looks (mixed))) != len (TOUR):
		return "not every map was looked at"
	problem = problem_of (mixed + "FINISHED", TOUR, "Quake's", None, need=False)
	if problem:
		return problem
	if re.search (r" plays Quake", same) or len (re.findall (r"^ *\d+ .+? +Q1 ", same, re.M)) != 6:
		return "with sv_botgameplay same they weren't"
	return None


ROUND = r"^(Random|Mash Up) round (\d+): (\S+) \(cycle (\d+), (\d+) of (\d+) maps left\)"
OVER = r"^(?:Random|Mash Up) round (\d+) on (\S+) over after (\d+) seconds: (.*?)\. Next: (\S+)"


def rounds_of (output, count, why):
	"""The levels a rotation went to, or what's wrong with how it did"""
	began, over = re.findall (ROUND, output, re.M), re.findall (OVER, output, re.M)
	levels = [level for _, _, level, *_ in began]
	if len (began) < count or len (over) < count - 1:
		return None, f"{len (began)} rounds began and {len (over)} ended, of {count}"
	if [int (number) for _, number, *_ in began] != list (range (1, len (began) + 1)):
		return None, "the rounds weren't counted one by one"
	if len (set (levels[:int (began[0][5])])) != len (levels[:int (began[0][5])]):
		return None, f"a level came twice: {levels}"
	for i, (_, level, _, reason, following) in enumerate (over):
		if level != levels[i] or i + 1 < len (levels) and following != levels[i+1]:
			return None, f"round {i + 1} on {level} said {following} was next, of {levels}"
		if reason != why:
			return None, f"{level} ended for its {reason}, not the {why}"
	loaded = re.findall (r"^SpawnServer: (\S+)", output, re.M)
	if loaded[:len (levels)] != levels:		# the next may be loading
		return None, f"{loaded} were loaded, not {levels}"
	return levels, None


# QuakeC's changelevel waits for all of a script's commands, so each of these
# leaves the match to itself and runs till it has printed enough.
ROTATING = "developer 1\nskill 3\nr_norefresh 1\n"
FASTER = "host_maxfps 0\nhost_framerate 0.03\n"		# no time for bots to find their way round an arena


def began (count):
	return rf"(?:round \d+: \S+ \(cycle.*){{{count}}}"


# Three times as fast as it's played: there are bots in every round, if only for some of it
MASH_UP = (ROTATING + "gameplay quake\nsv_botgameplay mixed\nsv_maprotation mashup\nsv_maprotationseed 3\nfraglimit 0\ntimelimit 1.5\n"
	"host_maxfps 100\nhost_framerate 0.03\nbotmatch 6 spectate\n")

def check_mash_up (output):
	levels, problem = rounds_of (output, 5, "time limit")
	if problem:
		return problem
	if sorted (level[:3] if ":" in level else "" for level in levels[:3]) != ["", "q2:", "q3:"]:
		return f"the first three weren't one of each game: {levels[:3]}"
	rosters = [re.findall (r"^ *(\d+) (.+?) +Q(\d) +-?\d+ frags", part, re.M) for part in re.split (r"^Mash Up round \d+ on ", output, flags=re.M)[1:]]
	if [len (roster) for roster in rosters] != [6] * 4 or any (roster != rosters[0] for roster in rosters):
		return f"the roster didn't stay as it was: {rosters}"
	games = [game for _, _, game in rosters[0]]
	if sorted (games[:3]) != list ("123") or sorted (games[3:]) != list ("123"):
		return f"unbalanced mix: {games}"
	if any (not re.search (r"^player watches", part, re.M) for part in re.split (r"^Mash Up round \d+: ", output, flags=re.M)[1:5]):
		return "the spectator didn't go on watching"
	return None


# Thirty seconds a round, watched by someone who touches nothing
HALF_MINUTE = ROTATING + "sv_maprotation mashup\nsv_maprotationseed 2\nfraglimit 0\ntimelimit 0.5\nbotmatch 15 spectate\n" + FASTER

def check_half_minute (output):
	levels, problem = rounds_of (output, 4, "time limit")
	late = [int (seconds) for _, _, seconds, *_ in re.findall (OVER, output, re.M) if not 30 <= int (seconds) <= 31]
	return problem or (f"rounds of 30 seconds took {late}" if late else None)


# A player who only stands there, on a map they chose, and then on others of its game
FIRST_TO = ROTATING + "sv_maprotation random\nsv_maprotationseed 2\nfraglimit 2\ntimelimit 0\nbotmatch 8 dm4\n" + FASTER

def check_first_to (output):
	levels, problem = rounds_of (output, 3, "frag limit")
	if problem:
		return problem
	if levels[0] != "dm4" or any (":" in level for level in levels):
		return f"it began on dm4 and kept to Quake's, they said: {levels}"
	return None


# With no bots nobody presses anything
ALONE = ROTATING + "sv_maprotation random\nfraglimit 0\ntimelimit 0.1\nbotmatch 0 q2:q2dm1\n" + FASTER

def check_alone (output):
	levels, problem = rounds_of (output, 3, "time limit")
	if problem:
		return problem
	return None if all (level.startswith ("q2:") for level in levels) else f"they weren't all Quake II's: {levels}"


def pak_maps (pak):
	"""The levels in a pak, by name"""
	with open (pak, "rb") as f:
		_, at, size = struct.unpack ("<4sii", f.read (12))
		f.seek (at)
		for name, start, length in list (struct.iter_unpack ("<56sii", f.read (size))):
			name = name.split (b"\0")[0].decode ("latin-1").lower ()
			if name.startswith ("maps/") and name.endswith (".bsp"):
				f.seek (start)
				yield name, f.read (length)


def write_pak (path, files):
	at, listing = 12, b""
	for name, data in files.items ():
		listing += struct.pack ("<56sii", name.encode ("latin-1"), at, len (data))
		at += len (data)
	path.write_bytes (struct.pack ("<4sii", b"PACK", at, len (listing)) + b"".join (files.values ()) + listing)


def vanish (exe, args, packs, when, which, then=""):
	"""A rotation of two Quake II maps, which go once the round is that far: what it printed from then on.
	Only the console's own log is written as it's said."""
	with tempfile.TemporaryDirectory (prefix="upquake-rotation-") as temp:
		base = Path (temp)
		smoke.stage (base / "id1", packs)
		quake2 = base / "quake2" / "baseq2"
		quake2.mkdir (parents=True)
		levels = {}
		for i in range (3):
			pak = args.quake2 / "baseq2" / f"pak{i}.pak"
			if pak.exists ():
				(quake2 / pak.name).symlink_to (pak.resolve ())
				levels.update (pak_maps (pak))
		# A later pak goes before an earlier: every level spoiled, then a good one in each of two that can be taken away
		write_pak (quake2 / "pak3.pak", {name: b"none" for name in levels})
		held = {"q2dm1": quake2 / "pak4.pak", "q2dm2": quake2 / "pak5.pak"}
		for name, pak in held.items ():
			write_pak (pak, {f"maps/{name}.bsp": levels[f"maps/{name}.bsp"]})
		(base / "id1" / "smoke.cfg").write_text ("debugmode 0\ndeveloper 1\nr_norefresh 1\nsv_maprotation random\nfraglimit 0\ntimelimit 0.1\nbotmatch 0 q2:q2dm1\n" + then)
		command = [str (exe), "-basedir", temp, "-quake2dir", str (base / "quake2"), "-userdir", str (base / "user"), "-condebug",
			"-noudp", "-nojoy", "-window", "-novsync", "-width", "480", "-height", "270", "+exec", "smoke.cfg"]
		env = dict (os.environ, SDL_AUDIODRIVER="dummy", SDL_VIDEODRIVER=smoke.RENDERERS["glquake"])
		game = subprocess.Popen (command, cwd=base, env=env, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

		def said ():
			return "".join (log.read_text (encoding="latin-1") for log in base.rglob ("qconsole.log"))

		try:
			end = time.monotonic () + 60
			while not re.search (when, said (), re.M):
				if game.poll () is not None or time.monotonic () > end:
					return "it never got as far as its maps going", said ()
				time.sleep (0.1)
			before = len (said ())
			for name in which:
				held[name].unlink ()
			time.sleep (40)		# longer than two rounds and the wait for a button after each
			return None if game.poll () is None else f"exit status {game.returncode}", said ()[before:]
		finally:
			game.kill ()
			game.wait ()


REFUSED = r"^Map rotation: (\S+) can't be played, so it's passed over"
ENDED = "no map is left that can be played, so the match is over"

def check_exhausted (output):
	if sorted (re.findall (REFUSED, output, re.M)) != ["q2:q2dm1", "q2:q2dm2"]:
		return "each map wasn't refused once"
	if output.count (ENDED) != 1 or re.search (ROUND, output, re.M) or len (re.findall (SPAWNED, output, re.M)) > 1:
		return "the match didn't end there, once"
	if "Sending clc_disconnect" not in output:
		return "the player was left in it"
	return None


AGAIN = (wait (150) + "changelevel q2:q2dm2\n" + wait (30) + "echo AGAIN\nsv_maprotation normal\ntimelimit 0\nbotmatch 4 dm4\n" + wait (200) + "status\n")

def check_again (output):
	"""The match ended, and another can be started"""
	ended, _, again = output.partition ("AGAIN")
	if not re.search (r"^map: +dm4\n(?:.*\n)*?players: +5 active \(16 max\)", again, re.M):
		return "there wasn't a match of five on dm4 after it"
	return check_exhausted (ended)


def check_one_left (output):
	if re.findall (REFUSED, output, re.M) != ["q2:q2dm2"] or ENDED in output:
		return "only q2dm2 should have been refused"
	levels = [level for _, _, level, *_ in re.findall (ROUND, output, re.M)]
	return None if len (levels) > 1 and set (levels) == {"q2:q2dm1"} else f"it didn't go on with q2dm1: {levels}"


SPAWNED = r"^SpawnServer: (\S+)"
NORMAL = ROTATING + "sv_maprotation normal\nfraglimit 0\ntimelimit 0.1\nbotmatch 4 dm4\n" + FASTER
TRAINING = ROTATING + "sv_maprotation mashup\nsv_trainingfrags 1\nbottrain 6 dm3 cycle\n" + FASTER

def check_leads (output, levels):
	"""Each level leads where it did"""
	if re.findall (SPAWNED, output, re.M)[:2] != levels:
		return f"{levels[0]} didn't lead to {levels[1]}"
	return "there was a rotation" if re.search (ROUND, output, re.M) else None


# A level somebody types counts as played, and a map command is the end of it
TYPED = ROTATING + "sv_maprotation mashup\nbotmatch 4 dm6\n" + wait (60) + "changelevel dm4\n" + wait (60) + "map e1m1\n" + wait (60) + "changelevel e1m2\n" + wait (60)

def check_typed (output):
	if re.findall (SPAWNED, output, re.M) != ["dm6", "dm4", "e1m1", "e1m2"]:
		return "the levels weren't those asked for"
	rounds = re.findall (ROUND, output, re.M)
	if [(level, int (of) - int (left)) for _, _, level, _, left, of in rounds] != [("dm6", 1), ("dm4", 2)]:
		return f"the rounds were {rounds}"
	return None


# What a hit of 50 takes from 100 of each game's lightest armor: Quake's green, Quake II's jacket and Quake III's any
ARMOR = {1: 16, 2: 16, 3: 33}
PUSH = {1: 400, 2: 125, 3: 250}			# and how fast it sends them off, by whose weapon it is

def hits ():
	text = "gameplay quake\nsv_botgameplay mixed\nfraglimit 0\ntimelimit 0\nbotmatch 6 dm4\n" + wait (1500) + "host_maxfps 0\nhost_framerate 0.03\nr_norefresh 1\n"
	for i in range (4):			# now and then one of them is dead
		for how in ("", "energy", "quad", "guard"):
			for attacker in (2, 3, 4):
				for target in (attacker, 5, 6, 7):
					text += f"sv_bothit {attacker} {target} 50 {how}\n"
		# who's dead when it lands, as from a rocket they had in the air, still gets the credit
		for attacker in (2, 3, 4):
			for target in (attacker, 5, 6, 7):
				text += f"sv_bothit {attacker} {target} 50 kill\n"
			text += wait (300)		# they're all back by then
	return text


def check_hits (output):
	seen = {}
	for a, t, itself, how, *got in re.findall (
			r"^HIT Q(\d) on Q(\d)( itself)? for 50 ?(\w*): (\S+) health, (\S+) armor, (\S+) pushed, (\S+) frags$", output, re.M):
		a, t, got = int (a), int (t), [float (n) for n in got]
		seen[a, t, itself, how] = got
		health, armor, push, frags = got
		amount = 25 if itself and a == 3 else 50
		if how == "kill":
			if frags != (-1 if itself else 1):
				return f"Q{a} killing Q{t}{itself} was {frags} frags"
			continue
		if how == "quad" and a == 1:
			amount *= 4				# the rest have it in the shot already
		left = min (ARMOR[t] * amount / 50, 100)
		if how == "energy" and a == 2 and t == 2:
			left = 0				# as id has it; nobody else's armor knows of it
		if how == "guard" and t == 2:
			amount, left = 17, 6	# the shield has two thirds
		elif how == "guard" and t == 3:
			amount, left = amount / 2, left / 2
		if abs (armor - left) > 3 or abs (health + armor - amount) > 1:
			return f"Q{a} on Q{t}{itself} {how}: {health} health and {armor} armor, not {amount - left} and {left}"
		if not itself and how in ("", "energy") and abs (push - PUSH[a]) > 1:
			return f"Q{a} on Q{t}{itself} {how} pushed {push}, not {PUSH[a]}"
	for how in ("", "energy", "quad", "guard", "kill"):
		for a in (1, 2, 3):
			for t, itself in ((1, ""), (2, ""), (3, ""), (a, " itself")):
				if (a, t, itself, how) not in seen:
					return f"Q{a} on Q{t}{itself} {how} was never tried"
	return None


def shelf ():
	"""Wounded on the shelf by the stairs, just over 15 units from the wall at x=448."""
	return ("developer 1\ngameplay quake\nsv_botgameplay quake3\nbotmatch 1 q2:q2dm1\n" + wait (1200)
		+ "host_maxfps 0\nhost_framerate 0.03\nr_norefresh 1\necho SHELF\nsv_botplace 1 1984 128 664.1 180\n"
		+ "sv_bothit 1 2 1075\nsv_botplace 2 432.97 532.8 528.03 180\n" + (wait (12) + "botstatus\nedict 2\n") * 16)


def check_shelf (output):
	test = output.partition ("SHELF\n")[2]
	if "FINISHED" not in test or "sv_botplace:" in test or "HIT Q1 on Q3 for 1075:" not in test:
		return "couldn't put a wounded Quake III bot beside the wall"
	if not re.search (r"^ +2 \S+ +Q3 .* 25 health .* (shaking off a threat|retreating)", test, re.M):
		return "the bot didn't retreat"
	# A single heavy hit, sampled every 0.36 seconds. The retreat can own
	# movement throughout, but panic should still rise and then wear off.
	panic = [float (v) for v in re.findall (r"^ +2 \S+ +Q3 .* panic ([\d.]+)", test, re.M)]
	if len (panic) < 9 or not (0.7 < panic[0] <= 1 and 0 < panic[3] < panic[0] and panic[8] == 0):
		return f"unexpected response to the shelf hit: {panic}"
	for sample in test.split ("EDICT 2:\n")[1:]:
		at = re.search (r"^origin +' *([-\d.]+) +([-\d.]+) +([-\d.]+)'", sample, re.M)
		if not at or "deadflag " in sample:
			return "lost the bot before it got away"
		x, y, z = map (float, at.groups ())
		flags = re.search (r"^flags +(\d+)", sample, re.M)
		if flags and int (flags[1]) & 512 and z < 520 and (x - 433)**2 + (y - 533)**2 > 128**2:
			return None
	return "the bot never got clear of the shelf"


def rocket (game, dies):
	"""Fire across the open air above q3dm17. Hold the players in place, leaving the missile to fly."""
	mine = ("quake", "quake2", "quake3")[game-1]
	bot = "quake2" if game == 1 else "quake"
	shooter = "sv_botplace 1 -850 0 940 0\n"
	target = "sv_botplace 2 850 0 960 0\n"
	look = "gameplay_info\nedict 1\nstatus\nbotstatus\n"
	text = (f"developer 1\nname Pilot\ngameplay {mine}\nsv_botgameplay {bot}\nfraglimit 0\ntimelimit 0\nbotmatch 1 q3:q3dm17\n"
		+ wait (30) + "sv_botplace 1 288 672 368 0\nwait\n" + f"impulse {5 if game == 3 else 7}\n"
		# Out there while the bot joins, which waits for its map: Quake II's take a second longer.
		+ (shooter + target + "wait\n") * 600 + "host_maxfps 0\nhost_framerate 0.03\nr_norefresh 1\n"
		# Strip any armor the bot picked up, then cancel the push.
		+ "echo AIM\nsv_bothit 1 2 1020\n" + (shooter + target + "wait\n") * 10 + look
		+ "+attack\n" + (shooter + target + "wait\n") * 5 + "-attack\necho FIRED\ngameplay_info\nedict 1\n")
	text += "sv_bothit 1 1 50 kill\n" if dies else f"impulse {2 if game == 3 else 1}\n"
	hold = ("" if dies else shooter) + target + "wait\n"
	return text + hold * 44 + "echo FLIGHT\n" + look + hold * 47 + "echo LANDED\n" + look + wait (4)


def check_rocket (output, game, dies):
	aim, _, rest = output.partition ("AIM\n")[2].partition ("FIRED\n")
	fired, _, rest = rest.partition ("FLIGHT\n")
	flight, _, landed = rest.partition ("LANDED\n")
	if "FINISHED" not in landed or "sv_botplace:" in output.partition ("AIM\n")[2]:
		return "couldn't set up the shot"
	bot = 2 if game == 1 else 1
	alive = rf"^ +2 (\S+) +Q{bot} .* 80 health "
	target = re.search (alive, aim, re.M)
	if not target or f"Playing {TITLES[game-1]} gameplay" not in aim:
		return "wrong shooter or target"
	if re.findall (alive, flight, re.M) != [target[1]]:
		return "the target didn't stay alive and unhurt until the mid-flight check"
	ammo = (r"^ammo_rockets +(\d+)\.0$", r" (\d+) Rockets", r"Rocket Launcher (\d+)")[game-1]
	expected = [["10"], ["9"]] if game == 3 else [["5"], ["4"]]
	if [re.findall (ammo, part, re.M) for part in (aim, fired)] != expected:
		return "no rocket fired"
	if dies:
		if f"HIT Q{game} on Q{game} itself for 50 kill:" not in fired or not re.search (r"^deadflag +[1-9]", flight, re.M):
			return "the shooter didn't die in flight"
	else:
		switched = (r"^weapon +4096\.0$", "^Weapon: Blaster$", "^Weapon: Machinegun$")[game-1]
		if not all (re.search (switched, part, re.M) for part in (flight, landed)):
			return "the shooter didn't keep the new weapon through impact"
	kill = "rides" if game == 1 else "ate"
	if f"{target[1]} {kill} Pilot's rocket\n" not in flight:
		return "no direct rocket kill after the shooter died or switched"
	scores = [int (score) for part in (aim, flight, landed) for score in re.findall (r"^#1 +Pilot +(-?\d+) ", part, re.M)]
	if scores != [0, -int (dies), 1 - int (dies)]:
		return f"wrong credit for the rocket, scores were {scores}"
	return None


# On The Edge, beside something each could rocket jump to
LEDGES = {
	2: ((840, 1424, 792), (542, 1270, 792), (896, 1403, 792), (370, 936, 387), (422, 310, 482), (1900, 835, 420)),
	3: ((1209, 203, 664), (1193, 912, 472), (1362, 733, 472), (562, 458, 792), (420, 311, 482), (880, 1284, 792)),
}

JOINED = 1800	# frames for a bot to join: a busy machine takes a while over its map

def rocket_jumps (game):
	text = (f"developer 1\nskill 3\ngameplay quake\nsv_botgameplay quake{game}\nfraglimit 0\ntimelimit 0\nbotmatch 1 q2:q2dm1 spectate\n"
		+ wait (JOINED) + "host_maxfps 0\nhost_framerate 0.0139\nr_norefresh 1\n")
	for x, y, z in LEDGES[game]:
		text += f"echo LEDGE\nsv_botplace 2 {x} {y} {z + 2} 0\nsv_botrocket 2\n" + wait (450)
	return text


def check_rocket_jumps (output):
	tried = output.split ("LEDGE\n")[1:]
	if "FINISHED" not in output or len (tried) != 6:
		return "didn't try every ledge"
	landed, missed = (sum (f"rocket jump {how}:" in one for one in tried) for how in ("landed", "missed"))
	# it may think better of one, but not come down elsewhere
	return None if landed >= 3 and missed <= 1 else f"landed {landed} and missed {missed} of 6"



def strafe_jumps (game, level, frame):
	"""One bot with nobody to fight, running its routes.  It forgets any it has learned, which keep it to fewer straight runs."""
	return (f"developer 1\nskill 3\nsv_botmemory 0\ngameplay quake\nsv_botgameplay quake{game}\nfraglimit 0\ntimelimit 0\nbotmatch 1 {level} spectate\n"
		+ wait (JOINED) + f"host_maxfps 0\nhost_framerate {frame}\nr_norefresh 1\nalias w50 \"" + "wait;" * 50 + "\"\n" + "w50\n" * int (150 / frame / 50) + "botstatus\n")


def check_strafe_jumps (output, game):
	found = [(int (speed), int (off)) for speed, off in re.findall (r"strafe jump \d+ landed at (\d+) units a second, (\d+) from", output)]
	if "FINISHED" not in output:
		return "didn't finish"
	# none is only right of a bot that was there and running
	bot = re.findall (rf"^ *\d+ .+? +Q{game} .* arrived (\d+),", output, re.M)
	if len (bot) != 1 or int (bot[0]) < 3:
		return f"no Quake {'I' * game} bot running its routes: {bot}"
	if game != 3:
		return f"{len (found)} by Quake II's player" if found else None
	fast, off = sum (speed > 420 for speed, _ in found), sum (off > 24 for _, off in found)
	return None if len (found) >= 3 and fast >= 0.8 * len (found) and off <= 0.1 * len (found) else f"{len (found)} jumps, {fast} fast, {off} off their landing"


def double_jumps (game, skill, level, frame):
	"""One bot, put at the start of one double jump after another"""
	return (f"developer 1\nskill {skill}\ngameplay quake\nsv_botgameplay quake{game if game > 1 else ''}\nfraglimit 0\ntimelimit 0\nbotmatch 1 {level} spectate\n"
		+ wait (JOINED) + f"host_maxfps 0\nhost_framerate {frame}\nr_norefresh 1\nalias w20 \"" + "wait;" * 20 + "\"\n"
		+ "".join (f"echo DOUBLE\nsv_botdouble 2 {n}\n" + "w20\n" * int (5 / frame / 20) for n in range (12)))


def check_double_jumps (output, game, skill):
	tried = output.split ("DOUBLE\n")[1:]
	if "FINISHED" not in output or len (tried) != 12:
		return "didn't try every jump"
	landed, missed, refused, none = (sum (how in one for one in tried) for how in
		("double jump landed:", "double jump missed:", "double jump refused:", "has no double jump"))
	if game != 2:
		return None if none == 12 else f"{12 - none} for a player of another game"
	if skill < 2:
		return None if refused >= 9 and not landed + missed else f"a beginner landed {landed}, missed {missed} and refused {refused}"
	# now and then it's hurt or dead when its turn comes
	return None if landed >= 9 and missed <= 1 else f"landed {landed} and missed {missed} of 12"


def heavy_double_jumps ():
	"""Gravity goes up as each run-up starts, and back for the next"""
	return (double_jumps (2, 3, "q2:q2dm1", .0139).partition ("echo DOUBLE")[0]
		+ "".join (f"echo DOUBLE\nsv_botdouble 2 {n}\n" + wait (8) + "sv_gravity 1200\n" + "w20\n" * 10 + "sv_gravity 800\n" + wait (2) for n in range (12))
		+ "botstatus\n")


def check_heavy_double_jumps (output):
	tried = output.split ("DOUBLE\n")[1:]
	if "FINISHED" not in output or len (tried) != 12 or "sv_botdouble" in output:
		return "didn't try every jump"
	if not re.search (r"^ *2 .+? +Q2 ", tried[-1], re.M):
		return "no Quake II bot in play"
	jumped = sum ("double jump landed:" in one or "double jump missed:" in one for one in tried)
	return f"{jumped} of 12 made at a gravity they weren't reckoned for" if jumped else None


def taken_double_jump ():
	"""Two beginners sent to one place. They refuse the jump, and say so if asked to make it."""
	return (double_jumps (2, 1, "q2:q2dm1", .0139).partition ("echo DOUBLE")[0].replace ("botmatch 1", "botmatch 2")
		+ "echo DOUBLE\nsv_botdouble 3 0\nsv_botdouble 2 0\n" + "w20\n" * 10)


def check_taken_double_jump (output):
	tried = output.partition ("DOUBLE\n")[2]
	if "FINISHED" not in tried or "entity 2 doesn't fit there" not in tried or "Bot 2 double jump refused:" not in tried:
		return "didn't find the place taken"
	return "the bot that didn't fit was sent off all the same" if "Bot 1 double jump" in tried else None


HIDE = "sv_botplace 1 -1250 0 940;sv_botplace 2 850 0 960;wait;"		# farther than anyone sees
CUES = {
	"power shield": ("quake2", "quake2", "sv_bothit 1 1 50 guard"),
	"power shield under steady fire": ("quake2", "quake2", "sv_bothit 1 1 2 guard"),
	"powerup": ("quake3", "quake3", "sv_botgive 1 p 1"),
	"battle suit": ("quake3", "quake2", "sv_botgive 1 p 2"),
	"regeneration": ("quake3", "quake3", "sv_botgive 1 h 900;sv_botgive 1 p 5"),
	"reloading": ("quake2", "quake3", "sv_botgive 1 a;impulse 3|+attack"),
	"nothing on someone invisible": ("quake3", "quake3", "sv_botgive 1 p 4;sv_botgive 1 p 1;sv_botgive 1 p 2"),
	"nothing from a shield hit out of sight": ("quake2", "quake2", HIDE + "sv_bothit 1 1 2 guard;sv_bothit 1 1 1;wait;" + HIDE * 2),
	"nothing at skill 1": ("quake3", "quake3", "sv_botgive 1 p 1"),
	"nothing by Quake's bots": ("quake3", "quake", "sv_botgive 1 p 1"),
}

def cue (what):
	"""A bot face to face with a player in the open air of q3dm17, and what it makes of them"""
	mine, bot, do = CUES[what]
	ready, _, do = do.rpartition ("|")		# what takes a while is done before they meet
	apart = "sv_botplace 1 -850 0 940\nsv_botplace 2 850 0 960\nwait\n"		# while the bot joins, as in rocket
	face = "sv_botplace 1 -150 0 940\nsv_botplace 2 150 0 940\nwait\n"
	do = "\n".join (do.split (";")) + "\n"
	again = do if "steady" in what else ""
	return (f"developer 1\nskill {1 if '1' in what else 3}\ngameplay {mine}\nsv_botgameplay {bot}\nfraglimit 0\ntimelimit 0\nbotmatch 1 q3:q3dm17\n"
		+ wait (30) + (apart * 15 + "sv_bothit 1 1 1\n") * 40 + "host_maxfps 0\nhost_framerate 0.03\nr_norefresh 1\necho CUE\nsv_bothit 1 1 1\n"
		+ ("\n".join (ready.split (";")) + "\n" + apart * 50 if ready else "")
		+ "sv_botplace 1 -150 0 940 0\nsv_botplace 2 150 0 940 180\nwait\n" + face * 14
		+ do + face * 3 + "echo SOON\n" + (again + face) * (45 if what == "regeneration" else 17) + "echo HELD\n-attack\nstatus\nedict 1\nbotstatus\n" + wait (4))


def check_cue (output, what):
	test = output.partition ("CUE\n")[2]
	if "FINISHED" not in test or "sv_bot" in test:
		return "couldn't put them face to face"
	if not re.search (r"^   2 .* (fight|chase|retreat|recover\w*)  intercepts", test, re.M | re.I):
		return "the bot didn't see them"
	noticed = r"^Bot 1 noticed on entity 1 at (\S+): (.+)$"
	soon, _, test = test.partition ("HELD\n")[0].partition ("SOON\n")
	if re.search (noticed, soon, re.M):
		return "noticed sooner than it could react"
	seen = re.findall (noticed, test, re.M)
	found = {one for _, one in seen}
	# it flashes for the first tenth of each second, and they take 0.12 to react
	if early := [when for when, one in seen if "regeneration" in one and not .11 <= float (when) % 1 <= .27]:
		return f"noticed regeneration between flashes, at {early}"
	if what.startswith ("nothing"):
		return f"noticed {found}" if found else None
	return None if any (what.partition (" under")[0] in one for one in found) else f"noticed {found or 'nothing'}"


# (what the bot plays, at what skill, where the player is, whether the bot makes use of it)
SPOTS = {
	"Quake III bot catches a landing": ("quake3", 3, "flight", True),
	"Quake II bot catches a landing": ("quake2", 3, "flight", True),
	"Quake III bot pushes at a drop": ("quake3", 3, "edge", True),
	"Quake II bot pushes at a drop": ("quake2", 3, "edge", True),
	"no catches at skill 1": ("quake3", 1, "flight", False),
	"no pushes at skill 1": ("quake3", 1, "edge", False),
	"no catches by Quake's bot": ("quake", 3, "flight", False),
	"no pushes by Quake's bot": ("quake", 3, "edge", False),
	"no waiting with Quake III's BFG": ("quake3", 3, "flight", False),
	"no waiting with Quake II's BFG": ("quake2", 3, "flight", False),
	"no floor shots at a battle suit": ("quake3", 3, "flight", False),
}

def spot (what):
	"""A player thrown across q3dm17 by a jump pad, or stood at the edge of its long walk, a dozen times each,
	where a bot with a rocket launcher can see"""
	bot, skill, where, _ = SPOTS[what]
	text = (f"developer 1\nskill {skill}\ngameplay quake3\nsv_botgameplay {bot}\nfraglimit 0\ntimelimit 0\nbotmatch 1 q3:q3dm17\n" + wait (30)
		+ ("sv_botplace 1 -850 0 940\nsv_botplace 2 850 560 360\nwait\n" * 15 + "sv_bothit 1 1 1\n") * 40		# apart while the bot joins, as in rocket
		+ "host_maxfps 0\nhost_framerate 0.02\nr_norefresh 1\necho SPOT\n")
	arm = {"quake2": "sv_botgive 2 7\nsv_botgive 2 r 20\n", "quake3": "sv_botgive 2 5\nsv_botgive 2 r 20\n", "quake": ""}[bot]
	if "BFG" in what:
		arm = {"quake2": "sv_botgive 2 0\nsv_botgive 2 c 200\n", "quake3": "sv_botgive 2 9\n"}[bot]
	if "suit" in what:
		arm += "sv_botgive 1 p 2\n"
	for i in range (12):
		text += "sv_botgive 1 h 900\n" + arm + ("sv_botgive 2 h 100\n" if arm else "")
		if where == "flight":
			text += "sv_botplace 1 2420 320 300 180\n" + wait (40) + f"{(at := f'sv_botplace 2 {480 + 20 * (i % 3)} {960 - 20 * (i % 4)} 354')} -50\nwait\n" * 3 + (at + "\nwait\n") * 50
		else:
			text += f"sv_botplace 1 {704 + 5 * (i % 3)} 535 358 90\nsv_botplace 2 {680 - 4 * (i % 3)} {190 + 20 * (i % 4)} 358 90\nwait\n" * 12
		text += wait (60 if where == "flight" else 95) + ("gameplay_info\n" if "BFG" in what else "")
	return text + "echo LEFT\nbotstatus\n"


def check_spot (output, what):
	test, _, status = output.partition ("SPOT\n")[2].partition ("LEFT\n")
	if "FINISHED" not in status or not re.search (r"^ *2 \S+ +Q\d ", status, re.M):
		return "they weren't both there to the end"
	found = re.findall (r"^Bot 2 with gun \d+ catches the landing of entity 1" if SPOTS[what][2] == "flight" else r"^Bot 2 .* entity 1, to push it over the drop$", test, re.M)
	if "BFG" in what and len (re.findall (r"^\S+: BFG", test, re.M)) < 6:
		return "it seldom had the BFG in hand"
	if "BFG" in what:		# it can also walk over the map's rocket launcher, and wait with that
		gun = {"quake2": 10, "quake3": 9}[SPOTS[what][0]]
		found = re.findall (rf"^Bot 2 with gun {gun} catches the landing", test, re.M)
	if "suit" in what:
		_, noticed, test = test.partition ("battle suit\n")		# it can't know before
		if not noticed:
			return "it never noticed the suit"
		found = re.findall (r"^Bot 2 with gun \d+ catches the landing of entity 1", test, re.M)
	if not SPOTS[what][3]:
		return f"{len (found)} of them" if found else None
	return None if found else "not once in a dozen"


# By the armor on q2dm8, with guns enough not to want another: (who plays what at what skill, and whether they hold)
HOLDS = {
	"holds the way in till it's back": ("quake2", 3, True),
	"doesn't at skill 1": ("quake2", 1, False),
	"doesn't as Quake's bot": ("quake", 3, False),
}

def hold (what):
	"""A bot alone takes the armor and has the 20 seconds till it's back to itself. Three matches, as it may
	have been off elsewhere first, or round there so often that it moves on."""
	bot, skill, _ = HOLDS[what]
	return f"developer 1\nskill {skill}\ngameplay quake\nsv_botgameplay {bot}\nfraglimit 0\ntimelimit 0\nr_norefresh 1\n" + (
		"host_framerate 0\nhost_maxfps 72\nbotmatch 1 q2:q2dm8 spectate\n" + wait (1500) + "host_maxfps 0\nhost_framerate 0.02\necho HOLD\n"
		+ ("sv_botgive 2 a\n" if bot == "quake2" else "") + "sv_botplace 2 296 1240 -216\n" + wait (1250) + "echo HELD\n") * 3


def check_hold (output, what):
	tries = re.findall (r"^HOLD\n(.*?)^HELD$", output, re.M | re.S)
	if len (tries) != 3 or "sv_bot" in "".join (tries):
		return "couldn't put it there"
	if not HOLDS[what][2]:
		return "it held a way in" if re.search (r"^Bot \d+ holds ", output, re.M) else None
	took = r"^\S+ took item_armor_combat, .*?"
	if any (re.search (took + r"^Bot 2 holds [1-6] ways in for item_armor2 from .*?" + took, one, re.M | re.S) for one in tries):
		return None
	return f"it took the armor {len (re.findall (took, output, re.M))} times and never held the way in and was there as it came back"


def rounds (bot):
	"""Three minutes of a full match on a map with several big items"""
	return fight ("q3:q3dm7", "quake", bot, skill=3)


def check_rounds (output, bot):
	if "FINISHED" not in output:
		return "the commands didn't all run"
	went = re.findall (r"^Bot \d+ goes round (\S+), then (\S+)$", output, re.M)
	if bot != "quake3":
		return f"{len (went)} rounds" if went else None
	return None if len (went) >= 3 and all (one and then for one, then in went) else f"only {len (went)} rounds"


OWN = (
	("q2:q2dm5", "quake2", TITLES[1], "times", ("item_pack", "item_health_small", "item_armor_shard")),		# worth too little to set out for
)

def check_own (output, level, mine, order, does, kinds):
	"""Things that only one game has, and only its players can take"""
	problem = problem_of (output, level, mine, order, far=False)
	# not whether they took them: they also walk over things by chance
	known = set (re.findall (rf"^Bot \d+ {does} (\S+)$", output, re.M))
	return problem or (None if known & set (kinds) else f"no bot {does} {' or '.join (kinds)}")


# What only Quake III has on q3dm11, which aren't there in another's game, and places near each
PRIZES = {
	"holdable_medkit": ("224 -128 136", "384 32 136", "160 -128 136"),
	"item_haste": ("-2176 -2208 72", "-2496 -2208 72", "-2336 -2048 72"),
}

def prizes ():
	"""A bot alone, with every gun, is put near each time after time: haste only comes up a while into a match"""
	text = ("developer 1\nskill 3\ngameplay quake3\nsv_botgameplay quake3\nfraglimit 0\ntimelimit 0\nbotmatch 1 q3:q3dm11 spectate\n" + wait (1500)
		+ "host_maxfps 0\nhost_framerate 0.02\nr_norefresh 1\necho PRIZES\n")
	for i in range (12):
		for places in PRIZES.values ():
			text += f"sv_botgive 2 a\nsv_botplace 2 {places[i % len (places)]}\n" + wait (300)
	return text


def check_prizes (output):
	test = output.partition ("PRIZES\n")[2]
	if "FINISHED" not in test or "sv_bot" in test:
		return "couldn't put it there"
	for name in PRIZES:
		# on its own before the test too, as it can't want what it has
		if not re.search (rf"^Bot 2 sets out for {name}$.*?^\S+ took {name}, ", output, re.M | re.S):
			return f"it didn't go and get {name}"
	return None


def proof ():
	"""The checks themselves, on matches that went wrong"""
	def look (level, names, arrived=3, kills=1):
		return (f"LOOK x\nPlaying Quake's gameplay\n" + "".join (f"{n} plays {TITLES[i % 3]}\n" for i, n in enumerate (names))
			+ f"{level}: 6 bots, 6 in play\n" + "".join (f"  {i+2} {n} Q{i % 3 + 1}   1 frags 100 health  {kills}/1  "
				f"arrived {arrived if i < 3 else 3}, stuck 0\n" for i, n in enumerate (names)))
	six = [f"Bot{i}" for i in range (6)]
	took = "".join (f"{n} took weapon_railgun, a weapon_nailgun\n" for n in six)
	fine = took + "Bot1 was railed by Bot2\n" + look ("dm4", six) + "FINISHED"
	same = "SAME\n" + "".join (f"  {i+2} Bot{i} Q1 \n" for i in range (6))
	good = "".join (look (level, six) for level in TOUR) + same
	assert problem_of (fine, "dm4", "Quake's", TITLES) is None and check_tour (good) is None
	assert problem_of (fine.replace ("Bot0", "Lord Vader"), "dm4", "Quake's", None) is None
	assert problem_of (fine.replace ("Q1", "Q2"), "dm4", "Quake's", None)
	assert problem_of (fine.replace ("Bot1 was railed by Bot2", "Bot1 cratered"), "dm4", "Quake's", TITLES)
	assert problem_of (took + "Bot1 was railed by Bot2\n" + look ("dm4", six, arrived=0) + "FINISHED", "dm4", "Quake's", TITLES)
	assert problem_of ("Bot scout walked as game 0, not 3: discarded\n" + fine, "dm4", "Quake's", TITLES)
	assert check_tour (look ("dm4", six) * 4 + same)
	assert check_tour ("".join (look (level, six if i < 2 else six[::-1]) for i, level in enumerate (TOUR)) + same)


def main ():
	parser = argparse.ArgumentParser (description=__doc__)
	parser.add_argument ("--data", type=Path, required=True, help="Quake installation, with id1/pak0.pak")
	parser.add_argument ("--quake2", type=Path, required=True, help="Quake II installation, with baseq2/pak0.pak")
	parser.add_argument ("--quake3", type=Path, required=True, help="Quake III Arena installation, with baseq3/pak0.pk3")
	parser.add_argument ("--build-dir", type=Path, default=smoke.HERE / "build")
	parser.add_argument ("--timeout", type=float, default=240)
	parser.add_argument ("--jobs", type=int, default=4, help="how many to run at once")
	parser.add_argument ("--only", default="", help="those whose name has this in it")
	parser.add_argument ("--log", type=Path, help="a folder to keep each one's output in")
	args = parser.parse_args ()
	proof ()
	packs = smoke.content (args.data.resolve ())
	if not packs:
		parser.error ("no id1/pak0.pak there")
	exe = args.build_dir.resolve () / ("glquake" + (".exe" if smoke.WINDOWS else ""))
	games = [(f"{bots} bots on {level}, playing {mine}", fight (level, mine, bots, drawn=level in ("dm6", "q3:q3dm7")),
			# in the open of q3dm17 bots of any one game fight far more than they arrive
			lambda output, title=title, order=order, level=level: problem_of (output, level, title, order, far=level not in ("q3:q3dm17", "q3:q3dm11")))
		for level, mine, title, bots, order in (
			("dm4", "quake", TITLES[0], "mixed", None),
			("dm6", "quake3", TITLES[2], "mixed", None),
			("q2:q2dm1", "quake2", TITLES[1], "mixed", None),
			("q2:q2dm1", "quake", TITLES[0], "mixed", None),
			("q3:q3dm17", "quake", TITLES[0], "mixed", None),
			("q3:q3dm7", "quake3", TITLES[2], "mixed", None),
			("q3:q3dm11", "quake3", TITLES[2], "same", TITLES[2:]),
			("dm4", "quake2", TITLES[1], "quake3", TITLES[2:]),
			("dm4", "quake", TITLES[0], "same quake3", (TITLES[0], TITLES[2])))]
	games += [("maps of each game in one match", tour (), check_tour), ("hits between games", hits (), check_hits)]
	for mine, bot, weapon in (("quake2", "quake3", "q3:mg"), ("quake3", "quake", "q1:shotgun"),
			("quake3", "quake2", "q2:blaster"), ("quake", "quake3", None)):
		games.append ((f"weapon drops {weapon or 'default'}", weapon_drop (mine, bot, weapon),
			lambda output, weapon=weapon: check_weapon_drop (output, weapon)))
	games += [("weapon drops bot railgun", bot_weapon_drop (), check_bot_weapon_drop)]
	games += [("armed spectator weapons", camera_weapons (), check_camera_weapons)]
	games += [("first person spectator in a full mixed match", spectate (), check_spectate)]
	games += [(f"what only {title} players have, on {level}", fight (level, mine, "same"),
			lambda output, level=level, title=title, does=does, kinds=kinds: check_own (output, level, title, (title,), does, kinds))
		for level, mine, title, does, kinds in OWN]
	games += [("what only Quake III's players have, on q3:q3dm11", prizes (), check_prizes)]
	games += [(f"item control: a bot {what}", hold (what), lambda output, what=what: check_hold (output, what)) for what in HOLDS]
	games += [(f"item control: {'rounds' if bot == 'quake3' else 'no rounds'} by {bot} bots", rounds (bot), lambda output, bot=bot: check_rounds (output, bot))
		for bot in ("quake3", "quake2", "quake")]
	games += [("Quake III retreat on the q2dm1 shelf", shelf (), check_shelf)]
	games += [(f"Q{game} rocket jumps on q2dm1", rocket_jumps (game), check_rocket_jumps) for game in LEDGES]
	games += [(f"Q{game} strafe jumps on {level.split (':')[-1]} at {1 / frame:.0f} frames a second", strafe_jumps (game, level, frame),
			lambda output, game=game: check_strafe_jumps (output, game))
		for game, level, frame in ((3, "q3:q3dm6", .0139), (3, "dm3", .0333), (3, "q2:q2dm1", .008), (2, "q2:q2dm1", .0139))]
	games += [(f"Q{game} skill {skill} double jumps on {level.split (':')[-1]} at {1 / frame:.0f} frames a second", double_jumps (game, skill, level, frame),
			lambda output, game=game, skill=skill: check_double_jumps (output, game, skill))
		for game, skill, level, frame in ((2, 3, "q2:q2dm1", .0139), (2, 3, "q2:q2dm6", .0333), (2, 2, "q2:q2dm1", .008),
			(2, 1, "q2:q2dm1", .0139), (1, 3, "q2:q2dm1", .0139), (3, 3, "q2:q2dm1", .0139))]
	games += [(f"opponent cues: {what}", cue (what), lambda output, what=what: check_cue (output, what)) for what in CUES]
	games += [(f"position: {what}", spot (what), lambda output, what=what: check_spot (output, what)) for what in SPOTS]
	games += [("double jumps as gravity changes", heavy_double_jumps (), check_heavy_double_jumps),
		("double jump from a place that's taken", taken_double_jump (), check_taken_double_jump)]
	games += [(f"Q{game} rocket after {'death' if dies else 'switch'}", rocket (game, dies),
			lambda output, game=game, dies=dies: check_rocket (output, game, dies))
		for game in (1, 2, 3) for dies in (False, True)]
	# these are followed till they've printed the last of it
	rotations = [("Mash Up through each game's maps", MASH_UP, check_mash_up, began (5)),
		("Mash Up at 30 seconds a round", HALF_MINUTE, check_half_minute, began (4)),
		("Random to a frag limit, played", FIRST_TO, check_first_to, began (3)),
		("Random with no bots", ALONE, check_alone, began (3)),
		("a level's own next without a rotation", NORMAL, lambda output: check_leads (output, ["dm4", "dm5"]), r"(?:SpawnServer: .*){2}"),
		("training goes its own way in a rotation", TRAINING, lambda output: check_leads (output, ["dm3", "dm4"]), r"(?:SpawnServer: .*){2}"),
		("levels typed in a rotation", TYPED, check_typed, None),
		("a rotation whose maps go before the round ends", (r"^Random round 1: ", ("q2dm1", "q2dm2")), check_exhausted, "vanish"),
		("a rotation whose maps go once the next is chosen", (r"^Random round 1 on .* Next: q2:q2dm2", ("q2dm1", "q2dm2")), check_exhausted, "vanish"),
		("a rotation whose maps go as it comes from another game", (r"^Random round 2 on dm4 .* Next: q2:q2dm2", ("q2dm1", "q2dm2"), wait (30) + "changelevel dm4\n"),
			check_exhausted, "vanish"),
		("another match after a rotation whose maps go", (r"^Random round 1: ", ("q2dm1", "q2dm2"), AGAIN), check_again, "vanish"),
		("a rotation whose next map goes once it's chosen", (r"^Random round 1 on .* Next: q2:q2dm2", ("q2dm2",)), check_one_left, "vanish")]
	games = rotations + [(*game, "") for game in games]
	games = [game for game in games if args.only in game[0]]

	def play (game):
		name, commands, check, until = game
		if until == "vanish":
			return vanish (exe, args, packs["id1"], *commands)
		if until == "":
			# Someone held in place teaches a bot that a machine gun never misses. Whether it waits with a BFG
			# is what's asked here, so it chooses guns without that.
			return player.run (exe, args, packs["id1"], commands, {}, (), ["-QuakeBotFightTrial=b"] if "BFG" in name else ())
		return quake3_smoke.run (exe, args, packs["id1"], commands, lambda output, _: None, until)

	failed = False
	with concurrent.futures.ThreadPoolExecutor (args.jobs) as pool:
		played = pool.map (play, games)
		for (name, _, check, _), (problem, output) in zip (games, played):
			problem = problem or check (output)
			if args.log:
				(args.log / (re.sub (r"\W+", "_", name) + ".log")).write_text (output, encoding="latin-1", errors="replace")
			print (f"{'FAIL' if problem else 'PASS'} {name}" + (f": {problem}" if problem else ""), flush=True)
			if problem:
				print (output[-2500:])
				failed = True
	raise SystemExit (failed)


if __name__ == "__main__":
	main ()
