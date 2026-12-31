#!/usr/bin/env python3
# Copyright (C) 2026 the upQuake developers
# Modified 2026-12-20 to test water quality persistence.
# Modified 2026-12-31 to test the enhanced video shortcut.
#
# This program is free software; you can redistribute it and/or modify it
# under the terms of the GNU General Public License as published by the Free
# Software Foundation; either version 2 of the License, or (at your option)
# any later version.  It is distributed WITHOUT ANY WARRANTY; see LICENSE.

"""Check save, reload, and configuration persistence in both engines."""

import argparse
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

HERE = Path (__file__).resolve ().parent
WINDOWS = sys.platform.startswith (("win", "msys", "cygwin"))
MACOS = sys.platform == "darwin"
RENDERERS = {"quake": "dummy", "glquake": "offscreen"}
MAPS = {"id1": "e1m1", "hipnotic": "hip1m1", "rogue": "r1m1"}
SAVE = "smoke.sav"
FINISHED = "smoke finished"
RESET = "smoke reset defaults"
CLEAR_ALL = "smoke clear all bindings"
CLEARED_BINDINGS = ("z", "w", "y", "JOY1", "MWHEELUP", "MWHEELDOWN", "p")
CUSTOM_BINDINGS = {"x": "impulse 7"}
RESTORED_BINDINGS = {"w": "+forward", "y": "toggleenhanced", "JOY1": "+jump", "MWHEELUP": "impulse 10",
	"MWHEELDOWN": "impulse 12", "p": "botpaths"}
# Settings controlled by graphics presets and independent overrides.
GRAPHICS_SETTINGS = {"r_waterquality": "3", "r_shadowlights": "4", "r_livelights": "0", "r_particlescale": "0.6", "r_lamphue": "0.8"}


def pack_files (folder):
	return sorted (p for p in folder.iterdir () if p.is_file () and re.fullmatch (r"pak\d+\.pak", p.name.lower ()))


def content (root):
	folders = {p.name.lower (): p for p in root.iterdir () if p.is_dir ()}
	packs = {}
	for name in MAPS:
		if name in folders:
			files = pack_files (folders[name])
			if any (p.name.lower () == "pak0.pak" for p in files):
				packs[name] = files
	return packs if "id1" in packs else {}


def stage (folder, packs):
	folder.mkdir ()
	for source in packs:
		target = folder / source.name
		try:
			target.symlink_to (source)
		except OSError:
			shutil.copyfile (source, target)


def run_script (command, base, folder, env, commands, timeout):
	(folder / "smoke.cfg").write_text (commands, encoding="ascii")
	try:
		result = subprocess.run (command, cwd=base, env=env, stdin=subprocess.DEVNULL,
			stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=timeout)
	except subprocess.TimeoutExpired as exc:
		return f"timed out after {timeout:g} seconds", (exc.stdout or b"").decode ("utf-8", errors="replace")
	output = result.stdout.decode ("utf-8", errors="replace")
	return (f"exit status {result.returncode}" if result.returncode else None), output


def contents (folder):
	"""Every file of an installation but the script and the user's folder, with its size and time"""
	return {p: (p.stat ().st_size, p.stat ().st_mtime_ns) for p in folder.rglob ("*")
		if p.is_file () and p.name != "smoke.cfg" and "user" not in p.relative_to (folder).parts}


