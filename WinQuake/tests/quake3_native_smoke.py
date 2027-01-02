#!/usr/bin/env python3
# Copyright (C) 2026 the upQuake developers
#
# This program is free software; you can redistribute it and/or modify it
# under the terms of the GNU General Public License as published by the Free
# Software Foundation; either version 2 of the License, or (at your option)
# any later version.  It is distributed WITHOUT ANY WARRANTY; see LICENSE.

"""Check that glquake starts from Quake III's folder alone, and plays it by its
own rules, in the enhanced light too. The first part makes a baseq3 with nothing in it to look at, so it
needs no game: the menus' library starts, settings are kept in the user's
folder, and a map without a file for bots says so. Given an installation of
Quake III's with --quake3, plays matches of every kind to their end."""

import argparse
import concurrent.futures
import math
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile
import threading
import time
import zipfile

sys.path.insert (0, str (Path (__file__).resolve ().parent.parent))
import smoke

FAILED = ("Signal caught", "Sys_Error", "VM_Create", "AddressSanitizer", "runtime error")


class Game:
	"""glquake with a pipe to its console"""

	def __init__ (self, exe, root, user, *args, more=()):
		env = dict (os.environ, SDL_AUDIODRIVER="dummy")
		if not (smoke.WINDOWS or smoke.MACOS):
			env["SDL_VIDEODRIVER"] = smoke.RENDERERS["glquake"]
		self.log = user / "quake3" / "baseq3" / "games.log"
		self.output = ""
		self.process = subprocess.Popen ([str (exe), "-basedir", str (root), "-userdir", str (user), "-window", "-novsync", "-width", "640", "-height", "480",
			*more, "+set", "g_logSync", "1", "+set", "bot_nochat", "1", "+set", "sv_maxclients", "12", *args],
			stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=env, cwd=user)
		self.reader = threading.Thread (target=self.read, daemon=True)
		self.reader.start ()

	def read (self):
		for line in self.process.stdout:
			self.output += line.decode ("latin-1")

	def say (self, *commands):
		for command in commands:
			self.process.stdin.write (command.encode () + b"\n")
			self.process.stdin.flush ()

	def matches (self):
		return self.log.read_text ("latin-1") if self.log.exists () else ""

	def wait (self, what, timeout, where=None):
		"""Until the output, or the game's own log, has it"""
		where = where or (lambda: self.output)
		end = time.monotonic () + timeout
		while time.monotonic () < end:
			if found := re.search (what, where (), re.M | re.S):
				return found
			if self.process.poll () is not None:
				time.sleep (0.2)
				if found := re.search (what, where (), re.M | re.S):
					return found
				raise SystemExit (f"glquake ended ({self.process.returncode}) before {what!r}:\n{self.output[-3000:]}")
			time.sleep (0.1)
		raise SystemExit (f"No {what!r} in {timeout} seconds:\n{self.output[-3000:]}\n{self.matches ()[-2000:]}")

	def quit (self, timeout=30):
		self.say ("quit")
		code = self.process.wait (timeout)
		self.reader.join (5)
		wrong = "\n".join (sorted ({line for line in self.output.split ("\n") if any (word in line for word in FAILED)}))
		if code or wrong:
			raise SystemExit (f"glquake returned {code}:\n{wrong or self.output[-3000:]}")

	def __enter__ (self):
		return self

	def __exit__ (self, *_):
		if self.process.poll () is None:
			self.process.kill ()
			self.process.wait ()


def config (user):
	return (user / "quake3" / "baseq3" / "q3config.cfg").read_text ("latin-1")


# ---- matches, each a user of its own

def deathmatch (exe, root, user, timeout):
	"""Free for all with a player in it, to the limit and on into the next"""
	with Game (exe, root, user, "+set", "fraglimit", "5", "+devmap", "q3dm1") as game:
		game.wait ("ClientBegin: 0", timeout, game.matches)
		game.say ("addbot sarge 4", "addbot major 4", "addbot visor 4", "timescale 6")
		game.wait (r"Exit: Fraglimit hit\..*score: 5 ", timeout, game.matches)
		if not re.search (r"Item: [1-9]\d* weapon_\w+.*Item: [1-9]\d* ammo_|Item: [1-9]\d* item_", game.matches (), re.S):
			raise SystemExit ("The bots picked nothing up")
		end = time.monotonic () + timeout
		while not re.search (r"Exit: Fraglimit.*InitGame", game.matches (), re.S):
			if time.monotonic () > end:
				raise SystemExit ("The next match didn't start")
			game.say ("+attack")				# seen only once the scores are up
			time.sleep (0.3)
			game.say ("-attack")
			time.sleep (0.3)
		game.quit ()


