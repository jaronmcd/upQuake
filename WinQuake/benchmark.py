#!/usr/bin/env python3
# Copyright (C) 2026 the upQuake developers
#
# This program is free software; you can redistribute it and/or modify it
# under the terms of the GNU General Public License as published by the Free
# Software Foundation; either version 2 of the License, or (at your option)
# any later version.  It is distributed WITHOUT ANY WARRANTY; see LICENSE.
#
"""benchmark.py -- the frame rate, and where the time goes, measured the same way each time

  python3 benchmark.py --data <Quake folder> [--out <folder>] [options]

  --data <folder>      the Quake install whose Id1 holds PAK0.PAK, PAK1.PAK
                       (and any further paks, linked in the same way)
  --exe <file>         the game (build/glquake, or build/win/glquake.exe)
  --out <folder>       where the test game, the logs and the report go
                       (benchmark-<date>-<time> in the current folder)
  --cases <list>       demo1,demo3,burst,bake (all four)
  --sizes <list>       480x270,1920x1080
  --repeats <n>        runs of each case at each size (3)
  --no-reference       leave out the runs with r_enhanced 0
  --window <frames>    frames to each print of host_cputime and r_gputime (60)
  --gpu-runs <n>       runs of each timedemo with r_gputime, for the GPU's
                       passes (1); their frame rate isn't counted
  --no-timers          host_cputime and r_gputime off (the frame rate alone)
  --set <name> <value> a setting for every run (as often as needed)
  --timeout <seconds>  the longest a run may take (300)
  --windowed           run in a window (the default on macOS and Windows)

Each invocation stages its own game in a session directory under --out.
Id1 holds links to the data's paks (copies where links can't be made), and
each run gets the same config.cfg and a fresh autoexec.cfg for the case.
Runs use -novsync and go round the cases, sizes and settings before repeating.
Linux defaults to SDL's offscreen video and dummy sound. macOS benchmarks
disable high-DPI window scaling so the requested size is measured in pixels.

The cases:
  demo1, demo3  timedemo of id's demos: demo1 indoors, demo3 outdoors with
                the sun
  burst         the ragdoll review's three-body rocket blast with gibbing
                (cl_ragreview corpseblast subject soldier gib), at Quake's
                usual 72 frames a second: a busy burst of effects (with
                r_enhanced 1 only: the review needs the ragdolls)
  bake          dm3 loaded, then its light baked again three times (r_rebake)

host_cputime costs a timedemo nothing that shows.  r_gputime reads each
frame's stamps three frames later, as the engine already waits for the GPU
to keep within three frames of it, so it costs no more than the runs vary;
still, the timedemos' frame rates and CPU times come from runs without it,
and the GPU's passes from runs of their own (--gpu-runs).

Each session keeps its reports and the console logs (runs/<run>/qconsole.log),
scripts and command lines. The top-level reports are convenience copies.
The session directory holds the matching files when invocations share --out.
Frames are timed apart from a map
loading and the bake (those print their own times, and the engine keeps
their frames out of host_cputime's); the window of frames just after a
load, while everything is drawn for the first time, is reported apart too.
The settings in effect are read back from the log (cvarlist) and checked
against those asked for, with the size of the video mode, vsync and
whether the GPU could be timed.  report.md sums it up: the median of the
valid repeats and their range for the frame rate, and the average, worst and
slow frames and the parts of the frame. results.json holds the raw numbers
and diagnostics for every run. If the driver refuses the vsync setting,
otherwise valid runs are reported separately.
"""

import argparse
import datetime
import hashlib
import json
import os
import platform
import re
import shutil
import signal
import statistics
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname (os.path.abspath (__file__))
WINDOWS = sys.platform.startswith ("win")
MACOS = sys.platform == "darwin"

TEST_CONFIG = "// the benchmark's settings: Quake's own (default.cfg), nothing saved\n"

