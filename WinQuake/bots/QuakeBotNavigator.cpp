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
#include "QuakeBotNavigator.h"
#include "QuakeBotStrafe.h"
#include "QuakeBotArms.h"
#include "QuakeBotLedgeGuard.h"
#include "QuakeBotDebug.h"
#include "QuakeBotButtons.h"
#include "QuakeBotSharedNavigation.h"
#include "QuakeCPlayerInput.h"
#include "QuakeCHullTrace.h"
#include "QuakeBotTeleports.h"
#include "QuakeBotPlatforms.h"
#include "QuakeBotWalkProbe.h"
#include "QuakeCServer.h"
#include "QuakeCUserMove.h"
#include "QuakeCvars.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"
#include "Algo/Reverse.h"
#include <queue>
#include <vector>

namespace
{
    bool ReadSwimState(FQuakeCServer& Server,int32 Entity,FVector& Velocity,int32& Flags,int32& Water,FString& Error)
    {
        FQuakeCDefinition VelocityField,FlagsField,WaterField; uint32 Words[3],FlagWord=0,WaterWord=0; float V[3],F=0,W=0;
        const auto& Program=Server.GetProgram(); auto& Host=Server.GetHost();
        if (!Program.FindField(TEXT("velocity"),VelocityField) || !Program.FindField(TEXT("flags"),FlagsField) ||
            !Program.FindField(TEXT("waterlevel"),WaterField) || !Host.ReadEntityField(Entity,VelocityField.Offset,3,Words,Error) ||
            !Host.ReadEntityField(Entity,FlagsField.Offset,1,&FlagWord,Error) || !Host.ReadEntityField(Entity,WaterField.Offset,1,&WaterWord,Error)) return false;
        FMemory::Memcpy(V,Words,sizeof(V)); FMemory::Memcpy(&F,&FlagWord,sizeof(F)); FMemory::Memcpy(&W,&WaterWord,sizeof(W));
        Velocity=FVector(V[0],V[1],V[2]);
        if (Velocity.ContainsNaN() || Velocity.GetAbsMax()>MAX_flt || !FMath::IsFinite(F) || F<0 || F>=16777216.f ||
            !FMath::IsFinite(W) || W<0 || W>3 || W!=FMath::FloorToFloat(W))
        { Error=TEXT("Invalid swim navigation state"); return false; }
        Flags=static_cast<int32>(F); Water=static_cast<int32>(W); return true;
    }

    bool SettleJumpRunup(const FVector& Offset,const FVector& Velocity,FQuakeCPlayerCommand& Command)
    {
        const FVector FlatOffset(Offset.X,Offset.Y,0),FlatVelocity(Velocity.X,Velocity.Y,0);
        const double Distance=FlatOffset.Size();
        if (Distance<=4.0 && FlatVelocity.SizeSquared()<=20.0*20.0 && FMath::Abs(Offset.Z)<=32.0) return true;

        // Brake the old movement, including any sideways speed a fight left.
        // Near the run-up use a short push if friction holds us in place.
        const FVector Wish=FlatOffset*5.0-FlatVelocity*.75;
        const double Toward=Distance>0.0 ? FVector::DotProduct(FlatVelocity,FlatOffset)/Distance : 0.0;
        const bool bPush=Distance>4.0 && Toward<5.0*Distance && FVector::DotProduct(Wish,FlatOffset)>0.0;
        Command.ViewAngles=FVector(0,FMath::RadiansToDegrees(FMath::Atan2(Wish.Y,Wish.X)),0);
        Command.ForwardMove=static_cast<float>(bPush ? 160.0 : FMath::Min(Wish.Size(),160.0));
        Command.SideMove=Command.UpMove=0.f;
        return false;
    }

    bool IsJumpVelocityAligned(const FVector& Velocity,const FVector& Direction,double MinimumForward)
    {
        const double Along=FVector::DotProduct(Velocity,Direction);
        return Along>=MinimumForward && (FVector(Velocity.X,Velocity.Y,0)-Direction*Along).SizeSquared()<=32.0*32.0;
    }
}

bool FQuakeBotNavigator::FindStart(const FVector& Origin,const FQuakeCHullTrace& Trace,int32& Out,FString& Error) const
{
    TRACE_CPUPROFILER_EVENT_SCOPE(QuakeBotFindStart);
    Error.Reset();
    PendingSwimRecoveryNode=INDEX_NONE; PendingSwimRecovery=FQuakeBotWalkProbe::FSwimPrediction();
    bPendingDirectStart=false; bPendingAlternateStart=false;
    const TArray<FQuakeBotNavigation::FNode>& Nodes=Graph.GetNodes();
    if (Origin.ContainsNaN() || Origin.GetAbsMax()>MAX_flt || !Fit.bCompatible ||
        Fit.NodeClear.Num()!=Nodes.Num() || Fit.WalkLinkClear.Num()!=Graph.GetLinks().Num() ||
        Fit.DropLinkCandidate.Num()!=Graph.GetLinks().Num() || Fit.JumpLinkCandidate.Num()!=Graph.GetLinks().Num() ||
        Fit.TolerantWalkCandidate.Num()!=Graph.GetLinks().Num() || Fit.SimulatedWalkBounds.Num()!=Graph.GetLinks().Num())
    { Error=TEXT("Invalid navigation position or world fit"); return false; }
    // Connect only to a nearby node reachable by the current player hull.
    // Owned clients also check current entity collision, including movers.
    const auto [Mins,Maxs]=Trace.StandingHull();
    const FVector Height(0,0,24);
    int32 Start=INDEX_NONE,SwimConnections=0; double Best=TNumericLimits<double>::Max();
    for (int32 Index=0; Index<Nodes.Num(); ++Index)
    {
        if (!Fit.NodeClear[Index]) continue;
        const FVector Position=Nodes[Index].Origin+Height;
        const double Distance=FVector::DistSquared(Origin,Position);
        if (Distance>=Best || Distance>512.0*512.0) continue;
        if (IsApproachBlocked(Origin,Position,Trace.GetServer().GetTime())) continue;
        FQuakeCTraceResult Hit;
        if (ClientEntity>0)
        {
            if (!Trace.TraceEntityHull(Origin,Position,Mins,Maxs,0,ClientEntity,Hit,Error)) return false;
        }
        else if (!Trace.TraceWorldHull(Origin,Position,Mins,Maxs,Hit,Error)) return false;
        if (Hit.bStartSolid || Hit.bAllSolid || Hit.Fraction<1.f) continue;
        bool bUsable=false;
        if (!IsStartNodeUsable(Index,Trace,bUsable,Error)) return false;
        if (!bUsable) continue;
        FQuakeBotWalkProbe::FSwimPrediction Connection;
        if (Nodes[Index].bLearned && StartRecoveryServer && ClientEntity>0 && Distance>8.0*8.0)
        {
            int32 FromFeet=0,ToFeet=0;
            if (!Trace.PointContents(Origin-FVector(0,0,23),FromFeet,Error) ||
                !Trace.PointContents(Position-FVector(0,0,23),ToFeet,Error)) return false;
            if (FromFeet==-3 || ToFeet==-3)
            {
                // Hull visibility alone is not a safe approach through water.
                // Use the same trusted connector as fallback swim recovery.
                if (Distance>128.0*128.0 || SwimConnections>=4) continue;
                FVector Velocity; int32 Flags=0,Water=0;
                if (!ReadSwimState(*StartRecoveryServer,ClientEntity,Velocity,Flags,Water,Error)) return false;
                if (Velocity.SizeSquared()>32.0*32.0 || (Flags&2048)!=0) continue;
                bool bPredicted=false,bClear=false; ++SwimConnections;
                if (!FQuakeBotWalkProbe::PredictSwim(*StartRecoveryServer,Trace,ClientEntity,Origin,Position,Connection,bPredicted,Error,144)) return false;
                if (bPredicted && !FQuakeBotWalkProbe::IsSwimPathClear(*StartRecoveryServer,Trace,ClientEntity,Connection,bClear,Error)) return false;
                if (!bPredicted || !bClear) continue;
            }
        }
        Start=Index; Best=Distance;
        bPendingDirectStart=true;
        PendingSwimRecoveryNode=Connection.IsValid() ? Index : INDEX_NONE; PendingSwimRecovery=MoveTemp(Connection);
    }
    if (Start==INDEX_NONE && StartRecoveryServer && ClientEntity>0)
    {
        FQuakeCDefinition FlagsField,WaterField; uint32 FlagsWord=0,WaterWord=0; float Flags=0.f,Water=0.f;
        auto& Host=StartRecoveryServer->GetHost(); const auto& Program=StartRecoveryServer->GetProgram();
        if (!Program.FindField(TEXT("flags"),FlagsField) || !Program.FindField(TEXT("waterlevel"),WaterField) ||
            !Host.ReadEntityField(ClientEntity,FlagsField.Offset,1,&FlagsWord,Error) ||
            !Host.ReadEntityField(ClientEntity,WaterField.Offset,1,&WaterWord,Error)) return false;
        FMemory::Memcpy(&Flags,&FlagsWord,sizeof(Flags)); FMemory::Memcpy(&Water,&WaterWord,sizeof(Water));
        if (!FMath::IsFinite(Flags) || Flags<0 || Flags>=16777216.f || !FMath::IsFinite(Water))
        { Error=TEXT("Invalid navigation recovery state"); return false; }
        const bool bSwimming=Water>=1.f && Water<=3.f;
        if (!bSwimming && (!(static_cast<int32>(Flags)&512) || Water!=0.f))
        { Error=TEXT("No reachable verified navigation node nearby"); return false; }
        if (bSwimming)
        {
            FQuakeCDefinition VelocityField; uint32 Words[3]; float Velocity[3];
            if (!Program.FindField(TEXT("velocity"),VelocityField) || !Host.ReadEntityField(ClientEntity,VelocityField.Offset,3,Words,Error)) return false;
            FMemory::Memcpy(Velocity,Words,sizeof(Velocity)); const FVector CurrentVelocity(Velocity[0],Velocity[1],Velocity[2]);
            if (CurrentVelocity.ContainsNaN() || CurrentVelocity.GetAbsMax()>MAX_flt || CurrentVelocity.SizeSquared()>32.0*32.0)
            { RequestScout(Origin); Error=TEXT("Swimming recovery requires low initial velocity"); return false; }
        }
        if (bRecoveryBatch && bRecoveryCached && Origin.Equals(CachedRecoveryOrigin,.001))
        {
            if (CachedRecoveryNode==INDEX_NONE) { RequestScout(Origin); Error=TEXT("No reachable verified navigation node nearby"); return false; }
            if (CachedSwimRecovery.IsValid()) { PendingSwimRecoveryNode=CachedRecoveryNode; PendingSwimRecovery=CachedSwimRecovery; }
            Out=CachedRecoveryNode; return true;
        }
        struct FCandidate { int32 Node; double Distance; }; TArray<FCandidate> Candidates;
        for (int32 Index=0; Index<Nodes.Num(); ++Index)
        {
            if (!Fit.NodeClear[Index]) continue;
            const FVector Position=Nodes[Index].Origin+Height; const double Distance=FVector::DistSquared(Origin,Position);
            if (IsApproachBlocked(Origin,Position,Trace.GetServer().GetTime())) continue;
            if (Distance<=128.0*128.0 && FMath::Abs(Position.Z-Origin.Z)<=(bSwimming ? 96.0 : 32.0))
            {
                bool bUsable=false;
                if (!IsStartNodeUsable(Index,Trace,bUsable,Error)) return false;
                if (bUsable) Candidates.Add({Index,Distance});
            }
        }
        Candidates.Sort([](const FCandidate& A,const FCandidate& B) { return A.Distance<B.Distance; });
        for (int32 I=0; I<FMath::Min(bSwimming ? 4 : 2,Candidates.Num()); ++I)
        {
            const FVector Position=Nodes[Candidates[I].Node].Origin+Height; bool bTrigger=false,bArrived=false,bLiquid=false;
            if (!bSwimming && !FQuakeBotWalkProbe::HasNearbyTrigger(*StartRecoveryServer,Origin,Position,bTrigger,Error,false,nullptr,true)) return false;
            if (bTrigger) continue;
#if WITH_DEV_AUTOMATION_TESTS
            ++RecoveryProbeCount;
            const double ProbeStart=FParse::Param(FCommandLine::Get(),TEXT("QuakeNativeRecoveryTrace")) ? FPlatformTime::Seconds() : 0.0;
#endif
            FQuakeBotWalkProbe::FSwimPrediction SwimPrediction;
            if (bSwimming)
            {
                if (!FQuakeBotWalkProbe::PredictSwim(*StartRecoveryServer,Trace,ClientEntity,Origin,Position,SwimPrediction,bArrived,Error,144)) return false;
                bLiquid=bArrived;
                if (bArrived)
                {
                    bool bClear=false;
                    if (!FQuakeBotWalkProbe::IsSwimPathClear(*StartRecoveryServer,Trace,ClientEntity,SwimPrediction,bClear,Error)) return false;
                    if (!bClear) bArrived=false;
                }
            }
            else if (!FQuakeBotWalkProbe::Simulate(Trace,Origin,Position,bArrived,Error,ClientEntity,nullptr,&bLiquid,72)) return false;
#if WITH_DEV_AUTOMATION_TESTS
            if (ProbeStart>0.0 && FPlatformTime::Seconds()-ProbeStart>.002)
                UE_LOG(LogTemp,Display,TEXT("Native recovery probe: client %d node %d %.3f ms arrived %d liquid %d"),
                    ClientEntity,Candidates[I].Node,(FPlatformTime::Seconds()-ProbeStart)*1000.0,bArrived,bLiquid);
#endif
            if (bArrived && (bSwimming ? bLiquid : !bLiquid))
            {
                Start=Candidates[I].Node;
                if (bSwimming) { PendingSwimRecoveryNode=Start; PendingSwimRecovery=MoveTemp(SwimPrediction); }
                break;
            }
        }
        if (bRecoveryBatch)
        { CachedRecoveryOrigin=Origin; CachedRecoveryNode=Start; CachedSwimRecovery=PendingSwimRecovery; bRecoveryCached=true; }
    }
    if (Start==INDEX_NONE) { RequestScout(Origin); Error=TEXT("No reachable verified navigation node nearby"); return false; }
    Out=Start; return true;
}

bool FQuakeBotNavigator::IsAlternateStartBlocked(int32 Primary,int32 Target,float Time) const
{
    // A failed exit must not be retried by relabeling it a start connector.
    // Other endpoints still receive their own movement proof; one failed
    // direction must not suppress every way out of an isolated anchor.
    const auto& Nodes=Graph.GetNodes(); const auto& PrimaryNode=Nodes[Primary];
    auto Blocked=[&](int32 Edge,int32 Destination) {
        return (Destination==Target || Nodes[Destination].Origin.Equals(Nodes[Target].Origin,1.0)) &&
            (LocalRouteFailures.IsBlocked(Edge,Time) || (SharedNavigation && SharedNavigation->IsRouteBlocked(Graph,Edge,Time)));
    };
    for (int32 I=0; I<PrimaryNode.LinkCount; ++I)
    {
        const int32 Edge=PrimaryNode.FirstLink+I;
        if (Blocked(Edge,Graph.GetLinks()[Edge].Target)) return true;
    }
    if (SharedNavigation)
    {
        const auto& Walks=SharedNavigation->GetScoutedWalks(Graph);
        for (int32 Edge : SharedNavigation->GetOutgoingScoutedWalks(Graph,Primary))
            if (Blocked(-Edge-2,Walks[Edge].To)) return true;
    }
    return false;
}

bool FQuakeBotNavigator::PrepareAlternateStarts(const FVector& Origin,int32 Primary,const FQuakeCHullTrace& Trace,FString& Error)
{
    const float Time=Trace.GetServer().GetTime();
    if (bRecoveryBatch && bAlternateStartsCached && AlternateTrace==&Trace && AlternatePrimary==Primary && Origin.Equals(AlternateOrigin,.001))
    {
        // A shared failure may be reported between goal requests even when
        // the world and its validated connector geometry have not changed.
        AlternateStarts.RemoveAll([&](const FStartConnector& Connector) {
            return IsAlternateStartBlocked(Primary,Connector.Node,Time) ||
                IsApproachBlocked(Origin,Graph.GetNodes()[Connector.Node].Origin+FVector(0,0,24),Time);
        });
        return true;
    }
    AlternateStarts.Reset(); bAlternateStartsCached=false;
    AlternateOrigin=Origin; AlternatePrimary=Primary; AlternateTrace=&Trace;
    if (!StartRecoveryServer || ClientEntity<=0) return true;
    FVector Velocity; int32 Flags=0,Water=0,FromFeet=0;
    if (!ReadSwimState(*StartRecoveryServer,ClientEntity,Velocity,Flags,Water,Error) ||
        !Trace.PointContents(Origin-FVector(0,0,23),FromFeet,Error)) return false;
    FQuakeCDefinition FixAngleField,TeleportField; uint32 FixWord=0,TeleportWord=0; float FixAngle=0.f,TeleportTime=0.f;
    const auto& Program=StartRecoveryServer->GetProgram(); auto& Host=StartRecoveryServer->GetHost();
    if (!Program.FindField(TEXT("fixangle"),FixAngleField) || !Program.FindField(TEXT("teleport_time"),TeleportField) ||
        !Host.ReadEntityField(ClientEntity,FixAngleField.Offset,1,&FixWord,Error) ||
        !Host.ReadEntityField(ClientEntity,TeleportField.Offset,1,&TeleportWord,Error)) return false;
    FMemory::Memcpy(&FixAngle,&FixWord,sizeof(FixAngle)); FMemory::Memcpy(&TeleportTime,&TeleportWord,sizeof(TeleportTime));
    if (!FMath::IsFinite(FixAngle) || !FMath::IsFinite(TeleportTime))
    { Error=TEXT("Invalid alternative navigation movement lock"); return false; }
    // Both predictors start at rest and apply the requested heading. An
    // external impulse or an active QuakeC movement lock invalidates that proof.
    if (Velocity.SizeSquared()>32.0*32.0 || (Flags&2048)!=0 || FixAngle!=0.f || TeleportTime>Time)
    { bAlternateStartsCached=bRecoveryBatch; return true; }
    struct FCandidate { int32 Node; double Distance; }; TArray<FCandidate> Candidates;
    const auto& Nodes=Graph.GetNodes();
    for (int32 Node=0; Node<Nodes.Num(); ++Node)
    {
        if (Node==Primary || !Fit.NodeClear[Node]) continue;
        const FVector Target=Nodes[Node].Origin+FVector(0,0,24); const double Distance=FVector::DistSquared(Origin,Target);
        if (Distance>128.0*128.0 || FMath::Abs(Target.Z-Origin.Z)>96.0 || IsApproachBlocked(Origin,Target,Time) ||
            IsAlternateStartBlocked(Primary,Node,Time)) continue;
        Candidates.Add({Node,Distance});
    }
    Candidates.Sort([](const FCandidate& A,const FCandidate& B) { return A.Distance==B.Distance ? A.Node<B.Node : A.Distance<B.Distance; });
    // Only these three candidates can run a connector prediction. Calling
    // FindStart here would also run its recovery probes, duplicating the work.
    const auto [Mins,Maxs]=Trace.StandingHull();
    for (int32 Attempt=0; Attempt<FMath::Min(3,Candidates.Num()); ++Attempt)
    {
        const int32 Node=Candidates[Attempt].Node;
#if WITH_DEV_AUTOMATION_TESTS
        ++AlternateConnectorProbeCount;
#endif
        bool bUsable=false; if (!IsStartNodeUsable(Node,Trace,bUsable,Error)) return false;
        if (!bUsable) continue;
        FStartConnector Connector; Connector.Node=Node;
        const FVector Target=Nodes[Node].Origin+FVector(0,0,24); int32 ToFeet=0; FQuakeCTraceResult Hull;
        if (!Trace.PointContents(Target-FVector(0,0,23),ToFeet,Error) ||
            !Trace.TraceEntityHull(Origin,Target,Mins,Maxs,0,ClientEntity,Hull,Error)) return false;
        if (Hull.bStartSolid || Hull.bAllSolid) continue;
        Connector.bDirect=Hull.Fraction>=1.f;
        if (Water>0 || FromFeet==-3 || ToFeet==-3)
        {
            bool bPredicted=false,bClear=false;
            if (!FQuakeBotWalkProbe::PredictSwim(*StartRecoveryServer,Trace,ClientEntity,Origin,Target,Connector.Swim,bPredicted,Error,144)) return false;
            if (bPredicted && !FQuakeBotWalkProbe::IsSwimPathClear(*StartRecoveryServer,Trace,ClientEntity,Connector.Swim,bClear,Error)) return false;
            if (!bPredicted || !bClear) continue;
        }
        else
        {
            if (!Connector.bDirect || !(Flags&512) || (Flags&2048)!=0 || FMath::Abs(Target.Z-Origin.Z)>32.0) continue;
            bool bTrigger=false,bArrived=false,bLiquid=false; TArray<FVector> PathPoints;
            if (!FQuakeBotWalkProbe::HasNearbyTrigger(*StartRecoveryServer,Origin,Target,bTrigger,Error,false,nullptr,true)) return false;
            if (bTrigger) continue;
            if (!FQuakeBotWalkProbe::Simulate(Trace,Origin,Target,bArrived,Error,ClientEntity,nullptr,&bLiquid,72,&PathPoints)) return false;
            if (!bArrived || bLiquid) continue;
            if (!FQuakeBotWalkProbe::HasTriggerAlongPath(*StartRecoveryServer,PathPoints,bTrigger,Error,false,nullptr,true)) return false;
            if (bTrigger) continue;
        }
        AlternateStarts.Add(MoveTemp(Connector));
    }
    bAlternateStartsCached=bRecoveryBatch; return true;
}

void FQuakeBotNavigator::SelectStartConnector(const FStartConnector& Connector)
{
    bPendingDirectStart=Connector.bDirect; bPendingAlternateStart=!Connector.Swim.IsValid();
    PendingSwimRecovery=Connector.Swim;
    PendingSwimRecoveryNode=Connector.Swim.IsValid() ? Connector.Node : INDEX_NONE;
}

void FQuakeBotNavigator::RequestScout(const FVector& Origin) const
{
    if (SharedNavigation && StartRecoveryServer)
        SharedNavigation->RequestScout(Origin-FVector(0,0,24),StartRecoveryServer->GetTime());
}

bool FQuakeBotNavigator::IsStartNodeUsable(int32 Node,const FQuakeCHullTrace& Trace,bool& bAllowed,FString& Error) const
{
    // Nor may a floor the route maker found no way off.
    bAllowed=!Graph.GetNodes()[Node].bLearned && !(Fit.bGenerated && Graph.GetNodes()[Node].LinkCount==0);
    if (bAllowed || !SharedNavigation) return true;
    // A new floor has only overlay exits. Do not let a nearer but currently
    // unusable floor displace an original anchor that still offers a route.
    // FindStart precedes plan-cache preparation, so inspect live guards here.
    for (int32 Edge : SharedNavigation->GetOutgoingScoutedWalks(Graph,Node))
    {
        if (!CheckScoutedWalkLive(Edge,Trace,bAllowed,Error)) return false;
        if (bAllowed) break;
    }
    return true;
}

bool FQuakeBotNavigator::ReadTrainDeck(int32 Link,FBox& Deck) const
{
    if (!StartRecoveryServer || !Fit.TrainLinks.IsValidIndex(Link) || Fit.TrainLinks[Link].Entity<=0) return false;
    const auto& Train=Fit.TrainLinks[Link]; auto& Host=StartRecoveryServer->GetHost(); const auto& Program=StartRecoveryServer->GetProgram();
    if (!Host.IsAlive(Train.Entity) || Host.GetEntityGeneration(Train.Entity)!=Train.Generation) return false;
    FQuakeCDefinition Min,Max; uint32 Low[3],High[3]; float L[3],H[3]; FString Ignored;
    if (!Program.FindField(TEXT("absmin"),Min) || !Program.FindField(TEXT("absmax"),Max) ||
        !Host.ReadEntityField(Train.Entity,Min.Offset,3,Low,Ignored) || !Host.ReadEntityField(Train.Entity,Max.Offset,3,High,Ignored)) return false;
    FMemory::Memcpy(L,Low,sizeof(L)); FMemory::Memcpy(H,High,sizeof(H));
    // absmin and absmax carry a unit of padding for a solid brush.
    Deck=FBox(FVector(L[0]+1,L[1]+1,L[2]+1),FVector(H[0]-1,H[1]-1,H[2]-1));
    return !Deck.Min.ContainsNaN() && !Deck.Max.ContainsNaN();
}

bool FQuakeBotNavigator::GetBoardingTrigger(int32 Node,const FQuakeCHullTrace& Trace,int32& Trigger,FString& Error,int32* OutLift) const
{
    // A node with a lift link is the lift's deck. The trigger that starts
    // the lift covers it, and walking onto the deck is how a bot boards:
    // that touch is the point of the walk, not a hazard on it.
    Trigger=0; if (OutLift) *OutLift=0;
    if (!Graph.GetNodes().IsValidIndex(Node)) return true;
    const auto& Deck=Graph.GetNodes()[Node]; bool bLift=false;
    for (int32 I=0; I<Deck.LinkCount; ++I)
        if (Graph.GetLinks().IsValidIndex(Deck.FirstLink+I) && Graph.GetLinks()[Deck.FirstLink+I].Type==6) bLift=true;
    if (!bLift) return true;
    if (!CaptureLiveTriggers(Trace,Error)) return false;
    const auto& Program=Trace.GetServer().GetProgram(); FQuakeCDefinition Touch;
    const int32 Center=Program.FindFunction(TEXT("plat_center_touch"));
    if (Center<=0 || !Program.FindField(TEXT("touch"),Touch)) return true;
    const FVector At=Deck.Origin+FVector(0,0,24); const FBox Hull(At+FVector(-16,-16,-24),At+FVector(16,16,32));
    for (int32 I=0; I<LiveTriggers.Num(); ++I)
    {
        if (!Hull.Intersect(LiveTriggers[I])) continue;
        uint32 Callback=0;
        if (!Trace.GetServer().GetHost().ReadEntityField(LiveTriggerEntities[I],Touch.Offset,1,&Callback,Error)) return false;
        if (Callback!=static_cast<uint32>(Center)) continue;
        Trigger=LiveTriggerEntities[I];
        // plat_spawn_inside_trigger names the lift as the trigger's enemy.
        FQuakeCDefinition Enemy; uint32 Lift=0;
        if (OutLift && Program.FindField(TEXT("enemy"),Enemy))
        {
            if (!Trace.GetServer().GetHost().ReadEntityField(Trigger,Enemy.Offset,1,&Lift,Error)) return false;
            if (Lift<=MAX_int32) *OutLift=static_cast<int32>(Lift);
        }
        return true;
    }
    return true;
}

bool FQuakeBotNavigator::GetTeleportTransit(int32 Node,const FQuakeCHullTrace& Trace,int32& Edge,int32& Trigger) const
{
    Edge=INDEX_NONE; Trigger=0;
    if (!Teleports || Teleports->GetServer()!=&Trace.GetServer() || Fit.bGenerated || !Graph.GetNodes().IsValidIndex(Node)) return false;
    const auto& Entry=Graph.GetNodes()[Node];
    if (Entry.LinkCount!=1 || !Graph.GetLinks().IsValidIndex(Entry.FirstLink) || Graph.GetLinks()[Entry.FirstLink].Type!=2) return false;
    FVector Center; FBox Bounds(ForceInit);
    if (!Teleports->GetEntry(Entry.FirstLink,Center,nullptr,&Bounds,&Trigger)) return false;
    const auto& Program=Trace.GetServer().GetProgram(); FQuakeCDefinition Touch; uint32 Callback=0; FString Ignored;
    const int32 TeleportTouch=Program.FindFunction(TEXT("teleport_touch"));
    if (TeleportTouch<=0 || !Program.FindField(TEXT("touch"),Touch) ||
        !Trace.GetServer().GetHost().ReadEntityField(Trigger,Touch.Offset,1,&Callback,Ignored) || Callback!=static_cast<uint32>(TeleportTouch)) return false;
    const FVector Position=Entry.Origin+FVector(0,0,24);
    if (!FBox(Position+FVector(-16,-16,-24),Position+FVector(16,16,32)).Intersect(Bounds)) return false;
    Edge=Entry.FirstLink; return true;
}

