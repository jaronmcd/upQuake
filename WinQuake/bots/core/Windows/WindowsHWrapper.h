/*
Copyright (C) 2026 the upQuake developers

This program is free software; you can redistribute it and/or
modify it under the terms of the GNU General Public License
as published by the Free Software Foundation; either version 2
of the License, or (at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.

See the GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program; if not, write to the Free Software
Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA  02111-1307, USA.

*/
// The Windows header, for the one call the bots make through it: a file
// replaced by a move.  windows.h itself stays out, its macros would rename
// the bots' own DeleteFile and MoveFile calls.
#pragma once
#include "CoreMinimal.h"
#define MOVEFILE_REPLACE_EXISTING	0x1
#define MOVEFILE_WRITE_THROUGH		0x8
#define MoveFileExW(From, To, Flags)	CoreMoveFileReplace (From, To)