CASES = ("demo1", "demo3", "burst", "bake")
REBAKES = 3
VSYNC_REFUSED = "vsync couldn't be turned off"
CASE_TITLES = {
	"demo1": "timedemo demo1 (indoors)",
	"demo3": "timedemo demo3 (outdoors, the sun)",
	"burst": "the three-body rocket blast, gibbed (cl_ragreview)",
	"bake": "dm3 loaded and its light baked again (r_rebake)",
}

RE_FPS = re.compile (r"^(\d+) frames\s+([\d.]+) seconds\s+([\d.]+) fps")
RE_CPU = re.compile (r"^CPU ms over (\d+) frames: ([\d.]+) average, ([\d.]+) worst, (\d+) slow")
RE_PARTS = re.compile (r"^\s+average \(worst\): (.*)")
RE_PART = re.compile (r"([a-z]+) ([\d.]+) \(([\d.]+)\)")
RE_GPU = re.compile (r"^GPU ms: (.*)")
RE_GPUPASS = re.compile (r"([a-z ]+?) ([\d.]+)(?:,|$)")
RE_LOAD = re.compile (r"^CPU ms, the map loaded by the (server|client)[^:]*: ([\d.]+)")
RE_BAKE = re.compile (r"^Enhanced lighting: .*; (\d+) ms")
RE_BAKEPARTS = re.compile (r"^CPU ms, the bake: (.*)")
RE_MODE = re.compile (r"^Video mode (\d+)x(\d+)")
RE_SETTING = re.compile (r"^[* ] (\S+) \"(.*)\"$")


def say (*words, end="\n"):
	print (*words, end=end, flush=True)


def sha256 (path):
	h = hashlib.sha256 ()
	with open (path, "rb") as f:
		for block in iter (lambda: f.read (1 << 20), b""):
			h.update (block)
	return h.hexdigest ()


def git (*args):
	try:
		return subprocess.run (["git", "-C", HERE] + list (args), capture_output=True, text=True,
			check=True).stdout.strip ()
	except (OSError, subprocess.CalledProcessError):
		return None


def cpu_name ():
	if os.path.exists ("/proc/cpuinfo"):
		with open ("/proc/cpuinfo") as f:
			for line in f:
				if line.startswith ("model name"):
					return line.split (":", 1)[1].strip ()
	return platform.processor () or platform.machine ()


def find_paks (data):
	id1 = os.path.join (data, "id1")
	if not os.path.isdir (id1):
		with os.scandir (data) as entries:
			id1 = next ((entry.path for entry in entries if entry.name.lower () == "id1" and entry.is_dir ()), None)
		if id1 is None:
			sys.exit ("benchmark: no Id1 in %s" % data)
	available = {}
	for name in os.listdir (id1):
		key = name.lower ()
		if re.fullmatch (r"pak[0-9]+\.pak", key) and os.path.isfile (os.path.join (id1, name)):
			if name == key or key not in available:
				available[key] = name
	# Quake loads consecutive numbered PAKs, stopping at the first gap.
	paks = []
	for i in range (len (available)):
		name = available.get ("pak%d.pak" % i)
		if name is None:
			break
		paks.append (name)
	if not paks:
		sys.exit ("benchmark: no PAK0.PAK in %s" % id1)
	return id1, paks


def make_game (out, id1, paks):
	game = os.path.join (tempfile.mkdtemp (prefix="session-", dir=out), "game")
	gid1 = os.path.join (game, "Id1")
	os.makedirs (gid1)
	for name in paks:
		dest = os.path.join (gid1, name)
		try:
			os.symlink (os.path.join (id1, name), dest)
		except OSError:
			shutil.copy2 (os.path.join (id1, name), dest)
	return game


TIMEDEMOS = ("demo1", "demo3")


def asked (case, enhanced, args, gpu):
	"""The settings a run asks for, in order"""
	want = []
	if not args.no_timers:
		want += [("host_cputime", str (args.window)), ("r_gputime", str (args.window) if gpu else "0")]
	want += [("r_enhanced", str (enhanced))]
	if case == "burst":
		want += [("host_maxfps", "72")]		# Quake's own pace (a timedemo runs flat out whatever it is)
	return want + [(name, value) for name, value in args.set]