def tournament (exe, root, user, timeout):
	"""Two bots duel, a third waits and takes the loser's place"""
	with Game (exe, root, user, "+set", "g_gametype", "1", "+set", "fraglimit", "3", "+set", "g_doWarmup", "0", "+devmap", "q3tourney2") as game:
		game.wait ("ClientBegin: 0", timeout, game.matches)
		game.say ("team s", "addbot sarge 4", "addbot major 4", "timescale 6")
		game.wait (r"Exit: Fraglimit hit\.", timeout, game.matches)
		game.wait (r"score: 3 ", 5, game.matches)
		game.quit ()


def teams (exe, root, user, timeout):
	"""A team match, won by the team's frags"""
	with Game (exe, root, user, "+set", "g_gametype", "3", "+set", "fraglimit", "6", "+devmap", "q3dm7") as game:
		game.wait ("ClientBegin: 0", timeout, game.matches)
		game.say ("team s", "addbot sarge 4 red", "addbot major 4 blue", "addbot visor 4 red", "addbot doom 4 blue", "timescale 6")
		game.wait (r"Exit: Fraglimit hit\.\n[^\n]*red:(6  blue:[0-5]|[0-5]  blue:6)\n", timeout, game.matches)
		game.quit ()


def flags (exe, root, user, timeout):
	"""Bots go for the flags, and win by bringing one home"""
	with Game (exe, root, user, "+set", "g_gametype", "4", "+set", "capturelimit", "1", "+devmap", "q3ctf1") as game:
		game.wait ("ClientBegin: 0", timeout, game.matches)
		# uneven sides: even ones can hold each other off for many minutes
		game.say ("team s", *(f"addbot {name} 5 red" for name in ("sarge", "visor", "keel", "xaero")), "addbot major 1 blue", "addbot doom 1 blue", "timescale 6")
		game.wait (r"Item: \d+ team_CTF_(red|blue)flag", timeout, game.matches)
		game.wait (r"Exit: Capturelimit hit\.\n[^\n]*red:(1  blue:0|0  blue:1)\n", timeout * 2, game.matches)
		game.quit ()


def overtime (exe, root, user, timeout):
	"""Level scores at the time limit play on, until one's ahead"""
	with Game (exe, root, user, "+set", "timelimit", "1", "+set", "fraglimit", "0", "+devmap", "q3dm1") as game:
		game.wait ("ClientBegin: 0", timeout, game.matches)
		game.say ("bot_pause 1", "addbot sarge 5", "timescale 10")
		time.sleep (10)
		if "Exit:" in game.matches ():
			raise SystemExit (f"A tied match ended:\n{game.matches ()}")
		game.say ("bot_pause 0", "timescale 4")
		found = game.wait (r"(\d+):(\d+) Exit: Timelimit hit\.", timeout, game.matches)
		if int (found[1]) * 60 + int (found[2]) < 75 or "Kill:" not in game.matches ():
			raise SystemExit (f"The time limit ended it before a frag did:\n{game.matches ()}")
		game.quit ()


def starts (root, map):
	"""Where a map's players come in"""
	for pack in sorted ((root / "baseq3").glob ("*.pk3"), reverse=True):
		with zipfile.ZipFile (pack) as files:
			if f"maps/{map}.bsp" in files.namelist ():
				bsp = files.read (f"maps/{map}.bsp")
				at, length = struct.unpack_from ("<2i", bsp, 8)
				entities = re.findall (r"\{(.*?)\}", bsp[at:at + length].decode ("latin-1"), re.S)
				return [re.search (r'"origin" "([^"]+)"', entity)[1] for entity in entities if '"info_player_deathmatch"' in entity]
	raise SystemExit (f"There's no {map}")


