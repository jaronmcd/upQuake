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

/** How deep a player is, from the waterlevel field. id's SV_CheckWaterTransition
 * writes the contents value into waterlevel rather than a level whenever a tossed
 * entity is out of liquid, so one that has come to rest on dry ground reports
 * CONTENTS_EMPTY, which is -1. A dead player is MOVETYPE_TOSS, so a bot carries
 * that -1 from its own corpse until the next player frame works its depth out
 * again. Anything that is not one of Quake's own 1 to 3 means not in water. */
namespace QuakeBotWater
{
    inline int32 LevelOf(float Raw)
    { return FMath::IsFinite(Raw) && Raw >= 1.f && Raw <= 3.f ? FMath::TruncToInt(Raw) : 0; }
}

#include "CoreMinimal.h"
#include "QuakeBotSteering.h"
#include "QuakeBotStrafeJump.h"
#include "QuakeBotNavigator.h"
#include "QuakeBotAim.h"
#include "QuakeBotGoals.h"
#include "QuakeBotButtons.h"
#include "QuakeBotTriggerAction.h"
#include "QuakeBotAir.h"
#include "QuakeBotRocketJump.h"
#include "QuakeBotRecovery.h"
#include "QuakeBotSwimOut.h"
#include "QuakeBotCombatMovement.h"
#include "QuakeBotDodge.h"
#include "QuakeBotDebug.h"
#include "QuakeBotControlGoals.h"
#include "QuakeBotAwareness.h"
#include "QuakeBotGaze.h"
#include "QuakeBotWallSlide.h"
#include "QuakeBotLedgeGuard.h"
#include "QuakeBotPressure.h"
#include "QuakeBotTactics.h"
#include "QuakeBotOpponent.h"
#include "QuakeBotGunnery.h"
#include "QuakeBotForecast.h"
#include "QuakeBotPickups.h"
#include "QuakeBotViewMotor.h"
#include "QuakeBotBlindFire.h"

class FQuakeCGameWorld;
class FQuakeBotTeleports;
class FQuakeBotPlatforms;
class FQuakeBotSharedNavigation;

// Presets on the style knobs, for direct users and test fixtures. Balanced
// preserves the original controller. Rosters give each bot its character's style.
enum class EQuakeBotPersonality : uint8 { Balanced, Aggressor, Camper };

/** Native bot controller for an owned scripted client. Perception, combat,
 * navigation and resource recovery produce ordinary Quake player commands. */