def script (case, enhanced, args, gpu):
	lines = ["%s \"%s\"" % (name, value) for name, value in asked (case, enhanced, args, gpu)]
	lines += ["echo benchmark settings", "cvarlist"]
	if case in TIMEDEMOS:
		lines += ["timedemo %s" % case]
	elif case == "burst":
		lines += ["cl_ragreview corpseblast subject soldier gib cycles 1 quit"]
	elif case == "bake":
		lines += ["map dm3"] + ["wait"] * 150
		lines += ["echo benchmark rebakes"]
		for _ in range (REBAKES):
			lines += ["r_rebake"] + ["wait"] * 50
		lines += ["echo benchmark done"]
	return "\n".join (lines) + "\n"


def finished (case, log):
	if case in TIMEDEMOS:
		return any (RE_FPS.match (line) for line in log)
	if case == "burst":
		return any (line.startswith ("Ragdoll review ended") for line in log)
	return any (line.startswith ("benchmark done") for line in log)


def read_log (path):
	try:
		with open (path, "r", errors="replace") as f:
			return f.read ().splitlines ()
	except OSError:
		return []


def stop (proc):
	if proc.poll () is not None:
		return
	try:
		proc.send_signal (signal.CTRL_BREAK_EVENT if WINDOWS else signal.SIGTERM)
		proc.wait (10)
	except (OSError, subprocess.TimeoutExpired, ValueError):
		proc.kill ()
		proc.wait ()


def run_one (args, game, case, size, enhanced, number, gpu):
	name = "%s-%dx%d-%s-%d%s" % (case, size[0], size[1], "enhanced" if enhanced else "classic", number,
		"-gpu" if gpu and case in TIMEDEMOS else "")
	rundir = os.path.join (os.path.dirname (game), "runs", name)
	os.makedirs (rundir, exist_ok=True)
	gid1 = os.path.join (game, "Id1")
	# a new folder each run, which starts from the config.cfg given here
	user = os.path.join (rundir, "user")
	shutil.rmtree (user, ignore_errors=True)
	log = os.path.join (user, "quake", "id1", "qconsole.log")
	auto = script (case, enhanced, args, gpu)
	for fname, text in (("config.cfg", TEST_CONFIG), ("autoexec.cfg", auto)):
		with open (os.path.join (gid1, fname), "w") as f:
			f.write (text)
		with open (os.path.join (rundir, fname), "w") as f:
			f.write (text)
	command = [args.exe, "-basedir", game, "-userdir", user, "-condebug", "-noudp", "-width", str (size[0]), "-height", str (size[1]), "-novsync"]
	env = dict (os.environ)
	if not args.windowed:
		env["SDL_VIDEODRIVER"] = "offscreen"
		env["SDL_AUDIODRIVER"] = "dummy"
	if MACOS:
		env["SDL_VIDEO_HIGHDPI_DISABLED"] = "1"
	with open (os.path.join (rundir, "command.txt"), "w") as f:
		f.write (" ".join (command) + "\n")
		for var in ("SDL_VIDEODRIVER", "SDL_AUDIODRIVER", "SDL_VIDEO_HIGHDPI_DISABLED"):
			if var in env:
				f.write ("%s=%s\n" % (var, env[var]))

	say ("  %s" % name)
	start = time.monotonic ()
	with open (os.path.join (rundir, "out.txt"), "w") as out:
		flags = subprocess.CREATE_NEW_PROCESS_GROUP if WINDOWS else 0
		proc = subprocess.Popen (command, cwd=HERE, env=env, stdin=subprocess.DEVNULL, stdout=out, stderr=subprocess.STDOUT,
			creationflags=flags)
		timedout = True
		try:
			while time.monotonic () - start < args.timeout:
				if proc.poll () is not None:
					timedout = False
					break
				if finished (case, read_log (log)):
					timedout = False
					time.sleep (0.5)		# what's printed with it
					break
				time.sleep (0.25)
			exit_code = proc.poll ()
		finally:
			stop (proc)
	lines = read_log (log)
	if os.path.exists (log):
		shutil.move (log, os.path.join (rundir, "qconsole.log"))
	result = parse (case, lines)
	result.update ({"name": name, "case": case, "size": list (size), "enhanced": enhanced, "repeat": number, "gpu_run": gpu,
		"seconds": round (time.monotonic () - start, 1), "timed_out": timedout, "finished": finished (case, lines),
		"exit_code": exit_code})
	result["problems"] = check (args, result, size, enhanced)
	return result


