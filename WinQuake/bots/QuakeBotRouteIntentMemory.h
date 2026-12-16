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

// Successful movement can still repeat without advancing a goal. Keep that
// evidence local to one destination and topology; it never blocks an edge.
class FQuakeBotRouteIntentMemory
{
public:
    void Reset() { Goal=INDEX_NONE; Generation=Revision=0; Nodes=0; LastTime=-1.f; Traversals.Reset(); }
    void SetContext(int32 InGoal,uint64 InGeneration,uint64 InRevision,int32 InNodes,float Time)
    {
        if (!FMath::IsFinite(Time)) { Reset(); return; }
        if (Goal!=InGoal || Generation!=InGeneration || Revision!=InRevision || Nodes!=InNodes ||
            (LastTime>=0.f && Time<LastTime))
        { Reset(); Goal=InGoal; Generation=InGeneration; Revision=InRevision; Nodes=InNodes; }
        LastTime=Time;
        Traversals.RemoveAll([&](const FTraversal& Old) { return Time-Old.Time>12.f; });
    }
    void Observe(int32 Edge,int32 From,int32 To,float Time)
    {
        if (Goal==INDEX_NONE || From==To || Edge==INDEX_NONE || !FMath::IsFinite(Time) || Time<LastTime) return;
        LastTime=Time;
        if (!Traversals.IsEmpty() && Traversals.Last().Edge==Edge && Time-Traversals.Last().Time<.1f) return;
        if (Traversals.Num()>=32) Traversals.RemoveAt(0);
        Traversals.Add({Edge,From,To,Time});
    }
    double Surcharge(int32 Edge,float Time) const
    {
        if (!FMath::IsFinite(Time) || Time<LastTime) return 0.0;
        int32 Count=0; float Latest=-1.f;
        for (const FTraversal& Entry : Traversals)
            if (Entry.Edge==Edge && Time>=Entry.Time && Time-Entry.Time<=12.f) { ++Count; Latest=Entry.Time; }
        // One outward and return journey is ordinary. A repeated directed leg
        // is evidence of a cycle, and costs more only while that evidence lasts.
        return Count<2 ? 0.0 : 512.0*FMath::Min(Count-1,4)*FMath::Clamp(1.0-(Time-Latest)/8.0,0.0,1.0);
    }
private:
    struct FTraversal { int32 Edge=INDEX_NONE,From=INDEX_NONE,To=INDEX_NONE; float Time=0.f; };
    int32 Goal=INDEX_NONE,Nodes=0;
    uint64 Generation=0,Revision=0;
    float LastTime=-1.f;
    TArray<FTraversal,TInlineAllocator<32>> Traversals;
};