def tier (exe, root, user, timeout):
	"""The first arena won is kept, and is still won at the next start"""
	alone = ("+set", "g_spSkill", "1", "+set", "ui_singlePlayerActive", "1", "+set", "ui_spSelection", "0")
	with Game (exe, root, user, *alone, "+spdevmap", "q3dm1") as game:
		game.wait (r"entered the game.*entered the game", timeout)
		game.say ("bot_pause 1", "fraglimit 1", "god")		# where it came in is where it stands
		time.sleep (1)
		for start in starts (root, "q3dm1"):
			game.say (f"setviewpos {start} 0")				# onto it
		game.say ("bot_pause 0")
		end = time.monotonic () + timeout
		while not re.search (r'"g_spScores1" is:"\\l0\\1', game.output):
			if time.monotonic () > end:
				raise SystemExit (f"The first arena wasn't won:\n{game.output[-3000:]}")
			time.sleep (1)
			game.say ("g_spScores1")
		game.quit ()
	if not re.search (r'^seta g_spScores1 "\\l0\\1"', config (user), re.M):
		raise SystemExit ("The won arena isn't in the settings")
	with Game (exe, root, user) as game:
		game.wait ("Common Initialization Complete", timeout)
		game.say ("g_spScores1")
		game.wait (r'"g_spScores1" is:"\\l0\\1', timeout)
		game.quit ()


def launcher (exe, root, user, timeout):
	"""Leaving for the launcher starts it in this process's place"""
	if smoke.WINDOWS:
		return
	with Game (exe, root, user, "+devmap", "q3dm1") as game:
		game.wait ("ClientBegin: 0", timeout, game.matches)
		game.say ("launcher")
		game.wait ("CL_Shutdown", timeout)
		time.sleep (2)
		line = Path (f"/proc/{game.process.pid}/cmdline")
		if game.process.poll () is not None or (line.exists () and b"-launcher" not in line.read_bytes ()):
			raise SystemExit (f"The launcher didn't open:\n{game.output[-2000:]}")


def lost (exe, root, user, timeout):
	"""A map whose bot file is another version's says so, and gets no bots"""
	with Game (exe, root, user, "+devmap", "q3dm1") as game:
		game.wait ("ClientBegin: 0", timeout, game.matches)
		game.say ("addbot sarge 3")
		game.wait (r"ClientBegin: 1", timeout, game.matches)
		game.quit ()
	own = user / "quake3" / "baseq3" / "maps"
	own.mkdir (exist_ok=True)
	(own / "q3dm1.aas").write_bytes (b"EAAS\x03\0\0\0" + bytes (200))
	for name in (user / "quake3" / "baseq3").glob ("games.log"):
		name.unlink ()
	with Game (exe, root, user, "+devmap", "q3dm1") as game:
		game.wait ("ClientBegin: 0", timeout, game.matches)
		game.say ("addbot sarge 3")
		game.wait (r"can't play.*q3dm1", timeout)
		if "ClientConnect: 1" in game.matches ():
			raise SystemExit ("A bot joined where it can't find its way")
		game.quit ()


def empty (exe, _, user, timeout, folder="baseq3", loose="scripts/extra.cfg"):
	"""No data but the settings: the libraries load, the menus run, the settings are kept"""
	root = user / "game"
	(root / folder / loose).parent.mkdir (parents=True)
	(root / folder / loose).write_text ("seta sensitivity 7\n")
	with zipfile.ZipFile (root / folder / "Pak0.PK3", "w") as pack:
		pack.writestr ("default.cfg", "bind ESCAPE togglemenu\n")
	command = [str (exe), "-basedir", str (root), "-userdir", str (user), "-window", "-width", "640", "-height", "480",
		"+exec", "scripts/extra.cfg", "+wait", "20", "+quit"]
	env = dict (os.environ, SDL_AUDIODRIVER="dummy")
	if not (smoke.WINDOWS or smoke.MACOS):
		env["SDL_VIDEODRIVER"] = smoke.RENDERERS["glquake"]
	result = subprocess.run (command, env=env, cwd=user, timeout=timeout, capture_output=True)
	output = (result.stdout + result.stderr).decode ("latin-1")
	if result.returncode or any (word in output for word in FAILED) or "Common Initialization Complete" not in output:
		raise SystemExit (f"glquake returned {result.returncode}:\n{output[-3000:]}")
	if 'seta sensitivity "7"' not in config (user) or sorted (path.name for path in (root / folder).iterdir ()) != sorted (("Pak0.PK3", loose.split ("/")[0])):
		raise SystemExit (f"What {folder}/{loose} set wasn't kept in the user's folder")


