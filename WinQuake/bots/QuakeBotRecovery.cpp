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
#include "QuakeBotRecovery.h"
#include "QuakeBotArms.h"
#include "QuakeCPlayerInput.h"
#include "QuakeCServer.h"
#include "QuakeCHullTrace.h"
#include "QuakeBotSwimBrake.h"
#include "QuakeBotCombatMovement.h"
#include "Misc/ScopeExit.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"

namespace
{
    bool Read(FQuakeCServer& Server,int32 Entity,const TCHAR* Name,float* Out,int32 Count,FString& Error)
    {
        FQuakeCDefinition Field; uint32 Words[3]={};
        if (!Server.GetProgram().FindField(Name,Field) || !Server.GetHost().ReadEntityField(Entity,Field.Offset,Count,Words,Error))
        { if (Error.IsEmpty()) Error=FString::Printf(TEXT("Bot recovery needs field %s"),Name); return false; }
        FMemory::Memcpy(Out,Words,Count*sizeof(float));
        for (int32 I=0; I<Count; ++I) if (!FMath::IsFinite(Out[I])) { Error=TEXT("Non-finite bot recovery state"); return false; }
        return true;
    }
    bool Vector(FQuakeCServer& Server,int32 Entity,const TCHAR* Name,FVector& Out,FString& Error)
    { float V[3]; if (!Read(Server,Entity,Name,V,3,Error)) return false; Out=FVector(V[0],V[1],V[2]); return true; }
    bool HasAmmo(const FQuakeBotGoals::FInventory& I,float Water,bool bReserve)
    {
        const float Shells=bReserve ? 5.f : 1.f,Nails=bReserve ? 10.f : 1.f,Rockets=bReserve ? 2.f : 1.f,Cells=bReserve ? 5.f : 1.f;
        return ((I.Items&1u) && I.Shells>=Shells) || ((I.Items&2u) && I.Shells>=FMath::Max(2.f,Shells)) ||
            ((I.Items&4u) && I.Nails>=Nails) || ((I.Items&8u) && I.Nails>=FMath::Max(2.f,Nails)) ||
            ((I.Items&48u) && I.Rockets>=Rockets) || ((I.Items&64u) && I.Cells>=Cells && Water<2.f);
    }
    bool NeedsHealth(const FQuakeBotGoals::FInventory& I,float ArmorType)
    {
        if (I.Health>=45.f && I.Armor>=75.f && ArmorType>0) return false;
        // Start before the next ordinary blast can finish an unarmored bot.
        // Armor buys time only while both its quantity and absorption last.
        const double Absorption=FMath::Clamp(double(ArmorType),0.0,.8);
        const double Effective=I.Health+FMath::Min(FMath::Max(0.0,double(I.Armor)),I.Health*Absorption/(1.0-Absorption));
        return I.Health<=40.f || (I.Health<=60.f && Effective<90.0);
    }
    double SupplyValue(const FString& Class,const FQuakeBotGoals::FInventory& I,bool bHealth,bool bAmmo,float Water,bool bEquipment=false)
    {
        if (bHealth && Class==TEXT("item_health")) return 240;
        if (bHealth && Class.StartsWith(TEXT("item_armor")) && I.Armor<100) return I.Health>=45 ? 180 : 70;
        if (!bAmmo && !bEquipment) return 0;
        if (Class==TEXT("item_shells") && (I.Items&3u) && I.Shells<20) return 200;
        if (Class==TEXT("item_spikes") && (I.Items&12u) && I.Nails<40) return 190;
        if (Class==TEXT("item_rockets") && (I.Items&48u) && I.Rockets<5) return 180;
        if (Class==TEXT("item_cells") && (I.Items&64u) && Water<2 && I.Cells<15) return 180;
        // Weapon pickups also give ammunition.
        if (Class==TEXT("weapon_supershotgun") && (bAmmo || !(I.Items&2u))) return 140;
        if (Class==TEXT("weapon_nailgun") && (bAmmo || !(I.Items&4u))) return 140;
        if (Class==TEXT("weapon_supernailgun") && (bAmmo || !(I.Items&8u))) return 140;
        if (Class==TEXT("weapon_grenadelauncher") && (bAmmo || !(I.Items&16u))) return 120;
        if (Class==TEXT("weapon_rocketlauncher") && (bAmmo || !(I.Items&32u))) return 130;
        if (Class==TEXT("weapon_lightning") && Water<2 && (bAmmo || !(I.Items&64u))) return 130;
        return 0;
    }
    // Of another game's things, what they are to its player
    bool Armed(const FQuakeBotArms& Arms,const FQuakeBotGoals::FInventory& I,float Water,bool bReserve)
    { return Arms.IsQuakes() ? HasAmmo(I,Water,bReserve) : !Arms.Has.weapon || Arms.IsArmed(); }
    double Supply(const FQuakeBotArms& Arms,int32 Entity,int32 Item,const FString& Class,const FQuakeBotGoals::FInventory& I,
        bool bHealth,bool bAmmo,float Water,bool bEquipment)
    {
        botitem_t Theirs{};
        if (Arms.IsQuakes() || !BotSV_ItemFor(Item,Entity,&Theirs)) return SupplyValue(Class,I,bHealth,bAmmo,Water,bEquipment);
        if (Theirs.gain<=0) return 0;
        if (Theirs.kind==BOTITEM_HEALTH) return bHealth ? (Theirs.gain>=10 ? 240 : 90) : 0;
        if (Theirs.kind==BOTITEM_ARMOR) return bHealth && I.Armor<100 ? (I.Health>=45 && Theirs.gain>=10 ? 180 : 70) : 0;
        if ((!bAmmo && !bEquipment) || (Theirs.kind!=BOTITEM_AMMO && Theirs.kind!=BOTITEM_WEAPON)) return 0;
        const double Worth=Arms.ItemWeight(Theirs,I.Health,.5f,false,Water);
        return Worth>=30.0 ? 110.0+Worth*.6 : 0;
    }
    double SegmentDistanceSquared(const FVector& Point,const FVector& A,const FVector& B)
    {
        const FVector Delta=B-A; const double Length=Delta.SizeSquared();
        const double T=Length>0 ? FMath::Clamp(FVector::DotProduct(Point-A,Delta)/Length,0.0,1.0) : 0;
        return FVector::DistSquared(Point,A+Delta*T);
    }
}

