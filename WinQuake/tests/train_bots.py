#!/usr/bin/env python3
# Copyright (C) 2026 the upQuake developers
#
# This program is free software; you can redistribute it and/or modify it
# under the terms of the GNU General Public License as published by the Free
# Software Foundation; either version 2 of the License, or (at your option)
# any later version.  It is distributed WITHOUT ANY WARRANTY; see LICENSE.

"""Trains upQuake's bots for as many hours as you give it, and goes on from there
the next time. Four games play at once, as fast as they'll go, each with 15
characters of its own, so nearly all of them play all the time. After a few
matches the games start afresh with other lineups, on the levels played least and then those known least.
What's learned is saved every minute: stop it by closing any of the games'
windows or its own, with Ctrl+C in its own, or with a file named STOP in its folder. docs/bot-training.md says more."""

import argparse
import ctypes
import json
import os
from pathlib import Path
import random
import re
import shutil
import signal
import sys
import threading
import time
import zipfile

sys.path[:0] = [str (Path (__file__).resolve ().parent), str (Path (__file__).resolve ().parent.parent / "bots/tools")]
import overnight as night
import teach_brain as brain

BOTS = night.HERE / "bots"
GAMES = 4					# 16 characters are Quake's and 16 Quake II's: four each a game
KINDS = ("quake", "quake2", "quake3", "quake3")		# each bot's in turn: of 15, 4, 4 and 7
SEATS = {"quake": 4, "quake2": 4, "quake3": 7}
SETTLE = 25					# real seconds for the bots to work out a level and join
ENOUGH = 200				# periods a character is judged on before its style is shared


def read_json (file, otherwise):
	try:
		return json.loads (file.read_bytes ())
	except (OSError, ValueError):
		return otherwise


def write_json (file, what):
	new = file.with_suffix (".new")
	new.write_text (json.dumps (what, indent=1), encoding="utf-8")
	os.replace (new, file)


def roster (quake3):
	"""Every character's name, by game, as QuakeBotCharacters.cpp has them"""
	text = (BOTS / "QuakeBotCharacters.cpp").read_text (encoding="utf-8")
	names = re.findall (r'^\s*\{TEXT\("([^"]+)"\), \{', text[text.index ("FCharacter Characters["):text.index ("const TCHAR* const Weapons[]")], re.M)
	assert len (names) == 32, "QuakeBotCharacters.cpp isn't laid out as this expects"
	arena = []
	for pak in sorted ((night.child (quake3, "baseq3")).glob ("*.[pP][kK]3")):
		with zipfile.ZipFile (pak) as files:
			for file in files.namelist ():
				if file.lower () == "scripts/bots.txt":
					arena = re.findall (r'^\s*name\s+"?(\w{1,15})"?\s*$', files.read (file).decode ("latin-1"), re.M)
	known = {name.lower () for name in names}
	return {"quake": names[:16], "quake2": names[16:], "quake3": [name for name in arena if name.lower () not in known][:32]}


def lineups (names, profiles):
	"""Four lineups with nobody in two, of those who have played least"""
	def played (name):
		return read_json (profiles / (name + ".json"), {}).get ("career", {}).get ("deciseconds", 0)
	lots = [[] for _ in range (GAMES)]
	for kind, seats in SEATS.items ():
		chosen = sorted (names[kind], key=lambda name: (played (name), random.random ()))[:seats * GAMES]
		random.shuffle (chosen)
		for i, name in enumerate (chosen):
			lots[i % GAMES].append (name)
	return lots


def played (output, share):
	"""The levels of those that bots really played to the end, and those that were gone through without it.
	A level the game won't play is passed over, and the one before goes on under its commands"""
	parts = re.split (r"^PLAYED *$", output, flags=re.M)
	done, not_done = [], []
	for level, part, after in zip (share, parts, parts[1:]):
		loaded = re.findall (r"^SpawnServer: (\S+)", part, re.M)
		status = re.search (r"^(\S+): \d+ bots, (\d+) in play", after, re.M)
		there = status and status[1].lower () == level.lower () and int (status[2]) > 0
		(done if loaded and loaded[-1].lower () == level.lower () and there else not_done).append (level)
	return done, not_done