def capitals (exe, _, user, timeout):
	"""The same from a folder and files whose names are in other case, as the launcher finds them"""
	empty (exe, _, user, timeout, "BaseQ3", "Scripts/Extra.Cfg")


def picture (game, user):
	folder = user / "quake3" / "baseq3" / "screenshots"
	before = set (folder.glob ("*.tga"))
	game.say ("screenshot silent")
	end = time.monotonic () + 15
	while time.monotonic () < end:
		for path in set (folder.glob ("*.tga")) - before:
			data = path.read_bytes ()
			if len (data) >= 18 + 640 * 480 * 3:
				return data[18:]
		time.sleep (0.1)
	raise SystemExit ("No picture")


def apart (a, b):
	return sum (abs (x - y) for x, y in zip (a[::7], b[::7])) / len (a[::7])


def settled (game, user, timeout, marker, *commands):
	"""Allow the renderer four frames to apply console changes, even on slow GL."""
	game.say (*commands, "wait 4", f"echo {marker}")
	game.wait (marker, timeout)
	return picture (game, user)


def pulsing (exe, root, user, timeout):
	"""The light of a lamp that blinks goes with it, unless r_lamppulse is 0"""
	with Game (exe, root, user, "+set", "developer", "1", "+devmap", "q3dm12") as game:
		game.wait ("ClientBegin: 0", timeout, game.matches)
		game.say ("cg_draw2D 0", "cg_drawGun 0", "con_notifytime 0", "noclip", "setviewpos 103 314 86 18")
		game.wait ("enhanced light is ready", timeout)
		time.sleep (3)
		moved = []
		for moment in range (6):
			# Sample one point on the pulse with a fixed millisecond per frame.
			# Wall time can span several phases on a software renderer.
			follows = settled (game, user, timeout, f"pulse_{moment}", "com_maxfps 20", "fixedtime 1")
			steady = settled (game, user, timeout, f"steady_{moment}", "r_lamppulse 0")
			again = settled (game, user, timeout, f"again_{moment}", "r_lamppulse 1")
			moved.append ((apart (follows, steady), apart (follows, again)))
			game.say ("fixedtime 0", "com_maxfps 85")
			time.sleep (0.23)
		game.quit ()
	most = max (m[0] for m in moved)
	if most < 0.5 or max (m[1] for m in moved) > 0.5 * most:
		raise SystemExit ("How far its light is from what it is over time, and from itself once that's been looked at: " + ", ".join (f"{a:.2f} {b:.2f}" for a, b in moved))


def relit (exe, root, user, timeout):
	"""The enhanced light comes, goes back to the map's own when it's turned off, and is left behind by the next map"""
	still = ("cg_draw2D 0", "cg_drawGun 0", "con_notifytime 0", "noclip", "setviewpos 216 1328 24 0")
	with Game (exe, root, user, "+set", "developer", "1", "+set", "r_enhancedlighting", "0", "+devmap", "q3dm1") as game:
		game.wait ("ClientBegin: 0", timeout, game.matches)
		game.say (*still)
		time.sleep (4)
		game.say ("timescale 0.01")		# so nothing moves, though the light still fades by the clock
		time.sleep (1)
		own = picture (game, user)
		if "enhanced light is ready" in game.output:
			raise SystemExit ("It was worked out with r_enhancedlighting 0")
		game.say ("r_enhancedlighting 1")
		game.wait ("enhanced light is ready", timeout)
		time.sleep (3)
		new = picture (game, user)
		game.say ("r_enhancedlighting 0")
		time.sleep (3)
		back = picture (game, user)
		if apart (own, new) < 5 or apart (own, back) > 0.3 * apart (own, new):
			raise SystemExit (f"The light is {apart (own, new):.1f} from the map's own, and {apart (own, back):.1f} once it's off")
		# away while it's being worked out, and then again to the end
		# Let the renderer start the new bake before the map command runs.
		game.say ("timescale 1", "r_enhancedlighting 1", "r_bakedquake3 0.5", "wait 4", "devmap q3dm17")
		game.wait (r"InitGame.*InitGame.*ClientBegin: 0", timeout, game.matches)
		game.wait (r"enhanced light is ready.*enhanced light is ready", timeout)
		game.say ("vid_restart")
		game.wait (r"(enhanced light is ready.*){3}", timeout)
		game.quit ()
	if not re.search (r'^seta r_enhancedlighting "1"', config (user), re.M):
		raise SystemExit ("The setting isn't kept")


