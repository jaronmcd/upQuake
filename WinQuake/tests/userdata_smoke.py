#!/usr/bin/env python3
# Copyright (C) 2026 the upQuake developers
#
# This program is free software; you can redistribute it and/or modify it
# under the terms of the GNU General Public License as published by the Free
# Software Foundation; either version 2 of the License, or (at your option)
# any later version.  It is distributed WITHOUT ANY WARRANTY; see LICENSE.

"""Check in both engines that installations are only read, and that settings
and saves are kept apart for each game.

Needs a Quake installation. With --quake2, also asks for one of its maps from
within Quake. On Linux it starts Quake from the launcher too."""

import argparse
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import time

sys.path.insert (0, str (Path (__file__).resolve ().parent.parent))
import smoke

WAIT = "wait\n" * 20
# Presses keys in the launcher, which alone waits for events
SHIM = r"""
#include <SDL.h>
#include <stdlib.h>
#include <string.h>
int SDL_WaitEvent (SDL_Event *e)
{
	static const char *at;
	if (!at) at = getenv ("LAUNCHER_KEYS");
	memset (e, 0, sizeof(*e));
	if (!at || !*at) { e->type = SDL_QUIT; return 1; }
	if (*at == '\r' || *at == '\t' || *at == '\n')
	{ e->type = SDL_KEYDOWN; e->key.keysym.sym = *at == '\r' ? SDLK_RETURN : *at == '\t' ? SDLK_RIGHT : SDLK_END; }
	else { e->type = SDL_TEXTINPUT; e->text.text[0] = *at; }
	at++;
	return 1;
}
"""


class Failed (Exception):
	pass


def expect (condition, problem, log=""):
	if not condition:
		raise Failed (f"{problem}\n{log[-5000:]}")


def snapshot (root):
	return {p.relative_to (root): (p.lstat ().st_mode, p.lstat ().st_mtime_ns, None if p.is_dir () or p.is_symlink () else p.read_bytes ())
		for p in [root, *root.rglob ("*")]}


def protect (root, writable):
	for p in [root, *root.rglob ("*")]:
		if p.is_dir ():
			p.chmod (0o755 if writable else 0o555)


