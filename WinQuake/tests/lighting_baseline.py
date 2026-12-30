#!/usr/bin/env python3
# Copyright (C) 2026 the upQuake developers
#
# This program is free software; you can redistribute it and/or modify it
# under the terms of the GNU General Public License as published by the Free
# Software Foundation; either version 2 of the License, or (at your option)
# any later version.  It is distributed WITHOUT ANY WARRANTY; see LICENSE.

"""Linux: the same views of Quake's, Quake II's and Quake III's maps, from two builds, compared pixel by pixel.

  lighting_baseline.py capture <folder> --data <Quake> [--quake2 <Quake II>] [--quake3 <Quake III Arena>]
  lighting_baseline.py times <folder> ...the same      frame rates, load times and memory, one run at a time
  lighting_baseline.py compare <before> <after>        what differs; exits 1 if any picture or light does

Each map is seen from its own starting points with r_enhanced 0 and 1, and Quake's in the software renderer too.  A clock that
goes on by 1/72 of a second a frame stands in for the real one, so two captures of one build are the same to the pixel.
One of Quake's maps is seen with a .lit made here as well.  Captures hold pictures of the games: keep them to yourself."""

import argparse
import concurrent.futures
import json
import os
from pathlib import Path
import re
import statistics
import struct
import subprocess
import sys
import tempfile
import time
import zipfile

HERE = Path (__file__).resolve ().parent.parent
sys.path.insert (0, str (HERE))
import smoke

QUAKE = ("start", "e1m1", "e1m7", "e2m1", "dm3")		# (torches; lamps; lava; panels that change; sky, water and slime)
QUAKE2 = ("q2:base1", "q2:q2dm1")
QUAKE3 = ("q3:q3dm1", "q3:q3dm17")
LIT = "e1m1"
VIEWS = 4
SIZE = (640, 360)

CLOCK = r"""
#define _GNU_SOURCE
#include <dlfcn.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>
/* the engine's own looks at the clock (sys_linux.c), and nobody else's */
int gettimeofday (struct timeval *restrict tv, void *restrict tz)
{
	static long long now = 1000000000LL * 1000000;
	Dl_info who;
	struct timespec ts;
	if (dladdr (__builtin_return_address (0), &who) && who.dli_fname && strstr (who.dli_fname, "quake"))
	{
		now += 13889;
		tv->tv_sec = now / 1000000;
		tv->tv_usec = now % 1000000;
		return 0;
	}
	clock_gettime (CLOCK_REALTIME, &ts);
	tv->tv_sec = ts.tv_sec;
	tv->tv_usec = ts.tv_nsec / 1000;
	return 0;
}
"""


def pak_files (path):
	data = path.read_bytes ()
	at, size = struct.unpack_from ("<2i", data, 4)
	for i in range (at, at + size, 64):
		name = data[i:i+56].split (b"\0")[0].decode ("latin-1").lower ()
		start, length = struct.unpack_from ("<2i", data, i + 56)
		yield name, data[start:start+length]


def find_map (name, args):
	"""A map's file, from the last archive that has it"""
	game, _, level = name.rpartition (":")
	found = None
	if game == "q3":
		for pk3 in sorted ((args.quake3 / "baseq3").glob ("*.pk3")):
			with zipfile.ZipFile (pk3) as z:
				for n in z.namelist ():
					if n.lower () == f"maps/{level}.bsp":
						found = z.read (n)
		return found
	paks = sorted ((args.quake2 / "baseq2").glob ("*.pak")) if game else smoke.content (args.data)["id1"]
	for pak in paks:
		found = dict (pak_files (pak)).get (f"maps/{level}.bsp", found)
	return found


def starts (name, bsp):
	"""Where its players come in, spread over the map: x y z pitch yaw"""
	at, size = struct.unpack_from ("<2i", bsp, 8 if name.startswith ("q") and ":" in name else 4)
	found = []
	for text in re.findall (r"\{[^{}]*\}", bsp[at:at+size].decode ("latin-1")):
		keys = dict (re.findall (r'"([^"]*)"\s*"([^"]*)"', text))
		if keys.get ("classname") in ("info_player_start", "info_player_deathmatch", "info_player_coop"):
			x, y, z = (float (v) for v in keys["origin"].split ())
			found.append ((x, y, z + 8, 5, float (keys.get ("angle", 0))))
	step = max (1, len (found) / VIEWS)
	return [found[int (i * step)] for i in range (min (VIEWS, len (found)))]