class FQuakeBotBrain
{
public:
    enum class EBehavior : uint8 { Dead, Air, Traversal, Activation, Recovery, Fight, Chase, NearbyPickup, Camp, Travel, Search };
    FQuakeBotBrain(FQuakeCGameWorld& InGame,int32 InEntity,const FQuakeBotNavigation& InGraph,
        const FQuakeBotNavigation::FWorldFit& InFit,const FQuakeBotTeleports* InTeleports=nullptr,float InSkill=-1.f,
        const FQuakeBotPlatforms* InPlatforms=nullptr,FQuakeBotSharedNavigation* InSharedNavigation=nullptr);
    // Called between world frames; stages exactly one command for this client.
    bool Think(FString& Error,bool bAllowPlanning=true);
    float GetSkillOverride() const { return SkillOverride; }
    void SetTacticalMap(const FString& Name) { TacticalMap=Name; }
    void SetStyle(const FQuakeBotStyle& InStyle);
    void SetPersonality(EQuakeBotPersonality InPersonality) { SetStyle(FQuakeBotStyle::FromPersonality(InPersonality)); }
    const FQuakeBotStyle& GetStyle() const { return Style; }
    // A read-only description for the local spectator; it never plans or advances a route.
    TArray<FString> GetDebugLines() const;
    bool FindDoubleJump(int32 Which,FVector& OutStart) const;	// developer test: sv_botdouble
    void TryDoubleJump(int32 Which) { DoubleTrial=Which; }
    void TryRocketJump() { bRocketTrial=true; }	// developer test: sv_botrocket
    bool GetDebugSnapshot(FQuakeBotDebugSnapshot& Out, bool bDetails = true) const;
#if WITH_DEV_AUTOMATION_TESTS
    FString DescribeLastDecision() const;
    int32 GetPlanCount() const { return PlanCount; }
    int32 GetLastPlannedItem() const { return LastPlannedItem; }
    float GetLastSideMove() const { return LastSide; }
    float GetLastHeardTime() const { return LastHeardTime; }
    FVector GetLastHeardOrigin() const { return LastHeardOrigin; }
    bool LastPlanWasPursuit() const { return bLastPlanPursuit; }
    int32 GetPerceptionScans() const { return PerceptionScans; }
    int32 GetLastEnemy() const { return LastEnemy; }
    int32 GetTriggerActionsStarted() const { return TriggerActionsStarted; }
    int32 GetTriggerActionsSucceeded() const { return TriggerActionsSucceeded; }
    int32 GetRocketJumpsStarted() const { return RocketJumpsStarted; }
    int32 GetRocketJumpsSucceeded() const { return RocketJumpsSucceeded; }
    int32 GetProactiveDoorActions() const { return ProactiveDoorActions; }
    int32 GetMechanismResumes() const { return MechanismResumes; }
    bool HasMechanismDestination() const { return MechanismDestination.IsSet(); }
    int32 GetMechanismDestinationItem() const { return MechanismDestination ? MechanismDestination->Item : INDEX_NONE; }
    bool IsRocketJumpActive() const { return RocketJump.IsActive(); }
    bool IsRecovering() const { return Recovery.IsActive(); }
    int32 GetRecoveryStarts() const { return Recovery.GetStarts(); }
    int32 GetRecoveriesCompleted() const { return Recovery.GetCompletions(); }
    int32 GetRecoveryPlannedItem() const { return Recovery.GetPlannedItem(); }
    bool GetRecoveryGoal(FVector& Out) const { return Recovery.GetGoal(Out); }
    bool IsDodgingProjectile() const { return bLastDodge; }
    bool IsTravelingUnderFire() const { return bTravelingUnderFire; }
    int32 GetDodgeStarts() const { return DodgeStarts; }
    bool IsButtonActionActive() const { return Buttons.IsActive(); }
    bool IsCampRoute() const { return bCampRoute; }
    bool IsCamping() const { return bCamping; }
    int32 GetCampAttempts() const { return CampAttempts; }
    int32 GetCampRoutesStarted() const { return CampRoutesStarted; }
    int32 GetCampVisits() const { return CampVisits; }
    double GetCampPlanMaxMs() const { return CampPlanMaxMs; }
    FVector GetCampTarget() const { return CampTarget; }
    FVector GetCampWatchPoint() const { return CampWatch; }
    void SetNextCampTime(float Time) { NextCampAttempt=Time; }
    bool SetTestGoal(const FVector& Origin,int32 Goal,const FQuakeCHullTrace& Trace,float Time,FString& Error)
    {
        bHasRoute=Navigator.SetGoal(Origin,Goal,Trace,Error);
        if (bHasRoute) { ProgressOrigin=Origin; ProgressTime=Time; }
        return bHasRoute;
    }
    int32 GetPendingDoor() const { return PendingDoor; }
#endif
private:
    void RememberMechanismDestination(const FVector& Floor,int32 Item,uint64 Generation,float Time,bool bPursuit=false,bool bCamp=false);
    void ReleaseMechanismDestination(float Time,bool bFailed);
    bool UpdateMechanismDestination(FQuakeCServer& Server,float Time,FString& Error);
    bool ResumeMechanismDestination(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,const FVector& Origin,float Time,FString& Error);
    bool FinishControlOutcome(FQuakeCServer& Server,FQuakeBotControlGoals::EOutcome Outcome,float Time,FString& Error);
    bool PlanRequiredMechanism(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,const FVector& Origin,
        int32 Device,float Time,bool& Found,FString& Error,const FVector* Boarding=nullptr,bool* OutDeferred=nullptr);
    bool StageCommand(const FQuakeCPlayerCommand& Command, bool bSwimming, FString& Error);
    void RecordBehavior();
    // The immediate activity and the committed intent, as the overlay and the
    // training summary both report them.
    const TCHAR* GetActivity() const;
    static const TCHAR* BehaviorName(EBehavior Value);
    bool HasPreciseRouteInput() const;
    bool ReleaseBlockedFall(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,FQuakeCPlayerCommand& Command,
        const FVector& Origin,const FVector& Velocity,bool bCanRelease,float Time,FString& Error);
    // Stops a walk, or a coast, that would carry the bot into lava or slime
    // before it next decides (FQuakeBotLedgeGuard). Never a swim, a jump, a
    // device's or a mechanism's move, or a route's jump, drop or lift.
    bool GuardLedge(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,FQuakeCPlayerCommand& Command,const FVector& Origin,
        const FVector& Velocity,bool bAirborne,bool bHeld,float Delta,FString& Error);
    float GetAggression() const;
    FQuakeCGameWorld& Game;
    int32 Entity;
    uint64 OwnedGeneration = 0;
    FVector LastWishMove = FVector::ZeroVector;
    float SkillOverride=-1.f;
    FString TacticalMap;
    float NextPatrol=0.f,NextEscape=0.f,NextShelfProbe=0.f;
    int32 LastExit=INDEX_NONE;
    float LastMiss=-100.f,WanderUntil=0.f;
    FVector MissOrigin=FVector::ZeroVector;
    TArray<FQuakeBotOpponent> Opponents;
    int32 NoticedCues=0,NoticedOn=INDEX_NONE;   // told of in a developer's console
    float TurnRate=0.f;
    // How it's been shooting, and how long its target should stay in sight
    FQuakeBotGunnery Gunnery;
    uint64 LastHitSequence=0;
    float NextWindowCheck=-1.f;
    double SightWindow=FQuakeBotGunnery::Longest;
    int32 WindowEnemy=INDEX_NONE;
    int32 Forecasts=0;
    // Where whoever it was watching has got to, out of sight (FQuakeBotForecast)
    bool Foresee(const FVector& Here,const FVector& Velocity,FVector& Out) const;
    float Momentum=0.f,PreviousScore=0.f;
    float NextFeint=0.f,FeintStart=-100.f;
    FQuakeBotStyle Style;
    FQuakeBotSteering Steering;
    uint32 AggressivePlans=0;
    const FQuakeBotNavigation& Graph;
    const FQuakeBotNavigation::FWorldFit& Fit;
    FQuakeBotNavigator Navigator;
    FQuakeBotButtons Buttons;
    FQuakeBotTriggerAction TriggerAction;
    FQuakeBotAim Aim;
    FQuakeBotViewMotor ViewMotor;
    FQuakeBotAwareness Awareness;
    FQuakeBotTactics Tactics;
    EBehavior Behavior=EBehavior::Search;
    float BehaviorSince=0.f;
    int32 BehaviorTransitions=0;
    FString BehaviorReason;
    FQuakeBotAir Air;
    FQuakeBotRocketJump RocketJump;
    FQuakeBotStrafeJump StrafeJump;
    uint32 StrafeFrame=0;	// the last it was thought about in the air
    bool bRocketTrial=false; int32 DoubleTrial=INDEX_NONE;
    FQuakeBotRecovery Recovery;
    FQuakeBotCombatMovement CombatMovement;
    FQuakeBotDodge Dodge;
    FQuakeBotControlGoals ControlGoals;
    TOptional<FQuakeBotControlGoals::FGoal> ActiveControlGoal;
    bool bActiveControlTrigger=false;
    struct FMechanismDestination
    {
        FVector Floor=FVector::ZeroVector;
        int32 Item=INDEX_NONE,Attempts=0;
        uint64 Generation=0;
        float Started=0.f,Deadline=0.f;
        float ObservationTime=-1000.f;
        int32 Threat=INDEX_NONE;
        uint64 ThreatGeneration=0;
        bool bPursuit=false,bCamp=false,bWaitingAction=true,bTrigger=false;
    };
    TOptional<FMechanismDestination> MechanismDestination;
    FQuakeBotSharedNavigation* SharedKnowledge=nullptr;
    float NextRouteMechanismCheck=0.f,NextObjectiveScout=0.f;
    int32 MechanismResumes=0,MechanismFailures=0;
    const FQuakeBotPlatforms* ControlPlatforms=nullptr;
    int32 PendingControlRide=INDEX_NONE;
    float ControlRideDeadline=-1.f;
    bool bControlWasTrigger=false;
    float NextControlTime=0.f;
    FString ControlPurpose;
    bool bLastDodge=false;
    // The map's voids, and the way over a deadly drop beside an opponent
    // (FQuakeBotPressure). Each is looked at again now and then.
    TArray<FBox> Voids;
    float NextVoidCheck=-1.f,NextDropCheck=-1.f,CatchLoggedUntil=-1.f;
    FVector FoeDrop=FVector::ZeroVector;
    int32 DropEnemy=INDEX_NONE;
    bool LookForDrop(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,int32 Enemy,const FVector& Standing,const FVector& Shot,
        float Time,FString& Error);
    // The last move was a stop short of lava or slime (FQuakeBotLedgeGuard).
    bool bLedgeStop=false;
    // When the stops on a retreat's route began, and the last one seen.
    float LedgeStopSince=-1.f,LedgeStopSeen=-1.f;
    // Said once while a client is waiting for the game to put it in the server.
    bool bReportedNotInServer=false;
    // A sighting beyond the held weapon's reach leaves the tour running.
    bool bTravelingUnderFire=false;
    // How long this opponent has been in view. A glimpse across the map must
    // not cancel a tour, but a fight that keeps going has to be answered.
    float EnemyContactSince=-1.f;
    int32 ContactEnemy=INDEX_NONE;
    // Reported on the debug overlay: distant fights routed to rather than
    // stopped for, frames spent travelling through one, and the longest
    // unbroken sighting, which is what the patience above is measured against.
    int32 FightRoutesPlanned=0,TravelFightFrames=0,StuckRoutes=0,FailedPlans=0,ConfinementFrames=0,HeardPickups=0;
    int32 LearnedIntercepts=0,ContestedPlans=0,RecognizedShots=0;
    float LongestContact=0.f;
    uint64 ContactGeneration=0;
    int32 DodgeStarts=0;
    float NextRocketJumpTime=0.f;
    bool bCampRoute=false,bCamping=false;
    float NextCampAttempt=-1.f,CampUntil=0.f,NextCampCheck=0.f,CampHealth=0.f,LastHealth=0.f;
    FVector CampTarget=FVector::ZeroVector,CampWatch=FVector::ZeroVector;
    // An item the bot came to before it respawned, and waits at, as a player
    // times one: until AwaitUntil, pacing between its spot and AwaitBack
    // units back the way the bot came.
    int32 AwaitedItem=INDEX_NONE;
    // Off it meanwhile, watching a way in (QuakeBotPost.h)
    bool bPosted=false;
    FVector PostStand=FVector::ZeroVector,PostWatch=FVector::ZeroVector;
    // Seconds between the big items of the map, by route; negative if there's none.
    struct FLeg { FVector From,To; double Seconds; };
    TArray<FLeg> Legs;
    // Raise the big items' scores by the round each begins (QuakeBotRounds.h).
    void ScoreRounds(const FQuakeCHullTrace& Trace,TConstArrayView<FQuakeBotPickups::FCandidate> Stops,TArray<FQuakeBotPickups::FCandidate>& Candidates,float Time);
    uint64 AwaitedGeneration=0;
    // CurrentItem was gone when the bot set out for it, due back by then.
    bool bCurrentItemTimed=false;
    // And it's one to hold the way in for (QuakeBotPost.h).
    bool bCurrentItemHeld=false;
    float AwaitedAt=0.f,AwaitUntil=-1.f;
    FVector AwaitSpot=FVector::ZeroVector,AwaitBack=FVector::ZeroVector;
    FVector ObservedEnemyOrigin=FVector::ZeroVector,ObservedEnemyVelocity=FVector::ZeroVector;
    float ObservedEnemyTime=-1000.f;
    int32 ObservedEnemy=INDEX_NONE;
    uint64 ObservedEnemyGeneration=0;
    FRandomStream Random;
    uint32 Frames=0;
    bool bHasRoute=false;
    bool bPursuitRoute=false;
    // Sight loss can occur while a jump or device owns movement. Keep the
    // request until ordinary planning can act on the same valid observation.
    int32 PendingPursuitEnemy=INDEX_NONE;
    uint64 PendingPursuitGeneration=0;
    float PendingPursuitSeenTime=-1000.f;
    bool bSeekingAir=false;
    float SubmergedSince=-1.f;
    float NextPlanTime=0.f;
    float ProgressTime=0.f;
    float PlatformWaitSince=-1.f;
    FVector ProgressOrigin=FVector::ZeroVector;
    // Independent of planning retries: choosing the same blocked route again
    // must not buy another full interval of running against an obstacle.
    FVector GroundProgressOrigin=FVector::ZeroVector;
    float GroundProgressSince=-1.f;
    float SlowFallSince=-1.f,ReleaseFallUntil=-1.f;
    float LastThinkTime=-1.f;
    FVector LastSeenOrigin=FVector::ZeroVector;
    float LastSeenTime=-1000.f;
    uint64 LastHeardSequence=0;
    float LastHeardTime=-1000.f;
    FVector LastHeardOrigin=FVector::ZeroVector;
    // Briefly face a newly heard location, without guessing where its source moved.
    float SoundFocusUntil=-1.f;
    // The last sound came through a wall: look the open ways toward it instead.
    bool bSoundBehindWall=false;
    // Running on with no route, looking around as it goes.
    bool bIdleScanning=false;
    // Kept while route-less so the bot runs on instead of shuffling in place.
    FVector WanderHeading=FVector::ZeroVector;
    uint8 WanderWay=0; // how WanderHeading was found: 0 on the flat, 1 by stairs, 2 on the flat for less
    // Out of the water when no plan found a route from it (FQuakeBotSwimOut).
    FQuakeBotSwimOut SwimOut;
    bool bSwimPlanFailed=false;
    // Until when a swimmer whose route was refused before it got anywhere
    // swims out or on rather than planning again.
    float SwimRefusedUntil=-1.f;
    // Where to look with nothing in sight.
    FQuakeBotGaze Gaze;
    // Rockets at an opponent out of sight (FQuakeBotBlindFire): the sighting
    // or sound they're fired after (its LastSeenTime), how many have gone and
    // the rockets held before, the shot the view is turning onto, when it's
    // next looked for, and whether the aim was on one last frame.
    float BlindFireFor=-1000.f,BlindRockets=0.f,NextBlindCheck=-1.f;
    int32 BlindShots=0;
    bool bHasBlindShot=false,bBlindAiming=false;
    FQuakeBotBlindFire::FShot BlindShot;
    // Going round a wall met square on.
    FQuakeBotWallSlide::FRound WallRound;
    float NextWeaponTime=0.f;
    // To use something carried, with whatever else is done this frame
    uint8 UseImpulse=0; float NextUseTime=0.f;
    float NextFightRouteTime=0.f;
    FQuakeBotGoals::FAvoidedItems AvoidedItems;
    FQuakeBotGoals::FTourMemory Tour;
    FQuakeBotPickups::FItemMemory ItemMemory;
    // The long term goal, kept across fights. Quake's own bots pick one and
    // hold it until they reach it or give up, taking nearby pickups on the way;
    // rescoring after every skirmish is what makes a bot dart about.
    FVector LongTermGoal=FVector::ZeroVector; // Floor position for SetGoalNear.
    bool bHasLongTermGoal=false;
    int32 LongTermItem=INDEX_NONE;
    uint64 LongTermItemGeneration=0;
    float LongTermUntil=0.f;
    // One temporary pickup at a time; the long-term destination stays intact.
    bool bNearbyGoal=false;
    int32 NearbyItem=INDEX_NONE;
    uint64 NearbyItemGeneration=0;
    float NearbyUntil=0.f,NextNearbyTime=0.f;
    int32 CurrentItem=INDEX_NONE;
    uint64 CurrentItemGeneration=0;
    int32 PendingDoor=0, PendingItem=INDEX_NONE;
    uint64 PendingDoorGeneration=0, PendingItemGeneration=0;
    int32 QueuedDoor=0;
    float QueuedDoorTime=-1000.f;
    float NextButtonTime=0.f;
    float NextPlatformTime=0.f;
    float NextTriggerAttemptTime=0.f;
    float NextPerceptionScanTime=-1.f;
    int32 CachedEnemy=INDEX_NONE;
    uint64 CachedEnemyGeneration=0;
    int32 CachedTargetLight=255;
    bool bContactGrace=false;
    float LastVisibleEnemyTime=-1000.f;
    FVector LastVisibleEnemyEye=FVector::ZeroVector;
    int32 LastEnemy=INDEX_NONE, LastItem=INDEX_NONE;
    float LastForward=0.f, LastSide=0.f;
    float LastUp=0.f;
    bool bLastJump=false;
    bool bLastRoute=false, bLastAttack=false;
    FString LastPlanError;
    // Which decision installed the destination the bot is travelling to, and
    // whether it reached the previous one or changed its mind. Diagnostic
    // only: nothing reads these to decide anything.
    const TCHAR* GoalSource=TEXT("none");
    // Cumulative, because installing a new destination would erase a flag
    // before anything could read it. A reader takes differences.
    int32 GoalArrivals=0;
    // Source line of the most recent place the route was given up, so the
    // churn can be attributed without labelling twenty call sites by hand.
    int32 RouteDropLine=0;
    // Who owned the view this frame and what yaw they wanted. Diagnostic only.
    const TCHAR* ViewSource=TEXT("none");
    float ViewWishYaw=0.f;
    FString LastRouteEnd;
#if WITH_DEV_AUTOMATION_TESTS
    friend class FQuakeBotDebugSnapshotTest;
    friend class FQuakeBotRespawnMemoryTest;
    friend class FQuakeBotTourHandoffTest;
    friend class FQuakeBotPlanningWanderTest;
    friend class FQuakeBotProactiveControlTest;
    friend class FQuakeBotNearbyPickupTest;
    friend class FQuakeBotPickupRouteRankingTest;
    friend class FQuakeBotTacticalAwarenessTest;
    friend class FQuakeBotEnemyCommitmentTest;
    friend class FQuakeBotContactGraceTest;
    friend class FQuakeBotMechanismDestinationTest;
    friend class FQuakeBotActionSequenceBrainTest;
    bool bLastPlanPursuit=false;
    int32 PlanCount=0, LastPlannedItem=INDEX_NONE;
    int32 PerceptionScans=0;
    int32 TriggerActionsStarted=0,TriggerActionsSucceeded=0;
    int32 RocketJumpsStarted=0,RocketJumpsSucceeded=0;
    int32 ProactiveDoorActions=0;
    int32 CampAttempts=0,CampRoutesStarted=0,CampVisits=0;
    double CampPlanMaxMs=0.0;
#endif
};
