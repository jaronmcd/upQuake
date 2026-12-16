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
#include "QuakeAtomicFile.h"
#include "HAL/PlatformFileManager.h"
#include "Misc/Guid.h"
#include "Misc/Paths.h"
#if PLATFORM_WINDOWS
#include "Windows/WindowsHWrapper.h"
#else
#include <cstdio>
#endif

namespace
{
    bool Replace(const FString& Temporary, const FString& Destination)
    {
#if PLATFORM_WINDOWS
        return MoveFileExW(*Temporary, *Destination, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
#else
        return std::rename(TCHAR_TO_UTF8(*Temporary), TCHAR_TO_UTF8(*Destination)) == 0;
#endif
    }
}

QuakeAtomicFile::FWriter::FWriter() = default;
QuakeAtomicFile::FWriter::~FWriter() { Abort(); }

bool QuakeAtomicFile::FWriter::Open(const FString& Path, FString& Error)
{
    Error.Reset();
    if (IsOpen() || Path.IsEmpty())
    { Error = TEXT("A file transaction needs a new destination"); return false; }

    const FString ResolvedPath = FPaths::ConvertRelativePathToFull(Path);
    IPlatformFile& Platform = FPlatformFileManager::Get().GetPlatformFile();
    if (!Platform.CreateDirectoryTree(*FPaths::GetPath(ResolvedPath)))
    { Error = FString::Printf(TEXT("Cannot create the directory for %s"), *Path); return false; }
    Destination = ResolvedPath;
    Temporary = Destination + TEXT(".") + FGuid::NewGuid().ToString(EGuidFormats::Digits) + TEXT(".tmp");
    File.Reset(Platform.OpenWrite(*Temporary, false, false));
    if (File) return true;
    Error = FString::Printf(TEXT("Cannot create a temporary file for %s"), *Path);
    Abort();
    return false;
}

bool QuakeAtomicFile::FWriter::Append(TConstArrayView<uint8> Bytes, FString& Error)
{
    if (!File) { Error = TEXT("No file transaction is open"); return false; }
    if (Bytes.IsEmpty() || File->Write(Bytes.GetData(), Bytes.Num())) return true;
    Error = FString::Printf(TEXT("Cannot write the temporary file for %s"), *Destination);
    Abort();
    return false;
}

bool QuakeAtomicFile::FWriter::Commit(FString& Error)
{
    if (!File) { Error = TEXT("No file transaction is open"); return false; }
    const bool bFlushed = File->Flush(true);
    File.Reset();
    if (!bFlushed || !Replace(Temporary, Destination))
    {
        Error = bFlushed ? FString::Printf(TEXT("Cannot replace %s"), *Destination)
                         : FString::Printf(TEXT("Cannot flush the temporary file for %s"), *Destination);
        Abort();
        return false;
    }
    Temporary.Reset();
    Destination.Reset();
    return true;
}

void QuakeAtomicFile::FWriter::Abort()
{
    File.Reset();
    if (!Temporary.IsEmpty()) FPlatformFileManager::Get().GetPlatformFile().DeleteFile(*Temporary);
    Temporary.Reset();
    Destination.Reset();
}

bool QuakeAtomicFile::Write(const FString& Path, TConstArrayView<uint8> Bytes, FString& Error)
{
    FWriter Writer;
    return Writer.Open(Path, Error) && Writer.Append(Bytes, Error) && Writer.Commit(Error);
}

bool QuakeAtomicFile::WriteText(const FString& Path, const FString& Text, FString& Error)
{
    const FTCHARToUTF8 Utf8(*Text);
    return Write(Path, MakeArrayView(reinterpret_cast<const uint8*>(Utf8.Get()), Utf8.Length()), Error);
}
