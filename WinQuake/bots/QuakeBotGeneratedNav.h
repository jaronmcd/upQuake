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
#include "QuakeCHullTrace.h"
#include "Tasks/Task.h"

class FQuakeCServer;

/** Experimental static floor graph. Special movement and changing geometry
 * still need additional coverage before generated navigation is complete. */
class FQuakeBotGeneratedNav
{
public:
    // Shared by generation and the live trigger-to-link matcher.
    static constexpr double TeleportApproachPadding=160.0;
    static constexpr double MaxPlatformTravel=1024.0; // Quake II's lifts go further than Quake's
    struct FPlatform
    {
        FQuakeCHullTrace::FCapturedMapBrush Brush;
        FVector BottomOrigin=FVector::ZeroVector,TopOrigin=FVector::ZeroVector;
        int32 Trigger=INDEX_NONE;
        uint64 TriggerGeneration=0;
        FBox TriggerBounds=FBox(ForceInit);
    };
    struct FPlatformLink
    {
        int32 Target=INDEX_NONE;
        FPlatform Platform;
        FVector Board=FVector::ZeroVector,Exit=FVector::ZeroVector;
        FBox ApproachBounds=FBox(ForceInit),ExitBounds=FBox(ForceInit),RideBounds=FBox(ForceInit);
    };
    // A running jump, tried at two frame rates: settle at Runup, run at the
    // target and jump on crossing Takeoff.
    struct FJump
    {
        int32 Target=INDEX_NONE;
        FVector Runup=FVector::ZeroVector,Takeoff=FVector::ZeroVector;
        FBox Bounds=FBox(ForceInit);
    };
    struct FNode
    {
        FVector Origin=FVector::ZeroVector;
        TArray<int32> Links;
        TArray<FBox> LinkBounds;
        TArray<int32> TeleportLinks;
        TArray<FBox> TeleportBounds;
        TArray<FBox> TeleportTriggers;
        TArray<FVector> TeleportDestinations;
        TArray<FPlatformLink> PlatformLinks;
        TArray<FJump> Jumps;
        // Optional parallel indices into FResult::Supports. A dependent link
        // requires that exact brush to remain present and unchanged live.
        TArray<int32> LinkSupports;
    };
    struct FStats
    {
        int32 FloorMisses=0,HeightRejects=0,ExclusionRejects=0,KeyMismatches=0,SimulationRejects=0,LiquidRejects=0,SeedFallbacks=0,ExactSeedFallbacks=0,WaterExits=0;
    };
    struct FResult
    {
        TArray<FNode> Nodes; FStats Stats; bool bCanceled=false,bLimited=false; FString Error;
        TArray<FQuakeCHullTrace::FCapturedMapBrush> Supports;
    };
    using FCancel=UE::Tasks::FCancellationToken;
    using FCancelRef=TSharedRef<FCancel,ESPMode::ThreadSafe>;
    struct FTeleportTrigger { FString Target; FBox Bounds; };
    struct FTeleportDestination { FString Name; FVector Origin; };
    struct FInputs
    {
        TArray<FVector> Seeds;
        TArray<FBox> ExclusionBounds;
        TArray<FTeleportTrigger> Teleports;
        TArray<FTeleportDestination> TeleportDestinations;
    };

    // Capture immutable inputs on the game thread after map spawn thinks.
    // Dynamic players are not included; moving brushes and triggers are
    // conservatively excluded at their captured positions.
    static bool CaptureInputs(FQuakeCServer& Server,FInputs& Out,FString& Error);
    // Discover vertical touch-activated map platforms with an unambiguous
    // live trigger. These records contain no world objects and can be copied
    // to a worker; callers must revalidate them before use in gameplay.
    static bool CapturePlatforms(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,TArray<FPlatform>& Out,FString& Error);
    // Conservatively recognize stationary stock wall brushes. Doors, lifts,
    // scheduled movement, and unrecognized callbacks are never ground here.
    static bool CaptureSupports(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,
        TArray<FQuakeCHullTrace::FCapturedMapBrush>& Out,FString& Error);
    static bool IsSupportCurrent(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,
        const FQuakeCHullTrace::FCapturedMapBrush& Support,bool& bCurrent,FString& Error);
    // Add bounded landing-area seeds around both ends of captured platforms.
    // Actual floors and links are still checked by the generation worker.
    static int32 AddPlatformSeeds(TConstArrayView<FPlatform> Platforms,FInputs& Inputs);

    // Takes ownership of all inputs: the worker never retains a server, world
    // or level object. Cancel is safe to set when a level ends.
    static UE::Tasks::TTask<FResult> Begin(TUniquePtr<const FQuakeCHullTrace::FStaticSnapshot> Snapshot,
        TArray<FVector> Seeds,TArray<FBox> ExclusionBounds,int32 MaxNodes,FCancelRef Cancel,
        TArray<FTeleportTrigger> Teleports={},TArray<FTeleportDestination> Destinations={},TArray<FPlatform> Platforms={},
        TArray<FQuakeCHullTrace::FCapturedMapBrush> Supports={});
};