def run (exe, driver, packs, game, level, nested, timeout, gameplay_only):
	with tempfile.TemporaryDirectory (prefix="upquake-smoke-") as temp:
		base = Path (temp)
		install = base / "rerelease" if nested else base
		install.mkdir (exist_ok=True)
		stage (install / "id1", packs["id1"])
		if game != "id1":
			stage (install / game, packs[game])

		# Let the macOS package check proceed as soon as the local client joins.
		# Rendering extra frames is costly on Apple's software OpenGL driver.
		wait = "wait signon 30\n" if MACOS and gameplay_only else "wait\n" * 30
		graphics = GRAPHICS_SETTINGS if driver == RENDERERS["glquake"] else {}
		changes = "".join (f"unbind {key}\n" for key in CLEARED_BINDINGS)
		changes += "".join (f'bind {key} "{value}"\n' for key, value in CUSTOM_BINDINGS.items ())
		changes += "".join (f"{name} {value}\n" for name, value in graphics.items ())
		# A console map after local bots must spawn campaign entities
		# and allow saves. Exercise the shared server path once.
		bots = game == "id1" and level == "e1m1" and driver == "dummy" and not gameplay_only
		match = f"sv_botmemory 0\nbotmatch 1 {level}\n{wait}status\necho leaving bots\n" if bots else ""
		commands = (f"developer 1\nhost_maxfps 72\n{match}map {level}\n{wait}status\n"
			f"save {SAVE}\ndisconnect\nload {SAVE}\n{wait}status\n"
			f"{changes}echo {FINISHED}\ntoggleconsole\nquit\n")
		folder = install / game
		user = base / "user"
		before_run = contents (install)
		command = [str (exe), "-basedir", temp, "-userdir", str (user), "-noudp", "-nojoy", "-window", "-novsync",
			"-width", "480", "-height", "270"]
		if game != "id1":
			command.append ("-" + game)
		command += ["+exec", "smoke.cfg"]
		env = dict (os.environ, SDL_AUDIODRIVER="dummy")
		if not (WINDOWS or MACOS):
			env["SDL_VIDEODRIVER"] = driver
		problem, output = run_script (command, base, folder, env, commands, timeout)
		if problem:
			return problem, output
		before, load, after = output.partition ("Loading game from ")
		if bots:
			match_log, marker, before = before.partition ("leaving bots")
			if not marker or "Native deathmatch on " not in match_log or "CL_SignonReply: 4" not in match_log:
				return "bot match did not start", output
			if "players: 1 active (1 max)" not in before:
				return "map after bots kept multiplayer slots", output
		map_status = f"map:     {level}"
		saves = list (user.glob (f"quake*/{game}/{SAVE}"))
		if map_status not in before or "CL_SignonReply: 4" not in before:
			return f"client did not join {level}", output
		if len (saves) != 1 or saves[0].stat ().st_size == 0:
			return f"did not write {SAVE}", output
		if contents (install) != before_run:
			return "wrote in the game's own folder", output
		if bots:
			entities = saves[0].read_bytes ().split (b"}")
			if not any (b'"classname" "func_button"' in ent and b'"spawnflags" "2048.' in ent for ent in entities):
				return "map after bots omitted the campaign buttons", output
		if not load or map_status not in after or "CL_SignonReply: 4" not in after:
			return f"client did not rejoin {level} after loading {SAVE}", output
		if FINISHED not in after:
			return "did not reach the end of the smoke script", output
		if gameplay_only:
			return None, output

		# +exec runs inside quake.rc. Apply the final startup defaults before the probes.
		bindings = {**dict.fromkeys (CLEARED_BINDINGS, ""), **CUSTOM_BINDINGS, "JOY2": "+movedown"}
		queries = "".join (f"bind {key}\n" for key in bindings)
		queries += "".join (f"{name}\n" for name in graphics)
		after_reset = "".join (f"bind {key}\n" for key in RESTORED_BINDINGS)
		toggle = "r_enhanced 1\ntoggleenhanced\nr_enhanced\ntoggleenhanced\nr_enhanced\n"
		commands = (f"defaultkeys\n{queries}echo {RESET}\nexec default.cfg\ndefaultkeys reset\n{toggle}"
			f"{after_reset}echo {CLEAR_ALL}\nunbindall\ndefaultkeys\n{after_reset}"
			f"echo {FINISHED}\ndisconnect\ntoggleconsole\nquit\n")
		problem, output = run_script (command, base, folder, env, commands, timeout)
		if problem:
			return f"restart {problem}", output
		before, reset, after = output.partition (RESET)
		after, clear_all, cleared = after.partition (CLEAR_ALL)
		if not reset or not clear_all or FINISHED not in cleared:
			return "did not reach the end of the restart script", output
		persisted = before.splitlines ()
		restored = after.splitlines ()
		modes = re.findall (r'^"r_enhanced" is "([\d.]+)"', after, re.MULTILINE)
		if list (map (float, modes)) != [0, 1]:
			return "enhanced video did not toggle off and back on", output
		for key, value in bindings.items ():
			if f'"{key}" = "{value}"' not in persisted:
				return f"binding {key} did not persist after restart", output
		for name, value in graphics.items ():
			if f'"{name}" is "{value}"' not in persisted:
				return f"graphics setting {name} did not persist after restart", output
		for key, value in RESTORED_BINDINGS.items ():
			if f'"{key}" = "{value}"' not in restored:
				return f"reset did not restore the default binding for {key}", output
			if f'"{key}" = ""' not in cleared.splitlines ():
				return f"startup defaults restored {key} after unbindall", output

		# A saved config from before the shortcut gets Y without reviving older defaults.
		if game == "id1" and driver == "dummy":
			saves[0].with_name ("config.cfg").write_text ("// upQuake key bindings v1\nunbindall\n", encoding="ascii")
			commands = f"defaultkeys\n{after_reset}echo {FINISHED}\ntoggleconsole\nquit\n"
			problem, output = run_script (command, base, folder, env, commands, timeout)
			if problem or FINISHED not in output:
				return problem or "did not finish loading the older config", output
			for key in RESTORED_BINDINGS:
				value = "toggleenhanced" if key == "y" else ""
				if f'"{key}" = "{value}"' not in output.splitlines ():
					return f"unexpected binding for {key} with the older config", output
		return None, output


