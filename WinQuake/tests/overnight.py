#!/usr/bin/env python3
# Copyright (C) 2026 the upQuake developers
#
# This program is free software; you can redistribute it and/or modify it
# under the terms of the GNU General Public License as published by the Free
# Software Foundation; either version 2 of the License, or (at your option)
# any later version.  It is distributed WITHOUT ANY WARRANTY; see LICENSE.

"""A night of bots in glquake. First they learn their way around the levels of
Quake, Quake II and Quake III, several games at once and as fast as they'll go.
Then one game plays Mash Up for the rest of the time, where the bots' characters
develop, and is started again if it crashes or stops. What they learn is saved
every minute, so it can be stopped whenever you like: Ctrl+C, or a file named
STOP in --out. Everything is kept in --out, apart from your own settings, saves
and bots, which are only read. docs/overnight-windows.md says how to use it."""

import argparse
import concurrent.futures
import ctypes
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import signal
import struct
import subprocess
import sys
import threading
import time
import zipfile

HERE = Path (__file__).resolve ().parent.parent
WINDOWS = sys.platform == "win32"
SECOND = 72					# frames
SETTLE = 60					# real seconds for the bots to work out an arena and join
ROUTE = 56					# bytes a learned route takes in a file
STALLED = 600				# seconds without a new round before a match is given up on
SAVING = 60					# seconds between copies of what's been learned
PERIOD = 3					# minutes of a match that a bot's character is judged on (PeriodSeconds)
FAST = "r_norefresh 1\nhost_framerate 0.0138889\n"
ROUND = r"^Mash Up round (\d+): (\S+)"
stopping = threading.Event ()
saving = threading.Lock ()
playing_in = {}				# the user folders of games under way, and the levels each may save, or None for all


def child (folder, *names):
	"""A file or folder in it, whatever its case"""
	for name in names:
		folder = next ((p for p in folder.iterdir () if p.name.lower () == name), None) if folder and folder.is_dir () else None
	return folder


def pak_maps (path):
	"""The levels in a Quake II pak whose starts are for deathmatch and that have no monsters, as Bot Match lists them"""
	with open (path, "rb") as f:
		_, at, size = struct.unpack ("<4sii", f.read (12))
		f.seek (at)
		for name, start, length in list (struct.iter_unpack ("<56sii", f.read (size))):
			name = name.split (b"\0")[0].decode ("latin-1").lower ()
			if re.fullmatch (r"maps/[^/]+\.bsp", name):
				f.seek (start)
				data = f.read (length)
				if data[:4] == b"IBSP":
					at, size = struct.unpack_from ("<ii", data, 8)
					text = data[at:at+size]
					if b'"info_player_deathmatch"' in text and b'"monster_' not in text:
						yield "q2:" + name[5:-4]


def quake_maps (path):
	"""The levels in a Quake pak with places for a deathmatch. Its campaign's all have them, monsters or not"""
	with open (path, "rb") as f:
		_, at, size = struct.unpack ("<4sii", f.read (12))
		f.seek (at)
		for name, start, _ in list (struct.iter_unpack ("<56sii", f.read (size))):
			name = name.split (b"\0")[0].decode ("latin-1").lower ()
			if re.fullmatch (r"maps/(?!b_)[^/]+\.bsp", name):
				f.seek (start)
				_, at, size = struct.unpack ("<iii", f.read (12))
				f.seek (start + at)
				if b'"info_player_deathmatch"' in f.read (size):
					yield name[5:-4]


def arenas (quake, quake2, quake3):
	found = set ()
	for name in ("pak0.pak", "pak1.pak"):
		pak = child (quake, "id1", name)
		if pak:
			found.update (quake_maps (pak))
	for pak in sorted ((child (quake2, "baseq2") or quake2).glob ("*.[pP][aA][kK]")):
		found.update (pak_maps (pak))
	for pak in (child (quake3, "baseq3") or quake3).glob ("*.[pP][kK]3"):
		with zipfile.ZipFile (pak) as names:
			found.update ("q3:" + name.lower ()[5:-4] for name in names.namelist () if re.fullmatch (r"maps/(?!test_)[^/]+\.bsp", name.lower ()))
	return sorted (found)


def own_folder ():
	home = os.environ.get ("APPDATA") if WINDOWS else os.environ.get ("XDG_DATA_HOME") or Path.home () / ".local/share"
	return Path (home) / "upQuake" if home else None


def memory_in (user):
	return user / "quake" / "id1" / "bots" / "BotNavigationMemory"


def profiles_in (user):
	return user / "quake" / "id1" / "bots" / "BotProfiles"


