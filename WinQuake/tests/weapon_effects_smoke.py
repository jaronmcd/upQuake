#!/usr/bin/env python3
"""Fire weapons of all three games at a wall and into water, on a map of Quake's and one of Quake II's, and at a wall and a
grate that moves on one of Quake III's. Shotguns and machineguns have to throw out what's spent, on any map. What does more
damage has to leave a larger mark and make a larger splash, and each one some. The Quad makes a mark larger too. The
original look has neither. All that's with upQuake's weapon effects (r_weaponfx 1): with id's own, Quake's and Quake II's
weapons leave neither marks nor shells, as in their own games, and what's seen of every shot is another thing, which
comes back whole when it's chosen again. Needs all three games' files.
"""

import argparse
import concurrent.futures
import re
import subprocess
import tempfile
from pathlib import Path

import flash_smoke
import lighting_baseline as lighting

# where each is fired: at a wall, and down into water
PLACES = {"e1m4": ((720, 1500, 540, 0, 225), (720, 1500, 540, 60, 90)), "q2:q2dm5": ((-944, 900, 60, 0, 270), (-944, 900, 60, 40, 90))}
CHEATS = {"quake": "impulse 9\n", "quake2": "give a\ngive p\n", "quake3": "give a\n"}
QUAD = {"quake": "impulse 255\n", "quake2": "impulse 16\n", "quake3": "give p\n"}
# by game: impulse, and what it does, by which each has to have more than those before it
GUNS = {"quake": (("shotgun", 2), ), "quake2": (("machinegun", 4), ("railgun", 9)), "quake3": (("machinegun", 2), ("railgun", 7))}
OTHERS = (("quake3", "lightning gun", 6), ("quake3", "plasma gun", 8), ("quake2", "rocket launcher", 7), ("quake3", "rocket launcher", 5))
# by game: its shots that look different by the setting, and how long after they're seen
SHOTS = (("quake", "shotgun", 2, 2), ("quake", "lightning gun", 8, 1), ("quake", "rocket launcher", 7, 14), ("quake2", "blaster", 1, 12), ("quake2", "railgun", 9, 3),
	("quake2", "rocket launcher", 7, 18), ("quake3", "railgun", 7, 3), ("quake3", "lightning gun", 6, 1), ("quake3", "plasma gun", 8, 4), ("quake3", "rocket launcher", 5, 12))
UP, OWN = "r_enhanced 1\nr_weaponfx 1", "r_enhanced 1\nr_weaponfx 0"
WAIT = 130		# till a weapon's up
ARENA = {"wall": (1120, -1600, -110, -31, 256), "grate": (1632, 200, -50, 50, 90)}		# on q3dm7
# rules, map, impulse, and how many are left lying at least
SPENT = (("quake", "e1m4", 2, 1), ("quake2", "e1m4", 4, 3), ("quake3", "e1m4", 2, 3), ("quake", "q3:q3dm7", 2, 1), ("quake2", "q3:q3dm7", 2, 1), ("quake3", "q3:q3dm7", 3, 2),
	("quake2", "q2:base1", 4, 3))


def wait (n):
	return "wait\n" * n


def commands (rules, name, at, impulse, quad, ticks, setting):
	held = "sv_setpos " + " ".join (f"{v:g}" for v in at) + "\nwait\n"		# (they'd fall, and without falling Quake II's and III's don't fire)
	text = (f"developer 0\nskill 0\ncrosshair 0\ncon_notifytime 0\nhost_framerate 0.0138889\nfraglimit 0\ntimelimit 0\ndeathmatch 0\nshowpause 0\nr_drawviewmodel 0\n"
		f"r_contactshadows 0\ngameplay {rules}\nmap {name}\n" + wait (80) + "god\nnotarget\n" + CHEATS[rules] + wait (3) + (QUAD[rules] + wait (3) if quad else "") + setting + f"\nimpulse {impulse}\n" + wait (WAIT))
	text += held * 2 + "+attack\n" + held * 4 + "-attack\n" + held * ticks + "screenshot\n"
	return text + "echo FINISHED\ntoggleconsole\nquit\n"