bool FQuakeBotNavigator::SetRoute(int32 Start,int32 Goal,const FQuakeCHullTrace& Trace,FString& Error)
{
    const TArray<FQuakeBotNavigation::FNode>& Nodes=Graph.GetNodes();
    if (!Nodes.IsValidIndex(Goal) || !Fit.NodeClear[Goal]) { Error=TEXT("Invalid or unverified navigation goal"); return false; }
    int32 TransitEdge=INDEX_NONE,TransitTrigger=0;
    if (GetTeleportTransit(Goal,Trace,TransitEdge,TransitTrigger)) { Error=TEXT("A teleport entry is a transit point, not a stopping goal"); return false; }
    const float IntentTime=Trace.GetServer().GetTime();
    RouteIntentMemory.SetContext(Goal,ClientEntity>0 ? Trace.GetServer().GetHost().GetEntityGeneration(ClientEntity) : 0,
        Fit.ReachabilityRevision,Nodes.Num(),IntentTime);
    FQuakeBotNavigation::FPath Candidate; FString TraceError; bool bTraceOk=true;
    auto Cost=[&](int32 From,int32 LinkIndex,const FQuakeBotNavigation::FLink& Link,double& Out) {
        bool bAllowed=false;
        if (!bTraceOk || !CheckLink(From,LinkIndex,Trace,bAllowed,TraceError)) { bTraceOk=false; return false; }
        if (!bAllowed) return false;
        Out=Graph.GetLinkCost(From,LinkIndex)+
            RouteIntentMemory.Surcharge(LinkIndex,IntentTime); return true;
    };
    const bool bHasScouted=SharedNavigation && !SharedNavigation->GetScoutedWalks(Graph).IsEmpty();
    const bool bFound=bHasScouted ? FindOverlayPath(Start,Goal,Trace,Candidate,Error) : Graph.FindPath(Start,Goal,Cost,Candidate,Error);
    if (!bTraceOk) { Error=TraceError; return false; }
    if (!bFound) return false;
    // Repetition changes selection, not the public distance unit used by
    // pickup detour, rocket-jump and progress thresholds.
    Candidate.Cost=0.0;
    for (int32 Step=0; Step<Candidate.Links.Num(); ++Step)
        Candidate.Cost+=Graph.GetLinks().IsValidIndex(Candidate.Links[Step]) ? Graph.GetLinkCost(Candidate.Nodes[Step],Candidate.Links[Step]) :
            FVector::Distance(Nodes[Candidate.Nodes[Step]].Origin,Nodes[Candidate.Nodes[Step+1]].Origin);
    // Ordinary approaches may touch only the forced device at their endpoint.
    // Overlay edges must not turn that permission into an unintended teleport.
    for (int32 Step=0; Step<Candidate.Nodes.Num(); ++Step)
        if (GetTeleportTransit(Candidate.Nodes[Step],Trace,TransitEdge,TransitTrigger) &&
            (!Candidate.Links.IsValidIndex(Step) || Candidate.Links[Step]!=TransitEdge))
        { Error=TEXT("A teleport approach must continue through its bound device"); return false; }
    Path=MoveTemp(Candidate); RouteTrace=&Trace; NextNode=0; bHasFinalPoint=false; bRouteBlocked=bRouteLost=false; LaunchedDrop=JumpRunup=LaunchedJump=ArrivedTeleport=BoardedPlatform=EngagedSecretDoor=BoardedTrain=INDEX_NONE; TrainWaitStart=-1.f; ObservedWalk=INDEX_NONE; SecretDoorShotTime=-1.f;
    IntentionalPlatform=IntentionalApproach=IntentionalPlatformFrom=INDEX_NONE;
    TeleportReceiptSequence=0;
    if (Teleports && Teleports->GetServer() && ClientEntity>0 && Path.Links.ContainsByPredicate([&](int32 Edge) {
        return Graph.GetLinks().IsValidIndex(Edge) && Graph.GetLinks()[Edge].Type==2; }))
    {
        FQuakeCServer* ReceiptServer=Teleports->GetServer();
        ReceiptServer->EnableClientTriggerReceipts(ClientEntity);
        TeleportReceiptSequence=ReceiptServer->GetClientTriggerSequence(ClientEntity);
    }
    bActiveSwimRecovery=PendingSwimRecoveryNode==Start;
    ActiveSwimRecovery=bActiveSwimRecovery ? PendingSwimRecovery : FQuakeBotWalkProbe::FSwimPrediction();
    ActiveScoutedSwim=FQuakeBotWalkProbe::FSwimPrediction(); ActiveSwimEdge=PreparingSwimEdge=ArrivedSwimNode=INDEX_NONE;
    bPreparingSwim=false;
    bDirectStart=bPendingDirectStart; bAlternateStart=bPendingAlternateStart; PreparingWalkEdge=INDEX_NONE; bFinalPickupApproach=false;
    PassRefusedNode=INDEX_NONE; DoorWait=INDEX_NONE; bFinalSwim=false;
    return true;
}

bool FQuakeBotNavigator::SetGoalViaPlatform(const FVector& Origin,int32 Link,const FQuakeCHullTrace& Trace,FString& Error)
{
    Error.Reset();
    if (!Platforms || !Graph.GetLinks().IsValidIndex(Link) || Graph.GetLinks()[Link].Type!=6) return false;
    int32 From=INDEX_NONE;
    for (int32 Node=0; Node<Graph.GetNodes().Num(); ++Node)
        if (Link>=Graph.GetNodes()[Node].FirstLink && Link<Graph.GetNodes()[Node].FirstLink+Graph.GetNodes()[Node].LinkCount)
        { From=Node; break; }
    const int32 To=Graph.GetLinks()[Link].Target;
    if (From==INDEX_NONE || !Fit.NodeClear.IsValidIndex(To) || !Fit.NodeClear[To]) return false;
    int32 Approach=INDEX_NONE;
    bool Prefix=SetGoal(Origin,From,Trace,Error) && !Path.Nodes.IsEmpty() && Path.Nodes.Last()==From;
    if (!Prefix)
    {
        // Imported files often put the lift's source on the deck and its
        // entry in traversal point zero. A deliberate ride is one continuous
        // action through that transit point, rather than a stopping goal
        // inside a conservatively classified no-return doorway.
        const auto& Lift=Graph.GetLinks()[Link];
        if (!Graph.GetTraversals().IsValidIndex(Lift.Traversal)) return false;
        const FVector Entry=Graph.GetTraversals()[Lift.Traversal].Points[0];
        for (int32 Node=0; Node<Graph.GetNodes().Num() && !Prefix; ++Node)
        {
            const auto& Source=Graph.GetNodes()[Node];
            if (!Fit.NodeClear[Node] || FVector::DistSquared(Source.Origin,Entry)>32.0*32.0) continue;
            for (int32 Edge=Source.FirstLink; Edge<Source.FirstLink+Source.LinkCount; ++Edge)
            {
                if (Graph.GetLinks()[Edge].Type!=0 || Graph.GetLinks()[Edge].Target!=From) continue;
                if (!SetGoal(Origin,Node,Trace,Error)) continue;
                bool Clear=false; if (!CheckLink(Node,Edge,Trace,Clear,Error,true)) return false;
                if (!Clear) continue;
                Approach=Edge; Prefix=true; break;
            }
        }
    }
    if (!Prefix) return false;
    bool Allowed=false;
    if (!CheckLink(From,Link,Trace,Allowed,Error,true) || !Allowed) return false;
    if (Approach!=INDEX_NONE)
    {
        Path.Cost+=FVector::Distance(Graph.GetNodes()[Path.Nodes.Last()].Origin,Graph.GetNodes()[From].Origin);
        Path.Links.Add(Approach); Path.Nodes.Add(From);
    }
    Path.Cost+=FVector::Distance(Graph.GetNodes()[From].Origin,Graph.GetNodes()[To].Origin);
    Path.Links.Add(Link); Path.Nodes.Add(To); bHasFinalPoint=false;
    IntentionalPlatform=Link; IntentionalApproach=Approach; IntentionalPlatformFrom=From;
    return true;
}

bool FQuakeBotNavigator::IsIntentionalPlatformStep(int32 Edge,int32 Step,const FVector& Origin) const
{
    if (!Platforms || !Graph.GetNodes().IsValidIndex(IntentionalPlatformFrom) ||
        (Edge!=IntentionalPlatform && !(Edge==IntentionalApproach && Path.Links.IsValidIndex(Step) && Path.Links[Step]==IntentionalPlatform))) return false;
    FBox Deck; if (!Platforms->GetBounds(IntentionalPlatform,Deck)) return false;
    const bool Ready=FMath::Abs(Deck.Max.Z-Graph.GetNodes()[IntentionalPlatformFrom].Origin.Z)<=16;
    const bool OnDeck=Origin.X>=Deck.Min.X+8 && Origin.X<=Deck.Max.X-8 && Origin.Y>=Deck.Min.Y+8 && Origin.Y<=Deck.Max.Y-8 &&
        FMath::Abs(Origin.Z-(Deck.Max.Z+23))<=16;
    return Ready || OnDeck;
}

bool FQuakeBotNavigator::PrepareSpecialLinks(const FQuakeCHullTrace& Trace,FString& Error)
{
    // Supply/cover ranking checks many goals against the same world. Keep
    // expensive fixed-endpoint validation for that batch, just like ordinary
    // sweeps. Traversal still rechecks the live world on every movement frame.
    Error.Reset();
    const int32 WalkCount=SharedNavigation ? SharedNavigation->GetScoutedWalks(Graph).Num() : 0;
    const float Time=Trace.GetServer().GetTime();
    const uint64 Revision=Trace.GetWorldRevision(),Generation=ClientEntity>0 ? Trace.GetServer().GetHost().GetEntityGeneration(ClientEntity) : 0;
    const bool bReuse=bRecoveryBatch && OrdinaryBatchTrace==&Trace && OrdinaryBatchTime==Time && OrdinaryBatchRevision==Revision &&
        OrdinaryBatchGeneration==Generation && OrdinaryBatchNodes==Graph.GetNodes().Num() && OrdinaryBatchState.Num()==Graph.GetLinks().Num() &&
        SpecialLinkState.Num()==Graph.GetLinks().Num() && ScoutedWalkState.Num()==WalkCount;
    if (!bReuse)
    {
        SpecialLinkState.Init(2,Graph.GetLinks().Num()); ScoutedWalkState.Init(2,WalkCount);
        LiveTriggerTrace=nullptr; CachedGeneratedTrace=nullptr; BatchSwimChecks.Reset();
    }
    if (!bRecoveryBatch) ResetOrdinaryBatch();
    else if (!bReuse)
    {
        OrdinaryBatchState.Init(2,Graph.GetLinks().Num()); OrdinaryBatchTrace=&Trace; OrdinaryBatchTime=Time;
        OrdinaryBatchRevision=Revision; OrdinaryBatchGeneration=Generation; OrdinaryBatchNodes=Graph.GetNodes().Num();
    }
    if ((bAllowDrops || bAllowJumps || bAllowTolerantWalks || Platforms) && ClientEntity<=0)
    { Error=TEXT("Special-link planning requires an owned client"); return false; }
    if (Fit.bGenerated && (!bRecoveryBatch || CachedGeneratedTrace!=&Trace))
    {
        CachedGeneratedTrace=nullptr;
        if (!StartRecoveryServer || (SharedNavigation ? !SharedNavigation->Capture(*StartRecoveryServer,Graph,Error) :
            !FQuakeBotWalkProbe::CaptureUnsafeTriggerBounds(*StartRecoveryServer,GeneratedTriggers,Error)))
        { if (Error.IsEmpty()) Error=TEXT("Generated navigation requires live trigger checks"); return false; }
        if (SharedNavigation) GeneratedTriggers=SharedNavigation->GetTriggers();
        if (!Trace.CaptureSolidBounds(ClientEntity,GeneratedSolids,Error)) return false;
        if (bRecoveryBatch) CachedGeneratedTrace=&Trace;
    }
    return true;
}

bool FQuakeBotNavigator::IsSimulatedPathClear(int32 LinkIndex,const FQuakeCHullTrace& Trace,bool& bClear,FString& Error) const
{
    // The prediction was screened against triggers as the map stood when it
    // spawned. Triggers are created, moved and reenabled later (a door's field
    // appears after that screen), so check the ones that exist now.
    bClear=false; const FBox& Bounds=Fit.SimulatedWalkBounds[LinkIndex]; FQuakeCServer& Server=Trace.GetServer();
    TArray<int32,TInlineAllocator<8>> Unchanged;
    const int32 Required=Fit.RequiredWalkSupport.IsValidIndex(LinkIndex) ? Fit.RequiredWalkSupport[LinkIndex] : INDEX_NONE;
    if (Required!=INDEX_NONE)
    {
        if (!Fit.WalkSupports.IsValidIndex(Required)) return true;
        bool bCurrent=false;
        if (!FQuakeBotGeneratedNav::IsSupportCurrent(Server,Trace,Fit.WalkSupports[Required],bCurrent,Error)) return false;
        if (!bCurrent) return true;
        Unchanged.Add(Fit.WalkSupports[Required].Entity);
        // These links explicitly depend on a live floor; do not let an
        // unchanged server clock hide a changed floor or nearby trigger.
        LiveTriggerTrace=nullptr;
    }
    bool bNoTrigger=false; int32 Boarding=0,Lift=0;
    if (Graph.GetLinks().IsValidIndex(LinkIndex) && Graph.GetLinks()[LinkIndex].Type==0 &&
        !GetBoardingTrigger(Graph.GetLinks()[LinkIndex].Target,Trace,Boarding,Error,&Lift)) return false;
    // Boarding starts the lift, so the deck the walk ends on may be moving.
    if (Lift>Trace.GetServer().GetMaxClients()) Unchanged.Add(Lift);
    // A walk into a teleporter's entry crosses its trigger by design.
    int32 TransitEdge=INDEX_NONE,TransitTrigger=0;
    if (Graph.GetLinks().IsValidIndex(LinkIndex) && Graph.GetLinks()[LinkIndex].Type==0)
        GetTeleportTransit(Graph.GetLinks()[LinkIndex].Target,Trace,TransitEdge,TransitTrigger);
    TArray<int32,TInlineAllocator<2>> Own;
    if (Boarding) Own.Add(Boarding);
    if (TransitTrigger) Own.Add(TransitTrigger);
    if (!IsBoxClearOfTriggers(Bounds,Trace,bNoTrigger,Error,TConstArrayView<int32>(Own))) return false;
    if (!bNoTrigger) return true;
    // The prediction already moved against these brushes where they stand;
    // any other solid in the conservative path box blocks it.
    if (Fit.SimulatedBrushes.IsValidIndex(LinkIndex))
        for (const auto& Brush : Fit.SimulatedBrushes[LinkIndex])
            if (FQuakeBotNavigation::IsKnownBrushUnchanged(Server,Brush)) Unchanged.Add(Brush.Entity);
    // A door this walk opens by walking at it may stand in its path, closed
    // or moving, for as long as a touch still opens it.
    if (Fit.OpeningDoors.IsValidIndex(LinkIndex))
        for (const auto& Door : Fit.OpeningDoors[LinkIndex])
        {
            if (!FQuakeBotNavigation::IsOpeningDoorCurrent(Server,Door)) return true;
            Unchanged.Add(Door.Entity);
        }
    bool bBlocked=false;
    if (!Trace.HasSolidEntityInBox(Bounds,ClientEntity,bBlocked,Error,TConstArrayView<int32>(Unchanged))) return false;
    bClear=!bBlocked; return true;
}

bool FQuakeBotNavigator::CaptureLiveTriggers(const FQuakeCHullTrace& Trace,FString& Error) const
{
    // Nothing runs QuakeC between bot thinks, so a capture holds for the
    // server frame it was taken in, unless a caller asks for a fresh one.
    const float Now=Trace.GetServer().GetTime();
    if (LiveTriggerTrace==&Trace && LiveTriggerTime==Now) return true;
    // Judge which triggers a walk may cross on the same cadence as the bounds
    // themselves, so a live check agrees with the screen that admitted the
    // link. A door's field appears after the screen ran, and what a trigger
    // fires can change, so this is recaptured rather than remembered.
    if (!FQuakeBotButtons::CaptureWalkingTriggers(Trace.GetServer(),LiveTriggers,LiveTriggerEntities,LiveClosingTriggers,Error)) return false;
    LiveTriggerTrace=&Trace; LiveTriggerTime=Now; return true;
}

bool FQuakeBotNavigator::CaptureBatchSolids(const FQuakeCHullTrace& Trace) const
{
    // Only worth asking inside a planning batch. One search sweeps hundreds of
    // edges, so one capture of the world's movable solids pays for itself many
    // times over; a lone check outside a batch would pay for the capture and
    // save one sweep. The capture is taken on the same terms as the live
    // triggers beside it, and a batch starts by discarding both, because the
    // world can gain a blocker without the server's clock moving.
    if (!bRecoveryBatch) return false;
    const float Now=Trace.GetServer().GetTime();
    if (BatchSolidTrace!=&Trace || BatchSolidTime!=Now)
    {
        FString Ignored;
        if (ClientEntity<=0 || !Trace.CaptureSolidBounds(ClientEntity,BatchSolids,Ignored))
        { BatchSolidTrace=nullptr; return false; }
        BatchSolidTrace=&Trace; BatchSolidTime=Now;
    }
    return true;
}

bool FQuakeBotNavigator::IsSweptBoxClearOfSolids(const FVector& From,const FVector& To,const FQuakeCHullTrace& Trace) const
{
    if (!CaptureBatchSolids(Trace)) return false;
    FBox Swept(ForceInit);
    for (const FVector& Point : {From,To}) { Swept+=Point+FVector(-16,-16,-24); Swept+=Point+FVector(16,16,32); }
    for (const FBox& Box : BatchSolids) if (Swept.Intersect(Box)) return false;
    return true;
}

bool FQuakeBotNavigator::IsBoxClearOfTriggers(const FBox& Box,const FQuakeCHullTrace& Trace,bool& bClear,FString& Error,
    TConstArrayView<int32> OwnTriggers) const
{
    // The triggers of a device a walk leads to are its destination, not a
    // hazard; they are recognized by edict, never by matching bounds.
    bClear=false;
    if (!CaptureLiveTriggers(Trace,Error)) return false;
    FQuakeCServer& Server=Trace.GetServer(); const auto& Program=Server.GetProgram();
    const int32 Teledeath=Program.FindFunction(TEXT("tdeath_touch")); FQuakeCDefinition Owner,Touch;
    const bool bOwnerFields=Program.FindField(TEXT("owner"),Owner) && Program.FindField(TEXT("touch"),Touch);
    for (int32 I=0; I<LiveTriggers.Num(); ++I)
    {
        if (!Box.Intersect(LiveTriggers[I]) || OwnTriggers.Contains(LiveTriggerEntities[I])) continue;
        // A spawn or teleport leaves a short-lived teledeath around the arriving
        // player; stock tdeath_touch returns at once for its owner, so this
        // client's own is harmless to it. Anyone else's still telefrags.
        if (Teledeath>0 && bOwnerFields && ClientEntity>0)
        {
            uint32 OwnerWord=0,TouchWord=0;
            if (!Server.GetHost().ReadEntityField(LiveTriggerEntities[I],Owner.Offset,1,&OwnerWord,Error) ||
                !Server.GetHost().ReadEntityField(LiveTriggerEntities[I],Touch.Offset,1,&TouchWord,Error)) return false;
            if (OwnerWord==static_cast<uint32>(ClientEntity) && TouchWord==static_cast<uint32>(Teledeath)) continue;
        }
        return true;
    }
    bClear=true; return true;
}

bool FQuakeBotNavigator::IsSegmentOpen(const FVector& Start,const FVector& End,const FQuakeCHullTrace& Trace,bool& bOpen,FString& Error,
    TConstArrayView<int32> OwnTriggers) const
{
    // A player hull's straight walk against what is there now: live entities
    // through the hull sweep, and unsafe triggers through its swept box.
    bOpen=false; const auto [Mins,Maxs]=Trace.StandingHull(); FQuakeCTraceResult Hit;
    if (!Trace.TraceEntityHull(Start,End,Mins,Maxs,0,ClientEntity,Hit,Error)) return false;
    if (Hit.bStartSolid || Hit.bAllSolid || Hit.Fraction<1.f) return true;
    FBox Swept(ForceInit); Swept+=Start+Mins; Swept+=Start+Maxs; Swept+=End+Mins; Swept+=End+Maxs;
    return IsBoxClearOfTriggers(Swept,Trace,bOpen,Error,OwnTriggers);
}

bool FQuakeBotNavigator::CheckWalkingTriggers(const FVector& From,const FVector& To,const FQuakeCHullTrace& Trace,
    bool& bClear,FString& Error,TConstArrayView<int32> OwnTriggers) const
{
    bClear=false;
    if (!bRecoveryBatch) LiveTriggerTrace=nullptr;
    if (!CaptureLiveTriggers(Trace,Error)) return false;
    FBox Swept(ForceInit);
    for (const FVector& Point : {From,To}) { Swept+=Point+FVector(-16,-16,-24); Swept+=Point+FVector(16,16,32); }
    TArray<int32,TInlineAllocator<8>> Openers;
    Openers.Append(OwnTriggers.GetData(),OwnTriggers.Num());
    for (int32 I=0; I<LiveTriggers.Num(); ++I)
    {
        if (!Swept.Intersect(LiveTriggers[I])) continue;
        // The capture left out every trigger safe to cross anywhere, judged
        // on the same server frame, so of these only those it found safe away
        // from a closing passage can be: crossable, but not by a walk through
        // the passage the trigger shuts, which fires the door into itself.
        // The sweeps come from the capture beside these bounds, so this
        // agrees with the screen that admitted the link.
        if (const TArray<FBox>* Closing=LiveClosingTriggers.Find(LiveTriggerEntities[I]))
            if (!Closing->ContainsByPredicate([&](const FBox& Box) { return Swept.Intersect(Box); }))
                Openers.Add(LiveTriggerEntities[I]);
    }
    return IsBoxClearOfTriggers(Swept,Trace,bClear,Error,TConstArrayView<int32>(Openers));
}

bool FQuakeBotNavigator::CheckDirectWalk(const FVector& From,const FVector& To,const FQuakeCHullTrace& Trace,
    bool& bClear,FString& Error,bool bAllowDoor,double PickupRadius,TConstArrayView<int32> OwnTriggers) const
{
    bClear=false; FQuakeCTraceResult Hit;
    const auto [Mins,Maxs]=Trace.StandingHull();
    if (ClientEntity>0 ? !Trace.TraceEntityHull(From,To,Mins,Maxs,0,ClientEntity,Hit,Error) :
        !Trace.TraceWorldHull(From,To,Mins,Maxs,Hit,Error)) return false;
    if ((Hit.bStartSolid || Hit.bAllSolid) && !bAllowDoor) return true;
    if (Hit.bStartSolid || Hit.bAllSolid)
    {
        // A node set in a doorway sits inside the closed door. The fit
        // judged the walk against the world alone, and a door that opens as
        // a player walks at it is in the way only until then.
        FQuakeBotNavigation::FAutomaticDoor Door; bool bAutomatic=false;
        if (Hit.HitEntity<=Trace.GetServer().GetMaxClients()) return true;
        if (!FQuakeBotNavigation::InspectAutomaticDoor(Trace.GetServer(),Hit.HitEntity,Door,bAutomatic,Error)) return false;
        if (!bAutomatic) return true;
        const int32 Excused[]={Hit.HitEntity}; FQuakeCTraceResult Past;
        bool bBlocked=false; FBox Swept(ForceInit); Swept+=From+Mins; Swept+=From+Maxs; Swept+=To+Mins; Swept+=To+Maxs;
        if (!Trace.HasSolidEntityInBox(Swept,ClientEntity>0 ? ClientEntity : 1,bBlocked,Error,TConstArrayView<int32>(Excused))) return false;
        if (!Trace.TraceWorldHull(From,To,Mins,Maxs,Past,Error)) return false;
        if (bBlocked || Past.bStartSolid || Past.bAllSolid || Past.Fraction<1.f) return true;
        return CheckWalkingTriggers(From,To,Trace,bClear,Error,OwnTriggers);
    }
    if (Hit.Fraction>=1.f) return CheckWalkingTriggers(From,To,Trace,bClear,Error,OwnTriggers);
    if (PickupRadius>0 && FVector::DistSquared2D(Hit.EndPosition,To)<=PickupRadius*PickupRadius && FMath::Abs(Hit.EndPosition.Z-To.Z)<=24.0)
    {
        FQuakeCTraceResult Sight;
        if (ClientEntity>0 ? !Trace.TraceEntityHull(Hit.EndPosition,To,FVector::ZeroVector,FVector::ZeroVector,0,ClientEntity,Sight,Error) :
            !Trace.TraceWorldHull(Hit.EndPosition,To,FVector::ZeroVector,FVector::ZeroVector,Sight,Error)) return false;
        if (!Sight.bStartSolid && !Sight.bAllSolid && Sight.Fraction>=1.f) return CheckWalkingTriggers(From,To,Trace,bClear,Error,OwnTriggers);
    }
    if (bAllowDoor && Hit.HitEntity>Trace.GetServer().GetMaxClients())
    {
        auto& Server=Trace.GetServer(); FQuakeCDefinition Class; uint32 Word=0;
        if (Server.GetHost().IsAlive(Hit.HitEntity) && Server.GetProgram().FindField(TEXT("classname"),Class))
        {
            if (!Server.GetHost().ReadEntityField(Hit.HitEntity,Class.Offset,1,&Word,Error)) return false;
            bClear=Word<=MAX_int32 && QuakeBotDevices::IsDoor(Server.GetRuntime().GetString(static_cast<int32>(Word)));
            if (bClear) return CheckWalkingTriggers(From,To,Trace,bClear,Error,OwnTriggers);
        }
    }
    return true;
}

bool FQuakeBotNavigator::CheckOpenRun(const FVector& From,const FVector& To,const FQuakeCHullTrace& Trace,bool& bClear,FString& Error) const
{
    // An open sweep says nothing is in the way, not that there is anything
    // to stand on: the hull crosses a pit as freely as a floor. A link earns
    // its place in the graph by being walked in simulation, and a run that
    // leaves the links has to earn the same thing here. Follow the ground
    // under the sweep a half-hull at a time and refuse a stride that would
    // drop or climb further than the native 18-unit step, land on a slope
    // too steep to stand on, or put the feet in liquid.
    if (!CheckDirectWalk(From,To,Trace,bClear,Error)) return false;
    if (!bClear) return true;
    bClear=false;
    const auto [Mins,Maxs]=Trace.StandingHull();
    const FVector Span=To-From;
    const int32 Strides=FMath::Max(1,FMath::CeilToInt32(Span.Size2D()/16.0));
    double Floor=From.Z;
    for (int32 Stride=0; Stride<=Strides; ++Stride)
    {
        const FVector Point=From+Span*(double(Stride)/Strides);
        const FVector Bottom(Point.X,Point.Y,FMath::Min(Point.Z,Floor)-18.5);
        FQuakeCTraceResult Ground;
        if (ClientEntity>0 ? !Trace.TraceEntityHull(Point,Bottom,Mins,Maxs,0,ClientEntity,Ground,Error) :
            !Trace.TraceWorldHull(Point,Bottom,Mins,Maxs,Ground,Error)) return false;
        if (Ground.bStartSolid || Ground.bAllSolid || Ground.Fraction>=1.f || Ground.PlaneNormal.Z<.7 ||
            FMath::Abs(Ground.EndPosition.Z-Floor)>18.5) return true;
        Floor=Ground.EndPosition.Z;
        int32 Feet=0;
        if (!Trace.PointContents(FVector(Point.X,Point.Y,Floor-23.0),Feet,Error)) return false;
        if (Feet!=-1) return true;
    }
    bClear=true; return true;
}

