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
#ifdef _WIN32

// The shim's two calls into Windows, kept apart so windows.h's macros never
// meet the bots' code: a file replaced by a move, and a lock shared by name.

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#undef TEXT
#undef FORCEINLINE
#undef DeleteFile
#undef MoveFile
#undef CreateDirectory
#undef GetEnvironmentVariable
#include "CoreMinimal.h"

bool CoreMoveFileReplace (const TCHAR* from, const TCHAR* to)
{
	return MoveFileExA (from, to, MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED | MOVEFILE_WRITE_THROUGH) != 0;
}

uint32 FPlatformProcess::GetCurrentProcessId () { return (uint32)::GetCurrentProcessId (); }

bool FPlatformProcess::IsApplicationRunning (uint32 pid)
{
	HANDLE p = pid ? OpenProcess (SYNCHRONIZE, FALSE, pid) : nullptr;
	if (!p) return pid && GetLastError () == ERROR_ACCESS_DENIED;
	const bool running = WaitForSingleObject (p, 0) == WAIT_TIMEOUT;
	CloseHandle (p);
	return running;
}

FSystemWideCriticalSection::FSystemWideCriticalSection (const FString& name, FTimespan timeout)
{
	std::string n = "Local\\" + name.S;
	for (char& c : n) if (c == '/' || (c == '\\' && &c != &n[5])) c = '_';
	HANDLE m = CreateMutexA (nullptr, FALSE, n.c_str ());
	if (!m) return;
	DWORD ms = timeout.Ticks <= 0 ? 0 : (DWORD)std::min<double> (timeout.GetTotalMilliseconds (), 0x7fffffff);
	DWORD r = WaitForSingleObject (m, ms);
	if (r == WAIT_OBJECT_0 || r == WAIT_ABANDONED) Mutex = m;
	else CloseHandle (m);
}

FSystemWideCriticalSection::~FSystemWideCriticalSection () { Release (); }

void FSystemWideCriticalSection::Release ()
{
	if (!Mutex) return;
	ReleaseMutex ((HANDLE)Mutex);
	CloseHandle ((HANDLE)Mutex);
	Mutex = nullptr;
}

#endif
