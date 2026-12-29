#!/usr/bin/env python3
# Copyright (C) 2026 the upQuake developers
#
# This program is free software; you can redistribute it and/or modify it
# under the terms of the GNU General Public License as published by the Free
# Software Foundation; either version 2 of the License, or (at your option)
# any later version.  It is distributed WITHOUT ANY WARRANTY; see LICENSE.

"""Writes ../../q2names.c, the names a save has for the functions and the
monsters' moves of the game code here.  Run it when that code changes."""

from pathlib import Path
import re

HERE = Path (__file__).resolve ().parent
E = r"edict_t\*"
OURS = ("q2quake.c", "q2quake3.c")
KINDS = [		# what a callback takes, and the letter q2save.c's fields ask for it by
	("t", "void", rf"{E}"), ("o", "void", rf"{E},{E}"), ("u", "void", rf"{E},{E},{E}"),
	("c", "void", rf"{E},{E},cplane_t\*,csurface_t\*"), ("p", "void", rf"{E},{E},float,int"),
	("d", "void", rf"{E},{E},{E},int,vec3_t"), ("g", "void", rf"{E},{E},float"), ("q", "qboolean", rf"{E}"),
]


def main ():
	functions, moves = {}, set ()
	for path in sorted ((HERE / "game").glob ("*.c")) + [HERE.parent.parent / n for n in OURS]:
		text = re.sub (r"/\*.*?\*/|//[^\n]*", "", path.read_text (encoding="latin-1"), flags=re.S)
		text = re.sub (r"^#if 0.*?^#endif", "", text, flags=re.S | re.M)
		for static, name in re.findall (r"^(static\s+)?mmove_t\s+(\w+)\s*=", text, re.M):
			if static:
				raise SystemExit (f"{path.name}: {name} is static, so a save can't name it")
			moves.add (name)
		for static, returns, name, args in re.findall (r"^(static\s+)?(void|qboolean)\s+(\w+)\s*\(([^()]*)\)\s*\{", text, re.M):
			args = ",".join (re.sub (r"\s+", " ", re.sub (r"\s*\b\w+\s*$", "", a.strip ())).replace (" ", "") for a in args.split (","))
			for letter, kind, pattern in KINDS:
				if returns != kind or not re.fullmatch (pattern, args):
					continue
				if static:
					if path.name in OURS:
						continue		# its own helpers, which nothing's given
					raise SystemExit (f"{path.name}: {name} is static, so a save can't name it")
				functions[name] = letter
	head = (HERE.parent.parent / "q2game.h").read_text ().split ("*/")[0] + "*/\n"
	out = [head + "/*\nq2names.c -- what a save calls the functions and moves of Quake II's own game\n\n"
		"Written by thirdparty/quake2/names.py.  It has none of the game's headers, so\n"
		"that nothing need be said here of what each takes but its kind's letter.\n*/\n\n#include \"q2save.h\"\n\n"]
	out += [f"extern void {n} ();\n" for n in sorted (functions)] + ["\n"]
	out += [f"extern int {n};\n" for n in sorted (moves)]
	out += ["\nconst q2function_t q2functions[] = {\n"] + [f"\t{{\"{n}\", '{k}', {n}}},\n" for n, k in sorted (functions.items ())]
	out += ["\t{0, 0, 0}\n};\n\nconst q2move_t q2moves[] = {\n"] + [f"\t{{\"{n}\", &{n}}},\n" for n in sorted (moves)] + ["\t{0, 0}\n};\n"]
	(HERE.parent.parent / "q2names.c").write_text ("".join (out))
	print (len (functions), "functions,", len (moves), "moves")


if __name__ == "__main__":
	main ()