bool FQuakeBotNavigator::CheckWalkingStep(const FVector& Origin,const FVector& Target,const FQuakeCHullTrace& Trace,
    bool& bClear,FString& Error,double PickupRadius,TConstArrayView<int32> OwnTriggers) const
{
    bClear=false;
    // Committed airborne movement and swimming have their own predictors.
    if (ClientEntity>0)
    {
        FVector Velocity; int32 Flags=0,Water=0;
        if (!ReadSwimState(Trace.GetServer(),ClientEntity,Velocity,Flags,Water,Error)) return false;
        if (Water>=2 || !(Flags&512) || (Flags&2048)) { bClear=true; return true; }
    }
    const FVector Delta=Target-Origin;
    const double Fraction=FMath::Min(1.0,16.0/FMath::Max(Delta.Size2D(),.001));
    FVector End=Origin+Delta*Fraction;
    // A step climbs no more than the native 18 units, however open the air
    // above: on dm3's generated navigation a bot fallen to (320, -592, -16)
    // took as its first point the floor 112 units over it, past the lip of
    // the ledge it fell from, and walked at the wall under that ledge
    // until it gave up the route.
    if (End.Z-Origin.Z>18.0) End.Z=Origin.Z;
    if (!CheckDirectWalk(Origin,End,Trace,bClear,Error,false,0.0,OwnTriggers)) return false;
    if (bClear) return true;
    if (PickupRadius>0)
    {
        if (!CheckDirectWalk(Origin,Target,Trace,bClear,Error,false,PickupRadius,OwnTriggers)) return false;
        if (bClear) return true;
    }
    // A low stair is not a wall. Require the native 18-unit step's up/across
    // sweeps and a real support at its far end, rather than raising through it.
    const FVector Up=Origin+FVector(0,0,18),Across(End.X,End.Y,Up.Z);
    if (!CheckDirectWalk(Origin,Up,Trace,bClear,Error,false,0.0,OwnTriggers)) return false;
    if (!bClear) return true;
    if (!CheckDirectWalk(Up,Across,Trace,bClear,Error,false,0.0,OwnTriggers)) return false;
    if (!bClear) return true;
    FQuakeCTraceResult Floor; const FVector Down(End.X,End.Y,Origin.Z-18);
    const auto [Mins,Maxs]=Trace.StandingHull();
    if (ClientEntity>0 ? !Trace.TraceEntityHull(Across,Down,Mins,Maxs,0,ClientEntity,Floor,Error) :
        !Trace.TraceWorldHull(Across,Down,Mins,Maxs,Floor,Error)) return false;
    bClear=!Floor.bStartSolid && !Floor.bAllSolid && Floor.Fraction<1.f && Floor.PlaneNormal.Z>=.7 &&
        FMath::Abs(Floor.EndPosition.Z-Origin.Z)<=18.01;
    return true;
}

bool FQuakeBotNavigator::IsApproachBlocked(const FVector& From,const FVector& To,float Time) const
{
    return FailedApproaches.ContainsByPredicate([&](const FFailedApproach& Failure) {
        return Time>=Failure.Last && Time<Failure.RetryAt && FVector::DistSquared(From,Failure.From)<=64.0*64.0 && To.Equals(Failure.To,1.0);
    });
}

void FQuakeBotNavigator::MarkApproachBlocked(const FVector& From,const FVector& To,float Time)
{
    if (!FMath::IsFinite(Time)) return;
    for (auto& Failure : FailedApproaches)
        if (FVector::DistSquared(From,Failure.From)<=64.0*64.0 && To.Equals(Failure.To,1.0))
        {
            if (Time>=Failure.Last && Time-Failure.Last<.25f) return;
            Failure.Count=Time<Failure.Last || Time-Failure.Last>30.f ? 1 : FMath::Min(Failure.Count+1,4);
            Failure.Last=Time; Failure.RetryAt=Time+float(1<<Failure.Count); return;
        }
    if (FailedApproaches.Num()>=32) FailedApproaches.RemoveAt(0);
    FailedApproaches.Add({From,To,Time,Time+2.f,1});
}

bool FQuakeBotNavigator::IsWaitingForDoor(const FVector& Origin,const FVector& Target,const FQuakeCHullTrace& Trace,bool& bWait,FString& Error)
{
    // Running at a door that opens on approach meets it while it is still
    // rising: its field is sixty units out and a stock door moves at a
    // hundred units a second. A person keeps going and the door clears;
    // giving up the route there marked a working door as a blocked link.
    // Keep walking into it for a few seconds, which also keeps its field
    // touched, and give up only if it never moves out of the way.
    bWait=false;
    const FVector Delta=Target-Origin;
    const FVector Ahead=Origin+Delta.GetSafeNormal2D()*FMath::Min(Delta.Size2D(),24.0);
    FQuakeCTraceResult Hit;
    const auto [Mins,Maxs]=Trace.StandingHull();
    if (!Trace.TraceEntityHull(Origin,Ahead+FVector(0,0,Delta.Z>0 ? FMath::Min(Delta.Z,18.0) : 0.0),Mins,Maxs,0,ClientEntity,Hit,Error)) return false;
    if (Hit.HitEntity<=Trace.GetServer().GetMaxClients()) { DoorWait=INDEX_NONE; return true; }
    FQuakeBotNavigation::FAutomaticDoor Door; bool bAutomatic=false;
    if (!FQuakeBotNavigation::InspectAutomaticDoor(Trace.GetServer(),Hit.HitEntity,Door,bAutomatic,Error)) return false;
    if (!bAutomatic) { DoorWait=INDEX_NONE; return true; }
    const float Now=Trace.GetServer().GetTime();
    if (DoorWait!=Hit.HitEntity || Now<DoorWaitStart) { DoorWait=Hit.HitEntity; DoorWaitStart=Now; }
    bWait=Now-DoorWaitStart<=3.f; return true;
}

void FQuakeBotNavigator::StopBlockedWalk(const FVector& Origin,FQuakeCPlayerCommand& Command)
{
    LastRouteOrigin=Origin;
    if (RouteTrace) AbandonStuckRoute(RouteTrace->GetServer().GetTime());
    bRouteBlocked=true; Command.ForwardMove=Command.SideMove=Command.UpMove=0.f;
}

bool FQuakeBotNavigator::IsExitApproachOpen(int32 Node,int32 Edge,const FQuakeCHullTrace& Trace,bool& bOpen,FString& Error) const
{
    // Where a landing's way out begins, and whether the walk there is open now.
    // Device checks alone say the teleport or lift works, not that it can be
    // reached; a file drop's own traces start at its launch point.
    bOpen=true; const auto& Exit=Graph.GetLinks()[Edge]; const FVector Height(0,0,24),Start=Graph.GetNodes()[Node].Origin+Height;
    if (Fit.bGenerated) return true; // Generated teleports and lifts carry checked approach bounds.
    if (Exit.Type==0)
    {
        if (!Fit.WalkLinkClear[Edge] || (Fit.SecretDoors.IsValidIndex(Edge) && Fit.SecretDoors[Edge].Entity>0)) return true;
        int32 TransitEdge=INDEX_NONE,TransitTrigger=0;
        if (GetTeleportTransit(Exit.Target,Trace,TransitEdge,TransitTrigger))
        {
            const int32 Own[]={TransitTrigger};
            return IsSegmentOpen(Start,Graph.GetNodes()[Exit.Target].Origin+Height,Trace,bOpen,Error,Own);
        }
        return IsSegmentOpen(Start,Graph.GetNodes()[Exit.Target].Origin+Height,Trace,bOpen,Error);
    }
    if (Exit.Type==2)
    {
        FVector Entry,Destination; FBox Trigger(ForceInit); int32 TriggerEntity=0;
        if (!Teleports || !Teleports->GetEntry(Edge,Entry,&Destination,&Trigger,&TriggerEntity)) { bOpen=false; return true; }
        // Walk only until the player hull meets the trigger.
        const FVector Touch(FMath::Clamp(Start.X,Trigger.Min.X-16.0,Trigger.Max.X+16.0),FMath::Clamp(Start.Y,Trigger.Min.Y-16.0,Trigger.Max.Y+16.0),Start.Z);
        const int32 Own[]={TriggerEntity};
        return IsSegmentOpen(Start,Touch,Trace,bOpen,Error,Own);
    }
    if (Exit.Type==6)
    {
        int32 Platform=0; FBox Deck(ForceInit);
        if (!Platforms || !Platforms->GetPlatform(Edge,Platform,Deck) || !Graph.GetTraversals().IsValidIndex(Exit.Traversal)) { bOpen=false; return true; }
        // The lift's own touch triggers: stock plats spawn them with the plat as their enemy.
        TArray<int32,TInlineAllocator<2>> Own; FQuakeCServer& Server=Trace.GetServer(); auto& Host=Server.GetHost(); const auto& Program=Server.GetProgram();
        FQuakeCDefinition Enemy;
        if (Program.FindField(TEXT("enemy"),Enemy))
            for (int32 E=Server.GetMaxClients()+1; E<Host.GetEntityCount(); ++E)
            {
                if (!Host.IsAlive(E)) continue;
                uint32 EnemyWord=0; if (!Host.ReadEntityField(E,Enemy.Offset,1,&EnemyWord,Error)) return false;
                if (EnemyWord==static_cast<uint32>(Platform)) Own.Add(E);
            }
        return IsSegmentOpen(Start,Graph.GetTraversals()[Exit.Traversal].Points[1]+Height,Trace,bOpen,Error,Own);
    }
    if (Exit.Type==3 && Fit.DropLinkCandidate[Edge]==1)
    {
        // A drop with no traversal is taken from the node itself, so the
        // approach is already where the bot stands and needs no segment.
        if (!Graph.HasTraversal(Exit)) return true;
        return IsSegmentOpen(Start,Graph.GetTraversals()[Exit.Traversal].Points[1]+Height,Trace,bOpen,Error);
    }
    return true; // Simulated links and secret doors already check from the node, live.
}

bool FQuakeBotNavigator::HasUsableExit(int32 Node,const FQuakeCHullTrace& Trace,bool bRefresh,bool& bFound,FString& Error)
{
    // Jumps are not exits here: two ledges cannot vouch for each other.
    bFound=false; const auto& Source=Graph.GetNodes()[Node];
    for (int32 Edge=Source.FirstLink; Edge<Source.FirstLink+Source.LinkCount && !bFound; ++Edge)
    {
        const auto& Exit=Graph.GetLinks()[Edge];
        if (FQuakeBotNavigation::IsJumpLink(Exit.Type))
        {
            // Except where every jump was run in this very world, and to a place with a way on.
            if (Fit.bGenerated && Fit.JumpLinkCandidate[Edge]==2 && Graph.GetNodes()[Exit.Target].LinkCount>0 &&
                !LocalRouteFailures.IsBlocked(Edge,Trace.GetServer().GetTime())) bFound=true;
            continue;
        }
        if (bRefresh && SpecialLinkState.IsValidIndex(Edge)) SpecialLinkState[Edge]=2;
        bool bAllowed=false;
        if (!CheckLink(Node,Edge,Trace,bAllowed,Error)) return false;
        // CheckLink says a way out works; a landing's way out must also be
        // reachable from the landing now.
        if (bAllowed && !IsExitApproachOpen(Node,Edge,Trace,bAllowed,Error)) return false;
        bFound=bAllowed;
    }
    return true;
}

bool FQuakeBotNavigator::CheckLink(int32 From,int32 LinkIndex,const FQuakeCHullTrace& Trace,bool& bAllowed,FString& Error,bool bCommitted)
{
    bAllowed=false; const auto& Link=Graph.GetLinks()[LinkIndex];
    const float Time=Trace.GetServer().GetTime();
    if (LocalRouteFailures.IsBlocked(LinkIndex,Time) || (SharedNavigation && SharedNavigation->IsRouteBlocked(Graph,LinkIndex,Time))) return true;
    if (!Fit.NodeClear[Link.Target] || (!bCommitted && Fit.TrapLinks.IsValidIndex(LinkIndex) && Fit.TrapLinks[LinkIndex])) return true;
    if (Fit.RequiredWalkSupport.IsValidIndex(LinkIndex) && Fit.RequiredWalkSupport[LinkIndex]!=INDEX_NONE)
    {
        // Positive support validation precedes every cached result. A missing
        // floor is unsafe even though it no longer appears as an obstruction.
        if (Link.Type!=0 || !bAllowTolerantWalks || !Fit.NodeClear[From] || !StartRecoveryServer) return true;
        return IsSimulatedPathClear(LinkIndex,Trace,bAllowed,Error);
    }
    if (Fit.SecretDoors.IsValidIndex(LinkIndex) && Fit.SecretDoors[LinkIndex].Entity>0)
    {
        FVector Position;
        if (!SecretDoorPosition(LinkIndex,Position)) return true;
        bool bBlocked=false;
        if (!Trace.HasSolidEntityInBox(Fit.SecretDoors[LinkIndex].WalkBounds,ClientEntity,bBlocked,Error,Fit.SecretDoors[LinkIndex].Entity)) return false;
        bAllowed=!bBlocked; return true;
    }
    if (Link.Type==0 && Fit.WalkLinkClear[LinkIndex])
    {
        TArray<int32,TInlineAllocator<1>> Own; int32 TransitEdge=INDEX_NONE,TransitTrigger=0;
        if (GetTeleportTransit(Link.Target,Trace,TransitEdge,TransitTrigger))
        {
            bool bDevice=false;
            if (!CheckLink(Link.Target,TransitEdge,Trace,bDevice,Error)) return false;
            if (!bDevice) return true;
            Own.Add(TransitTrigger);
        }
        int32 Boarding=0; if (!GetBoardingTrigger(Link.Target,Trace,Boarding,Error)) return false;
        if (Boarding) Own.Add(Boarding);
        uint8& State=SpecialLinkState[LinkIndex];
        if (State!=2) { bAllowed=State==1; return true; }
        if (bRecoveryBatch && OrdinaryBatchState.IsValidIndex(LinkIndex) && OrdinaryBatchState[LinkIndex]!=2)
        { State=OrdinaryBatchState[LinkIndex]; bAllowed=State==1; return true; }
        // The original fit checks the BSP only. Players and brushes may have
        // moved into this ordinary edge since then. Doors retain their
        // conditional approach so the brain can activate their buttons.
        //
        // The sweep that asks this is the single largest cost in bot thinking:
        // one route search expands hundreds of edges and sweeps every one, 329
        // of them in a measured twelve-bot plan, which is the whole of the
        // spike a player feels as the mouse catching. The fit has already swept
        // this corridor against the world, so the only thing a fresh sweep can
        // find is something that has moved into it. When nothing solid lies in
        // the corridor's box at all, there is nothing to find, and the edge is
        // as clear as the fit left it. Triggers are not solid and are still
        // checked, by the box they always were.
        const FVector Head(0,0,24);
        const FVector Walk=Graph.GetNodes()[From].Origin+Head,Reach=Graph.GetNodes()[Link.Target].Origin+Head;
        if (IsSweptBoxClearOfSolids(Walk,Reach,Trace))
        {
            if (!CheckWalkingTriggers(Walk,Reach,Trace,bAllowed,Error,TConstArrayView<int32>(Own))) return false;
            State=bAllowed ? 1 : 0;
            if (bRecoveryBatch && OrdinaryBatchState.IsValidIndex(LinkIndex)) OrdinaryBatchState[LinkIndex]=State;
            return true;
        }
#if WITH_DEV_AUTOMATION_TESTS
        ++OrdinaryWalkProbeCount;
#endif
        if (!CheckDirectWalk(Walk,Reach,Trace,bAllowed,Error,true,0.0,TConstArrayView<int32>(Own))) return false;
        State=bAllowed ? 1 : 0;
        if (bRecoveryBatch && OrdinaryBatchState.IsValidIndex(LinkIndex)) OrdinaryBatchState[LinkIndex]=State;
        return true;
    }
    if (Link.Type==2)
    {
        FVector Entry,Destination; FBox Trigger(ForceInit);
        bAllowed=Teleports && Teleports->GetEntry(LinkIndex,Entry,&Destination,&Trigger);
        // Nor while it sets a player down in a burning pool.
        if (bAllowed)
        {
            bool bBurns=false;
            if (!FQuakeBotLedgeGuard::IsTeleportBurning(Trace.GetServer(),Trace,ClientEntity,Trigger,bBurns,Error)) return false;
            if (bBurns) { bAllowed=false; return true; }
        }
        if (bAllowed && Fit.bGenerated)
        {
            if (!Fit.GeneratedTeleportTriggers.IsValidIndex(LinkIndex) || !Fit.GeneratedTeleportDestinations.IsValidIndex(LinkIndex) ||
                !Trigger.Min.Equals(Fit.GeneratedTeleportTriggers[LinkIndex].Min,.01) ||
                !Trigger.Max.Equals(Fit.GeneratedTeleportTriggers[LinkIndex].Max,.01) ||
                !Destination.Equals(Fit.GeneratedTeleportDestinations[LinkIndex],.01)) { bAllowed=false; return true; }
            const FBox& Bounds=Fit.SimulatedWalkBounds[LinkIndex];
            int32 MatchingTriggers=0;
            for (const FBox& Box : GeneratedTriggers)
            {
                if (Box.Min.Equals(Trigger.Min,.01) && Box.Max.Equals(Trigger.Max,.01)) ++MatchingTriggers;
                else if (Bounds.Intersect(Box)) { bAllowed=false; break; }
            }
            if (MatchingTriggers!=1) bAllowed=false;
            if (bAllowed) for (const FBox& Box : GeneratedSolids) if (Bounds.Intersect(Box)) { bAllowed=false; break; }
        }
        return true;
    }
    if (Link.Type==7)
    {
        // The bound train still exists; where its deck is decides only when to board.
        FBox Deck; bAllowed=ReadTrainDeck(LinkIndex,Deck); return true;
    }
    if (Link.Type==6)
    {
        FBox Bounds;
        if (Fit.HarmfulLiquid.IsValidIndex(LinkIndex) && Fit.HarmfulLiquid[LinkIndex]) return true;
        bAllowed=Platforms && Platforms->GetBounds(LinkIndex,Bounds) && FMath::Abs(Bounds.Max.Z-Graph.GetNodes()[From].Origin.Z)<=16;
        if (bAllowed && Fit.bGenerated)
        {
            if (!Fit.GeneratedPlatforms.IsValidIndex(LinkIndex)) { bAllowed=false; return true; }
            const auto& Safety=Fit.GeneratedPlatforms[LinkIndex];
            if (!Safety.Approach.IsValid || !Safety.Exit.IsValid || !Safety.Ride.IsValid || !Safety.Trigger.IsValid)
            { bAllowed=false; return true; }
            int32 MatchingTriggers=0,MatchingSolids=0;
            for (const FBox& Box : GeneratedTriggers)
            {
                if (Box.Min.Equals(Safety.Trigger.Min,.01) && Box.Max.Equals(Safety.Trigger.Max,.01)) { ++MatchingTriggers; continue; }
                if (Safety.Approach.Intersect(Box) || Safety.Exit.Intersect(Box) || Safety.Ride.Intersect(Box)) { bAllowed=false; break; }
            }
            if (MatchingTriggers!=1) bAllowed=false;
            if (bAllowed) for (const FBox& Box : GeneratedSolids)
            {
                if (Box.Min.Equals(Bounds.Min,.01) && Box.Max.Equals(Bounds.Max,.01)) { ++MatchingSolids; continue; }
                if (Safety.Approach.Intersect(Box) || Safety.Exit.Intersect(Box) || Safety.Ride.Intersect(Box)) { bAllowed=false; break; }
            }
            if (MatchingSolids!=1) bAllowed=false;
        }
        return true;
    }
    const bool bTolerant=bAllowTolerantWalks && Link.Type==0 && Fit.TolerantWalkCandidate[LinkIndex] && Fit.NodeClear[From];
    const bool bJump=bAllowJumps && FQuakeBotNavigation::IsJumpLink(Link.Type) && Fit.JumpLinkCandidate[LinkIndex] && Graph.GetTraversals().IsValidIndex(Link.Traversal) &&
        (!Fit.SimulatedJumps.IsValidIndex(LinkIndex) || !Fit.SimulatedJumps[LinkIndex].bDouble || MayDoubleJump());
    const bool bDrop=bAllowDrops && Link.Type==3 && Fit.DropLinkCandidate[LinkIndex];
    if (!bTolerant && !bJump && !bDrop) return true;
    uint8& State=SpecialLinkState[LinkIndex];
    if (State!=2) { bAllowed=State==1; return true; }
#if WITH_DEV_AUTOMATION_TESTS
    ++SpecialLinkProbeCount;
#endif
    const auto [Mins,Maxs]=Trace.StandingHull();
    const FVector Height(0,0,24);
    auto Clear=[](const FQuakeCTraceResult& Hit) { return !Hit.bStartSolid && !Hit.bAllSolid && Hit.Fraction>=1.f; };
    if (bTolerant)
    {
        const FVector Raise(0,0,2),Start=Graph.GetNodes()[From].Origin+Height+Raise,End=Graph.GetNodes()[Link.Target].Origin+Height+Raise;
        FQuakeCTraceResult Hit;
        if (Fit.TolerantWalkCandidate[LinkIndex]>=4)
        {
            if (Fit.GeneratedWalk.IsValidIndex(LinkIndex) && Fit.GeneratedWalk[LinkIndex])
            {
                if (!StartRecoveryServer) return true;
                if (SharedNavigation)
                {
                    if (!SharedNavigation->IsTriggerClear(LinkIndex,Fit.SimulatedWalkBounds[LinkIndex])) { State=0; return true; }
                }
                else for (const FBox& Trigger : GeneratedTriggers)
                    if (Fit.SimulatedWalkBounds[LinkIndex].Intersect(Trigger)) { State=0; return true; }
                for (const FBox& Solid : GeneratedSolids)
                    if (Fit.SimulatedWalkBounds[LinkIndex].Intersect(Solid)) { State=0; return true; }
                bAllowed=true; State=1; return true;
            }
            if (!IsSimulatedPathClear(LinkIndex,Trace,bAllowed,Error)) return false;
        }
        else if (Fit.TolerantWalkCandidate[LinkIndex]==2)
        {
            const FVector Across(End.X,End.Y,Start.Z);
            FQuakeCTraceResult Down;
            if (!Trace.TraceEntityHull(Start,Across,Mins,Maxs,0,ClientEntity,Hit,Error) ||
                !Trace.TraceEntityHull(Across,End,Mins,Maxs,0,ClientEntity,Down,Error)) return false;
            bAllowed=Clear(Hit) && Clear(Down);
        }
        else
        {
            if (!Trace.TraceEntityHull(Start,End,Mins,Maxs,0,ClientEntity,Hit,Error)) return false;
            bAllowed=Clear(Hit);
        }
        if (bAllowed && Fit.TolerantWalkCandidate[LinkIndex]<4)
        {
            // Hull traces pass through triggers; check the ones there now
            // against everything these sweeps cover.
            FBox Swept(ForceInit); Swept+=Start+Mins; Swept+=Start+Maxs; Swept+=End+Mins; Swept+=End+Maxs;
            // A walk into a teleporter's entry or onto a lift's deck crosses its trigger by design.
            int32 TransitEdge=INDEX_NONE,TransitTrigger=0,Boarding=0;
            GetTeleportTransit(Link.Target,Trace,TransitEdge,TransitTrigger);
            if (!GetBoardingTrigger(Link.Target,Trace,Boarding,Error)) return false;
            TArray<int32,TInlineAllocator<2>> Own;
            if (TransitTrigger) Own.Add(TransitTrigger);
            if (Boarding) Own.Add(Boarding);
            if (!IsBoxClearOfTriggers(Swept,Trace,bAllowed,Error,TConstArrayView<int32>(Own))) return false;
        }
    }
    else if (bJump)
    {
        if (Fit.JumpLinkCandidate[LinkIndex]==2)
        {
            // A predicted jump is checked like other simulated links. Its
            // landing must also have a usable way out, or the bot is stranded.
            if (!Fit.SimulatedJumps.IsValidIndex(LinkIndex)) { State=0; return true; }
            if (!IsSimulatedPathClear(LinkIndex,Trace,bAllowed,Error)) return false;
            // The predicted path starts at the run-up; the walk there must be open too.
            if (bAllowed && !IsSegmentOpen(Graph.GetNodes()[From].Origin+Height,Fit.SimulatedJumps[LinkIndex].Runup,Trace,bAllowed,Error)) return false;
            if (bAllowed && !HasUsableExit(Link.Target,Trace,false,bAllowed,Error)) return false;
        }
        else
        {
            const auto& Jump=Graph.GetTraversals()[Link.Traversal];
            const FVector Takeoff=Jump.Points[1]+Height,End=Jump.Points[2]+Height;
            FQuakeCTraceResult Up,Across,Down;
            if (!Trace.TraceEntityHull(Takeoff,Takeoff+FVector(0,0,40),Mins,Maxs,0,ClientEntity,Up,Error) ||
                !Trace.TraceEntityHull(Takeoff+FVector(0,0,40),End+FVector(0,0,40),Mins,Maxs,0,ClientEntity,Across,Error) ||
                !Trace.TraceEntityHull(End+FVector(0,0,40),End,Mins,Maxs,0,ClientEntity,Down,Error)) return false;
            bAllowed=Clear(Up) && Clear(Across) && Clear(Down);
        }
    }
    else
    {
        if (Fit.DropLinkCandidate[LinkIndex]==2)
        {
            if (!IsSimulatedPathClear(LinkIndex,Trace,bAllowed,Error)) return false;
        }
        else
        {
            const FVector Launch=Graph.GetDropLaunch(Link,Graph.GetNodes()[From].Origin)+Height,
                End=Graph.GetDropLanding(Link)+Height,AboveEnd(End.X,End.Y,Launch.Z);
            FQuakeCTraceResult Across,Down;
            if (!Trace.TraceEntityHull(Launch,AboveEnd,Mins,Maxs,0,ClientEntity,Across,Error) ||
                !Trace.TraceEntityHull(AboveEnd,End,Mins,Maxs,0,ClientEntity,Down,Error)) return false;
            bAllowed=Clear(Across) && Clear(Down);
        }
    }
    State=bAllowed ? 1 : 0; return true;
}

// Overlay IDs are negative (INDEX_NONE remains reserved), leaving the graph's
// immutable link indices and existing paths untouched as candidates arrive.
bool FQuakeBotNavigator::CheckScoutedWalk(int32 Index,const FQuakeCHullTrace& Trace,bool& bAllowed,FString& Error)
{
    bAllowed=false;
    if (!SharedNavigation || !StartRecoveryServer || ClientEntity<=0 || !ScoutedWalkState.IsValidIndex(Index)) return true;
    const auto& Walks=SharedNavigation->GetScoutedWalks(Graph);
    if (!Walks.IsValidIndex(Index) || !Fit.NodeClear.IsValidIndex(Walks[Index].From) || !Fit.NodeClear[Walks[Index].From] ||
        !Fit.NodeClear.IsValidIndex(Walks[Index].To) || !Fit.NodeClear[Walks[Index].To]) return true;
    if (StartRecoveryServer->GetTime()<Walks[Index].RetryAt || LocalRouteFailures.IsBlocked(-Index-2,StartRecoveryServer->GetTime())) return true;
    uint8& State=ScoutedWalkState[Index];
    if (State!=2) { bAllowed=State==1; return true; }
    if (!CheckScoutedWalkLive(Index,Trace,bAllowed,Error)) return false;
    State=bAllowed ? 1 : 0; return true;
}