def check (exe, driver, packs, quake2, temp, timeout):
	install, user = temp / "install", temp / "user"
	install.mkdir ()
	for game in ("id1", "hipnotic"):
		if game in packs:
			smoke.stage (install / game, packs[game])
	id1 = install / "id1"
	(id1 / "config.cfg").write_text ('bind "F9" "echo old_binding"\nsensitivity "7"\n')
	(id1 / "console_history.txt").write_text ("echo remembered\n")
	(id1 / "unrelated.txt").write_text ("not a setting\n")
	(id1 / "bots/BotProfiles").mkdir (parents=True)
	(id1 / "bots/BotProfiles/Kept.json").write_text ("{}")
	(id1 / "autoexec.cfg").write_text ("echo ID1 STARTED\nbind F9\nsensitivity\n")
	if "hipnotic" in packs:
		(install / "hipnotic/autoexec.cfg").write_text ("echo HIPNOTIC STARTED\nbind F9\n")
	script = user / "quake/id1/run.cfg"
	(id1 / "run.cfg").write_text ("")
	env = dict (os.environ, SDL_AUDIODRIVER="dummy")
	if not (smoke.WINDOWS or smoke.MACOS):
		env["SDL_VIDEODRIVER"] = driver

	def play (commands, *switches, base=install, before=False, until=None, **more):
		nonlocal locked
		command = [str (exe), "-basedir", str (base), "-userdir", str (user), "-noudp", "-nojoy", "-window", "-novsync",
			"-width", "480", "-height", "270", *switches]
		if quake2:
			command += ["-quake2dir", str (quake2)]
		if commands is not None:
			# the user's own folder has to be empty for the import: that first script is in the installation
			(script if script.parent.is_dir () else id1 / "run.cfg").write_text (commands + "echo FINISHED\ntoggleconsole\nquit\n")
			command += ["+exec", "run.cfg"]
		if until:
			command = ["stdbuf", "-oL", *command]		# to be read as it's written
		if before:
			locked = snapshot (install)
		with (temp / "log").open ("w+b") as out:
			proc = subprocess.Popen (command, cwd=temp, env={**env, **more}, stdin=subprocess.DEVNULL, stdout=out, stderr=subprocess.STDOUT)
			end = time.monotonic () + timeout
			while proc.poll () is None:
				log = (temp / "log").read_bytes ().decode ("latin-1")
				if (until and until in log) or time.monotonic () > end:
					proc.kill ()
					proc.wait ()
					expect (until and until in log, f"timed out, waiting for {until or 'the end'}", log)
					return log
				time.sleep (0.05)
		log = (temp / "log").read_bytes ().decode ("latin-1")
		expect (proc.returncode == 0 and not until, f"exit status {proc.returncode}", log)
		return log

	protect (install, False)
	locked = None
	mine = user / "quake/id1"
	try:
		log = play (f"map e1m1\n{WAIT}save first\nscreenshot\n{WAIT}disconnect\nrecord mine e1m2\n{WAIT}stop\n"
			f"sv_botmemory 1\nbotmatch 1 dm4\n{WAIT}bind F10 mine\n", "-condebug", before=True)
		expect ('"F9" = "echo old_binding"' in log and re.search (r'"sensitivity" is "7', log), "the settings weren't imported", log)
		for name in ("config.cfg", "console_history.txt", "first.sav", "mine.dem", "qconsole.log", "bots/BotProfiles/Kept.json"):
			expect ((mine / name).is_file (), f"no {name} in {mine}", log)
		expect (list (mine.glob ("quake00.*")), "no screenshot", log)
		expect (not (mine / "unrelated.txt").exists (), "copied what isn't a setting")
		expect ("old_binding" in (id1 / "config.cfg").read_text (), "the original settings changed")

		if "hipnotic" in packs:
			log = play ("bind F9 other\nbind F10 other\n", "-hipnotic")
			expect ("HIPNOTIC STARTED" in log, "the mission pack didn't start", log)
			expect ("other" in (user / "quake/hipnotic/config.cfg").read_text (), "the mission pack's settings aren't its own")
			# a restart from one into the other, in the same session
			(mine / "autoexec.cfg").write_text ("echo LEAVING\ngame hipnotic\n")
			(user / "quake/hipnotic/autoexec.cfg").write_text ("echo ARRIVED\nbind F9\ntoggleconsole\nquit\n")
			log = play (None)
			expect ("LEAVING" in log and '"F9" = "other"' in log.partition ("ARRIVED")[2], "the restart went wrong", log)
			(mine / "autoexec.cfg").unlink ()

		# the original changes after the import: it isn't taken again
		log = play (f"bind F9\nbind F10\nload first\n{WAIT}status\nplaydemo mine\n{WAIT}{WAIT}")
		expect ('"F9" = "echo old_binding"' in log and '"F10" = "mine"' in log, "settings didn't survive the round trip", log)
		expect ("map:     e1m1" in log and "Playing demo from mine.dem" in log, "the save or the demo didn't survive", log)
		expect ("Copied" not in log, "imported twice", log)

		if quake2:
			log = play (f"map e1m1\n{WAIT}mapinfo q2:q2dm1\nmapinfo q3:q3dm17\nmap q2:q2dm1\n{WAIT}status\nchangelevel q2:q2dm1\n{WAIT}status\nmap e1m2\n{WAIT}status\nbotmatch 2 q2:nosuch\nbotmatch 2 q2:q2dm1\n"
				+ (f"host_maxfps 20\n{WAIT * 20}host_maxfps 250\n" if exe.stem == "glquake" else WAIT)		# twenty seconds to make routes
				+ "botstatus\n")
			if exe.stem == "glquake":
				expect ("q2:q2dm1: Quake II, playable" in log and ", 2 func_plat" in log and "stand still:" not in log, "can't play The Edge", log)
				expect (log.count ("map:     q2:q2dm1") == 2 and "map:     e1m2" in log, "The Edge didn't start, or didn't end", log)
				expect ('Couldn\'t find a map named "q2:nosuch"' in log and "Native deathmatch on q2:q2dm1 with 2 bots" in log and "q2:q2dm1: 2 bots, 2 in play" in log, "no bot match on The Edge", log)
			else:
				expect ("q2:q2dm1: Quake II, unsupported: only glquake" in log, "didn't find The Edge", log)
				expect (log.count ("map:     e1m1") == 2 and "map:     e1m2" in log, "a refused map ended the game", log)
				expect ("q2:q2dm1 can't be played: only glquake" in log and "Native deathmatch" not in log, "didn't refuse a bot match on The Edge", log)
		expect (snapshot (install) == locked, "the installation changed")
	finally:
		protect (install, True)

	# a damaged pak, and one past the old limit of 2048 files
	sys.path.insert (0, str (Path (__file__).resolve ().parent))
	from archive import pak
	n = len (packs["id1"])
	(id1 / f"pak{n}.pak").write_bytes (b"PACK" + b"\xff" * 8)
	(id1 / f"pak{n+1}.pak").write_bytes (pak ([(b"f%d" % i, b"") for i in range (5000)] + [(b"large.cfg", b"echo FROM THE LARGE ONE\n")]))
	log = play ("exec large.cfg\n")
	expect ("can't be used" in log and "FROM THE LARGE ONE" in log, "a damaged or a large pak", log)

	if sys.platform.startswith ("linux"):
		empty = temp / "empty"
		empty.mkdir ()
		(temp / "shim.c").write_text (SHIM)
		flags = subprocess.check_output (["sdl2-config", "--cflags"], text=True).split ()
		subprocess.run (["cc", "-shared", "-fPIC", *flags, "-o", temp / "shim.so", temp / "shim.c"], check=True)
		(mine / "autoexec.cfg").write_text ("developer 1\n")
		keys = f"\n\r{install}\r\t\r"		# add the folder, list its maps, play the first
		log = play (None, base=empty, until="CL_SignonReply: 4", LD_PRELOAD="./shim.so", LAUNCHER_KEYS=keys)
		expect ("Quake Initialized" in log and "execing quake.rc" in log, "the launcher didn't start the map", log)
		(mine / "autoexec.cfg").write_text ("toggleconsole\nquit\n")
		quake2 = None		# or it would be listed first
		log = play (None, "-launcher", base=empty, LD_PRELOAD="./shim.so", LAUNCHER_KEYS="\r")
		expect ("Quake Initialized" in log, "the launcher forgot the folder", log)
		for switches in (["-rules", "quake2"], ["-rules", "nonsense"]):
			log = play (None, *switches, LD_PRELOAD="./shim.so", LAUNCHER_KEYS="")
			expect ("Quake Initialized" not in log, "started under rules it hasn't", log)