FQuakeBotRecovery::FQuakeBotRecovery(const FQuakeBotNavigation& InGraph,const FQuakeBotNavigation::FWorldFit& InFit,int32 InEntity,
    const FQuakeBotTeleports* Teleports,const FQuakeBotPlatforms* Platforms,FQuakeBotSharedNavigation* Shared)
    : Graph(InGraph),Fit(InFit),Navigator(InGraph,InFit,InEntity,Teleports,Platforms),Entity(InEntity)
{
    Navigator.SetAllowDropCandidates(true); Navigator.SetAllowJumpCandidates(true); Navigator.SetAllowTolerantWalks(true);
    Navigator.SetSharedNavigation(Shared);
}

void FQuakeBotRecovery::Reset(EInterruptReason Reason)
{
    if (IsActive())
    {
        switch (Reason)
        {
            case EInterruptReason::Death: ++Diagnostics.Deaths; break;
            case EInterruptReason::Air: ++Diagnostics.AirInterruptions; break;
            case EInterruptReason::ContextChanged: ++Diagnostics.ContextInterruptions; break;
            case EInterruptReason::NoProgress: ++Diagnostics.ReleasedStalls; break;
            default: ++Diagnostics.Resets; break;
        }
        Diagnostics.InterruptedSeconds+=Diagnostics.CurrentSeconds;
        Diagnostics.LastSeconds=Diagnostics.CurrentSeconds;
    }
    Diagnostics.CurrentSeconds=Diagnostics.CurrentDistance=Diagnostics.NoProgressSeconds=0;
    EscapeProgressTime=-1.f; EpisodePlans=0; PreviousInventory={};
    State=EState::Inactive; bNeedHealth=bNeedAmmo=bHasRoute=bCombatAim=bHasGoal=false;
    Owner=nullptr; World=nullptr; Generation=Revision=0; ItemGeneration=0; Item=CoverNode=INDEX_NONE;
    DetouredItem=INDEX_NONE; DetouredGeneration=0;
    ThreatTime=-1000.f; LastTime=-1.f; NextPlanTime=ProgressTime=0.f; PlatformWait=-1.f;
    bHasThreatPosition=bTacticalEpisode=false; TacticalUntil=TacticalRouteUntil=NextTacticalTime=-1.f;
    AvoidedItems={}; AvoidedCover.Reset();
    EscapeHeading=FVector::ZeroVector; EscapeHeadingUntil=-1.f; EscapeWay=0; NextDropSearch=-1.f;
    SwimOut.Reset();
}

FString FQuakeBotRecovery::DescribeDiagnostics() const
{
    const auto& D=Diagnostics;
    return FString::Printf(TEXT("recovery starts %d completed %d deaths %d air %d resets %d context %d missing %d changed %d blocked %d stuck %d threat %d noSupply %d noEscape %d supplies %d cover %d detours %d plans %d active %.1fs exposed %.1fs escaping %.1fs distance %.0f completedTime %.1fs interruptedTime %.1fs current %.1fs noProgress %.1fs releasedStalls %d"),
        D.Starts,D.Completions,D.Deaths,D.AirInterruptions,D.Resets,D.ContextInterruptions,D.MissingItems,D.GoalChanges,D.BlockedRoutes,D.StuckRoutes,D.ThreatReplans,
        D.NoSupplyPlans,D.NoEscapePlans,D.SupplyRoutes,D.CoverRoutes,D.CoverDetours,D.Plans,D.ActiveSeconds,D.ExposedSeconds,D.EscapingSeconds,D.Distance,
        D.CompletedSeconds,D.InterruptedSeconds,D.CurrentSeconds,D.NoProgressSeconds,D.ReleasedStalls);
}

const TCHAR* FQuakeBotRecovery::GetActivity() const
{
    switch (State)
    {
        case EState::SeekingSupply: return TEXT("retreating for supplies");
        case EState::SeekingCover: return TEXT("retreating to cover");
        case EState::Escaping: return TEXT("shaking off a threat");
        default: return TEXT("not recovering");
    }
}

bool FQuakeBotRecovery::GetGoal(FVector& Out) const
{ if (!IsActive() || !bHasGoal) return false; Out=Goal; return true; }
bool FQuakeBotRecovery::GetWaypoint(FVector& Out) const
{ return IsActive() && bHasRoute ? Navigator.GetWaypoint(Out) : GetGoal(Out); }
void FQuakeBotRecovery::GetDebugRoute(TArray<FVector>& Out) const
{ Out.Reset(); if (IsActive() && bHasRoute) Navigator.GetDebugRoute(Out); }

bool FQuakeBotRecovery::IsWalking() const
{
    if (!bHasRoute) return true;
    if (Navigator.IsUsingPlatform() || Navigator.IsUsingSecretDoor()) return false;
    const auto& Path=Navigator.GetPath();
    const int32 Next=Navigator.GetNextNodeIndex();
    if (!Path.Links.IsValidIndex(Next-1)) return true;
    const int32 Link=Path.Links[Next-1];
    if (!Graph.GetLinks().IsValidIndex(Link)) return Link<-1;
    const int32 Type=Graph.GetLinks()[Link].Type;
    return (Type==0 && !(Fit.TolerantWalkCandidate.IsValidIndex(Link) && Fit.TolerantWalkCandidate[Link]==5)) || (Type==2 && !Graph.FindPadLink(Link));
}

void FQuakeBotRecovery::LoseRoute(float Time,bool bFailed)
{
    if (bFailed)
    {
        Navigator.AbandonStuckRoute(Time);
        if (Item!=INDEX_NONE) AvoidedItems.Mark(Item,ItemGeneration,Time);
    }
    if (CoverNode!=INDEX_NONE) AvoidedCover.Add(CoverNode,Time+8.f);
    bHasRoute=false; Item=CoverNode=INDEX_NONE; ItemGeneration=0; PlatformWait=-1.f;
    State=EState::Escaping; NextPlanTime=Time+(bFailed ? .5f : .2f);
}

