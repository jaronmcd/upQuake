#!/usr/bin/env python3
# Copyright (C) 2026 the upQuake developers
#
# This program is free software; you can redistribute it and/or modify it
# under the terms of the GNU General Public License as published by the Free
# Software Foundation; either version 2 of the License, or (at your option)
# any later version.  It is distributed WITHOUT ANY WARRANTY; see LICENSE.

"""Check that whole addresses, negative numbers and fractions pass between
Quake III's engine and its three modules: every call a module makes, from the
sources they're built from, and the engine's calls into one. Id's own code
passed them all as an int, half an address where those are of 64 bits.

usage: quake3_calls.py <C compiler> <folder to build in> [flags...]"""

from pathlib import Path
import re
import subprocess
import sys

ROOT = Path (__file__).resolve ().parent.parent
Q3 = ROOT / "thirdparty/quake3"
MODULES = {"game": ("game/g_syscalls.c", "QAGAME"), "cgame": ("cgame/cg_syscalls.c", "CGAME"),
	"ui": ("q3_ui/ui_syscalls.c", "UI")}
FLAGS = ["-std=gnu99", "-O1", "-w", "-Werror=implicit-function-declaration", "-DC_ONLY", "-DNDEBUG", "-fno-strict-aliasing"]

CALLS = r"""
#include <stdio.h>
#include "%(source)s"

static intptr_t	seen[VM_SYSCALL_ARGS];

static intptr_t Record (intptr_t *args)
{
	memcpy (seen, args, sizeof(seen));
	return 0;
}

static intptr_t F (float value)
{
	floatint_t	f;

	f.f = value;
	return f.i;
}

static int Check (const char *name, int count, const intptr_t *want)
{
	int		i;

	for (i=0 ; i<count ; i++)
		if (want[i] != seen[i + 1])
			return printf ("%%s: argument %%i is %%llx, not %%llx\n", name, i + 1, (long long)seen[i + 1], (long long)want[i]);
	for (i++ ; i<VM_SYSCALL_ARGS ; i++)
		if (seen[i])
			return printf ("%%s: argument %%i isn't zero\n", name, i);
	return 0;
}

int main (void)
{
	int		bad = 0;

	dllEntry (Record);
%(calls)s
	return bad != 0;
}
"""

ENGINE = r"""
#include <stdio.h>
#include <stdarg.h>
#include "game/q_shared.c"
#include "qcommon/vm.c"

static vmSyscall_t	calls;
static char			answer[8];

// a module: it calls the engine, which calls it
static intptr_t Main (int command, const intptr_t *args)
{
	int		i;

	if (command == 1)
		return (intptr_t)answer;
	if (command == 2)
	{
		for (i=0 ; i<VM_MAIN_ARGS ; i++)
			if (args[i] != (i == 0 ? (intptr_t)answer : i == 1 ? -7 : i == VM_MAIN_ARGS-1 ? INTPTR_MIN + 5 : 0))
				return i + 1;
		return calls ((intptr_t[VM_SYSCALL_ARGS]){-3, (intptr_t)answer});
	}
	return command;
}

static vm_t	*vm;

static intptr_t Calls (intptr_t *args)
{
	if (args[0] != -3 || VM_ArgPtr (args[1]) != answer)
		return -1;
	return VM_Call (vm, 1);			// and in again, before the first's done
}

void * QDECL Sys_LoadDll (const char *name, vmMain_t *entry, vmSyscall_t systemCalls)
{
	calls = systemCalls;
	*entry = Main;
	return answer;
}

void Sys_UnloadDll (void *handle) {}
void QDECL Com_Error (int code, const char *text, ...) { puts (text); exit (1); }
void QDECL Com_Printf (const char *text, ...) {}
void Com_Memset (void *to, const int value, const size_t count) { memset (to, value, count); }
void Cmd_AddCommand (const char *name, xcommand_t command) {}

int main (void)
{
	floatint_t	f;

	vm = VM_Create ("test", Calls);
	if (VM_Call (vm, 1) != (intptr_t)answer)
		return printf ("An address a module returned was cut\n");
	if (VM_Call (vm, 2, (intptr_t)answer, -7, 0, 0, 0, 0, 0, 0, 0, 0, 0, INTPTR_MIN + 5) != (intptr_t)answer)
		return printf ("Arguments to a module changed on the way, or its call back did\n");
	if (VM_Call (vm, -9) != -9)
		return printf ("A negative number changed\n");
	f.f = -0.3f;
	if (VM_FloatArg ((intptr_t)f.i) != -0.3f)
		return printf ("A fraction changed\n");
	return 0;
}
"""


def values (types):
	"""What to pass for each parameter, and how it should arrive"""
	passed, wanted = [], []
	for at, kind in enumerate (types):
		if "*" in kind or "vec3_t" in kind:
			passed.append (f"(void *)(uintptr_t)(UINTPTR_MAX / 3 + {at * 4096})")
			wanted.append (f"(intptr_t)(UINTPTR_MAX / 3 + {at * 4096})")
		elif "float" in kind:
			passed.append (f"-{at}.3f")
			wanted.append (f"F (-{at}.3f)")
		else:
			passed.append (f"-{1000 + at}")
			wanted.append (f"(intptr_t)({kind})-{1000 + at}")
	return passed, wanted


def calls (source):
	lines = []
	source = re.sub (r"/\*.*?\*/|//[^\n]*", "", source, flags=re.S)
	for name, params, body in re.findall (r"^[\w \t*]*\b(trap_\w+)\s*\(([^)]*)\)\s*\{(.*?)^\}", source, re.M | re.S):
		types = [re.sub (r"\b\w+\s*(\[[^]]*\])?\s*$", lambda found: "*" if found[1] else "", param.strip ()).strip () for param in params.split (",") if param.strip () not in ("", "void")]
		if body.count ("syscall(") != 1:
			raise SystemExit (f"{name} isn't one call")
		passed, wanted = values (types)
		lines.append (f"\t{name} ({', '.join (passed)});\n\tbad |= Check (\"{name}\", {len (types)}, (intptr_t[]){{{', '.join (wanted) or '0'}}});")
	return lines


def build (compiler, folder, name, text, flags):
	source, program = folder / f"q3_{name}.c", folder / f"q3_{name}.exe"
	source.write_text (text)
	subprocess.run ([*compiler, *FLAGS, *flags, "-I" + str (Q3), "-o", str (program), str (source)], check=True)
	if subprocess.run ([str (program)]).returncode:
		raise SystemExit (f"Quake III's {name} calls are wrong")


def main ():
	compiler, folder, flags = sys.argv[1].split (), Path (sys.argv[2]).resolve (), sys.argv[3:]
	total = 0
	for name, (path, define) in MODULES.items ():
		lines = calls ((Q3 / path).read_text ("latin-1"))
		total += len (lines)
		build (compiler, folder, name, CALLS % {"source": path, "calls": "\n".join (lines)}, [f"-D{define}", *flags])
	build (compiler, folder, "engine", ENGINE, flags)
	if total < 300:
		raise SystemExit (f"Only {total} calls were found")
	print (f"PASS {total} calls from Quake III's modules, and those into them")


if __name__ == "__main__":
	main ()