def bodies (exe, root, user, timeout):
	"""Who's shot flinches where they're hit, and falls as a body of their own, which lies as it fell
	once they're back, and then sinks; with cl_ragdolls 0 it's id's animation"""
	def kills ():
		return game.matches ().count (" Kill: ")

	def floor ():
		"""The middle of the picture's lower half: nothing turns there but they themselves"""
		data = picture (game, user)
		return b"".join (data[(y * 640 + 200) * 3:(y * 640 + 420) * 3] for y in range (240))		# (its lowest row's first)

	with Game (exe, root, user, "+set", "developer", "1", "+devmap", "q3tourney2") as game:
		game.wait ("ClientBegin: 0", timeout, game.matches)
		game.wait ("enhanced light is ready", timeout)
		game.say ("team s", "cg_draw2D 0", "cg_drawGun 0", "con_notifytime 0", "com_blood 0", "com_maxfps 60", "g_forcerespawn 3")
		time.sleep (0.5)
		game.say (*(f"addbot {name} 4" for name in ("sarge", "visor", "major", "doom", "bones", "keel", "xaero")))
		game.wait ("ClientBegin: 1", timeout, game.matches)
		game.say ("bot_pause 1")
		time.sleep (6)			# nobody may change sides twice in five seconds
		game.say ("team f")
		time.sleep (1.5)
		game.say ("give all", "god")
		time.sleep (0.3)
		game.say ("weapon 2")
		time.sleep (1)
		fell = []
		for ragdolls in (1, 0):
			game.say (f"cl_ragdolls {ragdolls}")
			for x, y, z, yaw in ((-984, 1120, 280, 0), (832, 128, 88, 180), (-960, 128, 88, 0), (-64, 1664, 280, 270),
					(704, 1152, 24, 225), (-832, 1152, 24, 315), (856, 1120, 280, 180), (-64, 176, 24, 270)):
				# in front of where they come in, and facing it
				game.say (f"setviewpos {x + 170 * math.cos (math.radians (yaw)):.0f} {y + 170 * math.sin (math.radians (yaw)):.0f} {z + 4} {yaw + 180}")
				time.sleep (0.8)
				before, had, told = floor (), kills (), len (game.output)
				game.say ("+attack")
				end = time.monotonic () + 2.5
				while kills () == had and time.monotonic () < end:
					time.sleep (0.02)
				game.say ("-attack")
				if kills () > had:
					break
			else:
				raise SystemExit (f"Nobody was where they come in:\n{game.matches ()[-2000:]}")
			time.sleep (2.6)
			lies = floor ()
			time.sleep (2.4)		# they're back, and the body's one of the queue's
			left = floor ()
			time.sleep (7)
			gone = floor ()
			# Flush any buffered output from the physics before reading this run's log.
			game.say (f"echo bodies-done-{ragdolls}")
			game.wait (f"bodies-done-{ragdolls}", timeout)
			fell.append ((apart (before, lies), apart (lies, left), apart (lies, gone), game.output[told:]))
		game.quit ()
	for (down, still, sunk, said), ragdolls in zip (fell, (1, 0)):
		if down < 2 or still > 0.6 * sunk or sunk < 2:
			raise SystemExit (f"With cl_ragdolls {ragdolls} the picture changed by {down:.2f} as one fell, {still:.2f} as they came back, {sunk:.2f} as it sank")
		if ragdolls != bool (re.search (r"hit reaction: part.*ragdoll: q3:\S+ \d+ parts, \d+ joints.*from its rig", said, re.S)):
			raise SystemExit (f"With cl_ragdolls {ragdolls}:\n{said[-2000:]}")