def parse (case, lines):
	"""What a run's log says: the settings read back, the hardware, the frame
	rate, the windows of frame times (each marked if it's the first after a
	load), the GPU's, the loads and the bakes"""
	r = {"settings": {}, "gl": {}, "mode": None, "vsync_refused": False, "gpu_untimed": False,
		"fps": None, "frames": None, "cpu": [], "gpu": [], "loads": [], "bakes": [], "rebakes": [], "bakeparts": []}
	in_settings = False
	after_load = False		# a load since the last window of frames
	gpu_after_load = False	# and since the last of the GPU's
	ended = False			# the case's own end (the demo's or the review's)
	rebaking = False
	pending = None
	for line in lines:
		if line.startswith ("benchmark settings"):
			in_settings = True
			continue
		if line.rstrip () == "benchmark rebakes":
			rebaking = True
		if line.rstrip () == "benchmark done":
			ended = True
		if in_settings:
			m = RE_SETTING.match (line)
			if m:
				r["settings"][m.group (1)] = m.group (2)
				continue
			in_settings = False
		for key in ("GL_VENDOR", "GL_RENDERER", "GL_VERSION"):
			if line.startswith (key + ":"):
				r["gl"][key] = line.split (":", 1)[1].strip ()
		m = RE_MODE.match (line)
		if m and not r["mode"]:
			r["mode"] = [int (m.group (1)), int (m.group (2))]
		if line.startswith ("Couldn't set vsync"):
			r["vsync_refused"] = True
		if line.startswith ("r_gputime: this OpenGL can't time the GPU"):
			r["gpu_untimed"] = True
		m = RE_LOAD.match (line)
		if m:
			r["loads"].append ({"by": m.group (1), "ms": float (m.group (2))})
			after_load = gpu_after_load = True
		m = RE_BAKE.match (line)
		if m:
			ms = int (m.group (1))
			r["bakes"].append (ms)
			if rebaking:
				r["rebakes"].append (ms)
			after_load = gpu_after_load = True
		m = RE_BAKEPARTS.match (line)
		if m:
			r["bakeparts"].append ({k.strip (): float (v) for k, v in
				(p.rsplit (" ", 1) for p in m.group (1).split (", "))})
		m = RE_FPS.match (line)
		if m:
			r["frames"], r["demo_seconds"], r["fps"] = int (m.group (1)), float (m.group (2)), float (m.group (3))
			ended = True
		if line.startswith ("Ragdoll review ended"):
			ended = True
		m = RE_CPU.match (line)
		if m:
			pending = {"frames": int (m.group (1)), "average": float (m.group (2)), "worst": float (m.group (3)),
				"slow": int (m.group (4)), "first_after_load": after_load, "in_case": not ended, "parts": {}}
			r["cpu"].append (pending)
			after_load = False
			continue
		m = RE_PARTS.match (line)
		if m and pending is not None:
			pending["parts"] = {p: {"average": float (a), "worst": float (w)} for p, a, w in RE_PART.findall (m.group (1))}
		pending = None
		m = RE_GPU.match (line)
		if m:
			passes = {k.strip (): float (v) for k, v in RE_GPUPASS.findall (m.group (1))}
			r["gpu"].append ({"passes": passes, "in_case": not ended, "first_after_load": gpu_after_load})
			gpu_after_load = False
	return r


