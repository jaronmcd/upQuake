@echo off
rem Copyright (C) 2026 the upQuake developers
rem
rem This program is free software; you can redistribute it and/or modify it
rem under the terms of the GNU General Public License as published by the Free
rem Software Foundation; either version 2 of the License, or (at your option)
rem any later version.  It is distributed WITHOUT ANY WARRANTY; see LICENSE.
rem
rem make-win.cmd -- run make in MSYS2's UCRT64 shell from any Windows prompt
rem
rem   make-win              build build\win\glquake.exe and quake.exe
rem   make-win glquake      any make arguments, as the Makefile takes them
rem
rem MSYS2 is looked for in C:\msys64; set MSYS2_ROOT if it's elsewhere.

setlocal
if not defined MSYS2_ROOT set "MSYS2_ROOT=C:\msys64"
if not exist "%MSYS2_ROOT%\usr\bin\bash.exe" (
	echo make-win: no MSYS2 in %MSYS2_ROOT%; install it or set MSYS2_ROOT 1>&2
	exit /b 1
)
set MSYSTEM=UCRT64
set CHERE_INVOKING=1
cd /d "%~dp0"
"%MSYS2_ROOT%\usr\bin\bash.exe" -lc "make -j$(nproc) %*"
