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
#include "QuakeBotNavTraversal.h"

/** Optional, versioned storage for successful directed scouting routes.
 * Loading is only deserialization: the caller must validate walks in the live
 * world before importing them. No transient blockers or node indices persist. */
class FQuakeBotNavMemory
{
public:
    struct FIdentity
    {
        FString MapName;
        int32 Player=0; // Whose movement: each game but Quake has a file of its own.
        FString BspHash,GraphHash,MovementHash; // Forty hexadecimal SHA1 digits each.
    };
    struct FEntry
    {
        FVector From=FVector::ZeroVector,To=FVector::ZeroVector; // Player centers minus Z 24, including swim points.
        FBox Bounds=FBox(ForceInit); // Guarded prediction bounds for a completed player traversal.
        uint32 Traversals=0;
        EQuakeBotNavTraversal Kind=EQuakeBotNavTraversal::Walk;
    };
    enum class ELoadResult : uint8 { Missing, Loaded, Stale, Rejected, Error };
    static constexpr int32 MaxEntries=1024;
    static FString GetDirectory();
    static FString HashBytes(TConstArrayView<uint8> Bytes);
    // An explicit directory isolates tests from the player's saved knowledge.
    static ELoadResult Load(const FIdentity& Identity,TArray<FEntry>& Out,FString& Error,const FString& Directory=FString());
    // Adds the routes that come with the program, in Brain, to a player's own.
    // Theirs come first, and stay as they are. Returns how many were added.
    static int32 AddBrain(const FIdentity& Identity,TArray<FEntry>& Entries,const FString& Brain);
    static bool Save(const FIdentity& Identity,TConstArrayView<FEntry> Entries,FString& Error,const FString& Directory=FString());
    // A missing map file is already clear. Other maps are never changed.
    static bool Clear(const FString& MapName,FString& Error,const FString& Directory=FString());
    // A live roster can suppress saving pre-clear knowledge until it reloads.
    static uint64 GetClearEpoch(const FString& MapName);
};