bool FQuakeBotNavigator::CheckScoutedWalkLive(int32 Index,const FQuakeCHullTrace& Trace,bool& bAllowed,FString& Error) const
{
#if WITH_DEV_AUTOMATION_TESTS
    ++ScoutedWalkProbeCount;
#endif
    bAllowed=false;
    if (!SharedNavigation || !StartRecoveryServer || ClientEntity<=0) return true;
    const auto& Walks=SharedNavigation->GetScoutedWalks(Graph);
    if (!Walks.IsValidIndex(Index) || !Fit.NodeClear.IsValidIndex(Walks[Index].From) || !Fit.NodeClear[Walks[Index].From] ||
        !Fit.NodeClear.IsValidIndex(Walks[Index].To) || !Fit.NodeClear[Walks[Index].To] ||
        StartRecoveryServer->GetTime()<Walks[Index].RetryAt) return true;
    if (Walks[Index].Kind==EQuakeBotNavTraversal::Swim) return CheckScoutedSwim(Index,Trace,bAllowed,Error);
    if (!SharedNavigation->Capture(*StartRecoveryServer,Graph,Error)) return false;
    // The simulated bounds enclose its sampled hull. Screen a larger box so
    // the real hull and a frame of travel remain covered while its center is
    // within those original bounds.
    const FBox SafetyBounds=Walks[Index].Bounds.ExpandBy(64);
    for (const FBox& Trigger : SharedNavigation->GetTriggers())
        if (SafetyBounds.Intersect(Trigger)) return true;
    // A planning batch asks this of many walks on one frame, so it reads the
    // batch's capture of the same solids. A box the live query would refuse
    // still goes to it, for its error; so does a failed capture, since the
    // capture rejects any bad solid where the query stops at the first hit.
    bool bBlocked=false;
    if (SafetyBounds.IsValid && !SafetyBounds.Min.ContainsNaN() && !SafetyBounds.Max.ContainsNaN() && CaptureBatchSolids(Trace))
        bBlocked=BatchSolids.ContainsByPredicate([&](const FBox& Box) { return SafetyBounds.Intersect(Box); });
    else if (!Trace.HasSolidEntityInBox(SafetyBounds,ClientEntity,bBlocked,Error)) return false;
    bAllowed=!bBlocked; return true;
}

bool FQuakeBotNavigator::CacheScoutedSwim(int32 Index,const FQuakeCHullTrace& Trace,FString& Error) const
{
    const auto& Walks=SharedNavigation->GetScoutedWalks(Graph);
    if (!Walks.IsValidIndex(Index) || Walks[Index].Kind!=EQuakeBotNavTraversal::Swim ||
        !Fit.NodeClear[Walks[Index].From] || !Fit.NodeClear[Walks[Index].To] ||
        StartRecoveryServer->GetTime()<Walks[Index].RetryAt || SwimPlanCache.Contains(Index) || AttemptedSwimProbes.Contains(Index)) return true;
    AttemptedSwimProbes.Add(Index); ++SwimProbeCount;
    FQuakeBotWalkProbe::FSwimPrediction Prediction; bool bPredicted=false;
    if (!FQuakeBotWalkProbe::PredictSwim(*StartRecoveryServer,Trace,ClientEntity,
        Graph.GetNodes()[Walks[Index].From].Origin+FVector(0,0,24),Graph.GetNodes()[Walks[Index].To].Origin+FVector(0,0,24),
        Prediction,bPredicted,Error)) return false;
    if (bPredicted)
    {
        if (SwimPlanOrder.Num()>=32) { SwimPlanCache.Remove(SwimPlanOrder[0]); SwimPlanOrder.RemoveAt(0); }
        SwimPlanOrder.Add(Index); SwimPlanCache.Add(Index,MoveTemp(Prediction));
    }
    return true;
}

bool FQuakeBotNavigator::CheckScoutedSwim(int32 Index,const FQuakeCHullTrace& Trace,bool& bAllowed,FString& Error) const
{
    bAllowed=false;
    constexpr int32 MaxFreshProbes=4,DeferredPerFrame=2;
    const float Time=StartRecoveryServer->GetTime();
    const uint64 Generation=StartRecoveryServer->GetHost().GetEntityGeneration(ClientEntity),Revision=Trace.GetWorldRevision();
    if (SwimPlanTrace!=&Trace || SwimPlanGeneration!=Generation || SwimPlanRevision!=Revision || Time<SwimProbeTime)
    {
        SwimPlanCache.Reset(); SwimPlanOrder.Reset(); DeferredSwimProbes.Reset(); AttemptedSwimProbes.Reset(); BatchSwimChecks.Reset(); SwimProbeTime=-1.f;
        SwimPlanTrace=&Trace; SwimPlanGeneration=Generation; SwimPlanRevision=Revision;
    }
    if (Time!=SwimProbeTime)
    {
        SwimProbeTime=Time; SwimProbeCount=0; AttemptedSwimProbes.Reset(); BatchSwimChecks.Reset();
        // Spend half the frame's budget on prior deferred work, so a row of
        // blocked early edges cannot starve later reachable swimming routes.
        const int32 Deferred=FMath::Min(DeferredPerFrame,DeferredSwimProbes.Num());
        for (int32 I=0; I<Deferred; ++I)
        {
            const int32 Edge=DeferredSwimProbes[0]; DeferredSwimProbes.RemoveAt(0);
            if (!CacheScoutedSwim(Edge,Trace,Error)) return false;
        }
    }
    if (!SwimPlanCache.Contains(Index))
    {
        if (AttemptedSwimProbes.Contains(Index)) return true;
        if (SwimProbeCount>=MaxFreshProbes)
        {
            if (DeferredSwimProbes.Num()<64) DeferredSwimProbes.AddUnique(Index);
            return true;
        }
        if (!CacheScoutedSwim(Index,Trace,Error)) return false;
    }
    if (const auto* Prediction=SwimPlanCache.Find(Index))
    {
        if (bRecoveryBatch)
            if (const bool* Cached=BatchSwimChecks.Find(Index)) { bAllowed=*Cached; return true; }
        if (!FQuakeBotWalkProbe::IsSwimPathClear(*StartRecoveryServer,Trace,ClientEntity,*Prediction,bAllowed,Error)) return false;
        if (bRecoveryBatch && BatchSwimChecks.Num()<64) BatchSwimChecks.Add(Index,bAllowed);
    }
    return true;
}

bool FQuakeBotNavigator::FindOverlayPath(int32 Start,int32 Goal,const FQuakeCHullTrace& Trace,FQuakeBotNavigation::FPath& Out,FString& Error)
{
    const auto& Nodes=Graph.GetNodes(); const auto& Links=Graph.GetLinks();
    const auto& Walks=SharedNavigation->GetScoutedWalks(Graph);
    if (!Nodes.IsValidIndex(Start) || !Nodes.IsValidIndex(Goal)) { Error=TEXT("Invalid navigation endpoint"); return false; }
    struct FQueueItem { double Cost; int32 Node; };
    struct FCompare { bool operator()(const FQueueItem& A,const FQueueItem& B) const { return A.Cost==B.Cost ? A.Node>B.Node : A.Cost>B.Cost; } };
    std::priority_queue<FQueueItem,std::vector<FQueueItem>,FCompare> Open;
    TArray<double> Distance; Distance.Init(TNumericLimits<double>::Max(),Nodes.Num());
    TArray<int32> Parent,ParentLink; Parent.Init(INDEX_NONE,Nodes.Num()); ParentLink.Init(INDEX_NONE,Nodes.Num());
    Distance[Start]=0; Open.push({0,Start});
    while (!Open.empty())
    {
        const FQueueItem Current=Open.top(); Open.pop();
        if (Current.Cost!=Distance[Current.Node]) continue;
        if (Current.Node==Goal) break;
        auto Relax=[&](int32 Target,int32 Edge,double Cost) {
            const double Next=Current.Cost+Cost;
            if (Next<Distance[Target]) { Distance[Target]=Next; Parent[Target]=Current.Node; ParentLink[Target]=Edge; Open.push({Next,Target}); }
        };
        const auto& Node=Nodes[Current.Node];
        for (int32 I=0; I<Node.LinkCount; ++I)
        {
            const int32 Edge=Node.FirstLink+I; bool Allowed=false;
            if (!CheckLink(Current.Node,Edge,Trace,Allowed,Error)) return false;
            if (Allowed) Relax(Links[Edge].Target,Edge,Graph.GetLinkCost(Current.Node,Edge)+
                RouteIntentMemory.Surcharge(Edge,Trace.GetServer().GetTime()));
        }
        int32 TransitEdge=INDEX_NONE,TransitTrigger=0;
        if (GetTeleportTransit(Current.Node,Trace,TransitEdge,TransitTrigger)) continue;
        for (int32 I : SharedNavigation->GetOutgoingScoutedWalks(Graph,Current.Node))
        {
            bool Allowed=false; if (!CheckScoutedWalk(I,Trace,Allowed,Error)) return false;
            if (Allowed) Relax(Walks[I].To,-I-2,FVector::Distance(Node.Origin,Nodes[Walks[I].To].Origin)+
                RouteIntentMemory.Surcharge(-I-2,Trace.GetServer().GetTime()));
        }
    }
    if (Distance[Goal]==TNumericLimits<double>::Max()) { Error=TEXT("Navigation goal is unreachable"); return false; }
    FQuakeBotNavigation::FPath Result; Result.Cost=Distance[Goal];
    for (int32 Node=Goal; Node!=Start; Node=Parent[Node]) { Result.Nodes.Add(Node); Result.Links.Add(ParentLink[Node]); }
    Result.Nodes.Add(Start); Algo::Reverse(Result.Nodes); Algo::Reverse(Result.Links); Out=MoveTemp(Result); return true;
}

bool FQuakeBotNavigator::SetGoal(const FVector& Origin,int32 Goal,const FQuakeCHullTrace& Trace,FString& Error)
{
    TRACE_CPUPROFILER_EVENT_SCOPE(QuakeBotPlanWalk);
    int32 Start=INDEX_NONE;
    if (!FindStart(Origin,Trace,Start,Error) || !PrepareSpecialLinks(Trace,Error)) return false;
    if (SetRoute(Start,Goal,Trace,Error)) { LastRouteOrigin=Origin; return true; }
    const FString PrimaryError=Error;
    if (!PrepareAlternateStarts(Origin,Start,Trace,Error)) return false;
    for (const FStartConnector& Connector : AlternateStarts)
    {
        SelectStartConnector(Connector);
        if (SetRoute(Connector.Node,Goal,Trace,Error)) { LastRouteOrigin=Origin; return true; }
    }
    Error=PrimaryError; return false;
}

bool FQuakeBotNavigator::ReachableFrom(int32 Start,const FQuakeCHullTrace& Trace,TArray<int32>& Reachable,FString& Error)
{
    const auto& Nodes=Graph.GetNodes(); const auto& Links=Graph.GetLinks();
    TArray<uint8> Seen; Seen.Init(0,Nodes.Num());
    Reachable.Reset(); Reachable.Reserve(Nodes.Num()); Reachable.Add(Start); Seen[Start]=1;
    for (int32 Cursor=0; Cursor<Reachable.Num(); ++Cursor)
    {
        const auto& Node=Nodes[Reachable[Cursor]];
        for (int32 I=0; I<Node.LinkCount; ++I)
        {
            const int32 Index=Node.FirstLink+I; const auto& Link=Links[Index];
            if (Seen[Link.Target]) continue;
            bool bAllowed=false;
            if (!CheckLink(Reachable[Cursor],Index,Trace,bAllowed,Error)) return false;
            if (!bAllowed) continue;
            Seen[Link.Target]=1; Reachable.Add(Link.Target);
        }
        int32 TransitEdge=INDEX_NONE,TransitTrigger=0;
        if (SharedNavigation && !GetTeleportTransit(Reachable[Cursor],Trace,TransitEdge,TransitTrigger))
        {
            const auto& Walks=SharedNavigation->GetScoutedWalks(Graph);
            for (int32 I : SharedNavigation->GetOutgoingScoutedWalks(Graph,Reachable[Cursor]))
            {
                const auto& Walk=Walks[I];
                if (Seen[Walk.To]) continue;
                bool bAllowed=false;
                if (!CheckScoutedWalk(I,Trace,bAllowed,Error)) return false;
                if (bAllowed) { Seen[Walk.To]=1; Reachable.Add(Walk.To); }
            }
        }
    }
    return true;
}

bool FQuakeBotNavigator::SetRandomGoal(const FVector& Origin,const FQuakeCHullTrace& Trace,FRandomStream& Random,FString& Error,
    const FVector* Heading,const FVector* AvoidCenter,double AvoidRadius,bool bRequireExit)
{
    TRACE_CPUPROFILER_EVENT_SCOPE(QuakeBotPlanWalk);
    int32 Start=INDEX_NONE;
    if (!FindStart(Origin,Trace,Start,Error))
    {
        if (SharedNavigation && StartRecoveryServer) SharedNavigation->RequestScout(Origin-FVector(0,0,24),StartRecoveryServer->GetTime());
        return false;
    }
    if (!PrepareSpecialLinks(Trace,Error)) return false;
    TArray<int32> Reachable; if (!ReachableFrom(Start,Trace,Reachable,Error)) return false;
    if (Reachable.Num()<2)
    {
        if (!PrepareAlternateStarts(Origin,Start,Trace,Error)) return false;
        for (const FStartConnector& Connector : AlternateStarts)
        {
            if (!ReachableFrom(Connector.Node,Trace,Reachable,Error)) return false;
            if (Reachable.Num()>1) { Start=Connector.Node; SelectStartConnector(Connector); break; }
        }
        if (Reachable.Num()<2)
        {
            if (SharedNavigation && StartRecoveryServer) SharedNavigation->RequestScout(Origin-FVector(0,0,24),StartRecoveryServer->GetTime());
            Error=TEXT("No reachable verified walking goal"); return false;
        }
    }
    Reachable.RemoveAll([&](int32 Node) {
        if (Node==Start) return false;
        // An incoming link can reach an isolated shelf without any known
        // way back out. Keep it out of exploration's stopping goals.
        if (Graph.GetNodes()[Node].LinkCount==0 &&
            (!SharedNavigation || SharedNavigation->GetOutgoingScoutedWalks(Graph,Node).IsEmpty())) return true;
        int32 Edge=INDEX_NONE,Trigger=0;
        return GetTeleportTransit(Node,Trace,Edge,Trigger);
    });
    if (Reachable.Num()<2) { Error=TEXT("No reachable verified stopping goal"); return false; }
    if (AvoidCenter && !AvoidCenter->ContainsNaN() && FMath::IsFinite(AvoidRadius) && AvoidRadius>0.0)
    {
        TArray<int32> Outward; Outward.Add(Reachable[0]);
        const auto& Nodes=Graph.GetNodes();
        for (int32 I=1; I<Reachable.Num(); ++I)
            if (FVector::DistSquared2D(Nodes[Reachable[I]].Origin,*AvoidCenter)>AvoidRadius*AvoidRadius)
                Outward.Add(Reachable[I]);
        // Preserve the chooser's start-at-index-zero contract, even with only
        // one verified exit. When none exists, ordinary exploration remains
        // possible instead of inventing a walk through an unknown connection.
        if (Outward.Num()>1) Reachable=MoveTemp(Outward);
        else if (bRequireExit) { Error=TEXT("No verified exit from confined region"); return false; }
    }
    int32 Goal=SharedNavigation ? SharedNavigation->ChooseExplorationGoal(Graph,Reachable,Random,Heading) : INDEX_NONE;
    if (Goal==INDEX_NONE) Goal=Reachable[Random.RandRange(1,Reachable.Num()-1)];
    if (!SetRoute(Start,Goal,Trace,Error)) return false;
    LastRouteOrigin=Origin; return true;
}

bool FQuakeBotNavigator::FindPlatformAction(const FVector& Origin,const FVector& Target,const FQuakeCHullTrace& Trace,
    int32& OutPlatform,FVector& OutBoardingFloor,bool& bFound,FString& Error)
{
    bFound=false; OutPlatform=INDEX_NONE; Error.Reset();
    if (!Fit.bGenerated || !Platforms || !StartRecoveryServer || ClientEntity<=0 || Target.ContainsNaN() || Target.GetAbsMax()>MAX_flt) return true;
    if (!Graph.GetEntityLinks().ContainsByPredicate([&](const FQuakeBotNavigation::FEntityLink& Binding) {
        return Graph.GetLinks().IsValidIndex(Binding.Link) && Graph.GetLinks()[Binding.Link].Type==6;
    })) return true;
    int32 Start=INDEX_NONE; FString Reason;
    if (!FindStart(Origin,Trace,Start,Reason)) return true;
    if (!PrepareSpecialLinks(Trace,Error)) return false;
    TArray<int32> Reachable; if (!ReachableFrom(Start,Trace,Reachable,Error)) return false;
    const auto& Nodes=Graph.GetNodes(); const auto& Links=Graph.GetLinks();
    const auto [Mins,Maxs]=Trace.StandingHull();
    const FVector Height(0,0,24),TargetPosition=Target+Height;
    int32 Examined=0;
    for (int32 From : Reachable)
        for (int32 I=0; I<Nodes[From].LinkCount; ++I)
        {
            const int32 Edge=Nodes[From].FirstLink+I; const auto& Link=Links[Edge];
            if (Link.Type!=6 || !Fit.NodeClear[Link.Target] || !Fit.GeneratedPlatforms.IsValidIndex(Edge)) continue;
            FBox Bounds; int32 Platform=INDEX_NONE;
            if (!Platforms->GetPlatform(Edge,Platform,Bounds) || FMath::Abs(Bounds.Max.Z-Nodes[From].Origin.Z)<=16) continue;
            const auto& Safety=Fit.GeneratedPlatforms[Edge];
            if (!Safety.Approach.IsValid || !Safety.Exit.IsValid || !Safety.Ride.IsValid || !Safety.Trigger.IsValid) continue;
            int32 MatchingTriggers=0,MatchingSolids=0; bool bClear=true;
            for (const FBox& Box : GeneratedTriggers)
            {
                if (Box.Min.Equals(Safety.Trigger.Min,.01) && Box.Max.Equals(Safety.Trigger.Max,.01)) { ++MatchingTriggers; continue; }
                if (Safety.Approach.Intersect(Box) || Safety.Exit.Intersect(Box) || Safety.Ride.Intersect(Box)) { bClear=false; break; }
            }
            if (!bClear || MatchingTriggers!=1) continue;
            for (const FBox& Box : GeneratedSolids)
            {
                if (Box.Min.Equals(Bounds.Min,.01) && Box.Max.Equals(Bounds.Max,.01)) { ++MatchingSolids; continue; }
                if (Safety.Approach.Intersect(Box) || Safety.Exit.Intersect(Box) || Safety.Ride.Intersect(Box)) { bClear=false; break; }
            }
            if (!bClear || MatchingSolids!=1) continue;
            bool bButton=false;
            if (!FQuakeBotButtons::HasSequenceSource(*StartRecoveryServer,Platform,ClientEntity,bButton,Error)) return false;
            if (!bButton) continue;
            if (++Examined>8) return true;
            TArray<int32> UpperReachable;
            if (!ReachableFrom(Link.Target,Trace,UpperReachable,Error)) return false;
            for (int32 Goal : UpperReachable)
            {
                const FVector Position=Nodes[Goal].Origin+Height;
                if (FVector::DistSquared(Position,TargetPosition)>=160.0*160.0) continue;
                FQuakeCTraceResult Hit;
                if (!Trace.TraceWorldHull(Position,TargetPosition,Mins,Maxs,Hit,Error)) return false;
                if (Hit.bStartSolid || Hit.bAllSolid || Hit.Fraction<1.f) continue;
                OutPlatform=Platform; OutBoardingFloor=Nodes[From].Origin; bFound=true; return true;
            }
        }
    return true;
}

bool FQuakeBotNavigator::FindDoorAction(const FVector& Origin,const FVector& Target,const FQuakeCHullTrace& Trace,
    int32& OutDoor,bool& bFound,FString& Error)
{
    bFound=false; OutDoor=INDEX_NONE; Error.Reset();
    const bool Diagnostics=FParse::Param(FCommandLine::Get(),TEXT("QuakeDoorActionDiagnostics"));
    if (!StartRecoveryServer || &Trace.GetServer()!=StartRecoveryServer || ClientEntity<=0 ||
        Origin.ContainsNaN() || Target.ContainsNaN()) return true;
    int32 Start=INDEX_NONE; FString Reason;
    if (!FindStart(Origin,Trace,Start,Reason))
    { if (Diagnostics) UE_LOG(LogTemp,Display,TEXT("Door hypothesis start rejected at %s: %s"),*Origin.ToString(),*Reason); return true; }
    if (!PrepareSpecialLinks(Trace,Error)) return false;
    auto& Server=*StartRecoveryServer; auto& Host=Server.GetHost();
    const auto& Nodes=Graph.GetNodes(); const auto& Links=Graph.GetLinks();
    const auto [Mins,Maxs]=Trace.StandingHull();
    const FVector Height(0,0,24),GoalPosition=Target+Height;
    TArray<int32> Goals;
    for (int32 Node=0; Node<Nodes.Num(); ++Node)
        if (Fit.NodeClear.IsValidIndex(Node) && Fit.NodeClear[Node] && FVector::DistSquared(Nodes[Node].Origin+Height,GoalPosition)<160.0*160.0)
            Goals.Add(Node);
    Goals.Sort([&](int32 A,int32 B) { return FVector::DistSquared(Nodes[A].Origin+Height,GoalPosition)<FVector::DistSquared(Nodes[B].Origin+Height,GoalPosition); });
    // Cache only inside this immutable query. A hypothesis can ignore one
    // validated door ring, never world geometry, other solids or triggers.
    TArray<int32> DoorForEdge; DoorForEdge.Init(INDEX_NONE,Links.Num());
    TArray<int8> Decisions; Decisions.Init(-1,Links.Num());
    FQuakeCDefinition State,Velocity,Enemy,TargetName,SpawnFlags;
    if (!Server.GetProgram().FindField(TEXT("state"),State) || !Server.GetProgram().FindField(TEXT("velocity"),Velocity) ||
        !Server.GetProgram().FindField(TEXT("enemy"),Enemy) || !Server.GetProgram().FindField(TEXT("targetname"),TargetName) ||
        !Server.GetProgram().FindField(TEXT("spawnflags"),SpawnFlags)) return true;
    int32 Hypotheses=0,Accepted=0,Rejected[7]={0},Detailed=0; bool Fatal=false;
    const auto Cost=[&](int32 From,int32 Edge,const FQuakeBotNavigation::FLink& Link,double& OutCost)->bool {
        OutCost=FVector::Distance(Nodes[From].Origin,Nodes[Link.Target].Origin);
        if (Decisions[Edge]>=0) { if (DoorForEdge[Edge]!=INDEX_NONE) OutCost+=512; return Decisions[Edge]!=0; }
        Decisions[Edge]=0;
        bool Allowed=false;
        if (!CheckLink(From,Edge,Trace,Allowed,Error)) { Fatal=true; return false; }
        if (Allowed) { Decisions[Edge]=1; return true; }
        const bool StaticWalk=(Fit.WalkLinkClear.IsValidIndex(Edge) && Fit.WalkLinkClear[Edge]) ||
            (Fit.GeneratedWalk.IsValidIndex(Edge) && Fit.GeneratedWalk[Edge]);
        if (Link.Type!=0 || !Fit.NodeClear[Link.Target] || FMath::Abs(Nodes[From].Origin.Z-Nodes[Link.Target].Origin.Z)>18 ||
            (Fit.RequiredWalkSupport.IsValidIndex(Edge) && Fit.RequiredWalkSupport[Edge]!=INDEX_NONE) ||
            !StaticWalk) { ++Rejected[0]; return false; }
        if (++Hypotheses>128) { ++Rejected[6]; return false; }
        const FVector A=Nodes[From].Origin+Height,B=Nodes[Link.Target].Origin+Height;
        FQuakeCTraceResult World,Hit;
        if (!Trace.TraceWorldHull(A,B,Mins,Maxs,World,Error) || !Trace.TraceEntityHull(A,B,Mins,Maxs,0,ClientEntity,Hit,Error))
        { Fatal=true; return false; }
        if (World.bStartSolid || World.bAllSolid || World.Fraction<1 || Hit.bStartSolid || Hit.bAllSolid || Hit.Fraction>=1 ||
            Hit.HitEntity<=Server.GetMaxClients())
        {
            ++Rejected[1];
            if (Diagnostics && Detailed++<16) UE_LOG(LogTemp,Display,TEXT("Door hypothesis edge %d %d->%d rejected trace: A %s B %s world %.3f/%d/%d entity %d %.3f/%d/%d"),
                Edge,From,Link.Target,*A.ToString(),*B.ToString(),World.Fraction,World.bStartSolid,World.bAllSolid,Hit.HitEntity,Hit.Fraction,Hit.bStartSolid,Hit.bAllSolid);
            return false;
        }
        int32 Master=0; bool Linked=false;
        if (!FQuakeBotButtons::ResolveDoorOwner(Server,Hit.HitEntity,Master,Linked,Error)) { Fatal=true; return false; }
        if (!Linked) { ++Rejected[2]; return false; }
        uint32 StateWord=0,MotionWords[3]; float Value=0,Motion[3];
        if (!Host.ReadEntityField(Master,State.Offset,1,&StateWord,Error) || !Host.ReadEntityField(Master,Velocity.Offset,3,MotionWords,Error))
        { Fatal=true; return false; }
        FMemory::Memcpy(&Value,&StateWord,sizeof(Value)); FMemory::Memcpy(Motion,MotionWords,sizeof(Motion));
        const FVector Speed(Motion[0],Motion[1],Motion[2]);
        if (Value!=1.f || Speed.ContainsNaN() || Speed.SizeSquared()>.01) { ++Rejected[3]; return false; }
        TArray<int32> Leaves; TSet<int32> Masters;
        auto AddRing=[&](int32 Ring)->bool {
            if (Masters.Contains(Ring)) return true;
            Masters.Add(Ring); int32 Leaf=Ring;
            do
            {
                uint32 FlagsWord=0; float Flags=0;
                if (!Host.ReadEntityField(Leaf,SpawnFlags.Offset,1,&FlagsWord,Error)) return false;
                FMemory::Memcpy(&Flags,&FlagsWord,sizeof(Flags));
                // Explicit trigger actions can deliberately close a trap.
                // That does not make its reversed/toggle track an opening
                // in this hypothetical route through a closed gate.
                if (!FMath::IsFinite(Flags) || Flags<0 || Flags>=16777216.f || Flags!=FMath::FloorToFloat(Flags) ||
                    (static_cast<int32>(Flags)&33)!=0) return false;
                Leaves.Add(Leaf); uint32 Next=0;
                if (!Host.ReadEntityField(Leaf,Enemy.Offset,1,&Next,Error)) return false;
                Leaf=static_cast<int32>(Next);
            } while (Leaf!=Ring && Leaves.Num()<128);
            return Leaf==Ring;
        };
        if (!AddRing(Master)) { Fatal=!Error.IsEmpty(); return false; }
        uint32 Name=0;
        if (!Host.ReadEntityField(Master,TargetName.Offset,1,&Name,Error)) { Fatal=true; return false; }
        const FString ActivationTarget=Name<=MAX_int32 ? Server.GetRuntime().GetString(static_cast<int32>(Name)) : FString();
        if (!ActivationTarget.IsEmpty())
        {
            // A single target dispatch can open several separate door rings
            // forming the same gate. Include only validated sibling movers;
            // the action model still checks every target recipient and effect.
            for (int32 Entity=Server.GetMaxClients()+1; Entity<Host.GetEntityCount(); ++Entity)
            {
                if (!Host.IsAlive(Entity) || Leaves.Contains(Entity)) continue;
                uint32 OtherName=0;
                if (!Host.ReadEntityField(Entity,TargetName.Offset,1,&OtherName,Error)) { Fatal=true; return false; }
                // Runtime strings are handles, not interned value identities.
                if (OtherName>MAX_int32 || Server.GetRuntime().GetString(static_cast<int32>(OtherName))!=ActivationTarget) continue;
                int32 OtherMaster=0; bool OtherLinked=false;
                if (!FQuakeBotButtons::ResolveDoorOwner(Server,Entity,OtherMaster,OtherLinked,Error)) { Fatal=true; return false; }
                if (OtherLinked && !AddRing(OtherMaster)) { Fatal=!Error.IsEmpty(); return false; }
            }
        }
        FBox Bounds(ForceInit); for (const FVector& P : {A,B}) { Bounds+=P+Mins; Bounds+=P+Maxs; }
        bool Blocked=false,TriggerClear=false;
        if (!Trace.HasSolidEntityInBox(Bounds,ClientEntity,Blocked,Error,TConstArrayView<int32>(Leaves)) ||
            !CheckWalkingTriggers(A,B,Trace,TriggerClear,Error)) { Fatal=true; return false; }
        if (Blocked || !TriggerClear)
        {
            ++Rejected[Blocked ? 4 : 5];
            if (Diagnostics && Detailed++<16) UE_LOG(LogTemp,Display,TEXT("Door hypothesis edge %d %d->%d ring %d leaves %d rejected extra solid %d triggers clear %d"),Edge,From,Link.Target,Master,Leaves.Num(),Blocked,TriggerClear);
            return false;
        }
        ++Accepted; Decisions[Edge]=1; DoorForEdge[Edge]=Master; OutCost+=512;
        return true;
    };
    for (int32 Index=0; Index<FMath::Min(4,Goals.Num()); ++Index)
    {
        FQuakeCTraceResult Hit;
        if (!Trace.TraceWorldHull(Nodes[Goals[Index]].Origin+Height,GoalPosition,Mins,Maxs,Hit,Error)) return false;
        if (Hit.bStartSolid || Hit.bAllSolid || Hit.Fraction<1) continue;
        FQuakeBotNavigation::FPath Proposed; FString Ignored;
        const bool Routed=Graph.FindPath(Start,Goals[Index],Cost,Proposed,Ignored);
        if (Diagnostics) UE_LOG(LogTemp,Display,TEXT("Door hypothesis path start %d %s goal %d %s routed %d links %d: %s"),
            Start,*Nodes[Start].Origin.ToString(),Goals[Index],*Nodes[Goals[Index]].Origin.ToString(),Routed,Proposed.Links.Num(),*Ignored);
        if (Routed)
            for (int32 Edge : Proposed.Links)
                if (DoorForEdge[Edge]!=INDEX_NONE) { OutDoor=DoorForEdge[Edge]; bFound=true; break; }
        if (Fatal) return false;
        if (bFound) return true;
    }
    if (Diagnostics) UE_LOG(LogTemp,Display,TEXT("Door hypothesis no dependency: goals %d hypotheses %d accepted %d rejected policy %d trace %d nondoor %d state %d solid %d trigger %d budget %d"),
        Goals.Num(),Hypotheses,Accepted,Rejected[0],Rejected[1],Rejected[2],Rejected[3],Rejected[4],Rejected[5],Rejected[6]);
    return true;
}