def effects (exe, root, user, timeout):
	"""A rail shot looks as id's until r_weaponfx is 1, then as upQuake's, which are gone with the setting; it's kept"""
	def across ():
		"""The stone the shot passes, clear of the sky and of what turns"""
		data = picture (game, user)
		return b"".join (data[(y * 640 + 380) * 3:(y * 640 + 480) * 3] for y in range (140, 250))		# (its lowest row's first)

	with Game (exe, root, user, "+set", "developer", "1", "+set", "r_enhancedlighting", "0", "+set", "cg_marks", "0", "+devmap", "q3dm1") as game:
		game.wait ("ClientBegin: 0", timeout, game.matches)
		game.say ("cg_draw2D 0", "cg_drawGun 0", "con_notifytime 0", "god", "give all", "cg_railTrailTime 1")
		time.sleep (1)
		for _ in range (3):
			game.say ("weapon 7")
			time.sleep (0.6)
		apiece = []
		for on in (0, 1):
			game.say (f"r_weaponfx {on}", "timescale 1")
			time.sleep (3)
			game.say ("timescale 0.02", "+attack")
			time.sleep (2)
			game.say ("-attack")
			time.sleep (0.5)
			seen = across ()
			game.say (f"r_weaponfx {1 - on}")
			time.sleep (0.3)
			game.say (f"r_weaponfx {on}")
			time.sleep (0.3)
			apiece.append (sum (abs (x - y) > 40 for x, y in zip (seen, across ())))
		game.say ("vid_restart")
		game.wait (r"CL_InitCGame.*CL_InitCGame", timeout)
		game.quit ()
	if apiece[1] < 300 or apiece[0]:
		raise SystemExit (f"Turning the setting to and fro changed {apiece[0]} samples of a shot with id's own, {apiece[1]} with upQuake's")
	if not re.search (r'^seta r_weaponfx "1"', config (user), re.M):
		raise SystemExit ("The setting isn't kept")


def water (exe, root, user, timeout):
	"""Arena uses the shared surface and restores its own with either Y or r_liquids 0."""
	with Game (exe, root, user, "+set", "developer", "1", "+devmap", "q3dm12") as game:
		game.wait ("ClientBegin: 0", timeout, game.matches)
		game.say ("cg_draw2D 0", "cg_drawGun 0", "con_notifytime 0", "noclip", "setviewpos 224 -1450 -214 90", "r_lamppulse 0")
		game.wait ("enhanced light is ready", timeout)
		# Isolate surface detail from the changing caustics and lamp field.
		game.say ("r_enhancedlighting 0", "r_caustics 0", "r_waterlight 0", "r_splashes 0", "r_watertexture 1")
		time.sleep (3)
		game.say ("com_maxfps 20", "fixedtime 1")
		pictures = []
		for command in ("r_waterpixels 1", "r_waterpixels 4", "press y", "r_waterpixels 1", "press y", "r_liquids 0"):
			pictures.append (settled (game, user, timeout, f"water_frame_{len (pictures)}", command))
		game.quit ()
	fine, coarse, classic, control, restored, original = pictures
	effect = apart (fine, coarse)
	if effect < 0.4 or apart (classic, control) > 0.3 * effect:
		raise SystemExit (f"Water pixel change in enhanced and classic modes: {effect:.2f}, {apart (classic, control):.2f}")
	if apart (fine, classic) < 2 or max (apart (fine, restored), apart (classic, original)) > 0.25 * apart (fine, classic):
		raise SystemExit (f"Water change with Y: {apart (fine, classic):.2f}, differences after restoring: {apart (fine, restored):.2f}, {apart (classic, original):.2f}")