bool FQuakeBotRecovery::RouteAvoidsThreat(const FVector& Origin,const FVector& Destination) const
{
    if (!bHasThreatPosition || ThreatTime<0 || LastTime-ThreatTime>5.f) return true;
    // Screen the route, not merely its destination. An attractive medkit on
    // the far side of the opponent is not an escape route.
    const double Initial=FVector::Dist(Origin,Threat);
    const double Minimum=FMath::Min(160.0,Initial*.65);
    FVector Previous=Origin;
    const auto& Path=Navigator.GetPath();
    const int32 NextNode=Navigator.GetNextNode();
    const int32 First=NextNode==INDEX_NONE ? Path.Nodes.Num() : Path.Nodes.IndexOfByKey(NextNode);
    if (First==INDEX_NONE) return false;
    for (int32 I=First; I<Path.Nodes.Num(); ++I)
    {
        const int32 Node=Path.Nodes[I];
        if (!Graph.GetNodes().IsValidIndex(Node)) return false;
        const FVector Next=Graph.GetNodes()[Node].Origin+FVector(0,0,24);
        const int32 Link=I>0 && Path.Links.IsValidIndex(I-1) ? Path.Links[I-1] : INDEX_NONE;
        const bool bTeleport=Graph.GetLinks().IsValidIndex(Link) && Graph.GetLinks()[Link].Type==2 && !Graph.FindPadLink(Link);
        if ((bTeleport ? FVector::DistSquared(Threat,Next) : SegmentDistanceSquared(Threat,Previous,Next))<Minimum*Minimum) return false;
        Previous=Next;
    }
    return SegmentDistanceSquared(Threat,Previous,Destination)>=Minimum*Minimum;
}

bool FQuakeBotRecovery::MeasureExposure(const FQuakeCHullTrace& Trace,const FVector& Origin,const FVector& ViewOffset,
    const FVector& Destination,double& OutExposure,bool& bBreaksSight,FString& Error) const
{
    OutExposure=0; bBreaksSight=false;
    if (!bHasThreatPosition || ThreatTime<0 || LastTime-ThreatTime>5.f) return true;
    struct FPoint { FVector Position; bool bTeleport=false; };
    TArray<FPoint> Points;
    const auto& Path=Navigator.GetPath(); const int32 Next=Navigator.GetNextNode();
    const int32 First=Next==INDEX_NONE ? Path.Nodes.Num() : Path.Nodes.IndexOfByKey(Next);
    if (First==INDEX_NONE) return true;
    for (int32 I=First; I<Path.Nodes.Num(); ++I)
        if (Graph.GetNodes().IsValidIndex(Path.Nodes[I]))
        {
            const int32 Link=I>0 && Path.Links.IsValidIndex(I-1) ? Path.Links[I-1] : INDEX_NONE;
            const bool bTeleport=Graph.GetLinks().IsValidIndex(Link) && Graph.GetLinks()[Link].Type==2 && !Graph.FindPadLink(Link);
            Points.Add({Graph.GetNodes()[Path.Nodes[I]].Origin+FVector(0,0,24),bTeleport});
        }
    Points.Add({Destination,false});
    FVector Previous=Origin; double Distance=0; int32 Probes=0;
    // Six short-range samples per candidate bound the extra planning work.
    // This measures how soon the planned route first hides the bot, not a
    // prediction that the opponent will remain at the observed position.
    for (const FPoint& Entry : Points)
    {
        const FVector& Point=Entry.Position;
        if (Entry.bTeleport)
        {
            FQuakeCTraceResult Sight; ++Probes;
            if (!Trace.TraceWorldHull(Threat+FVector(0,0,22),Point+ViewOffset,FVector::ZeroVector,FVector::ZeroVector,Sight,Error)) return false;
            if (Sight.Fraction<1 && !Sight.bStartSolid && !Sight.bAllSolid)
            { OutExposure=Distance; bBreaksSight=true; return true; }
            Previous=Point;
            if (Probes>=6) break;
            continue;
        }
        const double Length=FVector::Dist(Previous,Point);
        if (Length<1) { Previous=Point; continue; }
        const int32 Samples=FMath::Max(1,FMath::CeilToInt(Length/80.0));
        for (int32 Sample=1; Sample<=Samples && Probes<6; ++Sample)
        {
            const double Step=FMath::Min(Length,Sample*80.0);
            const FVector Position=FMath::Lerp(Previous,Point,Step/Length);
            FQuakeCTraceResult Sight; ++Probes;
            if (!Trace.TraceWorldHull(Threat+FVector(0,0,22),Position+ViewOffset,FVector::ZeroVector,FVector::ZeroVector,Sight,Error)) return false;
            if (Sight.Fraction<1 && !Sight.bStartSolid && !Sight.bAllSolid)
            { OutExposure=Distance+Step; bBreaksSight=true; return true; }
        }
        Distance+=Length; Previous=Point;
        if (Probes>=6 || Distance>=480) break;
    }
    OutExposure=FMath::Min(480.0,Distance); return true;
}