def effect (exe, args, clock, rules, name, impulse, water, quad=False, look=UP, at=None):
	"""How many samples of the picture what it does shows in"""
	which = "r_splashes" if water else "r_marks"
	pictures = []
	for on in (0, 1):
		text = commands (rules, name, at or PLACES[name][water], impulse, quad, 16 if water else 150, f"{look}\n{which} {on}")
		pictures += lighting.run (exe, args, (name, "enhanced"), text, clock)[1]
	if len (pictures) != 2:
		return -1
	return sum (abs (x - y) > 3 for x, y in zip (*map (flash_smoke.pixels, pictures)))


def shot (exe, args, clock, rules, impulse, ticks):
	"""How many samples of a shot upQuake's effects change, and how many are left changed once id's own are chosen again"""
	own, up, back = (flash_smoke.pixels (lighting.run (exe, args, ("e1m4", "enhanced"), commands (rules, "e1m4", PLACES["e1m4"][0], impulse, False, ticks,
		first + "\nr_marks 0\nr_shells 0\nr_nails 0\n" + wait (5) + then), clock)[1][0]) for first, then in ((OWN, OWN), (UP, UP), (UP, OWN)))
	return tuple (sum (abs (x - y) > 3 for x, y in zip (own, other)) for other in (up, back))


def spent (exe, args, clock, rules, name, impulse, look):
	"""How many shells and casings lie about after a second of firing"""
	text = (f"developer 0\nskill 0\nhost_framerate 0.0138889\ndeathmatch 0\n{look}\ngameplay {rules}\nmap {name}\n" + wait (80) + "god\nnotarget\n"
		+ ("give all\n" if name == "q2:base1" else CHEATS[rules]) + wait (10) + f"impulse {impulse}\n" + wait (WAIT) + "+attack\n" + wait (72) + "-attack\n" + wait (150)
		+ "r_litterinfo\necho FINISHED\ntoggleconsole\nquit\n")
	found = re.search (r"litter: .* (\d+) shells", lighting.run (exe, args, (name, "enhanced"), text, clock)[0])
	return int (found[1]) if found else 0


