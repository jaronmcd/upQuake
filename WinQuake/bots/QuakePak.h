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

/** upQuake: the game's files, through the engine's search path. */
class FQuakePak
{
public:
    // A file from Directory: loose, or in one of its paks. A directory the
    // game searches is read through the engine, as the game reads it.
    static bool ReadEntry(const FString& Directory, const FString& Entry, TArray<uint8>& Out);
    // From the mod's layer if it has the file, else the base game's.
    static bool ReadEntryFromLayers(const FString& DataDirectory, const FString& ModDirectory, const FString& Entry, TArray<uint8>& Out);
    // From the rerelease's paks, where it's installed beside the game.
    static bool ReadRereleaseEntry(const FString& Entry, TArray<uint8>& Out);
    static FString GetDataDirectory();
    static FString GetModDirectory();
    static FString GetBundledDataDirectory() { return FString(); }
};
