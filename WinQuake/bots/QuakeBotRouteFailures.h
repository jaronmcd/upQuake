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

// Temporary physical failures, independent of learning and never serialized.
// Stable graph/overlay edge IDs may be shared by all clients in one roster.
class FQuakeBotRouteFailures
{
public:
    static constexpr float MaxCooldown=16.f;
    void Reset() { Entries.Reset(); }
    void Block(int32 Edge,float Time)
    {
        if (Edge==INDEX_NONE || !FMath::IsFinite(Time)) return;
        if (!Entries.Contains(Edge) && Entries.Num()>=256)
        {
            int32 Oldest=INDEX_NONE; float OldTime=MAX_flt;
            for (const auto& Pair : Entries) if (Pair.Value.Last<OldTime) { Oldest=Pair.Key; OldTime=Pair.Value.Last; }
            Entries.Remove(Oldest);
        }
        FEntry& Entry=Entries.FindOrAdd(Edge);
        if (Entry.Count>0 && Time>=Entry.Last && Time-Entry.Last<.25f) return;
        Entry.Count=Time<Entry.Last || Time-Entry.Last>30.f ? 1 : FMath::Min(Entry.Count+1,4);
        Entry.Last=Time; Entry.RetryAt=Time+float(1<<Entry.Count);
    }
    bool IsBlocked(int32 Edge,float Time) const
    {
        const FEntry* Entry=Entries.Find(Edge);
        return Entry && FMath::IsFinite(Time) && Time>=Entry->Last && Time<Entry->RetryAt;
    }
    float RetryAt(int32 Edge) const { const FEntry* Entry=Entries.Find(Edge); return Entry ? Entry->RetryAt : 0.f; }
    void Succeeded(int32 Edge) { Entries.Remove(Edge); }
private:
    struct FEntry { float Last=-1000.f,RetryAt=0.f; int32 Count=0; };
    TMap<int32,FEntry> Entries;
};