def sound (file, data):
	"""Whether it's whole, not caught half written"""
	if file.suffix == ".qbnm":
		return len (data) > 20 and hashlib.sha1 (data[:-20]).digest () == data[-20:]
	try:
		return bool (json.loads (data))
	except ValueError:
		return False


def copy_sound (files, folder):
	"""Copies those that are whole and different. One that can't be read now is left for the next time"""
	folder.mkdir (parents=True, exist_ok=True)
	for file in files:
		try:
			data = file.read_bytes ()
			to = folder / file.name
			if sound (file, data) and not (to.exists () and to.read_bytes () == data):
				new = to.with_suffix (".new")
				new.write_bytes (data)
				os.replace (new, to)
		except OSError:
			pass


def save (args):
	"""What the games under way have learned so far, into --out's learned and profiles"""
	with saving:
		for user, levels in list (playing_in.items ()):
			files = memory_in (user).glob ("*.qbnm")
			if levels is not None:
				stems = {"map-" + level.replace (":", "@") for level in levels}
				files = (file for file in files if file.stem.split ("@player")[0] in stems)
			else:
				copy_sound (profiles_in (user).glob ("*.json"), args.out / "profiles")
			copy_sound (files, args.out / "learned")


def keep_saving (args):
	last = time.monotonic ()
	while True:
		time.sleep (2)
		if (args.out / "STOP").exists ():
			stopping.set ()
		if time.monotonic () - last >= SAVING:
			save (args)
			last = time.monotonic ()