bool FQuakeBotNavigator::SetGoalNear(const FVector& Origin,const FVector& Target,const FQuakeCHullTrace& Trace,FString& Error,bool bPickupApproach)
{
    TRACE_CPUPROFILER_EVENT_SCOPE(QuakeBotPlanItem);
    if (Target.ContainsNaN() || Target.GetAbsMax()>MAX_flt) { Error=TEXT("Invalid navigation target"); return false; }
    int32 Start=INDEX_NONE;
    if (!FindStart(Origin,Trace,Start,Error) || !PrepareSpecialLinks(Trace,Error)) return false;
    if (SetGoalNearFrom(Start,Target,Trace,Error,bPickupApproach)) { LastRouteOrigin=Origin; return true; }
    const FString PrimaryError=Error;
    if (!PrepareAlternateStarts(Origin,Start,Trace,Error)) return false;
    for (const FStartConnector& Connector : AlternateStarts)
    {
        SelectStartConnector(Connector);
        if (SetGoalNearFrom(Connector.Node,Target,Trace,Error,bPickupApproach)) { LastRouteOrigin=Origin; return true; }
    }
    Error=PrimaryError; return false;
}

bool FQuakeBotNavigator::QuoteGoalNear(const FVector& Origin,const FVector& Target,const FQuakeCHullTrace& Trace,
    double& OutCost,FString& Error,bool bPickupApproach,bool bOrdinaryOnly) const
{
    FGoalQuote Quote;
    Quote.Origin=Origin; Quote.Target=Target;
    Quote.bPickupApproach=bPickupApproach; Quote.bOrdinaryOnly=bOrdinaryOnly;
    QuoteGoalsNear(MakeArrayView(&Quote,1),Trace);
    OutCost=Quote.Cost; Error=MoveTemp(Quote.Error);
    return Quote.bFound;
}

void FQuakeBotNavigator::QuoteGoalsNear(TArrayView<FGoalQuote> Goals,const FQuakeCHullTrace& Trace) const
{
    FQuakeBotNavigator Probe(*this);
    if (!Probe.bRecoveryBatch) Probe.BeginPlanningBatch();
    const auto QuoteRoute=[&](FGoalQuote& Quote) {
        Quote.Cost=Quote.TravelSeconds=0.0;
        Quote.bHasTravelEstimate=false;
        Quote.Error.Reset();
        if (!Probe.SetGoalNear(Quote.Origin,Quote.Target,Trace,Quote.Error,Quote.bPickupApproach)) return false;
        if (Quote.bOrdinaryOnly)
        {
            if (Probe.bActiveSwimRecovery)
            { Quote.Error=TEXT("A nearby pickup detour requires a dry approach"); return false; }
            for (int32 Edge : Probe.Path.Links)
            {
                if (Edge<-1 && Edge!=MIN_int32 && SharedNavigation)
                {
                    const auto& Walks=SharedNavigation->GetScoutedWalks(Graph);
                    const int32 Index=-Edge-2;
                    if (Walks.IsValidIndex(Index) && Walks[Index].Kind==EQuakeBotNavTraversal::Walk) continue;
                }
                else if (Graph.GetLinks().IsValidIndex(Edge) && Graph.GetLinks()[Edge].Type==0 &&
                    (!Fit.TolerantWalkCandidate.IsValidIndex(Edge) || Fit.TolerantWalkCandidate[Edge]!=5) &&
                    (!Fit.SecretDoors.IsValidIndex(Edge) || Fit.SecretDoors[Edge].Entity<=0)) continue;
                Quote.Error=TEXT("A nearby pickup detour requires ordinary walking links");
                return false;
            }
        }

        const auto& Nodes=Graph.GetNodes();
        if (Probe.Path.Nodes.IsEmpty() || !Nodes.IsValidIndex(Probe.Path.Nodes[0]) ||
            !Nodes.IsValidIndex(Probe.Path.Nodes.Last()))
        { Quote.Error=TEXT("The quoted route has no valid endpoints"); return false; }
        const FVector Height(0,0,24);
        const double Cost=Probe.Path.Cost+FVector::Distance(Quote.Origin,Nodes[Probe.Path.Nodes[0]].Origin+Height)+
            FVector::Distance(Nodes[Probe.Path.Nodes.Last()].Origin+Height,Probe.FinalPoint);
        if (!FMath::IsFinite(Cost) || Cost<0.0)
        { Quote.Error=TEXT("The quoted route has an invalid travel cost"); return false; }
        Quote.Cost=Cost;
        FString TimingError;
        Quote.bHasTravelEstimate=Probe.EstimateTravelSeconds(Quote.Origin,Trace,Quote.TravelSeconds,TimingError);
        if (!Quote.bHasTravelEstimate) Quote.TravelSeconds=TNumericLimits<double>::Max();
        Quote.Error.Reset();
        return true;
    };
    for (FGoalQuote& Quote : Goals)
    {
        Quote.bFound=QuoteRoute(Quote);
    }
    Probe.EndPlanningBatch();
    // A quote uses its own route but spends the same client's swim budget.
    // Keep its world-bound predictions and outstanding work so the chosen
    // route can reuse them and perform its own live clearance checks.
    if (Probe.SwimPlanTrace==&Trace)
    {
        SwimPlanCache=MoveTemp(Probe.SwimPlanCache);
        SwimPlanOrder=MoveTemp(Probe.SwimPlanOrder);
        DeferredSwimProbes=MoveTemp(Probe.DeferredSwimProbes);
        AttemptedSwimProbes=MoveTemp(Probe.AttemptedSwimProbes);
        SwimPlanTrace=Probe.SwimPlanTrace;
        SwimPlanGeneration=Probe.SwimPlanGeneration;
        SwimPlanRevision=Probe.SwimPlanRevision;
        SwimProbeTime=Probe.SwimProbeTime;
        SwimProbeCount=Probe.SwimProbeCount;
        BatchSwimChecks.Reset();
    }
}

bool FQuakeBotNavigator::SetGoalNearFrom(int32 Start,const FVector& Target,const FQuakeCHullTrace& Trace,FString& Error,bool bPickupApproach)
{
    TArray<int32> Reachable; if (!ReachableFrom(Start,Trace,Reachable,Error)) return false;
    const auto [Mins,Maxs]=Trace.StandingHull();
    const auto& Nodes=Graph.GetNodes(); const FVector Height(0,0,24);
    int32 Goal=INDEX_NONE; double Best=160.0*160.0; bool bNearPickupHit=false;
    const FVector TargetPosition=Target+Height;
    for (int32 Node : Reachable)
    {
        int32 TransitEdge=INDEX_NONE,TransitTrigger=0;
        if (GetTeleportTransit(Node,Trace,TransitEdge,TransitTrigger)) continue;
        const FVector Position=Nodes[Node].Origin+Height;
        const double Distance=FVector::DistSquared(Position,TargetPosition);
        if (Distance>=Best) continue;
        if (IsApproachBlocked(Position,TargetPosition,Trace.GetServer().GetTime())) continue;
        FQuakeCTraceResult Hit;
        if (!Trace.TraceWorldHull(Position,TargetPosition,Mins,Maxs,Hit,Error)) return false;
        if (Hit.bStartSolid || Hit.bAllSolid) continue;
        if (Hit.Fraction<1.f)
        {
            const FVector Remaining=TargetPosition-Hit.EndPosition;
            if (!bPickupApproach || Remaining.SizeSquared2D()>20.25*20.25 || FMath::Abs(Remaining.Z)>24.0) continue;
            // A nearby point on the far side of a wall is not a reachable
            // pickup, even when it falls within the player's hull tolerance.
            FQuakeCTraceResult Sight;
            if (!Trace.TraceWorldHull(Hit.EndPosition,TargetPosition,FVector::ZeroVector,FVector::ZeroVector,Sight,Error)) return false;
            if (Sight.bStartSolid || Sight.bAllSolid || Sight.Fraction<1.f) continue;
        }
        bool bLiveClear=false;
        if (!CheckDirectWalk(Position,TargetPosition,Trace,bLiveClear,Error,false,bPickupApproach ? 20.25 : 0.0)) return false;
        if (!bLiveClear) continue;
        Goal=Node; Best=Distance; bNearPickupHit=Hit.Fraction<1.f;
    }
    // A pickup under water is reached by swimming, which climbs, sinks and
    // rounds a ledge where a straight hull sweep cannot: E2M1's suit rests on
    // a ledge in a flooded shaft, and no node offers it a clear straight line.
    // From a submerged node, accept the last leg the swim predictor makes.
    bool bSwimApproach=false;
    if (Goal==INDEX_NONE && bPickupApproach && ClientEntity>0)
    {
        int32 TargetContents=0;
        if (!Trace.PointContents(TargetPosition,TargetContents,Error)) return false;
        if (TargetContents==-3)
        {
            TArray<int32> Near;
            for (int32 Node : Reachable)
                if (FVector::DistSquared(Nodes[Node].Origin+Height,TargetPosition)<=256.0*256.0) Near.Add(Node);
            Near.Sort([&](int32 A,int32 B) { return FVector::DistSquared(Nodes[A].Origin,TargetPosition)<FVector::DistSquared(Nodes[B].Origin,TargetPosition); });
            for (int32 I=0; I<Near.Num() && I<4 && Goal==INDEX_NONE; ++I)
            {
                const FVector Position=Nodes[Near[I]].Origin+Height; int32 Contents=0;
                if (!Trace.PointContents(Position,Contents,Error)) return false;
                if (Contents!=-3) continue;
                bool bSwam=false,bSawWater=false; FBox Bounds(ForceInit);
                if (!FQuakeBotWalkProbe::SimulateSwim(Trace,Position,TargetPosition,bSwam,bSawWater,Bounds,Error,ClientEntity)) return false;
                if (bSwam && bSawWater) { Goal=Near[I]; bSwimApproach=true; }
            }
        }
    }
    if (Goal==INDEX_NONE) { Error=FString::Printf(TEXT("No verified route reaches the target from node %d (%d reachable nodes)"),Start,Reachable.Num()); return false; }
    if (!SetRoute(Start,Goal,Trace,Error)) return false;
    FinalPoint=TargetPosition; bHasFinalPoint=true; bFinalPickupApproach=bPickupApproach; bFinalSwim=bSwimApproach;
    FinalArrivalRadius=bNearPickupHit ? 20.25 : 20.0; return true;
}

bool FQuakeBotNavigator::CheckActiveSwim(const FVector& Origin,const FQuakeBotWalkProbe::FSwimPrediction& Prediction,bool& bClear,FString& Error,bool bCheckMomentum) const
{
    bClear=false;
    if (!StartRecoveryServer || !RouteTrace || !Prediction.IsValid()) return true;
    const auto& Points=Prediction.GetPath();
    auto InCorridor=[&](const FVector& Position) {
        for (int32 I=0; I<Points.Num(); ++I)
        {
            const FVector A=Points[I>0 ? I-1 : I],Delta=Points[I]-A;
            const double Length=Delta.SizeSquared();
            const double T=Length>0 ? FMath::Clamp(FVector::DotProduct(Position-A,Delta)/Length,0.0,1.0) : 0.0;
            if (FVector::DistSquared(Position,A+Delta*T)<=8.0*8.0) return true;
        }
        return false;
    };
    if (!InCorridor(Origin)) return true;
    if (bCheckMomentum)
    {
        FVector Velocity; int32 Flags=0,Water=0;
        if (!ReadSwimState(*StartRecoveryServer,ClientEntity,Velocity,Flags,Water,Error)) return false;
        float FrameTime=1.f/72.f;
        const int32 FrameOffset=StartRecoveryServer->GetProgram().FindGlobal(TEXT("frametime"));
        if (FrameOffset!=INDEX_NONE && !StartRecoveryServer->GetRuntime().GetFloat(FrameOffset,FrameTime))
        { Error=TEXT("Cannot read swim navigation frame time"); return false; }
        if (!FMath::IsFinite(FrameTime) || FrameTime<0.f || FrameTime>.1f) return true;
        if (FrameTime==0.f) FrameTime=1.f/72.f;
        // A knockback can invalidate the corridor before position alone reveals
        // it. Check carried momentum for the next host step, including waterjumps.
        if (!InCorridor(Origin+Velocity*FrameTime)) return true;
    }
    return FQuakeBotWalkProbe::IsSwimPathClear(*StartRecoveryServer,*RouteTrace,ClientEntity,Prediction,bClear,Error);
}

bool FQuakeBotNavigator::PrepareScoutedSwim(int32 Edge,const FVector& Origin,const FVector& Target,FQuakeCPlayerCommand& Command,bool& bReady,FString& Error)
{
    bReady=false; bPreparingSwim=true;
    auto Block=[&]() {
        bRouteBlocked=true; Command.ForwardMove=Command.SideMove=Command.UpMove=0.f;
        RequestScout(Origin);
        if (SharedNavigation && StartRecoveryServer) SharedNavigation->MarkScoutedWalkBlocked(Graph,Edge,StartRecoveryServer->GetTime());
        return true;
    };
    if (!SharedNavigation || !StartRecoveryServer || !RouteTrace) return Block();
    const auto& Walks=SharedNavigation->GetScoutedWalks(Graph);
    if (!Walks.IsValidIndex(Edge)) return Block();
    const float Time=StartRecoveryServer->GetTime();
    if (PreparingSwimEdge!=Edge) { PreparingSwimEdge=Edge; SwimPreparationTime=Time; }
    if (Time<SwimPreparationTime || Time-SwimPreparationTime>2.f) return Block();
    FVector Velocity; int32 Flags=0,Water=0;
    if (!ReadSwimState(*StartRecoveryServer,ClientEntity,Velocity,Flags,Water,Error)) return false;
    if ((Flags&2048)!=0 || (Water<2 && !(Flags&512))) return Block();
    const FVector Delta=Target-Origin;
    bool bOpen=false;
    if (!IsSegmentOpen(Origin,Target,*RouteTrace,bOpen,Error)) return false;
    if (!bOpen) return Block();
    if (Delta.SizeSquared2D()>4.0*4.0 || FMath::Abs(Delta.Z)>(Water>=2 ? 4.0 : 8.0) || Velocity.SizeSquared()>20.0*20.0)
    {
        if (Water>=2)
        {
            bool bSafe=false;
            if (!CheckSwimBraking(Origin,Target,Velocity,bSafe,Error)) return false;
            if (!bSafe) return Block();
        }
        const FVector Desired=Delta*5.0-Velocity*.75;
        Command.ViewAngles=FVector(0,FMath::RadiansToDegrees(FMath::Atan2(Desired.Y,Desired.X)),0);
        Command.ForwardMove=static_cast<float>(FMath::Min(Desired.Size2D(),160.0)); Command.SideMove=0.f;
        Command.UpMove=Water>=2 ? static_cast<float>(FMath::Clamp(Desired.Z,-160.0,160.0)) : 0.f;
        if (Water>=2 && Command.ForwardMove==0.f && Command.UpMove==0.f) Command.UpMove=.001f;
        return true;
    }
    FQuakeBotWalkProbe::FSwimPrediction Prediction; bool bPredicted=false,bClear=false;
    if (!FQuakeBotWalkProbe::PredictSwim(*StartRecoveryServer,*RouteTrace,ClientEntity,Origin,
        Graph.GetNodes()[Walks[Edge].To].Origin+FVector(0,0,24),Prediction,bPredicted,Error)) return false;
    if (bPredicted && !FQuakeBotWalkProbe::IsSwimPathClear(*StartRecoveryServer,*RouteTrace,ClientEntity,Prediction,bClear,Error)) return false;
    if (!bPredicted || !bClear) return Block();
    ActiveScoutedSwim=MoveTemp(Prediction); ActiveSwimEdge=Edge; SwimStarted=SwimProgressTime=Time; SwimProgressOrigin=Origin;
    PreparingSwimEdge=INDEX_NONE; bPreparingSwim=false; bReady=true; return true;
}

bool FQuakeBotNavigator::CheckSwimBraking(const FVector& Origin,const FVector& Target,const FVector& InitialVelocity,bool& bSafe,FString& Error) const
{
    bSafe=false;
    if (!RouteTrace || InitialVelocity.SizeSquared()>900.0*900.0) return true;
    const auto& Cvars=FQuakeCvars::Get(); FQuakeCUserMoveConfig Config;
    Config.FrameTime=1.f/72.f; Config.MaxSpeed=Cvars.GetFloat(TEXT("sv_maxspeed"));
    Config.Friction=Cvars.GetFloat(TEXT("sv_friction")); Config.Accelerate=Cvars.GetFloat(TEXT("sv_accelerate"));
    if (!FMath::IsFinite(Config.MaxSpeed) || !FMath::IsFinite(Config.Friction) || !FMath::IsFinite(Config.Accelerate) ||
        Config.MaxSpeed<0 || Config.Friction<0 || Config.Accelerate<0)
    { Error=TEXT("Invalid swim preparation movement settings"); return false; }
    if (Config.MaxSpeed>900 || Config.Friction>100 || Config.Accelerate>100) return true;
    FVector Position=Origin,Velocity=InitialVelocity; FBox Bounds(ForceInit);
    const auto [Mins,Maxs]=RouteTrace->StandingHull();
    Bounds+=Position+Mins; Bounds+=Position+Maxs;
    // A swimmer can carry substantial momentum past the source while braking.
    // Forecast the actual controller, not just the straight line to the node.
    for (int32 Step=0; Step<36; ++Step)
    {
        int32 Feet=0,Middle=0,Head=0;
        if (!RouteTrace->PointContents(Position-FVector(0,0,23),Feet,Error) ||
            !RouteTrace->PointContents(Position+FVector(0,0,4),Middle,Error) ||
            !RouteTrace->PointContents(Position+FVector(0,0,24),Head,Error)) return false;
        if (Feet!=-3 || Middle!=-3 || (Head!=-1 && Head!=-3)) return true;
        if (FVector::DistSquared(Position,Target)<=4.0*4.0 && Velocity.SizeSquared()<=20.0*20.0) break;
        const FVector Desired=(Target-Position)*5.0-Velocity*.75;
        FQuakeCUserMoveInput Input; Input.Velocity=Velocity; Input.WaterLevel=2;
        Input.ViewAngles=Input.BodyAngles=FVector(0,FMath::RadiansToDegrees(FMath::Atan2(Desired.Y,Desired.X)),0);
        if (Head==-1)
        {
            // Level-two QuakeC swimmers can launch automatically at a lip.
            // Preparation predicts ordinary braking, so reject that geometry
            // instead of issuing a command whose jump it did not model.
            const double Yaw=FMath::DegreesToRadians(Input.ViewAngles.Y);
            const FVector Forward(FMath::Cos(Yaw),FMath::Sin(Yaw),0),Waist=Position+FVector(0,0,8),Eye=Position+FVector(0,0,32);
            FQuakeCTraceResult Low,High;
            if (!RouteTrace->TraceEntityHull(Waist,Waist+Forward*24,FVector::ZeroVector,FVector::ZeroVector,1,ClientEntity,Low,Error)) return false;
            if (Low.Fraction<1.f)
            {
                if (!RouteTrace->TraceEntityHull(Eye,Eye+Forward*24,FVector::ZeroVector,FVector::ZeroVector,1,ClientEntity,High,Error)) return false;
                if (High.Fraction==1.f && !High.bStartSolid && !High.bAllSolid) return true;
            }
        }
        Input.ForwardMove=static_cast<float>(FMath::Min(Desired.Size2D(),160.0));
        Input.UpMove=static_cast<float>(FMath::Clamp(Desired.Z,-160.0,160.0));
        if (Input.ForwardMove==0.f && Input.UpMove==0.f) Input.UpMove=.001f;
        if (!FQuakeCUserMove::Accelerate(Input,Config,Velocity,Error)) return false;
        const FVector Next=Position+Velocity*Config.FrameTime; FQuakeCTraceResult Hit;
        if (!RouteTrace->TraceEntityHull(Position,Next,Mins,Maxs,0,ClientEntity,Hit,Error)) return false;
        if (Hit.bStartSolid || Hit.bAllSolid || Hit.Fraction<1.f) return true;
        Position=Next; Bounds+=Position+Mins; Bounds+=Position+Maxs;
    }
    return IsBoxClearOfTriggers(Bounds.ExpandBy(8),*RouteTrace,bSafe,Error);
}

bool FQuakeBotNavigator::FollowScoutedSwim(int32 Edge,const FVector& Origin,const FVector& Target,FQuakeCPlayerCommand& Command,bool& bReached,FString& Error)
{
    bReached=false;
    auto Block=[&]() {
        bRouteBlocked=true; Command.ForwardMove=Command.SideMove=Command.UpMove=0.f; RequestScout(Origin);
        if (SharedNavigation && StartRecoveryServer) SharedNavigation->MarkScoutedWalkBlocked(Graph,Edge,StartRecoveryServer->GetTime());
        return true;
    };
    if (!StartRecoveryServer || !RouteTrace || ActiveSwimEdge!=Edge || !ActiveScoutedSwim.IsValid()) return Block();
    FVector Velocity; int32 Flags=0,Water=0;
    if (!ReadSwimState(*StartRecoveryServer,ClientEntity,Velocity,Flags,Water,Error)) return false;
    int32 TargetFeet=0,TargetBody=0;
    if (!RouteTrace->PointContents(Target-FVector(0,0,23),TargetFeet,Error) ||
        !RouteTrace->PointContents(Target+FVector(0,0,4),TargetBody,Error)) return false;
    const bool bDryGoal=TargetFeet==-1 && TargetBody==-1;
    const int32 GoalWater=TargetFeet==-3 ? (TargetBody==-3 ? 2 : 1) : 0;
    const FVector Delta=Target-Origin;
    const bool bAtGoal=Delta.SizeSquared2D()<=20.0*20.0 && FMath::Abs(Delta.Z)<=(bDryGoal ? 8.0 : 32.0) &&
        (bDryGoal ? (Water==0 && (Flags&512)!=0) : Water>=GoalWater);
    // A prediction ends at its first physical arrival. Its finite tail does
    // not describe movement after that goal, but current safety still matters.
    bool bClear=false; if (!CheckActiveSwim(Origin,ActiveScoutedSwim,bClear,Error,!bAtGoal)) return false;
    if (!bClear) return Block();
    bReached=bAtGoal;
    if (bReached) { ArrivedSwimNode=NextNode; return true; }
    const float Time=StartRecoveryServer->GetTime();
    if (FVector::DistSquared(Origin,SwimProgressOrigin)>=8.0*8.0) { SwimProgressOrigin=Origin; SwimProgressTime=Time; }
    if (Time<SwimStarted || Time-SwimStarted>6.f || Time-SwimProgressTime>1.25f) return Block();
    Command.ViewAngles=FVector(0,FMath::RadiansToDegrees(FMath::Atan2(Delta.Y,Delta.X)),0);
    Command.SideMove=0.f;
    FQuakeBotWalkProbe::SwimMove(Origin,Target,Water,bDryGoal,Command.ForwardMove,Command.UpMove);
    if (ObservedWalk!=-Edge-2) { ObservedWalk=-Edge-2; ObservedWalkStart=ObservedWalkPrevious=Origin; }
    return true;
}

void FQuakeBotNavigator::GetWalkAhead(TArray<FVector>& Out) const
{
    Out.Reset();
    if (bRouteBlocked || NextNode<1) return;
    for (int32 I=NextNode; I<Path.Nodes.Num() && Path.Links.IsValidIndex(I-1); ++I)
    {
        const int32 Edge=Path.Links[I-1];
        const uint8 Kind=Fit.TolerantWalkCandidate.IsValidIndex(Edge) ? Fit.TolerantWalkCandidate[Edge] : 0;
        // Not a swim, nor through doors that only open for whoever walks up.
        if (!Graph.GetLinks().IsValidIndex(Edge) || !Graph.GetNodes().IsValidIndex(Path.Nodes[I]) || Graph.GetLinks()[Edge].Type!=0 ||
            Kind==5 || Kind==7 || (!Kind && !Fit.WalkLinkClear[Edge]) ||
            (Fit.SecretDoors.IsValidIndex(Edge) && Fit.SecretDoors[Edge].Entity>0)) return;
        Out.Add(Graph.GetNodes()[Path.Nodes[I]].Origin+FVector(0,0,24));
    }
}

