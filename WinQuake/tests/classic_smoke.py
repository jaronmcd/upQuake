#!/usr/bin/env python3
# Copyright (C) 2026 the upQuake developers
#
# This program is free software; you can redistribute it and/or modify it
# under the terms of the GNU General Public License as published by the Free
# Software Foundation; either version 2 of the License, or (at your option)
# any later version.  It is distributed WITHOUT ANY WARRANTY; see LICENSE.

"""Check that toggleenhanced (Y) shows each game's maps as they are when
r_enhanced is 0 from the start, and then the enhanced look again. Native
Quake III's is checked by quake3_native_smoke.py."""

import argparse
import concurrent.futures
import subprocess
import tempfile
from pathlib import Path

import lighting_baseline as lighting

MAPS = ("e1m1", "e1m4", "dm3", "q2:base1", "q2:q2dm1", "q3:q3dm7", "q3:q3dm1")
SETTLE = 900		# frames, for a map's light to be worked out and faded in


def wait (n):
	return "wait\n" * n


def pictures (exe, args, clock, name, enhanced, toggles):
	"""One before each toggle and one after the last, at the same frames whatever's toggled"""
	text = (f"developer 0\nskill 0\ndeathmatch 1\ncrosshair 0\ncon_notifytime 0\nhost_framerate 0.0138889\nshowpause 0\nr_drawviewmodel 0\n"
		f"r_weaponfx 1\nr_enhanced {enhanced}\nmap {name}\n" + wait (100) + "notarget\n" + wait (SETTLE) + "screenshot\n")
	text += ("toggleenhanced\n" * toggles + wait (30) + "screenshot\n") * 2
	return lighting.run (exe, args, (name, "enhanced"), text + "wait\necho FINISHED\ntoggleconsole\nquit\n", clock)[1]


def apart (a, b):
	return sum (abs (x - y) for x, y in zip (a[18::7], b[18::7])) / len (a[18::7])


def main ():
	parser = argparse.ArgumentParser (description=__doc__)
	parser.add_argument ("--data", type=Path, required=True)
	parser.add_argument ("--quake2", type=Path, required=True)
	parser.add_argument ("--quake3", type=Path, required=True)
	parser.add_argument ("--build-dir", type=Path, default=Path (__file__).resolve ().parent.parent / "build")
	parser.add_argument ("--timeout", type=float, default=90)
	parser.add_argument ("--jobs", type=int, default=4, help="games at once: they share the graphics card")
	args = parser.parse_args ()
	exe, failed = args.build_dir.resolve () / "glquake", False
	with tempfile.TemporaryDirectory (prefix="upquake-classic-") as temp:
		clock = Path (temp) / "clock.so"		# the same time passes each frame
		subprocess.run (["cc", "-shared", "-fPIC", "-O1", "-o", str (clock), "-xc", "-", "-ldl"], input=lighting.CLOCK.encode (), check=True)
		with concurrent.futures.ThreadPoolExecutor (args.jobs) as pool:
			runs = {name: [pool.submit (pictures, exe, args, clock, name, *how) for how in ((1, 1), (0, 0), (1, 0))] for name in MAPS}
			for name, (toggled, classic, enhanced) in runs.items ():
				(_, off, on), (_, own, _), (_, _, new) = toggled.result (), classic.result (), enhanced.result ()
				looks, wrong, left = apart (own, new), apart (off, own), apart (on, new)
				bad = looks < 1 or wrong > 0.1 * looks or left > 0.2 * looks
				print (f"{'FAIL' if bad else 'PASS'} {name}: the looks are {looks:.2f} apart; toggled, {wrong:.2f} from classic and {left:.2f} from enhanced", flush=True)
				failed |= bad
	raise SystemExit (failed)


if __name__ == "__main__":
	main ()
