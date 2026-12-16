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
// The shim's two calls into the system, as Linux makes them: CoreWindows.cpp's
// counterpart.  A file replaced by a rename, and a lock shared by name, held
// as an advisory lock on a file of that name in the temporary directory.

#ifndef _WIN32

#include "CoreMinimal.h"
#include <cerrno>
#include <cstdio>
#include <ctime>
#include <fcntl.h>
#include <signal.h>
#include <sys/file.h>
#include <unistd.h>

bool CoreMoveFileReplace (const TCHAR* from, const TCHAR* to)
{
	return std::rename (from, to) == 0;
}

uint32 FPlatformProcess::GetCurrentProcessId () { return (uint32)getpid (); }

// signal 0 asks only whether it could be sent: refused, it's still someone's
bool FPlatformProcess::IsApplicationRunning (uint32 pid)
{
	return pid && (kill ((pid_t)pid, 0) == 0 || errno == EPERM);
}

FSystemWideCriticalSection::FSystemWideCriticalSection (const FString& name, FTimespan timeout)
{
	std::string n = name.S;
	for (char& c : n) if (c == '/' || c == '\\') c = '_';
	const char* dir = getenv ("TMPDIR");
	std::string path = std::string (dir && *dir ? dir : "/tmp") + "/" + n + ".lock";
	int fd = open (path.c_str (), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
	if (fd < 0) return;
	const double ms = timeout.Ticks <= 0 ? 0.0 : timeout.GetTotalMilliseconds ();
	for (double waited = 0.0; ; waited += 10.0)
	{
		if (flock (fd, LOCK_EX | LOCK_NB) == 0) { Mutex = (void*)(intptr_t)(fd + 1); return; }
		if (errno != EWOULDBLOCK || waited >= ms) break;
		struct timespec t = {0, 10 * 1000 * 1000};
		nanosleep (&t, nullptr);
	}
	close (fd);
}

FSystemWideCriticalSection::~FSystemWideCriticalSection () { Release (); }

void FSystemWideCriticalSection::Release ()
{
	if (!Mutex) return;
	const int fd = (int)(intptr_t)Mutex - 1;
	flock (fd, LOCK_UN);
	close (fd);
	Mutex = nullptr;
}

#endif