bool FQuakeBotNavigator::FollowDoubleJump(const FVector& Origin,const FVector& Velocity,bool bGrounded,FQuakeCPlayerCommand& Command)
{
    using EStage=FQuakeBotDoubleJump::EStage;
    const EStage Before=DoubleJump.GetStage(); const FQuakeBotDoubleJump::FKeys Keys=DoubleJump.Press(Origin,Velocity,bGrounded);
    const EStage Now=DoubleJump.GetStage();
    if (Now!=EStage::Running) LaunchedJump=NextNode;
    if (!Keys.Wish.IsNearlyZero()) Command.ViewAngles=FVector(0,FMath::RadiansToDegrees(FMath::Atan2(Keys.Wish.Y,Keys.Wish.X)),0);
    Command.ForwardMove=static_cast<float>(Keys.Wish.Size2D()); Command.SideMove=Command.UpMove=0.f; Command.bJump=Keys.bJump;
    if (Now==Before || (Now!=EStage::Landed && Now!=EStage::Missed)) return true;
    // On the ledge, near enough to walk to the point (a little farther than
    // it was reckoned to be): else it isn't tried again for a while.
    const FVector& End=DoubleJump.GetPlan().End;
    const bool bUp=Now==EStage::Landed && FMath::Abs(Origin.Z-End.Z)<=8.0 && FVector::Dist2D(Origin,End)<=80.0;
    if (Before!=EStage::Running)
        UE_LOG(LogTemp,Display,TEXT("Bot %d double jump %s: up %.0f, %.0f from %s"),ClientEntity-1,bUp ? TEXT("landed") : TEXT("missed"),
            Origin.Z-DoubleJump.GetPlan().Runup.Z,FVector::Dist(Origin,End),*End.ToString());
    if (bUp) return true;
    if (StartRecoveryServer && Path.Links.IsValidIndex(NextNode-1)) LocalRouteFailures.Block(Path.Links[NextNode-1],StartRecoveryServer->GetTime());
    bRouteBlocked=true;
    return true;
}

bool FQuakeBotNavigator::MayDoubleJump() const
{
    return bAllowDoubleJumps && FQuakeCvars::Get().GetFloat(TEXT("sv_gravity"),800.f)==800.f;
}

bool FQuakeBotNavigator::FindDoubleJump(int32 Which,FVector& OutStart,int32& OutLink) const
{
    for (const auto& Node : Graph.GetNodes())
        for (int32 I=0; I<Node.LinkCount; ++I)
        {
            const int32 Link=Node.FirstLink+I;
            if (!Fit.SimulatedJumps.IsValidIndex(Link) || !Fit.SimulatedJumps[Link].bDouble || Which--!=0) continue;
            OutStart=Node.Origin+FVector(0,0,24); OutLink=Link; return true;
        }
    return false;
}

bool FQuakeBotNavigator::RouteDoubleJump(int32 Which,const FQuakeCHullTrace& Trace,FString& Error)
{
    FVector Start; int32 Link=INDEX_NONE;
    if (!FindDoubleJump(Which,Start,Link)) { Error=TEXT("No such double jump"); return false; }
    int32 From=INDEX_NONE;
    for (int32 Node=0; Node<Graph.GetNodes().Num(); ++Node)
        if (Link>=Graph.GetNodes()[Node].FirstLink && Link<Graph.GetNodes()[Node].FirstLink+Graph.GetNodes()[Node].LinkCount) From=Node;
    bool bAllowed=false;
    if (!PrepareSpecialLinks(Trace,Error) || !CheckLink(From,Link,Trace,bAllowed,Error)) return false;
    if (!bAllowed) { Error=TEXT("it can't be taken now"); return false; }
    if (!SetRoute(From,Graph.GetLinks()[Link].Target,Trace,Error)) return false;
    if (!Path.Links.Contains(Link)) { Error=TEXT("there's a shorter way"); return false; }
    return true;
}

bool FQuakeBotNavigator::LandOnRoute(const FVector& Origin,FString& Error)
{
    Error.Reset(); LastRouteOrigin=Origin;
    TArray<FVector> Ahead; GetWalkAhead(Ahead);
    if (!RouteTrace || Ahead.IsEmpty() || !Graph.GetNodes().IsValidIndex(Path.Nodes[NextNode-1])) return true;
    // On from the last point flown past that it can go on from: down on the
    // walk after it, or with an open run to the next. A corner it can't is
    // gone back to, not cut through the wall inside it.
    FVector Before=Graph.GetNodes()[Path.Nodes[NextNode-1]].Origin+FVector(0,0,24); int32 Passed=0;
    for (int32 I=0; I+1<Ahead.Num() && FQuakeBotStrafe::IsPast(Origin,Before,Ahead[I],Ahead[I+1]); ++I)
    {
        const FVector Leg=Ahead[I+1]-Ahead[I];
        const double T=Leg.SizeSquared()<1.0 ? 0.0 : FMath::Clamp(FVector::DotProduct(Origin-Ahead[I],Leg)/Leg.SizeSquared(),0.0,1.0);
        const FVector Near=Ahead[I]+Leg*T;
        bool bOpen=FVector::DistSquared2D(Origin,Near)<=20.0*20.0 && FMath::Abs(Origin.Z-Near.Z)<=32.0;
        if (!bOpen && !CheckOpenRun(Origin,Ahead[I+1],*RouteTrace,bOpen,Error)) return false;
        if (bOpen) Passed=I+1;
        Before=Ahead[I];
    }
    if (Passed) { PreparingWalkEdge=ObservedWalk=PassRefusedNode=INDEX_NONE; NextNode+=Passed; }
    return true;
}