def check (args, r, size, enhanced):
	"""What wasn't as asked for, from the log"""
	problems = []
	for name, value in asked (r["case"], enhanced, args, r["gpu_run"]):
		got = r["settings"].get (name)
		if got is None:
			problems.append ("%s not in the log's settings" % name)
		elif got != value and not (re.fullmatch (r"-?[\d.]+", got) and re.fullmatch (r"-?[\d.]+", value)
			and float (got) == float (value)):
			problems.append ("%s was %s, not %s" % (name, got, value))
	if r["mode"] != list (size):
		problems.append ("the video mode was %s, not %dx%d" % (r["mode"], size[0], size[1]))
	if r["vsync_refused"]:
		problems.append (VSYNC_REFUSED)
	if r.get ("timed_out"):
		problems.append ("timed out")
	if r.get ("exit_code"):
		problems.append ("game exited with status %d" % r["exit_code"])
	if not r.get ("finished"):
		problems.append ("the case didn't finish")
	if r["case"] in TIMEDEMOS and r["fps"] is None:
		problems.append ("no timedemo result")
	if r["case"] == "bake" and len (r["rebakes"]) != REBAKES:
		problems.append ("expected %d rebakes, got %d" % (REBAKES, len (r["rebakes"])))
	return problems


def play_windows (r):
	"""The windows of frame times in the case itself, those just after a load
	left out"""
	return [w for w in r["cpu"] if w["in_case"] and not w["first_after_load"]]


def summarise_run (r):
	s = {}
	windows = play_windows (r)
	if windows:
		frames = sum (w["frames"] for w in windows)
		s["cpu_average"] = sum (w["average"] * w["frames"] for w in windows) / frames
		s["cpu_worst"] = max (w["worst"] for w in windows)
		s["cpu_slow"] = sum (w["slow"] for w in windows)
		s["cpu_frames"] = frames
		busiest = max (windows, key=lambda w: w["average"])
		s["cpu_busiest"] = busiest["average"]
		parts = {}
		for w in windows:
			for p, v in w["parts"].items ():
				parts.setdefault (p, [0.0, 0.0])
				parts[p][0] += v["average"] * w["frames"]
				parts[p][1] = max (parts[p][1], v["worst"])
		s["cpu_parts"] = {p: {"average": a / frames, "worst": wst} for p, (a, wst) in parts.items ()}
	first = [w for w in r["cpu"] if w["first_after_load"]]
	if first:
		s["first_after_load_worst"] = max (w["worst"] for w in first)
	gpu = [g for g in r["gpu"] if g["in_case"] and not g["first_after_load"]]
	if gpu:
		names = gpu[0]["passes"].keys ()
		s["gpu"] = {p: statistics.mean (g["passes"].get (p, 0) for g in gpu) for p in names}
	s["loads"] = {by: [l["ms"] for l in r["loads"] if l["by"] == by] for by in ("server", "client")}
	s["bakes"] = r["bakes"]
	s["rebakes"] = r["rebakes"]
	return s


def med (values):
	values = [v for v in values if v is not None]
	return statistics.median (values) if values else None


def span (values):
	values = [v for v in values if v is not None]
	return (min (values), max (values)) if values else None


def fmt (v, digits=2):
	return "–" if v is None else ("%.*f" % (digits, v))