class Trainer:
	def __init__ (self, args, say):
		self.args, self.say = args, say
		self.learned, self.profiles = args.home / "learned", args.home / "profiles"
		self.playing = []			# (user folder, its levels, its characters) of each game under way
		self.saving = threading.Lock ()
		self.refused = set ()
		self.state_file = args.home / "state.json"
		self.state = read_json (self.state_file, {})
		self.state.setdefault ("levels", {})		# matches played on each
		self.state.setdefault ("failed", {})		# and those that came to nothing
		self.state.setdefault ("hours", 0)

	def save (self):
		"""What the games under way have learned, each level and character from the one game that has it"""
		with self.saving:
			for user, levels, names in self.playing:
				stems = {"map-" + level.replace (":", "@") for level in levels}
				for file in night.memory_in (user).glob ("*.qbnm"):
					if file.stem.split ("@player")[0] in stems and self.fits (file):
						night.copy_sound ([file], self.learned)
				night.copy_sound ([night.profiles_in (user) / (name + ".json") for name in names], self.profiles)

	def fits (self, file):
		"""Not if it's for another version of the level than what's known: that would be lost"""
		old = self.learned / file.name
		try:
			if old.exists ():
				new, known = brain.read (file), brain.read (old)
				if (new[1], new[3]) != (known[1], known[3]):
					self.refused.add (file.stem)
					return False
			return True
		except (OSError, ValueError):
			return False			# caught half written: the next time will do

	def keep_saving (self):
		last = time.monotonic ()
		while True:
			time.sleep (1)
			if (self.args.home / "STOP").exists ():
				night.stopping.set ()
			if time.monotonic () - last >= night.SAVING:
				self.save ()
				last = time.monotonic ()

	def totals (self):
		styles = [night.evolution (read_json (file, {}).get ("career", {})) for file in self.profiles.glob ("*.json")]
		return sum (style["periods"] for style in styles), sum (style["accepted"] for style in styles)

	def stint (self, number, levels, names, until):
		"""Four games with their own levels and characters. Whether it got anywhere"""
		args = self.args
		def known (level):
			return sum (file.stat ().st_size for file in self.learned.glob ("map-" + level.replace (":", "@") + "*.qbnm") if file.stem.split ("@player")[0] == "map-" + level.replace (":", "@"))
		# In turn, and of those played as often, the ones with the most left to learn
		order = sorted (levels, key=lambda level: (self.state["levels"].get (level, 0) + self.state["failed"].get (level, 0), known (level), random.random ()))[:GAMES * args.matches]
		random.shuffle (order)
		shares = [share for share in (order[i::GAMES] for i in range (GAMES)) if share]
		lots = lineups (names, self.profiles)
		games, began, before = [], time.monotonic (), self.totals ()
		seconds = round (args.minutes * 60)
		with self.saving:
			self.playing = []
		limit = min (until, began + args.matches * (args.minutes * 60 + 120))		# no slower than it's played
		try:
			for i, share in enumerate (shares):
				user = args.home / "games" / f"game{i + 1}"
				shutil.rmtree (user, ignore_errors=True)
				stems = {"map-" + level.replace (":", "@") for level in share}
				night.copy_sound ([file for file in self.learned.glob ("*.qbnm") if file.stem.split ("@player")[0] in stems], night.memory_in (user))
				night.copy_sound ([self.profiles / (name + ".json") for name in lots[i]], night.profiles_in (user))
				text = ("debugmode 0\ndeveloper 1\nskill 3\ngameplay quake2\nsv_maprotation normal\nsv_botprofiles 2\nsv_botmemory 2\nsv_botlearning 1\n"
					f"sv_botgameplay \"{' '.join (KINDS)}\"\nfraglimit 0\ntimelimit 0\n" + night.FAST + night.CLOCK)
				for level in share:
					text += (f"botmatch 15 {level} spectate\nhost_maxfps {night.SECOND}\n" + night.play (SETTLE) + "host_maxfps 0\n"
						+ night.play (seconds) + "echo PLAYED\nbotstatus\n")
				game = night.start (args, user, text + "disconnect\necho LEARNED\ntoggleconsole\nquit\n", 320, 240, "-nosound", "-novsync",
					"-QuakeBotCharacters=" + ",".join (lots[i]))
				if args.job:
					ctypes.windll.kernel32.AssignProcessToJobObject (ctypes.c_void_p (args.job), ctypes.c_void_p (int (game._handle)))
				games.append (game)
				with self.saving:
					self.playing.append ((user, share, lots[i]))
			while any (game.poll () is None for game in games) and time.monotonic () < limit and not night.stopping.is_set ():
				time.sleep (0.5)
				for game, (user, _, _) in zip (games, self.playing):
					if game.poll () == 0 and "LEARNED" not in night.log_of (user):
						self.say ("A game's window was closed, so that's the end of it.")
						night.stopping.set ()
						break
		finally:
			hung = [game.poll () is None for game in games]
			states = [night.end (game) for game in games]
			self.save ()
		matches, over = 0, night.stopping.is_set () or time.monotonic () >= until
		for i, (user, share, _) in enumerate (self.playing):
			output = night.log_of (user)
			done, not_done = played (output, share)
			matches += len (done)
			for level in done:
				self.state["levels"][level] = self.state["levels"].get (level, 0) + 1
			if not_done:
				self.say (f"  PROBLEM: no bots played on {', '.join (not_done)}, so that isn't counted")
			if "LEARNED" not in output and not over:
				where = share[min (len (done) + len (not_done), len (share) - 1)]
				not_done.append (where)		# others get their turn first
				self.say (f"  PROBLEM: game {i + 1} {'stopped' if hung[i] else 'ended, exit status ' + night.code (states[i])} on {where}")
			for level in not_done:
				self.state["failed"][level] = self.state["failed"].get (level, 0) + 1
			if not_done:
				kept = args.home / "logs" / f"{time.strftime ('%Y%m%d-%H%M%S')}-game{i + 1}.log"
				kept.parent.mkdir (exist_ok=True)
				kept.write_text (output, encoding="latin-1")
				self.say (f"    see {kept}")
			for level in sorted (set (re.findall (r"^Bot memory (\S+): stale cache", output, re.M))):
				self.say (f"  PROBLEM: what was known of {level} isn't for this version of it, and was kept as it was")
		took = time.monotonic () - began
		self.state["hours"] += took / 3600
		write_json (self.state_file, self.state)
		now = self.totals ()
		self.say (f"Round {number}: {matches} matches in {took / 60:.0f} minutes, {matches * args.minutes * 60 / max (1, took):.0f} times as fast as watching; "
			f"{now[0] - before[0]} judgements, {now[1] - before[1]} changes of style kept; {night.routes (self.learned)} routes")
		return matches > 0 or over

	def train (self, until):
		args = self.args
		levels = args.levels or night.arenas (args.data, args.quake2, args.quake3)
		names = roster (args.quake3)
		self.say (f"{len (levels)} levels, {sum (map (len, names.values ()))} characters, {args.minutes:g}-minute matches. {self.state['hours']:.1f} hours of training before this.")
		threading.Thread (target=self.keep_saving, daemon=True).start ()
		number = failed = 0
		while time.monotonic () < until - 60 and not night.stopping.is_set ():
			number += 1
			failed = 0 if self.stint (number, levels, names, until) else failed + 1
			if failed == 3:
				self.say ("PROBLEM: three rounds in a row went wrong, so that's the end of it.")
				break

	def report (self):
		for file in sorted (self.profiles.glob ("*.json")):
			career = read_json (file, {}).get ("career")
			if career:
				now = night.evolution (career)
				self.say (f"  {file.stem:12} {career['deciseconds'] / 36000:5.1f} hours played, judged {now['periods']} times, {now['accepted']} changes of style kept")
		for name in sorted (self.refused):
			self.say (f"  PROBLEM: {name} was learned on another version of its level, and left out")


