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
#include "QuakeBotDoubleJump.h"
#include "QuakeBotNavigation.h"
#include "QuakeBotWalkProbe.h"
#include "QuakeBotRouteFailures.h"
#include "QuakeBotRouteIntentMemory.h"

class FQuakeCHullTrace;
class FQuakeBotTeleports;
class FQuakeBotPlatforms;
class FQuakeCServer;
class FQuakeBotSharedNavigation;
struct FQuakeCPlayerCommand;

/** Experimental route follower. The graph, fit and route trace must outlive
 * this object and must not be reloaded while it is in use. Lifts, water and dynamic obstacle
 * changes after planning still need further work. */
class FQuakeBotNavigator
{
public:
    FQuakeBotNavigator(const FQuakeBotNavigation& InGraph,const FQuakeBotNavigation::FWorldFit& InFit,int32 InClientEntity=0,
        const FQuakeBotTeleports* InTeleports=nullptr,const FQuakeBotPlatforms* InPlatforms=nullptr)
        : Graph(InGraph),Fit(InFit),ClientEntity(InClientEntity),Teleports(InTeleports),Platforms(InPlatforms) {}
    // Selected special links require current entity-hull checks when planning.
    void SetAllowDropCandidates(bool bEnabled) { if (bAllowDrops!=bEnabled) ResetOrdinaryBatch(); bAllowDrops=bEnabled; }
    void SetAllowDoubleJumps(bool bEnabled) { if (bAllowDoubleJumps!=bEnabled) ResetOrdinaryBatch(); bAllowDoubleJumps=bEnabled; }
    void SetAllowJumpCandidates(bool bEnabled) { if (bAllowJumps!=bEnabled) ResetOrdinaryBatch(); bAllowJumps=bEnabled; }
    void SetAllowTolerantWalks(bool bEnabled) { if (bAllowTolerantWalks!=bEnabled) ResetOrdinaryBatch(); bAllowTolerantWalks=bEnabled; }
    void SetStartRecoveryServer(FQuakeCServer* Server) { if (StartRecoveryServer==Server) return; StartRecoveryServer=Server; ClearRouteIntentMemory(); CachedGeneratedTrace=nullptr; LiveTriggerTrace=nullptr; BatchSolidTrace=nullptr; BatchSwimChecks.Reset(); SwimPlanTrace=nullptr; ResetOrdinaryBatch(); bAlternateStartsCached=false; }
    void SetSharedNavigation(FQuakeBotSharedNavigation* Shared) { if (SharedNavigation==Shared) return; SharedNavigation=Shared; CachedGeneratedTrace=nullptr; LastVisitedNode=INDEX_NONE; BatchSwimChecks.Reset(); SwimPlanTrace=nullptr; ResetOrdinaryBatch(); bAlternateStartsCached=false; }
    // The caller promises not to tick or mutate the world during this batch.
    void BeginPlanningBatch() { bRecoveryBatch=true; bRecoveryCached=false; CachedGeneratedTrace=nullptr; LiveTriggerTrace=nullptr; BatchSolidTrace=nullptr; BatchSwimChecks.Reset(); ResetOrdinaryBatch(); bAlternateStartsCached=false; }
    void EndPlanningBatch() { bRecoveryBatch=false; bRecoveryCached=false; CachedGeneratedTrace=nullptr; LiveTriggerTrace=nullptr; BatchSolidTrace=nullptr; BatchSwimChecks.Reset(); ResetOrdinaryBatch(); bAlternateStartsCached=false; }
    bool SetGoal(const FVector& Origin,int32 Goal,const FQuakeCHullTrace& Trace,FString& Error);
    // After calling a lift, commit to its verified approach and ride instead
    // of discarding the control's purpose for another random destination.
    bool SetGoalViaPlatform(const FVector& Origin,int32 Link,const FQuakeCHullTrace& Trace,FString& Error);
    // Heading, when given, is the way the bot was already travelling: exploring
    // prefers to carry on rather than turn back down the corridor it just walked.
    bool SetRandomGoal(const FVector& Origin,const FQuakeCHullTrace& Trace,FRandomStream& Random,FString& Error,
        const FVector* Heading=nullptr,const FVector* AvoidCenter=nullptr,double AvoidRadius=0.0,bool bRequireExit=false);
    // Pickup callers may accept a wall hit within the final arrival tolerance.
    bool SetGoalNear(const FVector& Origin,const FVector& Target,const FQuakeCHullTrace& Trace,FString& Error,bool bPickupApproach=false);
    // Price a fresh route, including the connectors at both ends, without
    // replacing the current plan or its traversal progress. Ordinary-only
    // quotes are useful for short detours that must avoid special movement.
    struct FGoalQuote
    {
        FVector Origin=FVector::ZeroVector,Target=FVector::ZeroVector;
        bool bPickupApproach=false,bOrdinaryOnly=false,bFound=false,bHasTravelEstimate=false;
        double Cost=0.0;
        // Max double means the valid distance quote has no current timing.
        double TravelSeconds=0.0;
        FString Error;
    };
    // Reuse unchanged-world planning checks across the whole shortlist.
    void QuoteGoalsNear(TArrayView<FGoalQuote> Goals,const FQuakeCHullTrace& Trace) const;
    bool QuoteGoalNear(const FVector& Origin,const FVector& Target,const FQuakeCHullTrace& Trace,
        double& OutCost,FString& Error,bool bPickupApproach=false,bool bOrdinaryOnly=false) const;
    // Estimate remaining travel using movement speed and supported device
    // motion. Distance Cost remains unchanged; this is not a safety proof.
    bool EstimateTravelSeconds(const FVector& Origin,const FQuakeCHullTrace& Trace,double& Out,FString& Error) const;
    void ClearRouteIntentMemory() { RouteIntentMemory.Reset(); }
    // Finds a verified generated lift whose lower side is reachable and whose
    // upper side can reach the target, without admitting that lift to a route.
    bool FindPlatformAction(const FVector& Origin,const FVector& Target,const FQuakeCHullTrace& Trace,
        int32& OutPlatform,FVector& OutBoardingFloor,bool& bFound,FString& Error);
    // Inspect the current plan for its first closed stock door before walking
    // into it. This query never admits a blocked edge or changes the route.
    bool FindDoorOnRoute(const FVector& Origin,const FQuakeCHullTrace& Trace,int32& OutDoor,bool& bFound,FString& Error) const;
    // Counterfactual dependency search only: reports a closed door on a
    // potential route without installing or admitting that route for walking.
    bool FindDoorAction(const FVector& Origin,const FVector& Target,const FQuakeCHullTrace& Trace,
        int32& OutDoor,bool& bFound,FString& Error);
    bool Advance(const FVector& Origin,FQuakeCPlayerCommand& Command,bool& bArrived,FString& Error);
    // Up or down to the next waypoint for a swimmer. True while it's
    // climbing out onto dry floor near it, which takes facing the floor, or
    // swimming out from under a roof to climb out (facing the way it goes).
    bool SteerSwimming(const FVector& Origin,int32 WaterLevel,FQuakeCPlayerCommand& Command) const;
    bool IsRouteBlocked() const { return bRouteBlocked; }
    // The bot is no longer on its route at all: it fell off it, or a
    // teleporter it brushed set it down elsewhere, or it stands where a
    // walk it found can't begin. The route is blocked, but its goal is not
    // to blame, and the bot plans again at once.
    bool IsRouteLost() const { return bRouteLost; }
    // A physically unsuccessful candidate should not be selected again immediately.
    void AbandonStuckRoute(float Time);
    // On a lift's or a train's link, where standing to wait for the deck is part of the route.
    bool IsUsingPlatform() const;
    // On a lift's or a train's deck and riding it: the route keeps the bot
    // where it stands on the deck, so it can face and fight anyone it sees.
    bool IsRidingDeck() const;
    bool IsUsingSecretDoor() const;
    // Past a jump's run-up and running for its take-off, too fast to stop
    // at the edge it leaps from.
    bool IsRunningAtJump() const { return JumpRunup!=INDEX_NONE && JumpRunup==NextNode && LaunchedJump!=NextNode; }
    bool GetWaypoint(FVector& Out) const;
    // The player's centre at each point of the ordinary walk ahead, for a bot
    // that would jump along it. None before the route's first point.
    void GetWalkAhead(TArray<FVector>& Out) const;
    // Down from a jump along such a walk: goes on from what it has flown past.
    bool LandOnRoute(const FVector& Origin,FString& Error);
    // The graph's double jumps by number, for testing them, and a route of one.
    // Reckoned at the usual gravity, and beyond a beginner.
    bool MayDoubleJump() const;
    bool FindDoubleJump(int32 Which,FVector& OutStart,int32& OutLink) const;
    bool RouteDoubleJump(int32 Which,const FQuakeCHullTrace& Trace,FString& Error);
    // Remaining player-center waypoints from the existing plan only. Never
    // probes, replans or advances; excludes blocked and exhausted routes.
    void GetDebugRoute(TArray<FVector>& Out) const;
    bool GetDebugGoal(FVector& Out) const;
    const FQuakeBotNavigation::FPath& GetPath() const { return Path; }
    int32 GetNextNode() const { return Path.Nodes.IsValidIndex(NextNode) ? Path.Nodes[NextNode] : INDEX_NONE; }
    // Where the next node falls in GetPath().Nodes, or INDEX_NONE.
    int32 GetNextNodeIndex() const { return Path.Nodes.IsValidIndex(NextNode) ? NextNode : INDEX_NONE; }
#if WITH_DEV_AUTOMATION_TESTS
    int32 GetRecoveryProbeCount() const { return RecoveryProbeCount; }
    int32 GetOrdinaryWalkProbeCount() const { return OrdinaryWalkProbeCount; }
    int32 GetAlternateConnectorProbeCount() const { return AlternateConnectorProbeCount; }
    int32 GetSpecialLinkProbeCount() const { return SpecialLinkProbeCount; }
    int32 GetScoutedWalkProbeCount() const { return ScoutedWalkProbeCount; }
    int32 GetSwimProbeCount() const { return SwimProbeCount; }
    bool ProbeScoutedWalk(int32 Index,const FQuakeCHullTrace& Trace,bool& bAllowed,FString& Error)
    { return PrepareSpecialLinks(Trace,Error) && CheckScoutedWalk(Index,Trace,bAllowed,Error); }
    bool ProbeReachable(const FVector& Origin,const FQuakeCHullTrace& Trace,TArray<int32>& Out,FString& Error)
    { int32 Start=INDEX_NONE; return FindStart(Origin,Trace,Start,Error) && PrepareSpecialLinks(Trace,Error) && ReachableFrom(Start,Trace,Out,Error); }
    bool ProbeStart(const FVector& Origin,const FQuakeCHullTrace& Trace,int32& Out,FString& Error) const { return FindStart(Origin,Trace,Out,Error); }
    // Everything the current checks reach from one node, as a bot standing on it would plan.
    bool ProbeReachableFromNode(int32 Node,const FQuakeCHullTrace& Trace,TArray<int32>& Out,FString& Error)
    { Out.Reset(); return Graph.GetNodes().IsValidIndex(Node) && PrepareSpecialLinks(Trace,Error) && ReachableFrom(Node,Trace,Out,Error); }
    // A fresh plan-time decision for one link, or for a landing's way out.
    bool ProbeLink(int32 From,int32 Link,const FQuakeCHullTrace& Trace,bool& bAllowed,FString& Error)
    { return PrepareSpecialLinks(Trace,Error) && CheckLink(From,Link,Trace,bAllowed,Error); }
    bool ProbeExit(int32 Node,const FQuakeCHullTrace& Trace,bool& bFound,FString& Error)
    { return PrepareSpecialLinks(Trace,Error) && HasUsableExit(Node,Trace,true,bFound,Error); }
    bool ProbeExitApproach(int32 Node,int32 Link,const FQuakeCHullTrace& Trace,bool& bOpen,FString& Error)
    { return PrepareSpecialLinks(Trace,Error) && IsExitApproachOpen(Node,Link,Trace,bOpen,Error); }
#endif
private:
    // A decision of a double jump begun or in the air (QuakeBotDoubleJump.h). True always.
    bool FollowDoubleJump(const FVector& Origin,const FVector& Velocity,bool bGrounded,FQuakeCPlayerCommand& Command);
    bool IsIntentionalPlatformStep(int32 Edge,int32 Step,const FVector& Origin) const;
    int32 IntentionalPlatform=INDEX_NONE,IntentionalApproach=INDEX_NONE,IntentionalPlatformFrom=INDEX_NONE;
    bool FindStart(const FVector& Origin,const FQuakeCHullTrace& Trace,int32& Out,FString& Error) const;
    struct FStartConnector { int32 Node=INDEX_NONE; bool bDirect=false; FQuakeBotWalkProbe::FSwimPrediction Swim; };
    bool IsAlternateStartBlocked(int32 Primary,int32 Target,float Time) const;
    bool PrepareAlternateStarts(const FVector& Origin,int32 Primary,const FQuakeCHullTrace& Trace,FString& Error);
    void SelectStartConnector(const FStartConnector& Connector);
    bool SetGoalNearFrom(int32 Start,const FVector& Target,const FQuakeCHullTrace& Trace,FString& Error,bool bPickupApproach);
    bool IsStartNodeUsable(int32 Node,const FQuakeCHullTrace& Trace,bool& bAllowed,FString& Error) const;
    bool GetTeleportTransit(int32 Node,const FQuakeCHullTrace& Trace,int32& Edge,int32& Trigger) const;
    bool SetRoute(int32 Start,int32 Goal,const FQuakeCHullTrace& Trace,FString& Error);
    bool PrepareSpecialLinks(const FQuakeCHullTrace& Trace,FString& Error);
    void ResetOrdinaryBatch() { OrdinaryBatchTrace=nullptr; OrdinaryBatchState.Reset(); }
    bool CheckLink(int32 From,int32 LinkIndex,const FQuakeCHullTrace& Trace,bool& bAllowed,FString& Error,bool bCommitted=false);
    bool CheckDirectWalk(const FVector& From,const FVector& To,const FQuakeCHullTrace& Trace,bool& bClear,FString& Error,bool bAllowDoor=false,double PickupRadius=0.0,
        TConstArrayView<int32> OwnTriggers=TConstArrayView<int32>()) const;
    bool GetBoardingTrigger(int32 Node,const FQuakeCHullTrace& Trace,int32& Trigger,FString& Error,int32* OutLift=nullptr) const;
    bool CheckWalkingTriggers(const FVector& From,const FVector& To,const FQuakeCHullTrace& Trace,bool& bClear,FString& Error,
        TConstArrayView<int32> OwnTriggers=TConstArrayView<int32>()) const;
    // Whether a player could run straight from one point to the other now:
    // an open hull sweep, no unsafe trigger, and ground under every stride.
    bool CheckOpenRun(const FVector& From,const FVector& To,const FQuakeCHullTrace& Trace,bool& bClear,FString& Error) const;
    bool CheckWalkingStep(const FVector& Origin,const FVector& Target,const FQuakeCHullTrace& Trace,bool& bClear,FString& Error,double PickupRadius=0.0,
        TConstArrayView<int32> OwnTriggers=TConstArrayView<int32>()) const;
    bool IsApproachBlocked(const FVector& From,const FVector& To,float Time) const;
    void MarkApproachBlocked(const FVector& From,const FVector& To,float Time);
    // Whether the hull ahead meets a door that opens as a player walks at
    // it, and the follower should keep going while it rises.
    bool IsWaitingForDoor(const FVector& Origin,const FVector& Target,const FQuakeCHullTrace& Trace,bool& bWait,FString& Error);
    void StopBlockedWalk(const FVector& Origin,FQuakeCPlayerCommand& Command);
    bool IsSimulatedPathClear(int32 LinkIndex,const FQuakeCHullTrace& Trace,bool& bClear,FString& Error) const;
    // OwnTriggers are the edicts of the device a walk leads to.
    bool IsSegmentOpen(const FVector& Start,const FVector& End,const FQuakeCHullTrace& Trace,bool& bOpen,FString& Error,
        TConstArrayView<int32> OwnTriggers=TConstArrayView<int32>()) const;
    bool IsBoxClearOfTriggers(const FBox& Box,const FQuakeCHullTrace& Trace,bool& bClear,FString& Error,
        TConstArrayView<int32> OwnTriggers=TConstArrayView<int32>()) const;
    bool IsExitApproachOpen(int32 Node,int32 Edge,const FQuakeCHullTrace& Trace,bool& bOpen,FString& Error) const;
    bool CaptureLiveTriggers(const FQuakeCHullTrace& Trace,FString& Error) const;
    // True when nothing solid but the world can lie in the swept box between
    // two points, so a hull sweep of it cannot hit anything the original fit
    // did not already see. False whenever that cannot be established, which
    // leaves the sweep to answer.
    bool IsSweptBoxClearOfSolids(const FVector& From,const FVector& To,const FQuakeCHullTrace& Trace) const;
    // Whether BatchSolids holds the solids now there, other than the client:
    // only inside a planning batch, and only when the capture succeeds.
    bool CaptureBatchSolids(const FQuakeCHullTrace& Trace) const;
    bool HasUsableExit(int32 Node,const FQuakeCHullTrace& Trace,bool bRefresh,bool& bFound,FString& Error);
    bool CheckScoutedWalk(int32 Index,const FQuakeCHullTrace& Trace,bool& bAllowed,FString& Error);
    bool CheckScoutedWalkLive(int32 Index,const FQuakeCHullTrace& Trace,bool& bAllowed,FString& Error) const;
    bool CheckScoutedSwim(int32 Index,const FQuakeCHullTrace& Trace,bool& bAllowed,FString& Error) const;
    bool CacheScoutedSwim(int32 Index,const FQuakeCHullTrace& Trace,FString& Error) const;
    bool CheckActiveSwim(const FVector& Origin,const FQuakeBotWalkProbe::FSwimPrediction& Prediction,bool& bClear,FString& Error,bool bCheckMomentum=true) const;
    bool PrepareScoutedSwim(int32 Edge,const FVector& Origin,const FVector& Target,FQuakeCPlayerCommand& Command,bool& bReady,FString& Error);
    bool CheckSwimBraking(const FVector& Origin,const FVector& Target,const FVector& Velocity,bool& bSafe,FString& Error) const;
    bool FollowScoutedSwim(int32 Edge,const FVector& Origin,const FVector& Target,FQuakeCPlayerCommand& Command,bool& bReached,FString& Error);
    void RequestScout(const FVector& Origin) const;
    bool FindOverlayPath(int32 Start,int32 Goal,const FQuakeCHullTrace& Trace,FQuakeBotNavigation::FPath& Out,FString& Error);
    bool ReachableFrom(int32 Start,const FQuakeCHullTrace& Trace,TArray<int32>& Out,FString& Error);
    bool SecretDoorPosition(int32 Link,FVector& Out,bool bAllowInactive=false) const;
    const FQuakeBotNavigation& Graph;
    const FQuakeBotNavigation::FWorldFit& Fit;
    int32 ClientEntity=0;
    const FQuakeBotTeleports* Teleports=nullptr;
    const FQuakeBotPlatforms* Platforms=nullptr;
    FQuakeCServer* StartRecoveryServer=nullptr;
    FQuakeBotSharedNavigation* SharedNavigation=nullptr;
    const FQuakeCHullTrace* RouteTrace=nullptr;
    bool bRecoveryBatch=false;
    mutable bool bRecoveryCached=false;
    mutable FVector CachedRecoveryOrigin=FVector::ZeroVector;
    mutable int32 CachedRecoveryNode=INDEX_NONE;
    mutable FQuakeBotWalkProbe::FSwimPrediction PendingSwimRecovery,CachedSwimRecovery;
    mutable int32 PendingSwimRecoveryNode=INDEX_NONE;
    TArray<FStartConnector> AlternateStarts;
    bool bAlternateStartsCached=false;
    FVector AlternateOrigin=FVector::ZeroVector;
    int32 AlternatePrimary=INDEX_NONE;
    const FQuakeCHullTrace* AlternateTrace=nullptr;
    FQuakeBotWalkProbe::FSwimPrediction ActiveSwimRecovery;
    bool bActiveSwimRecovery=false;
    // Trusted predictions remain client/world-bound and are checked against
    // current hazards on each use. Deferred probes prevent scan-order starvation.
    mutable TMap<int32,FQuakeBotWalkProbe::FSwimPrediction> SwimPlanCache;
    // Completed live safety results are reusable only inside an unchanged-world
    // planning batch. Deferred/failed predictions never enter this cache.
    mutable TMap<int32,bool> BatchSwimChecks;
    mutable TSet<int32> AttemptedSwimProbes;
    mutable TArray<int32> SwimPlanOrder,DeferredSwimProbes;
    mutable const FQuakeCHullTrace* SwimPlanTrace=nullptr;
    mutable uint64 SwimPlanGeneration=0,SwimPlanRevision=0;
    mutable float SwimProbeTime=-1.f;
    mutable int32 SwimProbeCount=0;
    FQuakeBotWalkProbe::FSwimPrediction ActiveScoutedSwim;
    int32 ActiveSwimEdge=INDEX_NONE,PreparingSwimEdge=INDEX_NONE,ArrivedSwimNode=INDEX_NONE;
    float SwimStarted=0.f,SwimProgressTime=0.f,SwimPreparationTime=0.f;
    FVector SwimProgressOrigin=FVector::ZeroVector;
    bool bPreparingSwim=false;
#if WITH_DEV_AUTOMATION_TESTS
    mutable int32 RecoveryProbeCount=0;
    int32 OrdinaryWalkProbeCount=0;
    int32 AlternateConnectorProbeCount=0;
    int32 SpecialLinkProbeCount=0;
    mutable int32 ScoutedWalkProbeCount=0;
#endif
    FQuakeBotNavigation::FPath Path;
    int32 NextNode=INDEX_NONE;
    bool bHasFinalPoint=false;
    bool bFinalPickupApproach=false;
    // The last leg to a submerged pickup is a predicted swim, not a walk.
    bool bFinalSwim=false;
    mutable bool bPendingDirectStart=false;
    bool bDirectStart=false;
    mutable bool bPendingAlternateStart=false;
    bool bAlternateStart=false;
    double FinalArrivalRadius=20.0;
    // Where the last refused corner pass was asked from, so a bot running up
    // to a corner it cannot cut asks again once per stride, not every frame.
    int32 PassRefusedNode=INDEX_NONE; FVector PassRefusedOrigin=FVector::ZeroVector;
    int32 DoorWait=INDEX_NONE; float DoorWaitStart=0.f;
    bool bRouteBlocked=false,bRouteLost=false;
    FVector FinalPoint=FVector::ZeroVector;
    bool bAllowDrops=false;
    bool bAllowJumps=false,bAllowDoubleJumps=false;
    FQuakeBotDoubleJump DoubleJump;
    bool bAllowTolerantWalks=false;
    int32 LaunchedDrop=INDEX_NONE;
    int32 JumpRunup=INDEX_NONE,LaunchedJump=INDEX_NONE;
    int32 ArrivedTeleport=INDEX_NONE;
    uint64 TeleportReceiptSequence=0;
    int32 BoardedPlatform=INDEX_NONE;
    // The route step whose train the bot stands on, and since when it has
    // been waiting for that train's deck.
    int32 BoardedTrain=INDEX_NONE; float TrainWaitStart=-1.f;
    bool ReadTrainDeck(int32 Link,FBox& Deck) const;
    int32 EngagedSecretDoor=INDEX_NONE;
    float SecretDoorShotTime=-1.f;
    // Fixed-endpoint checks: 2 unknown, 1 clear, 0 blocked. Reused across
    // goals only within an explicit unchanged-world planning batch.
    TArray<uint8> SpecialLinkState;
    // Only fixed-endpoint, fitted ordinary edge sweeps survive across goals
    // within one explicit unchanged-world batch. Active motion never uses it.
    TArray<uint8> OrdinaryBatchState;
    const FQuakeCHullTrace* OrdinaryBatchTrace=nullptr;
    uint64 OrdinaryBatchRevision=0,OrdinaryBatchGeneration=0;
    float OrdinaryBatchTime=-1.f;
    int32 OrdinaryBatchNodes=0;
    TArray<uint8> ScoutedWalkState;
    TArray<FBox> GeneratedTriggers;
    TArray<FBox> GeneratedSolids;
    // Unsafe trigger bounds for live link checks, captured from LiveTriggerTrace
    // at LiveTriggerTime; at most once per plan, planning batch or server
    // frame. A null trace means capture again.
    mutable TArray<FBox> LiveTriggers;
    mutable TArray<int32> LiveTriggerEntities; // The edict of each box in LiveTriggers.
    // Triggers that close a passage that reopens by itself: crossable only by
    // a walk that stays out of the sweeps recorded against each one.
    mutable TMap<int32,TArray<FBox>> LiveClosingTriggers;
    mutable const FQuakeCHullTrace* LiveTriggerTrace=nullptr;
    mutable float LiveTriggerTime=-1.f;
    // The bounds of everything solid that is not the world, captured for a
    // planning batch so an ordinary edge nowhere near any of them can be
    // cleared by box against them instead of by hull sweep. Captured on the
    // same terms as LiveTriggers: a null trace means capture again.
    mutable TArray<FBox> BatchSolids;
    mutable const FQuakeCHullTrace* BatchSolidTrace=nullptr;
    mutable float BatchSolidTime=-1.f;
    const FQuakeCHullTrace* CachedGeneratedTrace=nullptr;
    int32 ObservedWalk=INDEX_NONE;
    int32 LastVisitedNode=INDEX_NONE;
    FVector ObservedWalkStart=FVector::ZeroVector,ObservedWalkPrevious=FVector::ZeroVector;
    FQuakeBotRouteFailures LocalRouteFailures;
    FQuakeBotRouteIntentMemory RouteIntentMemory;
    struct FFailedApproach { FVector From,To; float Last=0,RetryAt=0; int32 Count=0; };
    TArray<FFailedApproach> FailedApproaches;
    FVector LastRouteOrigin=FVector::ZeroVector;
    int32 PreparingWalkEdge=INDEX_NONE;
};
