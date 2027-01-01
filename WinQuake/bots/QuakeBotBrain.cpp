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
#include "QuakeBotBrain.h"
#include "QuakeBotWaterJump.h"
#include "QuakeBotTrial.h"
#include "QuakeCGameWorld.h"
#include "QuakeCMapWorld.h"
#include "QuakeCPlayerInput.h"
#include "QuakeCClientThink.h"
#include "QuakeCServer.h"
#include "QuakeCHullTrace.h"
#include "QuakeCWorldSounds.h"
#include "QuakeBotSenses.h"
#include "QuakeBotCamp.h"
#include "QuakeBotPost.h"
#include "QuakeBotRounds.h"
#include "QuakeBotWeapons.h"
#include "QuakeBotGoals.h"
#include "QuakeBotSharedNavigation.h"
#include "QuakeBotPickups.h"
#include "QuakeBotSkill.h"
#include "QuakeBotSwimBrake.h"
#include "QuakeCvars.h"
#include "QuakeTrainingTrace.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"
#include "Misc/ScopeExit.h"

namespace
{
    struct FTraffic
    {
        const TCHAR* Map;
        FVector Start,End;
        int32 Recordings;
    };

    // Match a nearby corridor on the same floor. For a pursuit, require
    // agreement with observed movement. Without it, only suggest patrols
    // and places to watch. The navigator still has to find a legal route.
    const FTraffic* Traffic(const FString& Map,const FVector& Here,const FVector& Motion)
    {
        static const FTraffic Legs[]={
#include "QuakeBotRoutes.inl"
        };
        const bool bChase=!Motion.IsNearlyZero();
        const FVector Heading=Motion.GetSafeNormal2D();
        const FTraffic* Best=nullptr;
        double High=0;
        for (const FTraffic& Leg : Legs)
        {
            if (Map!=Leg.Map || FMath::Abs(Here.Z-Leg.Start.Z)>72) continue;
            const double Distance=FVector::Dist2D(Here,Leg.Start);
            if (Distance>(bChase ? 160 : 420) || FVector::Dist2D(Here,Leg.End)<200) continue;
            const double Alignment=bChase ? FVector::DotProduct(Heading,(Leg.End-Here).GetSafeNormal2D()) : 1.;
            if (Alignment<.55) continue;
            const double Score=Leg.Recordings*Alignment/(128.+Distance);
            if (Score>High) { High=Score; Best=&Leg; }
        }
        return Best;
    }

    // Prefer runs that began nearby and actually left the region. A failed
    // attempt is rotated out so a closed door cannot monopolize the search.
    const FTraffic* RecordedExit(const FString& Map,const FVector& Origin,const FVector& Center,
        double Radius,int32& Last)
    {
        static const FTraffic Exits[]={
#include "QuakeBotExits.inl"
        };
        int32 Best=INDEX_NONE;
        double High=0.;
        for (int32 I=0; I<UE_ARRAY_COUNT(Exits); ++I)
        {
            const auto& Leg=Exits[I];
            if (Leg.Map!=Map || FMath::Abs(Origin.Z-Leg.Start.Z)>72. ||
                FVector::DistSquared2D(Leg.End,Center)<FMath::Square(Radius+160.)) continue;
            const double Distance=FVector::Dist2D(Origin,Leg.Start);
            if (Distance>320.) continue;
            const double Score=Leg.Recordings*(I==Last ? .1 : 1.)/(Distance+64.);
            if (Score>High) { High=Score; Best=I; }
        }
        Last=Best;
        return Best==INDEX_NONE ? nullptr : &Exits[Best];
    }

    bool AvoidClippedWaterJump(const FQuakeCHullTrace& Trace,int32 Entity,const FVector& Origin,
        FQuakeCPlayerCommand& Command,FString& Error)
    {
        FQuakeCTraceResult Ceiling;
        const auto [Mins,Maxs]=Trace.StandingHull();
        if (!Trace.TraceEntityHull(Origin,Origin+FVector(0,0,12),Mins,Maxs,
            1,Entity,Ceiling,Error)) return false;
        if (Ceiling.Fraction>=1.f || Ceiling.PlaneNormal.Z>=-.5f) return true;

        // The game looks for a wall at the waist and none over it. Open air
        // there can still leave the player's head trapped under a ceiling.
        const FQuakeBotWaterJump Out=FQuakeBotWaterJump::Get();
        const auto Line=[&](const FVector& A,const FVector& B,FQuakeCTraceResult& Hit,FString& E) { return Trace.TraceLine(A,B,1,Entity,Hit,E); };
        const auto Contents=[&](const FVector& At,int32& Value,FString& E) { return Trace.PointContents(At,Value,E); };
        const auto ArmsJump=[&](double Yaw,bool& bArms) {
            const double Angle=FMath::DegreesToRadians(Yaw);
            FVector Launch;
            return Out.Check(Origin,FVector(FMath::Cos(Angle),FMath::Sin(Angle),0),Line,Contents,bArms,Launch,Error);
        };
        bool bArms=false;
        if (!ArmsJump(Command.ViewAngles.Y,bArms)) return false;
        if (!bArms) return true;
        for (const double Turn : {45.0,-45.0,90.0,-90.0,135.0,-135.0,180.0})
        {
            const double Yaw=Command.ViewAngles.Y+Turn;
            if (!ArmsJump(Yaw,bArms)) return false;
            if (bArms) continue;
            const FVector Swim=FQuakeBotCombatMovement::SwimWish(Command);
            Command.ViewAngles.Y=Yaw;
            Command.bAttack=false;
            FQuakeBotCombatMovement::ApplySwimMove(Swim,Command);
            break;
        }
        return true;
    }
}

FQuakeBotBrain::FQuakeBotBrain(FQuakeCGameWorld& InGame,int32 InEntity,const FQuakeBotNavigation& InGraph,
    const FQuakeBotNavigation::FWorldFit& InFit,const FQuakeBotTeleports* InTeleports,float InSkill,const FQuakeBotPlatforms* InPlatforms,
    FQuakeBotSharedNavigation* InSharedNavigation)
    : Game(InGame),Entity(InEntity),SkillOverride(InSkill),Graph(InGraph),Fit(InFit),Navigator(InGraph,InFit,InEntity,InTeleports,InPlatforms),
      Recovery(InGraph,InFit,InEntity,InTeleports,InPlatforms,InSharedNavigation),Random(137+InEntity)
{
    Aim.Seed(InEntity);
    Navigator.SetAllowDropCandidates(true); Navigator.SetAllowJumpCandidates(true); Navigator.SetAllowTolerantWalks(true);
    Navigator.SetSharedNavigation(InSharedNavigation);
    SharedKnowledge=InSharedNavigation;
    Air.SetSharedNavigation(InSharedNavigation,&Graph);
    if (FQuakeCMapWorld* Map=InGame.GetMap())
    {
        FQuakeCServer* Server = Map->GetOwnershipServer();
        Navigator.SetStartRecoveryServer(Server);
        if (Server && Server->GetHost().IsAlive(Entity)) OwnedGeneration = Server->GetHost().GetEntityGeneration(Entity);
        ControlPlatforms=InPlatforms;
    }
}

FQuakeBotStyle FQuakeBotStyle::FromPersonality(EQuakeBotPersonality Personality)
{
    FQuakeBotStyle Out;
    if (Personality==EQuakeBotPersonality::Aggressor) { Out.Aggression=.8f; Out.Patience=0.f; }
    else if (Personality==EQuakeBotPersonality::Camper) { Out.Aggression=.25f; Out.Patience=1.f; }
    return Out;
}

void FQuakeBotBrain::SetStyle(const FQuakeBotStyle& InStyle)
{
    if (Style==InStyle) return;
    if (bCampRoute) { bHasRoute=false; RouteDropLine=__LINE__; }
    bCampRoute=false; bCamping=false; NextCampAttempt=-1.f; NextPlanTime=0.f;
    Style=InStyle;
    Steering.Reset();
    CombatMovement.SetHabits(Style.Habits);
}

float FQuakeBotBrain::GetAggression() const
{
    const float Role=Style.Aggression+Momentum;
    return FMath::Clamp(Role+float((Entity*37)%11)*.01f-.05f,0.f,1.f);
}

bool FQuakeBotBrain::FindDoubleJump(int32 Which,FVector& OutStart) const
{
    int32 Link=INDEX_NONE;
    return Navigator.FindDoubleJump(Which,OutStart,Link);
}

bool FQuakeBotBrain::HasPreciseRouteInput() const
{
    if (!bHasRoute) return false;
    if (Navigator.IsUsingPlatform() || Navigator.IsUsingSecretDoor()) return true;
    const auto& Path=Navigator.GetPath();
    const int32 Next=Path.Nodes.IndexOfByKey(Navigator.GetNextNode());
    if (!Path.Links.IsValidIndex(Next-1)) return false;
    const int32 Link=Path.Links[Next-1];
    // Grounded jump/drop run-ups already own precise movement input.
    return !Graph.GetLinks().IsValidIndex(Link) || Graph.GetLinks()[Link].Type!=0 ||
        (Fit.TolerantWalkCandidate.IsValidIndex(Link) && Fit.TolerantWalkCandidate[Link]==5);
}

bool FQuakeBotBrain::GuardLedge(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,FQuakeCPlayerCommand& Command,const FVector& Origin,
    const FVector& Velocity,bool bAirborne,bool bHeld,float Delta,FString& Error)
{
    bLedgeStop=false;
    // A scouted walk is a plain walk the simulation found, played from a
    // standing start; at speed a bot can run past the edge it stopped on.
    // Unlike a jump, drop or lift, nothing else holds it back from lava.
    const auto& Path=Navigator.GetPath();
    const int32 Next=bHasRoute ? Path.Nodes.IndexOfByKey(Navigator.GetNextNode()) : INDEX_NONE;
    const bool bScoutedWalk=Path.Links.IsValidIndex(Next-1) && Path.Links[Next-1]<-1 && Path.Links[Next-1]!=MIN_int32;
    // A retreat's route has its own: its jump or drop over a pool, guarded
    // as a walk, stopped at the brim. On dm4 bots retreating north across
    // the lava pit at (180, -140) stood at its edge, 27 times in an hour.
    if (bHeld || Command.bJump || Buttons.IsActive() || TriggerAction.IsActive() || RocketJump.IsActive() ||
        (HasPreciseRouteInput() && !bScoutedWalk) || (Recovery.IsActive() && !Recovery.IsWalking())) return true;
    const double Yaw=FMath::DegreesToRadians(Command.ViewAngles.Y);
    const double Body=FMath::Max(.5,FMath::Cos(FMath::DegreesToRadians(Command.ViewAngles.X/3.0)));
    const FVector Wish=FVector(FMath::Cos(Yaw),FMath::Sin(Yaw),0)*(Command.ForwardMove*Body)+
        FVector(FMath::Sin(Yaw),-FMath::Cos(Yaw),0)*Command.SideMove;
    // Until the next decision, and a frame more to see it through.
    const int32 Hold=FMath::Clamp(FMath::RoundToInt(Delta*72.f),1,6)+1;
    FVector Safe;
    if (!FQuakeBotLedgeGuard::Check(Server,Trace,Entity,Origin,Velocity,!bAirborne,Wish,Hold,Safe,bLedgeStop,Error)) return false;
    if (bLedgeStop) FQuakeBotCombatMovement::ApplyWorldMove(Safe,Command);
    // A retreat's walk held at the brim is a route that won't do, and the
    // retreat's own check gives it up only after two seconds still: on dm4
    // bots stood at the lava by (-143, 356, -296) for 2 to 4 seconds a time.
    // Half a second held is a stop, not a step trimmed at speed.
    if (bLedgeStop && Recovery.IsActive())
    {
        const float Now=Server.GetTime();
        if (LedgeStopSince<0.f || Now<LedgeStopSeen || Now-LedgeStopSeen>.25f) LedgeStopSince=Now;
        LedgeStopSeen=Now;
        if (Now-LedgeStopSince>=.5f) { Recovery.GiveUpRoute(Now); LedgeStopSince=-1.f; }
    }
    return true;
}

bool FQuakeBotBrain::ReleaseBlockedFall(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,FQuakeCPlayerCommand& Command,
    const FVector& Origin,const FVector& Velocity,bool bCanRelease,float Time,FString& Error)
{
    if (!bCanRelease || Velocity.SizeSquared2D()>8.0*8.0 || Velocity.Z>0.0)
    { SlowFallSince=ReleaseFallUntil=-1.f; return true; }
    if (Time<ReleaseFallUntil)
    { Command.ForwardMove=Command.SideMove=0.f; return true; }

    // Air acceleration into a shaft's corner can cut the vertical speed to
    // one frame's gravity every frame. A normal fall only passes through
    // this speed for a moment.
    if (Velocity.Z< -24.0 || LastWishMove.SizeSquared2D()<64.0*64.0)
    { SlowFallSince=-1.f; return true; }
    if (SlowFallSince<0.f || Time<SlowFallSince) SlowFallSince=Time;
    if (Time-SlowFallSince<.25f) return true;
    SlowFallSince=Time;

    const auto [Mins,Maxs]=Trace.StandingHull();
    FQuakeCTraceResult Wall,Floor;
    if (!Trace.TraceEntityHull(Origin,Origin+LastWishMove.GetSafeNormal2D()*4.0,Mins,Maxs,0,Entity,Wall,Error)) return false;
    if (Wall.bStartSolid || Wall.bAllSolid || Wall.Fraction>=1.f || FMath::Abs(Wall.PlaneNormal.Z)>=.7) return true;
    // Let gravity carry the bot down only where it can land on dry world
    // geometry. A door or train may have moved by the time it gets there.
    if (!Trace.TraceEntityHull(Origin,Origin-FVector(0,0,192),Mins,Maxs,0,Entity,Floor,Error)) return false;
    if (Floor.bStartSolid || Floor.bAllSolid || Floor.Fraction>=1.f || Floor.HitEntity!=0 ||
        Floor.PlaneNormal.Z<.7 || Origin.Z-Floor.EndPosition.Z<=18.0) return true;
    int32 Contents=0;
    if (!Trace.PointContents(Floor.EndPosition-FVector(0,0,23),Contents,Error)) return false;
    if (Contents!=-1) return true;
    const FVector Path[]={Origin,Floor.EndPosition};
    bool bTrigger=false;
    if (!FQuakeBotWalkProbe::HasTriggerAlongPath(Server,Path,bTrigger,Error,false,nullptr,true)) return false;
    if (bTrigger) return true;

    ReleaseFallUntil=Time+.65f;
    Command.ForwardMove=Command.SideMove=0.f;
    return true;
}

void FQuakeBotBrain::RecordBehavior()
{
    EBehavior Next=EBehavior::Search; const TCHAR* Reason=TEXT("finding a useful route");
    if (LastHealth<=0) { Next=EBehavior::Dead; Reason=TEXT("waiting to respawn"); }
    else if (bSeekingAir) { Next=EBehavior::Air; Reason=TEXT("breathing takes priority"); }
    else if (RocketJump.IsActive() || HasPreciseRouteInput())
    { Next=EBehavior::Traversal; Reason=TEXT("finishing native traversal"); }
    else if (Buttons.IsActive() || TriggerAction.IsActive())
    { Next=EBehavior::Activation; Reason=MechanismDestination ? TEXT("solving a prerequisite for the retained destination") : TEXT("finishing a verified device action"); }
    else if (Recovery.IsActive()) { Next=EBehavior::Recovery; Reason=Recovery.GetActivity(); }
    else if (LastEnemy!=INDEX_NONE)
    { Next=bPursuitRoute ? EBehavior::Chase : EBehavior::Fight; Reason=Tactics.GetDecision().Reason; }
    else if (bContactGrace) { Next=EBehavior::Search; Reason=TEXT("briefly checking the last visual observation"); }
    else if (bNearbyGoal) { Next=EBehavior::NearbyPickup; Reason=TEXT("brief detour; main objective retained"); }
    else if (bCamping || bCampRoute) { Next=EBehavior::Camp; Reason=TEXT("holding a useful vantage"); }
    else if (bPursuitRoute) { Next=EBehavior::Chase; Reason=TEXT("investigating a bounded last observation"); }
    else if (Awareness.IsAlert(LastThinkTime)) { Next=EBehavior::Search; Reason=TEXT("searching after incoming damage"); }
    else if (bHasRoute) { Next=EBehavior::Travel; Reason=TEXT("continuing the committed objective"); }
    if (Next!=Behavior) { Behavior=Next; BehaviorSince=LastThinkTime; ++BehaviorTransitions; }
    BehaviorReason=Reason;
}

const TCHAR* FQuakeBotBrain::BehaviorName(EBehavior Value)
{
    static const TCHAR* const Names[]={TEXT("respawn"),TEXT("seek air"),TEXT("traverse"),TEXT("activate"),TEXT("recover"),
        TEXT("fight"),TEXT("chase"),TEXT("nearby pickup"),TEXT("camp"),TEXT("travel"),TEXT("search")};
    return Names[int32(Value)];
}

const TCHAR* FQuakeBotBrain::GetActivity() const
{
    return LastHealth<=0.f ? TEXT("dead") : bSeekingAir ? TEXT("seeking air") : RocketJump.IsActive() ? TEXT("rocket jumping") :
        bLastDodge ? TEXT("dodging projectile") : bLedgeStop ? TEXT("stopping short of a burning pool") : Recovery.IsActive() ? Recovery.GetActivity() :
        (!ControlPurpose.IsEmpty() && (TriggerAction.IsActive() || Buttons.IsActive())) ? *ControlPurpose :
        bTravelingUnderFire ? TEXT("traveling past a distant fight") : LastEnemy>0 ? CombatMovement.GetActivity() : bCamping ? TEXT("camping") :
        AwaitedItem!=INDEX_NONE ? TEXT("waiting for an item to respawn") :
        TriggerAction.IsActive() ? TEXT("using trigger") : Buttons.IsActive() ? TEXT("using button or platform") :
        bContactGrace ? TEXT("checking last sighting") : Awareness.IsAlert(LastThinkTime) ? TEXT("searching after incoming damage") :
        bPursuitRoute ? TEXT("pursuing") : bNearbyGoal ? TEXT("taking nearby pickup detour") : bHasRoute ? TEXT("following route") :
        LastWishMove.SizeSquared2D()>1.0 ? TEXT("wandering while planning") : TEXT("looking for a route");
}

TArray<FString> FQuakeBotBrain::GetDebugLines() const
{
    const TCHAR* Activity=GetActivity();
    const int32 Next=Navigator.GetNextNode();
    const FVector Point=Graph.GetNodes().IsValidIndex(Next) ? Graph.GetNodes()[Next].Origin : FVector::ZeroVector;
    TArray<FString> Lines;
    Lines.Add(FString::Printf(TEXT("Bot %d: %s"),Entity,Activity));
    Lines.Add(FString::Printf(TEXT("Intent %s for %.1fs: %s; confidence %.0f, aggression %.2f; %d transitions"),
        BehaviorName(Behavior),FMath::Max(0.f,LastThinkTime-BehaviorSince),*BehaviorReason,Tactics.GetDecision().Confidence,
        GetAggression(),BehaviorTransitions));
    const FString EnemyName=LastEnemy>0 ? FString::FromInt(LastEnemy) : TEXT("none");
    const FString ItemName=LastItem>0 ? FString::FromInt(LastItem) : TEXT("none");
    Lines.Add(FString::Printf(TEXT("Enemy %s  Item %s  Route %s  Attack %s"),*EnemyName,*ItemName,bLastRoute ? TEXT("yes") : TEXT("no"),bLastAttack ? TEXT("yes") : TEXT("no")));
    if (MechanismDestination)
        Lines.Add(FString::Printf(TEXT("Destination: item %d at %.0f %.0f %.0f; prerequisite depth %d; resumed %d abandoned %d"),
            MechanismDestination->Item,MechanismDestination->Floor.X,MechanismDestination->Floor.Y,MechanismDestination->Floor.Z,
            Buttons.GetPrerequisiteDepth(),MechanismResumes,MechanismFailures));
    FVector RecoveryGoal;
    if (Recovery.GetGoal(RecoveryGoal))
    {
        Lines.Add(FString::Printf(TEXT("Recovery goal: %.0f %.0f %.0f"),RecoveryGoal.X,RecoveryGoal.Y,RecoveryGoal.Z));
        Lines.Add(FString::Printf(TEXT("Recovery: %.1fs without progress; %d released"),
            Recovery.GetDiagnostics().NoProgressSeconds,Recovery.GetDiagnostics().ReleasedStalls));
    }
    else Lines.Add(Next==INDEX_NONE ? TEXT("Next node: none") : FString::Printf(TEXT("Next node %d: %.0f %.0f %.0f"),Next,Point.X,Point.Y,Point.Z));
    Lines.Add(FString::Printf(TEXT("Move: forward %.0f side %.0f up %.0f jump %s"),LastForward,LastSide,LastUp,bLastJump ? TEXT("yes") : TEXT("no")));
    if (bLastDodge) Lines.Add(FString::Printf(TEXT("Avoiding projectile %d; recovery %s"),Dodge.GetProjectile(),Recovery.GetActivity()));
    Lines.Add(FString::Printf(TEXT("Last plan (may be old): %s"),LastPlanError.IsEmpty() ? TEXT("not recorded") : *LastPlanError));
    Lines.Add(FString::Printf(TEXT("Last route end (may be old): %s"),LastRouteEnd.IsEmpty() ? TEXT("not recorded") : *LastRouteEnd));
    Lines.Add(FString::Printf(TEXT("Distant fights: %d routed, %d frames traveling, longest contact %.1fs"),
        FightRoutesPlanned,TravelFightFrames,LongestContact));
    Lines.Add(FString::Printf(TEXT("Stuck routes abandoned: %d; plans that found nothing: %d; confinement frames: %d"),StuckRoutes,FailedPlans,ConfinementFrames));
    return Lines;
}

bool FQuakeBotBrain::GetDebugSnapshot(FQuakeBotDebugSnapshot& Out, bool bDetails) const
{
    Out = FQuakeBotDebugSnapshot();
    const FQuakeCMapWorld* Map = Game.GetMap();
    FQuakeCServer* Server = Map ? Map->GetOwnershipServer() : nullptr;
    if (!Game.IsActive() || !Server || Entity < 2 || Entity > Server->GetMaxClients() || !OwnedGeneration ||
        !Server->GetHost().IsAlive(Entity) || Server->GetHost().GetEntityGeneration(Entity) != OwnedGeneration) return false;
    auto& Host = Server->GetHost();
    const auto& Program = Server->GetProgram();
    FString Error;
    auto Read = [&](const TCHAR* Name, int32 Count, float* Values) {
        FQuakeCDefinition Field; uint32 Words[3] = {};
        if (!Program.FindField(Name, Field) || !Host.ReadEntityField(Entity, Field.Offset, Count, Words, Error)) return false;
        FMemory::Memcpy(Values, Words, Count * sizeof(float));
        for (int32 I = 0; I < Count; ++I) if (!FMath::IsFinite(Values[I])) return false;
        return true;
    };
    float Position[3], Velocity[3], Health = 0.f, Dead = 0.f;
    if (!Read(TEXT("origin"), 3, Position) || !Read(TEXT("velocity"), 3, Velocity) ||
        !Read(TEXT("health"), 1, &Health) || !Read(TEXT("deadflag"), 1, &Dead)) return false;
    Out.Entity = Entity;
    Out.Health=Health;
    Out.RequestedReversals=Steering.Requested.Count;
    Out.FilteredReversals=Steering.Filtered.Count;
    Out.SteeringResponse=Style.SteeringResponse;
    Out.SteeringDamping=Style.SteeringDamping;
    Out.Panic=Steering.Panic;
    Out.Recovery=Recovery.DescribeDiagnostics();
    if (!Read(TEXT("armorvalue"),1,&Out.Armor) || !Read(TEXT("frags"),1,&Out.Frags) ||
        !Read(TEXT("waterlevel"),1,&Out.Water) || !Read(TEXT("weapon"),1,&Out.Weapon)) return false;
    FQuakeCDefinition NetName; uint32 NameWord = 0;
    if (Program.FindField(TEXT("netname"), NetName) && Host.ReadEntityField(Entity, NetName.Offset, 1, &NameWord, Error) &&
        NameWord <= static_cast<uint32>(MAX_int32)) Out.Name = Server->GetRuntime().GetString(static_cast<int32>(NameWord));
    const int32 Colors = Map->GetClientColors(Entity);
    if (Colors >= 0 && Colors <= 255) Out.Colors = Colors;
    Out.Origin = FVector(Position[0], Position[1], Position[2]);
    Out.Velocity = FVector(Velocity[0], Velocity[1], Velocity[2]);
    Out.bAlive = Health > 0.f && Dead == 0.f;
    Out.Activity=GetActivity(); Out.Intent=BehaviorName(Behavior); Out.PlanError=LastPlanError;
    Out.GoalSource=Recovery.IsActive() ? TEXT("recovery") : GoalSource; Out.GoalArrivals=GoalArrivals; Out.RouteDropLine=RouteDropLine;
    Out.ViewSource=ViewSource; Out.ViewWishYaw=ViewWishYaw;
    Out.Transitions=BehaviorTransitions; Out.StuckRoutes=StuckRoutes;
    Out.FailedPlans=FailedPlans; Out.ConfinementFrames=ConfinementFrames;
    Out.HeardPickups=HeardPickups;
    Out.LearnedIntercepts=LearnedIntercepts; Out.ContestedPlans=ContestedPlans; Out.RecognizedShots=RecognizedShots;
    Out.Forecasts=Forecasts; Out.Shots=Gunnery.GetShots(); Out.Hits=Gunnery.GetHits();
    Out.bCamping=bCamping || bCampRoute; Out.bUsingDevice=Buttons.IsActive() || TriggerAction.IsActive();
    Out.bWaitingForItem=AwaitedItem!=INDEX_NONE;
    {
        const int32 RunningGlobal=Program.FindGlobal(TEXT("intermission_running")); float Running=0.f;
        Out.bIntermission=RunningGlobal>=0 && Server->GetRuntime().GetFloat(RunningGlobal,Running) && Running!=0.f;
    }
    if (!Out.bAlive)
    {
        if (bDetails) Out.Lines.Add(FString::Printf(TEXT("Bot %d: dead"), Entity));
        return true;
    }
    if (bDetails) Out.Lines = GetDebugLines();
    Out.WishMove = LastWishMove;
    if (RocketJump.IsActive() && !bSeekingAir)
    {
        const auto& JumpPath=RocketJump.GetPath();
        const int32 Count=FMath::Min(JumpPath.Num(),FQuakeBotDebugSnapshot::MaxRoutePoints);
        for (int32 I=0; I<Count; ++I) Out.Route.Add(JumpPath[I*(JumpPath.Num()-1)/FMath::Max(Count-1,1)]);
        Out.Goal=Out.Waypoint=RocketJump.GetLanding();
        Out.bHasGoal=Out.bHasWaypoint=true;
    }
    else if (Recovery.IsActive() && !bSeekingAir)
    {
        Recovery.GetDebugRoute(Out.Route);
        Out.bHasWaypoint=Recovery.GetWaypoint(Out.Waypoint);
        Out.bHasGoal=Recovery.GetGoal(Out.Goal);
    }
    else if (bHasRoute && !bSeekingAir)
    {
        Navigator.GetDebugRoute(Out.Route);
        Out.bHasWaypoint = !Out.Route.IsEmpty() && Navigator.GetWaypoint(Out.Waypoint);
        Out.bHasGoal = !Out.Route.IsEmpty() && Navigator.GetDebugGoal(Out.Goal);
    }
    // Copy only a recent position perception actually observed. Reading the
    // target's current origin here would disclose movement behind walls.
    const float Age = Server->GetTime() - ObservedEnemyTime;
    if (LastEnemy > 0 && ObservedEnemy == LastEnemy && Age >= 0.f && Age <= .25f &&
        Host.IsAlive(ObservedEnemy) && Host.GetEntityGeneration(ObservedEnemy) == ObservedEnemyGeneration &&
        !ObservedEnemyOrigin.ContainsNaN())
    { Out.bHasEnemy = true; Out.Enemy = ObservedEnemyOrigin; }
    return true;
}

bool FQuakeBotBrain::StageCommand(const FQuakeCPlayerCommand& Wanted, bool bSwimming, FString& Error)
{
    FQuakeCPlayerCommand Command = Wanted;
    if (UseImpulse != 0 && Command.Impulse == 0)
    { Command.Impulse = UseImpulse; NextUseTime = LastThinkTime + 1.f; }
    UseImpulse = 0;
    if (!Game.StageScriptedClientCommand(Entity, Command, Error)) return false;
    const double Yaw = FMath::DegreesToRadians(Command.ViewAngles.Y);
    const double Pitch = bSwimming ? FMath::DegreesToRadians(Command.ViewAngles.X) : 0.0;
    const FVector Forward(FMath::Cos(Pitch) * FMath::Cos(Yaw), FMath::Cos(Pitch) * FMath::Sin(Yaw), -FMath::Sin(Pitch));
    const FVector Right(FMath::Sin(Yaw), -FMath::Cos(Yaw), 0);
    LastWishMove = Forward * Command.ForwardMove + Right * Command.SideMove + FVector(0, 0, Command.UpMove);
    LastForward = Command.ForwardMove; LastSide = Command.SideMove; LastUp = Command.UpMove;
    bLastJump = Command.bJump; bLastAttack = Command.bAttack;
    RecordBehavior();
    return true;
}