def main ():
	ap = argparse.ArgumentParser (description=__doc__)
	ap.add_argument ("--data", required=True, type=Path, help="Quake folder containing id1 or rerelease/id1")
	ap.add_argument ("--build-dir", type=Path, default=HERE / ("build/win" if WINDOWS else "build"),
		help="directory containing quake and glquake")
	ap.add_argument ("--base-map", default=MAPS["id1"], help="map to test with base game data (default: e1m1)")
	ap.add_argument ("--gameplay-only", action="store_true", help="check map load and save/reload without restarting to probe settings")
	ap.add_argument ("--timeout", type=float, default=90, help="maximum time in seconds for each game")
	args = ap.parse_args ()
	data = args.data.resolve ()
	if not data.is_dir ():
		ap.error (f"no Quake folder at {data}")
	if not 0 < args.timeout < float ("inf"):
		ap.error ("--timeout must be a positive number of seconds")
	if not re.fullmatch (r"[a-zA-Z0-9_]+", args.base_map):
		ap.error ("--base-map must be a map name with letters, digits, or underscores")

	roots = [(data, False)]
	roots += [(p, True) for p in data.iterdir () if p.name.lower () == "rerelease" and p.is_dir ()]
	datasets = [(root.name, content (root), nested) for root, nested in roots]
	if not any (packs for _, packs, _ in datasets):
		ap.error (f"no id1/pak0.pak under {data} or its rerelease directory")

	executables = {name: args.build_dir.resolve () / (name + (".exe" if WINDOWS else "")) for name in RENDERERS}
	for exe in executables.values ():
		if not exe.is_file ():
			ap.error (f"no executable at {exe}")

	failures = 0
	for label, packs, nested in datasets:
		for game in packs:
			level = args.base_map if game == "id1" else MAPS[game]
			for name, driver in RENDERERS.items ():
				case = f"{name} {label}/{game} ({level})"
				try:
					problem, log = run (executables[name], driver, packs, game, level, nested, args.timeout, args.gameplay_only)
				except OSError as exc:
					problem, log = str (exc), ""
				if problem:
					failures += 1
					print (f"FAIL {case} - {problem}", flush=True)
					for line in log.splitlines ()[-25:]:
						print ("  " + line)
				else:
					print (f"PASS {case}", flush=True)
	return 1 if failures else 0


if __name__ == "__main__":
	sys.exit (main ())