def install (home):
	"""Into this player's own game, whose bots are kept beside them first"""
	mine = night.own_folder ()
	bots = mine / "quake" / "id1" / "bots"
	if bots.is_dir ():
		kept = mine / ("bots-backup-" + time.strftime ("%Y-%m-%d-%H%M%S"))
		shutil.copytree (bots, kept)
		print (f"Your bots as they were: {kept}")
	night.copy_sound ((home / "learned").glob ("*.qbnm"), night.memory_in (mine))
	night.copy_sound ((home / "profiles").glob ("*.json"), night.profiles_in (mine))
	print ("Your game has the trained bots.")


def share (home):
	"""Into the repository, for everyone: then build, try it and commit"""
	brain.teach (home / "learned", brain.BRAIN)
	file = BOTS / "QuakeBotLearnedStyles.inl"
	text = file.read_bytes ().decode ("utf-8")
	newline = "\r\n" if "\r\n" in text else "\n"
	text = text.replace ("\r\n", "\n")
	head, rows = text.split ("LearnedStyles[] = {\n")
	styles = dict (re.findall (r'TEXT\("([^"]+)"\), \{([^}]+)\}', rows))
	changed = 0
	for profile in (home / "profiles").glob ("*.json"):
		now = read_json (profile, {}).get ("career", {}).get ("evolution")
		if now and now["periods"] >= ENOUGH and min (now["style"]) >= 0:
			styles[profile.stem] = ", ".join (f"{knob / 1000:.3f}f" for knob in now["style"])
			changed += 1
	rows = "".join (f'    {{TEXT("{name}"), {{{styles[name]}}}}},\n' for name in sorted (styles))
	file.write_bytes ((head + "LearnedStyles[] = {\n" + rows + "};\n").replace ("\n", newline).encode ("utf-8"))
	print (f"{changed} characters' styles, each judged at least {ENOUGH} times, are in {file.name}")


