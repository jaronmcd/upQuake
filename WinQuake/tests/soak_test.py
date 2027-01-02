#!/usr/bin/env python3
# Copyright (C) 2026 the upQuake developers
#
# This program is free software; you can redistribute it and/or modify it
# under the terms of the GNU General Public License as published by the Free
# Software Foundation; either version 2 of the License, or (at your option)
# any later version.  It is distributed WITHOUT ANY WARRANTY; see LICENSE.

"""A soak test: hours of bot matches in glquake, to see that it lasts. One game
plays Mash Up, the levels of Quake, Quake II and Quake III in turn, with 15 bots
and its full graphics. It's started again if it crashes or gets stuck, and its
memory and the graphics card are measured throughout. At the end it says PASSED or
FAILED, and why. It tests the game: to train the bots, use train_bots.py.
Your own settings, saves and bots are only read. docs/soak-test.md says more."""

import argparse
import csv
import ctypes
from pathlib import Path
import re
import shutil
import signal
import subprocess
import sys
import time
import traceback

sys.path.insert (0, str (Path (__file__).resolve ().parent))
from bot_games import *

STALLED = 600				# seconds without a new round before a match is given up on
MOST_RUNS = 10
GROWTH = 1.05				# memory that's still growing by more than this, from the third quarter of a run to the last
ROUND = r"^Mash Up round (\d+): (\S+)"
ERRORS = r"^.*(?:Native bots failed|Native bots stopped|could not start|passed over|Host_Error|Sys_Error|stale cache).*$"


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