def main ():
	parser = argparse.ArgumentParser (description=__doc__)
	parser.add_argument ("--data", type=Path, required=True)
	parser.add_argument ("--quake2", type=Path, required=True)
	parser.add_argument ("--quake3", type=Path, required=True)
	parser.add_argument ("--build-dir", type=Path, default=Path (__file__).resolve ().parent.parent / "build")
	parser.add_argument ("--timeout", type=float, default=90)
	parser.add_argument ("--only", choices=("marks", "shots"), help="just what's left behind, or just what's seen of each shot")
	parser.add_argument ("--jobs", type=int, default=4, help="games at once: they share the graphics card")
	args = parser.parse_args ()
	exe, failed = args.build_dir.resolve () / "glquake", False
	with tempfile.TemporaryDirectory (prefix="upquake-weapons-") as temp:
		clock = Path (temp) / "clock.so"		# the same time passes each frame
		subprocess.run (["cc", "-shared", "-fPIC", "-O1", "-o", str (clock), "-xc", "-", "-ldl"], input=lighting.CLOCK.encode (), check=True)
		with concurrent.futures.ThreadPoolExecutor (args.jobs) as pool:
			def start (*what, **how):
				return pool.submit (effect, exe, args, clock, *what, **how)

			def tell (what, problem):
				nonlocal failed
				print (f"{'FAIL' if problem else 'PASS'} {what}" + (f": {problem}" if problem else ""))
				failed |= bool (problem)

			shots = {(rules, gun): pool.submit (shot, exe, args, clock, rules, impulse, ticks) for rules, gun, impulse, ticks in SHOTS if args.only != "marks"}
			for (rules, gun), f in shots.items ():
				differ, left = f.result ()
				tell (f"upQuake's effects of {rules}'s {gun}", f"only {differ} samples differ" if differ < 60 else f"{left} samples are still not id's once they're off" if left else None)
			if args.only == "shots":
				raise SystemExit (failed)

			seen = {}
			for name in PLACES:
				for water in (0, 1):
					for rules, guns in GUNS.items ():
						for gun, impulse in guns:
							seen[name, water, rules, gun] = start (rules, name, impulse, water)
					for rules, gun, impulse in OTHERS:
						seen[name, water, rules, gun] = start (rules, name, impulse, water)
			quads = {rules: start (rules, "e1m4", GUNS[rules][-1][1], 0, quad=True) for rules in GUNS}
			corner = start ("quake3", "e1m4", 5, 0, at=(720, 1500, 540, 0, 315))		# a rocket's burst rounded into the wall
			arena = {(what, rules): start (rules, "q3:q3dm7", GUNS[rules][-1][1], 0, at=at) for what, at in ARENA.items () for rules in GUNS}
			shells = {(rules, name): (least, pool.submit (spent, exe, args, clock, rules, name, impulse, UP)) for rules, name, impulse, least in SPENT}
			unspent = pool.submit (spent, exe, args, clock, "quake3", "e1m4", 2, "r_enhanced 0\nr_weaponfx 1")
			ownshells = {rules: pool.submit (spent, exe, args, clock, rules, "e1m4", impulse, OWN) for rules, impulse in (("quake", 2), ("quake2", 4), ("quake3", 2))}
			ownmarks = {rules: start (rules, "e1m4", GUNS[rules][-1][1], 0, look=OWN) for rules in GUNS}
			classic = {(rules, water): start (rules, "e1m4", GUNS[rules][-1][1], water, look="r_enhanced 0\nr_weaponfx 1") for rules in GUNS for water in (0, 1)}

			for name in PLACES:
				for water in (0, 1):
					got = {(rules, gun): f.result () for (n, w, rules, gun), f in seen.items () if (n, w) == (name, water)}
					none = [f"{rules}'s {gun}" for (rules, gun), n in got.items () if n < 30]
					less = [f"{rules}'s {b[0]} no more than its {a[0]}: {got[rules, b[0]]}, {got[rules, a[0]]}" for rules, guns in GUNS.items ()
						for a, b in zip (guns, guns[1:]) if got[rules, b[0]] < 1.5 * got[rules, a[0]]]
					tell (f"{'splashes' if water else 'marks'} on {name}", "; ".join ([f"none by {n}" for n in none] + less))
			for (what, rules), f in arena.items ():
				tell (f"{rules}'s marks on q3dm7's {what}", None if f.result () >= 30 else f"{f.result ()} samples")
			for (rules, name), (least, f) in shells.items ():
				tell (f"shells on {name}" + (f" under {rules}'s rules" if name != "q2:base1" else ""), None if f.result () >= least else f"{f.result ()} of at least {least}")
			tell ("shells in the original look", None if unspent.result () == 0 else f"{unspent.result ()}")
			for rules in GUNS:
				marks, shells = ownmarks[rules].result (), ownshells[rules].result ()
				tell (f"id's own marks and shells under {rules}'s rules", None if (marks >= 30 and shells >= 3 if rules == "quake3" else marks == shells == 0) else f"{marks} samples, {shells} shells")
			for rules, f in quads.items ():
				gun = GUNS[rules][-1][0]
				plain = seen["e1m4", 0, rules, gun].result ()
				tell (f"the Quad's marks under {rules}'s rules", None if f.result () > 1.3 * plain else f"no larger: {f.result ()}, {plain} without")
			tell ("a rocket's mark on a wall it's rounded into", None if corner.result () > 1000 else f"{corner.result ()} samples")
			for (rules, water), f in classic.items ():
				tell (f"the original look's {'water' if water else 'walls'} under {rules}'s rules", None if f.result () == 0 else f"{f.result ()} samples differ")
	raise SystemExit (failed)


if __name__ == "__main__":
	main ()
