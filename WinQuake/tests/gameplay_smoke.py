#!/usr/bin/env python3
# Copyright (C) 2026 the upQuake developers
#
# This program is free software; you can redistribute it and/or modify it
# under the terms of the GNU General Public License as published by the Free
# Software Foundation; either version 2 of the License, or (at your option)
# any later version.  It is distributed WITHOUT ANY WARRANTY; see LICENSE.

"""Check in glquake that each choice of gameplay plays on Quake and Quake II
maps, alone and with bots. Needs both games' installations."""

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


def alone ():
	text = "deathmatch 0\nmap q2:q2dm1\n" + wait (40) + "echo Q2MAP\ngameplay_info\nsave refused\ngive a\n"
	for weapon in (9, 7, 3, 8, 4, 5, 6, 2, 14, 1):
		text += f"impulse {weapon}\n" + wait (30) + "+attack\n+jump\n" + wait (20) + "-attack\n-jump\n"
	text += wait (30) + "kill\n" + wait (30) + "map start\n" + wait (40) + "echo Q1MAP\ngameplay_info\nsave kept\n" + wait (5)
	text += "gameplay quake\nmap q2:q2dm1\n" + wait (40) + "echo CHOSEN\ngameplay_info\nsave classic\n"
	text += "gameplay authentic\nload classic\n" + wait (40) + "echo RESTORED\nstatus\ngameplay_info\n"
	text += "map q2:q2dm1\n" + wait (40) + "echo AUTOMATIC\ngameplay_info\n"
	return text


def with_bots (gameplay):
	return f"gameplay {gameplay}\nfraglimit 0\ntimelimit 0\nhost_framerate 0.03\nbotmatch 5 q2:q2dm1\n" + wait (60) + \
		"+left\n+forward\n+attack\n" + wait (1500) + "echo MATCH\ngameplay_info\n"


def run (exe, args, packs, commands):
	with tempfile.TemporaryDirectory (prefix="upquake-gameplay-") as temp:
		base = Path (temp)
		folder = base / "id1"
		smoke.stage (folder, packs)
		env = dict (os.environ, SDL_AUDIODRIVER="dummy")
		if not (smoke.WINDOWS or smoke.MACOS):
			env["SDL_VIDEODRIVER"] = smoke.RENDERERS["glquake"]
		command = [str (exe), "-basedir", temp, "-quake2dir", str (args.quake2.resolve ()), "-userdir", str (base / "user"),
			"-noudp", "-nojoy", "-window", "-novsync", "-width", "480", "-height", "270", "+exec", "smoke.cfg"]
		commands = "debugmode 0\nhost_maxfps 72\n" + commands + "echo FINISHED\ntoggleconsole\nquit\n"
		return smoke.run_script (command, base, folder, env, commands, args.timeout)


def check_alone (output):
	at = [output.find (mark) for mark in ("Q2MAP", "Q1MAP", "CHOSEN", "RESTORED", "AUTOMATIC", "FINISHED")]
	if -1 in at:
		return "the commands didn't all run"
	quake2, quake, chosen, restored, automatic = (output[a:b] for a, b in zip (at, at[1:]))
	if "Playing Quake II's gameplay" not in quake2:
		return "a Quake II map didn't play as Quake II"
	if "Can't save with Quake II's gameplay" not in quake2:
		return "a save Quake II's gameplay can't have wasn't refused"
	if "Out of item" in quake2:
		return "a weapon given wasn't there"
	if "Playing Quake's gameplay" not in quake or "Can't save" in quake:
		return "a Quake map didn't play as Quake"
	if "Loading game from" not in chosen or "map:     q2:q2dm1" not in restored or "Playing Quake's gameplay" not in restored:
		return "the saved Quake rules on The Edge weren't restored"
	if "Playing Quake II's gameplay" not in automatic:
		return "a saved game overrode the next map's gameplay"
	if "Playing Quake's gameplay" not in chosen:
		return '"gameplay quake" wasn\'t kept to'
	return None


def check_bots (says):
	def check (output):
		if "MATCH" not in output or "FINISHED" not in output:
			return "the commands didn't all run"
		if "Native bots failed" in output or "Native bots stopped" in output:
			return "the bots gave up"
		if f"Playing {says} gameplay" not in output:
			return f"it wasn't {says} gameplay"
		if not re.search (r"^\w+ (was|ate|chewed|rides|accepts|eats|is|tried|blew|becomes|cratered|sank)\b", output, re.M):
			return "nobody hurt anybody"
		return None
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
	exe = args.build_dir.resolve () / ("glquake" + (".exe" if smoke.WINDOWS else ""))
	failed = False
	games = (("alone", alone (), check_alone),
		("bots, each map as its own game", with_bots ("authentic"), check_bots ("Quake II's")),
		("bots, Quake everywhere", with_bots ("quake"), check_bots ("Quake's")))
	with concurrent.futures.ThreadPoolExecutor () as pool:		# they mostly wait
		played = list (pool.map (lambda game: run (exe, args, packs["id1"], game[1]), games))
	for (name, _, check), (problem, output) in zip (games, played):
		problem = problem or check (output)
		print (f"{'FAIL' if problem else 'PASS'} {name}" + (f": {problem}" if problem else ""))
		if problem:
			print (output[-6000:])
			failed = True
	raise SystemExit (failed)


if __name__ == "__main__":
	main ()