def water_brightness (exe, root, user, timeout):
	"""Overbright scaling should preserve the brightness of the pool relative to its surroundings."""
	def brightness (data, left, top, width, height):
		# Arena saves TGA rows from the bottom up.
		total = 0
		for y in range (480 - top - height, 480 - top):
			start = (y * 640 + left) * 3
			total += sum (data[start:start + width * 3])
		return total / (width * height * 3)

	ratios = []
	for bits in (0, 1):
		folder = user / str (bits)
		folder.mkdir ()
		with Game (exe, root, folder, "+set", "r_overBrightBits", str (bits), "+set", "developer", "1", "+devmap", "q3dm12") as game:
			game.wait ("ClientBegin: 0", timeout, game.matches)
			game.say ("cg_draw2D 0", "cg_drawGun 0", "con_notifytime 0", "noclip", "setviewpos 224 -1450 -214 90",
				"r_lamppulse 0", "r_waterwaves 0", "r_splashes 0", "r_caustics 0", "r_waterlight 0", "r_watertexture 1")
			game.wait ("enhanced light is ready", timeout)
			time.sleep (3)
			data = settled (game, folder, timeout, "pool_ready", "fixedtime 1")
			game.quit ()
		ratios.append (brightness (data, 100, 400, 240, 70) / brightness (data, 10, 40, 170, 110))
	if abs (ratios[1] / ratios[0] - 1) > 0.10:
		raise SystemExit (f"Relative pool brightness changed with overbright bits: {ratios}")


def water_layers (exe, root, user, timeout):
	"""Warp the world behind the gun, and leave the nearby slime to Arena."""
	with Game (exe, root, user, "+set", "developer", "1", "+devmap", "q3dm12") as game:
		game.wait ("ClientBegin: 0", timeout, game.matches)
		game.say ("cg_draw2D 0", "con_notifytime 0", "noclip", "god", "setviewpos 224 -1450 -370 90",
			"r_lamppulse 0", "r_waterwaves 0", "r_splashes 0", "r_caustics 0", "r_waterlight 0")
		game.wait ("enhanced light is ready", timeout)
		time.sleep (3)
		game.say ("com_maxfps 20", "fixedtime 1", "cg_drawGun 1")
		warped = settled (game, user, timeout, "warp_on", "r_waterwarp 1")
		still = settled (game, user, timeout, "warp_off", "r_waterwarp 0")
		gun = settled (game, user, timeout, "arena_gun", "r_liquids 0")
		background = settled (game, user, timeout, "arena_background", "cg_drawGun 0")

		# Let the teleport finish before slowing down again in the shallow slime.
		game.say ("fixedtime 0", "setviewpos -1100 -300 -241 90", "com_maxfps 72")
		time.sleep (2)
		game.say ("com_maxfps 20", "fixedtime 1", "r_waterwarp 1")
		slime = settled (game, user, timeout, "slime_on", "r_liquids 1")
		original = settled (game, user, timeout, "slime_off", "r_liquids 0")
		game.quit ()

	# Locate the gun by comparing the two Arena frames, independent of the weapon.
	changes = [abs (x - y) for x, y, a, b in zip (warped, still, gun, background) if abs (a - b) > 45]
	if len (changes) < 5000 or apart (warped, still) < 0.5:
		raise SystemExit ("Expected a visible gun and underwater warp")
	if sum (changes) / len (changes) > 2:
		raise SystemExit (f"Underwater warp changed the gun by {sum (changes) / len (changes):.2f}")
	if apart (slime, original) > 1:
		raise SystemExit (f"Enhanced water changed the slime view by {apart (slime, original):.2f}")