#if WITH_DEV_AUTOMATION_TESTS
FString FQuakeBotBrain::DescribeLastDecision() const
{
    const int32 Next=Navigator.GetNextNode();
    const FVector Point=Graph.GetNodes().IsValidIndex(Next) ? Graph.GetNodes()[Next].Origin : FVector::ZeroVector;
    return FString::Printf(TEXT("enemy %d, route %d, item %d, forward %.0f, side %.0f, attack %d; next node %d (%.0f %.0f %.0f); camps %d/%d/%d active %d/%d; recovery %s (%d starts, %d completed); %s; dodge %d starts %d; spacing %s blocked %d hops %d; last plan: %s; last route end: %s"),
        LastEnemy,bLastRoute ? 1 : 0,LastItem,LastForward,LastSide,bLastAttack ? 1 : 0,Next,Point.X,Point.Y,Point.Z,
        CampAttempts,CampRoutesStarted,CampVisits,bCampRoute ? 1 : 0,bCamping ? 1 : 0,
        Recovery.GetActivity(),Recovery.GetStarts(),Recovery.GetCompletions(),*Recovery.DescribeDiagnostics(),
        bLastDodge ? 1 : 0,DodgeStarts,CombatMovement.GetActivity(),CombatMovement.GetBlockedMoves(),CombatMovement.GetHops(),*LastPlanError,*LastRouteEnd);
}
#endif

bool FQuakeBotBrain::LookForDrop(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,int32 Enemy,const FVector& Standing,
    const FVector& Shot,float Time,FString& Error)
{
    if (Time>=NextVoidCheck || Time<NextVoidCheck-10.f)
    {
        NextVoidCheck=Time+10.f;
        if (!FQuakeBotCombatMovement::CaptureVoids(Server,Voids,Error)) return false;
        CombatMovement.SetVoids(Voids);
    }
    if (Enemy==DropEnemy && Time<NextDropCheck && Time>=NextDropCheck-.2f) return true;
    DropEnemy=Enemy; NextDropCheck=Time+.2f; FoeDrop=FVector::ZeroVector;
    // The nearest, and of two as near the one the shot pushes them to
    double Best=TNumericLimits<double>::Max();
    const FVector Along=Shot.GetSafeNormal2D();
    if (Along.IsNearlyZero()) return true;
    for (int32 I=0; I<8; ++I)
    {
        const double Turn=I*PI/4.0;
        const FVector Way(Along.X*FMath::Cos(Turn)-Along.Y*FMath::Sin(Turn),Along.X*FMath::Sin(Turn)+Along.Y*FMath::Cos(Turn),0);
        double Room=FQuakeBotPressure::Reach;
        if (!FQuakeBotCombatMovement::BurningRoom(Server,Trace,Enemy,Standing,Way,FQuakeBotPressure::Reach,Room,Error,Voids,16.0)) return false;
        if (Room>=FQuakeBotPressure::Reach) continue;
        const double Cost=Room-2.0*FVector::DotProduct(Along,Way);
        if (Cost<Best) { Best=Cost; FoeDrop=Way; }
    }
    return true;
}

bool FQuakeBotBrain::Foresee(const FVector& Here,const FVector& Velocity,FVector& Out) const
{
    // How they'd been getting along, or failing that how they were going at the last
    FVector Way=Opponents.IsValidIndex(ObservedEnemy) ? Opponents[ObservedEnemy].Going() : FVector::ZeroVector;
    if (Way.Size2D()<100.0) Way=Velocity.GetSafeNormal2D()*(Velocity.Size2D()>=100.0 ? 320.0 : 0.0);
    if (Way.IsNearlyZero()) return false;
    const auto& Nodes=Graph.GetNodes(); const auto& Links=Graph.GetLinks();
    const FVector Up(0,0,24);
    int32 From=INDEX_NONE; double Nearest=FMath::Square(200.0);
    for (int32 I=0; I<Nodes.Num(); ++I)
    {
        if (!Fit.NodeClear.IsValidIndex(I) || !Fit.NodeClear[I]) continue;
        const FVector Off=Nodes[I].Origin+Up-Here;
        if (FMath::Abs(Off.Z)<60.0 && Off.SizeSquared()<Nearest) { Nearest=Off.SizeSquared(); From=I; }
    }
    // A second's run. Longer guesses missed by more, however long they'd been gone.
    return FQuakeBotForecast::Along(From,Here,Way,FMath::Min(Way.Size2D(),320.0),[&](int32 At,TArray<FQuakeBotForecast::FStep>& To) {
        for (int32 I=Nodes[At].FirstLink; I<Nodes[At].FirstLink+Nodes[At].LinkCount; ++I)
        {
            if (!Links.IsValidIndex(I) || !Nodes.IsValidIndex(Links[I].Target) || Links[I].Type==2) continue;
            if (Links[I].Type==0 && !(Fit.WalkLinkClear.IsValidIndex(I) && Fit.WalkLinkClear[I]) &&
                !(Fit.TolerantWalkCandidate.IsValidIndex(I) && Fit.TolerantWalkCandidate[I])) continue;
            To.Add({Links[I].Target,Nodes[Links[I].Target].Origin+Up});
        }
    },Out);
}

void FQuakeBotBrain::ScoreRounds(const FQuakeCHullTrace& Trace,TConstArrayView<FQuakeBotPickups::FCandidate> Stops,
    TArray<FQuakeBotPickups::FCandidate>& Candidates,float Time)
{
    if (Stops.Num()<2) return;
    // Work out the ways between them that aren't known yet, a few a plan.
    TArray<FQuakeBotNavigator::FGoalQuote,TInlineAllocator<6>> Quotes;
    const auto Known=[&](const FVector& From,const FVector& To) {
        return Legs.FindByPredicate([&](const FLeg& Leg) { return Leg.From.Equals(From,.1) && Leg.To.Equals(To,.1); });
    };
    for (int32 A=0; A<Stops.Num(); ++A)
        for (int32 B=0; B<Stops.Num() && Quotes.Num()<6; ++B)
        {
            if (A==B || Known(Stops[A].Position,Stops[B].Position)) continue;
            FQuakeBotNavigator::FGoalQuote Quote; Quote.Origin=Stops[A].Position+FVector(0,0,24); Quote.Target=Stops[B].Position;
            Quote.bPickupApproach=true; Quotes.Add(MoveTemp(Quote));
        }
    if (!Quotes.IsEmpty()) Navigator.QuoteGoalsNear(Quotes,Trace);
    if (Legs.Num()>=400) Legs.Reset();
    for (const auto& Quote : Quotes)
        Legs.Add({Quote.Origin-FVector(0,0,24),Quote.Target,!Quote.bFound ? -1.0 :
            Quote.bHasTravelEstimate && Quote.TravelSeconds<1000.0 ? Quote.TravelSeconds : Quote.Cost/FQuakeBotRounds::Speed});
    TArray<FQuakeBotRounds::FStop> Round;
    for (const auto& Stop : Stops) Round.Add({Stop.Weight,Stop.bPredicted ? FMath::Max(0.0,double(Stop.AvailableAt-Time)) : 0.0});
    const auto Way=[&](int32 A,int32 B) {
        const FLeg* Leg=Known(Stops[A].Position,Stops[B].Position);
        return Leg ? Leg->Seconds : -1.0;
    };
    for (auto& Candidate : Candidates)
    {
        if (!Candidate.bMajor || !Candidate.bVerifiedRoute || Candidate.Score<=0) continue;
        const int32 First=Stops.IndexOfByPredicate([&](const auto& Stop) { return Stop.Entity==Candidate.Entity; });
        if (First==INDEX_NONE) continue;
        int32 Next=INDEX_NONE;
        const double Score=FQuakeBotRounds::Best(First,Candidate.Travel,Candidate.Surcharge,Round,Way,Next);
        if (Next==INDEX_NONE || Score<=Candidate.Score) continue;
        Candidate.Score=Score; Candidate.RoundNext=Stops[Next].Entity;
        Candidate.bWorthwhile=Score>=FQuakeBotGoals::MinimumScore();
    }
    Candidates.Sort([](const auto& A,const auto& B) {
        if (A.bWorthwhile!=B.bWorthwhile) return A.bWorthwhile;
        if (A.bVerifiedRoute!=B.bVerifiedRoute) return A.bVerifiedRoute;
        return A.Score>B.Score;
    });
}

