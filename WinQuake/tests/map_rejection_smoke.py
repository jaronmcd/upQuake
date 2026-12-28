#!/usr/bin/env python3
# Copyright (C) 2026 the upQuake developers
#
# This program is free software; you can redistribute it and/or modify it
# under the terms of the GNU General Public License as published by the Free
# Software Foundation; either version 2 of the License, or (at your option)
# any later version.  It is distributed WITHOUT ANY WARRANTY; see LICENSE.

"""Check in both engines that a map that can't be played leaves the game running."""

import argparse
import os
from pathlib import Path
import re
import struct
import sys
import tempfile

sys.path.insert (0, str (Path (__file__).resolve ().parent.parent))
import smoke

ENTITIES = b'{ "classname" "worldspawn" }\0'
WAIT = "wait\n" * 10


def make_map (start, sections):
	header = len (start) + sections * 8
	table = struct.pack ("<ii", header, len (ENTITIES)) + bytes (8 * (sections - 1))
	return start + table + ENTITIES


MAPS = {
	"fakeq2": (make_map (b"IBSP" + struct.pack ("<i", 38), 19), "Quake II, unsupported"),
	"fakeq3": (make_map (b"IBSP" + struct.pack ("<i", 46), 17), "Quake III Arena, unsupported"),
	"cutq1": (make_map (struct.pack ("<i", 29), 15)[:-1], "Quake, malformed"),
	# whole headers and entity text, but no geometry to load
	"nogeo29": (make_map (struct.pack ("<i", 29), 15), "Quake, malformed"),
	"nogeobsp2": (make_map (b"BSP2", 15), "Quake BSP2, malformed"),
	"nogeo2psb": (make_map (b"2PSB", 15), "Quake 2PSB, malformed"),
	"cutq2": (make_map (b"IBSP" + struct.pack ("<i", 38), 19)[:-1], "Quake II, malformed"),
	"oldq1": (make_map (struct.pack ("<i", 28), 15), "unknown, unrecognized"),
	"empty": (b"", "unknown, malformed"),
	"nosuch": (None, "unknown, missing"),
}


def save_naming (level):
	lines = ["5", "a_save"] + ["0.0"] * 16 + ["3.0", level, "10.0"]
	return "\n".join (lines) + "\n"


def run (exe, driver, packs, timeout):
	with tempfile.TemporaryDirectory (prefix="upquake-reject-") as temp:
		base = Path (temp)
		folder = base / "id1"
		smoke.stage (folder, packs)
		(folder / "maps").mkdir ()
		commands = "developer 1\nskill 1\nmap e1m1\n" + "wait\n" * 30
		for name, (data, _) in MAPS.items ():
			if data is not None:
				(folder / "maps" / f"{name}.bsp").write_bytes (data)
			(folder / f"{name}.sav").write_text (save_naming (name), encoding="ascii")
			commands += f"mapinfo {name}\n"
			for request in (f"map {name}", f"changelevel {name}", f"load {name}"):
				commands += f"echo TRY {request}\n{request}\n{WAIT}status\n"
		# what worked before still does, and skill wasn't taken from a refused save
		commands += "echo AFTER\nmapinfo e1m1\nskill\nrestart\n" + WAIT + "status\nchangelevel e1m2\n" + WAIT
		commands += "status\necho FINISHED\ntoggleconsole\nquit\n"
		env = dict (os.environ, SDL_AUDIODRIVER="dummy")
		if not (smoke.WINDOWS or smoke.MACOS):
			env["SDL_VIDEODRIVER"] = driver
		command = [str (exe), "-basedir", temp, "-userdir", str (base / "user"), "-noudp", "-nojoy", "-window", "-novsync",
			"-width", "480", "-height", "270", "+exec", "smoke.cfg"]
		problem, output = smoke.run_script (command, base, folder, env, commands, timeout)
	if problem:
		return problem, output
	for name, (_, says) in MAPS.items ():
		if f"{name}: {says}" not in output:
			return f"mapinfo {name} didn't say {says}", output
	running, marker, after = output.partition ("AFTER")
	tries = running.split ("TRY ")[1:]
	if not marker or len (tries) != 3 * len (MAPS):
		return "the commands didn't all run", output
	for attempt in tries:
		request = attempt.splitlines ()[0]
		if "map:     e1m1" not in attempt or "players: 1 active" not in attempt:
			return f"{request} ended the game", output
		if "CL_SignonReply" in attempt or "SpawnServer" in attempt:
			return f"{request} restarted the game", output
	if "e1m1: Quake, playable" not in after or not re.search (r'"skill" is "1(\.0+)?"', after):
		return "the game changed", output
	if "map:     e1m1" not in after or "map:     e1m2" not in after or "FINISHED" not in after:
		return "restart or changelevel stopped working", output
	return None, output


def main ():
	parser = argparse.ArgumentParser (description=__doc__)
	parser.add_argument ("--data", type=Path, required=True, help="Quake installation, with id1/pak0.pak")
	parser.add_argument ("--build-dir", type=Path, default=smoke.HERE / "build")
	parser.add_argument ("--timeout", type=float, default=60)
	args = parser.parse_args ()
	packs = smoke.content (args.data.resolve ())
	if not packs:
		parser.error ("no id1/pak0.pak there")
	failed = False
	for name, driver in smoke.RENDERERS.items ():
		exe = args.build_dir.resolve () / (name + (".exe" if smoke.WINDOWS else ""))
		problem, output = run (exe, driver, packs["id1"], args.timeout)
		print (f"{'FAIL' if problem else 'PASS'} {name}: {problem or 'refused maps left the game running'}")
		if problem:
			print (output[-6000:])
			failed = True
	raise SystemExit (failed)


if __name__ == "__main__":
	main ()