def compare (exe, root, user, timeout):
	"""Y, however long it's held, shows id's own look at once and then the enhanced one again, with each setting left as it was,
	and is offered to settings from before it, but not to who has cleared it"""
	still = ("cg_draw2D 0", "cg_drawGun 0", "con_notifytime 0", "noclip", "setviewpos 216 1328 24 0")
	pictures = {}
	with Game (exe, root, user, "+set", "developer", "1", "+set", "r_weaponfx", "1", "+devmap", "q3dm1") as game:
		game.wait ("ClientBegin: 0", timeout, game.matches)
		game.say (*still)
		game.wait ("enhanced light is ready", timeout)
		time.sleep (4)
		game.say ("timescale 0.01")
		time.sleep (1)
		pictures["new"] = picture (game, user)
		for look in ("off", "on"):
			game.say ("press y*4")		# down four times before it's let go
			time.sleep (0.3)			# too soon for a fade
			pictures[look] = picture (game, user)
			game.say ("r_enhanced", "r_enhancedlighting", "r_weaponfx", "cl_ragdolls")
		game.wait (r'"r_enhanced" is:"0.*"r_enhancedlighting" is:"1.*"r_weaponfx" is:"1.*"cl_ragdolls" is:"1.*"r_enhanced" is:"1', timeout)
		game.say ("r_enhancedlighting 0")
		time.sleep (3)
		pictures["own"] = picture (game, user)
		game.say ("unbind y")
		game.quit ()
	most = apart (pictures["own"], pictures["new"])
	if most < 5 or apart (pictures["own"], pictures["off"]) > 0.3 * most or apart (pictures["new"], pictures["on"]) > 0.3 * most:
		raise SystemExit (f"The looks are {most:.1f} apart, and Y's {apart (pictures['own'], pictures['off']):.1f} and {apart (pictures['new'], pictures['on']):.1f} from them")
	if re.search ("^bind y ", config (user), re.M):
		raise SystemExit ("Y was still bound once it was cleared")
	kept = config (user)
	for before, bound in ((kept, None), (re.sub ("^seta cl_enhancedkey.*\n", "", kept, flags=re.M), "toggleenhanced"),
			(re.sub ("^seta cl_enhancedkey.*\n", "", kept, flags=re.M) + "bind y \"say hello\"\n", "say hello")):
		(user / "quake3" / "baseq3" / "q3config.cfg").write_text (before, "latin-1")
		with Game (exe, root, user) as game:
			game.wait ("Common Initialization Complete", timeout)
			time.sleep (1)
			game.quit ()
		found = re.search ('^bind y "(.*)"', config (user), re.M)
		if (found[1] if found else None) != bound:
			raise SystemExit (f"Y is bound to {found and found[1]}, not {bound}")


MATCHES = (deathmatch, tournament, teams, flags, overtime, tier, launcher, lost, relit, pulsing, bodies, effects, compare,
	water, water_brightness, water_layers)


def main ():
	parser = argparse.ArgumentParser (description=__doc__)
	parser.add_argument ("--build-dir", type=Path, default=Path (__file__).resolve ().parent.parent / "build")
	parser.add_argument ("--quake3", type=Path, help="a folder with baseq3 in it, to play matches from")
	parser.add_argument ("--only", choices=[test.__name__ for test in MATCHES + (empty, capitals)])
	parser.add_argument ("--jobs", type=int, default=4)
	parser.add_argument ("--timeout", type=float, default=90)
	args = parser.parse_args ()
	exe = (args.build_dir / ("glquake" + (".exe" if smoke.WINDOWS else ""))).resolve ()

	tests = (empty, capitals) + (MATCHES if args.quake3 else ())
	if args.only:
		tests = [test for test in tests if test.__name__ == args.only]
	with tempfile.TemporaryDirectory (prefix="upquake arena ") as temp:
		base = Path (temp)
		root = base / "root"
		root.mkdir ()
		before = None
		if args.quake3:
			game = args.quake3.resolve () / "baseq3"
			if (args.quake3 / "id1").exists ():		# only baseq3 is to be found
				(root / "baseq3").symlink_to (game, target_is_directory=True)
			else:
				root = args.quake3.resolve ()
			before = sorted ((path.name, path.stat ().st_size, path.stat ().st_mtime_ns) for path in game.iterdir ())

		def run (test):
			user = base / test.__name__
			user.mkdir ()
			start = time.monotonic ()
			try:
				test (exe, root, user, args.timeout)
			except (SystemExit, subprocess.TimeoutExpired) as error:
				return f"{test.__name__}: {error}"
			print (f"PASS {test.__name__} ({time.monotonic () - start:.0f} s)", flush=True)
			return None

		with concurrent.futures.ThreadPoolExecutor (args.jobs) as pool:
			errors = [error for error in pool.map (run, tests) if error]
		if before and before != sorted ((path.name, path.stat ().st_size, path.stat ().st_mtime_ns) for path in game.iterdir ()):
			errors.append ("The installation was changed")
	if errors:
		raise SystemExit ("\n\n".join (errors))


if __name__ == "__main__":
	main ()