def check_import (exe, driver, packs, temp, timeout):
	"""An import touches nothing that was there, and one that fails is finished later"""
	install, id1 = temp / "import", temp / "import/id1"
	install.mkdir ()
	smoke.stage (id1, packs["id1"])
	(id1 / "config.cfg").write_text ('bind "F9" "old"\n')
	for name in ("s0", "s1", "s2"):
		(id1 / f"{name}.sav").write_text (f"original {name}\n")
	(id1 / "bots/BotProfiles").mkdir (parents=True)
	(id1 / "bots/BotProfiles/Kept.json").write_text ("{}")
	env = dict (os.environ, SDL_AUDIODRIVER="dummy")
	if not (smoke.WINDOWS or smoke.MACOS):
		env["SDL_VIDEODRIVER"] = driver

	def start (user):
		result = subprocess.run ([str (exe), "-basedir", str (install), "-userdir", str (user), "-noudp", "-nojoy", "-window",
			"+toggleconsole", "+quit"], cwd=temp, env=env, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=timeout)
		log = result.stdout.decode ("latin-1")
		expect (result.returncode == 0, f"exit status {result.returncode}", log)
		return log

	def settled (user, names=("id1",)):
		expect (sorted (p.name for p in (user / "quake").iterdir ()) == sorted (names), "left a temporary folder")
		expect (not (user / "quake/id1/import-unfinished").exists (), "the import never finished")

	# folders with the names an import might use are someone else's
	user = temp / "user names"
	others = ("id1.import", "id1.import-1-0")
	for name in others:
		(user / "quake" / name).mkdir (parents=True)
		(user / "quake" / name / "s0.sav").write_text ("precious")
	start (user)
	for name in others:
		expect ((user / "quake" / name).is_dir (), f"{name} is gone")
		expect ([p.name for p in (user / "quake" / name).iterdir ()] == ["s0.sav"]
			and (user / "quake" / name / "s0.sav").read_text () == "precious", f"{name} was changed")
	expect ((user / "quake/id1/s0.sav").read_text () == "original s0\n", "nothing imported")
	settled (user, ("id1", *others))

	# a folder already in use isn't imported into
	user = temp / "user used"
	(user / "quake/id1").mkdir (parents=True)
	(user / "quake/id1/s0.sav").write_text ("mine")
	start (user)
	expect ((user / "quake/id1/s0.sav").read_text () == "mine" and not (user / "quake/id1/s1.sav").exists (), "imported into a folder in use")

	if smoke.WINDOWS or os.geteuid () == 0:
		return		# no file is unreadable there
	# one save can't be read: the rest arrive, and it does once it can be
	user = temp / "user retry"
	mine = user / "quake/id1"
	(id1 / "s1.sav").chmod (0)
	log = start (user)
	expect ("the next start tries again" in log and (mine / "s0.sav").is_file () and (mine / "config.cfg").is_file ()
		and not (mine / "s1.sav").exists (), "a failed import went wrong", log)
	(mine / "s0.sav").write_text ("played since")
	(id1 / "s1.sav").chmod (0o644)
	start (user)
	expect ((mine / "s1.sav").read_text () == "original s1\n", "the import wasn't tried again")
	expect ((mine / "s0.sav").read_text () == "played since", "the second import replaced a save")
	settled (user)
	(mine / "s2.sav").unlink ()
	start (user)
	expect (not (mine / "s2.sav").exists (), "a finished import was done again")

	# a folder that can't be listed, then nowhere to write
	user = temp / "user folder"
	(id1 / "bots/BotProfiles").chmod (0)
	log = start (user)
	(id1 / "bots/BotProfiles").chmod (0o755)
	expect ("the next start tries again" in log, "didn't notice a folder it can't list", log)
	start (user)
	expect ((user / "quake/id1/bots/BotProfiles/Kept.json").is_file (), "the bots' folder wasn't tried again")
	settled (user)
	user = temp / "user locked"
	(user / "quake").mkdir (parents=True)
	(user / "quake").chmod (0o555)
	log = start (user)
	(user / "quake").chmod (0o755)
	expect ("won't be saved" in log, "didn't say it can't save", log)
	start (user)
	expect ((user / "quake/id1/s2.sav").is_file (), "no import once the folder could be written")
	settled (user)