bool FQuakeBotRecovery::Plan(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,const FVector& Origin,const FVector& ViewOffset,
    const FQuakeBotGoals::FInventory& Inventory,float Water,float Time,FString& Error)
{
    Navigator.BeginPlanningBatch(); ON_SCOPE_EXIT { Navigator.EndPlanningBatch(); };
    ++Diagnostics.Plans; ++EpisodePlans;
    const bool bRememberedThreat=bHasThreatPosition && ThreatTime>=0 && Time-ThreatTime<=5.f;
    const FQuakeBotArms Arms=FQuakeBotArms::Of(Entity);
    struct FCandidate { int32 Entity=INDEX_NONE; uint64 Generation=0; FVector Position=FVector::ZeroVector; double Value=0,Rank=0; };
    TArray<FCandidate> Candidates;
    FQuakeCDefinition ClassField;
    if (!Server.GetProgram().FindField(TEXT("classname"),ClassField)) { Error=TEXT("Recovery pickup classes unavailable"); return false; }
    for (int32 Other=Server.GetMaxClients()+1; Other<Server.GetHost().GetEntityCount(); ++Other)
    {
        if (!Server.GetHost().IsAlive(Other)) continue;
        const uint64 OtherGeneration=Server.GetHost().GetEntityGeneration(Other);
        if (AvoidedItems.Contains(Other,OtherGeneration,Time)) continue;
        uint32 ClassWord=0;
        if (!Server.GetHost().ReadEntityField(Other,ClassField.Offset,1,&ClassWord,Error)) return false;
        const FString Class=Server.GetRuntime().GetString(static_cast<int32>(ClassWord));
        const bool bHealthUseful=bNeedHealth && Inventory.Health<(bTacticalEpisode ? 90 : 70) && !(Inventory.Health>=45 && Inventory.Armor>=75);
        const bool bAmmoUseful=bNeedAmmo && !Armed(Arms,Inventory,Water,true);
        const double Value=Supply(Arms,Entity,Other,Class,Inventory,bHealthUseful,bAmmoUseful,Water,bTacticalEpisode);
        if (Value<=0) continue;
        float Solid,Model;
        if (!Read(Server,Other,TEXT("solid"),&Solid,1,Error) || !Read(Server,Other,TEXT("modelindex"),&Model,1,Error)) return false;
        if (Solid!=1 || Model<=0) continue;
        FVector Position; if (!Vector(Server,Other,TEXT("origin"),Position,Error)) return false;
        const double Distance=FVector::Dist(Origin,Position+FVector(0,0,24));
        if (Distance>1536) continue;
        const double Away=bRememberedThreat ? FMath::Clamp(FVector::Dist(Position,Threat)-FVector::Dist(Origin,Threat),-512.0,512.0) : 0;
        Candidates.Add({Other,OtherGeneration,Position,Value,Value*4.0-Distance*1.15+Away*.25});
    }
    Candidates.Sort([](const FCandidate& A,const FCandidate& B) { return A.Rank>B.Rank; });
    if (Candidates.Num()>8) Candidates.SetNum(8);
    int32 Best=INDEX_NONE; double BestScore=-TNumericLimits<double>::Max(),BestCost=0,BestExposure=0; FString Ignored;
    for (int32 I=0; I<Candidates.Num(); ++I)
    {
        const auto& Candidate=Candidates[I];
        if (!Navigator.SetGoalNear(Origin,Candidate.Position,Trace,Ignored,true))
        { AvoidedItems.Mark(Candidate.Entity,Candidate.Generation,Time); continue; }
        const double Cost=Navigator.GetPath().Cost;
        const double Budget=bTacticalEpisode && !bNeedHealth && !bNeedAmmo ?
            FMath::Min(2048.0,FMath::Max(0.0,double(TacticalRouteUntil-Time))*320.0) : 2048.0;
        if (Cost>Budget || !RouteAvoidsThreat(Origin,Candidate.Position+FVector(0,0,24)))
        { AvoidedItems.Mark(Candidate.Entity,Candidate.Generation,Time); continue; }
        double Exposure=0; bool bBreaksSight=false;
        if (!MeasureExposure(Trace,Origin,ViewOffset,Candidate.Position+FVector(0,0,24),Exposure,bBreaksSight,Error)) return false;
        const double Score=Candidate.Rank-Cost*.8-Exposure*.8+(bBreaksSight ? 160 : 0);
        if (Score>BestScore) { BestScore=Score; Best=I; BestCost=Cost; BestExposure=Exposure; }
    }
    auto CommitSupply=[&]() -> bool {
        if (!Candidates.IsValidIndex(Best)) return false;
        const auto& Candidate=Candidates[Best];
        if (Navigator.SetGoalNear(Origin,Candidate.Position,Trace,Ignored,true))
        {
            bHasRoute=bHasGoal=true; Goal=Candidate.Position+FVector(0,0,24); Item=Candidate.Entity; ItemGeneration=Candidate.Generation;
            CoverNode=INDEX_NONE; State=EState::SeekingSupply; ProgressOrigin=Origin; ProgressTime=Time; ++Diagnostics.SupplyRoutes; return true;
        }
        return false;
    };
    // At most one deliberate cover detour per supply goal. Once it is reached,
    // resume the resource search rather than orbiting cover indefinitely.
    const bool bConsiderCover=Candidates.IsValidIndex(Best) && bRememberedThreat && Time-ThreatTime<=.3f &&
        BestCost>384 && BestExposure>192 && (Candidates[Best].Entity!=DetouredItem || Candidates[Best].Generation!=DetouredGeneration);
    if (!bConsiderCover && CommitSupply()) return true;
    if (!Candidates.IsValidIndex(Best)) ++Diagnostics.NoSupplyPlans;
    // Supply search can fail on a disconnected map or while pickups respawn.
    // Choose reachable cover, and continue exploring safe nearby cover nodes
    // between bounded supply rescans instead of backing blindly into a drop.
    struct FCover { int32 Node; double Rank; bool bHidden=false; };
    TArray<FCover> Nearby;
    const auto& Nodes=Graph.GetNodes();
    for (int32 Node=0; Node<Nodes.Num(); ++Node)
    {
        if (!Fit.NodeClear.IsValidIndex(Node) || !Fit.NodeClear[Node]) continue;
        if (const float* Until=AvoidedCover.Find(Node); Until && Time<*Until) continue;
        const FVector Position=Nodes[Node].Origin+FVector(0,0,24);
        const double Distance=FVector::Dist(Origin,Position);
        // Cover is somewhere to get to, not the next node over, and never a
        // step toward the threat. Scoring took the nearest hidden node, and a
        // node behind a wall can sit nearer the opponent than the bot does:
        // traced over three maps, recovery flipped between taking cover and
        // escaping about eight times a minute each way, most back within a
        // second, turning the bot round a third of the time or more.
        if (Distance<128 || Distance>640) continue;
        const double Away=bRememberedThreat ? FVector::Dist(Position,Threat)-FVector::Dist(Origin,Threat) : 0;
        if (bRememberedThreat && Away<0.0) continue;
        Nearby.Add({Node,Away*.25-Distance*.75});
    }
    Nearby.Sort([](const FCover& A,const FCover& B) { return A.Rank>B.Rank; });
    if (Nearby.Num()>32) Nearby.SetNum(32);
    TArray<FCover> Cover;
    for (const auto& Candidate : Nearby)
    {
        const FVector Position=Nodes[Candidate.Node].Origin+FVector(0,0,24);
        int32 Contents; if (!Trace.PointContents(Position-FVector(0,0,23),Contents,Error)) return false;
        if (Contents!=-1) continue;
        bool bHidden=false;
        if (bRememberedThreat)
        {
            FQuakeCTraceResult Sight;
            if (!Trace.TraceWorldHull(Threat+FVector(0,0,22),Position+ViewOffset,FVector::ZeroVector,FVector::ZeroVector,Sight,Error)) return false;
            bHidden=Sight.Fraction<1 && !Sight.bStartSolid && !Sight.bAllSolid;
            if (!bHidden && FVector::Dist(Position,Threat)<FVector::Dist(Origin,Threat)+48) continue;
        }
        Cover.Add({Candidate.Node,Candidate.Rank+(bHidden ? 600 : 0),bHidden});
    }
    Cover.Sort([](const FCover& A,const FCover& B) { return A.Rank>B.Rank; });
    int32 BestCover=INDEX_NONE; double BestCoverScore=-TNumericLimits<double>::Max();
    for (int32 I=0; I<FMath::Min(6,Cover.Num()); ++I)
    {
        const int32 Node=Cover[I].Node;
        const FVector Position=Nodes[Node].Origin+FVector(0,0,24);
        if (!Navigator.SetGoal(Origin,Node,Trace,Ignored) || Navigator.GetPath().Cost>1024 || !RouteAvoidsThreat(Origin,Position))
        { AvoidedCover.Add(Node,Time+4.f); continue; }
        const double Cost=Navigator.GetPath().Cost; double Exposure=0; bool bBreaksSight=false;
        if (!MeasureExposure(Trace,Origin,ViewOffset,Position,Exposure,bBreaksSight,Error)) return false;
        if (bConsiderCover && (!Cover[I].bHidden || !bBreaksSight || Exposure+48>=BestExposure || Cost>FMath::Min(512.0,BestCost*.75))) continue;
        const double Score=Cover[I].Rank-Cost*.8-Exposure;
        if (Score>BestCoverScore) { BestCoverScore=Score; BestCover=Node; }
    }
    if (BestCover!=INDEX_NONE && Navigator.SetGoal(Origin,BestCover,Trace,Ignored))
    {
        Goal=Nodes[BestCover].Origin+FVector(0,0,24); bHasGoal=bHasRoute=true; Item=INDEX_NONE; ItemGeneration=0; CoverNode=BestCover;
        State=EState::SeekingCover; ProgressOrigin=Origin; ProgressTime=Time; ++Diagnostics.CoverRoutes;
        if (bConsiderCover)
        { DetouredItem=Candidates[Best].Entity; DetouredGeneration=Candidates[Best].Generation; ++Diagnostics.CoverDetours; }
        return true;
    }
    if (CommitSupply()) return true;
    ++Diagnostics.NoEscapePlans;
    if (bRememberedThreat && Time-ThreatTime<=.3f) NextPlanTime=Time+.25f;
    bHasRoute=false; Item=CoverNode=INDEX_NONE; ItemGeneration=0;
    Goal=Origin; bHasGoal=true; State=EState::Escaping; return true;
}