bool FQuakeBotNavigator::Advance(const FVector& Origin,FQuakeCPlayerCommand& Command,bool& bArrived,FString& Error)
{
    TRACE_CPUPROFILER_EVENT_SCOPE(QuakeBotFollowWalk);
    Error.Reset(); bArrived=false;
    if (Origin.ContainsNaN() || Origin.GetAbsMax()>MAX_flt || NextNode==INDEX_NONE || Path.Nodes.IsEmpty())
    { Error=TEXT("Navigation route or position is unavailable"); return false; }
    LastRouteOrigin=Origin; PreparingWalkEdge=INDEX_NONE;
    if (bRouteBlocked) { Command.ForwardMove=Command.SideMove=Command.UpMove=0.f; return true; }
    const TArray<FQuakeBotNavigation::FNode>& Nodes=Graph.GetNodes();
    if (ObservedWalk!=INDEX_NONE)
    {
        if (FVector::DistSquared(ObservedWalkPrevious,Origin)>64.0*64.0) ObservedWalk=INDEX_NONE;
        else ObservedWalkPrevious=Origin;
    }
    Command.bJump=false; bPreparingSwim=false;
    if (NextNode>0 && NextNode<Path.Nodes.Num() && Path.Links.IsValidIndex(NextNode-1) && StartRecoveryServer && ClientEntity>0)
    {
        // A bot that fell off its route, or brushed a teleporter it never
        // meant to take, would steer for the route's next point from
        // wherever it is now, through the walls between.
        const int32 Edge=Path.Links[NextNode-1];
        const int32 Type=Graph.GetLinks().IsValidIndex(Edge) ? Graph.GetLinks()[Edge].Type : 0;
        // A walk into a teleporter's trigger sets the bot down at the exit
        // before it reaches the entry node: that is the route, taken early.
        const int32 Onward=Path.Links.IsValidIndex(NextNode) ? Path.Links[NextNode] : INDEX_NONE;
        const bool bTeleported=Graph.GetLinks().IsValidIndex(Onward) && Graph.GetLinks()[Onward].Type==2 && Teleports &&
            Teleports->WasTriggeredSince(Onward,ClientEntity,TeleportReceiptSequence);
        // Thrown by a jump pad, it's where the flight takes it until it's down.
        const bool bFlying=Type==2 && ArrivedTeleport==NextNode && Teleports && Teleports->IsPad(Edge);
        if (Type!=6 && Type!=7 && !bTeleported && !bFlying)
        {
            FVector Velocity; int32 Flags=0,Water=0;
            if (!ReadSwimState(*StartRecoveryServer,ClientEntity,Velocity,Flags,Water,Error)) return false;
            const FVector Height(0,0,24),From=Nodes[Path.Nodes[NextNode-1]].Origin+Height,To=Nodes[Path.Nodes[NextNode]].Origin+Height;
            // A teleport's two ends are where its bot can be: at the trigger
            // still, or just set down at the exit.
            const FVector Along=To-From;
            const double T=Type==2 && !Graph.FindPadLink(Edge) ? (FVector::DistSquared2D(Origin,To)<FVector::DistSquared2D(Origin,From) ? 1.0 : 0.0) :
                Along.SizeSquared()<1.0 ? 0.0 : FMath::Clamp(FVector::DotProduct(Origin-From,Along)/Along.SizeSquared(),0.0,1.0);
            const FVector Near=From+Along*T;
            // A bot below both ends by more than a step, on the ground, has
            // fallen off if it can't climb to the route's nearest point as a
            // player does, up a step, on and down onto the floor: one at the
            // foot of stairs it's climbing to the route, having passed the
            // node before them from up to 96 units off, isn't. Taken as 72
            // units below both ends, bots fallen off the walkway on dm3's
            // generated navigation at (384, -576, 56), 72 units over the
            // floor, pushed at the wall under their next point until the
            // retreat's stuck check gave up, up to 4 seconds, as many as 14
            // times a session.
            bool bBelow=false;
            if ((Flags&512)!=0 && Water==0 && Origin.Z<FMath::Min(From.Z,To.Z)-24.0)
            {
                const auto [Mins,Maxs]=RouteTrace ? RouteTrace->StandingHull() : FQuakeCHullTrace::FPlayerHull{};
                FQuakeCTraceResult Floor;
                if (RouteTrace && !RouteTrace->TraceEntityHull(Near,FVector(Near.X,Near.Y,Origin.Z),Mins,Maxs,0,ClientEntity,Floor,Error)) return false;
                bBelow=!RouteTrace || Floor.bStartSolid || Floor.bAllSolid ? Origin.Z<FMath::Min(From.Z,To.Z)-72.0 : Floor.EndPosition.Z>Origin.Z+24.0;
                if (bBelow && RouteTrace && !Floor.bStartSolid && !Floor.bAllSolid)
                {
                    FVector Step=Origin; bool bClimbs=false;
                    for (int32 Steps=0; Steps<24; ++Steps)
                    {
                        const FVector Way(Near.X-Step.X,Near.Y-Step.Y,0.0);
                        const double Left=Way.Size();
                        if (Left<=16.0) { bClimbs=Step.Z>=Floor.EndPosition.Z-18.0; break; }
                        FQuakeCTraceResult Up,On,Down;
                        if (!RouteTrace->TraceEntityHull(Step,Step+FVector(0,0,18),Mins,Maxs,0,ClientEntity,Up,Error) ||
                            !RouteTrace->TraceEntityHull(Up.EndPosition,Up.EndPosition+Way/Left*16.0,Mins,Maxs,0,ClientEntity,On,Error)) return false;
                        if (On.bStartSolid || On.bAllSolid || FVector::DistSquared2D(On.EndPosition,Up.EndPosition)<1.0) break;
                        if (!RouteTrace->TraceEntityHull(On.EndPosition,On.EndPosition-FVector(0,0,36),Mins,Maxs,0,ClientEntity,Down,Error)) return false;
                        if (Down.bStartSolid || Down.bAllSolid || Down.Fraction>=1.f) break;
                        Step=Down.EndPosition;
                    }
                    bBelow=!bClimbs;
                }
            }
            // In water too, under a walk between dry floors: on dm3's
            // generated navigation bots fell off the walkway at (-816, 784,
            // 120) into the water under it and sank there, swimming at the
            // wall below the next point, until the stuck check gave up.
            if (!bBelow && Water>0 && Origin.Z<FMath::Min(From.Z,To.Z)-72.0 && Type==0 && Graph.GetLinks().IsValidIndex(Edge) &&
                !(Fit.TolerantWalkCandidate.IsValidIndex(Edge) && Fit.TolerantWalkCandidate[Edge]==5) && RouteTrace)
            {
                int32 FromFeet=0,ToFeet=0;
                if (!RouteTrace->PointContents(From-FVector(0,0,23),FromFeet,Error) ||
                    !RouteTrace->PointContents(To-FVector(0,0,23),ToFeet,Error)) return false;
                bBelow=FromFeet==-1 && ToFeet==-1;
            }
            if (bBelow || FVector::DistSquared2D(Origin,Near)>256.0*256.0)
            { bRouteBlocked=bRouteLost=true; Command.ForwardMove=Command.SideMove=Command.UpMove=0.f; return true; }
        }
    }
    while (NextNode<Path.Nodes.Num())
    {
        const int32 Index=Path.Nodes[NextNode];
        if (!Nodes.IsValidIndex(Index)) { Error=TEXT("Navigation graph changed during route"); return false; }
        if (NextNode==0 && bAlternateStart && !bActiveSwimRecovery)
        {
            // Alternative dry connectors have a direct hull proof. Keep it
            // current even inside the waypoint's arrival radius, so a newly
            // activated trigger or moved solid cannot be skipped on arrival.
            LiveTriggerTrace=nullptr; bool bClear=false;
            const FVector Target=Nodes[Index].Origin+FVector(0,0,24);
            if (!IsSegmentOpen(Origin,Target,*RouteTrace,bClear,Error) ||
                (bClear && !CheckWalkingStep(Origin,Target,*RouteTrace,bClear,Error))) return false;
            if (!bClear) { StopBlockedWalk(Origin,Command); return true; }
        }
        bool bSwimArrival=ArrivedSwimNode==NextNode,bStillSwimRecovery=false;
        if (NextNode==0 && bActiveSwimRecovery)
        {
            if (!StartRecoveryServer || !RouteTrace || !ActiveSwimRecovery.IsValid())
            { bRouteBlocked=true; Command.ForwardMove=Command.SideMove=Command.UpMove=0.f; return true; }
            const FVector Target=Nodes[Index].Origin+FVector(0,0,24),Delta=Target-Origin;
            int32 Feet=0,Body=0,Flags=0,Water=0; FVector Velocity;
            if (!RouteTrace->PointContents(Target-FVector(0,0,23),Feet,Error) || !RouteTrace->PointContents(Target+FVector(0,0,4),Body,Error) ||
                !ReadSwimState(*StartRecoveryServer,ClientEntity,Velocity,Flags,Water,Error)) return false;
            const bool bDry=Feet==-1 && Body==-1;
            const int32 GoalWater=Feet==-3 ? (Body==-3 ? 2 : 1) : 0;
            bSwimArrival=Delta.SizeSquared2D()<=20.0*20.0 && FMath::Abs(Delta.Z)<=(bDry ? 8.0 : 32.0) &&
                (bDry ? (Water==0 && (Flags&512)!=0) : Water>=GoalWater);
            bool bClear=false;
            if (!CheckActiveSwim(Origin,ActiveSwimRecovery,bClear,Error,!bSwimArrival)) return false;
            if (!bClear) { RequestScout(Origin); bRouteBlocked=true; Command.ForwardMove=Command.SideMove=Command.UpMove=0.f; return true; }
            if (bSwimArrival) bActiveSwimRecovery=false;
            else bStillSwimRecovery=true;
        }
        // Touching a trigger can teleport the client before it reaches the
        // graph's entry node. Recognize the linked exit and advance past that
        // node instead of trying to walk back to it across the map.
        if (Path.Links.IsValidIndex(NextNode))
        {
            const int32 Edge=Path.Links[NextNode];
            if (Graph.GetLinks().IsValidIndex(Edge) && Graph.GetLinks()[Edge].Type==6)
            {
                FBox Bounds;
                if (!Platforms || !Platforms->GetBounds(Edge,Bounds))
                { bRouteBlocked=true; Command.ForwardMove=Command.SideMove=Command.UpMove=0.f; return true; }
                if (FMath::Abs(Bounds.Max.Z-Nodes[Index].Origin.Z)>16)
                {
                    // A touch can start the lift before the client reaches the
                    // center node. Continue only if it is already on the deck.
                    const bool bOnDeck=Origin.X>=Bounds.Min.X+8 && Origin.X<=Bounds.Max.X-8 &&
                        Origin.Y>=Bounds.Min.Y+8 && Origin.Y<=Bounds.Max.Y-8 && FMath::Abs(Origin.Z-(Bounds.Max.Z+23))<=16;
                    if (bOnDeck) { ++NextNode; BoardedPlatform=NextNode; continue; }
                    bRouteBlocked=true; Command.ForwardMove=Command.SideMove=Command.UpMove=0.f; return true;
                }
            }
            if (Graph.GetLinks().IsValidIndex(Edge) && Graph.GetLinks()[Edge].Type==2 && Teleports)
            {
                if (Teleports->WasTriggeredSince(Edge,ClientEntity,TeleportReceiptSequence))
                { ++NextNode; ArrivedTeleport=NextNode; continue; }
            }
        }
        TArray<int32,TInlineAllocator<1>> ApproachTriggers; int32 TransitEdge=INDEX_NONE,TransitTrigger=0;
        if (RouteTrace && GetTeleportTransit(Index,*RouteTrace,TransitEdge,TransitTrigger))
        {
            bool bDevice=false;
            if (!Path.Links.IsValidIndex(NextNode) || Path.Links[NextNode]!=TransitEdge)
            { StopBlockedWalk(Origin,Command); return true; }
            if (!CheckLink(Index,TransitEdge,*RouteTrace,bDevice,Error)) return false;
            if (!bDevice) { StopBlockedWalk(Origin,Command); return true; }
            ApproachTriggers.Add(TransitTrigger);
        }
        if (RouteTrace)
        {
            int32 Boarding=0; if (!GetBoardingTrigger(Index,*RouteTrace,Boarding,Error)) return false;
            if (Boarding) ApproachTriggers.Add(Boarding);
        }
        if (NextNode>0)
        {
            const int32 Edge=Path.Links[NextNode-1];
            if (Edge<-1)
            {
                const int32 WalkIndex=-Edge-2;
                if (!SharedNavigation || !StartRecoveryServer || !RouteTrace)
                { bRouteBlocked=true; Command.ForwardMove=Command.SideMove=Command.UpMove=0.f; return true; }
                const auto& Walks=SharedNavigation->GetScoutedWalks(Graph);
                if (!Walks.IsValidIndex(WalkIndex) || !ScoutedWalkState.IsValidIndex(WalkIndex) ||
                    Walks[WalkIndex].From!=Path.Nodes[NextNode-1] || Walks[WalkIndex].To!=Index)
                { bRouteBlocked=true; Command.ForwardMove=Command.SideMove=Command.UpMove=0.f; return true; }
                if (Walks[WalkIndex].Kind==EQuakeBotNavTraversal::Swim)
                {
                    if (!bSwimArrival && !FollowScoutedSwim(WalkIndex,Origin,Nodes[Index].Origin+FVector(0,0,24),Command,bSwimArrival,Error)) return false;
                    if (bRouteBlocked || !bSwimArrival) return true;
                }
                else
                {
                // The bounds hold the simulated hull's centres, which stop dead
                // on the end node. A running client carries on a frame or two
                // past it, or squares up there for the next turn, without
                // having left the walk: that close to the end node it is done.
                const FVector End=Nodes[Index].Origin+FVector(0,0,24);
                const bool bAtEnd=FVector::DistSquared2D(Origin,End)<=32.0*32.0 && FMath::Abs(Origin.Z-End.Z)<=32.0;
                if (!bAtEnd && !Walks[WalkIndex].Bounds.IsInsideOrOn(Origin))
                {
                    SharedNavigation->MarkScoutedWalkBlocked(Graph,WalkIndex,StartRecoveryServer->GetTime());
                    bRouteBlocked=true; Command.ForwardMove=Command.SideMove=Command.UpMove=0.f; return true;
                }
                // Recheck current triggers and solids every frame of traversal.
                ScoutedWalkState[WalkIndex]=2; bool bClear=false;
                if (!CheckScoutedWalk(WalkIndex,*RouteTrace,bClear,Error)) return false;
                if (!bClear)
                {
                    SharedNavigation->MarkScoutedWalkBlocked(Graph,WalkIndex,StartRecoveryServer->GetTime());
                    bRouteBlocked=true; Command.ForwardMove=Command.SideMove=Command.UpMove=0.f; return true;
                }
                }
            }
            else
            {
            if (!Graph.GetLinks().IsValidIndex(Edge)) { Error=TEXT("Navigation link changed during route"); return false; }
            const auto& Link=Graph.GetLinks()[Edge];
            // A switch may remove the return route after this path was
            // chosen. Stop before committing to a newly trapped edge, while
            // leaving an airborne jump/drop or an already boarded device
            // in control of its landing/exit.
            if (Fit.TrapLinks.IsValidIndex(Edge) && Fit.TrapLinks[Edge] &&
                LaunchedDrop!=NextNode && LaunchedJump!=NextNode && BoardedPlatform!=NextNode && ArrivedTeleport!=NextNode &&
                BoardedTrain!=NextNode && !IsIntentionalPlatformStep(Edge,NextNode,Origin))
            { StopBlockedWalk(Origin,Command); return true; }
            if (Link.Type==7)
            {
                // Wait beside the track for the deck, step on while it is
                // at this end, keep over it while it travels, and walk off
                // once it is at the far end. The deck crosses a gap, so
                // never step forward without something to stand on.
                FBox Deck;
                if (!ReadTrainDeck(Edge,Deck) || !StartRecoveryServer || !RouteTrace) { bRouteBlocked=true; Command.ForwardMove=Command.SideMove=Command.UpMove=0.f; return true; }
                const auto& Train=Fit.TrainLinks[Edge]; const float Now=StartRecoveryServer->GetTime();
                const FVector Top(Deck.GetCenter().X,Deck.GetCenter().Y,Deck.Max.Z+24.0);
                const bool bOnDeck=Origin.X>=Deck.Min.X-8 && Origin.X<=Deck.Max.X+8 && Origin.Y>=Deck.Min.Y-8 && Origin.Y<=Deck.Max.Y+8 &&
                    FMath::Abs(Origin.Z-Top.Z)<=12.0;
                auto Near=[&](const FBox& Stop,double Range) { return FVector::DistSquared2D(Deck.GetCenter(),Stop.GetCenter())<=Range*Range; };
                auto Steer=[&](const FVector& Point,double Speed) {
                    const FVector D=Point-Origin;
                    Command.ViewAngles=FVector(0,FMath::RadiansToDegrees(FMath::Atan2(D.Y,D.X)),0);
                    Command.ForwardMove=static_cast<float>(FMath::Clamp(D.Size2D()*4.0,0.0,Speed)); Command.SideMove=Command.UpMove=0.f; };
                if (BoardedTrain!=NextNode && bOnDeck) { BoardedTrain=NextNode; TrainWaitStart=-1.f; }
                if (BoardedTrain!=NextNode)
                {
                    if (TrainWaitStart<0.f) TrainWaitStart=Now;
                    if (Now-TrainWaitStart>15.f) { StopBlockedWalk(Origin,Command); return true; }
                    if (Near(Train.From,48.0))
                    {
                        // Step toward the deck only onto floor: the world's, or the deck itself.
                        const FVector Ahead=Origin+(Top-Origin).GetSafeNormal2D()*24.0; FQuakeCTraceResult Ground;
                        const auto [Mins,Maxs]=RouteTrace->StandingHull();
                        if (!RouteTrace->TraceEntityHull(Ahead,Ahead-FVector(0,0,32),Mins,Maxs,0,ClientEntity,Ground,Error)) return false;
                        if (!Ground.bStartSolid && !Ground.bAllSolid && Ground.Fraction<1.f) { Steer(Top,320.0); return true; }
                    }
                    // Hold at the boarding node, facing the track, until the deck comes.
                    Steer(Nodes[Path.Nodes[NextNode-1]].Origin+FVector(0,0,24),160.0);
                    if (FVector::DistSquared2D(Origin,Nodes[Path.Nodes[NextNode-1]].Origin)<=16.0*16.0)
                    { const FVector D=Top-Origin; Command.ViewAngles=FVector(0,FMath::RadiansToDegrees(FMath::Atan2(D.Y,D.X)),0); Command.ForwardMove=0.f; }
                    return true;
                }
                if (!bOnDeck && Origin.Z<Top.Z-48.0) { bRouteBlocked=true; Command.ForwardMove=Command.SideMove=Command.UpMove=0.f; return true; }
                // Off the deck at the far end, at the deck's height, the bot
                // has got off: it walks on to the node, and is not drawn back
                // over the gap after a deck that has already left.
                const FVector Ahead=(Train.To.GetCenter()-Train.From.GetCenter()).GetSafeNormal2D();
                const bool bOff=!bOnDeck && FMath::Abs(Origin.Z-(Train.To.Max.Z+24.0))<=24.0 &&
                    FVector::DistSquared2D(Origin,Train.To.GetCenter())<FVector::DistSquared2D(Origin,Train.From.GetCenter());
                // Back on the boarding side, pushed off or stepped back before
                // the deck left, it boards again as from the start, never
                // following a deck that has gone out over the gap.
                if (!bOnDeck && !bOff && FMath::Abs(Origin.Z-(Train.From.Max.Z+24.0))<=24.0)
                { BoardedTrain=INDEX_NONE; TrainWaitStart=-1.f; Command.ForwardMove=Command.SideMove=Command.UpMove=0.f; return true; }
                if (!bOff && !Near(Train.To,24.0))
                {
                    // Ride at the deck's leading end, as a player does, ready
                    // to step off as it comes in: from the middle a bot had
                    // only the deck's moment at the stop to cross half of it,
                    // and a rider going the other way could stand in its way.
                    const FVector Extent=Deck.GetExtent();
                    double Along=0.0;
                    if (!Ahead.IsNearlyZero())
                    {
                        Along=TNumericLimits<double>::Max();
                        if (FMath::Abs(Ahead.X)>.01) Along=FMath::Min(Along,(Extent.X-20.0)/FMath::Abs(Ahead.X));
                        if (FMath::Abs(Ahead.Y)>.01) Along=FMath::Min(Along,(Extent.Y-20.0)/FMath::Abs(Ahead.Y));
                        Along=FMath::Max(Along,0.0);
                    }
                    Steer(Top+Ahead*Along,320.0); return true;
                }
                // At the far end: walk off to the node as an ordinary arrival.
            }
            if (RouteTrace && Link.Type==0 && Fit.WalkLinkClear[Edge] &&
                !(Fit.SecretDoors.IsValidIndex(Edge) && Fit.SecretDoors[Edge].Entity>0))
            {
                bool bClear=false;
                if (!CheckDirectWalk(Nodes[Path.Nodes[NextNode-1]].Origin+FVector(0,0,24),Nodes[Index].Origin+FVector(0,0,24),
                    *RouteTrace,bClear,Error,true,0.0,TConstArrayView<int32>(ApproachTriggers))) return false;
                if (!bClear) { StopBlockedWalk(Origin,Command); return true; }
            }
            const bool bGeneratedWalk=Link.Type==0 && Fit.GeneratedWalk.IsValidIndex(Edge) && Fit.GeneratedWalk[Edge];
            const bool bGeneratedTeleport=Link.Type==2 && ArrivedTeleport!=NextNode;
            // Special walks, simulated drops and generated links are checked
            // live when planned, and again on every frame while followed: a
            // trigger or brush can change at any moment, and a bot at full
            // speed covers 32 units in a tenth of a second.
            const bool bImportedSpecial=!Fit.bGenerated &&
                ((Link.Type==0 && Fit.TolerantWalkCandidate.IsValidIndex(Edge) && Fit.TolerantWalkCandidate[Edge]) ||
                 (Link.Type==3 && Fit.DropLinkCandidate.IsValidIndex(Edge) && Fit.DropLinkCandidate[Edge]==2));
            if (RouteTrace && ((Fit.bGenerated && (bGeneratedWalk || bGeneratedTeleport) && StartRecoveryServer) || bImportedSpecial))
            {
                bool Clear=false;
                const bool bCommitted=LaunchedDrop==NextNode || LaunchedJump==NextNode || BoardedPlatform==NextNode || ArrivedTeleport==NextNode ||
                    IsIntentionalPlatformStep(Edge,NextNode,Origin);
                if (!PrepareSpecialLinks(*RouteTrace,Error) || !CheckLink(Path.Nodes[NextNode-1],Edge,*RouteTrace,Clear,Error,bCommitted)) return false;
                if (!Clear) { bRouteBlocked=true; Command.ForwardMove=Command.SideMove=Command.UpMove=0.f; return true; }
            }
            if (Fit.SecretDoors.IsValidIndex(Edge) && Fit.SecretDoors[Edge].Entity>0)
            {
                const FVector TargetDelta=Nodes[Index].Origin+FVector(0,0,24)-Origin;
                if (TargetDelta.SizeSquared2D()<=20.0*20.0 && FMath::Abs(TargetDelta.Z)<=32.0) { ++NextNode; continue; }
                const auto& Door=Fit.SecretDoors[Edge]; FVector DoorPosition;
                if (!SecretDoorPosition(Edge,DoorPosition,EngagedSecretDoor==NextNode))
                { bRouteBlocked=true; Command.ForwardMove=Command.SideMove=Command.UpMove=0.f; return true; }
                if (DoorPosition.Equals(Door.ClosedOrigin,1.0))
                {
                    const double X=FMath::Max3(Door.ClosedBounds.Min.X-Origin.X,0.0,Origin.X-Door.ClosedBounds.Max.X);
                    const double Y=FMath::Max3(Door.ClosedBounds.Min.Y-Origin.Y,0.0,Origin.Y-Door.ClosedBounds.Max.Y);
                    if (X*X+Y*Y<=60.0*60.0)
                    {
                        const float Time=StartRecoveryServer->GetTime();
                        if (EngagedSecretDoor==NextNode && SecretDoorShotTime>=0.f && Time-SecretDoorShotTime>4.f)
                        { bRouteBlocked=true; Command.ForwardMove=Command.SideMove=Command.UpMove=0.f; return true; }
                        const FVector Direction=Nodes[Index].Origin+FVector(0,0,24)-Origin;
                        Command.ViewAngles=FVector(0,FMath::RadiansToDegrees(FMath::Atan2(Direction.Y,Direction.X)),0);
                        Command.ForwardMove=320.f; Command.SideMove=Command.UpMove=0.f;
                        // Do not fire explosives at a nearby door. Switch to a
                        // shotgun if possible, otherwise use the axe.
                        FQuakeCDefinition Weapon,Shells; uint32 WeaponWord=0,ShellWord=0; float CurrentWeapon=0,Ammo=0;
                        auto& Host=StartRecoveryServer->GetHost(); const auto& Program=StartRecoveryServer->GetProgram();
                        if (!Program.FindField(TEXT("weapon"),Weapon) || !Program.FindField(TEXT("ammo_shells"),Shells) ||
                            !Host.ReadEntityField(ClientEntity,Weapon.Offset,1,&WeaponWord,Error) || !Host.ReadEntityField(ClientEntity,Shells.Offset,1,&ShellWord,Error)) return false;
                        FMemory::Memcpy(&CurrentWeapon,&WeaponWord,sizeof(CurrentWeapon)); FMemory::Memcpy(&Ammo,&ShellWord,sizeof(Ammo));
                        if (!FMath::IsFinite(CurrentWeapon) || !FMath::IsFinite(Ammo)) { Error=TEXT("Invalid secret-door weapon state"); return false; }
                        if (CurrentWeapon==16.f || CurrentWeapon==32.f) Command.Impulse=FQuakeBotArms::PlainImpulse(FQuakeCUserMove::GetGame(),Ammo>0.f);
                        else if (CurrentWeapon==1.f || CurrentWeapon==2.f || CurrentWeapon==4.f || CurrentWeapon==8.f || CurrentWeapon==64.f || CurrentWeapon==4096.f)
                        {
                            Command.bAttack=true;
                            if (EngagedSecretDoor!=NextNode) { EngagedSecretDoor=NextNode; SecretDoorShotTime=Time; }
                        }
                        else { bRouteBlocked=true; Command.ForwardMove=0.f; }
                        return true;
                    }
                }
            }
            if (Link.Type==6)
            {
                FBox Bounds;
                if (!Platforms || !Platforms->GetBounds(Edge,Bounds) || !Graph.GetTraversals().IsValidIndex(Link.Traversal))
                { bRouteBlocked=true; Command.ForwardMove=Command.SideMove=Command.UpMove=0.f; return true; }
                const auto& Ride=Graph.GetTraversals()[Link.Traversal];
                const FVector Board=Ride.Points[1]+FVector(0,0,24),Destination=Ride.Points[2]+FVector(0,0,24);
                if (BoardedPlatform!=NextNode && FMath::Abs(Origin.Z-(Bounds.Max.Z+23))<16 &&
                    (Fit.bGenerated ? (Origin.X>=Bounds.Min.X+8 && Origin.X<=Bounds.Max.X-8 && Origin.Y>=Bounds.Min.Y+8 && Origin.Y<=Bounds.Max.Y-8)
                        : FVector::Dist2D(Origin,Board)<10)) BoardedPlatform=NextNode;
                if (BoardedPlatform!=NextNode)
                {
                    const FVector Delta=Board-Origin;
                    Command.ViewAngles=FVector(0,FMath::RadiansToDegrees(FMath::Atan2(Delta.Y,Delta.X)),0);
                    Command.ForwardMove=200.f; Command.SideMove=Command.UpMove=0.f; return true;
                }
                if (Origin.Z<Destination.Z-30)
                {
                    // Hold the rider over its boarding point. Coasting in at
                    // walking speed can reach the deck's edge, where the rising
                    // lift wedges it against the shaft and plat_crush reverses.
                    FVector Velocity2D=FVector::ZeroVector; FQuakeCDefinition VelocityField; uint32 Words[3]; float V[3];
                    if (StartRecoveryServer && StartRecoveryServer->GetProgram().FindField(TEXT("velocity"),VelocityField))
                    {
                        if (!StartRecoveryServer->GetHost().ReadEntityField(ClientEntity,VelocityField.Offset,3,Words,Error)) return false;
                        FMemory::Memcpy(V,Words,sizeof(V)); if (FMath::IsFinite(V[0]) && FMath::IsFinite(V[1])) Velocity2D=FVector(V[0],V[1],0);
                    }
                    const FVector Desired=FVector(Board.X-Origin.X,Board.Y-Origin.Y,0)*5.0-Velocity2D*.75;
                    Command.SideMove=Command.UpMove=0.f; Command.ForwardMove=0.f;
                    if (Desired.SizeSquared2D()>1.0)
                    {
                        Command.ViewAngles=FVector(0,FMath::RadiansToDegrees(FMath::Atan2(Desired.Y,Desired.X)),0);
                        Command.ForwardMove=static_cast<float>(FMath::Min(Desired.Size2D(),160.0));
                    }
                    return true;
                }
            }
            if (Link.Type==2)
            {
                const FVector Destination=Nodes[Index].Origin+FVector(0,0,24);
                if (ArrivedTeleport!=NextNode)
                {
                    FVector Entry,Exit; FBox Trigger(ForceInit);
                    if (!Teleports || !Teleports->GetEntry(Edge,Entry,&Exit,&Trigger))
                    { bRouteBlocked=true; Command.ForwardMove=Command.SideMove=Command.UpMove=0.f; return true; }
                    if (Teleports->WasTriggeredSince(Edge,ClientEntity,TeleportReceiptSequence)) ArrivedTeleport=NextNode;
                    else
                    {
                        // A teleporter can set down over a floor that opens,
                        // as dm2's lava bridge does. While it is open the
                        // exit is a fall into what lies under it: wait for
                        // another route rather than step in.
                        bool bBurns=false;
                        if (RouteTrace && !FQuakeBotLedgeGuard::IsTeleportBurning(RouteTrace->GetServer(),*RouteTrace,ClientEntity,Trigger,bBurns,Error)) return false;
                        if (bBurns) { StopBlockedWalk(Origin,Command); return true; }
                        FVector Direction=Entry-Origin; Direction.Z=0;
                        if (Direction.SizeSquared2D()<8.0*8.0)
                        {
                            Direction=Entry-Nodes[Path.Nodes[NextNode-1]].Origin; Direction.Z=0;
                            if (Direction.SizeSquared2D()<1.0) Direction=FVector(1,0,0);
                        }
                        Command.ViewAngles=FVector(0,FMath::RadiansToDegrees(FMath::Atan2(Direction.Y,Direction.X)),0);
                        Command.ForwardMove=220.f; Command.SideMove=Command.UpMove=0.f; return true;
                    }
                }
                if (Teleports && Teleports->IsPad(Edge) && StartRecoveryServer && ClientEntity>0)
                {
                    FVector Velocity,Entry,Landing; int32 Flags=0,Water=0; FBox Pad(ForceInit); FQuakeBotGeneratedNav::FPad Thrown;
                    if (!ReadSwimState(*StartRecoveryServer,ClientEntity,Velocity,Flags,Water,Error)) return false;
                    if (!Teleports->GetEntry(Edge,Entry,&Landing,&Pad)) Landing=Destination;
                    const bool bOnPad=Pad.IsValid && Pad.Intersect(FBox(Origin+FVector(-17,-17,-25),Origin+FVector(17,17,33)));
                    Command.ForwardMove=Command.SideMove=Command.UpMove=0.f;
                    const auto Push=[&](const FVector& Wish) {
                        if (Wish.SizeSquared2D()<1.0) return;
                        Command.ViewAngles=FVector(0,FMath::RadiansToDegrees(FMath::Atan2(Wish.Y,Wish.X)),0);
                        Command.ForwardMove=static_cast<float>(FMath::Min(Wish.Size2D(),320.0));
                    };
                    if (Water==0 && (bOnPad || (Flags&512)==0))
                    {
                        if (Teleports->GetFlight(ClientEntity,TeleportReceiptSequence,Thrown))
                            Push(FQuakeBotGeneratedNav::SteerFall(Origin,Velocity,Thrown.Aim,Thrown.Gravity,Thrown.bFlight));
                        return true;
                    }
                    // Down somewhere else, short of it or knocked aside: another way from here.
                    if (Water!=0 || FVector::Dist2D(Origin,Landing)>192.0 || FMath::Abs(Origin.Z-Landing.Z)>48.0)
                    { bRouteBlocked=bRouteLost=true; return true; }
                    // Down where it should be, at speed: brake, then walk to the node.
                    if (FVector::Dist2D(Origin,Destination)>32.0 || Velocity.Size2D()>330.0)
                    { Push(FVector(Destination.X-Origin.X,Destination.Y-Origin.Y,0)*5.0-FVector(Velocity.X,Velocity.Y,0)*.75); return true; }
                    ++NextNode; continue;
                }
                if (FVector::Dist2D(Origin,Destination)<=48 && FMath::Abs(Origin.Z-Destination.Z)<=96)
                { ++NextNode; continue; }
            }
            if (Link.Type==3 && Fit.DropLinkCandidate[Edge]!=2 && LaunchedDrop!=NextNode)
            {
                if (!bAllowDrops) { Error=TEXT("Unsupported navigation drop"); return false; }
                // Node arrival is looser than launch alignment. Even without
                // a traversal, start from the point the drop screen checked.
                const FVector Delta=Graph.GetDropLaunch(Link,Nodes[Path.Nodes[NextNode-1]].Origin)+FVector(0,0,24)-Origin;
                // A bot already below the launch went over the edge short of
                // it, stepping aside in a fight or thrown by a hit, and has
                // made the drop: steering for the launch held it under it,
                // pressed against the ledge's side. Falling, or down on the
                // landing's floor, it carries on to the landing; on some
                // other floor, it plans again from there.
                if (Delta.Z>32.0 && StartRecoveryServer && ClientEntity>0)
                {
                    FVector Velocity; int32 Flags=0,Water=0;
                    if (!ReadSwimState(*StartRecoveryServer,ClientEntity,Velocity,Flags,Water,Error)) return false;
                    if ((Flags&512)!=0 && FMath::Abs(Origin.Z-(Nodes[Index].Origin.Z+24.0))>32.0)
                    { bRouteBlocked=bRouteLost=true; Command.ForwardMove=Command.SideMove=Command.UpMove=0.f; return true; }
                    LaunchedDrop=NextNode;
                }
                else if (FVector2D(Delta.X,Delta.Y).SizeSquared()>12.0*12.0 || FMath::Abs(Delta.Z)>32.0)
                {
                    Command.ViewAngles=FVector(0,FMath::RadiansToDegrees(FMath::Atan2(Delta.Y,Delta.X)),0);
                    Command.ForwardMove=320.f; Command.SideMove=Command.UpMove=0.f; return true;
                }
                LaunchedDrop=NextNode;
            }
            if (Link.Type==3 && StartRecoveryServer && ClientEntity>0)
            {
                // Over the edge, steer the fall onto the landing. Quake's air
                // control adds speed along the wish only up to 30 units a
                // second, so a bot wishing straight at the landing while
                // already moving that way faster changes nothing, and the
                // sideways speed it left the edge with carries it wide: one
                // running down dm4's ledge to its launch from the north went
                // over still moving south at 90 units a second and came down
                // in the lava beside the floor it was dropping to. Wishing
                // along the difference between the velocity that reaches the
                // landing and the one it has puts the air control on the
                // error, which it takes out in a few frames.
                FVector Velocity; int32 Flags=0,Water=0;
                if (!ReadSwimState(*StartRecoveryServer,ClientEntity,Velocity,Flags,Water,Error)) return false;
                const FVector Landing=Graph.GetDropLanding(Link)+FVector(0,0,24);
                const double Gravity=FQuakeCvars::Get().GetFloat(TEXT("sv_gravity"),800.f),Fall=Origin.Z-Landing.Z;
                if ((Flags&512)==0 && Water==0 && Gravity>0.0 && Fall>0.0)
                {
                    // Time to come down to the landing's height.
                    const double Seconds=(Velocity.Z+FMath::Sqrt(Velocity.Z*Velocity.Z+2.0*Gravity*Fall))/Gravity;
                    const FVector Miss=FVector(Landing.X-Origin.X,Landing.Y-Origin.Y,0)/FMath::Max(Seconds,0.05)-FVector(Velocity.X,Velocity.Y,0);
                    Command.SideMove=Command.UpMove=0.f; Command.ForwardMove=0.f;
                    if (Miss.SizeSquared2D()>8.0*8.0)
                    {
                        Command.ViewAngles=FVector(0,FMath::RadiansToDegrees(FMath::Atan2(Miss.Y,Miss.X)),0);
                        Command.ForwardMove=320.f;
                    }
                    else
                    {
                        const FVector Delta=Landing-Origin;
                        Command.ViewAngles=FVector(0,FMath::RadiansToDegrees(FMath::Atan2(Delta.Y,Delta.X)),0);
                    }
                    return true;
                }
            }
            if (LaunchedJump==NextNode && Fit.SimulatedJumps.IsValidIndex(Edge) && Fit.SimulatedJumps[Edge].bDouble &&
                DoubleJump.GetStage()!=FQuakeBotDoubleJump::EStage::Landed)
            {
                if (!StartRecoveryServer) { Error=TEXT("Navigation jump client is unavailable"); return false; }
                FVector Velocity; int32 Flags=0,Water=0;
                if (!ReadSwimState(*StartRecoveryServer,ClientEntity,Velocity,Flags,Water,Error)) return false;
                FollowDoubleJump(Origin,Velocity,(Flags&512)!=0,Command);
                if (bRouteBlocked || DoubleJump.GetStage()!=FQuakeBotDoubleJump::EStage::Landed) return true;
            }
            if (FQuakeBotNavigation::IsJumpLink(Link.Type) && LaunchedJump!=NextNode)
            {
                if (!bAllowJumps || !Graph.GetTraversals().IsValidIndex(Link.Traversal))
                { Error=TEXT("Unsupported navigation jump"); return false; }
                const auto& Jump=Graph.GetTraversals()[Link.Traversal];
                if (!StartRecoveryServer) { Error=TEXT("Navigation jump client is unavailable"); return false; }
                FVector Velocity; int32 Flags=0,Water=0;
                if (!ReadSwimState(*StartRecoveryServer,ClientEntity,Velocity,Flags,Water,Error)) return false;
                const bool bGrounded=(Flags&512)!=0;
                if (Fit.JumpLinkCandidate.IsValidIndex(Edge) && Fit.JumpLinkCandidate[Edge]==2 && Fit.SimulatedJumps.IsValidIndex(Edge))
                {
                    // Recheck the predicted path and the landing's exits until
                    // committed; either can be blocked after planning.
                    if (!RouteTrace) { bRouteBlocked=true; Command.ForwardMove=Command.SideMove=Command.UpMove=0.f; return true; }
                    // The world has moved on since planning; capture triggers afresh.
                    LiveTriggerTrace=nullptr; bool bClear=false,bExit=false;
                    // Generated walks, the ways out among them, are only known to
                    // be clear in the frame their triggers were captured in.
                    if (Fit.bGenerated && !PrepareSpecialLinks(*RouteTrace,Error)) return false;
                    if (!IsSimulatedPathClear(Edge,*RouteTrace,bClear,Error) || (bClear && !HasUsableExit(Index,*RouteTrace,true,bExit,Error))) return false;
                    const bool bDouble=Fit.SimulatedJumps[Edge].bDouble;
                    // Gravity can change after planning too.
                    if (!bClear || !bExit || (bDouble && !MayDoubleJump()))
                    { bRouteBlocked=true; Command.ForwardMove=Command.SideMove=Command.UpMove=0.f; return true; }
                    const FVector Takeoff=Fit.SimulatedJumps[Edge].Takeoff,Runup=Fit.SimulatedJumps[Edge].Runup;
                    if (JumpRunup!=NextNode)
                    {
                        // Until the run-up starts, the way to it is outside the predicted path.
                        bool bOpen=false; if (!IsSegmentOpen(Origin,Runup,*RouteTrace,bOpen,Error)) return false;
                        if (!bOpen) { bRouteBlocked=true; Command.ForwardMove=Command.SideMove=Command.UpMove=0.f; return true; }
                    }
                    const FVector Destination=Nodes[Index].Origin+FVector(0,0,24),Direction=(Destination-Takeoff).GetSafeNormal2D();
                    if (JumpRunup!=NextNode)
                    {
                        if (!SettleJumpRunup(Runup-Origin,Velocity,Command)) return true;
                        if (!bGrounded) { Command.ForwardMove=Command.SideMove=Command.UpMove=0.f; return true; }
                        JumpRunup=NextNode;
                        if (bDouble) DoubleJump.Begin({Runup,Takeoff,Fit.SimulatedJumps[Edge].Step,Destination});
                    }
                    if (bDouble) return FollowDoubleJump(Origin,Velocity,bGrounded,Command);
                    if (FVector::DotProduct(Origin-Takeoff,Direction)<0.0)
                    {
                        const FVector Delta=Destination-Origin;
                        Command.ViewAngles=FVector(0,FMath::RadiansToDegrees(FMath::Atan2(Delta.Y,Delta.X)),0);
                        Command.ForwardMove=320.f; Command.SideMove=Command.UpMove=0.f; return true;
                    }
                    // Do not commit to a predicted jump without ground
                    // contact, forward speed and alignment with the landing.
                    // Quake II's players run at 300, and a hair less by its rounding.
                    if (!bGrounded || !IsJumpVelocityAligned(Velocity,Direction,FQuakeCUserMove::RunSpeed()-20.0))
                    { bRouteBlocked=true; Command.ForwardMove=Command.SideMove=Command.UpMove=0.f; return true; }
                    LaunchedJump=NextNode; Command.bJump=true;
                }
                else
                {
                    const FVector Runup=Jump.Points[0]+FVector(0,0,24),Takeoff=Jump.Points[1]+FVector(0,0,24);
                    if (JumpRunup!=NextNode)
                    {
                        if (!SettleJumpRunup(Runup-Origin,Velocity,Command)) return true;
                        if (!bGrounded) { Command.ForwardMove=Command.SideMove=Command.UpMove=0.f; return true; }
                        JumpRunup=NextNode;
                    }
                    const FVector Delta=Takeoff-Origin;
                    if (Delta.SizeSquared2D()>12.0*12.0 || FMath::Abs(Delta.Z)>32.0)
                    {
                        Command.ViewAngles=FVector(0,FMath::RadiansToDegrees(FMath::Atan2(Delta.Y,Delta.X)),0);
                        Command.ForwardMove=320.f; Command.SideMove=Command.UpMove=0.f; return true;
                    }
                    const FVector Direction=(Jump.Points[2]-Jump.Points[1]).GetSafeNormal2D();
                    if (!bGrounded || !IsJumpVelocityAligned(Velocity,Direction,0.0))
                    { bRouteBlocked=true; Command.ForwardMove=Command.SideMove=Command.UpMove=0.f; return true; }
                    LaunchedJump=NextNode; Command.bJump=true;
                }
            }
            }
        }
        const FVector Delta=Nodes[Index].Origin+FVector(0,0,24)-Origin;
        const bool bSpecialTarget=NextNode>0 && Graph.GetLinks().IsValidIndex(Path.Links[NextNode-1]) && Graph.GetLinks()[Path.Links[NextNode-1]].Type!=0;
        const int32 Incoming=NextNode>0 ? Path.Links[NextNode-1] : INDEX_NONE;
        const bool bPlainWalk=Graph.GetLinks().IsValidIndex(Incoming) && Graph.GetLinks()[Incoming].Type==0 &&
            Fit.WalkLinkClear[Incoming] && !(Fit.SecretDoors.IsValidIndex(Incoming) && Fit.SecretDoors[Incoming].Entity>0);
        // An anchor on an ordinary walk is somewhere to pass, not somewhere
        // to stand. Made to touch each one within twenty units, a bot swings
        // round every corner on the momentum of the last leg: the bearing to
        // a near point turns fast for anything not already running straight
        // at it, so the wish direction on a route turned at a median of 81
        // degrees a second and the view followed it, where a recorded
        // player's view turns at 10. Once the run from here to the anchor
        // after this one is open, this one has done its job.
        bool bPass=false;
        // Near enough that the anchor's visit and its link's success are
        // still true things to record. Twice this measured the same.
        static constexpr double PassRadius=96.0;
        // A route planned while running starts at the nearest node, which
        // is often one the bot has just run past. Going back to touch it is
        // a turn round for nothing when the run on to the next node is
        // open, so a start node behind a moving bot may be passed from
        // further off than one ahead.
        double Reach=PassRadius;
        if (RouteTrace && ClientEntity>0 && NextNode==0 && bDirectStart && !bAlternateStart && !bActiveSwimRecovery &&
            Delta.SizeSquared2D()>PassRadius*PassRadius && Delta.SizeSquared2D()<=256.0*256.0)
        {
            FVector Velocity; int32 Flags=0,Water=0;
            if (!ReadSwimState(RouteTrace->GetServer(),ClientEntity,Velocity,Flags,Water,Error)) return false;
            if (Velocity.SizeSquared2D()>200.0*200.0 &&
                FVector::DotProduct(Velocity.GetSafeNormal2D(),FVector(Delta.X,Delta.Y,0).GetSafeNormal())<0.0) Reach=256.0;
        }
        if (RouteTrace && !bStillSwimRecovery && !bSwimArrival && !bSpecialTarget &&
            (bPlainWalk || (NextNode==0 && bDirectStart && !bAlternateStart && !bActiveSwimRecovery)) &&
            Delta.SizeSquared2D()>20.0*20.0 && Delta.SizeSquared2D()<=Reach*Reach && FMath::Abs(Delta.Z)<=32.0 &&
            !(PassRefusedNode==NextNode && FVector::DistSquared(PassRefusedOrigin,Origin)<12.0*12.0))
        {
            FVector Beyond; bool bBeyond=false;
            const int32 Outgoing=Path.Links.IsValidIndex(NextNode) ? Path.Links[NextNode] : INDEX_NONE;
            if (Graph.GetLinks().IsValidIndex(Outgoing) && Graph.GetLinks()[Outgoing].Type==0 && Fit.WalkLinkClear[Outgoing] &&
                !(Fit.SecretDoors.IsValidIndex(Outgoing) && Fit.SecretDoors[Outgoing].Entity>0) &&
                Nodes.IsValidIndex(Graph.GetLinks()[Outgoing].Target))
            { Beyond=Nodes[Graph.GetLinks()[Outgoing].Target].Origin+FVector(0,0,24); bBeyond=true; }
            // The leg being walked has to be open as well. Something newly in
            // its way is a blocked route to report and learn from, not a
            // corner to slip round; and the last anchor before a pickup or a
            // button is approached the way its planner verified, never cut.
            bool bLegOpen=bBeyond;
            if (bBeyond && !CheckDirectWalk(Origin,Origin+Delta,*RouteTrace,bLegOpen,Error)) return false;
            if (bLegOpen && !CheckOpenRun(Origin,Beyond,*RouteTrace,bPass,Error)) return false;
            if (!bPass) { PassRefusedNode=NextNode; PassRefusedOrigin=Origin; }
        }
        // Within reach of a point more than a step above, on a floor with
        // something in the way straight up to it, a bot is under a ledge,
        // not at the point: the height allowed here is for a point set a
        // little over its floor. It came off the route, or the route's walk
        // up was never one: on what dm3's bots make, bots came to the face
        // of the stairs south of the corridor at (128, -768), counted the
        // point on them reached, and walked into the face for the next.
        if (RouteTrace && ClientEntity>0 && !bStillSwimRecovery && !bSwimArrival && !bPass && !bSpecialTarget &&
            Delta.SizeSquared2D()<=20.0*20.0 && Delta.Z>24.0 && Delta.Z<=32.0)
        {
            FVector Velocity; int32 Flags=0,Water=0;
            if (!ReadSwimState(RouteTrace->GetServer(),ClientEntity,Velocity,Flags,Water,Error)) return false;
            if ((Flags&512) && Water==0)
            {
                FQuakeCTraceResult Up;
                const auto [Mins,Maxs]=RouteTrace->StandingHull();
                if (!RouteTrace->TraceWorldHull(Origin,Origin+Delta,Mins,Maxs,Up,Error)) return false;
                if (Up.bStartSolid || Up.bAllSolid || Up.Fraction<1.f)
                { bRouteBlocked=bRouteLost=true; Command.ForwardMove=Command.SideMove=Command.UpMove=0.f; return true; }
            }
        }
        if (!bStillSwimRecovery && (bSwimArrival || bPass || (FVector2D(Delta.X,Delta.Y).SizeSquared()<=20.0*20.0 && FMath::Abs(Delta.Z)<=(bSpecialTarget ? 8.0 : 32.0))))
        {
            // Arrival tolerance must not cut across the inside of a corner.
            // Keep approaching the current anchor until the actual turn clears.
            if (RouteTrace && !bSpecialTarget && !bSwimArrival && !bPass && Delta.SizeSquared2D()>1.0)
            {
                FVector TurnTarget; bool bCheckTurn=false;
                const int32 Outgoing=Path.Links.IsValidIndex(NextNode) ? Path.Links[NextNode] : INDEX_NONE;
                if (Graph.GetLinks().IsValidIndex(Outgoing) && Graph.GetLinks()[Outgoing].Type==0 && Fit.WalkLinkClear[Outgoing])
                { TurnTarget=Nodes[Graph.GetLinks()[Outgoing].Target].Origin+FVector(0,0,24); bCheckTurn=true; }
                else if (NextNode==Path.Nodes.Num()-1 && bHasFinalPoint) { TurnTarget=FinalPoint; bCheckTurn=true; }
                bool bTurnClear=true;
                if (bCheckTurn && !CheckDirectWalk(Origin,TurnTarget,*RouteTrace,bTurnClear,Error,true,
                    NextNode==Path.Nodes.Num()-1 && bFinalPickupApproach ? 20.25 : 0.0)) return false;
                if (!bTurnClear)
                {
                    bool bStepClear=false;
                    if (!CheckWalkingStep(Origin,Origin+Delta,*RouteTrace,bStepClear,Error)) return false;
                    if (!bStepClear) { StopBlockedWalk(Origin,Command); return true; }
                    FVector Velocity=FVector::ZeroVector; int32 Flags=0,Water=0;
                    if (ClientEntity>0 && !ReadSwimState(RouteTrace->GetServer(),ClientEntity,Velocity,Flags,Water,Error)) return false;
                    const FVector Desired=FVector(Delta.X,Delta.Y,0)*5.0-FVector(Velocity.X,Velocity.Y,0)*.75;
                    double WishSpeed=FMath::Min(Desired.Size2D(),160.0);
                    // Ground friction holds still a client asking for much
                    // less than this, a few units short of the anchor and
                    // never close enough to take the turn.
                    if (Velocity.SizeSquared2D()<=20.0*20.0 && FVector::DotProduct(Desired,Delta)>0.0) WishSpeed=FMath::Max(WishSpeed,100.0);
                    Command.ViewAngles=FVector(0,FMath::RadiansToDegrees(FMath::Atan2(Desired.Y,Desired.X)),0);
                    Command.ForwardMove=static_cast<float>(WishSpeed); Command.SideMove=Command.UpMove=0.f;
                    return true;
                }
            }
            if (Path.Links.IsValidIndex(NextNode) && Path.Links[NextNode]<-1)
            {
                const int32 Outgoing=-Path.Links[NextNode]-2;
                if (!SharedNavigation) { bRouteBlocked=true; Command.ForwardMove=Command.SideMove=Command.UpMove=0.f; return true; }
                const auto& Walks=SharedNavigation->GetScoutedWalks(Graph);
                if (Walks.IsValidIndex(Outgoing) && Walks[Outgoing].Kind==EQuakeBotNavTraversal::Swim)
                {
                    bool bReady=false;
                    if (!PrepareScoutedSwim(Outgoing,Origin,Nodes[Index].Origin+FVector(0,0,24),Command,bReady,Error)) return false;
                    if (!bReady) return true;
                }
                else
                {
                PreparingWalkEdge=Path.Links[NextNode];
                // Snapshot simulation starts at the node with zero velocity.
                // Settle onto that node before committing to the candidate.
                FQuakeCDefinition Velocity,Flags,Water; uint32 Words[3],FlagWord=0,WaterWord=0; float V[3],FlagValue=0,WaterValue=0;
                if (!StartRecoveryServer || !StartRecoveryServer->GetProgram().FindField(TEXT("velocity"),Velocity) ||
                    !StartRecoveryServer->GetProgram().FindField(TEXT("flags"),Flags) || !StartRecoveryServer->GetProgram().FindField(TEXT("waterlevel"),Water) ||
                    !StartRecoveryServer->GetHost().ReadEntityField(ClientEntity,Velocity.Offset,3,Words,Error) ||
                    !StartRecoveryServer->GetHost().ReadEntityField(ClientEntity,Flags.Offset,1,&FlagWord,Error) ||
                    !StartRecoveryServer->GetHost().ReadEntityField(ClientEntity,Water.Offset,1,&WaterWord,Error)) return false;
                FMemory::Memcpy(V,Words,sizeof(V)); FMemory::Memcpy(&FlagValue,&FlagWord,sizeof(FlagValue)); FMemory::Memcpy(&WaterValue,&WaterWord,sizeof(WaterValue));
                if (!FMath::IsFinite(V[0]) || !FMath::IsFinite(V[1]) || !FMath::IsFinite(V[2]) || !FMath::IsFinite(FlagValue) ||
                    FlagValue<0 || FlagValue>=16777216.f || !FMath::IsFinite(WaterValue)) { Error=TEXT("Invalid scouted walk entry state"); return false; }
                if (WaterValue!=0.f)
                {
                    if (SharedNavigation) SharedNavigation->MarkScoutedWalkBlocked(Graph,-Path.Links[NextNode]-2,StartRecoveryServer->GetTime());
                    bRouteBlocked=true; Command.ForwardMove=Command.SideMove=Command.UpMove=0.f; return true;
                }
                // A client still in the air from a step or a jump lands and
                // settles like any other: the walk is not blocked for that.
                const bool bOnGround=(static_cast<int32>(FlagValue)&512)!=0;
                const FVector Velocity2D(V[0],V[1],0);
                // Standing within settling distance of the start but on
                // another floor, a step below its lip say, a bot is as near
                // as it will get: the walk can't begin from here.
                if (bOnGround && Delta.SizeSquared2D()<=4.0*4.0 && Velocity2D.SizeSquared2D()<=20.0*20.0 &&
                    FMath::Abs(V[2])<=20.f && FMath::Abs(Delta.Z)>8.0)
                {
                    if (SharedNavigation) SharedNavigation->MarkScoutedWalkBlocked(Graph,-Path.Links[NextNode]-2,StartRecoveryServer->GetTime());
                    bRouteBlocked=bRouteLost=true; Command.ForwardMove=Command.SideMove=Command.UpMove=0.f; return true;
                }
                if (!bOnGround || Delta.SizeSquared2D()>4.0*4.0 || Velocity2D.SizeSquared2D()>20.0*20.0 || FMath::Abs(V[2])>20.f || FMath::Abs(Delta.Z)>8.0)
                {
                    const FVector Desired=FVector(Delta.X,Delta.Y,0)*5.0-Velocity2D*.75;
                    double WishSpeed=FMath::Min(Desired.Size2D(),160.0);
                    const double Distance=Delta.Size2D();
                    const double Toward=Distance>0.0 ? FVector::DotProduct(Velocity2D,FVector(Delta.X,Delta.Y,0))/Distance : 0.0;
                    if (Distance>4.0 && Toward<5.0*Distance && FMath::Abs(V[2])<=20.f && FVector::DotProduct(Desired,Delta)>0.0)
                    {
                        // A weak proportional command can balance gravity on
                        // a ramp without ever reaching the source, and on a
                        // grating, where Quake doubles friction at each gap
                        // ahead, holds a bot to a crawl. Push an approach
                        // slower than it can stop from up to that speed, then
                        // retain the usual damping and strict entry limits
                        // as it arrives.
                        LiveTriggerTrace=nullptr; bool bClear=false;
                        if (!IsSegmentOpen(Origin,Origin+Delta,*RouteTrace,bClear,Error) ||
                            (bClear && !CheckWalkingStep(Origin,Origin+Delta,*RouteTrace,bClear,Error))) return false;
                        // Braking can turn the command away from the source.
                        // Check that heading too, with room for carried drift,
                        // ramp clipping and the native 18-unit walking step.
                        const FVector Ahead=Origin+Desired.GetSafeNormal2D()*16.0;
                        if (bClear && !CheckWalkingStep(Origin,Ahead,*RouteTrace,bClear,Error)) return false;
                        FBox ApproachBounds(Origin,Origin); ApproachBounds+=Ahead;
                        ApproachBounds.Min-=FVector(24,24,42); ApproachBounds.Max+=FVector(24,24,50);
                        if (bClear && !IsBoxClearOfTriggers(ApproachBounds,*RouteTrace,bClear,Error)) return false;
                        if (!bClear) { StopBlockedWalk(Origin,Command); return true; }
                        WishSpeed=160.0;
                    }
                    Command.ViewAngles=FVector(0,FMath::RadiansToDegrees(FMath::Atan2(Desired.Y,Desired.X)),0);
                    Command.ForwardMove=static_cast<float>(WishSpeed); Command.SideMove=Command.UpMove=0.f; return true;
                }
                }
            }
            if (SharedNavigation && LastVisitedNode!=Index)
            { SharedNavigation->RecordVisit(Graph,Index); LastVisitedNode=Index; }
            if (SharedNavigation && NextNode>0 && ObservedWalk==Path.Links[NextNode-1] &&
                FVector::DistSquared(ObservedWalkStart,Origin)>=16.0*16.0)
            {
                if (ObservedWalk<-1) SharedNavigation->RecordScoutedTraversal(Graph,-ObservedWalk-2);
                else SharedNavigation->RecordTraversal(Graph,ObservedWalk);
            }
            if (NextNode>0) LocalRouteFailures.Succeeded(Path.Links[NextNode-1]);
            if (NextNode>0 && RouteTrace)
            {
                const int32 Completed=Path.Links[NextNode-1];
                const bool Ordinary=Graph.GetLinks().IsValidIndex(Completed) && Graph.GetLinks()[Completed].Type==0 &&
                    (!Fit.SecretDoors.IsValidIndex(Completed) || Fit.SecretDoors[Completed].Entity<=0);
                const bool Scouted=Completed<-1 && Completed!=MIN_int32 && SharedNavigation &&
                    SharedNavigation->GetScoutedWalks(Graph).IsValidIndex(-Completed-2) &&
                    SharedNavigation->GetScoutedWalks(Graph)[-Completed-2].Kind==EQuakeBotNavTraversal::Walk;
                RouteIntentMemory.SetContext(Path.Nodes.Last(),ClientEntity>0 ? RouteTrace->GetServer().GetHost().GetEntityGeneration(ClientEntity) : 0,
                    Fit.ReachabilityRevision,Nodes.Num(),RouteTrace->GetServer().GetTime());
                if (Ordinary || Scouted)
                    RouteIntentMemory.Observe(Completed,Path.Nodes[NextNode-1],Index,RouteTrace->GetServer().GetTime());
                else ClearRouteIntentMemory();
            }
            PreparingWalkEdge=INDEX_NONE; ObservedWalk=INDEX_NONE; PassRefusedNode=INDEX_NONE; ++NextNode; continue;
        }
        // Predicted stairs/descents, learned corridors and devices retain
        // their own live checks; a straight short step cannot model them.
        if (RouteTrace && !bStillSwimRecovery && (bPlainWalk || (NextNode==0 && bDirectStart)))
        {
            bool bClear=true;
            if (NextNode==0 && bDirectStart && !CheckDirectWalk(Origin,Origin+Delta,*RouteTrace,bClear,Error,true,0.0,TConstArrayView<int32>(ApproachTriggers))) return false;
            if (bClear && !CheckWalkingStep(Origin,Origin+Delta,*RouteTrace,bClear,Error,0.0,TConstArrayView<int32>(ApproachTriggers))) return false;
            if (!bClear)
            {
                bool bWait=false;
                if (!IsWaitingForDoor(Origin,Origin+Delta,*RouteTrace,bWait,Error)) return false;
                if (!bWait) { StopBlockedWalk(Origin,Command); return true; }
            }
            else DoorWait=INDEX_NONE;
        }
        Command.ViewAngles=FVector(0,FMath::RadiansToDegrees(FMath::Atan2(Delta.Y,Delta.X)),0);
        if (SharedNavigation && NextNode>0 && !bSpecialTarget && ObservedWalk!=Path.Links[NextNode-1])
        { ObservedWalk=Path.Links[NextNode-1]; ObservedWalkStart=ObservedWalkPrevious=Origin; }
        Command.ForwardMove=320.f; Command.SideMove=0.f; Command.UpMove=0.f;
        return true;
    }
    if (bHasFinalPoint)
    {
        const FVector Delta=FinalPoint-Origin;
        if (RouteTrace && !bFinalSwim)
        {
            bool bClear=false;
            if (!CheckDirectWalk(Origin,FinalPoint,*RouteTrace,bClear,Error,false,bFinalPickupApproach ? 20.25 : 0.0)) return false;
            if (bClear && !CheckWalkingStep(Origin,FinalPoint,*RouteTrace,bClear,Error,bFinalPickupApproach ? 20.25 : 0.0)) return false;
            if (!bClear) { StopBlockedWalk(Origin,Command); return true; }
        }
        if (FVector2D(Delta.X,Delta.Y).SizeSquared()>FinalArrivalRadius*FinalArrivalRadius || FMath::Abs(Delta.Z)>32.0)
        {
            Command.ViewAngles=FVector(0,FMath::RadiansToDegrees(FMath::Atan2(Delta.Y,Delta.X)),0);
            Command.ForwardMove=320.f; Command.SideMove=Command.UpMove=0.f; return true;
        }
    }
    Command.ForwardMove=Command.SideMove=Command.UpMove=0.f; bArrived=true; return true;
}