bool FQuakeBotBrain::Think(FString& Error,bool bAllowPlanning)
{
    TRACE_CPUPROFILER_EVENT_SCOPE(QuakeBotThink);
    Error.Reset();
    const bool bHadContactGrace=bContactGrace; bContactGrace=false;
    FQuakeCMapWorld* Map=Game.GetMap(); FQuakeCServer* Server=Map ? Map->GetOwnershipServer() : nullptr;
    FQuakeCHullTrace* Trace=Map ? Map->GetTrace() : nullptr;
    if (!Game.IsActive() || !Server || !Trace || Entity<2 || Entity>Server->GetMaxClients() || !Server->GetHost().IsAlive(Entity))
    { Error=TEXT("Bot requires an active owned client"); return false; }
    FQuakeCDefinition OriginField,ViewField,HealthField,FlagsField,ViewAnglesField,ItemsField;
    const FQuakeCProgram& Program=Server->GetProgram(); FQuakeCEntityHost& Host=Server->GetHost();
    if (!Program.FindField(TEXT("origin"),OriginField) || !Program.FindField(TEXT("view_ofs"),ViewField) ||
        !Program.FindField(TEXT("health"),HealthField) || !Program.FindField(TEXT("flags"),FlagsField) ||
        !Program.FindField(TEXT("v_angle"),ViewAnglesField) || !Program.FindField(TEXT("items"),ItemsField))
    { Error=TEXT("Bot perception fields are unavailable"); return false; }
    auto Number=[&](int32 Slot,const FQuakeCDefinition& Field,float& Out) {
        uint32 Word=0; if (!Host.ReadEntityField(Slot,Field.Offset,1,&Word,Error)) return false;
        FMemory::Memcpy(&Out,&Word,sizeof(Out)); return FMath::IsFinite(Out);
    };
    auto Vector=[&](int32 Slot,const FQuakeCDefinition& Field,FVector& Out) {
        uint32 Words[3]={}; float Values[3]={}; if (!Host.ReadEntityField(Slot,Field.Offset,3,Words,Error)) return false;
        FMemory::Memcpy(Values,Words,sizeof(Values)); Out=FVector(Values[0],Values[1],Values[2]);
        return !Out.ContainsNaN() && Out.GetAbsMax()<=MAX_flt;
    };
    float Health=0; FVector Origin,View,CurrentAngles;
    if (!Number(Entity,HealthField,Health) || !Vector(Entity,OriginField,Origin) || !Vector(Entity,ViewField,View) ||
        !Vector(Entity,ViewAnglesField,CurrentAngles))
    { if (Error.IsEmpty()) Error=TEXT("Invalid bot state"); return false; }
    const float Time=Server->GetTime();
    if (!Awareness.UpdateDamage(*Server,Entity,Origin,Time,Error)) return false;
    const auto& Damage=Awareness.GetDamage();
    if (Damage.bNewDamage) NextPerceptionScanTime=Time;
    Steering.UpdatePanic(Style,Time,Damage.bNewDamage ? Damage.Amount : 0.f,
        Health<=0.f || LastHealth<=0.f || Time<LastThinkTime);
    // A frag or a death shifts willingness to pursue for a few seconds.
    // Count a suicide once. A new level starts with no carried confidence.
    FQuakeCDefinition ScoreField; float Score=0.f;
    if (Program.FindField(TEXT("frags"),ScoreField))
    {
        if (!Number(Entity,ScoreField,Score)) return false;
        if (LastThinkTime<0.f || Time<LastThinkTime)
        {
            Momentum=0.f; NextEscape=NextShelfProbe=NextPatrol=NextFeint=WanderUntil=0.f;
            LastMiss=FeintStart=-100.f; LastExit=INDEX_NONE;
        }
        else
        {
            Momentum*=FMath::Exp(-(Time-LastThinkTime)/12.f);
            if (Health<=0.f && LastHealth>0.f) Momentum-=.06f;
            else if (Score>PreviousScore) Momentum+=.06f;
            Momentum=FMath::Clamp(Momentum,-.12f,.12f);
        }
        PreviousScore=Score;
    }
    auto EndNearbyGoal=[&](bool bAvoid) {
        if (!bNearbyGoal) return;
        if (bAvoid) AvoidedItems.Mark(NearbyItem,NearbyItemGeneration,Time);
        if (CurrentItem==NearbyItem && CurrentItemGeneration==NearbyItemGeneration)
        { { bHasRoute=false; RouteDropLine=__LINE__; } CurrentItem=INDEX_NONE; NextPlanTime=Time; }
        bNearbyGoal=false; NearbyItem=INDEX_NONE; NearbyUntil=0.f; NextNearbyTime=Time+3.f;
    };
    // Megahealth wears off a point a second above max_health. That is no
    // wound, so it must not drive a camper off its post.
    {
        FQuakeCDefinition MaxHealthField; float MaxHealth=100.f;
        if (Program.FindField(TEXT("max_health"),MaxHealthField) && !Number(Entity,MaxHealthField,MaxHealth))
        { if (Error.IsEmpty()) Error=TEXT("Invalid bot state"); return false; }
        if (LastHealth>MaxHealth && Health==LastHealth-1.f) CampHealth-=1.f;
        ItemMemory.ObserveHealth(Entity,Time,Health-MaxHealth);
        // A new life starts somewhere else; the old tour no longer applies.
        // What the bot knows of the items, and their respawn clocks, does.
        if (LastHealth<=0.f && Health>0.f)
        { EndNearbyGoal(false); Tactics.Reset(); Tour.Reset(); bHasLongTermGoal=false; MechanismDestination.Reset(); ActiveControlGoal.Reset(); ControlGoals.Reset(); ControlPurpose.Reset(); NextControlTime=Time+1.f+Entity*.1f; }
        LastHealth=Health;
    }
    // A camp is held on its node: brake onto it instead of coasting on from
    // the arrival at walking speed, whichever way the bot is looking.
    auto HoldAt=[&](FQuakeCPlayerCommand& Out,const FVector& Post,double Pace=160.0) {
        FQuakeCDefinition VelocityField; FVector Velocity=FVector::ZeroVector;
        if (!Program.FindField(TEXT("velocity"),VelocityField) || !Vector(Entity,VelocityField,Velocity))
        { if (Error.IsEmpty()) Error=TEXT("Invalid bot velocity"); return false; }
        const FVector Desired=FVector(Post.X-Origin.X,Post.Y-Origin.Y,0)*5.0-FVector(Velocity.X,Velocity.Y,0)*.75;
        Out.ForwardMove=Out.SideMove=0.f;
        if (Desired.SizeSquared2D()<=1.0) return true;
        const FVector Move=Desired.GetSafeNormal2D()*FMath::Min(Desired.Size2D(),Pace); const double Yaw=FMath::DegreesToRadians(Out.ViewAngles.Y);
        Out.ForwardMove=static_cast<float>(Move.X*FMath::Cos(Yaw)+Move.Y*FMath::Sin(Yaw));
        Out.SideMove=static_cast<float>(Move.X*FMath::Sin(Yaw)-Move.Y*FMath::Cos(Yaw));
        return true;
    };
    auto HoldPost=[&](FQuakeCPlayerCommand& Out) { return HoldAt(Out,CampTarget); };
    const bool bTimeReversed=LastThinkTime>=0.f && Time<LastThinkTime;
    const float Delta=LastThinkTime>=0.f && !bTimeReversed ? Time-LastThinkTime : 1.f/72.f;
    if (bTimeReversed) { Opponents.Reset(); Legs.Reset(); LastHeardSequence=0; NextUseTime=0.f; }
    LastThinkTime=Time;
    const bool bWasDodging=bLastDodge; bLastDodge=false; bLedgeStop=false;
    // A command starts from where the bot is looking: a path that leaves the
    // view alone (a route that ends or is blocked this frame) then keeps it,
    // rather than snapping the bot's view to due east.
    FQuakeCPlayerCommand Command; Command.ViewAngles=CurrentAngles; ++Frames;
    FVector OrdinaryLookIntent=FVector::ZeroVector; bool bHasOrdinaryLookIntent=false;
    const TCHAR* LookIntentSource=TEXT(""); ViewSource=TEXT("early");
    if (!Buttons.IsActive() && !TriggerAction.IsActive()) ControlPurpose.Reset();
    // A level's intermission holds every player still until one presses a
    // button after its time is up (QuakeC's IntermissionThink), and with only
    // bots no one would. A bot presses as a player does: a single frame's
    // press, two seconds after the time is up (so a person there has time
    // for the scores), and again each second, each bot at its own moment.
    {
        const int32 RunningGlobal=Program.FindGlobal(TEXT("intermission_running")),ExitGlobal=Program.FindGlobal(TEXT("intermission_exittime"));
        float Running=0.f,ExitTime=0.f;
        if (RunningGlobal>=0 && ExitGlobal>=0 && Server->GetRuntime().GetFloat(RunningGlobal,Running) && Running!=0.f &&
            Server->GetRuntime().GetFloat(ExitGlobal,ExitTime))
        {
            Command.ViewAngles=CurrentAngles;
            Command.bAttack=Time>=ExitTime+2.f && ((Frames+static_cast<uint32>(Entity)*11u)%72u)==0;
            return StageCommand(Command,false,Error);
        }
    }
    if (Health<=0.f)
    {
        MechanismDestination.Reset(); ActiveControlGoal.Reset(); Navigator.ClearRouteIntentMemory();
        ViewMotor.Reset(); LastVisibleEnemyTime=-1000.f;
        PendingPursuitEnemy=INDEX_NONE;
        // Item clocks are kept through a death, as a player keeps them.
        Tactics.Reset();
        EndNearbyGoal(false);
        LastEnemy=LastItem=INDEX_NONE; LastForward=LastSide=0.f; bLastRoute=bLastAttack=false;
        { bHasRoute=false; RouteDropLine=__LINE__; }
        bCampRoute=false; bCamping=false; NextCampAttempt=-1.f; AwaitedItem=INDEX_NONE;
        ObservedEnemy=INDEX_NONE; ObservedEnemyTime=-1000.f; ObservedEnemyVelocity=FVector::ZeroVector;
        CurrentItem=INDEX_NONE;
        Buttons.Reset(); TriggerAction.Reset(); PendingDoor=0; PendingItem=INDEX_NONE;
        RocketJump.Reset(); NextRocketJumpTime=Time+2.f;
        Recovery.Reset(FQuakeBotRecovery::EInterruptReason::Death);
        CombatMovement.Reset(); Dodge.Reset();
        Aim.LoseTarget();
        Air.Reset(); bSeekingAir=false; SubmergedSince=-1.f;
        LastSeenTime=-1000.f; BlindFireFor=-1000.f; bHasBlindShot=bBlindAiming=false;
        SoundFocusUntil=-1.f; bSoundBehindWall=false; bIdleScanning=false; Gaze.Reset();
        WanderHeading=FVector::ZeroVector; GroundProgressSince=-1.f; SwimOut.Reset(); bSwimPlanFailed=false; SwimRefusedUntil=-1.f;
        SlowFallSince=ReleaseFallUntil=-1.f;
        ControlGoals.Reset(); ControlPurpose.Reset(); NextControlTime=Time+1.f+Entity*.1f; PendingControlRide=INDEX_NONE; ControlRideDeadline=-1.f;
        CachedEnemy=INDEX_NONE; CachedEnemyGeneration=0; NextPerceptionScanTime=-1.f;
        if (const auto* Sounds=Map->GetPlayerSoundEvents(); Sounds && !Sounds->IsEmpty()) LastHeardSequence=Sounds->Last().Sequence;
        // Avoid having an entire telefragged roster press respawn together.
        // Distinct phases spread attempts over two seconds and the one-frame
        // press leaves a release between retries, as QuakeC requires.
        Command.bAttack=((Frames+static_cast<uint32>(Entity)*11u)%144u)==0;
        return StageCommand(Command,false,Error);
    }
    // A client the game has not finished putting in the server has no state
    // worth acting on. The rerelease's program defers a spawn when a map has
    // fewer spawn points than players — dm8 has eight, and a training cycle
    // can ask for twelve bots — and says so in spawn_deferred. A client
    // caught between states reads a waterlevel outside Quake's own 0 to 3.
    // Either way the game is working and the bot is not ready, so it waits a
    // frame rather than stopping the whole world.
    FQuakeCDefinition AirWaterField,AirFinishedField; float AirWater=0.f;
    FQuakeCPlayerCommand AirCommand; AirCommand.ViewAngles=CurrentAngles; bool bAirControl=false;
    FQuakeCDefinition DeferredField; float Deferred=0.f;
    const bool bSpawnDeferred=Program.FindField(TEXT("spawn_deferred"),DeferredField) &&
        Number(Entity,DeferredField,Deferred) && Deferred!=0.f;
    const bool bReadWater=Program.FindField(TEXT("waterlevel"),AirWaterField) && Number(Entity,AirWaterField,AirWater);
    if (bSpawnDeferred || !bReadWater)
    {
        Error.Reset();
        if (!bReportedNotInServer)
        {
            bReportedNotInServer=true;
            UE_LOG(LogTemp,Display,TEXT("BOT_WAITING_FOR_SPAWN: bot %d is not in the server yet (deferred=%d, water read=%d); it waits rather than stopping the world"),
                Entity,bSpawnDeferred ? 1 : 0,bReadWater ? 1 : 0);
        }
        FQuakeCPlayerCommand Waiting; Waiting.ViewAngles=CurrentAngles;
        return StageCommand(Waiting,false,Error);
    }
    bReportedNotInServer=false;
    AirWater=static_cast<float>(QuakeBotWater::LevelOf(AirWater));
    if (bTimeReversed)
    {
        Tour.Reset();
        MechanismDestination.Reset(); ActiveControlGoal.Reset(); Navigator.ClearRouteIntentMemory();
        Buttons.Reset(); TriggerAction.Reset(); PendingDoor=0; PendingItem=INDEX_NONE;
        bHasLongTermGoal=false; { bHasRoute=false; RouteDropLine=__LINE__; } NextPlanTime=NextButtonTime=NextRouteMechanismCheck=NextObjectiveScout=Time;
        ViewMotor.Reset(); LastVisibleEnemyTime=-1000.f;
        PendingPursuitEnemy=INDEX_NONE;
        Tactics.Reset(); ItemMemory.Reset();
        EndNearbyGoal(false);
        RocketJump.Reset(); NextRocketJumpTime=Time;
        Recovery.Reset(FQuakeBotRecovery::EInterruptReason::ContextChanged);
        CombatMovement.Reset(); Dodge.Reset();
        Air.Reset(); bSeekingAir=false; SubmergedSince=-1.f;
        SoundFocusUntil=-1.f; bSoundBehindWall=false; bIdleScanning=false; Gaze.Reset();
        WanderHeading=FVector::ZeroVector; GroundProgressSince=-1.f; SwimOut.Reset(); bSwimPlanFailed=false; SwimRefusedUntil=-1.f;
        SlowFallSince=ReleaseFallUntil=-1.f;
        ControlGoals.Reset(); ControlPurpose.Reset(); NextControlTime=Time+1.f+Entity*.1f; PendingControlRide=INDEX_NONE; ControlRideDeadline=-1.f;
        if (bCampRoute) { bHasRoute=false; RouteDropLine=__LINE__; }
        bCampRoute=false; bCamping=false; NextCampAttempt=-1.f; ObservedEnemy=INDEX_NONE; ObservedEnemyTime=-1000.f;
    }
    if (ActiveControlGoal && !Buttons.IsActive() && !TriggerAction.IsActive())
    {
        const bool Succeeded=bActiveControlTrigger ? TriggerAction.Succeeded() : Buttons.Succeeded();
        if (!FinishControlOutcome(*Server,Succeeded ? FQuakeBotControlGoals::EOutcome::Completed :
            FQuakeBotControlGoals::EOutcome::Failed,Time,Error)) return false;
    }
    if (!UpdateMechanismDestination(*Server,Time,Error)) return false;
    // Whose weapons it has. Quake's are told by QuakeC's fields, as ever.
    FQuakeBotArms Arms=FQuakeBotArms::Of(Entity);
    if (AirWater<3.f || Arms.CanBreathe())
    {
        SubmergedSince=-1.f;
        if (bSeekingAir) { Air.Reset(); bSeekingAir=false; NextPlanTime=Time; }
    }
    else
    {
        if (SubmergedSince<0.f) SubmergedSince=Time;
        float AirFinished=0.f;
        const bool bHasAirField=Program.FindField(TEXT("air_finished"),AirFinishedField);
        if (bHasAirField && !Number(Entity,AirFinishedField,AirFinished))
        { if (Error.IsEmpty()) Error=TEXT("Invalid bot air state"); return false; }
        // QuakeC keeps no count of another game's breath: it thinks they're ashore.
        const bool bLowAir=bHasAirField && Arms.IsQuakes() ? AirFinished<=Time+6.f : Time-SubmergedSince>=6.f;
        if (bSeekingAir || bLowAir)
        {
            bool bFound=false;
            if (!Air.Steer(*Server,*Trace,Entity,Origin,View,Time,AirCommand,bFound,Error)) return false;
            if (bFound)
            {
                if (!bSeekingAir)
                {
                    if (!FinishControlOutcome(*Server,FQuakeBotControlGoals::EOutcome::Interrupted,Time,Error)) return false;
                    if (MechanismDestination) MechanismDestination->bWaitingAction=false;
                    EndNearbyGoal(false);
                    { bHasRoute=false; RouteDropLine=__LINE__; } bPursuitRoute=false; CurrentItem=INDEX_NONE;
                    bCampRoute=false; bCamping=false;
                    Buttons.Reset(); TriggerAction.Reset(); PendingDoor=0; PendingItem=INDEX_NONE;
                    bSeekingAir=true;
                }
                bAirControl=true;
            }
        }
    }
    float SkillValue=SkillOverride;
    if (SkillValue<0.f && !Map->GetCvar(TEXT("skill"),SkillValue,Error)) return false;
    if (!FMath::IsFinite(SkillValue)) { Error=TEXT("Invalid bot skill"); return false; }
    SkillValue=FMath::Clamp(SkillValue,0.f,3.f);
    Navigator.SetAllowDoubleJumps(SkillValue>=2.f);
    const FQuakeBotSkill Profile=FQuakeBotSkill::FromValue(SkillValue);
    int32 Enemy=INDEX_NONE,BestLight=255; double Best=TNumericLimits<double>::Max(),BestTargetScore=Best;
    FVector EnemyEye=FVector::ZeroVector,EnemyOrigin=FVector::ZeroVector;
    FQuakeCDefinition EffectsField; const bool bHasEffects=Program.FindField(TEXT("effects"),EffectsField);
    if (bTimeReversed) { CachedEnemy=INDEX_NONE; CachedEnemyGeneration=0; NextPerceptionScanTime=-1.f; }
    if (NextPerceptionScanTime<0.f) NextPerceptionScanTime=Time+(Entity%8)*.0125f;
    const bool bScan=Time>=NextPerceptionScanTime;
    if (bScan)
    {
        NextPerceptionScanTime=Time+.1f;
#if WITH_DEV_AUTOMATION_TESTS
        ++PerceptionScans;
#endif
    }
    const int32 CandidateCount=bScan ? Server->GetMaxClients() : (CachedEnemy!=INDEX_NONE ? 1 : 0);
    for (int32 Index=0; Index<CandidateCount; ++Index)
    {
        const int32 Slot=bScan ? Index+1 : CachedEnemy;
        if (!bScan && Host.GetEntityGeneration(Slot)!=CachedEnemyGeneration) continue;
        if (Slot==Entity || !Host.IsAlive(Slot)) continue;
        float OtherHealth=0,Flags=0,Items=0; FVector OtherOrigin,OtherView;
        if (!Number(Slot,HealthField,OtherHealth) || !Number(Slot,FlagsField,Flags) || !Number(Slot,ItemsField,Items))
        { if (Error.IsEmpty()) Error=TEXT("Invalid bot target state"); return false; }
        if (OtherHealth<=0 || Flags<0 || Flags>=16777216.f || Items<0 || Items>=16777216.f || (static_cast<int32>(Flags)&128)!=0) continue;
        if (!Vector(Slot,OriginField,OtherOrigin) || !Vector(Slot,ViewField,OtherView))
        { if (Error.IsEmpty()) Error=TEXT("Invalid bot target position"); return false; }
        const FVector Target=OtherOrigin+OtherView; const double Distance=FVector::DistSquared(Origin+View,Target);
        const bool bRetained=Slot==CachedEnemy && Host.GetEntityGeneration(Slot)==CachedEnemyGeneration;
        const double TargetScore=FQuakeBotAwareness::TargetScore(Distance,bRetained);
        if (TargetScore>=BestTargetScore || Distance>2048.0*2048.0) continue;
        if (!FQuakeBotSenses::InViewCone(CurrentAngles,Target-(Origin+View),Awareness.IsAlert(Time) ? 360.f : Profile.FieldOfView) ||
            ((static_cast<int32>(Items)&(1<<19))!=0 && Distance>FMath::Square(static_cast<double>(Profile.InvisibleRange)))) continue;
        FQuakeCTraceResult Hit;
        if (!Trace->TraceLine(Origin+View,Target,0,Entity,Hit,Error)) return false;
        if (Hit.bStartSolid || Hit.bAllSolid || (Hit.Fraction<1.f && Hit.HitEntity!=Slot)) continue;
        // Sample on the same 10 Hz cadence as the full target scan. Between
        // scans the cached opponent is checked every frame using its last
        // sample; moving targets and animated light styles refresh within .1s.
        const int32 BakedLight=bScan ? FQuakeBotSenses::SampleLight(*Trace,OtherOrigin) : CachedTargetLight;
        int32 Light=BakedLight;
        // The one-frame muzzle bit is consumed during client publication.
        // Its short-lived receipt is used only after view-cone and clear-line
        // checks, so a shot behind a wall cannot reveal a player's position.
        if (Map->HasRecentPlayerMuzzleFlash(Slot,OtherOrigin)) Light=255;
        if (bHasEffects)
        {
            uint32 Word=0; float Effects=0.f;
            if (!Host.ReadEntityField(Slot,EffectsField.Offset,1,&Word,Error)) return false;
            FMemory::Memcpy(&Effects,&Word,sizeof(Effects));
            // Effects are optional presentation metadata. Unusual mod values
            // cannot reveal a target or invalidate the running game.
            if (FMath::IsFinite(Effects) && Effects>=0.f && Effects<16777216.f)
            {
                const int32 Bits=static_cast<int32>(Effects);
                // A visible muzzle flash or a glowing player gives their position
                // away even when the surrounding baked light is dim. Sound cues
                // remain separate and can still reveal a shooter behind cover.
                if ((Bits&(2|4))!=0) Light=255;
                else if ((Bits&8)!=0) Light=FMath::Max(Light,160);
            }
        }
        const double Range=FQuakeBotSenses::SightRange(Light,SkillValue);
        if (Distance>Range*Range) continue;
        Enemy=Slot; Best=Distance; BestTargetScore=TargetScore; EnemyEye=Target; EnemyOrigin=OtherOrigin; BestLight=BakedLight;
    }
    // A failed sight sample is not a new decision to abandon an engagement.
    // Keep identity briefly, but never expose it as a currently visible Enemy.
    auto ValidOpponent=[&](int32 Slot,uint64 Generation,bool& bValid) {
        bValid=Slot!=INDEX_NONE && Host.IsAlive(Slot) && Host.GetEntityGeneration(Slot)==Generation;
        if (!bValid) return true;
        float TargetHealth=0,TargetFlags=0;
        if (!Number(Slot,HealthField,TargetHealth) || !Number(Slot,FlagsField,TargetFlags)) return false;
        bValid=TargetHealth>0 && TargetFlags>=0 && TargetFlags<16777216.f && (int32(TargetFlags)&128)==0;
        return true;
    };
    bool bCachedValid=false;
    if (!ValidOpponent(CachedEnemy,CachedEnemyGeneration,bCachedValid)) return false;
    const int32 RetainedEnemy=CachedEnemy; const uint64 RetainedGeneration=CachedEnemyGeneration;
    if (Enemy==INDEX_NONE)
    {
        bContactGrace=bCachedValid && Time>=LastVisibleEnemyTime && Time-LastVisibleEnemyTime<=.18f;
        if (!bContactGrace)
        {
            if (!bCachedValid && CachedEnemy!=INDEX_NONE && LastSeenTime<=LastVisibleEnemyTime+.001f) LastSeenTime=-1000.f;
            CachedEnemy=INDEX_NONE; CachedEnemyGeneration=0;
        }
    }
    else
    {
        CachedEnemy=Enemy; CachedEnemyGeneration=Host.GetEntityGeneration(Enemy); CachedTargetLight=BestLight;
        LastVisibleEnemyTime=Time; LastVisibleEnemyEye=EnemyEye;
    }
    const bool bLostVisualContact=Enemy==INDEX_NONE && !bContactGrace && (LastEnemy!=INDEX_NONE || bHadContactGrace);
    const float LostSightMemory=FMath::Max(Profile.Memory,8.f);
    if (PendingPursuitEnemy!=INDEX_NONE)
    {
        bool bPendingValid=false;
        if (!ValidOpponent(PendingPursuitEnemy,PendingPursuitGeneration,bPendingValid)) return false;
        if (!bPendingValid && LastSeenTime<=PendingPursuitSeenTime+.001f) LastSeenTime=-1000.f;
        // Validate before any native movement owner can return early. A long
        // traversal must not revive an expired or reused opponent afterward.
        if (Enemy!=INDEX_NONE || !Style.Pursues() || !bPendingValid ||
            Time<PendingPursuitSeenTime || Time-PendingPursuitSeenTime>LostSightMemory)
            PendingPursuitEnemy=INDEX_NONE;
    }
    if (bLostVisualContact && bCachedValid && Style.Pursues())
    {
        PendingPursuitEnemy=RetainedEnemy; PendingPursuitGeneration=RetainedGeneration;
        PendingPursuitSeenTime=LastVisibleEnemyTime;
    }
    bAllowPlanning=bAllowPlanning && !bContactGrace;
    if (Opponents.Num()!=Server->GetMaxClients()+1) Opponents.SetNum(Server->GetMaxClients()+1);
    FQuakeBotOpponent* Rival=nullptr;
    if (Enemy!=INDEX_NONE)
    {
        const uint64 Generation=Host.GetEntityGeneration(Enemy);
        FQuakeBotOpponent& History=Opponents[Enemy];
        if (History.Generation!=Generation) { History=FQuakeBotOpponent{}; History.Generation=Generation; }
        if (SkillValue>=2.f) Rival=&History;
        if (ObservedEnemy!=Enemy || ObservedEnemyGeneration!=Generation || Time<ObservedEnemyTime)
        { Aim.LoseTarget(); TurnRate=0.f; ObservedEnemy=Enemy; ObservedEnemyGeneration=Generation; ObservedEnemyOrigin=EnemyOrigin; ObservedEnemyTime=Time; ObservedEnemyVelocity=FVector::ZeroVector; }
        else if (Time-ObservedEnemyTime>=.1f)
        {
            const float SeenDelta=Time-ObservedEnemyTime;
            const FVector Measured=((EnemyOrigin-ObservedEnemyOrigin)/SeenDelta).GetClampedToMaxSize(320.0);
            // Remember abrupt changes of heading only during continuous sight.
            if (SeenDelta>.3f) TurnRate=0.f;
            else
            {
                const float Turn=FMath::Clamp(float((Measured-ObservedEnemyVelocity).Size2D()/320.),0.f,1.f);
                TurnRate=FMath::Lerp(TurnRate,Turn,FMath::Min(1.f,SeenDelta*2.f));
            }
            ObservedEnemyVelocity=SeenDelta<=.3f ? Measured : FVector::ZeroVector;
            ObservedEnemyOrigin=EnemyOrigin; ObservedEnemyTime=Time;
        }
        if (ObservedEnemyTime==Time) History.Observe(EnemyOrigin,Origin,Time,TurnRate);
        LastSeenOrigin=EnemyOrigin; LastSeenTime=Time;
    }
    float MovementFlags=0.f;
    if (!Number(Entity,FlagsField,MovementFlags) || MovementFlags<0.f || MovementFlags>=16777216.f)
    { if (Error.IsEmpty()) Error=TEXT("Invalid bot movement flags"); return false; }
    const bool bAirborne=AirWater<2.f && (static_cast<int32>(MovementFlags)&512)==0;
    FQuakeCDefinition TeleportLockField,ForcedAngleField; float TeleportLock=0.f,ForcedAngle=0.f;
    if (!Program.FindField(TEXT("teleport_time"),TeleportLockField) || !Number(Entity,TeleportLockField,TeleportLock) ||
        !Program.FindField(TEXT("fixangle"),ForcedAngleField) || !Number(Entity,ForcedAngleField,ForcedAngle))
    { if (Error.IsEmpty()) Error=TEXT("Invalid bot movement lock"); return false; }
    const bool bMovementLocked=TeleportLock>Time || ForcedAngle!=0.f || (static_cast<int32>(MovementFlags)&2048)!=0;
    // Out of a teleporter the game only stops a player backing up, for 0.7 s
    // (SV_AirMove): one that stood still there in a fight, as a held move,
    // was pushed off dm4's walk over the lava by the opponent's lightning.
    const bool bOnlyTeleportHeld=TeleportLock>Time && ForcedAngle==0.f && (static_cast<int32>(MovementFlags)&2048)==0;
    const auto StageMove=[&](FQuakeCPlayerCommand& Move) {
        if (AirWater==2.f && !bMovementLocked && !AvoidClippedWaterJump(*Trace,Entity,Origin,Move,Error)) return false;
        return StageCommand(Move,AirWater>=2.f,Error);
    };
    auto Guard=[&](FQuakeCPlayerCommand& Out) {
        FQuakeCDefinition VelocityField; FVector Velocity;
        if (!Program.FindField(TEXT("velocity"),VelocityField) || !Vector(Entity,VelocityField,Velocity))
        { if (Error.IsEmpty()) Error=TEXT("Invalid bot velocity"); return false; }
        const bool bCanRelease=bAirborne && AirWater==0.f && !bMovementLocked && !Out.bJump && !Buttons.IsActive() &&
            !TriggerAction.IsActive() && !HasPreciseRouteInput() && (!Recovery.IsActive() || Recovery.IsWalking());
        if (!ReleaseBlockedFall(*Server,*Trace,Out,Origin,Velocity,bCanRelease,Time,Error)) return false;
        return GuardLedge(*Server,*Trace,Out,Origin,Velocity,bAirborne,bAirControl || (bMovementLocked && !bOnlyTeleportHeld) || AirWater!=0.f,Delta,Error);
    };
    // Observe ground actually covered even when a new plan interrupts the old
    // one before arrival. This is pacing evidence, not completed-route proof.
    Tour.ObserveMovement(Origin,Time,Enemy==INDEX_NONE && !bAirborne && AirWater==0.f && !bAirControl &&
        !bMovementLocked && !Buttons.IsActive() && !TriggerAction.IsActive() && !RocketJump.IsActive() &&
        !Recovery.IsActive() && !bCamping && !HasPreciseRouteInput());
    FVector ConfinedCenter; double ConfinedRadius=0;
    const bool bConfined=Tour.GetConfinedRegion(Time,ConfinedCenter,ConfinedRadius) &&
        FVector::DistSquared2D(Origin,ConfinedCenter)<=FMath::Square(ConfinedRadius+128.0);
    if (bConfined) ++ConfinementFrames;
    const bool bPreserveInteraction=Buttons.IsActive() || TriggerAction.IsActive() ||
        HasPreciseRouteInput() || (bHasRoute && bAirborne);
    // Who controls a map's items as Quake II's and III's players do
    const bool bControls=SkillValue>=2.f && !Arms.IsQuakes();
    if (const auto* Sounds=Map->GetPlayerSoundEvents())
    {
        for (const FQuakeCHeardSound& Sound : *Sounds)
        {
            if (Sound.Sequence<=LastHeardSequence) continue;
            if (Sound.Time+Profile.Reaction>Time) break;
            LastHeardSequence=Sound.Sequence;
            // A pickup times the item it came from. Whether the new pickup
            // sounds should also draw attention is a separate question.
            const bool bPickup=Sound.Sample.StartsWith(TEXT("items/")) || Sound.Sample==TEXT("weapons/pkup.wav") ||
                Sound.Sample==TEXT("weapons/lock4.wav") || Sound.Sample==TEXT("misc/ar3_pkup.wav");
            // A bot hears what a player standing there would: the walls and
            // liquids between take as much off how far a sound carries as the
            // mixer takes off its level. Only a sound near enough to be heard
            // in the open is looked at through the walls.
            float Walls=0.f,Reach=-1.f;
            auto Hears=[&]() {
                if (!FQuakeBotSenses::CanHear(Origin,Entity,Sound,Time,Profile.Reaction)) return false;
                if (Reach<0.f) Reach=FQuakeBotSenses::SoundReach(*Trace,Origin+View,Sound.Origin,Walls);
                return FQuakeBotSenses::CanHear(Origin,Entity,Sound,Time,Profile.Reaction,Reach);
            };
            // Its own pickups it knows the moment of, as a player times the
            // armour they took.
            // Anonymous sounds can update a clock, but only associate a
            // habit with a player recently seen at the source.
            FQuakeBotOpponent* Source=nullptr;
            if (Sound.Entity!=Entity && Opponents.IsValidIndex(Sound.Entity))
            {
                auto& History=Opponents[Sound.Entity];
                if (History.Generation && History.Generation==Host.GetEntityGeneration(Sound.Entity) &&
                    History.MatchesSound(Sound.Origin,Sound.Time) && Hears()) Source=&History;
            }
            if (Source && Source->Hear(Sound.Sample,Sound.Time)) ++RecognizedShots;
            int32 Taken=INDEX_NONE;
            if (bPickup && (Sound.Entity==Entity || Hears()) &&
                ItemMemory.ObserveHeardPickup(Sound.Sample,Sound.Origin,Sound.Time,Source ? Sound.Entity : INDEX_NONE,
                    Source ? Source->Generation : 0,Source ? Source->Anchor-Source->Position : FVector::ZeroVector,Sound.Entity,&Taken))
            {
                ++HeardPickups;
                // It got what it came for: that's to come back to, not to leave be.
                if (bControls && Sound.Entity==Entity) AvoidedItems.Clear(Taken);
            }
            if (Sound.Sample.StartsWith(TEXT("items/"))) continue;
            if (Enemy!=INDEX_NONE || Sound.Time<=LastSeenTime || Sound.Time-LastHeardTime<1.f || !Hears()) continue;
            LastHeardOrigin=FVector(FMath::RoundToDouble(Sound.Origin.X/64.0)*64.0,
                FMath::RoundToDouble(Sound.Origin.Y/64.0)*64.0,FMath::RoundToDouble(Sound.Origin.Z/64.0)*64.0);
            LastHeardTime=Sound.Time; LastSeenOrigin=LastHeardOrigin; LastSeenTime=Sound.Time;
            PendingPursuitEnemy=INDEX_NONE;
            SoundFocusUntil=Time+1.25f;
            // Through a wall there's nothing to see where it was made. Look
            // instead along the open ways toward it, a doorway or a passage,
            // where whoever made it would come from; after a sound in the open,
            // go on looking that way once the bot stops facing it.
            bSoundBehindWall=Walls>0.f;
            if (const FVector Toward=Sound.Origin-(Origin+View); Toward.SizeSquared2D()>1.0)
                Gaze.Hint(FMath::RadiansToDegrees(FMath::Atan2(Toward.Y,Toward.X)),Time,3.f);
            ObservedEnemy=INDEX_NONE; ObservedEnemyTime=-1000.f; ObservedEnemyVelocity=FVector::ZeroVector;
            // A sound can be behind a wall. Face it briefly without replacing the camp's
            // validated sightline and abandoning a good post just because it is occluded.
            if (bCamping || RocketJump.IsActive() || Recovery.IsActive() || bPreserveInteraction) continue;
            EndNearbyGoal(false);
            bCampRoute=false;
            { bHasRoute=false; RouteDropLine=__LINE__; } NextPlanTime=FMath::Min(NextPlanTime,Time); CurrentItem=INDEX_NONE; Buttons.Reset(); TriggerAction.Reset(); PendingDoor=0; PendingItem=INDEX_NONE;
        }
    }
    // A known return cycle outranks a recent approach. No position or
    // velocity of an unseen player is queried when planning an interception.
    auto Contest=[&](int32 Item,uint64 Generation,const FVector& Spot,FVector& Watch) {
        const bool Timed=ItemMemory.Contested(Item,Generation,Time,&Watch);
        if (Timed && !Watch.IsNearlyZero()) return .55f;
        float Best=0.f;
        for (int32 Slot=1; Slot<Opponents.Num(); ++Slot)
        {
            const auto& Other=Opponents[Slot];
            if (!Other.Generation || Other.Generation!=Host.GetEntityGeneration(Slot)) continue;
            FVector Direction;
            const float Value=Other.Approach(Spot,Time,Direction);
            if (Value>Best) { Best=Value; Watch=Direction; }
        }
        return Timed ? .55f : Best;
    };
    if (bNearbyGoal)
    {
        bool bAvailable=false;
        if (!FQuakeBotPickups::Believe(*Server,*Trace,Entity,Origin+View,CurrentAngles,Profile.FieldOfView,Time,
            NearbyItem,NearbyItemGeneration,&ItemMemory,bAvailable,Error)) return false;
        if (!bAvailable || Enemy!=INDEX_NONE || Awareness.GetDamage().bNewDamage || bAirControl || AirWater>0.f || bMovementLocked || !bHasRoute || bPursuitRoute ||
            CurrentItem!=NearbyItem || CurrentItemGeneration!=NearbyItemGeneration || Time>=NearbyUntil)
            EndNearbyGoal(bAvailable && Time>=NearbyUntil);
    }
    // Once airborne, finish the landing even if a fight or a pickup removal
    // changes the goal. During preparation those changes can safely cancel it.
    auto FollowRocketJump=[&]() {
        ViewMotor.Reset();
        Dodge.Reset(); CombatMovement.Reset();
        bool bFinished=false;
        if (!RocketJump.HasLaunched() && CurrentItem!=INDEX_NONE)
        {
            FQuakeCDefinition ModelField,SolidField; float Model=0.f,Solid=0.f;
            if (!Host.IsAlive(CurrentItem) || Host.GetEntityGeneration(CurrentItem)!=CurrentItemGeneration)
                bFinished=true;
            else if (Program.FindField(TEXT("modelindex"),ModelField) && Program.FindField(TEXT("solid"),SolidField))
            {
                if (!Number(CurrentItem,ModelField,Model) || !Number(CurrentItem,SolidField,Solid)) return false;
                bFinished=Model<=0.f || Solid!=1.f;
            }
            else bFinished=true;
            if (bFinished) RocketJump.Reset();
        }
        if (!bFinished && !RocketJump.Advance(*Server,*Trace,Entity,Origin,Time,Command,bFinished,Error)) return false;
        if (Command.bAttack)
        {
            // Preparation can outlast a door or trigger change. Recheck the
            // way out on the actual firing frame, before staging the shot.
            FString ExitError;
            if (!Navigator.SetGoalNear(RocketJump.GetLanding(),Origin-FVector(0,0,24),*Trace,ExitError))
            { RocketJump.Reset(); Command={}; Command.ViewAngles=CurrentAngles; bFinished=true; }
        }
        if (bFinished)
        {
            LastRouteEnd=RocketJump.Succeeded() ? TEXT("rocket jump landed") : TEXT("rocket jump stopped");
            if (*RocketJump.GetEnding()) UE_LOG(LogTemp,Display,TEXT("Bot %d rocket jump %s: %s, at %s for %s"),Entity-1,!RocketJump.HasLaunched() ? TEXT("dropped") :
                RocketJump.Succeeded() ? TEXT("landed") : TEXT("missed"),RocketJump.GetEnding(),*Origin.ToString(),*RocketJump.GetLanding().ToString());
#if WITH_DEV_AUTOMATION_TESTS
            if (RocketJump.Succeeded()) ++RocketJumpsSucceeded;
#endif
            if (CurrentItem!=INDEX_NONE) AvoidedItems.Mark(CurrentItem,CurrentItemGeneration,Time);
            CurrentItem=INDEX_NONE; NextPlanTime=Time;
        }
        bIdleScanning=false; LastEnemy=Enemy; LastItem=CurrentItem; bLastRoute=false;
        return StageCommand(Command,false,Error);
    };
    if (DoubleTrial!=INDEX_NONE && !bAirborne)
    {
        FString Why; bHasRoute=Navigator.RouteDoubleJump(DoubleTrial,*Trace,Why);
        if (!bHasRoute) UE_LOG(LogTemp,Display,TEXT("Bot %d double jump refused: %s"),Entity-1,*Why);
        // The bot was picked up and put here: what it was getting out of is behind it.
        DoubleTrial=INDEX_NONE; CurrentItem=INDEX_NONE; bPursuitRoute=false; GoalSource=TEXT("double jump"); NextPlanTime=Time+6.f;
        Recovery.Reset(FQuakeBotRecovery::EInterruptReason::ContextChanged); ProgressOrigin=Origin; ProgressTime=Time;
        Buttons.Reset(); TriggerAction.Reset(); PendingDoor=0; PendingItem=INDEX_NONE;
    }
    if (bRocketTrial && !bAirborne && !RocketJump.IsActive())
    {
        bRocketTrial=false; TArray<FVector> Floors; bool bFound=false;
        for (const auto& Node : Graph.GetNodes())
            if (FVector::Dist2D(Node.Origin,Origin)<=320.0 && Node.Origin.Z>Origin.Z+32.0) Floors.Add(Node.Origin);
        Floors.Sort([&](const FVector& A,const FVector& B) { return FVector::DistSquared(A,Origin)<FVector::DistSquared(B,Origin); });
        for (const FVector& Floor : Floors)
        {
            if (!RocketJump.Plan(*Server,*Trace,Entity,Origin,Floor,Time,bFound,Error)) return false;
            if (bFound) { CurrentItem=INDEX_NONE; break; }
        }
        UE_LOG(LogTemp,Display,TEXT("Bot %d rocket jump %s among %d floors, from %s"),Entity-1,bFound ? TEXT("planned") : TEXT("not found"),Floors.Num(),*Origin.ToString());
    }
    if (RocketJump.IsActive())
    {
        if (bAirControl || (Enemy!=INDEX_NONE && !RocketJump.HasLaunched()))
        { RocketJump.Reset(); CurrentItem=INDEX_NONE; NextPlanTime=Time; }
        else return FollowRocketJump();
    }
    // When no opponent is visible, use the emergency movement directly and
    // postpone normal route planning until the bot can breathe again.
    if (bAirControl) { Recovery.Reset(FQuakeBotRecovery::EInterruptReason::Air); Dodge.Reset(); CombatMovement.Reset(); }
    if (bAirControl && Enemy==INDEX_NONE)
    {
        ViewMotor.Reset();
        Aim.LoseTarget();
        LastEnemy = INDEX_NONE;
        return StageMove(AirCommand);
    }
    if (PendingControlRide!=INDEX_NONE && !Buttons.IsActive() && !TriggerAction.IsActive())
    {
        if (ControlRideDeadline<0.f) ControlRideDeadline=Time+3.f;
        const bool Succeeded=bControlWasTrigger ? TriggerAction.Succeeded() : Buttons.Succeeded();
        if (!Succeeded || Time>=ControlRideDeadline || Enemy!=INDEX_NONE || Recovery.IsActive()) PendingControlRide=INDEX_NONE;
        else if (bAllowPlanning && !bAirborne && AirWater==0.f && !bMovementLocked)
        {
            FString Ignored;
            if (Navigator.SetGoalViaPlatform(Origin,PendingControlRide,*Trace,Ignored))
            {
                bHasRoute=true; bPursuitRoute=false; CurrentItem=INDEX_NONE; PendingControlRide=INDEX_NONE;
                ProgressOrigin=Origin; ProgressTime=Time;
                GoalSource=TEXT("platform-ride");
            }
        }
    }
    auto QueueBlockingDoor=[&]() {
        FVector Waypoint;
        if (!Navigator.GetWaypoint(Waypoint)) return true;
        FQuakeCTraceResult Hit;
        const auto [Mins,Maxs]=Trace->StandingHull();
        if (!Trace->TraceEntityHull(Origin,Waypoint,Mins,Maxs,0,Entity,Hit,Error)) return false;
        if (Hit.HitEntity>Server->GetMaxClients() && Host.IsAlive(Hit.HitEntity))
        {
            // A route stopped at a door is the plainest sign it wants a
            // switch. Look for that switch whatever other searches the bot
            // has just made, though not again for the same door at once.
            if (Hit.HitEntity==QueuedDoor && Time>=QueuedDoorTime && Time<QueuedDoorTime+10.f) return true;
            QueuedDoor=Hit.HitEntity; QueuedDoorTime=Time;
            PendingDoor=Hit.HitEntity; PendingDoorGeneration=Host.GetEntityGeneration(PendingDoor);
            PendingItem=CurrentItem; PendingItemGeneration=CurrentItemGeneration;
        }
        return true;
    };
    // Any ordinary destination can reveal a prerequisite, including an
    // exploration route or a pursuit. The real approach stays collision
    // checked; the final destination is kept separately from the switch path.
    if (bAllowPlanning && Enemy==INDEX_NONE && bHasRoute && !MechanismDestination && !bNearbyGoal &&
        !bAirControl && !bAirborne && AirWater==0.f && !bMovementLocked && !HasPreciseRouteInput() &&
        !Buttons.IsActive() && !TriggerAction.IsActive() && Time>=NextRouteMechanismCheck)
    {
        NextRouteMechanismCheck=Time+1.f;
        int32 Door=INDEX_NONE; bool Found=false;
        if (!Navigator.FindDoorOnRoute(Origin,*Trace,Door,Found,Error)) return false;
        FVector Destination;
        if (Found && Navigator.GetDebugGoal(Destination))
        {
            const int32 Item=CurrentItem; const uint64 Generation=CurrentItemGeneration;
            const bool Pursuit=bPursuitRoute,Camp=bCampRoute;
            bool Started=false;
            if (!PlanRequiredMechanism(*Server,*Trace,Origin,Door,Time,Started,Error)) return false;
            if (Started)
            {
                RememberMechanismDestination(Destination-FVector(0,0,24),Item,Generation,Time,Pursuit,Camp);
                ControlPurpose=TEXT("opening route prerequisite");
            }
            // A refused approach leaves the current route intact. Advance
            // still checks it live and queues an immediate door obstruction.
        }
    }
    const bool bPlatform=bHasRoute && (Navigator.IsUsingPlatform() || Navigator.IsUsingSecretDoor());
    if (bPlatform && PlatformWaitSince<0.f) PlatformWaitSince=Time;
    if (!bPlatform) PlatformWaitSince=-1.f;
    const bool bPlatformGrace=bPlatform && Time-PlatformWaitSince<15.f;
    // Check before combat and precise traversal can return early. A grounded
    // jump/drop run-up is movement, not a reason to wait against a wall.
    const bool bGroundRoute=bHasRoute && !bAirControl && !bAirborne && AirWater==0.f && !bMovementLocked &&
        !Buttons.IsActive() && !TriggerAction.IsActive() && !Recovery.IsActive() && !bPlatformGrace;
    if (!bGroundRoute || GroundProgressSince<0.f || Time<GroundProgressSince ||
        FVector::DistSquared2D(Origin,GroundProgressOrigin)>=16.0*16.0)
    { GroundProgressOrigin=Origin; GroundProgressSince=bGroundRoute ? Time : -1.f; }
    else if (Time-GroundProgressSince>=1.f)
    {
        if (!bNearbyGoal && !QueueBlockingDoor()) return false;
        Navigator.AbandonStuckRoute(Time); ++StuckRoutes;
        if (!PendingDoor && CurrentItem!=INDEX_NONE) AvoidedItems.Mark(CurrentItem,CurrentItemGeneration,Time);
        if (!bPursuitRoute && !bNearbyGoal) bHasLongTermGoal=false;
        EndNearbyGoal(true);
        { bHasRoute=false; RouteDropLine=__LINE__; } bCampRoute=false; bPursuitRoute=false;
        CurrentItem=INDEX_NONE; NextPlanTime=Time; NextFightRouteTime=Time+1.f;
        WanderHeading=FVector::ZeroVector; GroundProgressSince=-1.f;
        LastRouteEnd=TEXT("no movement progress");
    }
    const bool bPreciseRoute=HasPreciseRouteInput() || (bHasRoute && bAirborne);
    bool bSwimmingOut=false,bSwimWandering=false;
    // Finish a jump, lift or already-started device action before switching
    // to a retreat. A sighting must not replace its precise movement input.
    const bool bInteraction=Buttons.IsActive() || TriggerAction.IsActive() || bPreciseRoute;
    // A bot riding a lift or a train is carried, not steering a jump: it
    // keeps its place on the deck and fights from there, as a player does.
    // Two bots that rode one of dm2's trains together held fire for a whole
    // match, each standing where the other had to step off.
    const bool bRidingDeck=bHasRoute && !bAirborne && !Buttons.IsActive() && !TriggerAction.IsActive() && Navigator.IsRidingDeck();
    // So does a bot on a route's jump, drop, found walk, teleport or lift, or
    // in the air on its route: the route's move, turned beneath the aim as the
    // gaze turns it with no one in sight (FQuakeBotViewMotor::Reorient), goes
    // the same way at the same speed, and the bot looks at whoever it sees and
    // fires, as people fight in the air and on the move. A device's or a
    // secret door's own view, a swim and a move the game holds stay theirs.
    const bool bFightOnRoute=bRidingDeck || (bPreciseRoute && bHasRoute && !Buttons.IsActive() && !TriggerAction.IsActive() &&
        !Navigator.IsUsingSecretDoor() && AirWater==0.f && !bMovementLocked);
    if (!bAirControl && Enemy!=INDEX_NONE && bInteraction && !bFightOnRoute)
    {
        ViewMotor.Reset();
        Dodge.Reset(); CombatMovement.Reset();
        if (TriggerAction.IsActive())
        {
            if (!TriggerAction.Advance(*Server,*Trace,Navigator,Origin,Time,Command,Error)) return false;
            if (!TriggerAction.IsActive())
            {
                NextPlanTime=Time;
#if WITH_DEV_AUTOMATION_TESTS
                if (TriggerAction.Succeeded()) ++TriggerActionsSucceeded;
#endif
            }
        }
        else if (Buttons.IsActive())
        {
            if (!Buttons.Advance(*Server,Navigator,Origin,FMath::TruncToInt(AirWater),Time,Command,Error)) return false;
            if (!Buttons.IsActive())
            {
                if (!Buttons.Succeeded() && PendingItem!=INDEX_NONE) AvoidedItems.Mark(PendingItem,PendingItemGeneration,Time);
                PendingItem=INDEX_NONE; NextPlanTime=Time;
            }
        }
        else
        {
            bool bArrived=false;
            if (!Navigator.Advance(Origin,Command,bArrived,Error)) return false;
            if (bArrived || Navigator.IsRouteBlocked())
            { { bHasRoute=false; RouteDropLine=__LINE__; } CurrentItem=INDEX_NONE; NextPlanTime=Time; }
            // Swimming, up and down as the route goes, as with no one in
            // sight: without it, bots in dm3's big pool with someone in sight
            // held their height 3 units too low to climb onto its walkway, at
            // (1763, -112, -219), pressing into its edge for up to 2.5 seconds.
            else Navigator.SteerSwimming(Origin,QuakeBotWater::LevelOf(AirWater),Command);
        }
        if (!Guard(Command)) return false;
        LastEnemy=Enemy; LastItem=CurrentItem; bLastRoute=bHasRoute;
        return StageMove(Command);
    }
    // Combat intent uses only inventory and current/recent observations. The
    // movement owners below still finish precise traversals before yielding.
    FQuakeBotTactics::FContext TacticalContext;
    TacticalContext.Health=Health; TacticalContext.Aggression=GetAggression();
    auto TacticalNumber=[&](const TCHAR* Name,float& Out) {
        FQuakeCDefinition Field;
        if (!Program.FindField(Name,Field)) { Error=FString::Printf(TEXT("Bot tactical field unavailable: %s"),Name); return false; }
        return Number(Entity,Field,Out);
    };
    float TacticalItems=0;
    if (!TacticalNumber(TEXT("armorvalue"),TacticalContext.Armor) || !TacticalNumber(TEXT("armortype"),TacticalContext.ArmorType) ||
        !TacticalNumber(TEXT("ammo_shells"),TacticalContext.Inventory.Shells) || !TacticalNumber(TEXT("ammo_nails"),TacticalContext.Inventory.Nails) ||
        !TacticalNumber(TEXT("ammo_rockets"),TacticalContext.Inventory.Rockets) || !TacticalNumber(TEXT("ammo_cells"),TacticalContext.Inventory.Cells) ||
        !TacticalNumber(TEXT("items"),TacticalItems) || TacticalItems<0 || TacticalItems>=16777216.f) return false;
    const float Gravity=FQuakeCvars::Get().GetFloat(TEXT("sv_gravity"),800.f);
    if (Enemy!=INDEX_NONE && !Arms.IsQuakes())
    {
        if (Enemy==ContactEnemy && Host.GetEntityGeneration(Enemy)==ContactGeneration && EnemyContactSince>=0.f)
            Arms.ContactSeconds=FMath::Max(0.f,Time-EnemyContactSince);
        Arms.Weave=TurnRate;
        Arms.bSoundsWounded=Rival && Rival->SoundsWounded(Time);
        if (Rival)
        {
            // What shows on it, once there's been time to take it in. Only
            // sparks from a hit made in plain sight tell of power armor.
            Rival->Look(Time,Time-Delta);
            Rival->SeePowers(BotSV_SeenPowers(Enemy),Time,Profile.Reaction);
            float When=0.f; bool bShield=false;
            if (Map->GetPowerArmorSparks(Enemy,When,bShield)) Rival->SeeSparks(bShield,When,Time,Profile.Reaction);
        }
    }
    // It's still like that a moment after it's out of sight.
    if (SkillValue>=2.f && !Arms.IsQuakes())
    {
        const int32 Known=Enemy!=INDEX_NONE ? Enemy : ObservedEnemy;
        if (Opponents.IsValidIndex(Known) && Opponents[Known].Generation && Host.IsAlive(Known) &&
            Opponents[Known].Generation==Host.GetEntityGeneration(Known))
        {
            const FQuakeBotOpponent& Foe=Opponents[Known];
            TacticalContext.FoeArmor=Foe.PowerArmor(Time); TacticalContext.FoePowers=Foe.KnownPowers(Time);
            Arms.bFoeShielded=TacticalContext.FoeArmor==2; Arms.bFoeSuited=(TacticalContext.FoePowers&BOTPOWER_SUIT)!=0;
            Arms.bReloading=Enemy!=INDEX_NONE && Foe.Reloading(Time) && !(TacticalContext.FoePowers&BOTPOWER_GLOW);
        }
        const int32 Cues=(TacticalContext.FoePowers&(BOTPOWER_GLOW|BOTPOWER_SUIT|BOTPOWER_REGEN)) |
            (TacticalContext.FoeArmor ? 16*TacticalContext.FoeArmor : 0) | (Arms.bReloading ? 64 : 0);
        if (const int32 New=Known==NoticedOn ? Cues&~NoticedCues : Cues)
            UE_LOG(LogTemp,Display,TEXT("Bot %d noticed on entity %d at %.2f:%s%s%s%s%s%s"),Entity-1,Known,Time,(New&BOTPOWER_GLOW) ? TEXT(" powerup") : TEXT(""),
                (New&BOTPOWER_SUIT) ? TEXT(" battle suit") : TEXT(""),(New&BOTPOWER_REGEN) ? TEXT(" regeneration") : TEXT(""),
                (New&16) ? TEXT(" power screen") : TEXT(""),(New&32) ? TEXT(" power shield") : TEXT(""),(New&64) ? TEXT(" reloading") : TEXT(""));
        NoticedCues=Cues; NoticedOn=Known;
    }
    TacticalContext.Inventory.Items=static_cast<uint32>(TacticalItems); TacticalContext.Inventory.WaterLevel=AirWater;
    TacticalContext.Inventory.Gravity=Gravity; TacticalContext.Inventory.Arms=Arms;
    TacticalContext.bVisibleEnemy=Enemy!=INDEX_NONE;
    // What it has to fire, by botarms_t's numbers or Quake's own 0 to 7
    const int32 Plays=Arms.Has.game;
    uint32 Guns=0; int32 Rounds[16]={},GunInHand=INDEX_NONE;
    if (Plays!=0)
    {
        Guns=Arms.Has.have; GunInHand=Arms.Has.weapon;
        for (int32 I=0; I<16; ++I) Rounds[I]=Arms.Has.shots[I];
    }
    else
    {
        float Held=0.f; if (!TacticalNumber(TEXT("weapon"),Held)) return false;
        const auto& Has=TacticalContext.Inventory;
        const float Fed[]={-1.f,Has.Shells,Has.Shells,Has.Nails,Has.Nails,Has.Rockets,Has.Rockets,Has.Cells};
        for (int32 I=0; I<8; ++I)
        {
            const uint32 Bit=I==0 ? 4096u : 1u<<(I-1);
            if (Has.Items&Bit) Guns|=1u<<I;
            if (Held==float(Bit)) GunInHand=I;
            Rounds[I]=static_cast<int32>(Fed[I]);
        }
    }
    Gunnery.Count(Plays,GunInHand,GunInHand>=0 && GunInHand<16 ? Rounds[GunInHand] : -1,bLastAttack,LastThinkTime>=0.f ? Time-Delta : Time,Time);
    if (CachedEnemy!=INDEX_NONE) Gunnery.Target((Enemy!=INDEX_NONE ? EnemyOrigin : LastSeenOrigin)-Origin,Time);
    for (const auto& Hit : Map->GetHits())
    {
        if (Hit.Sequence<=LastHitSequence) continue;
        LastHitSequence=Hit.Sequence;
        if (Hit.Attacker==Entity) Gunnery.Hit(Plays,Hit.Gun,Hit.Damage,Hit.Time);
    }
    const bool bRecentDamage=Time>=Damage.Time && Time-Damage.Time<=3.f;
    UseImpulse=0;
    if (Arms.Has.held!=0 && Time>=NextUseTime)
    {
        FQuakeBotArms::FSituation Now; Now.Health=Health; Now.WaterLevel=AirWater; Now.bEnemy=Enemy!=INDEX_NONE;
        Now.bQuad=(TacticalContext.Inventory.Items&(1u<<22))!=0;
        Now.bInvulnerable=(TacticalContext.Inventory.Items&(1u<<20))!=0;
        Now.bRecentlyHurt=bRecentDamage;
        float Liquid=0; if (!TacticalNumber(TEXT("watertype"),Liquid)) return false;
        Now.bBurning=AirWater>0.f && (Liquid==-4.f || Liquid==-5.f);
        Now.bLowAir=SubmergedSince>=0.f && Time-SubmergedSince>=8.f;
        UseImpulse=Arms.Use(Now);
    }
    TacticalContext.RecentDamage=bRecentDamage ? Damage.Amount*FMath::Max(0.f,1.f-(Time-Damage.Time)/3.f) : 0.f;
    const float PursuitMemory=FQuakeBotStyle::Blend(Profile.Memory,FMath::Max(Profile.Memory,8.f),Style.Pursuit());
    const bool bRememberedEnemy=Time>=LastSeenTime && Time-LastSeenTime<=PursuitMemory;
    TacticalContext.bRecentThreat=bRecentDamage || bRememberedEnemy;
    FVector TacticalEnemy;
    bool bLocatedThreat=false;
    if (Enemy!=INDEX_NONE) { TacticalEnemy=EnemyOrigin; bLocatedThreat=true; }
    else if (bRememberedEnemy) { TacticalEnemy=LastSeenOrigin; bLocatedThreat=true; }
    else bLocatedThreat=Awareness.GetDangerOrigin(Time,TacticalEnemy);
    TacticalContext.Distance=bLocatedThreat ? FVector::Dist(Origin,TacticalEnemy) : 256.0;
    TacticalContext.EnemyHeight=bLocatedThreat ? TacticalEnemy.Z-Origin.Z : 0.0;
    // A habitual lightning user is dangerous inside beam range.
    // A rocket specialist has the advantage when firing down a long lane.
    const float WeaponBias=Rival ? Rival->WeaponBias(Time) : 0.f;
    const float Threat=TacticalContext.Distance<560. ? WeaponBias : -WeaponBias;
    if (Rival) TacticalContext.Aggression=FMath::Clamp(TacticalContext.Aggression-.24f*FMath::Max(0.f,Threat),0.f,1.f);
    const auto TacticalDecision=Tactics.Update(TacticalContext,Time);
    FQuakeBotRecovery::FThreatStimulus Danger;
    Danger.Time=Damage.Time; Danger.bHasOrigin=Awareness.GetDangerOrigin(Time,Danger.Origin);
    // A validated camp already provides defensive cover. Existing wound,
    // proximity and usefulness checks decide when that position must yield.
    Danger.bTacticalRetreat=TacticalDecision.bRetreat && !bCamping;
    // A wall the walk is pressed against (FQuakeBotWallSlide): one the wish
    // pushes into that the walk's step up would not clear. A bot already
    // running the way it wishes is against none, and needs no trace. With
    // bRound, one met square on is walked round, its move turned along it.
    FVector SlideWall=FVector::ZeroVector,SlideWish=FVector::ZeroVector,WalkVelocity=FVector::ZeroVector;
    bool bRounding=false;
    const auto PressWall=[&](FQuakeCPlayerCommand& Move,bool bRound)
    {
        SlideWall=SlideWish=WalkVelocity=FVector::ZeroVector;
        const bool bOnFoot=!bAirControl && !bAirborne && AirWater<2.f && !bMovementLocked && !Move.bJump;
        if (bOnFoot)
        {
            FQuakeCDefinition VelocityField;
            if (!Program.FindField(TEXT("velocity"),VelocityField) || !Vector(Entity,VelocityField,WalkVelocity)) return false;
            const double Yaw=FMath::DegreesToRadians(Move.ViewAngles.Y);
            const double Body=FMath::Max(.5,FMath::Cos(FMath::DegreesToRadians(Move.ViewAngles.X/3.0)));
            SlideWish=FVector(FMath::Cos(Yaw),FMath::Sin(Yaw),0)*(Move.ForwardMove*Body)+
                FVector(FMath::Sin(Yaw),-FMath::Cos(Yaw),0)*Move.SideMove;
            const FVector Way=SlideWish.GetSafeNormal2D(); const double Speed=WalkVelocity.Size2D();
            if (SlideWish.SizeSquared2D()>=100.0*100.0 && (Speed<250.0 || FVector::DotProduct(WalkVelocity,Way)<.94*Speed))
            {
                // Swept as the walk goes, up a floor in the way: on dm6 bots
                // walking up the ramp beside the block at (960, -1350) met the
                // ramp here, never the block, and slid up its side looking
                // into it at 10 units a second.
                static const FVector Step(0,0,18);
                FQuakeCTraceResult Low,High;
                if (!FQuakeBotWallSlide::Sweep(*Trace,Entity,Origin,Way*8.0,Low,Error)) return false;
                if (Low.Fraction<1.f && !Low.bStartSolid && FMath::Abs(Low.PlaneNormal.Z)<1.e-3 &&
                    FVector::DotProduct(Low.PlaneNormal,Way)<0.0)
                {
                    if (!FQuakeBotWallSlide::Sweep(*Trace,Entity,Origin+Step,Way*8.0,High,Error)) return false;
                    if (High.Fraction<1.f || High.bStartSolid) SlideWall=Low.PlaneNormal;
                }
            }
        }
        bRounding=false;
        if (bOnFoot && bRound)
        {
            if (!WallRound.Update(*Trace,Entity,Origin,WalkVelocity.Size2D(),Time,SlideWish,SlideWall,bRounding,Error)) return false;
        }
        else WallRound.Reset();
        if (bRounding) FQuakeBotCombatMovement::ApplyWorldMove(SlideWish,Move);
        return true;
    };
    FQuakeCPlayerCommand RecoveryMove; bool bRecoveryControls=false;
    // A retreat starts neither in the air nor on the run for a jump's
    // take-off, where dropping the route leaves the bot braking at the
    // edge at full speed.
    if (!bAirControl && !bInteraction && (!bAirborne || Recovery.IsActive()) &&
        (Recovery.IsActive() || !(bHasRoute && Navigator.IsRunningAtJump())))
    {
        const bool bWasRecovering=Recovery.IsActive();
        if (!Recovery.Update(*Server,*Trace,Origin,View,Time,SkillValue,Enemy!=INDEX_NONE ? &EnemyOrigin : nullptr,
            bAllowPlanning,RecoveryMove,bRecoveryControls,Error,&Danger)) return false;
        if (bWasRecovering && !Recovery.IsActive()) NextPlanTime=Time;
        if (Recovery.IsActive())
        {
            EndNearbyGoal(false);
            { bHasRoute=false; RouteDropLine=__LINE__; } bPursuitRoute=false; bCampRoute=false; bCamping=false;
            CurrentItem=INDEX_NONE; PendingDoor=0; PendingItem=INDEX_NONE;
            SoundFocusUntil=-1.f; bIdleScanning=false;
        }
    }
    if (bRecoveryControls && !Recovery.AllowsCombatAim())
    {
        ViewMotor.Reset();
        Dodge.Reset(); CombatMovement.Reset();
        Aim.LoseTarget(); LastEnemy=Enemy; LastItem=Recovery.GetPlannedItem(); bLastRoute=true;
        // A retreat's walk meets walls as any other does. It went straight
        // at its way past one met square on, as only the walk the brain
        // steers didn't: on dm3 bots retreating past the pillar at (-356,
        // 670) slid up its side at 4 units a second, looking into it, until
        // the retreat gave up.
        if (!PressWall(RecoveryMove,!Buttons.IsActive() && !TriggerAction.IsActive() && !RocketJump.IsActive() && Recovery.IsWalking()))
            return false;
        if (!SlideWall.IsZero() && !RecoveryMove.bAttack && RecoveryMove.Impulse==0)
        {
            const double Yaw=FQuakeBotWallSlide::Clear(RecoveryMove.ViewAngles.Y,SlideWall,SlideWish);
            if (Yaw!=RecoveryMove.ViewAngles.Y)
                FQuakeBotViewMotor::Reorient(RecoveryMove,FVector(RecoveryMove.ViewAngles.X,Yaw,RecoveryMove.ViewAngles.Z));
        }
        if (!Guard(RecoveryMove)) return false;
        return StageMove(RecoveryMove);
    }
    bTravelingUnderFire=false;
    // Track unbroken contact with one opponent, not merely "someone is visible".
    if (Enemy==INDEX_NONE && !bContactGrace) { EnemyContactSince=-1.f; ContactEnemy=INDEX_NONE; ContactGeneration=0; }
    else if (Enemy!=INDEX_NONE && (Enemy!=ContactEnemy || Host.GetEntityGeneration(Enemy)!=ContactGeneration || EnemyContactSince<0.f))
    { EnemyContactSince=Time; ContactEnemy=Enemy; ContactGeneration=Host.GetEntityGeneration(Enemy); }
    if (Enemy!=INDEX_NONE && EnemyContactSince>=0.f)
        LongestContact=FMath::Max(LongestContact,Time-EnemyContactSince);
    if (Enemy!=INDEX_NONE)
    {
        // A camper can fire from a good vantage instead of immediately rushing its target.
        // Close opponents, wounds, water and the normal hold deadline still make it leave.
        bool bHold=Style.HoldsVantage() && bCamping &&
            Health>=60.f && Health>CampHealth-8.f && AirWater==0.f && Time<CampUntil && Best>=200.0*200.0;
        if (bHold && Time>=NextCampCheck)
        {
            bool bUseful=false; NextCampCheck=Time+.5f;
            // Enemy visibility was just verified; only recheck the site's safety and light.
            if (!FQuakeBotCamp::StillUseful(*Server,*Trace,Entity,Origin,CampWatch,bUseful,Error,false)) return false;
            bHold=bUseful;
        }
        bCampRoute=false; bCamping=bHold; AwaitedItem=INDEX_NONE;
        if (bHold) { CampHealth=FMath::Max(CampHealth,Health); CampWatch=EnemyEye; }
        FQuakeCDefinition WeaponField,ShellField,NailField,RocketField,CellField,WaterField,ImpulseField;
        if (!Program.FindField(TEXT("weapon"),WeaponField) || !Program.FindField(TEXT("ammo_shells"),ShellField) ||
            !Program.FindField(TEXT("ammo_nails"),NailField) || !Program.FindField(TEXT("ammo_rockets"),RocketField) ||
            !Program.FindField(TEXT("ammo_cells"),CellField) || !Program.FindField(TEXT("waterlevel"),WaterField) ||
            !Program.FindField(TEXT("impulse"),ImpulseField))
        { Error=TEXT("Bot weapon fields are unavailable"); return false; }
        float Items=0,Weapon=0,PendingImpulse=0; FQuakeBotWeapons::FInventory Inventory;
        if (!Number(Entity,ItemsField,Items) || !Number(Entity,WeaponField,Weapon) || !Number(Entity,ShellField,Inventory.Shells) ||
            !Number(Entity,NailField,Inventory.Nails) || !Number(Entity,RocketField,Inventory.Rockets) ||
            !Number(Entity,CellField,Inventory.Cells) || !Number(Entity,WaterField,Inventory.WaterLevel) ||
            !Number(Entity,ImpulseField,PendingImpulse) ||
            Items<0 || Items>=16777216.f || Weapon<0 || Weapon>=16777216.f)
        { if (Error.IsEmpty()) Error=TEXT("Invalid bot weapon state"); return false; }
        Inventory.Items=static_cast<uint32>(Items); Inventory.Gravity=Gravity; Inventory.Arms=Arms;
        // Another game's weapon is fought with like the one of Quake's it's most like
        const FQuakeBotArms::FGun& InHand=Arms.InHand();
        const uint32 CurrentWeapon=Arms.IsQuakes() ? static_cast<uint32>(Weapon) : InHand.Like;
        // Quake's own nails and rockets travel at 1000 units a second.
        const double MissileSpeed=!Arms.IsQuakes() ? InHand.Speed : CurrentWeapon==4u || CurrentWeapon==8u || CurrentWeapon==32u ? 1000.0 : 0.0;
        // A grenade is thrown rather than aimed: the view that lobs it from the bot's origin
        // onto the target's, where the target will be by the time it lands.
        FQuakeBotAim::FLob Lob; bool bThrow=false;
        const FQuakeBotAim::FThrow Throw=Arms.Throw(); const FVector ThrowFrom=Origin+FVector(0,0,Throw.Height);
        // Fly a throw from these view angles. A grenade meeting a wall or a ceiling short of its
        // target bounces off it, maybe back at the bot, so the world has to leave it the way
        // through, or stop it only beside the target.
        const auto ArcClear=[&](double Pitch,double Yaw,bool& bClear) {
            bClear=true; FVector From=ThrowFrom;
            for (int32 Step=1; Step<=8; ++Step)
            {
                const FVector To=FQuakeBotAim::LobPosition(ThrowFrom,Pitch,Yaw,Gravity,Lob.Time*Step/8.0,Throw);
                FQuakeCTraceResult Arc;
                if (!Trace->TraceLine(From,To,1,Entity,Arc,Error)) return false;
                bClear=!Arc.bStartSolid && !Arc.bAllSolid &&
                    (Arc.Fraction>=1.f || FVector::DistSquared(Arc.EndPosition,Lob.Target)<=64.0*64.0);
                if (!bClear || Arc.Fraction<1.f) break;
                From=To;
            }
            return true;
        };
        // Its blast reaches a thrower 160 units off.
        const bool bGrenades=Arms.IsQuakes() ? (Inventory.Items&16u) && Inventory.Rockets>=1.f : Arms.CanFire(Arms.Has.game==2 ? 6 : 4);
        if (bGrenades && Best>=160.0*160.0)
        {
            FQuakeCDefinition VelocityField; FVector EnemyVelocity;
            if (!Program.FindField(TEXT("velocity"),VelocityField) || !Vector(Enemy,VelocityField,EnemyVelocity))
            { if (Error.IsEmpty()) Error=TEXT("Invalid bot target velocity"); return false; }
            if (FQuakeBotAim::LeadLob(ThrowFrom,EnemyOrigin,EnemyVelocity,Gravity,Lob,Throw) && !ArcClear(Lob.Pitch,Lob.Yaw,bThrow)) return false;
        }
        // Where a fight by a deadly drop, or with someone in the air, is won
        const bool bPresses=SkillValue>=2.f && !Arms.IsQuakes();
        FQuakeBotPressure::FLanding Landing; bool bFoeStands=false;
        if (bPresses)
        {
            FQuakeCDefinition FoeFlagsField,FoeVelocityField; float FoeFlags=0.f; FVector FoeVelocity;
            if (!Program.FindField(TEXT("flags"),FoeFlagsField) || !Number(Enemy,FoeFlagsField,FoeFlags) ||
                !Program.FindField(TEXT("velocity"),FoeVelocityField) || !Vector(Enemy,FoeVelocityField,FoeVelocity))
            { if (Error.IsEmpty()) Error=TEXT("Invalid bot target state"); return false; }
            const int32 Bits=static_cast<int32>(FoeFlags);
            bFoeStands=(Bits&512)!=0 && (Bits&(16|2|1))==0;
            // Quake's players turn in the air, and one who's flying needn't come down.
            if ((Bits&(512|16|2|1))==0 && Arms.TimesLandings() && BotSV_PlayerGame(Enemy)!=0 && !(Rival && (Rival->KnownPowers(Time)&BOTPOWER_FLIGHT)))
            {
                const auto [Mins,Maxs]=Trace->StandingHull(); bool bTraceFailed=false;
                Landing=FQuakeBotPressure::Land(EnemyOrigin,FoeVelocity,Gravity,[&](const FVector& From,const FVector& To,FVector& Normal) {
                    FQuakeCTraceResult Hit; FString TraceError;
                    if (!Trace->TraceEntityHull(From,To,Mins,Maxs,1,Enemy,Hit,TraceError)) { bTraceFailed=true; return 0.0; }
                    Normal=Hit.PlaneNormal;
                    return Hit.bStartSolid || Hit.bAllSolid ? 0.0 : double(Hit.Fraction);
                });
                if (bTraceFailed) Landing={};
            }
            if (bFoeStands || Landing.bFound)
            {
                if (!LookForDrop(*Server,*Trace,Enemy,bFoeStands ? EnemyOrigin : Landing.Origin,EnemyOrigin-Origin,Time,Error)) return false;
            }
            else FoeDrop=FVector::ZeroVector;
            Inventory.Arms.bFoeAtDrop=Arms.bFoeAtDrop=!FoeDrop.IsNearlyZero() && FVector::DotProduct((EnemyOrigin-Origin).GetSafeNormal2D(),FoeDrop)>=-.4;
            Inventory.Arms.bFoeBeforeDrop=Arms.bFoeBeforeDrop=Arms.bFoeAtDrop && FQuakeBotPressure::Pushes(EnemyOrigin-Origin,FoeDrop);
        }
        // What each gun could do before they're out of sight
        if (SkillValue>=2.f && FQuakeBotTrial::FightsByEstimate(Entity))
        {
            if (Time>=NextWindowCheck || WindowEnemy!=Enemy || Time<NextWindowCheck-1.f)
            {
                NextWindowCheck=Time+.15f; WindowEnemy=Enemy;
                bool bTraceFailed=false;
                const FVector Up=EnemyEye-EnemyOrigin;
                SightWindow=FQuakeBotGunnery::Window(EnemyOrigin,ObservedEnemyVelocity,TurnRate,[&](const FVector& From,const FVector& To) {
                    FQuakeCTraceResult Line; FString TraceError;
                    if (!Trace->TraceLine(From,To,1,Enemy,Line,TraceError)) { bTraceFailed=true; return 0.0; }
                    return Line.bStartSolid || Line.bAllSolid ? 0.0 : double(Line.Fraction);
                },[&](const FVector& At) {
                    FQuakeCTraceResult Line; FString TraceError;
                    if (!Trace->TraceLine(Origin+View,At+Up,1,Entity,Line,TraceError)) { bTraceFailed=true; return true; }
                    return !Line.bStartSolid && !Line.bAllSolid && Line.Fraction>=1.f;
                });
                if (bTraceFailed) SightWindow=FQuakeBotGunnery::Longest;
            }
            Gunnery.Judge(Plays,Guns,Rounds,GunInHand,Arms.Has.refire*.001,FMath::Sqrt(Best),EnemyOrigin.Z-Origin.Z,SightWindow,Inventory.Arms.Chance);
            Inventory.Arms.bJudged=true;
        }
        bool bWaitToCatch=false,bPushShot=false,bCatchShot=false;
        // A launcher with no throw to make is no choice this frame: holding it would only hold
        // fire while another weapon could shoot.
        const FQuakeBotWeapons::FChoice Choice=FQuakeBotWeapons::Choose(Inventory,FMath::Sqrt(Best),EnemyOrigin.Z-Origin.Z,
            CurrentWeapon,GetAggression(),Style.RocketScale(),bThrow);
        FVector AimPoint=EnemyEye;
        // A sighting across the map is no reason to abandon a tour and start
        // holding weapon range on the spot. Beyond the held weapon's reach the
        // bot keeps travelling its route and shoots on the move, the way a
        // player does; inside that reach the fight owns its movement.
        //
        // That alone would let a bot walk past every fight on an open map, so
        // unbroken contact still wins: a glimpse costs the tour nothing, while
        // an opponent that stays in view is answered by walking a real route to
        // it rather than creeping straight at it across the geometry.
        const float FightScale=Style.RangeScale()*Arms.Spacing();
        const FQuakeBotCombatMovement::FRange Reach=FQuakeBotCombatMovement::GetRange(CurrentWeapon,
            Style.Pursues(),FightScale);
        const float Patience=TacticalDecision.bChase ? .3f : .9f;
        const bool bDistantFight=Best>FMath::Square(static_cast<double>(Reach.Far));
        const bool bCanTravel=!bHold && !TacticalDecision.bRetreat && !bAirborne && Inventory.WaterLevel==0.f && bDistantFight;
        if (bCanTravel && !bFightOnRoute && bAllowPlanning && EnemyContactSince>=0.f && Time-EnemyContactSince>=Patience &&
            Time>=NextFightRouteTime && !Buttons.IsActive() && !TriggerAction.IsActive() && !Graph.GetNodes().IsEmpty())
        {
            NextFightRouteTime=Time+1.f;
            Navigator.BeginPlanningBatch(); ON_SCOPE_EXIT { Navigator.EndPlanningBatch(); };
            FString Ignored;
            // The opponent occupies its own standing point. Route toward a
            // nearby verified node instead of requiring a walk into its body.
            TArray<int32> Goals;
            for (int32 Node=0; Node<Graph.GetNodes().Num(); ++Node)
            {
                const FVector Position=Graph.GetNodes()[Node].Origin+FVector(0,0,24);
                if (Fit.NodeClear.IsValidIndex(Node) && Fit.NodeClear[Node] &&
                    FVector::DistSquared(Position,EnemyOrigin)>=48.0*48.0 &&
                    FVector::DistSquared(Position,Origin)>=48.0*48.0) Goals.Add(Node);
            }
            Goals.Sort([&](int32 A,int32 B) {
                return FVector::DistSquared(Graph.GetNodes()[A].Origin+FVector(0,0,24),EnemyOrigin)<
                    FVector::DistSquared(Graph.GetNodes()[B].Origin+FVector(0,0,24),EnemyOrigin); });
            for (int32 I=0; I<FMath::Min(8,Goals.Num()); ++I)
                if (Navigator.SetGoal(Origin,Goals[I],*Trace,Ignored))
                {
                    ++FightRoutesPlanned;
                    bHasRoute=true; bPursuitRoute=true; bCampRoute=false;
                    GoalSource=TEXT("fight-position");
                    CurrentItem=INDEX_NONE; PendingDoor=0; PendingItem=INDEX_NONE;
                    ProgressOrigin=Origin; ProgressTime=Time; break;
                }
        }
        const bool bTravelPastFight=bHasRoute && (bCanTravel || bFightOnRoute);
        if (!bTravelPastFight)
        {
            { bHasRoute=false; RouteDropLine=__LINE__; }
            // Combat displaced the ordinary route. On losing sight, reconsider
            // its observed position immediately instead of retaining an old
            // item/exploration retry delay while momentum changes our approach.
            NextPlanTime=Time;
            CurrentItem=INDEX_NONE;
            Buttons.Reset(); TriggerAction.Reset(); PendingDoor=0; PendingItem=INDEX_NONE;
        }
        // Aim for the weapon currently in hand while a switch is pending.
        if (MissileSpeed>0.0 && CurrentWeapon!=16u)
        {
            FQuakeCDefinition VelocityField; FVector EnemyVelocity;
            if (!Program.FindField(TEXT("velocity"),VelocityField) || !Vector(Enemy,VelocityField,EnemyVelocity))
            { if (Error.IsEmpty()) Error=TEXT("Invalid bot target velocity"); return false; }
            // A long intercept assumes a steady run. Lead a weaving player
            // less, especially on distant shots. Preserve the vertical arc.
            const float Weave=Rival ? FMath::Max(TurnRate,Rival->Weave*.8f) : TurnRate;
            const double Weaving=1.-.65*Weave*FMath::Min(1.,FVector::Dist2D(Origin,EnemyOrigin)/500.);
            // Off the ground only Quake's players can turn much: until they
            // land, where the others are going is known, and how they fall.
            double Trust=Weaving;
            bool bExposed=false;
            if (Rival && !Arms.IsQuakes() && BotSV_PlayerGame(Enemy)!=0 && !(Rival->KnownPowers(Time)&BOTPOWER_FLIGHT))
            {
                FQuakeCDefinition ExposedFlagsField; float Flags=0.f;
                if (!Program.FindField(TEXT("flags"),ExposedFlagsField) || !Number(Enemy,ExposedFlagsField,Flags))
                { if (Error.IsEmpty()) Error=TEXT("Invalid bot target flags"); return false; }
                bExposed=(static_cast<int32>(Flags)&(512|16|2|1))==0;
                if (bExposed) Trust=1.;
            }
            EnemyVelocity.X*=Trust; EnemyVelocity.Y*=Trust;
            AimPoint=FQuakeBotAim::PredictTarget(Origin+View,EnemyEye,EnemyVelocity,MissileSpeed);
            if (bExposed && CurrentWeapon!=32u)
            {
                bool bTraceFailed=false;
                const FVector Fall=FQuakeBotAim::PredictFalling(Origin+View,EnemyOrigin,EnemyVelocity,Gravity,MissileSpeed,[&](const FVector& From,const FVector& To) {
                    FQuakeCTraceResult Line; FString TraceError;
                    if (!Trace->TraceLine(From,To,1,Enemy,Line,TraceError)) { bTraceFailed=true; return 0.0; }
                    return Line.bStartSolid || Line.bAllSolid ? 0.0 : double(Line.Fraction);
                });
                // Once they've landed they can weave again.
                if (!bTraceFailed)
                {
                    const FVector Landed=Fall+(EnemyEye-EnemyOrigin);
                    AimPoint=FVector(Landed.X+(AimPoint.X-Landed.X)*Weaving,Landed.Y+(AimPoint.Y-Landed.Y)*Weaving,Landed.Z);
                }
            }
            if (CurrentWeapon==32u && FQuakeBotTrial::Applies(Entity))
            {
                FQuakeCDefinition TargetFlagsField; float Flags=0.f;
                if (!Program.FindField(TEXT("flags"),TargetFlagsField) || !Number(Enemy,TargetFlagsField,Flags))
                { if (Error.IsEmpty()) Error=TEXT("Invalid bot target flags"); return false; }
                // Off the ground, and neither flying nor in water, a target
                // falls as it goes, and people aim at its feet: in the archive a
                // median 3 to 5 units below them, where bots aimed at the body
                // straight ahead of it, 29 above. So the lead follows the fall
                // to the floor, and the rocket goes low there as on the ground.
                const int32 TargetFlags=static_cast<int32>(Flags);
                const bool bFalling=(TargetFlags&(512|16|2|1))==0;
                bool bTraceFailed=false;
                const FVector Lead=bFalling ?
                    FQuakeBotAim::PredictFalling(Origin+View,EnemyOrigin,EnemyVelocity,Gravity,MissileSpeed,[&](const FVector& From,const FVector& To) {
                        FQuakeCTraceResult Line; FString TraceError;
                        if (!Trace->TraceLine(From,To,1,Enemy,Line,TraceError)) { bTraceFailed=true; return 0.0; }
                        return Line.bStartSolid || Line.bAllSolid ? 0.0 : double(Line.Fraction);
                    }) :
                    FQuakeBotAim::PredictTarget(Origin+View,EnemyOrigin,EnemyVelocity,MissileSpeed);
                // A line through the world only: the target's own hull is where the rocket should go.
                // At the body of one in a battle suit, which its blast does nothing to.
                AimPoint=FQuakeBotAim::RocketAimPoint(Lead,AimPoint,!Arms.bFoeSuited && ((TargetFlags&512)!=0 || bFalling),[&](const FVector& Point) {
                    FQuakeCTraceResult Line; FString TraceError;
                    if (!Trace->TraceLine(Origin+View,Point,1,Entity,Line,TraceError)) { bTraceFailed=true; return false; }
                    return !Line.bStartSolid && !Line.bAllSolid && Line.Fraction>=1.f;
                });
                if (bTraceFailed) AimPoint=FQuakeBotAim::PredictTarget(Origin+View,EnemyEye,EnemyVelocity,MissileSpeed);
            }
            if (CurrentWeapon==32u && bPresses)
            {
                const auto Seen=[&](const FVector& Point) {
                    FQuakeCTraceResult Line; FString TraceError;
                    return Trace->TraceLine(Origin+View,Point,1,Entity,Line,TraceError) && !Line.bStartSolid && !Line.bAllSolid && Line.Fraction>=1.f;
                };
                FVector Standing=EnemyOrigin;
                bool bPlaced=bFoeStands;
                if (bFoeStands) Standing=FQuakeBotAim::PredictTarget(Origin+View,EnemyOrigin,EnemyVelocity,MissileSpeed);
                else if (Landing.bFound)
                {
                    // At the floor itself: one that's a little off still bursts there.
                    const FVector Low=Landing.Origin-FVector(0,0,22);
                    const auto Shot=FQuakeBotPressure::Time(Landing.Time,FVector::Dist(Origin+View,Low)/MissileSpeed);
                    if (Shot!=FQuakeBotPressure::EShot::Ordinary && Seen(Low))
                    {
                        AimPoint=Low; Standing=Landing.Origin; bPlaced=true;
                        bWaitToCatch=Shot==FQuakeBotPressure::EShot::Wait; bCatchShot=!bWaitToCatch;
                    }
                }
                FVector Burst;
                if (bPlaced && Arms.PushesBeside(Arms.Has.weapon) && Arms.bFoeAtDrop && FQuakeBotPressure::Burst(Standing,Standing-Origin,FoeDrop,Burst))
                {
                    // On a floor level with theirs, in the open
                    FQuakeCTraceResult Floor;
                    if (!Trace->TraceLine(Burst+FVector(0,0,24),Burst-FVector(0,0,12),1,Enemy,Floor,Error)) return false;
                    if (!Floor.bStartSolid && !Floor.bAllSolid && Floor.Fraction<1.f && Seen(Floor.EndPosition+FVector(0,0,2)))
                    { AimPoint=Floor.EndPosition; bPushShot=true; }
                }
            }
        }
        const FVector Direction=AimPoint-(Origin+View);
        const FVector Desired=CurrentWeapon==16u && bThrow ? FVector(Lob.Pitch,Lob.Yaw,0) :
            FVector(-FMath::RadiansToDegrees(FMath::Atan2(Direction.Z,FVector2D(Direction.X,Direction.Y).Size())),
            FMath::RadiansToDegrees(FMath::Atan2(Direction.Y,Direction.X)),0);
        // One slug in a second and a half: wait for the crosshair. A running
        // chaingun can tolerate a small error without losing its spin.
        const double Window=CurrentWeapon==FQuakeBotArms::Rail ?
            FMath::Max(1.0,FMath::RadiansToDegrees(FMath::Atan(18.0/FMath::Max(1.0,FMath::Sqrt(Best))))) :
            bWaitToCatch || bCatchShot ? FMath::Clamp(FMath::RadiansToDegrees(FMath::Atan(32.0/FMath::Max(1.0,Direction.Size()))),1.5,8.0) :
            Arms.Has.spinning ? 8.0 : 0.0;
        double TrackYaw=0.;
        if (Arms.TrackingBeam() && Arms.ContactSeconds>=.1f)
        {
            FQuakeCDefinition VelocityField; FVector Velocity;
            if (!Program.FindField(TEXT("velocity"),VelocityField) || !Vector(Entity,VelocityField,Velocity))
            { if (Error.IsEmpty()) Error=TEXT("Invalid bot velocity"); return false; }
            TrackYaw=FQuakeBotAim::BeamYaw(Direction,ObservedEnemyVelocity-Velocity,SkillValue,Arms.Weave);
        }
        if (!Aim.Update(Enemy,CurrentAngles,Desired,Time,Delta,SkillValue,Command.ViewAngles,Command.bAttack,Error,
            CurrentWeapon,Window,TrackYaw)) return false;
        if (bWaitToCatch) Command.bAttack=false;
        if (!Arms.IsQuakes() && (!Arms.CanFire(Arms.Has.weapon) || Choice.Gun!=Arms.Has.weapon ||
            Arms.CoolingRail() || Arms.Has.charging)) Command.bAttack=false;
        if ((Arms.IsQuakes() ? static_cast<uint32>(Weapon)!=Choice.Weapon : Choice.Gun!=0 && Choice.Gun!=Arms.Has.weapon) && Time>=NextWeaponTime)
        { Command.Impulse=Choice.Impulse; NextWeaponTime=Time+.5f; }
        // QuakeC makes a switch before it reads the attack button, and an impulse waits on the
        // edict until the weapon in hand is ready again, so any shot sent before the switch is
        // made would leave from the new weapon along the aim taken for the old one.
        if (Command.Impulse!=0 || PendingImpulse!=0.f) Command.bAttack=false;
        // Respect the weapon actually held while a switch impulse is pending.
        // A close-range rocket can hurt its owner even when a safer weapon is selected next.
        if (CurrentWeapon==32u && Best<180.0*180.0) Command.bAttack=false;
        if (Arms.IsQuakes() && CurrentWeapon==64u && Inventory.WaterLevel>=2.f) Command.bAttack=false;
        if (CurrentWeapon==32u && Command.bAttack)
        {
            const double Pitch=FMath::DegreesToRadians(Command.ViewAngles.X),Yaw=FMath::DegreesToRadians(Command.ViewAngles.Y);
            const FVector Shot(FMath::Cos(Pitch)*FMath::Cos(Yaw),FMath::Cos(Pitch)*FMath::Sin(Yaw),-FMath::Sin(Pitch));
            const FVector Muzzle=Origin+Shot*8.0+FVector(0,0,16);
            // A bot going the way it fires meets the burst nearer than it
            // fired: by the time the rocket (Quake's, 1000 units a second) gets there,
            // the bot has come on by its own speed along the shot. One thrown
            // through the air at 566 units a second by a rocket, at 15
            // health, fired at someone ahead and died of its own rocket.
            FQuakeCDefinition ShooterVelocityField; FVector ShooterVelocity;
            if (!Program.FindField(TEXT("velocity"),ShooterVelocityField) || !Vector(Entity,ShooterVelocityField,ShooterVelocity))
            { if (Error.IsEmpty()) Error=TEXT("Invalid bot velocity"); return false; }
            const double Closing=FMath::Clamp(FVector::DotProduct(ShooterVelocity,Shot),0.0,MissileSpeed*.8);
            const double Clear=128.0/(1.0-Closing/MissileSpeed);
            // And at the opponent the same: the rocket meets it sooner, the
            // faster it comes on, and the bot comes on too, so a rocket fired
            // at 200 units with both closing at 300 a second bursts 108 from
            // the bot. Most of the bots' deaths by their own rockets were of
            // one fired from 100 to 190 units off, 0.1 to 0.2 s before.
            FQuakeCDefinition TargetVelocityField; FVector TargetVelocity;
            if (!Program.FindField(TEXT("velocity"),TargetVelocityField) || !Vector(Enemy,TargetVelocityField,TargetVelocity))
            { if (Error.IsEmpty()) Error=TEXT("Invalid bot target velocity"); return false; }
            const FVector Toward=(EnemyOrigin-Origin).GetSafeNormal();
            const double Coming=FMath::Clamp(-FVector::DotProduct(TargetVelocity,Toward),0.0,800.0);
            const double Going=FMath::Clamp(FVector::DotProduct(ShooterVelocity,Toward),0.0,MissileSpeed*.8);
            if (FMath::Sqrt(Best)*(MissileSpeed-Going)/(MissileSpeed+Coming)<180.0) Command.bAttack=false;
            FQuakeCTraceResult NearImpact;
            if (!Trace->TraceLine(Muzzle,Muzzle+Shot*Clear,0,Entity,NearImpact,Error)) return false;
            if (NearImpact.bStartSolid || NearImpact.bAllSolid || NearImpact.Fraction<1.f) Command.bAttack=false;
        }
        if (Command.bAttack && (bCatchShot || bPushShot) && Arms.Has.refire<=1000.f*Delta+1.f && Time>=CatchLoggedUntil)
        {
            CatchLoggedUntil=Time+.5f;
            UE_LOG(LogTemp,Verbose,TEXT("Bot %d with gun %d %s entity %d%s"),Entity,Arms.Has.weapon,bCatchShot ? TEXT("catches the landing of") : TEXT("fires beside"),Enemy,
                bPushShot ? TEXT(", to push it over the drop") : TEXT(""));
        }
        if (CurrentWeapon==16u && !bThrow) Command.bAttack=false;
        if (CurrentWeapon==16u && Command.bAttack)
        {
            // The throw the view actually sent, which may still be turning onto the planned one.
            bool bClear=false;
            if (!ArcClear(Command.ViewAngles.X,Command.ViewAngles.Y,bClear)) return false;
            if (!bClear) Command.bAttack=false;
        }
        if (bTravelPastFight && !bRecoveryControls && !bMovementLocked)
        {
            CombatMovement.Reset();
            // The route's own steering turns the view to its waypoint. Take its
            // movement in world space instead and keep the aim on the enemy.
            FQuakeCPlayerCommand Travel; Travel.ViewAngles=Command.ViewAngles;
            const bool bPreciseTravel=HasPreciseRouteInput();
            bool bArrived=false;
            if (!Navigator.Advance(Origin,Travel,bArrived,Error)) return false;
            // Swimming, up and down as the route goes, as when not fighting
            // (and as on a route's precise moves, above).
            const bool bSwimming=AirWater>=2.f;
            const bool bClimbingOut=bSwimming && !bArrived && !Navigator.IsRouteBlocked() &&
                Navigator.SteerSwimming(Origin,QuakeBotWater::LevelOf(AirWater),Travel);
            // A route planned during this frame can enter a jump or device
            // before the earlier interaction check has seen it. One that
            // shoots or switches weapons, a secret door's, keeps its complete
            // native input, aim and all. So does a climb out of the water,
            // which jumps out only facing the floor it climbs onto.
            const bool bOwnView=Travel.bAttack || Travel.Impulse!=0 || Navigator.IsUsingSecretDoor() || bClimbingOut;
            const bool bPreciseMove=!(bRidingDeck && Navigator.IsRidingDeck()) &&
                (bPreciseTravel || HasPreciseRouteInput() || Travel.bJump || bOwnView);
            if (bPreciseMove)
            {
                ViewMotor.Reset(); Dodge.Reset();
                if (bOwnView)
                {
                    LastEnemy=Enemy; LastItem=CurrentItem; bLastRoute=bHasRoute;
                    return StageMove(Travel);
                }
            }
            if (bSwimming)
            {
                // Swum beneath the aim, the whole of the route's swim, its
                // climb or dive with it: swimming forward along a pitched aim
                // climbs or dives as well, as the route's swim doesn't.
                Command.bJump=Travel.bJump;
                FQuakeBotCombatMovement::ApplySwimMove(FQuakeBotCombatMovement::SwimWish(Travel),Command);
            }
            else if (bPreciseMove)
            {
                // A jump's, a drop's or a found walk's move is turned beneath
                // the aim whole, the body's roll and the pitch it takes from
                // the view as the game reckons them, so it goes the same way.
                FQuakeCDefinition BodyField,BodyVelocityField; FVector Body,BodyVelocity;
                if (!Program.FindField(TEXT("angles"),BodyField) || !Program.FindField(TEXT("velocity"),BodyVelocityField) ||
                    !Vector(Entity,BodyField,Body) || !Vector(Entity,BodyVelocityField,BodyVelocity))
                { if (Error.IsEmpty()) Error=TEXT("Invalid bot body state"); return false; }
                const FQuakeCClientThinkConfig NativeConfig;
                double Roll=FQuakeBotViewMotor::PredictBodyRoll(Body,BodyVelocity,NativeConfig.RollSpeed,NativeConfig.RollAngle);
                if (!FMath::IsFinite(Roll) || FMath::Abs(Roll)>45.0) Roll=0.0;
                FQuakeCPlayerCommand Turned=Travel;
                FQuakeBotViewMotor::Reorient(Turned,Command.ViewAngles,Roll);
                Command.ForwardMove=Turned.ForwardMove; Command.SideMove=Turned.SideMove;
                Command.bJump=Travel.bJump; Command.UpMove=Travel.UpMove;
            }
            else
            {
                const double TravelYaw=FMath::DegreesToRadians(Travel.ViewAngles.Y);
                const FVector Forward(FMath::Cos(TravelYaw),FMath::Sin(TravelYaw),0),Right(FMath::Sin(TravelYaw),-FMath::Cos(TravelYaw),0);
                const FVector WorldMove=Forward*Travel.ForwardMove+Right*Travel.SideMove;
                Command.bJump=Travel.bJump; Command.UpMove=Travel.UpMove;
                FQuakeBotCombatMovement::ApplyWorldMove(WorldMove,Command);
            }
            bTravelingUnderFire=true; ++TravelFightFrames;
            if (bArrived || Navigator.IsRouteBlocked())
            {
                if (bArrived) { Tour.Record(Origin,Time); ++GoalArrivals; }
                if (CurrentItem!=INDEX_NONE && !Navigator.IsRouteLost()) AvoidedItems.Mark(CurrentItem,CurrentItemGeneration,Time);
                if (!bPursuitRoute && !bNearbyGoal) bHasLongTermGoal=false;
                bPursuitRoute=false;
                { bHasRoute=false; RouteDropLine=__LINE__; } CurrentItem=INDEX_NONE; NextPlanTime=Time;
            }
        }
        // In the water too, the moves swept or waded (FQuakeBotCombatMovement):
        // with none, a bot fighting in dm3's pool stood there to be shot.
        else if (!bRecoveryControls && !bHold && !bAirControl && (!bMovementLocked || bOnlyTeleportHeld) && !bAirborne)
        {
            // Against a closing opponent, briefly give ground then cut
            // back in. Change the requested range, never bypass the floor
            // and hazard probes. A wound or a target switch ends the feint.
            float Spacing=FightScale;
            if (Rival && CurrentWeapon==32u && Best<640.*640.)
                Spacing*=1.f+.18f*FMath::Max(0.f,WeaponBias)+.12f*Rival->Rush;
            const bool bDuel=SkillValue>=2 && !TacticalDecision.bRetreat && Health>=80.f &&
                !bRecentDamage && AirWater==0.f && (CurrentWeapon==32u || CurrentWeapon==64u);
            if (!bDuel || EnemyContactSince>FeintStart) FeintStart=-100.f;
            if (bDuel && Time>=NextFeint && Time-EnemyContactSince>(Rival && Rival->Rush>.4f ? .25f : .5f) &&
                Best>Reach.Near*Reach.Near && Best<Reach.Near*Reach.Near*1.8 &&
                FVector::DotProduct(ObservedEnemyVelocity,(Origin-EnemyOrigin).GetSafeNormal2D())>100.)
            {
                FeintStart=Time; NextFeint=Time+Random.FRandRange(6.f,12.f);
            }
            if (Time-FeintStart<.35f) Spacing*=1.4f;
            else if (Time-FeintStart<.8f) Spacing*=.88f;
            FVector SpacingMove;
            // Its distance from where they'll be, not from where they fly
            if (!CombatMovement.Update(*Server,*Trace,Entity,Origin,bWaitToCatch || bCatchShot ? Landing.Origin : EnemyOrigin,CurrentWeapon,
                Style.Pursues(),Time,SkillValue,SpacingMove,Error,Spacing)) return false;
            FQuakeBotCombatMovement::ApplyWorldMove(SpacingMove,Command);
            bool bHop=false;
            const float Near=FQuakeBotCombatMovement::GetRange(CurrentWeapon,Style.Pursues(),Style.RangeScale()).Near;
            if (!CombatMovement.Hop(*Server,*Trace,Entity,Origin,EnemyOrigin,Near,SpacingMove,Time,SkillValue,bHop,Error)) return false;
            if (bHop) Command.bJump=true;
        }
        else if (bAirborne && !bAirControl && !bMovementLocked && !bRecoveryControls && !bHold && AirWater==0.f)
        {
            if (CombatMovement.IsHopHeld(Time)) Command.bJump=true;
            FQuakeCDefinition VelocityField; FVector Velocity;
            if (!Program.FindField(TEXT("velocity"),VelocityField) || !Vector(Entity,VelocityField,Velocity)) return false;
            CombatMovement.SteerHop(Origin,Velocity,Time,Command);
        }
        if (bHold && !HoldPost(Command)) return false;
    }
    else if (!bRecoveryControls)
    {
        // A rocket being turned onto out of sight keeps its aim's acquisition.
        if (!bContactGrace) { CombatMovement.Reset(); if (!bBlindAiming) Aim.LoseTarget(); }
        // Aggressors immediately investigate a lost sighting even when the
        // glimpse left their tour intact. Keep its goal for after the chase.
        if (PendingPursuitEnemy!=INDEX_NONE && TacticalDecision.bChase && bAllowPlanning &&
            !bInteraction && !bAirControl && !bMovementLocked && !bAirborne)
        { { bHasRoute=false; RouteDropLine=__LINE__; } CurrentItem=INDEX_NONE; NextPlanTime=Time; }
        // Dropped pickups can expire or be collected while the bot is on its way. A reused
        // edict is a different object and must not keep the old route alive.
        if (bHasRoute && CurrentItem!=INDEX_NONE && !bInteraction && !bAirborne)
        {
            // A pickup taken out of sight is still on the way; one the bot
            // sees gone, or a remembered respawn it set out for, is not.
            bool bPresent=false; float AvailableAt=0.f;
            if (!FQuakeBotPickups::Believe(*Server,*Trace,Entity,Origin+View,CurrentAngles,Profile.FieldOfView,Time,
                CurrentItem,CurrentItemGeneration,&ItemMemory,bPresent,Error)) return false;
            bPresent=bPresent || ItemMemory.GetExpectedAvailability(CurrentItem,CurrentItemGeneration,Time,AvailableAt);
            if (!bPresent)
            {
                if (LongTermItem==CurrentItem && LongTermItemGeneration==CurrentItemGeneration) bHasLongTermGoal=false;
                { bHasRoute=false; RouteDropLine=__LINE__; } CurrentItem=INDEX_NONE; NextPlanTime=Time;
            }
        }
        if (AwaitedItem!=INDEX_NONE)
        {
            // The wait ends when the item is taken, by the bot or anyone it
            // hears, when it is overdue, or when the bot has gone elsewhere.
            // Back sooner than its clock said, the bot goes onto it now.
            bool bPresent=false; float AvailableAt=0.f;
            if (!FQuakeBotPickups::Believe(*Server,*Trace,Entity,Origin+View,CurrentAngles,Profile.FieldOfView,Time,
                AwaitedItem,AwaitedGeneration,&ItemMemory,bPresent,Error)) return false;
            const bool bRetimed=ItemMemory.GetExpectedAvailability(AwaitedItem,AwaitedGeneration,Time,AvailableAt) && AvailableAt>AwaitedAt+5.f;
            if (bRetimed || Time>=AwaitUntil || bHasRoute || bCamping || bInteraction || bRecoveryControls ||
                FVector::DistSquared2D(Origin,AwaitSpot)>FMath::Square(160.0+(bPosted ? FVector::Dist2D(PostStand,AwaitSpot) : 0.0)))
            { AwaitedItem=INDEX_NONE; NextPlanTime=FMath::Min(NextPlanTime,Time); }
            else if (bPresent) AwaitedAt=FMath::Min(AwaitedAt,Time);
        }
        if (NextCampAttempt<0.f) NextCampAttempt=Time+FQuakeBotStyle::Blend(6.f,1.5f,Style.CampBias())+(Entity%7)*.7f;
        if ((bCampRoute || bCamping) && (Health<60.f || Health<=CampHealth-8.f || AirWater>0.f || (bCamping && Time>=CampUntil)))
        {
            if (bCampRoute) { bHasRoute=false; RouteDropLine=__LINE__; }
            bCampRoute=false; bCamping=false; NextPlanTime=Time;
        }
        if (bCampRoute || bCamping) CampHealth=FMath::Max(CampHealth,Health);
        if ((bCampRoute || bCamping) && Time>=NextCampCheck)
        {
            bool bUseful=false; NextCampCheck=Time+.5f;
            if (!FQuakeBotCamp::StillUseful(*Server,*Trace,Entity,bCamping ? Origin : CampTarget,CampWatch,bUseful,Error)) return false;
            if (!bUseful)
            {
                if (bCampRoute) { bHasRoute=false; RouteDropLine=__LINE__; }
                bCampRoute=false; bCamping=false; NextPlanTime=Time;
            }
        }
        if (bAllowPlanning && !MechanismDestination && !bNearbyGoal && PendingControlRide==INDEX_NONE && Time>=NextControlTime && Health>=60.f && AirWater==0.f && !bAirborne && !bMovementLocked &&
            !bCamping && !bCampRoute && !bPursuitRoute && !Buttons.IsActive() && !TriggerAction.IsActive() &&
            !HasPreciseRouteInput() && CurrentItem==INDEX_NONE && !Graph.GetNodes().IsEmpty())
        {
            NextControlTime=Time+2.f+Entity*.01f;
            TArray<FQuakeBotControlGoals::FGoal> Controls;
            if (!ControlGoals.Find(*Server,*Trace,Entity,Origin,CurrentAngles,Profile.FieldOfView,
                bHasLongTermGoal ? &LongTermGoal : nullptr,Time,Controls,Error)) return false;
            if (!Controls.IsEmpty())
            {
                FVector PreviousGoal; const bool Restore=bHasRoute && Navigator.GetDebugGoal(PreviousGoal);
                bool Started=false;
                Navigator.BeginPlanningBatch(); ON_SCOPE_EXIT { Navigator.EndPlanningBatch(); };
                int32 BestControl=INDEX_NONE; double BestValue=0;
                for (int32 I=0; I<FMath::Min(3,Controls.Num()); ++I)
                {
                    const auto& Control=Controls[I]; bool Found=false;
                    FQuakeBotNavigator Probe=Navigator;
                    if (Control.bTrigger)
                    {
                        FQuakeBotTriggerAction Trial;
                        if (!Trial.Plan(*Server,*Trace,Probe,Graph,Fit,Entity,Origin,Control.Destination,Time,Found,Error,Control.Source)) return false;
                    }
                    else
                    {
                        FQuakeBotButtons Trial;
                        if (!Trial.PlanControl(*Server,*Trace,Probe,Control.Source,Control.Device,Entity,Origin,Time,Found,Error)) return false;
                    }
                    if (!Found)
                    {
                        if (!ControlGoals.RecordOutcome(*Server,Control,FQuakeBotControlGoals::EOutcome::PlanRefused,Time,Error)) return false;
                        continue;
                    }
                    double Seconds=0;
                    FString TimingReason;
                    if (!Probe.EstimateTravelSeconds(Origin,*Trace,Seconds,TimingReason)) continue;
                    const double Value=Control.Benefit/(1.0+Seconds+Control.ActionSeconds);
                    if (Value>BestValue) { BestValue=Value; BestControl=I; }
                }
                if (Controls.IsValidIndex(BestControl))
                {
                    const auto& Control=Controls[BestControl]; bool Found=false;
                    if (Control.bTrigger)
                    {
                        if (!TriggerAction.Plan(*Server,*Trace,Navigator,Graph,Fit,Entity,Origin,Control.Destination,Time,Found,Error,Control.Source)) return false;
                    }
                    else if (!Buttons.PlanControl(*Server,*Trace,Navigator,Control.Source,Control.Device,Entity,Origin,Time,Found,Error)) return false;
                    if (Found)
                    {
                        if (!ControlGoals.RecordOutcome(*Server,Control,FQuakeBotControlGoals::EOutcome::Started,Time,Error)) return false;
                        ActiveControlGoal=Control; bActiveControlTrigger=Control.bTrigger;
                        if (Restore) RememberMechanismDestination(PreviousGoal-FVector(0,0,24),CurrentItem,CurrentItemGeneration,Time);
                        Started=true; { bHasRoute=false; RouteDropLine=__LINE__; } CurrentItem=INDEX_NONE; WanderHeading=FVector::ZeroVector;
                        ControlPurpose=FQuakeBotControlGoals::Describe(Control.Purpose);
                        if (Control.Purpose==FQuakeBotControlGoals::EPurpose::Lift && ControlPlatforms)
                            for (int32 Link=0; Link<Graph.GetLinks().Num(); ++Link)
                            {
                                int32 Device=0; FBox Deck;
                                if (ControlPlatforms->GetPlatform(Link,Device,Deck) && Device==Control.Device)
                                { PendingControlRide=Link; ControlRideDeadline=-1.f; bControlWasTrigger=Control.bTrigger; break; }
                            }
                    }
                }
                if (!Started && Restore)
                {
                    FString Ignored; bHasRoute=Navigator.SetGoalNear(Origin,PreviousGoal-FVector(0,0,24),*Trace,Ignored);
                    if (bHasRoute) { GoalSource=TEXT("resume-previous"); }
                    if (!bHasRoute) NextPlanTime=Time;
                }
            }
        }
        if (AirWater>0.f && !Buttons.IsActive() && !TriggerAction.IsActive() && bHasRoute && !bPlatformGrace && Server->GetTime()-ProgressTime>=2.f)
        {
            const double Progress=AirWater>0.f ? FVector::DistSquared(Origin,ProgressOrigin) : FVector::DistSquared2D(Origin,ProgressOrigin);
            if (Progress<16.0*16.0)
            {
                Navigator.AbandonStuckRoute(Time); ++StuckRoutes;
                { bHasRoute=false; RouteDropLine=__LINE__; }
                bCampRoute=false;
                if (!QueueBlockingDoor()) return false;
                if (!PendingDoor && CurrentItem!=INDEX_NONE) AvoidedItems.Mark(CurrentItem,CurrentItemGeneration,Time);
                CurrentItem=INDEX_NONE;
                if (!bPursuitRoute && !bNearbyGoal) bHasLongTermGoal=false;
            }
            ProgressOrigin=Origin; ProgressTime=Server->GetTime();
        }
        if (!Buttons.IsActive() && !TriggerAction.IsActive() && bAllowPlanning && PendingDoor)
        {
            bool bFound=false;
            if (Host.IsAlive(PendingDoor) && Host.GetEntityGeneration(PendingDoor)==PendingDoorGeneration &&
                !PlanRequiredMechanism(*Server,*Trace,Origin,PendingDoor,Time,bFound,Error)) return false;
            PendingDoor=0; NextButtonTime=Time+10.f;
            if (bFound && PendingItem!=INDEX_NONE && Host.IsAlive(PendingItem) &&
                Host.GetEntityGeneration(PendingItem)==PendingItemGeneration)
            {
                FVector ItemGoal;
                if (!Vector(PendingItem,OriginField,ItemGoal)) return false;
                RememberMechanismDestination(ItemGoal,PendingItem,PendingItemGeneration,Time);
            }
            if (!bFound && PendingItem!=INDEX_NONE) { AvoidedItems.Mark(PendingItem,PendingItemGeneration,Time); PendingItem=INDEX_NONE; }
        }
        if (bNearbyGoal && !bHasRoute) EndNearbyGoal(true);
        // A nearby pickup borrows the route; it never becomes the main goal.
        // Quote both legs before changing movement so a rejected detour has
        // no effect on the current route or its traversal progress.
        if ((!bConfined || Health<=40.f) && bAllowPlanning && !bNearbyGoal && bHasRoute && bHasLongTermGoal && Time<LongTermUntil &&
            Time>=NextNearbyTime && Time>=SoundFocusUntil && !bCampRoute && !bCamping && !bPursuitRoute &&
            PendingControlRide==INDEX_NONE && !Buttons.IsActive() && !TriggerAction.IsActive() &&
            !bAirborne && AirWater==0.f && !bMovementLocked && !HasPreciseRouteInput())
        {
            NextNearbyTime=Time+.75f;
            TArray<FQuakeBotPickups::FCandidate> Nearby;
            if (!FQuakeBotPickups::Gather(*Server,*Trace,Entity,Origin,View,CurrentAngles,Profile.FieldOfView,Time,
                AvoidedItems,Tour,Nearby,Error,Health<=40.f ? 768.0 : 384.0,nullptr,&ItemMemory,GetAggression(),Style.Habits.TimingScale)) return false;
            Nearby.RemoveAll([&](const auto& Candidate) { return Candidate.Entity==LongTermItem || Candidate.bPredicted; });
            if (!Nearby.IsEmpty())
            {
                TArray<FQuakeBotNavigator::FGoalQuote,TInlineAllocator<7>> Quotes;
                auto Quote=[&](const FVector& From,const FVector& Target,bool bPickup,bool bOrdinary) {
                    FQuakeBotNavigator::FGoalQuote Request; Request.Origin=From; Request.Target=Target;
                    Request.bPickupApproach=bPickup; Request.bOrdinaryOnly=bOrdinary; Quotes.Add(MoveTemp(Request));
                };
                Quote(Origin,LongTermGoal,LongTermItem!=INDEX_NONE,false);
                for (const auto& Candidate : TConstArrayView<FQuakeBotPickups::FCandidate>(Nearby).Left(3))
                {
                    Quote(Origin,Candidate.Position,true,true);
                    Quote(Candidate.Position+FVector(0,0,24),LongTermGoal,LongTermItem!=INDEX_NONE,true);
                }
                Navigator.QuoteGoalsNear(Quotes,*Trace);
                FString Ignored;
                if (Quotes[0].bFound || Health<=40.f)
                {
                    int32 BestPickup=INDEX_NONE; double BestScore=0;
                    FQuakeCDefinition Solid; if (!Program.FindField(TEXT("solid"),Solid)) return false;
                    for (int32 I=0; I<FMath::Min(3,Nearby.Num()); ++I)
                    {
                        const auto& Candidate=Nearby[I]; float SolidValue=0;
                        if (!Number(Candidate.Entity,Solid,SolidValue)) return false;
                        if (SolidValue!=1.f) continue;
                        bool bUrgentHealth=false;
                        if (Health<=40.f)
                        {
                            FQuakeCDefinition ClassField; uint32 ClassWord=0;
                            if (!Program.FindField(TEXT("classname"),ClassField) ||
                                !Host.ReadEntityField(Candidate.Entity,ClassField.Offset,1,&ClassWord,Error)) return false;
                            bUrgentHealth=ClassWord<=MAX_int32 && Server->GetRuntime().GetString(int32(ClassWord))==TEXT("item_health");
                        }
                        const auto& Outbound=Quotes[1+I*2]; const auto& Return=Quotes[2+I*2];
                        if (!Outbound.bFound || Outbound.Cost>(bUrgentHealth ? 1024.0 : 512.0)) continue;
                        if (!bUrgentHealth && (!Return.bFound || !Quotes[0].bFound)) continue;
                        const double Extra=bUrgentHealth ? 0.0 : FMath::Max(0.0,Outbound.Cost+Return.Cost-Quotes[0].Cost);
                        if (!bUrgentHealth && Extra>192.0) continue;
                        const double Score=FQuakeBotGoals::Score(Candidate.Weight,Outbound.Cost+Extra*2.0+
                            Tour.Surcharge(Origin,Candidate.Position,Time));
                        if (Score>=FQuakeBotGoals::MinimumScore() && Score>BestScore)
                        { BestScore=Score; BestPickup=I; }
                    }
                    if (Nearby.IsValidIndex(BestPickup))
                    {
                        const auto& Candidate=Nearby[BestPickup];
                        // The same unchanged-world quote just succeeded. Only
                        // install its winner; all trials used copied navigators.
                        if (Navigator.SetGoalNear(Origin,Candidate.Position,*Trace,Ignored,true))
                        {
                            GoalSource=TEXT("nearby-pickup");
                            bNearbyGoal=true; NearbyItem=Candidate.Entity; NearbyItemGeneration=Candidate.Generation;
                            NearbyUntil=Time+6.f; CurrentItem=NearbyItem; CurrentItemGeneration=NearbyItemGeneration; bCurrentItemTimed=false;
                            ProgressOrigin=GroundProgressOrigin=Origin; ProgressTime=Time; GroundProgressSince=Time;
                            WanderHeading=FVector::ZeroVector;
                            LastPlanError=FString::Printf(TEXT("nearby pickup %d; main goal retained"),NearbyItem);
                            UE_LOG(LogTemp,Verbose,TEXT("Bot %d sets out for %s"),Entity,BotSV_ItemName(NearbyItem));
                        }
                    }
                }
            }
        }
        if (MechanismDestination && !MechanismDestination->bWaitingAction && bAllowPlanning && !bHasRoute &&
            PendingControlRide==INDEX_NONE && !bCamping && !Buttons.IsActive() && !TriggerAction.IsActive() &&
            !bAirborne && AirWater==0.f && !bMovementLocked)
            if (!ResumeMechanismDestination(*Server,*Trace,Origin,Time,Error)) return false;
        // A narrow shelf can have no walking link out. Before repeating a
        // short route, probe a drop into a different part of the level.
        // Recheck it at every grounded step and leave the ledge guard on.
        // A second failed plan from the same patch of ground is also
        // evidence of a disconnected shelf, even before a full loop.
        const bool RepeatedMiss=!bHasRoute && Time<WanderUntil && Time>=LastMiss &&
            FVector::DistSquared(Origin,MissOrigin)<128.*128.;
        if ((bConfined || RepeatedMiss) && bAllowPlanning && Time>=NextEscape && Time>=NextShelfProbe && Health>40.f && !bAirborne &&
            AirWater==0.f && !bMovementLocked && !bCamping && !bCampRoute && !bPursuitRoute &&
            !bNearbyGoal && !MechanismDestination && PendingControlRide==INDEX_NONE && !PendingDoor &&
            !Buttons.IsActive() && !TriggerAction.IsActive() && !RocketJump.IsActive() &&
            AwaitedItem==INDEX_NONE && !HasPreciseRouteInput())
        {
            FVector Goal;
            if (!bHasRoute || (Navigator.GetDebugGoal(Goal) &&
                FVector::DistSquared2D(Goal,ConfinedCenter)<FMath::Square(ConfinedRadius+128.)))
            {
                NextShelfProbe=Time+.25f;
                // A gate may cut off the only exit before there is even a
                // graph link through it. Ask the ordinary button planner
                // about the first gate blocking a horizontal hull sweep.
                if (Time>=NextButtonTime)
                {
                    FQuakeCDefinition Class;
                    if (!Program.FindField(TEXT("classname"),Class)) return false;
                    const auto [Mins,Maxs]=Trace->StandingHull();
                    for (int32 Pick=0; Pick<8; ++Pick)
                    {
                        const double Angle=PI*.25*Pick;
                        const FVector Direction(FMath::Cos(Angle),FMath::Sin(Angle),0);
                        FQuakeCTraceResult Hit;
                        if (!Trace->TraceEntityHull(Origin,Origin+Direction*384.,Mins,Maxs,1,Entity,Hit,Error)) return false;
                        if (Hit.bStartSolid || Hit.bAllSolid || Hit.Fraction>=1.f || Hit.HitEntity<=Server->GetMaxClients()) continue;
                        uint32 Name=0;
                        if (!Host.ReadEntityField(Hit.HitEntity,Class.Offset,1,&Name,Error)) return false;
                        if (Name>MAX_int32 || !QuakeBotDevices::IsDoor(Server->GetRuntime().GetString(int32(Name)))) continue;
                        NextButtonTime=Time+2.f;
                        bool Found=false;
                        if (!PlanRequiredMechanism(*Server,*Trace,Origin,Hit.HitEntity,Time,Found,Error)) return false;
                        if (!Found) break;
                        bHasRoute=bHasLongTermGoal=false; RouteDropLine=__LINE__; CurrentItem=INDEX_NONE;
                        GoalSource=TEXT("gate-exit");
                        break;
                    }
                }
                // Interrupt local exploration only if a verified way out
                // exists. A failed probe must leave the working route intact.
                if (!Buttons.IsActive() && bHasRoute && CurrentItem==INDEX_NONE)
                {
                    FQuakeBotNavigator Probe=Navigator;
                    FString Ignored;
                    if (Probe.SetRandomGoal(Origin,*Trace,Random,Ignored,nullptr,&ConfinedCenter,ConfinedRadius+128.,true) && !Probe.GetPath().Nodes.IsEmpty())
                    {
                        bHasRoute=Navigator.SetGoal(Origin,Probe.GetPath().Nodes.Last(),*Trace,Ignored);
                        bHasLongTermGoal=false; ProgressOrigin=GroundProgressOrigin=Origin;
                        ProgressTime=Time; GroundProgressSince=-1.f;
                        if (bHasRoute) { NextEscape=Time+2.f; GoalSource=TEXT("leave-loop"); }
                        else NextPlanTime=Time;
                    }
                }
                FQuakeBotCombatMovement::FProbeBatch Batch;
                for (int32 Pick=0; Time>=NextEscape && !Buttons.IsActive() && Pick<8; ++Pick)
                {
                    const double Angle=PI*.25*(Pick+Entity);
                    const FVector Direction(FMath::Cos(Angle),FMath::Sin(Angle),0);
                    FVector Landing; bool bClear=false;
                    if (!FQuakeBotCombatMovement::CanDrop(*Server,*Trace,Entity,Origin,Direction,192.f,bClear,Error,&Batch,&Landing)) return false;
                    if (!bClear || Landing.Z>Origin.Z-32.) continue;
                    WanderHeading=Direction; WanderWay=3;
                    bHasRoute=bHasLongTermGoal=false; RouteDropLine=__LINE__; CurrentItem=INDEX_NONE;
                    // Allow a run-up from the full probe distance before replanning.
                    NextPlanTime=Time+.9f; NextEscape=Time+2.f;
                    GoalSource=TEXT("shelf-exit");
                    break;
                }
            }
        }
        if (PendingControlRide==INDEX_NONE && !MechanismDestination && !bCamping && AwaitedItem==INDEX_NONE && !Buttons.IsActive() && !TriggerAction.IsActive() && bAllowPlanning && !bHasRoute && Server->GetTime()>=NextPlanTime && !(AirWater>0.f && Time<SwimRefusedUntil) && !Graph.GetNodes().IsEmpty())
        {
            Navigator.BeginPlanningBatch(); ON_SCOPE_EXIT { Navigator.EndPlanningBatch(); };
            NextPlanTime=Server->GetTime()+1.f;
            CurrentItem=INDEX_NONE;
            bPursuitRoute=false;
#if WITH_DEV_AUTOMATION_TESTS
            bLastPlanPursuit=false;
#endif
            FString Ignored;
            FVector Onward; const FVector* Heading=Tour.GetHeading(Time,Onward) ? &Onward : nullptr;
            // A fight interrupts the route, not the errand. Pick the committed
            // goal back up instead of choosing a fresh one, so the bot crosses
            // the level with a purpose rather than restarting after every
            // skirmish. A collected or stale goal falls through to a rescore.
            if (Time>=LongTermUntil) bHasLongTermGoal=false;
            // A reachable local item can keep beating exploration forever.
            // Seek an exit before repeating the same errand. Keep urgent
            // healing, active interactions and combat in control.
            if (bConfined && Health>40.f && Time>=NextEscape && !bAirborne && AirWater==0.f &&
                !bMovementLocked && !bCampRoute && !RocketJump.IsActive() && !PendingDoor)
            {
                NextEscape=Time+2.f;
                const double Radius=ConfinedRadius+128.;
                if (bHasLongTermGoal && FVector::DistSquared2D(LongTermGoal,ConfinedCenter)<Radius*Radius)
                    bHasLongTermGoal=false;
                if (!bHasLongTermGoal)
                {
                    if (const FTraffic* Exit=RecordedExit(TacticalMap,Origin,ConfinedCenter,ConfinedRadius,LastExit))
                    {
                        bHasRoute=Navigator.SetGoalNear(Origin,Exit->End-FVector(0,0,24),*Trace,Ignored);
                        if (bHasRoute) GoalSource=TEXT("recorded-exit");
                    }
                    if (!bHasRoute)
                    {
                        bHasRoute=Navigator.SetRandomGoal(Origin,*Trace,Random,Ignored,nullptr,&ConfinedCenter,Radius,true);
                        if (bHasRoute) GoalSource=TEXT("leave-loop");
                    }
                }
            }
            if (!bHasRoute && bHasLongTermGoal && Time<LongTermUntil)
            {
                bool bStillThere=true;
                if (LongTermItem!=INDEX_NONE)
                {
                    float AvailableAt=0.f;
                    if (!FQuakeBotPickups::Believe(*Server,*Trace,Entity,Origin+View,CurrentAngles,Profile.FieldOfView,Time,
                        LongTermItem,LongTermItemGeneration,&ItemMemory,bStillThere,Error)) return false;
                    bStillThere=bStillThere || ItemMemory.GetExpectedAvailability(LongTermItem,LongTermItemGeneration,Time,AvailableAt);
                }
                if (!bStillThere) bHasLongTermGoal=false;
                // A nearby detour may leave a short final leg. Being in the
                // same room, or above/below the goal, is not arrival.
                else if (FVector::DistSquared2D(Origin,LongTermGoal)<=20.0*20.0 &&
                    FMath::Abs(Origin.Z-(LongTermGoal.Z+24.0))<=32.0)
                    bHasLongTermGoal=false;
                else if (Navigator.SetGoalNear(Origin,LongTermGoal,*Trace,Ignored,LongTermItem!=INDEX_NONE))
                {
                    bHasRoute=true; GoalSource=TEXT("committed-goal");
                    CurrentItem=LongTermItem; CurrentItemGeneration=LongTermItemGeneration;
                    float Due=0.f;
                    bCurrentItemTimed=ItemMemory.GetExpectedAvailability(CurrentItem,CurrentItemGeneration,Time,Due) && Due>Time;
                }
            }
            const auto Pursue=[&]() {
                if (TacticalDecision.bRetreat || (!TacticalDecision.bChase && Time>=SoundFocusUntil)) return;
                const float Memory=FQuakeBotStyle::Blend(Profile.Memory,FMath::Max(Profile.Memory,8.f),Style.Pursuit());
                if (Time<LastSeenTime || Time-LastSeenTime>Memory) return;
                PendingPursuitEnemy=INDEX_NONE;
                // An opponent does not wait where it was last seen. Aim past
                // that spot along the way it was moving, so the chase becomes
                // a real leg across the level instead of a few steps to a
                // place the enemy has already left. Without observed motion
                // the recorded spot is all the evidence there is.
                FVector Target=LastSeenOrigin; bool Learned=false;
                const double Age=Time-LastSeenTime;
                if (ObservedEnemy!=INDEX_NONE && ObservedEnemyTime>=LastSeenTime-.25f && Age<=Memory)
                {
                    const FVector Drift=FVector(ObservedEnemyVelocity.X,ObservedEnemyVelocity.Y,0);
                    // Cap the guess: a long extrapolation is fiction, and the
                    // nearest cleared node to it is checked for a route anyway.
                    const bool bForeseen=SkillValue>=2.f && LastSeenTime!=LastHeardTime && Age<=4. && FQuakeBotTrial::FightsByEstimate(Entity) &&
                        Host.GetEntityGeneration(ObservedEnemy)==ObservedEnemyGeneration && Foresee(LastSeenOrigin,Drift,Target);
                    if (bForeseen) ++Forecasts;
                    const FTraffic* Leg=!bForeseen && Drift.Size2D()>140 && Age<=2. && LastSeenTime!=LastHeardTime ?
                        Traffic(TacticalMap,LastSeenOrigin,Drift) : nullptr;
                    Learned=!bForeseen && SkillValue>=2.f && LastSeenTime!=LastHeardTime && Opponents.IsValidIndex(ObservedEnemy) &&
                        Host.GetEntityGeneration(ObservedEnemy)==ObservedEnemyGeneration &&
                        Opponents[ObservedEnemy].Intercept(LastSeenOrigin,Drift,Time,Target);
                    if (!Learned && Leg) Target=Leg->End;
                    else if (!Learned && !bForeseen && !Drift.IsNearlyZero())
                        Target+=Drift.GetSafeNormal()*FMath::Min(Drift.Size2D()*FMath::Max(Age,1.0),1024.0);
                }
                int32 Goal=INDEX_NONE; double Nearest=TNumericLimits<double>::Max();
                for (int32 I=0; I<Graph.GetNodes().Num(); ++I)
                {
                    if (!Fit.NodeClear.IsValidIndex(I) || !Fit.NodeClear[I]) continue;
                    const double Distance=FVector::DistSquared(Graph.GetNodes()[I].Origin+FVector(0,0,24),Target);
                    if (Distance<Nearest) { Nearest=Distance; Goal=I; }
                }
                if (Goal!=INDEX_NONE) bHasRoute=Navigator.SetGoal(Origin,Goal,*Trace,Ignored);
                if (Learned && bHasRoute) ++LearnedIntercepts;
                // A guessed spot can be unreachable. The recorded sighting is
                // real ground, so fall back to it rather than giving up.
                if (!bHasRoute && !Target.Equals(LastSeenOrigin,1.0))
                {
                    Goal=INDEX_NONE; Nearest=TNumericLimits<double>::Max();
                    for (int32 I=0; I<Graph.GetNodes().Num(); ++I)
                    {
                        if (!Fit.NodeClear.IsValidIndex(I) || !Fit.NodeClear[I]) continue;
                        const double Distance=FVector::DistSquared(Graph.GetNodes()[I].Origin+FVector(0,0,24),LastSeenOrigin);
                        if (Distance<Nearest) { Nearest=Distance; Goal=I; }
                    }
                    if (Goal!=INDEX_NONE) bHasRoute=Navigator.SetGoal(Origin,Goal,*Trace,Ignored);
                }
                bPursuitRoute=bHasRoute;
                if (bPursuitRoute) { CurrentItem=INDEX_NONE; GoalSource=TEXT("pursue-sighting"); }
#if WITH_DEV_AUTOMATION_TESTS
                bLastPlanPursuit=bHasRoute;
#endif
            };
            if (!bHasRoute && (!Style.HoldsVantage() || Time<SoundFocusUntil)) Pursue();
            if (!bHasRoute && Style.Camps() && Health>=60.f && AirWater==0.f && Time>=NextCampAttempt)
            {
                NextCampAttempt=Time+8.f+(Entity%5);
                FQuakeCDefinition Shells,Nails,Rockets,Cells; float A=0,B=0,C=0,D=0;
                const bool bHasAmmoFields=Program.FindField(TEXT("ammo_shells"),Shells) && Program.FindField(TEXT("ammo_nails"),Nails) &&
                    Program.FindField(TEXT("ammo_rockets"),Rockets) && Program.FindField(TEXT("ammo_cells"),Cells);
                if (bHasAmmoFields && (!Number(Entity,Shells,A) || !Number(Entity,Nails,B) || !Number(Entity,Rockets,C) || !Number(Entity,Cells,D))) return false;
                // Do not camp with no ammunition; the bot should seek supplies.
                if (bHasAmmoFields && A+B+C+D>0.f)
                {
#if WITH_DEV_AUTOMATION_TESTS
                    ++CampAttempts;
#endif
                    FVector Prediction; const FVector* Evidence=nullptr;
                    if (Time>=LastSeenTime && Time-LastSeenTime<=8.f)
                    {
                        const FVector Velocity=(ObservedEnemy!=INDEX_NONE && ObservedEnemyTime>=LastSeenTime-.25f) ? ObservedEnemyVelocity : FVector::ZeroVector;
                        if (!FQuakeBotCamp::Predict(*Trace,LastSeenOrigin,Velocity,Time-LastSeenTime,Prediction,Error)) return false;
                        Evidence=&Prediction;
                    }
                    else if (const FTraffic* Leg=Traffic(TacticalMap,Origin,FVector::ZeroVector))
                        Evidence=&Leg->End;
                    FQuakeBotCamp::FResult Camp;
#if WITH_DEV_AUTOMATION_TESTS
                    const double CampBegin=FPlatformTime::Seconds();
#endif
                    if (!FQuakeBotCamp::Plan(*Server,*Trace,Graph,Fit,Navigator,Entity,Origin,Evidence,Camp,Error,
                        FQuakeBotStyle::Blend(128.f,256.f,Style.CampBias()))) return false;
#if WITH_DEV_AUTOMATION_TESTS
                    CampPlanMaxMs=FMath::Max(CampPlanMaxMs,(FPlatformTime::Seconds()-CampBegin)*1000.0);
#endif
                    if (Camp.bFound)
                    {
                        bHasRoute=true; bCampRoute=true; GoalSource=TEXT("camp-vantage");
                        CampTarget=Graph.GetNodes()[Camp.Node].Origin+FVector(0,0,24);
                        CampWatch=Camp.WatchPoint; CampHealth=Health; NextCampCheck=Time+.5f; NextCampAttempt=Time+24.f+(Entity%7);
#if WITH_DEV_AUTOMATION_TESTS
                        ++CampRoutesStarted;
#endif
                    }
                }
            }
            // If a camper cannot find a suitable vantage, its old sight or sound can still
            // lead it somewhere useful instead of leaving it idle.
            if (!bHasRoute && Style.HoldsVantage()) Pursue();
            using FCandidate=FQuakeBotPickups::FCandidate;
            TArray<FCandidate> SparePickups,Candidates;
            FQuakeBotGoals::FInventory Inventory;
            // Quake III's players run a round of the big items.
            const bool bRounds=bControls && Arms.Has.game==3;
            // Quake II's hold the room till one's back, once they're fit to.
            const bool bHolds=bControls && Arms.Has.game==2 && !bConfined && !TacticalDecision.bRetreat && Health>=75.f &&
                TacticalDecision.Confidence>=50.f;
            if (!bHasRoute)
            {
                if (!FQuakeBotPickups::Gather(*Server,*Trace,Entity,Origin,View,CurrentAngles,Profile.FieldOfView,Time,
                    AvoidedItems,Tour,Candidates,Error,TNumericLimits<double>::Max(),&Inventory,&ItemMemory,GetAggression(),Style.Habits.TimingScale,
                    bRounds ? 30.f : bHolds ? FQuakeBotPost::Longest : FQuakeBotPickups::Soon)) return false;
                // Break close choices in favor of a major pickup on a
                // recorded run. Only score items already known to this bot.
                if (const FTraffic* Leg=Traffic(TacticalMap,Origin,FVector::ZeroVector))
                    for (FCandidate& Item : Candidates)
                        if (Item.bMajor && FVector::DistSquared(Item.Position,Leg->End)<192.*192.)
                            Item.Weight*=1.12;
                // Compete for a timed pickup when a rival has demonstrated
                // a return cycle. Keep urgent recovery and route costs intact.
                if (SkillValue>=2.f && !bConfined && !TacticalDecision.bRetreat && Health>=65.f)
                {
                    bool Changed=false;
                    for (FCandidate& Item : Candidates)
                    {
                        if (!Item.bMajor || (Item.bPredicted && Item.AvailableAt>Time+8.f)) continue;
                        FVector Watch=FVector::ZeroVector;
                        const float Bonus=Contest(Item.Entity,Item.Generation,Item.Position+FVector(0,0,24),Watch);
                        if (Bonus<=0.f) continue;
                        Item.Weight*=1.+Bonus;
                        Item.Score*=1.+Bonus;
                        Item.bContestedRoute=true;
                        Item.bWorthwhile=Item.Score>=FQuakeBotGoals::MinimumScore();
                        Changed=true;
                    }
                    if (Changed) Candidates.Sort([](const FCandidate& A,const FCandidate& B) { return A.Score>B.Score; });
                }
                const double WaitPrice=bHolds ? .25*FQuakeBotStyle::Scale(Style.Patience,1.5f,.5f) : 1.0;
                if (bHolds)
                {
                    Candidates.RemoveAll([&](const FCandidate& Item) { return Item.bPredicted && !Item.bMajor && Item.AvailableAt>Time+FQuakeBotPickups::Soon; });
                    for (FCandidate& Item : Candidates)
                    {
                        if (!Item.bPredicted || !Item.bMajor) continue;
                        // What they hold is kept from everyone else, whether or not they need it.
                        botitem_t What{};
                        if (BotSV_ItemFor(Item.Entity,Entity,&What) &&
                            (What.kind==BOTITEM_ARMOR || What.kind==BOTITEM_HEALTH || What.kind==BOTITEM_POWERUP || What.kind==BOTITEM_HELD))
                            Item.Weight+=50.;
                        // As RankRoutes will have it, which only looks at the likeliest
                        const double Way=FVector::Dist(Origin,Item.Position+FVector(0,0,24));
                        Item.Score=FQuakeBotGoals::Score(Item.Weight,Way+WaitPrice*FMath::Max(0.0,double(Item.AvailableAt-Time)*320.0-Way));
                        Item.bWorthwhile=Item.Score>=FQuakeBotGoals::MinimumScore();
                    }
                    Candidates.Sort([](const FCandidate& A,const FCandidate& B) { return A.Score>B.Score; });
                }
                TArray<FCandidate> Stops;
                if (bRounds)
                {
                    for (const FCandidate& Item : Candidates) if (Item.bMajor && Stops.Num()<8) Stops.Add(Item);
                    Candidates.RemoveAll([&](const FCandidate& Item) { return Item.bPredicted && Item.AvailableAt>Time+FQuakeBotPickups::Soon; });
                }
                FQuakeBotPickups::RankRoutes(Navigator,*Trace,Origin,Tour,Time,Candidates,WaitPrice);
                if (bRounds && !bConfined && !TacticalDecision.bRetreat && Health>=50.f) ScoreRounds(*Trace,Stops,Candidates,Time);
            }
            // Players hunt along the armour, megahealth, powerups and weapons
            // they control: one of those with a route comes before a search.
            const bool bMajorDue=Candidates.ContainsByPredicate([](const FCandidate& Candidate) {
                return Candidate.bMajor && Candidate.bWorthwhile && Candidate.bVerifiedRoute;
            });
            if (!bHasRoute && !bMajorDue && Style.Pursues() && Health>=75.f && (++AggressivePlans%3)!=0)
            {
                // Search reachable, less-visited areas for a fight when stocked; periodically
                // seek pickups instead, and always do so when injured or short of ammunition.
                FQuakeCDefinition Shells,Nails,Rockets,Cells; float A=0,B=0,C=0,D=0;
                const bool bHasAmmo=Program.FindField(TEXT("ammo_shells"),Shells) && Program.FindField(TEXT("ammo_nails"),Nails) &&
                    Program.FindField(TEXT("ammo_rockets"),Rockets) && Program.FindField(TEXT("ammo_cells"),Cells);
                if (bHasAmmo && (!Number(Entity,Shells,A) || !Number(Entity,Nails,B) || !Number(Entity,Rockets,C) || !Number(Entity,Cells,D))) return false;
                if (bHasAmmo && A+B+C+D>=15.f)
                {
                    if (Time>=NextPatrol && !bConfined)
                    {
                        NextPatrol=Time+8.f;
                        if (const FTraffic* Leg=Traffic(TacticalMap,Origin,FVector::ZeroVector))
                        {
                            bHasRoute=Navigator.SetGoalNear(Origin,Leg->End-FVector(0,0,24),*Trace,Ignored);
                            if (bHasRoute) GoalSource=TEXT("patrol");
                        }
                    }
                    if (!bHasRoute)
                    {
                        bHasRoute=Navigator.SetRandomGoal(Origin,*Trace,Random,Ignored,Heading);
                        if (bHasRoute) GoalSource=TEXT("explore-armed");
                    }
                }
            }
            if (!bHasRoute)
            {
                for (const FCandidate& Candidate : Candidates)
                    if (!Candidate.bWorthwhile) SparePickups.Add(Candidate);
                // Reckoned frame by frame as the bot's own game moves it and its rocket
                const bool bCanTryRocket=SkillValue>=2.f && Time>=NextRocketJumpTime && AirWater==0.f &&
                    (Arms.IsQuakes() ? (Inventory.Items&32u)!=0 && Inventory.Rockets>=3.f :
                        Arms.CanFire(Arms.Launcher()) && Arms.Has.shots[Arms.Launcher()]>=3);
                bool bTriedRocket=false;
                // One failed top-ranked item must not suppress the other
                // candidates in this bounded planning batch.
                const bool bTryDoorActions=Time>=NextButtonTime;
                for (int32 I=0; I<FMath::Min(3,Candidates.Num()); ++I)
                {
                    const auto& Candidate=Candidates[I];
                    if (!Candidate.bWorthwhile) break;
                    bool bWalk=Navigator.SetGoalNear(Origin,Candidate.Position,*Trace,Ignored,true);
                    if (bTryDoorActions)
                    {
                        int32 Door=INDEX_NONE; bool bDoor=false;
                        if (bWalk)
                        {
                            if (!Navigator.FindDoorOnRoute(Origin,*Trace,Door,bDoor,Error)) return false;
                        }
                        else
                        {
                            // A closed gate can prevent ordinary route selection
                            // entirely. Discover its prerequisite without making
                            // the hypothetical passage walkable.
                            NextButtonTime=Time+10.f;
                            if (!Navigator.FindDoorAction(Origin,Candidate.Position,*Trace,Door,bDoor,Error)) return false;
                        }
                        if (bDoor)
                        {
                            bool bAction=false; NextButtonTime=Time+10.f;
                            if (!PlanRequiredMechanism(*Server,*Trace,Origin,Door,Time,bAction,Error)) return false;
                            if (bAction)
                            {
                                RememberMechanismDestination(Candidate.Position,Candidate.Entity,Candidate.Generation,Time);
#if WITH_DEV_AUTOMATION_TESTS
                                ++ProactiveDoorActions;
#endif
                                break;
                            }
                            // Button trials can replace the navigator's route.
                            // Restore the selected walk before using it.
                            bWalk=Navigator.SetGoalNear(Origin,Candidate.Position,*Trace,Ignored,true);
                        }
                    }
                    const double Direct=FVector::Distance(Origin,Candidate.Position+FVector(0,0,24));
                    // Ordinary routes win unless the blast avoids a substantial detour.
                    if (bCanTryRocket && Candidate.bRocketGoal && (!bWalk || Navigator.GetPath().Cost>(Direct*2.0+256.0)*Style.Habits.DetourScale))
                    {
                        bool bFound=false; bTriedRocket=true;
                        if (!RocketJump.Plan(*Server,*Trace,Entity,Origin,Candidate.Position,Time,bFound,Error)) return false;
                        if (bFound)
                        {
                            // A useful landing must also let the bot leave without
                            // paying for another rocket. This uses current navigation.
                            if (Navigator.SetGoalNear(RocketJump.GetLanding(),Origin-FVector(0,0,24),*Trace,Ignored))
                            {
                                CurrentItem=Candidate.Entity; CurrentItemGeneration=Candidate.Generation; bCurrentItemTimed=false;
                                { bHasRoute=false; RouteDropLine=__LINE__; } bPursuitRoute=false; SoundFocusUntil=-1.f;
#if WITH_DEV_AUTOMATION_TESTS
                                ++RocketJumpsStarted;
#endif
                                break;
                            }
                            RocketJump.Reset();
                            // The exit check replaced the navigator's previous route.
                            if (bWalk) bWalk=Navigator.SetGoalNear(Origin,Candidate.Position,*Trace,Ignored,true);
                        }
                    }
                    if (bWalk)
                    {
                        if (Candidate.bContestedRoute) ++ContestedPlans;
                        if (Candidate.RoundNext!=INDEX_NONE)
                        {
                            const FString First=BotSV_ItemName(Candidate.Entity);
                            UE_LOG(LogTemp,Verbose,TEXT("Bot %d goes round %s, then %s"),Entity,*First,BotSV_ItemName(Candidate.RoundNext));
                        }
                        bHasRoute=true; GoalSource=Candidate.bPredicted ? TEXT("item-timed") : TEXT("item-goal");
                        CurrentItem=Candidate.Entity; CurrentItemGeneration=Candidate.Generation; bCurrentItemTimed=Candidate.bPredicted; bCurrentItemHeld=Candidate.bPredicted && Candidate.bMajor && bHolds; break;
                    }
                }
                if (bTriedRocket) NextRocketJumpTime=Time+8.f;
                if (!RocketJump.IsActive() && !bHasRoute && !Buttons.IsActive() && !Candidates.IsEmpty() && Time>=NextTriggerAttemptTime)
                {
                    bool Found=false; NextTriggerAttemptTime=Time+10.f;
                    if (!TriggerAction.Plan(*Server,*Trace,Navigator,Graph,Fit,Entity,Origin,Candidates[0].Position,Time,Found,Error)) return false;
                    if (Found) RememberMechanismDestination(Candidates[0].Position,Candidates[0].Entity,Candidates[0].Generation,Time);
#if WITH_DEV_AUTOMATION_TESTS
                    if (Found) ++TriggerActionsStarted;
#endif
                }
                if (!RocketJump.IsActive() && !bHasRoute && !TriggerAction.IsActive() && !Buttons.IsActive() && !Candidates.IsEmpty() &&
                    Fit.bGenerated && Time>=NextPlatformTime)
                {
                    NextPlatformTime=Time+10.f;
                    for (int32 I=0; I<FMath::Min(3,Candidates.Num()) && !Buttons.IsActive(); ++I)
                    {
                        int32 Platform=INDEX_NONE; FVector Boarding; bool bCandidate=false;
                        if (!Navigator.FindPlatformAction(Origin,Candidates[I].Position,*Trace,Platform,Boarding,bCandidate,Error)) return false;
                        if (!bCandidate) continue;
                        bool bFound=false;
                        if (!PlanRequiredMechanism(*Server,*Trace,Origin,Platform,Time,bFound,Error,&Boarding)) return false;
                        if (bFound) RememberMechanismDestination(Candidates[I].Position,Candidates[I].Entity,Candidates[I].Generation,Time);
                    }
                }
                if (!RocketJump.IsActive() && !bHasRoute && !TriggerAction.IsActive() && !Buttons.IsActive() && AirWater>=2.f && Time>=NextButtonTime)
                {
                    bool Found=false; NextButtonTime=Time+10.f;
                    if (!Buttons.PlanNearbySubmerged(*Server,*Trace,Entity,Origin,Time,Found,Error)) return false;
                }
            }
            if (!RocketJump.IsActive() && !bHasRoute && !TriggerAction.IsActive() && !Buttons.IsActive())
            {
                bHasRoute=Navigator.SetRandomGoal(Origin,*Trace,Random,Ignored,Heading,
                    bConfined ? &ConfinedCenter : nullptr,ConfinedRadius+128.0);
                if (bHasRoute) { GoalSource=TEXT("explore"); }
            }
            if (bConfined && SharedKnowledge && Time>=NextObjectiveScout &&
                !Buttons.IsActive() && !TriggerAction.IsActive() && !RocketJump.IsActive())
            {
                FVector Planned;
                if (!bHasRoute || !Navigator.GetDebugGoal(Planned) ||
                    FVector::DistSquared2D(Planned,ConfinedCenter)<=FMath::Square(ConfinedRadius+128.0))
                {
                    int32 Frontier=INDEX_NONE; double Nearest=TNumericLimits<double>::Max();
                    for (int32 I=0; I<Graph.GetNodes().Num(); ++I)
                    {
                        const FVector Position=Graph.GetNodes()[I].Origin+FVector(0,0,24);
                        if (!Fit.NodeClear.IsValidIndex(I) || !Fit.NodeClear[I] ||
                            FVector::DistSquared2D(Position,ConfinedCenter)<=FMath::Square(ConfinedRadius+128.0)) continue;
                        const double Distance=FVector::DistSquared(Position,Origin);
                        if (Distance<Nearest) { Nearest=Distance; Frontier=I; }
                    }
                    if (Frontier!=INDEX_NONE)
                        SharedKnowledge->RequestGoalScout(Origin-FVector(0,0,24),Graph.GetNodes()[Frontier].Origin,Time);
                    NextObjectiveScout=Time+8.f;
                }
            }
            // With no tour available, a pickup not worth a detour is still
            // somewhere to go. Standing still and scanning is the worst option.
            if (!RocketJump.IsActive() && !bHasRoute && !TriggerAction.IsActive() && !Buttons.IsActive())
                for (const FCandidate& Candidate : TConstArrayView<FCandidate>(SparePickups).Left(3))
                    if (Navigator.SetGoalNear(Origin,Candidate.Position,*Trace,Ignored,true))
                    { bHasRoute=true; GoalSource=TEXT("spare-item"); CurrentItem=Candidate.Entity; CurrentItemGeneration=Candidate.Generation; bCurrentItemTimed=false; break; }
#if WITH_DEV_AUTOMATION_TESTS
            LastPlanError=bHasRoute ? (CurrentItem==INDEX_NONE ? TEXT("route found") : FString::Printf(TEXT("success item %d"),CurrentItem)) : Ignored;
            ++PlanCount; LastPlannedItem=CurrentItem;
#else
            if (FQuakeCvars::Get().GetFloat(TEXT("sv_botdebug")) != 0.f || FQuakeTrainingTrace::IsRecording())
                LastPlanError=bHasRoute ? (CurrentItem==INDEX_NONE ? TEXT("route found") : FString::Printf(TEXT("success item %d"),CurrentItem)) : Ignored;
#endif
            if (bHasRoute && !bCampRoute && !bPursuitRoute)
            {
                FVector Goal;
                if (Navigator.GetDebugGoal(Goal) && !Goal.ContainsNaN())
                {
                    // Debug goals are standing centers; SetGoalNear accepts
                    // floor points and adds the player hull height itself.
                    Goal-=FVector(0,0,24);
                    // Hold it long enough to cross a level, not so long that a
                    // goal the bot cannot reach owns the rest of its match.
                    if (!bHasLongTermGoal || LongTermItem!=CurrentItem || !Goal.Equals(LongTermGoal,32.0))
                        LongTermUntil=Time+20.f;
                    LongTermGoal=Goal; bHasLongTermGoal=true;
                    LongTermItem=CurrentItem; LongTermItemGeneration=CurrentItemGeneration;
                    if (LongTermItem!=INDEX_NONE) UE_LOG(LogTemp,Verbose,TEXT("Bot %d sets out for %s"),Entity,BotSV_ItemName(LongTermItem));
                }
            }
            if (!bHasRoute && !Buttons.IsActive() && !TriggerAction.IsActive() && !RocketJump.IsActive())
            {
                ++FailedPlans;
                if (AirWater>0.f) bSwimPlanFailed=true;
                // A planner retry from the same few steps is likely to
                // find the same disconnected graph. Try a different way
                // out and give the scout a chance to check a connection.
                if (AirWater==0.f && Time>=LastMiss && Time-LastMiss<1.5f &&
                    FVector::DistSquared(Origin,MissOrigin)<128.*128.)
                {
                    WanderHeading=FVector::ZeroVector;
                    if (SharedKnowledge) SharedKnowledge->RequestScout(Origin-FVector(0,0,24),Time);
                    // Repeated misses need enough walking time to leave
                    // the failed start before attempting the same plan.
                    WanderUntil=Time+.9f;
                }
                MissOrigin=Origin; LastMiss=Time;
            }
            if (bHasRoute) { ProgressOrigin=Origin; ProgressTime=Server->GetTime(); }
            if (RocketJump.IsActive()) LastPlanError=FString::Printf(TEXT("rocket jump to item %d"),CurrentItem);
        }
        if (RocketJump.IsActive()) return FollowRocketJump();
        if (bCamping || TriggerAction.IsActive() || Buttons.IsActive() || bHasRoute) bIdleScanning=false;
        if (bCamping)
        {
            const FVector Direction=CampWatch-(Origin+View);
            const double Yaw=FMath::RadiansToDegrees(FMath::Atan2(Direction.Y,Direction.X));
            Command.ViewAngles=FVector(0,FMath::UnwindDegrees(Yaw+12.0*FMath::Sin(Time*1.2)),0);
            if (!HoldPost(Command)) return false;
        }
        else if (TriggerAction.IsActive())
        {
            if (!TriggerAction.Advance(*Server,*Trace,Navigator,Origin,Time,Command,Error)) return false;
            if (!TriggerAction.IsActive())
            {
                NextPlanTime=Time;
#if WITH_DEV_AUTOMATION_TESTS
                if (TriggerAction.Succeeded()) ++TriggerActionsSucceeded;
#endif
            }
        }
        else if (Buttons.IsActive())
        {
            FQuakeCDefinition WaterField; float Water=0;
            if (!Program.FindField(TEXT("waterlevel"),WaterField) || !Number(Entity,WaterField,Water))
            { if (Error.IsEmpty()) Error=TEXT("Invalid bot water level"); return false; }
            if (!Buttons.Advance(*Server,Navigator,Origin,QuakeBotWater::LevelOf(Water),Time,Command,Error)) return false;
            if (!Buttons.IsActive())
            {
                if (!Buttons.Succeeded() && PendingItem!=INDEX_NONE) AvoidedItems.Mark(PendingItem,PendingItemGeneration,Time);
                if (Buttons.Succeeded()) NextPlanTime=Time;
                PendingItem=INDEX_NONE;
            }
        }
        else if (bHasRoute && bAirborne && StrafeJump.IsActive())
        {
            // Over the route, not on it: walked by its own checks it would
            // seem to have left the floor, and the way back a turn round.
            const FVector On=StrafeJump.GetAim()-Origin;
            Command.ViewAngles=FVector(0,FMath::RadiansToDegrees(FMath::Atan2(On.Y,On.X)),0);
            Command.ForwardMove=320.f; Command.SideMove=Command.UpMove=0.f;
        }
        else if (bHasRoute)
        {
            bool bArrived=false;
            if (StrafeJump.IsActive() && !Navigator.LandOnRoute(Origin,Error)) return false;
            if (!Navigator.Advance(Origin,Command,bArrived,Error)) return false;
            if (!bArrived && !Navigator.IsRouteBlocked())
            {
                FQuakeCDefinition WaterField; float Water=0;
                if (!Program.FindField(TEXT("waterlevel"),WaterField) || !Number(Entity,WaterField,Water))
                { if (Error.IsEmpty()) Error=TEXT("Invalid bot water level"); return false; }
                Navigator.SteerSwimming(Origin,QuakeBotWater::LevelOf(Water),Command);
            }
            if (bArrived || Navigator.IsRouteBlocked())
            {
#if WITH_DEV_AUTOMATION_TESTS
                LastRouteEnd=CurrentItem==INDEX_NONE ? (bArrived ? TEXT("arrived at route goal") : TEXT("route blocked")) :
                    FString::Printf(TEXT("%s item %d"),bArrived ? TEXT("arrived") : TEXT("blocked"),CurrentItem);
#else
                if (FQuakeCvars::Get().GetFloat(TEXT("sv_botdebug")) != 0.f || FQuakeTrainingTrace::IsRecording())
                    LastRouteEnd=CurrentItem==INDEX_NONE ? (bArrived ? TEXT("arrived at route goal") : TEXT("route blocked")) :
                        FString::Printf(TEXT("%s item %d"),bArrived ? TEXT("arrived") : TEXT("blocked"),CurrentItem);
#endif
                // Reaching an item's coordinates does not guarantee QuakeC
                // accepted its touch. Avoid immediately picking the same
                // still-visible item again when it cannot be collected.
                if (bCampRoute)
                {
                    bCampRoute=false;
                    if (bArrived)
                    {
                        bool bUseful=false;
                        if (!FQuakeBotCamp::StillUseful(*Server,*Trace,Entity,Origin,CampWatch,bUseful,Error)) return false;
                        if (bUseful)
                        {
                            bCamping=true; CampUntil=Time+FQuakeBotStyle::Blend(5.f,12.f,Style.CampBias())*Style.Habits.AmbushScale+(Entity%3); NextCampCheck=Time+.5f;
#if WITH_DEV_AUTOMATION_TESTS
                            ++CampVisits;
#endif
                        }
                    }
                }
                else if (!bArrived && !bNearbyGoal && !Navigator.IsRouteLost() && !QueueBlockingDoor()) return false;
                // Come to an item before it is back, the bot waits for it there.
                float AvailableAt=0.f; FQuakeBotPickups::FObservedItem Known;
                if (bArrived && CurrentItem!=INDEX_NONE && bCurrentItemTimed &&
                    ItemMemory.GetExpectedAvailability(CurrentItem,CurrentItemGeneration,Time,AvailableAt) && AvailableAt>Time && AvailableAt<=Time+(bCurrentItemHeld ? FQuakeBotPost::Longest : FQuakeBotPickups::Soon) &&
                    ItemMemory.GetObservedItem(CurrentItem,CurrentItemGeneration,Known))
                {
                    AwaitedItem=CurrentItem; AwaitedGeneration=CurrentItemGeneration; AwaitedAt=AvailableAt;
                    AwaitUntil=AvailableAt+3.f; AwaitSpot=Known.Position+FVector(0,0,24);
                    AwaitBack=-LastWishMove.GetSafeNormal2D();
                    if (AwaitBack.IsNearlyZero()) AwaitBack=(Origin-AwaitSpot).GetSafeNormal2D();
                    // Quake II's players hold the way in, if there's time to
                    // get there and back.
                    bPosted=false;
                    if (bCurrentItemHeld && Health>=50.f && AirWater==0.f && AvailableAt-Time>=4.f)
                    {
                        FVector Hint=FVector::ZeroVector; FQuakeBotPost::FResult Post;
                        Contest(AwaitedItem,AwaitedGeneration,AwaitSpot,Hint);
                        if (!FQuakeBotPost::Plan(Graph.GetNodes(),Graph.GetLinks(),Fit.NodeClear,Origin,Hint,(AvailableAt-Time-2.f)*110.0,
                            [&](const FVector& From,const FVector& To,bool& bSees) {
                                FQuakeCTraceResult Line;
                                if (!Trace->TraceLine(From,To,1,Entity,Line,Error)) return false;
                                bSees=!Line.bStartSolid && !Line.bAllSolid && Line.Fraction>=1.f;
                                return true;
                            },[&](const FVector& From,const FVector& To,bool& bWalks) {
                                bool bBack=false,bLiquid=false,bLiquidBack=false,bTrigger=false; bWalks=false;
                                if (!FQuakeBotWalkProbe::Simulate(*Trace,From,To,bWalks,Error,Entity,nullptr,&bLiquid)) return false;
                                if (!bWalks || bLiquid) { bWalks=false; return true; }
                                if (!FQuakeBotWalkProbe::Simulate(*Trace,To,From,bBack,Error,Entity,nullptr,&bLiquidBack) ||
                                    !FQuakeBotWalkProbe::HasNearbyTrigger(*Server,From,To,bTrigger,Error)) return false;
                                bWalks=bBack && !bLiquidBack && !bTrigger;
                                return true;
                            },Post)) return false;
                        if (Post.bFound)
                        {
                            bPosted=true; PostStand=Post.Stand; PostWatch=Post.Watch;
                            UE_LOG(LogTemp,Verbose,TEXT("Bot %d holds %d ways in for %s from %s, %.1f seconds"),Entity,Post.Entrances,
                                BotSV_ItemName(AwaitedItem),*PostStand.ToString(),AvailableAt-Time);
                        }
                    }
                }
                else if (!PendingDoor && CurrentItem!=INDEX_NONE && !Navigator.IsRouteLost() &&
                    !(bControls && bArrived && ItemMemory.GetExpectedAvailability(CurrentItem,CurrentItemGeneration,Time,AvailableAt)))
                    AvoidedItems.Mark(CurrentItem,CurrentItemGeneration,Time);
                // Thrown off its route, the bot plans again from where it is.
                if (Navigator.IsRouteLost()) NextPlanTime=FMath::Min(NextPlanTime,Time);
                // A route from the water refused before it took the bot
                // anywhere is no plan from there either. Plans found routes
                // out of dm3's pool at (1311 to 1415, 720, -344) that their
                // learned swims and first legs then refused, one after
                // another, and with a route found each time the swim-out
                // never started: bots stood waist-deep up to 6 seconds.
                // Swim out, or on, for a second before planning again.
                else if (!bArrived && AirWater>0.f && FVector::DistSquared(Origin,ProgressOrigin)<48.0*48.0)
                { bSwimPlanFailed=true; SwimRefusedUntil=Time+1.f; }
                // Once the last known position has been investigated, do not
                // repeatedly plan the same pursuit until the memory expires.
                if (bArrived && bPursuitRoute) LastSeenTime=-1000.f;
                // Only ground the bot actually stood on steers the next plan.
                if (bArrived) { Tour.Record(Origin,Time); ++GoalArrivals; }
                if (!bPursuitRoute && !bNearbyGoal) bHasLongTermGoal=false;
                EndNearbyGoal(!bArrived);
                bPursuitRoute=false;
                { bHasRoute=false; RouteDropLine=__LINE__; } CurrentItem=INDEX_NONE;
            }
        }
        else if (AwaitedItem!=INDEX_NONE)
        {
            // Waiting for an item, a player keeps moving near it and looks
            // about, and is on it as it comes back.
            bIdleScanning=true;
            Command.ViewAngles=FVector(0,CurrentAngles.Y,0);
            const double Pace=Time<AwaitedAt-1.5f ? 32.0*(1.0-FMath::Cos(Time*3.0)) : 0.0;
            // From its post in time to be on it as it's back
            const bool bOnPost=bPosted && Time<AwaitedAt-.4f-FVector::Dist2D(Origin,AwaitSpot)/260.0;
            if (bOnPost)
            {
                if (!HoldAt(Command,PostStand,320.0)) return false;
                const FVector To=PostWatch-(Origin+View);
                OrdinaryLookIntent=FVector(0,FMath::RadiansToDegrees(FMath::Atan2(To.Y,To.X)),0);
                bHasOrdinaryLookIntent=true; LookIntentSource=TEXT("hold-way-in");
            }
            else if (!HoldAt(Command,AwaitSpot+AwaitBack*Pace,bPosted ? 320.0 : 160.0)) return false;
            FVector Approach=FVector::ZeroVector;
            if (!bOnPost && SkillValue>=2.f && AwaitedAt-Time<3.f && Contest(AwaitedItem,AwaitedGeneration,AwaitSpot,Approach)>0.f &&
                !Approach.IsNearlyZero())
            {
                OrdinaryLookIntent=FVector(0,FMath::RadiansToDegrees(FMath::Atan2(Approach.Y,Approach.X)),0);
                bHasOrdinaryLookIntent=true; LookIntentSource=TEXT("watch-item-approach");
            }
        }
        else
        {
            // A player never stands in a deathmatch, and neither do Quake's own
            // bots: their AI network has no idle state, only a node for typing
            // chat. Standing still while the planner retries is what reads as
            // moving in chunks, so keep running and keep looking around.
            // Where it looks meanwhile is the gaze's, below.
            bIdleScanning=true;
            Command.ViewAngles=FVector(0,CurrentAngles.Y,0);
            // In the water, once a plan from it has found nothing, swim out
            // onto dry floor; until then the brake below settles the swimmer
            // for a plan from rest.
            if (!bRecoveryControls && !bMovementLocked && AirWater>0.f && bSwimPlanFailed)
            {
                if (!SwimOut.Steer(*Server,*Trace,Graph,Fit,Entity,Origin,AirWater,Time,nullptr,Command,bSwimmingOut,Error)) return false;
            }
            // Wading, where the swim-out isn't steering, wanders as on dry
            // floor; swimming, once a plan has found nothing and the swim-out
            // has nowhere, it swims along a clear way rather than braking
            // (20 seconds at a time in e2m6's channels).
            const bool bSwimWander=AirWater>=2.f && bSwimPlanFailed && !bSwimmingOut;
            const bool bCanWander=!bMovementLocked || (bOnlyTeleportHeld && AirWater==0.f);
            if (!bRecoveryControls && bCanWander && !bAirborne && (AirWater==0.f || (AirWater==1.f && !bSwimmingOut) || bSwimWander))
            {
                // Hold a heading until it stops being safe, rather than picking
                // a fresh one every frame and jittering on the spot.
                const double Yaw=FMath::DegreesToRadians(CurrentAngles.Y);
                const FVector ViewForward(FMath::Cos(Yaw),FMath::Sin(Yaw),0);
                FQuakeBotCombatMovement::FProbeBatch Batch;
                auto Usable=[&](const FVector& Direction,uint8 Way,bool& bSafe) {
                    // For a moment after a teleport the game will only let a
                    // player move forward or sideways, even out of a fight.
                    if (bOnlyTeleportHeld && FVector::DotProduct(Direction,ViewForward)<-1.e-6)
                    { bSafe=false; return true; }
                    if (bSwimWander)
                    {
                        bSafe=false;
                        // And for half as far, as the retreat's swimmer does.
                        return Way==1 || FQuakeBotCombatMovement::CanSwim(*Server,*Trace,Entity,Origin,Direction,Way==2 ? 48.f : 96.f,bSafe,Error,&Batch);
                    }
                    if (Way==3)
                    {
                        bSafe=false;
                        return AirWater>0.f || Time>=NextEscape ||
                            FQuakeBotCombatMovement::CanDrop(*Server,*Trace,Entity,Origin,Direction,192.f,bSafe,Error,&Batch);
                    }
                    return Way==1 ? FQuakeBotCombatMovement::CanWalkStairs(*Server,*Trace,Entity,Origin,Direction,96.f,bSafe,Error,&Batch,AirWater>0.f)
                        : FQuakeBotCombatMovement::CanWalk(*Server,*Trace,Entity,Origin,Direction,Way==2 ? 48.f : 96.f,bSafe,Error,&Batch,AirWater>0.f);
                };
                bool bSafe=false;
                if (!WanderHeading.IsNearlyZero())
                {
                    if (!Usable(WanderHeading,WanderWay,bSafe)) return false;
                    if (!bSafe) WanderHeading=FVector::ZeroVector;
                }
                if (WanderHeading.IsNearlyZero())
                {
                    // Fan out from the way the bot was already going, so it
                    // carries on where it can and turns only where it must.
                    FVector Facing=bOnlyTeleportHeld ? ViewForward : LastWishMove.GetSafeNormal2D();
                    if (Facing.IsNearlyZero()) Facing=ViewForward;
                    if (Time<WanderUntil && !bOnlyTeleportHeld && AirWater==0.f)
                    {
                        const FVector Outward=bConfined ? (Origin-ConfinedCenter).GetSafeNormal2D() : FVector::ZeroVector;
                        const double Side=(FailedPlans&1) ? 1. : -1.;
                        Facing=!Outward.IsNearlyZero() ? Outward : FVector(-Facing.Y*Side,Facing.X*Side,0);
                    }
                    // The flat ways first; where none is clear, up or down
                    // stairs; then the flat ways for half as far (as the
                    // retreat's, FQuakeBotRecovery).
                    static constexpr double Fan[]={0,30,-30,60,-60,95,-95,135,-135,180};
                    for (uint8 Way=0; Way<3 && WanderHeading.IsNearlyZero(); ++Way)
                        for (int32 Pick=0; WanderHeading.IsNearlyZero() && Pick<int32(UE_ARRAY_COUNT(Fan)); ++Pick)
                        {
                            const double Yaw=FMath::DegreesToRadians(Fan[Pick]);
                            const FVector Direction(Facing.X*FMath::Cos(Yaw)-Facing.Y*FMath::Sin(Yaw),
                                Facing.X*FMath::Sin(Yaw)+Facing.Y*FMath::Cos(Yaw),0);
                            if (!Usable(Direction,Way,bSafe)) return false;
                            if (bSafe) { WanderHeading=Direction; WanderWay=Way; }
                        }
                }
                if (!WanderHeading.IsNearlyZero())
                { FQuakeBotCombatMovement::ApplyWorldMove(WanderHeading*320.0,Command); bSwimWandering=bSwimWander; }
            }
            // Moving changes what the planner can reach, so retry sooner than
            // the ordinary once-a-second cadence instead of coasting blind.
            const float Retry=!WanderHeading.IsNearlyZero() && (WanderWay==3 || Time<WanderUntil) ? .9f : .25f;
            NextPlanTime=FMath::Min(NextPlanTime,Time+Retry);
        }
        if (bHasRoute || bCamping || Buttons.IsActive() || TriggerAction.IsActive()) WanderHeading=FVector::ZeroVector;
        if (bHasRoute || AirWater==0.f) { SwimOut.Reset(); bSwimPlanFailed=false; }

    }
    if (bRecoveryControls)
    {
        if (Enemy==INDEX_NONE)
        { Aim.LoseTarget(); Command=RecoveryMove; }
        else
        {
            // Keep the validated walk in world space while looking and firing
            // back at the opponent. Special traversals keep their own aim above.
            const double Angle=FMath::DegreesToRadians(RecoveryMove.ViewAngles.Y-Command.ViewAngles.Y);
            const double PitchScale=FMath::Cos(FMath::DegreesToRadians(Command.ViewAngles.X/3.0));
            Command.ForwardMove=static_cast<float>(FMath::Clamp(
                (RecoveryMove.ForwardMove*FMath::Cos(Angle)+RecoveryMove.SideMove*FMath::Sin(Angle))/FMath::Max(.5,PitchScale),-320.0,320.0));
            Command.SideMove=static_cast<float>(-RecoveryMove.ForwardMove*FMath::Sin(Angle)+RecoveryMove.SideMove*FMath::Cos(Angle));
            Command.UpMove=RecoveryMove.UpMove; Command.bJump=RecoveryMove.bJump;
        }
    }
    // Damage and sound supply a past position to look toward, never a live
    // unseen target. Rotate the view without changing the verified world move.
    const bool bDamageFocus=Awareness.IsAlert(Time) && Damage.bHasDirection && Damage.Time>=LastHeardTime;
    if (Enemy==INDEX_NONE && (bDamageFocus || (Time<SoundFocusUntil && !bSoundBehindWall)) && !bAirControl && AirWater==0.f &&
        !bInteraction && !bMovementLocked && !bAirborne && !HasPreciseRouteInput() &&
        !Buttons.IsActive() && !TriggerAction.IsActive() && !RocketJump.IsActive() &&
        (!bRecoveryControls || Recovery.AllowsCombatAim()))
    {
        const FVector Point=bDamageFocus ? Damage.Origin : LastHeardOrigin;
        const FVector Direction=Point-(Origin+View);
        if (Direction.SizeSquared2D()>1.0)
        {
            const float Target=float(FMath::RadiansToDegrees(FMath::Atan2(Direction.Y,Direction.X)));
            // Up or down at the place, as at the yaw.
            const double Pitch=FMath::Clamp(-FMath::RadiansToDegrees(FMath::Atan2(Direction.Z,Direction.Size2D())),-45.0,45.0);
            OrdinaryLookIntent=FVector(Pitch,Target,Command.ViewAngles.Z); bHasOrdinaryLookIntent=true;
            LookIntentSource=bDamageFocus ? TEXT("focus-damage") : TEXT("focus-sound");
            const float Yaw=FMath::FixedTurn(float(CurrentAngles.Y),Target,Profile.MaxTurnSpeed*FMath::Min(Delta,.1f));
            const double Angle=FMath::DegreesToRadians(Command.ViewAngles.Y-Yaw);
            const float Forward=Command.ForwardMove,Side=Command.SideMove;
            Command.ForwardMove=float(Forward*FMath::Cos(Angle)+Side*FMath::Sin(Angle));
            Command.SideMove=float(-Forward*FMath::Sin(Angle)+Side*FMath::Cos(Angle));
            Command.ViewAngles.Y=Yaw;
            bIdleScanning=false;
        }
    }
    // With nothing to face, look where an opponent could come from: the open
    // ways beside the way of travel, each in turn, the longest unseen first.
    // Only the view turns; the move stays the route's or the wander's, so the
    // bot runs on as smoothly as before while it looks about.
    if (!Gaze.Observe(*Trace,Entity,Origin+View,CurrentAngles.Y,Time,Error)) return false;
    // On a route's jump, drop or lift, and in a fall, the move alone steers:
    // turned beneath another view it goes the same way at the same speed
    // (FQuakeBotViewMotor::Reorient). Its own heading is no view a person
    // holds: it swings round whenever the move brakes, as it does settling
    // onto a point, and in people's demos the view never spins round to
    // stop. So the view looks about there as on any route. A secret door is
    // shot at, and a device, a rocket jump or a swim keeps its own view.
    const bool bFreeMove=Enemy==INDEX_NONE && !bAirControl && AirWater==0.f && !bMovementLocked && !bRecoveryControls &&
        (bAirborne || Command.bJump || HasPreciseRouteInput()) && !Navigator.IsUsingSecretDoor() &&
        !Buttons.IsActive() && !TriggerAction.IsActive() && !RocketJump.IsActive() && !Command.bAttack && Command.Impulse==0;
    if (Enemy==INDEX_NONE && !bHasOrdinaryLookIntent && !bContactGrace && (bHasRoute || bIdleScanning) && !bCamping &&
        !bRecoveryControls && !bAirControl && AirWater==0.f && (bFreeMove || (!bInteraction && !bMovementLocked && !bAirborne &&
        !HasPreciseRouteInput())) && !Buttons.IsActive() && !TriggerAction.IsActive() && !RocketJump.IsActive())
    {
        // A free move's own heading turns about as it brakes; until the bot
        // is moving, its view stays where it is.
        double Travel=bFreeMove ? CurrentAngles.Y : Command.ViewAngles.Y;
        if (!bHasRoute && !WanderHeading.IsNearlyZero()) Travel=FMath::RadiansToDegrees(FMath::Atan2(WanderHeading.Y,WanderHeading.X));
        // On a route the way ahead is where the route goes, about a second's
        // run on: a person looks along the way to the next doorway or
        // corner, not along their feet, which weave from point to point.
        // The eyes rest on the floor there: a node stands a player's origin,
        // 24 units, above it. Off a route, on the floor as far ahead.
        bool bAhead=false; double FloorDrop=View.Z+24.0,FloorDistance=320.0;
        if (bHasRoute)
        {
            constexpr double Ahead=320.0;
            const auto& Nodes=Graph.GetNodes(); const auto& Path=Navigator.GetPath().Nodes;
            FVector From=Origin,Point=Origin; double Left=Ahead;
            for (int32 Index=Navigator.GetNextNodeIndex(); Index!=INDEX_NONE && Index<Path.Num() && Left>0.0; ++Index)
            {
                if (!Nodes.IsValidIndex(Path[Index])) break;
                const FVector To=Nodes[Path[Index]].Origin; const double Length=FVector::Dist2D(From,To);
                Point=Length>Left ? From+(To-From)*(Left/Length) : To;
                Left-=Length; From=To;
            }
            if (FVector::DistSquared2D(Origin,Point)>=FMath::Square(64.0))
            {
                Travel=FMath::RadiansToDegrees(FMath::Atan2(Point.Y-Origin.Y,Point.X-Origin.X)); bAhead=true;
                FloorDrop=Origin.Z+View.Z-(Point.Z-24.0); FloorDistance=FVector::Dist2D(Origin,Point);
            }
        }
        double FallSpeed=0.0;
        if (bAirborne)
        {
            FQuakeCDefinition VelocityField; FVector Velocity;
            if (!Program.FindField(TEXT("velocity"),VelocityField) || !Vector(Entity,VelocityField,Velocity))
            { if (Error.IsEmpty()) Error=TEXT("Invalid bot velocity"); return false; }
            FallSpeed=-Velocity.Z;
        }
        const double Pitch=FQuakeBotViewMotor::RestingPitch(Entity,Time,FloorDrop,FloorDistance,FallSpeed);
        // The way ahead stays in sight, inside the cone the bot sees with: on
        // a route well inside it, wandering nearer its edge.
        const double Cone=Profile.FieldOfView*.5;
        const double Reach=bHasRoute ? FMath::Clamp(Cone-20.0,30.0,70.0) : FMath::Clamp(Cone-5.0,40.0,90.0);
        const double Yaw=Gaze.Choose(Travel,Reach,CurrentAngles.Y,Time,Entity,bAhead);
        OrdinaryLookIntent=FVector(Pitch,Yaw,Command.ViewAngles.Z); bHasOrdinaryLookIntent=true;
        LookIntentSource=bFreeMove ? TEXT("scan-free") : bHasRoute ? TEXT("scan-route") : TEXT("scan");
    }
    if (Enemy==INDEX_NONE && !bHasRoute && !bRecoveryControls && !bAirControl && !bInteraction && !bMovementLocked &&
        AirWater>=2.f && !bSwimmingOut && !bSwimWandering && !Buttons.IsActive() && !TriggerAction.IsActive() && !RocketJump.IsActive())
    {
        bool bSettling=false; FQuakeCPlayerCommand Settling;
        if (!FQuakeBotSwimBrake::Steer(*Server,*Trace,Entity,Origin,Command.ViewAngles,Settling,bSettling,Error)) return false;
        if (bSettling) Command=Settling;
    }
    if (bAirControl)
    {
        // Preserve combat aim and firing while expressing the air seeker's
        // horizontal direction in the aiming view's forward/right axes.
        // Underwater forward movement also has a pitch-dependent vertical
        // component, so compensate it in the upward command.
        const double Yaw=FMath::DegreesToRadians(AirCommand.ViewAngles.Y-Command.ViewAngles.Y);
        const double Pitch=FMath::DegreesToRadians(Command.ViewAngles.X);
        const double Forward=FMath::Clamp(static_cast<double>(AirCommand.ForwardMove)*FMath::Cos(Yaw)/FMath::Max(.25,FMath::Cos(Pitch)),-320.0,320.0);
        Command.ForwardMove=static_cast<float>(Forward);
        Command.SideMove=static_cast<float>(-AirCommand.ForwardMove*FMath::Sin(Yaw));
        Command.UpMove=static_cast<float>(FMath::Clamp(static_cast<double>(AirCommand.UpMove)+FMath::Sin(Pitch)*Forward,-320.0,320.0));
    }
    // Imminent projectile avoidance may briefly override an ordinary walk,
    // including retreat. Air, launched jumps and device traversals retain control.
    if (!bAirControl && !bInteraction && !bMovementLocked && !bAirborne && AirWater==0.f && !Command.bJump &&
        !Buttons.IsActive() && !TriggerAction.IsActive() && !RocketJump.IsActive() &&
        !HasPreciseRouteInput() &&
        (!bRecoveryControls || Recovery.AllowsCombatAim()))
    {
        FVector DodgeMove; bool bDodge=false;
        const double Facing=FMath::DegreesToRadians(Command.ViewAngles.Y);
        const FVector Meant=(FVector(FMath::Cos(Facing),FMath::Sin(Facing),0)*Command.ForwardMove+
            FVector(FMath::Sin(Facing),-FMath::Cos(Facing),0)*Command.SideMove).GetClampedToMaxSize(320.0);
        if (!Dodge.Update(*Server,*Trace,Entity,Origin,View,Command.ViewAngles,Meant,Time,SkillValue,DodgeMove,bDodge,Error)) return false;
        if (bDodge)
        {
            FQuakeBotCombatMovement::ApplyWorldMove(DodgeMove,Command);
            bLastDodge=true; if (!bWasDodging) ++DodgeStarts;
            if (bCamping) { bCamping=bCampRoute=false; NextCampAttempt=Time+3.f; }
        }
    }
    else Dodge.Reset();
    // A wall met square on is walked round, except by devices, lifts, and the
    // run-up to a jump or drop, which keep their own line.
    {
        int32 RouteLink=0;
        if (bHasRoute)
        {
            const auto& Path=Navigator.GetPath();
            const int32 Next=Path.Nodes.IndexOfByKey(Navigator.GetNextNode());
            if (Path.Links.IsValidIndex(Next-1) && Graph.GetLinks().IsValidIndex(Path.Links[Next-1]))
                RouteLink=Graph.GetLinks()[Path.Links[Next-1]].Type;
        }
        if (!PressWall(Command,!Buttons.IsActive() && !TriggerAction.IsActive() && !RocketJump.IsActive() &&
            !(bHasRoute && (Navigator.IsUsingPlatform() || Navigator.IsUsingSecretDoor() || (RouteLink!=0 && RouteLink!=2))) &&
            (!bRecoveryControls || Recovery.IsWalking()))) return false;
    }
    const bool bOrdinaryControl=!bAirControl && !bInteraction && !bMovementLocked && !bAirborne && AirWater==0.f &&
        !Command.bJump && !Buttons.IsActive() && !TriggerAction.IsActive() && !RocketJump.IsActive() &&
        !HasPreciseRouteInput() && (!bRecoveryControls || Recovery.AllowsCombatAim());
    // Keep the wall response and exact approaches intact. Guard() still
    // checks the resulting command at the ledge before it reaches physics.
    // Leave the last fraction of a second to the navigator. Carrying the
    // previous heading through a waypoint can miss a turn or a pickup.
    const int32 SteeringNode=Navigator.GetNextNode();
    const bool bApproach=bHasRoute && (!Graph.GetNodes().IsValidIndex(SteeringNode) ||
        FVector::DistSquared2D(Origin,Graph.GetNodes()[SteeringNode].Origin)<48.*48.);
    if (bOrdinaryControl && !bApproach && !bConfined && !bLastDodge && !bRecoveryControls && !bCamping && AwaitedItem==INDEX_NONE &&
        !bContactGrace && !bRounding && SlideWall.IsZero() && !Navigator.IsRunningAtJump() && !bTimeReversed)
    {
        const FVector Move=Steering.Step(SlideWish,WalkVelocity,Style,BotSV_PlayerGame(Entity),Frames,Delta);
        if (Move!=SlideWish) FQuakeBotCombatMovement::ApplyWorldMove(Move,Command);
    }
    else Steering.Reset();
    bool bCanReorient=bOrdinaryControl || bFreeMove; float NativeRoll=0.f;
    ViewWishYaw=static_cast<float>(Command.ViewAngles.Y);
    ViewSource=Enemy!=INDEX_NONE ? TEXT("enemy") :
        bAirControl || bAirborne || AirWater!=0.f || Command.bJump ? TEXT("raw-air") :
        HasPreciseRouteInput() ? TEXT("raw-precise") :
        bInteraction || bMovementLocked || Buttons.IsActive() || TriggerAction.IsActive() || RocketJump.IsActive() ? TEXT("raw-device") :
        !bOrdinaryControl ? TEXT("raw-recovery") : Command.bAttack || Command.Impulse!=0 ? TEXT("raw-attack") : TEXT("raw-punch");
    if (Enemy==INDEX_NONE && bCanReorient)
    {
        FQuakeCDefinition BodyField,VelocityField,PunchField; FVector Body,Velocity,Punch;
        if (!Program.FindField(TEXT("angles"),BodyField) || !Program.FindField(TEXT("velocity"),VelocityField) ||
            !Program.FindField(TEXT("punchangle"),PunchField) || !Vector(Entity,BodyField,Body) ||
            !Vector(Entity,VelocityField,Velocity) || !Vector(Entity,PunchField,Punch)) return false;
        // Native client preparation derives lean from the previous body basis,
        // before applying the staged view. Preserve that same movement basis.
        const FQuakeCClientThinkConfig NativeConfig;
        NativeRoll=FQuakeBotViewMotor::PredictBodyRoll(Body,Velocity,NativeConfig.RollSpeed,NativeConfig.RollAngle);
        // Punch decays at the upcoming native frame duration, which can differ
        // from the brain interval. Let native input own that short kick.
        bCanReorient=Punch.IsZero() && FMath::IsFinite(NativeRoll) && FMath::Abs(NativeRoll)<=45.f;
    }
    const bool bHasLauncher=Arms.IsQuakes() ? (TacticalContext.Inventory.Items&32u)!=0 : Arms.CanFire(Arms.Launcher());
    const float RocketsLeft=Arms.IsQuakes() ? TacticalContext.Inventory.Rockets : float(FMath::Max(0,Arms.Has.shots[Arms.Launcher()]));
    const uint8 LauncherImpulse=Arms.IsQuakes() ? 7 : Arms.Gun(Arms.Launcher()).Impulse;
    const double RocketSpeed=Arms.IsQuakes() ? 1000.0 : Arms.Gun(Arms.Launcher()).Speed;
    const auto LauncherOut=[&](float Weapon) { return Arms.IsQuakes() ? Weapon==32.f : Arms.Has.weapon==Arms.Launcher(); };
    // Between fights people keep the rocket launcher in hand. Owning it with
    // rockets, in 84 QuakeWorld recordings and 30 of NetQuake, they held it
    // 77% and 84% of the time with no one in sight; bots, which kept whatever
    // they last fought with, 60%. So once a fight is a couple of seconds
    // behind it a bot takes the launcher up, ready for the next one and for
    // a rocket at where an opponent went (below).
    if (Enemy==INDEX_NONE && !bContactGrace && Time-LastVisibleEnemyTime>=2.f && Time>=NextWeaponTime &&
        bHasLauncher && RocketsLeft>=5.f && !Command.bAttack && Command.Impulse==0 &&
        !bInteraction && !bRecoveryControls && !Buttons.IsActive() && !TriggerAction.IsActive() && !RocketJump.IsActive() &&
        !Navigator.IsUsingSecretDoor())
    {
        FQuakeCDefinition WeaponField,ImpulseField; float Weapon=0.f,Impulse=0.f;
        if (!Program.FindField(TEXT("weapon"),WeaponField) || !Program.FindField(TEXT("impulse"),ImpulseField) ||
            !Number(Entity,WeaponField,Weapon) || !Number(Entity,ImpulseField,Impulse))
        { if (Error.IsEmpty()) Error=TEXT("Invalid bot weapon state"); return false; }
        if (!LauncherOut(Weapon) && Impulse==0.f) { Command.Impulse=LauncherImpulse; NextWeaponTime=Time+.5f; }
    }
    // An opponent just gone out of sight, or just heard, can still be caught
    // by a rocket's burst at the corner or the doorway it went by, as people
    // do (FQuakeBotBlindFire): up to two rockets in the two seconds after a
    // sighting, one in the second after a sound, from a launcher with
    // rockets to spare. The move beneath stays the route's.
    bool bBlindFire=false; FVector BlindDesired=FVector::ZeroVector;
    if (Enemy==INDEX_NONE && !bContactGrace && bCanReorient && SkillValue>=1.f && Time>=LastSeenTime)
    {
        const bool bHeard=LastSeenTime==LastHeardTime;
        const float Age=Time-LastSeenTime;
        if (Age<=(bHeard ? 1.f : 2.f))
        {
            const float Rockets=RocketsLeft;
            if (BlindFireFor!=LastSeenTime) { BlindFireFor=LastSeenTime; BlindShots=0; bHasBlindShot=false; NextBlindCheck=Time; }
            else if (Rockets<BlindRockets) BlindShots+=FMath::RoundToInt(BlindRockets-Rockets);
            BlindRockets=Rockets;
            FQuakeCDefinition WeaponField,ImpulseField; float Weapon=0.f,Impulse=0.f;
            if (!Program.FindField(TEXT("weapon"),WeaponField) || !Program.FindField(TEXT("impulse"),ImpulseField) ||
                !Number(Entity,WeaponField,Weapon) || !Number(Entity,ImpulseField,Impulse))
            { if (Error.IsEmpty()) Error=TEXT("Invalid bot weapon state"); return false; }
            // A visible target may have called for lightning. Only draw the
            // launcher for a predicted burst if there is a viable shot.
            const bool bDrawLauncher=!LauncherOut(Weapon) && bHasLauncher &&
                SkillValue>=2.f && Time>=NextWeaponTime && Rockets>=5.f && Age<(bHeard ? .65f : 1.4f);
            if ((LauncherOut(Weapon) || bDrawLauncher) && Impulse==0.f && Command.Impulse==0 && !Command.bAttack &&
                Rockets>=3.f && BlindShots<(bHeard ? 1 : 2))
            {
                if (Time>=NextBlindCheck)
                {
                    NextBlindCheck=Time+.1f; bHasBlindShot=false;
                    const FVector Velocity=!bHeard && ObservedEnemy!=INDEX_NONE && ObservedEnemyTime>=LastSeenTime-.25f ?
                        ObservedEnemyVelocity : FVector::ZeroVector;
                    // Where it may have gone that the bot can't see, by the
                    // time a rocket would get there.
                    TArray<FQuakeBotBlindFire::FPlace> Found;
                    const double Range=FVector::Dist(Origin,LastSeenOrigin);
                    if (Range<=1000.0)
                    {
                        if (!FQuakeBotBlindFire::Hideouts(*Trace,Entity,Origin+View,CurrentAngles,Profile.FieldOfView,LastSeenOrigin,
                            Velocity,Age+Range/RocketSpeed,Found,Error)) return false;
                        // Reweight only places the existing flight and
                        // visibility probes admitted for this sighting.
                        FVector Cutoff;
                        if (!bHeard && SkillValue>=2.f && Opponents.IsValidIndex(ObservedEnemy) &&
                            Host.GetEntityGeneration(ObservedEnemy)==ObservedEnemyGeneration &&
                            ((FQuakeBotTrial::FightsByEstimate(Entity) && Foresee(LastSeenOrigin,Velocity,Cutoff)) ||
                            Opponents[ObservedEnemy].Intercept(LastSeenOrigin,Velocity,Time,Cutoff)))
                            for (auto& Place : Found)
                                if (FVector::Dist(Place.Origin,Cutoff)<112.) Place.Weight*=1.6;
                        if (!FQuakeBotBlindFire::Choose(*Trace,Entity,Origin,CurrentAngles.Y,FQuakeBotBlindFire::MaxTurn,Found,
                            FQuakeBotBlindFire::MinDamage,BlindShot,bHasBlindShot,Error)) return false;
                    }
                }
                if (bHasBlindShot && bDrawLauncher)
                {
                    Command.Impulse=LauncherImpulse;
                    NextWeaponTime=Time+.5f;
                }
                else if (bHasBlindShot)
                {
                    const FVector Direction=BlindShot.Aim-(Origin+FVector(0,0,FQuakeBotBlindFire::LaunchHeight));
                    BlindDesired=FVector(-FMath::RadiansToDegrees(FMath::Atan2(Direction.Z,Direction.Size2D())),
                        FMath::RadiansToDegrees(FMath::Atan2(Direction.Y,Direction.X)),0);
                    bBlindFire=true;
                }
            }
        }
    }
    if (Enemy==INDEX_NONE && bContactGrace && bCanReorient && bOrdinaryControl)
    {
        if (!bHasRoute && !bCamping && !bRecoveryControls && !bLastDodge)
        {
            FQuakeCDefinition WeaponField; float Weapon=0.f; FVector Move;
            if (!Program.FindField(TEXT("weapon"),WeaponField) || !Number(Entity,WeaponField,Weapon)) return false;
            const uint32 Held=Arms.IsQuakes() ? uint32(Weapon) : Arms.InHand().Like;
            if (!CombatMovement.Update(*Server,*Trace,Entity,Origin,ObservedEnemyOrigin,Held,
                Style.Pursues(),Time,SkillValue,Move,Error,Style.RangeScale())) return false;
            FQuakeBotCombatMovement::ApplyWorldMove(Move,Command);
        }
        const FVector Direction=LastVisibleEnemyEye-(Origin+View);
        const FVector Desired(-FMath::RadiansToDegrees(FMath::Atan2(Direction.Z,Direction.Size2D())),
            FMath::RadiansToDegrees(FMath::Atan2(Direction.Y,Direction.X)),0);
        FVector Look; bool bReady=false;
        if (!Aim.Update(CachedEnemy,CurrentAngles,Desired,Time,Delta,SkillValue,Look,bReady,Error)) return false;
        FQuakeBotViewMotor::Reorient(Command,Look,NativeRoll); ViewSource=TEXT("contact-grace");
        Command.bAttack=false; Command.Impulse=0;
        // At most the .18 s contact grace, aimed only at the last visible
        // point. Keep the plasma splash clear of nearby walls as we turn.
        if (bReady && SkillValue>=2.f && !bRecoveryControls && Arms.ContinuePlasma(bLastAttack,Direction.Size()))
        {
            const double Pitch=FMath::DegreesToRadians(Look.X),Yaw=FMath::DegreesToRadians(Look.Y);
            const FVector Shot(FMath::Cos(Pitch)*FMath::Cos(Yaw),FMath::Cos(Pitch)*FMath::Sin(Yaw),-FMath::Sin(Pitch));
            FQuakeCTraceResult Near;
            if (!Trace->TraceLine(Origin+View,Origin+View+Shot*64.,0,Entity,Near,Error)) return false;
            Command.bAttack=!Near.bStartSolid && !Near.bAllSolid && Near.Fraction>=1.f;
        }
        ViewMotor.Reset();
    }
    else if (bBlindFire)
    {
        // A place, not a player: the aim's reaction is to the shot.
        FVector Look; bool bReady=false;
        if (!Aim.Update(MAX_int32,CurrentAngles,BlindDesired,Time,Delta,SkillValue,Look,bReady,Error)) return false;
        FQuakeBotViewMotor::Reorient(Command,Look,NativeRoll); ViewSource=TEXT("blind-fire");
        ViewMotor.Reset();
        if (bReady)
        {
            // Along the view sent, which may still be turning onto the shot,
            // nothing close enough for the burst to hurt the bot.
            const double Pitch=FMath::DegreesToRadians(Look.X),Yaw=FMath::DegreesToRadians(Look.Y);
            const FVector Shot(FMath::Cos(Pitch)*FMath::Cos(Yaw),FMath::Cos(Pitch)*FMath::Sin(Yaw),-FMath::Sin(Pitch));
            const FVector Launch=Origin+FVector(0,0,FQuakeBotBlindFire::LaunchHeight);
            FQuakeCTraceResult Near;
            // Allow for the firer's own approach during rocket flight.
            FQuakeCDefinition VelocityField; FVector Velocity;
            if (!Program.FindField(TEXT("velocity"),VelocityField) || !Vector(Entity,VelocityField,Velocity)) return false;
            const double Closing=FMath::Clamp(FVector::DotProduct(Velocity,Shot),0.,500.);
            const double Clearance=(FQuakeBotBlindFire::SafeDistance+12.)/(1.-Closing/1000.);
            if (!Trace->TraceLine(Launch,Launch+Shot*Clearance,1,Entity,Near,Error)) return false;
            Command.bAttack=!Near.bStartSolid && !Near.bAllSolid && Near.Fraction>=1.f;
        }
    }
    else if (Enemy==INDEX_NONE && bCanReorient && !Command.bAttack && Command.Impulse==0)
    {
        FVector Look;
        // Feed ideal intent, not an already rate-limited per-frame increment.
        // Filtering the latter twice would turn a prompt sound response into
        // a slow crawl that outlives the sound-focus window.
        FVector Desired=bHasOrdinaryLookIntent ? OrdinaryLookIntent : Command.ViewAngles;
        // A route's or a camp's own view is level, which no person's is.
        if (!bHasOrdinaryLookIntent && Desired.X==0.0)
            Desired.X=FQuakeBotViewMotor::RestingPitch(Entity,Time,View.Z+24.0,320.0,0.0);
        if (!SlideWall.IsZero()) Desired.Y=FQuakeBotWallSlide::Clear(Desired.Y,SlideWall,SlideWish,FQuakeBotWallSlide::AlongAngle);
        ViewSource=bHasOrdinaryLookIntent ? LookIntentSource : bHasRoute ? TEXT("motor-route") : bRecoveryControls ? TEXT("motor-recovery") : TEXT("motor-other");
        ViewWishYaw=static_cast<float>(Desired.Y);
        // A recorded player's flick is a median of 22 degrees.
        static constexpr float ViewHoldBand=20.f;
        if (!ViewMotor.Update(CurrentAngles,Desired,Time,Delta,FMath::Max(240.f,Profile.MaxTurnSpeed),
            FMath::Max(720.f,Profile.TurnAcceleration),Look,Error,ViewHoldBand)) return false;
        FQuakeBotViewMotor::Reorient(Command,Look,NativeRoll);
    }
    else ViewMotor.Reset();
    if (bBlindAiming && !bBlindFire && Enemy==INDEX_NONE && !bContactGrace) Aim.LoseTarget();
    bBlindAiming=bBlindFire;
    // Look along a wall the walk slides on, as a player does, rather than into
    // it, so the slide keeps its speed. Aim at an opponent, or at something to
    // shoot or press, stays where it is.
    if (!SlideWall.IsZero() && Enemy==INDEX_NONE && !bContactGrace && !bBlindFire && !Command.bAttack && Command.Impulse==0 &&
        !Buttons.IsActive() && !TriggerAction.IsActive() && !RocketJump.IsActive() && !Navigator.IsUsingSecretDoor() &&
        (bCanReorient || !bOrdinaryControl))
    {
        const double Yaw=FQuakeBotWallSlide::Clear(Command.ViewAngles.Y,SlideWall,SlideWish);
        if (Yaw!=Command.ViewAngles.Y)
        {
            FQuakeBotViewMotor::Reorient(Command,FVector(Command.ViewAngles.X,Yaw,Command.ViewAngles.Z),NativeRoll);
            ViewSource=TEXT("wall-slide");
        }
    }
    // Quake III's players strafe jump wherever there's a run to do it on.
    if (StrafeJump.IsActive() || (bOrdinaryControl && bHasRoute && Enemy==INDEX_NONE && FQuakeCUserMove::GetGame()==3))
    {
        FQuakeCDefinition VelocityField; FVector Velocity;
        if (!Program.FindField(TEXT("velocity"),VelocityField) || !Vector(Entity,VelocityField,Velocity))
        { if (Error.IsEmpty()) Error=TEXT("Invalid bot velocity"); return false; }
        // The server's own frame, of which there may be several to a decision.
        float Frame=Delta; const int32 FrameOffset=Program.FindGlobal(TEXT("frametime"));
        if (FrameOffset!=INDEX_NONE && !Server->GetRuntime().GetFloat(FrameOffset,Frame))
        { Error=TEXT("Invalid server frame time"); return false; }
        if (StrafeJump.IsActive() && (Frames!=StrafeFrame+1 || bTimeReversed || bAirControl || AirWater!=0.f || bMovementLocked ||
            Buttons.IsActive() || TriggerAction.IsActive())) StrafeJump.Stop();
        if (StrafeJump.IsActive() && !bAirborne && StrafeJump.Land(Origin,Time))
            UE_LOG(LogTemp,Display,TEXT("Bot %d strafe jump %d landed at %.0f units a second, %.0f from where it meant to"),Entity-1,
                StrafeJump.GetRun(),Velocity.Size2D(),FVector::Dist(Origin,StrafeJump.GetLanding()));
        if (!StrafeJump.IsActive() && bOrdinaryControl && bHasRoute && Enemy==INDEX_NONE && FQuakeCUserMove::GetGame()==3 && !bConfined &&
            !bLastDodge && !bRecoveryControls && !bCamping && AwaitedItem==INDEX_NONE && !bContactGrace && !bRounding && SlideWall.IsZero() &&
            !Navigator.IsRunningAtJump() && !bTimeReversed)
        {
            TArray<FVector> Ahead; Navigator.GetWalkAhead(Ahead);
            if (!StrafeJump.Plan(*Server,*Trace,Entity,Origin,Velocity,Ahead,Time,Frame,SkillValue,Style.Habits.HopScale,Command.bJump,Error)) return false;
        }
        if (StrafeJump.IsActive())
        {
            // Whatever the view is on, and even with someone in sight: it's
            // the landing that was found safe.
            const FVector Wish=StrafeJump.Follow(Origin,Velocity,Frame);
            if (StrafeJump.IsActive()) { FQuakeBotCombatMovement::ApplyWorldMove(Wish*FQuakeBotStrafe::Run,Command); Command.UpMove=0.f; }
            StrafeFrame=Frames;
        }
    }
    if (!Guard(Command)) return false;
    if (bLedgeStop) Steering.Reset();
    LastEnemy=Enemy; bLastRoute=bHasRoute || bRecoveryControls; LastItem=bRecoveryControls ? Recovery.GetPlannedItem() : CurrentItem;
    return StageMove(Command);
}