def main ():
	parser = argparse.ArgumentParser (description=__doc__)
	parser.add_argument ("--data", type=Path, required=True, help="Quake installation, with id1/pak0.pak")
	parser.add_argument ("--quake2", type=Path, help="Quake II installation, with baseq2/pak0.pak")
	parser.add_argument ("--build-dir", type=Path, default=smoke.HERE / "build")
	parser.add_argument ("--engine", choices=smoke.RENDERERS, help="check only this one")
	parser.add_argument ("--timeout", type=float, default=60)
	args = parser.parse_args ()
	packs = smoke.content (args.data.resolve ())
	if not packs:
		parser.error ("no id1/pak0.pak there")
	failed = False
	for name, driver in smoke.RENDERERS.items ():
		if args.engine not in (None, name):
			continue
		exe = args.build_dir.resolve () / (name + (".exe" if smoke.WINDOWS else ""))
		problem = None
		with tempfile.TemporaryDirectory (prefix="upquake user ") as temp:
			try:
				check (exe, driver, packs, args.quake2 and args.quake2.resolve (), Path (temp).resolve (), args.timeout)
				check_import (exe, driver, packs, Path (temp).resolve (), args.timeout)
			except (Failed, subprocess.TimeoutExpired) as exc:
				problem = str (exc)
		print (f"{'FAIL' if problem else 'PASS'} {name}: {problem or 'installations only read, settings kept apart'}", flush=True)
		failed |= bool (problem)
	raise SystemExit (failed)


if __name__ == "__main__":
	main ()