def report (args, setup, results):
	groups = {}
	for r in results:
		if any (problem != VSYNC_REFUSED for problem in r["problems"]):
			continue
		enhanced = "on" if r["enhanced"] else "off"
		if r["vsync_refused"]:
			enhanced += " (vsync unverified)"
		groups.setdefault ((r["case"], tuple (r["size"]), enhanced), []).append (r)
	out = []
	out.append ("# Benchmark, %s" % setup["date"])
	out.append ("")
	out.append ("- Build: %s%s, `%s` (sha256 %s…)" % (setup["git"]["commit"] or "?", " with changes" if setup["git"]["changed"] else "",
		setup["exe"]["path"], setup["exe"]["sha256"][:12]))
	out.append ("- Machine: %s; %s; %s" % (setup["cpu"], setup["gl"].get ("GL_RENDERER", "?"), setup["gl"].get ("GL_VERSION", "?")))
	out.append ("- System: %s" % setup["system"])
	out.append ("- Data: %s" % ", ".join ("%s (%d bytes, sha256 %s…)" % (p["name"], p["bytes"], p["sha256"][:12]) for p in setup["paks"]))
	out.append ("- Session files are in `%s/`." % setup["session"])
	out.append ("- Runs: %d of each, -novsync, %s; timers %s" % (args.repeats, "in a window" if args.windowed else "headless",
		"off" if args.no_timers else "every %d frames (r_gputime in the burst, the bake and %d run%s of each timedemo of its own)"
		% (args.window, args.gpu_runs, "" if args.gpu_runs == 1 else "s")))
	problems = [(r["name"], p) for r in results for p in r["problems"]]
	out.append ("- Settings checked from each log: %s" % ("as asked for" if not problems else "%d problems (below)" % len(problems)))
	out.append ("")

	out.append ("## Frame rate (timedemo)")
	out.append ("")
	out.append ("| case | size | enhanced | fps, median | range | each run |")
	out.append ("|---|---|---|---|---|---|")
	for (case, size, enh), rs in sorted (groups.items ()):
		if case not in TIMEDEMOS:
			continue
		fps = [r["fps"] for r in rs if not r["gpu_run"]]
		rng = span (fps)
		out.append ("| %s | %dx%d | %s | %s | %s | %s |" % (case, size[0], size[1], enh, fmt (med (fps), 1),
			"%.1f–%.1f" % rng if rng else "–", ", ".join (fmt (f, 1) for f in fps)))
	out.append ("")

	if not args.no_timers:
		out.append ("## Frame times on the CPU (ms; medians of the runs)")
		out.append ("")
		out.append ("Frames loading a map or baking are left out (they're under Loads), and so is the window just after a load, whose worst is given apart. Busiest: the window of %d frames with the highest average." % args.window)
		out.append ("")
		out.append ("| case | size | enhanced | average | worst | slow frames | busiest | first frames after a load, worst |")
		out.append ("|---|---|---|---|---|---|---|---|")
		for (case, size, enh), rs in sorted (groups.items ()):
			ss = [r["summary"] for r in rs if not (r["gpu_run"] and case in TIMEDEMOS)]
			if not any ("cpu_average" in s for s in ss):
				continue
			out.append ("| %s | %dx%d | %s | %s | %s | %s | %s | %s |" % (case, size[0], size[1], enh,
				fmt (med (s.get ("cpu_average") for s in ss), 3), fmt (med (s.get ("cpu_worst") for s in ss)),
				fmt (med (s.get ("cpu_slow") for s in ss), 0), fmt (med (s.get ("cpu_busiest") for s in ss), 3),
				fmt (med (s.get ("first_after_load_worst") for s in ss), 1)))
		out.append ("")
		out.append ("### The parts of the frame (ms, average (worst); medians of the runs)")
		out.append ("")
		for (case, size, enh), rs in sorted (groups.items ()):
			ss = [r["summary"] for r in rs if "cpu_parts" in r["summary"] and not (r["gpu_run"] and case in TIMEDEMOS)]
			if not ss:
				continue
			names = []
			for s in ss:
				names += [p for p in s["cpu_parts"] if p not in names]
			parts = []
			for p in names:
				a = med (s["cpu_parts"].get (p, {}).get ("average") for s in ss)
				w = med (s["cpu_parts"].get (p, {}).get ("worst") for s in ss)
				if a is not None and (a >= 0.0005 or (w or 0) >= 0.0005):
					parts.append ("%s %s (%s)" % (p, fmt (a, 3), fmt (w)))
			out.append ("- %s %dx%d, enhanced %s: %s" % (case, size[0], size[1], enh, ", ".join (parts)))
		out.append ("")
		out.append ("## The GPU's time over each pass (ms, average; medians of the runs)")
		out.append ("")
		untimed = [r["name"] for r in results if r["gpu_untimed"]]
		if untimed:
			out.append ("This OpenGL couldn't time the GPU (%d runs)." % len (untimed))
			out.append ("")
		for (case, size, enh), rs in sorted (groups.items ()):
			ss = [r["summary"] for r in rs if "gpu" in r["summary"]]
			if not ss:
				continue
			names = list (ss[0]["gpu"].keys ())
			out.append ("- %s %dx%d, enhanced %s: %s" % (case, size[0], size[1], enh,
				", ".join ("%s %s" % (p, fmt (med (s["gpu"].get (p) for s in ss), 3)) for p in names)))
		out.append ("")

	out.append ("## Loads and bakes (ms; median and range over the runs)")
	out.append ("")
	out.append ("| case | size | enhanced | loaded by the server | by the client | the bake at load | baked again (r_rebake) |")
	out.append ("|---|---|---|---|---|---|---|")
	for (case, size, enh), rs in sorted (groups.items ()):
		ss = [r["summary"] for r in rs]
		server = [v for s in ss for v in s["loads"]["server"]]
		client = [v for s in ss for v in s["loads"]["client"]]
		atload = [b for s in ss for b in s["bakes"][:len (s["bakes"]) - len (s["rebakes"])]]
		again = [b for s in ss for b in s["rebakes"]]
		def cell (vs):
			if not vs:
				return "–"
			lo, hi = span (vs)
			return "%s (%s–%s)" % (fmt (med (vs), 0), fmt (lo, 0), fmt (hi, 0))
		out.append ("| %s | %dx%d | %s | %s | %s | %s | %s |" % (case, size[0], size[1], enh,
			cell (server), cell (client), cell (atload), cell (again)))
	out.append ("")

	out.append ("## Problems")
	out.append ("")
	if problems:
		for name, p in problems:
			out.append ("- %s: %s" % (name, p))
	else:
		out.append ("None: every run finished, with the settings, size and vsync asked for.")
	differing = setup.get ("settings_differing")
	if differing:
		out.append ("")
		out.append ("Settings that differed between runs other than those asked for: %s" % ", ".join (differing))
	out.append ("")
	return "\n".join (out)