def growth (sizes, rounds, maps):
	"""Whether memory is still growing when every map has been loaded before, as a leak does. None if it's too soon to say"""
	if not sizes:
		return None, "the game's memory couldn't be read"
	if len (sizes) < 20 or not maps or rounds < maps * 1.8:
		return None, "too few rounds to tell whether memory levels out"
	quarter = len (sizes) // 4
	third, last = (sorted (sizes[-quarter * n:][:quarter])[quarter // 2] for n in (2, 1))
	return last > third * GROWTH, f"memory {third} MB in the third quarter, {last} MB in the last"


def soak (args, until, say, wrong, unsure):
	"""Plays until then, adding to what was wrong and what couldn't be told"""
	user = args.out / "game"
	mine = own_folder ()
	if mine:
		copy_sound (memory_in (mine).glob ("*.qbnm"), memory_in (user))
		copy_sound (profiles_in (mine).glob ("*.json"), profiles_in (user))
	total, seen_maps = 0, set ()
	with open (args.out / "measures.csv", "w", newline="", encoding="utf-8") as file:
		measures = csv.writer (file)
		measures.writerow (("hours", "run", "round", "map", "megabytes", "gpu_celsius", "gpu_percent", "gpu_megabytes"))
		began, run, barren = time.monotonic (), 0, 0
		while time.monotonic () < until and run < MOST_RUNS and barren < 3 and not stopping.is_set ():
			run += 1
			seed = args.seed + run - 1
			(user / "quake/id1/qconsole.log").unlink (missing_ok=True)
			game = start (args, user, f"debugmode 0\ndeveloper 1\nskill 3\ngameplay quake2\nsv_botgameplay mixed\nsv_botprofiles 2\nsv_botmemory 2\nsv_botlearning 1\n"
				f"sv_maprotation mashup\nsv_maprotationseed {seed}\nfraglimit 0\ntimelimit {args.round_minutes:g}\n"
				+ (FAST + "host_maxfps 0\n" if args.fast else "") + "botmatch 15 spectate\n", args.width, args.height, *(("-nosound", "-novsync") if args.fast else ()))
			say (f"Run {run}, seed {seed}")
			rounds, changed, sizes, why, fault = [], time.monotonic (), [], None, False
			try:
				while not why:
					look = min (time.monotonic () + args.every, max (until, time.monotonic () + 1))
					while time.monotonic () < look and game.poll () is None and not stopping.is_set ():
						time.sleep (0.5)
						if (args.out / "STOP").exists ():
							stopping.set ()
					now, status = time.monotonic (), game.poll ()
					seen = re.findall (ROUND, log_of (user), re.M)
					if len (seen) != len (rounds):
						rounds, changed = seen, now
					if status == 0:
						why = "its window was closed"
						stopping.set ()
					elif status is not None:
						why, fault = f"crashed, exit status {code (status)}", True
					elif stopping.is_set ():
						why = "stopped by hand"
					elif now >= until:
						why = "the time is up"
					elif now - changed > args.round_minutes * 60 + STALLED:
						why, fault = f"stuck, with no new round for {(now - changed) / 60:.0f} minutes", True
					else:
						size = memory_of (game)
						if size:
							sizes.append (size)
						measures.writerow ((f"{(now - began) / 3600:.3f}", run, len (rounds), rounds[-1][1] if rounds else "", size or "", *(graphics () or ",,").split (",")))
						file.flush ()
			finally:
				end (game)
			output = log_of (user)
			kept = args.out / f"run{run}.log"
			kept.write_text (output, encoding="latin-1")
			total += len (rounds)
			seen_maps |= {level for _, level in rounds}
			where = f" on {rounds[-1][1]}" if rounds and fault else ""
			say (f"  {len (rounds)} rounds on {len ({level for _, level in rounds})} maps; {why}{where}; see {kept.name}")
			if fault:
				wrong.append (f"run {run} {why}{where}")
			barren = barren + 1 if fault and len (rounds) < 2 else 0
			maps = re.search (r"^Mash Up rotation, seed \d+: (\d+) maps", output, re.M)
			growing, how = growth (sizes, len (rounds), int (maps[1]) if maps else 0)
			say ("  memory: " + (f"{sizes[0]} MB at first, {max (sizes)} at most; " if sizes else "") + how)
			if growing:
				wrong.append (f"run {run}'s {how}: still growing")
			elif growing is None:
				unsure.append (f"run {run}: {how}")
			for line in sorted ({line.strip () for line in re.findall (ERRORS, output, re.M)})[:10]:
				say ("  the game said: " + line)
				wrong.append (f"run {run}: {line}")
		if barren == 3:
			wrong.append ("three runs in a row got nowhere, so that was the end of it")
		elif run == MOST_RUNS and time.monotonic () < until and not stopping.is_set ():
			wrong.append (f"it had to be started {MOST_RUNS} times, so that was the end of it")
	if not total:
		wrong.append ("no round was played")
	say (f"{total} rounds on {len (seen_maps)} maps in {(time.monotonic () - began) / 3600:.1f} hours")


def main ():
	parser = argparse.ArgumentParser (description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
	parser.add_argument ("hours", type=float, nargs="?", default=8)
	parser.add_argument ("--data", type=Path, required=True, help="Quake's folder, which has id1")
	parser.add_argument ("--quake2", type=Path, required=True, help="Quake II's folder, which has baseq2")
	parser.add_argument ("--quake3", type=Path, required=True, help="Quake III Arena's folder, which has baseq3")
	parser.add_argument ("--build-dir", type=Path, default=HERE / ("build/win" if WINDOWS else "build"))
	parser.add_argument ("--out", type=Path, required=True, help="a new folder for the report, measures and logs")
	parser.add_argument ("--round-minutes", type=float, default=2, help="short, as changing maps is the hardest on it")
	parser.add_argument ("--every", type=float, default=60, help="seconds between measures")
	parser.add_argument ("--seed", type=int, default=int (time.time ()) % 900000 + 1, help="the first run's order of maps, to repeat one")
	parser.add_argument ("--width", type=int, default=1280)
	parser.add_argument ("--height", type=int, default=720)
	parser.add_argument ("--fast", action="store_true", help="as fast as it'll go: many more map changes, but levels aren't drawn and there's no sound")
	parser.add_argument ("--headless", action="store_true", help="no window or sound (Linux)")
	args = parser.parse_args ()
	args.exe = args.build_dir.resolve () / ("glquake.exe" if WINDOWS else "glquake")
	if not args.exe.exists ():
		parser.error (f"{args.exe} isn't there: build it first")
	for name, inside in (("data", "id1"), ("quake2", "baseq2"), ("quake3", "baseq3")):
		setattr (args, name, getattr (args, name).resolve ())
		if not child (getattr (args, name), inside):
			parser.error (f"--{name} should be the folder that has {inside}")
	args.out = args.out.resolve ()
	if args.out.exists ():
		parser.error (f"{args.out} is there already: name a new folder")
	args.out.mkdir (parents=True)
	args.job = together () if WINDOWS else None
	if WINDOWS:
		ctypes.windll.kernel32.SetThreadExecutionState (0x80000003)		# no sleep, nor the screen's, while this runs
		ctypes.windll.kernel32.SetErrorMode (0x3)		# a crash ends the game rather than wait under a message; its children have it too

	def say (text):
		line = time.strftime ("%H:%M ") + text
		print (line, flush=True)
		with open (args.out / "report.txt", "a", encoding="utf-8") as f:
			f.write (line + "\n")

	signal.signal (signal.SIGINT, lambda *_: stopping.set ())
	revision = subprocess.run (["git", "log", "-1", "--format=%h %s"], cwd=HERE, capture_output=True, text=True).stdout.strip () if shutil.which ("git") else ""
	say (f"Soak test of upQuake {revision or 'of an unknown revision'} on {sys.platform}, for {args.hours:g} hours. Close its window to stop.")
	wrong, unsure = [], []
	try:
		soak (args, time.monotonic () + args.hours * 3600, say, wrong, unsure)
	except Exception as error:		# as when Windows won't start the game: the report still has to end with the result
		with open (args.out / "error.txt", "w", encoding="utf-8") as f:
			traceback.print_exc (file=f)
		wrong.append (f"the test couldn't go on: {error}; see error.txt")
	for line in unsure:
		say (f"Not tested: {line}")
	say ("FAILED: " + "; ".join (wrong) if wrong else "PASSED" + (", as far as it went: it was stopped early" if stopping.is_set () else ""))
	return 1 if wrong else 0


if __name__ == "__main__":
	sys.exit (main ())
