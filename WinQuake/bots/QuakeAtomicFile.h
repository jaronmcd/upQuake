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
#pragma once

#include "CoreMinimal.h"

class IFileHandle;

namespace QuakeAtomicFile
{
    /** Stream to a sibling temporary file. Commit flushes and replaces the
     * destination in one step. Dropping an open writer discards its output. */
    class FWriter
    {
    public:
        FWriter();
        ~FWriter();
        FWriter(const FWriter&) = delete;
        FWriter& operator=(const FWriter&) = delete;

        bool Open(const FString& Path, FString& Error);
        bool Append(TConstArrayView<uint8> Bytes, FString& Error);
        bool Commit(FString& Error);
        void Abort();
        bool IsOpen() const { return File.IsValid(); }

    private:
        TUniquePtr<IFileHandle> File;
        FString Destination;
        FString Temporary;
    };

    bool Write(const FString& Path, TConstArrayView<uint8> Bytes, FString& Error);
    /** The text as UTF-8, without a byte order mark. */
    bool WriteText(const FString& Path, const FString& Text, FString& Error);
}