def routes (folder):
	"""About how many have been learned: a file is a short heading and then its routes"""
	return sum ((p.stat ().st_size - 150) // ROUTE for p in folder.glob ("*.qbnm")) if folder.is_dir () else 0


# Seconds of play are waited out by aliases in aliases. Quake takes at most 64K of commands at once, and 1K to a line
CLOCK = "".join (f'alias {name} "{";".join ([each] * count)}"\n' for name, each, count in (("second", "wait", SECOND), ("ten", "second", 10), ("hundred", "ten", 10)))


def play (seconds):
	return "hundred\n" * (seconds // 100) + "ten\n" * (seconds // 10 % 10) + "second\n" * (seconds % 10)


def evolution (career):
	"""What's become of a character's style. Profiles of version 1 are from before there was any"""
	return {"style": [-1] * 4, "periods": 0, "accepted": 0, **(career.get ("evolution") or {})}


def start (args, user, commands, width, height, *more):
	"""A game with a user folder of its own, told what to do by a file there"""
	folder = user / "quake" / "id1"
	folder.mkdir (parents=True, exist_ok=True)
	if len (commands) > 60000:
		raise ValueError (f"{len (commands)} bytes of commands are more than Quake takes: give each game fewer levels")
	(folder / "overnight.cfg").write_text (commands, encoding="ascii")
	command = [str (args.exe), "-basedir", str (args.data), "-quake2dir", str (args.quake2), "-quake3dir", str (args.quake3), "-userdir", str (user),
		"-condebug", "-noudp", "-nojoy", "-window", "-width", str (width), "-height", str (height), *more, "+exec", "overnight.cfg"]
	env = dict (os.environ)
	if not WINDOWS and args.headless:
		env.update (SDL_VIDEODRIVER="offscreen", SDL_AUDIODRIVER="dummy")
	return subprocess.Popen (command, cwd=args.exe.parent, env=env, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
		creationflags=0x200 if WINDOWS else 0, start_new_session=not WINDOWS)	# Ctrl+C is for this script, which ends them


def log_of (user):
	log = user / "quake" / "id1" / "qconsole.log"
	return log.read_text (encoding="latin-1") if log.exists () else ""


def end (game):
	if game.poll () is None:
		game.kill ()
	return game.wait ()


def code (status):
	"""An exit status as it's looked up: 0xc0000005 is Windows' access violation"""
	return f"{status & 0xffffffff:#x}" if WINDOWS and status else str (status)


def learn (args, user, maps, seconds):
	"""One game goes through those arenas: whether it got to the end, and where it didn't if not"""
	text = ("debugmode 0\ndeveloper 1\nskill 3\ngameplay quake2\nsv_maprotation normal\nsv_botgameplay mixed\nsv_botprofiles 0\nsv_botmemory 2\nsv_botlearning 1\n"
		"fraglimit 0\ntimelimit 0\n" + FAST + CLOCK)
	for level in maps:
		text += (f"botmatch 15 {level} spectate\nhost_maxfps {SECOND}\n" + play (SETTLE) + "echo LOOK\nbotstatus\nhost_maxfps 0\n"
			+ play (seconds) + "echo LOOK\nbotstatus\n")
	game = start (args, user, text + "disconnect\necho LEARNED\ntoggleconsole\nquit\n", 320, 240, "-nosound", "-novsync")
	try:
		limit = time.monotonic () + len (maps) * (SETTLE * 3 + seconds)
		while game.poll () is None and time.monotonic () < limit and not stopping.is_set ():
			time.sleep (1)
		hung = game.poll () is None
	finally:
		status = end (game)
	output = log_of (user)
	empty = sorted ({level for level, playing in re.findall (r"^(\S+): \d+ bots, (\d+) in play", output, re.M) if playing == "0"})
	stale = sorted (set (re.findall (r"^Bot memory (\S+): stale cache", output, re.M)))
	problem = f"couldn't use what was known of {', '.join (stale)}: is this another version of the level, as in a pak2.pak?" if stale else None
	if (hung or status or "LEARNED" not in output) and not stopping.is_set ():
		where = re.findall (r"^SpawnServer: (\S+)", output, re.M)
		problem = f"{'stopped' if hung else 'exit status ' + code (status)} on {where[-1] if where else 'no level'}"
	return problem, empty


def train (args, say):
	levels = args.levels or arenas (args.data, args.quake2, args.quake3)
	jobs = min (args.jobs, len (levels))
	share = [levels[i::jobs] for i in range (jobs)]		# each arena is one game's alone, so no two write one file
	users = [args.out / "train" / f"game{i + 1}" for i in range (jobs)]
	learned = args.out / "learned"
	learned.mkdir (exist_ok=True)
	mine = own_folder () and memory_in (own_folder ())
	if mine and mine.is_dir ():
		for file in mine.glob ("*.qbnm"):
			shutil.copy2 (file, learned)
	shutil.copytree (learned, args.out / "before")
	for user, its in zip (users, share):
		shutil.copytree (learned, memory_in (user))
		playing_in[user] = its
	say (f"Training on {len (levels)} arenas, {jobs} games at once. {routes (learned)} routes known already.")
	until = time.monotonic () + args.train_hours * 3600
	passes = 0
	while time.monotonic () < until and not stopping.is_set ():
		began, known = time.monotonic (), routes (learned)
		with concurrent.futures.ThreadPoolExecutor (jobs) as pool:
			playing = [pool.submit (learn, args, users[i], share[i], args.seconds) for i in range (jobs)]
			while not all (game.done () for game in playing):
				time.sleep (0.5)		# Windows lets Ctrl+C through between these, and not in a longer wait
			results = [game.result () for game in playing]
		save (args)
		passes += 1
		now, took = routes (learned), time.monotonic () - began
		say (f"Pass {passes}: {now} routes, {now - known} more, in {took / 60:.0f} minutes")
		for i, (problem, empty) in enumerate (results):
			if problem:
				kept = args.out / f"train-pass{passes}-game{i + 1}.log"
				kept.write_text (log_of (users[i]), encoding="latin-1")
				say (f"  PROBLEM: game {i + 1} {problem}; see {kept.name}")
			if empty:
				say (f"  no bots had joined yet at a look on {', '.join (empty)}")
		if now - known < max (1, known * 0.01) and not stopping.is_set () and not any (problem for problem, _ in results):
			say ("That pass found little that was new, so training is done.")
			break
		share = [levels[1:] + levels[:1] for levels in share]		# one that ends a game doesn't keep the same ones from their turn
		if time.monotonic () + took > until:
			say ("There's no time for another pass.")
			break
	playing_in.clear ()


def memory_of (game):
	"""Megabytes in use, or None"""
	try:
		if not WINDOWS:
			return int (re.search (r"VmRSS:\s+(\d+)", Path (f"/proc/{game.pid}/status").read_text ())[1]) // 1024
		class Counters (ctypes.Structure):
			_fields_ = [("cb", ctypes.c_uint32), ("faults", ctypes.c_uint32)] + [(name, ctypes.c_size_t) for name in
				("peak", "working", "peakpaged", "paged", "peaknonpaged", "nonpaged", "pagefile", "peakpagefile", "private")]
		counters = Counters ()
		counters.cb = ctypes.sizeof (counters)
		read = ctypes.WinDLL ("psapi").GetProcessMemoryInfo
		read.argtypes = [ctypes.c_void_p, ctypes.POINTER (Counters), ctypes.c_uint32]
		return counters.private // (1 << 20) if read (int (game._handle), ctypes.byref (counters), counters.cb) else None
	except (OSError, TypeError, AttributeError):
		return None


def graphics ():
	"""The NVIDIA card's temperature, load and memory, if its driver's tool is there"""
	try:
		return subprocess.run (["nvidia-smi", "--query-gpu=temperature.gpu,utilization.gpu,memory.used", "--format=csv,noheader,nounits"],
			stdin=subprocess.DEVNULL, capture_output=True, text=True, timeout=10, creationflags=0x08000000 if WINDOWS else 0).stdout.strip ().split ("\n")[0].replace (" ", "")
	except (OSError, subprocess.SubprocessError):
		return ""


def characters (args, say):
	"""How far the bots' characters have come"""
	judged = []
	for file in sorted ((args.out / "profiles").glob ("*.json")):
		profile = json.loads (file.read_bytes ())
		now = evolution (profile["career"])
		judged.append (now["periods"])
		say (f"  {profile['name']}: {profile['career']['matches']} matches, judged on {now['periods']} periods, {now['accepted']} changes of style kept")
	if judged and not any (judged):
		say ("  No bot's character was judged, so none developed: the rounds were too short.")


def soak (args, until, say):
	user = args.out / "soak"
	if (args.out / "learned").is_dir ():
		shutil.copytree (args.out / "learned", memory_in (user))
	mine = own_folder () and profiles_in (own_folder ())
	if mine and mine.is_dir ():
		copy_sound (mine.glob ("*.json"), profiles_in (user))
	playing_in[user] = None
	measures = args.out / "measures.csv"
	measures.write_text ("hours,run,round,map,megabytes,gpu_celsius,gpu_percent,gpu_megabytes\n")
	began, run = time.monotonic (), 0
	while time.monotonic () < until - 60 and run < 10 and not stopping.is_set ():
		run += 1
		seed = args.seed + run - 1
		game = start (args, user, f"debugmode 0\ndeveloper 1\nskill 3\ngameplay quake2\nsv_botgameplay mixed\nsv_botprofiles 2\nsv_botmemory 2\nsv_botlearning 1\n"
			f"sv_maprotation mashup\nsv_maprotationseed {seed}\nfraglimit 0\ntimelimit {args.round_minutes:g}\n"
			+ (FAST + "host_maxfps 0\n" if args.fast else "") + "botmatch 15 spectate\n", args.width, args.height, *(("-nosound", "-novsync") if args.fast else ()))
		say (f"Mash Up run {run}, seed {seed}")
		rounds, changed, sizes, why = [], time.monotonic (), [], None
		try:
			while not why:
				look = time.monotonic () + args.every
				while time.monotonic () < look and game.poll () is None and not stopping.is_set ():
					time.sleep (0.5)
				now = time.monotonic ()
				status = game.poll ()
				seen = re.findall (ROUND, log_of (user), re.M)
				if len (seen) != len (rounds):
					rounds, changed = seen, now
				if status is not None:
					why = f"PROBLEM: it ended by itself, exit status {code (status)}"
				elif stopping.is_set ():
					why = "stopped by hand"
				elif now > until:
					why = "the time is up"
				elif now - changed > args.round_minutes * 60 + STALLED:
					why = f"PROBLEM: no new round for {(now - changed) / 60:.0f} minutes"
				else:
					size = memory_of (game)
					if size:
						sizes.append (size)
					with open (measures, "a") as f:
						f.write (f"{(now - began) / 3600:.3f},{run},{len (rounds)},{rounds[-1][1] if rounds else ''},{size or ''},{graphics () or ',,'}\n")
		finally:
			end (game)
			save (args)
		kept = args.out / f"soak-run{run}.log"
		output = log_of (user)
		kept.write_text (output, encoding="latin-1")
		say (f"  {len (rounds)} rounds on {len ({level for _, level in rounds})} maps; {why}" + (f", on {rounds[-1][1]}" if rounds and "PROBLEM" in why else "") + f"; see {kept.name}")
		if sizes:
			tenth = max (1, len (sizes) // 10)
			say (f"  memory: {sizes[0]} MB at first, {max (sizes)} at most; {sum (sizes[len (sizes) // 2:][:tenth]) // len (sizes[len (sizes) // 2:][:tenth])} halfway, {sum (sizes[-tenth:]) // tenth} at the end")
		said = re.findall (r"^.*(?:Native bots failed|Native bots stopped|could not start|passed over|Host_Error|Sys_Error|PROBLEM|stale cache).*$", output, re.M)
		for line in sorted (set (said))[:10]:
			say ("  the game said: " + line.strip ())
		if len (rounds) < 2 and "PROBLEM" in why and run > 2:
			say ("It isn't getting anywhere, so that's the end of it.")
			break


def main ():
	parser = argparse.ArgumentParser (description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
	parser.add_argument ("--data", type=Path, required=True, help="Quake's folder, which has id1")
	parser.add_argument ("--quake2", type=Path, required=True, help="Quake II's folder, which has baseq2")
	parser.add_argument ("--quake3", type=Path, required=True, help="Quake III Arena's folder, which has baseq3")
	parser.add_argument ("--build-dir", type=Path, default=HERE / ("build/win" if WINDOWS else "build"))
	parser.add_argument ("--out", type=Path, required=True, help="a new folder for all that comes of it")
	parser.add_argument ("--hours", type=float, default=12, help="the whole of it")
	parser.add_argument ("--train-hours", type=float, help="at most, of those: a quarter unless given, 0 for none")
	parser.add_argument ("--jobs", type=int, default=min (8, max (1, (os.cpu_count () or 2) // 2)), help="games training at once")
	parser.add_argument ("--seconds", type=int, default=480, help="of play on each arena in each pass")
	parser.add_argument ("--levels", nargs="*", help="train on these and no others, as q3:q3dm17")
	parser.add_argument ("--round-minutes", type=float, default=20, help="of each Mash Up match; the bots' characters are judged every 3, so less than that teaches them nothing")
	parser.add_argument ("--fast", action="store_true", help="play Mash Up as fast as it'll go, not as it's watched: more matches in the night")
	parser.add_argument ("--every", type=float, default=60, help="seconds between measures")
	parser.add_argument ("--seed", type=int, default=int (time.time ()) % 900000 + 1, help="the first run's order of maps")
	parser.add_argument ("--width", type=int, default=1280)
	parser.add_argument ("--height", type=int, default=720)
	parser.add_argument ("--trial", action="store_true", help="ten minutes or so of everything, to see that it all works")
	parser.add_argument ("--headless", action="store_true", help="no windows or sound (Linux)")
	args = parser.parse_args ()
	if args.train_hours is None:
		args.train_hours = 0.01 if args.trial else args.hours / 4
	if args.trial:
		args.hours, args.seconds, args.round_minutes, args.every = 0.15, 60, 4, 10
		args.levels = args.levels or ["dm4", "q2:q2dm1", "q3:q3dm17"]
	args.exe = args.build_dir.resolve () / ("glquake.exe" if WINDOWS else "glquake")
	for name in ("data", "quake2", "quake3", "out"):
		setattr (args, name, getattr (args, name).resolve ())
	for path, what in ((args.exe, "a built glquake"), (child (args.data, "id1") or args.data / "id1", "Quake's id1"),
			(child (args.quake2, "baseq2") or args.quake2 / "baseq2", "Quake II's baseq2"), (child (args.quake3, "baseq3") or args.quake3 / "baseq3", "Quake III's baseq3")):
		if not path.exists ():
			parser.error (f"{path} isn't there: it should be {what}")
	if args.out.exists ():
		parser.error (f"{args.out} is there already: name a new folder")
	args.out.mkdir (parents=True)
	if WINDOWS:
		ctypes.windll.kernel32.SetThreadExecutionState (0x80000003)		# no sleep, nor the screen's, while this runs
		ctypes.windll.kernel32.SetErrorMode (0x3)		# a crash ends the game rather than wait under a message; its children have it too

	def say (text):
		line = time.strftime ("%H:%M ") + text
		print (line, flush=True)
		with open (args.out / "report.txt", "a", encoding="utf-8") as f:
			f.write (line + "\n")

	signal.signal (signal.SIGINT, lambda *_: stopping.set ())
	threading.Thread (target=keep_saving, args=(args,), daemon=True).start ()
	began = time.monotonic ()
	revision = subprocess.run (["git", "log", "-1", "--format=%h %s"], cwd=HERE, capture_output=True, text=True).stdout.strip () if shutil.which ("git") else ""
	say (f"upQuake {revision or 'of an unknown revision'} on {sys.platform}, {os.cpu_count ()} threads, for {args.hours:g} hours")
	say (f"Saved every {SAVING} seconds. To stop early, make a file named STOP in {args.out}")
	if args.round_minutes < PERIOD:
		say (f"Rounds under {PERIOD} minutes are too short for the bots' characters to develop.")
	if args.train_hours > 0:
		train (args, say)
	soak (args, began + args.hours * 3600, say)
	characters (args, say)
	if stopping.is_set ():
		say ("Stopped by hand")
	say (f"Done after {(time.monotonic () - began) / 3600:.1f} hours")


if __name__ == "__main__":
	main ()
