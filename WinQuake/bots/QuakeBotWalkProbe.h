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

class FQuakeCServer;

/** Experimental, side-effect-free movement prediction. It does not execute
 * QuakeC touches or simulate changing movers; swimming is an approximation. */
class FQuakeBotWalkProbe
{
public:
    class FSwimPrediction
    {
    public:
        const TArray<FVector>& GetPath() const { return Path; }
        const TArray<TPair<FVector,FVector>>& GetSweeps() const { return Sweeps; }
        const FBox& GetBounds() const { return Bounds; }
        bool IsValid() const { return Trace!=nullptr && World.IsValid(); }
    private:
        friend class FQuakeBotWalkProbe;
        TArray<FVector> Path;
        TArray<TPair<FVector,FVector>> Sweeps;
        FBox Bounds=FBox(ForceInit);
        const FQuakeCHullTrace* Trace=nullptr;
        const FQuakeCServer* Server=nullptr;
        FWeakObjectPtr World;
        int32 Entity=0;
        uint64 Generation=0,WorldRevision=0;
    };
    // EntrySpeed starts the run already moving along the line to End, as a
    // follower arriving on a route does. The screen's default of zero is a
    // standstill, which is strictly more pessimistic than the bot that will
    // walk the link: it refuses stretches a moving player carries through.
    // Why a prediction did not arrive, recorded at its closest 2D approach.
    // The arrival test is three clauses, and knowing which one failed is the
    // difference between a link blocked by geometry and one the walker
    // reached but was refused: a stall fifteen units short of a hundred and
    // sixteen is inside the twenty-unit radius already.
    struct FArrivalMiss
    {
        double Distance=0;      // 2D, against ArrivalDistance
        double Height=0;        // |dz|, against ArrivalHeight
        bool bGrounded=false;   // whether StrictGround was satisfied there
        bool bStrictGround=false;
        int32 Frames=0;         // how long the run lasted
    };
    // Entity > 0 also sweeps against the entities at their current positions;
    // their touches and movement are still not simulated. Optional bounds
    // enclose the predicted player path; optional liquid detection is conservative.
    // Tighter arrival tolerances also require a grounded destination; useful
    // for a retreat which must actually regain the approach floor.
    static bool Simulate(const FQuakeCHullTrace& Trace,const FVector& Start,const FVector& End,bool& bArrived,FString& Error,int32 Entity=0,FBox* OutBounds=nullptr,bool* OutLiquid=nullptr,int32 MaxFrames=288,TArray<FVector>* OutPath=nullptr,float ArrivalDistance=20.f,float ArrivalHeight=32.f,FArrivalMiss* OutMiss=nullptr,float EntrySpeed=0.f);
    // Run from rest at Start toward End and jump once on crossing Takeoff on
    // the line to End, as the route follower does. The runner must be grounded
    // and moving at least 300 units/s along that line, and must land on End's floor.
    // Gravity is applied per frame, so a coarser FrameTime gives a lower arc.
    static bool SimulateJump(const FQuakeCHullTrace& Trace,const FVector& Start,const FVector& Takeoff,const FVector& End,bool& bArrived,FString& Error,int32 Entity=0,FBox* OutBounds=nullptr,bool* OutLiquid=nullptr,TArray<FVector>* OutPath=nullptr,float FrameTime=1.f/72.f);
    static bool SimulateJump(const FQuakeCHullTrace::FStaticSnapshot& Trace,const FVector& Start,const FVector& Takeoff,const FVector& End,bool& bArrived,FString& Error,FBox* OutBounds,bool* OutLiquid,float FrameTime);
    // How a swimmer on its way to Target (a standing centre) moves, as the
    // predictor and every swim follower steer it: Forward along the way to
    // it, Up toward its height. Toward a dry floor above it holds 20 under
    // that floor, waist under the lip and the water, eyes over the lip,
    // where QuakeC's water jump lifts a swimmer out; and near the floor it
    // rises before going on at it. Up at the surface of a pool filled to its
    // brim the waist clears the lip while the feet are still too far down to
    // step onto it, and a swimmer coming at a walkway from deep under it
    // meets its underside, not its edge (FindClimbOpening).
    static void SwimMove(const FVector& Origin,const FVector& Target,int32 WaterLevel,bool bDryTarget,float& Forward,float& Up);
    // A player's hull swept from Start to End through the map.
    using FHullSweep=TFunctionRef<bool(const FVector& Start,const FVector& End,FQuakeCTraceResult& Out,FString& Error)>;
    // A swimmer climbing out onto a dry floor at Target can't from under a
    // roof: the floor's own underside, from beneath its edge, or anything
    // else over the water short of the floor's height. QuakeC's jump out of
    // the water looks only along the waist and the eyes, so under a roof
    // that clears the eyes it lifts the swimmer into the roof and holds it
    // there, pressed to the wall, as long as it faces the wall. bRoofed: the
    // way straight up from Origin to Target's height is shut; then, if
    // bOpening, Opening is the nearest open water to rise from instead, to
    // be swum to facing the way it goes. Not roofed, bRiseFirst: Origin is
    // pressed into a corner on the way to Target, short of the height
    // SwimMove holds, and should rise before going on at it. Only near
    // Target (ClimbReach).
    static bool FindClimbOpening(FHullSweep Sweep,const FVector& Origin,const FVector& Target,bool& bRoofed,bool& bOpening,FVector& Opening,bool& bRiseFirst,FString& Error);
    static constexpr double ClimbReach=160.0;
    // How far under Target's height a swimmer climbing out to it holds.
    static constexpr double ClimbHold=44.0;
    static bool SimulateSwim(const FQuakeCHullTrace& Trace,const FVector& Start,const FVector& End,bool& bArrived,bool& bSawWater,FBox& OutBounds,FString& Error,int32 Entity,FVector* OutLast=nullptr,int32 MaxFrames=288,TArray<FVector>* OutPath=nullptr,TArray<TPair<FVector,FVector>>* OutSweeps=nullptr);
    static bool SimulateSwim(const FQuakeCHullTrace::FStaticSnapshot& Trace,const FVector& Start,const FVector& End,bool& bArrived,bool& bSawWater,FBox& OutBounds,FString& Error,FVector* OutLast=nullptr);
    // Produces a trusted path only for a successful simulated swim in this
    // live world, tied to the current client generation.
    static bool PredictSwim(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,int32 Entity,const FVector& Start,const FVector& End,
        FSwimPrediction& Out,bool& bPredicted,FString& Error,int32 MaxFrames=288);
    static bool Simulate(const FQuakeCHullTrace::FStaticSnapshot& Trace,const FVector& Start,const FVector& End,bool& bArrived,FString& Error,bool* OutLiquid=nullptr,FBox* OutBounds=nullptr);
    // A scouted walk is played from wherever a bot settles at its start,
    // up to four units off: it arrives only if it does from either side of
    // the start as well, and only if the floor four units off the start in
    // any direction is within the eight units of height a bot settles at.
    // OutBounds holds all three walks.
    static bool SimulateSettled(const FQuakeCHullTrace::FStaticSnapshot& Trace,const FVector& Start,const FVector& End,bool& bArrived,FString& Error,bool* OutLiquid=nullptr,FBox* OutBounds=nullptr);
    // Predict against static world and one frozen map brush, without touches or
    // mover motion. Callers must validate live state before using a route.
    static bool SimulateOnBrush(const FQuakeCHullTrace::FStaticSnapshot& Trace,int32 ModelIndex,const FVector& BrushOrigin,
        const FVector& Start,const FVector& End,bool& bArrived,FString& Error,bool* OutLiquid=nullptr,FBox* OutBounds=nullptr,FVector* OutLast=nullptr);
    // Revalidate a successful sampled swim against current entities. Bounds
    // must be the predictor's enclosing hull; checks allow up to eight units
    // of deviation. The caller must enforce that limit and repeat the check
    // while the path is active.
    static bool IsSwimPathClear(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,int32 Entity,
        const FSwimPrediction& Prediction,bool& bClear,FString& Error);
    // Conservatively reject a segment near QuakeC trigger volumes: their
    // effects are not modeled by the side-effect-free predictor.
    // With bLastingOnly, triggers that remove themselves within moments, such as
    // a spawn teledeath, are left out: for screening a map as it spawns.
    // Excused, when given, holds the triggers a walk may cross: see
    // FQuakeBotButtons::CaptureSafeWalkingTriggers. Callers capture it once.
    // bFromHere says the path starts where the bot stands: a trigger whose
    // margin it already stands in then counts only where the path comes
    // nearer it (ApproachesTrigger), as otherwise beside a teleporter every
    // way, straight away from it too, would count as into it.
    static bool HasNearbyTrigger(FQuakeCServer& Server,const FVector& Start,const FVector& End,bool& bFound,FString& Error,bool bLastingOnly=false,
        const TSet<int32>* Excused=nullptr,bool bFromHere=false);
    static bool HasTriggerAlongPath(FQuakeCServer& Server,TConstArrayView<FVector> Path,bool& bFound,FString& Error,bool bLastingOnly=false,
        const TSet<int32>* Excused=nullptr,bool bFromHere=false);
    // The margin round a path's points that a trigger must keep clear of.
    static FBox TriggerMargin(const FVector& Point) { return FBox(Point+FVector(-24,-24,-32),Point+FVector(24,24,50)); }
    // Whether a walk through Path, each point joined to the next, comes
    // nearer Trigger than its first point is, by more than a unit; from
    // inside it, whether it goes deeper.
    static bool ApproachesTrigger(const FBox& Trigger,TConstArrayView<FVector> Path);
    // Judges a live touch trigger as a capture meets it: bExcused for one a
    // walk may cross, as Excused would hold it. False on an error.
    using FTriggerClassifier=TFunctionRef<bool(int32 Entity,bool& bExcused,FString& Error)>;
    // Includes non-pickup SOLID_TRIGGER entities with active touch callbacks,
    // including entities whose classes do not start with trigger_.
    // OutEntities, if given, receives each box's entity, in the same order.
    // Classify, if given, is asked about every SOLID_TRIGGER entity with a
    // touch callback, pickups too, in entity order, so one scan can judge
    // which triggers a walk may cross and capture the rest's bounds.
    static bool CaptureUnsafeTriggerBounds(FQuakeCServer& Server,TArray<FBox>& Out,FString& Error,TArray<int32>* OutEntities=nullptr,bool bLastingOnly=false,
        const TSet<int32>* Excused=nullptr,const FTriggerClassifier* Classify=nullptr);
};
