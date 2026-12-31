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
#include "QuakeCHullTrace.h"
#include "Tasks/Task.h"

/** Bounded, invisible static-world movement survey. Candidates are predictions,
 * not verified routes: callers must screen current triggers and solid entities
 * at planning and during movement. No live world or player is used here. */
class FQuakeBotScout
{
public:
    static constexpr int32 MaxBatchEdges=64;
    static constexpr int32 MaxBatchNodes=32;
    static constexpr int32 MaxCellEdges=128;
    static FIntVector CoverageCell(const FVector& Floor)
    { return FIntVector(FMath::FloorToInt(Floor.X/512.0),FMath::FloorToInt(Floor.Y/512.0),FMath::FloorToInt(Floor.Z/512.0)); }
    struct FCandidate { int32 From=INDEX_NONE,To=INDEX_NONE; FBox Bounds=FBox(ForceInit); EQuakeBotNavTraversal Kind=EQuakeBotNavTraversal::Walk; };
    struct FResult
    {
        TArray<FCandidate> Candidates;
        // Candidate indices beyond the input count address appended player
        // centers minus Z24, including submerged points without a floor.
        TArray<FVector> AddedNodes;
        FString Error;
        int32 Game=0; // whose movement it was walked with
        bool bCanceled=false,bExhausted=false;
        int32 Probed=0,Examined=0;
        int64 NextCursor=0;
    };
    using FCancel=UE::Tasks::FCancellationToken;
    using FCancelRef=TSharedRef<FCancel,ESPMode::ThreadSafe>;

    // FloorNodes use graph origin coordinates (player center minus Z24), indexed like the
    // graph. ExistingLinks contains all directed edges, including special
    // links. ClearNodes excludes known invalid endpoints before probing.
    // MaxProbes bounds simulation work; at most 262144 pairs are examined.
    // Inputs are copied/moved to the worker.
    static UE::Tasks::TTask<FResult> Begin(TUniquePtr<const FQuakeCHullTrace::FStaticSnapshot> Snapshot,
        TArray<FVector> FloorNodes,TArray<TPair<int32,int32>> ExistingLinks,int32 MaxProbes,FCancelRef Cancel,
        int64 Cursor=0,TOptional<FVector> Focus={},TArray<uint8> ClearNodes={});
};