bool FQuakeBotRecovery::Update(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,const FVector& Origin,const FVector& ViewOffset,
    float Time,float Skill,const FVector* VisibleThreat,bool bAllowPlanning,FQuakeCPlayerCommand& Out,bool& bControlsMovement,FString& Error,
    const FThreatStimulus* Stimulus)
{
    TRACE_CPUPROFILER_EVENT_SCOPE(QuakeBotRecover);
    Error.Reset(); Out={}; bControlsMovement=false; bCombatAim=false;
    if (!Trace.IsOwnedBy(Server) || Entity<2 || Entity>Server.GetMaxClients() || !Server.GetHost().IsAlive(Entity) ||
        Origin.ContainsNaN() || ViewOffset.ContainsNaN() || !FMath::IsFinite(Time) || !FMath::IsFinite(Skill) ||
        (VisibleThreat && VisibleThreat->ContainsNaN())) { Reset(EInterruptReason::ContextChanged); Error=TEXT("Invalid bot recovery context"); return false; }
    const uint64 CurrentGeneration=Server.GetHost().GetEntityGeneration(Entity);
    if ((Owner && (Owner!=&Server || World!=&Trace || Generation!=CurrentGeneration || Revision!=Trace.GetWorldRevision())) ||
        (LastTime>=0 && Time<LastTime)) Reset(EInterruptReason::ContextChanged);
    if (IsActive() && LastTime>=0)
    {
        const double Delta=FMath::Max(0.0,double(Time-LastTime));
        Diagnostics.ActiveSeconds+=Delta; Diagnostics.CurrentSeconds+=Delta;
        if (VisibleThreat) Diagnostics.ExposedSeconds+=Delta;
        if (State==EState::Escaping) Diagnostics.EscapingSeconds+=Delta;
        const double Travel=FVector::Dist(Origin,PreviousOrigin);
        // Teleports and external repositioning are not distance walked.
        if (Delta>0 && Travel<=128) { Diagnostics.Distance+=Travel; Diagnostics.CurrentDistance+=Travel; }
    }
    PreviousOrigin=Origin;
    Owner=&Server; World=&Trace; Generation=CurrentGeneration; Revision=Trace.GetWorldRevision(); LastTime=Time;
    // A move that stops, or has nowhere to go, keeps the view where it is.
    FVector HeldView;
    if (!Vector(Server,Entity,TEXT("v_angle"),HeldView,Error)) return false;
    Out.ViewAngles=HeldView;
    Navigator.SetStartRecoveryServer(&Server);
    const bool bRecentDamage=Stimulus && FMath::IsFinite(Stimulus->Time) && Time>=Stimulus->Time && Time-Stimulus->Time<=3.f;
    if (bRecentDamage && Stimulus->Time>ThreatTime)
    {
        ThreatTime=Stimulus->Time;
        bHasThreatPosition=Stimulus->bHasOrigin && !Stimulus->Origin.ContainsNaN();
        if (bHasThreatPosition) Threat=Stimulus->Origin;
    }
    if (!IsActive() && !VisibleThreat && Time-ThreatTime>3.f) return true;
    FQuakeBotGoals::FInventory Inventory; float Items,ArmorType,Water,Dead,Flags;
    if (!Read(Server,Entity,TEXT("health"),&Inventory.Health,1,Error) || !Read(Server,Entity,TEXT("armorvalue"),&Inventory.Armor,1,Error) ||
        !Read(Server,Entity,TEXT("armortype"),&ArmorType,1,Error) || !Read(Server,Entity,TEXT("items"),&Items,1,Error) ||
        !Read(Server,Entity,TEXT("ammo_shells"),&Inventory.Shells,1,Error) || !Read(Server,Entity,TEXT("ammo_nails"),&Inventory.Nails,1,Error) ||
        !Read(Server,Entity,TEXT("ammo_rockets"),&Inventory.Rockets,1,Error) || !Read(Server,Entity,TEXT("ammo_cells"),&Inventory.Cells,1,Error) ||
        !Read(Server,Entity,TEXT("waterlevel"),&Water,1,Error) || !Read(Server,Entity,TEXT("deadflag"),&Dead,1,Error) ||
        !Read(Server,Entity,TEXT("flags"),&Flags,1,Error)) return false;
    if (Inventory.Health<=0 || Dead!=0) { Reset(EInterruptReason::Death); return true; }
    if (Items<0 || Items>=16777216.f || Items!=FMath::FloorToFloat(Items) || Water<0 || Water>3 ||
        Flags<0 || Flags>=16777216.f || Flags!=FMath::FloorToFloat(Flags)) { Error=TEXT("Invalid bot recovery inventory"); return false; }
    Inventory.Items=static_cast<uint32>(Items);
    if (ArmorType<=0) Inventory.Armor=0;
    const FQuakeBotArms Arms=FQuakeBotArms::Of(Entity);
    if (VisibleThreat) { Threat=*VisibleThreat; ThreatTime=Time; bHasThreatPosition=true; }
    const bool bLowHealth=NeedsHealth(Inventory,ArmorType),bNoAmmo=!Armed(Arms,Inventory,Water,false);
    if (!IsActive() && !bLowHealth && !bNoAmmo && Stimulus && Stimulus->bTacticalRetreat &&
        (VisibleThreat || bRecentDamage) && Time>=NextTacticalTime)
    { TacticalUntil=Time+2.5f; TacticalRouteUntil=Time+6.f; NextTacticalTime=Time+10.f; }
    const bool bTacticalRetreat=Time<TacticalUntil;
    if (!IsActive())
    {
        if (Time-ThreatTime>3.f || (!bLowHealth && !bNoAmmo && !bTacticalRetreat)) return true;
        bTacticalEpisode=bTacticalRetreat;
        bNeedHealth=bLowHealth || (bTacticalEpisode && Inventory.Health<90.f && Inventory.Armor<75.f);
        bNeedAmmo=bNoAmmo; State=EState::Escaping;
        NextPlanTime=Time; ProgressOrigin=Goal=Origin; ProgressTime=Time; bHasGoal=true; ++Diagnostics.Starts;
        EscapeProgressOrigin=Origin; EscapeProgressTime=Time; PreviousInventory=Inventory; EpisodePlans=0;
        Diagnostics.CurrentSeconds=Diagnostics.CurrentDistance=0; DetouredItem=INDEX_NONE; DetouredGeneration=0;
    }
    bNeedHealth |= bLowHealth; bNeedAmmo |= bNoAmmo;
    // Unlike the per-route watchdog, this survives changing goals. Repeated
    // failed cover choices must not restart the no-progress clock forever.
    const double Travel=Water>0 ? FVector::DistSquared(Origin,EscapeProgressOrigin) : FVector::DistSquared2D(Origin,EscapeProgressOrigin);
    const bool bGainedSupplies=Inventory.Health>PreviousInventory.Health || Inventory.Armor>PreviousInventory.Armor ||
        (bNeedAmmo && (Inventory.Shells>PreviousInventory.Shells || Inventory.Nails>PreviousInventory.Nails ||
            Inventory.Rockets>PreviousInventory.Rockets || Inventory.Cells>PreviousInventory.Cells));
    // Local escape steps keep the bot moving, but are not progress on a
    // supply/cover plan. They must not retain recovery forever after danger
    // is forgotten and every actual route search has failed.
    if ((bHasRoute && Travel>=64.0*64.0) || bGainedSupplies)
    { EscapeProgressOrigin=Origin; EscapeProgressTime=Time; }
    PreviousInventory=Inventory;
    Diagnostics.NoProgressSeconds=FMath::Max(0.f,Time-EscapeProgressTime);
    const bool bHealthRecovered=Inventory.Health>=(bTacticalEpisode ? 90 : 70) || (Inventory.Health>=45 && Inventory.Armor>=75 && ArmorType>0);
    // A jump's run for its take-off is part of the jump: a retreat ended
    // there leaves the bot braking at the edge at full speed. On dm4 one
    // that picked up a backpack on the run to the jump over the lava pit
    // was done retreating for supplies, and went over the edge into it.
    const bool bTraversal=bHasRoute && ((Water<2 && !(static_cast<int32>(Flags)&512)) || Navigator.IsUsingPlatform() ||
        Navigator.IsUsingSecretDoor() || Navigator.IsRunningAtJump());
    const bool bFinishingEquipment=bTacticalEpisode && bHasRoute && Item!=INDEX_NONE && Time<TacticalRouteUntil;
    if (!bTraversal && !bTacticalRetreat && !bFinishingEquipment && (!bNeedHealth || bHealthRecovered) && (!bNeedAmmo || Armed(Arms,Inventory,Water,true)))
    {
        ++Diagnostics.Completions; Diagnostics.CompletedSeconds+=Diagnostics.CurrentSeconds; Diagnostics.LastSeconds=Diagnostics.CurrentSeconds;
        Diagnostics.CurrentSeconds=Diagnostics.CurrentDistance=Diagnostics.NoProgressSeconds=0;
        State=EState::Inactive; bNeedHealth=bNeedAmmo=bHasRoute=bHasGoal=false; Item=CoverNode=INDEX_NONE;
        NextTacticalTime=FMath::Max(NextTacticalTime,Time+4.f);
        return true;
    }
    bControlsMovement=true;
    if (bHasRoute && !bTraversal && Item!=INDEX_NONE)
    {
        bool bPresent=Server.GetHost().IsAlive(Item) && Server.GetHost().GetEntityGeneration(Item)==ItemGeneration,bUseful=true;
        if (bPresent)
        {
            float Solid,Model; FVector Position;
            if (!Read(Server,Item,TEXT("solid"),&Solid,1,Error) || !Read(Server,Item,TEXT("modelindex"),&Model,1,Error) ||
                !Vector(Server,Item,TEXT("origin"),Position,Error)) return false;
            bPresent=Solid==1 && Model>0 && FVector::DistSquared(Position+FVector(0,0,24),Goal)<16.0*16.0;
            if (bPresent)
            {
                FQuakeCDefinition ClassField; uint32 ClassWord=0;
                if (!Server.GetProgram().FindField(TEXT("classname"),ClassField) ||
                    !Server.GetHost().ReadEntityField(Item,ClassField.Offset,1,&ClassWord,Error))
                { if (Error.IsEmpty()) Error=TEXT("Recovery pickup class unavailable"); return false; }
                const FString Class=Server.GetRuntime().GetString(static_cast<int32>(ClassWord));
                // Incidental supplies can satisfy one of two recovery needs.
                // Retain the other need, but immediately redirect its route.
                bUseful=Supply(Arms,Entity,Item,Class,Inventory,bNeedHealth && !bHealthRecovered,
                    bNeedAmmo && !Armed(Arms,Inventory,Water,true),Water,bTacticalEpisode)>0;
            }
        }
        if (!bPresent || !bUseful)
        {
            if (!bPresent) ++Diagnostics.MissingItems; else ++Diagnostics.GoalChanges;
            LoseRoute(Time,false); NextPlanTime=Time;
        }
    }
    if (bHasRoute && !bTraversal && VisibleThreat && !RouteAvoidsThreat(Origin,Goal))
    { ++Diagnostics.ThreatReplans; LoseRoute(Time,false); }
    const bool bDevice=bHasRoute && (Navigator.IsUsingPlatform() || Navigator.IsUsingSecretDoor());
    if (bDevice && PlatformWait<0) PlatformWait=Time;
    if (!bDevice) PlatformWait=-1.f;
    if (bHasRoute && Time-ProgressTime>=2.f && !(bDevice && Time-PlatformWait<12.f))
    {
        // Over the ground, as the brain measures it, but for a swimmer: a bot
        // dropped by dm6's trapdoor at (840, -1084) into the shaft under it
        // slid down the shaft's corner at 11 units a second, pressing into
        // it for the route, and that counted as getting somewhere for 9.5
        // seconds.
        const double Moved=Water>0 ? FVector::DistSquared(Origin,ProgressOrigin) : FVector::DistSquared2D(Origin,ProgressOrigin);
        if (Moved<16.0*16.0) { ++Diagnostics.StuckRoutes; LoseRoute(Time,true); }
        ProgressTime=Time; ProgressOrigin=Origin;
    }
    // Once danger is no longer observed or remembered, an unsuccessful cover
    // search can yield to ordinary supply seeking/exploration. Never discard
    // a useful supply route, an airborne/device traversal, or a water jump.
    // In the water too: Quake has no health regeneration, so a swimmer whose
    // plans find nothing would otherwise wait there to be shot.
    if (!bHasRoute && EpisodePlans>0 && !VisibleThreat && Time-ThreatTime>5.f &&
        (Water>0 || (static_cast<int32>(Flags)&512)) && !(static_cast<int32>(Flags)&2048) && Diagnostics.NoProgressSeconds>=8.0)
    {
        float FixAngle,TeleportTime;
        if (!Read(Server,Entity,TEXT("fixangle"),&FixAngle,1,Error) ||
            !Read(Server,Entity,TEXT("teleport_time"),&TeleportTime,1,Error)) return false;
        if (FixAngle==0 && TeleportTime<=Time)
        { Reset(EInterruptReason::NoProgress); bControlsMovement=false; return true; }
    }
    if (!bHasRoute && bAllowPlanning && Time>=NextPlanTime)
    {
        NextPlanTime=Time+FMath::Lerp(1.2f,.7f,FMath::Clamp(Skill/3.f,0.f,1.f));
        if (!Plan(Server,Trace,Origin,ViewOffset,Inventory,Water,Time,Error)) return false;
    }
    if (bHasRoute)
    {
        bool bArrived=false; EscapeHeading=FVector::ZeroVector;
        if (!Navigator.Advance(Origin,Out,bArrived,Error)) return false;
        Navigator.SteerSwimming(Origin,FMath::TruncToInt(Water),Out);
        // Off the route (fallen from it, say) is no fault of the route's:
        // plan again from here, as the brain does, blaming no link for it.
        if (Navigator.IsRouteBlocked())
        { ++Diagnostics.BlockedRoutes; LoseRoute(Time,!Navigator.IsRouteLost()); Out={}; Out.ViewAngles=HeldView; }
        else if (bArrived)
        {
            const bool bSupply=Item!=INDEX_NONE;
            // A still-present pickup that did not help is not an immediate
            // repeat target (for example a weapon-stay pickup already owned).
            if (bSupply) AvoidedItems.Mark(Item,ItemGeneration,Time);
            LoseRoute(Time,false); NextPlanTime=Time+(bSupply ? .2f : VisibleThreat ? .1f : .5f); Out={}; Out.ViewAngles=HeldView;
        }
    }
    if (bHasRoute) SwimOut.Reset();
    else
    {
        Goal=Origin; bHasGoal=true;
        // Planned from here and found nothing: no supply or cover the routes
        // reach from this water. Swim out onto the nearest dry floor, away
        // from the threat where there's a choice, rather than wait in it.
        bool bSwimmingOut=false;
        if (Water>0 && EpisodePlans>0)
        {
            const bool bThreatened=bHasThreatPosition && ThreatTime>=0 && Time-ThreatTime<=5.f;
            if (!SwimOut.Steer(Server,Trace,Graph,Fit,Entity,Origin,Water,Time,bThreatened ? &Threat : nullptr,Out,bSwimmingOut,Error)) return false;
            if (bSwimmingOut) SwimOut.GetTarget(Goal);
        }
        // Wading is walking, where the swim-out isn't steering: in water to
        // the ankles only the swim-out and the brake ran, and on e2m6 bots
        // stood there up to 40 seconds with neither moving them. A swimmer
        // the swim-out has nowhere for swims on along a clear way, as a
        // fighter does (FQuakeBotCombatMovement::CanSwim), and brakes only
        // boxed in: braking, bots stood 20 seconds in e2m6's channels.
        const bool bSwimEscape=Water>=2 && !bSwimmingOut;
        bool bEscaping=false;
        if (bSwimEscape || ((Water==0 || (Water==1 && !bSwimmingOut)) && (static_cast<int32>(Flags)&512)))
        {
            FVector Velocity; if (!Vector(Server,Entity,TEXT("velocity"),Velocity,Error)) return false;
            const double Speed=Velocity.Size2D();
            // Quake has no health regeneration, so standing in cover heals
            // nothing: it only avoids being shot. A bot with no supply or cover
            // route is better off running than braking to a halt, which is what
            // reads as moving in chunks. Prefer ground away from the threat.
            FVector Escape=FVector::ZeroVector;
            const bool bThreatened=bHasThreatPosition && ThreatTime>=0 && Time-ThreatTime<=5.f;
            FVector Facing=bThreatened ? (Origin-Threat).GetSafeNormal2D() : Velocity.GetSafeNormal2D();
            if (Facing.IsNearlyZero())
            {
                FVector Angles;
                if (!Vector(Server,Entity,TEXT("v_angle"),Angles,Error)) return false;
                const double Yaw=FMath::DegreesToRadians(Angles.Y);
                Facing=FVector(FMath::Cos(Yaw),FMath::Sin(Yaw),0);
            }
            static constexpr double Fan[]={0,35,-35,70,-70,110,-110,150,-150,180};
            FQuakeBotCombatMovement::FProbeBatch Batch;
            // Hold a heading while it stays clear, for up to a second, rather
            // than picking afresh every frame. With a wall just short of the
            // probe behind it, a fresh pick runs the bot toward the threat
            // until the way away is clear again, then back, turning it round
            // every few frames: in eight-bot matches that was seconds at a
            // time walking in place.
            const bool bWade=Water>0;
            auto Walkable=[&](const FVector& Direction,uint8 Way,bool& bSafe) {
                if (bSwimEscape)
                {
                    bSafe=false;
                    // The flat ways for a swimmer, and along a wall: the
                    // channel in e2m6's water at (2658, -126, -677) leaves a
                    // swimmer's body 48 units across and 128 along, no way
                    // in it is clear for 96, and bots braked there 8 seconds.
                    return Way==1 || Way==3 || FQuakeBotCombatMovement::CanSwim(Server,Trace,Entity,Origin,Direction,Way==0 ? 96.f : 48.f,bSafe,Error,&Batch);
                }
                switch (Way)
                {
                case 1: return FQuakeBotCombatMovement::CanWalkStairs(Server,Trace,Entity,Origin,Direction,96.f,bSafe,Error,&Batch,bWade);
                case 3: return FQuakeBotCombatMovement::CanDrop(Server,Trace,Entity,Origin,Direction,96.f,bSafe,Error,&Batch);
                case 2: case 4: return FQuakeBotCombatMovement::CanWalk(Server,Trace,Entity,Origin,Direction,48.f,bSafe,Error,&Batch,bWade);
                default: return FQuakeBotCombatMovement::CanWalk(Server,Trace,Entity,Origin,Direction,96.f,bSafe,Error,&Batch,bWade);
                }
            };
            if (!EscapeHeading.IsNearlyZero() && Time<EscapeHeadingUntil)
            {
                bool bSafe=false;
                if (!Walkable(EscapeHeading,EscapeWay,bSafe)) return false;
                if (bSafe) Escape=EscapeHeading;
            }
            // The flat ways first; where none is clear, up or down stairs,
            // where every flat way fails (dm3's at (214, -558, 120), where
            // bots stood over a minute at a time); then the flat ways for
            // half as far, where none is clear for the whole (dm3's corridor
            // at (1288, -924, -24), 128 wide, its way out past a corner);
            // and where there are none, off a ledge, as people get away
            // (dm3's at (640, 750, -104), with no way off it but a drop to
            // the floor 150 units below). Last, along the wall a way runs
            // into: dm6's ledge at (220, -750, 136) is 16 units wide to a
            // player's body and runs east to west, and with the threat to
            // the south no way in the fan was near enough along it to go 48
            // units without meeting a side. Bots stood there up to 8 seconds
            // at a time.
            // A short walk back and forth can keep a bot on a shelf forever
            // (q2dm1, above the stairs). After two seconds without progress
            // try a verified landing before taking another short walk.
            const bool bTryDropFirst=!bWade && Diagnostics.NoProgressSeconds>=2.0;
            static constexpr uint8 Usual[]={0,1,2,3,4},OffShelf[]={0,1,3,2,4};
            for (uint8 Way : bTryDropFirst ? OffShelf : Usual)
            {
                if (!Escape.IsNearlyZero()) break;
                if (Way==3 && Time<NextDropSearch) continue;
                for (int32 Pick=0; Escape.IsNearlyZero() && Pick<int32(UE_ARRAY_COUNT(Fan)); ++Pick)
                {
                    const double Yaw=FMath::DegreesToRadians(Fan[Pick]);
                    FVector Direction(Facing.X*FMath::Cos(Yaw)-Facing.Y*FMath::Sin(Yaw),
                        Facing.X*FMath::Sin(Yaw)+Facing.Y*FMath::Cos(Yaw),0);
                    if (Way==4)
                    {
                        const FVector From=Origin+FVector(0,0,2); FQuakeCTraceResult Wall;
                        const auto [Mins,Maxs]=Trace.StandingHull();
                        if (!Trace.TraceEntityHull(From,From+Direction*48.0,Mins,Maxs,0,Entity,Wall,Error)) return false;
                        if (Wall.bStartSolid || Wall.bAllSolid || Wall.Fraction>=1.f || FMath::Abs(Wall.PlaneNormal.Z)>=.7) continue;
                        Direction=(Direction-Wall.PlaneNormal*FVector::DotProduct(Direction,Wall.PlaneNormal)).GetSafeNormal2D();
                        if (Direction.IsNearlyZero()) continue;
                    }
                    bool bSafe=false;
                    if (!Walkable(Direction,Way,bSafe)) return false;
                    if (bSafe) { Escape=Direction; EscapeHeading=Direction; EscapeHeadingUntil=Time+1.f; EscapeWay=Way; }
                }
                if (Way==3 && Escape.IsNearlyZero()) NextDropSearch=Time+.5f;
            }
            if (Escape.IsNearlyZero()) EscapeHeading=FVector::ZeroVector;
            if (!Escape.IsNearlyZero())
            {
                Out.ViewAngles=FVector(0,FMath::RadiansToDegrees(FMath::Atan2(Escape.Y,Escape.X)),0);
                Out.ForwardMove=320.f; bEscaping=true;
            }
            else if (Speed>1 && !bSwimEscape)
            {
                // Boxed in: brake rather than grind into the wall it is facing.
                Out.ViewAngles=FVector(0,FMath::RadiansToDegrees(FMath::Atan2(Velocity.Y,Velocity.X)),0);
                Out.ForwardMove=-static_cast<float>(FMath::Min(160.0,Speed*.8));
            }
        }
        if (bSwimEscape && !bEscaping)
        {
            FVector Angles; bool bSettling=false;
            if (!Vector(Server,Entity,TEXT("v_angle"),Angles,Error) ||
                !FQuakeBotSwimBrake::Steer(Server,Trace,Entity,Origin,Angles,Out,bSettling,Error)) return false;
        }
    }
    // Rotation into combat aim is safe only for ordinary dry walking; special
    // traversal input, including a secret-door shot, retains command ownership.
    bCombatAim=Water==0 && (static_cast<int32>(Flags)&512) && !(static_cast<int32>(Flags)&2048) && !Out.bJump && !Out.bAttack && Out.Impulse==0 &&
        (!bHasRoute || (!Navigator.IsUsingPlatform() && !Navigator.IsUsingSecretDoor()));
    if (bCombatAim)
    {
        float FixAngle,TeleportTime;
        if (!Read(Server,Entity,TEXT("fixangle"),&FixAngle,1,Error) ||
            !Read(Server,Entity,TEXT("teleport_time"),&TeleportTime,1,Error)) return false;
        // Forced angles and post-teleport backward-input suppression make a
        // rotated command follow a different direction than the verified walk.
        bCombatAim=FixAngle==0 && TeleportTime<=Time;
    }
    if (bCombatAim && bHasRoute)
        for (int32 Link : Navigator.GetPath().Links)
            if (!Graph.GetLinks().IsValidIndex(Link) || Graph.GetLinks()[Link].Type!=0 ||
                (Fit.TolerantWalkCandidate.IsValidIndex(Link) && Fit.TolerantWalkCandidate[Link]==5)) { bCombatAim=false; break; }
    return true;
}