def main ():
	ap = argparse.ArgumentParser (description="the frame rate, and where the time goes, measured the same way each time",
		usage="benchmark.py --data <Quake folder> [options] (see the top of the script)")
	ap.add_argument ("--data", required=True)
	ap.add_argument ("--exe")
	ap.add_argument ("--out")
	ap.add_argument ("--cases", default=",".join (CASES))
	ap.add_argument ("--sizes", default="480x270,1920x1080")
	ap.add_argument ("--repeats", type=int, default=3)
	ap.add_argument ("--no-reference", action="store_true")
	ap.add_argument ("--window", type=int, default=60)
	ap.add_argument ("--gpu-runs", type=int, default=1)
	ap.add_argument ("--no-timers", action="store_true")
	ap.add_argument ("--set", nargs=2, action="append", default=[], metavar=("NAME", "VALUE"))
	ap.add_argument ("--timeout", type=float, default=300)
	ap.add_argument ("--windowed", action="store_true")
	args = ap.parse_args ()
	args.windowed = args.windowed or WINDOWS or MACOS

	if not args.exe:
		args.exe = os.path.join (HERE, "build", "win", "glquake.exe") if WINDOWS else os.path.join (HERE, "build", "glquake")
	args.exe = os.path.abspath (args.exe)
	if not os.path.isfile (args.exe):
		sys.exit ("benchmark: no game at %s: build it with make glquake, or give --exe" % args.exe)
	cases = [c.strip () for c in args.cases.split (",") if c.strip ()]
	for c in cases:
		if c not in CASES:
			sys.exit ("benchmark: no case \"%s\" (%s)" % (c, ", ".join (CASES)))
	sizes = []
	for s in args.sizes.split (","):
		m = re.fullmatch (r"\s*(\d+)x(\d+)\s*", s)
		if not m:
			sys.exit ("benchmark: a size is WxH, not \"%s\"" % s)
		sizes.append ((int (m.group (1)), int (m.group (2))))
	if args.window < 10 or args.window > 300:
		sys.exit ("benchmark: --window is 10 to 300 frames")
	if not args.out:
		args.out = "benchmark-" + datetime.datetime.now ().strftime ("%Y%m%d-%H%M%S")
	args.out = os.path.abspath (args.out)
	os.makedirs (args.out, exist_ok=True)

	id1, paks = find_paks (os.path.abspath (args.data))
	game = make_game (args.out, id1, paks)
	staged_paks = [os.path.join (game, "Id1", name) for name in paks]
	session = os.path.dirname (game)
	commit = git ("rev-parse", "HEAD")
	setup = {
		"date": datetime.datetime.now ().strftime ("%Y-%m-%d %H:%M"),
		"git": {"commit": commit[:10] if commit else None, "branch": git ("rev-parse", "--abbrev-ref", "HEAD"),
			"changed": bool (git ("status", "--porcelain", "--untracked-files=no"))},
		"exe": {"path": args.exe, "sha256": sha256 (args.exe)},
		"session": os.path.basename (session),
		"cpu": cpu_name (),
		"system": platform.platform (),
		"paks": [{"name": os.path.basename (path), "bytes": os.path.getsize (path), "sha256": sha256 (path)}
			for path in staged_paks],
		"test_config": TEST_CONFIG,
		"cases": cases, "sizes": [list (s) for s in sizes], "repeats": args.repeats,
		"window": None if args.no_timers else args.window, "settings_asked": args.set,
		"reference": not args.no_reference, "headless": not args.windowed,
	}
	say ("benchmark: %s into %s" % (", ".join (cases), session))

	# round them all before repeating; the timedemos' GPU runs last
	plan = []
	enhanced = [1] if args.no_reference else [1, 0]
	for number in range (1, args.repeats + 1):
		for case in cases:
			for size in sizes:
				for enh in enhanced:
					if case == "burst" and not enh:
						continue
					plan.append ((case, size, enh, number, case not in TIMEDEMOS and not args.no_timers))
	if not args.no_timers:
		for number in range (1, args.gpu_runs + 1):
			for case in [c for c in cases if c in TIMEDEMOS]:
				for size in sizes:
					for enh in enhanced:
						plan.append ((case, size, enh, number, True))
	results = []
	for i, (case, size, enh, number, gpu) in enumerate (plan):
		say ("[%d/%d]" % (i + 1, len (plan)), end="")
		r = run_one (args, game, case, size, enh, number, gpu)
		r["summary"] = summarise_run (r)
		results.append (r)
		for p in r["problems"]:
			say ("    problem: %s" % p)
		if r["fps"] and not r["problems"]:
			say ("    %.1f fps%s" % (r["fps"], " (r_gputime on: not counted)" if gpu else ""))

	setup["gl"] = next ((r["gl"] for r in results if r["gl"]), {})
	# settings that differ between runs other than those each run asked for
	# (cmdline holds -width and -height, whose mode is checked on its own)
	vary = {"r_enhanced", "host_maxfps", "r_gputime", "cmdline"} | {n for n, _ in args.set}
	keys = set ().union (*(r["settings"].keys () for r in results)) - vary
	setup["settings_differing"] = sorted (k for k in keys if len ({r["settings"].get (k) for r in results}) > 1)
	setup["settings"] = next ((r["settings"] for r in results if r["settings"]), {})

	text = report (args, setup, results)
	for name, data in (("results.json", json.dumps ({"setup": setup, "runs": results}, indent=1)), ("report.md", text)):
		path = os.path.join (session, name)
		with open (path, "w", encoding="utf-8") as f:
			f.write (data)
		shutil.copyfile (path, path + ".latest")
		os.replace (path + ".latest", os.path.join (args.out, name))
	say ("")
	say (text)


if __name__ == "__main__":
	main ()
