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
#include "QuakeBotNavigator.h"
#include "QuakeBotGoals.h"
#include "QuakeBotSwimOut.h"

/** Resource-driven retreat using the same verified navigation as normal goals.
 * Threat positions are observations supplied by the brain, never live enemy reads. */
class FQuakeBotRecovery
{
public:
    // Escaping is the fallback with no supply and no cover route: Quake has no
    // health regeneration, so the bot keeps moving off the threat rather than
    // standing anywhere. Only camping and device waits stand still.
    enum class EState : uint8 { Inactive, SeekingSupply, SeekingCover, Escaping };
    enum class EInterruptReason : uint8 { Reset, Death, Air, ContextChanged, NoProgress };
    struct FThreatStimulus
    {
        FVector Origin=FVector::ZeroVector;
        float Time=-1000.f;
        bool bHasOrigin=false,bTacticalRetreat=false;
    };
    struct FDiagnostics
    {
        int32 Starts=0,Completions=0,Deaths=0,AirInterruptions=0,Resets=0,ContextInterruptions=0;
        int32 MissingItems=0,GoalChanges=0,BlockedRoutes=0,StuckRoutes=0,ThreatReplans=0;
        int32 NoSupplyPlans=0,NoEscapePlans=0,SupplyRoutes=0,CoverRoutes=0,CoverDetours=0,Plans=0;
        int32 ReleasedStalls=0;
        double NoProgressSeconds=0;
        double ActiveSeconds=0,ExposedSeconds=0,EscapingSeconds=0,Distance=0;
        double CompletedSeconds=0,InterruptedSeconds=0,CurrentSeconds=0,CurrentDistance=0,LastSeconds=0;
    };
    FQuakeBotRecovery(const FQuakeBotNavigation& Graph,const FQuakeBotNavigation::FWorldFit& Fit,int32 Entity,
        const FQuakeBotTeleports* Teleports=nullptr,const FQuakeBotPlatforms* Platforms=nullptr,FQuakeBotSharedNavigation* Shared=nullptr);
    bool Update(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,const FVector& Origin,const FVector& ViewOffset,
        float Time,float Skill,const FVector* VisibleThreat,bool bAllowPlanning,FQuakeCPlayerCommand& OutMovement,
        bool& bControlsMovement,FString& Error,const FThreatStimulus* Stimulus=nullptr);
    // Reset behavior and cooldowns, retaining cumulative diagnostic counters.
    void Reset(EInterruptReason Reason=EInterruptReason::Reset);
    bool IsActive() const { return State!=EState::Inactive; }
    EState GetState() const { return State; }
    const TCHAR* GetActivity() const;
    bool AllowsCombatAim() const { return bCombatAim; }
    // Whether its move is a plain walk, which a wall met square on may turn
    // along: an escape off any route, or a route's walk or walk into a
    // teleporter, not its jump, drop, swim or device.
    bool IsWalking() const;
    // The ledge guard holds the bot back from a burning pool on this route's
    // walk: the route is given up as failed now, not at the stuck check.
    void GiveUpRoute(float Time) { if (bHasRoute) { ++Diagnostics.BlockedRoutes; LoseRoute(Time,true); } }
    bool GetGoal(FVector& Out) const;
    bool GetWaypoint(FVector& Out) const;
    void GetDebugRoute(TArray<FVector>& Out) const;
    int32 GetStarts() const { return Diagnostics.Starts; }
    int32 GetCompletions() const { return Diagnostics.Completions; }
    const FDiagnostics& GetDiagnostics() const { return Diagnostics; }
    FString DescribeDiagnostics() const;
    int32 GetPlannedItem() const { return Item; }
private:
    bool Plan(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,const FVector& Origin,const FVector& ViewOffset,
        const FQuakeBotGoals::FInventory& Inventory,float Water,float Time,FString& Error);
    bool RouteAvoidsThreat(const FVector& Origin,const FVector& Goal) const;
    bool MeasureExposure(const FQuakeCHullTrace& Trace,const FVector& Origin,const FVector& ViewOffset,
        const FVector& Destination,double& OutExposure,bool& bBreaksSight,FString& Error) const;
    void LoseRoute(float Time,bool bFailed);
    const FQuakeBotNavigation& Graph;
    const FQuakeBotNavigation::FWorldFit& Fit;
    FQuakeBotNavigator Navigator;
    int32 Entity;
    const FQuakeCServer* Owner=nullptr;
    const FQuakeCHullTrace* World=nullptr;
    uint64 Generation=0,Revision=0;
    EState State=EState::Inactive;
    bool bNeedHealth=false,bNeedAmmo=false,bHasRoute=false,bCombatAim=false,bHasGoal=false;
    FVector Threat=FVector::ZeroVector,Goal=FVector::ZeroVector,ProgressOrigin=FVector::ZeroVector;
    FVector PreviousOrigin=FVector::ZeroVector;
    FVector EscapeProgressOrigin=FVector::ZeroVector;
    float EscapeProgressTime=-1.f;
    int32 EpisodePlans=0;
    // The way a route-less escape is running, held while it stays clear.
    FVector EscapeHeading=FVector::ZeroVector;
    float EscapeHeadingUntil=-1.f;
    uint8 EscapeWay=0;          // how EscapeHeading was found: 0 on the flat, 1 by stairs, 2 on the flat for less, 3 off a ledge, 4 along a wall
    float NextDropSearch=-1.f;  // a drop is predicted in full, so one not found isn't looked for again at once
    // The way out of the water when no plan found a route from it.
    FQuakeBotSwimOut SwimOut;
    FQuakeBotGoals::FInventory PreviousInventory;
    float ThreatTime=-1000.f,LastTime=-1.f,NextPlanTime=0.f,ProgressTime=0.f,PlatformWait=-1.f;
    bool bHasThreatPosition=false;
    bool bTacticalEpisode=false;
    float TacticalUntil=-1.f,TacticalRouteUntil=-1.f,NextTacticalTime=-1.f;
    int32 Item=INDEX_NONE,CoverNode=INDEX_NONE,DetouredItem=INDEX_NONE;
    uint64 ItemGeneration=0;
    uint64 DetouredGeneration=0;
    FDiagnostics Diagnostics;
    FQuakeBotGoals::FAvoidedItems AvoidedItems;
    TMap<int32,float> AvoidedCover;
};