def only_one (home):
	"""The open file that says this folder is in use, for as long as this runs"""
	file = open (home / "lock", "a+b")
	try:
		if night.WINDOWS:
			import msvcrt
			file.seek (0)
			msvcrt.locking (file.fileno (), msvcrt.LK_NBLCK, 1)
		else:
			import fcntl
			fcntl.flock (file, fcntl.LOCK_EX | fcntl.LOCK_NB)
	except OSError:
		sys.exit (f"Training is under way in {home} already")
	return file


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


def main ():
	parser = argparse.ArgumentParser (description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
	parser.add_argument ("hours", type=float, nargs="?", default=8)
	parser.add_argument ("--home", type=Path, default=Path.home () / "upquake-training", help="the folder training is kept in, from one time to the next")
	parser.add_argument ("--data", type=Path, help="Quake's folder, which has id1. These three are remembered")
	parser.add_argument ("--quake2", type=Path, help="Quake II's folder, which has baseq2")
	parser.add_argument ("--quake3", type=Path, help="Quake III Arena's folder, which has baseq3")
	parser.add_argument ("--build-dir", type=Path, default=night.HERE / ("build/win" if night.WINDOWS else "build"))
	parser.add_argument ("--minutes", type=float, default=20, help="of each match; characters are judged every 3")
	parser.add_argument ("--matches", type=int, default=4, help="each game plays before the lineups change")
	parser.add_argument ("--levels", nargs="*", help="these and no others, as dm4 q2:q2dm1")
	parser.add_argument ("--start-from", type=Path, help="the first time: an overnight run's folder, to begin with what it learned")
	parser.add_argument ("--headless", action="store_true", help="no windows (Linux)")
	parser.add_argument ("--install", action="store_true", help="don't train: put what's been learned in your own game")
	parser.add_argument ("--share", action="store_true", help="don't train: put what's been learned in the repository")
	args = parser.parse_args ()
	args.home = args.home.resolve ()
	if (args.install or args.share) and not (args.home / "learned").is_dir ():
		parser.error (f"nothing has been trained in {args.home}")
	args.home.mkdir (parents=True, exist_ok=True)
	lock = only_one (args.home)
	if args.install or args.share:
		if args.install:
			install (args.home)
		if args.share:
			share (args.home)
		return
	if args.minutes < night.PERIOD * 2:
		parser.error (f"matches need {night.PERIOD * 2} minutes or more for the characters to be judged")
	games = read_json (args.home / "games.json", {})
	for name, inside in (("data", "id1"), ("quake2", "baseq2"), ("quake3", "baseq3")):
		folder = getattr (args, name) or (Path (games[name]) if name in games else None)
		if not folder or not night.child (folder, inside):
			parser.error (f"--{name} should be the folder that has {inside}")
		setattr (args, name, folder.resolve ())
		games[name] = str (folder.resolve ())
	args.exe = args.build_dir.resolve () / ("glquake.exe" if night.WINDOWS else "glquake")
	if not args.exe.exists ():
		parser.error (f"{args.exe} isn't there: build it first")
	write_json (args.home / "games.json", games)
	(args.home / "STOP").unlink (missing_ok=True)
	learned, profiles = args.home / "learned", args.home / "profiles"
	if not learned.is_dir ():
		mine = night.own_folder ()
		for memory, people in ([(args.start_from / "learned", args.start_from / "profiles")] if args.start_from else [(night.memory_in (mine), night.profiles_in (mine))] if mine else []):
			night.copy_sound (memory.glob ("*.qbnm"), learned)
			night.copy_sound (people.glob ("*.json"), profiles)
	learned.mkdir (exist_ok=True)
	profiles.mkdir (exist_ok=True)
	shutil.copytree (profiles, args.home / "history" / time.strftime ("%Y-%m-%d-%H%M%S"))		# the styles before this, to go back to
	args.job = together () if night.WINDOWS else None
	if night.WINDOWS:
		ctypes.windll.kernel32.SetThreadExecutionState (0x80000001)		# no sleep while this runs; the screen may
		ctypes.windll.kernel32.SetErrorMode (0x3)

	def say (text):
		line = time.strftime ("%m-%d %H:%M ") + text
		print (line, flush=True)
		with open (args.home / "report.txt", "a", encoding="utf-8") as f:
			f.write (line + "\n")

	signal.signal (signal.SIGINT, lambda *_: night.stopping.set ())
	began = time.monotonic ()
	trainer = Trainer (args, say)
	say (f"Training for {args.hours:g} hours in {args.home}. Saved every {night.SAVING} seconds: close any Quake window to stop, whenever you like.")
	trainer.train (began + args.hours * 3600)
	trainer.report ()
	say (f"{'Stopped by hand' if night.stopping.is_set () else 'Done'} after {(time.monotonic () - began) / 3600:.1f} hours")
	lock.close ()


if __name__ == "__main__":
	main ()
