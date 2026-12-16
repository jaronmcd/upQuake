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
#include "QuakeBotNavigation.h"
#include "QuakeBotWalkProbe.h"
#include "QuakeBotNavTraversal.h"
#include "QuakeBotRouteFailures.h"

class FQuakeCServer;

/** Roster-owned trigger observations. The owner must begin a new frame after
 * world changes and before planning; the graph and world must remain unchanged during a frame.
 * Player-specific solid checks are deliberately not shared. */
class FQuakeBotSharedNavigation
{
public:
    struct FScoutedWalk
    {
        int32 From=INDEX_NONE,To=INDEX_NONE;
        FBox Bounds=FBox(ForceInit);
        float RetryAt=0.f;
        uint32 Traversals=0;
        EQuakeBotNavTraversal Kind=EQuakeBotNavTraversal::Walk;
    };
    static constexpr int32 MaxScoutedWalks=2048;
    void Reset(const FQuakeBotNavigation& InGraph,bool bInLearning=true)
    {
        BeginFrame(); KnowledgeGraph=&InGraph; Traversals.Init(0,InGraph.GetLinks().Num()); Visits.Init(0,InGraph.GetNodes().Num()); ScoutedWalks.Reset();
        OutgoingScoutedWalks.Reset(); OutgoingScoutedWalks.SetNum(InGraph.GetNodes().Num());
        bLearning=bInLearning; Revision=0; ScoutRequests.Reset(); RouteFailures.Reset(); AutoTrainingGoals.Reset();
    }
    // Append only: active routes hold indices into this match-local array.
    bool AddScoutedWalk(const FQuakeBotNavigation& InGraph,int32 From,int32 To,const FBox& Bounds,uint32 VerifiedTraversals=0,
        EQuakeBotNavTraversal Kind=EQuakeBotNavTraversal::Walk)
    {
        const auto& Nodes=InGraph.GetNodes();
        if ((Kind!=EQuakeBotNavTraversal::Walk && Kind!=EQuakeBotNavTraversal::Swim) ||
            KnowledgeGraph!=&InGraph || !Nodes.IsValidIndex(From) || !Nodes.IsValidIndex(To) || From==To ||
            ScoutedWalks.Num()>=MaxScoutedWalks || !Bounds.IsValid || Bounds.Min.ContainsNaN() || Bounds.Max.ContainsNaN() ||
            Bounds.Min.GetAbsMax()>MAX_flt || Bounds.Max.GetAbsMax()>MAX_flt ||
            Bounds.Min.X>Bounds.Max.X || Bounds.Min.Y>Bounds.Max.Y || Bounds.Min.Z>Bounds.Max.Z ||
            !Bounds.IsInsideOrOn(Nodes[From].Origin+FVector(0,0,24)) ||
            !Bounds.ExpandBy(24).IsInsideOrOn(Nodes[To].Origin+FVector(0,0,24))) return false;
        for (const FScoutedWalk& Walk : ScoutedWalks) if (Walk.From==From && Walk.To==To) return false;
        Visits.SetNumZeroed(Nodes.Num()); OutgoingScoutedWalks.SetNum(Nodes.Num());
        const int32 Index=ScoutedWalks.Add({From,To,Bounds,0.f,VerifiedTraversals,Kind});
        OutgoingScoutedWalks[From].Add(Index); return true;
    }
    const TArray<FScoutedWalk>& GetScoutedWalks(const FQuakeBotNavigation& InGraph) const
    {
        static const TArray<FScoutedWalk> Empty;
        return KnowledgeGraph==&InGraph ? ScoutedWalks : Empty;
    }
    // Route searches visit only this node's outgoing overlays. IDs still index
    // the append-only array, including after new endpoint nodes are discovered.
    const TArray<int32>& GetOutgoingScoutedWalks(const FQuakeBotNavigation& InGraph,int32 From) const
    {
        static const TArray<int32> Empty;
        return KnowledgeGraph==&InGraph && OutgoingScoutedWalks.IsValidIndex(From) ? OutgoingScoutedWalks[From] : Empty;
    }
    void MarkScoutedWalkBlocked(const FQuakeBotNavigation& InGraph,int32 Index,float Time)
    {
        if (ScoutedWalks.IsValidIndex(Index)) MarkRouteBlocked(InGraph,-Index-2,Time);
    }
    void MarkRouteBlocked(const FQuakeBotNavigation& InGraph,int32 Edge,float Time)
    {
        if (KnowledgeGraph!=&InGraph || (Edge>=0 ? !InGraph.GetLinks().IsValidIndex(Edge) :
            Edge==INDEX_NONE || Edge==MIN_int32 || !ScoutedWalks.IsValidIndex(-Edge-2))) return;
        RouteFailures.Block(Edge,Time);
        if (Edge<-1) ScoutedWalks[-Edge-2].RetryAt=RouteFailures.RetryAt(Edge);
    }
    bool IsRouteBlocked(const FQuakeBotNavigation& InGraph,int32 Edge,float Time) const
    {
        return KnowledgeGraph==&InGraph && RouteFailures.IsBlocked(Edge,Time);
    }
    void RecordScoutedTraversal(const FQuakeBotNavigation& InGraph,int32 Index)
    {
        if (KnowledgeGraph==&InGraph && ScoutedWalks.IsValidIndex(Index))
        { RouteFailures.Succeeded(-Index-2); ScoutedWalks[Index].RetryAt=0.f; }
        if (bLearning && KnowledgeGraph==&InGraph && ScoutedWalks.IsValidIndex(Index) && ScoutedWalks[Index].Traversals<MAX_uint32)
        { ++ScoutedWalks[Index].Traversals; ++Revision; }
    }
    uint64 GetRevision() const { return Revision; }
    // Coalesce repeated failures and bound worker requests. Temporary failures
    // request local investigation; they never blacklist a saved connection.
    void RequestScout(const FVector& Floor,float Time)
    {
        if (!bLearning || Floor.ContainsNaN() || Floor.GetAbsMax()>1000000.0 || !FMath::IsFinite(Time)) return;
        for (auto& Request : ScoutRequests)
            if (FVector::DistSquared(Request.Floor,Floor)<96.0*96.0)
            { Request.Count=FMath::Min(Request.Count+1,3); return; }
        if (ScoutRequests.Num()>=16) ScoutRequests.RemoveAt(0);
        ScoutRequests.Add({Floor,Time,0.f,1});
    }
    bool TakeScoutRequest(float Time,FVector& Floor)
    {
        for (auto& Request : ScoutRequests)
            if (Request.Count>=3 && Time-Request.First>=2.f && Time>=Request.RetryAt)
            { Floor=Request.Floor; Request.Count=0; Request.RetryAt=Time+15.f; return true; }
        return false;
    }
    // A retained destination is positive evidence of a useful missing route.
    // Queue investigation at its two ends without inventing a traversed link.
    // The ordinary worker and retry bounds still govern these requests.
    void RequestGoalScout(const FVector& FromFloor,const FVector& GoalFloor,float Time)
    {
        if (!bLearning || !FMath::IsFinite(Time)) return;
        for (const FVector& Floor : {FromFloor,GoalFloor})
        {
            if (Floor.ContainsNaN() || Floor.GetAbsMax()>1000000.0) continue;
            RequestScout(Floor,Time);
            for (auto& Request : ScoutRequests)
                if (FVector::DistSquared(Request.Floor,Floor)<96.0*96.0)
                { Request.Count=3; Request.First=FMath::Min(Request.First,Time-2.f); break; }
        }
    }
    void BeginFrame() { bCaptured=false; Graph=nullptr; CapturedServer=nullptr; }
    bool Capture(FQuakeCServer& Server,const FQuakeBotNavigation& InGraph,FString& Error)
    {
        if (bCaptured && Graph==&InGraph && CapturedServer==&Server) return true;
        bCaptured=false; Graph=nullptr; CapturedServer=nullptr;
        if (!FQuakeBotWalkProbe::CaptureUnsafeTriggerBounds(Server,Triggers,Error)) return false;
        States.Init(2,InGraph.GetLinks().Num()); Graph=&InGraph; CapturedServer=&Server; bCaptured=true; return true;
    }
    const TArray<FBox>& GetTriggers() const { return Triggers; }
    void RecordTraversal(const FQuakeBotNavigation& InGraph,int32 Link)
    {
        if (KnowledgeGraph==&InGraph) RouteFailures.Succeeded(Link);
        if (bLearning && KnowledgeGraph==&InGraph && Traversals.IsValidIndex(Link) && Traversals[Link]<MAX_uint32) ++Traversals[Link];
    }
    uint32 GetTraversals(const FQuakeBotNavigation& InGraph,int32 Link) const
    {
        return KnowledgeGraph==&InGraph && Traversals.IsValidIndex(Link) ? Traversals[Link] : 0;
    }
    // Record actual arrivals, not planned destinations. Knowledge is scoped to
    // this roster and never changes the live checks used to find a route.
    void RecordVisit(const FQuakeBotNavigation& InGraph,int32 Node)
    {
        if (bLearning && KnowledgeGraph==&InGraph && Visits.IsValidIndex(Node) && Visits[Node]<MAX_uint32) ++Visits[Node];
    }
    uint32 GetVisits(const FQuakeBotNavigation& InGraph,int32 Node) const
    {
        return KnowledgeGraph==&InGraph && Visits.IsValidIndex(Node) ? Visits[Node] : 0;
    }
    void SetAutoTrainingGoals(int32 NodeCount) { AutoTrainingGoals.Init(false,NodeCount); }
    void SetAutoTrainingGoal(int32 Node,bool bPending)
    { if (AutoTrainingGoals.IsValidIndex(Node)) AutoTrainingGoals[Node]=bPending; }
    // Reachable[0] is the start. Break equal-visit ties randomly so bots do
    // not all follow the same destination. Returns none for another graph.
    //
    // Navigation nodes sit a stride apart, so the least-visited one is often
    // the next nook over, or the one just behind: picking it walks the bot a
    // few steps, arrives, and picks the nook back the other way. Ask first for
    // a destination that is a real journey away and carries on the way the bot
    // was already going, and relax that only for a bot with nowhere else left.
    static constexpr double ExplorationReach=1024.0;
    int32 ChooseExplorationGoal(const FQuakeBotNavigation& InGraph,const TArray<int32>& Reachable,
        FRandomStream& Random,const FVector* Heading=nullptr) const
    {
        if (KnowledgeGraph!=&InGraph || Reachable.IsEmpty()) return INDEX_NONE;
        const auto& Nodes=InGraph.GetNodes();
        if (!Nodes.IsValidIndex(Reachable[0])) return INDEX_NONE;
        const FVector Start=Nodes[Reachable[0]].Origin;
        if (AutoTrainingGoals.Find(true)!=INDEX_NONE)
        {
            int32 Choice=INDEX_NONE;
            double Nearest=TNumericLimits<double>::Max();
            for (int32 I=1; I<Reachable.Num(); ++I)
            {
                const int32 Node=Reachable[I];
                if (!AutoTrainingGoals.IsValidIndex(Node) || !AutoTrainingGoals[Node]) continue;
                const double Distance=FVector::DistSquared(Nodes[Node].Origin,Start);
                if (Distance<Nearest) { Nearest=Distance; Choice=Node; }
            }
            if (Choice!=INDEX_NONE) return Choice;
        }
        const bool bHasHeading=Heading && !Heading->ContainsNaN() && !Heading->IsNearlyZero();
        struct FPass { double Reach; bool bOnward; };
        const FPass Passes[]={{ExplorationReach,true},{ExplorationReach,false},{0.0,true},{0.0,false}};
        for (const FPass& Pass : Passes)
        {
            if (Pass.bOnward && !bHasHeading) continue;
            uint32 Best=MAX_uint32; int32 Choice=INDEX_NONE,Ties=0;
            for (int32 I=1; I<Reachable.Num(); ++I)
            {
                const int32 Node=Reachable[I];
                if (!Visits.IsValidIndex(Node) || !Nodes.IsValidIndex(Node)) continue;
                const FVector Delta=Nodes[Node].Origin-Start;
                if (Pass.Reach>0.0 && Delta.SizeSquared()<Pass.Reach*Pass.Reach) continue;
                if (Pass.bOnward && FVector::DotProduct(Delta.GetSafeNormal(),*Heading)<0.0) continue;
                const uint32 Count=Visits[Node];
                if (Choice==INDEX_NONE || Count<Best) { Best=Count; Choice=Node; Ties=1; }
                else if (Count==Best && Random.RandRange(1,++Ties)==1) Choice=Node;
            }
            if (Choice!=INDEX_NONE) return Choice;
        }
        return INDEX_NONE;
    }
    bool IsTriggerClear(int32 Link,const FBox& Bounds)
    {
        if (!bCaptured || !States.IsValidIndex(Link) || !Bounds.IsValid) return false;
        uint8& State=States[Link];
        if (State==2)
        {
            State=1;
            for (const FBox& Trigger : Triggers) if (Bounds.Intersect(Trigger)) { State=0; break; }
        }
        return State==1;
    }
private:
    const FQuakeBotNavigation* Graph=nullptr;
    const FQuakeBotNavigation* KnowledgeGraph=nullptr;
    const FQuakeCServer* CapturedServer=nullptr;
    bool bCaptured=false;
    TArray<FBox> Triggers;
    TArray<uint8> States;
    TArray<uint32> Traversals;
    TArray<uint32> Visits;
    TBitArray<> AutoTrainingGoals;
    TArray<FScoutedWalk> ScoutedWalks;
    TArray<TArray<int32>> OutgoingScoutedWalks;
    struct FScoutRequest { FVector Floor; float First=0,RetryAt=0; int32 Count=0; };
    TArray<FScoutRequest> ScoutRequests;
    FQuakeBotRouteFailures RouteFailures;
    bool bLearning=true;
    uint64 Revision=0;
};