def make_lit (bsp):
	"""Color for each byte of light, that changes as it goes, and no brighter or darker by much"""
	at, size = struct.unpack_from ("<2i", bsp, 4 + 8 * 8)
	out = bytearray (b"QLIT" + struct.pack ("<i", 1))
	for i, v in enumerate (bsp[at:at+size]):
		warm = (i >> 9) % 3
		out += bytes (min (255, v * k // 8) for k in ((10, 8, 5), (6, 8, 10), (8, 8, 8))[warm])
	return bytes (out)


def run (exe, args, case, commands, clock):
	name, mode = case
	with tempfile.TemporaryDirectory (prefix="upquake-baseline-") as temp:
		base = Path (temp)
		smoke.stage (base / "id1", smoke.content (args.data)["id1"])
		if name.endswith ("+lit"):
			(base / "id1/maps").mkdir ()
			(base / f"id1/maps/{LIT}.lit").write_bytes (make_lit (find_map (LIT, args)))
		software = mode == "software"
		command = [str (exe), "-basedir", temp, "-userdir", str (base / "user"), "-noudp", "-nojoy", "-nosound", "-window",
			"-width", str (320 if software else SIZE[0]), "-height", str (200 if software else SIZE[1])]
		command += [] if software else ["-novsync"]
		for flag, path in (("-quake2dir", args.quake2), ("-quake3dir", args.quake3)):
			command += [flag, str (path)] if path else []
		env = dict (os.environ, SDL_AUDIODRIVER="dummy", SDL_VIDEODRIVER=smoke.RENDERERS["quake" if software else "glquake"])
		if clock:
			env["LD_PRELOAD"] = str (clock)
		(base / "id1/smoke.cfg").write_text (commands)
		with open (base / "log", "wb") as log:
			game = subprocess.Popen (command + ["+exec", "smoke.cfg"], cwd=base, env=env, stdin=subprocess.DEVNULL, stdout=log, stderr=subprocess.STDOUT)
			peak, ends = 0, time.monotonic () + args.timeout
			while game.poll () is None:
				try:		# (the most it has held; what the system says at the end counts this script's own from before it started)
					peak = max (peak, *(int (v) for v in re.findall (r"VmHWM:\s*(\d+)", Path (f"/proc/{game.pid}/status").read_text ())), 0)
				except OSError:
					pass
				if time.monotonic () > ends:
					game.kill ()
					game.wait ()
					raise SystemExit (f"{name}, {mode}: no end to it after {args.timeout:g} s\n" + (base / "log").read_text (errors="replace")[-3000:])
				time.sleep (0.02)
		text = (base / "log").read_text (errors="replace")
		if game.returncode or "FINISHED" not in text:
			raise SystemExit (f"{name}, {mode}: exit status {game.returncode}\n" + text[-3000:])
		pictures = [p.read_bytes () for p in sorted (p for p in base.rglob ("*") if re.fullmatch (r"quake\d+\.(tga|pcx)", p.name))]
		return text, pictures, peak // 1024


def cases (args):
	names = list (QUAKE) + [LIT + "+lit"] + list (QUAKE2 if args.quake2 else ()) + list (QUAKE3 if args.quake3 else ())
	return [(name, mode) for name in names for mode in (("original", "enhanced") + (("software",) if ":" not in name and "+" not in name else ()))]


def begin (name, mode):
	return ("developer 0\nskill 1\nr_drawviewmodel 1\ncrosshair 0\nscr_viewsize 120\ncon_notifytime 0\nscr_centertime 0\nv_idlescale 0\n"
		+ ("" if mode == "software" else f"r_enhanced {int (mode == 'enhanced')}\n") + f"map {name.partition ('+')[0]}\nwait signon 30\ngod\nnotarget\nnoclip\n")


def place (spot):
	return "sv_setpos " + " ".join (f"{v:g}" for v in spot) + "\n"


def capture (args):
	args.folder.mkdir (parents=True)
	clock = args.folder / "clock.so"
	subprocess.run (["cc", "-shared", "-fPIC", "-O1", "-o", str (clock), "-xc", "-", "-ldl"], input=CLOCK.encode (), check=True)
	def one (case):
		name, mode = case
		text = begin (name, mode) + "wait\n" * 120		# (the console goes back up)
		if mode == "software":
			text = text.replace ("wait signon 30", "wait\n" * 60)
		else:
			text = text.replace ("developer 0\n", "developer 0\nhost_framerate 0.0138889\n")
			if mode == "enhanced":		# what light bounces among is worked out in the background: wait for it
				text += "r_bounceinfo\n"
				if name.startswith ("q3:"):
					text += "r_lightinfo 0\n"		# finish the bake and its fade before the first picture
		for spot in starts (name, find_map (name.partition ("+")[0], args)):
			text += place (spot) + "wait\n" * 40 + "screenshot\n" + "wait\n" * 17 + "screenshot\nwait\n"		# (its styles have moved on)
			if mode == "enhanced":
				text += "r_lightinfo 4096\n"
		output, pictures, _ = run (args.build_dir / ("quake" if mode == "software" else "glquake"), args, case, text + "wait\necho FINISHED\ntoggleconsole\nquit\n", clock)
		folder = args.folder / name.replace (":", "_") / mode
		folder.mkdir (parents=True)
		for i, picture in enumerate (pictures):
			(folder / f"{i}{'.pcx' if mode == 'software' else '.tga'}").write_bytes (picture)
		lights = [line for line in output.splitlines () if re.match (r" *\d+ away: |enhanced light below|cloud skylight", line)]
		(folder / "lights.txt").write_text ("\n".join (lights) + "\n")
		return f"{name}, {mode}: {len (pictures)} pictures, {len (lights)} lines about light"
	with concurrent.futures.ThreadPoolExecutor (args.jobs) as pool:
		for line in pool.map (one, cases (args)):
			print (line)
	clock.unlink ()


def times (args):
	args.folder.mkdir (parents=True, exist_ok=True)
	out = {}
	for case in cases (args):
		name, mode = case
		if mode == "software" or "+" in name:
			continue
		text = begin (name, mode).replace (f"map {name}", f"host_cputime 1\nmap {name}")
		for spot in starts (name, find_map (name, args)):
			text += place (spot) + "wait\n" * 20 + "timerefresh\n" * 3
		output, _, memory = run (args.build_dir / "glquake", args, case, text + "echo FINISHED\ntoggleconsole\nquit\n", None)
		rates = [float (v) for v in re.findall (r"\(?([\d.]+) fps", output)]
		loads = {k.strip (): float (v) for k, v in re.findall (r"^CPU ms, ([^:\n]*(?:load|map)[^:\n]*): ([\d.]+)$", output, re.M)}
		bake = re.search (r"; (\d+) ms$", output, re.M)
		out[f"{name}, {mode}"] = {"frame ms": round (1000 / statistics.median (rates), 3), "bake ms": int (bake[1]) if bake else 0, "memory MB": memory, **loads}
		print (f"{name}, {mode}: {out[f'{name}, {mode}']}", flush=True)
	(args.folder / "times.json").write_text (json.dumps (out, indent=1))


def compare (args):
	failed = 0
	count = 0
	names = sorted ({p.relative_to (f) for f in (args.folder, args.other) for p in f.rglob ("*") if p.is_file () and p.suffix in (".tga", ".pcx", ".txt")})
	if not names:
		raise SystemExit ("nothing there to compare")
	for name in names:
		a, b = args.folder / name, args.other / name
		count += 1
		if not a.is_file () or not b.is_file ():
			print (f"FAIL {name} is only in one of them")
			failed += 1
			continue
		a, b = a.read_bytes (), b.read_bytes ()
		if a == b:
			continue
		failed += 1
		if name.suffix == ".tga" and len (a) == len (b):
			apart = [abs (x - y) for x, y in zip (a[18:], b[18:])]
			print (f"FAIL {name}: {sum (1 for v in apart if v) / len (apart):.2%} of it differs, by {max (apart)} at the most")
		else:
			print (f"FAIL {name} differs")
	print (f"{count - failed} of {count} the same")
	raise SystemExit (failed > 0)


def main ():
	parser = argparse.ArgumentParser (description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
	parser.add_argument ("what", choices=("capture", "times", "compare"))
	parser.add_argument ("folder", type=Path)
	parser.add_argument ("other", type=Path, nargs="?")
	parser.add_argument ("--data", type=Path)
	parser.add_argument ("--quake2", type=Path)
	parser.add_argument ("--quake3", type=Path)
	parser.add_argument ("--build-dir", type=Path, default=HERE / "build")
	parser.add_argument ("--jobs", type=int, default=min (6, os.cpu_count () or 1))
	parser.add_argument ("--timeout", type=float, default=150)
	args = parser.parse_args ()
	if args.what == "compare":
		if not args.other:
			parser.error ("compare needs two folders")
		compare (args)
	if not args.data:
		parser.error ("--data is needed")
	for name in ("folder", "data", "quake2", "quake3", "build_dir"):
		if getattr (args, name):
			setattr (args, name, getattr (args, name).resolve ())
	(capture if args.what == "capture" else times) (args)


if __name__ == "__main__":
	main ()