void FQuakeBotNavigator::AbandonStuckRoute(float Time)
{
    if (SharedNavigation) SharedNavigation->RequestScout(LastRouteOrigin-FVector(0,0,24),Time);
    int32 Edge=INDEX_NONE;
    if (bPreparingSwim && PreparingSwimEdge>=0) Edge=-PreparingSwimEdge-2;
    else if (PreparingWalkEdge<-1) Edge=PreparingWalkEdge;
    else if (NextNode>0 && NextNode<Path.Nodes.Num() && Path.Links.IsValidIndex(NextNode-1)) Edge=Path.Links[NextNode-1];
    if (Edge!=INDEX_NONE)
    {
        LocalRouteFailures.Block(Edge,Time);
        if (SharedNavigation) SharedNavigation->MarkRouteBlocked(Graph,Edge,Time);
    }
    else if (NextNode==0 && !Path.Nodes.IsEmpty())
        MarkApproachBlocked(LastRouteOrigin,Graph.GetNodes()[Path.Nodes[0]].Origin+FVector(0,0,24),Time);
    else if (NextNode>=Path.Nodes.Num() && bHasFinalPoint && !Path.Nodes.IsEmpty())
        MarkApproachBlocked(Graph.GetNodes()[Path.Nodes.Last()].Origin+FVector(0,0,24),FinalPoint,Time);
    bRouteBlocked=true;
}

bool FQuakeBotNavigator::IsUsingPlatform() const
{
    if (NextNode<=0 || !Path.Links.IsValidIndex(NextNode-1) || !Graph.GetLinks().IsValidIndex(Path.Links[NextNode-1])) return false;
    const int32 Type=Graph.GetLinks()[Path.Links[NextNode-1]].Type;
    return Type==6 || Type==7;
}

bool FQuakeBotNavigator::IsRidingDeck() const
{
    if (NextNode<=0 || !Path.Links.IsValidIndex(NextNode-1) || !Graph.GetLinks().IsValidIndex(Path.Links[NextNode-1])) return false;
    const int32 Type=Graph.GetLinks()[Path.Links[NextNode-1]].Type;
    return (Type==6 && BoardedPlatform==NextNode) || (Type==7 && BoardedTrain==NextNode);
}

bool FQuakeBotNavigator::IsUsingSecretDoor() const
{
    return NextNode>0 && Path.Links.IsValidIndex(NextNode-1) && Fit.SecretDoors.IsValidIndex(Path.Links[NextNode-1]) &&
        Fit.SecretDoors[Path.Links[NextNode-1]].Entity>0;
}

bool FQuakeBotNavigator::SecretDoorPosition(int32 Link,FVector& Out,bool bAllowInactive) const
{
    if (!StartRecoveryServer || !Fit.SecretDoors.IsValidIndex(Link)) return false;
    const auto& Door=Fit.SecretDoors[Link]; auto& Host=StartRecoveryServer->GetHost(); const auto& Program=StartRecoveryServer->GetProgram();
    if (Door.Entity<=0 || !Host.IsAlive(Door.Entity) || Host.GetEntityGeneration(Door.Entity)!=Door.Generation) return false;
    FQuakeCDefinition Class,Pain,Origin,Solid,Min,Max,Damage; uint32 ClassWord=0,PainWord=0,SolidWord=0,DamageWord=0,Words[3]; float V[3],Solidity=0.f,CanDamage=0.f; FString Ignored;
    if (!Program.FindField(TEXT("classname"),Class) || !Program.FindField(TEXT("th_pain"),Pain) || !Program.FindField(TEXT("origin"),Origin) || !Program.FindField(TEXT("solid"),Solid) ||
        !Program.FindField(TEXT("absmin"),Min) || !Program.FindField(TEXT("absmax"),Max) || !Program.FindField(TEXT("takedamage"),Damage) ||
        !Host.ReadEntityField(Door.Entity,Class.Offset,1,&ClassWord,Ignored) || ClassWord>MAX_int32 ||
        !QuakeBotDevices::IsDoor(StartRecoveryServer->GetRuntime().GetString(static_cast<int32>(ClassWord))) ||
        !Host.ReadEntityField(Door.Entity,Pain.Offset,1,&PainWord,Ignored) ||
        !Host.ReadEntityField(Door.Entity,Solid.Offset,1,&SolidWord,Ignored) ||
        !Host.ReadEntityField(Door.Entity,Damage.Offset,1,&DamageWord,Ignored) ||
        !Host.ReadEntityField(Door.Entity,Origin.Offset,3,Words,Ignored)) return false;
    FMemory::Memcpy(&Solidity,&SolidWord,sizeof(Solidity)); if (Solidity!=4.f) return false;
    FMemory::Memcpy(V,Words,sizeof(V)); Out=FVector(V[0],V[1],V[2]);
    if (Out.ContainsNaN()) return false;
    auto ReadBounds=[&](const FQuakeCDefinition& Field,FVector& Bounds) {
        uint32 Raw[3]; float Values[3]; if (!Host.ReadEntityField(Door.Entity,Field.Offset,3,Raw,Ignored)) return false;
        FMemory::Memcpy(Values,Raw,sizeof(Values)); Bounds=FVector(Values[0],Values[1],Values[2]); return !Bounds.ContainsNaN();
    };
    FVector Lower,Upper; const FVector Offset=Out-Door.ClosedOrigin;
    if (!ReadBounds(Min,Lower) || !ReadBounds(Max,Upper) ||
        !Lower.Equals(Door.ClosedBounds.Min+Offset,.125) || !Upper.Equals(Door.ClosedBounds.Max+Offset,.125)) return false;
    FMemory::Memcpy(&CanDamage,&DamageWord,sizeof(CanDamage));
    if (!FMath::IsFinite(CanDamage) || (Out.Equals(Door.ClosedOrigin,1.0) && !bAllowInactive && CanDamage<=0.f)) return false;
    // Stock secret doors disable their pain callback while opening. An already
    // moving door or one this follower just shot may temporarily be inactive.
    const int32 NullFunction=Program.FindFunction(TEXT("SUB_Null"));
    const bool bInactive=PainWord==0 || (NullFunction>0 && PainWord==static_cast<uint32>(NullFunction));
    return PainWord==static_cast<uint32>(Program.FindFunction(TEXT("fd_secret_use"))) ||
        (bInactive && (bAllowInactive || !Out.Equals(Door.ClosedOrigin,1.0)));
}

bool FQuakeBotNavigator::GetWaypoint(FVector& Out) const
{
    if (Path.Nodes.IsValidIndex(NextNode) && Graph.GetNodes().IsValidIndex(Path.Nodes[NextNode]))
    { Out=Graph.GetNodes()[Path.Nodes[NextNode]].Origin+FVector(0,0,24); return true; }
    if (bHasFinalPoint) { Out=FinalPoint; return true; }
    return false;
}

bool FQuakeBotNavigator::FindDoorOnRoute(const FVector& Origin,const FQuakeCHullTrace& Trace,int32& OutDoor,bool& bFound,FString& Error) const
{
    OutDoor=INDEX_NONE; bFound=false; Error.Reset();
    if (ClientEntity<=0 || bRouteBlocked || Origin.ContainsNaN() || NextNode==INDEX_NONE) return true;
    const auto& Nodes=Graph.GetNodes(); const auto& Links=Graph.GetLinks();
    auto& Server=Trace.GetServer(); auto& Host=Server.GetHost(); const auto& Program=Server.GetProgram();
    const int32 DoorUse=Program.FindFunction(TEXT("door_use")); FQuakeCDefinition Class,Use,State,Velocity;
    if (DoorUse<=0 || !Program.FindField(TEXT("classname"),Class) || !Program.FindField(TEXT("use"),Use) ||
        !Program.FindField(TEXT("state"),State) || !Program.FindField(TEXT("velocity"),Velocity)) return true;
    FVector From=Origin; double Distance=0;
    for (int32 I=NextNode; I<Path.Nodes.Num() && I<NextNode+64; ++I)
    {
        if (!Nodes.IsValidIndex(Path.Nodes[I])) return true;
        if (I>0)
        {
            const int32 Edge=Path.Links[I-1];
            if (!Links.IsValidIndex(Edge) || Links[Edge].Type!=0 ||
                (Fit.SecretDoors.IsValidIndex(Edge) && Fit.SecretDoors[Edge].Entity>0)) return true;
        }
        const FVector To=Nodes[Path.Nodes[I]].Origin+FVector(0,0,24);
        Distance+=FVector::Distance(From,To); if (Distance>1024.0) return true;
        FQuakeCTraceResult Hit;
        const auto [Mins,Maxs]=Trace.StandingHull();
        if (!Trace.TraceEntityHull(From,To,Mins,Maxs,0,ClientEntity,Hit,Error)) return false;
        if (!Hit.bStartSolid && !Hit.bAllSolid && Hit.Fraction<1.f && Hit.HitEntity>Server.GetMaxClients() && Host.IsAlive(Hit.HitEntity))
        {
            uint32 ClassWord=0,UseWord=0,StateWord=0,VelocityWords[3];
            if (!Host.ReadEntityField(Hit.HitEntity,Class.Offset,1,&ClassWord,Error) ||
                !Host.ReadEntityField(Hit.HitEntity,Use.Offset,1,&UseWord,Error)) return false;
            if (ClassWord>MAX_int32 || UseWord!=static_cast<uint32>(DoorUse)) { From=To; continue; }
            const FString Name=Server.GetRuntime().GetString(static_cast<int32>(ClassWord));
            if (!QuakeBotDevices::IsDoor(Name)) { From=To; continue; }
            if (!Host.ReadEntityField(Hit.HitEntity,State.Offset,1,&StateWord,Error) ||
                !Host.ReadEntityField(Hit.HitEntity,Velocity.Offset,3,VelocityWords,Error)) return false;
            float DoorState=0,Speed[3]; FMemory::Memcpy(&DoorState,&StateWord,sizeof(DoorState)); FMemory::Memcpy(Speed,VelocityWords,sizeof(Speed));
            const FVector Motion(Speed[0],Speed[1],Speed[2]);
            if (DoorState==1.f && !Motion.ContainsNaN() && Motion.SizeSquared()<=.01)
            { OutDoor=Hit.HitEntity; bFound=true; return true; }
        }
        From=To;
    }
    return true;
}

void FQuakeBotNavigator::GetDebugRoute(TArray<FVector>& Out) const
{
    Out.Reset();
    if (bRouteBlocked || NextNode == INDEX_NONE || Path.Nodes.IsEmpty()) return;
    const auto& Nodes = Graph.GetNodes();
    for (int32 I = NextNode; I < Path.Nodes.Num() && Out.Num() < FQuakeBotDebugSnapshot::MaxRoutePoints; ++I)
    {
        const int32 Node = Path.Nodes[I];
        if (!Nodes.IsValidIndex(Node) || !Fit.NodeClear.IsValidIndex(Node) || !Fit.NodeClear[Node]) { Out.Reset(); return; }
        const FVector Point = Nodes[Node].Origin + FVector(0, 0, 24);
        if (Point.ContainsNaN()) { Out.Reset(); return; }
        Out.Add(Point);
    }
    if (bHasFinalPoint && Out.Num() < FQuakeBotDebugSnapshot::MaxRoutePoints && !FinalPoint.ContainsNaN() &&
        (Out.IsEmpty() || !Out.Last().Equals(FinalPoint))) Out.Add(FinalPoint);
}

bool FQuakeBotNavigator::GetDebugGoal(FVector& Out) const
{
    if (bRouteBlocked || NextNode == INDEX_NONE || Path.Nodes.IsEmpty()) return false;
    const int32 Node = Path.Nodes.Last();
    if (!Graph.GetNodes().IsValidIndex(Node) || !Fit.NodeClear.IsValidIndex(Node) || !Fit.NodeClear[Node]) return false;
    const FVector Point = bHasFinalPoint ? FinalPoint : Graph.GetNodes()[Node].Origin + FVector(0, 0, 24);
    if (Point.ContainsNaN()) return false;
    Out = Point;
    return true;
}

bool FQuakeBotNavigator::SteerSwimming(const FVector& Origin,int32 WaterLevel,FQuakeCPlayerCommand& Command) const
{
    if (WaterLevel<2 || bPreparingSwim || bRouteBlocked) return false;
    FVector Target;
    if (!GetWaypoint(Target)) return false;
    // Before teleporting, swim at the approach node's height rather than
    // toward the unrelated height of the destination on the far side.
    if (NextNode>0 && ArrivedTeleport!=NextNode && Path.Links.IsValidIndex(NextNode-1) &&
        Graph.GetLinks().IsValidIndex(Path.Links[NextNode-1]) && Graph.GetLinks()[Path.Links[NextNode-1]].Type==2 &&
        Path.Nodes.IsValidIndex(NextNode-1) && Graph.GetNodes().IsValidIndex(Path.Nodes[NextNode-1]))
        Target.Z=Graph.GetNodes()[Path.Nodes[NextNode-1]].Origin.Z+24.0;
    // Out of the water onto dry floor, the way the predictor climbs out.
    bool bDry=false; FString Error; int32 Feet=0,Body=0;
    if (RouteTrace && RouteTrace->PointContents(Target-FVector(0,0,23),Feet,Error) &&
        RouteTrace->PointContents(Target+FVector(0,0,4),Body,Error)) bDry=Feet==-1 && Body==-1;
    const bool bClimbing=bDry && Target.Z>Origin.Z;
    float Forward=0.f,Up=0.f;
    FQuakeBotWalkProbe::SwimMove(Origin,Target,WaterLevel,bDry,Forward,Up);
    // From under a roof, out to open water first; pressed into a corner, up
    // before on (FindClimbOpening).
    bool bOpening=false;
    if (bClimbing && RouteTrace)
    {
        bool bRoofed=false,bRiseFirst=false; FVector Opening;
        const auto [Mins,Maxs]=RouteTrace->StandingHull();
        const auto Sweep=[&](const FVector& A,const FVector& B,FQuakeCTraceResult& Hit,FString& E)
        { return RouteTrace->TraceWorldHull(A,B,Mins,Maxs,Hit,E); };
        if (!FQuakeBotWalkProbe::FindClimbOpening(Sweep,Origin,Target,bRoofed,bOpening,Opening,bRiseFirst,Error)) bOpening=false;
        else if (bOpening)
        {
            const FVector Way=Opening-Origin;
            Command.ViewAngles=FVector(0,FMath::RadiansToDegrees(FMath::Atan2(Way.Y,Way.X)),0);
            Command.ForwardMove=Forward=320.f; Command.SideMove=0.f;
        }
        else if (bRiseFirst) Forward=0.f;
    }
    if (Up!=0.f || bClimbing) Command.UpMove=Up;
    if (Forward==0.f) Command.ForwardMove=Command.SideMove=0.f;
    return bClimbing && (bOpening || FVector::Dist2D(Origin,Target)<=96.0);
}
