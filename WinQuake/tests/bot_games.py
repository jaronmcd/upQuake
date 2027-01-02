# Copyright (C) 2026 the upQuake developers
#
# This program is free software; you can redistribute it and/or modify it
# under the terms of the GNU General Public License as published by the Free
# Software Foundation; either version 2 of the License, or (at your option)
# any later version.  It is distributed WITHOUT ANY WARRANTY; see LICENSE.

"""What soak_test.py and train_bots.py share: finding the games' levels, and
running glquake in a folder of its own by commands in a file there."""

import ctypes
import hashlib
import json
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import threading
import zipfile

HERE = Path (__file__).resolve ().parent.parent
WINDOWS = sys.platform == "win32"
SECOND = 72					# frames
ROUTE = 56					# bytes a learned route takes in a file
SAVING = 60					# seconds between copies of what's been learned
PERIOD = 3					# minutes of a match that a bot's character is judged on (PeriodSeconds)
FAST = "r_norefresh 1\nhost_framerate 0.0138889\n"		# as fast as it'll go, without drawing the level
stopping = threading.Event ()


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
	(folder / "commands.cfg").write_text (commands, encoding="ascii")
	command = [str (args.exe), "-basedir", str (args.data), "-quake2dir", str (args.quake2), "-quake3dir", str (args.quake3), "-userdir", str (user),
		"-condebug", "-noudp", "-nojoy", "-window", "-width", str (width), "-height", str (height), *more, "+exec", "commands.cfg"]
	env = dict (os.environ)
	if not WINDOWS and args.headless:
		env.update (SDL_VIDEODRIVER="offscreen", SDL_AUDIODRIVER="dummy")
	game = subprocess.Popen (command, cwd=args.exe.parent, env=env, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
		creationflags=0x200 if WINDOWS else 0, start_new_session=not WINDOWS)	# Ctrl+C is for this script, which ends them
	if getattr (args, "job", None):
		ctypes.windll.kernel32.AssignProcessToJobObject (ctypes.c_void_p (args.job), ctypes.c_void_p (int (game._handle)))
	return game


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


def together ():
	"""A Windows job that ends the games however this ends, its window closed or its process killed"""
	class Limits (ctypes.Structure):
		_fields_ = [("times", ctypes.c_int64 * 2), ("flags", ctypes.c_uint32), ("sizes", ctypes.c_size_t * 2), ("active", ctypes.c_uint32),
			("affinity", ctypes.c_size_t), ("classes", ctypes.c_uint32 * 2), ("io", ctypes.c_uint64 * 6), ("memory", ctypes.c_size_t * 4)]
	kernel = ctypes.windll.kernel32
	kernel.CreateJobObjectW.restype = ctypes.c_void_p
	job = kernel.CreateJobObjectW (None, None)
	limits = Limits (flags=0x2000)		# JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE
	if not kernel.SetInformationJobObject (ctypes.c_void_p (job), 9, ctypes.byref (limits), ctypes.sizeof (limits)):
		return None
	return job
